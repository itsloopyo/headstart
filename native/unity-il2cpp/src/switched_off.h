// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cstddef>
#include <functional>
#include <utility>
#include <vector>

namespace uht::unity {

// Things of the game's that are switched off for now, each let go of once however the game answers. `Hold` keeps the
// garbage collector off one.
template <typename Thing, typename Hold>
class SwitchedOff {
public:
    struct Ways {
        std::function<Hold(Thing)> hold;
        std::function<bool(Thing)> off;
        std::function<void(Thing, bool)> set;
        std::function<bool(Thing)> gone;
    };

    explicit SwitchedOff(Ways ways) : ways_(std::move(ways)) {}

    // Those of `now` that are on are switched off and told to `said`, and what is not among them any more is on again.
    void Only(const std::vector<Thing>& now, const std::function<void(Thing)>& said) {
        // Each is held before anything else is asked for: that may allocate, and nothing else keeps them.
        std::vector<Hold> holds;
        for (Thing t : now) holds.push_back(ways_.hold(t));
        const auto among = [&now](const Entry& e) { return std::find(now.begin(), now.end(), e.thing) != now.end(); };
        std::stable_partition(entries_.begin(), entries_.end(), among);
        const auto stays = static_cast<std::size_t>(std::count_if(entries_.begin(), entries_.end(), among));
        while (entries_.size() > stays) TakeBack();
        for (std::size_t i = 0; i < now.size(); ++i) {
            if (ways_.off(now[i])) continue;
            const bool ours = std::any_of(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.thing == now[i]; });
            if (!ours) entries_.push_back({now[i], std::move(holds[i])});
            ways_.set(now[i], true);
            if (!ours) said(now[i]);
        }
    }

    void None() {
        while (!entries_.empty()) TakeBack();
    }

private:
    struct Entry {
        Thing thing;
        Hold hold;
    };

    void TakeBack() {
        const Entry e = std::move(entries_.back());
        entries_.pop_back();
        if (!ways_.gone(e.thing)) ways_.set(e.thing, false);
    }

    Ways ways_;
    std::vector<Entry> entries_;
};

}  // namespace uht::unity
