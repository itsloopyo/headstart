# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingIdTech VERSION 0.1.0 LANGUAGES C CXX)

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

# The string and rip-relative scans, id Tech's frame (Y left, rows forward,
# left, up), the type tables, object paths and the heap sweep for live objects
# are the id Tech 5 backend's.
set(IDTECH5_SRC ${CMAKE_CURRENT_SOURCE_DIR}/../idtech5/src)

# Doom 3 and Brink are 32-bit; the later games are 64-bit. One source tree, two
# DLLs, and what is written for one architecture's code is built only for it.
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    set(IDTECH_ARCH x86)
else()
    set(IDTECH_ARCH x64)
endif()

# Discovery and the view fit read the engine through Memory only, and the
# rest of this library touches no game at all, so the tests drive them against
# a synthetic image with no game and no hooks.
add_library(uht_idtech_discovery STATIC
    src/idtech_discovery.cpp
    src/idtech_discovery_${IDTECH_ARCH}.cpp
    src/idtech_view_fit.cpp
    src/idtech_profile.cpp
    src/idtech_cvar.cpp
    src/idtech_canvas.cpp
    src/idtech_kept_views.cpp
    src/idtech_model_fov.cpp
    src/idtech_swf_flat.cpp
    src/idtech_swf_layout.cpp
    ${IDTECH5_SRC}/image_scan.cpp
    ${IDTECH5_SRC}/typeinfo.cpp
    ${IDTECH5_SRC}/live_objects.cpp
    ${IDTECH5_SRC}/id_path.cpp
)
target_include_directories(uht_idtech_discovery PUBLIC src ${IDTECH5_SRC})
target_include_directories(uht_idtech_discovery PRIVATE ${CORE_DIR}/../vendor/minhook/src)
target_link_libraries(uht_idtech_discovery PUBLIC uht_common PRIVATE minhook)

# The hooks written for one architecture's calling convention.
if(IDTECH_ARCH STREQUAL x86)
    set(IDTECH_ARCH_HUD src/idtech_hud_windows_x86.cpp)
else()
    set(IDTECH_ARCH_HUD
        src/idtech_hud_canvas_x64.cpp
        src/idtech_hud_logic_ui_x64.cpp
        src/idtech_hud_projection_x64.cpp
        src/idtech_hud_swf_x64.cpp
        src/idtech_near_models_x64.cpp)
endif()

add_library(UniversalHeadTracking.IdTech SHARED
    src/idtech_backend.cpp
    src/idtech_view_hook.cpp
    src/idtech_gates.cpp
    src/idtech_modules.cpp
    src/idtech_types.cpp
    src/idtech_crosshair.cpp
    src/idtech_world.cpp
    src/idtech_light.cpp
    src/idtech_hud_sprites.cpp
    src/idtech_hud_guis.cpp
    ${IDTECH_ARCH_HUD}
    ${IDTECH5_SRC}/sweeper.cpp
)
uht_backend_entry(UniversalHeadTracking.IdTech uht::idtech)
target_include_directories(UniversalHeadTracking.IdTech PRIVATE src ${CORE_DIR}/include)
target_link_libraries(UniversalHeadTracking.IdTech PRIVATE
    uht_idtech_discovery
    uht_common
    cameraunlock
    cameraunlock_hooks
    minhook
    ws2_32
)
target_link_options(UniversalHeadTracking.IdTech PRIVATE /MAP)
if(IDTECH_ARCH STREQUAL x86)
    set_target_properties(UniversalHeadTracking.IdTech PROPERTIES OUTPUT_NAME UniversalHeadTracking.IdTech.x86)
endif()
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.IdTech PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself. The build folder is
# laid out as Headstart installs backend/idtech/, manifest included.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.IdTech POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.IdTech> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.IdTech>/manifest.toml)

enable_testing()
add_executable(uht_idtech_tests tests/idtech_tests.cpp)
target_link_libraries(uht_idtech_tests PRIVATE uht_idtech_discovery)
target_include_directories(uht_idtech_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_compile_definitions(uht_idtech_tests PRIVATE UHT_PROFILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_idtech_tests)
add_test(NAME idtech COMMAND uht_idtech_tests)

# Offline: discovery against a game executable on disk (see tools/idtech_scan.cpp).
add_executable(idtech_scan tools/idtech_scan.cpp)
target_link_libraries(idtech_scan PRIVATE uht_idtech_discovery)
