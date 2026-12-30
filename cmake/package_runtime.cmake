cmake_minimum_required(VERSION 3.24)

if(NOT DEFINED SOURCE_DIR OR NOT DEFINED BUILD_DIR OR NOT DEFINED PACKAGE_DIR)
    message(FATAL_ERROR "SOURCE_DIR, BUILD_DIR and PACKAGE_DIR are required")
endif()

get_filename_component(SOURCE_DIR "${SOURCE_DIR}" ABSOLUTE)
get_filename_component(PACKAGE_DIR "${PACKAGE_DIR}" ABSOLUTE)
if(NOT PACKAGE_DIR STREQUAL "${SOURCE_DIR}/release")
    message(FATAL_ERROR "The runtime destination must be the project's release directory")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/find_powershell.cmake")
pubg_find_powershell(POWERSHELL_EXECUTABLE)
string(TIMESTAMP package_time "%Y%m%d-%H%M%S")
string(RANDOM LENGTH 8 package_nonce)
set(package_work "${SOURCE_DIR}/temp/refactor/release-backups/package-${package_time}-${package_nonce}")
set(final_package_dir "${PACKAGE_DIR}")
set(config_arguments)
if(DEFINED USER_CONFIG_DIR)
    list(APPEND config_arguments -UserConfigDir "${USER_CONFIG_DIR}")
endif()
execute_process(COMMAND "${POWERSHELL_EXECUTABLE}" -NoProfile -ExecutionPolicy Bypass -File
    "${CMAKE_CURRENT_LIST_DIR}/prepare_runtime_config.ps1"
    -SourceDir "${SOURCE_DIR}" -PackageDir "${final_package_dir}"
    -SnapshotDir "${package_work}/settings" ${config_arguments}
    COMMAND_ERROR_IS_FATAL ANY)
set(PACKAGE_DIR "${package_work}/stage")
file(MAKE_DIRECTORY "${PACKAGE_DIR}")
file(MAKE_DIRECTORY "${PACKAGE_DIR}/platforms")

file(COPY "${BUILD_DIR}/PUBGAssistant-cpp.exe" DESTINATION "${PACKAGE_DIR}")
file(COPY "${SOURCE_DIR}/assets" DESTINATION "${PACKAGE_DIR}"
     PATTERN "__pycache__" EXCLUDE
     PATTERN "*.pyc" EXCLUDE)
file(COPY "${package_work}/settings/config" DESTINATION "${PACKAGE_DIR}")
set(DEFAULT_CONFIG_DIR "${SOURCE_DIR}/assets/config")
if(NOT EXISTS "${DEFAULT_CONFIG_DIR}/config.json")
    set(DEFAULT_CONFIG_DIR "${SOURCE_DIR}/config")
endif()
set(RUNTIME_CONFIG_DIR "${PACKAGE_DIR}/config")
include("${CMAKE_CURRENT_LIST_DIR}/seed_runtime_config.cmake")
file(COPY "${SOURCE_DIR}/icon.ico" DESTINATION "${PACKAGE_DIR}")
file(MAKE_DIRECTORY "${PACKAGE_DIR}/ai_aim_runtime")
file(COPY "${SOURCE_DIR}/modules/pubg_ai_aim/runtime/"
     DESTINATION "${PACKAGE_DIR}/ai_aim_runtime")
file(COPY
    "${SOURCE_DIR}/modules/pubg_ai_aim/LICENSE.md"
    "${SOURCE_DIR}/modules/pubg_ai_aim/THIRD_PARTY_NOTICES.md"
    DESTINATION "${PACKAGE_DIR}/ai_aim_runtime")
file(MAKE_DIRECTORY "${PACKAGE_DIR}/ai_aim_runtime/licenses/onnxruntime")
file(COPY "${SOURCE_DIR}/modules/pubg_ai_aim/third_party/onnxruntime/licenses/"
     DESTINATION "${PACKAGE_DIR}/ai_aim_runtime/licenses/onnxruntime")
file(MAKE_DIRECTORY "${PACKAGE_DIR}/ai_aim_runtime/licenses/directml")
file(COPY "${SOURCE_DIR}/modules/pubg_ai_aim/third_party/directml/licenses/"
     DESTINATION "${PACKAGE_DIR}/ai_aim_runtime/licenses/directml")
if(EXISTS "${SOURCE_DIR}/README.pdf")
    file(COPY "${SOURCE_DIR}/README.pdf" DESTINATION "${PACKAGE_DIR}")
endif()

if(NOT DEFINED VCPKG_RELEASE_DIR OR "${VCPKG_RELEASE_DIR}" STREQUAL "")
    set(VCPKG_RELEASE_DIR "${BUILD_DIR}/vcpkg_installed/x64-windows")
endif()
set(VCPKG_RELEASE_BIN_DIR "${VCPKG_RELEASE_DIR}/bin")
set(VCPKG_RELEASE_QT_PLATFORM_DIR "${VCPKG_RELEASE_DIR}/Qt6/plugins/platforms")

set(required_dlls
    double-conversion.dll
    jpeg62.dll
    libpng16.dll
    md4c.dll
    opencv_core4.dll
    opencv_imgcodecs4.dll
    opencv_imgproc4.dll
    pcre2-16.dll
    Qt6Core.dll
    Qt6Gui.dll
    Qt6Widgets.dll
    z.dll
)

