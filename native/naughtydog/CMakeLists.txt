# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Naughty Dog's engine on PC (The Last of Us Part II Remastered). 64-bit only.
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingNaughtyDog VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "The Naughty Dog engine backend is 64-bit only: configure with -A x64")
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

# The game's code is read with core's x64 decoder; discovery reads an image
# only, so the tests run it over the installed exes.
add_library(uht_nd_discovery STATIC
    src/image.cpp
    src/code_match.cpp
    src/discover.cpp
    src/discover_render.cpp
    src/discover_camera.cpp
    src/discover_cast.cpp
    src/discover_player.cpp
)
target_include_directories(uht_nd_discovery PUBLIC src)
target_link_libraries(uht_nd_discovery PUBLIC cameraunlock_hooks)

add_library(UniversalHeadTracking.NaughtyDog SHARED
    src/backend.cpp
    src/view.cpp
    src/camera_classes.cpp
    src/first_person.cpp
    src/body.cpp
    src/head.cpp
    src/lean.cpp
    src/light.cpp
    src/reticle.cpp
    src/patch.cpp
    src/cast.cpp
    src/profile.cpp
)
uht_backend_entry(UniversalHeadTracking.NaughtyDog uht::nd)
target_include_directories(UniversalHeadTracking.NaughtyDog PRIVATE src)
target_link_libraries(UniversalHeadTracking.NaughtyDog PRIVATE uht_nd_discovery uht_common cameraunlock cameraunlock_hooks minhook ws2_32)
target_link_options(UniversalHeadTracking.NaughtyDog PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.NaughtyDog PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.NaughtyDog POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.NaughtyDog> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.NaughtyDog>/manifest.toml)

enable_testing()
# ND_GAME_EXES, a ;-separated list of installed tlou-ii.exe and tlou-ii-l.exe
# files, has the tests run discovery over each and compare it with the values
# recorded for that build (tests/nd_tests.cpp InstalledBuilds).
add_executable(uht_nd_tests tests/nd_tests.cpp src/profile.cpp src/camera_classes.cpp)
target_include_directories(uht_nd_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_nd_tests PRIVATE uht_nd_discovery uht_common)
target_compile_definitions(uht_nd_tests PRIVATE UHT_ND_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_nd_tests)
add_test(NAME naughtydog COMMAND uht_nd_tests)
