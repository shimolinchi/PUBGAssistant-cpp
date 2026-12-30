# One declaration path for host tests. Keep production targets independent.
function(pubg_add_test name)
    cmake_parse_arguments(PARSE_ARGV 1 test "MOC" "TIMEOUT" "SOURCES;LIBRARIES;ARGUMENTS")
    add_executable(${name} ${test_SOURCES})
    target_include_directories(${name} PRIVATE "${PROJECT_SOURCE_DIR}/include")
    if(test_LIBRARIES)
        target_link_libraries(${name} PRIVATE ${test_LIBRARIES})
    endif()
    set_target_properties(${name} PROPERTIES AUTOMOC "${test_MOC}")
    if(MSVC)
        target_compile_options(${name} PRIVATE /utf-8 /W4 /permissive-)
    endif()
    add_test(NAME ${name} COMMAND ${name} ${test_ARGUMENTS})
    if(NOT test_TIMEOUT)
        set(test_TIMEOUT 20)
    endif()
    set_tests_properties(${name} PROPERTIES TIMEOUT ${test_TIMEOUT})
    if(WIN32 AND "Qt6::Widgets" IN_LIST test_LIBRARIES)
        set_tests_properties(${name} PROPERTIES ENVIRONMENT
            "QT_QPA_PLATFORM_PLUGIN_PATH=${QT_VCPKG_PREFIX}/$<IF:$<CONFIG:Debug>,debug/Qt6,Qt6>/plugins/platforms")
    endif()
endfunction()

pubg_add_test(recoil_resolution_tests
    SOURCES tests/RecoilResolutionTests.cpp src/RegionManager.cpp
    LIBRARIES recoil_control_core recognition_core
    ARGUMENTS "${PROJECT_SOURCE_DIR}")

