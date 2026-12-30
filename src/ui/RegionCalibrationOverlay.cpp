#include "ui/RegionCalibrationOverlay.hpp"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QCursor>
#include <QGuiApplication>
#include <QScreen>
#include <QMessageBox>
#include <cmath>

namespace pubg::ui {

RegionCalibrationOverlay::RegionCalibrationOverlay(RegionManager& regions, QString target_name, Mode mode, bool force_square, QWidget* parent)
    : QWidget(parent), regions_(regions), target_name_(std::move(target_name)), mode_(mode), force_square_(force_square) {
    setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setWindowOpacity(0.99);
    setCursor(Qt::CrossCursor);
    const QRect target(regions_.qtScreenLeft(), regions_.qtScreenTop(), regions_.qtScreenWidth(), regions_.qtScreenHeight());
    setGeometry(target);
    if (QScreen* screen = QGuiApplication::screenAt(target.center())) {
        setScreen(screen);
    } else if (QScreen* primary = QGuiApplication::primaryScreen()) {
        setScreen(primary);
    }
}

void RegionCalibrationOverlay::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(0, 0, 0, 3));
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setPen(QPen(mode_ == Mode::Scale ? QColor("#10B981") : QColor("#2563EB"), 1));
    if (!dragging_ && start_.isNull() && current_.isNull()) return;
    if (mode_ == Mode::Scale) {
        p.drawLine(start_, current_);
    } else {
        QRect r(start_, current_);
        if (force_square_) {
            int side = std::max(std::abs(r.width()), std::abs(r.height()));
            r = QRect(start_, QPoint(start_.x() + (r.width() >= 0 ? side : -side), start_.y() + (r.height() >= 0 ? side : -side)));
        }
        p.drawRect(r.normalized());
    }
}

void RegionCalibrationOverlay::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::RightButton) {
        emit calibrationClosed(false);
        close();
        deleteLater();
        return;
    }
    if (event->button() != Qt::LeftButton) return;
    dragging_ = true;
    start_ = current_ = event->pos();
    update();
}

void RegionCalibrationOverlay::mouseMoveEvent(QMouseEvent* event) {
    if (!dragging_) return;
    current_ = event->pos();
    update();
}

void RegionCalibrationOverlay::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || !dragging_) return;
    current_ = event->pos();
    dragging_ = false;
    if ((current_ - start_).manhattanLength() < 3) {
        emit calibrationClosed(false);
        close();
        deleteLater();
        return;
    }
    std::string error;
    bool saved = false;
    try {
        if (mode_ == Mode::Scale) {
            const QPoint first = toPhysical(start_);
            const QPoint last = toPhysical(current_);
            saved = regions_.setRealScale(target_name_.toStdString(),
                std::hypot(last.x() - first.x(), last.y() - first.y()), &error);
        } else {
            const Rect box = regionCalibrationRectangle({start_.x(), start_.y()},
                {current_.x(), current_.y()}, force_square_, regions_.geometry());
            saved = regions_.setRealRegion(target_name_.toStdString(), box, &error);
        }
    } catch (const std::exception& exception) {
        error = exception.what();
        saved = false;
    }
    if (!saved) {
        QMessageBox::warning(this, QStringLiteral("校准保存失败"), QString::fromStdString(error));
        return;
    }
    emit calibrationClosed(true);
    close();
    deleteLater();
}

void RegionCalibrationOverlay::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        emit calibrationClosed(false);
        close();
        deleteLater();
    }
}

QPoint RegionCalibrationOverlay::toPhysical(const QPoint& point) const {
    const auto physical = regionPhysicalPoint({point.x(), point.y()}, regions_.geometry());
    return {physical.x, physical.y};
}

} // namespace pubg::ui
