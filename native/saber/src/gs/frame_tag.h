// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo
#pragma once

#include <cstdint>

namespace uht::saber::gs::eyes {

// Goes with a frame from the thread that builds it to the one that draws it, in the place of the last view that a list has
// room for.
struct Tag {
    static constexpr std::uint64_t kMark = 0x5359455F54534548;
    std::uint64_t mark = 0;
    unsigned run = 0;  // since both eyes were last switched on
    int right = 0;     // the right eye's view in the list
    bool both = false;
    int slot = 0;
    bool inside = false;
    int width = 0, height = 0;  // of an eye, or 0 for the game's own

    // Only an upscaler has the game draw its world smaller than the picture it shows, and with two eyes there is none.
    void Upscaled(int toWidth, int toHeight) {
        if (!width) width = toWidth, height = toHeight;
    }

    bool Of(unsigned current) const { return mark == kMark && run == current; }
};

// The engine's own way of smoothing is another kind of swap chain than an upscaler's. A window that changed its size with two
// eyes had the engine throw its swap chain away for a new one, which it did not get, and the game went down with nothing to draw
// on. The next frame of both eyes puts `both` back.
template <class Reset>
bool ResetAsWithOne(bool& both, Reset reset) {
    both = false;
    return reset();
}

enum class Draw { AsTheGame, AsAnEye, NotAtAll };

// How the view at `index` of a frame is drawn. The game has no place for a right eye's view, whatever became of the left one's:
// it would go over the picture that is on the screen.
inline Draw HowToDraw(const Tag& tag, unsigned run, bool both, int index) {
    if (!tag.Of(run)) return Draw::AsTheGame;
    if (index == tag.right) return both && tag.both ? Draw::AsAnEye : Draw::NotAtAll;
    return index == 0 && both && tag.both ? Draw::AsAnEye : Draw::AsTheGame;
}

// The sun's shadows are drawn from views of their own, made with the place in the list of the view that they are for as their
// slot. What casts them is there for the player's slot alone, so any view that is asked for with the right eye's has that one.
inline int SlotFor(const Tag& tag, unsigned run, int slot) { return tag.Of(run) && tag.right > 0 && slot == tag.right ? 0 : slot; }

// The engine has room to light this many views of a list. The right eye's can be one more than it counts on, and then the last
// of its small pictures is left as it was.
constexpr int kLitViews = 4;

// The hooks may come out once this many frames in a row had no right eye's view in them.
constexpr int kQuietFrames = 8;
inline int Quiet(int before, const Tag& tag, unsigned run) { return tag.Of(run) ? 0 : before + 1; }

}  // namespace uht::saber::gs::eyes
