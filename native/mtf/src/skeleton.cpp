// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "skeleton.h"

#include <algorithm>

#include <array>
#include <cmath>
#include <cstring>

#include "mem.h"

namespace uht::mtf::skeleton {
namespace {

using mem::kPtr;
using mem::ReadF;
using mem::ReadPtr;
using mem::ReadU32;

// A world matrix at `m`: three rows of about unit length with 0 last, then a
// finite translation with 1 last.
bool LooksLikeMatrix(std::uintptr_t m) {
    for (int row = 0; row < 3; ++row) {
        float x, y, z, w;
        if (!ReadF(m + row * 16, x) || !ReadF(m + row * 16 + 4, y) || !ReadF(m + row * 16 + 8, z) || !ReadF(m + row * 16 + 12, w)) return false;
        const double len = std::sqrt(double(x) * x + double(y) * y + double(z) * z);
        if (w != 0.0f || len < 0.5 || len > 2.0) return false;
    }
    float x, y, z, w;
    const std::uintptr_t t = m + kTranslationAt;
    return ReadF(t, x) && ReadF(t + 4, y) && ReadF(t + 8, z) && ReadF(t + 12, w) && w == 1.0f;
}

// The 256-byte table at `t`: each joint's index exactly once, 0xFF elsewhere.
bool IsNumberTable(std::uintptr_t t, std::uint32_t count) {
    std::uint8_t b[256];
    for (std::uint32_t i = 0; i < 256; i += 4) {
        std::uint32_t v = 0;
        if (!ReadU32(t + i, v)) return false;
        std::memcpy(b + i, &v, 4);
    }
    bool seen[256] = {};
    std::uint32_t n = 0;
    for (std::uint8_t v : b) {
        if (v == 0xFF) continue;
        if (v >= count || seen[v]) return false;
        seen[v] = true;
        ++n;
    }
    return n == count;
}

}  // namespace

std::optional<Skeleton> Find(std::uintptr_t model, const std::set<std::uintptr_t>& jointVtables) {
    const auto isJoint = [&](std::uintptr_t p) {
        std::uintptr_t vt = 0;
        return p && ReadPtr(p, vt) && jointVtables.count(vt);
    };
    for (std::uint32_t at = kPtr; at < kModelSpan; at += kPtr) {
        std::uintptr_t joints = 0;
        if (!ReadPtr(model + at, joints) || !isJoint(joints)) continue;
        Skeleton s;
        s.model = model;
        s.joints = joints;
        for (std::uint32_t k = 0x10; k <= kMostStride; k += 4)
            if (isJoint(joints + k)) {
                s.stride = k;
                break;
            }
        if (!s.stride) continue;
        while (s.count < kMostJoints && isJoint(Joint(s, s.count))) ++s.count;
        // The matrix is where both the first joint and the last have one.
        for (std::uint32_t k = 4; k + 64 <= s.stride; k += 4)
            if (LooksLikeMatrix(joints + k) && LooksLikeMatrix(Joint(s, s.count - 1) + k)) {
                s.matrixAt = k;
                break;
            }
        if (!s.matrixAt) continue;
        for (std::uint32_t t = kPtr; t < kModelSpan; t += kPtr) {
            std::uintptr_t table = 0;
            if (t == at || !ReadPtr(model + t, table) || !table || !IsNumberTable(table, s.count)) continue;
            s.numbers = table;
            return s;
        }
    }
    return std::nullopt;
}

std::optional<std::uint32_t> IndexOf(const Skeleton& s, int number) {
    if (number < 0 || number > 255) return std::nullopt;
    std::uint32_t v = 0;
    if (!ReadU32(s.numbers + (static_cast<std::uint32_t>(number) & ~3u), v)) return std::nullopt;
    const std::uint32_t index = (v >> (8 * (number & 3))) & 0xFF;
    if (index == 0xFF || index >= s.count) return std::nullopt;
    return index;
}

namespace {

// The one byte from `from` to `to` in each joint that reads as the joints'
// parents; `ambiguous` when more than one does.
struct ParentByte {
    std::optional<std::vector<int>> parents;
    bool ambiguous = false;
    bool unreadable = false;
};

// `trailing`: the roots at the end of the array are not counted (kMostTrailingRoots).
ParentByte FindParentByte(const Skeleton& s, const std::vector<std::array<double, 3>>& at, std::uint32_t from, std::uint32_t to,
                          bool trailing) {
    ParentByte out;
    for (std::uint32_t k = from; k < to; ++k) {
        std::vector<int> parent(s.count);
        bool fits = true;
        for (std::uint32_t i = 0; i < s.count && fits; ++i) {
            std::uint32_t v = 0;
            if (!ReadU32(Joint(s, i) + (k & ~3u), v)) return {std::nullopt, false, true};
            const std::uint32_t b = (v >> (8 * (k & 3))) & 0xFF;
            if (b == 0xFF) {
                parent[i] = -1;
            } else if (i == 0 || b >= i) {
                fits = false;
            } else {
                parent[i] = static_cast<int>(b);
                const double dx = at[i][0] - at[b][0], dy = at[i][1] - at[b][1], dz = at[i][2] - at[b][2];
                fits = std::sqrt(dx * dx + dy * dy + dz * dz) <= kParentReachCm;
            }
        }
        if (!fits || parent[0] != -1) continue;
        const auto allRoots = static_cast<std::uint32_t>(std::count(parent.begin(), parent.end(), -1));
        std::uint32_t tree = s.count;
        while (tree > 0 && parent[tree - 1] == -1) --tree;
        const auto treeRoots = static_cast<std::uint32_t>(std::count(parent.begin(), parent.begin() + tree, -1));
        const bool fitsRule = trailing ? allRoots > kMostRoots && tree >= 2 && treeRoots <= kMostRoots && s.count - tree <= kMostTrailingRoots &&
                                             s.count - tree < tree
                                       : allRoots <= kMostRoots;
        if (!fitsRule) continue;
        if (out.parents) return {std::nullopt, true, false};
        out.parents = std::move(parent);
    }
    return out;
}

}  // namespace

std::optional<std::vector<int>> Parents(const Skeleton& s) {
    if (s.count < 2) return std::nullopt;
    std::vector<std::array<double, 3>> at(s.count);
    for (std::uint32_t i = 0; i < s.count; ++i)
        if (!WorldPosition(s, i, at[i].data())) return std::nullopt;
    // Every byte of the joint by the strict rule before any by the trailing one.
    for (const bool trailing : {false, true}) {
        const ParentByte head = FindParentByte(s, at, static_cast<std::uint32_t>(kPtr), kParentHead, trailing);
        if (head.parents || head.ambiguous || head.unreadable) return head.parents;
        const ParentByte rest = FindParentByte(s, at, kParentHead, s.stride, trailing);
        if (rest.parents || rest.ambiguous || rest.unreadable) return rest.parents;
    }
    return std::nullopt;
}

bool WorldPosition(const Skeleton& s, std::uint32_t index, double out[3]) {
    if (index >= s.count) return false;
    const std::uintptr_t t = Joint(s, index) + s.matrixAt + kTranslationAt;
    float v[3];
    for (int i = 0; i < 3; ++i)
        if (!ReadF(t + 4 * i, v[i])) return false;
    for (int i = 0; i < 3; ++i) out[i] = v[i];
    return true;
}

}  // namespace uht::mtf::skeleton
