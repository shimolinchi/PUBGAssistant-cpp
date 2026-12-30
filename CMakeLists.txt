cmake_minimum_required(VERSION 3.24)

include(cmake/find_powershell.cmake)
pubg_sanitize_vcpkg_powershell()

project(PUBGAssistant-cpp LANGUAGES CXX)

include(cmake/msvc_ninja_dependencies.cmake)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(PUBG_PASSIVE_MODE "Build without native keyboard or mouse output" OFF)
if(PUBG_PASSIVE_MODE)
    add_compile_definitions(PUBG_ENABLE_INPUT_CONTROL=0)
endif()

find_package(OpenCV REQUIRED)
find_package(ZLIB REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(Qt6 CONFIG REQUIRED COMPONENTS Widgets)
find_package(Threads REQUIRED)

if(MSVC)
    add_compile_options(
        $<$<CONFIG:Release>:/Gy>
        $<$<CONFIG:Release>:/Gw>
        $<$<CONFIG:Release>:/Zc:inline>
    )
endif()

# Application builds should not pull test executables into the default build.
# Dedicated test presets enable this option explicitly in an isolated build tree.
option(BUILD_TESTING "Build PUBGAssistant-cpp tests" OFF)
include(CTest)

add_subdirectory(modules/pubg_ai_aim)

set(CMAKE_AUTOMOC ON)

# Region generation/calibration math is independent of Qt, OpenCV and JSON.
add_library(region_layout_core STATIC src/RegionLayout.cpp)
target_compile_features(region_layout_core PUBLIC cxx_std_20)
target_include_directories(region_layout_core PUBLIC include)
set_target_properties(region_layout_core PROPERTIES AUTOMOC OFF)
if(MSVC)
    target_compile_options(region_layout_core PRIVATE /utf-8 /W4 /permissive-)
endif()

add_library(automatic_region_layout_core STATIC src/AutomaticRegionLayout.cpp)
target_link_libraries(automatic_region_layout_core PUBLIC region_layout_core)
target_compile_features(automatic_region_layout_core PUBLIC cxx_std_20)
target_include_directories(automatic_region_layout_core PUBLIC include)
set_target_properties(automatic_region_layout_core PROPERTIES AUTOMOC OFF)
if(MSVC)
    target_compile_options(automatic_region_layout_core PRIVATE /utf-8 /W4 /permissive-)
endif()

add_library(template_matcher_core STATIC src/TemplateMatcher.cpp)
add_library(frame_capture_core STATIC src/ScreenCapture.cpp src/IconScreenCapture.cpp)
add_library(marker_matcher_core STATIC src/MarkerMatcher.cpp)
target_link_libraries(marker_matcher_core PUBLIC template_matcher_core)
add_library(recognition_core STATIC src/IconTrialWorker.cpp src/WeaponIconModel.cpp src/WeaponDetector.cpp src/GestureIdentifier.cpp src/EquipmentDetector.cpp)
foreach(target IN ITEMS template_matcher_core frame_capture_core recognition_core marker_matcher_core)
    target_compile_features(${target} PUBLIC cxx_std_20)
    target_include_directories(${target} PUBLIC include ${OpenCV_INCLUDE_DIRS})
    target_link_libraries(${target} PUBLIC ${OpenCV_LIBS})
    set_target_properties(${target} PROPERTIES AUTOMOC OFF)
    if(MSVC)
        target_compile_definitions(${target} PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
        target_compile_options(${target} PRIVATE /utf-8 /W4 /permissive-)
    endif()
endforeach()
target_link_libraries(recognition_core PRIVATE Qt6::Core ZLIB::ZLIB user32)
target_link_libraries(recognition_core PUBLIC region_layout_core template_matcher_core frame_capture_core Threads::Threads)
if(WIN32)
    target_link_libraries(frame_capture_core PUBLIC user32 gdi32 d3d11 dxgi)
endif()

add_library(region_template_calibration STATIC src/ScaleCalibration.cpp)
target_compile_features(region_template_calibration PUBLIC cxx_std_20)
target_include_directories(region_template_calibration PUBLIC include ${OpenCV_INCLUDE_DIRS})
target_link_libraries(region_template_calibration PUBLIC region_layout_core template_matcher_core)
set_target_properties(region_template_calibration PROPERTIES AUTOMOC OFF)
if(MSVC)
    target_compile_options(region_template_calibration PRIVATE /utf-8 /W4 /permissive-)
endif()

add_library(ai_aim_settings_core STATIC
    src/AiAimSettings.cpp
)
add_library(pubg::ai_aim_settings_core ALIAS ai_aim_settings_core)
target_compile_features(ai_aim_settings_core PUBLIC cxx_std_20)
target_include_directories(ai_aim_settings_core PUBLIC include)
target_link_libraries(ai_aim_settings_core PUBLIC
    pubg_ai_aim::pubg_ai_aim
    nlohmann_json::nlohmann_json
)
set_target_properties(ai_aim_settings_core PROPERTIES AUTOMOC OFF)
if(MSVC)
    target_compile_options(ai_aim_settings_core PRIVATE /utf-8 /W4 /permissive-)
else()
    target_compile_options(ai_aim_settings_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_library(config_core STATIC
    src/Config.cpp
    src/ResourcePaths.cpp
)
add_library(pubg::config_core ALIAS config_core)
target_compile_features(config_core PUBLIC cxx_std_20)
target_include_directories(config_core PUBLIC
    include
    ${OpenCV_INCLUDE_DIRS}
)
target_link_libraries(config_core PUBLIC
    region_layout_core
    pubg::ai_aim_settings_core
    nlohmann_json::nlohmann_json
    ${OpenCV_LIBS}
)
set_target_properties(config_core PROPERTIES AUTOMOC OFF)
if(MSVC)
    target_compile_definitions(config_core PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(config_core PRIVATE /utf-8 /W4 /permissive-)
else()
    target_compile_options(config_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_library(automatic_region_profile STATIC src/AutomaticRegionProfile.cpp)
target_link_libraries(automatic_region_profile PUBLIC config_core automatic_region_layout_core)
target_compile_features(automatic_region_profile PUBLIC cxx_std_20)
set_target_properties(automatic_region_profile PROPERTIES AUTOMOC OFF)
if(MSVC)
    target_compile_definitions(automatic_region_profile PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(automatic_region_profile PRIVATE /utf-8 /W4 /permissive-)
endif()

add_library(ai_aim_runtime_preflight_core STATIC
    src/AiAimRuntimePreflight.cpp
)
add_library(pubg::ai_aim_runtime_preflight_core ALIAS ai_aim_runtime_preflight_core)
target_compile_features(ai_aim_runtime_preflight_core PUBLIC cxx_std_20)
target_include_directories(ai_aim_runtime_preflight_core PUBLIC include)
set_target_properties(ai_aim_runtime_preflight_core PROPERTIES AUTOMOC OFF)
if(MSVC)
    target_compile_definitions(ai_aim_runtime_preflight_core PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(ai_aim_runtime_preflight_core PRIVATE /utf-8 /W4 /permissive-)
else()
    target_compile_options(ai_aim_runtime_preflight_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_library(ai_aim_host_context_core STATIC
    src/AiAimHostContext.cpp
)
add_library(pubg::ai_aim_host_context_core ALIAS ai_aim_host_context_core)
target_compile_features(ai_aim_host_context_core PUBLIC cxx_std_20)
target_include_directories(ai_aim_host_context_core PUBLIC include)
target_link_libraries(ai_aim_host_context_core PUBLIC
    pubg_ai_aim::pubg_ai_aim)
set_target_properties(ai_aim_host_context_core PROPERTIES AUTOMOC OFF)
if(MSVC)
    target_compile_options(ai_aim_host_context_core PRIVATE /utf-8 /W4 /permissive-)
else()
    target_compile_options(ai_aim_host_context_core PRIVATE -Wall -Wextra -Wpedantic)
endif()
if(WIN32)
    target_link_libraries(ai_aim_runtime_preflight_core PUBLIC bcrypt)
endif()

add_library(mouse_motion_dispatcher_core STATIC
    src/MouseMotionDispatcher.cpp
)
add_library(pubg::mouse_motion_dispatcher_core ALIAS mouse_motion_dispatcher_core)
target_compile_features(mouse_motion_dispatcher_core PUBLIC cxx_std_20)
target_include_directories(mouse_motion_dispatcher_core PUBLIC include)
target_link_libraries(mouse_motion_dispatcher_core PUBLIC Threads::Threads)
set_target_properties(mouse_motion_dispatcher_core PROPERTIES AUTOMOC OFF)
if(MSVC)
    target_compile_options(mouse_motion_dispatcher_core PRIVATE /utf-8 /W4 /permissive-)
else()
    target_compile_options(mouse_motion_dispatcher_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_library(input_control_core STATIC src/InputController.cpp src/HotkeyManager.cpp src/InputControllerMouseMotionBackend.cpp)
target_compile_features(input_control_core PUBLIC cxx_std_20)
target_include_directories(input_control_core PUBLIC include)
target_link_libraries(input_control_core PUBLIC mouse_motion_dispatcher_core Threads::Threads)
set_target_properties(input_control_core PROPERTIES AUTOMOC OFF)
if(WIN32)
    target_link_libraries(input_control_core PUBLIC user32)
endif()
if(MSVC)
    target_compile_definitions(input_control_core PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(input_control_core PRIVATE /utf-8 /W4 /permissive-)
endif()

add_library(ai_aim_coordinator_core STATIC
    src/AiAimCoordinator.cpp
)
add_library(pubg::ai_aim_coordinator_core ALIAS ai_aim_coordinator_core)
target_compile_features(ai_aim_coordinator_core PUBLIC cxx_std_20)
target_include_directories(ai_aim_coordinator_core PUBLIC include)
target_link_libraries(ai_aim_coordinator_core PUBLIC
    pubg_ai_aim::pubg_ai_aim
    pubg::mouse_motion_dispatcher_core
    Threads::Threads
)
set_target_properties(ai_aim_coordinator_core PROPERTIES AUTOMOC OFF)
if(MSVC)
    target_compile_options(ai_aim_coordinator_core PRIVATE /utf-8 /W4 /permissive-)
else()
    target_compile_options(ai_aim_coordinator_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_library(input_sequence_core STATIC src/InputSequence.cpp src/KeyOutput.cpp)
target_link_libraries(input_sequence_core PUBLIC Threads::Threads)
add_library(scope_motion_core STATIC src/ScopeMotionTracker.cpp src/SniperBreathControl.cpp)
target_link_libraries(scope_motion_core PUBLIC region_layout_core ${OpenCV_LIBS})
target_include_directories(scope_motion_core PUBLIC ${OpenCV_INCLUDE_DIRS})
add_library(recoil_control_core STATIC src/RecoilControl.cpp src/RecoilConfig.cpp)
target_link_libraries(recoil_control_core PUBLIC input_sequence_core scope_motion_core input_control_core config_core frame_capture_core)
foreach(target IN ITEMS input_sequence_core scope_motion_core recoil_control_core)
    target_compile_features(${target} PUBLIC cxx_std_20)
    target_include_directories(${target} PUBLIC include)
    set_target_properties(${target} PROPERTIES AUTOMOC OFF)
    if(MSVC)
        target_compile_definitions(${target} PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
        target_compile_options(${target} PRIVATE /utf-8 /W4 /permissive-)
    endif()
endforeach()

add_library(map_assistance_core STATIC src/MinimapRadar.cpp src/ElevationRadar.cpp src/LargeMapRadar.cpp src/MapPointAssistant.cpp src/Ballistics.cpp)
target_compile_features(map_assistance_core PUBLIC cxx_std_20)
target_include_directories(map_assistance_core PUBLIC include)
target_link_libraries(map_assistance_core PUBLIC config_core marker_matcher_core frame_capture_core Threads::Threads)
set_target_properties(map_assistance_core PROPERTIES AUTOMOC OFF)
if(MSVC)
    target_compile_definitions(map_assistance_core PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(map_assistance_core PRIVATE /utf-8 /W4 /permissive-)
endif()

add_library(mortar_assistance_core STATIC src/MortarAutoAim.cpp src/MortarConfig.cpp src/MortarMountDetector.cpp src/CompassMarker.cpp)
target_compile_features(mortar_assistance_core PUBLIC cxx_std_20)
target_include_directories(mortar_assistance_core PUBLIC include)
target_link_libraries(mortar_assistance_core PUBLIC map_assistance_core input_sequence_core input_control_core)
set_target_properties(mortar_assistance_core PROPERTIES AUTOMOC OFF)
if(MSVC)
    target_compile_definitions(mortar_assistance_core PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(mortar_assistance_core PRIVATE /utf-8 /W4 /permissive-)
endif()

add_library(throwables_assistance_core STATIC src/ThrowablesAssistant.cpp)
target_compile_features(throwables_assistance_core PUBLIC cxx_std_20)
target_include_directories(throwables_assistance_core PUBLIC include)
target_link_libraries(throwables_assistance_core PUBLIC map_assistance_core input_sequence_core input_control_core)
set_target_properties(throwables_assistance_core PROPERTIES AUTOMOC OFF)
if(MSVC)
    target_compile_definitions(throwables_assistance_core PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(throwables_assistance_core PRIVATE /utf-8 /W4 /permissive-)
endif()

add_library(c4_assistance_core STATIC src/C4Assistant.cpp)
target_compile_features(c4_assistance_core PUBLIC cxx_std_20)
target_include_directories(c4_assistance_core PUBLIC include)
target_link_libraries(c4_assistance_core PUBLIC map_assistance_core)
set_target_properties(c4_assistance_core PROPERTIES AUTOMOC OFF)
if(MSVC)
    target_compile_definitions(c4_assistance_core PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(c4_assistance_core PRIVATE /utf-8 /W4 /permissive-)
endif()

add_library(crosshair_tracking_core STATIC src/CrosshairDetection.cpp src/CrosshairTracker.cpp)
target_compile_features(crosshair_tracking_core PUBLIC cxx_std_20)
target_include_directories(crosshair_tracking_core PUBLIC include ${OpenCV_INCLUDE_DIRS})
target_link_libraries(crosshair_tracking_core PUBLIC region_layout_core ${OpenCV_LIBS})
set_target_properties(crosshair_tracking_core PROPERTIES AUTOMOC OFF)
if(MSVC)
    target_compile_options(crosshair_tracking_core PRIVATE /utf-8 /W4 /permissive-)
endif()

add_library(special_assistance_core STATIC src/SpecialAssistants.cpp)
target_compile_features(special_assistance_core PUBLIC cxx_std_20)
target_include_directories(special_assistance_core PUBLIC include)
target_link_libraries(special_assistance_core PUBLIC map_assistance_core crosshair_tracking_core)
set_target_properties(special_assistance_core PROPERTIES AUTOMOC OFF)
if(MSVC)
    target_compile_definitions(special_assistance_core PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(special_assistance_core PRIVATE /utf-8 /W4 /permissive-)
endif()

add_library(application_core STATIC
    src/App.cpp
    src/GameDisplay.cpp
    src/AiAimCoordinatorProduction.cpp
    src/RegionManager.cpp
    src/StatusHud.cpp
    src/OverlayWindow.cpp
    src/ui/MainWindow.cpp
    src/ui/IconCollectionWindow.cpp
    src/ui/RoundedButton.cpp
    src/ui/Theme.cpp
    src/ui/CurveEditor.cpp
    src/ui/RegionCalibrationOverlay.cpp
    src/ui/ScaleCalibrationWindow.cpp
    src/ui/RecoilDebuggerWindow.cpp
    src/ui/SpecialWeaponDebuggerWindow.cpp
    src/ui/DisplaySettingsWindow.cpp
    src/ui/AiAimSettingsWindow.cpp
    src/ui/AiAimParameterCatalog.cpp
    include/ui/MainWindow.hpp
    include/ui/RoundedButton.hpp
    include/ui/Theme.hpp
    include/ui/CurveEditor.hpp
    include/ui/RegionCalibrationOverlay.hpp
    include/ui/ScaleCalibrationWindow.hpp
    include/ui/RecoilDebuggerWindow.hpp
    include/ui/SpecialWeaponDebuggerWindow.hpp
    include/ui/DisplaySettingsWindow.hpp
    include/ui/AiAimSettingsWindow.hpp
    include/ui/AiAimParameterCatalog.hpp
    include/MortarAutoAim.hpp
    include/MortarMountDetector.hpp
    include/AiAimCoordinator.hpp
    include/AiAimCoordinatorProduction.hpp
    include/MouseMotionDispatcher.hpp
)

target_include_directories(application_core PUBLIC
    include
    include/ui
    ${OpenCV_INCLUDE_DIRS}
)

target_link_libraries(application_core PUBLIC
    special_assistance_core
    c4_assistance_core
    throwables_assistance_core
    mortar_assistance_core
    automatic_region_profile
    map_assistance_core
    marker_matcher_core
    recoil_control_core
    input_control_core
    recognition_core
    region_template_calibration
    ${OpenCV_LIBS}
    nlohmann_json::nlohmann_json
    Qt6::Widgets
    pubg::ai_aim_settings_core
    pubg::ai_aim_coordinator_core
    pubg::ai_aim_runtime_preflight_core
    pubg::ai_aim_host_context_core
    pubg::config_core
    pubg::mouse_motion_dispatcher_core
)

add_executable(PUBGAssistant-cpp src/main.cpp resources/PUBGAssistant-cpp.manifest)
target_link_libraries(PUBGAssistant-cpp PRIVATE application_core)
set_target_properties(PUBGAssistant-cpp PROPERTIES AUTOMOC OFF)

if(WIN32)
    target_sources(PUBGAssistant-cpp PRIVATE
        resources/app_icon.rc
    )
    get_filename_component(QT_VCPKG_PREFIX "${Qt6_DIR}/../.." ABSOLUTE)
    target_compile_definitions(application_core PUBLIC
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        UNICODE
        _UNICODE
    )
    target_compile_options(application_core PUBLIC /utf-8)
    target_link_options(PUBGAssistant-cpp PRIVATE
        $<$<CONFIG:Release>:/SUBSYSTEM:WINDOWS>
        $<$<CONFIG:Release>:/ENTRY:mainCRTStartup>
        $<$<CONFIG:Release>:/OPT:REF>
        $<$<CONFIG:Release>:/OPT:ICF>
    )
    target_link_libraries(application_core PUBLIC
        user32
        gdi32
        gdiplus
        dwmapi
        shcore
        shell32
    )

    add_custom_command(TARGET PUBGAssistant-cpp POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory
            $<TARGET_FILE_DIR:PUBGAssistant-cpp>/platforms
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${QT_VCPKG_PREFIX}/$<IF:$<CONFIG:Debug>,debug/Qt6,Qt6>/plugins/platforms/$<IF:$<CONFIG:Debug>,qwindowsd.dll,qwindows.dll>"
            $<TARGET_FILE_DIR:PUBGAssistant-cpp>/platforms/
    )
endif()

if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.26")
    set(PUBG_COPY_DIR_CMD copy_directory_if_different)
else()
    set(PUBG_COPY_DIR_CMD copy_directory)
endif()

# The application depends on this always-out-of-date target, so both a relink and
# an assets/config-only build use exactly one synchronization implementation.
pubg_find_powershell(PUBG_CONFIG_POWERSHELL)
add_custom_target(sync_runtime_config
    COMMAND "${PUBG_CONFIG_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass -File
        "${CMAKE_SOURCE_DIR}/cmake/sync_release_config.ps1"
        -SourceDir "${CMAKE_SOURCE_DIR}"
        -BuildConfigDir "$<TARGET_FILE_DIR:PUBGAssistant-cpp>/config"
        -CMake "${CMAKE_COMMAND}"
    COMMAND ${CMAKE_COMMAND} -E make_directory
        $<TARGET_FILE_DIR:PUBGAssistant-cpp>
    COMMAND ${CMAKE_COMMAND} -E ${PUBG_COPY_DIR_CMD}
        ${CMAKE_SOURCE_DIR}/assets
        $<TARGET_FILE_DIR:PUBGAssistant-cpp>/assets
    COMMAND ${CMAKE_COMMAND}
        -DDEFAULT_CONFIG_DIR=${CMAKE_SOURCE_DIR}/config
        -DRUNTIME_CONFIG_DIR=$<TARGET_FILE_DIR:PUBGAssistant-cpp>/config
        -P ${CMAKE_SOURCE_DIR}/cmake/seed_runtime_config.cmake
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${CMAKE_SOURCE_DIR}/icon.ico
        $<TARGET_FILE_DIR:PUBGAssistant-cpp>/icon.ico
    COMMAND ${CMAKE_COMMAND}
        -DOPTIONAL_SOURCE=${CMAKE_SOURCE_DIR}/README.pdf
        -DOPTIONAL_DESTINATION=$<TARGET_FILE_DIR:PUBGAssistant-cpp>/README.pdf
        -P ${CMAKE_SOURCE_DIR}/cmake/copy_optional_file.cmake
    COMMAND ${CMAKE_COMMAND} -E ${PUBG_COPY_DIR_CMD}
        ${CMAKE_SOURCE_DIR}/modules/pubg_ai_aim/runtime
        $<TARGET_FILE_DIR:PUBGAssistant-cpp>/ai_aim_runtime
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${CMAKE_SOURCE_DIR}/modules/pubg_ai_aim/LICENSE.md
        ${CMAKE_SOURCE_DIR}/modules/pubg_ai_aim/THIRD_PARTY_NOTICES.md
        $<TARGET_FILE_DIR:PUBGAssistant-cpp>/ai_aim_runtime/
    COMMENT "Synchronizing PUBGAssistant-cpp runtime assets and configuration"
)
add_dependencies(PUBGAssistant-cpp sync_runtime_config)

if(BUILD_TESTING)
    include(cmake/project_tests.cmake)
endif()

if(CMAKE_BUILD_TYPE STREQUAL "Release")
    add_custom_target(package_release_runtime ALL
        COMMAND ${CMAKE_COMMAND}
            -DSOURCE_DIR=${CMAKE_SOURCE_DIR}
            -DBUILD_DIR=$<TARGET_FILE_DIR:PUBGAssistant-cpp>
            -DPACKAGE_DIR=${CMAKE_SOURCE_DIR}/release
            -DVCPKG_RELEASE_DIR=${QT_VCPKG_PREFIX}
            -P ${CMAKE_SOURCE_DIR}/cmake/package_runtime.cmake
        DEPENDS PUBGAssistant-cpp
        COMMENT "Packaging PUBGAssistant-cpp release runtime"
    )
endif()
