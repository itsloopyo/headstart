# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingUnreal VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_definitions(-DWIN32_LEAN_AND_MEAN -DNOMINMAX -D_CRT_SECURE_NO_WARNINGS -DUNICODE -D_UNICODE)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_options(/permissive- /Zc:__cplusplus /MP /W4 /WX)

set(CORE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../cameraunlock-core/cpp)
enable_testing()
# native/CMakeLists.txt builds every backend in one tree and adds core and common once, first.
if(NOT TARGET uht_common)
    set(CAMERAUNLOCK_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(CAMERAUNLOCK_BUILD_HOOKS ON CACHE BOOL "" FORCE)
    set(CAMERAUNLOCK_BUILD_UNREAL ON CACHE BOOL "" FORCE)
    add_subdirectory(${CORE_DIR} ${CMAKE_BINARY_DIR}/cameraunlock-core)
    # Core is built at its own warning level, not ours.
    foreach(target cameraunlock cameraunlock_hooks cameraunlock_unreal minhook)
        if(TARGET ${target})
            target_compile_options(${target} PRIVATE /W3 /WX-)
        endif()
    endforeach()

    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../common ${CMAKE_BINARY_DIR}/common)
endif()

# Discovery: reads engine structures through the Memory interface only, so the
# tests drive it against a synthetic heap with no game and no Windows hooks.
add_library(uht_unreal_discovery STATIC
    src/camera_view.cpp
    src/ue_engine.cpp
    src/discovery.cpp
    src/ue_path.cpp
    src/third_person_while.cpp
    src/profile.cpp
    src/ue3_discovery.cpp
    src/ue3_reflection.cpp
    src/ue3_path.cpp
    src/ascent_scan.cpp
    src/stereo_engine.cpp
    src/stereo_rules.cpp
    src/ue3_two_eyes.cpp
    src/ue3_speed_blur.cpp
    src/ue3_headset_effects.cpp
    src/shared_exposure.cpp
    src/user_settings.cpp
)
# A 32-bit build reads x86 code with its own walker; the 64-bit code analysis
# in ue3_discovery.cpp is compiled out of it.
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    target_sources(uht_unreal_discovery PRIVATE src/ue3_discovery_x86.cpp)
endif()
target_include_directories(uht_unreal_discovery PUBLIC src)
target_link_libraries(uht_unreal_discovery PUBLIC uht_common cameraunlock_unreal cameraunlock_hooks)
target_include_directories(uht_unreal_discovery PRIVATE ${CORE_DIR}/../vendor/minhook/src)
# hde64 or hde32, the instruction length decoder UE3 discovery walks code with.
target_link_libraries(uht_unreal_discovery PRIVATE minhook)

add_library(UniversalHeadTracking.Unreal SHARED
    src/backend.cpp
    src/ue3_view_hook.cpp
    src/ue3_carry.cpp
    src/ue3_first_person.cpp
    src/ue3_lean.cpp
    src/ue3_stereo.cpp
)
uht_backend_entry(UniversalHeadTracking.Unreal uht)
# Unreal Engine 4 and 5 shipped no 32-bit games the fleet targets, and their
# hooks are written for the x64 calling convention: the 32-bit backend is UE3's.
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    target_sources(UniversalHeadTracking.Unreal PRIVATE
        src/view_hook.cpp
        src/view_scene.cpp
        src/view_gates.cpp
        src/view_first_person.cpp
        src/gfx_movie.cpp
        src/screen_position.cpp
        src/hud_texture.cpp
        src/panel_view.cpp
        src/im2d_quads.cpp
        src/ue_marker.cpp
        src/lean_trace.cpp
        src/follow.cpp
        src/hands.cpp
        src/held.cpp
        src/weapon_pose.cpp
        src/eye_follow.cpp
        src/foreground_hook.cpp
        src/skeleton.cpp
        src/aim_point.cpp
        src/weapon_view_fov.cpp
        src/head_bones.cpp
        src/first_person.cpp
        src/body_copy.cpp
        src/body_turn.cpp
        src/player_hidden.cpp
        src/hide_while_turned.cpp
        src/screen_cover.cpp
        src/left_out.cpp
        src/head_online.cpp
        src/process_event_hook.cpp
        src/hud_canvas.cpp
        src/mouse_look.cpp
        src/ascent_steering.cpp
        src/ascent_rig.cpp
        src/ascent_coop.cpp
        src/ascent_ammo.cpp
        src/ascent_split_hud.cpp
        src/ascent_radar.cpp
        src/ascent_pad_crosshair.cpp
        src/ascent_inside.cpp
        src/ascent_pointer.cpp
        src/ascent_markers.cpp
        src/abzu_steering.cpp
        src/weird_west_steering.cpp
        src/gta_trilogy_steering.cpp
        src/stereo_view.cpp
        src/stereo_detour.cpp
        src/eye_by_eye.cpp
        src/particle_lights.cpp
        src/decal_pass.cpp
        src/eye_copy.cpp
        src/scope_capture.cpp
        src/own_scope.cpp
        src/headset_effects.cpp
        src/view_settings.cpp
    )
