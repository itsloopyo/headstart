# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Team Bondi's engine for L.A. Noire (the 32-bit LANoire.exe).
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingBondi VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "The Team Bondi backend is 32-bit only: configure with -A Win32")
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

# The picture passes' shaders, compiled with the Windows SDK's fxc into headers
# the DLL embeds. The screen fit's shaders are compiled in the game, with
# d3dcompiler_47.dll, as la-noire-headtracking's are.
file(GLOB _bondi_sdk_bins LIST_DIRECTORIES true "$ENV{ProgramFiles\(x86\)}/Windows Kits/10/bin/10.*")
list(SORT _bondi_sdk_bins ORDER DESCENDING)
list(TRANSFORM _bondi_sdk_bins APPEND "/x64")
if(CMAKE_HOST_WIN32)
    find_program(BONDI_FXC fxc HINTS ${_bondi_sdk_bins} REQUIRED)
else()
    # Cross-compiling on Linux (native/cmake/clang-cl-xwin.cmake): fxc is a Windows program, and
    # xwin fetches no SDK tools. An fxc that runs here (fxc.exe under Wine, by a wrapper on PATH
    # or -DBONDI_FXC=) builds the backend; without one it is left out of the tree, and L.A. Noire
    # with it.
    find_program(BONDI_FXC NAMES fxc fxc.exe HINTS ${_bondi_sdk_bins})
    if(NOT BONDI_FXC)
        message(STATUS "bondi: no fxc to compile its shaders with, so the backend is not built")
        return()
    endif()
endif()
set(_bondi_shader_src ${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/post.hlsl)
set(_bondi_shader_dir ${CMAKE_CURRENT_BINARY_DIR}/shaders)
set(_bondi_shader_headers)
foreach(_entry VSFullscreen:vs_5_0 PSAmbientOcclusion:ps_5_0 PSBlurH:ps_5_0 PSBlurV:ps_5_0 PSComposite:ps_5_0)
    string(REPLACE ":" ";" _parts ${_entry})
    list(GET _parts 0 _name)
    list(GET _parts 1 _profile)
    add_custom_command(
        OUTPUT ${_bondi_shader_dir}/${_name}.h
        COMMAND ${CMAKE_COMMAND} -E make_directory ${_bondi_shader_dir}
        COMMAND ${BONDI_FXC} /nologo /O3 /T ${_profile} /E ${_name} /Vn k${_name} /Fh ${_bondi_shader_dir}/${_name}.h ${_bondi_shader_src}
        DEPENDS ${_bondi_shader_src}
        VERBATIM)
    list(APPEND _bondi_shader_headers ${_bondi_shader_dir}/${_name}.h)
endforeach()

add_library(UniversalHeadTracking.Bondi SHARED
    src/backend.cpp
    src/camera.cpp
    src/d3d.cpp
    src/display_modes.cpp
    src/frame_rate.cpp
    src/game_window.cpp
    src/head_turn.cpp
    src/first_person.cpp
    src/layout.cpp
    src/post_fx.cpp
    src/profile.cpp
    src/scan.cpp
    src/screen_fit.cpp
    src/sweep.cpp
    src/torch.cpp
    ${_bondi_shader_headers}
)
uht_backend_entry(UniversalHeadTracking.Bondi uht::bondi)
set_target_properties(UniversalHeadTracking.Bondi PROPERTIES OUTPUT_NAME UniversalHeadTracking.Bondi.x86)
target_include_directories(UniversalHeadTracking.Bondi PRIVATE src ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(UniversalHeadTracking.Bondi PRIVATE uht_common cameraunlock cameraunlock_hooks minhook ws2_32 d3d11 dxgi)
target_link_options(UniversalHeadTracking.Bondi PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Bondi PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Bondi POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Bondi> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Bondi>/manifest.toml)

enable_testing()
add_executable(uht_bondi_tests tests/bondi_tests.cpp src/profile.cpp src/layout.cpp src/scan.cpp)
target_include_directories(uht_bondi_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_bondi_tests PRIVATE uht_common cameraunlock)
target_compile_definitions(uht_bondi_tests PRIVATE UHT_BONDI_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_bondi_tests)
add_test(NAME bondi COMMAND uht_bondi_tests)
