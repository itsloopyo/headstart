# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Guerrilla's Decima engine (Death Stranding Director's Cut). Build with -A x64.
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingDecima VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "The Decima backend is 64-bit only: configure with -A x64")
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

# What the backend finds in the game's reflection and code, a library of its own so
# decima_scan reads a copy of the exe the same way.
add_library(uht_decima_discovery STATIC src/rtti.cpp src/discover.cpp)
target_link_libraries(uht_decima_discovery PUBLIC cameraunlock)
target_include_directories(uht_decima_discovery PUBLIC src PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/src)

add_library(UniversalHeadTracking.Decima SHARED
    src/backend.cpp
    src/game.cpp
    src/view.cpp
    src/profile.cpp
)
uht_backend_entry(UniversalHeadTracking.Decima uht::decima)
target_include_directories(UniversalHeadTracking.Decima PRIVATE src)
target_link_libraries(UniversalHeadTracking.Decima PRIVATE uht_decima_discovery uht_common cameraunlock cameraunlock_hooks minhook ws2_32)
target_link_options(UniversalHeadTracking.Decima PRIVATE /MAP)
# The backend reads profiles/<exe stem>.toml from beside itself.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Decima POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Decima> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Decima>/manifest.toml)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Decima PRIVATE uht_common_dev_input)
endif()
enable_testing()
# DECIMA_GAME_EXES, a ;-separated list of installed ds.exe files, has the tests
# run discovery over each (tests/decima_tests.cpp InstalledGame).
add_executable(uht_decima_tests tests/decima_tests.cpp src/profile.cpp)
target_include_directories(uht_decima_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_decima_tests PRIVATE uht_common uht_decima_discovery)
target_compile_definitions(uht_decima_tests PRIVATE UHT_DECIMA_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_decima_tests)
add_test(NAME decima COMMAND uht_decima_tests)
# decima_scan <ds.exe> prints what the backend's discovery finds in an exe.
add_executable(decima_scan tools/decima_scan.cpp)
target_link_libraries(decima_scan PRIVATE uht_decima_discovery)
