cmake_minimum_required(VERSION 3.25)
project(SyPlay3D VERSION 0.7.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Static: the capture add-on lives in other people's processes, which may bring an
# older C++ library of their own.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/W4;/WX;/utf-8;/permissive-;/EHsc>")
add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)

# The bridge alone: what a game's capture add-on links. No file, no shader
# folder, nothing that belongs to the engine.
add_library(sj3d_bridge STATIC
    src/bridge/producer_base.cpp src/bridge/producer.cpp src/bridge/producer12.cpp src/bridge/own_views.cpp src/bridge/wide_window.cpp
    src/bridge/consumer.cpp src/bridge/survey12.cpp src/core/layer_analysis.cpp
    src/bridge/signals12.cpp src/bridge/witness_worker.cpp src/core/depth_signals.cpp src/core/surface_memory.cpp)
target_include_directories(sj3d_bridge PUBLIC src)
target_link_libraries(sj3d_bridge PUBLIC d3d11 dxgi dxguid d3dcompiler)

add_library(sj3d_core STATIC
    src/core/gpu.cpp src/core/process.cpp src/core/unreal_stereo.cpp src/core/layout.cpp src/core/frame_file.cpp src/core/capture.cpp
    src/core/profile.cpp src/core/paths.cpp src/core/journal_file.cpp src/core/autocalibrate.cpp src/core/learned_game.cpp
    src/relief/layers.cpp src/relief/autocorrect.cpp src/relief/steady.cpp src/relief/inertia.cpp
    src/relief/relief.cpp src/relief/interface.cpp src/relief/markers.cpp src/relief/interface_lift.cpp src/relief/packer.cpp src/relief/side_by_side.cpp src/relief/views_watch.cpp
    src/relief/colour.cpp src/relief/framegen.cpp src/relief/nvidia_flow.cpp src/relief/embedded_hud.cpp
    src/relief/hud_text.cpp src/relief/text_reader.cpp src/relief/text_boxes.cpp
    src/relief/ocr_client.cpp src/scene/scene.cpp)
add_executable(sj3d_ocr src/apps/ocr.cpp src/relief/text_boxes.cpp)
target_include_directories(sj3d_ocr PRIVATE src)
target_link_libraries(sj3d_ocr PRIVATE runtimeobject ole32)
target_include_directories(sj3d_core PUBLIC src)
# Compile the embedded-HUD kernels once, outside the presentation loop. Keep
# the editable HLSL in the package for runtime reload and diagnostics.
add_executable(sj3d_build_hud tools/compile_hud.cpp)
target_link_libraries(sj3d_build_hud PRIVATE d3dcompiler)
set(hud_header "${CMAKE_CURRENT_BINARY_DIR}/generated/hud_programs.inc")
add_custom_command(OUTPUT "${hud_header}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
    COMMAND sj3d_build_hud "${CMAKE_CURRENT_SOURCE_DIR}/shaders" "${hud_header}"
    DEPENDS sj3d_build_hud shaders/embedded_hud.hlsl shaders/guide.hlsl
    VERBATIM)
