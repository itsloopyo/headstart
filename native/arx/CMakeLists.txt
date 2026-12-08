# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Arkane's engine for Arx Fatalis (the 1.21 retail arx.exe).
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingArx VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "The Arx backend is 32-bit only: configure with -A Win32")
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
add_library(uht_arx_discovery STATIC ${LIONHEAD_DIR}/src/code.cpp src/discover.cpp)
target_include_directories(uht_arx_discovery PUBLIC src ${LIONHEAD_DIR}/src)
target_link_libraries(uht_arx_discovery PUBLIC cameraunlock_hooks minhook)

add_library(UniversalHeadTracking.Arx SHARED
    src/backend.cpp
    src/view.cpp
    src/world.cpp
    src/lean.cpp
    src/profile.cpp
)
uht_backend_entry(UniversalHeadTracking.Arx uht::arx)
set_target_properties(UniversalHeadTracking.Arx PROPERTIES OUTPUT_NAME UniversalHeadTracking.Arx.x86)
target_include_directories(UniversalHeadTracking.Arx PRIVATE src)
target_link_libraries(UniversalHeadTracking.Arx PRIVATE uht_arx_discovery uht_common cameraunlock cameraunlock_hooks minhook ws2_32)
target_link_options(UniversalHeadTracking.Arx PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Arx PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Arx POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Arx> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Arx>/manifest.toml)

enable_testing()
# ARX_GAME_EXES, a ;-separated list of installed arx.exe files, has the
# tests run discovery over each and compare it with the values recorded for
# that build (tests/arx_tests.cpp InstalledBuilds).
add_executable(uht_arx_tests tests/arx_tests.cpp src/world.cpp ${LIONHEAD_DIR}/tools/map_image.cpp)
target_include_directories(uht_arx_tests PRIVATE src ${LIONHEAD_DIR}/tools ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_arx_tests PRIVATE uht_arx_discovery uht_common)
add_test(NAME arx COMMAND uht_arx_tests)
add_executable(uht_arx_profile_tests tests/profile_tests.cpp src/profile.cpp)
target_include_directories(uht_arx_profile_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_arx_profile_tests PRIVATE uht_common)
target_compile_definitions(uht_arx_profile_tests PRIVATE UHT_ARX_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_arx_profile_tests)
add_test(NAME arx_profile COMMAND uht_arx_profile_tests)
# arx_scan <exe> prints what the backend's discovery finds in an exe.
add_executable(arx_scan tools/arx_scan.cpp ${LIONHEAD_DIR}/tools/map_image.cpp)
target_include_directories(arx_scan PRIVATE ${LIONHEAD_DIR}/tools)
target_link_libraries(arx_scan PRIVATE uht_arx_discovery)
