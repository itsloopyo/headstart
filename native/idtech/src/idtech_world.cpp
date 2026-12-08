// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "idtech_world.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>

#include <cameraunlock/logging/file_log.h>

#include "feature_log.h"
#include "idtech_world_parts.h"

namespace uht::idtech::world {

using namespace parts;

namespace {

namespace log = ::cameraunlock::logging;
namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;
using idt::Mat3;
using idt::Vec3;

std::mutex g_viewLock;
// Under g_viewLock: the player's view of the last frame noted, and where the
// clean aim lands in it.
FrameView g_view;
AimPlace g_place;

struct Aim {
    const Discovery* d = nullptr;
    float distanceUnits = 0;
    std::atomic<bool> armed{false};
};
Aim g_aim;

// Trace(modelTrace_t&, start, end, radius, skipDynamic[, skipPlayer]).
using Trace5Fn = bool(__fastcall*)(void*, void*, void*, const Vec3*, const Vec3*, float, int);
using Trace6Fn = bool(__fastcall*)(void*, void*, void*, const Vec3*, const Vec3*, float, int, int);

// A modelTrace_t: the fraction at +0, the normal where discovery read it.
struct ModelTrace {
    alignas(8) std::uint8_t bytes[kTraceRecordBytes];
    float fraction = 0;
    Vec3 normal;
};

// Leaves `out.fraction` below 0, read as nothing traced, when nothing was:
// the render function was handed something that is not the world Trace was
// found in, or Trace returned before writing the trace (BRINK's does while
// the world has no portal areas, brink.exe 0x43169).
void CallTrace(const Discovery& d, std::uintptr_t world, ModelTrace& out, const Vec3& from, const Vec3& to) {
    out.fraction = -1.0f;
    std::memcpy(out.bytes, &out.fraction, sizeof out.fraction);
    if (d.worldVtable) {
        const std::uintptr_t vtable = *reinterpret_cast<const std::uintptr_t*>(world);
        if (vtable != d.worldVtable) {
            static std::atomic<bool> reported{false};
            if (!reported.exchange(true)) {
                log::Line("trace: the render function was handed an object with vtable 0x%llx, not idRenderWorldLocal's 0x%llx, so it is not traced: no lean is kept out of walls and the crosshair is not placed on what the aim meets",
                          static_cast<unsigned long long>(vtable), static_cast<unsigned long long>(d.worldVtable));
                feature::Off("lean-collision", "the render function was not handed the render world Trace was found in, so a lean can go through walls");
            }
            return;
        }
    }
    void* self = reinterpret_cast<void*>(world);
    if (d.traceStackBytes == 24) reinterpret_cast<Trace6Fn>(d.trace)(self, nullptr, out.bytes, &from, &to, 0.0f, 1, 1);
    else reinterpret_cast<Trace5Fn>(d.trace)(self, nullptr, out.bytes, &from, &to, 0.0f, 1);
    std::memcpy(&out.fraction, out.bytes, sizeof out.fraction);
    std::memcpy(&out.normal, out.bytes + d.traceNormal, sizeof out.normal);
}

Vec3 Along(const Vec3& from, const float* dir, float length) {
    return {from.x + dir[0] * length, from.y + dir[1] * length, from.z + dir[2] * length};
}
}  // namespace

AimPlace parts::AimNow() {
    std::lock_guard<std::mutex> lock(g_viewLock);
    return g_place;
}

AimPlace parts::AimNow(FrameView& view) {
    std::lock_guard<std::mutex> lock(g_viewLock);
    view = g_view;
    return g_place;
}

FrameView parts::ViewNow() {
    std::lock_guard<std::mutex> lock(g_viewLock);
    return g_view;
}

void parts::SetAim(const Discovery& d, double distanceCm, double cmPerUnit) {
    g_aim.d = &d;
    g_aim.distanceUnits = static_cast<float>(distanceCm / cmPerUnit);
}

const Discovery& parts::AimDiscovery() { return *g_aim.d; }

void parts::ArmAim() { g_aim.armed.store(true, std::memory_order_release); }

bool parts::AimArmed() { return g_aim.armed.load(std::memory_order_acquire); }

LeanTrace::LeanTrace(const Discovery& d, double radiusCm, double cmPerUnit) : d_(d), cmPerUnit_(cmPerUnit) {
    sweep_.cast = &LeanTrace::Cast;
    sweep_.cast_context = this;
    sweep_.settings.radius = static_cast<float>(radiusCm);
}

cam::LineHit LeanTrace::Cast(void* self, const math::Vec3& start, const math::Vec3& direction, float length) {
    const LeanTrace& t = *static_cast<const LeanTrace*>(self);
    cam::LineHit hit;
    if (!t.world_) return hit;
    const Vec3 from = idt::FromShared({start.x, start.y, start.z}, t.cmPerUnit_);
    const Vec3 to = idt::FromShared({start.x + direction.x * length, start.y + direction.y * length, start.z + direction.z * length},
                                    t.cmPerUnit_);
    ModelTrace out{};
    CallTrace(t.d_, t.world_, out, from, to);
    if (!(out.fraction >= 0.0f && out.fraction <= 1.0f)) return hit;
    hit.queried = true;
    hit.hit = out.fraction < 1.0f;
    hit.distance = out.fraction * length;
    const uht::Vec3 n = idt::ToShared(out.normal, 1.0);
    hit.normal = {static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z)};
    return hit;
}

void NoteView(const FrameView& v) {
    float aimX = 0, aimY = 0;
    bool shown = false;
    if (AimArmed()) {
        Vec3 target = Along(v.cleanEye, v.cleanAxis.Row(0), g_aim.distanceUnits);
        if (v.aimDepth > 0 && std::isfinite(v.aimDepth)) {
            target = Along(v.cleanEye, v.cleanAxis.Row(0), v.aimDepth);
        } else if (g_aim.d->trace && v.renderWorld) {
            ModelTrace out{};
            CallTrace(*g_aim.d, v.renderWorld, out, v.cleanEye, target);
            if (out.fraction >= 0.0f && out.fraction < 1.0f) target = Along(v.cleanEye, v.cleanAxis.Row(0), g_aim.distanceUnits * out.fraction);
        }
        shown = AimOnScreen(v, target, aimX, aimY);
    }
    {
        std::lock_guard<std::mutex> lock(g_viewLock);
        g_view = v;
        g_place = {aimX, aimY, shown, GetTickCount64()};
    }
#if defined(_WIN64)
    PlaceCanvasCrosshair(aimX, aimY, shown, PictureShape(v));
#endif
}

void NoteNoView() {
    std::lock_guard<std::mutex> lock(g_viewLock);
    g_view = FrameView{};
    g_place.shown = false;
}

}  // namespace uht::idtech::world
