# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingDunia VERSION 0.1.0 LANGUAGES C CXX)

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
    add_subdirectory(${CORE_DIR} ${CMAKE_BINARY_DIR}/cameraunlock-core)
    foreach(target cameraunlock cameraunlock_hooks minhook)
        if(TARGET ${target})
            target_compile_options(${target} PRIVATE /W3 /WX-)
        endif()
    endforeach()

    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../common ${CMAKE_BINARY_DIR}/common)
endif()

# Discovery reads the module through Memory and CodeMap only, so the tests
# drive it against a synthetic image and dunia_scan against a DLL on disk.
# The 32-bit builds' builder (Far Cry 2, Far Cry 3 Blood Dragon) is decoded
# with hde32, which MinHook compiles only into a 32-bit build; hde_host.c
# compiles it into a 64-bit one for the tests and dunia_scan, and hde64 into
# the 32-bit backend.
add_library(uht_dunia_discovery STATIC
    src/dunia_discovery.cpp
    src/dunia_discovery_x86.cpp
    src/dunia_light_discovery.cpp
    src/dunia_profile.cpp
    src/dunia_ray_discovery.cpp
    src/dunia_sights_discovery.cpp
    src/dunia_state_discovery.cpp
    src/dunia_type_discovery.cpp
    src/dunia_vehicle_camera_discovery.cpp
    src/dunia_reticle_discovery.cpp
    src/dunia_reticle_discovery_x86.cpp
    src/dunia_pawn_camera_discovery_x86.cpp
    src/dunia_magma_discovery_x86.cpp
    src/dunia_code_x86.cpp
)
# The decoders are MinHook's vendored C, built at MinHook's warning level.
add_library(uht_dunia_hde OBJECT src/hde_host.c)
set_target_properties(uht_dunia_hde PROPERTIES COMPILE_OPTIONS "/W3")
target_include_directories(uht_dunia_hde PRIVATE ${CORE_DIR}/../vendor/minhook/src)
target_sources(uht_dunia_discovery PRIVATE $<TARGET_OBJECTS:uht_dunia_hde>)
target_include_directories(uht_dunia_discovery PUBLIC src)
target_include_directories(uht_dunia_discovery PRIVATE ${CORE_DIR}/../vendor/minhook/src)
target_link_libraries(uht_dunia_discovery PUBLIC uht_common PRIVATE minhook)

add_library(UniversalHeadTracking.Dunia SHARED
    src/backend.cpp
    src/dunia_update.cpp
    src/dunia_light_hook.cpp
    src/dunia_refusal.cpp
    src/dunia_reticle.cpp
    src/dunia_reticle_event.cpp
    src/dunia_reticle_x86.cpp
    src/dunia_reticle_magma_x86.cpp
    src/dunia_pawn_camera.cpp
    src/dunia_sights.cpp
    src/dunia_view_hook.cpp
)
uht_backend_entry(UniversalHeadTracking.Dunia uht)
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    set_target_properties(UniversalHeadTracking.Dunia PROPERTIES OUTPUT_NAME UniversalHeadTracking.Dunia.x86)
endif()
target_include_directories(UniversalHeadTracking.Dunia PRIVATE ${CORE_DIR}/include)
target_link_libraries(UniversalHeadTracking.Dunia PRIVATE uht_dunia_discovery uht_common cameraunlock cameraunlock_hooks minhook ws2_32 psapi)
target_link_options(UniversalHeadTracking.Dunia PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Dunia PRIVATE uht_common_dev_input)
    if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
        target_sources(UniversalHeadTracking.Dunia PRIVATE src/dunia_dev_probe.cpp)
    endif()
endif()
# The backend reads profiles/<exe stem>.toml from beside itself. The build folder is
# laid out as Headstart installs backend/dunia/, manifest included.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Dunia POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Dunia> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Dunia>/manifest.toml)

# The tests and dunia_scan run as 64-bit programs; they read the 32-bit
# builds' code as data, so a 32-bit build has no tests of its own.
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
add_executable(uht_dunia_tests tests/dunia_tests.cpp src/dunia_update.cpp)
target_include_directories(uht_dunia_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_dunia_tests PRIVATE uht_dunia_discovery cameraunlock_hooks minhook)
target_compile_definitions(uht_dunia_tests PRIVATE UHT_PROFILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_dunia_tests)
add_test(NAME dunia COMMAND uht_dunia_tests)

# Offline: discovery against a game DLL on disk (see tools/dunia_scan.cpp).
add_executable(dunia_scan tools/dunia_scan.cpp)
target_link_libraries(dunia_scan PRIVATE uht_dunia_discovery)
endif()
