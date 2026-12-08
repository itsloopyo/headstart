# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Volition's engine. The backend is 32-bit, for Saints Row: The Third. The
# 64-bit tree builds the discovery and its tests alone, for Saints Row IV,
# whose camera and reticle are found but whose scene setup is not yet.
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingVolition VERSION 0.1.0 LANGUAGES C CXX)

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

# The Source backend's image reader and the Asura backend's instruction reader
# read a PE image of the build's own architecture.
set(SOURCE_SRC ${CMAKE_CURRENT_SOURCE_DIR}/../source/src)
set(ASURA_SRC ${CMAKE_CURRENT_SOURCE_DIR}/../asura/src)

add_library(uht_volition_discovery STATIC
    ${SOURCE_SRC}/image.cpp
    ${ASURA_SRC}/code.cpp
    src/discover.cpp
    src/profile.cpp
)
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    target_sources(uht_volition_discovery PRIVATE ${SOURCE_SRC}/walk_x64.cpp)
endif()
target_include_directories(uht_volition_discovery PUBLIC src ${SOURCE_SRC} ${ASURA_SRC} ${CORE_DIR}/../vendor/minhook/include)
target_include_directories(uht_volition_discovery PRIVATE ${CORE_DIR}/../vendor/minhook/src)
target_link_libraries(uht_volition_discovery PUBLIC uht_common minhook cameraunlock cameraunlock_hooks)

add_library(UniversalHeadTracking.Volition SHARED
    src/backend.cpp
    src/view.cpp
)
uht_backend_entry(UniversalHeadTracking.Volition uht::volition)
target_link_libraries(UniversalHeadTracking.Volition PRIVATE
    uht_volition_discovery
    uht_common
    cameraunlock
    cameraunlock_hooks
    minhook
    ws2_32
)
target_link_options(UniversalHeadTracking.Volition PRIVATE /MAP)
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    set_target_properties(UniversalHeadTracking.Volition PROPERTIES OUTPUT_NAME UniversalHeadTracking.Volition.x86)
endif()
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Volition PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/ from beside itself. The build folder is laid out
# as Headstart installs backend/volition/, manifest included.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Volition POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Volition> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Volition>/manifest.toml)

enable_testing()
# VOLITION_GAME_EXES, a ;-separated list of installed Saints Row executables of
# this build's architecture, has the tests run discovery over each.
add_executable(uht_volition_tests tests/volition_tests.cpp)
target_include_directories(uht_volition_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_volition_tests PRIVATE uht_volition_discovery)
target_compile_definitions(uht_volition_tests PRIVATE UHT_VOLITION_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_volition_tests)
add_test(NAME volition COMMAND uht_volition_tests)
# volition_scan <exe> prints what the backend's discovery finds in an exe.
add_executable(volition_scan tools/volition_scan.cpp)
target_link_libraries(volition_scan PRIVATE uht_volition_discovery)
