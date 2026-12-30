#pragma once

#include "FrameCapture.hpp"
#include "RegionLayout.hpp"
#include <QDialog>
#include <atomic>
#include <thread>

class QComboBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QTimer;

namespace pubg::ui {

class IconCollectionWindow final : public QDialog {
public:
    IconCollectionWindow(IRegionLayoutSource& regions, const QString& templatesDir,
                         QString outputDir, std::function<bool()> foreground,
                         QWidget* parent = nullptr, FrameCaptureFactory capture = {});
    ~IconCollectionWindow() override;
    void toggle();

private:
    void stop();
    void showState();
    IRegionLayoutSource& regions_;
    QString output_;
    std::function<bool()> foreground_;
    FrameCaptureFactory capture_;
    QComboBox* labels_;
    QSpinBox* frequency_;
    QPushButton* toggle_;
    QPushButton* destination_;
    QLabel* state_;
    QTimer* refresh_ = nullptr;
    QString session_;
    std::atomic_int count_{0};
    std::atomic_bool waiting_{false};
    unsigned generation_ = 0;
    std::jthread worker_;
};
} // namespace pubg::ui
