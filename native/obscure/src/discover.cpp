// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <exception>
#include <utility>

#include "discover_match.h"

namespace uht::obscure::found {

using code::Code;
using code::U32;
using match::Fail;

namespace {

template <class T, class F>
Part<T> Try(F&& find) {
    Part<T> p;
    try {
        p.value = find();
    } catch (const std::exception& e) {
        p.why = e.what();
    }
    return p;
}

Found g_found;

}  // namespace

Found Discover(const Code& code) {
    Found f;
    f.core = FindCore(code);
    f.screen = Try<Screen>([&] { return FindScreen(code, f.core); });
    f.body = Try<Body>([&] { return FindBody(code); });
    f.items = Try<Items>([&] { return FindItems(code); });
    f.aim = Try<Aim>([&] { return FindAim(code, f.core); });
    f.collision = Try<Collision>([&] { return FindCollision(code); });
    f.input = Try<Input>([&] { return FindInput(code); });
    f.actions = Try<Actions>([&] {
        if (!f.input.value) Fail("the input's controllers were not found: " + f.input.why);
        return FindActions(code, *f.input.value);
    });
    f.wide = Try<Wide>([&] {
        if (!f.screen.value) Fail("the display's frame was not found: " + f.screen.why);
        return FindWide(code, f.core, *f.screen.value);
    });
    f.hud = Try<Hud>([&] {
        if (!f.screen.value) Fail("the display's frame was not found: " + f.screen.why);
        if (!f.wide.value) Fail("the display's draw rect was not found: " + f.wide.why);
        return FindHud(code, f.core, *f.wide.value);
    });
    f.files = Try<Files>([&] { return FindFiles(code); });
#ifdef UHT_DEV_INPUT
    f.dev = Try<Dev>([&] {
        if (!f.screen.value) Fail("the display's frame was not found: " + f.screen.why);
        return FindDev(code, f.core, *f.screen.value);
    });
#else
    f.dev.why = "not a dev build";
#endif
    return f;
}

const Found& Get() { return g_found; }
void Install(Found found) { g_found = std::move(found); }

std::uintptr_t Game() { return U32(g_found.core.game); }

std::uintptr_t RealPlayer(int seat) {
    const std::uintptr_t game = Game();
    return game ? U32(game + g_found.core.players + 4 * seat) : 0;
}

}  // namespace uht::obscure::found
