// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "hud.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/heap_search.h>

#include "discover.h"
#include "evolution_math.h"
#include "memscan.h"

namespace uht::evolution::hud {
namespace {

namespace log = ::cameraunlock::logging;

using SetNumberFn = void(__fastcall*)(std::uintptr_t self, void* edx, const char* path, double value);
using GetVariableFn = const char*(__fastcall*)(std::uintptr_t self, void* edx, const char* path);

constexpr DWORD kLookEveryMs = 1000;
constexpr DWORD kLookAtMostEveryMs = 8000;

// The HUD movie's root clips at the reticle's place: the spreading
// four-piece reticle, the demon arm and "denied" icons that replace it, the
// hit flash and the hub's reticle.
constexpr std::array<const char*, 5> kClips = {"Reticule", "ReticuleDemonArm", "ReticuleDenied", "ReticuleImpact", "ReticuleHub"};
// A clip only the HUD movie has, which tells its instance from the game's
// other movies: in rig run e7 (2026-11-24, Survive The Hit) it was the only
// one of the 3 to answer Reticule._x.
constexpr const char* kHudOnly = "Reticule._x";

struct Clip {
    std::string x, y;
    double homeX = 0, homeY = 0;
    double leftX = 0, leftY = 0;
};

struct Shared {
    // Whether the game thread has the HUD; the look waits while it has.
    std::atomic<bool> known{false};
    std::mutex mu;
    std::vector<std::uintptr_t> candidates;
    unsigned generation = 0;
};
Shared g_sharedState;
Shared* const g_shared = &g_sharedState;

// Game thread only.
std::uintptr_t g_hud = 0, g_player = 0;
std::vector<Clip> g_clips;
bool g_away = false;
unsigned g_tried = 0;
bool g_loggedNone = false;
bool g_loggedBadScale = false;

const found::Hud& H() { return *found::Get().hud; }

template <class T>
T Field(std::uintptr_t a) {
    return *reinterpret_cast<const T*>(a);
}

// The Flash instance at `a`, still one, with a player whose vtable and the
// two entries the backend's calls reach are the game's own: the player's
// pointer, else 0.
std::uintptr_t PlayerOf(std::uintptr_t a) {
    std::uint32_t vtable = 0, player = 0, playerVtable = 0;
    if (!memscan::Read(a, vtable) || vtable != H().flashVtable) return 0;
    if (!memscan::Read(a + H().player, player) || !player) return 0;
    if (!memscan::Read(player, playerVtable) || !H().rdata.Holds(playerVtable)) return 0;
    for (const std::int32_t slot : {H().playerSetNumber, H().playerGetVariable}) {
        const std::uintptr_t at = playerVtable + static_cast<std::uint32_t>(slot);
        if (!H().rdata.Holds(at) || !H().text.Holds(*reinterpret_cast<const std::uint32_t*>(at))) return 0;
    }
    return player;
}

bool Number(const char* text, double& out) {
    if (!text || !*text) return false;
    char* end = nullptr;
    out = std::strtod(text, &end);
    return end && !*end && std::isfinite(out);
}

bool Get(std::uintptr_t instance, const std::string& path, double& out) {
    return Number(reinterpret_cast<GetVariableFn>(H().getVariable)(instance, nullptr, path.c_str()), out);
}

void Set(const std::string& path, double value) { reinterpret_cast<SetNumberFn>(H().setNumber)(g_hud, nullptr, path.c_str(), value); }

void Forget(const char* why) {
    log::Line("hud: %s; the reticle is looked for again", why);
    g_hud = g_player = 0;
    g_clips.clear();
    g_away = false;
    g_shared->known = false;
}

// The HUD's instance among the latest look's, with where it keeps each clip.
void Identify() {
    std::vector<std::uintptr_t> candidates;
    {
        std::lock_guard<std::mutex> lock(g_shared->mu);
        if (g_shared->generation == g_tried) return;
        g_tried = g_shared->generation;
        candidates = g_shared->candidates;
    }
    for (const std::uintptr_t c : candidates) {
        const std::uintptr_t player = PlayerOf(c);
        double probe = 0;
        if (!player || !Get(c, kHudOnly, probe)) continue;
        std::vector<Clip> clips;
        std::string have;
        for (const char* name : kClips) {
            Clip clip{std::string(name) + "._x", std::string(name) + "._y"};
            if (!Get(c, clip.x, clip.homeX) || !Get(c, clip.y, clip.homeY)) continue;
            clip.leftX = clip.homeX;
            clip.leftY = clip.homeY;
            have += (have.empty() ? "" : ", ") + std::string(name) + " at (" + std::to_string(clip.homeX) + ", " + std::to_string(clip.homeY) + ")";
            clips.push_back(clip);
        }
        if (clips.empty()) continue;
        g_hud = c;
        g_player = player;
        g_clips = std::move(clips);
        g_loggedNone = false;
        g_shared->known = true;
        log::Line("hud: the HUD movie is the Flash instance %p (of %zu), set from thread %lu; its reticle clips: %s", reinterpret_cast<void*>(c),
                  candidates.size(), GetCurrentThreadId(), have.c_str());
        return;
    }
    if (!g_loggedNone) {
        g_loggedNone = true;
        log::Line("hud: none of the %zu Flash instances is the HUD movie yet", candidates.size());
    }
}

void Watch() {
    std::size_t logged = static_cast<std::size_t>(-1);
    std::size_t loggedUnread = 0;
    DWORD wait = kLookEveryMs;
    for (;;) {
        Sleep(wait);
        if (g_shared->known) {
            wait = kLookEveryMs;
            continue;
        }
        // Each look takes 16 to 156 ms (rig run d17's avatar looks), so a
        // session that never shows the HUD is looked through less and less often.
        wait = std::min<DWORD>(wait * 2, kLookAtMostEveryMs);
        std::vector<std::uintptr_t> found;
        const cameraunlock::memory::HeapSearch look = cameraunlock::memory::FindInPrivateMemory(H().flashVtable, [&](std::uintptr_t a) {
            if (PlayerOf(a)) found.push_back(a);
        });
        if (found.size() != logged) {
            log::Line("hud: %zu Flash instances with a player in memory (%zu dwords hold the class's vtable)", found.size(), look.matches);
            logged = found.size();
        }
        if (look.unread != loggedUnread && look.unread)
            log::Line("hud: QueryWorkingSetEx failed on %zu runs of pages (last error %lu), which were not looked in", look.unread, look.lastError);
        loggedUnread = look.unread;
        std::lock_guard<std::mutex> lock(g_shared->mu);
        g_shared->candidates = std::move(found);
        ++g_shared->generation;
    }
}

}  // namespace

void Start() {
    std::thread([] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        Watch();
    }).detach();
    log::Line("hud: looking for the HUD's Flash movie in the game's memory");
}

