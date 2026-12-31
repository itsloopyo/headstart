# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# The engine-neutral layer every native backend links: the pose path from the
# tracker to a view (in the shared frame, view_types.h), the trackers, config,
# hotkeys and the profile sections every engine shares. native/shared adds it once for
# every backend in the tree; a backend configured on its own adds it after cameraunlock-core.
# It builds for x64 and Win32 alike.

add_library(uht_common STATIC
    src/pose.cpp
    src/pose_applier.cpp
    src/aim_hold.cpp
    src/game_fov.cpp
    src/trackers.cpp
    src/hotkeys.cpp
    src/config.cpp
    src/profile_shared.cpp
    src/anticheat_guard.cpp
    src/paths.cpp
    src/ansi_path.cpp
    src/wine_host.cpp
    src/raw_mouse.cpp
    src/game_screen.cpp
)
target_include_directories(uht_common PUBLIC src ${CORE_DIR}/include)
target_include_directories(uht_common SYSTEM PUBLIC vendor/tomlplusplus)
target_link_libraries(uht_common PUBLIC cameraunlock)
# paths.cpp: SHGetKnownFolderPath and CoTaskMemFree. anticheat_guard.cpp: NtQuerySystemInformation.
target_link_libraries(uht_common PRIVATE shell32 ole32 ntdll)
# A dev build is a backend's own tree configured with -DUHT_DEV_INPUT=ON (RE's with
# -DUHT_RE_DEV_INPUT=ON); there the pose is logged each time the head settles, for a test to read.
if(UHT_DEV_INPUT OR UHT_RE_DEV_INPUT)
    target_compile_definitions(uht_common PRIVATE UHT_DEV_INPUT)
endif()

# A backend DLL's entry (src/backend_entry.cpp): DllMain starts a thread that opens the
# game's log and calls <namespace>::RunBackend(HMODULE), which the backend defines.
function(uht_backend_entry target namespace)
    target_sources(${target} PRIVATE ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/backend_entry.cpp)
    target_compile_definitions(${target} PRIVATE UHT_BACKEND_NAMESPACE=${namespace} UHT_BACKEND_NAME="${target}")
endfunction()

# Dev builds only: the game takes keyboard and mouse from a command file.
add_library(uht_common_dev_input STATIC EXCLUDE_FROM_ALL src/dev_input.cpp)
target_include_directories(uht_common_dev_input PUBLIC src ${CORE_DIR}/include)
target_link_libraries(uht_common_dev_input PUBLIC cameraunlock cameraunlock_hooks minhook)
target_compile_definitions(uht_common_dev_input PUBLIC UHT_DEV_INPUT)

# The free look aim marker on core's D3D9/11/12 overlays, for a backend that
# draws one. The Direct3D DLLs are delay-loaded: a backend that does not name
# its renderer gets the one the game has loaded, so it must not load them itself.
add_library(uht_common_marker STATIC EXCLUDE_FROM_ALL src/aim_marker_overlay.cpp src/aim_marker_d3d9.cpp)
target_include_directories(uht_common_marker PUBLIC src ${CORE_DIR}/include)
target_link_libraries(uht_common_marker PUBLIC cameraunlock minhook delayimp)
target_link_options(uht_common_marker INTERFACE /DELAYLOAD:d3d9.dll /DELAYLOAD:d3d11.dll /DELAYLOAD:d3d12.dll /DELAYLOAD:dxgi.dll
    /DELAYLOAD:d3dcompiler_47.dll)

# 3D: the game's two eyes packed into what a 3D display takes (src/stereo), or handed to HeadStart's app
# for a player who stands inside the game (src/vr). The Direct3D and compiler DLLs are delay-loaded, as
# the marker's are.
add_library(uht_common_stereo STATIC EXCLUDE_FROM_ALL src/stereo/stereo_settings.cpp src/stereo/d3d12_bridge.cpp src/stereo/stereo_d3d11.cpp
    src/stereo/stereo_d3d12.cpp src/stereo/stereo_d3d9.cpp src/stereo/stereo_presenter_d3d9.cpp src/stereo/stereo_split_d3d9.cpp src/stereo/d3d9_bridge.cpp src/stereo/d3d9_shared.cpp src/stereo/gl_bridge.cpp src/stereo/vk_bridge.cpp
    src/d3d9_reset.cpp src/d3d9_borderless.cpp src/d3d9_gamma.cpp src/stereo/view_quad_d3d9.cpp src/stereo/stereo_turns_d3d9.cpp src/stereo/stereo_larger_d3d9.cpp
    src/stereo/stereo_pointer.cpp src/stereo/stereo_frames.cpp src/stereo/stereo_presenter.cpp src/stereo/stereo_share.cpp src/stereo/stereo_split_d3d11.cpp
    src/stereo/stereo_split_d3d12.cpp
    src/stereo/stereo_window.cpp
    src/vr/headset.cpp src/vr/vr_view.cpp src/vr/vr_publisher_d3d9.cpp src/vr/vr_publisher_d3d11.cpp src/vr/vr_publisher_d3d12.cpp src/unity_vr_frames.cpp)
