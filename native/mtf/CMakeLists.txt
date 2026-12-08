# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Capcom MT Framework: Resident Evil 5 and 6 (-A Win32), Monster Hunter: World (-A x64).
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingMtf VERSION 0.1.0 LANGUAGES C CXX)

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

add_library(UniversalHeadTracking.Mtf SHARED
    src/backend.cpp
    src/mem.cpp
    src/image.cpp
    src/dti.cpp
    src/insn.cpp
    src/props.cpp
    src/view.cpp
    src/gates.cpp
    src/first_person.cpp
    src/head_turn.cpp
    src/window_aspect.cpp
    src/state.cpp
    src/skeleton.cpp
    src/action.cpp
    src/gui_reticle.cpp
    src/reticle_find.cpp
    src/profile.cpp
)
uht_backend_entry(UniversalHeadTracking.Mtf uht::mtf)
# The wall check, a crosshair of sprites or parts, the first-person controls and the renderer's view are found by the shapes of 32-bit code.
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    target_sources(UniversalHeadTracking.Mtf PRIVATE src/fps_controls.cpp src/fps_find.cpp src/lean.cpp src/lean_find.cpp src/reticle.cpp src/draw_view.cpp src/draw_view_find.cpp src/status_find.cpp)
    set_target_properties(UniversalHeadTracking.Mtf PROPERTIES OUTPUT_NAME UniversalHeadTracking.Mtf.x86)
endif()
# The game's code is read with MinHook's own instruction decoder.
set(HDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../cameraunlock-core/vendor/minhook/src/hde)
target_include_directories(UniversalHeadTracking.Mtf PRIVATE src ${HDE_DIR})
target_link_libraries(UniversalHeadTracking.Mtf PRIVATE uht_common cameraunlock cameraunlock_hooks minhook ws2_32)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Mtf PRIVATE uht_common_dev_input)
    # The lab's call census (census.go beside the DLL): which camera functions a frame runs, in order.
    target_sources(UniversalHeadTracking.Mtf PRIVATE src/dev_watch.cpp)
    if(CMAKE_SIZEOF_VOID_P EQUAL 4)
        target_sources(UniversalHeadTracking.Mtf PRIVATE src/dev_census.cpp)
    endif()
endif()
# The backend reads profiles/<exe stem>.toml from beside itself.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Mtf POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Mtf> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Mtf>/manifest.toml)

enable_testing()
# The class registry reader over a built image, and the profiles.
add_executable(uht_mtf_tests tests/mtf_tests.cpp src/mem.cpp src/image.cpp src/dti.cpp src/insn.cpp src/props.cpp src/state.cpp src/skeleton.cpp src/action.cpp src/gui_reticle.cpp src/reticle_find.cpp src/profile.cpp)
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    target_sources(uht_mtf_tests PRIVATE src/lean_find.cpp src/draw_view_find.cpp src/fps_find.cpp src/status_find.cpp)
endif()
target_include_directories(uht_mtf_tests PRIVATE src ${HDE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_mtf_tests PRIVATE uht_common minhook)
target_compile_definitions(uht_mtf_tests PRIVATE UHT_PROFILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_mtf_tests)
add_test(NAME mtf COMMAND uht_mtf_tests)
