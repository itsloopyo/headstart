# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingIdTech5 VERSION 0.1.0 LANGUAGES C CXX)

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

# Discovery reads the engine through Memory only, so the tests drive it against
# a synthetic image with no game and no hooks.
add_library(uht_idtech5_discovery STATIC
    src/typeinfo.cpp
    src/image_scan.cpp
    src/id_discovery.cpp
    src/live_objects.cpp
    src/id_path.cpp
    src/id_profile.cpp
    src/id_gates.cpp
)
target_include_directories(uht_idtech5_discovery PUBLIC src)
target_include_directories(uht_idtech5_discovery PRIVATE ${CORE_DIR}/../vendor/minhook/src)
target_link_libraries(uht_idtech5_discovery PUBLIC uht_common PRIVATE minhook)

add_library(UniversalHeadTracking.IdTech5 SHARED
    src/id_backend.cpp
    src/id_view_hook.cpp
    src/id_lean.cpp
    src/id_reticle.cpp
    src/id_markers.cpp
    src/id_rig.cpp
    src/id_weapon.cpp
    src/sweeper.cpp
)
uht_backend_entry(UniversalHeadTracking.IdTech5 uht::idt)
target_include_directories(UniversalHeadTracking.IdTech5 PRIVATE src ${CORE_DIR}/include)
target_link_libraries(UniversalHeadTracking.IdTech5 PRIVATE
    uht_idtech5_discovery
    uht_common
    cameraunlock
    cameraunlock_hooks
    minhook
    ws2_32
)
target_link_options(UniversalHeadTracking.IdTech5 PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.IdTech5 PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself. The build folder is
# laid out as Headstart installs backend/idtech5/, manifest included.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.IdTech5 POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.IdTech5> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.IdTech5>/manifest.toml)

enable_testing()
add_executable(uht_idtech5_tests tests/idtech5_tests.cpp)
target_link_libraries(uht_idtech5_tests PRIVATE uht_idtech5_discovery)
target_include_directories(uht_idtech5_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_compile_definitions(uht_idtech5_tests PRIVATE UHT_PROFILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_idtech5_tests)
add_test(NAME idtech5 COMMAND uht_idtech5_tests)

# Offline: discovery against a game executable on disk (see tools/idtech5_scan.cpp).
add_executable(idtech5_scan tools/idtech5_scan.cpp)
target_link_libraries(idtech5_scan PRIVATE uht_idtech5_discovery)
