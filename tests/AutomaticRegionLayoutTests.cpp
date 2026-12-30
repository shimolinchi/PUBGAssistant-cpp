#include "AutomaticRegionLayout.hpp"
#if defined(CV_VERSION) || defined(_WINDOWS_)
#error Automatic layout core must not depend on capture, GUI or JSON
#endif
#include "AutomaticRegionProfile.hpp"
#include "RegionManager.hpp"
#include "ScopeExit.hpp"
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace pubg { bool OverlayWindow::createAt(const std::wstring&, int, int, int, int, bool, bool) { return false; } }
namespace {
void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
std::string bytes(const std::filesystem::path& path) { std::ifstream in(path, std::ios::binary); return {std::istreambuf_iterator<char>(in), {}}; }
void write(const std::filesystem::path& path, const pubg::Json& document) { std::ofstream out(path); out << document.dump(4); }
}
int main(int argc, char** argv) {
    try {
        using namespace pubg;
        require(argc == 2, "source directory required");
        const RegionGeometry hd{{0,0,1920,1080},1,1};
        const RegionGeometry uhd{{0,0,3840,2160},1,1};
        const auto predicted = referenceEquipmentLayout(hd);
        const std::pair<const char*, Rect> holdout[]{
            {"weapon1_number_region",{1333,94,31,31}}, {"weapon2_number_region",{1333,320,31,31}},
            {"weapon1_name_region",{1364,94,81,31}}, {"weapon2_name_region",{1364,320,81,31}},
            {"weapon1_scope_region",{1606,115,48,48}}, {"weapon2_scope_region",{1606,341,48,48}},
            {"weapon1_muzzle_region",{1334,237,48,48}}, {"weapon2_muzzle_region",{1334,463,48,48}},
            {"weapon1_grip_region",{1436,237,48,48}}, {"weapon2_grip_region",{1436,463,48,48}},
            {"weapon1_stock_region",{1758,237,48,48}}, {"weapon2_stock_region",{1758,463,48,48}},
            {"stance_region",{700,970,50,55}}};
        for (const auto& [name, box] : holdout) require(predicted.region(name) == box, "1080p held-out coordinate regression");

        AutomaticRegionLayoutOptions options;
        options.reference_geometry = uhd;
        options.user_reference = referenceEquipmentLayout(uhd);
        options.user_reference.regions["weapon1_name_region"] = {2738,185,353,74};
        options.user_reference.regions["minimap_region"] = {2858,1184,917,917};
        options.user_reference.regions["largemap_region"] = {840,0,2160,2160};
        options.user_reference.regions["weapon_region"] = {1737,1845,362,139};
        options.user_reference.regions["scope_top_edge_8x_region"] = {1874,143,93,179};
        options.user_reference.scales["largemap_1km_px"] = 1080;
        options.user_reference.target_sizes["weapon1_name_region"] = {177,37};
        const auto same = automaticRegionLayout(options, uhd);
        for (const auto& [name, region] : options.user_reference.regions) require(same.region(name) == region, "same-display user crop changed");
        const auto other = automaticRegionLayout(options, {{-1920,-100,1920,1080},1.5,1.5});
        require(other.region("minimap_region") == Rect{-491,492,459,459}, "bottom-right anchor or monitor origin incorrect");
        require(other.targetSize("weapon1_name_region",{}) == RegionSize{177,37}, "template dimensions were screen-scaled");
        require(other.scales.at("largemap_1km_px") == 540, "map scale migration incorrect");
        require(automaticRegionLayout(options, uhd).regions == same.regions, "scaling accumulated into reference");
        options.preserve_user_corrections = false;
        require(automaticRegionLayout(options,hd).region("weapon1_name_region") == predicted.region("weapon1_name_region"), "standard model policy cannot be selected independently");
        require(automaticRegionLayout(options,hd).region("minimap_region").has_value(), "non-open-source user region lost");
        for (const auto dimensions : {Rect{0,0,2560,1440}, Rect{-2560,0,2560,1600},Rect{200,100,3440,1440}}) {
            const auto result = automaticRegionLayout(options,{dimensions,1,1});
            std::string error;
            require(validateLayout(result,{dimensions,1,1},error), "generated layout invalid at tested aspect ratio");
        }
        bool rejected = false;
        try { (void)automaticRegionLayout(options,{{0,0,1,10000},1,1}); } catch (const std::invalid_argument&) { rejected=true; }
        require(rejected,"out-of-screen generated geometry was published");

        const auto root = std::filesystem::path(argv[1]);
        auto profile = Json::parse(bytes(root/"config/automatic_region_layout.json"));
        profile["reference_profile"]["region_scaling_settings"]["weapon1_name_region"]["width"]=177.8;
        const auto reference = profile["reference_profile"];
        const auto directory = root/".tmp"/("automatic-layout-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        require(directory.parent_path() == root/".tmp", "invalid fixture root");
        std::filesystem::create_directories(directory/"config/regions");
        const ScopeExit cleanup([&]() noexcept { std::error_code ignored; std::filesystem::remove_all(directory,ignored); });
        write(directory/"config/config.json",Json::object());
        const auto manualFile=directory/"config/regions/3840_2160.json";
        auto manual=reference;
        manual["real_regions"]["weapon1_name_region"]["left"]=2700;
        write(manualFile,manual);
        const auto manualBytes=bytes(manualFile);
        const auto autoFile=directory/"config/automatic_region_layout.json";
        write(autoFile,profile);
        Config config{ResourcePaths(directory)};
        require(config.load() && config.loadRegionProfile(3840,2160),"fixture configuration failed");
        RegionManager::DisplayInfo display; display.width=3840;display.height=2160;
        RegionManager manager(config,display);
        std::string error;
        const bool installed = installAutomaticRegionProfile(manager,autoFile,error);
        if (!installed) throw std::runtime_error("automatic profile installation failed: " + error);
        require(manager.automaticLayoutEnabled(),"automatic mode not activated");
        const auto initial=manager.layoutSnapshot();
        require(initial->targetSize("weapon1_name_region",{}).width==177,"legacy fractional template size changed rounding semantics");
        for(const auto&[name,box]:reference["real_regions"].items()) {
            const int x=box["left"],y=box["top"],w=box["width"],h=box["height"];
            require(initial->region(name) == Rect{x,y,std::min(w,3840-x),std::min(h,2160-y)},"latest saved region changed outside clipped screen edge");
        }
        require(Json::parse(bytes(autoFile))["reference_profile"]==reference,"migration rewrote raw saved calibration");
        auto invalid_manual = manual;
        invalid_manual["region_layout_schema_version"] = 99;
        write(manualFile, invalid_manual);
        require(config.loadSelectedRegionProfile(3840,2160), "cannot load malformed-manual fixture");
        require(manager.layoutSnapshot()->error.empty() && manager.getRealRegion("weapon1_name_region"),
                "independent automatic layout was blocked by an unused manual profile");
        require(manager.setAutomaticLayoutEnabled(false,error) && !manager.layoutSnapshot()->error.empty(),
                "manual profile error was silently ignored in manual mode");
        require(manager.setAutomaticLayoutEnabled(true,error), "automatic recovery from bad manual profile failed");
        write(manualFile, manual);
        require(config.loadSelectedRegionProfile(3840,2160), "manual fixture restore failed");
        require(!manager.setRealRegion("weapon1_name_region",{2701,185,353,74},&error),"manual save affected automatic mode");
        require(manager.setAutomaticLayoutEnabled(false,error),"cannot return to manual mode");
        require(manager.getRealRegion("weapon1_name_region")->left==2700,"manual mode did not restore original profile");
        require(bytes(manualFile)==manualBytes,"mode switch changed manual calibration bytes");
        require(manager.setAutomaticLayoutEnabled(true,error),"cannot re-enable automatic mode");
        require(initial->region("weapon1_name_region")->left==reference["real_regions"]["weapon1_name_region"]["left"],"old snapshot mutated");
        require(manager.setAutomaticLayoutEnabled(false,error),"manual race fixture failed");
        require(!manager.calibrate([&](auto layout,const auto&) {
            std::string modeError;
            require(manager.setAutomaticLayoutEnabled(true,modeError),"mode change during proposal failed");
            layout.regions["weapon1_name_region"].left=2701;
            return layout;
        },error) && bytes(manualFile)==manualBytes,"mode changed during proposal but stale manual save committed");
        std::atomic_bool coherent{true};
        const int automaticLeft=reference["real_regions"]["weapon1_name_region"]["left"];
        std::jthread reader([&](std::stop_token stop) {
            while(!stop.stop_requested()) {
                const auto snapshot=manager.layoutSnapshot();
                const auto box=snapshot->region("weapon1_name_region");
                if(!box || (box->left!=2700 && box->left!=automaticLeft)) coherent=false;
            }
        });
        for(int i=0;i<20;++i) {
            require(manager.setAutomaticLayoutEnabled(false,error),"manual transition failed during stress");
            require(manager.setAutomaticLayoutEnabled(true,error),"automatic transition failed during stress");
        }
        reader.request_stop();reader.join();
        require(coherent,"mode transitions published an incomplete snapshot");
        const auto cached=manager.layoutSnapshot();
        const auto start=std::chrono::steady_clock::now();
        for(int i=0;i<20000;++i) require(manager.layoutSnapshot()==cached,"automatic generation entered per-frame hot path");
        std::cout<<"20000 cached reads ms="<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()<<'\n';
        auto external=Json::parse(bytes(autoFile));external["external_note"]="keep";write(autoFile,external);
        require(!manager.setAutomaticLayoutEnabled(false,error) && manager.layoutSnapshot()==cached,"external edit was overwritten or applied after failed save");
        require(bytes(manualFile)==manualBytes,"automatic profile save touched manual calibration");
        external["schema_version"]=99;write(autoFile,external);
        require(!installAutomaticRegionProfile(manager,autoFile,error),"unsupported profile version silently accepted");
        external["schema_version"]=1;
        external["reference_profile"]["real_regions"]["largemap_region"]["height"]=2165;
        write(autoFile,external);
        require(!installAutomaticRegionProfile(manager,autoFile,error),"large reference overscan was silently clipped");
        std::cout<<"1080p holdout, user migration, physical anchors, mode isolation, external conflicts and cached reads passed\n";
        return 0;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';return 1;}
}
