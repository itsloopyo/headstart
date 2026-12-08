# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Remedy's MAX-FX engine, for Max Payne and Max Payne 2: The Fall of Max Payne.
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingMaxFx VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "The MAX-FX backend is 32-bit only: configure with -A Win32")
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

# The crosshair's trace is read with the ObsCure backend's x86 reader (an
# index of an image's instructions and calls over core's DecodeX86).
set(OBSCURE_SRC ${CMAKE_CURRENT_SOURCE_DIR}/../obscure/src)
add_library(uht_maxfx_pure STATIC src/decode.cpp src/trace_groups.cpp ${OBSCURE_SRC}/code.cpp)
target_include_directories(uht_maxfx_pure PUBLIC src PRIVATE ${OBSCURE_SRC})
target_link_libraries(uht_maxfx_pure PUBLIC cameraunlock_hooks PRIVATE minhook)

add_library(UniversalHeadTracking.MaxFx SHARED
    src/backend.cpp
    src/game.cpp
    src/lean.cpp
    src/view.cpp
    src/profile.cpp
)
uht_backend_entry(UniversalHeadTracking.MaxFx uht::maxfx)
set_target_properties(UniversalHeadTracking.MaxFx PROPERTIES OUTPUT_NAME UniversalHeadTracking.MaxFx.x86)
target_include_directories(UniversalHeadTracking.MaxFx PRIVATE src)
target_link_libraries(UniversalHeadTracking.MaxFx PRIVATE uht_maxfx_pure uht_common cameraunlock cameraunlock_hooks minhook ws2_32)
target_link_options(UniversalHeadTracking.MaxFx PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.MaxFx PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.MaxFx POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.MaxFx> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.MaxFx>/manifest.toml)

enable_testing()
# MAXFX_E2MFC_DLLS, a ;-separated list of installed e2mfc.dll files, has the
# tests read each one's offsets as the backend does and compare them with the
# values recorded for that build (tests/maxfx_tests.cpp InstalledBuilds).
# MAXFX_GAME_OBJECTS_DLL names Max Payne 2's X_GameObjectsMFC.dll, whose
# crosshair trace the tests read the lean's groups off.
add_executable(uht_maxfx_tests tests/maxfx_tests.cpp)
target_include_directories(uht_maxfx_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_maxfx_tests PRIVATE uht_maxfx_pure uht_common)
add_test(NAME maxfx COMMAND uht_maxfx_tests)
add_executable(uht_maxfx_profile_tests tests/profile_tests.cpp src/profile.cpp)
target_include_directories(uht_maxfx_profile_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_maxfx_profile_tests PRIVATE uht_maxfx_pure uht_common)
target_compile_definitions(uht_maxfx_profile_tests PRIVATE UHT_MAXFX_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_maxfx_profile_tests)
add_test(NAME maxfx_profile COMMAND uht_maxfx_profile_tests)
