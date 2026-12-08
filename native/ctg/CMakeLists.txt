# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Volition's CTG engine (Saints Row, 2022). Build with -A x64.
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingCtg VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "The CTG backend is 64-bit only: configure with -A x64")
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

# What the backend finds in the game's RTTI and code, a library of its own so
# ctg_scan reads a copy of the exe the same way.
add_library(uht_ctg_discovery STATIC src/discover.cpp)
target_include_directories(uht_ctg_discovery PUBLIC src)
target_link_libraries(uht_ctg_discovery PUBLIC cameraunlock)

add_library(UniversalHeadTracking.Ctg SHARED
    src/backend.cpp
    src/game.cpp
    src/view.cpp
    src/first_person.cpp
    src/head_hide.cpp
    src/profile.cpp
)
uht_backend_entry(UniversalHeadTracking.Ctg uht::ctg)
target_include_directories(UniversalHeadTracking.Ctg PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../volition/src)
target_link_libraries(UniversalHeadTracking.Ctg PRIVATE uht_ctg_discovery uht_common cameraunlock cameraunlock_hooks minhook ws2_32)
target_link_options(UniversalHeadTracking.Ctg PRIVATE /MAP)
# The backend reads profiles/<exe stem>.toml from beside itself.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Ctg POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Ctg> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Ctg>/manifest.toml)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Ctg PRIVATE uht_common_dev_input)
endif()
enable_testing()
add_executable(uht_ctg_tests tests/ctg_tests.cpp src/profile.cpp)
target_include_directories(uht_ctg_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../volition/src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_ctg_tests PRIVATE uht_common uht_ctg_discovery)
target_compile_definitions(uht_ctg_tests PRIVATE UHT_CTG_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_ctg_tests)
add_test(NAME ctg COMMAND uht_ctg_tests)
# ctg_scan <SaintsRow.exe> prints what the backend's discovery finds in an exe.
add_executable(ctg_scan tools/ctg_scan.cpp)
target_link_libraries(ctg_scan PRIVATE uht_ctg_discovery)
