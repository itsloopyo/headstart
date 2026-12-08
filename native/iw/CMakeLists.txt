# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Infinity Ward's IW engine: Call of Duty 4: Modern Warfare's single player
# (build with -A Win32) and Modern Warfare 2's 64-bit single player (-A x64).
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingIW VERSION 0.1.0 LANGUAGES C CXX)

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

# The 32-bit game's code is read with the ObsCure backend's x86 reader (an
# index of its instructions and calls over core's DecodeX86), the 64-bit
# one's with this backend's own x64 index over MinHook's hde64.
set(HDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../cameraunlock-core/vendor/minhook/src/hde)
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    add_library(uht_iw_discovery STATIC src/code64.cpp src/discover64.cpp)
    target_include_directories(uht_iw_discovery PUBLIC src ${HDE_DIR})
else()
    set(OBSCURE_SRC ${CMAKE_CURRENT_SOURCE_DIR}/../obscure/src)
    add_library(uht_iw_discovery STATIC ${OBSCURE_SRC}/code.cpp src/discover.cpp)
    target_include_directories(uht_iw_discovery PUBLIC src ${OBSCURE_SRC})
endif()
target_link_libraries(uht_iw_discovery PUBLIC cameraunlock_hooks minhook)

add_library(UniversalHeadTracking.IW SHARED
    src/backend.cpp
    src/view.cpp
    src/lean.cpp
    src/reticle.cpp
    src/trace.cpp
    src/profile.cpp
)
uht_backend_entry(UniversalHeadTracking.IW uht::iw)
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    set_target_properties(UniversalHeadTracking.IW PROPERTIES OUTPUT_NAME UniversalHeadTracking.IW.x86)
endif()
target_include_directories(UniversalHeadTracking.IW PRIVATE src)
target_link_libraries(UniversalHeadTracking.IW PRIVATE uht_iw_discovery uht_common uht_common_marker cameraunlock cameraunlock_hooks minhook ws2_32)
target_link_options(UniversalHeadTracking.IW PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.IW PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.IW POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.IW> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.IW>/manifest.toml)

enable_testing()
add_executable(uht_iw_tests tests/iw_tests.cpp src/profile.cpp)
target_include_directories(uht_iw_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_iw_tests PRIVATE uht_common)
# The 64-bit discovery runs over a copy of iw4sp.exe mapped as the loader maps it.
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    target_link_libraries(uht_iw_tests PRIVATE uht_iw_discovery)
endif()
target_compile_definitions(uht_iw_tests PRIVATE UHT_IW_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_iw_tests)
add_test(NAME iw COMMAND uht_iw_tests)
