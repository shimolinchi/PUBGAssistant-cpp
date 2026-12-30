#include "MortarControl.hpp"
#include "CompassMarker.hpp"
#if defined(_WINDOWS_) || defined(NLOHMANN_JSON_VERSION_MAJOR) || defined(QT_VERSION)
#error Mortar numeric/image algorithms must not depend on host/config/UI
#endif
#include "MortarConfig.hpp"
#include "MortarAutoAim.hpp"
#include "MortarMountDetector.hpp"
#include "RegionManager.hpp"
#include "MouseMotionTestSupport.hpp"
#include "ScopeExit.hpp"
#include <opencv2/imgproc.hpp>
#include <opencv2/imgcodecs.hpp>
#include <fstream>
#include <array>
#include <iostream>
#include <limits>
#include <stdexcept>
using namespace std::chrono_literals;
namespace pubg {
OverlayWindow::OverlayWindow() = default;
OverlayWindow::~OverlayWindow() = default;
bool OverlayWindow::createAt(const std::wstring&, int, int, int, int, bool, bool) { return false; }
void OverlayWindow::show(bool) {}
void OverlayWindow::setCommands(std::vector<OverlayCommand>) {}
void OverlayWindow::clear() {}
void OverlayWindow::pumpMessages() {}
}
namespace {
using pubg::test::require;
using pubg::test::waitUntil;
class EmptyCapture final : public pubg::IFrameCapture {
public: cv::Mat grabBgr(const pubg::Rect&) const override { return {}; }
};
struct Device {
    std::array<std::atomic_bool, 256> held{};
    std::atomic_bool allowed{true}, have_distance{true}, fail_heading{false}, fail_wheel{false}, fail_keys{false};
    std::atomic_int wheels{0}, messages{0}, presses{0};
    std::atomic<double> distance{123};
    pubg::MortarAimServices services() {
        pubg::MortarAimServices services;
        services.distance = [&](const std::string&) -> std::optional<double> { return have_distance ? std::optional(distance.load()) : std::nullopt; };
        services.heading = [&](pubg::IFrameCapture&, const pubg::MarkerColor&) -> std::optional<pubg::MortarHeading> {
            if (fail_heading) throw std::runtime_error("injected direction failure");
            return pubg::MortarHeading{100};
        };
        services.keys = {[&](int key) { return held.at(key).load(); }, [&](int key, bool down) {
            if (down && fail_keys) return false;
            held.at(key) = down; if (down) ++presses; return true;
        }};
        services.wheel = [&](int delta) { require(delta == -1, "wheel direction changed"); if (fail_wheel) return false; ++wheels; return true; };
        services.capture = [] { return std::make_unique<EmptyCapture>(); };
        services.allowed = [&] { return allowed.load(); };
        return services;
    }
};
void algorithms() {
    const std::vector<pubg::MortarStep> steps{{0,121},{1,123},{2,130}};
    require(pubg::planMortar(steps, 122).step.presses == 0, "nearest-step tie changed");
    require(pubg::planMortar(steps, 120).status == pubg::MortarRange::TooClose, "near boundary changed");
    require(pubg::planMortar(steps, 131).status == pubg::MortarRange::TooFar, "far boundary changed");
    require(pubg::planMortar(steps, std::numeric_limits<double>::quiet_NaN()).status == pubg::MortarRange::Missing, "NaN acquired a mortar action");
    pubg::MortarDirectionControl direction({}, 0);
    require(std::abs(direction.update(100, .01) - 4.5) < 1e-12, "initial direction gain changed");
    require(std::abs(direction.update(90, .03) + 1.95) < 1e-12, "direction derivative changed");
    require(direction.update(2, .04) == 0, "direction tolerance ignored");
    pubg::MarkerColor color{"White", {0,0,200}, {180,255,255}, "#FFFFFF"};
    cv::Mat frame(40,200,CV_8UC3,cv::Scalar(0)); cv::rectangle(frame,{80,10,10,5},cv::Scalar(255,255,255),-1);
    const auto primary = pubg::compassMarkerOffset(frame,{40,0,200,40},{0,0,280,100},color);
    const auto secondary = pubg::compassMarkerOffset(frame,{1960,-100,200,40},{1920,-100,280,100},color);
    require(primary && secondary && *primary == *secondary, "compass offset lost physical monitor origin");
    require(!pubg::compassMarkerOffset({}, {0,0,200,40}, {0,0,280,100},color), "empty compass frame produced offset");
}
class Layout final : public pubg::IRegionLayoutSource {
public:
    std::shared_ptr<pubg::RegionLayout> value = std::make_shared<pubg::RegionLayout>();
    std::shared_ptr<const pubg::RegionLayout> layoutSnapshot() const override { return value; }
};
class SignCapture final : public pubg::IFrameCapture {
public:
    cv::Mat frame; bool fail = false;
    cv::Mat grabBgr(const pubg::Rect&) const override { if (fail) throw std::runtime_error("injected sign capture failure"); return frame; }
};
void mount(const std::filesystem::path& root) {
    const auto directory = root / "templates/others/motar_sign";
    std::filesystem::create_directories(directory);
    cv::Mat sign(30,30,CV_8UC1);cv::RNG rng(42);rng.fill(sign,cv::RNG::UNIFORM,0,256);
    require(cv::imwrite((directory / "test.png").string(),sign), "sign template fixture failed");
    cv::Mat gray(35,35,CV_8UC1,cv::Scalar(0));sign.copyTo(gray(cv::Rect(2,2,30,30)));
    cv::Mat frame;cv::cvtColor(gray,frame,cv::COLOR_GRAY2BGR);
    Layout layout;layout.value->regions["mortar_mount_region"]={0,0,35,35};
    std::atomic_bool fail{false};
    auto factory=[&]{auto capture=std::make_unique<SignCapture>();capture->frame=frame;capture->fail=fail;return capture;};
    pubg::MortarMountDetector detector(root/"templates",layout,factory);
    require(detector.detectMounted() && detector.recentlyMounted(), "known mortar mount sign not recognized");
    fail=true;require(!detector.detectMounted() && detector.health().failures == 1, "mount capture exception escaped");
    fail=false;require(detector.detectMounted(), "mount detector did not recover");
    layout.value=std::make_shared<pubg::RegionLayout>(*layout.value);
    require(!detector.recentlyMounted(), "old layout retained mounted confirmation");
    const auto invalid = root / "uniform/others/motar_sign";std::filesystem::create_directories(invalid);
    cv::imwrite((invalid/"zero.png").string(),cv::Mat::zeros(30,30,CV_8UC1));
    pubg::MortarMountDetector blank(root/"uniform",layout,factory);
    require(!blank.detectMounted(), "constant sign template falsely detected mounted state");
}
}
int main() {
    try {
        cv::setNumThreads(1);algorithms();
        auto temporary = std::filesystem::weakly_canonical(std::filesystem::temp_directory_path());
        if (temporary.filename().empty()) temporary = temporary.parent_path();
        const auto root = temporary / ("pubg-mortar-"+std::to_string(pubg::MotionClock::now().time_since_epoch().count()));
        require(root.parent_path() == temporary, "invalid fixture root");
        std::filesystem::create_directories(root/"config");
        const pubg::ScopeExit cleanup([&]() noexcept {std::error_code error;std::filesystem::remove_all(root,error);});
        std::ofstream(root/"config/config.json") << "{}";
        pubg::Config config{pubg::ResourcePaths(root)};require(config.load(), "mortar configuration fixture failed");
        auto settings=[&](int hold) {config.write([&](pubg::Json& data) {
            data["mortar_config"]={{"auto_aim_distances",{121,123,130}},{"auto_aim_reset_w_hold_ms",hold},
                {"auto_aim_key_delay_ms",1},{"direction_auto_aim_max_ms",30},{"direction_auto_aim_step_delay_ms",1}};
        });};
        settings(10);Device device;
        auto backend=std::make_shared<pubg::test::RecordingMouseBackend>();auto dispatcher=pubg::makeMouseMotionDispatcher(backend);
        auto ai=dispatcher->createChannel(pubg::MotionSource::AiAim,pubg::MotionPolicy::Latest);ai->open();
        {
            pubg::MortarAutoAim control(config,device.services(),dispatcher,[&](const std::string&,const std::string&){++device.messages;});
            control.trigger("Yellow");require(waitUntil([&]{return !control.isRunning();}),"mortar action did not finish");
            require(device.wheels==1 && !device.held['W'] && backend->callCount()>0,"normal wheel/direction/key sequence changed");
            require(ai->submit(1,0,1),"mortar exclusive lease was not released");
            device.held['W']=true;control.trigger("Yellow");require(waitUntil([&]{return !control.isRunning();}),"held-W action stalled");
            require(device.held['W'],"mortar action released player's W");device.held['W']=false;
            device.allowed=false;const int presses=device.presses,wheels=device.wheels;
            control.trigger("Yellow");require(waitUntil([&]{return !control.isRunning();})&&device.presses==presses&&device.wheels==wheels,"blocked context sent input");
            device.allowed=true;device.fail_heading=true;control.trigger("Yellow");
            require(waitUntil([&]{return !control.isRunning();})&&!device.held['W']&&device.messages>0,"direction exception did not clean up/report");
            device.fail_heading=false;device.have_distance=false;const int before=device.presses;
            control.trigger("Yellow");require(waitUntil([&]{return !control.isRunning();})&&device.presses==before,"missing marker pressed a key");
            device.have_distance=true;device.fail_wheel=true;const int errors=device.messages;
            control.trigger("Yellow");require(waitUntil([&]{return !control.isRunning();})&&!device.held['W']&&device.messages>errors,"wheel failure did not release/report");
            device.fail_wheel=false;
            device.fail_keys=true;const int old_wheels=device.wheels,old_errors=device.messages;
            control.trigger("Yellow");require(waitUntil([&]{return !control.isRunning();})&&device.wheels==old_wheels&&device.messages>old_errors,"failed key press continued wheel actions");
            device.fail_keys=false;
        }
        device.have_distance=true;settings(2000);
        {
            pubg::MortarAutoAim control(config,device.services(),dispatcher);
            control.trigger("Yellow");require(waitUntil([&]{return device.held['W'].load();}),"cancel fixture never held W");
            require(!ai->submit(1,0,2),"AI motion was not excluded during mortar action");
            const auto begin=pubg::MotionClock::now();control.shutdown();
            require(pubg::MotionClock::now()-begin<250ms&&!device.held['W'],"shutdown waited for full reset hold or leaked W");
            require(ai->submit(1,0,2),"shutdown retained exclusive motion lease");
        }
        {
            pubg::MortarAutoAim control(config,device.services(),dispatcher);
            control.trigger("Yellow");require(waitUntil([&]{return device.held['W'].load();}),"reload fixture never held W");
            settings(10);
            require(waitUntil([&]{return !control.isRunning();})&&!device.held['W'],"config revision failed to cancel old action");
        }
        settings(2000);
        {
            pubg::MortarAutoAim control(config,device.services(),dispatcher);
            control.trigger("Yellow");require(waitUntil([&]{return device.held['W'].load();}),"foreground fixture never held W");
            device.allowed=false;
            require(waitUntil([&]{return !control.isRunning();})&&!device.held['W'],"context loss did not cancel held input");
        }
        device.allowed=true; settings(2000);
        {
            std::atomic_bool physical_w{false};
            pubg::MortarAutoAim control(config,device.services(),dispatcher);
            control.setPhysicalKeyQuery([&](int key) { return key == 'W' && physical_w.load(); });
            control.trigger("Yellow");
            require(waitUntil([&]{return device.held['W'].load();}), "late physical W fixture did not acquire key");
            physical_w=true;
            const int wheels=device.wheels;
            control.shutdown();
            require(device.held['W'] && device.wheels==wheels, "mortar cleanup released player's late W or kept firing wheel");
            physical_w=false; device.held['W']=false;
        }
        ai->closeAndFence();dispatcher->shutdown();mount(root);
        std::cout<<"Mortar plan/PID, monitor origin, sign replay, ownership, failures, exclusive lease, context cancellation and shutdown passed\n";
        return 0;
    }catch(const std::exception&error){std::cerr<<error.what()<<'\n';return 1;}
}
