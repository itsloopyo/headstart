# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Avalanche Engine 2.0 for Just Cause 2. Build with -A Win32.
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingAvalanche2 VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "The Avalanche Engine 2 backend is 32-bit only: configure with -A Win32")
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

# What the backend finds in the game's code, a library of its own so avalanche2_scan
# reads the exe file mapped from disk the same way.
# Instructions are walked with MinHook's own x86 decoder.
set(HDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../cameraunlock-core/vendor/minhook/src/hde)
add_library(uht_avalanche2_discovery STATIC src/discover.cpp)
target_include_directories(uht_avalanche2_discovery PUBLIC src ${HDE_DIR})
target_link_libraries(uht_avalanche2_discovery PUBLIC cameraunlock minhook)

add_library(UniversalHeadTracking.Avalanche2 SHARED
    src/backend.cpp
    src/game.cpp
    src/view.cpp
    src/crosshair.cpp
    src/lean.cpp
    src/profile.cpp
)
uht_backend_entry(UniversalHeadTracking.Avalanche2 uht::avalanche2)
set_target_properties(UniversalHeadTracking.Avalanche2 PROPERTIES OUTPUT_NAME UniversalHeadTracking.Avalanche2.x86)
target_include_directories(UniversalHeadTracking.Avalanche2 PRIVATE src)
target_link_libraries(UniversalHeadTracking.Avalanche2 PRIVATE uht_avalanche2_discovery uht_common cameraunlock cameraunlock_hooks minhook ws2_32)
target_link_options(UniversalHeadTracking.Avalanche2 PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Avalanche2 PRIVATE uht_common_dev_input)
endif()
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Avalanche2 POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Avalanche2>/manifest.toml
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Avalanche2> -P ${UHT_COPY_PROFILES})

enable_testing()
# AVALANCHE2_GAME_EXES, a ;-separated list of installed JustCause2.exe files,
# has the tests run discovery over each (tests/avalanche2_tests.cpp InstalledGame).
add_executable(uht_avalanche2_tests tests/avalanche2_tests.cpp src/profile.cpp)
target_include_directories(uht_avalanche2_tests PRIVATE src tools ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_avalanche2_tests PRIVATE uht_common uht_avalanche2_discovery)
target_compile_definitions(uht_avalanche2_tests PRIVATE UHT_AVALANCHE2_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_avalanche2_tests)
add_test(NAME avalanche2 COMMAND uht_avalanche2_tests)
# avalanche2_scan <JustCause2.exe> prints what the backend's discovery finds in the exe.
add_executable(avalanche2_scan tools/avalanche2_scan.cpp)
target_link_libraries(avalanche2_scan PRIVATE uht_avalanche2_discovery)
