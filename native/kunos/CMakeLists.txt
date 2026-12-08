# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingKunos VERSION 0.1.0 LANGUAGES C CXX)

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

# Discovery, profiles and the telemetry status: they read an image, TOML and a
# page, so the tests drive them against synthetic images and the installed exe
# with no game running.
add_library(uht_kunos_discovery STATIC
    src/discovery.cpp
    src/profile.cpp
    src/telemetry.cpp
)
target_include_directories(uht_kunos_discovery PUBLIC src)
target_link_libraries(uht_kunos_discovery PUBLIC uht_common)

add_library(UniversalHeadTracking.Kunos SHARED
    src/backend.cpp
    src/view_hook.cpp
)
uht_backend_entry(UniversalHeadTracking.Kunos uht::kunos)
target_link_libraries(UniversalHeadTracking.Kunos PRIVATE
    uht_kunos_discovery
    uht_common
    cameraunlock
    cameraunlock_hooks
    ws2_32
)
target_link_options(UniversalHeadTracking.Kunos PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Kunos PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/ from beside itself. The build folder is laid out
# as Headstart installs backend/kunos/, manifest included.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Kunos POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Kunos> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Kunos>/manifest.toml)

enable_testing()
add_executable(uht_kunos_tests tests/kunos_tests.cpp)
target_include_directories(uht_kunos_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_kunos_tests PRIVATE uht_kunos_discovery)
target_compile_definitions(uht_kunos_tests PRIVATE UHT_KUNOS_PROFILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_kunos_tests)
add_test(NAME kunos COMMAND uht_kunos_tests)
