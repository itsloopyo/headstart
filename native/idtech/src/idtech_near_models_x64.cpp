// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "idtech_near_models_x64.h"

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <optional>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "id_frame.h"
#include "idtech_discovery.h"
#include "idtech_kept_views.h"
#include "idtech_types.h"
#include "idtech_world.h"
#include <cameraunlock/memory/process_memory.h>

namespace uht::idtech::near_models {
namespace {

namespace log = ::cameraunlock::logging;
using idt::Vec3;

const cameraunlock::memory::ProcessMemory g_mem;

// out matrix, the renderer's entity, idRenderView, then a float and three
// stack arguments, forwarded as they came.
using BuildFn = std::uintptr_t(__fastcall*)(void*, std::uint8_t*, std::uint8_t*, float, std::uintptr_t, std::uintptr_t, std::uintptr_t);
void* g_builder = nullptr;
std::int32_t g_flagsAt = 0, g_matrixAt = 0, g_copyAt = 0, g_originAt = 0;
std::uint8_t g_worldGui = 0, g_firstPerson = 0;
float g_hudUnits = 0;
std::atomic<bool> g_movedOne{false};
// The builder reads the entity no further than the end of its placement,
// writes none of it, and hands its callees pointers into the copied part only
// (the parms' origin and scale, the placement), which they read without
// keeping (DOOMx64vk.exe 0x1ade630 and its callees 0x2c3f70, 0x2c5840,
// 0xdaa2b0; DOOMx64.exe 0x1af88a0 the same), so the copy ends there and the
// buffer is free once the call returns. A new game's builder is read for the
// same before its profile sets placed_in_world.
constexpr std::size_t kMaxEntity = 0x2000;
alignas(16) thread_local std::uint8_t t_moved[kMaxEntity];

std::uintptr_t __fastcall BuildDetour(void* out, std::uint8_t* entity, std::uint8_t* view, float a4, std::uintptr_t a5, std::uintptr_t a6,
                                      std::uintptr_t a7) {
    const auto original = reinterpret_cast<BuildFn>(g_builder);
    const std::uint8_t flags = entity[g_flagsAt];
    if (!view || !(flags & (g_worldGui | g_firstPerson))) return original(out, entity, view, a4, a5, a6, a7);
    const std::uintptr_t copy = reinterpret_cast<std::uintptr_t>(view) + static_cast<std::uintptr_t>(g_copyAt);
    const std::optional<kept_views::Kept> kept = kept_views::KeptOf(copy);
    // Only while the renderer's copy holds the eye written into it this frame.
    if (!kept || std::memcmp(reinterpret_cast<const void*>(copy + static_cast<std::uintptr_t>(g_originAt)), &kept->writtenEye, sizeof(Vec3)) != 0)
        return original(out, entity, view, a4, a5, a6, a7);
    const kept_views::Kept& k = *kept;
    const Vec3 lean{k.writtenEye.x - k.cleanEye.x, k.writtenEye.y - k.cleanEye.y, k.writtenEye.z - k.cleanEye.z};
    if (lean.x == 0 && lean.y == 0 && lean.z == 0) return original(out, entity, view, a4, a5, a6, a7);
    const float* m = reinterpret_cast<const float*>(entity + g_matrixAt);
    const Vec3 at{m[3], m[7], m[11]};
    if (!(flags & g_firstPerson)) {
        const float dx = at.x - k.cleanEye.x, dy = at.y - k.cleanEye.y, dz = at.z - k.cleanEye.z;
        if (dx * dx + dy * dy + dz * dz > g_hudUnits * g_hudUnits) return original(out, entity, view, a4, a5, a6, a7);
    }
    const Vec3 shift = world::NearModelShift(at, k.cleanEye, k.cleanAxis.Row(0), lean, k.aimDepth);
    std::memcpy(t_moved, entity, static_cast<std::size_t>(g_matrixAt) + 64);
    float* moved = reinterpret_cast<float*>(t_moved + g_matrixAt);
    moved[3] += shift.x;
    moved[7] += shift.y;
    moved[11] += shift.z;
    if (std::fabs(shift.x) + std::fabs(shift.y) + std::fabs(shift.z) > 0.1f && !g_movedOne.exchange(true))
        log::Line("hud: a %s model moved %.2f %.2f %.2f units with the lean, the aim's end %.0f units ahead", flags & g_firstPerson ? "first-person" : "world GUI",
                  shift.x, shift.y, shift.z, k.aimDepth);
    return original(out, t_moved, view, a4, a5, a6, a7);
}

}  // namespace

std::string Install(const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, double cmPerUnit, std::int32_t viewOrigin, const std::string& aimText) {
    const idt::TypeInfo* types = Types(map);
    const idt::ClassInfo* parms = types->Class("idRenderModelParms");
    const idt::Field* viewMatrix = types->FindField("idRenderView", "viewMatrix");
    const idt::Field* projection = types->FindField("idRenderView", "projectionMatrix");
    const idt::Field* r = types->FindField("idRenderView", "r");
    if (!parms || !viewMatrix || !projection || !r)
        return "the type tables name no idRenderModelParms, or no idRenderView viewMatrix, projectionMatrix and r";
    const std::optional<idt::Bit> identity = BitfieldBool(*parms, "mvpIsIdentity");
    const std::optional<idt::Bit> gui = BitfieldBool(*parms, "mvpIsWorldGui");
    const std::optional<idt::Bit> firstPerson = BitfieldBool(*parms, "firstPerson");
    const std::optional<idt::Bit> viewOriented = BitfieldBool(*parms, "viewOriented");
    if (!identity || !gui || !firstPerson || !viewOriented)
        return "the type tables do not give idRenderModelParms' mvpIsIdentity, mvpIsWorldGui, firstPerson and viewOriented as one-bit bools";
    if (firstPerson->byte != identity->byte) return "idRenderModelParms.firstPerson is not in the byte of mvpIsIdentity";
    const ModelMatrixBuilder b = FindModelMatrixBuilder(g_mem, map, code, {viewMatrix->offset, projection->offset, *identity, *gui, *viewOriented});
    if (!b.entry) return b.why;
    if (static_cast<std::size_t>(b.matrix) + 64 > kMaxEntity)
        return "the renderer's entity keeps its placement at +0x" + std::to_string(b.matrix) + ", past the copy the backend makes";
    g_flagsAt = b.parms + identity->byte;
    g_worldGui = gui->mask;
    g_firstPerson = firstPerson->mask;
    g_matrixAt = b.matrix;
    g_copyAt = r->offset;
    g_originAt = viewOrigin;
    // DOOM's HUD and crosshair panels are world GUI models 15 to 23 cm from
    // the eye (6 to 9 units, b-idtech 2026-11-07); a GUI screen in a level is
    // further than this unless the player walks into it.
    g_hudUnits = static_cast<float>(30.0 / cmPerUnit);
    auto& hooks = cameraunlock::hooks::HookManager::Instance();
    void* target = reinterpret_cast<void*>(b.entry);
    auto status = hooks.CreateHook(target, reinterpret_cast<void*>(&BuildDetour), &g_builder);
    if (status == cameraunlock::hooks::HookStatus::Ok) status = hooks.EnableHook(target);
    if (status != cameraunlock::hooks::HookStatus::Ok)
        return std::string("the model matrix builder would not hook: ") + cameraunlock::hooks::HookStatusToString(status);
    log::Line("hud: hooked the model matrix builder at +0x%llx (the entity's idRenderModelParms +0x%x, placement +0x%x); first-person models, and world GUI models within %.0f units of the eye, move with a lean against %s (with the whole lean while it does not read)",
              static_cast<unsigned long long>(b.entry - map.base), b.parms, b.matrix, g_hudUnits, aimText.c_str());
    return {};
}

}  // namespace uht::idtech::near_models
