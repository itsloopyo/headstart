# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingAsura VERSION 0.1.0 LANGUAGES C CXX)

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

# The Source backend's image reader reads any PE image of the build's own
# architecture.
set(SOURCE_SRC ${CMAKE_CURRENT_SOURCE_DIR}/../source/src)

# Discovery, the frame split, the entry thunk, the breakpoints, profiles and gates read an
# image, a stack, TOML and numbers, so the tests drive them with no game.
add_library(uht_asura_discovery STATIC
    ${SOURCE_SRC}/image.cpp
    src/code.cpp
    src/entry_thunk.cpp
    src/frame_split.cpp
    src/gates.cpp
    src/lens.cpp
    src/profile.cpp
    src/script.cpp
    src/script_state.cpp
    src/view_discovery.cpp
)
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    target_sources(uht_asura_discovery PRIVATE ${SOURCE_SRC}/walk_x64.cpp)
endif()
target_include_directories(uht_asura_discovery PUBLIC src ${SOURCE_SRC} ${CORE_DIR}/../vendor/minhook/include)
target_include_directories(uht_asura_discovery PRIVATE ${CORE_DIR}/../vendor/minhook/src)
target_link_libraries(uht_asura_discovery PUBLIC uht_common minhook cameraunlock cameraunlock_hooks)

add_library(UniversalHeadTracking.Asura SHARED
    src/backend.cpp
    src/frame_hook.cpp
)
uht_backend_entry(UniversalHeadTracking.Asura uht::asura)
target_link_libraries(UniversalHeadTracking.Asura PRIVATE
    uht_asura_discovery
    uht_common
    uht_common_marker
    cameraunlock
    cameraunlock_hooks
    minhook
    ws2_32
)
target_link_options(UniversalHeadTracking.Asura PRIVATE /MAP)
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    set_target_properties(UniversalHeadTracking.Asura PROPERTIES OUTPUT_NAME UniversalHeadTracking.Asura.x86)
endif()
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Asura PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/ from beside itself. The build folder is laid out
# as Headstart installs backend/asura/, manifest included.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Asura POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Asura> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Asura>/manifest.toml)

enable_testing()
add_executable(uht_asura_tests tests/asura_tests.cpp)
target_include_directories(uht_asura_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_asura_tests PRIVATE uht_asura_discovery)
target_compile_definitions(uht_asura_tests PRIVATE UHT_ASURA_PROFILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_asura_tests)
add_test(NAME asura COMMAND uht_asura_tests)
