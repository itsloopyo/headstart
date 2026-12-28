// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "member_path.h"
#include "profile_shared.h"

// A Unity game's profile, read by the IL2CPP backend. The schema is the Mono
// backend's (managed/UniversalHeadTracking.Unity/Profiles/Profile.cs) key for key,
// with the same checks, so one profile shape drives both runtimes;
// only [game] engine names this backend. The managed tests parse every profile
// here with Profile.cs as well.
namespace uht::unity::profile {

inline constexpr const char* kEngine = "unity-il2cpp";

struct Gate {
    enum class Kind { WhileTrue, WhileFalse, WhileEquals, UnlessEquals, WhileAbove, WhileBelow, Class, ViewNear };
    enum class Unreadable { Block, Pass, PassIfMissing };
    Kind kind = Kind::WhileTrue;
    MemberPath path;
    std::string reason;
    // WhileAbove, WhileBelow.
    double number = 0;
    // WhileEquals, UnlessEquals: numbers or enum member names, any of which matches.
    std::vector<std::variant<double, std::string>> values;
    std::vector<std::string> require;
    std::vector<std::string> forbid;
    double maxCm = 60;
    double maxDeg = 35;
    Unreadable unreadable = Unreadable::Block;
    std::vector<MemberPath> unless;
    std::vector<MemberPath> unlessAny;
    // Held because another player could be fought; taken out at load when
    // [game] anticheat = [] (uht::profile::LiftPvpGates).
    bool pvp = false;
    // [players]: the path starts at $item, so the gate is read on each player's own item and
    // holds only that player's view (a death camera in split screen).
    bool perPlayer = false;
    // Holds the pose for cutscenes alone, so it stands aside while CutsceneTracking is on
    // (uht::profile::CutsceneLifted).
    bool cutscene = false;
    // A cutscene gate that holds for conversations, which never hold first person.
    bool conversation = false;
    // Holds the head on the flat screen alone, and never puts a VR player out of the game.
    bool flatOnly = false;
};

// Whether a gate is left unread: a flat_only one, while a VR headset has the player's head.
inline bool StandsAside(const Gate& g, bool inHeadset) { return g.flatOnly && inHeadset; }

enum class ApplyMode { ViewMatrix, Transform, TransformRelative };

struct Camera {
    std::optional<MemberPath> path;
    bool elseMain = false;
    std::vector<MemberPath> mirror;
    bool children = false;
    double minNearClip = 0;
};

struct Aim {
    std::vector<std::string> layers;
    std::vector<std::string> excludeLayers;
    // One path or several, their masks or'd together.
    std::vector<MemberPath> mask;
    bool triggers = false;
    double minDistanceM = 0.5;
    double maxDistanceM = 1000;
    std::optional<MemberPath> skip;
    // The collider the game itself picked along the clean aim (its own click or
    // shot target). While it reads one, the aim ends on it, not on the first
    // thing the trace meets; null means no pick, and the trace stands.
    std::optional<MemberPath> target;
};

// A pointer the game draws itself from a screen position it keeps in a field
// (pixels, origin bottom left, as Input.mousePosition): while `method` runs on an
// instance of `type`, its `field` holds where the clean aim lands in the tracked
// view, and is put back when the method returns.
struct Pointer {
    std::string type;
    std::string field;
    std::string method;
};

struct Reticle {
    std::vector<MemberPath> elements;
    std::vector<MemberPath> hide;
    bool dot = false;
    double distanceM = 100;
    std::optional<Pointer> pointer;
};

struct Collision : uht::profile::CollisionShared {
    std::vector<std::string> layers;
    std::vector<std::string> excludeLayers;
    // One path or several, their masks or'd together.
    std::vector<MemberPath> mask;
    std::optional<MemberPath> skip;
};

struct Zoom {
    bool enabled = true;
    std::optional<MemberPath> base;
};

struct Follow {
    MemberPath component;
};

struct Ads {
    std::vector<MemberPath> aiming;
};

// What draws the held weapon apart from the world, one of two. `cameras`: cameras under the
// tracked one with a projection of their own, each turned so the clean aim lands on the weapon
// where the world's projection puts it. `pass` (passType.passMethod, a ScriptableRenderPass's
// Execute): a pass on the tracked camera that draws from a fixed view (weapon_pass.h).
struct Weapon {
    std::vector<MemberPath> cameras;
    std::string passType, passMethod;
};

struct Axes {
    double pivotForwardM = 0;
};

// Metres; this game's default for that side's PositionLimit row, or nothing.
struct Limits {
    std::optional<double> x, up, down, forward, back;
};

struct Hotkeys {
    std::string toggle, cycleTrackingMode, yawMode, firstPerson;
};

struct Head {
    bool present = false;
    bool enabled = true;
    std::optional<MemberPath> animator;
    std::string bone = "Head";
    std::optional<MemberPath> bonePath;
    double multiplier = 1;
};

struct Scope {
    // AimPoint is [reticle] pointer's, never a [[scope]]'s view.
    enum class View { Clean, Tracked, HeadDirection, AimPoint };
    std::string type;
    std::string method;
    View view = View::Clean;
    // HeadDirection: while any of these reads true the game's own direction stands.
    std::vector<MemberPath> unless;
    // AimPoint: the field that holds the aim point while the method runs.
    std::string field;
    // Tracked: inside a VR headset it runs once for each eye, with the camera there, and not where the game calls it.
    bool eachEye = false;
    // eachEye: what the method places is centred on the camera and covers its whole picture.
    bool fillsView = false;
    // Tracked: it places something on the HUD by where the camera sees it.
    bool onHud = false;
};

// [hide]: the player's own head meshes, the renderers under `under` (a path or a list) with one
// of `names`, or every one with no names.
struct Hide {
    std::vector<MemberPath> under;
    std::vector<std::string> names;
};

// [[put_away]]: what the player does not hold while `gate` holds, everything under `under`.
struct PutAway {
    Gate gate;
    MemberPath under;
};

struct FirstPerson {
    // eye = "game": the game's own camera is the eye, put there by a [[module]]
    // (unity.vrising.camera or unity.trailmakers.camera); body, bone and eye_offset_m are not read.
    bool gameEye = false;
    MemberPath body;
    std::string bone = "Head";
    std::optional<MemberPath> bonePath;
    std::array<double, 3> eyeOffsetM{0, 0.1, 0.1};
    double fov = 0;
    double nearClipM = 0.05;
    bool startOn = true;
};

// [stereo]: how the game is drawn in 3D.
struct Stereo {
    // The most `screenM` is from the character's eye, where hands and walls are closer than anything a camera far off sees.
    static constexpr double kAtEyeM = 1;
    // How far off, in the game's own metres, what sits on the screen itself is. Nearer stands out of it.
    double screenM = kAtEyeM;
    double ScreenAt(bool atEye) const { return atEye ? std::min(screenM, kAtEyeM) : screenM; }
    // Why this game is not drawn in 3D; none lets it be.
    std::optional<std::string> off;
};

// [vr]: how the player stands inside the game with a VR headset on.
struct Vr {
    enum class Up { World, Camera, Path };
    // The game's units to a metre as the player's character is now: a number, or a path.
    double scale = 1;
    std::optional<MemberPath> scalePath;
    // Which way is up for the player, however the game's camera is tipped: y, the camera's own, or a path to a Vector3.
    Up up = Up::World;
    bool upGiven = false;
    std::optional<MemberPath> upPath;
    // Each eye looks at the middle of its picture, for shaders of the game's that take it for so.
    bool centred = false;
    // While all of these read true the player looks through a scope or binoculars, and what is in it is magnified. False at
    // the hip.
    std::vector<MemberPath> glass;
};

// [widescreen]: the bars the game draws itself to hold its picture to one aspect. Each path reads
// a Behaviour (the Canvas they are drawn on, an Image), which is kept turned off so the picture
// fills a wider screen.
struct Widescreen {
    std::vector<MemberPath> bars;
};

// [[module]] name = "unity.vrising.camera": V Rising's own top-down camera taken to the
// vampire's eyes for [first_person] eye = "game", after ModernCamera (MIT): the zoom to
// nothing, the pitch opened to straight up and down, the look-at point raised by
// look_at_up_m and moved ahead by look_at_forward_m, the mouse turning the camera, and
// the aim at the middle of the view.
inline constexpr const char* kVRisingCamera = "unity.vrising.camera";
struct VRisingCamera {
    double lookAtUpM = 1.05;
    double lookAtForwardM = 1.65;
};

// [[module]] name = "unity.trailmakers.camera": Trailmakers' own first-person cameras put on
// and off for [first_person] eye = "game". On foot the eye is eye_up_m above the middle of the
// character's head and eye_forward_m ahead of it; in a seat it is the game's own.
inline constexpr const char* kTrailmakersCamera = "unity.trailmakers.camera";
struct TrailmakersCamera {
    double eyeUpM = 0.03;
    double eyeForwardM = 0.1;
};

// [players]: local split screen. Each item `cameras` lists is a player's, numbered by
// `index` read on it ($item); player n's tracker listens on the configured port + n.
// Player one's camera comes from here too, and [camera] is not read. Any path may
// name player one's item as $player (null until it is assigned), for the head's
// animator or a carried light.
struct Players {
    MemberPath cameras;
    MemberPath index;
    int count = 0;
    // Read on the item ($item): the first that reads an enabled camera. Empty: the
    // item is the camera (or sits on it).
    std::vector<MemberPath> camera;
    // The index player one reads: 0, or 1 for a game that numbers its players from 1.
    int first = 0;
    // Each player's own crosshair, read on its item and moved onto that player's aim;
    // empty: only player one's [reticle].
    std::optional<MemberPath> reticle;
};

struct Profile {
    std::string source = "engine defaults";
    std::string name;
    std::vector<std::string> exes;
    std::string product;
    std::vector<std::string> files;
    uht::profile::AntiCheat anticheat;

