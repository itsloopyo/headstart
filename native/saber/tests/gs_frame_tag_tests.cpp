// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Which views of a RoadCraft frame are drawn, as what, by how much each is moved for smoothing, and what is known
// of the lights in it.

#include "gs/frame_tag.h"
#include "gs/jitter.h"
#include "gs/light_results.h"

#include "test_support.h"

#include <cmath>
#include <cstring>
#include <vector>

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
    saber_test::Run("moved for smoothing", [] {
        // What the engine makes of the sequence: a part of a pixel, and how far that is on a picture of the game's own size.
        const auto moves = [](const Jitter& j, float across, float down, int width, int height, float (&pixels)[2], float (&far)[2]) {
            pixels[0] = j.Sequence(across, false) - 0.5f, pixels[1] = j.Sequence(down, true) - 0.5f;
            far[0] = 2 * pixels[0] / static_cast<float>(width), far[1] = -2 * pixels[1] / static_cast<float>(height);
            j.InEyesPixels(pixels);
        };
        const auto near = [](float a, float b) { return std::abs(a - b) < 1e-6f; };
        for (const auto& [width, height] : {std::pair(1920, 1080), std::pair(2064, 2208), std::pair(960, 540), std::pair(1280, 720)}) {
            float pixels[2], far[2];
            moves(Jitter::For(1280, 720, width, height), 0.875f, 0.25f, 1280, 720, pixels, far);
            Check(near(pixels[0], 0.375f) && near(pixels[1], -0.25f), "the smoothing is told the part of a pixel that the sequence has");
            Check(near(far[0], 2 * 0.375f / static_cast<float>(width)) && near(far[1], 2 * 0.25f / static_cast<float>(height)), "and the view is moved by that much of an eye's");
        }
        Check(Jitter{}.Sequence(0.3f, true) == 0.3f, "at the game's own size nothing changes");
    });
    saber_test::Run("lights seen", [] {
        constexpr std::size_t kEntries = 96, kMarks = kEntries * kLightEntry;
        std::vector<std::uint8_t> table(kMarks + kEntries / 8);
        const auto put = [&](std::size_t entry, std::uint64_t light, std::vector<int> counts, bool used = true) {
            counts.resize(kViewsOfALight, -1);
            std::memcpy(&table[entry * kLightEntry], &light, sizeof light);
            std::memcpy(&table[entry * kLightEntry + sizeof light], counts.data(), kViewsOfALight * sizeof(int));
            if (used) table[kMarks + entry / 8] |= static_cast<std::uint8_t>(1 << entry % 8);
        };
        put(3, 0x1000, {50, 60, 7}), put(31, 0x2000, {-1, 0}), put(32, 0x3000, {9}), put(70, 0x4000, {1, 2, 3}, false), put(95, 0x5000, {-1, -1, -1, 4});
        const auto is = [](const std::vector<LightResult>& found, const std::vector<LightResult>& wanted) {
            bool same = found.size() == wanted.size();
            for (std::size_t k = 0; same && k < found.size(); ++k) same = found[k].lightAndView == wanted[k].lightAndView && found[k].count == wanted[k].count;
            return same;
        };
        Check(is(OthersResults(table.data(), kMarks, 0), {{0x1001, 60}, {0x2001, 0}}), "what the right eye saw outlasts the left one's view, and a light it saw nothing of");
        Check(is(OthersResults(table.data(), kMarks, 1), {{0x1000, 50}, {0x1002, 7}, {0x3000, 9}, {0x5003, 4}}), "and everything else the right one's");
    });
    saber_test::Run("quiet", [] {
        Tag tag;
        tag.mark = Tag::kMark, tag.run = 3;
        Check(Quiet(5, tag, 3) == 0, "a frame with a right eye on its way starts the wait again");
        Check(Quiet(5, Tag{}, 3) == 6 && Quiet(5, tag, 4) == 6, "and one without counts");
    });
    return saber_test::Summary("gs_frame_tag");
}
