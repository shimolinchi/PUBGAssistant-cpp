#include "IconTrialWorker.hpp"
#include "ScopeExit.hpp"
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>
#include <windows.h>
#include <array>
#include <charconv>
#include <cmath>
#include <mutex>
#include <stdexcept>
namespace pubg {
namespace {
QString path(const std::filesystem::path& p) { return QString::fromStdWString(p.wstring()); }
bool isRegularFileNoThrow(const std::filesystem::path& p) noexcept {
    std::error_code ec;
    return std::filesystem::is_regular_file(p, ec) && !ec;
}
QString interpreter(const std::filesystem::path& dir) {
    QFile file(path(dir/"python-path.txt"));
    if (file.open(QIODevice::ReadOnly)) {
        const QString configured = QString::fromUtf8(file.readAll()).trimmed();
        if (!configured.isEmpty() &&
            isRegularFileNoThrow(std::filesystem::path(configured.toStdWString()))) {
            return configured;
        }
    }
    static std::once_flag once;
    static QString cached_system_python;
    std::call_once(once, [] { cached_system_python = QStandardPaths::findExecutable("python"); });
    return cached_system_python;
}
} // namespace
bool IconTrialWorker::gameForeground() {
    const HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD id = 0;
    GetWindowThreadProcessId(fg, &id);
    if (id == 0) return false;
    static std::mutex cache_mutex;
    static DWORD cached_pid = 0;
    static bool cached_is_game = false;
    static std::chrono::steady_clock::time_point cached_at{};
    const auto now = std::chrono::steady_clock::now();
    {
        std::lock_guard lock(cache_mutex);
        if (id == cached_pid && (cached_is_game || now - cached_at < std::chrono::seconds(2))) {
            return cached_is_game;
        }
    }
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);
    bool is_game = false;
    if (handle) {
        wchar_t name[1024];
        DWORD size = static_cast<DWORD>(std::size(name));
        const bool ok = QueryFullProcessImageNameW(handle, 0, name, &size);
        CloseHandle(handle);
        if (ok && size > 0) {
            const QStringView full(reinterpret_cast<const char16_t*>(name), static_cast<qsizetype>(size));
            const qsizetype slash = std::max(full.lastIndexOf(QLatin1Char('\\')), full.lastIndexOf(QLatin1Char('/')));
            const QStringView base = slash >= 0 ? full.mid(slash + 1) : full;
            is_game = base.compare(QLatin1StringView("TslGame.exe"), Qt::CaseInsensitive) == 0;
        }
    }
    {
        std::lock_guard lock(cache_mutex);
        cached_pid = id;
        cached_is_game = is_game;
        cached_at = now;
    }
    return is_game;
}
bool iconTrialAvailable(const std::filesystem::path& d, IconMethod method) {
    if (!isRegularFileNoThrow(d/"worker.py") || interpreter(d).isEmpty()) return false;
    switch(method) {
    case IconMethod::Official: return isRegularFileNoThrow(d/"official/MK47.png");
    case IconMethod::Mobile: return isRegularFileNoThrow(d/"mobile.pt");
    case IconMethod::Parser: return isRegularFileNoThrow(d/"weapon_classifierv1.0.pth");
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
    if (frame.empty() || frame.type() != CV_8UC3) return {};
    if (method==IconMethod::Hosted && !gameForeground()) return {};
    if (method!=active_) {
        close();
        const auto now = std::chrono::steady_clock::now();
        if (now < retry_not_before_) {
            return {};
        }
        QString backend;
        switch(method) {
        case IconMethod::Official: backend="official"; break;
        case IconMethod::Mobile: backend="mobile"; break;
        case IconMethod::Parser: backend="parser"; break;
        case IconMethod::Hosted: backend="hosted"; break;
        default: return {};
        }
        bool started_ok = false;
        ScopeExit cleanup_on_abort([&]() noexcept {
            if (!started_ok) {
                close();
            }
        });
        process_.setStandardErrorFile(QProcess::nullDevice());
        process_.start(interpreter(dir),{"-B","-u",path(dir/"worker.py"),backend});
        const bool started = process_.waitForStarted(2500);
        const QByteArray handshake = started ? line(20000, cancelled) : QByteArray{};
        if (cancelled()) {
            return {};
        }
        if (!started || handshake != "READY") {
            retry_not_before_ = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            throw std::runtime_error("Cannot initialize icon classifier");
        }
        retry_not_before_ = {};
        active_ = method;
        started_ok = true;
    }
    if (cancelled() || (method==IconMethod::Hosted && !gameForeground())) return {};
    const cv::Mat contiguous = frame.isContinuous() ? frame : frame.clone();
    std::array<char, 64> header_buf{'R', 'A', 'W', ' '};
    auto [p1, ec1] = std::to_chars(header_buf.data() + 4, header_buf.data() + header_buf.size() - 2, contiguous.cols);
    if (ec1 != std::errc{}) throw std::runtime_error("Icon header width overflow");
    *p1++ = ' ';
    auto [p2, ec2] = std::to_chars(p1, header_buf.data() + header_buf.size() - 1, contiguous.rows);
    if (ec2 != std::errc{}) throw std::runtime_error("Icon header height overflow");
    *p2++ = '\n';
    const qint64 header_len = static_cast<qint64>(p2 - header_buf.data());
    const qint64 payload_bytes = static_cast<qint64>(contiguous.total() * contiguous.elemSize());
    bool exchange_complete = false;
    ScopeExit close_on_desync([&]() noexcept {
        if (!exchange_complete) {
            close();
        }
    });
    if (process_.write(header_buf.data(), header_len) != header_len ||
        process_.write(reinterpret_cast<const char*>(contiguous.data), payload_bytes) != payload_bytes ||
        !process_.waitForBytesWritten(1000)) {
        throw std::runtime_error("Icon classifier input failed");
    }
    const auto reply = line(method==IconMethod::Hosted ? 2500 : 1200, cancelled);
    if (cancelled()) {
        // An in-flight reply remains in the pipe; close_on_desync resets the worker cleanly.
        return {};
    }
    const auto data = QJsonDocument::fromJson(reply);
    const auto arr = data.array();
    if (arr.size()!=2 || !arr[0].isString() || !arr[1].isDouble()) {
        throw std::runtime_error("Invalid icon result");
    }
    exchange_complete = true;
    if (method==IconMethod::Hosted && !gameForeground()) return {};
    return {arr[0].toString().toStdString(), arr[1].toDouble()};
}
} // namespace pubg