target_sources(sj3d_core PRIVATE "${hud_header}")
target_include_directories(sj3d_core PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
set_source_files_properties(src/relief/nvidia_flow.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_SOURCE_DIR}/third_party/nvof")
target_link_libraries(sj3d_core PUBLIC
    sj3d_bridge d3d11 dxgi dxguid d3dcompiler windowscodecs ole32 shell32 runtimeobject)

# What the capture add-on decides, without a game or ReShade.
add_library(sj3d_watch STATIC src/addon/frame_watch.cpp)
target_include_directories(sj3d_watch PUBLIC src)

set(SYPLAY_RESHADE_DIR "${CMAKE_SOURCE_DIR}/third_party/reshade" CACHE PATH "ReShade headers and optional runtimes for hardware tests")
# The capture add-on itself, when ReShade's headers are there (see README.md).
if(EXISTS "${SYPLAY_RESHADE_DIR}/include/reshade.hpp")
    add_library(sylc_jeux3d MODULE
        src/addon/common.cpp src/addon/addon_d3d11.cpp src/addon/addon_d3d12.cpp
        src/addon/depth_snapshot.cpp src/addon/pass_log.cpp src/addon/step_trace.cpp
        src/addon/weapon_eyes.cpp src/addon/indirect_hook.cpp src/addon/nanite_eyes.cpp)
    set_target_properties(sylc_jeux3d PROPERTIES PREFIX "" SUFFIX ".addon64")
    target_include_directories(sylc_jeux3d SYSTEM PRIVATE "${SYPLAY_RESHADE_DIR}/include")
    target_link_libraries(sylc_jeux3d PRIVATE sj3d_bridge sj3d_watch)
endif()

# CPU-only decision replay. No graphics, add-on or installed game needed.
add_executable(sj3d_decisions src/apps/decisions.cpp src/core/frame_file.cpp src/core/layer_analysis.cpp)
target_include_directories(sj3d_decisions PRIVATE src)

foreach(app source engine still record autocalibrate framegen)
    add_executable(sj3d_${app} src/apps/${app}.cpp)
    target_link_libraries(sj3d_${app} PRIVATE sj3d_core)
endforeach()
target_sources(sj3d_engine PRIVATE src/apps/views_of.cpp src/apps/own_views_route.cpp src/apps/screen.cpp src/apps/nvidia_mode.cpp src/apps/leia.cpp
                                   src/apps/live_calibration.cpp src/apps/learned_memory.cpp src/apps/calibration_display.cpp src/apps/screen_card.cpp
                                   src/apps/leia_output.cpp src/apps/katanga_output.cpp src/apps/flat_capture.cpp)
add_library(sj3d_shutter STATIC src/apps/vblank_clock.cpp src/apps/sequential_output.cpp
    src/apps/eye_light.cpp src/apps/leap_glasses.cpp)
target_link_libraries(sj3d_shutter PUBLIC sj3d_core winusb cfgmgr32)
target_link_libraries(sj3d_engine PRIVATE sj3d_shutter user32 gdi32 winmm advapi32 bcrypt)
add_dependencies(sj3d_engine sj3d_ocr)
# The emitter the engine gives a prepared Leap Motion, beside the engine as in the package (runtime/leap).
add_custom_command(TARGET sj3d_engine POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_SOURCE_DIR}/src/leap/firmware/emitter.img"
            "$<TARGET_FILE_DIR:sj3d_engine>/leap/emitter.img"
    VERBATIM)
target_link_libraries(sj3d_source PRIVATE winmm)

# The single release includes this adapter. Keeping the vendor imports in
# a dynamically loaded DLL lets every other display work without SR Platform.
set(LEIASR_SDK "" CACHE PATH "Root of the native Windows x64 LeiaSR SDK")
set(sr_root "${LEIASR_SDK}")
if(NOT sr_root)
    file(GLOB sr_headers CONFIGURE_DEPENDS
        "${CMAKE_SOURCE_DIR}/third_party/leiasr/include/sr/weaver/dx11weaver.h"
        "${CMAKE_SOURCE_DIR}/third_party/leiasr/*/include/sr/weaver/dx11weaver.h")
    list(LENGTH sr_headers sr_count)
    if(sr_count GREATER 1)
        message(FATAL_ERROR "Multiple LeiaSR SDKs. Select one with -DLEIASR_SDK=...")
    elseif(sr_count EQUAL 1)
        get_filename_component(sr_root "${sr_headers}/../../../.." ABSOLUTE)
    endif()
endif()
if(sr_root)
    if(NOT EXISTS "${sr_root}/include/sr/weaver/dx11weaver.h" OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
        message(FATAL_ERROR "Expected a native x64 LeiaSR SDK at ${sr_root}")
    endif()
    add_library(SyPlayLeiaSR MODULE src/apps/leia_sdk.cpp)
    target_include_directories(SyPlayLeiaSR PRIVATE src)
    target_include_directories(SyPlayLeiaSR SYSTEM PRIVATE
        "${sr_root}/include" "${sr_root}/third_party/OpenCV/include")
    foreach(lib SimulatedRealityCore SimulatedRealityDisplays SimulatedRealityDirectX)
        if(NOT EXISTS "${sr_root}/lib/${lib}.lib")
            message(FATAL_ERROR "Missing LeiaSR library: ${sr_root}/lib/${lib}.lib")
        endif()
        target_link_libraries(SyPlayLeiaSR PRIVATE "${sr_root}/lib/${lib}.lib")
    endforeach()
    # The SR headers instantiate cv::String even when only using the weaver.
    # Import the same library as the SDK's simulatedrealityConfig.cmake.
    target_link_libraries(SyPlayLeiaSR PRIVATE d3d11 user32
        "${sr_root}/third_party/OpenCV/lib/x64/opencv_world343.lib")
    configure_file("${sr_root}/License.txt" "${CMAKE_BINARY_DIR}/LeiaSR-License.txt" COPYONLY)
    add_dependencies(sj3d_engine SyPlayLeiaSR)
    message(STATUS "Building native LeiaSR adapter from ${sr_root}")
else()
    message(STATUS "No LeiaSR SDK. Development targets only. Packaging requires the Windows x64 SDK.")
endif()

# What prepares a Leap Motion for the shutter glasses (src/leap). The image it writes is the proven file, byte for
# byte, carried as an array. Everything but the real device is in the library, so the tests run without any Leap.
set(leap_image "${CMAKE_SOURCE_DIR}/src/leap/firmware/leap_slot0-libre.img")
add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/leap_image.cpp"
    COMMAND "${CMAKE_COMMAND}" "-DINPUT=${leap_image}" "-DOUTPUT=${CMAKE_BINARY_DIR}/leap_image.cpp"
            -DHEADER=leap/image.h -DSPACE=sj3d::leaptool -DNAME=kImage -P "${CMAKE_SOURCE_DIR}/tools/embed.cmake"
    DEPENDS "${leap_image}" tools/embed.cmake
    VERBATIM)
