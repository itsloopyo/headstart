// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

namespace uht::bedrock::session {

// What the session gate makes of one poll, before it is confirmed.
enum class Reason { NotInWorld, PvpCombat, Allowed };

// The poll's reason once the profile's PvP rule is applied: with `pvpHolds`
// false (the profile's [game] anticheat = [], uht::profile::PvpGatesHold) a
// fight between players is let through, and every other reason stands, so
// being outside a world or still joining one holds the pose off either way.
constexpr Reason AfterPvpRule(Reason evaluated, bool pvpHolds) {
    return evaluated == Reason::PvpCombat && !pvpHolds ? Reason::Allowed : evaluated;
}

constexpr const char* kHeldNotInWorld = "not in a world";
constexpr const char* kHeldPvp = "PvP is on and other players are here";
constexpr const char* kHeldJoining = "the world is still joining";

// Consecutive polls that must agree before tracking is allowed to switch ON.
// Switching OFF is always immediate.
//
// This is asymmetric on purpose. It covers two different fail-open routes with
// the same mechanism:
//   * a level load, where the pointer chain resolves and unresolves as objects
//     appear, and the player list is briefly self-only because PlayerListPacket
//     has not arrived yet;
//   * a roster dip mid-fight, where an opponent leaves the tab list for a
//     moment because they went through a portal, respawned or relogged.
// Both look identical from here: a single poll saying "nobody else is around".
constexpr int kConfirmPolls = 5;

// The gate's state between polls. Leaving a world clears all of it at once,
// and so does a gap in the polls: nothing polls while no world is drawn, so a
// count left standing from the previous world would skip the confirmation
// delay, the only thing covering the join window, for every later world of the
// session.
class Confirmation {
public:
    struct Step {
        // Why the pose is held off, or "" when it applies.
        const char* held;
        // The gate's decision changed to this poll's reason, for the log.
        bool announce;
    };

    // `reason` is the poll's, after AfterPvpRule. `afterGap` says the polls
    // stopped for a while before this one.
    Step Next(Reason reason, bool afterGap = false) {
        if (afterGap) *this = Confirmation{};
        if (reason == Reason::NotInWorld) {
            // Includes every unreadable state, so this is also the reset for
            // leaving a world.
            *this = Confirmation{};
            return {kHeldNotInWorld, false};
        }
        if (reason != Reason::Allowed) {
            // Anything that is not a clean allow takes effect at once and
            // clears the confirmation run. Turning off is never delayed.
            confirmations_ = 0;
            return {kHeldPvp, Announce(reason)};
        }
        if (confirmations_ < kConfirmPolls) {
            ++confirmations_;
            return {kHeldJoining, false};
        }
        return {"", Announce(Reason::Allowed)};
    }

private:
    bool Announce(Reason reason) {
        if (reason == announced_) return false;
        announced_ = reason;
        return true;
    }

    Reason announced_ = Reason::NotInWorld;
    int confirmations_ = 0;
};

}  // namespace uht::bedrock::session
