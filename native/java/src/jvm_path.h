// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

namespace uht::java {

// Headstart loads the backend through a \\?\ path, and the JVM cannot open one:
// AddToBootstrapClassLoaderSearch returns JVMTI_ERROR_ILLEGAL_ARGUMENT (103) for the \\?\
// form of a jar it accepts by its plain path, and java.nio refuses it ("Illegal char <?>").
inline std::wstring ForJvm(const std::wstring& path) {
    if (path.rfind(LR"(\\?\UNC\)", 0) == 0) return L"\\" + path.substr(7);
    if (path.size() >= 6 && path.rfind(LR"(\\?\)", 0) == 0 && path[5] == L':' &&
        ((path[4] >= L'A' && path[4] <= L'Z') || (path[4] >= L'a' && path[4] <= L'z')))
        return path.substr(4);
    return path;
}

}  // namespace uht::java
