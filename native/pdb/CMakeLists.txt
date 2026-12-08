# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingPdb VERSION 0.1.0 LANGUAGES C CXX)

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

# Everything but the DLL's entry, so the tests drive it in-process against a
# fixture module.
add_library(uht_pdb_core STATIC
    src/symbols.cpp
    src/path.cpp
    src/profile.cpp
    src/detour.cpp
    src/bound_values.cpp
    src/resolve_hook.cpp
    src/view_hook.cpp
    src/reticle.cpp
    src/follow.cpp
    src/weapon.cpp
    src/lean.cpp
)
target_include_directories(uht_pdb_core PUBLIC src)
target_link_libraries(uht_pdb_core PUBLIC uht_common cameraunlock_hooks minhook dbghelp)

add_library(UniversalHeadTracking.Pdb SHARED
    src/backend.cpp
)
uht_backend_entry(UniversalHeadTracking.Pdb uht)
target_link_libraries(UniversalHeadTracking.Pdb PRIVATE
    uht_pdb_core
    cameraunlock
    cameraunlock_hooks
    minhook
    ws2_32
)
target_link_options(UniversalHeadTracking.Pdb PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Pdb PRIVATE uht_common_dev_input)
endif()
# The build folder is laid out as Headstart installs backend/pdb/, manifest and profiles included.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Pdb POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Pdb> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Pdb>/manifest.toml)

# Binds a profile against a game's PDB without running the game.
add_executable(uht_pdb_check tools/pdb_check.cpp)
target_link_libraries(uht_pdb_check PRIVATE uht_pdb_core psapi)

enable_testing()
# A module with a full PDB, whatever the configuration.
add_library(pdb_fixture SHARED tests/fixture.cpp)
target_compile_options(pdb_fixture PRIVATE /Zi /Od /W3 /WX-)
target_link_options(pdb_fixture PRIVATE /DEBUG:FULL /INCREMENTAL:NO)
add_executable(uht_pdb_tests tests/pdb_tests.cpp)
target_link_libraries(uht_pdb_tests PRIVATE uht_pdb_core psapi)
add_dependencies(uht_pdb_tests pdb_fixture)
target_compile_definitions(uht_pdb_tests PRIVATE
    UHT_PDB_FIXTURE=L"$<TARGET_FILE:pdb_fixture>"
    UHT_PROFILES_DIR=L"${CMAKE_CURRENT_SOURCE_DIR}/profiles"
    UHT_MANIFEST="${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml")
uht_prerelease_profiles(uht_pdb_tests)
add_test(NAME pdb COMMAND uht_pdb_tests)
