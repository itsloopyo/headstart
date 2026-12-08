# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Burnout Paradise (Criterion's own engine). Build with -A Win32.
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingCriterion VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "The Criterion backend is 32-bit only: configure with -A Win32")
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

add_library(UniversalHeadTracking.Criterion SHARED
    src/backend.cpp
    src/view.cpp
    src/device_methods.cpp
    src/cull.cpp
    src/game_image.cpp
    src/gates.cpp
    src/gate_recipes.cpp
    src/cull_recipes.cpp
    src/image_scan.cpp
    src/profile.cpp
)
set_target_properties(UniversalHeadTracking.Criterion PROPERTIES OUTPUT_NAME UniversalHeadTracking.Criterion.x86)
target_include_directories(UniversalHeadTracking.Criterion PRIVATE src)
target_link_libraries(UniversalHeadTracking.Criterion PRIVATE uht_common cameraunlock cameraunlock_hooks minhook ws2_32)
uht_backend_entry(UniversalHeadTracking.Criterion uht::criterion)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Criterion PRIVATE uht_common_dev_input)
    target_sources(UniversalHeadTracking.Criterion PRIVATE src/view_dev.cpp)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Criterion POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Criterion> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Criterion>/manifest.toml)

enable_testing()
# The projection's math and the profiles.
add_executable(uht_criterion_tests tests/criterion_tests.cpp src/profile.cpp src/gate_recipes.cpp src/cull_recipes.cpp src/image_scan.cpp)
target_include_directories(uht_criterion_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_criterion_tests PRIVATE uht_common)
target_compile_definitions(uht_criterion_tests PRIVATE UHT_CRITERION_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_criterion_tests)
add_test(NAME criterion COMMAND uht_criterion_tests)