pubg_add_test(weapon_capabilities_tests SOURCES tests/WeaponCapabilitiesTests.cpp)
pubg_add_test(icon_screen_capture_tests SOURCES tests/IconScreenCaptureTests.cpp LIBRARIES frame_capture_core)
pubg_add_test(recognition_thread_tests SOURCES tests/RecognitionThreadTests.cpp LIBRARIES Threads::Threads)
pubg_add_test(frame_deadline_tests SOURCES tests/FrameDeadlineTests.cpp LIBRARIES pubg_ai_aim)
pubg_add_test(input_sequence_tests SOURCES tests/InputSequenceTests.cpp LIBRARIES input_sequence_core)
pubg_add_test(sniper_breath_tests SOURCES tests/SniperBreathTests.cpp LIBRARIES scope_motion_core)
pubg_add_test(recoil_model_tests SOURCES tests/RecoilModelTests.cpp LIBRARIES recoil_control_core ARGUMENTS "${PROJECT_SOURCE_DIR}")
pubg_add_test(ballistics_tests SOURCES tests/BallisticsTests.cpp LIBRARIES map_assistance_core ARGUMENTS "${PROJECT_SOURCE_DIR}")
pubg_add_test(marker_matcher_tests SOURCES tests/MarkerMatcherTests.cpp LIBRARIES marker_matcher_core)
pubg_add_test(mortar_control_tests SOURCES tests/MortarControlTests.cpp src/RegionManager.cpp LIBRARIES mortar_assistance_core TIMEOUT 30)
pubg_add_test(throwable_control_tests SOURCES tests/ThrowableControlTests.cpp src/RegionManager.cpp LIBRARIES throwables_assistance_core TIMEOUT 30)
pubg_add_test(c4_timer_tests SOURCES tests/C4TimerTests.cpp src/RegionManager.cpp LIBRARIES c4_assistance_core TIMEOUT 30)
pubg_add_test(rocket_ruler_tests SOURCES tests/RocketRulerTests.cpp src/RegionManager.cpp LIBRARIES special_assistance_core TIMEOUT 30)
pubg_add_test(vss_ruler_tests SOURCES tests/VssRulerTests.cpp src/RegionManager.cpp LIBRARIES special_assistance_core TIMEOUT 30)
pubg_add_test(crossbow_ruler_tests SOURCES tests/CrossbowRulerTests.cpp src/RegionManager.cpp LIBRARIES special_assistance_core TIMEOUT 30)
target_compile_definitions(crossbow_ruler_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_definitions(vss_ruler_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_definitions(rocket_ruler_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_definitions(c4_timer_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_definitions(throwable_control_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_definitions(mortar_control_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
pubg_add_test(map_pipeline_tests SOURCES tests/MapPipelineTests.cpp src/RegionManager.cpp
    LIBRARIES map_assistance_core TIMEOUT 30)
target_compile_definitions(map_pipeline_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
pubg_add_test(weapon_icon_model_tests SOURCES tests/WeaponIconModelTests.cpp LIBRARIES recognition_core ARGUMENTS "${PROJECT_SOURCE_DIR}/assets")
pubg_add_test(recognition_pipeline_tests SOURCES tests/RecognitionPipelineTests.cpp LIBRARIES recognition_core TIMEOUT 30)
pubg_add_test(config_persistence_tests SOURCES tests/ConfigPersistenceTests.cpp
    LIBRARIES pubg::config_core ARGUMENTS "${PROJECT_SOURCE_DIR}")
pubg_add_test(region_layout_tests SOURCES tests/RegionLayoutTests.cpp LIBRARIES region_layout_core)
pubg_add_test(automatic_region_layout_tests SOURCES tests/AutomaticRegionLayoutTests.cpp src/RegionManager.cpp
    LIBRARIES automatic_region_profile ARGUMENTS "${PROJECT_SOURCE_DIR}")
pubg_add_test(region_manager_tests SOURCES tests/RegionManagerTests.cpp src/RegionManager.cpp
    LIBRARIES pubg::config_core ARGUMENTS "${PROJECT_SOURCE_DIR}")
pubg_add_test(scale_calibration_tests SOURCES tests/ScaleCalibrationTests.cpp LIBRARIES region_template_calibration)
pubg_add_test(region_calibration_ui_tests MOC
    SOURCES tests/RegionCalibrationUiTests.cpp src/RegionManager.cpp src/ui/ScaleCalibrationWindow.cpp
        src/ui/RegionCalibrationOverlay.cpp src/ui/Theme.cpp include/ui/ScaleCalibrationWindow.hpp
        include/ui/RegionCalibrationOverlay.hpp
    LIBRARIES pubg::config_core region_template_calibration Qt6::Widgets ARGUMENTS -platform minimal TIMEOUT 30)
target_compile_definitions(region_calibration_ui_tests PRIVATE PUBG_TEST_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
if(MSVC)
    target_compile_definitions(region_manager_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_definitions(region_calibration_ui_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(region_calibration_ui_tests PRIVATE user32 gdi32 dwmapi)
endif()

pubg_add_test(display_settings_window_tests MOC
    SOURCES tests/DisplaySettingsWindowTests.cpp include/ui/DisplaySettingsWindow.hpp
        src/ui/DisplaySettingsWindow.cpp src/ui/Theme.cpp
    LIBRARIES pubg::config_core Qt6::Widgets ARGUMENTS -platform minimal TIMEOUT 30)

pubg_add_test(ai_aim_settings_window_tests
    SOURCES tests/AiAimSettingsWindowTests.cpp src/ui/AiAimSettingsWindow.cpp
        src/ui/AiAimParameterCatalog.cpp src/ui/Theme.cpp
    LIBRARIES pubg::config_core Qt6::Widgets ARGUMENTS -platform minimal TIMEOUT 30)

pubg_add_test(overlay_window_message_tests
    SOURCES tests/OverlayWindowMessageTests.cpp src/OverlayWindow.cpp
    LIBRARIES frame_capture_core)
target_include_directories(overlay_window_message_tests PRIVATE ${OpenCV_INCLUDE_DIRS})

pubg_add_test(status_hud_tests SOURCES tests/StatusHudTests.cpp src/StatusHud.cpp src/RegionManager.cpp
    LIBRARIES pubg::config_core region_layout_core)
pubg_add_test(resolution_selection_tests SOURCES tests/ResolutionSelectionTests.cpp LIBRARIES pubg::config_core)

foreach(entry IN ITEMS
        "status_hud_layout_tests|StatusHudLayoutTests"
        "ai_aim_hud_indicator_tests|AiAimHudIndicatorTests"
        "equipment_selection_tests|EquipmentSelectionTests"
        "primary_hotkeys_tests|PrimaryHotkeysTests"
        "shutdown_sequence_tests|ShutdownSequenceTests"
        "assistant_routing_tests|AssistantRoutingTests"
        "scope_exit_tests|ScopeExitTests"
        "latest_render_publication_tests|LatestRenderPublicationTests"
        "ai_aim_runtime_error_tracker_tests|AiAimRuntimeErrorTrackerTests"
        "game_menu_state_tracker_tests|GameMenuStateTrackerTests")
    string(REPLACE "|" ";" pair "${entry}")
    list(GET pair 0 target)
    list(GET pair 1 source)
    pubg_add_test(${target} SOURCES "tests/${source}.cpp")
endforeach()

pubg_add_test(ai_aim_host_context_tests SOURCES tests/AiAimHostContextTests.cpp
    LIBRARIES pubg::ai_aim_host_context_core)
pubg_add_test(ai_aim_runtime_preflight_tests SOURCES tests/AiAimRuntimePreflightTests.cpp
    LIBRARIES pubg::ai_aim_runtime_preflight_core)
pubg_add_test(ai_aim_config_persistence_tests SOURCES tests/AiAimConfigPersistenceTests.cpp
    LIBRARIES pubg::config_core)
pubg_add_test(ai_aim_settings_tests SOURCES tests/AiAimSettingsTests.cpp
    LIBRARIES pubg::ai_aim_settings_core)
pubg_add_test(mouse_motion_dispatcher_tests SOURCES tests/MouseMotionDispatcherTests.cpp
    LIBRARIES pubg::mouse_motion_dispatcher_core)
pubg_add_test(ai_aim_coordinator_tests SOURCES tests/AiAimCoordinatorTests.cpp
    LIBRARIES pubg::ai_aim_coordinator_core)
foreach(target IN ITEMS ai_aim_runtime_preflight_tests ai_aim_settings_tests)
    target_compile_definitions(${target} PRIVATE PUBG_TEST_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
endforeach()

if(MSVC)
    foreach(target IN ITEMS recoil_resolution_tests display_settings_window_tests
            ai_aim_settings_window_tests overlay_window_message_tests)
        target_compile_definitions(${target} PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    endforeach()
    target_compile_definitions(overlay_window_message_tests PRIVATE UNICODE _UNICODE)
    target_link_libraries(overlay_window_message_tests PRIVATE user32 gdi32 gdiplus)
    foreach(target IN ITEMS display_settings_window_tests ai_aim_settings_window_tests)
        target_link_libraries(${target} PRIVATE user32 gdi32 dwmapi)
    endforeach()
endif()

if(WIN32)
    pubg_add_test(app_integration_tests SOURCES tests/AppIntegrationTests.cpp
        LIBRARIES application_core Qt6::Widgets ARGUMENTS -platform minimal TIMEOUT 60)
    pubg_add_test(automatic_region_preview_tests SOURCES tests/AutomaticRegionPreviewTests.cpp
        LIBRARIES application_core Qt6::Widgets ARGUMENTS -platform minimal TIMEOUT 30)
    target_compile_definitions(automatic_region_preview_tests PRIVATE PUBG_TEST_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
    pubg_add_test(passive_input_tests SOURCES tests/PassiveInputTests.cpp LIBRARIES user32)
    pubg_add_test(stop_wait_tests SOURCES tests/StopWaitTests.cpp LIBRARIES Threads::Threads)
    pubg_add_test(input_controller_tests SOURCES tests/InputControllerTests.cpp LIBRARIES user32)
    target_compile_definitions(input_controller_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    pubg_add_test(hotkey_manager_tests SOURCES tests/HotkeyManagerTests.cpp
        LIBRARIES pubg::config_core user32 TIMEOUT 30)
    target_compile_definitions(hotkey_manager_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    pubg_add_test(screen_capture_tests SOURCES tests/ScreenCaptureTests.cpp
        LIBRARIES ${OpenCV_LIBS} user32 gdi32 TIMEOUT 30)
    target_include_directories(screen_capture_tests PRIVATE ${OpenCV_INCLUDE_DIRS})
    target_compile_definitions(screen_capture_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    pubg_find_powershell(PUBG_POWERSHELL)
    add_test(NAME runtime_config_packaging_tests COMMAND "${PUBG_POWERSHELL}"
        -NoProfile -ExecutionPolicy Bypass -File "${PROJECT_SOURCE_DIR}/tests/RuntimeConfigPackagingTests.ps1"
        -CMake "${CMAKE_COMMAND}")
    set_tests_properties(runtime_config_packaging_tests PROPERTIES TIMEOUT 60)
endif()
