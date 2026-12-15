# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# EA's Frostbite engine (Dead Space, 2023). 64-bit only.
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingFrostbite VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "The Frostbite backend is 64-bit only: configure with -A x64")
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

# The game's world is the Naughty Dog engine's (nd_math.h); discovery reads an image only, so the
# tests run it over the installed exe.
set(ND_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../naughtydog)
add_library(uht_fb_discovery STATIC src/discover.cpp)
target_include_directories(uht_fb_discovery PUBLIC src ${ND_DIR}/src)
target_link_libraries(uht_fb_discovery PUBLIC uht_common cameraunlock_hooks)

add_library(UniversalHeadTracking.Frostbite SHARED
    src/backend.cpp
    src/view.cpp
    src/player.cpp
    src/aim.cpp
    src/game_state.cpp
    src/ray.cpp
    src/lean.cpp
    src/hud.cpp
    src/character_head.cpp
    src/first_person.cpp
    src/light.cpp
    src/profile.cpp
)
uht_backend_entry(UniversalHeadTracking.Frostbite uht::frostbite)
target_include_directories(UniversalHeadTracking.Frostbite PRIVATE src)
target_link_libraries(UniversalHeadTracking.Frostbite PRIVATE uht_fb_discovery uht_common cameraunlock cameraunlock_hooks minhook ws2_32)
target_link_options(UniversalHeadTracking.Frostbite PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Frostbite PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Frostbite POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Frostbite> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Frostbite>/manifest.toml)

enable_testing()
# FROSTBITE_GAME_EXES, a ;-separated list of installed Dead Space.exe files, has the tests run
# discovery over each and compare it with the values recorded for that build (tests/fb_tests.cpp
# InstalledBuilds).
add_executable(uht_fb_tests tests/fb_tests.cpp src/profile.cpp)
target_include_directories(uht_fb_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_fb_tests PRIVATE uht_fb_discovery uht_common)
target_compile_definitions(uht_fb_tests PRIVATE UHT_FB_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_fb_tests)
add_test(NAME frostbite COMMAND uht_fb_tests)
