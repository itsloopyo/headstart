// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "iv_dev.h"

#include <Windows.h>

#include <cstdio>
#include <fstream>
#include <optional>
#include <stdexcept>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "image_scan.h"
#include "iv_discovery.h"
#include "iv_game.h"

namespace uht::rage::iv::dev {
namespace {

namespace log = ::cameraunlock::logging;

using Update = void(__fastcall*)(void* self, void* edx);
using GiveWeapon = void(__fastcall*)(void* weapons, void* edx, int type, int ammo, int a, int b, int c);

struct State {
    std::wstring file;
    Update original = nullptr;
    GiveWeapon give = nullptr;
    std::uint32_t weapons = 0;
    std::uintptr_t playerPed = 0;
    unsigned long long lastLook = 0;
    bool toldThread = false;
};
State* g = nullptr;

void __fastcall Detour(void* self, void* edx) {
    if (!g->toldThread) {
        g->toldThread = true;
        log::Line("dev: the HUD's crosshair update runs on thread %lu", GetCurrentThreadId());
    }
    const unsigned long long now = GetTickCount64();
    if (!g->file.empty() && now - g->lastLook >= 500) {
        g->lastLook = now;
        void* ped = PlayerPed(g->playerPed);
        FILE* f = ped ? _wfopen(g->file.c_str(), L"r") : nullptr;
        if (f) {
            int type = 0, ammo = 0;
            const int read = std::fscanf(f, "%d %d", &type, &ammo);
            std::fclose(f);
            if (read == 2) {
                g->give(static_cast<std::uint8_t*>(ped) + g->weapons, nullptr, type, ammo, 1, 0, 1);
                log::Line("dev: gave the player weapon type %d with %d rounds", type, ammo);
            } else {
                log::Line("dev: %ls holds no \"<type> <ammo>\"; nothing given", g->file.c_str());
            }
            const std::wstring done = g->file + L".done";
            DeleteFileW(done.c_str());
            if (!MoveFileW(g->file.c_str(), done.c_str())) {
                log::Line("dev: %ls could not be renamed (error %lu); no more weapons are given", g->file.c_str(),
                          GetLastError());
                g->file.clear();
            }
        }
    }
    g->original(self, edx);
}

struct Watched {
    std::vector<std::pair<std::string, std::uintptr_t>> natives;
    std::vector<std::optional<std::uint32_t>> last;
    NativeReader read = nullptr;
    unsigned long long at = 0;
};
Watched* g_watch = nullptr;

}  // namespace

std::vector<std::string> WatchedNames(const std::wstring& dir) {
    std::vector<std::string> names;
    std::ifstream f(dir + L"\\CameraUnlockWatch.txt");
    for (std::string line; std::getline(f, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.empty()) names.push_back(line);
    }
    return names;
}

void Watch(std::vector<std::pair<std::string, std::uintptr_t>> natives, NativeReader read) {
    g_watch = new Watched{std::move(natives), {}, read, 0};
    g_watch->last.assign(g_watch->natives.size(), std::nullopt);
    log::Line("dev: watching %zu natives from the game's frame", g_watch->natives.size());
}

void WatchTick() {
    if (!g_watch) return;
    const unsigned long long now = GetTickCount64();
    if (now - g_watch->at < 250) return;
    g_watch->at = now;
    for (std::size_t i = 0; i < g_watch->natives.size(); ++i) {
        const std::uint32_t v = g_watch->read(g_watch->natives[i].second);
        if (v == g_watch->last[i]) continue;
        g_watch->last[i] = v;
        log::Line("dev: %s reads %u (thread %lu)", g_watch->natives[i].first.c_str(), v, GetCurrentThreadId());
    }
}

void StartGiveWeapon(const std::wstring& dir, const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                     std::uintptr_t hud, std::uintptr_t playerPed) {
    std::string why;
    const auto vtable = FindVtable(image, size, base, "CGiveWeaponEvent", why);
    if (!vtable) throw std::runtime_error("dev: " + why);
    // The event's handler (slot 7) gives a ped the weapon: push 1; push 0; push 1;
    // push ammo; push type; lea ecx, [ped + weapons]; call give.
    const std::uintptr_t handler = U32(image + (*vtable - base) + 7 * 4);
    std::uintptr_t give = 0;
    std::uint32_t weapons = 0;
    for (std::size_t i = handler - base; i < handler - base + 0x300 && i + 16 <= size; ++i) {
        const std::uint8_t* p = image + i;
        if (p[0] == 0x6A && p[1] == 0x01 && p[2] == 0x6A && p[3] == 0x00 && p[4] == 0x6A && p[5] == 0x01 && p[6] == 0x50 &&
            p[7] == 0x51 && p[8] == 0x8D && p[9] == 0x8F && p[14] == 0xE8) {
            weapons = U32(p + 10);
            give = base + i + 19 + static_cast<std::uintptr_t>(Rel32(p + 15));
            break;
        }
    }
    if (!give) throw std::runtime_error("dev: CGiveWeaponEvent's handler gives no weapon in the shape expected");
    // The HUD's crosshair update takes nothing and leaves through plain rets
    // (1.2.0.59: RVA 0x1c8941, 0x1ca1f7 and on), so the detour passes nothing on.
    g = new State();
    g->file = dir + L"\\CameraUnlockGiveWeapon.txt";
    g->give = reinterpret_cast<GiveWeapon>(give);
    g->weapons = weapons;
    g->playerPed = playerPed;
    cameraunlock::hooks::InstallHookOrThrow(hud, reinterpret_cast<void*>(&Detour), reinterpret_cast<void**>(&g->original), "the HUD's crosshair update (dev)");
    log::Line("dev: weapons through %ls (give at RVA 0x%x, the ped's weapons at +0x%x, HUD update at RVA 0x%x)",
              g->file.c_str(), static_cast<unsigned>(give - base), weapons, static_cast<unsigned>(hud - base));
}

}  // namespace uht::rage::iv::dev
