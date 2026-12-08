# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Geometa's OpenGL engine for Stormworks: Build and Rescue (stormworks64.exe).
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingStormworks VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "The Stormworks backend is 64-bit only: configure with -A x64")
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

# The pure parts, shared by the DLL and the tests: the camera arithmetic and
# the frustum builder's discovery.
add_library(uht_stormworks_core STATIC src/sw_math.cpp src/discover.cpp)
target_include_directories(uht_stormworks_core PUBLIC src)
target_link_libraries(uht_stormworks_core PUBLIC uht_common)

add_library(UniversalHeadTracking.Stormworks SHARED
    src/backend.cpp
    src/view.cpp
    src/cull.cpp
    src/session.cpp
    src/profile.cpp
)
uht_backend_entry(UniversalHeadTracking.Stormworks uht::stormworks)
target_include_directories(UniversalHeadTracking.Stormworks PRIVATE src)
target_link_libraries(UniversalHeadTracking.Stormworks PRIVATE uht_stormworks_core uht_common cameraunlock cameraunlock_hooks minhook ws2_32)
target_link_options(UniversalHeadTracking.Stormworks PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Stormworks PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Stormworks POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Stormworks> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Stormworks>/manifest.toml)

enable_testing()
# STORMWORKS_GAME_EXES, a ;-separated list of stormworks64.exe files, has the
# tests run discovery over each and compare it with the fields
# stormworks-headtracking pinned (tests/stormworks_tests.cpp).
# STORMWORKS_STEAM_API, the game's steam_api64.dll, has them read its
# SteamNetworkingMessages exports as the backend does.
add_executable(uht_stormworks_tests tests/stormworks_tests.cpp)
target_include_directories(uht_stormworks_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_stormworks_tests PRIVATE uht_stormworks_core)
add_test(NAME stormworks COMMAND uht_stormworks_tests)
add_executable(uht_stormworks_profile_tests tests/profile_tests.cpp src/profile.cpp)
target_include_directories(uht_stormworks_profile_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_stormworks_profile_tests PRIVATE uht_common)
target_compile_definitions(uht_stormworks_profile_tests PRIVATE UHT_STORMWORKS_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_stormworks_profile_tests)
add_test(NAME stormworks_profile COMMAND uht_stormworks_profile_tests)
