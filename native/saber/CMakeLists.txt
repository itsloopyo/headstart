# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingSaber VERSION 0.1.0 LANGUAGES C CXX)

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

# Discovery and the profile read nothing but the bytes and text they are handed,
# so the tests drive them with no game.
add_library(uht_saber_discovery STATIC
    src/gs/discovery.cpp
    src/gs/eyes_discovery.cpp
    src/gs/sight.cpp
    src/gs/camera_contract.cpp
    src/combine/discovery.cpp
    src/combine/eyes_discovery.cpp
    src/combine/mirror/mirror_discovery.cpp
    src/combine/mirror/mirror_glass.cpp
    src/profile.cpp
)
target_include_directories(uht_saber_discovery PUBLIC src ${CORE_DIR}/include ${CORE_DIR}/../vendor/minhook/src)
target_link_libraries(uht_saber_discovery PUBLIC minhook uht_common)

add_library(UniversalHeadTracking.Saber SHARED
    src/backend.cpp
    src/gs/hook.cpp
    src/combine/camera_hook.cpp
    src/combine/dialog_gate.cpp
    src/combine/eyes.cpp
    src/gs/eyes.cpp
    src/gs/skip.cpp
    src/gs/eye_pictures.cpp
    src/combine/eyes_size.cpp
    src/combine/mirror/mirror_renderer.cpp
    src/combine/mirror/preserving_thunk.cpp
    src/combine/mirror/truck_mirrors.cpp
)
uht_backend_entry(UniversalHeadTracking.Saber uht::saber)
target_include_directories(UniversalHeadTracking.Saber PRIVATE src ${CORE_DIR}/include)
target_link_libraries(UniversalHeadTracking.Saber PRIVATE
    uht_saber_discovery
    uht_common
    cameraunlock
    cameraunlock_hooks
    minhook
    ws2_32
    uht_common_marker
    uht_common_stereo
)
target_link_options(UniversalHeadTracking.Saber PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Saber PRIVATE uht_common_dev_input d3d9 d3d11)
    target_sources(UniversalHeadTracking.Saber PRIVATE src/combine/dev_shot.cpp src/combine/dev_shot_dxgi.cpp
                   src/combine/dev_shot_file.cpp)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself. The build folder is
# laid out as Headstart installs backend/saber/, manifest included.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Saber POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Saber> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Saber>/manifest.toml)

# Discovery over an exe on disk, for checking a new build offline.
add_executable(saber_scan tools/saber_scan.cpp)
target_link_libraries(saber_scan PRIVATE uht_saber_discovery)

enable_testing()
foreach(suite runtime_discovery combine_discovery d3d9_discovery basis profile mirror_discovery mirror_glass mirror_math wwise look_at eyes_discovery eyes_math gs_eyes_discovery gs_frame_tag gs_sight)
    add_executable(uht_saber_${suite}_tests tests/${suite}_tests.cpp)
    target_include_directories(uht_saber_${suite}_tests PRIVATE tests)
    target_link_libraries(uht_saber_${suite}_tests PRIVATE uht_saber_discovery)
    add_test(NAME saber_${suite} COMMAND uht_saber_${suite}_tests)
endforeach()
add_executable(uht_saber_eyes_size_tests tests/eyes_size_tests.cpp src/combine/eyes_size.cpp)
target_include_directories(uht_saber_eyes_size_tests PRIVATE tests src)
target_link_libraries(uht_saber_eyes_size_tests PRIVATE uht_saber_discovery uht_common cameraunlock_hooks minhook d3d11 dxgi)
add_test(NAME saber_eyes_size COMMAND uht_saber_eyes_size_tests)
add_executable(uht_saber_gs_eye_pictures_tests tests/gs_eye_pictures_tests.cpp src/gs/eye_pictures.cpp)
target_include_directories(uht_saber_gs_eye_pictures_tests PRIVATE tests src)
target_link_libraries(uht_saber_gs_eye_pictures_tests PRIVATE uht_saber_discovery uht_common uht_common_stereo cameraunlock d3d12 dxgi)
add_executable(uht_saber_gs_skip_tests tests/gs_skip_tests.cpp src/gs/skip.cpp)
target_include_directories(uht_saber_gs_skip_tests PRIVATE tests src)
target_link_libraries(uht_saber_gs_skip_tests PRIVATE uht_saber_discovery cameraunlock cameraunlock_hooks minhook)
add_test(NAME saber_gs_skip COMMAND uht_saber_gs_skip_tests)
add_test(NAME saber_gs_eye_pictures COMMAND uht_saber_gs_eye_pictures_tests)
target_compile_definitions(uht_saber_profile_tests PRIVATE UHT_SABER_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_saber_profile_tests)
if(UHT_DEV_INPUT)
    add_executable(uht_saber_dev_present_tests tests/dev_present_tests.cpp src/combine/dev_shot_dxgi.cpp src/combine/dev_shot_file.cpp)
    target_include_directories(uht_saber_dev_present_tests PRIVATE src)
    target_link_libraries(uht_saber_dev_present_tests PRIVATE uht_common uht_common_marker cameraunlock_hooks minhook d3d11 dxgi)
    add_test(NAME saber_dev_present COMMAND uht_saber_dev_present_tests)
endif()
