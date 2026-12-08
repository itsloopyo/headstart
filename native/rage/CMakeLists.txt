# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingRage VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_definitions(-DWIN32_LEAN_AND_MEAN -DNOMINMAX -D_CRT_SECURE_NO_WARNINGS -DUNICODE -D_UNICODE)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_options(/permissive- /Zc:__cplusplus /MP /W4 /WX /external:anglebrackets /external:W0)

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

# RDR2 is 64-bit; GTA IV is 32-bit and an older RAGE (another native ABI, a
# camera found by RTTI), so the Win32 build compiles the iv sources instead.
set(RAGE_SHARED_SOURCES
    src/backend_setup.cpp
    src/native_gates.cpp
    src/online_guard.cpp
)
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
add_library(UniversalHeadTracking.Rage SHARED
    ${RAGE_SHARED_SOURCES}
    src/backend.cpp
    src/camera_setter.cpp
    src/head_look.cpp
    src/image_functions.cpp
    src/lean.cpp
    src/natives.cpp
    src/rage_profile.cpp
    src/reticle.cpp
    src/script_tick.cpp
    src/view_hook.cpp
)
else()
add_library(UniversalHeadTracking.Rage SHARED
    ${RAGE_SHARED_SOURCES}
    src/iv/iv_backend.cpp
    src/iv/iv_body.cpp
    src/iv/iv_discovery.cpp
    src/iv/iv_first_person.cpp
    src/iv/iv_head.cpp
    src/iv/iv_lean.cpp
    src/iv/iv_natives.cpp
    src/iv/iv_profile.cpp
    src/iv/iv_reticle.cpp
    src/iv/iv_view.cpp
)
set_target_properties(UniversalHeadTracking.Rage PROPERTIES OUTPUT_NAME UniversalHeadTracking.Rage.x86)
endif()
uht_backend_entry(UniversalHeadTracking.Rage uht::rage)
# hde64 for RDR2's camera setter, hde32 for the 32-bit games' line test results.
target_include_directories(UniversalHeadTracking.Rage PRIVATE src ${CORE_DIR}/../vendor/minhook/src)
target_link_libraries(UniversalHeadTracking.Rage PRIVATE
    uht_common
    cameraunlock
    cameraunlock_hooks
    minhook
    ws2_32
)
target_link_options(UniversalHeadTracking.Rage PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Rage PRIVATE uht_common_dev_input)
    if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
        target_sources(UniversalHeadTracking.Rage PRIVATE src/iv/iv_dev.cpp)
    endif()
endif()
# The backend reads profiles/<exe stem>.toml from beside itself. The build folder is
# laid out as Headstart installs backend/rage/, manifest included.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Rage POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Rage> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Rage>/manifest.toml)

# The profile reader and the native table's shape run without a game.
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
add_executable(uht_rage_tests tests/rage_tests.cpp src/camera_setter.cpp src/image_functions.cpp
    src/native_gates.cpp src/natives.cpp src/online_guard.cpp src/rage_profile.cpp src/reticle.cpp src/view_hook.cpp)
target_include_directories(uht_rage_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests ${CORE_DIR}/../vendor/minhook/src)
target_link_libraries(uht_rage_tests PRIVATE uht_common cameraunlock cameraunlock_hooks minhook)
target_compile_definitions(uht_rage_tests PRIVATE UHT_PROFILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_rage_tests)
add_test(NAME rage COMMAND uht_rage_tests)
else()
add_executable(uht_rage_iv_tests tests/iv_tests.cpp src/iv/iv_body.cpp src/iv/iv_discovery.cpp
    src/iv/iv_first_person.cpp src/iv/iv_lean.cpp
    src/iv/iv_natives.cpp
    src/iv/iv_profile.cpp)
target_include_directories(uht_rage_iv_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests ${CORE_DIR}/../vendor/minhook/src)
target_link_libraries(uht_rage_iv_tests PRIVATE uht_common cameraunlock cameraunlock_hooks minhook)
target_compile_definitions(uht_rage_iv_tests PRIVATE UHT_PROFILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_rage_iv_tests)
add_test(NAME rage_iv COMMAND uht_rage_iv_tests)
endif()
