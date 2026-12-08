# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# CD Projekt RED's REDengine 3 (The Witcher 3: Wild Hunt). Build with -A x64.
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingRed3 VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "The REDengine 3 backend is 64-bit only: configure with -A x64")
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

# What the backend finds in the game's code, a library of its own so red3_scan
# reads a copy of the exe the same way.
add_library(uht_red3_discovery STATIC src/discover.cpp)
# red_math.h, the frame REDengine 2 and 3 share.
target_include_directories(uht_red3_discovery PUBLIC src ${CMAKE_CURRENT_SOURCE_DIR}/../red_common)
target_link_libraries(uht_red3_discovery PUBLIC cameraunlock)

add_library(UniversalHeadTracking.Red3 SHARED
    src/backend.cpp
    src/body.cpp
    src/game.cpp
    src/view.cpp
    src/lean.cpp
    src/markers.cpp
    src/profile.cpp
)
uht_backend_entry(UniversalHeadTracking.Red3 uht::red3)
target_include_directories(UniversalHeadTracking.Red3 PRIVATE src)
target_link_libraries(UniversalHeadTracking.Red3 PRIVATE uht_red3_discovery uht_common cameraunlock cameraunlock_hooks minhook ws2_32)
target_link_options(UniversalHeadTracking.Red3 PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Red3 PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Red3 POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Red3> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Red3>/manifest.toml)

enable_testing()
add_executable(uht_red3_tests tests/red3_tests.cpp src/profile.cpp)
target_include_directories(uht_red3_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_red3_tests PRIVATE uht_common uht_red3_discovery)
target_compile_definitions(uht_red3_tests PRIVATE UHT_RED3_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_red3_tests)
add_test(NAME red3 COMMAND uht_red3_tests)
# red3_scan <witcher3.exe> prints what the backend's discovery finds in an exe.
add_executable(red3_scan tools/red3_scan.cpp)
target_link_libraries(red3_scan PRIVATE uht_red3_discovery)
