// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "reticle.h"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "image_scan.h"
#include "screen_aim.h"
#include "view_hook.h"

namespace uht::rage::reticle {
namespace {

namespace log = ::cameraunlock::logging;

// Bytes to match, -1 for any.
bool Matches(const std::uint8_t* p, std::size_t left, std::initializer_list<int> bytes) {
    if (bytes.size() > left) return false;
    std::size_t i = 0;
    for (const int b : bytes) {
        if (b >= 0 && p[i] != b) return false;
        ++i;
    }
    return true;
}

// The first match of `bytes` in [p, p + span), or nothing.
std::optional<std::size_t> Within(const std::uint8_t* p, std::size_t left, std::size_t span, std::initializer_list<int> bytes) {
    for (std::size_t i = 0; i < span && i < left; ++i)
        if (Matches(p + i, left - i, bytes)) return i;
    return std::nullopt;
}

// mov ecx, 0x3f000000; ... lea rbx, [r13+point]; mov [rbx], ecx; ... mov [rbx+4], ecx
std::optional<std::uint32_t> CentredPoint(const std::uint8_t* p, std::size_t left) {
    if (!Matches(p, left, {0xB9, 0x00, 0x00, 0x00, 0x3F})) return std::nullopt;
    const auto lea = Within(p + 5, left - 5, 12, {0x49, 0x8D, 0x9D, -1, -1, -1, -1, 0x89, 0x0B});
    if (!lea) return std::nullopt;
    const std::size_t after = 5 + *lea + 9;
    if (!Within(p + after, left - after, 8, {0x89, 0x4B, 0x04})) return std::nullopt;
    std::uint32_t point;
    std::memcpy(&point, p + 5 + *lea + 3, 4);
    return point;
}

// mov ecx, 0x7f800000; ... movss [r12], xmm6; movss [r12+4], xmm7
bool StoresOffset(const std::uint8_t* p, std::size_t left) {
    return Matches(p, left, {0xB9, 0x00, 0x00, 0x80, 0x7F}) &&
           Within(p + 5, left - 5, 48, {0xF3, 0x41, 0x0F, 0x11, 0x34, 0x24, 0xF3, 0x41, 0x0F, 0x11, 0x7C, 0x24, 0x04});
}

std::string Rva(std::uintptr_t at, std::uintptr_t imageBase) {
    char rva[32];
    std::snprintf(rva, sizeof(rva), "RVA 0x%llx", static_cast<unsigned long long>(at - imageBase));
    return rva;
}

struct Candidate {
    std::uintptr_t function = 0;
    std::uint32_t point = 0;
    std::uintptr_t centredAt = 0;
    std::uintptr_t storesAt = 0;
};

using Original = std::uint64_t(__fastcall*)(void* data, float* offset, void* a3, void* a4);
using UiOwner = void*(__fastcall*)();
using Ui = void*(__fastcall*)(void* owner);
using UiSize = void(__fastcall*)(void* ui, std::uint32_t* width, std::uint32_t* height);

struct State {
    Place place;
    double distanceM = 0;
    Original original = nullptr;
    std::atomic<bool> told{false};
    std::atomic<int> refused{-1};  // the last reason the reticle was left where the game put it
};
State* g = nullptr;

enum Refusal { kNoUi, kBehind, kNotFinite };

// Says once per change of reason why the reticle is left where the game put it.
void Refuse(Refusal why, const char* line) {
    if (g->refused.exchange(why) != why) log::Line("reticle: %s; the reticle stays where the game put it", line);
}

std::uint64_t __fastcall Detour(void* data, float* offset, void* a3, void* a4) {
    const std::uint64_t result = g->original(data, offset, a3, a4);
    const std::optional<Frame> frame = view::LastFrame();
    if (!frame || !Fresh(*frame, GetTickCount64()) || !Posed(*frame)) return result;
    const auto* point = reinterpret_cast<const float*>(static_cast<const std::uint8_t*>(data) + g->place.point);
    const ScreenPoint p{point[0], point[1]};
    const Lens clean{frame->clean, frame->tanX, frame->tanY}, drawn{frame->drawn, frame->tanX, frame->tanY};

    const std::optional<ScreenPoint> moved = Moved(clean, drawn, p, g->distanceM);
    if (!moved) {
        Refuse(kBehind, "the clean aim lies outside the drawn view");
        return result;
    }
    void* owner = reinterpret_cast<UiOwner>(g->place.uiOwner)();
    void* ui = owner ? reinterpret_cast<Ui>(g->place.ui)(owner) : nullptr;
    if (!ui) {
        Refuse(kNoUi, "the game has no UI to size the reticle's offset by");
        return result;
    }
    std::uint32_t width = 0, height = 0;
    (*reinterpret_cast<UiSize* const*>(ui))[g->place.sizeSlot / sizeof(void*)](ui, &width, &height);
    const float shiftX = static_cast<float>((moved->x - p.x) * width);
    const float shiftY = static_cast<float>((moved->y - p.y) * height);
    if (!std::isfinite(shiftX) || !std::isfinite(shiftY)) {
        Refuse(kNotFinite, "the reticle's point or the view's field of view is not a number");
        return result;
    }
    g->refused = -1;
    offset[0] += shiftX;
    offset[1] += shiftY;
    // Under a pixel says nothing about the reticle: wait for a turn that moves it.
    if (std::hypot(shiftX, shiftY) >= 1.0f && !g->told.exchange(true))
        log::Line("reticle: the game's reticle moved %.1f, %.1f of a %u by %u UI to where the clean aim lands (%.2f m out)",
                  shiftX, shiftY, width, height, g->distanceM);
    return result;
}

}  // namespace

std::optional<Place> Find(std::uintptr_t imageBase, std::size_t imageSize, const std::vector<FunctionRange>& functions,
                          std::string& why) {
    std::vector<Candidate> centred;
    std::vector<std::uintptr_t> stores;
    ForEachReadable(imageBase, imageSize, [&](const std::uint8_t* p, std::size_t n) {
        for (std::size_t i = 0; i + 5 <= n; ++i) {
            if (p[i] != 0xB9) continue;
            const auto at = reinterpret_cast<std::uintptr_t>(p + i);
            if (const auto point = CentredPoint(p + i, n - i)) {
                if (const FunctionRange* f = Containing(functions, at)) centred.push_back({f->begin, *point, at, 0});
            } else if (StoresOffset(p + i, n - i)) {
                stores.push_back(at);
            }
        }
    });
    std::vector<Candidate> found;
    for (Candidate c : centred)
        for (const std::uintptr_t s : stores)
            if (const FunctionRange* f = Containing(functions, s);
                f && f->begin == c.function && s > c.centredAt &&
                std::none_of(found.begin(), found.end(), [&](const Candidate& o) { return o.function == c.function; })) {
                c.storesAt = s;
                found.push_back(c);
            }
    if (found.size() != 1) {
        why = std::to_string(found.size()) + " functions put 0.5, 0.5 into a point and later store an offset through r12 (" +
              std::to_string(centred.size()) + " centre a point, " + std::to_string(stores.size()) +
              " store an offset); the reticle's is exactly one";
        return std::nullopt;
    }
    const Candidate& c = found[0];
    const auto* fn = reinterpret_cast<const std::uint8_t*>(c.function);
    const std::size_t before = c.centredAt - c.function;
    // call owner; mov rcx, rax; call ui, the first thing after the prologue.
    std::optional<std::size_t> calls;
    for (std::size_t i = 0; i + 13 <= before; ++i)
        if (Matches(fn + i, before - i, {0xE8, -1, -1, -1, -1, 0x48, 0x8B, 0xC8, 0xE8, -1, -1, -1, -1})) {
            calls = i;
            break;
        }
    if (!calls) {
        why = std::string("the reticle's function at ") + Rva(c.function, imageBase) +
              " calls no getter pair (call; mov rcx, rax; call) before it centres its point";
        return std::nullopt;
    }
    Place place;
    place.function = c.function;
    place.point = c.point;
    const std::uintptr_t first = c.function + *calls;
    place.uiOwner = first + 5 + Rel32(fn + *calls + 1);
    place.ui = first + 13 + Rel32(fn + *calls + 9);
    // The getters are leaves with no pdata of their own (RDR2's are), but a
    // call into the middle of another function is no getter.
    for (const std::uintptr_t target : {place.uiOwner, place.ui}) {
        const FunctionRange* f = Containing(functions, target);
        if (target < imageBase || target >= imageBase + imageSize || (f && f->begin != target)) {
            why = std::string("the reticle's function at ") + Rva(c.function, imageBase) + " calls " +
                  Rva(target, imageBase) + " for the UI, which is inside another function or outside the game";
            return std::nullopt;
        }
    }
    // mov rax, [rcx]; ... call [rax+slot], the UI's size, just before the
    // offset is worked out; the nearest such call before the store, after the centring.
    const std::size_t span = std::min<std::size_t>(0x30, c.storesAt - c.centredAt);
    const auto* tail = reinterpret_cast<const std::uint8_t*>(c.storesAt - span);
    for (std::ptrdiff_t at = static_cast<std::ptrdiff_t>(span) - 3; at >= 3 && !place.sizeSlot; --at) {
        const auto i = static_cast<std::size_t>(at);
        const std::size_t look = std::min<std::size_t>(i, 8);
        if (tail[i] == 0xFF && tail[i + 1] == 0x50 && Within(tail + i - look, look, look, {0x48, 0x8B, 0x01}))
            place.sizeSlot = tail[i + 2];
    }
    if (!place.sizeSlot) {
        why = "the reticle's function reads the UI's size through no mov rax, [rcx]; call [rax+slot] before it stores the offset";
        return std::nullopt;
    }
    // A pdata range can be a piece of a function the compiler split off; the
    // reticle's is called directly, so it is where a function starts.
    bool called = false;
    ForEachReadable(imageBase, imageSize, [&](const std::uint8_t* p, std::size_t n) {
        for (std::size_t i = 0; !called && i + 5 <= n; ++i)
            called = p[i] == 0xE8 && reinterpret_cast<std::uintptr_t>(p + i) + 5 + Rel32(p + i + 1) == c.function;
    });
    if (!called) {
        why = std::string("nothing calls the reticle's function at ") + Rva(c.function, imageBase) +
              " directly, so it may be a piece of one rather than its start";
        return std::nullopt;
    }
    return place;
}

void Install(const Place& place, double distanceM) {
    g = new State();
    g->place = place;
    g->distanceM = distanceM;
    cameraunlock::hooks::InstallHookOrThrow(place.function, reinterpret_cast<void*>(&Detour), reinterpret_cast<void**>(&g->original), "the reticle's function");
}

}  // namespace uht::rage::reticle