add_library(sj3d_leaptool STATIC src/leap/image.cpp src/leap/sha256.cpp src/leap/store.cpp src/leap/prepare.cpp
    "${CMAKE_BINARY_DIR}/leap_image.cpp")
target_include_directories(sj3d_leaptool PUBLIC src)
target_link_libraries(sj3d_leaptool PUBLIC bcrypt)
# The tool itself: the real device and the command line. It writes to a Leap Motion; no test ever runs it.
add_executable(SyPlayLeap src/leap/main.cpp src/leap/real_device.cpp)
target_compile_definitions(SyPlayLeap PRIVATE SYPLAY_VERSION="${PROJECT_VERSION}")
target_link_libraries(SyPlayLeap PRIVATE sj3d_leaptool sj3d_core mf mfplat mfreadwrite mfuuid ole32 strmiids bcrypt
    winusb cfgmgr32)

add_executable(sj3d_tests src/apps/nvidia_mode.cpp tests/tests.cpp tests/test_decisions.cpp tests/test_core.cpp tests/test_bridge.cpp tests/test_relief.cpp
    tests/test_aurea.cpp tests/test_bubbles.cpp tests/test_witness.cpp tests/test_flat_capture.cpp tests/test_hdr_edges.cpp
    tests/test_bridge_hard.cpp tests/test_relief_hard.cpp tests/test_autocorrect.cpp tests/test_continuity.cpp tests/test_conviction.cpp
    src/addon/depth_snapshot.cpp
    src/addon/step_trace.cpp
    src/addon/weapon_eyes.cpp src/addon/indirect_hook.cpp src/addon/nanite_eyes.cpp
    tests/test_bridge_addon.cpp tests/test_frame_watch.cpp tests/test_addon.cpp
    tests/test_interface.cpp tests/test_interface_lift.cpp tests/test_parts.cpp tests/test_embedded_hud.cpp tests/test_hud_text.cpp tests/test_layers.cpp tests/test_steady.cpp tests/test_inertia.cpp tests/test_markers.cpp tests/test_pacer.cpp tests/test_bridge12.cpp
    tests/test_colour.cpp tests/test_address_table.cpp tests/test_autocalibrate.cpp tests/test_learned_game.cpp tests/test_framegen.cpp
    tests/test_plane_state.cpp tests/test_leia.cpp src/apps/leia_output.cpp src/apps/live_calibration.cpp src/apps/learned_memory.cpp
    src/apps/calibration_display.cpp src/apps/screen_card.cpp src/apps/flat_capture.cpp src/apps/katanga_output.cpp src/apps/views_of.cpp src/apps/own_views_route.cpp
    tests/test_katanga.cpp tests/test_side_by_side.cpp tests/test_process.cpp tests/test_unreal_stereo.cpp tests/test_own_views.cpp tests/test_own_views_route.cpp tests/test_step_trace.cpp tests/test_weapon_eyes.cpp tests/test_nanite_eyes.cpp tests/test_wide_window.cpp tests/test_sequential.cpp tests/test_leap_glasses.cpp tests/test_leap_tool.cpp)
target_link_libraries(sj3d_tests PRIVATE d3d12 sj3d_shutter sj3d_core sj3d_watch sj3d_leaptool user32 gdi32)

