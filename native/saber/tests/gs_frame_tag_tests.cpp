// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Which views of a RoadCraft frame are drawn, as what, by how much each is moved for smoothing, and what is known
// of the lights in it.

#include "gs/frame_tag.h"
#include "gs/jitter.h"
#include "gs/light_results.h"
#include "gs/next_frame.h"
#include "gs/sun.h"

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
        const std::vector<LightResult> others = OthersResults(table.data(), kMarks, 1);
        std::fill(table.begin(), table.end(), std::uint8_t{0});
        put(3, 0x1000, {8, 9}), put(40, 0x3000, {-1, 5});
        Check(is(NotCounted(others, table.data(), kMarks), {{0x1002, 7}, {0x3000, 9}, {0x5003, 4}}), "what an eye has a count of itself is not counted over");
        std::fill(table.begin(), table.end(), std::uint8_t{0});
        put(5, 0x6000, {0, 0, 0}), put(6, 0x7000, {3});
        Check(is(OthersResults(table.data(), kMarks, 1), {{0x6002, 0}, {0x7000, 3}}), "a tree that the left eye saw nothing of is not hidden from the right one");
    });
    saber_test::Run("the sun", [] {
        const SunShape shape{.count = 0x10, .viewSize = 0x400, .first = 0x20, .lightSize = 0x100, .kind = 0xa4, .place = 0x80};
        std::vector<std::uint8_t> shadows(0x800);
        const auto light = [&](int view, int k, int kind, std::uint8_t with) {
            std::uint8_t* const at = shadows.data() + shape.first + shape.viewSize * view + shape.lightSize * k;
            std::memset(at, with, shape.lightSize), std::memcpy(at + shape.kind, &kind, sizeof kind);
            const int count = k + 1;
            std::memcpy(shadows.data() + shape.count + shape.viewSize * view, &count, sizeof count);
            return at;
        };
        light(0, 0, 2, 1);
        const std::uint8_t* const left = light(0, 1, kSun, 2);
        Check(!ShareSun(shadows.data(), shape), "a view that no sun is put to is left alone");
        const std::uint8_t* const right = light(1, 0, kSun, 3);
        const std::uint8_t* const lamp = light(1, 1, 3, 4);
        Check(ShareSun(shadows.data(), shape) && !std::memcmp(right, left, 0x40) && !std::memcmp(right + 0x80, left + 0x80, 12), "the right eye's sun stands as the left one's");
        Check(right[0x40] == 3 && right[0x7f] == 3 && right[0x8c] == 3 && lamp[0] == 4 && lamp[0x80] == 4, "and nothing else of it is changed, nor another light");
    });
    saber_test::Run("slots", [] {
        Tag tag;
        tag.mark = Tag::kMark, tag.run = 3, tag.right = 1;
        Check(SlotFor(tag, 3, 1) == 0, "the right eye's shadows are cast by what casts the left one's");
        Check(SlotFor(tag, 3, 0) == 0 && SlotFor(tag, 3, 2) == 2 && SlotFor(tag, 3, -1) == -1, "every other view has the slot it asks for");
        Check(SlotFor(tag, 4, 1) == 1 && SlotFor(Tag{}, 0, 1) == 1, "and so has each where there is no right eye");
        tag.right = 0;
        Check(SlotFor(tag, 3, 0) == 0 && SlotFor(tag, 3, 1) == 1, "or where it was not made");
    });
    saber_test::Run("the next frame", [] {
        std::uint64_t right = 0x1000, seen = 0;
        int begun = 0, awaited = 0;
        const auto ask = [&](int eye, bool wait) { AskForNext(eye, right, wait, [&] { ++begun, seen = right; }, [&] { ++awaited; }); };
        ask(0, false), Check(!begun && !awaited, "it is not begun in the left eye's view");
        ask(0, true), Check(!begun && awaited == 1, "which waits for the game where the engine would");
        ask(1, false), Check(!begun, "nor in the right eye's while there is more of it to draw");
        ask(1, true), Check(begun == 1 && awaited == 1 && seen == (0x1000 | kPlayers), "but at the end of it, which has the player's flag for that long");
        Check(right == 0x1000, "and no longer");
        ask(-1, true), Check(begun == 2 && awaited == 1 && seen == 0x1000, "and in any other view as the engine does it");
    });
    saber_test::Run("the copy for the next frame", [] {
        int told = 0;
        const auto drawn = [&](int eye, bool aside) { LetTheCopyGo(eye, aside, [&] { ++told; }); };
        drawn(0, true), Check(!told, "it is not let go again after the left eye");
        drawn(1, true), Check(told == 1, "but once the right eye is drawn too");
        drawn(1, false), Check(told == 1, "and not where there is none");
    });
    saber_test::Run("a window that changes its size", [] {
        bool both = true, during = true;
        Check(ResetAsWithOne(both, [&] { during = both; return true; }) && !during, "its back buffers are made anew as with one eye");
        Check(!both, "and what comes with them until the next frame");
        Check(!ResetAsWithOne(both, [] { return false; }), "and the engine is told how that went");
    });
    saber_test::Run("quiet", [] {
        Tag tag;
        tag.mark = Tag::kMark, tag.run = 3;
        Check(Quiet(5, tag, 3) == 0, "a frame with a right eye on its way starts the wait again");
        Check(Quiet(5, Tag{}, 3) == 6 && Quiet(5, tag, 4) == 6, "and one without counts");
    });
    return saber_test::Summary("gs_frame_tag");
}
