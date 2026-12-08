# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Radical Entertainment's Titanium engine for Prototype 2. Build with -A Win32.
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingTitanium VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "The Titanium backend is 32-bit only: configure with -A Win32")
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

# What the backend finds in the game's code, a library of its own so titanium_scan
# reads the engine module the same way.
add_library(uht_titanium_discovery STATIC src/discover.cpp)
target_include_directories(uht_titanium_discovery PUBLIC src)
target_link_libraries(uht_titanium_discovery PUBLIC cameraunlock)

add_library(UniversalHeadTracking.Titanium SHARED
    src/backend.cpp
    src/game.cpp
    src/hud.cpp
    src/view.cpp
    src/strafe.cpp
    src/chase.cpp
    src/headhide.cpp
    src/profile.cpp
)
uht_backend_entry(UniversalHeadTracking.Titanium uht::titanium)
set_target_properties(UniversalHeadTracking.Titanium PROPERTIES OUTPUT_NAME UniversalHeadTracking.Titanium.x86)
target_include_directories(UniversalHeadTracking.Titanium PRIVATE src)
target_link_libraries(UniversalHeadTracking.Titanium PRIVATE uht_titanium_discovery uht_common cameraunlock cameraunlock_hooks minhook ws2_32)
target_link_options(UniversalHeadTracking.Titanium PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Titanium PRIVATE uht_common_dev_input)
endif()
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Titanium POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Titanium>/manifest.toml
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Titanium> -P ${UHT_COPY_PROFILES})

enable_testing()
# With TITANIUM_GAME_DLLS naming installed prototype2engine.dll files, the tests
# also run discovery over each and compare it with the values recorded for that
# build (tests/titanium_tests.cpp InstalledBuilds).
add_executable(uht_titanium_tests tests/titanium_tests.cpp src/profile.cpp tools/map_module.cpp)
target_include_directories(uht_titanium_tests PRIVATE src tools ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_titanium_tests PRIVATE uht_common uht_titanium_discovery)
target_compile_definitions(uht_titanium_tests PRIVATE UHT_TITANIUM_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_titanium_tests)
add_test(NAME titanium COMMAND uht_titanium_tests)
# titanium_scan <prototype2engine.dll> prints what the backend's discovery finds in the engine module.
add_executable(titanium_scan tools/titanium_scan.cpp tools/map_module.cpp)
target_include_directories(titanium_scan PRIVATE tools)
target_link_libraries(titanium_scan PRIVATE uht_titanium_discovery)