# The renderer remains buildable without the CUDA toolkit. Only the engine
# and the hardware tests link the optional pass, never the game's add-on.
option(SYPLAY_CUDA "Build the optional CUDA stereo background pass" OFF)
if(SYPLAY_CUDA)
    enable_language(CUDA)
    find_package(CUDAToolkit 12 REQUIRED)
    add_library(sj3d_cuda STATIC src/relief/cuda_gap.cu src/relief/cuda_gap.cpp)
    target_include_directories(sj3d_cuda PRIVATE src)
    set_target_properties(sj3d_cuda PROPERTIES CUDA_STANDARD 17 CUDA_STANDARD_REQUIRED YES
        CUDA_ARCHITECTURES "75-real;80-real;89" CUDA_RUNTIME_LIBRARY Static)
    target_link_libraries(sj3d_cuda PUBLIC sj3d_core CUDA::cudart_static)
    target_link_libraries(sj3d_engine PRIVATE sj3d_cuda)
    target_compile_definitions(sj3d_engine PRIVATE SJ3D_CUDA_GAPS)
    target_sources(sj3d_tests PRIVATE tests/test_cuda_gap.cpp)
    target_link_libraries(sj3d_tests PRIVATE sj3d_cuda)
endif()

# The game the add-on is tried on, with a real ReShade when there is one.
add_executable(sj3d_fakegame tests/fake_game.cpp)
target_link_libraries(sj3d_fakegame PRIVATE sj3d_core user32)
add_executable(sj3d_fakegame12 tests/fake_game12.cpp)
target_link_libraries(sj3d_fakegame12 PRIVATE sj3d_core d3d12 user32)
target_compile_definitions(sj3d_tests PRIVATE
    SJ3D_OLED_JOURNAL=L"${CMAKE_SOURCE_DIR}/tests/oled_journal.txt"
    SJ3D_RESHADE69=L"${SYPLAY_RESHADE_DIR}/ReShade64-6.9.1.dll"
    SJ3D_RESHADE=L"${SYPLAY_RESHADE_DIR}/ReShade64.dll")
add_dependencies(sj3d_tests sj3d_fakegame sj3d_fakegame12 sj3d_record sj3d_engine)
if(TARGET sylc_jeux3d)
    add_dependencies(sj3d_tests sylc_jeux3d)
endif()

enable_testing()
add_test(NAME sj3d_tests COMMAND sj3d_tests)

find_program(SYPLAY_PWSH pwsh REQUIRED)
if(TARGET sylc_jeux3d)
    set(SYPLAY_ADDON_DEPENDENCY sylc_jeux3d)
endif()
add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/$<CONFIG>/SyPlay3D.exe"
                          "${CMAKE_BINARY_DIR}/$<CONFIG>/SyPlayTests.exe"
                          "${CMAKE_BINARY_DIR}/$<CONFIG>/SyPlayOLEDTests.exe"
    COMMAND "${SYPLAY_PWSH}" -NoProfile -File "${CMAKE_SOURCE_DIR}/tools/build_launcher.ps1"
            -Destination "${CMAKE_BINARY_DIR}/$<CONFIG>"
    DEPENDS tools/build_launcher.ps1 src/launcher/Runtime.cs src/launcher/Session.cs src/launcher/Games.cs
            src/launcher/Addon.cs src/launcher/Profiles.cs profiles/official.txt ${SYPLAY_ADDON_DEPENDENCY}
            src/launcher/Launcher.cs src/launcher/Launcher.xaml src/launcher/Locale.cs src/launcher/Glasses.cs
            src/launcher/LeiaSettings.cs src/launcher/LeapTool.cs src/launcher/OwnViews.cs src/launcher/GameIni.cs src/launcher/Manage.cs
            src/launcher/Library.cs src/launcher/Artwork.cs src/launcher/Gamepad.cs src/launcher/Chrome.cs
            src/launcher/locales/fr.json tests/LauncherChecks.cs src/oled/ShutterOptions.cs
            src/oled/Texts.cs src/oled/Model.cs src/oled/Engine.cs src/oled/Oled.cs
            src/oled/Oled.xaml tests/OledChecks.cs tests/oled_journal.txt
    VERBATIM)
add_custom_target(syplay_launcher ALL DEPENDS "${CMAKE_BINARY_DIR}/$<CONFIG>/SyPlay3D.exe"
                                             "${CMAKE_BINARY_DIR}/$<CONFIG>/SyPlayOLEDTests.exe"
                                             "${CMAKE_BINARY_DIR}/$<CONFIG>/SyPlayTests.exe")
add_dependencies(syplay_launcher sj3d_engine sj3d_source sj3d_autocalibrate)
if(TARGET sylc_jeux3d)
    add_dependencies(syplay_launcher sylc_jeux3d)
    add_test(NAME syplay_checks COMMAND "${CMAKE_BINARY_DIR}/$<CONFIG>/SyPlayTests.exe")
endif()

add_test(NAME syplay_oled_checks COMMAND "${CMAKE_BINARY_DIR}/$<CONFIG>/SyPlayOLEDTests.exe")
