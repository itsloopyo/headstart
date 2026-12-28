// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "screen_position.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <unordered_set>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "ue_engine.h"
#include <cameraunlock/unreal/ue_objects.h>

namespace uht::reticle {
namespace {

namespace log = ::cameraunlock::logging;
namespace cu = ::cameraunlock::unreal;

using GetterFn = void*(__fastcall*)(std::uintptr_t controller, void* out);

// How many callers up the stack the asked_by class's code is looked for: the
// HUD's data collector asks from a helper its own virtuals call.
constexpr DWORD kCallerDepth = 3;
// A point this far in front of the drawn eye, and this far off its axis, is
// projected to read the drawn view's lens off the engine.
constexpr double kProbeForward = 1000.0, kProbeSide = 100.0;
// The probe straight ahead lands within this many pixels of the middle when
// the engine projects through the drawn view.
constexpr double kCentreSlackPx = 2.0;

GetterFn g_original = nullptr;
const cameraunlock::memory::LoadedModule* g_code = nullptr;
std::unordered_set<std::uintptr_t> g_asked;
std::size_t g_real = 4;  // the Vector2D's component size
std::atomic<bool> g_loggedFirst{false};

// What the HUD's next ask is given; written and read on the game thread.
SRWLOCK g_lock = SRWLOCK_INIT;
HudAnswer g_answer;

// Not inlined, so the two frames skipped are its own and the detour's.
__declspec(noinline) bool AskedByHud() {
    std::array<void*, kCallerDepth> frames{};
    // Skip this function's own frame and the detour's: the first is the caller.
    const USHORT n = RtlCaptureStackBackTrace(2, kCallerDepth, frames.data(), nullptr);
    for (USHORT i = 0; i < n; ++i) {
        const std::uintptr_t root = g_code->RootOf(reinterpret_cast<std::uintptr_t>(frames[i]));
        if (root && g_asked.count(root)) return true;
    }
    return false;
}

__declspec(noinline) void* __fastcall Getter(std::uintptr_t controller, void* out) {
    void* const r = g_original(controller, out);
    AcquireSRWLockShared(&g_lock);
    const std::optional<std::array<double, 2>> at = g_answer.For(controller, GetTickCount64());
    ReleaseSRWLockShared(&g_lock);
    if (!at || !AskedByHud()) return r;
    if (g_real == 8) {
        auto* v = static_cast<double*>(out);
        v[0] = (*at)[0], v[1] = (*at)[1];
    } else {
        auto* v = static_cast<float*>(out);
        v[0] = static_cast<float>((*at)[0]), v[1] = static_cast<float>((*at)[1]);
    }
    if ((*at)[0] <= 1 && !g_loggedFirst.exchange(true))
        log::Line("crosshair: the HUD's first ask got %.4f %.4f, from RVA 0x%llx", (*at)[0], (*at)[1],
                  static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - g_code->Map().base));
    return r;
}

// The class default object of the class named `name`, and the class.
std::pair<std::uintptr_t, std::uintptr_t> DefaultOf(const cu::Objects& o, const std::string& name) {
    const std::string cdo = "Default__" + name;
    std::pair<std::uintptr_t, std::uintptr_t> found{0, 0};
    o.ForEach([&](std::uintptr_t obj) {
        const std::uintptr_t cls = o.Class(obj);
        if (o.Name(cls) != name || o.Name(obj) != cdo) return false;
        found = {obj, cls};
        return true;
    });
    return found;
}

}  // namespace