foreach(dll_name IN LISTS required_dlls)
    if(EXISTS "${VCPKG_RELEASE_BIN_DIR}/${dll_name}")
        file(COPY "${VCPKG_RELEASE_BIN_DIR}/${dll_name}" DESTINATION "${PACKAGE_DIR}")
    elseif(EXISTS "${BUILD_DIR}/${dll_name}")
        file(COPY "${BUILD_DIR}/${dll_name}" DESTINATION "${PACKAGE_DIR}")
    else()
        message(FATAL_ERROR "Runtime DLL not found: ${VCPKG_RELEASE_BIN_DIR}/${dll_name}")
    endif()
endforeach()

if(EXISTS "${VCPKG_RELEASE_QT_PLATFORM_DIR}/qwindows.dll")
    file(COPY "${VCPKG_RELEASE_QT_PLATFORM_DIR}/qwindows.dll" DESTINATION "${PACKAGE_DIR}/platforms")
elseif(EXISTS "${BUILD_DIR}/platforms/qwindows.dll")
    file(COPY "${BUILD_DIR}/platforms/qwindows.dll" DESTINATION "${PACKAGE_DIR}/platforms")
else()
    message(FATAL_ERROR "Qt platform plugin not found: ${VCPKG_RELEASE_QT_PLATFORM_DIR}/qwindows.dll")
endif()

file(GLOB vc_redist_dirs
    "C:/Program Files/Microsoft Visual Studio/*/*/VC/Redist/MSVC/*/x64/Microsoft.VC*.CRT"
)
if(vc_redist_dirs)
    list(SORT vc_redist_dirs COMPARE NATURAL ORDER DESCENDING)
    list(GET vc_redist_dirs 0 vc_redist_dir)
    file(GLOB vc_runtime_dlls "${vc_redist_dir}/*.dll")
    foreach(runtime_dll IN LISTS vc_runtime_dlls)
        file(COPY "${runtime_dll}" DESTINATION "${PACKAGE_DIR}")
    endforeach()
else()
    message(WARNING "MSVC redist directory was not found; install the Microsoft Visual C++ x64 Runtime on target machines.")
endif()

file(GLOB ucrt_dirs
    "C:/Program Files (x86)/Windows Kits/10/Redist/*/ucrt/DLLs/x64"
)
if(ucrt_dirs)
    list(SORT ucrt_dirs COMPARE NATURAL ORDER DESCENDING)
    list(GET ucrt_dirs 0 ucrt_dir)
    file(GLOB ucrt_runtime_dlls
        "${ucrt_dir}/ucrtbase.dll"
        "${ucrt_dir}/api-ms-win-crt-*.dll"
    )
    foreach(runtime_dll IN LISTS ucrt_runtime_dlls)
        file(COPY "${runtime_dll}" DESTINATION "${PACKAGE_DIR}")
    endforeach()
else()
    message(WARNING "UCRT redist directory was not found; target machines may need the Universal CRT update or VC runtime installer.")
endif()

file(GLOB_RECURSE debug_runtime_files
    "${PACKAGE_DIR}/*d.dll"
    "${PACKAGE_DIR}/VCRUNTIME*D.dll"
    "${PACKAGE_DIR}/ucrtbased.dll"
    "${PACKAGE_DIR}/*.pdb"
)
if(debug_runtime_files)
    string(REPLACE ";" "\n  " debug_runtime_list "${debug_runtime_files}")
    message(FATAL_ERROR "Debug-only files were copied into the release package:\n  ${debug_runtime_list}")
endif()

file(WRITE "${PACKAGE_DIR}/README_RELEASE.txt"
"PUBGAssistant-cpp release package

Run PUBGAssistant-cpp.exe from this folder.

Copy this whole folder to another computer:
  release

The .build directory is only an internal CMake/vcpkg build workspace and is not part of the release package.
")

# Refuse to publish a stale snapshot if the user saved settings during packaging.
execute_process(COMMAND "${POWERSHELL_EXECUTABLE}" -NoProfile -ExecutionPolicy Bypass -File
    "${CMAKE_CURRENT_LIST_DIR}/prepare_runtime_config.ps1"
    -SourceDir "${SOURCE_DIR}" -PackageDir "${final_package_dir}"
    -SnapshotDir "${package_work}/settings" -Verify
    COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${POWERSHELL_EXECUTABLE}" -NoProfile -ExecutionPolicy Bypass -File
    "${CMAKE_CURRENT_LIST_DIR}/publish_runtime.ps1"
    -SourceDir "${SOURCE_DIR}" -StageDir "${PACKAGE_DIR}"
    -BackupDir "${package_work}/previous-release"
    COMMAND_ERROR_IS_FATAL ANY)
# Keep recovery copies available without leaving additional launchable applications.
foreach(recovery_dir IN ITEMS "${PACKAGE_DIR}" "${package_work}/previous-release")
    if(EXISTS "${recovery_dir}/PUBGAssistant-cpp.exe")
        file(RENAME "${recovery_dir}/PUBGAssistant-cpp.exe" "${recovery_dir}/PUBGAssistant-cpp.exe.bak")
    endif()
endforeach()
set(internal_build_root "${SOURCE_DIR}/.build")
cmake_path(IS_PREFIX internal_build_root "${BUILD_DIR}" NORMALIZE local_build)
if(local_build)
    file(SHA256 "${final_package_dir}/PUBGAssistant-cpp.exe" published_hash)
    file(SHA256 "${BUILD_DIR}/PUBGAssistant-cpp.exe" compiled_hash)
    if(compiled_hash STREQUAL published_hash)
        file(RENAME "${BUILD_DIR}/PUBGAssistant-cpp.exe" "${BUILD_DIR}/PUBGAssistant-cpp.exe.bak")
    endif()
endif()
message(STATUS "Published release with user settings; backup: ${package_work}")
