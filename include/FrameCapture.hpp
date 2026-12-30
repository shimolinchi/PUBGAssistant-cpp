#pragma once

#include "Geometry.hpp"
#include <opencv2/core/mat.hpp>
#include <functional>
#include <memory>

namespace pubg {
class IFrameCapture {
public:
    virtual ~IFrameCapture() = default;
    [[nodiscard]] virtual cv::Mat grabBgr(const Rect& rect) const = 0;
};
// Each instance stays on its creating worker. Equipment factories may be called
// concurrently for two slots and must return independent capture instances.
using FrameCaptureFactory = std::function<std::unique_ptr<IFrameCapture>()>;
} // namespace pubg
