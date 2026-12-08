// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "head_hide.h"

#include <algorithm>

#include <cameraunlock/memory/safe_memory.h>

namespace uht::odyssey::head_hide {
namespace {

// Far above the few dozen parts a player head holds, so a tree read off a
// model being let go is not walked for long.
constexpr std::size_t kMostParts = 1024;
constexpr int kMostDepth = 64;
constexpr int kMostChildren = 256;
// Every part class's vtable has fewer slots (38 for the meshes in Steam
// build 4143502); what is copied past its end is never called.
constexpr std::uint32_t kMostSlots = 64;
// A head's meshes come in a handful of classes; more is vtables misread.
constexpr std::size_t kMostCopies = 32;

template <class T>
std::optional<T> Read(std::uintptr_t from) {
    T v{};
    if (!from || !cameraunlock::memory::SafeRead(from, v)) return std::nullopt;
    return v;
}

bool Walk(const found::Parts& p, std::uintptr_t part, int depth, std::vector<std::uintptr_t>& out) {
    if (depth > kMostDepth || out.size() >= kMostParts) return false;
    const std::optional<std::uintptr_t> node = Read<std::uintptr_t>(part + p.node);
    const std::optional<std::uint16_t> flags = node ? Read<std::uint16_t>(*node) : std::nullopt;
    const std::optional<int> count = Read<int>(part + p.childCount);
    const std::optional<std::uintptr_t> children = Read<std::uintptr_t>(part + p.children);
    if (!flags || !count || !children || *count < 0 || *count > kMostChildren || (*count > 0 && !*children)) return false;
    if (*flags & kMeshNode) out.push_back(part);
    for (int i = 0; i < *count; ++i) {
        const std::optional<std::uintptr_t> child = Read<std::uintptr_t>(*children + 4 * static_cast<std::uintptr_t>(i));
        if (!child) return false;
        if (*child && !Walk(p, *child, depth + 1, out)) return false;
    }
    return true;
}

}  // namespace

bool Hidden(bool atEye, bool flying, std::optional<double> fromEyeM) {
    if (atEye) return true;
    return flying && fromEyeM && *fromEyeM < kCloseM;
}

bool MeshParts(const found::Parts& p, std::uintptr_t model, std::vector<std::uintptr_t>& out) {
    const std::optional<std::uintptr_t> root = Read<std::uintptr_t>(model + p.root);
    if (!root || !*root) return false;
    const std::size_t was = out.size();
    if (Walk(p, *root, 0, out)) return true;
    out.resize(was);
    return false;
}

void __fastcall SkipDraw(void*, void*, std::uint32_t) {}

Skipper::Skipper(std::uint32_t drawOffset, std::function<bool(std::uintptr_t)> inCode) : drawSlot_(drawOffset / 4), inCode_(std::move(inCode)) {}

bool Skipper::IsCopy(std::uintptr_t vtable) const {
    return std::any_of(copies_.begin(), copies_.end(), [&](const Copy& c) { return reinterpret_cast<std::uintptr_t>(c.slots.get()) == vtable; });
}

const std::uintptr_t* Skipper::CopyOf(std::uintptr_t vtable) {
    for (const Copy& c : copies_)
        if (c.vtable == vtable) return c.slots.get();
    if (copies_.size() >= kMostCopies) return nullptr;
    auto slots = std::make_unique<std::uintptr_t[]>(kMostSlots);
    std::uint32_t n = 0;
    for (; n < kMostSlots; ++n) {
        const std::optional<std::uintptr_t> fn = Read<std::uintptr_t>(vtable + 4 * static_cast<std::uintptr_t>(n));
        if (!fn) break;
        slots[n] = *fn;
    }
    if (n <= drawSlot_ || !inCode_(slots[drawSlot_])) return nullptr;
    slots[drawSlot_] = reinterpret_cast<std::uintptr_t>(&SkipDraw);
    copies_.push_back({vtable, std::move(slots)});
    return copies_.back().slots.get();
}

bool Skipper::Skip(const std::vector<std::uintptr_t>& parts, const char*& why) {
    std::vector<std::pair<std::uintptr_t, const std::uintptr_t*>> swaps;
    swaps.reserve(parts.size());
    for (const std::uintptr_t part : parts) {
        const std::optional<std::uintptr_t> vtable = Read<std::uintptr_t>(part);
        if (!vtable) {
            why = "a part of the player's head has no vtable that reads";
            return false;
        }
        if (IsCopy(*vtable)) continue;
        const std::uintptr_t* copy = CopyOf(*vtable);
        if (!copy) {
            why = "a part of the player's head has a vtable with no draw in the exe's code";
            return false;
        }
        swaps.push_back({part, copy});
    }
    for (const auto& [part, copy] : swaps) {
        const std::optional<std::uintptr_t> own = Read<std::uintptr_t>(part);
        if (!own || IsCopy(*own)) continue;
        swapped_.push_back({part, *own});
        *reinterpret_cast<std::uintptr_t*>(part) = reinterpret_cast<std::uintptr_t>(copy);
    }
    return true;
}

void Skipper::Restore() {
    for (auto it = swapped_.rbegin(); it != swapped_.rend(); ++it) {
        const std::optional<std::uintptr_t> now = Read<std::uintptr_t>(it->first);
        if (now && IsCopy(*now)) *reinterpret_cast<std::uintptr_t*>(it->first) = it->second;
    }
    swapped_.clear();
}

}  // namespace uht::odyssey::head_hide
