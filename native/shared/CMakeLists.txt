# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# cameraunlock-core and native/common for every backend in the tree (native/CMakeLists.txt),
# with the definitions and warnings most backends gave them when each built its own. They
# are set in this folder so they reach no backend's targets.
add_definitions(-DWIN32_LEAN_AND_MEAN -DNOMINMAX -D_CRT_SECURE_NO_WARNINGS -DUNICODE -D_UNICODE)
add_compile_options(/permissive- /Zc:__cplusplus /MP)

set(CORE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../cameraunlock-core/cpp)
set(CAMERAUNLOCK_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(CAMERAUNLOCK_BUILD_HOOKS ON CACHE BOOL "" FORCE)
set(CAMERAUNLOCK_BUILD_UNREAL ON CACHE BOOL "" FORCE)
# Core's /GL and /LTCG make every link that takes core in generate its code again, which ccache
# cannot keep: with every compile cached, the two trees rebuild in 174 s on four jobs with them
# and in 33 s without. scripts/native-link-check.mjs fails if they return. A backend configured
# by itself (the -build-dev trees) adds core in its own CMakeLists.txt and keeps them.
set(CAMERAUNLOCK_LTCG OFF CACHE BOOL "" FORCE)
set(core_targets cameraunlock cameraunlock_hooks cameraunlock_unreal minhook)
# RE Engine games are 64-bit only.
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(CAMERAUNLOCK_BUILD_RE_ENGINE ON CACHE BOOL "" FORCE)
    list(APPEND core_targets cameraunlock_re_engine cameraunlock_re_engine_game)
endif()
add_subdirectory(${CORE_DIR} ${CMAKE_CURRENT_BINARY_DIR}/cameraunlock-core)
foreach(target ${core_targets})
    target_compile_options(${target} PRIVATE /W3)
endforeach()

add_compile_options(/W4 /WX)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../common ${CMAKE_CURRENT_BINARY_DIR}/common)
