#include "ui/IconCollectionWindow.hpp"
#include "IconScreenCapture.hpp"
#include "StopWait.hpp"
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <opencv2/imgcodecs.hpp>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSpinBox>
#include <QTimer>
#include <QUuid>

namespace pubg::ui {
IconCollectionWindow::IconCollectionWindow(IRegionLayoutSource& regions, const QString& templatesDir,
        QString outputDir, std::function<bool()> foreground, QWidget* parent, FrameCaptureFactory capture)
    : QDialog(parent), regions_(regions), output_(std::move(outputDir)), foreground_(std::move(foreground)),
      capture_(capture ? std::move(capture) : makeIconScreenCapture) {
    setWindowTitle(tr("武器图标采集"));
    setAttribute(Qt::WA_DeleteOnClose);
    auto* form = new QFormLayout(this);
    labels_ = new QComboBox(this);
    labels_->setEditable(true);
    labels_->setInsertPolicy(QComboBox::NoInsert);
    labels_->addItems(QDir(templatesDir).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name));
    labels_->addItem("Empty");
    labels_->setCurrentIndex(-1);
    labels_->lineEdit()->setPlaceholderText(tr("选择枪名，或输入新类别"));
    labels_->setToolTip(tr("空手或没有图标时选择 Empty"));
    form->addRow(tr("武器类别"), labels_);
    frequency_ = new QSpinBox(this);
    frequency_->setRange(1, 10);
    frequency_->setValue(2);
    frequency_->setSuffix(tr(" 张/秒"));
    form->addRow(tr("采集频率"), frequency_);
    destination_ = new QPushButton(QDir::toNativeSeparators(output_), this);
    connect(destination_, &QPushButton::clicked, this, [this] {
        const auto chosen = QFileDialog::getExistingDirectory(this, tr("选择数据集目录"), output_);
        if (chosen.isEmpty()) return;
        output_ = chosen;
        destination_->setText(QDir::toNativeSeparators(output_));
    });
    form->addRow(tr("保存目录"), destination_);
    toggle_ = new QPushButton(tr("开始采集"), this);
    toggle_->setAutoDefault(false);
    form->addRow(toggle_, new QLabel(tr("Ctrl+Alt+G 开始 / 停止"), this));
    state_ = new QLabel(tr("请选择当前手持武器"), this);
    state_->setWordWrap(true);
    form->addRow(state_);
    connect(toggle_, &QPushButton::clicked, this, &IconCollectionWindow::toggle);
    refresh_ = new QTimer(this);
    refresh_->setInterval(250);
    connect(refresh_, &QTimer::timeout, this, [this] { if (worker_.joinable()) showState(); });
}

IconCollectionWindow::~IconCollectionWindow() { stop(); }

void IconCollectionWindow::stop() {
    if (refresh_) refresh_->stop();
    if (!worker_.joinable()) return;
    ++generation_;
    worker_.request_stop();
    worker_.join();
    labels_->setEnabled(true);
    frequency_->setEnabled(true);
    destination_->setEnabled(true);
    toggle_->setText(tr("开始采集"));
    showState();
}

void IconCollectionWindow::showState() {
    const auto mode = !worker_.joinable() ? tr("已停止") :
                      waiting_.load() ? tr("等待游戏回到前台") : tr("采集中");
    state_->setText(tr("%1 · 本组 %2 张\n%3").arg(mode).arg(count_.load()).arg(QDir::toNativeSeparators(session_)));
}

void IconCollectionWindow::toggle() {
    if (worker_.joinable()) { stop(); return; }
    QString label = labels_->currentText().trimmed();
    const int known = labels_->findText(label, Qt::MatchFixedString);
    if (known >= 0) label = labels_->itemText(known);
    static const QRegularExpression valid("^[A-Za-z0-9][A-Za-z0-9_-]{0,63}$");
    static const QRegularExpression reserved("^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])$", QRegularExpression::CaseInsensitiveOption);
    if (!valid.match(label).hasMatch() || reserved.match(label).hasMatch()) {
        state_->setText(tr("请选择枪名，或用英文、数字、短横线和下划线填写类别。"));
        return;
    }
    if (!regions_.layoutSnapshot()->region("weapon_region")) {
        state_->setText(tr("当前分辨率缺少武器图标区域，请先在系统设置中检查区域框。"));
        return;
    }
    const auto group = QDateTime::currentDateTimeUtc().toString("yyyyMMdd-HHmmss-zzz") + "-" +
                       QUuid::createUuid().toString(QUuid::WithoutBraces);
    session_ = QDir(output_).filePath(label + "/" + group);
    if (!QDir().mkpath(session_)) {
        state_->setText(tr("无法创建采集目录：%1").arg(session_));
        return;
    }
    count_ = 0;
    waiting_ = true;
    const unsigned generation = ++generation_;
    const auto interval = std::chrono::milliseconds(1000 / frequency_->value());
    worker_ = std::jthread([this, generation, interval, dir = QDir(session_)](std::stop_token stopToken) {
        QString error;
        try {
            auto capture = capture_();
            if (!capture) throw std::runtime_error("Capture unavailable");
            std::vector<uchar> png;
            while (!stopToken.stop_requested()) {
                const auto next = std::chrono::steady_clock::now() + interval;
                waiting_ = !foreground_ || !foreground_();
                if (!waiting_.load()) {
                    const auto layout = regions_.layoutSnapshot();
                    const auto rect = layout->region("weapon_region");
                    if (!rect) { error = tr("武器图标区域不可用"); break; }
                    const cv::Mat bgr = capture->grabBgr(*rect);
                    if (foreground_() && layout == regions_.layoutSnapshot() && !stopToken.stop_requested()) {
                        if (bgr.type() != CV_8UC3 || bgr.cols != rect->width || bgr.rows != rect->height) {
                            error = tr("截图失败或尺寸与武器图标区域不符"); break;
                        }
                        png.clear();
                        if (!cv::imencode(".png", bgr, png)) { error = tr("PNG 编码失败"); break; }
                        QSaveFile file(dir.filePath(QString("%1.png").arg(count_.load() + 1, 7, 10, QChar('0'))));
                        const auto size = static_cast<qint64>(png.size());
                        if (!file.open(QIODevice::WriteOnly) ||
                            file.write(reinterpret_cast<const char*>(png.data()), size) != size || !file.commit()) {
                            error = tr("保存 PNG 失败：%1").arg(file.errorString()); break;
                        }
                        ++count_;
                    }
                }
                if (!stopWait(stopToken, next - std::chrono::steady_clock::now())) break;
            }
        } catch (const std::exception& failure) { error = QString::fromUtf8(failure.what()); }
        if (!error.isEmpty()) QMetaObject::invokeMethod(this, [this, generation, error] {
            if (generation != generation_) return;
            stop();
            state_->setText(state_->text() + "\n" + error);
        }, Qt::QueuedConnection);
    });
    toggle_->setText(tr("停止采集"));
    labels_->setEnabled(false);
    frequency_->setEnabled(false);
    destination_->setEnabled(false);
    if (refresh_) refresh_->start();
    showState();
}
} // namespace pubg::ui
