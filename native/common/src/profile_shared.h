// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 1
#include <toml.hpp>

#include "config.h"
#include "vr/headset_up.h"

// What every engine's profile shares. A profile says what the generic backend
// cannot know about one game; the sections and keys here mean the same thing
// in every engine, and only a path (where a value is read from) is written in
// the engine's own terms. Each backend reads its own sections and keys after
// the shared ones, then Finish() refuses any key nobody read, so a misspelling
// throws at load with the file and the name instead of being ignored.
//
// Decoupled aim has no key: every backend keeps the aim on the clean view.
namespace uht::profile {

// One profile file being read. Every table a reader hands out is checked by
// Finish() for keys that were never read.
class Reader {
public:
    Reader(const std::string& text, std::string source);

    const std::string& Source() const { return source_; }
    [[noreturn]] void Fail(const std::string& what) const;

    // A top-level [name] table, or null when the file has none.
    const toml::table* Section(const char* name);
    // The tables of a top-level [[name]] list; empty when the file has none.
    std::vector<const toml::table*> List(const char* name);
    // The table `key` of `t` ([parent.key]), its keys checked by Finish as a
    // section's are; null when absent. `where` names it in errors.
    const toml::table* Table(const toml::table& t, const char* key, const std::string& where);

    // `key` of `t`, now counted as read; null when absent.
    const toml::node* Node(const toml::table& t, const char* key);
    // The value of `key`, or nothing when absent; throws when it is another type.
    std::optional<std::string> String(const toml::table& t, const char* key);
    std::optional<bool> Bool(const toml::table& t, const char* key);
    std::optional<double> Number(const toml::table& t, const char* key);
    std::optional<std::int64_t> Integer(const toml::table& t, const char* key);
    // A list of strings, or one string taken as a list of one.
    std::vector<std::string> Strings(const toml::table& t, const char* key, bool allowOne = false);

    // Throws on the first key of any table handed out that nobody read.
    void Finish() const;

private:
    void Track(const toml::table& t, std::string where);

