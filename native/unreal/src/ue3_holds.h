// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <set>
#include <string>

#include <cameraunlock/rendering/hud_frame.h>

#include "aim_hold.h"

// When a UE3 aim part is missing it is logged out of place (aim_hold.h) and
// head tracking goes on. A miss seen on every frame drawn, posed or not,
// renews a brief miss each frame, so it lasts as long as the miss and no longer.
namespace uht::ue3holds {

// Long enough to ride out a hitch between two frames drawn.
inline constexpr std::uint64_t kFrameHoldMs = 500;

// A crosshair on a HUD that spans the whole screen is placed through the 3D
// picture's rectangle read from the FSceneView. Until it reads, the pose is
// held, so the crosshair the game draws at the middle is on the clean aim.
inline void PictureHold(bool wanted, bool read) {
    if (wanted && !read)
        hold::HoldBriefly("crosshair",
                          "the 3D picture's rectangle has not been read from the FSceneView, so where the crosshair's "
                          "HUD lies over it is not known",
                          kFrameHoldMs);
}

// Mass Effect 1's native reticle is a stage the game fits whole into the view's
// shape (MassEffect1.toml [reticle]), which is the screen's while the picture
// fills it. With the picture between bars, whether the game fits the stage to the
// picture or to the screen is not known, so the pose is held then, and until the
// picture is read.
inline void StageOnViewHold(bool wanted, const ::cameraunlock::rendering::DrawnPicture* picture) {
    if (!wanted) return;
    if (!picture)
        hold::HoldBriefly("crosshair", "the 3D picture's rectangle has not been read from the FSceneView, so whether it fills the "
                                       "screen the reticle's stage is fitted to is not known",
                          kFrameHoldMs);
    else if (picture->picture.width < picture->backBufferWidth - 1 || picture->picture.height < picture->backBufferHeight - 1)
        hold::HoldBriefly("crosshair", "the 3D picture is drawn between bars, and whether the game fits the reticle's stage to "
                                       "the picture or to the screen is not known",
                          kFrameHoldMs);
}

// What the gun pass found on this frame, for a profile whose [game] weapon
// says the backend keeps the held gun on the aim.
enum class GunMiss {
    None,          // every part found was turned, or nothing was asked of them
    NoPawn,        // nothing is held
    NoProjection,  // no frame's projection read yet
    NoParts,       // the pawn has no mesh drawn at a FOV of its own
    Refused,       // a part found could not be turned
};

// The held gun's hold. A pawn with no mesh at a FOV of its own and no
// projection read are seen on every frame, held or not, so they hold for
// the frames they last. A refused part shows only when it is turned, on a
// posed frame, so it holds through hold::Retry and is let go after a wait
// to be tried again. A pawn of another class than the ones the gun was
// found on (a vehicle, a turret) holds no gun, and is not held for it.
class GunHolds {
public:
    explicit GunHolds(bool declared) : declared_(declared) {}
    // `pawnClass` is the pawn's class, `posed` whether this frame's pose is
    // applied; `why` says why a part was refused.
    void Frame(GunMiss miss, std::uintptr_t pawnClass, bool posed, const std::string& why) {
        if (!declared_) return;
        retry_.Tick();
        if (miss == GunMiss::None || miss == GunMiss::Refused) gunClasses_.insert(pawnClass);
        switch (miss) {
            case GunMiss::None:
                if (posed) retry_.Worked();
                return;
            case GunMiss::NoPawn:
                return;
            case GunMiss::NoProjection:
                hold::HoldBriefly("weapon-view", "no frame's projection has been read to turn the held gun by",
                                  kFrameHoldMs);
                return;
            case GunMiss::NoParts:
                if (!gunClasses_.empty() && !gunClasses_.contains(pawnClass)) return;
                hold::HoldBriefly("weapon-view", "no mesh of the pawn or its weapon is drawn at a FOV of its own",
                                  kFrameHoldMs);
                return;
            case GunMiss::Refused:
                if (posed) retry_.Failed(why);
                return;
        }
    }
private:
    bool declared_;
    hold::Retry retry_{"weapon-view"};
    std::set<std::uintptr_t> gunClasses_;
};

// The gun pass needs ProcessEvent to place the parts with; without it a
// declared gun is held for good.
inline void GunInstallHold(bool declared, bool haveProcessEvent) {
    if (declared && !haveProcessEvent)
        hold::Missing("weapon-view", "no ProcessEvent was found to place the held gun with");
}

}  // namespace uht::ue3holds