void Place(bool posed, double ndcX, double ndcY) {
    if (!found::Get().hud) return;
    // A Flash instance being destroyed has its vtable put back to its base
    // classes' before it is freed, so the vtable check sees it go.
    if (g_hud && PlayerOf(g_hud) != g_player) Forget("the HUD movie has gone");
    if (!g_hud) {
        if (posed) Identify();
        if (!g_hud) return;
    }
    if (!posed && !g_away) return;
    const int width = Field<int>(g_hud + H().width), height = Field<int>(g_hud + H().height);
    const float scaleX = Field<float>(g_hud + H().scaleX), scaleY = Field<float>(g_hud + H().scaleY);
    // Kept, not forgotten: looking for the HUD again would read the clips'
    // moved places as where the movie has them.
    if (width <= 0 || height <= 0 || !(scaleX > 0) || !(scaleY > 0) || !std::isfinite(scaleX) || !std::isfinite(scaleY)) {
        if (!g_loggedBadScale) log::Line("hud: the HUD movie's screen size or stage scale does not read as one; the reticle waits");
        g_loggedBadScale = true;
        return;
    }
    g_loggedBadScale = false;
    const StageOffset d = posed ? ToStage(ndcX, ndcY, width, height, scaleX, scaleY) : StageOffset{};
    for (Clip& clip : g_clips) {
        const double x = clip.homeX + d.x, y = clip.homeY + d.y;
        if (std::fabs(x - clip.leftX) > 0.01) Set(clip.x, clip.leftX = x);
        if (std::fabs(y - clip.leftY) > 0.01) Set(clip.y, clip.leftY = y);
    }
    g_away = posed;
}

}  // namespace uht::evolution::hud
