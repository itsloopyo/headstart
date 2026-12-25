// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

namespace uht::unity {

// Whether the player's head is in the game itself. The game's scripts ask before their frame has an answer of its own, and
// go by the last one's.
class InsideAnswer {
public:
    void Say(bool inside) { now_ = last_ = inside; }
    // The frame is drawn, and nothing of the next has been.
    void Drawn() { now_ = false; }
    bool Now() const { return now_; }
    bool ForScripts() const { return last_; }

private:
    bool now_ = false, last_ = false;
};

}  // namespace uht::unity
