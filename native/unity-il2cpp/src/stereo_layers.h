// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cstddef>
#include <string_view>
#include <vector>

namespace uht::unity {

// A part of the screen, 0 to 1 from its bottom left; UnityEngine.Rect.
struct Rect {
    float x, y, width, height;
    bool operator==(const Rect&) const = default;
};

// Which of the cameras that draw to the screen draw the scene, which is drawn once for each eye,
// and which draw the HUD over it, which is drawn once; the Mono host's Runtime/StereoLayers.cs. The
// cameras come in the order they draw. The HUD's are the flat ones after the last that is not.
struct StereoLayers {
    // How many of the first cameras draw the scene; 0 when no camera has depth.
    std::size_t scene = 0;
    // The camera depth between the scene's last camera and the HUD's first, where the scene is taken.
    float splitDepth = 0;

    static StereoLayers Of(const std::vector<float>& depths, const std::vector<bool>& flat);
};

// The last HUD camera that draws between two of the scene's (The Forest's, under the camera of its
// prompts), with the depth at which it draws over them all instead; -1 when there is none. One that has
// no camera with depth beneath it is a background and stays where it is.
std::ptrdiff_t HudUnderScene(const std::vector<float>& depths, const std::vector<bool>& flat, float& over);

// Whether cameras with these views draw one picture, which one distance between the eyes can give depth.
// Players' views beside or above one another do not, even over a camera that covers the whole screen.
// Black bars leave a view in the middle, and mirrors and maps take little room.
bool OnePicture(const std::vector<Rect>& views);

// How far to the right the second eye's camera goes, in the units of its view. `across` is the first entry
// of its projection and `width` the share of the screen its view takes. The rest is stereo::Plan's.
double EyeMove(bool flat, double across, double width, double horizon, double screenAt, double hud);
// How far to the right a canvas goes for the second eye that its camera draws `reach` in front of itself, in the units of
// its view: to where the HUD is held. One behind the screen may be a backdrop and stays as deep as it is, and so does one
// of a flat camera, which EyeMove takes to the HUD's place.
double CanvasMove(bool flat, double across, double width, double horizon, double screenAt, double hud, double reach);

// Whether the UI, drawn at half cover, left the cover times itself in alpha, or the cover itself.
// Throws on anything else.
bool CoverSquared(float halfCoverLeft);

// `lateUpdated` is the last frame in which every script's LateUpdate was seen to have run, and `drawn` the last
// seen to its end.
//
// Whether a frame in 3D may begin. Its end has to come, and the frame's LateUpdate has to be behind it: a game that
// calls Canvas.ForceUpdateCanvases from its Update raises the frame tick there, before it has moved its camera, and
// its own code would go on to read what stands in for its settings.
constexpr bool MayBegin(int frame, int lateUpdated, int drawn) { return lateUpdated == frame && drawn == frame - 1; }
// Whether a tick that came too early for that is to wait for the next. Not where the last frame lacked either of the
// two: the game has set a player loop without them, and no later tick would find them.
constexpr bool AwaitsLateUpdate(int frame, int lateUpdated, int drawn) { return lateUpdated == frame - 1 && drawn == frame - 1; }

// What is under a camera that is moved aside for the second eye, each parent ahead of its children: `note(t, false)`
// for what is to stand where it stood in the world, and `note(t, true)` for `riders`, the cameras under it that go
// along. Those come from the top of the tree down. `children(t, each)` calls `each` with every child of `t`.
template <class T, class Children, class Note>
void EachUnder(T camera, const std::vector<T>& riders, Children&& children, Note&& note) {
    const auto stands = [&](T t) { note(t, false); };
    children(camera, stands);
    for (T rider : riders) {
        note(rider, true);
        children(rider, stands);
    }
}

// The right eye's pictures, drawn after the frame. The backend takes the head's pose off once this is done,
// from where the pose left the cameras, so that is how they are put back: `remember` comes after `pose`.
// `draw` answers whether it went through.
template <class Pose, class Remember, class Draw, class PutBack>
bool DrawAgain(Pose&& pose, Remember&& remember, Draw&& draw, PutBack&& putBack) {
    pose();
    remember();
    if (!draw()) return false;
    putBack();
    return true;
}

// Draws, and puts back what that took of the game's, though a call throws part-way.
template <class Draw, class PutBack>
void DrawAndPutBack(Draw&& draw, PutBack&& putBack) {
    try {
        draw();
    } catch (...) {
        putBack();
        throw;
    }
    putBack();
}

// The layer Unity puts the UI on.
inline constexpr int kUiLayer = 1 << 5;

// A camera that URP stacks over the scene's.
struct Stacked {
    bool orthographic = false;
    // It is under a camera the head moves, or is one, so each eye has its own view through it.
    bool goesWithHead = false;
    // It runs post-processing, which works on all that is beneath it.
    bool post = false;
    int cullingMask = 0;
};

// Whether it draws the HUD, which a headset shows on a panel, and not a part of what each eye sees. One that goes
// with the head may draw prompts that stand in the world, or the gun together with the ammo count on it.
constexpr bool IsHud(const Stacked& c) { return !c.post && (c.orthographic || (!c.goesWithHead && (c.cullingMask & kUiLayer) != 0)); }

// Which of the cameras that URP stacks over those that draw to the screen, `screen` in the order they draw, draw the HUD
// in `view`. `of` tells what a camera is: whether it is itself DrawnWithAnother, its Part of the screen, whether it is
// Flat, what is stacked Over it in order, how such a one Looks but for goesWithHead, and whether it GoesWithHead, which
// is asked only where it counts.
template <class T, class Cameras>
std::vector<T> StackedHud(const std::vector<T>& screen, const Rect& view, const Cameras& of) {
    const auto among = [](const std::vector<T>& cameras, T c) { return std::ranges::find(cameras, c) != cameras.end(); };
    std::vector<T> hud;
    for (T under : screen) {
        // What is stacked over a camera draws where that one does, and a map in a corner has a HUD of its own.
        if (of.DrawnWithAnother(under) || of.Part(under) != view) continue;
        // Before anything with depth is drawn, a flat camera draws a background.
        bool scene = !of.Flat(under);
        for (T c : of.Over(under)) {
            Stacked s = of.Looks(c);
            if (scene && IsHud(s)) s.goesWithHead = of.GoesWithHead(c);
            if (scene && IsHud(s) && among(screen, c) && !among(hud, c)) hud.push_back(c);
            scene = scene || !s.orthographic;
        }
    }
    return hud;
}

// Whether a kind of anti-aliasing or of upscaling, by the name it has in one of Unity's lists, works from the frame
// before: TemporalAntiAliasing, TemporalAntialiasing, Taa in the first post-processing stack, and URP's STP.
bool IsTemporal(std::string_view kind);

// RenderingPath.UsePlayerSettings.
inline constexpr int kPlayerSettings = -1;

// Whether Camera.Render draws a camera into a texture of Unity's own that never comes to the screen. HDRP
// has no use for a camera's rendering path, so a game may have left one on it; Camera.Render minds it, and
// gives HDRP that texture for the camera's target. Seen in Sons of the Forest (Unity 2022.2.16), whose camera
// is on Deferred. URP draws to the screen whatever the path: PEAK and Wobbly Life do.
bool DrawsAside(bool hdrp, int path);

}  // namespace uht::unity
