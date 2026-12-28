# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingSource VERSION 0.1.0 LANGUAGES C CXX)

# Half-Life 2, Portal, Portal with RTX, Portal 2 and Black Mesa are 32-bit;
# Garry's Mod's gmod_win64.exe is the 64-bit build.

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

# Discovery reads a mapped image only, so a probe can run it on a client.dll
# mapped as data and the tests on images they build.
add_library(uht_source_discovery STATIC
    src/image.cpp
    src/hud_panel.cpp
    src/shapes.cpp
    src/view_setup.cpp
    src/profile.cpp
    src/netvars.cpp
    src/connection.cpp
    src/eyes_discovery.cpp
    src/two_eyes.cpp
)
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    target_sources(uht_source_discovery PRIVATE src/walk_x64.cpp src/discovery_x64.cpp)
else()
    target_sources(uht_source_discovery PRIVATE src/discovery.cpp)
endif()
target_include_directories(uht_source_discovery PUBLIC src)
target_include_directories(uht_source_discovery PRIVATE ${CORE_DIR}/../vendor/minhook/src)
target_link_libraries(uht_source_discovery PUBLIC uht_common PRIVATE minhook)

add_library(UniversalHeadTracking.Source SHARED
    src/backend.cpp
    src/interfaces.cpp
    src/view_hook.cpp
    src/eyes.cpp
    src/late_hooks.cpp
    src/lens_hooks.cpp
    src/engine_trace.cpp
    src/reticle.cpp
    src/missing_texture.cpp
    src/flashlight.cpp
    src/entities.cpp
)
uht_backend_entry(UniversalHeadTracking.Source uht)
target_include_directories(UniversalHeadTracking.Source PRIVATE src)
target_link_libraries(UniversalHeadTracking.Source PRIVATE
    uht_source_discovery
    uht_common
    uht_common_stereo
    uht_common_marker
    cameraunlock
    cameraunlock_hooks
    minhook
    ws2_32
)
target_link_options(UniversalHeadTracking.Source PRIVATE /MAP)
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    set_target_properties(UniversalHeadTracking.Source PROPERTIES OUTPUT_NAME UniversalHeadTracking.Source.x86)
endif()
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Source PRIVATE uht_common_dev_input)
    target_sources(UniversalHeadTracking.Source PRIVATE ../common/src/dev_frame9.cpp src/dev_shots.cpp)
endif()
# The backend reads profiles/<mod>.toml from beside itself. The build folder is
# laid out as Headstart installs backend/source/, manifest included.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Source POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Source> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Source>/manifest.toml)

add_executable(uht_source_probe tools/probe.cpp src/missing_texture.cpp)
target_link_libraries(uht_source_probe PRIVATE uht_source_discovery cameraunlock)

add_executable(uht_source_tests tests/source_tests.cpp tests/eyes_tests.cpp tests/two_eyes_tests.cpp tests/late_hooks_tests.cpp tests/missing_texture_tests.cpp
    src/eyes.cpp src/late_hooks.cpp src/lens_hooks.cpp src/missing_texture.cpp)
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    target_sources(uht_source_tests PRIVATE tests/discovery_x64_tests.cpp)
endif()
target_include_directories(uht_source_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_source_tests PRIVATE uht_source_discovery uht_common_stereo uht_common_marker cameraunlock_hooks minhook)
target_compile_definitions(uht_source_tests PRIVATE UHT_PROFILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/profiles" UHT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src")
uht_prerelease_profiles(uht_source_tests)
add_test(NAME source COMMAND uht_source_tests)
