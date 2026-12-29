// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo
#pragma once

#include <cstdint>

namespace uht::saber::gs::eyes {

constexpr std::uint64_t kPlayers = 1u << 4;  // of a view's flags

// While a view is drawn the engine asks time and again whether the graphics card can be told what the next frame shows. That is
// written over what this frame does, so it waits for the last view: begun in the left eye's, it left the right eye without what
// moves, black where it stood. The game has it ready by the right eye's, and begun at the first place there, before what the
// view shows is drawn, it left that without some things too. So it is begun where the engine would wait for it, once all of
// them are drawn. The engine begins it for a view with the player's flag alone, which the right eye's has for as long as it is
// asked. `eye` is -1 for a view that is no eye's.
//
// Where the engine would wait for the game to have the next frame ready, the left eye still does. The right eye is drawn with no
// time going by, and the game may not see that while it works that frame out.
template <class Begin, class Await>
void AskForNext(int eye, std::uint64_t& flagsOfRight, bool wait, Begin begin, Await await) {
    if (eye < 0) return begin();
    if (eye == 0) {
        if (wait) await();
        return;
    }
    if (!wait) return;
    const std::uint64_t was = flagsOfRight;
    flagsOfRight = was | kPlayers;
    begin();
    flagsOfRight = was;
}

// The left eye's view, as the player's, lets the graphics card write what moves for the next frame over this one's. It is held up
// until the last time it is let go, so the right eye does that again once it is drawn. Without it the right eye was at times black
// where something moves.
template <class Tell>
void LetTheCopyGo(int eyeDrawn, bool copiesAside, Tell tell) {
    if (eyeDrawn == 1 && copiesAside) tell();
}

}  // namespace uht::saber::gs::eyes
