#include "RegionManager.hpp"
#include "ScopeExit.hpp"
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <algorithm>
#include <vector>

namespace pubg {
bool OverlayWindow::createAt(const std::wstring&, int, int, int, int, bool, bool) { return false; }
}
namespace {
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
std::string read(const std::filesystem::path& path) {
    std::ifstream input(path); return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
void write(const std::filesystem::path& path, const pubg::Json& document) {
    std::ofstream output(path); output << document.dump(4);
}
}
int main(int argc, char** argv) {
    try {
        require(argc == 2, "source root required");
        const auto parent = std::filesystem::weakly_canonical(std::filesystem::path(argv[1])) / ".tmp";
        const auto root = parent / ("region-module-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        require(root.parent_path() == parent, "invalid fixture root");
        std::filesystem::create_directories(root / "config/regions");
        const pubg::ScopeExit cleanup([&]() noexcept { std::error_code ignored; std::filesystem::remove_all(root, ignored); });
        for (const auto& source : std::filesystem::directory_iterator(std::filesystem::path(argv[1])/"config/regions")) {
            if (source.path().extension()!=".json") continue;
            const auto name=source.path().stem().string();
            const auto separator=name.find('_');
            require(separator!=std::string::npos,"unexpected profile name");
            const int width=std::stoi(name.substr(0,separator)),height=std::stoi(name.substr(separator+1));
            const auto fixture=root/name;
            std::filesystem::create_directories(fixture/"config/regions");
            write(fixture/"config/config.json",pubg::Json::object());
            const auto target=fixture/"config/regions"/source.path().filename();
            std::filesystem::copy_file(source.path(),target);
            const auto bytes=read(target);
            const auto legacy=pubg::Json::parse(bytes);
            pubg::Config actual{pubg::ResourcePaths(fixture)};
            require(actual.load() && actual.loadRegionProfile(width,height),"checked-in profile failed to load");
            pubg::RegionManager::DisplayInfo geometry;geometry.width=width;geometry.height=height;
            pubg::RegionManager compatibility(actual,geometry);
            const auto snapshot=compatibility.layoutSnapshot();
            require(snapshot->error.empty(),"checked-in profile became invalid");
            for(const auto&[key,value]:legacy["real_regions"].items()) {
                const pubg::Rect expected{static_cast<int>(std::round(value.value("left",0.0))),
                    static_cast<int>(std::round(value.value("top",0.0))),static_cast<int>(std::round(value.value("width",0.0))),
                    static_cast<int>(std::round(value.value("height",0.0)))};
                require(snapshot->region(key)==expected,"checked-in region changed during migration");
            }
            require(read(target)==bytes,"loading a checked-in profile changed its bytes");
        }
        write(root / "config/config.json", pubg::Json::object());
        const auto file = root / "config/regions/1920_1080.json";
        pubg::Json document{
            {"user_notes", "keep"}, {"custom_number", 0.123456789012345},
            {"real_regions", {{"weapon_region", {{"left",1950.25},{"top",-210.5},{"width",320},{"height",100},{"tag",42}}},
                              {"crosshair_region", {{"left",2000},{"top",-100},{"width",50},{"height",50}}}}},
            {"real_scales", {{"largemap_1km_px",540.125}}},
            {"region_scaling_settings", {{"weapon_region",{{"width",160.8},{"height",50},{"custom",7}}}}}
        };
        write(file, document);
        const auto original = read(file);
        pubg::Config config{pubg::ResourcePaths(root)};
        require(config.load() && config.loadRegionProfile(1920,1080), "legacy calibration failed to load");
        pubg::RegionManager::DisplayInfo display;
        display.left=1920; display.top=-240; display.device_pixel_ratio=1.5;
        pubg::RegionManager manager(config, display);
        const auto first = manager.layoutSnapshot();
        require(first->region("weapon_region") == pubg::Rect{1950,-211,320,100}, "legacy rounding changed");
        require(first->targetSize("weapon_region", {}) == pubg::RegionSize{160,50}, "ROI and template scale mixed");
        require(read(file) == original, "constructing regions overwrote user calibration");
        int generations = 0;
        manager.setLayoutGenerator([&](auto layout, const auto&) {
            ++generations; layout.regions["generated"]={2200,0,40,40};
            layout.regions["weapon_region"]={2300,0,40,40}; return layout;
        });
        const auto generated = manager.layoutSnapshot();
        require(generated->region("weapon_region") == first->region("weapon_region") && generated->region("generated"),
            "generator replacement lost manual precedence");
        for(int i=0;i<10000;++i) require(manager.layoutSnapshot()==generated,"unchanged layout was rebuilt");
        require(generations==1,"generator ran in per-frame hot path");
        config.write([](pubg::Json& data) { data["ui_state"]["current_marker_color"] = "Blue"; });
        require(manager.layoutSnapshot()==generated,
            "unrelated ui_state edit invalidated active layout snapshot identity");
        std::string error;
        require(manager.calibrate([](auto layout, const auto&) {
            layout.regions["weapon_region"]={1960,-200,300,90};
            layout.target_sizes["weapon_region"]={150,45}; return layout;
        }, error), "calibration could not commit");
        const auto second = manager.layoutSnapshot();
        require(second->revision>generated->revision && second->region("weapon_region")==pubg::Rect{1960,-200,300,90} &&
            second->targetSize("weapon_region",{})==pubg::RegionSize{150,45},"calibration did not publish one coherent snapshot");
        require(first->region("weapon_region")==pubg::Rect{1950,-211,320,100},"old snapshot was mutated");
        document=pubg::Json::parse(read(file));
        require(document["user_notes"]=="keep" && document["custom_number"]==0.123456789012345 &&
            document["real_regions"]["weapon_region"]["tag"]==42 && document["region_scaling_settings"]["weapon_region"]["custom"]==7,
            "calibration lost unknown fields or precision");
        const auto stable = manager.layoutSnapshot();
        require(!manager.setRealRegion("weapon_region",{0,0,10,10},&error) && manager.layoutSnapshot()==stable,
            "invalid calibration changed the active layout");
#ifdef _WIN32
        {
            HANDLE locked=CreateFileW(file.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
            require(locked!=INVALID_HANDLE_VALUE,"cannot lock calibration fixture");
            const pubg::ScopeExit close([&]() noexcept {CloseHandle(locked);});
            require(!manager.setTargetSize("weapon_region",{140,40},&error) && manager.layoutSnapshot()==stable,
                "failed save applied an unsaved layout");
        }
#endif
        document["external_edit"]=true; write(file,document);
        const auto external_document=read(file);
        require(config.save() && read(file)==external_document,
            "unrelated settings save overwrote externally edited calibration");
        require(!manager.setTargetSize("weapon_region",{140,40},&error) && manager.layoutSnapshot()==stable &&
            pubg::Json::parse(read(file))["external_edit"]==true,"external calibration edit was overwritten");
        require(config.loadRegionProfile(1920,1080),"external calibration reload failed");
        require(manager.setTargetSize("weapon_region",{140,40},&error),"reloaded calibration could not save");
        require(manager.calibrate([](auto layout,const auto&) {
            layout.regions["weapon_region"].width=280;
            layout.target_sizes["weapon_region"].width=140;
            return layout;
        },error),"stress fixture could not start");
        std::atomic_bool coherent{true};
        std::jthread reader([&](std::stop_token stop) {
            while(!stop.stop_requested()) {
                const auto snapshot=manager.layoutSnapshot();
                const auto box=snapshot->region("weapon_region");
                if(!box || box->width!=snapshot->targetSize("weapon_region",{}).width*2) coherent=false;
            }
        });
        for(int i=0;i<20;++i) {
            require(manager.calibrate([&](auto layout,const auto&) {
                const int width=i%2 ? 300 : 280;
                layout.regions["weapon_region"].width=width;
                layout.target_sizes["weapon_region"].width=width/2;
                return layout;
            },error),"concurrent calibration commit failed");
        }
        reader.request_stop(); reader.join();
        require(coherent,"consumer mixed the old ROI and new template dimensions");
        auto oldLookup=[&]() { return config.read([](const pubg::Json& data)->std::optional<pubg::Rect> {
            if(!data.contains("real_regions") || !data["real_regions"].contains("weapon_region")) return std::nullopt;
            const auto& r=data["real_regions"]["weapon_region"];
            pubg::Rect box{static_cast<int>(std::round(r.value("left",0.0))),static_cast<int>(std::round(r.value("top",0.0))),
                static_cast<int>(std::round(r.value("width",0.0))),static_cast<int>(std::round(r.value("height",0.0)))};
            return box.valid()?std::optional(box):std::nullopt;
        }); };
        std::int64_t sink=0;
        auto measure=[&](auto lookup) {
            std::vector<double> samples;
            for(int repeat=0;repeat<7;++repeat) {
                const auto start=std::chrono::steady_clock::now();
                for(int i=0;i<20000;++i) if(const auto box=lookup()) sink+=box->width;
                samples.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
            }
            std::sort(samples.begin(),samples.end()); return samples[3];
        };
        const double old_ms=measure(oldLookup);
        const double snapshot_ms=measure([&] {return manager.getRealRegion("weapon_region");});
        std::cout<<"20000 reads median: legacy_json_ms="<<old_ms<<" snapshot_ms="<<snapshot_ms<<" sink="<<sink<<'\n';
        config.write([](pubg::Json& data) {data["region_scaling_settings"]["weapon_region"]["width"]="bad";});
        require(!manager.getRealRegion("weapon_region"),"invalid scale did not pause its region consumer");
        const auto profile=config.regionProfileSnapshot();
        auto unsupported=profile.document; unsupported["region_layout_schema_version"]=99;
        require(config.commitRegionProfile(unsupported,profile,error),"schema fixture could not commit");
        require(!manager.layoutSnapshot()->error.empty() && !manager.getRealRegion("crosshair_region") &&
            !manager.setRealScale("largemap_1km_px",500,&error),"unknown layout format silently became defaults");
        std::cout<<"Legacy profile, strategy replacement, snapshots, atomic calibration, external edits and schema gates passed\n";
        return 0;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';return 1;}
}
