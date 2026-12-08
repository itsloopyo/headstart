// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "idtech_canvas.h"

#include <algorithm>
#include <cmath>

namespace uht::idtech::canvas {

std::optional<std::size_t> Stride(const cameraunlock::memory::Memory& mem, std::uintptr_t object, std::uintptr_t vtable, std::size_t most) {
    for (std::size_t d = sizeof(std::uintptr_t); d <= most; d += sizeof(std::uintptr_t)) {
        std::uintptr_t v = 0;
        if ((mem.Get(object + d, v) && v == vtable) || (d <= object && mem.Get(object - d, v) && v == vtable)) return d;
    }
    return std::nullopt;
}

std::vector<Column> ColumnsOf(const cameraunlock::memory::Memory& mem, std::uintptr_t pool, std::int32_t from, std::int32_t to) {
    std::vector<Column> out;
    for (std::int32_t at = from; at + 8 <= to; at += 8) {
        const std::uintptr_t data = mem.Ptr(pool + static_cast<std::uintptr_t>(at));
        if (!data || (data >= pool && data < pool + static_cast<std::uintptr_t>(to))) continue;
        std::uint8_t probe = 0;
        if (!mem.Get(data, probe)) continue;
        out.push_back({at, data});
    }
    return out;
}

std::size_t Capacity(const std::vector<Column>& columns, const Column& c, std::size_t size) {
    std::uintptr_t next = 0;
    for (const Column& o : columns)
        if (o.data > c.data && (!next || o.data < next)) next = o.data;
    const std::size_t fit = next ? (next - c.data) / size : 0;
    return fit <= kMostSlots ? fit : 0;
}

std::optional<Column> ParentColumn(const cameraunlock::memory::Memory& mem, const std::vector<Column>& columns, std::uint64_t parent,
                                   const std::vector<std::uint32_t>& children) {
    if (children.size() < 2) return std::nullopt;
    std::optional<Column> found;
    for (const Column& c : columns) {
        const bool all = std::all_of(children.begin(), children.end(), [&](std::uint32_t child) {
            std::uint64_t v = 0;
            return mem.Get(c.data + static_cast<std::uintptr_t>(child) * 8, v) && v == parent;
        });
        if (!all) continue;
        // Two columns holding the parent for every child cannot be told apart.
        if (found) return std::nullopt;
        found = c;
    }
    return found;
}

std::optional<Placement> PlacementAt(const cameraunlock::memory::Memory& mem, std::uintptr_t at) {
    float m[16];
    if (!mem.Read(at, m, sizeof m)) return std::nullopt;
    for (float v : m)
        if (!std::isfinite(v)) return std::nullopt;
    if (m[12] != 0 || m[13] != 0 || m[14] != 0 || m[15] != 1) return std::nullopt;
    if (m[1] != 0 || m[4] != 0 || !(m[0] > 0) || !(m[5] > 0)) return std::nullopt;
    return Placement{m[0], m[5], m[3], m[7]};
}

std::optional<Size> RootSize(const Placement& root) {
    if (!(root.tx < 0) || !(root.ty > 0)) return std::nullopt;
    return Size{-2 * root.tx / root.sx, 2 * root.ty / root.sy};
}

std::optional<Column> MatrixColumn(const cameraunlock::memory::Memory& mem, const std::vector<Column>& columns, std::uint32_t root, std::uint32_t screen) {
    std::optional<Column> found;
    for (const Column& c : columns) {
        const std::optional<Placement> r = PlacementAt(mem, c.data + static_cast<std::uintptr_t>(root) * kMatrixSize);
        if (!r || !RootSize(*r) || !PlacementAt(mem, c.data + static_cast<std::uintptr_t>(screen) * kMatrixSize)) continue;
        if (found) return std::nullopt;
        found = c;
    }
    return found;
}

std::vector<std::uint32_t> Subtree(const cameraunlock::memory::Memory& mem, const Column& parents, std::size_t capacity, std::uint64_t top) {
    if (capacity == 0 || capacity > kMostSlots) return {};
    std::vector<std::uint64_t> parent(capacity);
    if (!mem.Read(parents.data, parent.data(), capacity * sizeof(std::uint64_t))) return {};
    const std::uint32_t canvasTag = static_cast<std::uint32_t>(top >> 32);
    const std::uint32_t topIndex = IndexOf(top);
    // Each slot is settled once, so a chain that loops costs no more than one that ends.
    enum : std::uint8_t { kUnknown, kUnder, kNotUnder, kOnChain };
    std::vector<std::uint8_t> state(capacity, kUnknown);
    if (topIndex < capacity) state[topIndex] = kUnder;
    std::vector<std::uint32_t> chain;
    for (std::uint32_t i = 0; i < capacity; ++i) {
        std::uint32_t at = i;
        chain.clear();
        while (state[at] == kUnknown) {
            state[at] = kOnChain;
            chain.push_back(at);
            const std::uint64_t up = parent[at];
            if (static_cast<std::uint32_t>(up >> 32) != canvasTag || IndexOf(up) >= capacity) break;
            at = IndexOf(up);
        }
        // Back on this chain means a loop, which reaches no top.
        const std::uint8_t settled = state[at] == kUnder ? kUnder : kNotUnder;
        for (std::uint32_t c : chain) state[c] = settled;
    }
    std::vector<std::uint32_t> out;
    for (std::uint32_t i = 0; i < capacity; ++i)
        if (state[i] == kUnder) out.push_back(i);
    return out;
}

}  // namespace uht::idtech::canvas
