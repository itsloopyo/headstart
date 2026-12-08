# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# CATHODE, Creative Assembly's engine (Alien: Isolation). Build with -A Win32.
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingCathode VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "The CATHODE backend is 32-bit only: configure with -A Win32")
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

# The game's code is read with the ObsCure backend's x86 reader (an index of
# its instructions, calls and RTTI over core's DecodeX86).
set(OBSCURE_SRC ${CMAKE_CURRENT_SOURCE_DIR}/../obscure/src)
add_library(uht_cathode_discovery STATIC ${OBSCURE_SRC}/code.cpp src/discover.cpp)
target_include_directories(uht_cathode_discovery PUBLIC src ${OBSCURE_SRC})
target_link_libraries(uht_cathode_discovery PUBLIC cameraunlock_hooks minhook)

add_library(UniversalHeadTracking.Cathode SHARED
    src/backend.cpp
    src/view.cpp
    src/client_aspect.cpp
    src/lean.cpp
    src/hud.cpp
    src/profile.cpp
)
uht_backend_entry(UniversalHeadTracking.Cathode uht::cathode)
target_include_directories(UniversalHeadTracking.Cathode PRIVATE src)
target_link_libraries(UniversalHeadTracking.Cathode PRIVATE uht_cathode_discovery uht_common cameraunlock cameraunlock_hooks minhook ws2_32)
target_link_options(UniversalHeadTracking.Cathode PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Cathode PRIVATE uht_common_dev_input)
    target_sources(UniversalHeadTracking.Cathode PRIVATE src/view_dev.cpp)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Cathode POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Cathode> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Cathode>/manifest.toml)

enable_testing()
add_executable(uht_cathode_tests tests/cathode_tests.cpp src/profile.cpp)
target_include_directories(uht_cathode_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_cathode_tests PRIVATE uht_common uht_cathode_discovery)
target_compile_definitions(uht_cathode_tests PRIVATE UHT_CATHODE_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_cathode_tests)
add_test(NAME cathode COMMAND uht_cathode_tests)
# cathode_scan <AI.exe> prints what the backend's discovery finds in an exe.
add_executable(cathode_scan tools/cathode_scan.cpp)
target_link_libraries(cathode_scan PRIVATE uht_cathode_discovery cameraunlock)
