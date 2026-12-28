// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <map>

#include "check.h"
#include "held_values.h"

// What the game had comes back as it was, whatever the game wrote while it was held, and what was off already is not touched.
void RunHeadsetEffectsTests() {
    std::map<int, int> game{{0, 1}, {1, 0}, {2, 2}};
    int config = 0;
    uht::re::HeldValues held;
    const auto frame = [&] {
        int written = 0;
        for (auto& [which, value] : game)
            if (held.Hold(&config, which, value, 0)) value = 0, ++written;
        return written;
    };
    CHECK(!held.Any());
    CHECK(frame() == 2 && held.Any());
    CHECK(frame() == 0);
    game[0] = 3;  // the game sets it again
    CHECK(frame() == 1 && game[0] == 0);
    int given = 0;
    const auto give = [&](void* of, int which, int value) {
        CHECK(of == &config);
        game[which] = value;
        ++given;
    };
    held.GiveBack(give);
    CHECK(given == 2 && game[0] == 1 && game[1] == 0 && game[2] == 2 && !held.Any());
    held.GiveBack(give);
    CHECK(given == 2);
}
