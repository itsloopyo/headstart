// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <utility>
#include <vector>

#include "once_log.h"
#include "profile.h"
#include "runtime.h"
#include "unity_engine.h"

// [players]: which of the game's listed items is which local player's this frame,
// with that player's camera and crosshair. The list is read again every frame; a
// player whose item is not on it has no camera.
namespace uht::unity {

class PlayerSeats {
public:
    PlayerSeats(Runtime& rt, Engine& engine, const profile::Players& section, const Runtime::Roots& roots);

    // Each listed item to the player its index reads. False when the list did not
    // read, and then every player is without a camera.
    bool Assign();

    std::size_t Count() const { return cameras_.size(); }
    il::Object* Camera(std::size_t player) const { return cameras_[player]; }
    // The player's own crosshair as its item read it; null without one.
    const Value& Reticle(std::size_t player) const { return reticles_[player]; }
    bool Seated(std::size_t player) const { return player < items_.size() && !items_[player].Null(); }

    // $item: the listed item being read; null anywhere else.
    const Value& Item() const { return item_; }
    // $player: player one's item, as this frame's assignment read it.
    const Value& PlayerOne() const { return playerOne_; }

    // Runs `f` with $item reading the player's item.
    template <class F>
    auto WithItemOf(std::size_t player, F&& f) {
        const ItemScope scope(*this, items_[player]);
        return std::forward<F>(f)();
    }

private:
    // $item for as long as it lives, thrown through or not.
    class ItemScope {
    public:
        ItemScope(PlayerSeats& seats, const Value& item) : seats_(seats) { seats_.item_ = item; }
        ~ItemScope() { seats_.item_ = {}; }
        ItemScope(const ItemScope&) = delete;
        ItemScope& operator=(const ItemScope&) = delete;

    private:
        PlayerSeats& seats_;
    };

    void AssignItem();
    il::Object* CameraOfItem();
    // A [players] path read on the item being assigned; false when it does not read, said
    // once unless a link on the way is null (a slot with no character in it yet).
    bool ReadOnItem(const MemberPath& path, const char* what, Value& out);

    Runtime& rt_;
    Engine& engine_;
    const profile::Players& section_;
    const Runtime::Roots& roots_;
    // What each player's item read this frame, player one's first.
    std::vector<il::Object*> cameras_;
    std::vector<Value> reticles_;
    std::vector<Value> items_;
    Value item_{};
    Value playerOne_{};
    OnceLog once_;
};

}  // namespace uht::unity
