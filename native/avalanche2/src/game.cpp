// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "game.h"

#include <Windows.h>

#include <cmath>
#include <cstring>

namespace uht::avalanche2::game {
namespace {

std::uintptr_t g_base = 0;
::cameraunlock::hooks::SlotSwaps g_swapped;

using BoneFn = void(__fastcall*)(void* character, void* edx, int bone, float* out);
using FilterFn = void(__fastcall*)(void* filter, void* edx);
using CastFn = std::uint32_t(__fastcall*)(void* system, void* edx, const float* ray, float from, float to, void* out, void* filter, int a, int b,
                                          int c);


}  // namespace

void Init(std::uintptr_t imageBase) { g_base = imageBase; }

std::uintptr_t At(std::uint32_t rva) { return g_base + rva; }

void SwapSlot(std::uintptr_t slot, void* detour, void** original, const std::string& what) {
    auto* p = reinterpret_cast<void**>(slot);
    // Read before the slot leads to the detour, which calls on through it.
    *original = *p;
    g_swapped.Swap(p, detour, what);
}

::cameraunlock::hooks::SlotSwaps& SwappedSlots() { return g_swapped; }

std::uintptr_t LookAtImpl(const found::LookAt& l, std::uintptr_t character) {
    // A boost::shared_ptr, whose first word is the IIKLookAt.
    const std::uintptr_t lookAt = character ? Read<std::uintptr_t>(character + l.lookAt).value_or(0) : 0;
    if (!lookAt || Read<std::uintptr_t>(lookAt).value_or(0) != At(l.vtable)) return 0;
    return Read<std::uintptr_t>(lookAt + l.impl).value_or(0);
}

std::uintptr_t Character(const found::Player& p) {
    // Each step is a boost::shared_ptr, whose first word is the object.
    const std::uintptr_t globals = Read<std::uintptr_t>(At(p.globals)).value_or(0);
    const std::uintptr_t player = globals ? Read<std::uintptr_t>(globals + p.player).value_or(0) : 0;
    return player ? Read<std::uintptr_t>(player + p.avatar + p.character).value_or(0) : 0;
}

bool BoneMatrix(const found::Head& head, std::uintptr_t character, float (&out)[16]) {
    // The bone matrix starts from the character's skeleton. A character being let go of has none, or one without its
    // definition (the skeleton's first word), and is refused here rather than handed to the game.
    const std::uintptr_t skeleton = character ? Read<std::uintptr_t>(character + head.skeleton).value_or(0) : 0;
    if (!skeleton || !Read<std::uintptr_t>(skeleton).value_or(0)) return false;
    reinterpret_cast<BoneFn>(At(head.boneWorld))(reinterpret_cast<void*>(character), nullptr, static_cast<int>(head.bone), out);
    return true;
}

std::optional<V3> BoneWorld(const found::Head& head, std::uintptr_t character) {
    float m[16] = {};
    if (!BoneMatrix(head, character, m)) return std::nullopt;
    const V3 at{m[12], m[13], m[14]};
    if (!Finite(at)) return std::nullopt;
    return at;
}

std::optional<RayHit> RayCast(const found::Ray& ray, const V3& from, const V3& direction, double lengthM, bool& asked) {
    asked = false;
    const std::uintptr_t system = Read<std::uintptr_t>(At(ray.system)).value_or(0);
    if (!system) return std::nullopt;
    asked = true;
    alignas(16) std::uint8_t filter[kFilterRoom] = {};
    reinterpret_cast<FilterFn>(At(ray.filter))(filter, nullptr);
    const float line[6] = {static_cast<float>(from.x),      static_cast<float>(from.y),      static_cast<float>(from.z),
                           static_cast<float>(direction.x), static_cast<float>(direction.y), static_cast<float>(direction.z)};
    alignas(16) std::uint8_t out[found::kHitRoom] = {};
    // The arguments after the filter are what the game's own casts pass
    // (push 0; push 0; push 1, so 1, 0, 0 in argument order).
    const std::uint32_t hit =
        reinterpret_cast<CastFn>(At(ray.cast))(reinterpret_cast<void*>(system), nullptr, line, 0.0f, static_cast<float>(lengthM), out, filter, 1, 0, 0);
    if (!(hit & 0xFF)) return std::nullopt;
    float normal[3] = {}, fraction;
    if (ray.normal) std::memcpy(normal, out + *ray.normal, sizeof normal);
    std::memcpy(&fraction, out + ray.fraction, sizeof fraction);
    if (!std::isfinite(fraction) || fraction < 0 || fraction > 1) return std::nullopt;
    return RayHit{fraction * lengthM, {normal[0], normal[1], normal[2]}};
}

}  // namespace uht::avalanche2::game