    std::string source_;
    toml::table doc_;
    std::vector<std::pair<const toml::table*, std::string>> tables_;
    std::set<std::pair<const toml::table*, std::string>> read_;
};

// How an engine writes paths: `path` parses a full path and `root` a root
// named alone (a class gate's "pawn"). Both throw std::invalid_argument with
// what is wrong; the reader adds the file.
template <class Path>
struct PathRules {
    std::function<Path(const std::string&)> path;
    std::function<Path(const std::string&)> root;
    // An equals gate's value may name a member of the enum its path reads
    // (value = "ca_active"), which the backend looks up when it binds the path.
    bool enumValues = false;
};

// Holds the head pose off while the game's own state says so.
template <class Path>
struct BasicGate {
    enum class Kind { WhileTrue, WhileFalse, WhileEquals, UnlessEquals, WhileAbove, WhileBelow, Class, ViewNear };
    Kind kind = Kind::WhileTrue;
    Path path;
    std::string reason;
    double value = 0;                  // WhileEquals, UnlessEquals, WhileAbove, WhileBelow
    std::string valueName;             // WhileEquals, UnlessEquals: the enum member `value` is, where it names one
    std::vector<std::string> forbid;   // Class: block when any class in the chain matches
    std::vector<std::string> require;  // Class: block unless one does
    // ViewNear: block unless the clean view is within this of the thing at
    // `path`, which catches cutscene, death and vehicle cameras.
    double maxCm = 60.0;
    double maxDeg = 35.0;
    // What an unreadable path does: block, let the pose through, or let it
    // through only when a name is absent (a null link still blocks).
    enum class Unreadable { Block, Pass, PassIfMissing };
    Unreadable unreadable = Unreadable::Block;
    // The gate stands aside while every one of these reads truthy; one that
    // does not read counts as false.
    std::vector<Path> unless;
    // The gate stands aside while any one of these reads truthy.
    std::vector<Path> unlessAny;
    // pvp = true: the gate is there because another player could be fought,
    // including a multiplayer gate that cannot tell co-op from versus (a
    // session the backend cannot read counts as PvP). It holds unless [game]
    // anticheat says the game has none (LiftPvpGates).
    bool pvp = false;
    // cutscene = true: the gate's value holds the pose for cutscenes and nothing else, so
    // that hold is lifted while the player's CutsceneTracking is on, except in a VR
    // headset (CutsceneLifted).
    bool cutscene = false;
    // conversation = true, beside cutscene = true: the cutscene is a conversation, which
    // never holds first person (CutsceneLifted).
    bool conversation = false;
};

inline thread_local bool tFirstPersonAsks = false;
inline thread_local bool tMarkedGateHeld = false;

// Whether a hold `gate` makes from the value its path read is passed over now. For the pose:
// the gate is marked cutscene and CutsceneTracking is on. In a VR headset that goes for a
// conversation alone: a cutscene's camera cuts and moves by itself, and would carry a player who
// stands inside the game along, so its hold stays and they see it on a flat screen.
// For first person (AskForFirstPerson): the gate is marked conversation, whatever the setting
// says, since the player stays in first person through a conversation but never through a
// cutscene, whose camera it would replace.
// A path that does not read keeps the gate's unreadable behaviour, since a missing value (a
// load, no player yet) is not a cutscene.
template <class Gate>
bool CutsceneLifted(const Gate& gate) {
    if (!gate.cutscene) return false;
    if (!tFirstPersonAsks) return config::CutscenesTracked() && (gate.conversation || !vr::gHeadsetUp.load(std::memory_order_acquire));
    tMarkedGateHeld = true;
    return gate.conversation;
}

// First person's answer, and whether it also stands for the pose's: it does unless a gate
// marked cutscene was reached, whose hold the pose and first person can take differently.
struct FirstPersonAnswer {
    std::string held;
    bool standsForPose = true;
};

template <class Ask>
FirstPersonAnswer AskForFirstPerson(Ask ask) {
    struct Restore {
        bool asks = tFirstPersonAsks, held = tMarkedGateHeld;
        ~Restore() {
            tFirstPersonAsks = asks;
            tMarkedGateHeld = held;
        }
    } restore;
    tFirstPersonAsks = true;
    tMarkedGateHeld = false;
    FirstPersonAnswer answer;
    answer.held = ask();
    answer.standsForPose = !tMarkedGateHeld;
    return answer;
}

// Why a game whose gates are `gates` has no cutscene gate, for the cutscenes feature line.
template <class Gate>
std::string NoCutsceneGate(const std::vector<Gate>& gates) {
    return gates.empty() ? "the profile names no [[gate]], so nothing tells a cutscene apart"
                         : "none of the profile's [[gate]]s is marked cutscene, so cutscenes stay held with the other gates";
}

// Something the head carries: a torch, a headlamp, a worn helmet. It turns by
// the player's LightMultiplier times the head's turn, so a lamp leads the eyes.
template <class Path>
struct BasicFollow {
    Path component;
    // false: something worn on the face (a dive mask, a helmet's rim), which
    // turns exactly with the view rather than by the LightMultiplier. Only a
    // backend whose reader takes [[follow]] light honours it.
    bool light = true;
    // true: the game sizes and places it to frame the screen at the game's own
    // FOV (a dive mask's rim, laid out from the camera's FOV and the viewport's
    // aspect), so with the view drawn at another FOV (GameFov) it is stretched
    // across the view to frame the drawn one the same. Only a backend whose
    // reader takes [[follow]] framed honours it.
    bool framed = false;
    // true: in VR, while the player looks through glass ([vr] glass), it stays
    // on the aim as the glass does, and the head does not turn it. Only a
    // backend whose reader takes [[follow]] aims_in_glass honours it.
    bool aimsInGlass = false;
};

// Aiming down the sights: the sights are up while any `aiming` path reads
// truthy. What that does is the player's aim mode, which no profile sets.
template <class Path>
struct BasicAds {
    std::vector<Path> aiming;
};

// Zoom compensation, on unless a game's own zoom should magnify the head pose.
// Without `base` the reference is the FOV the view has been drawn at for
// longest, which a sprint or a scope does not move; with it, the FOV the path
// reads (the game's own setting).
template <class Path>
struct BasicZoom {
    bool enabled = true;
    std::optional<Path> base;
};

// Where the lean is laid: on the horizon, by the view's yaw alone with heave
// on world up (the default), or along the full view.
struct Position {
    bool horizon = true;
};

// This game's default keys, where the game binds the fleet's own keys itself.
// Empty leaves the row to Defaults.ini.
struct Hotkeys {
    std::string toggle;
    std::string cycleTrackingMode;
    std::string yawMode;
    // The aim mode key, for a game with [ads].
    std::string aimMode;
};

// Keeps a lean out of the walls, for every game unless its profile turns it
// off. The radius is the standoff, so it must exceed the near clip plane or
// the wall still vanishes up close. An engine adds its own query keys.
struct CollisionShared {
    bool enabled = true;
    double radiusCm = 15.0;
};

// The game's own crosshair, moved onto where the clean aim lands once the
// head has turned the view off it. An engine adds how the crosshair is named.
struct ReticleShared {
    // How far down the aim a line is traced for what the shot would hit, and
    // where the mark goes when it hits nothing.
    double distanceCm = 10000.0;
};

// [game] anticheat: the anti-cheat the game was found to have, each a name from
// kAntiCheats, with the evidence cited beside it in the profile. An empty list
// means it was checked and there is none; no key at all counts as anti-cheat,
// since VAC and server-side detection leave nothing on the player's disk.
// `start` is [game.no_anticheat], for a game whose list names eac or battleye:
// how it starts without its anti-cheat launcher (Headstart checks its keys in
// full, crates/headstart-core/src/catalog/exe_start.rs ExeStart). The backend reads
// the executable's and the skipped launcher's file names.
struct StartWithoutAntiCheat {
    std::string exe;    // file name
    std::string skips;  // file name
};
struct AntiCheat : std::optional<std::vector<std::string>> {
    using std::optional<std::vector<std::string>>::optional;
    using std::optional<std::vector<std::string>>::operator=;
    std::optional<StartWithoutAntiCheat> start;
};
// The names [game] anticheat takes. Headstart (crates/headstart-core/src/catalog.rs
// ANTICHEATS) and the Unity backend's reader keep the same
// list (managed/UniversalHeadTracking.Unity/Profiles/Profile.cs AntiCheats).
inline constexpr const char* kAntiCheats[] = {"eac", "battleye", "vac", "punkbuster", "fairfight", "ea",
                                              "ricochet", "vanguard", "gameguard", "xigncode", "other"};

// Whether a gate marked pvp holds: everywhere but a game recorded as having no
// anti-cheat (anticheat = []).
inline bool PvpGatesHold(const AntiCheat& anticheat) { return !anticheat || !anticheat->empty(); }

// Why the backend does not load for a game whose [game] anticheat names eac or
// battleye, or "" when it may. Head tracking never runs alongside those; Headstart's
// auto mode refuses the same two by their files (crates/headstart-core/src/engine.rs
// anticheat). Checked on the profile chosen for the game, not when a file is
// read, so the finder reading every profile does not stop other games.
std::string RefusedAntiCheat(const AntiCheat& anticheat);
// Throws RefusedAntiCheat's reason, naming the profile `source`, when there is
// one. A profile with a start without anti-cheat (AntiCheat::start) instead has
// anticheat::Arm check that the game was started that way by Headstart with no
// anti-cheat running, which then keeps watching; it throws with Arm's reason.
// A game Play started without its anti-cheat (anticheat::StartedWithout) throws
// unless the profile picked for it is one with that start: never engine defaults.
void RefuseAntiCheat(const AntiCheat& anticheat, const std::string& source);

// Takes out the gates marked pvp when they do not hold, so a game with no
// anti-cheat tracks in PvP. Returns how many were taken out.
template <class Gate>
std::size_t LiftPvpGates(const AntiCheat& anticheat, std::vector<Gate>& gates) {
    if (PvpGatesHold(anticheat)) return 0;
    const std::size_t before = gates.size();
    std::erase_if(gates, [](const Gate& g) { return g.pvp; });
    return before - gates.size();
}

template <class Path>
struct Shared {
    std::string source;  // the file, or "engine defaults"
    std::string name;
    // The executables this profile is for: [game] exe, then also_exe (another
    // store's build of the same game).
    std::vector<std::string> exes;
    // [game] product (the exe's ProductName) and files (paths from the exe's
    // folder that must all be there), for games that share an exe name.
    std::string product;
    std::vector<std::string> files;
    // [game] crosshair, as written: "none: ..." or "backend: ...", or "" when the
    // profile has none (a [reticle] or [absent] crosshair says it instead).
    std::string crosshair;
    // [game] weapon, as written: "none: ...", "world: ..." or "backend: ...", or "".
    std::string weapon;
    AntiCheat anticheat;
    std::vector<BasicGate<Path>> gates;
    // The [[gate]]s marked pvp that were taken out because anticheat is [].
    std::size_t pvpGatesLifted = 0;
    BasicZoom<Path> zoom;
    Position position;
    Hotkeys hotkeys;
    std::vector<BasicFollow<Path>> follows;
    // [[follow]] multiplier: this game's default LightMultiplier, the same in
    // every [[follow]] that gives one.
    std::optional<double> lightMultiplier;
    std::optional<BasicAds<Path>> ads;
    // [absent] ads: what the game lacks that would put sights up (no gun, a car),
    // for a profile with no [ads]; "" when the profile does not say.
    std::string adsAbsent;
    // [view] yaw_mode: camera or world for this game, whatever the config says;
    // nothing leaves it to the config and the yaw key.
    std::optional<bool> worldSpaceYaw;
    // [view] keep_game_fov: why this game is drawn at its own field of view whatever
    // GameFov says (an FOV authored shot by shot); "" lets GameFov apply.
    std::string keepGameFov;
};

namespace detail {

template <class Path>
Path ParseWith(Reader& r, const std::function<Path(const std::string&)>& parse, const std::string& text) {
    try {
        return parse(text);
    } catch (const std::invalid_argument& e) {
        r.Fail(e.what());
    }
}

template <class Path>
std::vector<Path> Paths(Reader& r, const PathRules<Path>& rules, const toml::table& t, const char* key, bool allowOne = false) {
    std::vector<Path> out;
    for (const std::string& text : r.Strings(t, key, allowOne)) out.push_back(ParseWith(r, rules.path, text));
    return out;
}

}  // namespace detail

// [game] engine names the backend a profile is for; a profile without it is
// read by whichever backend finds it.
void ReadGame(Reader& r, const char* engine, std::string& name, std::vector<std::string>& exes, std::string& product,
              std::vector<std::string>& files, AntiCheat& anticheat);
// [game] crosshair, for a profile with no [reticle]: "none: <why the game has no
// crosshair>" or "backend: <source file>: <how the backend moves it>". The same rule as
// crates/headstart-core/src/catalog.rs parse_crosshair.
inline constexpr const char* kCrosshairForm =
    "\"none: <why the game has no crosshair>\" or \"backend: <source file>: <how the backend moves it>\"";
bool CrosshairDeclarationValid(const std::string& value);
// [game] culling, how nothing the head turns to is culled: "backend: <source file>: <how
// the pose reaches what decides visibility>", "proven: <captures, naming head yaw and
// pitch>" or "unproven: <what is known>". The same rule as
// crates/headstart-core/src/catalog.rs parse_culling.
inline constexpr const char* kCullingForm =
    "\"backend: <source file>: <how the pose reaches what decides visibility>\", "
    "\"proven: <captures at head yaw +-60 and pitch +45>\" or \"unproven: <what is known>\"";
bool CullingDeclarationValid(const std::string& value);
// [game] weapon, how the held gun and arms are drawn: "none: <why none are in view>",
// "world: <evidence the gun is drawn with the world's projection>" or "backend: <source
// file>: <how the backend corrects the gun>". The same rule as
// crates/headstart-core/src/catalog.rs parse_weapon.
inline constexpr const char* kWeaponForm =
    "\"none: <why no held gun or arms are in view>\", \"world: <evidence the gun is drawn with the world's projection>\" "
    "or \"backend: <source file>: <how the backend corrects the gun>\"";
bool WeaponDeclarationValid(const std::string& value);
// [game] anticheat from `game`: nothing when the key is absent, else the names,
// each one of kAntiCheats and none twice.
AntiCheat ReadAntiCheat(Reader& r, const toml::table& game);
// [[gate]] pvp.
bool ReadPvp(Reader& r, const toml::table& gate);
// [absent] ads: what the game lacks that would put sights up, or "" when the
// profile does not say. `hasAds` is whether the profile has [ads]; one answer
// a profile. Every shipped profile gives [ads] or this, and Headstart's tests
// refuse a reason that blames Headstart (crates/headstart-core/src/catalog.rs
// parse_profile). Other [absent] keys are the backend's to read.
std::string ReadAdsAbsent(Reader& r, bool hasAds);
// Whether a backend's camera hook draws GameFov (game_fov.h FovOverride) for the games
// its reader reads. crates/headstart-core/src/game_fov.rs pins this to its BACKENDS list.
enum class DrawsGameFov { No, Yes };
// [view] keep_game_fov: why the game keeps its own field of view whatever GameFov
// says, or "" when the profile does not say. Refused by a backend that never draws
// GameFov, where it would change nothing.
std::string ReadKeepGameFov(Reader& r, const char* engine, DrawsGameFov draws);
// What is wrong with a [game] anticheat list (a name not in kAntiCheats, or one
// given twice), or "" when nothing is; for a reader that does not use Reader.
std::string AntiCheatProblem(const std::vector<std::string>& names);
void ReadPosition(Reader& r, Position& out);
void ReadHotkeys(Reader& r, Hotkeys& out);
// [[follow]] multiplier, checked against an earlier [[follow]]'s.
void ReadLightMultiplier(Reader& r, const toml::table& t, std::optional<double>& out);
// The rows this profile gives the game a default of its own for.
GameDefaults Defaults(const Hotkeys& keys, std::optional<double> lightMultiplier);
// [collision] enabled and radius_cm, from a table the engine also reads its own keys from.
void ReadCollision(Reader& r, const toml::table& t, CollisionShared& out);
// [reticle] distance_m, likewise.
void ReadReticle(Reader& r, const toml::table& t, ReticleShared& out);
// [first_person] eye_offset_m, [right, up, ahead] in metres, each within 1; zeros when not given.
std::array<double, 3> ReadEyeOffsetM(Reader& r, const toml::table& t);

// schema, [game], [[gate]], [zoom], [position], [view], [hotkeys], [[follow]] and
// [ads]. The engine reads [gates] (its own engine-level gates), [collision] and
// [reticle] itself, then calls r.Finish(). `draws` says whether the engine draws
// GameFov, which [view] keep_game_fov is refused without.
template <class Path>
void ReadShared(Reader& r, const char* engine, const PathRules<Path>& rules, Shared<Path>& p,
                DrawsGameFov draws = DrawsGameFov::No) {
    using Gate = BasicGate<Path>;
    p.source = r.Source();
    ReadGame(r, engine, p.name, p.exes, p.product, p.files, p.anticheat);
    if (const toml::table* game = r.Section("game")) {
        p.crosshair = r.String(*game, "crosshair").value_or(std::string{});
        p.weapon = r.String(*game, "weapon").value_or(std::string{});
    }
    for (const toml::table* t : r.List("gate")) {
        Gate g;
        const std::string kind = r.String(*t, "kind").value_or(std::string{});
        if (kind == "while_true") g.kind = Gate::Kind::WhileTrue;
        else if (kind == "while_false") g.kind = Gate::Kind::WhileFalse;
        else if (kind == "while_equals") g.kind = Gate::Kind::WhileEquals;
        else if (kind == "unless_equals") g.kind = Gate::Kind::UnlessEquals;
        else if (kind == "while_above") g.kind = Gate::Kind::WhileAbove;
        else if (kind == "while_below") g.kind = Gate::Kind::WhileBelow;
        else if (kind == "class") g.kind = Gate::Kind::Class;
        else if (kind == "view_near") g.kind = Gate::Kind::ViewNear;
        else r.Fail("gate kind '" + kind +
                    "' is not one of while_true, while_false, while_equals, unless_equals, while_above, while_below, class, view_near");
        const auto path = r.String(*t, "path");
        if (!path || path->empty()) r.Fail("a " + kind + " gate needs a path");
        // A class gate may name a root alone ("pawn").
        const bool rootAlone = g.kind == Gate::Kind::Class && path->find('.') == std::string::npos && path->front() != '<';
        g.path = detail::ParseWith(r, rootAlone ? rules.root : rules.path, *path);
        g.unless = detail::Paths(r, rules, *t, "unless");
        g.unlessAny = detail::Paths(r, rules, *t, "unless_any");
        g.reason = r.String(*t, "reason").value_or(*path);
        const bool equals = g.kind == Gate::Kind::WhileEquals || g.kind == Gate::Kind::UnlessEquals;
        const bool compares = equals || g.kind == Gate::Kind::WhileAbove || g.kind == Gate::Kind::WhileBelow;
        // A key the kind does not read would load and check something other than the
        // profile says (value on a while_true meant as while_equals).
        if (!compares && r.Node(*t, "value")) r.Fail("a " + kind + " gate compares with nothing, so it takes no value");
        if (g.kind != Gate::Kind::ViewNear && (r.Node(*t, "max_cm") || r.Node(*t, "max_deg")))
            r.Fail("max_cm and max_deg are a view_near gate's, not a " + kind + " gate's");
        if (g.kind != Gate::Kind::Class && (r.Node(*t, "forbid") || r.Node(*t, "require")))
            r.Fail("forbid and require are a class gate's, not a " + kind + " gate's");
        const toml::node* named = r.Node(*t, "value");
        if (rules.enumValues && equals && named && named->is_string()) {
            g.valueName = *named->value<std::string>();
            if (g.valueName.empty()) r.Fail("a " + kind + " gate's value names no enum member");
        } else {
            const auto value = r.Number(*t, "value");
            if (equals || g.kind == Gate::Kind::WhileAbove || g.kind == Gate::Kind::WhileBelow) {
                if (!value) r.Fail("a " + kind + " gate needs a number value" + (rules.enumValues && equals ? " or an enum member's name" : ""));
                g.value = *value;
            }
        }
        g.maxCm = r.Number(*t, "max_cm").value_or(g.maxCm);
        g.maxDeg = r.Number(*t, "max_deg").value_or(g.maxDeg);
        if (!(g.maxCm > 0) || !(g.maxDeg > 0)) r.Fail("max_cm and max_deg must be above 0");
        g.forbid = r.Strings(*t, "forbid");
        g.require = r.Strings(*t, "require");
        if (g.kind == Gate::Kind::Class && g.forbid.empty() && g.require.empty()) r.Fail("a class gate needs forbid or require");
        const std::string unreadable = r.String(*t, "unreadable").value_or(std::string("block"));
        if (unreadable == "block") g.unreadable = Gate::Unreadable::Block;
        else if (unreadable == "pass") g.unreadable = Gate::Unreadable::Pass;
        else if (unreadable == "pass_if_missing") g.unreadable = Gate::Unreadable::PassIfMissing;
        else r.Fail("unreadable must be block, pass or pass_if_missing, not " + unreadable);
        g.pvp = ReadPvp(r, *t);
        g.cutscene = r.Bool(*t, "cutscene").value_or(false);
        g.conversation = r.Bool(*t, "conversation").value_or(false);
        if (g.conversation && !g.cutscene) r.Fail("a [[gate]] marked conversation is a cutscene the player stays in first person through, so it is marked cutscene too");
        if (g.pvp && g.cutscene) r.Fail("a [[gate]] marked pvp holds where another player could be fought, which CutsceneTracking must never lift, so it is not marked cutscene too");
        p.gates.push_back(std::move(g));
    }
    p.pvpGatesLifted = LiftPvpGates(p.anticheat, p.gates);
    if (const toml::table* t = r.Section("zoom")) {
        p.zoom.enabled = r.Bool(*t, "enabled").value_or(p.zoom.enabled);
        if (const auto base = r.String(*t, "base")) p.zoom.base = detail::ParseWith(r, rules.path, *base);
    }
    ReadPosition(r, p.position);
    if (const toml::table* t = r.Section("view")) {
        if (const auto yaw = r.String(*t, "yaw_mode")) {
            if (*yaw != "camera" && *yaw != "world") r.Fail("[view] yaw_mode must be camera or world, not " + *yaw);
            p.worldSpaceYaw = *yaw == "world";
        }
    }
    p.keepGameFov = ReadKeepGameFov(r, engine, draws);
    ReadHotkeys(r, p.hotkeys);
    for (const toml::table* t : r.List("follow")) {
        const auto component = r.String(*t, "component");
        if (!component) r.Fail("[[follow]] needs a component path");
        BasicFollow<Path> f;
        f.component = detail::ParseWith(r, rules.path, *component);
        ReadLightMultiplier(r, *t, p.lightMultiplier);
        p.follows.push_back(std::move(f));
    }
    if (const toml::table* t = r.Section("ads")) {
        BasicAds<Path> a;
        a.aiming = detail::Paths(r, rules, *t, "aiming", true);
        if (a.aiming.empty()) r.Fail("[ads] needs an aiming path, or a list of them");
        p.ads = std::move(a);
    }
    p.adsAbsent = ReadAdsAbsent(r, p.ads.has_value());
}

// The path of a backend whose profiles name nothing in the game.
struct NoPath {};

// ReadShared for such a backend. Every path a profile gives ([[gate]], [[follow]], [zoom]
// base, [ads] aiming) fails as "'<path>' is a path into the game, and <refusal>", so no
// gate, follow, zoom base or sights come back.
void ReadSharedNoPath(Reader& r, const char* engine, const std::string& refusal, Shared<NoPath>& p,
                      DrawsGameFov draws = DrawsGameFov::No);

// The ads feature line's reason when the backend reads no sights: what [absent]
// ads says the game lacks, else `otherwise`.
template <class Path>
std::string AdsOff(const Shared<Path>& p, const std::string& otherwise) {
    return p.adsAbsent.empty() ? otherwise : p.adsAbsent;
}

// The rows a profile read by ReadShared gives the game a default of its own for.
template <class Path>
GameDefaults Defaults(const Shared<Path>& p) {
    GameDefaults d = Defaults(p.hotkeys, p.lightMultiplier);
    for (const BasicGate<Path>& g : p.gates) d.cutscenes = d.cutscenes || g.cutscene;
    if (!d.cutscenes) d.cutscenesOff = NoCutsceneGate(p.gates);
    return d;
}

// What [game] product and files are checked against: the exe's folder and the
// ProductName in its version resource (empty when it has none).
struct ExeFacts {
    std::wstring directory;
    std::string product;
};
// The facts of the executable this process runs.
ExeFacts RunningExe();

// Whether [game] product matches the exe's ProductName (without case) and
// every [game] files entry is there beside it, as Headstart checks them
// (crates/headstart-core/src/profiled.rs). `facts` is filled from `exe` the first
// time a profile needs it, so a profile with neither key reads nothing.
bool ProductAndFilesHold(const std::string& product, const std::vector<std::string>& files,
                         std::optional<ExeFacts>& facts, const std::function<ExeFacts()>& exe);

// The profile for `exeName` in `dir`: <exe stem>.toml, else the one whose
// [game] exe or also_exe names it with its product matching and its files
// beside the exe, else nothing. The one chosen throws when its [game]
// anticheat names eac or battleye (RefuseAntiCheat). Two that both name it throw, as they do in
// Headstart (crates/headstart-core/src/profiled.rs). `parse` reads one file's text,
// named by its path; `exe` is asked only when a profile has product or files.
template <class Profile>
std::optional<Profile> Find(const std::wstring& dir, const std::wstring& exeName,
                            const std::function<Profile(const std::string& text, const std::string& source)>& parse,
                            const std::function<ExeFacts()>& exe = RunningExe);

std::string Narrow(const std::wstring& w);

// A profile source for the engine defaults, naming the <exe stem>.toml looked
// for in `dir` and the exe no profile names.
std::string EngineDefaultsSource(const std::wstring& dir, const std::wstring& exeName);

namespace detail {
std::string ReadFile(const std::wstring& path);
// Whether a [game] exe or also_exe pattern names `exeName`: without case, '*'
// for any run and '?' for one character, as Headstart's glob.
bool ExeMatches(const std::string& pattern, const std::wstring& exeName);
std::vector<std::wstring> ProfileFiles(const std::wstring& dir);
// Whether the [game] files entry `path` (names from the exe's folder split by
// '/', any '..' first, '*' and '?' as wildcards) is there beside it.
bool FileBeside(const std::wstring& exeDir, const std::string& path);
bool FilesPathValid(const std::string& path);
// The ProductName in the version resource of the module loaded at `module`, trimmed; empty
// when it has none. RunningExe reads the executable's image rather than its file: the Game
// Pass (GDK) builds of Kingdom Come: Deliverance I and II keep their executables where other
// processes may not open them (access denied, 2026-11-26).
std::string ModuleProductName(const void* module);
}  // namespace detail

template <class Profile>
std::optional<Profile> Find(const std::wstring& dir, const std::wstring& exeName,
                            const std::function<Profile(const std::string& text, const std::string& source)>& parse,
                            const std::function<ExeFacts()>& exe) {
    std::wstring stem = exeName;
    if (const std::size_t dot = stem.find_last_of(L'.'); dot != std::wstring::npos) stem.resize(dot);
    const std::wstring named = dir + L"\\" + stem + L".toml";
    for (const std::wstring& file : detail::ProfileFiles(dir))
        if (_wcsicmp(file.c_str(), named.c_str()) == 0) {
            Profile p = parse(detail::ReadFile(file), Narrow(file));
            RefuseAntiCheat(p.anticheat, p.source);
            return p;
        }
    std::optional<ExeFacts> facts;
    std::vector<Profile> found;
    for (const std::wstring& file : detail::ProfileFiles(dir)) {
        Profile p = parse(detail::ReadFile(file), Narrow(file));
        bool forExe = false;
        for (const std::string& e : p.exes) forExe = forExe || detail::ExeMatches(e, exeName);
        if (forExe && ProductAndFilesHold(p.product, p.files, facts, exe)) found.push_back(std::move(p));
    }
    if (found.size() > 1)
        throw std::runtime_error("profiles " + found[0].source + " and " + found[1].source + " both name " + Narrow(exeName) +
                                 "; tell them apart with [game] files or product");
    if (found.empty()) {
        RefuseAntiCheat(std::nullopt, "engine defaults");
        return std::nullopt;
    }
    RefuseAntiCheat(found.front().anticheat, found.front().source);
    return std::move(found.front());
}

}  // namespace uht::profile
