# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingCreation VERSION 0.1.0 LANGUAGES C CXX)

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
# Discovery and profiles read through the Memory interface or an image and
# touch no hooks, so the tests drive them against a synthetic process and
# against the game's exe with no game running.
add_library(uht_creation_discovery STATIC
    src/creation_code_common.cpp
    src/creation_code_eyes.cpp
    src/creation_code_aim.cpp
    src/creation_code_camera.cpp
    src/creation_code_cell_pick.cpp
    src/creation_code_first_person.cpp
    src/creation_code_hud.cpp
    src/creation_code_player.cpp
    src/creation_code_scaleform.cpp
    src/creation_code_ship.cpp
    src/creation_code_timer.cpp
    src/creation_code_weapon.cpp
    src/creation_discovery.cpp
    src/creation_profile.cpp
)
target_include_directories(uht_creation_discovery PUBLIC src)
target_link_libraries(uht_creation_discovery PUBLIC uht_common cameraunlock_hooks)

add_library(UniversalHeadTracking.Creation SHARED
    src/backend.cpp
    src/creation_view.cpp
    src/creation_first_person.cpp
    src/creation_aim.cpp
    src/creation_ship.cpp
    src/creation_ship_reticle.cpp
    src/creation_ship_lock.cpp
    src/creation_reticle.cpp
    src/creation_aim_depth.cpp
    src/creation_eyes.cpp
    src/creation_history.cpp
    src/creation_screen.cpp
    src/creation_menus.cpp
    src/creation_movies.cpp
    src/creation_follow.cpp
    src/creation_head.cpp
    src/creation_lean.cpp
    src/creation_player.cpp
    src/creation_rig.cpp
    src/creation_weapon.cpp
)
uht_backend_entry(UniversalHeadTracking.Creation uht::creation)
target_include_directories(UniversalHeadTracking.Creation PRIVATE src)
target_link_libraries(UniversalHeadTracking.Creation PRIVATE
    uht_creation_discovery
    cameraunlock
    cameraunlock_hooks
    minhook
    ws2_32
    uht_common_marker
    uht_common_stereo
)
target_link_options(UniversalHeadTracking.Creation PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Creation PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself. The build folder is
# laid out as Headstart installs backend/creation/, manifest included.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Creation POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Creation> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Creation>/manifest.toml)

enable_testing()
add_executable(uht_creation_tests tests/creation_tests.cpp)
target_link_libraries(uht_creation_tests PRIVATE uht_creation_discovery)
target_compile_definitions(uht_creation_tests PRIVATE UHT_PROFILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_creation_tests)
add_test(NAME creation COMMAND uht_creation_tests)
add_executable(uht_creation_first_person_tests tests/first_person_tests.cpp src/creation_first_person.cpp)
target_include_directories(uht_creation_first_person_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_creation_first_person_tests PRIVATE uht_creation_discovery cameraunlock cameraunlock_hooks minhook)
add_test(NAME creation_first_person COMMAND uht_creation_first_person_tests)
add_executable(uht_creation_auto_aim_tests
    tests/auto_aim_tests.cpp
    src/creation_aim.cpp
    src/creation_aim_depth.cpp
    src/creation_eyes.cpp
    src/creation_follow.cpp
    src/creation_head.cpp
    src/creation_history.cpp
    src/creation_lean.cpp
    src/creation_menus.cpp
    src/creation_movies.cpp
    src/creation_player.cpp
    src/creation_rig.cpp
    src/creation_screen.cpp
    src/creation_view.cpp
)
target_include_directories(uht_creation_auto_aim_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_creation_auto_aim_tests PRIVATE uht_creation_discovery cameraunlock cameraunlock_hooks minhook ws2_32 uht_common_marker uht_common_stereo)
add_test(NAME creation_auto_aim COMMAND uht_creation_auto_aim_tests)
add_executable(uht_creation_frozen_tests
    tests/frozen_tests.cpp
    src/creation_follow.cpp
    src/creation_head.cpp
    src/creation_lean.cpp
    src/creation_player.cpp
    src/creation_rig.cpp
    src/creation_view.cpp
)
target_include_directories(uht_creation_frozen_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_creation_frozen_tests PRIVATE uht_creation_discovery cameraunlock cameraunlock_hooks minhook ws2_32)
add_test(NAME creation_frozen COMMAND uht_creation_frozen_tests)
add_executable(uht_creation_eyes_tests tests/eyes_tests.cpp src/creation_aim_depth.cpp src/creation_history.cpp src/creation_movies.cpp src/creation_screen.cpp)
target_include_directories(uht_creation_eyes_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_creation_eyes_tests PRIVATE uht_creation_discovery cameraunlock d3d11 d3dcompiler)
add_test(NAME creation_eyes COMMAND uht_creation_eyes_tests)
add_executable(uht_creation_draw_tests tests/draw_tests.cpp src/creation_aim_depth.cpp src/creation_history.cpp src/creation_movies.cpp src/creation_screen.cpp)
target_include_directories(uht_creation_draw_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_creation_draw_tests PRIVATE uht_creation_discovery cameraunlock cameraunlock_hooks minhook uht_common_marker uht_common_stereo)
add_test(NAME creation_draw COMMAND uht_creation_draw_tests)
