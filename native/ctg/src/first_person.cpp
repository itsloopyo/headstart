// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "first_person.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <stdexcept>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "eye_view.h"
#include "game.h"
#include "head_hide.h"

namespace uht::ctg::fp {
namespace {

namespace log = ::cameraunlock::logging;

using volition::V3;
using PlayerFn = std::uintptr_t(__fastcall*)(std::uint32_t slot);
using BoneFn = bool(__fastcall*)(std::int32_t* world, float* rows, std::uintptr_t entry, const char* name);
using AvatarFn = std::uintptr_t(__fastcall*)(std::uintptr_t object);
using WeaponReadyFn = void(__fastcall*)(std::uintptr_t avatar, bool ready, bool force);

enum class Read { Ok, NoPlayer, NoBone, Fault };

struct State {
    found::Player player;
    std::uint32_t blockPosition = 0;
    double scale = 0;
    profile::FirstPerson firstPerson;
    std::atomic<bool> on{false};
    uht::eye::EyeView eye;
    bool loggedBone = false;
    // The head bone as last read, for hiding the head pieces while the view is drawn near it, the swoop out included.
    V3 head{};
    bool haveHead = false;
    // The game's strafe (discover.h Strafe), held on while the frame is drawn from the eye. The game's own calls
    // are made to hold it too, so a weapon going down or its timer does not clear it; it is set and cleared from
    // the game's window thread, which runs the main loop, as the game's weapon events are.
    bool haveStrafe = false;
    found::Strafe strafe;
    WeaponReadyFn weaponReady = nullptr;
    DWORD mainThread = 0;
    std::atomic<bool> strafeWanted{false};
    bool strafeApplied = false;
    // The local player's avatar, the only one whose calls are held, and the last call the game made for it, which
    // is put back when first person lets go.
    std::atomic<std::uintptr_t> localAvatar{0};
    std::atomic<bool> gameReady{false}, gameForce{true};
    unsigned elsewhere = 0;
    bool saidElsewhere = false, saidHeld = false;
};
State* g = nullptr;

// Returns nothing: the game's callers overwrite rax straight after (SaintsRow.exe 1.6.1 DX11 +A89E2D, +A8B91E).
void __fastcall WeaponReady(std::uintptr_t avatar, bool ready, bool force) {
    if (avatar != g->localAvatar.load()) return g->weaponReady(avatar, ready, force);
    g->gameReady.store(ready);
    g->gameForce.store(force);
    if (g->strafeWanted.load()) g->weaponReady(avatar, true, true);
    else g->weaponReady(avatar, ready, force);
}

// The thread of the game's visible top-level window, or 0.
DWORD WindowThread() {
    struct Look {
        DWORD pid = GetCurrentProcessId();
        DWORD thread = 0;
    } look;
    EnumWindows(
        [](HWND w, LPARAM l) -> BOOL {
            auto* k = reinterpret_cast<Look*>(l);
            DWORD pid = 0;
            const DWORD thread = GetWindowThreadProcessId(w, &pid);
            if (pid != k->pid || !IsWindowVisible(w) || GetWindow(w, GW_OWNER)) return TRUE;
            k->thread = thread;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&look));
    return look.thread;
}

// The local player's entry. The player lookup reads through the local user record unchecked, so it is called only
// while the record holds one that reads; the entry it hands back is taken only when it reads too.
Read Entry(std::uintptr_t& entry) {
    const std::optional<std::uintptr_t> record = game::Read<std::uintptr_t>(game::At(g->player.record));
    if (!record) return Read::Fault;
    if (!*record) return Read::NoPlayer;
    if (!cameraunlock::memory::RangeReadable(*record, sizeof(std::uintptr_t))) return Read::Fault;
    entry = reinterpret_cast<PlayerFn>(game::At(g->player.player))(0);
    if (!entry) return Read::NoPlayer;
    return cameraunlock::memory::RangeReadable(entry, sizeof(std::uintptr_t)) ? Read::Ok : Read::Fault;
}

// Holds the game's strafe on the local player, or hands back the game's last call for it: before any, the strafe
// is cleared as the game's weapon timer does (force).
Read ApplyStrafe(bool on) {
    std::uintptr_t entry = 0;
    if (const Read r = Entry(entry); r != Read::Ok) return r;
    const std::uintptr_t avatar = reinterpret_cast<AvatarFn>(game::At(g->strafe.avatarOf))(entry);
    if (!avatar) return Read::NoPlayer;
    if (!cameraunlock::memory::RangeReadable(avatar, sizeof(std::uintptr_t))) return Read::Fault;
    g->localAvatar.store(avatar);
    if (on) g->weaponReady(avatar, true, true);
    else g->weaponReady(avatar, g->gameReady.load(), g->gameForce.load());
    return Read::Ok;
}

// The local player's head bone, in the camera block's fixed point, with the rows the game hands back beside it.
Read Bone(std::int32_t (&world)[3], float (&rows)[12]) {
    std::uintptr_t entry = 0;
    if (const Read r = Entry(entry); r != Read::Ok) return r;
    return reinterpret_cast<BoneFn>(game::At(g->player.bone))(world, rows, entry, reinterpret_cast<const char*>(game::At(g->player.headName)))
               ? Read::Ok
               : Read::NoBone;
}

// Where the head bone is in the render camera's floats, or why it is not read. The render camera's position is
// the block's fixed point less the floating origin, scaled (discover.h RenderCamera), so the head is that position
// moved by the head's fixed-point distance from the block's.
const char* ReadHead(const V3& position, V3& head) {
    std::int32_t world[3] = {};
    float rows[12] = {};
    switch (Bone(world, rows)) {
        case Read::Ok: break;
        case Read::NoPlayer: return "there is no local player";
        case Read::NoBone: return "the local player has no head bone";
        case Read::Fault: return "the local player's record or entry does not read";
    }
    const auto* block = reinterpret_cast<const std::int32_t*>(game::At(g->blockPosition));
    head = {position.x + static_cast<float>((static_cast<std::int64_t>(world[0]) - block[0]) * g->scale),
            position.y + static_cast<float>((static_cast<std::int64_t>(world[1]) - block[1]) * g->scale),
            position.z + static_cast<float>((static_cast<std::int64_t>(world[2]) - block[2]) * g->scale)};
    if (!g->loggedBone) {
        g->loggedBone = true;
        log::Line("first person: the head bone reads %d %d %d (the camera block %d %d %d), rows %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f | %.3f %.3f "
                  "%.3f %.3f",
                  world[0], world[1], world[2], block[0], block[1], block[2], rows[0], rows[1], rows[2], rows[3], rows[4], rows[5], rows[6], rows[7],
                  rows[8], rows[9], rows[10], rows[11]);
    }
    return nullptr;
}

using View = uht::flight::Flight::View;

View EyeView(const volition::Basis& clean, const V3& position, const std::string& held, Vec3& eye) {
    if (!held.empty()) {
        g->eye.Why(held.c_str());
        return View::Held;
    }
    if (!g->on.load()) {
        g->eye.Why("first person is off");
        return View::SwitchedOff;
    }
    V3 head;
    if (const char* why = ReadHead(position, head)) {
        g->eye.Why(why);
        return View::Held;
    }
    g->head = head;
    g->haveHead = true;
    const float away = volition::Length(position - head);
#ifdef UHT_DEV_INPUT
    {
        static std::uint64_t lastMs = 0;
        const std::uint64_t now = GetTickCount64();
        if (now - lastMs >= 500) {
            lastMs = now;
            log::Line("probe: camera at (%.2f %.2f %.2f) heading %.1f pitch %.1f; head at (%.2f %.2f %.2f), %.2f m from the camera", position.x,
                      position.y, position.z, std::atan2(clean.forward.x, clean.forward.z) * 57.29578,
                      std::asin(std::fmax(-1.0f, std::fmin(1.0f, clean.forward.y))) * 57.29578, head.x, head.y, head.z, away);
        }
    }
#endif
    if (away > uht::eye::kPlayersCameraM) {
        char why[160];
        std::snprintf(why, sizeof why, "the game's camera is %.1f m from the player's head, so it is not the one that follows the player", away);
        g->eye.WhyOnce("the game's camera is ", why);
        return View::Held;
    }
    g->eye.Why(nullptr);
    const V3 up{0, 1, 0};
    V3 ahead{clean.forward.x, 0, clean.forward.z};
    const float level = volition::Length(ahead);
    // Looking straight up or down, the camera's up row gives the way the view faces: looking down it tips
    // ahead, looking up it tips back.
    ahead = level > 0.05f ? ahead * (1.0f / level)
                          : V3{clean.up.x, 0, clean.up.z} * ((clean.forward.y > 0 ? -1.0f : 1.0f) / volition::Length(V3{clean.up.x, 0, clean.up.z}));
    const V3 right = volition::Cross(up, ahead);
    const auto& o = g->firstPerson.eyeOffsetM;
    eye = volition::ToSharedPoint(head + right * static_cast<float>(o[0]) + up * static_cast<float>(o[1]) + ahead * static_cast<float>(o[2]));
    return View::Drawn;
}

}  // namespace

void Install(const found::Player& player, const std::optional<found::Strafe>& strafe, const found::Found& found,
             const profile::FirstPerson& firstPerson) {
    // Whole before it is published and before its hook goes in, which reads it; a hook
    // that does not go in leaves first person not installed, so Frame is never asked.
    auto* const state = new State();
    state->player = player;
    state->blockPosition = found.camera.block + found::RenderCamera::kBlockPosition;
    state->scale = found.hud.scale;
    state->firstPerson = firstPerson;
    if (strafe) {
        state->mainThread = WindowThread();
        if (!state->mainThread) {
            log::Line("first person: the game has no visible window yet, so its strafe is not held; the character turns to where it moves");
        } else {
            state->strafe = *strafe;
            state->haveStrafe = true;
        }
    }
    g = state;
    if (!state->haveStrafe) return;
    try {
        cameraunlock::hooks::InstallHookOrThrow(game::At(strafe->weaponReady), &WeaponReady, &state->weaponReady, "update_weapon_ready");
    } catch (...) {
        g = nullptr;
        delete state;
        throw;
    }
    log::Line("first person: the game's strafe is to be held from its window thread %lu while the frame is drawn from the eye", state->mainThread);
}

bool Installed() { return g != nullptr; }

bool Frame(const volition::Basis& clean, const V3& position, double fov, const std::string& held, Vec3& location, Rot& rotation) {
    // Nearer the head bone than this, the frame would be drawn from inside the head, so its pieces are hidden.
    constexpr double kInsideHeadCm = 40;
    Vec3 eye{};
    const View view = EyeView(clean, position, held, eye);
    const bool fromEye = g->eye.Step(uht::NowMs(), view, eye, fov, location, rotation);
    if (head_hide::Installed()) {
        bool inside = false;
        if (fromEye && g->haveHead) {
            const Vec3 h = volition::ToSharedPoint(g->head);
            const double dx = location.x - h.x, dy = location.y - h.y, dz = location.z - h.z;
            inside = dx * dx + dy * dy + dz * dz < kInsideHeadCm * kInsideHeadCm;
        }
        head_hide::Set(inside, g->head);
    }
    if (g->haveStrafe) g->strafeWanted.store(fromEye);
    return fromEye;
}

void Release() {
    if (!g) return;
    g->haveStrafe = false;
    g->strafeWanted.store(false);
    head_hide::Set(false, {});
}

void HoldStrafe() {
    if (!g->haveStrafe) return;
    // How many kept cameras on other threads, with none on the window thread, before that is said.
    constexpr unsigned kElsewhere = 600;
    if (GetCurrentThreadId() != g->mainThread) {
        if (!g->saidHeld && !g->saidElsewhere && ++g->elsewhere >= kElsewhere) {
            g->saidElsewhere = true;
            log::Line("first person: the kept cameras are synced on thread %lu, not the window thread %lu, so the game's strafe is never set",
                      GetCurrentThreadId(), g->mainThread);
        }
        return;
    }
    const bool want = g->strafeWanted.load();
    if (want == g->strafeApplied) return;
    // With no player yet it is tried again the next frame.
    switch (ApplyStrafe(want)) {
        case Read::Ok:
            g->strafeApplied = want;
            g->saidHeld = true;
            log::Line(want ? "first person: the game's strafe is on, so the character faces the view"
                           : "first person: the game's strafe is back to the game's last call for the player");
            break;
        case Read::Fault:
            Release();
            log::Line("first person: the local player's record, entry or avatar does not read, so the game's strafe is not set; the character turns to where it moves");
            break;
        default: break;
    }
}

void Toggle() {
    if (!g) return;
    const bool on = !g->on.load();
    g->on.store(on);
    log::Line("first person: switched %s", on ? "on" : "off");
}

}  // namespace uht::ctg::fp
