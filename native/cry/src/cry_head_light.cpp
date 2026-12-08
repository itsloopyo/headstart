// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_head_light.h"

#include <array>
#include <atomic>
#include <cstring>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>


#include "cry_light_math.h"
#include <cameraunlock/memory/memory_view.h>
#include <cameraunlock/memory/process_memory.h>
#include "live_light.h"

namespace uht::crylight {
namespace {

namespace log = ::cameraunlock::logging;
using cry::light::Q;

using CaptureFn = void(__fastcall*)(void* component, float value, char force);
using SetPosRotScaleFn = void(__fastcall*)(void* entity, const float* pos, const Q* rot, const float* scale, int flags);

// Prey carries more than one light on the head (two, at intensity 1.000 and
// 0.409, with the flashlight on), and turning one left the beam where it was.
constexpr int kBeams = 4;
// The setter early-outs on an unchanged value, so it is heard from while a
// level loads, when there is no camera to say which lights ride the head; they
// are kept and asked again once there is.
constexpr int kKnown = 1024;
// Re-picking the beams out of a thousand lights costs the update thread; the
// set changes only when a light is switched or a level loads.
constexpr unsigned kRefreshFrames = 30;

const cameraunlock::memory::ProcessMemory g_mem;
CaptureFn g_capture = nullptr;
std::uintptr_t g_base = 0;
cry::HeadLight g_light;
int g_setSlot = -1;

std::array<std::atomic<std::uintptr_t>, kKnown> g_known{};
std::atomic<int> g_knownCount{0};
// What the setter caught on the eye: in a level whose lights filled the known
// list during the load, the beam is heard from later and appears only here.
std::array<std::atomic<std::uintptr_t>, kBeams> g_onEye{};
std::atomic<unsigned> g_onEyeNext{0};
float g_eye[12]{};
std::atomic<bool> g_haveEye{false};

std::array<std::uintptr_t, kBeams> g_beams{};
struct Held {
    std::uintptr_t entity = 0;
    float pos[3]{};
    Q rot;
    float scale[3]{};
};
std::array<Held, kBeams> g_held{};
int g_heldCount = 0;
unsigned g_frame = 0;

template <class T>
bool Read(std::uintptr_t at, T& out) {
    return g_mem.Read(at, &out, sizeof(T));
}

bool OfClass(std::uintptr_t component) {
    std::uintptr_t vt = 0;
    return Read(component, vt) && vt == g_base + g_light.classVtable;
}

// The light's entity, where it is and which way it faces, or false when the
// component is not one any more (the engine recycles them: one address was seen
// with two vtables minutes apart).
bool Entity(std::uintptr_t component, std::uintptr_t& entity, float pos[3], Q& rot) {
    return OfClass(component) && Read(component + g_light.entityOffset, entity) && cameraunlock::memory::PlausiblePtr(entity) &&
           g_mem.Read(entity + g_light.transform, pos, 12) && Read(entity + g_light.transform + 12, rot);
}

void __fastcall CaptureDetour(void* component, float value, char force) {
    const auto c = reinterpret_cast<std::uintptr_t>(component);
    if (OfClass(c)) {
        const int n = g_knownCount.load(std::memory_order_acquire);
        bool seen = false;
        for (int i = 0; i < n && !seen; ++i) seen = g_known[i].load(std::memory_order_relaxed) == c;
        if (!seen && n < kKnown) {
            g_known[n].store(c, std::memory_order_relaxed);
            g_knownCount.store(n + 1, std::memory_order_release);
        }
        std::uintptr_t entity = 0;
        float pos[3];
        Q rot;
        if (g_haveEye.load(std::memory_order_acquire) && Entity(c, entity, pos, rot) &&
            cry::light::RidesTheHead(pos, rot, g_eye)) {
            bool already = false;
            for (const auto& e : g_onEye) already = already || e.load(std::memory_order_relaxed) == c;
            if (!already) g_onEye[g_onEyeNext.fetch_add(1) % kBeams].store(c, std::memory_order_release);
        }
    }
    g_capture(component, value, force);
}

void Refresh(const float clean[12]) {
    int slot = 0;
    const auto consider = [&](std::uintptr_t c) {
        if (!c || slot >= kBeams) return;
        for (int i = 0; i < slot; ++i)
            if (g_beams[i] == c) return;
        std::uintptr_t entity = 0;
        float pos[3];
        Q rot;
        if (Entity(c, entity, pos, rot) && cry::light::RidesTheHead(pos, rot, clean)) g_beams[slot++] = c;
    };
    for (const auto& e : g_onEye) consider(e.load(std::memory_order_acquire));
    const int n = g_knownCount.load(std::memory_order_acquire);
    for (int i = 0; i < n && slot < kBeams; ++i) consider(g_known[i].load(std::memory_order_relaxed));
    static int lastCount = -1;
    if (slot != lastCount) {
        lastCount = slot;
        log::Line("light: %d light(s) ride the head, of %d the setter has handed over", slot, n);
    }
    for (int i = slot; i < kBeams; ++i) g_beams[i] = 0;
}

// The entity's SetPosRotScale, found once as the vtable slot holding the
// function discovery found, and checked to still be there on every call.
SetPosRotScaleFn SetterOf(std::uintptr_t entity) {
    const std::uintptr_t want = g_base + g_light.setPosRotScale;
    const std::uintptr_t vt = g_mem.Ptr(entity);
    if (!vt) return nullptr;
    if (g_setSlot < 0) {
        for (int i = 0; i < 256 && g_setSlot < 0; ++i)
            if (g_mem.Ptr(vt + i * 8) == want) g_setSlot = i;
        if (g_setSlot < 0) {
            static bool said = false;
            if (!said) log::Line("light: the light's entity has no SetPosRotScale in its vtable; the beam is left");
            said = true;
            return nullptr;
        }
        log::Line("light: IEntity::SetPosRotScale is vtable slot %d", g_setSlot);
    }
    if (g_mem.Ptr(vt + g_setSlot * 8) != want) return nullptr;
    return reinterpret_cast<SetPosRotScaleFn>(want);
}

}  // namespace

void Install(std::uintptr_t moduleBase, const cry::HeadLight& light) {
    g_base = moduleBase;
    g_light = light;
    cameraunlock::hooks::InstallHookOrThrow(moduleBase + light.capture, &CaptureDetour, &g_capture, "the head light setter");
    log::Line("light: lights on the head turn LightMultiplier (%.2fx now) times the head's turn (setter at RVA 0x%x)", uht::view::LightMultiplier(),
              light.capture);
}

void Apply(const float clean[12], const float* lastClean, const float* lastTracked) {
    // A turn still held (a second SetViewCamera before a render) would be read
    // back as the game's own and turned again.
    Restore();
    std::memcpy(g_eye, clean, sizeof(g_eye));
    g_haveEye.store(true, std::memory_order_release);
    if (g_frame++ % kRefreshFrames == 0) Refresh(clean);
    if (!lastClean || !lastTracked) return;
    const Q turn = cry::light::HeadTurn(lastClean, lastTracked, uht::view::LightMultiplier());
    if (turn.w >= 1.0f) return;
    for (const std::uintptr_t c : g_beams) {
        if (!c) continue;
        Held h;
        if (!Entity(c, h.entity, h.pos, h.rot) || !cry::light::RidesTheHead(h.pos, h.rot, clean)) continue;
        if (!g_mem.Read(h.entity + g_light.transform + 28, h.scale, 12)) continue;
        const SetPosRotScaleFn set = SetterOf(h.entity);
        if (!set) continue;
        // Flags 0: the function raises its own dirty bits, and bits 5 and 13 take
        // early-out paths (Flashlight.cpp SetEntityTransform).
        const Q turned = cry::light::Normalized(cry::light::Mul(turn, h.rot));
        set(reinterpret_cast<void*>(h.entity), h.pos, &turned, h.scale, 0);
        g_held[g_heldCount++] = h;
    }
}

void Restore() {
    for (int i = 0; i < g_heldCount; ++i) {
        const Held& h = g_held[i];
        float pos[3];
        if (!g_mem.Read(h.entity + g_light.transform, pos, 12)) continue;
        if (const SetPosRotScaleFn set = SetterOf(h.entity)) set(reinterpret_cast<void*>(h.entity), pos, &h.rot, h.scale, 0);
    }
    g_heldCount = 0;
}

}  // namespace uht::crylight
