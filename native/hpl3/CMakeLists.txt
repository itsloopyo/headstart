# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingHpl3 VERSION 0.1.0 LANGUAGES C CXX)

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

# Everything but the hook. Discovery reads the game's code and its script
# listing through the Memory interface only, so the tests and the offline scan
# run it with no game; Game's calls into the engine run only in the backend.
add_library(uht_hpl3_discovery STATIC
    src/script_api.cpp
    src/registrations.cpp
    src/registry.cpp
    src/code_shapes.cpp
    src/discovery.cpp
    src/profile.cpp
    src/game.cpp
)
target_include_directories(uht_hpl3_discovery PUBLIC src)
target_include_directories(uht_hpl3_discovery PRIVATE ${CORE_DIR}/../vendor/minhook/src)
target_link_libraries(uht_hpl3_discovery PUBLIC uht_common)
# hde64, the instruction length decoder discovery walks code with.
target_link_libraries(uht_hpl3_discovery PRIVATE minhook)

add_library(UniversalHeadTracking.Hpl3 SHARED
    src/backend.cpp
    src/listing.cpp
    src/view_hook.cpp
    src/gates.cpp
    src/reticle.cpp
    src/base_offsets.cpp
    src/follow.cpp
    src/head.cpp
)
uht_backend_entry(UniversalHeadTracking.Hpl3 uht)
target_include_directories(UniversalHeadTracking.Hpl3 PRIVATE src ${CORE_DIR}/include)
target_link_libraries(UniversalHeadTracking.Hpl3 PRIVATE
    uht_hpl3_discovery
    cameraunlock
    cameraunlock_hooks
    minhook
    ws2_32
)
target_link_options(UniversalHeadTracking.Hpl3 PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Hpl3 PRIVATE uht_common_dev_input)
endif()
# The build folder is laid out as Headstart installs backend/hpl3/, manifest and profiles included.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Hpl3 POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Hpl3> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Hpl3>/manifest.toml)

# What discovery finds in an executable on disk, mapped as an image and never
# run: for checking a build (or another HPL3 game) before launching it.
add_executable(hpl3_scan tools/scan.cpp)
target_link_libraries(hpl3_scan PRIVATE uht_hpl3_discovery)

add_executable(uht_hpl3_tests tests/hpl3_tests.cpp)
target_include_directories(uht_hpl3_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_hpl3_tests PRIVATE uht_hpl3_discovery)
target_compile_definitions(uht_hpl3_tests PRIVATE UHT_PROFILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_hpl3_tests)
add_test(NAME hpl3 COMMAND uht_hpl3_tests)
