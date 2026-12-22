# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# The plugins for games' own Linux versions. Every other backend is a Windows DLL, whose games run
# through Proton (native/CMakeLists.txt). scripts/native-linux.sh configures and builds this with
# pixi's clang: its sysroot is glibc 2.28, and libc++ is linked in, so a plugin loads on any system
# or Steam runtime with that glibc or later, whatever C++ library the game brings.
cmake_minimum_required(VERSION 3.20)
# Before project(), which tries the compiler: pixi has no other C++ library.
set(CMAKE_CXX_FLAGS_INIT "-stdlib=libc++")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-L$ENV{CONDA_PREFIX}/lib")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-L$ENV{CONDA_PREFIX}/lib")
project(UniversalHeadTrackingLinux LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
# A plugin shares its process with the game's own libraries: it shows the loader its SDK entry
# points alone, and takes none of its own functions from anyone else.
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)

add_compile_options(-Wall -Wextra)
add_link_options(-fuse-ld=lld -nostdlib++ -Wl,-z,defs -Wl,--as-needed)
link_libraries(-Wl,-Bstatic -lc++ -lc++abi -Wl,-Bdynamic -lm)

enable_testing()
find_package(Threads REQUIRED)
set(NATIVE ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(CAMERAUNLOCK_BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory(${NATIVE}/../cameraunlock-core/cpp cameraunlock-core)
# Vendored code and deprecated members warn here, and are core's own to keep.
target_compile_options(cameraunlock PRIVATE -w)

# What native/common has that calls nothing of Windows.
add_library(uht_common_linux STATIC
    ${NATIVE}/common/src/pose.cpp
    ${NATIVE}/common/src/pose_applier.cpp
    ${NATIVE}/common/src/game_fov.cpp
    ${NATIVE}/common/src/trackers.cpp
    ${NATIVE}/common/src/hotkeys.cpp
    ${NATIVE}/common/src/config.cpp
    ${NATIVE}/common/src/paths.cpp)
target_include_directories(uht_common_linux PUBLIC ${NATIVE}/common/src)
target_compile_options(uht_common_linux PUBLIC -Wno-deprecated-declarations)
target_link_libraries(uht_common_linux PUBLIC cameraunlock)

add_library(prism3d SHARED ${NATIVE}/prism3d/src/plugin.cpp)
set_target_properties(prism3d PROPERTIES
    PREFIX ""
    OUTPUT_NAME UniversalHeadTracking.Prism3D
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/prism3d)
target_include_directories(prism3d SYSTEM PRIVATE ${NATIVE}/prism3d/scs-sdk/include)
target_link_libraries(prism3d PRIVATE uht_common_linux)
target_link_options(prism3d PRIVATE -Wl,--version-script=${NATIVE}/prism3d/src/plugin.map)
set_property(TARGET prism3d APPEND PROPERTY LINK_DEPENDS
    ${NATIVE}/prism3d/src/plugin.map $ENV{CONDA_PREFIX}/lib/libc++.a $ENV{CONDA_PREFIX}/lib/libc++abi.a)

add_executable(uht_prism3d_linux_tests ${NATIVE}/prism3d/tests/prism3d_linux_tests.cpp)
target_include_directories(uht_prism3d_linux_tests PRIVATE ${NATIVE}/prism3d/src ${NATIVE}/common/src ${NATIVE}/../cameraunlock-core/cpp/include)
target_include_directories(uht_prism3d_linux_tests SYSTEM PRIVATE ${NATIVE}/prism3d/scs-sdk/include)
target_link_libraries(uht_prism3d_linux_tests PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
add_dependencies(uht_prism3d_linux_tests prism3d)
target_compile_definitions(uht_prism3d_linux_tests PRIVATE UHT_PRISM3D_PLUGIN="$<TARGET_FILE:prism3d>")
add_test(NAME prism3d_linux COMMAND uht_prism3d_linux_tests)
