#include "IconTrialWorker.hpp"
#include <opencv2/imgcodecs.hpp>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>
#include <windows.h>
#include <cmath>
#include <stdexcept>
namespace pubg {
namespace {
QString path(const std::filesystem::path& p) { return QString::fromStdWString(p.wstring()); }
QString interpreter(const std::filesystem::path& dir) {
    QFile file(path(dir/"python-path.txt"));
    if (file.open(QIODevice::ReadOnly))
        return QString::fromUtf8(file.readAll()).trimmed();
    return QStandardPaths::findExecutable("python");
}
} // namespace
bool IconTrialWorker::gameForeground() {
    DWORD id = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &id);
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);
    if (!handle) return false;
    wchar_t name[32768]; DWORD size = 32768;
    bool ok = QueryFullProcessImageNameW(handle,0,name,&size);
    CloseHandle(handle);
    return ok && QString::fromWCharArray(name,size).endsWith("\\TslGame.exe",Qt::CaseInsensitive);
}
bool iconTrialAvailable(const std::filesystem::path& d, IconMethod method) {
    if (!std::filesystem::is_regular_file(d/"worker.py") || interpreter(d).isEmpty()) return false;
    switch(method) {
    case IconMethod::Official: return std::filesystem::is_regular_file(d/"official/MK47.png");
    case IconMethod::Mobile: return std::filesystem::is_regular_file(d/"mobile.pt");
    case IconMethod::Parser: return std::filesystem::is_regular_file(d/"weapon_classifierv1.0.pth");
    case IconMethod::Hosted: return !qEnvironmentVariableIsEmpty("ROBOFLOW_API_KEY");
    default: return false;
    }
}
IconTrialWorker::~IconTrialWorker() { close(); }
void IconTrialWorker::close() {
    if (process_.state()!=QProcess::NotRunning) {
        process_.kill();
        process_.waitForFinished(1500);
    }
    active_=IconMethod::Template;
}
QByteArray IconTrialWorker::line(int timeout, const std::function<bool()>& cancelled) {
    QElapsedTimer timer;
    timer.start();
    while (!process_.canReadLine()) {
        if (cancelled()) return {};
        if (timer.elapsed()>=timeout || process_.state()==QProcess::NotRunning)
            throw std::runtime_error("Icon classifier stopped or timed out");
        process_.waitForReadyRead(30);
    }
    return process_.readLine().trimmed();
}
std::pair<std::string,double> IconTrialWorker::classify(const std::filesystem::path& dir,
    IconMethod method, const cv::Mat& frame,const std::function<bool()>& cancelled) {
    if (method==IconMethod::Hosted && !gameForeground()) return {};
    if (method!=active_) {
        close();
        QString backend;
        switch(method) {
        case IconMethod::Official: backend="official"; break;
        case IconMethod::Mobile: backend="mobile"; break;
        case IconMethod::Parser: backend="parser"; break;
        case IconMethod::Hosted: backend="hosted"; break;
        default: return {};
        }
        process_.setStandardErrorFile(QProcess::nullDevice());
        process_.start(interpreter(dir),{"-B","-u",path(dir/"worker.py"),backend});
        const bool ready = process_.waitForStarted(1000) && line(20000,cancelled) == "READY";
        if (cancelled()) return {};
        if (!ready)
            throw std::runtime_error("Cannot initialize icon classifier");
        active_=method;
        // Capture a fresh frame after loading the model.
        return {};
    }
    std::vector<uchar> png;
    if (!cv::imencode(".png",frame,png)) return {};
    const auto bytes=QByteArray::fromRawData(reinterpret_cast<const char*>(png.data()),static_cast<qsizetype>(png.size())).toBase64()+'\n';
    if (cancelled() || (method==IconMethod::Hosted && !gameForeground())) return {};
    if (process_.write(bytes)!=bytes.size()) throw std::runtime_error("Icon classifier input failed");
    const auto data=QJsonDocument::fromJson(line(method==IconMethod::Hosted ? 2500 : 1200,cancelled));
    if (cancelled()) return {};
    const auto arr=data.array();
    if(arr.size()!=2 || !arr[0].isString() || !arr[1].isDouble()) throw std::runtime_error("Invalid icon result");
    if (method==IconMethod::Hosted && !gameForeground()) return {};
    return {arr[0].toString().toStdString(),arr[1].toDouble()};
}
} // namespace pubg
