# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Black & White (2001, Lionhead's own engine). Build with -A Win32.
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingLionhead VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "The Lionhead backend is 32-bit only: configure with -A Win32")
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

add_library(UniversalHeadTracking.Lionhead SHARED
    src/backend.cpp
    src/code.cpp
    src/discover.cpp
    src/view.cpp
    src/lean.cpp
    src/screen.cpp
    src/profile.cpp
)
uht_backend_entry(UniversalHeadTracking.Lionhead uht::lionhead)
set_target_properties(UniversalHeadTracking.Lionhead PROPERTIES OUTPUT_NAME UniversalHeadTracking.Lionhead.x86)
target_include_directories(UniversalHeadTracking.Lionhead PRIVATE src)
target_link_libraries(UniversalHeadTracking.Lionhead PRIVATE uht_common cameraunlock cameraunlock_hooks minhook ws2_32 dxguid)
target_link_options(UniversalHeadTracking.Lionhead PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Lionhead PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Lionhead POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Lionhead> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Lionhead>/manifest.toml)

enable_testing()
# LIONHEAD_GAME_EXES, a ;-separated list of installed runblack.exe files, has
# the tests run discovery over each and compare it with the values recorded
# for that build (tests/lionhead_tests.cpp InstalledBuilds).
add_executable(uht_lionhead_tests tests/lionhead_tests.cpp src/code.cpp src/discover.cpp tools/map_image.cpp)
target_include_directories(uht_lionhead_tests PRIVATE src tools ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_lionhead_tests PRIVATE uht_common cameraunlock_hooks minhook)
add_test(NAME lionhead COMMAND uht_lionhead_tests)
add_executable(uht_lionhead_profile_tests tests/profile_tests.cpp src/profile.cpp)
target_include_directories(uht_lionhead_profile_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_lionhead_profile_tests PRIVATE uht_common)
target_compile_definitions(uht_lionhead_profile_tests PRIVATE UHT_LIONHEAD_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_lionhead_profile_tests)
add_test(NAME lionhead_profile COMMAND uht_lionhead_profile_tests)
# lionhead_scan <runblack.exe> prints what the backend's discovery finds in an exe.
add_executable(lionhead_scan tools/lionhead_scan.cpp tools/map_image.cpp src/code.cpp src/discover.cpp)
target_include_directories(lionhead_scan PRIVATE src tools)
target_link_libraries(lionhead_scan PRIVATE cameraunlock_hooks minhook)


