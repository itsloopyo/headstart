# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Eidos Montreal's Dawn Engine (Deus Ex: Mankind Divided). Build with -A x64.
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingDawn VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "The Dawn backend is 64-bit only: configure with -A x64")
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

add_library(uht_dawn_discovery STATIC src/discover.cpp)
target_include_directories(uht_dawn_discovery PUBLIC src)
target_link_libraries(uht_dawn_discovery PUBLIC cameraunlock_hooks)

add_library(UniversalHeadTracking.Dawn SHARED
    src/backend.cpp
    src/view.cpp
    src/reticle.cpp
    src/sights.cpp
    src/lean.cpp
    src/profile.cpp
    src/vtable.cpp
)
uht_backend_entry(UniversalHeadTracking.Dawn uht::dawn)
target_include_directories(UniversalHeadTracking.Dawn PRIVATE src)
target_link_libraries(UniversalHeadTracking.Dawn PRIVATE uht_dawn_discovery uht_common uht_common_marker cameraunlock cameraunlock_hooks minhook ws2_32)
target_link_options(UniversalHeadTracking.Dawn PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Dawn PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Dawn POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Dawn> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Dawn>/manifest.toml)

enable_testing()
add_executable(uht_dawn_tests tests/dawn_tests.cpp)
target_include_directories(uht_dawn_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_dawn_tests PRIVATE uht_dawn_discovery uht_common)
add_test(NAME dawn COMMAND uht_dawn_tests)
add_executable(uht_dawn_profile_tests tests/profile_tests.cpp src/profile.cpp)
target_include_directories(uht_dawn_profile_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_dawn_profile_tests PRIVATE uht_common)
target_compile_definitions(uht_dawn_profile_tests PRIVATE UHT_DAWN_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_dawn_profile_tests)
add_test(NAME dawn_profile COMMAND uht_dawn_profile_tests)
