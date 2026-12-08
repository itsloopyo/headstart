// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "mem.h"

#include <Windows.h>

#include <cmath>
#include <cstring>

#include <cameraunlock/memory/safe_memory.h>

namespace uht::mtf::mem {

bool ReadU32(std::uintptr_t at, std::uint32_t& out) { return cameraunlock::memory::SafeCopy(&out, at, 4); }

bool ReadPtr(std::uintptr_t at, std::uintptr_t& out) { return cameraunlock::memory::SafeCopy(&out, at, sizeof out); }

bool ReadF(std::uintptr_t at, float& out) { return cameraunlock::memory::SafeCopy(&out, at, 4) && std::isfinite(out); }

bool ReadV3(std::uintptr_t at, V3& out) {
    float f[3];
    if (!cameraunlock::memory::SafeCopy(f, at, sizeof f) || !std::isfinite(f[0]) || !std::isfinite(f[1]) || !std::isfinite(f[2])) return false;
    out = {f[0], f[1], f[2]};
    return true;
}

bool WriteV3(std::uintptr_t at, const V3& v) {
    const float f[3] = {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
    return cameraunlock::memory::SafeWriteBytes(at, f, sizeof f);
}

bool ReadMatrix(std::uintptr_t at, std::array<float, 16>& out) {
    if (!cameraunlock::memory::SafeCopy(out.data(), at, sizeof(float) * 16)) return false;
    for (float f : out)
        if (!std::isfinite(f)) return false;
    return true;
}

bool WriteMatrix(std::uintptr_t at, const std::array<float, 16>& m) { return cameraunlock::memory::SafeWriteBytes(at, m.data(), sizeof(float) * 16); }

double NowMs() {
    LARGE_INTEGER now{}, freq{};
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    return static_cast<double>(now.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
}

}  // namespace uht::mtf::mem
