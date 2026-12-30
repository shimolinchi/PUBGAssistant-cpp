#include "ui/MainWindow.hpp"
#include "AutomaticRegionProfile.hpp"
#include "MouseMotionTestSupport.hpp"
#include <QApplication>
#include <QToolButton>
#include <QMenu>
#include <QMessageBox>
#include <QTimer>
#include <QComboBox>
#include <QSpinBox>
#include <QDir>
#include <opencv2/imgcodecs.hpp>
#include <QElapsedTimer>
#include <QThread>
#include "ui/IconCollectionWindow.hpp"
#include <fstream>
#include <iostream>
#include <map>

namespace {
using namespace pubg;
struct Surface { std::wstring title; bool visible = false; std::vector<OverlayCommand> commands; };
std::mutex surfaces_mutex;
std::map<const OverlayWindow*, Surface> surfaces;
Surface debugSurface() {
    std::lock_guard lock(surfaces_mutex);
    for (const auto& [window, surface] : surfaces)
        if (surface.title == L"PUBGAssistant DebugRegions") return surface;
    return {};
}
std::atomic_int native_down{0};
UINT WINAPI fakeSend(UINT count, LPINPUT input, int) {
    for (UINT i = 0; i < count; ++i)
        if (input[i].type == INPUT_KEYBOARD && !(input[i].ki.dwFlags & KEYEVENTF_KEYUP)) ++native_down;
    return count;
}
SHORT WINAPI fakeKey(int) { return 0; }
BOOL WINAPI fakeCursor(PCURSORINFO info) { info->flags = CURSOR_SHOWING; return TRUE; }
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
void write(const std::filesystem::path& path, const Json& doc) { std::ofstream(path) << doc.dump(4); }
std::string bytes(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary); return {std::istreambuf_iterator<char>(in), {}};
}

void testCollection(IRegionLayoutSource& regions, const std::filesystem::path& root) {
    const auto expected = regions.layoutSnapshot()->region("weapon_region").value();
    std::atomic_bool foreground{false};
    std::atomic_bool drop_focus{false};
    std::atomic_int grabs{0};
    struct Capture final : IFrameCapture {
        std::function<cv::Mat(const Rect&)> sample;
        cv::Mat grabBgr(const Rect& rect) const override { return sample(rect); }
    };
    auto factory = [&] {
        auto capture = std::make_unique<Capture>();
        capture->sample = [&](const Rect& rect) {
            if (rect != expected) throw std::runtime_error("wrong ROI");
            ++grabs;
            if (drop_focus) foreground = false;
            return cv::Mat(rect.height, rect.width, CV_8UC3, cv::Scalar(11, 56, 200));
        };
        return capture;
    };
    const auto output = root / "samples";
    ui::IconCollectionWindow dialog(regions, QString::fromStdWString(root.wstring()),
        QString::fromStdWString(output.wstring()), [&] { return foreground.load(); }, nullptr, factory);
    auto* labels = dialog.findChild<QComboBox*>();
    auto* rate = dialog.findChild<QSpinBox*>();
    auto pngs = [&](const char* label) {
        std::vector<std::filesystem::path> files;
        if (std::filesystem::exists(output / label))
            for (const auto& entry : std::filesystem::recursive_directory_iterator(output / label))
                if (entry.path().extension() == ".png") files.push_back(entry.path());
        return files;
    };
    dialog.toggle();
    require(!std::filesystem::exists(output), "empty label created a session");
    labels->setEditText("MK47");
    rate->setValue(10);
    dialog.toggle();
    require(!labels->isEnabled() && !rate->isEnabled(), "running label or rate can change");
    QThread::msleep(160);
    require(grabs == 0, "captured non-game window");
    drop_focus = true;
    foreground = true;
    for (int i=0; i<100 && !grabs.load(); ++i) QThread::msleep(10);
    require(grabs > 0 && pngs("MK47").empty(), "saved image after losing foreground mid-grab");
    drop_focus = false;
    foreground = true;
    auto awaitImage = [&](const char* label, size_t minimum) {
        QElapsedTimer elapsed; elapsed.start();
        while (pngs(label).size() < minimum && elapsed.elapsed() < 3000) {
            QApplication::processEvents();
            QThread::msleep(10);
        }
        if (pngs(label).size() < minimum) {
            std::cerr << "capture class=" << label << " expected=" << minimum << " grabs=" << grabs.load() << '\n';
            for (auto* info : dialog.findChildren<QLabel*>()) std::cerr << info->text().toUtf8().constData() << '\n';
            throw std::runtime_error("missing captured PNG");
        }
    };
    awaitImage("MK47", 2);
    dialog.toggle();
    const auto first = pngs("MK47");
    const auto encoded = bytes(first.front());
    const auto image = cv::imdecode(std::vector<uchar>(encoded.begin(), encoded.end()), cv::IMREAD_COLOR);
    require(image.rows == expected.height && image.cols == expected.width &&
            image.at<cv::Vec3b>(0,0) == cv::Vec3b(11,56,200), "PNG dimensions or color changed");
    labels->setEditText("AKM");
    dialog.toggle();
    awaitImage("AKM", 1);
    dialog.toggle();
    require(pngs("MK47").size() == first.size(), "new label wrote into old session");
    labels->setEditText("MK47");
    dialog.toggle();
    awaitImage("MK47", first.size() + 1);
    dialog.toggle();
    auto groups = QDir(QString::fromStdWString((output / "MK47").wstring())).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    require(groups.size() == 2, "restart reused previous session");
    const auto stoppedCount = grabs.load();
    QThread::msleep(150);
    require(grabs == stoppedCount, "capture continued after stop");
}
}

