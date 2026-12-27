// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/unreal/split_layout.h>
#include <cameraunlock/unreal/ue_math.h>

#include "body_turn.h"
#include "body_copy.h"
#include "player_hidden.h"
#include "discovery.h"
#include "first_person.h"
#include "first_person_hold.h"
#include "head_bones.h"
#include <cameraunlock/memory/process_memory.h>
#include "profile.h"
#include "third_person_while.h"
#include "trackers.h"
#include <cameraunlock/unreal/ue_reflection.h>
#include "view_flight.h"
#include "view_fov.h"
#include "view_gates.h"
#include "view_scene.h"

// [first_person] in the render call: each local player's view drawn from the
// character's eye (first_person.h), the camera's flight between the game's
// camera and the eye, the near clip the eye needs, and the steering module a
// profile may turn the view with.
namespace uht::view {

namespace cu = ::cameraunlock::unreal;

// A [[module]] that turns the first-person view and the game's steering and aim with it.
enum class Steering { None, Ascent, WeirdWest, GtaTrilogy, Abzu };

class FirstPersonCamera {
public:
    // What the game thread last drew a player's view from, for the frame's
    // repeat render calls and for render calls on other threads.
    struct View {
        bool drawn = false;
        cu::FVector eye{};
        cu::FRotator facing{};
        float fov = 0;
        float nearClip = 0;
        // The camera between the game's and the eye, for a flight in or out, how
        // far it has eased to the eye (flight::Share), and whether the eye's end
        // is drawn at the profile's FOV.
        bool flying = false;
        first_person::Flown flown{};
        double share = 0;
        bool flownToOwnFov = false;
        // The eye end's FOV in a flight to the profile's (flownToOwnFov), on the view info's axis.
        double ownFov = 0;
        // What Place answered for the frame: drawn from the eye, with no flight under way or just landed.
        bool settled = false;
    };

    // One player's new frame, once its view is settled, for the steering module.
    struct Settling {
        int player = 0;
        std::uintptr_t controller = 0;
        std::uintptr_t pawn = 0;
        bool drawn = false;
        cu::FVector eye{};
        cu::FRotator facing{};
        cu::FVector view{};
        cu::FRotator viewRotation{};
        double fov = 0;
        // What `fov` measures, where it reads.
        std::optional<::cameraunlock::camera::FovAxis> fovAxis;
        // The player stands inside the game, and `view` is their head's.
        bool inside = false;
    };
    // Where a line first meets the world; nothing when it meets nothing. Game thread.
    using Trace = std::function<std::optional<cu::FVector>(const cu::FVector& from, const cu::FVector& to)>;

    // `fovAfterLocation` is MinimalViewInfo.FOV from Location; `window` is
    // the game window once it is known. All of the references must outlive
    // this. Throws when the build lacks what the eye needs.
    FirstPersonCamera(Scene& scene, Gates& gates, const ue::Discovery& discovery, const cu::Reflection& refl,
                      const cameraunlock::memory::LoadedModule& code, const profile::FirstPerson& section, std::ptrdiff_t fovAfterLocation,
                      const std::atomic<HWND>& window);

    // Any thread.
    void Toggle();

    // Game thread: the view stays the game's from here on, for `why`.
    void Refuse(std::string why) { refused_ = std::move(why); }

    void SteerWith(Steering steering) { steering_ = steering; }

    // [first_person] turn_body_yaw with no steering module: the body is drawn
    // turned to the view through `turner`, which must outlive this.
    void TurnBodyWith(first_person::BodyTurner& turner) { bodyTurner_ = &turner; }
    // [head] lean_from: the body leans with the view, carrying the head bone
    // the eye is read off, so the eye is read off it with that lean taken out.
    void LeanHeadWith(head::Turner& turner) { headLean_ = &turner; }

    // [first_person] keep_off_walls: where `eye` may be, for a body whose middle is at `body`. Game thread.
    using OffWalls = std::function<cu::FVector(int player, std::uintptr_t controller, const cu::FVector& body, const cu::FVector& eye)>;
    void KeepOffWalls(OffWalls offWalls) { offWalls_ = std::move(offWalls); }

    // Game thread, a new frame's view for `player`: drawn from the character's
    // eye while first person is on and the gates let the head pose through,
    // else the game's. `held` gets the gates' answer when first person's
    // stands for the pose's. True from the frame after the camera reaches the
    // eye: while it flies in, the character, steering and pose are still the
    // game's. `measure` is what the view info's FOV measures, where it reads.
    bool Place(std::uintptr_t controller, int player, cu::FVector& location, cu::FRotator& rotation,
               std::uintptr_t viewInfo, const std::optional<FovMeasure>& measure, std::optional<std::string>& held);

    // Game thread: the part of the window `player`'s view is drawn in, where the steering module
    // knows the split (The Ascent's couch co-op); the whole window otherwise.
    cu::split::Part PartOf(int player, std::uintptr_t controller) const;

    // Any thread.
    View Last(int player) const;

    // The eye and lens of `view`, or the camera flying to or from it, onto a
    // render call's view info.
    void DrawFrom(const View& view, cu::FVector& location, cu::FRotator& rotation, std::uintptr_t viewInfo) const;

