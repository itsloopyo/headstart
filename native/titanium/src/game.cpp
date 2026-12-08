// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "game.h"

#include <Windows.h>

#include <cmath>
#include <cstring>

namespace uht::titanium::game {
namespace {

std::uintptr_t g_base = 0;

bool Finite(const float* v, int n) {
    for (int i = 0; i < n; ++i)
        if (!std::isfinite(v[i])) return false;
    return true;
}

}  // namespace

void Init(std::uintptr_t moduleBase) { g_base = moduleBase; }
std::uintptr_t At(std::uint32_t rva) { return g_base + rva; }

std::optional<CameraFields> ReadCamera(const found::Camera& c, std::uintptr_t camera) {
    if (Read<std::uintptr_t>(camera).value_or(0) != At(c.vtable)) return std::nullopt;
    float world[16], hfov = 0, nearPlane = 0, aspect = 0, tanAcross = 0, tanDown = 0;
    std::uint8_t ortho = 0;
    if (!cameraunlock::memory::SafeCopy(world, camera + c.world, sizeof world) || !cameraunlock::memory::SafeCopy(&hfov, camera + c.hfov, sizeof hfov) ||
        !cameraunlock::memory::SafeCopy(&nearPlane, camera + c.nearPlane, sizeof nearPlane) || !cameraunlock::memory::SafeCopy(&aspect, camera + c.aspect, sizeof aspect) ||
        !cameraunlock::memory::SafeCopy(&tanAcross, camera + c.tanAcross, sizeof tanAcross) || !cameraunlock::memory::SafeCopy(&tanDown, camera + c.tanDown, sizeof tanDown) ||
        !cameraunlock::memory::SafeCopy(&ortho, camera + c.ortho, sizeof ortho))
        return std::nullopt;
    if (!Finite(world, 16) || !std::isfinite(hfov) || !std::isfinite(nearPlane) || !std::isfinite(aspect) || !std::isfinite(tanAcross) ||
        !std::isfinite(tanDown))
        return std::nullopt;
    CameraFields f;
    f.ortho = ortho != 0;
    f.aspect = aspect;
    f.tanAcross = tanAcross;
    f.tanDown = tanDown;
    f.frame = FromWorld(world);
    if (FrameError(f.frame) > kMostSkew) return std::nullopt;
    f.hfovDeg = hfov * 180.0 / kPi;
    f.nearM = nearPlane;
    return f;
}

bool ReadMatrices(const found::Camera& c, std::uintptr_t camera, Matrices& out) {
    return cameraunlock::memory::SafeCopy(out.view, camera + c.view, sizeof out.view) && cameraunlock::memory::SafeCopy(out.world, camera + c.world, sizeof out.world);
}

void WriteMatrices(const found::Camera& c, std::uintptr_t camera, const Matrices& m) {
    std::memcpy(reinterpret_cast<void*>(camera + c.view), m.view, sizeof m.view);
    std::memcpy(reinterpret_cast<void*>(camera + c.world), m.world, sizeof m.world);
}

void WriteFrame(const found::Camera& c, std::uintptr_t camera, const Frame& f) {
    Matrices m;
    ToView(f, m.view);
    ToWorld(f, m.world);
    WriteMatrices(c, camera, m);
}

void WriteNear(const found::Camera& c, std::uintptr_t camera, float metres) {
    std::memcpy(reinterpret_cast<void*>(camera + c.nearPlane), &metres, sizeof metres);
}

bool ReadLens(const found::Camera& c, std::uintptr_t camera, Lens& out) { return cameraunlock::memory::SafeCopy(out.bytes, camera + c.hfov, c.view - c.hfov); }

void WriteLens(const found::Camera& c, std::uintptr_t camera, const Lens& lens) {
    std::memcpy(reinterpret_cast<void*>(camera + c.hfov), lens.bytes, c.view - c.hfov);
}

void SetFov(const found::Camera& c, std::uintptr_t camera, double hfovDeg) {
    using SetFovFn = void(__fastcall*)(std::uintptr_t self, void* edx, float radians);
    reinterpret_cast<SetFovFn>(At(c.setFov))(camera, nullptr, static_cast<float>(hfovDeg * kPi / 180.0));
}

bool LocalPlayerDead(const found::Player& p) {
    using LocalFn = std::uint32_t*(__cdecl*)(std::uint32_t* out);
    using TestFn = bool(__cdecl*)(std::uint32_t handle);
    std::uint32_t handle = 0xFFFF;
    reinterpret_cast<LocalFn>(At(p.local))(&handle);
    if ((handle & 0xFFFF) == 0xFFFF) return false;
    return reinterpret_cast<TestFn>(At(p.dead))(handle);
}

Player LocalPlayer(const found::Player& p, const char* joint) {
    using LocalFn = std::uint32_t*(__cdecl*)(std::uint32_t* out);
    using JointFn = float*(__cdecl*)(float* out, std::uint32_t handle, const char* joint);
    using TestFn = bool(__cdecl*)(std::uint32_t handle);
    std::uint32_t handle = 0xFFFF;
    reinterpret_cast<LocalFn>(At(p.local))(&handle);
    Player out;
    // A slot of 0xFFFF is no object; the functions below answer for none then too.
    out.exists = (handle & 0xFFFF) != 0xFFFF;
    if (!out.exists) return out;
    out.inVehicle = reinterpret_cast<TestFn>(At(p.inVehicle))(handle);
    out.dead = reinterpret_cast<TestFn>(At(p.dead))(handle);
    float at[3] = {}, none[3] = {};
    reinterpret_cast<JointFn>(At(p.joint))(at, handle, joint);
    reinterpret_cast<JointFn>(At(p.joint))(none, handle, "uht: no such joint");
    if (Finite(at, 3) && std::memcmp(at, none, sizeof at) != 0) out.joint = V3{at[0], at[1], at[2]};
    return out;
}

std::optional<std::uint32_t> CameraFlags(const found::CameraManager& m) {
    const std::uintptr_t manager = Read<std::uintptr_t>(At(m.global)).value_or(0);
    if (!manager) return std::nullopt;
    return Read<std::uint32_t>(manager + m.flags);
}

std::optional<Running> RunningStates(const found::GameStates& s) {
    const std::uintptr_t list = Read<std::uintptr_t>(At(s.running)).value_or(0);
    const std::uintptr_t table = Read<std::uintptr_t>(At(s.table)).value_or(0);
    if (!list || !table) return std::nullopt;
    const std::optional<std::uintptr_t> first = Read<std::uintptr_t>(list), last = Read<std::uintptr_t>(list + 4);
    if (!first || !last || *last < *first || *last - *first > Running::kMost * 4 || (*last - *first) % 4) return std::nullopt;
    Running r;
    r.count = (*last - *first) / 4;
    if (r.count == 0) return r;
    if (!cameraunlock::memory::SafeCopy(r.ids, *first, r.count * 4)) return std::nullopt;
    const std::uintptr_t top = Read<std::uintptr_t>(table + std::uintptr_t{r.ids[r.count - 1]} * s.stride).value_or(0);
    r.topVtable = Read<std::uintptr_t>(top).value_or(0);
    if (!r.topVtable) return std::nullopt;
    return r;
}

std::string ClassOf(std::uintptr_t vtable) {
    const std::uintptr_t locator = Read<std::uintptr_t>(vtable - 4).value_or(0);
    const std::uintptr_t type = locator ? Read<std::uintptr_t>(locator + 12).value_or(0) : 0;
    char name[96] = {};
    if (!type || !cameraunlock::memory::SafeCopy(name, type + 8, sizeof name - 1)) return "?";
    return name;
}

}  // namespace uht::titanium::game
