# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingPrism3D VERSION 0.1.0 LANGUAGES C CXX)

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

add_library(UniversalHeadTracking.Prism3D SHARED src/plugin.cpp src/engine.cpp src/two_eyes.cpp src/turned_lens.cpp src/plugin.def)
# SCS Software's SDK headers, MIT (scs-sdk/LICENSE.txt).
target_include_directories(UniversalHeadTracking.Prism3D SYSTEM PRIVATE scs-sdk/include)
target_link_libraries(UniversalHeadTracking.Prism3D PRIVATE
    uht_common
    uht_common_stereo
    uht_common_marker
    cameraunlock
    cameraunlock_hooks
    d3dcompiler
    ws2_32
)
target_link_options(UniversalHeadTracking.Prism3D PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Prism3D PRIVATE uht_common_dev_input)
endif()
# The build folder is laid out as Headstart installs backend/prism3d/, manifest included. The
# profiles are for the app; the plugin reads none.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Prism3D POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Prism3D> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Prism3D>/manifest.toml)

enable_testing()
add_executable(uht_prism3d_tests tests/prism3d_tests.cpp tests/eyes_tests.cpp tests/two_eyes_tests.cpp
    src/engine.cpp src/two_eyes.cpp src/turned_lens.cpp)
target_include_directories(uht_prism3d_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_include_directories(uht_prism3d_tests SYSTEM PRIVATE scs-sdk/include)
target_link_libraries(uht_prism3d_tests PRIVATE uht_common uht_common_stereo uht_common_marker cameraunlock cameraunlock_hooks d3dcompiler)
# The tests load the plugin as the game does.
add_dependencies(uht_prism3d_tests UniversalHeadTracking.Prism3D)
target_compile_definitions(uht_prism3d_tests PRIVATE UHT_PRISM3D_PLUGIN="$<TARGET_FILE:UniversalHeadTracking.Prism3D>")
add_test(NAME prism3d COMMAND uht_prism3d_tests)
