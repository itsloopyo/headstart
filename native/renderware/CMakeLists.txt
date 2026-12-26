# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# 32-bit RenderWare games (GTA III, Vice City, San Andreas, Bully). Build with -A Win32.
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingRenderWare VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "The RenderWare backend is 32-bit only: configure with -A Win32")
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

# The profile reader, the code shapes, camera discovery and memory checks: no
# hooks, so the tests and rw_scan run them outside a game.
add_library(uht_rw_core STATIC src/rw_profile.cpp src/rw_layout.cpp src/rw_find.cpp src/rw_camera.cpp src/memory.cpp src/rw_live.cpp src/rw_head.cpp
    src/rw_first_person.cpp src/rw_first_person_skeletons.cpp src/rw_skeleton.cpp src/rw_fxaa_shader.cpp src/rw_copies.cpp src/rw_clip2d.cpp src/rw_lean.cpp src/rw_reticle.cpp
    src/rw_entity_cull_verdicts.cpp src/rw_glow_math.cpp)
target_include_directories(uht_rw_core PUBLIC src)
target_link_libraries(uht_rw_core PUBLIC uht_common cameraunlock d3dcompiler)

add_library(UniversalHeadTracking.RenderWare SHARED
    src/backend.cpp
    src/rw_view.cpp
    src/rw_frame_view.cpp
    src/rw_frame_rate.cpp
    src/rw_walk.cpp
    src/rw_fxaa.cpp
    src/rw_hook.cpp
    src/rw_pose_setup.cpp
    ../common/src/d3d9_reset.cpp
    src/rw_video_modes.cpp
    src/rw_widescreen.cpp
    src/rw_entity_cull.cpp
    src/rw_glow.cpp
)
uht_backend_entry(UniversalHeadTracking.RenderWare uht::rw)
set_target_properties(UniversalHeadTracking.RenderWare PROPERTIES OUTPUT_NAME UniversalHeadTracking.RenderWare.x86)
target_include_directories(UniversalHeadTracking.RenderWare PRIVATE src)
target_link_libraries(UniversalHeadTracking.RenderWare PRIVATE uht_rw_core cameraunlock cameraunlock_hooks minhook ws2_32 delayimp)
target_link_options(UniversalHeadTracking.RenderWare PRIVATE /MAP /DELAYLOAD:d3dcompiler_47.dll)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.RenderWare PRIVATE uht_common_dev_input d3d9)
    target_sources(UniversalHeadTracking.RenderWare PRIVATE src/dev_frame.cpp src/dev_watch.cpp ../common/src/dev_frame9.cpp)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself. The build folder is
# laid out as Headstart installs backend/renderware/, manifest included.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.RenderWare POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.RenderWare> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.RenderWare>/manifest.toml)

enable_testing()
add_executable(uht_rw_tests tests/renderware_tests.cpp)
target_include_directories(uht_rw_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_rw_tests PRIVATE uht_rw_core delayimp)
# Linked as the backend is, so a system without d3dcompiler_47.dll fails the FXAA test with
# Compile's reason instead of the whole run failing to start.
target_link_options(uht_rw_tests PRIVATE /DELAYLOAD:d3dcompiler_47.dll)
target_compile_definitions(uht_rw_tests PRIVATE UHT_PROFILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_rw_tests)
add_test(NAME renderware COMMAND uht_rw_tests)

# rw_scan runs a profile's [[find]] shapes over a game's exe file.
add_executable(rw_scan tools/rw_scan.cpp)
target_link_libraries(rw_scan PRIVATE uht_rw_core)