    bool cursorGate = true;
    std::vector<MemberPath> cursorUnless;
    bool pausedGate = true;
    std::vector<std::string> scenes{"menu", "title", "splash", "intro", "credit", "loading", "boot"};
    std::vector<Gate> gates;
    // The [[gate]]s marked pvp taken out because anticheat is [].
    std::size_t pvpGatesLifted = 0;

    Camera camera;
    std::optional<ApplyMode> apply;
    Aim aim;
    std::optional<Reticle> reticle;
    Collision collision;
    Zoom zoom;
    std::vector<Follow> follows;
    // [[follow]] multiplier: this game's LightMultiplier default.
    std::optional<double> lightMultiplier;
    std::optional<Ads> ads;
    std::optional<Weapon> weapon;
    // [absent] ads: what the game lacks that would put sights up, for a profile
    // with no [ads] (uht::profile::ReadAdsAbsent).
    std::string adsAbsent;
    bool positionOnHorizon = true;
    Limits limits;
    std::optional<bool> worldSpaceYaw;
    // [[camera_yaw]]: while any holds, the head's yaw turns about the camera's own up whatever
    // the yaw mode says, [view] yaw_mode and the yaw key included, for a view whose world up
    // is no up worth keeping level (one looking straight down). Read like a [[gate]]; its
    // reason is what the log gives.
    std::vector<Gate> cameraYaw;
    // [view] keep_game_fov: why the game is drawn at its own field of view whatever
    // GameFov says (uht::profile::ReadKeepGameFov); "" lets GameFov apply.
    std::string keepGameFov;
    Axes axes;
    Hotkeys hotkeys;
    Head head;
    std::vector<Scope> scopes;
    std::optional<Hide> hide;
    std::vector<PutAway> putAway;
    std::optional<FirstPerson> firstPerson;
    std::optional<Players> players;
    std::optional<Widescreen> widescreen;
    Stereo stereo;
    Vr vr;
    // [game] local_players: every player on the PC is in the one picture.
    bool sharedPicture = false;
    std::optional<VRisingCamera> vrisingCamera;
    std::optional<TrailmakersCamera> trailmakersCamera;
    std::vector<std::string> modules;
};

// Throws std::runtime_error naming `source` and what is wrong.
Profile Parse(const std::string& text, const std::string& source);

// What in the profile the IL2CPP backend does not do, which it refuses at load
// rather than leave undone; empty when it does all of it.
std::string Unsupported(const Profile& p);

// Why the player cannot be inside this game with a VR headset on, or empty: one camera is drawn for them, and it
// has to be known which way is up.
std::string NoInside(const Profile& p);

// Whether nothing but the game's camera says which way is up for the player inside: where [vr] up has it so, or says
// nothing of it while a [[camera_yaw]] gate holds.
bool CameraSaysUp(const Vr& vr, bool cameraYawHolds);

// dir\<exe stem>.toml, else the file whose [game] exe or also_exe names the exe,
// else the engine defaults. Throws on any file that does not parse.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::unity::profile
