#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# The compiler launcher scripts/native.sh gives CMake on Linux: runs the compile through ccache
# with /WX taken out. The backends are held to MSVC's warnings by the Windows build; clang-cl
# warns about more, and those stay warnings here.
args=()
for a in "$@"; do
    case "$a" in
        /WX|-WX|-Werror) ;;
        # The warning level turns these on, so they go off after it.
        /W[34]|-W[34]) args+=("$a" -Wno-missing-field-initializers -Wno-missing-designated-field-initializers -Wno-unused-parameter -Wno-sign-compare) ;;
        *) args+=("$a") ;;
    esac
done
if command -v ccache >/dev/null 2>&1; then
    # ccache knows a compiler by its file, and clang-cl is a small program that a new clang can
    # leave as it was: the compiler is in LLVM's libraries. The packages' names carry their builds.
    packages=("${CONDA_PREFIX:?}"/conda-meta/*clang*.json "$CONDA_PREFIX"/conda-meta/*llvm*.json)
    export CCACHE_COMPILERCHECK="string:${packages[*]##*/}"
    exec ccache "${args[@]}"
fi
exec "${args[@]}"
