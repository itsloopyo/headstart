// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <stdexcept>

#include <cameraunlock/memory/x64_analysis.h>

namespace uht::bugbear::profile {
namespace {

using uht::profile::Reader;

// A gate's path is a value's name; what it reads is its recipe's business.
const uht::profile::PathRules<std::string> kRules{
    [](const std::string& text) {
        if (text.empty()) throw std::invalid_argument("a gate path names a value, and this one is empty");
        return text;
    },
    [](const std::string& text) -> std::string {
        throw std::invalid_argument("class and view_near gates read a game object, and Bugbear gates read values: " + text);
    },
};

// Tables nested in a section, which the shared reader does not track.
void OnlyKeys(const Reader& r, const toml::table& t, std::initializer_list<const char*> known, const std::string& where) {
    for (const auto& [key, node] : t) {
        bool ok = false;
        for (const char* k : known) ok = ok || key.str() == k;
        if (!ok) r.Fail(where + " has no key '" + std::string(key.str()) + "'");
    }
}

std::uint32_t U32(Reader& r, const toml::table& t, const char* key, const std::string& where) {
    const auto v = r.Integer(t, key);
    if (!v || *v < 0 || *v > 0xFFFFFFFFll) r.Fail(where + " needs " + key + " as a number from 0 to 0xFFFFFFFF");
    return static_cast<std::uint32_t>(*v);
}

std::string Required(Reader& r, const toml::table& t, const char* key, const std::string& where) {
    const auto v = r.String(t, key);
    if (!v || v->empty()) r.Fail(where + " needs " + key + " as a string");
    return *v;
}

// A class name has to mangle, so a typo fails here rather than in the game.
void RequireClass(const Reader& r, const std::string& name, const std::string& where) {
    try {
        cameraunlock::memory::x64::MangledClass(name);
    } catch (const std::invalid_argument& e) {
        r.Fail(where + ": " + e.what());
    }
}

std::vector<std::string> Classes(Reader& r, const toml::table& t, const char* key, const std::string& where) {
    std::vector<std::string> out = r.Strings(t, key);
    for (const std::string& name : out) RequireClass(r, name, where + " " + key);
    return out;
}

const toml::table& Nested(const Reader& r, const toml::node& node, const std::string& where) {
    const toml::table* t = node.as_table();
    if (!t) r.Fail(where + " must be a table");
    return *t;
}

Recipe ParseRecipe(Reader& r, const toml::table& t, const std::string& where) {
    const std::string kind = Required(r, t, "recipe", where);
    Recipe out;
    if (kind == "countdown_phase") {
        OnlyKeys(r, t, {"recipe", "singleton"}, where);
        out.kind = Recipe::Kind::CountdownPhase;
        out.singleton = Required(r, t, "singleton", where);
        RequireClass(r, out.singleton, where + " singleton");
    } else if (kind == "pause_events") {
        OnlyKeys(r, t, {"recipe", "events"}, where);
        out.kind = Recipe::Kind::PauseEvents;
        out.events = r.Strings(t, "events");
        if (out.events.size() != 2) r.Fail(where + " events names the pause event and the resume event");
    } else if (kind == "context_getter") {
        OnlyKeys(r, t, {"recipe", "assert"}, where);
        out.kind = Recipe::Kind::ContextGetter;
        out.assertion = Required(r, t, "assert", where);
    } else if (kind == "teardown_flag") {
        OnlyKeys(r, t, {"recipe", "assert"}, where);
        out.kind = Recipe::Kind::TeardownFlag;
        out.assertion = Required(r, t, "assert", where);
    } else if (kind == "event_flag") {
        OnlyKeys(r, t, {"recipe", "event"}, where);
        out.kind = Recipe::Kind::EventFlag;
        out.event = U32(r, t, "event", where);
    } else if (kind == "machine_state") {
        OnlyKeys(r, t, {"recipe", "machine", "states"}, where);
        out.kind = Recipe::Kind::MachineState;
        out.machine = Required(r, t, "machine", where);
        out.states = r.Strings(t, "states");
        if (out.states.empty()) r.Fail(where + " states names no state");
        for (const std::string& s : out.states)
            if (s.empty()) r.Fail(where + " states names an empty state");
    } else {
        r.Fail(where + " recipe '" + kind +
               "' is not countdown_phase, pause_events, context_getter, teardown_flag, event_flag or machine_state");
    }
    return out;
}

Head::Axis ParseAxis(Reader& r, const toml::table& t, const char* key) {
    const std::string text = Required(r, t, key, "[head]");
    const bool ok = text.size() == 2 && (text[0] == '+' || text[0] == '-') && text[1] >= 'x' && text[1] <= 'z';
    if (!ok) r.Fail("[head] " + std::string(key) + " '" + text + "' is not a signed rig axis such as +y or -x");
    return {text[1] - 'x', text[0] == '+' ? 1 : -1};
}

Head ParseHead(Reader& r, const toml::table& t) {
    Head h;
    h.driver = Required(r, t, "driver", "[head]");
    RequireClass(r, h.driver, "[head] driver");
    h.neck = Required(r, t, "neck", "[head]");
    h.head = Required(r, t, "head", "[head]");
    h.forward = ParseAxis(r, t, "forward");
    h.right = ParseAxis(r, t, "right");
    h.up = ParseAxis(r, t, "up");
    const int f = h.forward.index, ri = h.right.index, u = h.up.index;
    if (f == ri || f == u || ri == u) r.Fail("[head] forward, right and up must be three different axes");
    // The turn is carried into the rig as a rotation, which a mirrored frame
    // would turn the wrong way about every axis.
    const bool cyclic = (ri == (f + 1) % 3) && (u == (f + 2) % 3);
    if ((cyclic ? 1 : -1) * h.forward.sign * h.right.sign * h.up.sign != 1)
        r.Fail("[head] forward, right and up make a mirrored frame, which a rotation cannot be carried into");
    return h;
}

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::ReadShared(r, "bugbear", kRules, p);
    if (p.exes.empty()) r.Fail("[game] needs exe, the game this profile is for");

