# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# BioWare's Odyssey engine for Star Wars: Knights of the Old Republic. Build with -A Win32.
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingOdyssey VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "The KotOR backend is 32-bit only: configure with -A Win32")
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

# What the backend finds in the game's code, a library of its own so the tests
# link it too.
add_library(uht_odyssey_discovery STATIC src/discover.cpp src/resources.cpp)
target_include_directories(uht_odyssey_discovery PUBLIC src)
target_link_libraries(uht_odyssey_discovery PUBLIC cameraunlock)

add_library(UniversalHeadTracking.Odyssey SHARED
    src/backend.cpp
    src/game.cpp
    src/view.cpp
    src/head_hide.cpp
    src/held.cpp
    src/lean.cpp
    src/profile.cpp
)
uht_backend_entry(UniversalHeadTracking.Odyssey uht::odyssey)
set_target_properties(UniversalHeadTracking.Odyssey PROPERTIES OUTPUT_NAME UniversalHeadTracking.Odyssey.x86)
target_include_directories(UniversalHeadTracking.Odyssey PRIVATE src)
target_link_libraries(UniversalHeadTracking.Odyssey PRIVATE uht_odyssey_discovery uht_common cameraunlock cameraunlock_hooks minhook ws2_32 opengl32)
target_link_options(UniversalHeadTracking.Odyssey PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Odyssey PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Odyssey POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Odyssey> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Odyssey>/manifest.toml)

enable_testing()
add_executable(uht_odyssey_tests tests/odyssey_tests.cpp src/profile.cpp src/held.cpp src/head_hide.cpp)
target_include_directories(uht_odyssey_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_odyssey_tests PRIVATE uht_common uht_odyssey_discovery)
target_compile_definitions(uht_odyssey_tests PRIVATE UHT_ODYSSEY_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_odyssey_tests)
add_test(NAME odyssey COMMAND uht_odyssey_tests)
