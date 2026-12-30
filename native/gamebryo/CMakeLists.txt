# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# 32-bit Gamebryo games (Fallout: New Vegas). Build with -A Win32.
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingGamebryo VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "The Gamebryo backend is 32-bit only: configure with -A Win32")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_definitions(-DWIN32_LEAN_AND_MEAN -DNOMINMAX -D_CRT_SECURE_NO_WARNINGS -DUNICODE -D_UNICODE)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_options(/permissive- /Zc:__cplusplus /MP /W4 /WX)

set(CORE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../cameraunlock-core/cpp)
# native/CMakeLists.txt builds every backend in one tree and adds core and common once, first.
if(NOT TARGET uht_common)
    set(CAMERAUNLOCK_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(CAMERAUNLOCK_BUILD_HOOKS ON CACHE BOOL "" FORCE)
    add_subdirectory(${CORE_DIR} ${CMAKE_BINARY_DIR}/cameraunlock-core)
    foreach(target cameraunlock cameraunlock_hooks minhook)
        if(TARGET ${target})
            target_compile_options(${target} PRIVATE /W3 /WX-)
        endif()
    endforeach()

    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../common ${CMAKE_BINARY_DIR}/common)
endif()

# Discovery decodes x86 with the HDE32 that MinHook carries.
set(HDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../cameraunlock-core/vendor/minhook/src/hde)

add_library(uht_gamebryo_profile STATIC src/gamebryo_profile.cpp)
target_include_directories(uht_gamebryo_profile PUBLIC src)
target_link_libraries(uht_gamebryo_profile PUBLIC uht_common)

# Discovery works on a copy of the image and touches no hooks, so the tests
# run it outside the game.
add_library(uht_gamebryo_discovery STATIC
    src/gamebryo_discovery.cpp
    src/discovery_code.cpp
    src/discovery_anchors.cpp
    src/discovery_commands.cpp
    src/discovery_menus.cpp
    src/discovery_camera.cpp
    src/discovery_hud.cpp
    src/discovery_player.cpp
    src/discovery_aim_pick.cpp
    src/discovery_frame.cpp
    src/discovery_physics.cpp
    src/frame_rate_scan.cpp
)
target_include_directories(uht_gamebryo_discovery PUBLIC src ${HDE_DIR})
target_link_libraries(uht_gamebryo_discovery PUBLIC minhook)

add_library(UniversalHeadTracking.Gamebryo SHARED
    src/backend.cpp
    src/frame_rate.cpp
    src/gamebryo_view.cpp
    src/d3d9_probe.cpp
    src/view_crosshair.cpp
    src/view_cull_fit.cpp
    src/view_eyes.cpp
    src/view_gates.cpp
    src/view_passes.cpp
    src/view_pick.cpp
    src/head_bone.cpp
    src/live.cpp
    src/world_query.cpp
)
uht_backend_entry(UniversalHeadTracking.Gamebryo uht::gamebryo)
set_target_properties(UniversalHeadTracking.Gamebryo PROPERTIES OUTPUT_NAME UniversalHeadTracking.Gamebryo.x86)
target_include_directories(UniversalHeadTracking.Gamebryo PRIVATE src)
target_link_libraries(UniversalHeadTracking.Gamebryo PRIVATE
    uht_gamebryo_discovery
    uht_gamebryo_profile
    uht_common_stereo
    uht_common_marker
    cameraunlock
    cameraunlock_hooks
    minhook
    ws2_32
    d3d9
)
target_link_options(UniversalHeadTracking.Gamebryo PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input and the frame capture into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_sources(UniversalHeadTracking.Gamebryo PRIVATE src/dev_frame.cpp src/dev_trace.cpp)
    target_link_libraries(UniversalHeadTracking.Gamebryo PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself. The build folder is
# laid out as Headstart installs backend/gamebryo/, manifest included.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Gamebryo POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Gamebryo> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Gamebryo>/manifest.toml)

enable_testing()
add_executable(uht_gamebryo_tests tests/gamebryo_tests.cpp)
target_include_directories(uht_gamebryo_tests PRIVATE src)
target_link_libraries(uht_gamebryo_tests PRIVATE uht_gamebryo_discovery uht_gamebryo_profile)
target_compile_definitions(uht_gamebryo_tests PRIVATE UHT_PROFILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_gamebryo_tests)
add_test(NAME gamebryo COMMAND uht_gamebryo_tests)

add_executable(uht_gamebryo_eyes_tests tests/eyes_tests.cpp src/gamebryo_view.cpp src/d3d9_probe.cpp src/view_crosshair.cpp src/view_cull_fit.cpp
    src/view_eyes.cpp src/view_gates.cpp src/view_passes.cpp src/view_pick.cpp src/head_bone.cpp src/live.cpp)
target_include_directories(uht_gamebryo_eyes_tests PRIVATE src ../common/tests)
target_link_libraries(uht_gamebryo_eyes_tests PRIVATE uht_gamebryo_discovery uht_gamebryo_profile uht_common_stereo uht_common_marker cameraunlock
    cameraunlock_hooks minhook ws2_32 d3d9 d3d12)
add_test(NAME gamebryo_eyes COMMAND uht_gamebryo_eyes_tests)
add_test(NAME gamebryo_eyes_ways COMMAND uht_gamebryo_eyes_tests ways)

add_executable(uht_gamebryo_frame_rate_tests tests/frame_rate_tests.cpp src/frame_rate.cpp)
target_include_directories(uht_gamebryo_frame_rate_tests PRIVATE src)
target_link_libraries(uht_gamebryo_frame_rate_tests PRIVATE uht_gamebryo_discovery uht_gamebryo_profile cameraunlock cameraunlock_hooks minhook)
target_compile_definitions(uht_gamebryo_frame_rate_tests PRIVATE UHT_PROFILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_gamebryo_frame_rate_tests)
add_test(NAME gamebryo_frame_rate COMMAND uht_gamebryo_frame_rate_tests)
