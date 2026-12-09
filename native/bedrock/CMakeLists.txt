# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingBedrock VERSION 0.1.0 LANGUAGES C CXX)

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

    # The pose path, trackers, hotkeys, config and the profile sections every backend shares.
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../common ${CMAKE_BINARY_DIR}/common)
endif()

# Discovery reads the image it is handed and the profile reads text, so the
# tests drive them with no game.
add_library(uht_bedrock_discovery STATIC
    src/discovery/image_scan.cpp
    src/discovery/code_contract.cpp
    src/discovery/code_resolver.cpp
    src/discovery/layout_resolver.cpp
    src/discovery/session_access.cpp
    src/discovery/lookup_decoder.cpp
    src/discovery/entity_access.cpp
    src/discovery/block_access.cpp
    src/discovery/hit_layout.cpp
    src/discovery/game_rules.cpp
    src/profile.cpp
)
target_include_directories(uht_bedrock_discovery PUBLIC src ${CORE_DIR}/include)
target_link_libraries(uht_bedrock_discovery PUBLIC uht_common cameraunlock cameraunlock_hooks)

add_library(UniversalHeadTracking.Bedrock SHARED
    src/backend.cpp
    src/camera_hook.cpp
    src/crosshair_hook.cpp
    src/session_policy.cpp
    src/entity_walk.cpp
    src/head_turn.cpp
    src/block_lean.cpp
)
uht_backend_entry(UniversalHeadTracking.Bedrock uht::bedrock)
target_include_directories(UniversalHeadTracking.Bedrock PRIVATE src ${CORE_DIR}/include ${CORE_DIR}/../vendor/minhook/include)
target_link_libraries(UniversalHeadTracking.Bedrock PRIVATE
    uht_bedrock_discovery
    uht_common
    cameraunlock
    cameraunlock_hooks
    minhook
    ws2_32
)
target_link_options(UniversalHeadTracking.Bedrock PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Bedrock PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself. The build folder is
# laid out as Headstart installs backend/bedrock/, manifest included.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Bedrock POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Bedrock> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Bedrock>/manifest.toml)

enable_testing()
foreach(suite pose profile discovery session)
    add_executable(uht_bedrock_${suite}_tests tests/${suite}_tests.cpp)
    target_link_libraries(uht_bedrock_${suite}_tests PRIVATE uht_bedrock_discovery)
    add_test(NAME bedrock_${suite} COMMAND uht_bedrock_${suite}_tests)
endforeach()
# The registry walk is the DLL's; the discovery suite walks a registry it builds.
target_sources(uht_bedrock_discovery_tests PRIVATE src/entity_walk.cpp)
target_compile_definitions(uht_bedrock_profile_tests PRIVATE UHT_BEDROCK_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_bedrock_profile_tests)
# bedrock_scan <Minecraft.Windows.exe> runs the backend's discovery on an exe.
add_executable(bedrock_scan tools/bedrock_scan.cpp)
target_link_libraries(bedrock_scan PRIVATE uht_bedrock_discovery)
