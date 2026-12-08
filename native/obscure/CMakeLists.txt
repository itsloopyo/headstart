# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# ObsCure (2004, Hydravision's Zoe engine). Build with -A Win32.
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingObscure VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "The ObsCure backend is 32-bit only: configure with -A Win32")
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

# The game's code read for everything the backend uses (discover.h).
set(OBSCURE_DISCOVERY
    src/code.cpp
    src/discover.cpp
    src/discover_core.cpp
    src/discover_body.cpp
    src/discover_world.cpp
    src/discover_display.cpp
)

add_library(UniversalHeadTracking.Obscure SHARED
    src/backend.cpp
    ${OBSCURE_DISCOVERY}
    src/view.cpp
    src/camera.cpp
    src/skinning.cpp
    src/character.cpp
    src/input.cpp
    src/aim.cpp
    src/lean.cpp
    src/profile.cpp
    src/torch.cpp
    src/hud.cpp
    src/torch_math.cpp
    src/bones.cpp
    src/remaster.cpp
    src/remaster_profile.cpp
    src/remaster_files.cpp
    src/remaster_post.cpp
    src/borderless.cpp
)
uht_backend_entry(UniversalHeadTracking.Obscure uht::obscure)
set_target_properties(UniversalHeadTracking.Obscure PROPERTIES OUTPUT_NAME UniversalHeadTracking.Obscure.x86)
target_include_directories(UniversalHeadTracking.Obscure PRIVATE src)
target_link_libraries(UniversalHeadTracking.Obscure PRIVATE uht_common uht_common_marker cameraunlock cameraunlock_hooks minhook ws2_32 d3dcompiler delayimp)
# The haze compiles its shader on the first frame, so a system with no
# d3dcompiler_47.dll can still run the backend with [remaster] atmosphere = false.
target_link_options(UniversalHeadTracking.Obscure PRIVATE /MAP /DELAYLOAD:d3dcompiler_47.dll)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Obscure PRIVATE uht_common_dev_input d3d9)
    target_sources(UniversalHeadTracking.Obscure PRIVATE src/dev.cpp)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Obscure POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Obscure> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Obscure>/manifest.toml)

enable_testing()
add_executable(uht_obscure_tests tests/obscure_tests.cpp src/character.cpp src/torch_math.cpp src/bones.cpp src/remaster_profile.cpp
    ${OBSCURE_DISCOVERY})
target_include_directories(uht_obscure_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_obscure_tests PRIVATE uht_common cameraunlock_hooks minhook)
add_test(NAME obscure COMMAND uht_obscure_tests)
add_executable(uht_obscure_code_tests tests/code_tests.cpp ${OBSCURE_DISCOVERY})
target_include_directories(uht_obscure_code_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_obscure_code_tests PRIVATE cameraunlock_hooks minhook)
add_test(NAME obscure_code COMMAND uht_obscure_code_tests)
# obscure_scan <Obscure.exe> prints what the backend's discovery finds in an exe.
add_executable(obscure_scan tools/obscure_scan.cpp ${OBSCURE_DISCOVERY})
target_include_directories(obscure_scan PRIVATE src)
target_link_libraries(obscure_scan PRIVATE cameraunlock_hooks minhook)
add_executable(uht_obscure_profile_tests tests/profile_tests.cpp src/profile.cpp src/remaster_profile.cpp)
target_include_directories(uht_obscure_profile_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_obscure_profile_tests PRIVATE uht_common)
target_compile_definitions(uht_obscure_profile_tests PRIVATE UHT_OBSCURE_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_obscure_profile_tests)
add_test(NAME obscure_profile COMMAND uht_obscure_profile_tests)