ScreenPosition::ScreenPosition(const ue::Discovery& discovery, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code,
                               const profile::Reticle& reticle)
    : reticle_(reticle) {
    if (g_original) throw std::logic_error("the crosshair's screen position getter is detoured once");
    const cu::Objects& o = discovery.objects;
    screen_ = cu::Screen(refl, discovery.processEvent);

    const auto [cdo, cls] = DefaultOf(o, reticle_.screenClass);
    if (!cdo) throw std::runtime_error("no class " + reticle_.screenClass + " with a default object is loaded");
    if (!refl.IsA(cls, o.FindPath("/Script/Engine.PlayerController")))
        throw std::runtime_error(reticle_.screenClass + " is not a PlayerController");
    std::vector<std::int32_t> offsets;
    std::string fields;
    for (const std::string& name : {reticle_.screenProperty, reticle_.screenOverride}) {
        if (name.empty()) continue;
        const auto f = refl.Find(cls, name);
        if (!f) throw std::runtime_error(reticle_.screenClass + " has no property " + name);
        const bool floats = f->size == 8, doubles = f->size == 16;
        if (f->type != "StructProperty" || !(floats || doubles))
            throw std::runtime_error(reticle_.screenClass + "." + name + " is a " + f->type + " of " +
                                     std::to_string(f->size) + " bytes, not a Vector2D");
        g_real = floats ? 4 : 8;
        offsets.push_back(f->offset);
        fields += (fields.empty() ? "" : " and ") + name + " (+0x" + [&] {
            char b[16];
            std::snprintf(b, sizeof b, "%x", static_cast<unsigned>(f->offset));
            return std::string(b);
        }() + ")";
    }
    std::string why;
    const std::uintptr_t getter =
        ue::FindStructGetter(*o.mem, code, code.Map(), o.mem->Ptr(cdo), offsets, why);
    if (!getter) throw std::runtime_error("the virtual of " + reticle_.screenClass + " that hands back " + fields + ": " + why);

    const auto [askedCdo, askedCls] = DefaultOf(o, reticle_.askedBy);
    if (!askedCdo) throw std::runtime_error("no class " + reticle_.askedBy + " with a default object is loaded");
    // Only what the class itself has: an inherited UObject virtual (ProcessEvent)
    // is on the stack of every script call, the game's aim's too.
    g_asked = ue::ClassFunctions(refl, code, code.Map(), askedCls, true);
    if (g_asked.empty())
        throw std::runtime_error(reticle_.askedBy + "'s own functions are not known: its vtable holds none, or no object "
                                                    "of its super class is loaded to tell them from what it inherits");
    g_code = &code;

    cameraunlock::hooks::InitializeHooksOrThrow();
    void* t = reinterpret_cast<void*>(getter);
    cameraunlock::hooks::CreateHookOrThrow(t, &Getter, &g_original, "the crosshair's screen position getter");
    cameraunlock::hooks::EnableHookOrThrow(t, "the crosshair's screen position getter");
    log::Line("crosshair: %s's getter of %s is at RVA 0x%llx; asks from the %zu functions of %s's vtables get where the "
              "shot lands in the drawn view, aim traced up to %.0f m out",
              reticle_.screenClass.c_str(), fields.c_str(), static_cast<unsigned long long>(getter - code.Map().base),
              g_asked.size(), reticle_.askedBy.c_str(), reticle_.distanceCm / 100.0);
}

void ScreenPosition::Report(const char* why, const char* detail) {
    if (reported_ == why) return;
    reported_ = why;
    if (!*why) log::Line("crosshair: the HUD's crosshair follows the clean aim");
    else log::Line("crosshair: the HUD gets the game's own crosshair position: %s%s", why, detail);
}

void ScreenPosition::PutAway(std::uintptr_t controller) {
    AcquireSRWLockExclusive(&g_lock);
    g_answer.PutAway(controller, GetTickCount64());
    ReleaseSRWLockExclusive(&g_lock);
}

void ScreenPosition::Clear() {
    AcquireSRWLockExclusive(&g_lock);
    g_answer.Clear();
    ReleaseSRWLockExclusive(&g_lock);
}

