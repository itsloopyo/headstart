// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

// The Darkness II's own reticle, moved off the screen's centre to where the
// clean aim shows on the drawn view. The HUD is a Flash movie whose reticle
// clips sit at the stage's centre for good: the game shows, hides, colours
// and spreads them but never moves them. The backend finds the HUD's Flash
// instance in the game's memory and sets the clips' places through the
// instance's own SetVariable.
namespace uht::evolution::hud {

// Looks for the HUD's Flash instance on a thread of its own whenever none is known.
void Start();

// On the game's thread, once a frame: with `posed`, puts the reticle clips
// where a direction at (`ndcX`, `ndcY`) on the drawn view shows (right and up,
// -1 to 1 across the picture); without, puts them back where the movie has
// them, once.
void Place(bool posed, double ndcX, double ndcY);

}  // namespace uht::evolution::hud
