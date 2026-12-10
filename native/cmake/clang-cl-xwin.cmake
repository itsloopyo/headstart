# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Cross-compiles the backends on Linux. They are Windows DLLs either way, since the games run
# through Proton or Wine: clang-cl and lld-link build them against the MSVC CRT and Windows SDK
# that xwin fetches (`xwin --accept-license splat --output $XWIN`), with MSVC's ABI, so a backend
# reads the game's C++ objects as the MSVC build does. scripts/native.sh passes this file and
# UHT_ARCH (x64 or x86).
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_VERSION 10.0)
if(NOT UHT_ARCH)
    set(UHT_ARCH x64)
endif()
if(UHT_ARCH STREQUAL "x86")
    set(CMAKE_SYSTEM_PROCESSOR X86)
    set(triple i686-pc-windows-msvc)
    set(xwin_arch x86)
else()
    set(CMAKE_SYSTEM_PROCESSOR AMD64)
    set(triple x86_64-pc-windows-msvc)
    set(xwin_arch x86_64)
endif()
# The toolchain file is read again for every try_compile, which sees only these variables.
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES UHT_ARCH XWIN)
# xwin fetches the release CRT only, so the compiler checks link against it.
set(CMAKE_TRY_COMPILE_CONFIGURATION Release)

if(NOT XWIN)
    if(DEFINED ENV{XWIN})
        set(XWIN $ENV{XWIN})
    else()
        set(XWIN $ENV{HOME}/.local/share/xwin)
    endif()
endif()
if(NOT EXISTS ${XWIN}/crt/include)
    message(FATAL_ERROR "No MSVC CRT in ${XWIN}. Fetch it with: xwin --accept-license --arch x86_64,x86 splat --output ${XWIN}")
endif()

set(CMAKE_C_COMPILER clang-cl)
set(CMAKE_CXX_COMPILER clang-cl)
set(CMAKE_LINKER lld-link)
set(CMAKE_AR llvm-lib)
set(CMAKE_RC_COMPILER llvm-rc)
set(CMAKE_MT llvm-mt)
set(CMAKE_C_COMPILER_TARGET ${triple})
set(CMAKE_CXX_COMPILER_TARGET ${triple})

set(sys_includes
    ${XWIN}/crt/include ${XWIN}/sdk/include/ucrt ${XWIN}/sdk/include/um ${XWIN}/sdk/include/shared ${XWIN}/sdk/include/winrt)
set(compile_flags "--target=${triple} -fms-compatibility -fms-extensions /EHsc")
# MSVC compiles a 16-byte compare-exchange to cmpxchg16b on x64; clang does so only when told the
# CPU has it, and otherwise calls a libatomic MSVC's CRT does not have.
if(UHT_ARCH STREQUAL "x64")
    string(APPEND compile_flags " -mcx16")
endif()
foreach(dir ${sys_includes})
    string(APPEND compile_flags " /imsvc \"${dir}\"")
endforeach()
# MSVC's warnings are the ones /W4 /WX holds the code to; clang's extra ones stay warnings
# (scripts/clang-cl-launcher.sh drops /WX), and the noisiest of them are off, here and there.
string(APPEND compile_flags " -Wno-unused-command-line-argument -Wno-microsoft-cast -Wno-pragma-pack"
    " -Wno-ignored-pragma-intrinsic -Wno-unknown-pragmas -Wno-c++98-compat -Wno-nonportable-include-path -Wno-microsoft-include")
set(CMAKE_C_FLAGS_INIT "${compile_flags}")
set(CMAKE_CXX_FLAGS_INIT "${compile_flags}")
# The RC compiler takes the SDK's headers too.
set(CMAKE_RC_FLAGS_INIT "")
foreach(dir ${sys_includes})
    string(APPEND CMAKE_RC_FLAGS_INIT " /I \"${dir}\"")
endforeach()

set(link_flags "/libpath:\"${XWIN}/crt/lib/${xwin_arch}\" /libpath:\"${XWIN}/sdk/lib/um/${xwin_arch}\" /libpath:\"${XWIN}/sdk/lib/ucrt/${xwin_arch}\"")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${link_flags}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${link_flags}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${link_flags}")

# ctest runs the test programs under Wine.
set(CMAKE_CROSSCOMPILING_EMULATOR ${CMAKE_CURRENT_LIST_DIR}/../../scripts/wine-run.sh)

set(CMAKE_FIND_ROOT_PATH ${XWIN})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY BOTH)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE BOTH)
