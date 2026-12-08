// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

namespace uht::ue3 {

// Whether the ULocalPlayer::CalcSceneView running on this thread builds the
// frame on screen. UGameViewportClient::Draw is the one caller that hands it a
// FViewElementDrawer; Project, DeProject and the streaming and audio pass hand
// it null, and their answers must stay the game's own (aim, screen to world).
// Checked on Blue Estate, Outlast and Thief: every other direct caller zeroes
// that argument. After blue-estate-headtracking src/scene_view.cpp:101-111.
//
// The scope restores the previous value rather than clearing it, because the
// calls nest: script run inside the frame's own GetPlayerViewPoint can call
// Project, which enters CalcSceneView again (outlast-headtracking
// src/render_frame.h:29-35).
class DrawScope {
public:
    explicit DrawScope(bool drawing) : previous_(drawing_) { drawing_ = drawing; }
    ~DrawScope() { drawing_ = previous_; }
    DrawScope(const DrawScope&) = delete;
    DrawScope& operator=(const DrawScope&) = delete;

    static bool Drawing() { return drawing_; }

private:
    static inline thread_local bool drawing_ = false;
    bool previous_;
};

}  // namespace uht::ue3
