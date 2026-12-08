# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingUnreal2 VERSION 0.1.0 LANGUAGES C CXX)

# Unreal Engine 1, 2 and 2.5 games (Deus Ex, Thief: Deadly Shadows, POSTAL 2,
# BioShock and BioShock 2 and their remasters) are all 32-bit.
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "The Unreal 1/2 backend is for 32-bit games. Configure with -A Win32.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_definitions(-DWIN32_LEAN_AND_MEAN -DNOMINMAX -D_CRT_SECURE_NO_WARNINGS -DUNICODE -D_UNICODE)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_options(/permissive- /Zc:__cplusplus /MP /W4 /WX)

set(CORE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../cameraunlock-core/cpp)
enable_testing()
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

# Discovery and reflection: everything that reads an image or objects without
# hooking, so the probe runs it on modules on disk and the tests on objects
# they build. The 32-bit PE reader (RTTI vtables, code walks) is the Source
# backend's.
add_library(uht_unreal2_core STATIC
    src/profile.cpp
    src/path.cpp
    src/path_reader.cpp
    src/reflection.cpp
    src/calibrate.cpp
    src/frame.cpp
    src/swf_root.cpp
    src/scene_frame.cpp
    src/discovery.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../source/src/image.cpp
)
target_include_directories(uht_unreal2_core PUBLIC src ${CMAKE_CURRENT_SOURCE_DIR}/../source/src)
target_include_directories(uht_unreal2_core PRIVATE ${CORE_DIR}/../vendor/minhook/src)
target_link_libraries(uht_unreal2_core PUBLIC uht_common PRIVATE minhook)

add_executable(uht_unreal2_probe tools/probe.cpp)
target_link_libraries(uht_unreal2_probe PRIVATE uht_unreal2_core)

add_executable(uht_unreal2_tests tests/unreal2_tests.cpp)
target_include_directories(uht_unreal2_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_unreal2_tests PRIVATE uht_unreal2_core)
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
target_compile_definitions(uht_unreal2_tests PRIVATE UHT_PROFILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_unreal2_tests)
add_test(NAME unreal2 COMMAND uht_unreal2_tests)

add_library(UniversalHeadTracking.Unreal2 SHARED
    src/dllmain.cpp
    src/backend.cpp
    src/session.cpp
    src/player_view.cpp
    src/gates.cpp
    src/lean_trace.cpp
    src/follow.cpp
    src/reticle.cpp
    src/reticle_window.cpp
    src/reticle_material.cpp
    src/reticle_flash.cpp
    src/worn.cpp
    src/head_turn.cpp
)
target_link_libraries(UniversalHeadTracking.Unreal2 PRIVATE
    uht_unreal2_core
    uht_common
    cameraunlock
    cameraunlock_hooks
    minhook
    ws2_32
)
target_link_options(UniversalHeadTracking.Unreal2 PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_sources(UniversalHeadTracking.Unreal2 PRIVATE src/dev_console.cpp)
    target_link_libraries(UniversalHeadTracking.Unreal2 PRIVATE uht_common_dev_input)
endif()
# The build folder is laid out as Headstart installs backend/unreal2/, manifest included.
add_custom_command(TARGET UniversalHeadTracking.Unreal2 POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Unreal2> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Unreal2>/manifest.toml)
