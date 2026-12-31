# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# REDengine 4 (Cyberpunk 2077). 64-bit only.
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingRed VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "The REDengine backend is 64-bit only: configure with -A x64")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_definitions(-DWIN32_LEAN_AND_MEAN -DNOMINMAX -D_CRT_SECURE_NO_WARNINGS)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_options(/permissive- /W4 /WX /external:anglebrackets /external:W0)

set(CORE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../cameraunlock-core/cpp)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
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

# The game's code is read with MinHook's own instruction decoder.
set(HDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../cameraunlock-core/vendor/minhook/src/hde)

# What the backend finds in the exe and its address file, apart from the game,
# so red_scan and the tests run it offline.
add_library(uht_red_discovery STATIC src/image.cpp src/addresses.cpp src/discover.cpp src/imports.cpp src/kind_switch.cpp src/pointer_fit.cpp src/stereo_sites.cpp)
target_include_directories(uht_red_discovery PUBLIC src ${HDE_DIR})
target_link_libraries(uht_red_discovery PUBLIC minhook)

# The aim's hook in the middle of a routine, which the tests run through MinHook.
add_library(uht_red_aim_stub STATIC src/aim_stub.cpp)
target_include_directories(uht_red_aim_stub PUBLIC src)
target_link_libraries(uht_red_aim_stub PUBLIC cameraunlock_hooks)

add_library(uht_red_profile STATIC src/profile.cpp src/red_path.cpp)
target_include_directories(uht_red_profile PUBLIC src)
target_link_libraries(uht_red_profile PUBLIC uht_common)

add_library(UniversalHeadTracking.Red SHARED
    src/backend.cpp
    src/rtti.cpp
    src/game.cpp
    src/game_cast.cpp
    src/path_read.cpp
    src/lean.cpp
    src/view.cpp
    src/aim.cpp
    src/crosshair.cpp
    src/weapon.cpp
    src/eyes.cpp
)
uht_backend_entry(UniversalHeadTracking.Red uht::red)
target_include_directories(UniversalHeadTracking.Red PRIVATE src)
target_link_libraries(UniversalHeadTracking.Red PRIVATE uht_red_discovery uht_red_aim_stub uht_red_profile uht_common uht_common_marker uht_common_stereo cameraunlock cameraunlock_hooks minhook ws2_32)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Red PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself. The build folder is
# laid out as Headstart installs backend/red/, manifest included.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Red POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Red> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Red>/manifest.toml)

add_executable(uht_red_tests tests/red_tests.cpp tests/profile_tests.cpp tests/lean_tests.cpp src/lean.cpp)
target_include_directories(uht_red_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_red_tests PRIVATE uht_red_discovery uht_red_aim_stub uht_red_profile)
target_compile_definitions(uht_red_tests PRIVATE UHT_RED_PROFILES=L"${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_red_tests)
add_test(NAME red COMMAND uht_red_tests)

# red_scan <Cyberpunk2077.exe> prints what the backend's discovery finds in a build.
add_executable(red_scan tools/red_scan.cpp)
target_link_libraries(red_scan PRIVATE uht_red_discovery)
