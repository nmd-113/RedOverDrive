cmake_minimum_required(VERSION 3.24)
project(RedOverDrive VERSION 0.6 LANGUAGES CXX RC)

if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Use the MSVC x64 toolchain.")
endif()

set(ADLX_SDK_ROOT "" CACHE PATH "Path to AMD's ADLX repository (v2.0)")
if(NOT EXISTS "${ADLX_SDK_ROOT}/SDK/Include/ADLX.h")
    message(FATAL_ERROR "Set ADLX_SDK_ROOT to a local AMD ADLX v2.0 SDK checkout. See README.md.")
endif()

set(APP_RESOURCE_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
# The manifest and version resource require four numeric components.
set(APP_WINDOWS_VERSION "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}")
foreach(part PATCH TWEAK)
    if(PROJECT_VERSION_${part} STREQUAL "")
        string(APPEND APP_WINDOWS_VERSION ".0")
    else()
        string(APPEND APP_WINDOWS_VERSION ".${PROJECT_VERSION_${part}}")
    endif()
endforeach()
string(REPLACE "." "," APP_WINDOWS_VERSION_NUMERIC "${APP_WINDOWS_VERSION}")
configure_file(src/app_identity.h.in "${APP_RESOURCE_DIR}/app_identity.h" @ONLY)
configure_file(src/app.manifest.in "${APP_RESOURCE_DIR}/app.manifest" @ONLY)

function(add_red_over_drive target driver_source)
    add_executable(${target} WIN32
        src/main.cpp src/ui.cpp src/icons.cpp src/pages.cpp src/gaming.cpp "${driver_source}"
        src/storage.cpp src/launcher_scan.cpp src/settings_backup.cpp src/app.rc)
    target_include_directories(${target} PRIVATE "${APP_RESOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_features(${target} PRIVATE cxx_std_20)
    target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN
        UNICODE _UNICODE WINVER=0x0A00 _WIN32_WINNT=0x0A00)
    target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/W4 /utf-8 /EHsc /permissive->)
    target_link_libraries(${target} PRIVATE comctl32 dwmapi shell32 ole32 advapi32 cfgmgr32 gdiplus uxtheme windowsapp)
    target_link_options(${target} PRIVATE /MANIFEST:NO)
    set_target_properties(${target} PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endfunction()

add_red_over_drive(RedOverDrive src/driver.cpp)
target_include_directories(RedOverDrive SYSTEM PRIVATE "${ADLX_SDK_ROOT}/SDK/Include")

include(CTest)
option(REDOVERDRIVE_UI_TESTS "Build and run simulated-driver tests on an interactive Windows desktop" OFF)
if(BUILD_TESTING)
    add_executable(RedOverDriveChecks tests/checks.cpp src/storage.cpp src/launcher_scan.cpp src/settings_backup.cpp)
    target_include_directories(RedOverDriveChecks PRIVATE "${APP_RESOURCE_DIR}")
    target_include_directories(RedOverDriveChecks SYSTEM PRIVATE "${ADLX_SDK_ROOT}/SDK/Include")
    target_compile_features(RedOverDriveChecks PRIVATE cxx_std_20)
    target_compile_definitions(RedOverDriveChecks PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
    target_compile_options(RedOverDriveChecks PRIVATE /W4 /utf-8 /EHsc /permissive-)
    target_link_libraries(RedOverDriveChecks PRIVATE shell32 ole32 advapi32 windowsapp)
    set_target_properties(RedOverDriveChecks PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_test(NAME ProfilesAndTransactions COMMAND RedOverDriveChecks)
    add_test(NAME DriverDisabledProbe COMMAND "${CMAKE_COMMAND}"
        "-DAPP=$<TARGET_FILE:RedOverDrive>" "-DREPORT=${CMAKE_CURRENT_BINARY_DIR}/driver-disabled.txt"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/driver_disabled.cmake")
    if(REDOVERDRIVE_UI_TESTS)
        add_red_over_drive(RedOverDriveSimulated tests/simulated_driver.cpp)
        target_compile_definitions(RedOverDriveSimulated PRIVATE REDOVERDRIVE_TEST_GAME_PROTOCOLS)
        add_test(NAME GameLaunch
            COMMAND powershell.exe -NoProfile -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/game_launch.ps1"
                -Application $<TARGET_FILE:RedOverDriveSimulated>
                -Output "${CMAKE_CURRENT_BINARY_DIR}/game-launch")
        set_tests_properties(GameLaunch PROPERTIES RUN_SERIAL TRUE TIMEOUT 90)
        add_test(NAME GameProfileEditor
            COMMAND powershell.exe -NoProfile -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/game_launch.ps1"
                -Application $<TARGET_FILE:RedOverDriveSimulated>
                -Output "${CMAKE_CURRENT_BINARY_DIR}/game-profile-editor" -ProfileEditTests)
        set_tests_properties(GameProfileEditor PROPERTIES RUN_SERIAL TRUE TIMEOUT 45)
        add_test(NAME ThemePreferences
            COMMAND powershell.exe -NoProfile -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/game_launch.ps1"
                -Application $<TARGET_FILE:RedOverDriveSimulated>
                -Output "${CMAKE_CURRENT_BINARY_DIR}/theme-preferences" -ThemeTests)
        set_tests_properties(ThemePreferences PROPERTIES RUN_SERIAL TRUE TIMEOUT 45)
        add_test(NAME LauncherGameRestore
            COMMAND powershell.exe -NoProfile -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/game_launch.ps1"
                -Application $<TARGET_FILE:RedOverDriveSimulated>
                -Output "${CMAKE_CURRENT_BINARY_DIR}/launcher-game-restore" -LauncherRestoreTests)
        set_tests_properties(LauncherGameRestore PROPERTIES RUN_SERIAL TRUE TIMEOUT 75)
        add_test(NAME PixelFormatPreview
            COMMAND powershell.exe -NoProfile -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/game_launch.ps1"
                -Application $<TARGET_FILE:RedOverDriveSimulated>
                -Output "${CMAKE_CURRENT_BINARY_DIR}/pixel-format" -PixelTests)
        set_tests_properties(PixelFormatPreview PROPERTIES RUN_SERIAL TRUE TIMEOUT 75)
        add_test(NAME SettingsChangeNotifications
            COMMAND powershell.exe -NoProfile -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/game_launch.ps1"
                -Application $<TARGET_FILE:RedOverDriveSimulated>
                -Output "${CMAKE_CURRENT_BINARY_DIR}/settings-notifications" -SettingsEvents)
        set_tests_properties(SettingsChangeNotifications PROPERTIES RUN_SERIAL TRUE TIMEOUT 35)
        add_test(NAME MultiGpuGameProfiles
            COMMAND powershell.exe -NoProfile -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/game_launch.ps1"
                -Application $<TARGET_FILE:RedOverDriveSimulated>
                -Output "${CMAKE_CURRENT_BINARY_DIR}/multi-gpu-profiles" -MultiGpuTests)
        set_tests_properties(MultiGpuGameProfiles PROPERTIES RUN_SERIAL TRUE TIMEOUT 75)
        add_test(NAME ShaderCacheConfirmation
            COMMAND powershell.exe -NoProfile -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/game_launch.ps1"
                -Application $<TARGET_FILE:RedOverDriveSimulated>
                -Output "${CMAKE_CURRENT_BINARY_DIR}/shader-cache" -ShaderCacheTests)
        set_tests_properties(ShaderCacheConfirmation PROPERTIES RUN_SERIAL TRUE TIMEOUT 35)
    endif()

    add_executable(RedOverDriveHardwareChecks EXCLUDE_FROM_ALL
        tests/live_hardware.cpp src/driver.cpp src/storage.cpp src/launcher_scan.cpp src/settings_backup.cpp)
    target_include_directories(RedOverDriveHardwareChecks PRIVATE "${APP_RESOURCE_DIR}")
    target_include_directories(RedOverDriveHardwareChecks SYSTEM PRIVATE "${ADLX_SDK_ROOT}/SDK/Include")
    target_compile_features(RedOverDriveHardwareChecks PRIVATE cxx_std_20)
    target_compile_definitions(RedOverDriveHardwareChecks PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN
        UNICODE _UNICODE WINVER=0x0A00 _WIN32_WINNT=0x0A00)
    target_compile_options(RedOverDriveHardwareChecks PRIVATE /W4 /utf-8 /EHsc /permissive-)
    target_link_libraries(RedOverDriveHardwareChecks PRIVATE shell32 ole32 advapi32 cfgmgr32 windowsapp)
endif()

install(TARGETS RedOverDrive RUNTIME DESTINATION .)
install(FILES LICENSE README.md RELEASE_NOTES.md DESTINATION .)
install(DIRECTORY docs/screenshots DESTINATION docs FILES_MATCHING PATTERN "*.png")

set(CPACK_GENERATOR ZIP)
set(CPACK_PACKAGE_NAME "${PROJECT_NAME}")
set(CPACK_PACKAGE_FILE_NAME "${PROJECT_NAME}-${PROJECT_VERSION}-win-x64")
set(CPACK_PACKAGE_CHECKSUM SHA256)
include(CPack)
