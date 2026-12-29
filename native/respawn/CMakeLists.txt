# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingRespawn VERSION 0.1.0 LANGUAGES C CXX)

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

# Titanfall 2 runs a 64-bit fork of Source: the Source backend's image reader,
# x64 decoder and frame conversions read it as they read Garry's Mod.
set(SOURCE_SRC ${CMAKE_CURRENT_SOURCE_DIR}/../source/src)

# Discovery, profiles, the session gate and the crosshair's offset read an
# image, TOML, a level name and two views, so the tests drive them against the
# installed DLLs with no game running.
add_library(uht_respawn_discovery STATIC
    ${SOURCE_SRC}/image.cpp
    ${SOURCE_SRC}/walk_x64.cpp
    ${SOURCE_SRC}/view_setup.cpp
    src/cockpit.cpp
    src/crosshair_offset.cpp
    src/discovery.cpp
    src/eyes_discovery.cpp
    src/profile.cpp
    src/session.cpp
)
target_include_directories(uht_respawn_discovery PUBLIC src ${SOURCE_SRC})
target_include_directories(uht_respawn_discovery PRIVATE ${CORE_DIR}/../vendor/minhook/src)
target_link_libraries(uht_respawn_discovery PUBLIC uht_common PRIVATE minhook)

add_library(UniversalHeadTracking.Respawn SHARED
    src/backend.cpp
    src/eyes.cpp
    src/view_hook.cpp
)
uht_backend_entry(UniversalHeadTracking.Respawn uht::respawn)
target_link_libraries(UniversalHeadTracking.Respawn PRIVATE
    uht_respawn_discovery
    uht_common
    cameraunlock
    cameraunlock_hooks
    minhook
    ws2_32
    uht_common_marker
    uht_common_stereo
)
target_link_options(UniversalHeadTracking.Respawn PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_sources(UniversalHeadTracking.Respawn PRIVATE src/dev_voice.cpp)
    target_link_libraries(UniversalHeadTracking.Respawn PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/ from beside itself. The build folder is laid out
# as Headstart installs backend/respawn/, manifest included.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Respawn POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Respawn> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Respawn>/manifest.toml)

enable_testing()
add_executable(uht_respawn_tests tests/respawn_tests.cpp src/dev_voice.cpp)
target_include_directories(uht_respawn_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_respawn_tests PRIVATE uht_respawn_discovery cameraunlock_hooks)
target_compile_definitions(uht_respawn_tests PRIVATE UHT_RESPAWN_PROFILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
add_test(NAME respawn COMMAND uht_respawn_tests)
