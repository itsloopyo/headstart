// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <sstream>
#include <stdexcept>
#include <utility>

namespace uht::ue2 {
namespace {

const profile::PathRules<Path> kRules{
    [](const std::string& text) { return ParsePath(text, false); },
    [](const std::string& text) { return ParsePath(text, true); },
};

// A path past its root, its error given as the profile's.
Path ReadPath(profile::Reader& r, const std::string& text) {
    try {
        return ParsePath(text, false);
    } catch (const std::invalid_argument& e) {
        r.Fail(e.what());
    }
}

void ReadGates(profile::Reader& r, Profile& p) {
    for (const Gate& g : p.gates)
        if (g.kind == Gate::Kind::ViewNear) r.Fail("a view_near gate is not read by the Unreal 1/2 backend; the view_target gate covers cameras");
    if (const toml::table* t = r.Section("gates")) {
        p.pausedGate = r.Bool(*t, "paused").value_or(p.pausedGate);
        p.viewTargetGate = r.Bool(*t, "view_target").value_or(p.viewTargetGate);
    }
}

void ReadView(profile::Reader& r, const toml::table& t, Profile& p) {
    p.cmPerUnit = r.Number(t, "cm_per_unit").value_or(p.cmPerUnit);
    if (!(p.cmPerUnit > 0)) r.Fail("[view] cm_per_unit must be above 0");
    if (const auto node = r.String(t, "scene_node")) {
        if (*node == "camera") p.cameraSceneNode = true;
        else if (*node != "player") r.Fail("[view] scene_node is \"player\" or \"camera\", not \"" + *node + "\"");
    }
    if (const auto matrices = r.String(t, "weapon_matrices")) {
        if (*matrices != "apart") r.Fail("[view] weapon_matrices is \"apart\" or left out, not \"" + *matrices + "\"");
        p.weaponApart = true;
    }
}

FlashClip ReadFlashClip(profile::Reader& r, const toml::table& t, const std::string& clip) {
    FlashClip f;
    f.clip = clip;
    if (f.clip.empty()) r.Fail("[reticle] flash_clip is empty; it names the crosshair's clip, as _root.centerBox.ReticleHolder");
    const auto need = [&](const char* key) {
        const std::optional<double> v = r.Number(t, key);
        if (!v) r.Fail(std::string(key).rfind("flash_also", 0) == 0 ? std::string("[reticle] flash_also needs ") + key : std::string("[reticle] flash_clip needs ") + key);
        return *v;
    };
    f.movie = r.String(t, "flash_movie").value_or(std::string{});
    if (f.movie.empty()) r.Fail("[reticle] flash_clip needs flash_movie, the name of the FlashMovie object that plays it");
    f.x = need("flash_x");
    f.y = need("flash_y");
    if (const std::optional<std::string> also = r.String(t, "flash_also")) {
        f.also = *also;
        if (f.also.empty()) r.Fail("[reticle] flash_also is empty; it names another clip that marks the aim");
        f.alsoX = need("flash_also_x");
        f.alsoY = need("flash_also_y");
    }
    if (const std::optional<double> height = r.Number(t, "flash_height")) {
        f.height = *height;
        if (!(f.height > 0)) r.Fail("[reticle] flash_height must be above 0");
    }
    if (r.Number(t, "flash_width"))
        r.Fail("[reticle] flash_width is not read: the clip's units across are as many per stage pixel as flash_height makes them down, "
               "and the movie's display report gives the stage's width on the screen");
    return f;
}

Reticle ReadReticle(profile::Reader& r, const toml::table& t) {
    const auto window = r.String(t, "window");
    const auto material = r.String(t, "material");
    const auto flashClip = r.String(t, "flash_clip");
    if (int(window.has_value()) + int(material.has_value()) + int(flashClip.has_value()) != 1)
        r.Fail("[reticle] needs one of window, the path to the crosshair's window, material, the path to the material it is drawn with, "
               "or flash_clip, the crosshair's clip in a gameswf movie");
    Reticle ret;
    if (flashClip) ret.flash = ReadFlashClip(r, t, *flashClip);
    if (window) {
        ret.window = ReadPath(r, *window);
        const Path::Segment& last = ret.window->segments.back();
        if (last.call || last.names.size() != 1)
            r.Fail("[reticle] window " + *window + " must end in one property of the window that holds the crosshair");
    }
    if (material) ret.material = ReadPath(r, *material);
    profile::ReadReticle(r, t, ret.shared);
    return ret;
}

// [[follow]] hook = "Class.Function", beside the shared keys of each follow.
void ReadFollowHooks(profile::Reader& r, Profile& p) {
    for (const toml::table* t : r.List("follow")) {
        const std::string hook = r.String(*t, "hook").value_or(std::string{});
        const std::size_t dot = hook.find('.');
        if (dot == std::string::npos || dot == 0 || dot + 1 == hook.size() || hook.find('.', dot + 1) != std::string::npos)
            r.Fail("[[follow]] needs hook = \"Class.Function\", the script function the component is turned for, not \"" + hook + "\"");
        p.followHooks.push_back({hook.substr(0, dot), hook.substr(dot + 1)});
    }
}

// The rotator a hook turns is written, so its path is properties alone.
void CheckFollowComponents(profile::Reader& r, const Profile& p) {
    for (const Follow& f : p.follows) {
        if (f.component.segments.empty()) r.Fail("[[follow]] component " + f.component.text + " names no property");
        for (const Path::Segment& s : f.component.segments)
            if (s.call || s.names.size() != 1)
                r.Fail("[[follow]] component " + f.component.text + " must be properties alone, each by one name, to be written");
    }
}

void ReadWorn(profile::Reader& r, Profile& p) {
    for (const toml::table* t : r.List("worn")) {
        const std::optional<std::string> actor = r.String(*t, "actor");
        if (!actor) r.Fail("[[worn]] needs actor, the path to the actor the head wears");
        Profile::Worn w{ReadPath(r, *actor)};
        if (const std::optional<std::string> pass = r.String(*t, "pass")) {
            if (*pass == "weapon") w.weaponPass = true;
            else if (*pass != "world") r.Fail("[[worn]] pass is \"world\" or \"weapon\", not \"" + *pass + "\"");
        }
        p.worn.push_back(std::move(w));
    }
}

// Three of pitch, yaw, roll, each once and each maybe negated: what the
// bone's own pitch, yaw and roll take of the head's turn.
void ReadHeadAxes(profile::Reader& r, const std::string& axes, int out[3]) {
    std::istringstream words(axes);
    std::string word;
    int n = 0, seen = 0;
    while (words >> word) {
        const bool negate = word[0] == '-';
        const std::string name = negate ? word.substr(1) : word;
        const int axis = name == "pitch" ? 0 : name == "yaw" ? 1 : name == "roll" ? 2 : -1;
        if (axis < 0 || n >= 3 || (seen & (1 << axis)))
            r.Fail("[head] axes \"" + axes + "\" must name pitch, yaw and roll once each, a - before one to turn it the other way");
        seen |= 1 << axis;
        out[n++] = negate ? -(axis + 1) : axis + 1;
    }
    if (n != 3) r.Fail("[head] axes \"" + axes + "\" must name pitch, yaw and roll once each");
}

Head ReadHead(profile::Reader& r, const toml::table& t) {
    Head h;
    h.bone = r.String(t, "bone").value_or(std::string{});
    const std::optional<std::string> actor = r.String(t, "actor");
    if (h.bone.empty() == !actor)
        r.Fail("[head] needs one of bone, the name of the player's head bone, or actor, the path to the head actor attached to the body");
    if (actor) h.actor = ReadPath(r, *actor);
    h.neck = r.String(t, "neck").value_or(std::string{});
    if (!h.neck.empty() && actor) r.Fail("[head] neck goes with bone, not actor");
    if (!h.neck.empty() && h.neck == h.bone) r.Fail("[head] neck names the head bone itself, " + h.bone);
    if (const std::optional<std::string> axes = r.String(t, "axes")) ReadHeadAxes(r, *axes, h.axes);
    const std::int64_t space = r.Integer(t, "space").value_or(0);
    if (space != 0 && space != 1 && space != 2) r.Fail("[head] space must be 0, 1 or 2, the Space argument SetBoneRotation takes");
    h.space = static_cast<int>(space);
    return h;
}

}  // namespace

bool SightsUp(const Value& v, const std::optional<double>& above) {
    if (!above) return v.Truthy();
    return (v.kind == Value::Kind::Int || v.kind == Value::Kind::Real) && v.Number() > *above;
}

Profile Parse(const std::string& text, const std::string& source) {
    profile::Reader r(text, source);
    Profile p;
    profile::ReadShared(r, "unreal2", kRules, p);
    ReadGates(r, p);
    if (const toml::table* t = r.Section("view")) ReadView(r, *t, p);
    if (const toml::table* t = r.Section("collision")) profile::ReadCollision(r, *t, p.collision);
    if (const toml::table* t = r.Section("reticle")) p.reticle = ReadReticle(r, *t);
    if (const toml::table* t = r.Section("ads")) p.adsAbove = r.Number(*t, "above");
    ReadFollowHooks(r, p);
    ReadWorn(r, p);
    if (const toml::table* t = r.Section("head")) p.head = ReadHead(r, *t);
    CheckFollowComponents(r, p);
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    const std::function<Profile(const std::string&, const std::string&)> parse = Parse;
    if (std::optional<Profile> found = profile::Find<Profile>(dir, exeName, parse)) return std::move(*found);
    Profile p;
    p.source = "engine defaults (no profile in " + profile::Narrow(dir) + " names " + profile::Narrow(exeName) + ")";
    return p;
}

}  // namespace uht::ue2
