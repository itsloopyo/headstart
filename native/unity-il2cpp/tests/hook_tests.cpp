// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cstdint>
#include <string>
#include <vector>

#include "check.h"
#include "vrising_users.h"

namespace {

using uht::unity::vrising::Entry;

constexpr std::uint64_t kSelf = 76561197968638911ull, kFriend = 76561198000000001ull;

struct E {
    Entry kind;
    std::uint64_t id = 0;
};

uht::unity::vrising::ServerUsers CountOf(const std::vector<E>& list) {
    return uht::unity::vrising::Count([&](int i, std::uint64_t& id, std::string& why) {
        if (i >= static_cast<int>(list.size())) return Entry::End;
        if (list[i].kind == Entry::Unreadable) why = "it threw";
        id = list[i].id;
        return list[i].kind;
    });
}

// $vrising_alone: true only when the one user connected is the player.
void Users() {
    using uht::unity::vrising::Alone;
    const E self{Entry::Connected, kSelf}, other{Entry::Connected, kFriend}, away{Entry::Away, kFriend};
    // The player's own world with nobody else in it (the owner's, 2026-11-05).
    CHECK(Alone(CountOf({self}), kSelf));
    // Someone who joined once and left stays on the list, away.
    CHECK(Alone(CountOf({away, self, away}), kSelf));
    // Anyone else connected could be fought in a PvP world.
    CHECK(!Alone(CountOf({self, other}), kSelf));
    CHECK(CountOf({self, away, other}).connected == 2);
    // One user connected who is not the player (the player's own entry not yet connected).
    CHECK(!Alone(CountOf({other, {Entry::Away, kSelf}}), kSelf));
    // The player's own id unknown.
    CHECK(!Alone(CountOf({self}), 0));
    // Not read: an empty list (not synced yet), an entry that does not read, a list that never ends.
    const auto empty = CountOf({});
    CHECK(!empty.read && !Alone(empty, kSelf) && empty.why.find("empty") != std::string::npos);
    const auto bad = CountOf({self, {Entry::Unreadable}});
    CHECK(!bad.read && !Alone(bad, kSelf) && bad.why == "it threw");
    const auto endless = uht::unity::vrising::Count([](int, std::uint64_t& id, std::string&) {
        id = kSelf;
        return Entry::Connected;
    });
    CHECK(!endless.read && !Alone(endless, kSelf));
    // Nobody connected: not alone, so held.
    CHECK(!Alone(CountOf({away}), kSelf));
}

}  // namespace

void RunHookTests() {
    Users();
}
