#include "WeaponIconModel.hpp"
#include "WeaponDetector.hpp"
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
struct Layout final : pubg::IRegionLayoutSource {
    std::shared_ptr<pubg::RegionLayout> layout = std::make_shared<pubg::RegionLayout>();
    std::shared_ptr<const pubg::RegionLayout> layoutSnapshot() const override { return layout; }
};
struct Capture final : pubg::IFrameCapture {
    explicit Capture(cv::Mat image) : image(std::move(image)) {}
    cv::Mat grabBgr(const pubg::Rect&) const override { return image.clone(); }
    cv::Mat image;
};
template<class F> bool waitUntil(F condition) {
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!condition() && std::chrono::steady_clock::now() < limit)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return condition();
}
}

int main(int argc, char** argv) {
    try {
        require(argc == 2 || argc == 3 || argc == 4, "assets path missing");
        const std::filesystem::path assets = argv[1];
        const auto model = pubg::WeaponIconModel::load(assets / "models/weapon_icons.xml.gz");
        require(model.has_value(), "packaged classifier failed to load");
        if (argc == 4) {
            const auto crop = cv::imread(argv[2]);
            require(!crop.empty(), "cannot decode trial crop");
            Layout source;
            source.layout->regions["weapon_region"] = {0,0,crop.cols,crop.rows};
            pubg::WeaponDetector detector(assets / "templates",source,10,.55,
                [&] {return std::make_unique<Capture>(crop);});
            const auto method = std::string(argv[3]) == "mobile" ? pubg::IconMethod::Mobile : pubg::IconMethod::Official;
            require(detector.available(method), "trial unavailable");
            detector.selectMethod(method);
            detector.updatePrimaryWeapons("MK47","AKM");
            detector.setEnabled(true);
            const auto deadline = std::chrono::steady_clock::now()+std::chrono::seconds(22);
            while (detector.currentWeapon().first.empty() && std::chrono::steady_clock::now()<deadline)
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            const auto actual = detector.currentWeapon();
            detector.setEnabled(false);
            std::cout << argv[3] << " host result=" << actual.first << " score=" << actual.second << '\n';
            require(actual.first=="MK47","worker did not publish MK47 through host");
            return 0;
        }
        if (argc == 3) {
            const auto crop = cv::imread(argv[2]);
            require(!crop.empty(), "cannot decode HUD crop");
            const auto [label, score] = model->classify(crop);
            std::cout << crop.cols << "x" << crop.rows << " prediction=" << (label.empty() ? "unknown" : label)
                      << " score=" << score << '\n';
            return 0;
        }
        require(!pubg::WeaponIconModel::load(assets / "missing-model.xml.gz"), "missing model loaded");
        const auto root = assets / "templates/weapons";
        int passed = 0, total = 0;
        for (const auto& file : std::filesystem::recursive_directory_iterator(root)) {
            if (file.path().extension() != ".png") continue;
            const auto image = cv::imread(file.path().string());
            require(!image.empty(), "unreadable reference");
            if (model->classify(image).first == file.path().parent_path().filename().string()) ++passed;
            ++total;
        }
        std::cout << "Native clean reference recognition " << passed << "/" << total << '\n';
        require(total > 0 && passed == total, "a clean weapon reference regressed");
        for (const int value : {0, 110, 255}) {
            require(model->classify(cv::Mat(50,160,CV_8UC3,cv::Scalar::all(value))).first.empty(), "blank HUD falsely accepted");
        }
        auto crop = cv::imread((root / "MK47/0.png").string());
        cv::resize(crop, crop, {112,35}, 0, 0, cv::INTER_AREA);
        Layout source;
        source.layout->regions["weapon_region"] = {0,0,crop.cols,crop.rows};
        source.layout->target_sizes["weapon_region"] = {160,50};
        pubg::WeaponDetector detector(assets / "templates", source, 30, .55,
                                      [&] { return std::make_unique<Capture>(crop); });
        require(detector.hasIconModel(), "detector cannot select the shipped model");
        detector.useIconModel(true);
        detector.updatePrimaryWeapons("MK47", {});
        require(detector.setEnabled(true), "detector did not start");
        require(waitUntil([&] { return detector.currentWeapon().first == "MK47"; }), "scaled MK47 not reported");
        detector.updatePrimaryWeapons("M416", {});
        require(waitUntil([&] { return detector.currentWeapon().first.empty(); }), "model bypassed loadout");
        detector.useIconModel(false);
        detector.updatePrimaryWeapons("MK47", {});
        require(waitUntil([&] { return detector.currentWeapon().first == "MK47"; }), "template rollback failed");
        detector.setEnabled(false);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
