// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dev_shots.h"

#include <Windows.h>
#include <intrin.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <optional>
#include <stdexcept>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "method.h"
#include "view_hook.h"
#include "view_setup.h"

namespace uht::source {
namespace {

using TraceRay = void(__fastcall*)(UHT_THIS_TYPES, const std::uint8_t* ray, unsigned mask, void* filter, std::uint8_t* trace);
TraceRay g_original = nullptr;
std::uint32_t g_isRay = 0, g_stride = 0, g_fraction = 0;

struct Line {
    std::uintptr_t caller = 0;
    unsigned mask = 0;
    Vec3 to;
};
std::mutex g_guard;
std::array<Line, 16> g_said{};
std::size_t g_next = 0;

double Apart(const Vec3& a, const Vec3& b) { return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z)); }

constexpr Vec3 ShotEnd(const Vec3& from, const float (&delta)[3], double fraction) {
    return {from.x + delta[0] * fraction, from.y + delta[1] * fraction, from.z + delta[2] * fraction};
}

constexpr auto shot = ShotEnd({-1, -1, -1}, {3, 3, 3}, 1.0f / 3);
static_assert(shot.x > 0 && shot.y > 0 && shot.z > 0);

void Look(std::uintptr_t caller, const std::uint8_t* ray, unsigned mask, const std::uint8_t* trace) {
    const std::optional<FrameViews>& f = LastFrame();
    if (!f || !ray[g_isRay]) return;
    float start[3], delta[3], fraction;
    std::memcpy(start, ray, sizeof(start)), std::memcpy(delta, ray + g_stride, sizeof(delta)), std::memcpy(&fraction, trace + g_fraction, sizeof(fraction));
    const Vec3 from{start[0], start[1], start[2]};
    const double length = std::sqrt(double{delta[0]} * delta[0] + double{delta[1]} * delta[1] + double{delta[2]} * delta[2]);
    const Vec3 aim = Forward(f->cleanAngles);
    // Within about ten degrees of the aim.
    if (length < 1000 || Apart(from, f->cleanOrigin) > 8 || (delta[0] * aim.x + delta[1] * aim.y + delta[2] * aim.z) / length < 0.985) return;
    const Vec3 to = ShotEnd(from, delta, fraction);
    std::lock_guard lock(g_guard);
    for (const Line& l : g_said)
        if (l.caller == caller && l.mask == mask && Apart(l.to, to) < 0.01) return;
    g_said[g_next++ % g_said.size()] = {caller, mask, to};
    double x = -1, y = -1;
    Project(to, f->posedOrigin, f->posedAngles, f->fov, f->width, f->height, x, y);
    constexpr double kDegrees = 57.29577951308232;
    cameraunlock::logging::Line(
        "dev: a line by server.dll+0x%x, mask 0x%x, launched at %.3f %.3f %.3f towards %.4f %.4f, ended at %.3f %.3f %.3f after %.2f; the clean eye %.3f %.3f "
        "%.3f, the clean aim %.4f %.4f; the head at %.3f %.3f %.3f, %.4f %.4f %.4f; on the view at %.2f %.2f of %d x %d, FOV %.3f%s",
        static_cast<unsigned>(caller), mask, from.x, from.y, from.z, -std::asin(delta[2] / length) * kDegrees, std::atan2(delta[1], delta[0]) * kDegrees, to.x, to.y, to.z,
        length * fraction, f->cleanOrigin.x, f->cleanOrigin.y, f->cleanOrigin.z, f->cleanAngles.pitch, f->cleanAngles.yaw, f->posedOrigin.x, f->posedOrigin.y,
        f->posedOrigin.z, f->posedAngles.pitch, f->posedAngles.yaw, f->posedAngles.roll, x, y, f->width, f->height, f->fov, f->inside ? ", in the headset" : "");
}

void __fastcall Detour(UHT_THIS, const std::uint8_t* ray, unsigned mask, void* filter, std::uint8_t* trace) {
    const auto back = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    g_original(UHT_PASS, ray, mask, filter, trace);
    HMODULE from = nullptr;
    static std::atomic<HMODULE> server{nullptr};
    if (!server) server = GetModuleHandleW(L"server.dll");
    if (!server || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(back), &from) ||
        from != server)
        return;
    Look(back - reinterpret_cast<std::uintptr_t>(from), ray, mask, trace);
}

}  // namespace

void LogShotsIfAsked(const std::wstring& dir, const EngineTrace& trace) {
    if (GetFileAttributesW((dir + L"\\HeadStartShots.txt").c_str()) == INVALID_FILE_ATTRIBUTES) return;
    if (!trace.Usable()) throw std::runtime_error("the game's shots were asked for, and the engine's trace is not usable: " + trace.Unusable());
    g_isRay = trace.RayFlags(), g_stride = trace.VectorStride(), g_fraction = trace.TraceFraction();
    cameraunlock::hooks::InstallHookOrThrow(trace.TraceRay(), &Detour, &g_original, "TraceRay");
    cameraunlock::logging::Line("dev: the lines the game's server traces along the aim are logged");
}

}  // namespace uht::source
