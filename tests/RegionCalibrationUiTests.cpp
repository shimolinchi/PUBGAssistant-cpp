#include "ui/ScaleCalibrationWindow.hpp"
#include "ui/RegionCalibrationOverlay.hpp"
#include "ScreenCapture.hpp"
#include "ScopeExit.hpp"
#include <QApplication>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPushButton>
#include <opencv2/imgcodecs.hpp>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace { cv::Mat image; }
namespace pubg {
ScreenCapture::ScreenCapture()=default;
ScreenCapture::~ScreenCapture()=default;
cv::Mat ScreenCapture::grabBgr(const Rect&) const {return image.clone();}
bool OverlayWindow::createAt(const std::wstring&,int,int,int,int,bool,bool) {return false;}
}
namespace {
void require(bool ok,const char* message) {if(!ok) throw std::runtime_error(message);}
class FakeCalibrator final : public pubg::IRegionScaleCalibrator {
public:
    mutable int calls=0;
    bool fail=false;
    std::optional<pubg::ScaleCalibrationResult> calibrate(const pubg::ScaleCalibrationRequest&) const override {
        ++calls; if(fail) throw std::runtime_error("injected calibration failure");
        return pubg::ScaleCalibrationResult{{24,26},0.9};
    }
};
QPushButton* button(QWidget& window,const QString& text) {
    for(auto* item:window.findChildren<QPushButton*>()) if(item->text()==text) return item;
    throw std::runtime_error("calibration button missing");
}
}
int main(int argc,char** argv) {
    QApplication application(argc,argv);
    try {
        const auto parent=std::filesystem::weakly_canonical(std::filesystem::path(PUBG_TEST_SOURCE_DIR))/".tmp";
        const auto root=parent/("region-ui-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        require(root.parent_path()==parent,"unsafe fixture path");
        std::filesystem::create_directories(root/"config/regions");
        std::filesystem::create_directories(root/"assets/templates/weapons/M416");
        const pubg::ScopeExit cleanup([&]() noexcept {std::error_code ignored;std::filesystem::remove_all(root,ignored);});
        {std::ofstream output(root/"config/config.json");output<<"{}";}
        image=cv::Mat(16,16,CV_8UC3);cv::RNG random(123);random.fill(image,cv::RNG::UNIFORM,0,256);
        cv::imwrite((root/"assets/templates/weapons/M416/0.png").string(),image);
        pubg::Config config{pubg::ResourcePaths(root)};
        require(config.load() && !config.loadRegionProfile(1920,1080),"fixture load failed");
        pubg::RegionManager::DisplayInfo display;
        display.left=1920;display.top=-240;display.device_pixel_ratio=1.5;
        display.qt_left=1920;display.qt_top=-240;display.qt_width=1280;display.qt_height=720;
        pubg::RegionManager regions(config,display);
        require(regions.setRealRegion("weapon_region",{1935,-210,32,32}) &&
            regions.setTargetSize("weapon_region",{16,16}),"fixture calibration failed");
        auto algorithm=std::make_shared<FakeCalibrator>();
        pubg::ui::ScaleCalibrationWindow window(config,regions,nullptr,algorithm);
        int saved=0;QObject::connect(&window,&pubg::ui::ScaleCalibrationWindow::calibrationSaved,[&]{++saved;});
        const auto original=regions.layoutSnapshot();
        button(window,QStringLiteral("自动校准"))->click();
        require(algorithm->calls==1 && window.findChild<QLineEdit*>("regionWidth")->text()=="24" &&
            window.findChild<QLineEdit*>("regionHeight")->text()=="26" && regions.layoutSnapshot()==original,
            "injected calibration algorithm bypassed draft or was ignored");
        button(window,QStringLiteral("保存配置"))->click();
        require(saved==1 && regions.layoutSnapshot()->targetSize("weapon_region",{})==pubg::RegionSize{24,26},
            "saved calibration did not use the region service");
        algorithm->fail=true;
        const auto stable=regions.layoutSnapshot();
        button(window,QStringLiteral("自动校准"))->click();
        require(saved==1 && regions.layoutSnapshot()==stable,"failed calibration changed the active layout");
        window.show();application.processEvents();
        auto* preview=window.findChild<QLabel*>("regionTemplatePreview");
        require(preview && !preview->pixmap().isNull(),"template preview missing");
        window.close();window.show();application.processEvents();
        require(!preview->pixmap().isNull(),"reopened calibration lost its template preview");
        window.hide();
        auto* overlay=new pubg::ui::RegionCalibrationOverlay(regions,"manual_region",
            pubg::ui::RegionCalibrationOverlay::Mode::Region,false);
        bool changed=false;QObject::connect(overlay,&pubg::ui::RegionCalibrationOverlay::calibrationClosed,[&](bool value){changed=value;});
        QMouseEvent press(QEvent::MouseButtonPress,QPointF(10,20),QPointF(10,20),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease,QPointF(30,40),QPointF(30,40),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
        QApplication::sendEvent(overlay,&press);QApplication::sendEvent(overlay,&release);
        require(changed && regions.getRealRegion("manual_region")==pubg::Rect{1935,-210,31,31},
            "manual overlay applied wrong mixed-DPI origin or extra pixel");
        QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);

        // Verify force_square left-by-1px drag preview and saved rectangle agree (dx = -1 < 0 must extend left, not flip right).
        auto* sq_overlay=new pubg::ui::RegionCalibrationOverlay(regions,"square_region",
            pubg::ui::RegionCalibrationOverlay::Mode::Region,true);
        bool sq_changed=false;QObject::connect(sq_overlay,&pubg::ui::RegionCalibrationOverlay::calibrationClosed,[&](bool value){sq_changed=value;});
        QMouseEvent sq_press(QEvent::MouseButtonPress,QPointF(50,20),QPointF(50,20),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
        QMouseEvent sq_move(QEvent::MouseMove,QPointF(49,40),QPointF(49,40),Qt::NoButton,Qt::LeftButton,Qt::NoModifier);
        QMouseEvent sq_release(QEvent::MouseButtonRelease,QPointF(49,40),QPointF(49,40),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
        QApplication::sendEvent(sq_overlay,&sq_press);
        QApplication::sendEvent(sq_overlay,&sq_move);
        (void)sq_overlay->grab();
        QApplication::sendEvent(sq_overlay,&sq_release);
        require(sq_changed && regions.getRealRegion("square_region")==pubg::Rect{1965,-210,31,31},
            "force_square left-drag flipped sign or mismatched physical rectangle");
        QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
        std::cout<<"Calibration UI strategy injection, draft/save/failure, reopen and mixed-DPI drag passed\n";
        return 0;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';return 1;}
}
