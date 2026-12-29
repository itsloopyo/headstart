// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Which views of a RoadCraft frame are drawn, and as what.

#include "gs/frame_tag.h"

#include "test_support.h"

using namespace uht::saber::gs::eyes;
using saber_test::Check;

int main() {
    saber_test::Run("views", [] {
        const Tag none;
        Tag tag;
        tag.mark = Tag::kMark, tag.run = 3, tag.right = 1, tag.both = true;
        Check(HowToDraw(none, 3, true, 0) == Draw::AsTheGame && HowToDraw(none, 3, true, 1) == Draw::AsTheGame, "a frame without a right eye is the game's");
        Check(HowToDraw(tag, 3, true, 0) == Draw::AsAnEye && HowToDraw(tag, 3, true, 1) == Draw::AsAnEye, "both eyes are drawn as eyes");
        Check(HowToDraw(tag, 3, true, 2) == Draw::AsTheGame, "and a small picture as the game's");
        Check(HowToDraw(tag, 3, false, 0) == Draw::AsTheGame && HowToDraw(tag, 3, false, 1) == Draw::NotAtAll, "once 3D is refused the right eye's view is not drawn");
        tag.both = false;
        Check(HowToDraw(tag, 3, true, 0) == Draw::AsTheGame && HowToDraw(tag, 3, true, 1) == Draw::NotAtAll, "nor is one that could not be worked out");
        tag.right = 2;
        Check(HowToDraw(tag, 3, true, 2) == Draw::NotAtAll && HowToDraw(tag, 3, true, 1) == Draw::AsTheGame, "wherever it came to be in the list");
        Check(HowToDraw(tag, 4, true, 2) == Draw::AsTheGame, "what is left of a list from before is nothing");
    });
    saber_test::Run("upscaled", [] {
        Tag monitor, headset;
        monitor.Upscaled(1920, 1080);
        Check(monitor.width == 1920 && monitor.height == 1080 && !monitor.inside, "an eye fills the picture that an upscaler would have filled");
        headset.inside = true, headset.width = 2064, headset.height = 2208;
        headset.Upscaled(1920, 1080);
        Check(headset.width == 2064 && headset.height == 2208, "and one in a headset is of the headset's size");
    });
    saber_test::Run("quiet", [] {
        Tag tag;
        tag.mark = Tag::kMark, tag.run = 3;
        Check(Quiet(5, tag, 3) == 0, "a frame with a right eye on its way starts the wait again");
        Check(Quiet(5, Tag{}, 3) == 6 && Quiet(5, tag, 4) == 6, "and one without counts");
    });
    return saber_test::Summary("gs_frame_tag");
}
