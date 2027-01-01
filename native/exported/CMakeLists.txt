# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingExported VERSION 0.1.0 LANGUAGES C CXX)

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

# Everything that binds a profile to a module's exports and code reads the
# module through Memory, so the tests run it against a synthetic image and
# exported_scan against a game's files on disk.
add_library(uht_exported_core STATIC
    src/code.cpp
    src/discovery.cpp
    src/exports.cpp
    src/game.cpp
    src/path.cpp
    src/profile.cpp
)
target_include_directories(uht_exported_core PUBLIC src)
target_include_directories(uht_exported_core PRIVATE ${CORE_DIR}/../vendor/minhook/src)
target_link_libraries(uht_exported_core PUBLIC uht_common dbghelp PRIVATE minhook)

add_library(UniversalHeadTracking.Exported SHARED
    src/backend.cpp
    src/follow.cpp
    src/hooks.cpp
    src/lean.cpp
    src/reticle.cpp
    src/reticle_draw.cpp
    src/reticle_element.cpp
    src/reticle_gui.cpp
    src/view_hook.cpp
)
uht_backend_entry(UniversalHeadTracking.Exported uht)
target_include_directories(UniversalHeadTracking.Exported PRIVATE ${CORE_DIR}/include)
target_link_libraries(UniversalHeadTracking.Exported PRIVATE uht_exported_core uht_common uht_common_marker cameraunlock cameraunlock_hooks minhook ws2_32 psapi)
target_link_options(UniversalHeadTracking.Exported PRIVATE /MAP)
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    set_target_properties(UniversalHeadTracking.Exported PROPERTIES OUTPUT_NAME UniversalHeadTracking.Exported.x86)
endif()
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Exported PRIVATE uht_common_dev_input)
endif()
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    target_sources(uht_exported_core PRIVATE src/engine_frame.cpp)
    target_sources(UniversalHeadTracking.Exported PRIVATE src/eyes.cpp)
    target_link_libraries(UniversalHeadTracking.Exported PRIVATE uht_common_stereo)
endif()
# The backend reads profiles\ from beside itself. The build folder is laid out
# as Headstart installs backend/exported/, manifest included.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Exported POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Exported> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Exported>/manifest.toml)

# The lean's world query, the reticle and the calls they make are run against functions of the test program's own.
add_executable(uht_exported_tests tests/exported_tests.cpp tests/import_thunk.cpp src/lean.cpp src/hooks.cpp src/reticle.cpp
    src/reticle_draw.cpp src/reticle_element.cpp src/reticle_gui.cpp src/view_hook.cpp src/follow.cpp)
target_include_directories(uht_exported_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests ${CORE_DIR}/include)
target_link_libraries(uht_exported_tests PRIVATE uht_exported_core uht_common uht_common_marker cameraunlock cameraunlock_hooks minhook
    ws2_32 psapi)
target_compile_definitions(uht_exported_tests PRIVATE UHT_PROFILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_exported_tests)
add_test(NAME exported COMMAND uht_exported_tests)

# Offline: binds a profile against a game's modules on disk (see tools/exported_scan.cpp).
add_executable(exported_scan tools/exported_scan.cpp)
target_link_libraries(exported_scan PRIVATE uht_exported_core)
# A 32-bit game exe has no relocations and must be laid out at 0x400000, the
# base a 32-bit exe is linked at. The scan tool is one too, and with ASLR the
# loader sometimes leaves it there, so it is linked at a fixed base well clear
# of it instead.
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
  target_link_options(exported_scan PRIVATE /BASE:0x60000000 /DYNAMICBASE:NO)
endif()