    for (const Gate& g : p.gates) {
        if (g.kind == Gate::Kind::Class || g.kind == Gate::Kind::ViewNear)
            r.Fail("class and view_near gates read a game object, and Bugbear gates read values");
        if (g.unreadable == Gate::Unreadable::PassIfMissing)
            r.Fail("pass_if_missing is for paths through named objects, and a Bugbear value has none");
        if (!g.unless.empty() || !g.unlessAny.empty()) r.Fail("Bugbear gates take no unless or unless_any yet");
    }
    // Nothing in a Wreckfest car is carried or aimed, so these have nowhere to
    // go yet; a profile naming them would be ignored without a word.
    if (!p.follows.empty()) r.Fail("Bugbear has no [[follow]] yet");
    if (p.ads) r.Fail("Bugbear has no [ads] yet");
    if (p.zoom.enabled) r.Fail("Bugbear reads no FOV yet: set [zoom] enabled = false");

    const toml::table* view = r.Section("view");
    if (!view) r.Fail("has no [view]; a Bugbear profile names its gameplay cameras there");
    p.gameplayCameras = Classes(r, *view, "cameras", "[view]");
    p.menuCameras = Classes(r, *view, "menu_cameras", "[view]");
    p.heldCameras = r.Bool(*view, "held_cameras").value_or(false);
    if (p.gameplayCameras.empty()) r.Fail("[view] cameras names no camera controller, so nothing would track");

    // The shared default is on, and nothing in this backend can sweep a lean
    // against the world yet, so a profile has to say it goes without.
    uht::profile::CollisionShared collision;
    if (const toml::table* t = r.Section("collision")) uht::profile::ReadCollision(r, *t, collision);
    if (collision.enabled) r.Fail("Bugbear has no lean collision yet: set [collision] enabled = false");

    if (const toml::table* gates = r.Section("gates")) {
        p.pausedGate = r.Bool(*gates, "paused").value_or(true);
        const std::string unreadable = r.String(*gates, "paused_unreadable").value_or(std::string("block"));
        if (unreadable != "block" && unreadable != "pass") r.Fail("[gates] paused_unreadable must be block or pass, not " + unreadable);
        p.pausedPassesUnread = unreadable == "pass";
    }
    if (const toml::table* values = r.Section("values")) {
        for (const auto& [key, node] : *values) {
            const std::string name(key.str());
            const std::string where = "[values." + name + "]";
            r.Node(*values, name.c_str());
            p.recipes[name] = ParseRecipe(r, Nested(r, node, where), where);
        }
    }
    if (const toml::table* t = r.Section("head")) p.head = ParseHead(r, *t);
    r.Finish();

    for (const std::string& name : ValuesRead(p))
        if (!p.recipes.count(name)) r.Fail("value '" + name + "' has no recipe in [values]");
    return p;
}

std::set<std::string> ValuesRead(const Profile& p) {
    std::set<std::string> read;
    for (const Gate& g : p.gates) read.insert(g.path);
    if (p.pausedGate) read.insert("paused");
    return read;
}

bool OnlyPassingGatesRead(const Profile& p, const std::string& value) {
    bool read = p.pausedGate && value == "paused";
    if (read && !p.pausedPassesUnread) return false;
    for (const Gate& g : p.gates) {
        if (g.path != value) continue;
        if (g.unreadable != Gate::Unreadable::Pass) return false;
        read = true;
    }
    return read;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    if (std::optional<Profile> p = uht::profile::Find<Profile>(dir, exeName, Parse)) return std::move(*p);
    throw std::runtime_error("no Bugbear profile in " + uht::profile::Narrow(dir) + " names " +
                             uht::profile::Narrow(exeName) + "; the backend needs one to know the game's cameras");
}

}  // namespace uht::bugbear::profile