    // Game thread, every new frame of every player, for the steering module.
    void Settled(const Settling& frame, const Trace& trace) const;

private:
    void HoldNearClip();
    // [first_person] fov, vertical, as the view info's FOV for `measure`.
    float OwnFov(int player, std::uintptr_t controller, const std::optional<FovMeasure>& measure) const;
    // The body's skinned mesh for `controller`'s pawn; 0 with `why` when there is none.
    std::uintptr_t BodyOf(std::uintptr_t controller, std::uintptr_t pawn, std::string& why);
    // The eye on `mesh` (first_person::Eye::Place), less the lean the body
    // carries the head bone by.
    bool PlaceEye(int player, std::uintptr_t controller, std::uintptr_t mesh, const cu::FRotator& facing, cu::FVector& location);
    // Game thread, once a frame for `player`: [first_person] hold's fields of
    // `pawn` written while `atEye`, and given back to the game once not.
    void HoldBody(int player, std::uintptr_t pawn, bool atEye);
    // Game thread, once a frame for `player`: [first_person] hide_components
    // read from `controller`'s roots, hidden from the player while `atEye`,
    // from no other of the `localPlayers`. True when the player's own list
    // holds at least one of them.
    bool HideComponents(std::uintptr_t controller, int player, bool atEye, std::int32_t localPlayers);
    // Game thread, once a frame at the eye where no steering module turns the
    // body: `mesh` drawn turned to the view's yaw plus turn_body_yaw, when it
    // is `pawn`'s own.
    void TurnBody(std::uintptr_t pawn, std::uintptr_t mesh, double viewYaw);
    // Where a [first_person] hold path ends on `pawn`: the field's address,
    // what it holds, and a bool's mask. Nothing, with `why`, when the path does
    // not resolve or the field is not one a hold writes.
    struct HeldAt {
        std::uint8_t* at = nullptr;
        first_person::HeldType type;
        std::uint8_t mask = 0;
    };
    std::optional<HeldAt> Resolve(std::uintptr_t pawn, const ue::Path& path, std::string& why);

    Scene& scene_;
    Gates& gates_;
    const ue::Discovery& d_;
    const cu::Reflection& refl_;
    const profile::FirstPerson& section_;
    first_person::Eye eye_;
    std::ptrdiff_t fovAfterLocation_;
    const std::atomic<HWND>& window_;
    std::atomic<bool> on_{false};
    Steering steering_ = Steering::None;
    std::string refused_;
    // MinimalViewInfo.PerspectiveNearClipPlane from Location; 0 where the build has none.
    std::ptrdiff_t nearClipAfterLocation_ = 0;
    // GNearClippingPlane, for builds without PerspectiveNearClipPlane; 0 where neither is found.
    std::uintptr_t nearClippingPlane_ = 0;
    // Game thread: the game's GNearClippingPlane while a first-person view holds its own.
    std::optional<float> gameNearClip_;
    // Game thread: how each player's head was last said to be kept out of view
    // at the eye, so the log says it once and again when it changes: the local
    // players drawn (1 when alone), negative when the own list hides it, 0 not
    // said yet.
    std::array<std::int32_t, Trackers::kMaxPlayers> headHiddenBy_{};

    mutable SRWLOCK viewsLock_ = SRWLOCK_INIT;
    std::array<View, Trackers::kMaxPlayers> views_{};
    // Game thread: why each player's view was last logged as the game's, empty
    // when it was logged as drawn from the eye.
    std::array<std::optional<std::string>, Trackers::kMaxPlayers> why_{};
    // Game thread.
    std::array<Flight, Trackers::kMaxPlayers> flights_{};
    // Game thread: [first_person] third_person_while, and the path each
    // player's view was last given back for, null when for none.
    first_person::ThirdPersonWhile thirdPersonWhile_;
    std::array<const ue::Path*, Trackers::kMaxPlayers> thirdPersonFor_{};
    // Game thread: whether each player's camera was last the game's by a
    // flight, switched off or given back, and so flies in again.
    std::array<bool, Trackers::kMaxPlayers> flownOut_{};
    // Game thread: the pawn each player's hold is on, and its fields.
    struct HeldPawn {
        std::uintptr_t pawn = 0;
        std::int32_t index = -1;
        std::vector<first_person::HeldField> fields;
        std::vector<std::uint8_t*> at;  // where each field was last held
    };
    std::array<HeldPawn, Trackers::kMaxPlayers> held_{};
    first_person::BodyTurner* bodyTurner_ = nullptr;
    head::Turner* headLean_ = nullptr;
    OffWalls offWalls_;
    cu::ScriptFunction pawnLocation_;  // where offWalls_ is set
    // Whether the body was last logged as turned; nothing before the first log.
    std::optional<bool> bodyTurnLogged_;
    // Game thread: why each player's hold entries were last logged as left to the game.
    std::array<std::vector<std::string>, Trackers::kMaxPlayers> holdWhy_{};
    // Game thread: a hold path's property by the class or struct it is looked up
    // in and the path's own name for it, which lives as long as the profile.
    std::map<std::pair<std::uintptr_t, const std::string*>, std::optional<cu::Field>> holdFields_;
    // Game thread: the properties Resolve walked through, read only to say why a path failed.
    std::vector<const cu::Field*> holdWalk_;
    // Game thread: hide_components kept out of each player's own view through its controller's list.
    std::optional<first_person::PlayerHidden> playerHidden_;
    // Game thread: [first_person] spare_bone's copies of the players' bodies.
    std::optional<first_person::BodyCopy> bodyCopy_;
    struct Listed {
        std::uintptr_t controller = 0;
        std::int32_t controllerIndex = -1;
        std::uintptr_t component = 0;
        std::int32_t componentIndex = -1;
    };
    std::array<std::vector<Listed>, Trackers::kMaxPlayers> listed_{};
    // Game thread: why each player's components were last hidden from every view instead.
    std::array<std::map<std::uintptr_t, std::string>, Trackers::kMaxPlayers> everyViewWhy_{};
    // Game thread: why each player's hide_components entries were last logged as staying in view.
    std::array<std::vector<std::string>, Trackers::kMaxPlayers> hideWhy_{};
};

}  // namespace uht::view