void ScreenPosition::Update(std::uintptr_t controller, const cu::FVector& cleanLocation, const cu::FRotator& cleanRotation,
                            const cu::FVector& location, const cu::FRotator& rotation, const Trace& trace) {
    // The game's own answer: the point of the clean view the shot goes through.
    std::array<double, 2> stock{};
    if (g_real == 8) {
        std::array<double, 2> v{};
        g_original(controller, v.data());
        stock = v;
    } else {
        std::array<float, 2> v{};
        g_original(controller, v.data());
        stock = {v[0], v[1]};
    }

    const std::array<double, 2> size = screen_.Size(controller);
    const double w = size[0], h = size[1];
    if (!(w > 0 && h > 0)) {
        Clear();
        return Report("the viewport has no size");
    }
    const auto along = [](const cu::FVector& from, const cu::FQuat4d& q, const cu::FVector& local) {
        const cu::FVector d = cu::QuatRotateVec(q, local);
        return cu::FVector{from.X + d.X, from.Y + d.Y, from.Z + d.Z};
    };

    // The lens: how far off the middle a direction lands per unit of its
    // tangent, read off the engine's own projection of the drawn view (so its
    // FOV axis and aspect rules are the game's), the same for the clean view.
    const cu::FQuat4d drawn = cu::QuatFromEulerDeg(rotation.Pitch, rotation.Yaw, rotation.Roll);
    const auto ahead = screen_.Project(controller, along(location, drawn, {kProbeForward, 0, 0}));
    std::optional<std::array<double, 2>> aside;
    if (ahead) aside = screen_.Project(controller, along(location, drawn, {kProbeForward, kProbeSide, kProbeSide}));
    if (!ahead || !aside) {
        Clear();
        return Report("the engine projects no point in front of the drawn eye");
    }
    const double cx = (*ahead)[0], cy = (*ahead)[1];
    if (std::fabs(cx - w / 2) > kCentreSlackPx || std::fabs(cy - h / 2) > kCentreSlackPx) {
        Clear();
        // Where it landed is a detail, not the reason: it moves with the head,
        // and a reason that moved would be logged every frame.
        char landed[96];
        std::snprintf(landed, sizeof landed, " (straight ahead landed at %d, %d of %d x %d)", static_cast<int>(cx),
                      static_cast<int>(cy), static_cast<int>(w), static_cast<int>(h));
        return Report("the engine does not project through the drawn view", landed);
    }
    const Lens lens = LensOf((*aside)[0], (*aside)[1], w, h, kProbeSide / kProbeForward);
    if (!(lens.kx > 0 && lens.ky > 0)) {
        Clear();
        return Report("the drawn view's lens reads backwards");
    }

    // The line the shot takes: through the game's point of the clean view.
    const cu::FQuat4d clean = cu::QuatFromEulerDeg(cleanRotation.Pitch, cleanRotation.Yaw, cleanRotation.Roll);
    const cu::FVector dir = ShotDirection(clean, stock, lens);
    const double d = reticle_.distanceCm;
    const cu::FVector end{cleanLocation.X + dir.X * d, cleanLocation.Y + dir.Y * d, cleanLocation.Z + dir.Z * d};
    const std::optional<cu::FVector> hit = trace ? trace(cleanLocation, end) : std::nullopt;

    std::array<double, 2> to{};
    if (const auto at = screen_.Project(controller, hit ? *hit : end)) {
        // An aim the head has turned out of view holds the mark at the edge.
        to = {std::clamp((*at)[0] / w, 0.0, 1.0), std::clamp((*at)[1] / h, 0.0, 1.0)};
    } else {
        // Behind the drawn eye: where it was last, at the edge it went out by.
        AcquireSRWLockShared(&g_lock);
        const std::optional<std::array<double, 2>> last = g_answer.LastPlaced();
        ReleaseSRWLockShared(&g_lock);
        if (!last) {
            Clear();
            return Report("the aim is behind the drawn view");
        }
        to = *last;
    }
    AcquireSRWLockExclusive(&g_lock);
    g_answer.Set(controller, to, GetTickCount64());
    ReleaseSRWLockExclusive(&g_lock);
    Report("");
}

}  // namespace uht::reticle
