// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_engine.h"

#include <algorithm>
#include <cmath>

namespace uht::ue {
namespace {

using cameraunlock::memory::Memory;
using cameraunlock::memory::ModuleMap;
using cameraunlock::memory::PlausiblePtr;

bool HasVtable(const Memory& mem, const ModuleMap& module, std::uintptr_t object) {
    return PlausiblePtr(object) && module.InModule(mem.Ptr(object)) && module.InCode(mem.Ptr(mem.Ptr(object)));
}

// A vtable, the state it refers to, and the node by which the engine lists every reference, whose
// element is the reference itself. Trepang2 (4.27) and the 5.8 source have it after the node's two
// links; one before them, or after a vtable of the node's own, is taken as well.
bool IsViewStateReference(const Memory& mem, const ModuleMap& module, std::uintptr_t at) {
    if (!HasVtable(mem, module, at) || !HasVtable(mem, module, mem.Ptr(at + 8))) return false;
    return mem.Ptr(at + 0x10) == at || mem.Ptr(at + 0x18) == at || mem.Ptr(at + 0x20) == at;
}

double RealAt(const Memory& mem, std::uintptr_t at, std::size_t real) { return real == 8 ? mem.Or0<double>(at) : mem.Or0<float>(at); }

}  // namespace

std::int32_t FindViewportShare(const cu::Reflection& refl, std::string& why) {
    const std::uintptr_t local = refl.Objs().FindPath("/Script/Engine.LocalPlayer");
    if (!local) {
        why = "LocalPlayer is not loaded";
        return 0;
    }
    const auto client = refl.Find(local, "ViewportClient");
    const auto constraint = refl.Find(local, "AspectRatioAxisConstraint");
    if (!client || !constraint) {
        why = "LocalPlayer.ViewportClient or AspectRatioAxisConstraint is not reflected";
        return 0;
    }
    const auto origin = client->offset + client->size;
    if (constraint->offset - origin < static_cast<std::int32_t>(4 * refl.Layout().realSize)) {
        why = "LocalPlayer has no room for its share of the viewport where it should be";
        return 0;
    }
    return origin;
}

std::optional<ViewStateSlot> FindViewState(const Memory& mem, const ModuleMap& module, std::uintptr_t player, std::size_t from, std::size_t to) {
    // More would be no count of one player's views.
    constexpr std::int32_t kMostViews = 16;
    from = (from + 7) & ~std::size_t{7};
    for (std::size_t at = from; at + 0x28 <= to; at += 8) {
        if (IsViewStateReference(mem, module, player + at)) return ViewStateSlot{at, false};
        const std::uintptr_t data = mem.Ptr(player + at);
        const auto count = mem.Or0<std::int32_t>(player + at + 8), max = mem.Or0<std::int32_t>(player + at + 12);
        if (PlausiblePtr(data) && count >= 1 && count <= max && max <= kMostViews && IsViewStateReference(mem, module, data))
            return ViewStateSlot{at, true};
    }
    return std::nullopt;
}

std::optional<std::size_t> FindSize(const Memory& mem, std::uintptr_t object, std::size_t span, std::int32_t width, std::int32_t height) {
    for (std::size_t at = 0; at + 8 <= span; at += 4)
        if (mem.Or0<std::int32_t>(object + at) == width && mem.Or0<std::int32_t>(object + at + 4) == height) return at;
    return std::nullopt;
}

std::optional<std::array<double, 2>> FindProjection(const Memory& mem, std::uintptr_t view, std::size_t span, std::size_t real) {
    for (std::size_t at = 0; at + 16 * real <= span; at += 8) {
        double m[4][4];
        for (std::size_t i = 0; i < 16; ++i) m[i / 4][i % 4] = RealAt(mem, view + at + i * real, real);
        const bool zeros = m[0][1] == 0 && m[0][2] == 0 && m[0][3] == 0 && m[1][0] == 0 && m[1][2] == 0 && m[1][3] == 0 &&
                           m[3][0] == 0 && m[3][1] == 0 && m[3][3] == 0;
        // Scales outside these are of no field of view between 2 and 178 degrees.
        const auto scale = [](double s) { return s > 0.017 && s < 58; };
        if (zeros && scale(m[0][0]) && scale(m[1][1]) && m[2][3] == 1 && m[3][2] != 0 && std::isfinite(m[3][2])) return std::array<double, 2>{m[0][0], m[1][1]};
    }
    return std::nullopt;
}

std::optional<std::array<std::int32_t, 4>> FindEyeRects(const Memory& mem, std::uintptr_t left, std::uintptr_t right, std::size_t span,
                                                        std::int32_t width, std::int32_t height, std::int32_t apart) {
    std::optional<std::array<std::int32_t, 4>> narrowest;
    for (std::size_t at = 0; at + 16 <= span; at += 4) {
        const auto l = mem.Or0<std::array<std::int32_t, 4>>(left + at);
        const bool rect = l[0] >= 0 && l[1] >= 0 && l[2] <= width && l[3] <= height && l[2] - l[0] >= width / 4 && l[3] - l[1] >= height / 4;
        // Four numbers that are the same in both and no rectangle of the picture would do otherwise.
        const bool middle = apart || (std::abs(l[0] + l[2] - width) <= 1 && std::abs(l[1] + l[3] - height) <= 1);
        if (!rect || !middle || (narrowest && l[2] - l[0] >= (*narrowest)[2] - (*narrowest)[0])) continue;
        if (mem.Or0<std::array<std::int32_t, 4>>(right + at) == std::array<std::int32_t, 4>{l[0] + apart, l[1], l[2] + apart, l[3]}) narrowest = l;
    }
    return narrowest;
}

std::optional<std::size_t> FindExposure(const Memory& mem, std::uintptr_t left, std::uintptr_t leftState, std::uintptr_t right, std::uintptr_t rightState,
                                        std::size_t span) {
    std::vector<std::size_t> at;
    for (std::size_t i = 0; i + 8 <= span && at.size() < 4; i += 8)
        if (mem.Ptr(left + i) == leftState && mem.Ptr(right + i) == rightState) at.push_back(i);
    if (at.size() < 3 || (at.size() == 4 && at[3] - at[2] == at[1] - at[0])) return std::nullopt;
    return at[2];
}

std::vector<std::uintptr_t> ObjectsIn(const Memory& mem, const ModuleMap& module, std::uintptr_t object, std::size_t span) {
    std::vector<std::uintptr_t> out;
    for (std::size_t at = 8; at + 8 <= span; at += 8) {
        const std::uintptr_t p = mem.Ptr(object + at);
        if (HasVtable(mem, module, p) && std::find(out.begin(), out.end(), p) == out.end()) out.push_back(p);
    }
    return out;
}

std::optional<HeldTexture> FindHeldTexture(const Memory& mem, const ModuleMap& module, std::uintptr_t resource, std::size_t span,
                                           const std::function<bool(std::uintptr_t)>& is) {
    constexpr std::array<std::uint8_t, 5> kField{0x48, 0x8D, 0x41, 0x08, 0xC3};  // lea rax,[rcx+8]; ret
    // mov rax,[rcx+8]; test rax,rax; je past the end; add rax,N; ret
    constexpr std::array<std::uint8_t, 12> kInside{0x48, 0x8B, 0x41, 0x08, 0x48, 0x85, 0xC0, 0x74, 0x05, 0x48, 0x83, 0xC0};
    constexpr std::size_t kPlainSlots = 5;
    for (std::size_t at = 8; at + 16 <= span; at += 8) {
        const std::uintptr_t vtable = mem.Ptr(resource + at), held = mem.Ptr(resource + at + 8);
        if (!module.InModule(vtable) || !HasVtable(mem, module, held)) continue;
        std::vector<TextureGetter> field, inside;
        for (std::size_t slot = 1; slot < kTextureGetters; ++slot) {
            const std::uintptr_t fn = mem.Ptr(vtable + slot * 8);
            if (!module.InCode(fn)) continue;
            const auto code = mem.Or0<std::array<std::uint8_t, 14>>(fn);
            if (std::equal(kField.begin(), kField.end(), code.begin())) field.push_back({slot, std::nullopt});
            else if (std::equal(kInside.begin(), kInside.end(), code.begin()) && code[13] == 0xC3) inside.push_back({slot, code[12]});
        }
        if (!inside.empty()) {
            const std::uintptr_t texture = mem.Ptr(held + *inside.front().into);
            if (!HasVtable(mem, module, texture) || !is(texture)) continue;
            inside.insert(inside.end(), field.begin(), field.end());
            return HeldTexture{held, texture, std::move(inside)};
        }
        if (!field.empty() && field.front().slot < kPlainSlots && is(held)) return HeldTexture{held, held, {field.front()}};
    }
    return std::nullopt;
}

}  // namespace uht::ue
