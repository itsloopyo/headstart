# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingLithTech VERSION 0.1.0 LANGUAGES C CXX)

# F.E.A.R. and its expansions are 32-bit, as is everything on LithTech Jupiter EX.
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "The LithTech backend is for 32-bit LithTech games. Configure with -A Win32.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_definitions(-DWIN32_LEAN_AND_MEAN -DNOMINMAX -D_CRT_SECURE_NO_WARNINGS -DUNICODE -D_UNICODE)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_options(/permissive- /Zc:__cplusplus /MP /W4 /WX)

set(CORE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../cameraunlock-core/cpp)
enable_testing()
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

# Discovery reads memory only, so the tests run it on modules they lay out in a buffer.
add_library(uht_lithtech_discovery STATIC
    src/image.cpp
    src/interfaces.cpp
    src/profile.cpp
    src/game_object.cpp
)
target_include_directories(uht_lithtech_discovery PUBLIC src)
target_link_libraries(uht_lithtech_discovery PUBLIC uht_common)

add_library(UniversalHeadTracking.LithTech SHARED
    src/backend.cpp
    src/engine.cpp
    src/view_hook.cpp
    src/reticle.cpp
    src/flash_movie.cpp
    src/carried.cpp
    src/carried_light.cpp
    src/carried_head.cpp
)
uht_backend_entry(UniversalHeadTracking.LithTech uht)
target_include_directories(UniversalHeadTracking.LithTech PRIVATE src)
target_link_libraries(UniversalHeadTracking.LithTech PRIVATE
    uht_lithtech_discovery
    uht_common
    uht_common_marker
    cameraunlock
    cameraunlock_hooks
    minhook
    ws2_32
)
target_link_options(UniversalHeadTracking.LithTech PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.LithTech PRIVATE uht_common_dev_input)
endif()
# The build folder is laid out as Headstart installs backend/lithtech/, manifest and profiles included.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.LithTech POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.LithTech> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.LithTech>/manifest.toml)

add_executable(uht_lithtech_tests tests/lithtech_tests.cpp)
target_include_directories(uht_lithtech_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_lithtech_tests PRIVATE uht_lithtech_discovery)
target_compile_definitions(uht_lithtech_tests PRIVATE UHT_PROFILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_lithtech_tests)
add_test(NAME lithtech COMMAND uht_lithtech_tests)
