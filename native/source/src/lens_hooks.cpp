// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lens_hooks.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "method.h"

namespace uht::source {
namespace {

template <std::size_t>
using Arg = std::uintptr_t;

TwoEyes* g_eyes = nullptr;
ListCalls g_calls;
using List = std::uintptr_t(__fastcall*)(UHT_THIS_TYPES, Arg<0>, Arg<1>, Arg<2>, Arg<3>, Arg<4>, Arg<5>);
List g_list = nullptr;

template <std::size_t... I>
void CallPush(void* renderer, const std::uintptr_t* arguments, std::index_sequence<I...>) {
    reinterpret_cast<void(__fastcall*)(UHT_THIS_TYPES, Arg<I>...)>(g_calls.push3d)(UHT_ON(renderer), arguments[I]...);
}

void PushWhole(void* renderer, const std::uint8_t* view) {
    // With nothing drawn, the target and the depth texture are not looked at, nor is the context where there is one.
    std::array<std::uintptr_t, 6> a{};
    a[static_cast<std::size_t>(g_calls.pushedView)] = reinterpret_cast<std::uintptr_t>(view);
    a[static_cast<std::size_t>(g_calls.pushedView) + 1] = kNoDraw;
    if (g_calls.lists.pushArguments == 6) CallPush(renderer, a.data(), std::make_index_sequence<6>{});
    else CallPush(renderer, a.data(), std::make_index_sequence<5>{});
}

void PopWhole(void* renderer) {
    // It answers the planes of the view below, which the caller has already. No branch's take more.
    alignas(16) std::array<std::uint8_t, 0x400> planes;
    const auto to = reinterpret_cast<std::uintptr_t>(planes.data());
    if (g_calls.lists.popArguments == 2) reinterpret_cast<void(__fastcall*)(UHT_THIS_TYPES, Arg<0>, Arg<1>)>(g_calls.lists.pop)(UHT_ON(renderer), 0, to);
    else reinterpret_cast<void(__fastcall*)(UHT_THIS_TYPES, Arg<0>)>(g_calls.lists.pop)(UHT_ON(renderer), to);
}

std::uintptr_t __fastcall ListDetour(UHT_THIS, Arg<0> a, Arg<1> b, Arg<2> c, Arg<3> d, Arg<4> e, Arg<5> f) {
    const TwoEyes::ViewStack stack{[self] { return reinterpret_cast<const std::uint8_t*(__fastcall*)(UHT_THIS_TYPES)>(g_calls.lists.current)(UHT_ON(self)); },
                                   g_calls.lists.viewSize, [self](const std::uint8_t* whole) { PushWhole(self, whole); }, [self] { PopWhole(self); }};
    std::uintptr_t answer = 0;
    g_eyes->ListWorld(stack, [&] { answer = g_list(UHT_PASS, a, b, c, d, e, f); });
    return answer;
}

using Blur = void(__cdecl*)(Arg<0>, Arg<1>, Arg<2>, Arg<3>, Arg<4>, Arg<5>, Arg<6>, Arg<7>);
Blur g_blur = nullptr;

void __cdecl BlurDetour(Arg<0> a, Arg<1> b, Arg<2> c, Arg<3> d, Arg<4> e, Arg<5> f, Arg<6> h, Arg<7> i) {
    if (!g_eyes->Twice()) g_blur(a, b, c, d, e, f, h, i);
}

EdgeBlur g_edges;
using Bind = void(__fastcall*)(UHT_THIS_TYPES, Arg<0>);
Bind g_bind = nullptr;

template <class T>
void SetVariable(const void* proxy, std::uint32_t field, int method, T to) {
    void* const variable = *reinterpret_cast<void* const*>(static_cast<const std::uint8_t*>(proxy) + field);
    if (!variable) return;
    const Va set = (*static_cast<const Va* const*>(variable))[method];
    reinterpret_cast<void(__fastcall*)(UHT_THIS_TYPES, T)>(set)(UHT_ON(variable), to);
}

void __fastcall BindDetour(UHT_THIS, Arg<0> of) {
    g_bind(UHT_PASS, of);
    if (!g_eyes->ForLens()) return;
    SetVariable(self, g_edges.enable, g_edges.set, 0);
    if (*reinterpret_cast<const float*>(g_edges.atEdges) < 0) SetVariable(self, g_edges.edge, g_edges.setFloat, *reinterpret_cast<const float*>(g_edges.middle));
}

std::function<bool()> g_again;
using Drawn = bool(__fastcall*)(UHT_THIS_TYPES);
std::array<Drawn, 2> g_drawn{};

template <std::size_t N>
bool __fastcall DrawnDetour(UHT_THIS) {
    return !g_again() && g_drawn[N](UHT_PASS);
}

using ZoomPaint = void(__fastcall*)(UHT_THIS_TYPES);
ZoomPaint g_zoomPaint = nullptr;

void __fastcall ZoomPaintDetour(UHT_THIS) {
    if (const auto& eye = g_eyes->Eye(); !eye || !eye->inside) g_zoomPaint(UHT_PASS);
}

}  // namespace

LateHook WorldListsHook(TwoEyes& eyes, const ListCalls& calls, std::function<void(const std::string&)> without) {
    g_eyes = &eyes;
    g_calls = calls;
    return {calls.lists.build, reinterpret_cast<void*>(&ListDetour), reinterpret_cast<void**>(&g_list), "the renderer's BuildWorldLists", std::move(without)};
}

LateHook NoBlurHook(TwoEyes& eyes, Va blur, std::function<void(const std::string&)> without) {
    g_eyes = &eyes;
    return {blur, reinterpret_cast<void*>(&BlurDetour), reinterpret_cast<void**>(&g_blur), "the client's motion blur", std::move(without)};
}

LateHook SharpEdgesHook(TwoEyes& eyes, const EdgeBlur& blur, std::function<void(const std::string&)> without) {
    g_eyes = &eyes;
    g_edges = blur;
    return {blur.bind, reinterpret_cast<void*>(&BindDetour), reinterpret_cast<void**>(&g_bind), "the client's blurred edges", std::move(without)};
}

std::array<LateHook, 2> GlowMarkHooks(const std::array<Va, 2>& drawnThisFrame, std::function<bool()> again, const std::function<void(const std::string&)>& without) {
    g_again = std::move(again);
    const auto hook = [&](std::size_t i, Drawn detour) {
        return LateHook{drawnThisFrame[i], reinterpret_cast<void*>(detour), reinterpret_cast<void**>(&g_drawn[i]), "the client's glow", without};
    };
    return {hook(0, &DrawnDetour<0>), hook(1, &DrawnDetour<1>)};
}

LateHook NoZoomPictureHook(TwoEyes& eyes, Va paint, std::function<void(const std::string&)> without) {
    g_eyes = &eyes;
    return {paint, reinterpret_cast<void*>(&ZoomPaintDetour), reinterpret_cast<void**>(&g_zoomPaint), "the client's zoom picture", std::move(without)};
}

}  // namespace uht::source
