// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "head_look.h"

#include <Windows.h>

#include <mutex>
#include <optional>

#include <cameraunlock/logging/file_log.h>

#include "head_turn.h"
#include "natives.h"
#include "view_hook.h"

namespace uht::rage::head {
namespace {

namespace log = cameraunlock::logging;

constexpr ULONGLONG kRenewEveryMs = 100;
// Each look lapses by itself unless renewed, so a look left by hooks that came
// out (the online guard) or by scripts that stopped calling the tick ends.
constexpr std::int64_t kLookLastsMs = 500;

std::uint64_t PlayerPed(const Natives& n) { return CallNoArgs(n.player) & 0xffffffff; }

}  // namespace

void Tick(const Natives& n, bool firstPerson) {
    static std::mutex busy;
    static bool looking = false;
    static ULONGLONG lastAsk = 0;
    const std::unique_lock lock(busy, std::try_to_lock);
    if (!lock.owns_lock()) return;
    const ULONGLONG now = GetTickCount64();
    const std::optional<Frame> f = view::LastFrame();
    const double turnDeg = f ? TurnDeg(f->clean, f->drawn) : 0.0;
    if (firstPerson || !f || !Fresh(*f, now) || turnDeg < HeadLookThresholdDeg(looking)) {
        if (looking) {
            Call(n.clear, {PlayerPed(n)});
            looking = false;
            log::Line("head: back to the game's own look");
        }
        return;
    }
    if (looking && now - lastAsk < kRenewEveryMs) return;
    if (!n.online.Online().empty()) return;
    lastAsk = now;
    float at[3];
    HeadLookPoint(*f, at);
    Call(n.look, {PlayerPed(n), FloatArg(at[0]), FloatArg(at[1]), FloatArg(at[2]), IntArg(kLookLastsMs), IntArg(n.flags),
                  IntArg(n.priority), IntArg(0)});
    if (!looking) log::Line("head: the player's head looks along the drawn view (turned %.1f deg)", turnDeg);
    looking = true;
}

}  // namespace uht::rage::head
