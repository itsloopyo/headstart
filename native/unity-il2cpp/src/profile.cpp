// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <stdexcept>

#include "profile_shared.h"

namespace uht::unity::profile {
namespace {

using uht::profile::Reader;

MemberPath ParsePath(Reader& r, const std::string& text, const std::string& where) {
    try {
        return MemberPath::Parse(text);
    } catch (const std::invalid_argument& e) {
        r.Fail(where + ": " + e.what());
    }
}

std::optional<MemberPath> Path(Reader& r, const toml::table& t, const char* key) {
    const auto s = r.String(t, key);
    if (!s) return std::nullopt;
    return ParsePath(r, *s, key);
}

std::vector<MemberPath> Paths(Reader& r, const toml::table& t, const char* key, bool allowOne = false) {
    std::vector<MemberPath> out;
    for (const std::string& s : r.Strings(t, key, allowOne)) out.push_back(ParsePath(r, s, key));
    return out;
}

// A bone given as a name, or as a path when it has a dot or starts with '$'.
void Bone(Reader& r, const toml::table& t, const char* where, std::string& bone, std::optional<MemberPath>& path) {
    const std::string text = r.String(t, "bone").value_or(std::string("Head"));
    if (text.find('.') != std::string::npos || (!text.empty() && text[0] == '$')) {
        path = ParsePath(r, text, std::string(where) + " bone");
        bone.clear();
    } else {
        bone = text;
    }
}

std::optional<double> Limit(Reader& r, const toml::table& t, const char* key) {
    const auto v = r.Number(t, key);
    if (v && !(*v >= 0)) r.Fail(std::string("[position] ") + key + " must be 0 or above");
    return v;
}

// "Type.member" cut at its last dot; false unless there is a name on both sides of it.
bool CutAtLastDot(const std::string& text, std::string& type, std::string& member) {
    const std::size_t dot = text.find_last_of('.');
    if (dot == std::string::npos || dot == 0 || dot == text.size() - 1) return false;
    type = text.substr(0, dot);
    member = text.substr(dot + 1);
    return true;
}

// layers, exclude_layers and mask, which [aim] and [collision] take alike.
template <class Section>
void ReadLayers(Reader& r, const toml::table& t, const char* name, Section& s) {
    s.layers = r.Strings(t, "layers");
    s.excludeLayers = r.Strings(t, "exclude_layers");
    s.mask = Paths(r, t, "mask", true);
    if (!s.mask.empty() && !s.layers.empty()) r.Fail(std::string(name) + " takes layers or mask, not both");
}

Gate::Kind GateKind(Reader& r, const std::string& kind) {
    using K = Gate::Kind;
    if (kind == "while_true") return K::WhileTrue;
    if (kind == "while_false") return K::WhileFalse;
    if (kind == "while_equals") return K::WhileEquals;
    if (kind == "unless_equals") return K::UnlessEquals;
    if (kind == "while_above") return K::WhileAbove;
    if (kind == "while_below") return K::WhileBelow;
    if (kind == "class") return K::Class;
    if (kind == "view_near") return K::ViewNear;
    r.Fail("gate kind '" + kind +
           "' is not one of while_true, while_false, while_equals, unless_equals, while_above, while_below, class, view_near");
}

Gate::Unreadable GateUnreadable(Reader& r, const std::string& unreadable) {
    if (unreadable == "block") return Gate::Unreadable::Block;
    if (unreadable == "pass") return Gate::Unreadable::Pass;
    if (unreadable == "pass_if_missing") return Gate::Unreadable::PassIfMissing;
    r.Fail("unreadable must be block, pass or pass_if_missing, not " + unreadable);
}

// value: what an equals gate matches, the number an above or below gate is held to, and
// nothing for any other kind.
void ReadGateValue(Reader& r, const toml::table& t, const std::string& kind, Gate& g) {
    using K = Gate::Kind;
    const toml::node* value = r.Node(t, "value");
    if (g.kind == K::WhileEquals || g.kind == K::UnlessEquals) {
        const std::string need = "a " + kind + " gate needs a value: a number or an enum member's name, or a list of them";
        auto add = [&](const toml::node& n) {
            if (n.is_number()) g.values.emplace_back(*n.value<double>());
            else if (n.is_string()) g.values.emplace_back(*n.value<std::string>());
            else r.Fail(need);
        };
        if (value && value->is_array()) {
            for (const toml::node& n : *value->as_array()) add(n);
        } else if (value) {
            add(*value);
        }
        if (g.values.empty()) r.Fail(need);
    } else if (g.kind == K::WhileAbove || g.kind == K::WhileBelow) {
        if (!value || !value->is_number()) r.Fail("a " + kind + " gate needs a number value");
        g.number = *value->value<double>();
    } else if (value) {
        r.Fail("a " + kind + " gate takes no value");
    }
}

Gate ReadGate(Reader& r, const toml::table& t) {
    Gate g;
    const std::string kind = r.String(t, "kind").value_or(std::string{});
    g.kind = GateKind(r, kind);
    const auto path = r.String(t, "path");
    if (!path) r.Fail("a " + kind + " gate needs a path");
    g.path = ParsePath(r, *path, "[[gate]] path");
    g.reason = r.String(t, "reason").value_or(*path);
    g.unless = Paths(r, t, "unless");
    g.unlessAny = Paths(r, t, "unless_any");
    ReadGateValue(r, t, kind, g);
    g.maxCm = r.Number(t, "max_cm").value_or(g.maxCm);
    g.maxDeg = r.Number(t, "max_deg").value_or(g.maxDeg);
    if (!(g.maxCm > 0) || !(g.maxDeg > 0)) r.Fail("max_cm and max_deg must be above 0");
    g.require = r.Strings(t, "require");
    g.forbid = r.Strings(t, "forbid");
    if (g.kind == Gate::Kind::Class && g.require.empty() && g.forbid.empty()) r.Fail("a class gate needs forbid or require");
    g.unreadable = GateUnreadable(r, r.String(t, "unreadable").value_or(std::string("block")));
    g.pvp = uht::profile::ReadPvp(r, t);
    g.cutscene = r.Bool(t, "cutscene").value_or(false);
    g.conversation = r.Bool(t, "conversation").value_or(false);
    g.flatOnly = r.Bool(t, "flat_only").value_or(false);
    if (g.pvp && g.flatOnly) r.Fail("a [[gate]] marked pvp holds where another player could be fought, in a headset too, so it is not marked flat_only too");
    if (g.conversation && !g.cutscene) r.Fail("a [[gate]] marked conversation is a cutscene the player stays in first person through, so it is marked cutscene too");
    if (g.pvp && g.cutscene) r.Fail("a [[gate]] marked pvp holds where another player could be fought, which CutsceneTracking must never lift, so it is not marked cutscene too");
    return g;
}

void ReadView(Reader& r, Profile& p) {
    if (const toml::table* t = r.Section("view")) {
        if (const auto yaw = r.String(*t, "yaw_mode")) {
            if (*yaw != "camera" && *yaw != "world") r.Fail("[view] yaw_mode must be camera or world, not " + *yaw);
            p.worldSpaceYaw = *yaw == "world";
        }
    }
    p.keepGameFov = uht::profile::ReadKeepGameFov(r, kEngine, uht::profile::DrawsGameFov::Yes);
}

void ReadCameraYaw(Reader& r, Profile& p) {
    for (const toml::table* t : r.List("camera_yaw")) {
        Gate g = ReadGate(r, *t);
        const std::string where = "[[camera_yaw]] " + g.path.text;
        if (g.pvp || g.cutscene || g.flatOnly) r.Fail(where + ": pvp, cutscene and flat_only mark what holds the pose, which camera yaw does not");
        auto onItem = [](const MemberPath& m) { return m.root == MemberPath::Root::Backend && m.rootName == "item"; };
        bool item = onItem(g.path);
        for (const auto* list : {&g.unless, &g.unlessAny})
            for (const MemberPath& m : *list) item = item || onItem(m);
        if (item) r.Fail(where + ": $item is a [players] item, which camera yaw does not read");
        p.cameraYaw.push_back(std::move(g));
    }
}

void ReadGates(Reader& r, Profile& p) {
    if (const toml::table* t = r.Section("gates")) {
        p.cursorGate = r.Bool(*t, "cursor").value_or(true);
        p.cursorUnless = Paths(r, *t, "cursor_unless");
        p.pausedGate = r.Bool(*t, "paused").value_or(true);
        if (t->contains("scenes")) p.scenes = r.Strings(*t, "scenes");
    }
    for (const toml::table* t : r.List("gate")) p.gates.push_back(ReadGate(r, *t));
    p.pvpGatesLifted = uht::profile::LiftPvpGates(p.anticheat, p.gates);
}

void ReadCamera(Reader& r, Profile& p) {
    const toml::table* t = r.Section("camera");
    if (!t) return;
    p.camera.path = Path(r, *t, "path");
    p.camera.elseMain = r.Bool(*t, "else_main").value_or(false);
    if (p.camera.elseMain && !p.camera.path) r.Fail("[camera] else_main needs a path to fall back from");
    p.camera.mirror = Paths(r, *t, "mirror");
    p.camera.children = r.Bool(*t, "children").value_or(false);
    p.camera.minNearClip = r.Number(*t, "min_near_clip_m").value_or(0);
    if (p.camera.minNearClip < 0) r.Fail("[camera] min_near_clip_m must not be below 0");
}

void ReadApply(Reader& r, Profile& p) {
    const toml::table* t = r.Section("apply");
    if (!t) return;
    const auto mode = r.String(*t, "mode");
    if (!mode) return;
    if (*mode == "view_matrix") p.apply = ApplyMode::ViewMatrix;
    else if (*mode == "transform") p.apply = ApplyMode::Transform;
    else if (*mode == "transform_relative") p.apply = ApplyMode::TransformRelative;
    else r.Fail("[apply] mode must be view_matrix, transform or transform_relative, not " + *mode);
}

void ReadAim(Reader& r, Profile& p) {
    const toml::table* t = r.Section("aim");
    if (!t) return;
    Aim& a = p.aim;
    ReadLayers(r, *t, "[aim]", a);
    a.triggers = r.Bool(*t, "triggers").value_or(false);
    a.minDistanceM = r.Number(*t, "min_distance_m").value_or(a.minDistanceM);
    a.maxDistanceM = r.Number(*t, "max_distance_m").value_or(a.maxDistanceM);
    if (!(a.minDistanceM >= 0) || !(a.maxDistanceM > a.minDistanceM)) r.Fail("[aim] needs 0 <= min_distance_m < max_distance_m");
    a.skip = Path(r, *t, "skip");
    a.target = Path(r, *t, "target");
}

void ReadReticle(Reader& r, Profile& p) {
    const toml::table* t = r.Section("reticle");
    if (!t) return;
    Reticle rt;
    rt.elements = Paths(r, *t, "elements");
    rt.hide = Paths(r, *t, "hide");
    rt.dot = r.Bool(*t, "dot").value_or(false);
    rt.distanceM = r.Number(*t, "distance_m").value_or(100);
    if (!(rt.distanceM > 0)) r.Fail("[reticle] distance_m must be above 0");
    const auto pointer = r.String(*t, "pointer");
    const auto pointerMethod = r.String(*t, "pointer_method");
    if (pointer || pointerMethod) {
        Pointer drawn;
        if (!pointer || !CutAtLastDot(*pointer, drawn.type, drawn.field))
            r.Fail("[reticle] pointer must be Type.field, the field the game draws its pointer from");
        if (!pointerMethod || pointerMethod->empty() || pointerMethod->find('.') != std::string::npos)
            r.Fail("[reticle] pointer needs pointer_method, the name of the method on its type that draws the pointer");
        drawn.method = *pointerMethod;
        rt.pointer = std::move(drawn);
    }
    if (rt.elements.empty() && !rt.dot && !rt.pointer) r.Fail("[reticle] needs elements, a pointer, or dot = true");
    p.reticle = std::move(rt);
}

void ReadCollision(Reader& r, Profile& p) {
    const toml::table* t = r.Section("collision");
    if (!t) return;
    uht::profile::ReadCollision(r, *t, p.collision);
    ReadLayers(r, *t, "[collision]", p.collision);
    p.collision.skip = Path(r, *t, "skip");
}

void ReadZoom(Reader& r, Profile& p) {
    const toml::table* t = r.Section("zoom");
    if (!t) return;
    p.zoom.enabled = r.Bool(*t, "enabled").value_or(true);
    p.zoom.base = Path(r, *t, "base");
}

void ReadFollows(Reader& r, Profile& p) {
    for (const toml::table* t : r.List("follow")) {
        const auto component = Path(r, *t, "component");
        if (!component) r.Fail("[[follow]] needs a component path");
        uht::profile::ReadLightMultiplier(r, *t, p.lightMultiplier);
        p.follows.push_back(Follow{*component});
    }
}

void ReadAds(Reader& r, Profile& p) {
    if (const toml::table* t = r.Section("ads")) {
        Ads a;
        a.aiming = Paths(r, *t, "aiming", true);
        if (a.aiming.empty()) r.Fail("[ads] needs aiming");
        p.ads = std::move(a);
    }
    p.adsAbsent = uht::profile::ReadAdsAbsent(r, p.ads.has_value());
}

void ReadWeapon(Reader& r, Profile& p) {
    const toml::table* t = r.Section("weapon");
    if (!t) return;
    Weapon w;
    w.cameras = Paths(r, *t, "cameras", true);
    const auto pass = r.String(*t, "pass");
    if (w.cameras.empty() == !pass) r.Fail("[weapon] needs cameras or pass, one of the two");
    if (pass && !CutAtLastDot(*pass, w.passType, w.passMethod)) r.Fail("[weapon] pass must be Type.Method");
    p.weapon = std::move(w);
}

void ReadPosition(Reader& r, Profile& p) {
    uht::profile::Position position;
    uht::profile::ReadPosition(r, position);
    p.positionOnHorizon = position.horizon;
    const toml::table* t = r.Section("position");
    if (!t) return;
    p.limits.x = Limit(r, *t, "limit_x_m");
    p.limits.up = Limit(r, *t, "limit_up_m");
    p.limits.down = Limit(r, *t, "limit_down_m");
    p.limits.forward = Limit(r, *t, "limit_forward_m");
    p.limits.back = Limit(r, *t, "limit_back_m");
}

void ReadAxes(Reader& r, Profile& p) {
    const toml::table* t = r.Section("axes");
    if (!t) return;
    p.axes.pivotForwardM = r.Number(*t, "pivot_forward_m").value_or(0);
}

void ReadHotkeys(Reader& r, Profile& p) {
    const toml::table* t = r.Section("hotkeys");
    if (!t) return;
    p.hotkeys.toggle = r.String(*t, "toggle").value_or(std::string{});
    p.hotkeys.cycleTrackingMode = r.String(*t, "cycle_tracking_mode").value_or(std::string{});
    p.hotkeys.yawMode = r.String(*t, "yaw_mode").value_or(std::string{});
    p.hotkeys.firstPerson = r.String(*t, "first_person").value_or(std::string{});
}

void ReadHead(Reader& r, Profile& p) {
    const toml::table* t = r.Section("head");
    if (!t) return;
    Head& h = p.head;
    h.present = true;
    h.enabled = r.Bool(*t, "enabled").value_or(true);
    h.animator = Path(r, *t, "animator");
    Bone(r, *t, "[head]", h.bone, h.bonePath);
    h.multiplier = r.Number(*t, "multiplier").value_or(1);
}

void ReadScopes(Reader& r, Profile& p) {
    for (const toml::table* t : r.List("scope")) {
        Scope s;
        if (!CutAtLastDot(r.String(*t, "method").value_or(std::string{}), s.type, s.method)) r.Fail("[[scope]] method must be Type.Method");
        const std::string view = r.String(*t, "view").value_or(std::string{});
        if (view == "clean") s.view = Scope::View::Clean;
        else if (view == "tracked") s.view = Scope::View::Tracked;
        else if (view == "head_direction") s.view = Scope::View::HeadDirection;
        else r.Fail("[[scope]] view must be clean, tracked or head_direction");
        s.unless = Paths(r, *t, "unless");
        if (!s.unless.empty() && s.view != Scope::View::HeadDirection) r.Fail("[[scope]] unless is for view = \"head_direction\"");
        s.eachEye = r.Bool(*t, "each_eye").value_or(false);
        if (s.eachEye && s.view != Scope::View::Tracked) r.Fail("[[scope]] each_eye is for view = \"tracked\"");
        s.fillsView = r.Bool(*t, "fills_view").value_or(false);
        if (s.fillsView && !s.eachEye) r.Fail("[[scope]] fills_view goes with each_eye = true");
        s.onHud = r.Bool(*t, "on_hud").value_or(false);
        if (s.onHud && (s.eachEye || s.view != Scope::View::Tracked)) r.Fail("[[scope]] on_hud is for view = \"tracked\", without each_eye");
        p.scopes.push_back(std::move(s));
    }
}

void ReadHide(Reader& r, Profile& p) {
    const toml::table* t = r.Section("hide");
    if (!t) return;
    std::vector<MemberPath> under = Paths(r, *t, "under", true);
    std::vector<std::string> names = r.Strings(*t, "names");
    if (under.empty()) r.Fail("[hide] needs under: the path the meshes are under, or a list of them");
    if (t->contains("names") && names.empty()) r.Fail("[hide] names is an empty list: name the meshes, or leave it out to hide every one under the paths");
    p.hide = Hide{std::move(under), std::move(names)};
}

void ReadPutAway(Reader& r, Profile& p) {
    for (const toml::table* t : r.List("put_away")) {
        PutAway a;
        a.gate = ReadGate(r, *t);
        const auto under = r.String(*t, "under");
        if (!under) r.Fail("a [[put_away]] needs under: the path to what is put away");
        a.under = ParsePath(r, *under, "[[put_away]] under");
        if (a.gate.pvp || a.gate.cutscene || a.gate.flatOnly) r.Fail("[[put_away]] " + *under + ": pvp, cutscene and flat_only mark what holds the pose, which this does not");
        p.putAway.push_back(std::move(a));
    }
}

void ReadWidescreen(Reader& r, Profile& p) {
    const toml::table* t = r.Section("widescreen");
    if (!t) return;
    Widescreen w{Paths(r, *t, "bars", true)};
    if (w.bars.empty()) r.Fail("[widescreen] needs bars: the path to the game's own bars, or a list of them");
    p.widescreen = std::move(w);
}

void ReadStereo(Reader& r, Profile& p) {
    const toml::table* t = r.Section("stereo");
    if (!t) return;
    p.stereo.screenM = r.Number(*t, "screen_m").value_or(p.stereo.screenM);
    if (!(p.stereo.screenM > 0)) r.Fail("[stereo] screen_m must be above 0");
    p.stereo.off = r.String(*t, "off");
    if (p.stereo.off && p.stereo.off->find_first_not_of(" \t\r\n") == std::string::npos) r.Fail("[stereo] off must say why 3D is not drawn in this game");
}

void ReadVr(Reader& r, Profile& p) {
    if (const toml::table* game = r.Section("game")) p.sharedPicture = r.String(*game, "local_players").value_or(std::string{}).starts_with("shared:");
    const toml::table* t = r.Section("vr");
    if (!t) return;
    const toml::node* scale = r.Node(*t, "scale");
    if (scale && scale->is_string()) p.vr.scalePath = ParsePath(r, *scale->value<std::string>(), "[vr] scale");
    else p.vr.scale = r.Number(*t, "scale").value_or(p.vr.scale);
    if (!(p.vr.scale > 0)) r.Fail("[vr] scale must be above 0");
    p.vr.centred = r.Bool(*t, "centred").value_or(false);
    p.vr.glass = Paths(r, *t, "glass");
    const auto up = r.String(*t, "up");
    p.vr.upGiven = up.has_value();
    if (!up || *up == "world") return;
    if (*up == "camera") {
        p.vr.up = Vr::Up::Camera;
        return;
    }
    p.vr.up = Vr::Up::Path;
    p.vr.upPath = ParsePath(r, *up, "[vr] up");
}

void ReadEyeOffset(Reader& r, const toml::table& t, std::array<double, 3>& offset) {
    const toml::node* o = r.Node(t, "eye_offset_m");
    if (!o) return;
    const toml::array* a = o->as_array();
    if (!a || a->size() != offset.size()) r.Fail("[first_person] eye_offset_m must be [right, up, forward] in metres");
    for (std::size_t i = 0; i < offset.size(); ++i) {
        if (!(*a)[i].is_number()) r.Fail("[first_person] eye_offset_m must be [right, up, forward] in metres");
        offset[i] = *(*a)[i].value<double>();
    }
}

void ReadFirstPerson(Reader& r, Profile& p) {
    const toml::table* t = r.Section("first_person");
    if (!t) return;
    const std::string eye = r.String(*t, "eye").value_or("bone");
    if (eye != "bone" && eye != "game") r.Fail("[first_person] eye must be \"bone\" or \"game\"");
    const auto body = Path(r, *t, "body");
    FirstPerson f;
    f.gameEye = eye == "game";
    if (f.gameEye) {
        if (body || t->contains("bone") || t->contains("eye_offset_m"))
            r.Fail("[first_person] eye = \"game\" takes the eye from the game's own camera, so body, bone and eye_offset_m are not read");
    } else {
        if (!body) r.Fail("[first_person] needs body, the path to the character");
        f.body = *body;
        Bone(r, *t, "[first_person]", f.bone, f.bonePath);
    }
    ReadEyeOffset(r, *t, f.eyeOffsetM);
    f.fov = r.Number(*t, "fov").value_or(0);
    if (f.fov < 0 || f.fov >= 180) r.Fail("[first_person] fov must be above 0 and below 180, or left out to keep the game's");
    f.nearClipM = r.Number(*t, "near_clip_m").value_or(f.nearClipM);
    if (!(f.nearClipM > 0)) r.Fail("[first_person] near_clip_m must be above 0");
    f.startOn = r.Bool(*t, "start_on").value_or(true);
    p.firstPerson = std::move(f);
}

void ReadPlayers(Reader& r, Profile& p) {
    const toml::table* t = r.Section("players");
    if (!t) return;
    Players pl;
    const auto cameras = Path(r, *t, "cameras");
    const auto index = Path(r, *t, "index");
    if (!cameras || !index) r.Fail("[players] needs cameras and index");
    pl.cameras = *cameras;
    pl.index = *index;
    const bool hasCamera = r.Node(*t, "camera") != nullptr;
    pl.camera = Paths(r, *t, "camera", true);
    if (hasCamera && pl.camera.empty())
        r.Fail("[players] camera is an empty list: give one path or several, or leave it out to take the item as the camera");
    pl.reticle = Path(r, *t, "reticle");
    const double count = r.Number(*t, "count").value_or(0);
    // The shared trackers open one port per player, at most uht::view::Trackers::kMaxPlayers (4).
    if (!(count >= 2 && count <= 4) || count != static_cast<double>(static_cast<int>(count)))
        r.Fail("[players] count must be a whole number from 2 to 4 for the IL2CPP backend");
    pl.count = static_cast<int>(count);
    const double first = r.Number(*t, "first").value_or(0);
    if (!(first == 0 || first == 1)) r.Fail("[players] first must be 0 or 1, the index player one reads");
    pl.first = static_cast<int>(first);
    p.players = std::move(pl);
}

// Marks the gates read on each player's own item ($item), and refuses what only such a gate can do.
void MarkPerPlayerGates(Reader& r, Profile& p) {
    auto onItem = [](const MemberPath& m) { return m.root == MemberPath::Root::Backend && m.rootName == "item"; };
    for (Gate& g : p.gates) {
        g.perPlayer = onItem(g.path);
        if (g.flatOnly && p.players) r.Fail("[[gate]] " + g.path.text + ": flat_only is not for a game with [players]: its other players' heads are on the flat screen while the headset is on");
        if (!g.perPlayer) {
            for (const auto* list : {&g.unless, &g.unlessAny})
                for (const MemberPath& m : *list)
                    if (onItem(m))
                        r.Fail("[[gate]] " + g.path.text + ": unless " + m.text +
                               " reads a [players] item, which only a gate whose path starts at $item has");
            continue;
        }
        if (!p.players) r.Fail("[[gate]] " + g.path.text + ": $item is a [players] item, so a gate on it needs [players]");
        if (g.kind == Gate::Kind::ViewNear) r.Fail("[[gate]] " + g.path.text + ": a view_near gate measures player one's view, not one on $item");
    }
}

VRisingCamera ReadVRisingCamera(Reader& r, const toml::table& t) {
    const std::string where = std::string("[[module]] ") + kVRisingCamera;
    VRisingCamera v;
    v.lookAtUpM = r.Number(t, "look_at_up_m").value_or(v.lookAtUpM);
    v.lookAtForwardM = r.Number(t, "look_at_forward_m").value_or(v.lookAtForwardM);
    if (!(v.lookAtUpM >= 0 && v.lookAtUpM <= 3)) r.Fail(where + " look_at_up_m must be 0 to 3 metres");
    if (!(v.lookAtForwardM >= 0 && v.lookAtForwardM <= 3)) r.Fail(where + " look_at_forward_m must be 0 to 3");
    return v;
}

TrailmakersCamera ReadTrailmakersCamera(Reader& r, const toml::table& t) {
    const std::string where = std::string("[[module]] ") + kTrailmakersCamera;
    TrailmakersCamera c;
    c.eyeUpM = r.Number(t, "eye_up_m").value_or(c.eyeUpM);
    c.eyeForwardM = r.Number(t, "eye_forward_m").value_or(c.eyeForwardM);
    if (!(c.eyeUpM >= -0.5 && c.eyeUpM <= 0.5)) r.Fail(where + " eye_up_m must be -0.5 to 0.5 metres");
    if (!(c.eyeForwardM >= 0 && c.eyeForwardM <= 0.5)) r.Fail(where + " eye_forward_m must be 0 to 0.5 metres");
    return c;
}

void ReadModules(Reader& r, Profile& p) {
    for (const toml::table* t : r.List("module")) {
        const auto name = r.String(*t, "name");
        if (!name || name->empty()) r.Fail("[[module]] needs a name");
        if (*name == kVRisingCamera) {
            if (p.vrisingCamera) r.Fail("[[module]] " + *name + " is given twice");
            p.vrisingCamera = ReadVRisingCamera(r, *t);
            continue;
        }
        if (*name == kTrailmakersCamera) {
            if (p.trailmakersCamera) r.Fail("[[module]] " + *name + " is given twice");
            p.trailmakersCamera = ReadTrailmakersCamera(r, *t);
            continue;
        }
        // A module's own keys are its own; the module that reads them is code in a backend.
        for (const auto& [key, node] : *t) r.Node(*t, std::string(key.str()).c_str());
        p.modules.push_back(*name);
    }
}

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    p.source = source;
    uht::profile::ReadGame(r, kEngine, p.name, p.exes, p.product, p.files, p.anticheat);
    ReadView(r, p);
    ReadGates(r, p);
    ReadCameraYaw(r, p);
    ReadCamera(r, p);
    ReadApply(r, p);
    ReadAim(r, p);
    ReadReticle(r, p);
    ReadCollision(r, p);
    ReadZoom(r, p);
    ReadFollows(r, p);
    ReadAds(r, p);
    ReadWeapon(r, p);
    ReadPosition(r, p);
    ReadAxes(r, p);
    ReadHotkeys(r, p);
    ReadHead(r, p);
    ReadScopes(r, p);
    ReadHide(r, p);
    ReadPutAway(r, p);
    ReadWidescreen(r, p);
    ReadStereo(r, p);
    ReadVr(r, p);
    ReadFirstPerson(r, p);
    ReadPlayers(r, p);
    if (p.players && p.players->reticle && p.aim.target)
        r.Fail("[aim] target reads player one's state, so it cannot aim the other players' [players] reticle");
    MarkPerPlayerGates(r, p);
    if (!p.firstPerson && !p.hotkeys.firstPerson.empty()) r.Fail("[hotkeys] first_person needs a [first_person] section");
    ReadModules(r, p);
    if (p.aim.target && !p.reticle && !p.ads) r.Fail("[aim] target needs [reticle] or [ads]: the aim is traced only for them");
    if (p.vrisingCamera && p.trailmakersCamera)
        r.Fail("[[module]] " + std::string(kVRisingCamera) + " and " + kTrailmakersCamera + " are each one game's eye, so a profile has one of them");
    if (p.firstPerson && p.firstPerson->gameEye && !p.vrisingCamera && !p.trailmakersCamera)
        r.Fail("[first_person] eye = \"game\" needs a [[module]] that moves the game's camera to the eye (" + std::string(kVRisingCamera) + " or " + kTrailmakersCamera + ")");
    if ((p.vrisingCamera || p.trailmakersCamera) && !(p.firstPerson && p.firstPerson->gameEye))
        r.Fail("[[module]] " + std::string(p.vrisingCamera ? kVRisingCamera : kTrailmakersCamera) + " is the eye of [first_person] eye = \"game\", so it needs that section");
    r.Finish();
    return p;
}

std::string Unsupported(const Profile& p) {
    if (!p.modules.empty()) return "the IL2CPP backend has no module " + p.modules[0];
    if (p.players && p.firstPerson) return "[players] with [first_person] is not done by the IL2CPP backend yet";
    if (p.players && p.camera.path) return "[players] names every player's camera, player one's too, so [camera] path is not read; leave it out";
    if (p.players && p.hide) return "[players] with [hide] is not done by the IL2CPP backend yet (it would hide player one's head from every player)";
    if (p.players && !p.putAway.empty()) return "[players] with [[put_away]] is not done by the IL2CPP backend yet (it would hide what one player put away from every player)";
    if (p.players && !p.camera.mirror.empty()) return "[players] with [camera] mirror is not done by the IL2CPP backend yet";
    if (p.players && !p.cameraYaw.empty()) return "[players] with [[camera_yaw]] is not done by the IL2CPP backend yet";
    if (p.players && p.weapon) return "[players] with [weapon] is not done by the IL2CPP backend yet";
    if (p.camera.children) return "[camera] children is not done by the IL2CPP backend yet";
    if (p.collision.skip) return "[collision] skip is not done by the IL2CPP backend; leave the player's colliders out with the mask";
    if (p.aim.skip) return "[aim] skip is not done by the IL2CPP backend; leave the player's colliders out with the mask";
    if (p.reticle && !p.reticle->hide.empty()) return "[reticle] hide is not done by the IL2CPP backend yet";
    return {};
}

std::string NoInside(const Profile& p) {
    if (p.sharedPicture) return "it draws one picture for all the players on this PC";
    if (p.worldSpaceYaw == false && !p.vr.upGiven) return "its profile does not say which way is up for them ([vr] up, with [view] yaw_mode = \"camera\")";
    return {};
}

bool CameraSaysUp(const Vr& vr, bool cameraYawHolds) { return vr.up == Vr::Up::Camera || (cameraYawHolds && !vr.upGiven); }

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    std::optional<Profile> p = uht::profile::Find<Profile>(dir, exeName, Parse);
    return p ? std::move(*p) : Profile{};
}

}  // namespace uht::unity::profile
