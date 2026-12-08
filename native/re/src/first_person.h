// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/re_engine/scene.h>

#include "field_chain.h"
#include "gate.h"
#include "hidden_meshes.h"
#include "player.h"
#include "profile.h"
#include "re_frame.h"
#include "rt/rt.h"

// [first_person]: the eye for a game drawn from behind the character (Resident
// Evil 2, 3 and 4). It sits on the profile's joint of the player's skeleton,
// offset to the eyes along the camera's level heading, and looks where the
// game's camera looks, so the mouse still turns the view and the shot still
// goes where the game aims; the head pose goes on top. The joint's position is
// read and never its rotation, so a head turned with the player's head ([head])
// does not feed back. The profile's head meshes are left out of the eye's view
// while the view is from the eye; mirrors and shadows still draw them.
//
// turn_body draws the body facing the view by turning the skeleton's top joint
// each frame and putting it back once the frame is drawn. The player's
// transform is not touched, so the game still moves and animates the character
// its own way, and the whole skeleton is drawn turned. The turn stops while a
// turn_body_unless check says the game owns the body, or the controls say the
// player's own camera is not the one in use, and eases back in after.
namespace uht::re {

class FirstPerson {
public:
    // Finds the joint, mesh and lens methods. Throws naming what is missing.
    FirstPerson(Player& player, const profile::FirstPerson& section);
    // Puts a turned body back; the stage hooks stay in and do nothing after.
    // Game thread.
    ~FirstPerson();
    FirstPerson(const FirstPerson&) = delete;
    FirstPerson& operator=(const FirstPerson&) = delete;

    const profile::FirstPerson& Section() const { return section_; }

    // Flipped by the first-person key, from the hotkey thread.
    void Toggle() {
        bool was = on_.load();
        while (!on_.compare_exchange_weak(was, !was)) {
        }
    }
    bool On() const { return on_.load(); }

    // The eye in the shared frame, cm, for the game's camera transform
    // `camera`, drawn at `cameraAt` looking `game`; false while there is no
    // player or its skeleton has no such joint. Game thread.
    bool Eye(void* ctx, void* camera, const Vec3& cameraAt, const Rot& game, Vec3& eye);

    // The eye where the game places things (via.Transform get_Position's
    // frame, in metres), for a view looking `yawDeg` in the shared frame: the
    // joint's position and the profile's offset along that heading. False as
    // Eye. Game thread.
    bool GameEye(void* ctx, double yawDeg, float out[3]);

    // The head meshes left out of the view of `camera` (a via.Camera, read
    // only while `hidden`) while `hidden`, put back when not. Called every
    // frame: the meshes the profile's fields hold are read again, and one the
    // game sets again is hidden again. Game thread.
    void HideHead(void* ctx, void* camera, bool hidden);

    // The camera's near clip at the profile's, and its FOV at `fovDeg` when it
    // is above 0, for this frame's render; Restore puts the game's back.
    void SetLens(void* ctx, void* camera, double fovDeg);
    void RestoreLens(void* ctx);

    // How far the body is turned on the next frame to face `viewYaw` (the game
    // camera's yaw in the shared frame), 0 to 1: all the way while the view is
    // from the eye, eased in and out with the swoop, 0 otherwise. Game thread.
    void SetBodyTurn(double share, double viewYaw) {
        bodyShare_ = share;
        viewYaw_ = viewYaw;
    }

    // Finds what turn_body and turn_body_unless name and hooks the body's
    // turn. Called after the controls and the head have hooked their stages
    // and before the arm has, so after a stage they share the order is
    // controls, head, body, arm. The controls have turned the view by then.
    // The head was turned about the body's own facing, against the skeleton as
    // the game left it, and the top joint carries that round with the rest.
    // The arm is turned about the view's axes, so it goes on after the body.
    // Throws naming what is missing; until it has gone through, the body is
    // left to the game.
    void PrepareBody();

    // Whether a turn_body_unless check holds or cannot be read this frame: the
    // game owns the body then, and nothing of ours turns it. Game thread.
    bool GameHasBody(void* ctx);

    // Whether any of the body's turn is asked for: the view is from the eye,
    // or flying to or from it.
    bool BodyTurns() const { return bodyShare_ > 0; }

    // From [first_person.controls], each frame they run, before the body is
    // turned: where the view looks now, ahead of the next frame drawn, and
    // whether the body is the player's (their own camera in use, nothing
    // holding him, GameHasBody false). Game thread.
    void SetBodyView(double viewYaw) { viewYaw_ = viewYaw; }
    void SetBodyFree(bool free) { controlsSay_ = free; }

private:
    static void AfterAnimation();
    static void AfterRendering();
    // The profile's turn_body joint turned about the vertical by bodyShare_ of
    // the way from where the body faces to where the view looks; not at all
    // while the game owns the body, and less while the turn eases back in.
    void TurnBody();
    void RestoreBody();
    void* JointNamed(void* ctx, void* root, const std::string& name);

    // The player root, with its joint looked for again when the root changed
    // or the joint was freed; null while there is no player.
    void* Track(void* ctx);
    void FindMeshes(void* ctx, void* root);
    // Adds to `out` the meshes the profile's hide_fields hold this frame.
    void FieldMeshes(void* ctx, std::vector<void*>& out);
    void Show(void* ctx);
    // The via.render.RenderOutput on `camera`'s GameObject, null when it has none.
    void* RenderOutputOf(void* ctx, void* camera);
    // Finds what keeps the head out of the eye's view and in mirrors, or logs
    // why it cannot and leaves mirrorBit_ 0.
    void FindMirrorRoute();
    // A frame of rebuilding the scene's mirrors' layers (RebuildMirrors).
    RebuildFrame RebuildFor(void* ctx);

