cmake_minimum_required(VERSION 3.25)
project(SyPlay3D LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Static: the capture add-on lives in other people's processes, which may bring an
# older C++ library of their own.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_compile_options(/W4 /WX /utf-8 /permissive- /EHsc)
add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)

# The bridge alone: what a game's capture add-on links. No file, no shader
# folder, nothing that belongs to the engine.
add_library(sj3d_bridge STATIC
    src/bridge/producer_base.cpp src/bridge/producer.cpp src/bridge/producer12.cpp
    src/bridge/consumer.cpp)
target_include_directories(sj3d_bridge PUBLIC src)
target_link_libraries(sj3d_bridge PUBLIC d3d11 dxgi dxguid d3dcompiler)

add_library(sj3d_core STATIC
    src/core/gpu.cpp src/core/layout.cpp src/core/frame_file.cpp src/core/capture.cpp
    src/core/profile.cpp src/core/paths.cpp
    src/relief/relief.cpp src/relief/interface.cpp src/relief/packer.cpp
    src/relief/colour.cpp
    src/scene/scene.cpp)
target_include_directories(sj3d_core PUBLIC src)
target_link_libraries(sj3d_core PUBLIC
    sj3d_bridge d3d11 dxgi dxguid d3dcompiler windowscodecs ole32 shell32)

# What the capture add-on decides, without a game or ReShade.
add_library(sj3d_watch STATIC src/addon/frame_watch.cpp)
target_include_directories(sj3d_watch PUBLIC src)

set(SYPLAY_RESHADE_DIR "${CMAKE_SOURCE_DIR}/third_party/reshade" CACHE PATH "ReShade SDK and optional runtime for hardware tests")
# The capture add-on itself, when ReShade's headers are there (see README.md).
if(EXISTS "${SYPLAY_RESHADE_DIR}/include/reshade.hpp")
    add_library(sylc_jeux3d MODULE
        src/addon/common.cpp src/addon/addon_d3d11.cpp src/addon/addon_d3d12.cpp
        src/addon/depth_snapshot.cpp src/addon/pass_log.cpp)
    set_target_properties(sylc_jeux3d PROPERTIES PREFIX "" SUFFIX ".addon64")
    target_include_directories(sylc_jeux3d SYSTEM PRIVATE "${SYPLAY_RESHADE_DIR}/include")
    target_link_libraries(sylc_jeux3d PRIVATE sj3d_bridge sj3d_watch)
endif()

foreach(app source engine still record)
    add_executable(sj3d_${app} src/apps/${app}.cpp)
    target_link_libraries(sj3d_${app} PRIVATE sj3d_core)
endforeach()
target_sources(sj3d_engine PRIVATE src/apps/screen.cpp src/apps/nvidia_mode.cpp)
target_link_libraries(sj3d_engine PRIVATE user32 winmm)
target_link_libraries(sj3d_source PRIVATE winmm)

add_executable(sj3d_tests src/apps/nvidia_mode.cpp tests/tests.cpp tests/test_core.cpp tests/test_bridge.cpp tests/test_relief.cpp
    tests/test_bridge_hard.cpp tests/test_relief_hard.cpp
    tests/test_bridge_addon.cpp tests/test_frame_watch.cpp tests/test_addon.cpp
    tests/test_interface.cpp tests/test_markers.cpp tests/test_pacer.cpp tests/test_bridge12.cpp
    tests/test_colour.cpp tests/test_address_table.cpp
    tests/test_plane_state.cpp)
target_link_libraries(sj3d_tests PRIVATE d3d12 sj3d_core sj3d_watch)

# The game the add-on is tried on, with a real ReShade when there is one.
add_executable(sj3d_fakegame tests/fake_game.cpp)
target_link_libraries(sj3d_fakegame PRIVATE sj3d_core user32)
add_executable(sj3d_fakegame12 tests/fake_game12.cpp)
target_link_libraries(sj3d_fakegame12 PRIVATE sj3d_core d3d12 user32)
target_compile_definitions(sj3d_tests PRIVATE
    SJ3D_RESHADE=L"${SYPLAY_RESHADE_DIR}/ReShade64.dll")
add_dependencies(sj3d_tests sj3d_fakegame sj3d_fakegame12 sj3d_record)
if(TARGET sylc_jeux3d)
    add_dependencies(sj3d_tests sylc_jeux3d)
endif()

enable_testing()
add_test(NAME sj3d_tests COMMAND sj3d_tests --warp)

find_program(SYPLAY_PWSH pwsh REQUIRED)
add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/$<CONFIG>/SyPlay3D.exe"
                          "${CMAKE_BINARY_DIR}/$<CONFIG>/SyPlayTests.exe"
    COMMAND "${SYPLAY_PWSH}" -NoProfile -File "${CMAKE_SOURCE_DIR}/tools/build_launcher.ps1"
            -Destination "${CMAKE_BINARY_DIR}/$<CONFIG>"
    DEPENDS tools/build_launcher.ps1 src/launcher/Runtime.cs src/launcher/Session.cs
            src/launcher/Launcher.cs src/launcher/Launcher.xaml src/launcher/Locale.cs
            src/launcher/locales/fr.json tests/LauncherChecks.cs
    VERBATIM)
add_custom_target(syplay_launcher ALL DEPENDS "${CMAKE_BINARY_DIR}/$<CONFIG>/SyPlay3D.exe"
                                             "${CMAKE_BINARY_DIR}/$<CONFIG>/SyPlayTests.exe")
add_dependencies(syplay_launcher sj3d_engine sj3d_source)
if(TARGET sylc_jeux3d)
    add_dependencies(syplay_launcher sylc_jeux3d)
endif()
add_test(NAME syplay_checks COMMAND "${CMAKE_BINARY_DIR}/$<CONFIG>/SyPlayTests.exe")
