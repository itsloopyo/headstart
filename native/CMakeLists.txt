# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Every backend for one architecture in one tree, so cameraunlock-core and native/common
# compile once rather than once per backend. scripts/native.ps1 configures and builds it with
# Ninja and ccache in Visual Studio's developer environment:
#   pixi run native-build        (native/build/x64)
#   pixi run native-x86-build    (native/build/x86)
# A backend's DLL lands in native/build/<arch>/<backend>/Release. Each backend still
# configures on its own, which its -build-dev task does.
cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingNative LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# CMake has clang-cl list the headers a file reads with -clang: options, and ccache caches no
# compile that has one. It takes /showIncludes, which is what CMake uses for MSVC.
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    foreach(lang C CXX)
        set(CMAKE_DEPFILE_FLAGS_${lang} "/showIncludes")
        set(CMAKE_${lang}_DEPFILE_FORMAT msvc)
    endforeach()
    set(CMAKE_CL_SHOWINCLUDES_PREFIX "Note: including file: ")
endif()

enable_testing()
add_subdirectory(shared)

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(UHT_BACKENDS 4a anvil asobo asura bedrock bugbear creation cry ctg dawn decima dunia exported frostbite hpl3 idtech idtech5 iw java kex-dark kunos mtf naughtydog nms pdb prism3d rage re red red3
        respawn saber source stormworks thekla unity unity-il2cpp unreal volition)
else()
    set(UHT_BACKENDS arx asura aurora avalanche1 avalanche2 bondi cathode cdc criterion cry dark dunia evolution exported gamebryo hpl idtech iw lionhead lithtech maxfx mtf obscure odyssey rage red2 renderware source titanium unity unreal unreal2 volition)
endif()

# backend_<name> builds one backend and its tests: pixi run backend saber
foreach(backend ${UHT_BACKENDS})
    add_subdirectory(${backend})
    get_directory_property(targets DIRECTORY ${backend} BUILDSYSTEM_TARGETS)
    add_custom_target(backend_${backend})
    foreach(target ${targets})
        get_target_property(excluded ${target} EXCLUDE_FROM_ALL)
        if(NOT excluded)
            add_dependencies(backend_${backend} ${target})
        endif()
    endforeach()
endforeach()
