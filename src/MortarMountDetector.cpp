#include "MortarMountDetector.hpp"
#include "Config.hpp"
#include "TemplateMatcher.hpp"
#include "ScreenCapture.hpp"
#include <opencv2/imgproc.hpp>
#include <cmath>
#include <stdexcept>
namespace pubg {
namespace {
class ThreadLocalScreenCapture final : public IFrameCapture {
public:
    cv::Mat grabBgr(const Rect& rect) const override {
        thread_local ScreenCapture capture;
        return capture.grabBgr(rect);
    }
};
} // namespace

MortarMountDetector::MortarMountDetector(Config& config, IRegionLayoutSource& regions)
    : MortarMountDetector(config.paths().templatesDir(), regions) {}
MortarMountDetector::MortarMountDetector(const std::filesystem::path& root, IRegionLayoutSource& regions, FrameCaptureFactory factory)
    : regions_(regions), capture_factory_(factory ? std::move(factory) : [] { return std::make_unique<ThreadLocalScreenCapture>(); }) {
    for (const auto* directory : {"others/motar_sign", "others/mortar_sign", "others"}) {
        templates_ = TemplateMatcher::loadFlatGrayTemplates(root / directory, 30, 30);
        if (!templates_.empty()) break;
    }
    std::cerr << "[templates] mortar mount templates: " << templates_.size() << '\n';
}
bool MortarMountDetector::detectMounted() {
    bool mounted = false;
    diagnostics_.guardedStep([&] {
        const auto layout = regions_.layoutSnapshot();
        const auto rect = layout->region("mortar_mount_region");
        if (!rect || templates_.empty()) return;
        auto capture = capture_factory_();
        if (!capture) throw std::runtime_error("Mortar mount capture factory returned null");
        const auto bgr = capture->grabBgr(*rect);
        if (bgr.empty()) throw std::runtime_error("Mortar mount capture unavailable");
        thread_local cv::Mat resized, gray, result;
        const cv::Mat* source = &bgr;
        if (bgr.cols != 35 || bgr.rows != 35) {
            cv::resize(bgr, resized, {35, 35});
            source = &resized;
        }
        cv::cvtColor(*source, gray, cv::COLOR_BGR2GRAY);
        for (const auto& tpl : templates_) {
            cv::matchTemplate(gray, tpl, result, cv::TM_CCOEFF_NORMED);
            double score = 0; cv::minMaxLoc(result, nullptr, &score);
            if (std::isfinite(score) && score >= 0.5) {
                mounted = layout == regions_.layoutSnapshot();
                if (mounted) {
                    std::lock_guard lock(confirmation_mutex_);
                    confirmed_at_ = nowSeconds(); confirmed_layout_ = layout;
                }
                break;
            }
        }
    }, [] {});
    return mounted;
}
bool MortarMountDetector::recentlyMounted(double max_age) const {
    double timestamp;
    std::shared_ptr<const RegionLayout> layout;
    { std::lock_guard lock(confirmation_mutex_); timestamp = confirmed_at_; layout = confirmed_layout_; }
    return timestamp >= 0 && nowSeconds() - timestamp <= max_age && layout == regions_.layoutSnapshot();
}
} // namespace pubg
