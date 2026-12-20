# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Ubisoft's AnvilNext engine (Assassin's Creed Unity). Build with -A x64.
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingAnvil VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "The AnvilNext backend is 64-bit only: configure with -A x64")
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

# What the backend finds in the game's code, a library of its own so anvil_scan
# reads a copy of the running image the same way.
add_library(uht_anvil_discovery STATIC src/discover.cpp)
target_link_libraries(uht_anvil_discovery PUBLIC cameraunlock)
target_include_directories(uht_anvil_discovery PUBLIC src PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/src)

add_library(UniversalHeadTracking.Anvil SHARED
    src/backend.cpp
    src/lean.cpp
    src/view.cpp
    src/profile.cpp
)
uht_backend_entry(UniversalHeadTracking.Anvil uht::anvil)
target_include_directories(UniversalHeadTracking.Anvil PRIVATE src)
target_link_libraries(UniversalHeadTracking.Anvil PRIVATE uht_anvil_discovery uht_common cameraunlock cameraunlock_hooks minhook ws2_32)
target_link_options(UniversalHeadTracking.Anvil PRIVATE /MAP)
# The backend reads profiles/<exe stem>.toml from beside itself.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Anvil POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Anvil> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Anvil>/manifest.toml)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Anvil PRIVATE uht_common_dev_input)
endif()
enable_testing()
# The exe on disk is packed, so discovery cannot read it. ANVIL_GAME_IMAGES, a
# ;-separated list of ACU.exe images copied out of a running game's memory, has
# the tests run discovery over each (tests/anvil_tests.cpp GameImages).
add_executable(uht_anvil_tests tests/anvil_tests.cpp src/profile.cpp src/lean.cpp)
target_include_directories(uht_anvil_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_anvil_tests PRIVATE uht_common uht_anvil_discovery)
target_compile_definitions(uht_anvil_tests PRIVATE UHT_ANVIL_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_anvil_tests)
add_test(NAME anvil COMMAND uht_anvil_tests)
# anvil_scan <image> prints what the backend's discovery finds in an image copied out of a running game.
add_executable(anvil_scan tools/anvil_scan.cpp)
target_link_libraries(anvil_scan PRIVATE uht_anvil_discovery)
