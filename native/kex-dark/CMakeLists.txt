# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# The Dark Engine as Nightdive's KEX hosts it (System Shock 2: 25th
# Anniversary Remaster). Build with -A x64.
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingKexDark VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "The KEX Dark Engine backend is 64-bit only: configure with -A x64")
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

# The game's code is read with the exported backend's x64 decoder over
# cameraunlock-core's module reader (a module's sections and unwind table), so
# kex_dark_scan and the tests read a copy of the exe the way the game's own
# is read.
set(EXPORTED_SRC ${CMAKE_CURRENT_SOURCE_DIR}/../exported/src)
add_library(uht_kexdark_discovery STATIC ${EXPORTED_SRC}/code.cpp src/discover.cpp)
target_include_directories(uht_kexdark_discovery PUBLIC src ${EXPORTED_SRC})
target_include_directories(uht_kexdark_discovery PRIVATE ${CORE_DIR}/../vendor/minhook/src)
target_link_libraries(uht_kexdark_discovery PUBLIC uht_common PRIVATE minhook)

add_library(UniversalHeadTracking.KexDark SHARED
    src/backend.cpp
    src/view.cpp
    src/lean.cpp
    src/profile.cpp
)
uht_backend_entry(UniversalHeadTracking.KexDark uht::kexdark)
target_include_directories(UniversalHeadTracking.KexDark PRIVATE src)
target_link_libraries(UniversalHeadTracking.KexDark PRIVATE uht_kexdark_discovery uht_common cameraunlock cameraunlock_hooks minhook ws2_32)
target_link_options(UniversalHeadTracking.KexDark PRIVATE /MAP)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.KexDark PRIVATE uht_common_dev_input)
endif()
# The backend reads profiles/<exe stem>.toml from beside itself.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.KexDark POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.KexDark> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.KexDark>/manifest.toml)

enable_testing()
# KEX_DARK_GAME_EXES, a ;-separated list of installed SystemShock2Remastered.exe
# files, has the tests run discovery over each and compare it with the values
# recorded for that build (tests/kex_dark_tests.cpp InstalledBuilds).
add_executable(uht_kex_dark_tests tests/kex_dark_tests.cpp)
target_include_directories(uht_kex_dark_tests PRIVATE tools ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_kex_dark_tests PRIVATE uht_kexdark_discovery)
add_test(NAME kex_dark COMMAND uht_kex_dark_tests)
add_executable(uht_kex_dark_profile_tests tests/profile_tests.cpp src/profile.cpp)
target_include_directories(uht_kex_dark_profile_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
target_link_libraries(uht_kex_dark_profile_tests PRIVATE uht_common)
target_compile_definitions(uht_kex_dark_profile_tests PRIVATE UHT_KEX_DARK_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
uht_prerelease_profiles(uht_kex_dark_profile_tests)
add_test(NAME kex_dark_profile COMMAND uht_kex_dark_profile_tests)
# kex_dark_scan <exe> prints what the backend's discovery finds in an exe.
add_executable(kex_dark_scan tools/kex_dark_scan.cpp)
target_include_directories(kex_dark_scan PRIVATE tools)
target_link_libraries(kex_dark_scan PRIVATE uht_kexdark_discovery)
