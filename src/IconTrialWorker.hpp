#pragma once
#include "IconTrialMethod.hpp"
#include <QProcess>
#include <functional>
#include <opencv2/core/mat.hpp>
namespace pubg {
class IconTrialWorker {
public:
    ~IconTrialWorker();
    static bool gameForeground();
    std::pair<std::string,double> classify(const std::filesystem::path& dir, IconMethod method,
        const cv::Mat& frame, const std::function<bool()>& cancelled);
    void close();
private:
    QByteArray line(int timeout, const std::function<bool()>& cancelled);
    QProcess process_;
    IconMethod active_ = IconMethod::Template;
};
}
