# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Frictional Games' HPL1 (the Penumbra games) and HPL2 (Amnesia: The Dark
# Descent), 32-bit. Build with -A Win32.
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingHpl VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "The HPL backend is 32-bit only: configure with -A Win32")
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

# The game's code is read with the Lionhead backend's x86 reader, and offline
# tests map an exe with its image mapper. The camera's frame is HPL3's
# (../hpl3/src/frame.h): HPL1 and HPL2 build their views from the same members the
# same way.
set(LIONHEAD_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../lionhead)
add_library(uht_hpl_discovery STATIC ${LIONHEAD_DIR}/src/code.cpp src/shape.cpp src/discover.cpp src/discover1.cpp src/discover2.cpp)
target_include_directories(uht_hpl_discovery PUBLIC src ${LIONHEAD_DIR}/src)
target_link_libraries(uht_hpl_discovery PUBLIC cameraunlock_hooks minhook)

add_library(UniversalHeadTracking.Hpl SHARED
    src/backend.cpp
    src/game.cpp
    src/view.cpp
    src/follow.cpp
    src/profile.cpp
)
uht_backend_entry(UniversalHeadTracking.Hpl uht::hpl)
set_target_properties(UniversalHeadTracking.Hpl PROPERTIES OUTPUT_NAME UniversalHeadTracking.Hpl.x86)
target_include_directories(UniversalHeadTracking.Hpl PRIVATE src)
target_link_libraries(UniversalHeadTracking.Hpl PRIVATE uht_hpl_discovery uht_common cameraunlock cameraunlock_hooks minhook ws2_32)
target_link_options(UniversalHeadTracking.Hpl PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Hpl PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Hpl POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Hpl> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Hpl>/manifest.toml)

enable_testing()
# HPL_GAME_EXES, a ;-separated list of installed Amnesia.exe and
# Amnesia_NoSteam.exe files, has the tests run discovery over each and compare
# it with the values recorded for that build (tests/hpl_tests.cpp InstalledBuilds).
add_executable(uht_hpl_tests tests/hpl_tests.cpp ${LIONHEAD_DIR}/tools/map_image.cpp)
target_include_directories(uht_hpl_tests PRIVATE src tools ${LIONHEAD_DIR}/tools ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_hpl_tests PRIVATE uht_hpl_discovery uht_common)
add_test(NAME hpl COMMAND uht_hpl_tests)
add_executable(uht_hpl_profile_tests tests/profile_tests.cpp src/profile.cpp)
target_include_directories(uht_hpl_profile_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_hpl_profile_tests PRIVATE uht_common)
target_compile_definitions(uht_hpl_profile_tests PRIVATE UHT_HPL_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_hpl_profile_tests)
add_test(NAME hpl_profile COMMAND uht_hpl_profile_tests)
add_executable(uht_hpl_follow_tests tests/follow_tests.cpp src/follow.cpp)
target_include_directories(uht_hpl_follow_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_hpl_follow_tests PRIVATE uht_hpl_discovery uht_common)
add_test(NAME hpl_follow COMMAND uht_hpl_follow_tests)
# hpl_scan <exe> prints what the backend's discovery finds in an exe.
add_executable(hpl_scan tools/hpl_scan.cpp ${LIONHEAD_DIR}/tools/map_image.cpp)
target_include_directories(hpl_scan PRIVATE tools ${LIONHEAD_DIR}/tools)
target_link_libraries(hpl_scan PRIVATE uht_hpl_discovery)