// Real Qt buttons/slots and services, with no desktop overlay, capture or OS input.
namespace pubg {
OverlayWindow::OverlayWindow() = default;
OverlayWindow::~OverlayWindow() { close(); }
bool OverlayWindow::create(const std::wstring& title, int w, int h, bool through) {
    return createAt(title, 0, 0, w, h, through);
}
bool OverlayWindow::create(const std::wstring& title, int w, int h, bool through, bool excluded) {
    return createAt(title, 0, 0, w, h, through, excluded);
}
bool OverlayWindow::createAt(const std::wstring& title, int, int, int, int, bool, bool) {
    std::lock_guard lock(surfaces_mutex); surfaces[this].title = title; return true;
}
void OverlayWindow::show(bool visible) { std::lock_guard lock(surfaces_mutex); surfaces[this].visible = visible; }
void OverlayWindow::setCommands(std::vector<OverlayCommand> commands) {
    std::lock_guard lock(surfaces_mutex); surfaces[this].commands = std::move(commands);
}
void OverlayWindow::clear() { setCommands({}); }
void OverlayWindow::close() { std::lock_guard lock(surfaces_mutex); surfaces.erase(this); }
void OverlayWindow::pumpMessages() {}
bool OverlayWindow::created() const noexcept { std::lock_guard lock(surfaces_mutex); return surfaces.contains(this); }
}
#define SendInput fakeSend
#define GetAsyncKeyState fakeKey
#define GetCursorInfo fakeCursor
#include "../src/InputController.cpp"
#undef SendInput
#undef GetAsyncKeyState
#undef GetCursorInfo

