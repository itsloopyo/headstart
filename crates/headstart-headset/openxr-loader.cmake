# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# The OpenXR loader's own build has its static library use the Visual C++ runtime's DLLs, whatever
# it is told on the command line. headstart.exe would then need msvcp140.dll to start, which a PC
# may lack. This has the library bring that runtime with it, once its own build is done saying so.
# CMake reads this file through .cargo/config.toml, also for the small projects it tries the
# compiler with, which have no loader.
#
# Cargo does not see a change to this file: run `cargo clean -p openxr-sys` after one.
function(headstart_loader_runtime)
    if(TARGET openxr_loader)
        set_property(TARGET openxr_loader PROPERTY MSVC_RUNTIME_LIBRARY MultiThreaded)
    endif()
endfunction()
cmake_language(DEFER CALL headstart_loader_runtime)