endif()
target_link_libraries(UniversalHeadTracking.Unreal PRIVATE uht_common_marker uht_common_stereo)
target_include_directories(UniversalHeadTracking.Unreal PRIVATE src ${CORE_DIR}/include)
target_link_libraries(UniversalHeadTracking.Unreal PRIVATE
    uht_unreal_discovery
    cameraunlock
    cameraunlock_hooks
    minhook
    ws2_32
)
# The 32-bit build sits beside the 64-bit one in the backend's folder, so both
# read the same profiles and keep their settings files side by side.
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    set_target_properties(UniversalHeadTracking.Unreal PROPERTIES OUTPUT_NAME UniversalHeadTracking.Unreal.x86)
endif()
# A fault offset in a crash report names nothing without the map.
target_link_options(UniversalHeadTracking.Unreal PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Unreal PRIVATE uht_common_dev_input)
    target_sources(UniversalHeadTracking.Unreal PRIVATE ../common/src/dev_frame9.cpp)
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        target_sources(UniversalHeadTracking.Unreal PRIVATE src/ue_dev_console.cpp)
    endif()
endif()
# The backend reads profiles/<exe stem>.toml from beside itself. The build folder is
# laid out as Headstart installs backend/unreal/, manifest included.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Unreal POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Unreal> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Unreal>/manifest.toml)

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    add_executable(uht_unreal_tests tests/discovery_tests.cpp src/panel_view.cpp src/headset_effects.cpp src/view_settings.cpp src/scope_capture.cpp src/own_scope.cpp)
    target_include_directories(uht_unreal_tests PRIVATE ${CORE_DIR}/include)
    target_link_libraries(uht_unreal_tests PRIVATE uht_unreal_discovery)
    target_compile_definitions(uht_unreal_tests PRIVATE UHT_PROFILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
    uht_prerelease_profiles(uht_unreal_tests)
    add_test(NAME discovery COMMAND uht_unreal_tests)

    # The view hook's own arithmetic, which needs no engine.
    add_executable(uht_unreal_view_tests tests/view_tests.cpp src/view_scene.cpp src/stereo_detour.cpp src/particle_lights.cpp src/decal_pass.cpp)
    target_include_directories(uht_unreal_view_tests PRIVATE ${CORE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
    target_link_libraries(uht_unreal_view_tests PRIVATE uht_unreal_discovery uht_common_marker uht_common_stereo)
    add_test(NAME view COMMAND uht_unreal_view_tests)

    # The crosshair mover's measurement, which needs no engine.
    add_executable(uht_unreal_reticle_tests tests/reticle_tests.cpp)
    target_include_directories(uht_unreal_reticle_tests PRIVATE ${CORE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
    add_test(NAME reticle COMMAND uht_unreal_reticle_tests)

    # The bone pass and what is held, against an engine made in the test's own memory.
    add_executable(uht_unreal_held_tests tests/held_tests.cpp src/held.cpp src/skeleton.cpp src/follow.cpp)
    target_include_directories(uht_unreal_held_tests PRIVATE ${CORE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
    target_link_libraries(uht_unreal_held_tests PRIVATE uht_unreal_discovery cameraunlock)
    target_compile_definitions(uht_unreal_held_tests PRIVATE UHT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src")
    add_test(NAME held COMMAND uht_unreal_held_tests)
endif()
add_executable(uht_unreal_ue3_tests tests/ue3_tests.cpp src/ue3_carry.cpp src/ue3_first_person.cpp)
target_include_directories(uht_unreal_ue3_tests PRIVATE ${CORE_DIR}/include)
target_link_libraries(uht_unreal_ue3_tests PRIVATE uht_unreal_discovery)
target_compile_definitions(uht_unreal_ue3_tests PRIVATE UHT_PROFILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/profiles" UHT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src")
uht_prerelease_profiles(uht_unreal_ue3_tests)
add_test(NAME ue3 COMMAND uht_unreal_ue3_tests)
