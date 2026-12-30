# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingUnity VERSION 0.1.0 LANGUAGES C CXX)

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

    # For the aim marker's overlay (uht_common_marker).
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../common ${CMAKE_BINARY_DIR}/common)
endif()

# Loads the managed host (managed/UniversalHeadTracking.Unity) into the game's Mono runtime.
add_library(UniversalHeadTracking.Unity SHARED
    src/dllmain.cpp
    src/host_choice.cpp
    src/marks9.cpp
    src/mono_api.cpp
    src/quit.cpp
    src/vr_calls.cpp
)
target_include_directories(UniversalHeadTracking.Unity PRIVATE src ${CORE_DIR}/include)
target_link_libraries(UniversalHeadTracking.Unity PRIVATE uht_common uht_common_marker uht_common_stereo cameraunlock minhook psapi)
target_link_options(UniversalHeadTracking.Unity PRIVATE /MAP)
# The 32-bit build sits beside the 64-bit one in backend/unity/ and loads the same host.
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    set_target_properties(UniversalHeadTracking.Unity PROPERTIES OUTPUT_NAME UniversalHeadTracking.Unity.x86)
endif()
option(UHT_DEV_INPUT "Load cameraunlock-core's isolated input host when a test asks for it (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_compile_definitions(UniversalHeadTracking.Unity PRIVATE UHT_DEV_INPUT)
    target_sources(UniversalHeadTracking.Unity PRIVATE ../common/src/dev_frame9.cpp)
endif()
# The build folder is laid out as Headstart installs backend/unity/, manifest and profiles included.
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Unity POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Unity> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Unity>/manifest.toml)

# The 32-bit DLL loads the 64-bit build's host, so the host is built once, in the 64-bit tree.
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    # The managed host goes in host\<tfm>\ beside the DLL, where dllmain looks for it. Built to
    # its own bin and copied: dotnet build -o would also put core's Unity stubs there.
    # host\legacy is the same host built against Unity 4 (managed/UniversalHeadTracking.Unity.Legacy).
    set(UNITY_HOST_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../managed/UniversalHeadTracking.Unity)
    set(UNITY_LEGACY_HOST_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../managed/UniversalHeadTracking.Unity.Legacy)
    set(UNITY_HOST_OUT $<TARGET_FILE_DIR:UniversalHeadTracking.Unity>/host)
    add_custom_target(UniversalHeadTracking.Unity.Host ALL
        COMMAND dotnet build ${UNITY_HOST_DIR}/UniversalHeadTracking.Unity.csproj -c Release --nologo -v q -p:UhtDevInput=$<IF:$<BOOL:${UHT_DEV_INPUT}>,true,false>
        COMMAND dotnet build ${UNITY_LEGACY_HOST_DIR}/UniversalHeadTracking.Unity.Legacy.csproj -c Release --nologo -v q -p:UhtDevInput=$<IF:$<BOOL:${UHT_DEV_INPUT}>,true,false>
        COMMAND ${CMAKE_COMMAND} -E rm -rf ${UNITY_HOST_OUT}
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${UNITY_HOST_DIR}/bin/Release/net35 ${UNITY_HOST_OUT}/net35
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${UNITY_HOST_DIR}/bin/Release/net472 ${UNITY_HOST_OUT}/net472
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${UNITY_LEGACY_HOST_DIR}/bin/Release/net35 ${UNITY_HOST_OUT}/legacy
        VERBATIM
    )
    add_dependencies(UniversalHeadTracking.Unity.Host UniversalHeadTracking.Unity)
endif()

enable_testing()
# Which host folder a game gets, from what its runtime and UnityEngine.dll say.
add_executable(uht_unity_tests tests/host_choice_tests.cpp src/host_choice.cpp)
target_include_directories(uht_unity_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests ${CORE_DIR}/include)
add_test(NAME unity COMMAND uht_unity_tests)

add_executable(uht_unity_quit_tests tests/quit_tests.cpp src/quit.cpp)
target_include_directories(uht_unity_quit_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
add_test(NAME unity_quit COMMAND uht_unity_quit_tests)

add_executable(uht_unity_marks9_tests tests/marks9_tests.cpp src/marks9.cpp)
target_include_directories(uht_unity_marks9_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests ${CORE_DIR}/include)
target_link_libraries(uht_unity_marks9_tests PRIVATE cameraunlock cameraunlock_hooks minhook d3d9)
add_test(NAME unity_marks9 COMMAND uht_unity_marks9_tests)

# A game's own Mono runtime stopping its threads with the host's watcher running, as it does on
# close. Runs for the Unity game folders named in UNITY_MONO_GAMES; the host is built in the
# 64-bit tree only.
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    add_executable(uht_unity_mono_exit_tests tests/mono_exit_tests.cpp src/mono_api.cpp)
    target_include_directories(uht_unity_mono_exit_tests PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
    target_compile_definitions(uht_unity_mono_exit_tests PRIVATE "UHT_UNITY_HOST_DIR=LR\"(${UNITY_HOST_OUT})\"")
    target_link_libraries(uht_unity_mono_exit_tests PRIVATE psapi)
    add_dependencies(uht_unity_mono_exit_tests UniversalHeadTracking.Unity.Host)
    add_test(NAME unity_mono_exit COMMAND uht_unity_mono_exit_tests)
endif()
