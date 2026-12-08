// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "idtech_kept_views.h"

#include <cstddef>
#include <cstring>
#include <mutex>

namespace uht::idtech::kept_views {
namespace {

using idt::Mat3;
using idt::Vec3;

constexpr std::size_t kMaxKept = 16;
Kept g_kept[kMaxKept];
std::size_t g_keptNext = 0;
std::mutex g_keptLock;

bool Same(const void* a, const void* b, std::size_t n) { return std::memcmp(a, b, n) == 0; }

}  // namespace

bool KeptClean(std::uintptr_t view, const Vec3& eye, const Mat3& axis, Vec3& cleanEye, Mat3& cleanAxis) {
    std::lock_guard<std::mutex> lock(g_keptLock);
    for (const Kept& k : g_kept) {
        if (k.view != view || !Same(&k.writtenEye, &eye, sizeof eye) || !Same(&k.writtenAxis, &axis, sizeof axis)) continue;
        cleanEye = k.cleanEye;
        cleanAxis = k.cleanAxis;
        return true;
    }
    return false;
}

void Keep(std::uintptr_t view, const Vec3& writtenEye, const Mat3& writtenAxis, const Vec3& cleanEye, const Mat3& cleanAxis,
          float aimDepth) {
    std::lock_guard<std::mutex> lock(g_keptLock);
    for (Kept& k : g_kept) {
        if (k.view != view) continue;
        k = {view, writtenEye, cleanEye, writtenAxis, cleanAxis, aimDepth};
        return;
    }
    g_kept[g_keptNext] = {view, writtenEye, cleanEye, writtenAxis, cleanAxis, aimDepth};
    g_keptNext = (g_keptNext + 1) % kMaxKept;
}

std::optional<Kept> KeptOf(std::uintptr_t view) {
    std::lock_guard<std::mutex> lock(g_keptLock);
    for (const Kept& k : g_kept)
        if (k.view == view) return k;
    return std::nullopt;
}

}  // namespace uht::idtech::kept_views
