# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Eidos Montreal's cdc engine (Deus Ex: Human Revolution). Build with -A Win32.
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingCdc VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "The cdc backend is 32-bit only: configure with -A Win32")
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

# The game's code is read with the ObsCure backend's x86 reader (an index of
# its instructions, calls and RTTI over core's DecodeX86).
set(OBSCURE_SRC ${CMAKE_CURRENT_SOURCE_DIR}/../obscure/src)
add_library(uht_cdc_discovery STATIC ${OBSCURE_SRC}/code.cpp src/discover.cpp)
target_include_directories(uht_cdc_discovery PUBLIC src ${OBSCURE_SRC})
target_link_libraries(uht_cdc_discovery PUBLIC cameraunlock_hooks minhook)

add_library(UniversalHeadTracking.Cdc SHARED
    src/backend.cpp
    src/view.cpp
    src/lean.cpp
    src/reticle.cpp
    src/profile.cpp
)
uht_backend_entry(UniversalHeadTracking.Cdc uht::cdc)
target_include_directories(UniversalHeadTracking.Cdc PRIVATE src)
target_link_libraries(UniversalHeadTracking.Cdc PRIVATE uht_cdc_discovery uht_common uht_common_marker cameraunlock cameraunlock_hooks minhook ws2_32)
target_link_options(UniversalHeadTracking.Cdc PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Cdc PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Cdc POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Cdc> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Cdc>/manifest.toml)

enable_testing()
add_executable(uht_cdc_tests tests/cdc_tests.cpp src/profile.cpp)
target_include_directories(uht_cdc_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_cdc_tests PRIVATE uht_common uht_cdc_discovery)
target_compile_definitions(uht_cdc_tests PRIVATE UHT_CDC_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_cdc_tests)
add_test(NAME cdc COMMAND uht_cdc_tests)
# cdc_scan <dxhr.exe | DXHRDC.exe> prints what the backend's discovery finds in an exe.
add_executable(cdc_scan tools/cdc_scan.cpp)
target_link_libraries(cdc_scan PRIVATE uht_cdc_discovery cameraunlock)
