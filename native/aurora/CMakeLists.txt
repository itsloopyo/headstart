# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# CD Projekt's Aurora engine for The Witcher: Enhanced Edition, 32-bit. Build with -A Win32.
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingAurora VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "The Witcher backend is 32-bit only: configure with -A Win32")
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

# The game's code is read with the Lionhead backend's x86 reader. The camera's
# frame is taken to be the Odyssey backend's (../odyssey/src/odyssey_math.h),
# Aurora's descendant; that Aurora keeps it the same way is unproven until a
# run in the game.
set(LIONHEAD_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../lionhead)
set(ODYSSEY_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../odyssey)
add_library(uht_aurora_discovery STATIC ${LIONHEAD_DIR}/src/code.cpp src/discover.cpp)
target_include_directories(uht_aurora_discovery PUBLIC src ${LIONHEAD_DIR}/src)
target_link_libraries(uht_aurora_discovery PUBLIC cameraunlock_hooks minhook)

add_library(UniversalHeadTracking.Aurora SHARED
    src/backend.cpp
    src/game.cpp
    src/view.cpp
    src/lean.cpp
    src/profile.cpp
)
uht_backend_entry(UniversalHeadTracking.Aurora uht::aurora)
set_target_properties(UniversalHeadTracking.Aurora PROPERTIES OUTPUT_NAME UniversalHeadTracking.Aurora.x86)
target_include_directories(UniversalHeadTracking.Aurora PRIVATE src ${ODYSSEY_DIR}/src)
target_link_libraries(UniversalHeadTracking.Aurora PRIVATE uht_aurora_discovery uht_common cameraunlock cameraunlock_hooks minhook ws2_32)
target_link_options(UniversalHeadTracking.Aurora PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input and the frame capture into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Aurora PRIVATE uht_common_dev_input d3d9)
    target_sources(UniversalHeadTracking.Aurora PRIVATE src/dev_frame.cpp)
endif()
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Aurora POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Aurora> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Aurora>/manifest.toml)

enable_testing()
add_executable(uht_aurora_tests tests/aurora_tests.cpp src/profile.cpp)
target_include_directories(uht_aurora_tests PRIVATE src ${ODYSSEY_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_aurora_tests PRIVATE uht_common uht_aurora_discovery)
target_compile_definitions(uht_aurora_tests PRIVATE UHT_AURORA_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_aurora_tests)
add_test(NAME aurora COMMAND uht_aurora_tests)
