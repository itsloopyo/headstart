# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingCry VERSION 0.1.0 LANGUAGES C CXX)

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
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)

# The 32-bit build is CryEngine 1's (Far Cry, 2004): its own discovery and
# view hook (src/cry1), the same profile reader.
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    add_library(uht_cry1_discovery STATIC
        src/cry1/cry1_discovery.cpp
        src/cry_profile.cpp
    )
    target_include_directories(uht_cry1_discovery PUBLIC src src/cry1)
    target_include_directories(uht_cry1_discovery PRIVATE ${CORE_DIR}/../vendor/minhook/src)
    target_link_libraries(uht_cry1_discovery PUBLIC uht_common PRIVATE minhook)

    add_library(UniversalHeadTracking.Cry SHARED
        src/cry1/cry1_backend.cpp
        src/cry1/cry1_view.cpp
    )
    uht_backend_entry(UniversalHeadTracking.Cry uht)
    set_target_properties(UniversalHeadTracking.Cry PROPERTIES OUTPUT_NAME UniversalHeadTracking.Cry.x86)
    target_include_directories(UniversalHeadTracking.Cry PRIVATE ${CORE_DIR}/include)
    target_link_libraries(UniversalHeadTracking.Cry PRIVATE uht_cry1_discovery uht_common cameraunlock cameraunlock_hooks minhook ws2_32 psapi version)
    target_link_options(UniversalHeadTracking.Cry PRIVATE /MAP)
    option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
    if(UHT_DEV_INPUT)
        target_link_libraries(UniversalHeadTracking.Cry PRIVATE uht_common_dev_input)
    endif()
    add_custom_command(TARGET UniversalHeadTracking.Cry POST_BUILD
        COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Cry> -P ${UHT_COPY_PROFILES}
        COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Cry>/manifest.toml)

    add_executable(uht_cry1_tests tests/cry1_tests.cpp)
    target_include_directories(uht_cry1_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
    target_link_libraries(uht_cry1_tests PRIVATE uht_cry1_discovery)
    uht_prerelease_profiles(uht_cry1_tests)
    add_test(NAME cry1 COMMAND uht_cry1_tests)
    return()
endif()

# Discovery reads the module through Memory and CodeMap only, so the tests
# drive it against a synthetic image and cry_scan against a DLL on disk.
add_library(uht_cry_discovery STATIC
    src/cry_actor.cpp
    src/cry_calls.cpp
    src/cry_code.cpp
    src/cry_cursor_sites.cpp
    src/cry_discovery.cpp
    src/cry_expansion.cpp
    src/cry_eye_sites.cpp
    src/cry_framework.cpp
    src/cry_game.cpp
    src/cry_named.cpp
    src/cry_pass.cpp
    src/cry_profile.cpp
    src/cry_value.cpp
)
target_include_directories(uht_cry_discovery PUBLIC src)
target_include_directories(uht_cry_discovery PRIVATE ${CORE_DIR}/../vendor/minhook/src)
target_link_libraries(uht_cry_discovery PUBLIC uht_common PRIVATE minhook)

add_library(UniversalHeadTracking.Cry SHARED
    src/backend.cpp
    src/cry_view_hook.cpp
    src/cry_hud_cursor.cpp
    src/cry_hud_projection.cpp
    src/cry_head_light.cpp
    src/cry_state.cpp
    src/cry_head.cpp
    src/cry_cvars.cpp
    src/cry_eyes.cpp
    src/cry_lean.cpp
    src/cry_flash_reticle.cpp
    src/cry_body.cpp
)
uht_backend_entry(UniversalHeadTracking.Cry uht)
target_include_directories(UniversalHeadTracking.Cry PRIVATE ${CORE_DIR}/include ${CORE_DIR}/../vendor/minhook/src)
target_link_libraries(UniversalHeadTracking.Cry PRIVATE uht_cry_discovery uht_common uht_common_marker uht_common_stereo cameraunlock cameraunlock_hooks minhook ws2_32 psapi version)
target_link_options(UniversalHeadTracking.Cry PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Cry PRIVATE uht_common_dev_input d3d11)
    target_sources(UniversalHeadTracking.Cry PRIVATE src/cry_dev_shot.cpp)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself. The build folder is
# laid out as Headstart installs backend/cry/, manifest included.
add_custom_command(TARGET UniversalHeadTracking.Cry POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Cry> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Cry>/manifest.toml)

# CRY_GAME_DLLS, a ;-separated list of installed game DLLs, has the tests run
# discovery over each and compare it with the values recorded for that build
# (tests/cry_tests.cpp InstalledBuilds).
add_executable(uht_cry_tests tests/cry_tests.cpp src/cry_state.cpp tools/map_image.cpp)
target_include_directories(uht_cry_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests tools ${CORE_DIR}/../vendor/minhook/src)
target_link_libraries(uht_cry_tests PRIVATE uht_cry_discovery)
target_compile_definitions(uht_cry_tests PRIVATE UHT_PROFILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_cry_tests)
add_test(NAME cry COMMAND uht_cry_tests)

# Offline: discovery against a game DLL on disk (see tools/cry_scan.cpp).
add_executable(cry_scan tools/cry_scan.cpp tools/map_image.cpp)
target_include_directories(cry_scan PRIVATE ${CORE_DIR}/../vendor/minhook/src)
target_link_libraries(cry_scan PRIVATE uht_cry_discovery)
