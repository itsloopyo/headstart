// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "rw_entity_cull.h"

#include <cstddef>

#include <cameraunlock/logging/file_log.h>

#include "rw_hook.h"
#include "rw_live.h"

namespace uht::rw::entity_cull {
namespace {

namespace log = cameraunlock::logging;

// A bounding sphere is eight floats.
constexpr std::size_t kSphereRoom = 0x40;

using SetAnglesFn = void(__thiscall*)(void* volume, float acrossDeg, float upDeg, float farUnits);
using VolumeFn = void(__thiscall*)(void* volume);
using SetSphereFn = void(__thiscall*)(void* volume, void* sphere);
using SphereTestFn = int(__cdecl*)(const void* a, const void* b);
using BoxTestFn = int(__thiscall*)(void* volume, const void* size, const void* centre, const void* matrix, std::uint32_t* firstPlane);
using RenderFn = void(__cdecl*)(void* camera);

struct State {
    std::uintptr_t volume = 0, sphere = 0, farUnits = 0;
    std::size_t matrixField = 0, entitySphere = 0, entityFirstPlane = 0, entityFlags = 0, entityLastDrawn = 0;
    SetAnglesFn setAngles = nullptr;
    VolumeFn setCorners = nullptr, setPlanes = nullptr;
    SetSphereFn setSphere = nullptr;

    // The frustum of the view as it is drawn, and the matrix it points at.
    alignas(16) std::byte ours[profile::kCullVolumeRoom]{};
    alignas(16) std::byte oursSphere[kSphereRoom]{};
    Matrix matrix{};
    bool fitted = false;
    bool told = false;
    Verdicts verdicts;
};
State* g = nullptr;
SphereTestFn g_sphereTest = nullptr;
BoxTestFn g_boxTest = nullptr;
RenderFn g_render = nullptr;

int __cdecl SphereTest(const void* a, const void* b) {
    if (reinterpret_cast<std::uintptr_t>(a) != g->sphere || !g->fitted) return g_sphereTest(a, b);
    return g->verdicts.Sphere(reinterpret_cast<std::uintptr_t>(b) - g->entitySphere, g_sphereTest(a, b) != 0, g_sphereTest(g->oursSphere, b) != 0);
}

int __fastcall BoxTest(void* volume, void* /*edx*/, const void* size, const void* centre, const void* matrix, std::uint32_t* firstPlane) {
    if (reinterpret_cast<std::uintptr_t>(volume) != g->volume || !g->fitted) return g_boxTest(volume, size, centre, matrix, firstPlane);
    const std::uintptr_t entity = reinterpret_cast<std::uintptr_t>(firstPlane) - g->entityFirstPlane;
    const Verdicts::Box left = g->verdicts.Left(entity);
    // The game keeps the plane an object last failed against to try first; ours tries its own copy.
    std::uint32_t ourFirst = *firstPlane;
    const bool clean = left.testClean && g_boxTest(volume, size, centre, matrix, firstPlane) != 0;
    const bool drawn = !clean && left.testDrawn && g_boxTest(g->ours, size, centre, matrix, &ourFirst) != 0;
    return g->verdicts.BoxResult(entity, clean, drawn);
}

void __cdecl Render(void* camera) {
    g_render(camera);
    for (const std::uintptr_t entity : g->verdicts.OnlyDrawn())
        MarkNotDrawn(*reinterpret_cast<std::uint32_t*>(entity + g->entityFlags), *reinterpret_cast<std::int32_t*>(entity + g->entityLastDrawn));
    g->verdicts.Clear();
    g->fitted = false;
}

}  // namespace

void Start(const profile::EntityCull& cull) {
    g = new State();
    const auto at = [](const std::string& capture) { return live::Capture(capture).value(); };
    g->volume = at(cull.volume);
    g->sphere = at(cull.sphere);
    g->farUnits = at(cull.farDistance);
    g->matrixField = at(cull.matrix) - g->volume;
    g->entitySphere = at(cull.entitySphere);
    g->entityFirstPlane = at(cull.entityFirstPlane);
    g->entityFlags = at(cull.entityFlags);
    g->entityLastDrawn = at(cull.entityLastDrawn);
    g->setAngles = reinterpret_cast<SetAnglesFn>(at(cull.setAngles));
    g->setCorners = reinterpret_cast<VolumeFn>(at(cull.setCorners));
    g->setPlanes = reinterpret_cast<VolumeFn>(at(cull.setPlanes));
    g->setSphere = reinterpret_cast<SetSphereFn>(at(cull.setSphere));
    HookFunction(cull.render, reinterpret_cast<void*>(&Render), reinterpret_cast<void*&>(g_render));
    HookFunction(cull.boxTest, reinterpret_cast<void*>(&BoxTest), reinterpret_cast<void*&>(g_boxTest));
    HookFunction(cull.sphereTest, reinterpret_cast<void*>(&SphereTest), reinterpret_cast<void*&>(g_sphereTest));
    log::Line("culling: the game picks its objects against its frustum at %08zX or the drawn view's", g->volume);
}

void Fit(const Matrix& cameraToWorld, const V2& window) {
    if (!g) return;
    g->matrix = cameraToWorld;
    *reinterpret_cast<const Matrix**>(g->ours + g->matrixField) = &g->matrix;
    g->setAngles(g->ours, static_cast<float>(FullAngleDeg(window.x)), static_cast<float>(FullAngleDeg(window.y)),
                 *reinterpret_cast<const float*>(g->farUnits));
    g->setCorners(g->ours);
    g->setPlanes(g->ours);
    g->setSphere(g->ours, g->oursSphere);
    g->fitted = true;
    if (!g->told) {
        g->told = true;
        log::Line("culling: objects in the drawn view, %.1f by %.1f degrees, are drawn with it", FullAngleDeg(window.x), FullAngleDeg(window.y));
    }
}

void Idle() {
    if (g) g->fitted = false;
}

}  // namespace uht::rw::entity_cull
