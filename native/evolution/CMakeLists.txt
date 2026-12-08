# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Digital Extremes' Evolution engine (The Darkness II, 32-bit, Direct3D 9).
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingEvolution VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "The Evolution backend is 32-bit only: configure with -A Win32")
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

# The game's code is read with the Lionhead backend's x86 reader (an index of
# its instructions and calls over core's DecodeX86), and offline tests
# map an exe with its image mapper.
set(LIONHEAD_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../lionhead)
add_library(uht_evolution_discovery STATIC ${LIONHEAD_DIR}/src/code.cpp src/discover.cpp)
target_include_directories(uht_evolution_discovery PUBLIC src ${LIONHEAD_DIR}/src)
target_link_libraries(uht_evolution_discovery PUBLIC cameraunlock_hooks minhook)

add_library(UniversalHeadTracking.Evolution SHARED
    src/backend.cpp
    src/view.cpp
    src/player.cpp
    src/memscan.cpp
    src/hud.cpp
    src/profile.cpp
)
uht_backend_entry(UniversalHeadTracking.Evolution uht::evolution)
set_target_properties(UniversalHeadTracking.Evolution PROPERTIES OUTPUT_NAME UniversalHeadTracking.Evolution.x86)
target_include_directories(UniversalHeadTracking.Evolution PRIVATE src)
target_link_libraries(UniversalHeadTracking.Evolution PRIVATE uht_evolution_discovery uht_common cameraunlock cameraunlock_hooks minhook ws2_32)
target_link_options(UniversalHeadTracking.Evolution PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Evolution PRIVATE uht_common_dev_input)
endif()
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Evolution POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Evolution>/manifest.toml
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Evolution> -P ${UHT_COPY_PROFILES})

enable_testing()
# EVOLUTION_GAME_EXES, a ;-separated list of installed DarknessII.exe files,
# has the tests run discovery over each (tests/evolution_tests.cpp InstalledBuilds).
add_executable(uht_evolution_tests tests/evolution_tests.cpp ${LIONHEAD_DIR}/tools/map_image.cpp)
target_include_directories(uht_evolution_tests PRIVATE src ${LIONHEAD_DIR}/tools ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_evolution_tests PRIVATE uht_evolution_discovery uht_common)
add_test(NAME evolution COMMAND uht_evolution_tests)
add_executable(uht_evolution_profile_tests tests/profile_tests.cpp src/profile.cpp)
target_include_directories(uht_evolution_profile_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_evolution_profile_tests PRIVATE uht_common)
target_compile_definitions(uht_evolution_profile_tests PRIVATE UHT_EVOLUTION_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_evolution_profile_tests)
add_test(NAME evolution_profile COMMAND uht_evolution_profile_tests)
# evolution_scan <exe> prints what the backend's discovery finds in an exe.
add_executable(evolution_scan tools/evolution_scan.cpp ${LIONHEAD_DIR}/tools/map_image.cpp)
target_include_directories(evolution_scan PRIVATE ${LIONHEAD_DIR}/tools)
target_link_libraries(evolution_scan PRIVATE uht_evolution_discovery)
