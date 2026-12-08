// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The session gate's confirmation of its polls: off at once, on only after
// kConfirmPolls allows in a row, and the log told only when the decision
// changes.

#include <cstdio>
#include <functional>
#include <exception>
#include <cstring>
#include <iostream>

#include "session_reason.h"

namespace {

using namespace uht::bedrock::session;

int g_checks = 0;
int g_failures = 0;

void Check(bool condition, const char* name) {
    ++g_checks;
    if (condition) {
        std::cout << "  ok:   " << name << "\n";
    } else {
        std::cout << "  FAIL: " << name << "\n";
        ++g_failures;
    }
}

bool Is(const Confirmation::Step& step, const char* held, bool announce) {
    return std::strcmp(step.held, held) == 0 && step.announce == announce;
}

// Allows until the gate opens; true when every poll before the last held it
// as joining and the last let it through.
bool OpensAfterConfirming(Confirmation& gate, bool announced) {
    bool joining = true;
    for (int i = 0; i < kConfirmPolls; ++i) joining = joining && Is(gate.Next(Reason::Allowed), kHeldJoining, false);
    return joining && Is(gate.Next(Reason::Allowed), "", announced);
}

void TestConfirmation() {
    Confirmation gate;
    Check(OpensAfterConfirming(gate, true), "a new world is held as joining for five polls, then allowed and announced");
    Check(Is(gate.Next(Reason::Allowed), "", false), "staying allowed is not announced again");

    Check(Is(gate.Next(Reason::PvpCombat), kHeldPvp, true), "PvP with others holds at once and is announced");
    Check(Is(gate.Next(Reason::PvpCombat), kHeldPvp, false), "staying in PvP is not announced again");
    Check(OpensAfterConfirming(gate, true), "after PvP the allow is confirmed again before it is announced");

    Check(Is(gate.Next(Reason::NotInWorld), kHeldNotInWorld, false), "leaving the world holds, unannounced");
    Check(OpensAfterConfirming(gate, true), "the next world is confirmed and announced afresh");

    Confirmation partial;
    for (int i = 0; i < kConfirmPolls - 2; ++i) partial.Next(Reason::Allowed);
    partial.Next(Reason::NotInWorld);
    Check(OpensAfterConfirming(partial, true), "allows counted before leaving a world do not carry into the next");

    Confirmation dip;
    for (int i = 0; i < kConfirmPolls - 1; ++i) dip.Next(Reason::Allowed);
    Check(Is(dip.Next(Reason::PvpCombat), kHeldPvp, true), "a fight during the join window holds at once");
    Check(OpensAfterConfirming(dip, true), "and the confirmation starts over after it");

    Confirmation gap;
    Check(OpensAfterConfirming(gap, true), "a world is confirmed");
    bool joining = Is(gap.Next(Reason::Allowed, true), kHeldJoining, false);
    for (int i = 1; i < kConfirmPolls; ++i) joining = joining && Is(gap.Next(Reason::Allowed), kHeldJoining, false);
    Check(joining, "an allow after the polls stopped is held as joining for five polls, with no poll outside a world between");
    Check(Is(gap.Next(Reason::Allowed), "", true), "then allowed and announced afresh");

    Confirmation fought;
    fought.Next(Reason::PvpCombat);
    Check(Is(fought.Next(Reason::PvpCombat, true), kHeldPvp, true), "a fight after the polls stopped holds at once and is announced again");

    Confirmation fight;
    Check(Is(fight.Next(Reason::PvpCombat), kHeldPvp, true), "a fight on the first poll is announced");
    fight.Next(Reason::NotInWorld);
    Check(Is(fight.Next(Reason::PvpCombat), kHeldPvp, true), "and announced again after leaving the world");
}

void TestPvpRuleFeedsConfirmation() {
    Confirmation gate;
    for (int i = 0; i < kConfirmPolls; ++i) gate.Next(AfterPvpRule(Reason::PvpCombat, false));
    Check(Is(gate.Next(AfterPvpRule(Reason::PvpCombat, false)), "", true),
          "with no anti-cheat a fight is confirmed like any allow");
}

}  // namespace

// A test that throws counts as one check that failed, and the run goes on to the next.
void Run(const char* name, const std::function<void()>& test) {
    try {
        test();
    } catch (const std::exception& e) {
        ++g_checks;
        ++g_failures;
        std::printf("FAIL %s threw: %s\n", name, e.what());
    }
}

int main() {
    Run("TestConfirmation", [] { TestConfirmation(); });
    Run("TestPvpRuleFeedsConfirmation", [] { TestPvpRuleFeedsConfirmation(); });
    std::cout << "session: " << g_checks - g_failures << " of " << g_checks << " checks passed\n";
    return g_failures == 0 ? 0 : 1;
}
