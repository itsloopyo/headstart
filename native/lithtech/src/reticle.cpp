// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "reticle.h"

#include <Windows.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "feature_log.h"
#include "game_object.h"

namespace uht::lithtech::reticle {
namespace {

namespace log = ::cameraunlock::logging;

constexpr std::uintptr_t kObjectScanBytes = 0x400;

// Published once by the finder thread, read by the game thread.
std::atomic<const Located*> g_item{nullptr};

std::uintptr_t g_centre = 0;  // offset on the item, 0 while not known
bool g_wrote = false;
float g_written[2] = {}, g_pristine[2] = {};
bool g_centreMissing = false;

void CentreMissing(const float pristine[2]) {
    g_centreMissing = true;
    char why[128];
    std::snprintf(why, sizeof why, "no single centre (%.1f, %.1f) was found on the crosshair item", pristine[0], pristine[1]);
    hold::Missing("crosshair", why);
}

void CentreFound(const float pristine[2]) {
    g_centreMissing = false;
    log::Line("reticle: centre (%.1f, %.1f) at +0x%X on the item", pristine[0], pristine[1], static_cast<unsigned>(g_centre));
    hold::Ready("crosshair");
}

std::uintptr_t LiveObject() {
    const Located* item = g_item.load(std::memory_order_acquire);
    return item ? item->Live() : 0;
}

bool ReadPair(std::uintptr_t at, float pair[2]) { return Read(at, pair, 8); }
bool WritePair(std::uintptr_t at, const float pair[2]) {
    SIZE_T done = 0;
    return WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(at), pair, 8, &done) && done == 8;
}
bool Same(const float a[2], const float b[2]) { return a[0] == b[0] && a[1] == b[1]; }

std::uintptr_t FindCentre(std::uintptr_t object, const float centre[2]) {
    std::uintptr_t found = 0;
    for (std::uintptr_t offset = 4; offset + 8 <= kObjectScanBytes; offset += 4) {
        float pair[2];
        if (!ReadPair(object + offset, pair)) break;
        if (!Same(pair, centre)) continue;
        if (found) return 0;
        found = offset;
    }
    return found;
}

}  // namespace

void Install(const std::vector<Module>& gameModules, const std::string& className) {
    hold::Require("crosshair");
    std::thread([gameModules, className] {
        for (int pass = 0;; ++pass) {
            if (pass == 1) log::Line("reticle: no %s object yet; looking again every 2 s", className.c_str());
            if (std::optional<Located> found = Locate(gameModules, className)) {
                log::Line("reticle: %s (vtable 0x%08X in %s) reached %s 0x%08X", className.c_str(), static_cast<unsigned>(found->vtable),
                          found->module.c_str(), found->slot ? "through the pointer at" : "as the static at",
                          static_cast<unsigned>(found->slot ? found->slot : found->object));
                g_item.store(new Located(std::move(*found)), std::memory_order_release);
                hold::Installed("crosshair");
                return;
            }
            // The HUD is built when the game first reaches it.
            std::this_thread::sleep_for(std::chrono::seconds(2));
        }
    }).detach();
    log::Line("reticle: looking for the game's %s item", className.c_str());
}

void Place(float x, float y, std::uint32_t width, std::uint32_t height) {
    const std::uintptr_t object = LiveObject();
    if (!object) return;
    const float pristine[2] = {static_cast<float>(width - 1) / 2.0f, static_cast<float>(height - 1) / 2.0f};
    float current[2];
    const bool known = g_centre && ReadPair(object + g_centre, current) &&
                       (Same(current, pristine) || (g_wrote && Same(current, g_written)));
    if (!known) {
        // First use, or the game rewrote the centre for a new screen size.
        g_wrote = false;
        g_centre = FindCentre(object, pristine);
        if (!g_centre) {
            if (!g_centreMissing) CentreMissing(pristine);
            return;
        }
        CentreFound(pristine);
    }
    const float target[2] = {x, y};
    if (!WritePair(object + g_centre, target)) return;
    g_wrote = true;
    g_written[0] = x, g_written[1] = y;
    g_pristine[0] = pristine[0], g_pristine[1] = pristine[1];
}

void FindCentreAgain(std::uint32_t width, std::uint32_t height) {
    if (!g_centreMissing) return;
    const std::uintptr_t object = LiveObject();
    if (!object) return;
    const float pristine[2] = {static_cast<float>(width - 1) / 2.0f, static_cast<float>(height - 1) / 2.0f};
    g_centre = FindCentre(object, pristine);
    if (g_centre) CentreFound(pristine);
}

void Restore() {
    if (!g_wrote) return;
    g_wrote = false;
    const std::uintptr_t object = LiveObject();
    float current[2];
    if (!object || !ReadPair(object + g_centre, current) || !Same(current, g_written)) return;
    WritePair(object + g_centre, g_pristine);
}

}  // namespace uht::lithtech::reticle
