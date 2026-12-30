#include "GestureIdentifier.hpp"
#include "FrameTiming.hpp"
#include "ScreenCapture.hpp"
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace pubg {

GestureIdentifier::GestureIdentifier(const std::filesystem::path& templates_root, IRegionLayoutSource& regions, int fps, double threshold, FrameCaptureFactory capture_factory)
    : regions_(regions), fps_(fps), threshold_(threshold),
      capture_factory_(capture_factory ? std::move(capture_factory) : [] { return std::make_unique<ScreenCapture>(); }) {
    templates_ = TemplateMatcher::loadGrayTemplates(templates_root / "gestures");
    target_size_layout_ = regions_.layoutSnapshot();
    loadTargetSize(*target_size_layout_);
}

void GestureIdentifier::loadTargetSize(const RegionLayout& layout) {
    RegionSize fallback;
    if (!templates_.empty() && !templates_.begin()->second.empty()) {
        const auto& first = templates_.begin()->second.front();
        fallback = {first.cols, first.rows};
    }
    const auto size = layout.targetSize("stance_region", fallback);
    target_w_ = size.width;
    target_h_ = size.height;
}

GestureIdentifier::~GestureIdentifier() {
    setEnabled(false);
}

bool GestureIdentifier::resetObservation() {
    std::lock_guard lock(mutex_);
    const bool had_value = !current_gesture_.empty();
    current_gesture_.clear();
    return had_value;
}

bool GestureIdentifier::setEnabled(bool enabled, Callback cb) {
    if (cb) { std::lock_guard lock(mutex_); callback_ = std::move(cb); }
    return worker_.setEnabled(enabled, [this] { run(); }, [this] { (void)resetObservation(); });
}

std::string GestureIdentifier::currentGesture() const {
    std::lock_guard lock(mutex_);
    return current_gesture_;
}

GestureIdentifier::Callback GestureIdentifier::callbackCopy() const {
    std::lock_guard lock(mutex_);
    return callback_;
}

std::pair<std::string, double> GestureIdentifier::identifyOnce(IFrameCapture& capture) {
    const auto layout = regions_.layoutSnapshot();
    if (layout != target_size_layout_) {
        loadTargetSize(*layout);
        target_size_layout_ = layout;
    }
    const auto rect = layout->region("stance_region");
    if (!rect || templates_.empty() || target_w_ <= 0 || target_h_ <= 0) {
        return {"", 0.0};
    }
    cv::Mat bgr = capture.grabBgr(*rect);
    if (bgr.empty()) throw std::runtime_error("GestureIdentifier capture unavailable");
    thread_local cv::Mat resized, gray;
    const cv::Mat* source = &bgr;
    if (bgr.cols != target_w_ || bgr.rows != target_h_) {
        cv::resize(bgr, resized, {target_w_, target_h_});
        source = &resized;
    }
    cv::cvtColor(*source, gray, cv::COLOR_BGR2GRAY);
    const auto result = TemplateMatcher::matchGray(gray, templates_);
    return layout == regions_.layoutSnapshot() ? result : std::pair<std::string, double>{"", 0.0};
}

void GestureIdentifier::run() {
    std::unique_ptr<IFrameCapture> capture;
    while (!worker_.stopRequested()) {
        const double start = nowSeconds();
        worker_.guardedStep([&] {
            if (!capture) capture = capture_factory_();
            if (!capture) throw std::runtime_error("Capture factory returned null");
            auto [gesture, score] = identifyOnce(*capture);
            std::string notify_gesture;
            double notify_score = 0.0;
            bool notify = false;
            {
                std::lock_guard lock(mutex_);
                if (score >= threshold_) {
                    if (gesture != current_gesture_) {
                        current_gesture_ = gesture;
                        notify_gesture = current_gesture_;
                        notify_score = score;
                        notify = true;
                    }
                } else if (!current_gesture_.empty()) {
                    current_gesture_.clear();
                    notify_gesture.clear();
                    notify_score = 0.0;
                    notify = true;
                }
            }
            if (notify) {
                if (auto cb = callbackCopy()) {
                    cb(notify_gesture, notify_score);
                }
            }
        }, [&] {
            capture.reset();
            if (resetObservation()) if (auto cb = callbackCopy()) cb("", 0.0);
        });
        if (!worker_.waitFor(std::chrono::milliseconds(sleepMsForFps(fps_, nowSeconds() - start)))) break;
    }
}

} // namespace pubg
