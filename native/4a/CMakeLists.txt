# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTracking4A VERSION 0.1.0 LANGUAGES C CXX)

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

# Discovery and profiles read an image and TOML only, so the tests drive them
# against the game's exe with no game running.
add_library(uht_4a_discovery STATIC
    src/code_shape.cpp
    src/discover_block.cpp
    src/discover_render_camera.cpp
    src/discover_values.cpp
    src/discovery.cpp
    src/profile.cpp
)
target_include_directories(uht_4a_discovery PUBLIC src)
target_link_libraries(uht_4a_discovery PUBLIC uht_common cameraunlock_hooks)

add_library(UniversalHeadTracking.4A SHARED
    src/backend.cpp
    src/block_view.cpp
    src/render_camera_view.cpp
    src/view_hook.cpp
    src/view_shared.cpp
)
uht_backend_entry(UniversalHeadTracking.4A uht::four_a)
target_link_libraries(UniversalHeadTracking.4A PRIVATE
    uht_4a_discovery
    uht_common
    uht_common_marker
    cameraunlock
    cameraunlock_hooks
    minhook
    ws2_32
)
target_link_options(UniversalHeadTracking.4A PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.4A PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/ from beside itself. The build folder is laid out
# as Headstart installs backend/4a/, manifest included.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.4A POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.4A> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.4A>/manifest.toml)

enable_testing()
add_executable(uht_4a_tests
    tests/four_a_tests.cpp
    tests/render_camera_hook_tests.cpp
    src/block_view.cpp
    src/render_camera_view.cpp
    src/view_hook.cpp
    src/view_shared.cpp
)
target_link_libraries(uht_4a_tests PRIVATE uht_4a_discovery uht_common_marker cameraunlock cameraunlock_hooks minhook ws2_32)
target_compile_definitions(uht_4a_tests PRIVATE UHT_4A_PROFILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_4a_tests)
add_test(NAME four_a COMMAND uht_4a_tests)