int main(int argc, char** argv) {
    QApplication application(argc, argv);
    application.setQuitOnLastWindowClosed(false);
    try {
        const std::filesystem::path source = PUBG_TEST_SOURCE_DIR;
        const auto root = source / ".tmp" / ("auto-preview-" + std::to_string(MotionClock::now().time_since_epoch().count()));
        std::filesystem::create_directories(root / "config/regions");
        const ScopeExit cleanup([&]() noexcept { std::error_code ignored; std::filesystem::remove_all(root, ignored); });
        std::filesystem::copy(source / "config", root / "config", std::filesystem::copy_options::recursive |
                              std::filesystem::copy_options::overwrite_existing);
        auto profile = Json::parse(bytes(root / "config/automatic_region_layout.json"));
        profile["enabled"] = false;
        write(root / "config/automatic_region_layout.json", profile);
        Json manual = {{"resolution", {{"width", 1920}, {"height", 1080}}},
                       {"real_regions", {{"weapon1_name_region", {{"left", -1800}, {"top", -1000}, {"width", 60}, {"height", 30}}}}},
                       {"real_scales", {{"largemap_1km_px", 123}}}, {"region_scaling_settings", Json::object()}};
        const auto manual_file = root / "config/regions/1920_1080.json";
        write(manual_file, manual);
        const auto manual_bytes = bytes(manual_file);
        Config config{ResourcePaths(root)};
        require(config.load() && config.loadSelectedRegionProfile(1920, 1080), "fixture config failed");
        RegionManager::DisplayInfo display;
        display.left = -1920; display.top = -1080; display.device_pixel_ratio = 1.5;
        RegionManager regions(config, display);
        std::string error;
        require(installAutomaticRegionProfile(regions, root / "config/automatic_region_layout.json", error), "automatic setup failed");
        MinimapRadar minimap(config, regions);
        ElevationRadar elevation(config, regions);
        std::filesystem::create_directories(root / "assets/models");
        std::filesystem::copy_file(source / "assets/models/weapon_icons.xml.gz", root / "assets/models/weapon_icons.xml.gz");
        WeaponDetector weapon(root / "assets/templates", regions);
        EquipmentDetector equipment(root / "assets/templates", regions);
        GestureIdentifier gesture(root / "assets/templates", regions);
        auto backend = std::make_shared<test::RecordingMouseBackend>();
        auto dispatcher = std::make_shared<MouseMotionDispatcher>(backend);
        RecoilControl recoil(config, &regions, dispatcher, [] { return false; });
        LargeMapRadar large_map(config, regions);
        SpecialAssistants special(config, regions, minimap, elevation, large_map);
        MapPointAssistant points(config, regions);
        ThrowablesAssistant throwables(config, regions, minimap, [] { return false; });
        C4Assistant c4(config, regions, minimap, [] { return false; });
        ui::MainWindow window(config, regions, minimap, elevation, weapon, equipment, gesture,
                              recoil, special, points, large_map, throwables, c4);
        ui::RoundedButton* show = nullptr;
        ui::RoundedButton* mode = nullptr;
        auto* icon_mode = window.findChild<QToolButton*>("weaponIconMethod");
        for (auto* button : window.findChildren<ui::RoundedButton*>()) {
            if (button->text() == QStringLiteral("显示所有区域框")) show = button;
            if (button->text().startsWith(QStringLiteral("自动布局："))) mode = button;
        }
        auto* collect = window.findChild<QPushButton*>("openIconCollection");
        require(collect, "missing launch-tab collection button");
        collect->click();
        auto* collectionPanel = window.findChild<QDialog*>();
        require(collectionPanel && collectionPanel->windowTitle() == QStringLiteral("武器图标采集"), "collection panel did not open");
        window.toggleIconCollection(); // Empty selection must not start recording.
        require(collectionPanel->findChild<QComboBox*>()->isEnabled(), "hotkey started without a class");
        collectionPanel->close();
        require(icon_mode && icon_mode->isEnabled(), "model switch unavailable with shipped weights");
        require(icon_mode->menu()->actions().size() == 6 && icon_mode->text().contains(QStringLiteral("模板")), "icon method list changed");
        icon_mode->click();
        require(icon_mode->text().contains("CNN"), "CNN selection failed");
        icon_mode->menu()->actions().first()->trigger();
        require(icon_mode->text().contains(QStringLiteral("模板")), "direct menu switch failed");
        require(show && mode && !regions.automaticLayoutEnabled(), "fixture did not start in manual mode");
        show->click();
        require(regions.automaticLayoutEnabled(), "show-all button did not select automatic regions");
        require(show->active() && mode->text() == QStringLiteral("自动布局：开"), "mode/button state disagreed");
        const auto layout = regions.layoutSnapshot();
        testCollection(regions, root);
        const auto frame = debugSurface();
        require(frame.visible, "automatic region preview did not show");
        int rectangles = 0;
        for (const auto& command : frame.commands) if (command.type == OverlayCommand::Type::Rect) {
            ++rectangles;
            bool matched = false;
            for (const auto& [name, physical] : layout->regions) {
                const auto local = regionOverlayRectangle(physical, regions.geometry());
                matched |= local && command.x1 == local->left && command.y1 == local->top &&
                           command.x2 == local->left + local->width && command.y2 == local->top + local->height;
            }
            require(matched, "preview rectangle differs from automatic detection snapshot or applies DPI twice");
        }
        require(rectangles == static_cast<int>(layout->regions.size()), "preview omitted automatic regions");
        mode->click();
        require(!regions.automaticLayoutEnabled() && debugSurface().commands.size() != frame.commands.size(),
                "visible preview did not refresh after layout switch");
        show->click();
        require(!debugSurface().visible && debugSurface().commands.empty(), "hide retained stale rectangles");
        show->click();
        require(regions.automaticLayoutEnabled() && debugSurface().visible, "reopening did not restore automatic preview");
        show->click(); mode->click();
        auto external = Json::parse(bytes(root / "config/automatic_region_layout.json"));
        external["external_note"] = "do not overwrite";
        write(root / "config/automatic_region_layout.json", external);
        bool error_shown = false;
        QTimer::singleShot(0, [&] {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                error_shown = true; box->accept();
            }
        });
        show->click();
        require(error_shown && !show->active() && !regions.automaticLayoutEnabled() && !debugSurface().visible,
                "failed automatic activation displayed manual/stale regions as automatic");
        require(Json::parse(bytes(root / "config/automatic_region_layout.json")) == external,
                "preview overwrote an external profile edit");
        require(bytes(manual_file) == manual_bytes, "automatic preview changed manual calibration");
        require(native_down == 0 && backend->callCount() == 0, "preview attempted active input");
        std::cout << "Qt automatic-preview activation, snapshot geometry, switching, hiding, conflicts and calibration preservation passed\n";
        // Never call MainWindow.close(): production close intentionally exits the process.
        return 0;
    } catch (const std::exception& failure) { std::cerr << failure.what() << '\n'; return 1; }
}
