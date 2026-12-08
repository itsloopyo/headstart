// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include <cameraunlock/unreal/ue_math.h>

#include "ue3_carry.h"
#include "ue3_reflection.h"

// [first_person] on UE3: the view from the character's eyes, for a game whose
// camera follows the character from outside (Spec Ops: The Line). The game's
// camera runs untouched and its result is replaced: the eye is the bone's
// world location (SkeletalMeshComponent.GetBoneLocation) plus the profile's
// offset laid on the view's yaw, and the view faces the controller's Rotation,
// the way the game aims. The bone is hidden (HideBoneByName), with every bone
// that hangs from it, once the camera is at the eye and shown again
// (UnHideBoneByName) when it leaves. Every call
// is a script native found by name on the mesh's class, so a build without one
// is refused at the first mesh, with what is missing.
namespace uht::ue3fp {

namespace cu = ::cameraunlock::unreal;

class Eye {
public:
    Eye(const ue3::Reflection& refl, ue3carry::Invoke invoke, std::string bone, std::array<double, 3> offsetM);

    // Game thread. The eye on `mesh`'s bone for a view facing `yaw` degrees.
    // Empty when placed, otherwise why not.
    std::string Place(std::uintptr_t mesh, double yaw, cu::FVector& eye);

    // Game thread, once a drawn frame: the bone on `mesh` is hidden while
    // `hide`, and the mesh hidden before is shown again once it is not or a
    // different mesh is asked for. A mesh that is no longer the live object it
    // was (a load, a respawn) is let go without being touched.
    void Hide(std::uintptr_t mesh, bool hide);

    // Game thread, once a drawn frame: `components` are hidden (SetHidden)
    // with their shadow cast all the same (bCastHiddenShadow), and every one
    // hidden before that is not among them
    // now is put back as it was. A component that is no longer the live
    // object it was is let go without being touched. Empty, or why one of
    // them cannot be hidden (said once by the caller).
    std::string HideComponents(const std::vector<std::uintptr_t>& components);

private:
    struct Layout {
        std::uintptr_t getBoneLocation = 0, match = 0, hideBone = 0, unhideBone = 0;
        std::int32_t locSize = 0, locBone = 0, locSpace = -1, locReturn = 0;
        std::int32_t matchSize = 0, matchBone = 0, matchReturn = 0;
        std::int32_t hideSize = 0, hideBoneAt = 0, unhideSize = 0, unhideBoneAt = 0;
        // HideBoneByName's PhysBodyOption and its PBO_None, where the build's takes one (-1 where not).
        std::int32_t physBodyAt = -1;
        std::uint8_t physBodyNone = 0;
        // Why HideBoneByName cannot be called rightly, or empty.
        std::string hideWhy;
    };
    // Empty with `out` filled, or why the mesh's class cannot be used.
    std::string LayoutOf(std::uintptr_t cls, Layout& out);
    void CallHide(std::uintptr_t mesh, const Layout& l, bool hide);

    // A primitive component class's SetHidden and the two flags it is
    // hidden by.
    struct ComponentLayout {
        std::uintptr_t setHidden = 0;
        std::int32_t size = 0, newAt = 0;
        std::uint32_t newMask = 0;
        std::int32_t hiddenAt = 0, castHiddenAt = 0;
        std::uint32_t hiddenMask = 0, castHiddenMask = 0;
    };
    std::string ComponentLayoutOf(std::uintptr_t cls, ComponentLayout& out);
    struct HiddenComponent {
        std::uintptr_t object = 0;
        std::int32_t index = -1;
        bool hidden = false, castHidden = false;  // as the game had them
    };
    void ShowComponent(const HiddenComponent& h);

    const ue3::Reflection& refl_;
    ue3carry::Invoke invoke_;
    std::string bone_;
    std::array<double, 3> offsetM_;
    std::int32_t boneName_ = -2;  // -2 not looked up yet, -1 no such name
    std::unordered_map<std::uintptr_t, Layout> layouts_;
    std::uintptr_t hidden_ = 0;
    std::int32_t hiddenIndex_ = -1;
    bool hideRefused_ = false;
    std::unordered_map<std::uintptr_t, ComponentLayout> componentLayouts_;
    std::vector<HiddenComponent> hiddenComponents_;
};

}  // namespace uht::ue3fp