    using Getter = void* (*)(void* ctx, void* self);
    using Find = void* (*)(void* ctx, void* self, void* type);
    using BoolGetter = bool (*)(void* ctx, void* self);
    using BoolSetter = void (*)(void* ctx, void* self, bool value);
    using FloatGetter = float (*)(void* ctx, void* self);
    using FloatSetter = void (*)(void* ctx, void* self, float value);
    using VecGetter = void* (*)(void* out, void* ctx, void* self);
    using QuatGetter = void* (*)(void* out, void* ctx, void* self);
    using QuatSetter = void (*)(void* ctx, void* self, const void* value);
    using U32Getter = std::uint32_t (*)(void* ctx, void* self);
    using U32Setter = void (*)(void* ctx, void* self, std::uint32_t value);

    Player* player_;
    profile::FirstPerson section_;
    std::atomic<bool> on_;
    Getter getJoints_ = nullptr, jointName_ = nullptr, child_ = nullptr, next_ = nullptr, gameObject_ = nullptr, objectName_ = nullptr;
    VecGetter jointPosition_ = nullptr, transformPosition_ = nullptr;
    Find getComponent_ = nullptr;
    BoolGetter drawDefault_ = nullptr;
    BoolSetter setDrawDefault_ = nullptr;
    FloatGetter getNear_ = nullptr, getFov_ = nullptr;
    FloatSetter setNear_ = nullptr, setFov_ = nullptr;
    const rt::Type* meshType_ = nullptr;
    const rt::Type* jointType_ = nullptr;
    const rt::Type* transformType_ = nullptr;

    void* root_ = nullptr;
    void* joint_ = nullptr;
    bool saidNoJoint_ = false;
    bool saidPlaces_ = false;
    bool saidMeshes_ = false;
    std::vector<void*> meshes_;
    // The head meshes drawn only to mirrorBit_, which the eye's render output
    // leaves out (masked_), so mirrors still draw them; and the ones undrawn
    // everywhere when the camera has no render output, or one that does not
    // draw to mirrorBit_.
    std::vector<HiddenMesh> hidden_;
    std::vector<HiddenMesh> undrawn_;
    MaskedOutput masked_;
    std::uint32_t mirrorBit_ = 0;
    U32Getter meshOutputs_ = nullptr, outputOutputs_ = nullptr;
    U32Setter setMeshOutputs_ = nullptr, setOutputOutputs_ = nullptr;
    const rt::Type* renderOutputType_ = nullptr;
    bool saidNoRenderOutput_ = false;
    bool saidNoMirrorBit_ = false;
    // The scene's via.render.Mirror components, each made to make its layer
    // again while the eye's output is open; looked for every kMirrorScanFrames.
    MirrorRebuild rebuild_;
    // The eye's output the mirrors were rebuilt for; a new one has them all
    // rebuilt again.
    void* rebuildOutput_ = nullptr;
    const rt::Type* mirrorType_ = nullptr;
    BoolGetter mirrorVisible_ = nullptr, lightWeight_ = nullptr, objectDraws_ = nullptr;
    BoolSetter setLightWeight_ = nullptr;
    int scanIn_ = 0;
    int remakeLogsLeft_ = 8;
    // The meshes HideHead wants hidden this frame, kept to reuse its storage.
    std::vector<void*> wanted_;

    // hide_component's type and its hide_fields; fieldMeshes_ is what each
    // held last, for the log.
    const rt::Type* hideType_ = nullptr;
    const rt::Type* gameObjectType_ = nullptr;
    std::vector<FieldChain> hideChains_;
    std::vector<void*> fieldMeshes_;
    int fieldLogsLeft_ = 16;
    bool saidNoHideComponent_ = false;

    QuatGetter transformRotation_ = nullptr, jointRotation_ = nullptr, jointLocal_ = nullptr;
    QuatSetter setJointLocal_ = nullptr;
    Getter jointParent_ = nullptr;
    double bodyShare_ = 0;
    // The view's yaw in the shared frame: the game camera's from the last
    // frame drawn, or the controls' from this one.
    double viewYaw_ = 0;
    // Nothing turns the body until PrepareBody has gone through.
    bool bodyOff_ = true;
    // What the controls said of the body this frame; nothing when they did
    // not run, and the turn_body_unless checks are asked here instead.
    std::optional<bool> controlsSay_;
    std::optional<Gate> bodyUnless_;
    std::vector<std::string> saidBodyReasons_;
    // How much of the turn is on: 0 while the body is the game's, eased up to
    // 1 once it is the player's again.
    double bodyEase_ = 1;
    double bodyMs_ = 0;
    // The whole turn last frame, kept to the side it was on while only part
    // of it is drawn; nothing when the body was not turned last frame.
    std::optional<double> bodyTurn_;
    void* bodyRoot_ = nullptr;
    void* bodyJoint_ = nullptr;
    bool saidNoBodyJoint_ = false;
    bool saidBodyTurn_ = false;
    // The joint turned this frame and its own rotation, to be put back.
    void* turnedJoint_ = nullptr;
    Quat turnedLocal_{};

    void* lensCamera_ = nullptr;
    float gameNear_ = 0, gameFov_ = 0;
    bool fovSet_ = false;
};

}  // namespace uht::re
