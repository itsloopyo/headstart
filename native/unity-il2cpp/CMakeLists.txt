# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingUnityIl2cpp VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_definitions(-DWIN32_LEAN_AND_MEAN -DNOMINMAX -D_CRT_SECURE_NO_WARNINGS)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_options(/permissive- /W4 /WX /external:anglebrackets /external:W0)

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

# The profile reader, member path grammar, Unity maths, a scope's calling convention, the MethodInfo reader, a place in the player loop
# and 3D's layers: no game, so tests can link them.
add_library(uht_unity_il2cpp_profile STATIC src/profile.cpp src/member_path.cpp src/unity_math.cpp src/scope_abi.cpp src/method_info.cpp
    src/player_loop.cpp src/stereo_layers.cpp)
target_include_directories(uht_unity_il2cpp_profile PUBLIC src)
target_link_libraries(uht_unity_il2cpp_profile PUBLIC uht_common)

add_library(UniversalHeadTracking.UnityIl2cpp SHARED
    src/dllmain.cpp
    src/aim.cpp
    src/backend.cpp
    src/body.cpp
    src/camera_stacks.cpp
    src/eye_pictures.cpp
    src/first_person.cpp
    src/frame_ends.cpp
    src/frame_hooks.cpp
    src/gates.cpp
    src/hdrp_settings.cpp
    src/il2cpp_api.cpp
    src/pipeline_ui.cpp
    src/player_seats.cpp
    src/runtime.cpp
    src/scene_canvases.cpp
    src/scopes.cpp
    src/screen_cameras.cpp
    src/stereo.cpp
    src/stereo_engine.cpp
    src/stereo_pictures.cpp
    src/stereo_screen12.cpp
    src/temporal_effects.cpp
    src/textures12.cpp
    src/ui_blend.cpp
    src/trailmakers_camera.cpp
    src/unity_engine.cpp
    src/vr.cpp
    src/vr_engine.cpp
    src/vr_eyes.cpp
    src/vrising_camera.cpp
    src/vrising_users.cpp
    src/weapon_pass.cpp
    src/put_away.cpp
    src/widescreen.cpp
)
target_link_libraries(UniversalHeadTracking.UnityIl2cpp PRIVATE uht_unity_il2cpp_profile uht_common uht_common_marker uht_common_stereo cameraunlock cameraunlock_hooks minhook ws2_32 version)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_sources(UniversalHeadTracking.UnityIl2cpp PRIVATE src/dev_calls.cpp)
    target_link_libraries(UniversalHeadTracking.UnityIl2cpp PRIVATE uht_common_dev_input)
endif()
# The build folder is laid out as Headstart installs backend/unity-il2cpp/, manifest and profiles included.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.UnityIl2cpp POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.UnityIl2cpp> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.UnityIl2cpp>/manifest.toml)

add_executable(uht_unity_il2cpp_tests tests/main.cpp tests/profile_tests.cpp tests/path_tests.cpp tests/math_tests.cpp tests/hook_tests.cpp tests/scope_tests.cpp tests/method_info_tests.cpp tests/stereo_tests.cpp tests/vr_tests.cpp
    src/vrising_users.cpp)
target_include_directories(uht_unity_il2cpp_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_unity_il2cpp_tests PRIVATE uht_unity_il2cpp_profile cameraunlock_hooks minhook)
target_compile_definitions(uht_unity_il2cpp_tests PRIVATE UHT_IL2CPP_PROFILES=L"${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_unity_il2cpp_tests)
add_test(NAME unity_il2cpp COMMAND uht_unity_il2cpp_tests)
