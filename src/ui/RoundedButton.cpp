#include "ui/RoundedButton.hpp"

#include <QPainter>

namespace pubg::ui {

namespace {
QColor g_normal("#FFFFFF");
QColor g_hover("#F4F7FB");
QColor g_pressed("#D7DEE8");
QColor g_active("#E8EEF6");
QColor g_border("#FFFFFF");
QColor g_text("#111827");
} // namespace

RoundedButton::RoundedButton(const QString& text, QWidget* parent) : QPushButton(text, parent) {
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover, true);
    setFlat(true);
    setStyleSheet(QStringLiteral("QPushButton{background:transparent;border:0;}"));
    updateCachedFonts();
    refresh();
}

void RoundedButton::setThemeColors(const QString& normal, const QString& hover, const QString& pressed,
                                   const QString& active, const QString& border, const QString& text) {
    g_normal = QColor(normal);
    g_hover = QColor(hover);
    g_pressed = QColor(pressed);
    g_active = QColor(active);
    g_border = QColor(border);
    g_text = QColor(text);
}

void RoundedButton::configure(int width, int height, int radius, int pixel_font_size) {
    resize(width, height);
    radius_ = radius;
    if (pixel_font_size_ != pixel_font_size) {
        pixel_font_size_ = pixel_font_size;
        updateCachedFonts();
    }
    refresh();
}

void RoundedButton::setToggleMode(bool toggle) {
    if (toggle_mode_ == toggle) return;
    toggle_mode_ = toggle;
    refresh();
}

void RoundedButton::setActive(bool active) {
    if (active_ == active) return;
    active_ = active;
    refresh();
}

void RoundedButton::setWarning(bool warning) {
    if (warning_ == warning) return;
    warning_ = warning;
    update();
}

void RoundedButton::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && rect().contains(event->pos())) {
        pressed_ = true;
        update();
    }
    QPushButton::mousePressEvent(event);
}

void RoundedButton::mouseReleaseEvent(QMouseEvent* event) {
    const bool inside = rect().contains(event->pos());
    if (toggle_mode_ && inside && event->button() == Qt::LeftButton) {
        active_ = !active_;
    }
    pressed_ = false;
    update();
    QPushButton::mouseReleaseEvent(event);
}

void RoundedButton::enterEvent(QEnterEvent* event) {
    hovered_ = true;
    update();
    QPushButton::enterEvent(event);
}

void RoundedButton::leaveEvent(QEvent* event) {
    hovered_ = false;
    pressed_ = false;
    update();
    QPushButton::leaveEvent(event);
}

void RoundedButton::paintEvent(QPaintEvent*) {
    QColor bg = g_normal;
    if (pressed_) {
        bg = g_pressed;
    } else if (active_) {
        bg = g_active;
    } else if (hovered_) {
        bg = g_hover;
    }

    static const QColor kWarningRed(0xEF, 0x44, 0x44);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(warning_ ? kWarningRed : g_border, warning_ ? 2 : 1));
    painter.setBrush(bg);
    const QRectF box = rect().adjusted(0.5, 0.5, -0.5, -0.5);
    painter.drawRoundedRect(box, radius_, radius_);

    painter.setFont(font_);
    painter.setPen(g_text);
    painter.drawText(rect(), Qt::AlignCenter, text());
    if (warning_) {
        painter.setFont(warn_font_);
        painter.setPen(kWarningRed);
        painter.drawText(rect().adjusted(0, 0, -8, 0), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("!"));
    }
}

void RoundedButton::updateCachedFonts() {
    static const QFont base_font(QStringLiteral("Microsoft YaHei"));
    font_ = base_font;
    font_.setPixelSize(std::max(1, pixel_font_size_));
    font_.setWeight(QFont::Bold);
    warn_font_ = base_font;
    warn_font_.setPixelSize(std::max(10, pixel_font_size_ - 1));
    warn_font_.setWeight(QFont::Black);
}

void RoundedButton::refresh() {
    update();
}

} // namespace pubg::ui
