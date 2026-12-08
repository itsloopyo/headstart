// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "display_modes.h"

#include <Windows.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>

#include <cameraunlock/logging/file_log.h>

// Found by la-noire-headtracking (src/display_modes.cpp), whose game listed a
// 32:9 monitor's own resolution with it in.
namespace uht::bondi::display_modes {
namespace {

namespace log = ::cameraunlock::logging;

// The last of the filter's seven tests: width / height (a float at [esp+4])
// against 17:9, |diff| > 0.01 goes on to reject. The rejection,
// `xor al, al; add esp, 0Ch; ret`, is at kRejectOffset.
constexpr std::string_view kLastTestPattern =
    "F3 0F 5A 44 24 04 F2 0F 10 0D ?? ?? ?? ?? F2 0F 5C C8 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? "
    "E8 ?? ?? ?? ?? D9 05 ?? ?? ?? ?? ?? ?? ?? DF F1 ?? ?? 77 06 32 C0 83 C4 0C C3";
constexpr std::size_t kRatioOperand = 10;
constexpr std::size_t kToleranceOperand = 35;
constexpr std::size_t kRejectOffset = 48;
constexpr std::size_t kRejectSize = 6;

constexpr int kMaxShapes = 16;
float g_shapes[kMaxShapes];
int g_shapeCount = 0;
float g_tolerance = 0;

BOOL CALLBACK AddMonitorShape(HMONITOR monitor, HDC, LPRECT, LPARAM) {
    MONITORINFOEXW info = {};
    info.cbSize = sizeof(info);
    DEVMODEW mode = {};
    mode.dmSize = sizeof(mode);
    if (!GetMonitorInfoW(monitor, &info) || !EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode)) {
        log::Line("display: a monitor's mode could not be read (error %lu); its shape is not added", GetLastError());
        return TRUE;
    }
    if (g_shapeCount == kMaxShapes) {
        log::Line("display: more than %d monitors; %lux%lu is not added", kMaxShapes, mode.dmPelsWidth, mode.dmPelsHeight);
        return TRUE;
    }
    const float shape = float(mode.dmPelsWidth) / float(mode.dmPelsHeight);
    log::Line("display: monitor %lux%lu, aspect %.4f", mode.dmPelsWidth, mode.dmPelsHeight, shape);
    g_shapes[g_shapeCount++] = shape;
    return TRUE;
}

extern "C" bool __cdecl AcceptsMonitorShape(float shape) {
    for (int i = 0; i < g_shapeCount; ++i)
        if (std::fabs(g_shapes[i] - shape) <= g_tolerance) return true;
    return false;
}

// Runs in place of the filter's rejection, with the stack as the filter left
// it: the mode's width / height at [esp+4], 0Ch of locals to drop.
__declspec(naked) void RejectDetour() {
    __asm {
        push dword ptr [esp + 4]
        call AcceptsMonitorShape
        add esp, 4
        add esp, 0Ch
        ret
    }
}

}  // namespace

void Start(const scan::Image& image) {
    std::uint8_t* test = scan::Unique(image, "the display mode filter", kLastTestPattern);
    const std::uintptr_t ratioAt = scan::Address(test + kRatioOperand), toleranceAt = scan::Address(test + kToleranceOperand);
    if (!image.Holds(ratioAt, sizeof(double)) || !image.Holds(toleranceAt, sizeof(float)))
        throw std::runtime_error("the display mode filter's constants are outside LANoire.exe");
    double ratio;
    float tolerance;
    std::memcpy(&ratio, reinterpret_cast<const void*>(ratioAt), sizeof ratio);
    std::memcpy(&tolerance, reinterpret_cast<const void*>(toleranceAt), sizeof tolerance);
    if (std::fabs(ratio - 17.0 / 9.0) > 1e-6 || std::fabs(tolerance - 0.01f) > 1e-6f)
        throw std::runtime_error("the display mode filter compares " + std::to_string(ratio) + " within " + std::to_string(tolerance) +
                                 ", not 17:9 within 0.01");
    g_tolerance = tolerance;
    if (!EnumDisplayMonitors(nullptr, nullptr, AddMonitorShape, 0) || g_shapeCount == 0)
        throw std::runtime_error("no monitor's shape could be read (error " + std::to_string(GetLastError()) + ")");
    std::uint8_t* reject = test + kRejectOffset;
    std::uint8_t patch[kRejectSize] = {0xE9, 0, 0, 0, 0, 0x90};
    const auto rel = static_cast<std::int32_t>(reinterpret_cast<std::uintptr_t>(&RejectDetour) - reinterpret_cast<std::uintptr_t>(reject + 5));
    std::memcpy(patch + 1, &rel, 4);
    DWORD old;
    if (!VirtualProtect(reject, kRejectSize, PAGE_EXECUTE_READWRITE, &old))
        throw std::runtime_error("the display mode filter could not be unprotected (error " + std::to_string(GetLastError()) + ")");
    std::memcpy(reject, patch, kRejectSize);
    VirtualProtect(reject, kRejectSize, old, &old);
    FlushInstructionCache(GetCurrentProcess(), reject, kRejectSize);
    log::Line("display: the display mode filter at +%zx also takes the %d monitor shape(s) above",
              static_cast<std::size_t>(reinterpret_cast<std::uintptr_t>(reject) - image.base), g_shapeCount);
}

}  // namespace uht::bondi::display_modes
