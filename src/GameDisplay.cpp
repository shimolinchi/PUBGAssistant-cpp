#include "GameDisplay.hpp"
#include "ui/Theme.hpp"
#include <algorithm>
#include <iostream>
#include <QDialog>
#include <QGuiApplication>
#include <QLabel>
#include <QPushButton>
#include <QScreen>
#include <QVBoxLayout>

namespace pubg {

namespace {

Json screenSnapshot() {
    Json screens = Json::array();
    for (QScreen* screen : QGuiApplication::screens()) {
        const QRect g = screen->geometry();
        const double dpr = screen->devicePixelRatio();
        screens.push_back(Json{
            {"name", screen->name().toStdString()},
            {"left", static_cast<int>(std::lround(g.left() * dpr))},
            {"top", static_cast<int>(std::lround(g.top() * dpr))},
            {"width", std::max(1, static_cast<int>(std::lround(g.width() * dpr)))},
            {"height", std::max(1, static_cast<int>(std::lround(g.height() * dpr)))},
        });
    }
    return screens;
}

bool sameScreenSnapshot(const Json& a, const Json& b) {
    return a == b;
}

RegionManager::DisplayInfo displayInfoFromScreen(QScreen* screen) {
    if (!screen) {
        return {};
    }
    const QRect g = screen->geometry();
    const double dpr = screen->devicePixelRatio();
    RegionManager::DisplayInfo display{
        static_cast<int>(std::lround(g.left() * dpr)),
        static_cast<int>(std::lround(g.top() * dpr)),
        std::max(1, static_cast<int>(std::lround(g.width() * dpr))),
        std::max(1, static_cast<int>(std::lround(g.height() * dpr))),
        g.left(),
        g.top(),
        g.width(),
        g.height(),
        dpr,
        screen->name().toStdString(),
    };

#ifdef _WIN32
    const std::wstring device_name = screen->name().toStdWString();
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (!device_name.empty() && EnumDisplaySettingsW(device_name.c_str(), ENUM_CURRENT_SETTINGS, &mode)) {
        display.left = mode.dmPosition.x;
        display.top = mode.dmPosition.y;
        display.width = std::max(1, static_cast<int>(mode.dmPelsWidth));
        display.height = std::max(1, static_cast<int>(mode.dmPelsHeight));
        if (g.width() > 0) {
            display.device_pixel_ratio = static_cast<double>(display.width) / static_cast<double>(g.width());
        }
    }
#endif

    return display;
}

} // namespace

RegionManager::DisplayInfo resolveGameDisplay(Config& config, const ResourcePaths& paths) {
    const QList<QScreen*> screens = QGuiApplication::screens();
    const Json current_snapshot = screenSnapshot();
    bool has_saved = false;
    bool changed = false;
    int selected_index = 0;
    config.read([&](const Json& data) {
        const auto dc = data.find("display_config");
        if (dc == data.end() || !dc->is_object()) {
            return;
        }
        const auto sel = dc->find("selected_screen");
        has_saved = sel != dc->end() && sel->is_object();
        if (has_saved) {
            selected_index = sel->value("index", 0);
            const auto sc = dc->find("screens");
            changed = sc == dc->end() || !sc->is_array() || !sameScreenSnapshot(*sc, current_snapshot);
        }
    });
    const bool need_choose = screens.size() > 1 && (!has_saved || changed);

    if (need_choose) {
        QDialog dialog;
        dialog.setWindowTitle(QStringLiteral("选择游戏显示器"));
        ui::applyThemedPopupWindow(&dialog, config);
        dialog.setModal(true);
        dialog.setFixedSize(320, 72 + screens.size() * 42);

        auto* layout = new QVBoxLayout(&dialog);
        layout->setContentsMargins(18, 42, 18, 16);
        layout->setSpacing(8);
        auto* label = new QLabel(changed ? QStringLiteral("检测到显示器配置变动，请选择你游戏使用的显示器")
                                         : QStringLiteral("请选择你游戏使用的显示器"),
                                 &dialog);
        label->setWordWrap(true);
        label->setAlignment(Qt::AlignCenter);
        layout->addWidget(label);

        for (int i = 0; i < screens.size(); ++i) {
            QScreen* screen = screens[i];
            const QRect g = screen->geometry();
            auto* button = new QPushButton(
                QStringLiteral("%1  %2x%3").arg(screen->name()).arg(g.width()).arg(g.height()), &dialog);
            button->setMinimumHeight(32);
            layout->addWidget(button);
            QObject::connect(button, &QPushButton::clicked, &dialog, [&dialog, &selected_index, i] {
                selected_index = i;
                dialog.accept();
            });
        }
        if (dialog.exec() != QDialog::Accepted) {
            selected_index = std::clamp(selected_index, 0, std::max(0, static_cast<int>(screens.size()) - 1));
        }
    }

    if (screens.empty()) {
        selected_index = 0;
    } else {
        selected_index = std::clamp(selected_index, 0, static_cast<int>(screens.size()) - 1);
    }
    QScreen* selected_screen = screens.empty() ? QGuiApplication::primaryScreen() : screens[selected_index];
    RegionManager::DisplayInfo display = displayInfoFromScreen(selected_screen);
    const auto [profile_width, profile_height] = paths.normalizeRegionResolution(display.width, display.height);
    if (profile_width != display.width || profile_height != display.height) {
        std::cerr << "[display] snapped detected resolution " << display.width << "x" << display.height
                  << " to region profile " << profile_width << "x" << profile_height << "\n";
        display.width = profile_width;
        display.height = profile_height;
        if (display.device_pixel_ratio > 0.0) {
            display.qt_width = std::max(1, static_cast<int>(std::lround(display.width / display.device_pixel_ratio)));
            display.qt_height = std::max(1, static_cast<int>(std::lround(display.height / display.device_pixel_ratio)));
        }
    }

    Json next_display = Json{
        {"screens", current_snapshot},
        {"selected_screen", Json{
            {"index", selected_index},
            {"name", display.name},
            {"left", display.left},
            {"top", display.top},
            {"width", display.width},
            {"height", display.height},
            {"qt_left", display.qt_left},
            {"qt_top", display.qt_top},
            {"qt_width", display.qt_width},
            {"qt_height", display.qt_height},
            {"device_pixel_ratio", display.device_pixel_ratio},
        }},
    };
    const bool already_saved = config.read([&](const Json& data) {
        const auto dc = data.find("display_config");
        return dc != data.end() && dc->is_object() && *dc == next_display;
    });
    if (!already_saved) {
        config.write([&](Json& data) {
            data["display_config"] = std::move(next_display);
        });
    }
    return display;
}

} // namespace pubg
