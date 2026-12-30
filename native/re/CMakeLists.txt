# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingRE VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_definitions(-DWIN32_LEAN_AND_MEAN -DNOMINMAX -D_CRT_SECURE_NO_WARNINGS -DUNICODE -D_UNICODE)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
# Core's headers are included with angle brackets and read as external, so our
# warning level is not held against them.
add_compile_options(/permissive- /W4 /WX /external:anglebrackets /external:W0)

set(CORE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../cameraunlock-core/cpp)
option(UHT_RE_DEV_INPUT "Take keyboard and mouse from a command file and read the game's types from a console file, for background in-game tests. Never ship it." OFF)
enable_testing()
# native/CMakeLists.txt builds every backend in one tree and adds core and common once, first.
if(NOT TARGET uht_common)
    set(CAMERAUNLOCK_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    # The free look marker hooks the swap chain's Present with MinHook.
    set(CAMERAUNLOCK_BUILD_HOOKS ON CACHE BOOL "" FORCE)
    set(CAMERAUNLOCK_BUILD_RE_ENGINE ON CACHE BOOL "" FORCE)
    add_subdirectory(${CORE_DIR} ${CMAKE_BINARY_DIR}/cameraunlock-core)
    foreach(target cameraunlock cameraunlock_hooks cameraunlock_re_engine cameraunlock_re_engine_game minhook)
        if(TARGET ${target})
            target_compile_options(${target} PRIVATE /W3 /WX-)
        endif()
    endforeach()

    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../common ${CMAKE_BINARY_DIR}/common)
endif()

# The profile reader, the engine's camera matrix to and from the shared view
# frame, and what the first-person mouse look learns from the game: no game,
# so the tests run them.
add_library(uht_re_profile STATIC src/profile.cpp src/re_frame.cpp src/look.cpp src/eyes_math.cpp)
target_include_directories(uht_re_profile PUBLIC src)
target_link_libraries(uht_re_profile PUBLIC uht_common)

# Where each type database version the backend reads keeps each value, for
# core's RE Engine layer, so the tests read hand-made databases through it.
add_library(uht_re_layouts STATIC src/rt/tdb_layouts.cpp)
target_include_directories(uht_re_layouts PUBLIC src)
target_link_libraries(uht_re_layouts PUBLIC cameraunlock_re_engine)

# Core's RE Engine layer finds the script VM and its type database itself and
# hooks the engine's frame stages by pointer, so the backend runs with or
# without REFramework.

add_library(UniversalHeadTracking.RE SHARED src/rt_main.cpp src/camera.cpp src/gate.cpp src/light.cpp src/arm.cpp src/head.cpp src/first_person.cpp src/player.cpp
    src/lean_trace.cpp src/sights.cpp src/ray_cast.cpp src/aim_trace.cpp src/hud.cpp src/field_chain.cpp src/pinned.cpp src/fps_controls.cpp src/fire_line.cpp
    src/two_eyes.cpp src/eye_pair12.cpp src/hud_cover12.cpp src/two_pictures12.cpp src/headset_effects.cpp src/ray_tracing.cpp src/off_centre.cpp src/engine_code.cpp)
target_link_libraries(UniversalHeadTracking.RE PRIVATE uht_re_layouts cameraunlock_re_engine_game uht_re_profile uht_common uht_common_stereo uht_common_marker cameraunlock cameraunlock_hooks minhook ws2_32)
uht_backend_entry(UniversalHeadTracking.RE uht::re)
# pinned.cpp and engine_code.cpp read the game's instructions with MinHook's hde64.
target_include_directories(UniversalHeadTracking.RE PRIVATE ${CORE_DIR}/../vendor/minhook/src)
if(UHT_RE_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.RE PRIVATE uht_common_dev_input dbghelp)
    target_sources(UniversalHeadTracking.RE PRIVATE src/dev_console.cpp)
endif()
# The backend reads profiles/<exe>.toml from beside itself. The build folder is
# laid out as Headstart installs backend/re-engine/, manifest included.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.RE POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.RE> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.RE>/manifest.toml)

add_executable(uht_re_tests tests/profile_tests.cpp tests/frame_tests.cpp tests/layout_tests.cpp tests/hidden_mesh_tests.cpp
    tests/look_tests.cpp tests/eyes_tests.cpp tests/eye_pair_tests.cpp tests/layer_turns_tests.cpp tests/hud_cover_tests.cpp tests/headset_effects_tests.cpp tests/ray_tracing_tests.cpp tests/off_centre_tests.cpp tests/pose_hold_tests.cpp src/off_centre.cpp src/eye_pair12.cpp src/hud_cover12.cpp src/two_pictures12.cpp tests/main.cpp)
target_include_directories(uht_re_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_re_tests PRIVATE uht_re_profile uht_re_layouts uht_common_stereo d3d12)
target_compile_definitions(uht_re_tests PRIVATE UHT_RE_PROFILES=L"${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_re_tests)
add_test(NAME re COMMAND uht_re_tests)
