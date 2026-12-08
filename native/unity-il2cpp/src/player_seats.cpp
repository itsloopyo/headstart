// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "player_seats.h"

#include <string>

namespace uht::unity {

PlayerSeats::PlayerSeats(Runtime& rt, Engine& engine, const profile::Players& section, const Runtime::Roots& roots)
    : rt_(rt),
      engine_(engine),
      section_(section),
      roots_(roots),
      cameras_(static_cast<std::size_t>(section.count), nullptr),
      reticles_(static_cast<std::size_t>(section.count)) {}

bool PlayerSeats::Assign() {
    const auto count = static_cast<std::size_t>(section_.count);
    cameras_.assign(count, nullptr);
    playerOne_ = {};
    reticles_.assign(count, Value{});
    items_.assign(count, Value{});
    const PathValue list = rt_.Evaluate(section_.cameras, roots_);
    if (!list.Ok()) {
        if (list.status != PathStatus::Null)
            once_.Line("players cameras|" + list.detail, "players: cameras " + section_.cameras.text + " unreadable: " + list.detail);
        return false;
    }
    for (const Value& item : rt_.Items(list.value)) {
        const ItemScope scope(*this, item);
        AssignItem();
    }
    return true;
}

bool PlayerSeats::ReadOnItem(const MemberPath& path, const char* what, Value& out) {
    const PathValue v = rt_.Evaluate(path, roots_);
    if (!v.Ok()) {
        if (v.status != PathStatus::Null)
            once_.Line(std::string("players ") + what + "|" + v.detail, std::string("players: ") + what + " " + path.text + " unreadable: " + v.detail);
        return false;
    }
    out = v.value;
    return true;
}

// The first of the camera paths that reads an enabled camera, else the last one read.
il::Object* PlayerSeats::CameraOfItem() {
    il::Object* cam = nullptr;
    if (section_.camera.empty()) {
        cam = engine_.CameraOf(item_);
    } else {
        for (const MemberPath& path : section_.camera) {
            Value v;
            if (!ReadOnItem(path, "camera", v)) continue;
            il::Object* c = engine_.CameraOf(v);
            if (!c || rt_.Destroyed(c)) continue;
            cam = c;
            if (engine_.Enabled(c)) break;
        }
    }
    return cam && rt_.Destroyed(cam) ? nullptr : cam;
}

void PlayerSeats::AssignItem() {
    const PathValue index = rt_.Evaluate(section_.index, roots_);
    if (!index.Ok()) {
        if (index.status != PathStatus::Null)
            once_.Line("players index|" + index.detail, "players: index " + section_.index.text + " unreadable: " + index.detail);
        return;
    }
    const int read = static_cast<int>(rt_.Number(index.value));
    const int i = read - section_.first;
    if (i < 0 || i >= section_.count) {
        once_.Line("players range|" + std::to_string(read),
                   "players: an item reads player index " + std::to_string(read) + ", outside the " + std::to_string(section_.count) + " players");
        return;
    }
    const auto player = static_cast<std::size_t>(i);
    il::Object* cam = CameraOfItem();
    for (std::size_t other = 0; cam && other < cameras_.size(); ++other) {
        if (other == player || cameras_[other] != cam) continue;
        once_.Line("players shared|" + std::to_string(read),
                   "players: player index " + std::to_string(read) + " reads a camera another player already has; it is left to that player");
        return;
    }
    il::Object*& slot = cameras_[player];
    if (slot) {
        once_.Line("players twice|" + std::to_string(read),
                   "players: two items read player index " + std::to_string(read) + "; the first with an enabled camera is that player's");
        if (engine_.Enabled(slot) || !cam || !engine_.Enabled(cam)) return;
    }
    slot = cam;
    items_[player] = item_;
    if (player == 0) playerOne_ = item_;
    if (section_.reticle) {
        Value v;
        reticles_[player] = ReadOnItem(*section_.reticle, "reticle", v) ? v : Value{};
    }
}

}  // namespace uht::unity
