// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_profile.h"

#include <cmath>
#include <cstring>
#include <initializer_list>
#include <stdexcept>
#include <vector>

#include "hud_scale_names.h"

namespace uht::cry::profile {
namespace {

// A table nested in another, which the shared reader does not track: every
// key it has must be one of `known`.
const toml::table& Nested(uht::profile::Reader& r, const toml::node& node, const std::string& where,
                          std::initializer_list<const char*> known) {
    const toml::table* t = node.as_table();
    if (!t) r.Fail(where + " must be a table");
    for (const auto& [key, value] : *t) {
        bool ok = false;
        for (const char* k : known) ok = ok || key.str() == k;
        if (!ok) r.Fail(where + " has no key '" + std::string(key.str()) + "'");
    }
    return *t;
}

std::uint32_t U32(uht::profile::Reader& r, const toml::node* node, const std::string& where) {
    const auto v = node ? node->value<std::int64_t>() : std::nullopt;
    if (!v || *v < 0 || *v > 0xFFFFFFFFll) r.Fail(where + " must be a number from 0 to 0xFFFFFFFF");
    return static_cast<std::uint32_t>(*v);
}

bool CVarName(const std::string& text) {
    if (text.empty()) return false;
    for (const char c : text)
        if (!(c == '_' || c == '.' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return false;
    return true;
}

CVarHold ParseCVar(uht::profile::Reader& r, const toml::table& t) {
    CVarHold h;
    h.name = r.String(t, "name").value_or(std::string{});
    if (!CVarName(h.name)) r.Fail("a [[cvar]] needs a name, a console variable's (letters, digits, _ and .)");
    const std::string at = "[[cvar]] " + h.name;
    h.value = r.Number(t, "value");
    h.follow = r.String(t, "follow").value_or(std::string{});
    h.once = r.Bool(t, "once").value_or(false);
    h.fov = r.Bool(t, "fov").value_or(false);
    if (const auto eyes = r.String(t, "eyes")) {
        if (*eyes != "both" && *eyes != "vr") r.Fail(at + " eyes is \"both\" (3D and VR) or \"vr\"");
        if (h.once || h.fov) r.Fail(at + " eyes holds it while two eyes are drawn, which once and fov do not go by");
        h.eyes = *eyes == "vr" ? Eyes::Vr : Eyes::Stereo;
    }
    if (h.value.has_value() == !h.follow.empty()) r.Fail(at + " needs one of value and follow");
    if (!h.follow.empty() && !CVarName(h.follow)) r.Fail(at + " follow must name a console variable");
    if (h.once && !h.follow.empty()) r.Fail(at + " once sets a value, and follow is held");
    if (h.fov && h.follow.empty()) r.Fail(at + " fov draws a followed FOV as GameFov does, so it needs follow");
    return h;
}

// A C++ class name, `ns::Class`, as MSVC's RTTI decorates it: `Class@ns`.
std::string Decorated(uht::profile::Reader& r, const std::string& name, const std::string& where) {
    std::vector<std::string> parts;
    for (std::size_t at = 0;;) {
        const std::size_t next = name.find("::", at);
        parts.push_back(name.substr(at, next == std::string::npos ? std::string::npos : next - at));
        if (next == std::string::npos) break;
        at = next + 2;
    }
    std::string out;
    for (auto part = parts.rbegin(); part != parts.rend(); ++part) {
        bool ok = !part->empty();
        for (const char c : *part)
            ok = ok && (c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'));
        if (!ok) r.Fail(where + " must be a C++ class name such as wh::entitymodule::C_ActorShootingExpansion, not '" + name + "'");
        out += (out.empty() ? "" : "@") + *part;
    }
    return out;
}

Recipe ParseRecipe(uht::profile::Reader& r, const toml::node& node, const std::string& where) {
    const toml::table& t = Nested(r, node, where, {"recipe", "expansion", "state", "expression"});
    const auto recipe = t.get("recipe") ? t.get("recipe")->value<std::string>() : std::nullopt;
    if (!recipe || (*recipe != "expansion_state" && *recipe != "lua"))
        r.Fail(where + " needs recipe = \"expansion_state\" or \"lua\"");
    Recipe out;
    if (*recipe == "lua") {
        if (t.get("expansion") || t.get("state")) r.Fail(where + " is a Lua expression, so it has no expansion or state");
        const auto expr = t.get("expression") ? t.get("expression")->value<std::string>() : std::nullopt;
        if (!expr || expr->find_first_not_of(" \t") == std::string::npos)
            r.Fail(where + " needs expression, the Lua expression the value is");
        for (const char c : *expr)
            if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7E)
                r.Fail(where + " expression must be one line of printable ASCII");
        // The backend runs every value in one chunk on one line, so a comment
        // or a long bracket would swallow the rest of it.
        if (expr->find("--") != std::string::npos || expr->find("[[") != std::string::npos || expr->find("]]") != std::string::npos)
            r.Fail(where + " expression must not hold a Lua comment (--) or long bracket ([[ ]])");
        out.lua = *expr;
        return out;
    }
    if (t.get("expression")) r.Fail(where + " is an expansion state, so it has no expression");
    for (const auto& [key, field] : {std::pair{"expansion", &out.expansion}, std::pair{"state", &out.state}}) {
        const auto name = t.get(key) ? t.get(key)->value<std::string>() : std::nullopt;
        if (!name) r.Fail(where + " needs " + key + ", a class name");
        *field = Decorated(r, *name, where + " " + key);
    }
    return out;
}

// A path names a value the engine gives or a [values] recipe finds.
Path ValueName(const std::string& text) {
    if (text.empty()) throw std::invalid_argument("a path names a value, and this one is empty");
    for (const char c : text)
        if (!(c == '_' || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')))
            throw std::invalid_argument("'" + text + "' is not a value name (lower case letters, digits and _)");
    // The backend's own console variables are uht_v__<name> (cry1_view.cpp).
    if (text.front() == '_') throw std::invalid_argument("'" + text + "' starts with _, which names are not to");
    return text;
}

using uht::profile::Reader;

void RefuseOtherEngines(Reader& r, const Profile& p) {
    for (const Gate& g : p.gates)
        if (g.kind == Gate::Kind::Class || g.kind == Gate::Kind::ViewNear)
            r.Fail("class and view_near gates read a game object, and CryEngine gates read values");
    for (const Gate& g : p.gates)
        if (g.unreadable == Gate::Unreadable::PassIfMissing)
            r.Fail("unreadable = pass_if_missing tells a missing name from a null link, and a CryEngine value has no names");
    if (!p.follows.empty())
        r.Fail("[[follow]] names a component, which CryEngine cannot; a head-mounted light is [light] component and brightness");
    if (p.zoom.base) r.Fail("[zoom] base is not read by the CryEngine backend");
}

void ReadLight(Reader& r, const toml::table& t, Profile& p) {
    // This game's LightMultiplier default.
    p.lightMultiplier = r.Number(t, "multiplier");
    if (p.lightMultiplier && (*p.lightMultiplier < 0 || *p.lightMultiplier > 5))
        r.Fail("[light] multiplier must be 0 to 5, as LightMultiplier is");
    const std::optional<std::string> component = r.String(t, "component"), brightness = r.String(t, "brightness");
    if (component.has_value() != brightness.has_value() || (component && (component->empty() || brightness->empty())))
        r.Fail("[light] needs component and brightness together, the names a light worn on the head is found by");
    if (component) p.headLight = HeadLightRecipe{*component, *brightness};
}

FlashReticleRecipe ReadFlashReticle(Reader& r, const toml::table& t) {
    const std::optional<std::string> function = r.String(t, "function"), yVariable = r.String(t, "y_variable");
    if (!function || function->empty() || !yVariable || !CVarName(*yVariable))
        r.Fail("[flash_reticle] needs function, the movie function that places the reticle, and y_variable, the "
               "console variable holding its height");
    const toml::node* stage = r.Node(t, "stage");
    const toml::array* size = stage ? stage->as_array() : nullptr;
    const std::optional<double> width = size && size->size() == 2 ? (*size)[0].value<double>() : std::nullopt;
    const std::optional<double> height = size && size->size() == 2 ? (*size)[1].value<double>() : std::nullopt;
    if (!width || !height || !(*width > 0) || !(*height > 0) || !std::isfinite(*width) || !std::isfinite(*height))
        r.Fail("[flash_reticle] needs stage, the movie's stage as [width, height], both above 0");
    const std::optional<std::string> scale = r.String(t, "scale");
    const auto mode = scale ? uht::hud::ScaleModeNamed(*scale) : std::nullopt;
    if (!mode)
        r.Fail(std::string("[flash_reticle] needs scale, how the stage is laid over the screen: ") + uht::hud::kScaleModeNames);
    return FlashReticleRecipe{*function, *yVariable, {*width, *height, 0, 0, false, *mode}};
}

void ReadHead(Reader& r, const toml::table& t, Profile& p) {
    p.headLook = r.Bool(t, "look").value_or(p.headLook);
    p.headDistanceM = static_cast<float>(r.Number(t, "distance_m").value_or(p.headDistanceM));
    if (!(p.headDistanceM >= 0.5f)) r.Fail("[head] distance_m must be at least 0.5");
}

BodyTurn ReadBody(Reader& r, const toml::table& t) {
    const std::optional<double> nearM = r.Number(t, "near_m"), farM = r.Number(t, "far_m");
    if (!nearM || !farM) r.Fail("[body] needs near_m and far_m");
    if (!(*nearM > 0.2) || !(*farM > *nearM)) r.Fail("[body] near_m must be above 0.2 and far_m above near_m");
    return BodyTurn{static_cast<float>(*nearM), static_cast<float>(*farM)};
}

void ReadView(Reader& r, const toml::table& t, Profile& p) {
    p.passInfo = r.Bool(t, "pass_info").value_or(false);
    p.occlusionPrep = r.Bool(t, "occlusion_prep").value_or(false);
    const toml::node* n = r.Node(t, "tracked");
    if (!n) return;
    const toml::table& tracked = Nested(r, *n, "[view] tracked", {"name", "callers"});
    const auto name = tracked.get("name") ? tracked.get("name")->value<std::string>() : std::nullopt;
    const auto callers = tracked.get("callers") ? tracked.get("callers")->value<std::int64_t>() : std::nullopt;
    if (!name || name->empty() || !callers || *callers < 0 || *callers > 0x7FFFFFFF)
        r.Fail("[view] tracked needs name, a name the code under the call uses, and callers, how many single "
               "callers up from the function naming it the call is");
    p.tracked = TrackedRecipe{*name, static_cast<int>(*callers)};
}

Magnetism ReadMagnetism(Reader& r, const toml::table& t) {
    const std::optional<std::string> width = r.String(t, "width"), height = r.String(t, "height");
    if (!width || !CVarName(*width) || !height || !CVarName(*height) || _stricmp(width->c_str(), height->c_str()) == 0)
        r.Fail("[magnetism] needs width and height, the console variables that size the box, two of them");
    return Magnetism{*width, *height};
}

HudCursorRecipe ReadHudCursor(Reader& r, const toml::table& t) {
    HudCursorRecipe h;
    h.elements = r.Strings(t, "elements");
    if (h.elements.empty()) r.Fail("[hud_cursor] needs elements, the names the HUD looks its crosshairs up by");
    for (const std::string& e : h.elements)
        if (e.empty()) r.Fail("[hud_cursor] elements are names, and one is empty");
    const toml::node* modes = r.Node(t, "modes");
    const toml::array* list = modes ? modes->as_array() : nullptr;
    if (!list || list->empty()) r.Fail("[hud_cursor] needs modes, the placement modes the calls that place a crosshair pass");
    for (const toml::node& n : *list) h.modes.push_back(U32(r, &n, "[hud_cursor] modes"));
    h.dots = r.Strings(t, "dots");
    for (const std::string& d : h.dots)
        if (std::ranges::find(h.elements, d) == h.elements.end()) r.Fail("[hud_cursor] dots names " + d + ", which elements does not");
    return h;
}

HudProjectionRecipe ReadHudProjection(Reader& r, const toml::table& t) {
    HudProjectionRecipe h;
    for (const std::string& name : r.Strings(t, "classes")) h.classes.push_back(Decorated(r, name, "[hud_projection] classes"));
    if (h.classes.empty()) r.Fail("[hud_projection] needs classes, the classes whose functions place HUD elements over the world");
    return h;
}

void ReadValues(Reader& r, const toml::table& values, Profile& p) {
    for (const auto& [key, node] : values) {
        const std::string name(key.str());
        r.Node(values, name.c_str());
        try {
            ValueName(name);
        } catch (const std::invalid_argument& e) {
            r.Fail(std::string("[values.") + name + "]: " + e.what());
        }
        if (IsEngineValue(name)) r.Fail("[values." + name + "] names a value the engine gives");
        p.recipes[name] = ParseRecipe(r, node, "[values." + name + "]");
    }
}

void ReadCVars(Reader& r, Profile& p) {
    for (const toml::table* t : r.List("cvar")) {
        CVarHold h = ParseCVar(r, *t);
        for (const CVarHold& other : p.cvars)
            if (_stricmp(other.name.c_str(), h.name.c_str()) == 0) r.Fail("two [[cvar]] tables hold " + h.name);
        p.cvars.push_back(std::move(h));
    }
}

void RefuseClashes(Reader& r, const Profile& p) {
    if (p.passInfo && p.tracked)
        r.Fail("[view] pass_info leaves the view camera as the game set it, so a tracked call has no head pose in it");
    if (p.magnetism && p.tracked)
        r.Fail("[magnetism] hands the box test the last frame drawn, which a tracked call works out before it is drawn");
    if (p.occlusionPrep && p.passInfo)
        r.Fail("[view] occlusion_prep and pass_info each hand a culling prep the head's camera; a profile names one");
    if (p.magnetism && p.occlusionPrep)
        r.Fail("[magnetism] hands the box test the last frame drawn, which the coverage buffer prep works out before "
               "it is drawn");
}

void RefuseUnknownValues(Reader& r, const Profile& p) {
    std::vector<std::string> read;
    for (const Gate& g : p.gates) {
        const std::vector<Path> gate = Reads(g);
        read.insert(read.end(), gate.begin(), gate.end());
    }
    if (p.ads) read.insert(read.end(), p.ads->aiming.begin(), p.ads->aiming.end());
    for (const std::string& name : read)
        if (!IsEngineValue(name) && !p.recipes.count(name))
            r.Fail("value '" + name + "' is read, and neither the engine gives it nor a [values] recipe finds it");
}

}  // namespace

float Saved(const CVarHold& hold, bool holding, float saved, float wrote, float now) {
    if (!holding) return now;
    return hold.eyes != Eyes::Flat && now != wrote ? now : saved;
}

bool Holds(const CVarHold& hold, bool tracking, double fovScale, Eyes eyes) {
    if (hold.eyes != Eyes::Flat) return eyes >= hold.eyes;
    // A fov hold keeps the weapon's lens with the world's while GameFov is
    // drawn, which it is whether tracking is on or not.
    return tracking || (hold.fov && fovScale != 1);
}

bool IsEngineValue(const std::string& name) {
    for (const char* v : kEngineValues)
        if (name == v) return true;
    return false;
}

std::vector<Path> Reads(const Gate& g) {
    std::vector<Path> read{g.path};
    read.insert(read.end(), g.unless.begin(), g.unless.end());
    read.insert(read.end(), g.unlessAny.begin(), g.unlessAny.end());
    return read;
}

bool HoldsAt(const Gate& g, double v) {
    switch (g.kind) {
        case Gate::Kind::WhileTrue: return v != 0;
        case Gate::Kind::WhileFalse: return v == 0;
        case Gate::Kind::WhileEquals: return v == g.value;
        case Gate::Kind::UnlessEquals: return v != g.value;
        case Gate::Kind::WhileAbove: return v > g.value;
        case Gate::Kind::WhileBelow: return v < g.value;
        case Gate::Kind::Class:
        case Gate::Kind::ViewNear: break;  // refused by the profile, or by CryEngine 1 at Install
    }
    return false;
}

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::ReadShared(r, "cryengine", uht::profile::PathRules<Path>{ValueName, ValueName}, p,
                             uht::profile::DrawsGameFov::Yes);
    RefuseOtherEngines(r, p);
    if (const toml::table* t = r.Section("collision")) uht::profile::ReadCollision(r, *t, p.collision);
    if (const toml::table* t = r.Section("gates")) p.cursorGate = r.Bool(*t, "cursor").value_or(p.cursorGate);
    if (const toml::table* t = r.Section("light")) ReadLight(r, *t, p);
    if (const toml::table* t = r.Section("flash_reticle")) p.flashReticle = ReadFlashReticle(r, *t);
    if (const toml::table* t = r.Section("head")) ReadHead(r, *t, p);
    if (const toml::table* t = r.Section("stereo")) {
        p.stereoOff = r.String(*t, "off").value_or(std::string{});
        if (p.stereoOff.find_first_not_of(" \t") == std::string::npos) r.Fail("[stereo] off must say why 3D is not drawn in this game");
    }
    if (const toml::table* t = r.Section("body")) p.body = ReadBody(r, *t);
    if (const toml::table* t = r.Section("view")) ReadView(r, *t, p);
    if (const toml::table* t = r.Section("magnetism")) p.magnetism = ReadMagnetism(r, *t);
    if (const toml::table* t = r.Section("hud_cursor")) p.hudCursor = ReadHudCursor(r, *t);
    if (const toml::table* t = r.Section("hud_projection")) p.hudProjection = ReadHudProjection(r, *t);
    if (const toml::table* t = r.Section("values")) ReadValues(r, *t, p);
    ReadCVars(r, p);
    RefuseClashes(r, p);
    RefuseUnknownValues(r, p);
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName, const std::function<uht::profile::ExeFacts()>& exe) {
    if (std::optional<Profile> found = uht::profile::Find<Profile>(dir, exeName, Parse, exe)) return std::move(*found);
    Profile p;
    p.source = "engine defaults";
    // Nothing says whether another player can be fought in this game's online
    // play, so there the pose is held off.
    Gate online;
    online.kind = Gate::Kind::WhileTrue;
    online.path = "multiplayer";
    online.reason = "in a multiplayer session, and no profile says this game's online play is co-op";
    online.pvp = true;
    p.gates.push_back(std::move(online));
    return p;
}

}  // namespace uht::cry::profile
