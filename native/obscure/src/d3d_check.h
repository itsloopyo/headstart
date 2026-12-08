// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <stdexcept>
#include <string>

namespace uht::obscure {

// A failed Direct3D call throws, naming the call and its HRESULT.
inline void Check(HRESULT hr, const char* what) {
    if (FAILED(hr)) throw std::runtime_error(std::string(what) + " failed: " + std::to_string(hr));
}

}  // namespace uht::obscure