target_include_directories(uht_common_stereo PUBLIC src ${CORE_DIR}/include)
target_link_libraries(uht_common_stereo PUBLIC uht_common cameraunlock cameraunlock_hooks minhook d3d11 dxgi d3dcompiler delayimp)
target_link_options(uht_common_stereo INTERFACE /DELAYLOAD:d3d11.dll /DELAYLOAD:dxgi.dll /DELAYLOAD:d3dcompiler_47.dll)
if(UHT_DEV_INPUT OR UHT_RE_DEV_INPUT)
    target_compile_definitions(uht_common_stereo PRIVATE UHT_DEV_INPUT)
endif()
add_executable(uht_common_stereo_tests tests/stereo_tests.cpp)
target_link_libraries(uht_common_stereo_tests PRIVATE uht_common_stereo d3d12)
add_test(NAME common_stereo COMMAND uht_common_stereo_tests)
add_executable(uht_common_stereo9_tests tests/stereo9_tests.cpp)
target_link_libraries(uht_common_stereo9_tests PRIVATE uht_common_stereo d3d9 d3d12)
add_test(NAME common_stereo9 COMMAND uht_common_stereo9_tests)
add_executable(uht_common_vr_tests tests/vr_tests.cpp)
target_link_libraries(uht_common_vr_tests PRIVATE uht_common_stereo uht_common_marker d3d9 d3d12)
add_test(NAME common_vr COMMAND uht_common_vr_tests)
# What is chosen once for a process, for a game on Direct3D 9 or 12.
add_test(NAME common_vr_d3d11 COMMAND uht_common_vr_tests d3d11)
add_test(NAME common_vr_d3d9 COMMAND uht_common_vr_tests d3d9)
add_test(NAME common_vr_d3d9_vsync COMMAND uht_common_vr_tests d3d9-vsync)
add_test(NAME common_vr_d3d9_own COMMAND uht_common_vr_tests d3d9-own)
add_test(NAME common_vr_d3d12 COMMAND uht_common_vr_tests d3d12)
add_test(NAME common_vr_d3d12_followed COMMAND uht_common_vr_tests d3d12 followed)
add_test(NAME common_vr_d3d12_unseen COMMAND uht_common_vr_tests d3d12-unseen)
add_test(NAME common_vr_d3d12_moved COMMAND uht_common_vr_tests d3d12-moved)
set_tests_properties(common_vr_d3d12_moved PROPERTIES TIMEOUT 120)
add_executable(uht_common_vr_gl_tests tests/vr_gl_tests.cpp)
target_link_libraries(uht_common_vr_gl_tests PRIVATE uht_common_stereo uht_common_marker opengl32)
add_test(NAME common_vr_gl COMMAND uht_common_vr_gl_tests)
set_tests_properties(common_vr_gl PROPERTIES SKIP_RETURN_CODE 77)
if(NOT CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    add_executable(uht_common_vk_tests tests/vk_bridge_tests.cpp)
    target_link_libraries(uht_common_vk_tests PRIVATE uht_common_stereo uht_common_marker)
    add_test(NAME common_vk COMMAND uht_common_vk_tests)
    set_tests_properties(common_vk PROPERTIES SKIP_RETURN_CODE 77)
endif()

add_executable(uht_common_tests tests/common_tests.cpp)
target_link_libraries(uht_common_tests PRIVATE uht_common)
add_test(NAME common COMMAND uht_common_tests)
# A dev build logs the pose and a flickering contact more often, and the tests expect what this build does.
if(UHT_DEV_INPUT OR UHT_RE_DEV_INPUT)
    target_compile_definitions(uht_common_tests PRIVATE UHT_DEV_INPUT)
endif()
# The options files Headstart's editor writes, read here as a backend reads them.
target_compile_definitions(uht_common_tests PRIVATE UHT_APP_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/../../crates/headstart-core/tests/fixtures"
    UHT_NATIVE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/..")
