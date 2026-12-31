// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "re_frame.h"
#include "vr/vr_publisher_d3d11.h"
#include "vr/vr_view.h"

// Where each eye of a player is, for an engine whose matrices take row vectors (re_frame.h). Its axes are OpenXR's:
// x to the right, y up and z back, in metres.
namespace uht::re::eyes {

Mat4 Times(const Mat4& a, const Mat4& b);

struct Placed {
    std::array<float, 3> at{};
    vr::Quat turn{0, 0, 0, 1};
};

// `child` is given from `parent`, `scale` engine metres for each of the player's.
Placed On(const Placed& parent, const vr::Pose& child, float scale);
// The camera's world matrix there, and back.
Mat4 World(const Placed& p);
Placed PlacedAt(const Mat4& world);

// What a camera's view matrix is multiplied by to be an eye's, whose pose is given from the camera.
Mat4 CameraToEye(const Placed& eye);
// The same for one that is only `right` metres to the camera's right.
Mat4 CameraToRight(float right);

// The clean camera with neither its pitch nor its roll, for a body that goes on facing `previousBack` until the aim
// leaves the headset's picture. `back` is what to hand in as that for the next frame.
struct Body {
    vr::Quat level{0, 0, 0, 1};
    vr::Vec back{};
};
Body BodyOf(const vr::Quat& clean, vr::AimLimits limits, const vr::Vec& previousBack);

// Gives a perspective projection the edges of an eye's picture. Its near and far planes stay.
void SetEdges(Mat4& projection, const vr::Edges& edges);

// Whether the automatic exposure takes in the picture of `owner`: 1 for the left eye, 2 for the right, 0 and 3 for the HUD's
// two and -1 for a layer of the game's. A resize only makes its buffers anew, for every one.
constexpr bool Measured(int owner, bool resized) { return resized || owner < 0 || owner == 1; }

// The settings that a scene layer takes from its RenderOutput (type database 70) besides its camera, region and target:
// colour and quality, the screen's scale and the flags a camera cut and a cutscene set, upscaling, which meshes it leaves
// out (RenderOutputID at a0, by which first person hides the player's head), and the clip plane.
struct Span {
    std::size_t at, size;
};
inline constexpr Span kOutputId = {0xa0, 4};
inline constexpr Span kOutputSettings[] = {{0x30, 0x18}, {0x58, 7}, {0x60, 2}, {0x64, 8}, {0x90, 0x18}, {0xac, 4}};
inline void TakeSettings(std::uint8_t* to, const std::uint8_t* from) {
    for (const Span& s : kOutputSettings) std::memcpy(to + s.at, from + s.at, s.size);
}
// An output of the HUD's draws only what shares a RenderOutputID with it. Resident Evil 3 has its menus in 2 and its pointer in
// 1, and an output starts out in 1 alone.
inline void TakeId(std::uint8_t* to, const std::uint8_t* from) { std::memcpy(to + kOutputId.at, from + kOutputId.at, kOutputId.size); }

// A rectangle (left, top, right, bottom) of the same size, from the corner of its picture.
inline std::array<float, 4> AtCorner(const std::array<float, 4>& r) { return {0, 0, r[2] - r[0], r[3] - r[1]}; }

// Whether the player stands inside the picture, from whether its frames are followed to the headset. It changes only once
// they have been otherwise for `kFor` ms, so that a frame or two does not throw the player out of the game and back. A gap
// of more than `kGap` ms between two frames, as in a loading screen, says nothing about them.
class Steady {
public:
    static constexpr std::uint64_t kFor = 500, kGap = 100;
    bool Frame(bool followed, std::uint64_t now) {
        if (followed == stands_ || now - std::exchange(asked_, now) > kGap) agreed_ = now;
        else if (now - agreed_ >= kFor) {
            stands_ = followed;
            agreed_ = now;
        }
        return stands_;
    }

private:
    bool stands_ = true;
    std::uint64_t agreed_ = 0, asked_ = 0;
};

// Which of our outputs are lent the game's camera for a frame, and whether it is drawn in 3D. An output without a camera
// loses its layer. The HUD's two end on the screen, so they have it only while frames are followed there. The right eye's
// keeps it through a frame that was not followed, until that has lasted (`lost`). Two scenes that are drawn with one camera
// share what its post effects draw with, so the game's layer takes turns whenever `right`.
struct Lent {
    bool drawn, right, huds;
};
constexpr Lent LentTo(bool followed, bool lost, bool rightHasLayer, bool hudsHaveLayers) {
    const bool two = followed && rightHasLayer;
    return {two && hudsHaveLayers, followed || (rightHasLayer && !lost), two};
}

// The engine's list of the meshes a HUD has, one entry for each scene layer they are seen through. It then draws one into
// the first overlay layer that comes after its scene among all the layers of the frame.
struct HudMesh {
    void *world, *view, *mesh, *output, *scene;
    void* into[3];
};
static_assert(sizeof(HudMesh) == 0x40);
// The eyes' overlays are off, so both eyes' meshes would go into the first of the HUD's two and none into the other. This
// hands the left eye's to the HUD on black and the right eye's to the one on white, and leaves each mesh in each of them
// once. `inOverlay` answers whether a mesh goes into the overlay: the others go into a layer of their eye's scene, and the
// HUD's outputs have none for them. Said again, it changes nothing. Answers how many entries are left.
template <typename InOverlay>
std::size_t MeshIntoEachHud(std::span<HudMesh> entries, const std::array<void*, 2>& eyes, const std::array<void*, 2>& huds, const std::array<void*, 2>& outputs,
                            InOverlay inOverlay) {
    std::size_t kept = 0;
    for (HudMesh e : entries) {
        if (inOverlay(e.mesh)) {
            for (int i = 0; i < 2; ++i)
                if (e.scene && e.scene == eyes[i]) {
                    e.scene = huds[i];
                    e.output = outputs[i];
                }
        } else if (e.scene && (e.scene == huds[0] || e.scene == huds[1])) {
            continue;
        }
        const auto before = entries.first(kept);
        if (std::ranges::any_of(before, [&](const HudMesh& k) { return k.world == e.world && k.view == e.view && k.mesh == e.mesh && k.scene == e.scene; })) continue;
        entries[kept++] = e;
    }
    return kept;
}

// The camera that sees a point of the world where a player does through the HUD's panel, for a HUD that places its marks
// with the game's own projection, whose first two scales are `scaleX` and `scaleY`, onto a picture of shape `aspect`: the
// engine may give the camera the shape of an eye's picture meanwhile. `level` is where the player stands and which way
// they face, `head` where their head is in the world, and `fromPanel` vr::FromPanel's. Its axes are neither of length 1 nor square to
// one another, as the panel is not in the middle of what the head sees.
Mat4 PanelCamera(const Placed& level, const std::array<float, 4>& panel, const std::array<float, 3>& head, const vr::Vec& fromPanel, float aspect, float scaleX, float scaleY);

// Where an eye sees `point`: how far to the right and up, one unit ahead of it. Not seen behind it.
vr::Mark MarkOn(const Placed& eye, const std::array<float, 3>& point);
// Both eyes' marks for an aim from `from` along `direction` (of length 1) that meets something `along` metres off.
std::array<vr::Mark, 2> AimMarks(const std::array<Placed, 2>& eyes, const std::array<float, 3>& from, const std::array<float, 3>& direction,
                                 float along, float scale, vr::AimDepth& depth, double nowMs);

// The one place in `bytes`, looked for every four of them, that holds `value`. Nothing for none or for more than one.
std::optional<std::size_t> OnlyPlace(std::span<const std::uint8_t> bytes, std::span<const std::uint8_t> value);

// A render texture of the engine's (.rtex, version 5) that is drawn into and sampled: `width` by `height`, one mip.
std::array<std::uint32_t, 16> RenderTexture(std::uint32_t width, std::uint32_t height, std::uint32_t dxgiFormat);

// The functions of `one` that `with` calls too and `other` does not, each once.
std::vector<std::uintptr_t> SharedOnly(std::span<const std::uintptr_t> one, std::span<const std::uintptr_t> with, std::span<const std::uintptr_t> other);

}  // namespace uht::re::eyes
