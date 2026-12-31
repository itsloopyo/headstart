// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include <cameraunlock/camera/lean_clamp.h>
#include <cameraunlock/unreal/ue_math.h>

#include "pose.h"
#include "pose_applier.h"
#include "stereo/stereo_presenter.h"
#include "stereo/vk_bridge.h"
#include "view_types.h"
#include "vr/headset.h"
#include "vr/standing.h"
#include "vr/vr_glass.h"

// 3D, and the player inside the game with a VR headset on, for a game that draws its world once more for the other eye
// when the host (Eyes.java) has it. What each eye is drawn from is said here, and the pictures are taken here. In the
// frame of view_types.h, whose unit is the centimetre.
namespace uht::java {

class Eyes {
public:
    // How this frame is to be drawn. The host has the same (Eyes.java). Flat with the headset up is a frame it has no view for.
    enum Mode : int { kOff, kFlat, kDeep, kHeadset, kHeadsetFlat };

    // The eye's own size in pixels, and how the picture it draws lies in its view. OpenXR's axes and metres.
    struct Standing {
        headset::Place head;
        pose::HeadPose off;  // the head against the clean camera
        int width = 0, height = 0;
        std::array<vr::Eye, 2> eyes{};
        // What is seen in the glass, where the player looks through one: square, so many pixels wide, and how far it
        // reaches to each side one unit ahead. It is drawn from the clean camera.
        int glass = 0;
        double glassLens = 0;
    };

    // What the game does with the view: the vertical field of view it draws, the player's own setting of it, and whether
    // the player looks through a spyglass. Degrees.
    struct Zoomed {
        double fov = 0, setting = 0;
        bool through = false;
    };

    explicit Eyes(std::wstring settingsFile);
    ~Eyes();
    Eyes(const Eyes&) = delete;
    Eyes& operator=(const Eyes&) = delete;

    // Any thread: whether the player has 3D or VR on, and neither has failed.
    bool Wanted();
    // Any thread: this game gets neither, for `why`.
    void Refuse(const std::string& why);
    // Any thread.
    bool HeadsetUp() const { return headset_.Up(); }

    // The rest is the game's render thread's. Once for each frame, before its camera is placed: waits for the headset.
    Mode Begin();
    // The camera the game placed, for a frame that no gate holds. Nothing where the frame is to be flat.
    std::optional<Standing> Stand(const Vec3& location, const Rot& rotation, const Zoomed& zoomed, const view::LeanQuery& walls);
    // The frame is flat: the player's body faces the aim again when they next stand inside.
    void Sits();
    // Where the shot goes: from `from` along the unit `way`, until it meets something `along` away. Without a mark on
    // it where the game has no crosshair.
    void AimFrom(const Vec3& from, const Vec3& way, double along, bool marked);
    // In 3D: the crosshair is there on the left eye's picture, 0 to 1 from the top left, and on something `distance` away.
    void CrosshairAt(double x, double y, double distance);
    // In 3D: how far to the right of the left eye the right one is, by the projection's scale across.
    double Apart(double scaleX) const;

    struct Pictures {
        std::optional<std::array<stereo::VkPicture, 2>> eyes;  // none for a flat frame
        std::optional<stereo::VkPicture> glass;
        stereo::VkPicture screen;                             // the HUD over nothing, or all of a flat frame
        stereo::VkPicture window;                             // what the game shows in its window
    };
    // The work the game is to submit now, or nothing for a frame that is left out.
    std::optional<stereo::BridgeVk::Work> Take(const stereo::VkGame& game, const Pictures& pictures);
    // It has been submitted. Answers what is to be submitted next for the window to have the frame, if anything is.
    std::optional<stereo::BridgeVk::Work> Taken();

private:
    void LetGo();
    struct OffWalls {
        cameraunlock::camera::LeanClamp clamp;
        Vec3 from{};
        double atMs = 0;
    };
    cameraunlock::unreal::FVector Walled(OffWalls& hold, double skinCm, const Vec3& from, const cameraunlock::unreal::FVector& lean,
                                         const view::LeanQuery& walls);

    stereo::PresenterD3D11 presenter_;
    headset::Headset headset_;
    std::atomic<bool> refused_{false};

    Mode mode_ = kOff;
    bool holds_ = false;  // anything of Direct3D
    std::optional<stereo::Plan> plan_;
    std::optional<cameraunlock::unreal::FQuat4d> body_;
    struct Drawn {
        int slot = 0;
        std::array<headset::Place, 2> eyes{};
        cameraunlock::unreal::FVector head{};
        cameraunlock::unreal::FRotator faces{};  // the clean camera
        bool glass = false;
    };
    std::optional<Drawn> drawn_;
    vr::AimDepth aimDepth_;
    vr::Zoom zoom_;
    vr::GlassDepth glassDepth_;
    OffWalls lean_, rise_;

    std::unique_ptr<stereo::BridgeVk> bridge_;
    bool taking_ = false;  // eyes, in the frame that is on its way over
    stereo::VkPicture window_;
};

}  // namespace uht::java
