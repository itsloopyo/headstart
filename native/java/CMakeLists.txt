# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

cmake_minimum_required(VERSION 3.20)
project(UniversalHeadTrackingJava VERSION 0.1.0 LANGUAGES C CXX)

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

# jni.h and jvmti.h, and javac and jar for the host, come from the pixi
# environment's JDK (pixi.toml openjdk). The DLL links no JVM library: it finds
# the running VM through the jvm.dll already in the game.
if(NOT DEFINED ENV{JAVA_HOME})
    message(FATAL_ERROR "JAVA_HOME is not set; build through pixi (pixi run native-build)")
endif()
file(TO_CMAKE_PATH "$ENV{JAVA_HOME}" JDK)
find_path(JNI_INCLUDE jni.h PATHS ${JDK}/include NO_DEFAULT_PATH REQUIRED)
find_program(JAVAC javac PATHS ${JDK}/bin NO_DEFAULT_PATH REQUIRED)
find_program(JAVA java PATHS ${JDK}/bin NO_DEFAULT_PATH REQUIRED)
find_program(JAR jar PATHS ${JDK}/bin NO_DEFAULT_PATH REQUIRED)
# A JDK for Linux, cross-compiling on Linux (native/cmake/clang-cl-xwin.cmake), has no
# win32/jni_md.h: this is the Windows JDK's, which only names the Windows types and exports.
set(JNI_MD_INCLUDE ${JNI_INCLUDE}/win32)
if(NOT EXISTS ${JNI_MD_INCLUDE}/jni_md.h)
    set(JNI_MD_INCLUDE ${CMAKE_CURRENT_BINARY_DIR}/jni_win32)
    file(WRITE ${JNI_MD_INCLUDE}/jni_md.h [=[
#ifndef _JAVASOFT_JNI_MD_H_
#define _JAVASOFT_JNI_MD_H_
#ifndef JNIEXPORT
#define JNIEXPORT __declspec(dllexport)
#endif
#define JNIIMPORT __declspec(dllimport)
#define JNICALL __stdcall
typedef int jint;
typedef long long jlong;
typedef signed char jbyte;
#endif
]=])
endif()

# What builds and tests without a JVM: the profile, Headstart's order, the module's keys, the agent's jar path.
add_library(uht_java_core STATIC src/profile.cpp src/order.cpp src/host_keys.cpp)
target_include_directories(uht_java_core PUBLIC src)
target_link_libraries(uht_java_core PUBLIC uht_common)

# VR for the mod of a game HeadStart loads as a package: include/headstart_vr.h.
add_library(uht_java_vr STATIC src/vr_link.cpp src/display.cpp)
target_include_directories(uht_java_vr PUBLIC src include)
target_link_libraries(uht_java_vr PUBLIC uht_common_stereo uht_common_marker opengl32)

add_library(UniversalHeadTracking.Java SHARED
    src/vr_exports.cpp
    src/dllmain.cpp
    src/backend.cpp
    src/agent.cpp
    src/host.cpp
    src/eyes.cpp
    src/class_patch.cpp
    src/jni_support.cpp
)
target_include_directories(UniversalHeadTracking.Java PRIVATE src ${CORE_DIR}/include)
target_include_directories(UniversalHeadTracking.Java SYSTEM PRIVATE ${JNI_INCLUDE} ${JNI_MD_INCLUDE})
target_link_libraries(UniversalHeadTracking.Java PRIVATE uht_java_vr uht_java_core uht_common cameraunlock ws2_32)
option(UHT_DEV_INPUT "Compile cameraunlock-core's isolated input into the backend (never for release)" OFF)
if(UHT_DEV_INPUT)
    target_link_libraries(UniversalHeadTracking.Java PRIVATE uht_common_dev_input)
endif()

# The host: the bridge jar goes on the game's boot class path, since the
# patched game classes call it through their own loader; the host jar loads
# beside the game's classes. Built with javac --release 25: the host patches
# with java.lang.classfile (final in 24), and Minecraft 26.x runs on 25.
file(GLOB_RECURSE BRIDGE_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/host/bridge/*.java)
file(GLOB_RECURSE HOST_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/host/src/*.java)
# Core's bytecode patcher goes into the host jar; the rest of core's Java needs its WASM build.
list(APPEND HOST_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/../../cameraunlock-core/java/src/com/cameraunlock/core/bytecode/Patch.java)
file(GLOB_RECURSE AGENT_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/host/agent/*.java)
set(AGENT_MANIFEST ${CMAKE_CURRENT_SOURCE_DIR}/host/agent/manifest.txt)
file(GLOB_RECURSE HOST_TEST_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/host/test/*.java)
set(JAVA_OUT ${CMAKE_CURRENT_BINARY_DIR}/java)
# The jars are this command's work, not a POST_BUILD step of the DLL: Ninja runs POST_BUILD only
# when the DLL relinks, so a change to the Java alone would leave the old jars in place.
# HOST_DIR is the DLL's folder ($<TARGET_FILE_DIR> is not allowed in an OUTPUT).
set(HOST_DIR ${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/host)
add_custom_command(
    OUTPUT ${JAVA_OUT}/$<CONFIG>/host.stamp
    COMMAND ${CMAKE_COMMAND} -E rm -rf ${JAVA_OUT}/bridge ${JAVA_OUT}/host ${JAVA_OUT}/agent ${JAVA_OUT}/test
    COMMAND ${JAVAC} --release 25 -Xlint:all -Werror -d ${JAVA_OUT}/bridge ${BRIDGE_SOURCES}
    COMMAND ${JAVAC} --release 25 -Xlint:all -Werror -cp ${JAVA_OUT}/bridge -d ${JAVA_OUT}/host ${HOST_SOURCES}
    COMMAND ${JAVAC} --release 25 -Xlint:all -Werror -d ${JAVA_OUT}/test ${BRIDGE_SOURCES} ${HOST_SOURCES} ${HOST_TEST_SOURCES}
    # For Linux Java games, whose Java may be older.
    COMMAND ${JAVAC} --release 11 -Xlint:all -Werror -d ${JAVA_OUT}/agent ${AGENT_SOURCES}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${HOST_DIR} ${JAVA_OUT}/$<CONFIG>
    COMMAND ${JAR} --create --file ${HOST_DIR}/UniversalHeadTracking.Java.Bridge.jar -C ${JAVA_OUT}/bridge .
    COMMAND ${JAR} --create --file ${HOST_DIR}/UniversalHeadTracking.Java.jar -C ${JAVA_OUT}/host .
    COMMAND ${JAR} --create --file ${HOST_DIR}/UniversalHeadTracking.Java.Agent.jar --manifest ${AGENT_MANIFEST} -C ${JAVA_OUT}/agent .
    COMMAND ${CMAKE_COMMAND} -E touch ${JAVA_OUT}/$<CONFIG>/host.stamp
    DEPENDS ${BRIDGE_SOURCES} ${HOST_SOURCES} ${AGENT_SOURCES} ${AGENT_MANIFEST} ${HOST_TEST_SOURCES}
    COMMENT "javac and jar: the Java backend's host and bridge")
add_custom_target(uht_java_host ALL DEPENDS ${JAVA_OUT}/$<CONFIG>/host.stamp)
add_dependencies(UniversalHeadTracking.Java uht_java_host)
include(${CMAKE_CURRENT_SOURCE_DIR}/../common/prerelease.cmake)
add_custom_command(TARGET UniversalHeadTracking.Java POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR} "-DPRIVATE=${UHT_PRERELEASE_NATIVE}" -DTO=$<TARGET_FILE_DIR:UniversalHeadTracking.Java> -P ${UHT_COPY_PROFILES}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/manifest.toml $<TARGET_FILE_DIR:UniversalHeadTracking.Java>/manifest.toml)

enable_testing()
add_executable(uht_java_tests tests/java_tests.cpp)
target_include_directories(uht_java_tests PRIVATE tests)
target_link_libraries(uht_java_tests PRIVATE uht_java_core)
target_compile_definitions(uht_java_tests PRIVATE UHT_JAVA_PROFILES="${CMAKE_CURRENT_SOURCE_DIR}/profiles"
    UHT_ORDER_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../../crates/headstart-core/tests/fixtures/order/order.toml")
uht_prerelease_profiles(uht_java_tests)
add_test(NAME java_native COMMAND uht_java_tests)
add_executable(uht_java_class_patch_tests tests/class_patch_tests.cpp src/class_patch.cpp src/jni_support.cpp)
target_include_directories(uht_java_class_patch_tests SYSTEM PRIVATE ${JNI_INCLUDE} ${JNI_MD_INCLUDE})
target_link_libraries(uht_java_class_patch_tests PRIVATE uht_java_core)
add_test(NAME java_class_patch COMMAND uht_java_class_patch_tests)
add_test(NAME java_host COMMAND ${JAVA} -cp ${JAVA_OUT}/test uht.java.HostTests)
if(NOT CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    foreach(program vr_link_tests vr_scene)
        add_executable(uht_java_${program} tests/${program}.cpp)
        target_include_directories(uht_java_${program} PRIVATE tests include ${CMAKE_CURRENT_SOURCE_DIR}/../common/tests)
        target_link_libraries(uht_java_${program} PRIVATE uht_common d3d11 opengl32 gdi32 user32)
        add_dependencies(uht_java_${program} UniversalHeadTracking.Java)
    endforeach()
    add_test(NAME java_vr COMMAND uht_java_vr_link_tests $<TARGET_FILE:UniversalHeadTracking.Java> ${CMAKE_CURRENT_BINARY_DIR}/vr-link-tests)
    set_tests_properties(java_vr PROPERTIES SKIP_RETURN_CODE 77)
endif()
