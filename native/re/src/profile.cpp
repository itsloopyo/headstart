// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace uht::re::profile {
namespace {

constexpr int kSchema = 2;
constexpr const char* kEngine = "re-engine";

[[noreturn]] void Fail(const std::string& source, const std::string& what) {
    throw std::runtime_error("profile " + source + ": " + what);
}

void OnlyKeys(const toml::table& t, std::initializer_list<const char*> known, const std::string& source,
              const std::string& where) {
    for (const auto& [key, node] : t) {
        bool ok = false;
        for (const char* k : known) ok = ok || key.str() == k;
        if (!ok) Fail(source, where + " has no key '" + std::string(key.str()) + "'");
    }
}

const toml::table* Section(const toml::table& doc, const char* name, const std::string& source) {
    const toml::node* node = doc.get(name);
    if (!node) return nullptr;
    const toml::table* t = node->as_table();
    if (!t) Fail(source, std::string("[") + name + "] must be a table");
    return t;
}

std::string Text(const toml::table& t, const char* key, const std::string& source, const std::string& where) {
    const toml::node* node = t.get(key);
    if (!node) Fail(source, where + " needs " + key);
    const auto s = node->value<std::string>();
    if (!s || s->empty()) Fail(source, where + " " + key + " must be a name");
    return *s;
}

// The game's names are compared as UTF-16 widened byte for byte, which holds
// for printable ASCII only.
std::string Ascii(const std::string& name, const std::string& source, const std::string& what) {
    for (const char c : name)
        if (c < 0x20 || c > 0x7e) Fail(source, what + " must be printable ASCII");
    return name;
}

// A field name, or "@Type" for the component of that type on the GameObject
// the step before holds.
std::string Step(const std::string& step, const std::string& source, const std::string& what) {
    if (step == "@") Fail(source, what + " has an @ with no type name after it");
    return Ascii(step, source, what);
}

// Fields read in turn, written as one string with a space between each:
// "<CostumeChanger>k__BackingField <Face>k__BackingField".
std::vector<std::string> FieldPath(const toml::node& n, const std::string& source, const std::string& what) {
    const auto path = n.value<std::string>();
    if (!path) Fail(source, what + " must be field paths, the fields separated by spaces");
    std::vector<std::string> steps;
    for (std::size_t at = 0;;) {
        const std::size_t end = path->find(' ', at);
        const std::string field = path->substr(at, end == std::string::npos ? std::string::npos : end - at);
        if (field.empty()) Fail(source, what + " separates fields by one space, with none at either end");
        steps.push_back(Step(field, source, what));
        if (end == std::string::npos) break;
        at = end + 1;
    }
    return steps;
}

std::string OptionalText(const toml::table& t, const char* key, const std::string& source, const std::string& where) {
    return t.get(key) ? Text(t, key, source, where) : std::string();
}

float Metres(const toml::table& t, const char* key, const std::string& source, const std::string& where) {
    const toml::node* node = t.get(key);
    if (!node) return 0.f;
    const auto v = node->value<double>();
    if (!v || !(*v > 0.0) || *v > 1.0) Fail(source, where + " " + key + " must be a distance in metres above 0, at most 1");
    return static_cast<float>(*v);
}

const toml::array& List(const toml::table& t, const char* key, const std::string& source, const std::string& where) {
    const toml::node* node = t.get(key);
    if (!node || !node->as_array()) Fail(source, where + " " + key + " must be a list");
    return *node->as_array();
}

// A true or false key; `absent` when it is not there.
bool Flag(const toml::table& t, const char* key, const std::string& source, const std::string& where, bool absent = false) {
    const toml::node* node = t.get(key);
    if (!node) return absent;
    if (!node->is_boolean()) Fail(source, where + " " + key + " must be true or false");
    return node->as_boolean()->get();
}

std::string AsciiText(const toml::table& t, const char* key, const std::string& source, const std::string& where) {
    return Ascii(Text(t, key, source, where), source, where + " " + key);
}

std::string OptionalAsciiText(const toml::table& t, const char* key, const std::string& source, const std::string& where) {
    return Ascii(OptionalText(t, key, source, where), source, where + " " + key);
}

// `then`: the getters called in turn on what the method answered; none when the key is absent.
std::vector<std::string> Then(const toml::table& t, const std::string& source, const std::string& where) {
    std::vector<std::string> getters;
    const toml::node* then = t.get("then");
    if (!then) return getters;
    const toml::array* steps = then->as_array();
    if (!steps || steps->empty()) Fail(source, where + " then must be a list of getter names");
    for (const toml::node& step : *steps) {
        const auto name = step.value<std::string>();
        if (!name || name->empty()) Fail(source, where + " then must be a list of getter names");
        getters.push_back(*name);
    }
    return getters;
}

// singleton, method and then, as a [[gate]] names a getter chain, read for what it answers.
GateCheck GetterChain(const toml::table& t, const std::string& source, const std::string& where, GateCheck::HoldsWhen holdsWhen,
                      const char* reason) {
    GateCheck c;
    c.singleton = Text(t, "singleton", source, where);
    c.method = Text(t, "method", source, where);
    c.then = Then(t, source, where);
    c.holdsWhen = holdsWhen;
    c.reason = reason;
    return c;
}

// A list of field paths with at least one in it.
std::vector<std::vector<std::string>> FieldPaths(const toml::table& t, const char* key, const std::string& source, const std::string& where) {
    const toml::array& paths = List(t, key, source, where);
    if (paths.empty()) Fail(source, where + " " + key + " must name at least one field path");
    std::vector<std::vector<std::string>> out;
    for (const toml::node& n : paths) out.push_back(FieldPath(n, source, where + " " + key));
    return out;
}

void ReadGame(const toml::table& game, const std::string& source, Profile& p) {
    // The store ids, gamesdb and [game.direct_start] are Headstart's, for starting the game and
    // finding its box art, local_players is Headstart's account of the players on one PC
    // (crates/headstart-core/src/catalog/declaration.rs), seen_in has the Games page list the game with 3D or
    // VR on, and online_warning, online_advice and online_mode are the warning
    // Headstart shows before it loads (src-tauri/src/online.rs); the backend has no use for them,
    // and Headstart checks the table's keys.
    OnlyKeys(game,
             {"name", "exe", "also_exe", "product", "files", "engine", "anticheat", "no_anticheat", "crosshair", "culling", "weapon", "prerelease", "steam",
              "epic", "gog", "microsoft", "ubisoft", "gamesdb", "direct_start", "local_players", "seen_in", "stereo_args", "steam_flat_option", "online_warning", "online_advice", "online_mode"},
             source, "[game]");
    p.name = Text(game, "name", source, "[game]");
    p.exes.push_back(Text(game, "exe", source, "[game]"));
    if (game.get("also_exe"))
        for (const toml::node& n : List(game, "also_exe", source, "[game]")) {
            if (!n.as_string()) Fail(source, "[game] also_exe must be a list of names");
            p.exes.push_back(n.as_string()->get());
        }
    p.product = OptionalText(game, "product", source, "[game]");
    if (game.get("files"))
        for (const toml::node& n : List(game, "files", source, "[game]")) {
            if (!n.as_string() || !uht::profile::detail::FilesPathValid(n.as_string()->get()))
                Fail(source, "[game] files must be a list of paths from the executable's folder (names separated by /, with any '..' first)");
            p.files.push_back(n.as_string()->get());
        }
    if (game.get("anticheat")) {
        std::vector<std::string> names;
        for (const toml::node& n : List(game, "anticheat", source, "[game]")) {
            if (!n.as_string()) Fail(source, "[game] anticheat must be a list of names");
            names.push_back(n.as_string()->get());
        }
        if (const std::string problem = uht::profile::AntiCheatProblem(names); !problem.empty()) Fail(source, problem);
        p.anticheat = std::move(names);
    }
    if (const toml::node* start = game.get("no_anticheat")) {
        const toml::table* t = start->as_table();
        if (!t) Fail(source, "[game.no_anticheat] must be a table");
        if (uht::profile::RefusedAntiCheat(p.anticheat).empty())
            Fail(source, "[game.no_anticheat] is for a game whose [game] anticheat names eac or battleye");
        // The keys and checks of the shared ReadStartWithoutAntiCheat; Headstart's Play reads the rest.
        OnlyKeys(*t, {"exe", "skips", "args", "dir", "evidence", "online"}, source, "[game.no_anticheat]");
        const auto name = [&](const char* key) {
            const std::string path = Text(*t, key, source, "[game.no_anticheat]");
            const std::size_t cut = path.find_last_of("\\/");
            std::string file = cut == std::string::npos ? path : path.substr(cut + 1);
            if (file.empty()) Fail(source, std::string("[game.no_anticheat] ") + key + " must name a file, not a folder");
            return file;
        };
        p.anticheat.start = uht::profile::StartWithoutAntiCheat{name("exe"), name("skips")};
    }
    if (game.get("crosshair")) {
        const std::string c = Text(game, "crosshair", source, "[game]");
        if (!uht::profile::CrosshairDeclarationValid(c))
            Fail(source, std::string("[game] crosshair must be ") + uht::profile::kCrosshairForm + ", not \"" + c + "\"");
    }
    if (game.get("culling")) {
        const std::string c = Text(game, "culling", source, "[game]");
        if (!uht::profile::CullingDeclarationValid(c))
            Fail(source, std::string("[game] culling must be ") + uht::profile::kCullingForm + ", not \"" + c + "\"");
    }
    if (game.get("weapon")) {
        const std::string w = Text(game, "weapon", source, "[game]");
        if (!uht::profile::WeaponDeclarationValid(w))
            Fail(source, std::string("[game] weapon must be ") + uht::profile::kWeaponForm + ", not \"" + w + "\"");
    }
    // What is still wrong with a pre-release profile; Headstart parks the game in a release build.
    if (const toml::node* pre = game.get("prerelease")) {
        const auto why = pre->value<std::string>();
        if (!why || why->find_first_not_of(" \t\r\n") == std::string::npos)
            Fail(source, "[game] prerelease must say what is still wrong with the profile");
    }
    if (Text(game, "engine", source, "[game]") != kEngine) Fail(source, std::string("[game] engine must be \"") + kEngine + "\"");
}

GateCheck::HoldsWhen ReadHoldsWhen(const toml::table& t, const std::string& source, const std::string& where) {
    const std::string when = Text(t, "holds_when", source, where);
    if (when == "true") return GateCheck::HoldsWhen::True;
    if (when == "null") return GateCheck::HoldsWhen::Null;
    if (when == "not_null") return GateCheck::HoldsWhen::NotNull;
    if (when == "zero_or_more") return GateCheck::HoldsWhen::ZeroOrMore;
    if (when == "other_than") return GateCheck::HoldsWhen::OtherThan;
    Fail(source, where + " holds_when must be \"true\", \"null\", \"not_null\", \"zero_or_more\" or \"other_than\", not \"" + when + "\"");
}

// The enum constants under `key` (value, which holds_when "other_than" compares
// with, or arg, which the last getter is asked with): one name or a list of them.
std::vector<std::string> ReadConstants(const toml::table& t, const char* key, const std::string& source, const std::string& where) {
    const std::string what = where + " " + key;
    std::vector<std::string> values;
    const toml::node* value = t.get(key);
    if (!value || !value->is_array()) {
        if (value && !value->is_string()) Fail(source, what + " must be an enum constant's name or a list of them");
        values.push_back(AsciiText(t, key, source, where));
        return values;
    }
    const toml::array& names = *value->as_array();
    if (names.empty()) Fail(source, what + " must name at least one enum constant");
    for (const toml::node& entry : names) {
        const auto name = entry.value<std::string>();
        if (!name || name->empty()) Fail(source, what + " must be an enum constant's name or a list of them");
        if (std::find(values.begin(), values.end(), *name) != values.end()) Fail(source, what + " names " + *name + " twice");
        values.push_back(Ascii(*name, source, what));
    }
    return values;
}

// singleton, then a method (with then, holds_when, value, arg_enum and arg) or
// a field: what a [[gate]] reads and what answers it, without the gate's own keys.
GateCheck ReadCheck(const toml::table& t, const std::string& source, const std::string& where) {
    GateCheck c;
    c.singleton = Text(t, "singleton", source, where);
    if (t.contains("method") == t.contains("field")) Fail(source, where + " needs a method or a field, not both");
    if (t.contains("field")) {
        c.field = Text(t, "field", source, where);
        if (t.contains("holds_when")) Fail(source, where + " with a field holds while it is not zero, so it takes no holds_when");
        if (t.contains("then")) Fail(source, where + " then follows a method, not a field");
        if (t.contains("value")) Fail(source, where + " value goes with holds_when \"other_than\", which a field does not take");
        if (t.contains("arg") || t.contains("arg_enum")) Fail(source, where + " arg_enum and arg are what a method is asked with, which a field does not take");
        c.holdsWhen = GateCheck::HoldsWhen::NotZero;
    } else {
        c.method = Text(t, "method", source, where);
        c.then = Then(t, source, where);
        c.holdsWhen = ReadHoldsWhen(t, source, where);
        if (c.holdsWhen == GateCheck::HoldsWhen::OtherThan)
            c.values = ReadConstants(t, "value", source, where);
        else if (t.contains("value"))
            Fail(source, where + " value names the enum constants holds_when \"other_than\" compares with, so it goes only with that");
        if (t.contains("arg_enum") != t.contains("arg"))
            Fail(source, where + " arg_enum and arg go together: the enum the last getter takes and the constants it is asked with");
        if (t.contains("arg")) {
            if (c.holdsWhen != GateCheck::HoldsWhen::True)
                Fail(source, where + " arg asks a getter that answers a bool, so it goes with holds_when \"true\"");
            c.argEnum = AsciiText(t, "arg_enum", source, where);
            c.args = ReadConstants(t, "arg", source, where);
        }
    }
    return c;
}

GateCheck ReadGate(const toml::table& t, const std::string& source) {
    OnlyKeys(t, {"singleton", "method", "then", "field", "holds_when", "value", "arg_enum", "arg", "reason", "pvp", "cutscene", "conversation"}, source,
             "[[gate]]");
    GateCheck c = ReadCheck(t, source, "[[gate]]");
    c.reason = Text(t, "reason", source, "[[gate]]");
    c.pvp = Flag(t, "pvp", source, "[[gate]]");
    c.cutscene = Flag(t, "cutscene", source, "[[gate]]");
    c.conversation = Flag(t, "conversation", source, "[[gate]]");
    if (c.conversation && !c.cutscene) Fail(source, "a [[gate]] marked conversation is a cutscene the player stays in first person through, so it is marked cutscene too");
    if (c.pvp && c.cutscene) Fail(source, "a [[gate]] marked pvp holds where another player could be fought, which CutsceneTracking must never lift, so it is not marked cutscene too");
    return c;
}

std::vector<GateCheck> ReadGates(const toml::node& gate, const std::string& source) {
    const toml::array* checks = gate.as_array();
    if (!checks) Fail(source, "gate must be a list of [[gate]] tables");
    std::vector<GateCheck> gates;
    for (const toml::node& n : *checks) {
        const toml::table* t = n.as_table();
        if (!t) Fail(source, "gate must be a list of [[gate]] tables");
        gates.push_back(ReadGate(*t, source));
    }
    return gates;
}

Player ReadPlayer(const toml::table& t, const std::string& source) {
    OnlyKeys(t, {"component", "singleton", "method", "then"}, source, "[player]");
    Player pl{Text(t, "component", source, "[player]")};
    if (t.contains("singleton") != t.contains("method"))
        Fail(source, "[player] singleton and method go together: the getter chain that answers the player's GameObject");
    if (t.contains("then") && !t.contains("singleton")) Fail(source, "[player] then follows singleton and method");
    if (t.contains("singleton")) pl.object = GetterChain(t, source, "[player]", GateCheck::HoldsWhen::Null, "no player GameObject");
    return pl;
}

Ads ReadAds(const toml::table& t, const std::string& source, bool hasPlayer) {
    OnlyKeys(t, {"aiming", "singleton", "method", "then", "forward_stop_m"}, source, "[ads]");
    if (!hasPlayer) Fail(source, "[ads] carries the lean on the player root while the sights are up, so it needs [player]");
    Ads a;
    if (t.contains("aiming") == t.contains("singleton"))
        Fail(source, "[ads] needs aiming (a field on the player) or singleton and method (a getter chain), not both");
    if (t.contains("aiming")) {
        if (t.contains("method") || t.contains("then")) Fail(source, "[ads] method and then go with singleton, not aiming");
        a.aiming = Text(t, "aiming", source, "[ads]");
    } else {
        a.check = GetterChain(t, source, "[ads]", GateCheck::HoldsWhen::True, "the sights are up");
    }
    a.forwardStopMetres = Metres(t, "forward_stop_m", source, "[ads]");
    return a;
}

Stereo ReadStereo(const toml::table& t, const std::string& source) {
    OnlyKeys(t, {"ray_tracing", "ray_tracing_update"}, source, "[stereo]");
    Stereo s{Text(t, "ray_tracing", source, "[stereo]"), Text(t, "ray_tracing_update", source, "[stereo]")};
    const std::size_t dot = s.rayTracing.rfind('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 == s.rayTracing.size()) Fail(source, "[stereo] ray_tracing must be a Type.member");
    return s;
}

Collision ReadCollision(const toml::table& t, const std::string& source, bool hasPlayer) {
    OnlyKeys(t, {"filter_component"}, source, "[collision]");
    if (!hasPlayer) Fail(source, "[collision] takes its filter from the player, so it needs [player]");
    return Collision{Text(t, "filter_component", source, "[collision]")};
}

std::vector<Reticle::CastFilter> ReadCastFilters(const toml::table& t, const std::string& source) {
    std::vector<Reticle::CastFilter> filters;
    for (const toml::node& n : List(t, "cast_filters", source, "[reticle]")) {
        const toml::table* f = n.as_table();
        if (!f) Fail(source, "[reticle] cast_filters must be tables of layer and mask");
        OnlyKeys(*f, {"layer", "mask"}, source, "[reticle] cast_filters");
        const auto mask = f->get("mask") ? f->get("mask")->value_exact<int64_t>() : std::nullopt;
        if (!mask || *mask < 0 || *mask > 0xffffffffLL) Fail(source, "[reticle] cast_filters mask must be a whole number from 0 to 0xffffffff");
        Reticle::CastFilter filter{AsciiText(*f, "layer", source, "[reticle] cast_filters"), static_cast<std::uint32_t>(*mask)};
        for (const Reticle::CastFilter& had : filters)
            if (had.layer == filter.layer && had.mask == filter.mask)
                Fail(source, "[reticle] cast_filters names " + filter.layer + " with mask " + std::to_string(filter.mask) + " twice");
        filters.push_back(std::move(filter));
    }
    if (filters.empty()) Fail(source, "[reticle] cast_filters names no filter");
    return filters;
}

Fire ReadFire(const toml::node& node, const std::string& source, bool hasPlayer) {
    const std::string where = "[reticle.fire]";
    const toml::table* f = node.as_table();
    if (!f) Fail(source, where + " must be a table");
    OnlyKeys(*f, {"from", "singleton", "method", "then", "gun", "matrix", "camera_shot", "transform", "transform_arg", "forward"}, source, where);
    Fire fire;
    if (f->contains("from") == f->contains("singleton"))
        Fail(source, where + " names the equipped weapon by one of from (getters from the [player] component) or a getter chain from singleton and method");
    if (f->contains("from")) {
        if (f->contains("method") || f->contains("then")) Fail(source, where + " from takes no method or then: those follow singleton");
        if (!hasPlayer) Fail(source, where + " from starts at the [player] component, so it needs [player]");
        const toml::array& from = List(*f, "from", source, where);
        if (from.empty()) Fail(source, where + " from must name the getters from the player component to the equipped weapon");
        for (const toml::node& n : from) {
            const auto name = n.value<std::string>();
            if (!name || name->empty()) Fail(source, where + " from must be getter names");
            fire.from.push_back(Ascii(*name, source, where + " from"));
        }
    } else {
        fire.weapon = GetterChain(*f, source, where, GateCheck::HoldsWhen::Null, "no equipped weapon");
    }
    fire.gun = AsciiText(*f, "gun", source, where);
    if (f->contains("matrix") == f->contains("transform"))
        Fail(source, where + " reads the shot's line by one of matrix (a via.mat4 getter) or transform (a method writing a via.vec3 and a via.Quaternion)");
    if (f->contains("transform") != f->contains("transform_arg"))
        Fail(source, where + " transform and transform_arg go together: the method and the constant of the enum it takes first");
    if (f->contains("matrix")) {
        fire.matrix = AsciiText(*f, "matrix", source, where);
        if (f->contains("camera_shot")) fire.cameraShot = AsciiText(*f, "camera_shot", source, where);
    } else {
        if (f->contains("camera_shot")) Fail(source, where + " camera_shot goes with matrix");
        fire.transform = AsciiText(*f, "transform", source, where);
        fire.transformArg = AsciiText(*f, "transform_arg", source, where);
    }
    const std::string forward = Text(*f, "forward", source, where);
    if (forward != "+z" && forward != "-z") Fail(source, where + " forward must be \"+z\" or \"-z\", the way along the line's Z the shot goes");
    fire.forward = forward == "+z" ? 1.f : -1.f;
    return fire;
}

Reticle ReadReticle(const toml::table& t, const std::string& source, bool hasPlayer) {
    OnlyKeys(t, {"gui", "component", "gui_field", "node", "panels", "beside", "block_layers", "cast_filters", "fire", "lens_distortion"}, source, "[reticle]");
    Reticle r;
    if (int(t.contains("gui")) + int(t.contains("component")) + int(t.contains("panels")) != 1)
        Fail(source, "[reticle] names its reticle by one of gui, component or panels");
    if (t.get("panels")) {
        if (t.contains("gui_field") || t.contains("node")) Fail(source, "[reticle] panels name their own fields, so take no gui_field or node");
        for (const toml::node& n : List(t, "panels", source, "[reticle]")) {
            const auto panel = n.value<std::string>();
            const std::size_t dot = panel ? panel->rfind('.') : std::string::npos;
            if (!panel || dot == std::string::npos || dot == 0 || dot + 1 == panel->size())
                Fail(source, "[reticle] panels must be \"Type.field\" names");
            if (std::find(r.panels.begin(), r.panels.end(), *panel) != r.panels.end())
                Fail(source, "[reticle] panels names " + *panel + " twice");
            r.panels.push_back(Ascii(*panel, source, "[reticle] panels"));
        }
        if (r.panels.empty()) Fail(source, "[reticle] panels names no panel");
    } else if (t.get("component")) {
        r.component = AsciiText(t, "component", source, "[reticle]");
        r.guiField = AsciiText(t, "gui_field", source, "[reticle]");
    } else {
        if (t.get("gui_field")) Fail(source, "[reticle] gui_field is the component's field, so it needs component");
        r.gui = AsciiText(t, "gui", source, "[reticle]");
    }
    r.node = OptionalAsciiText(t, "node", source, "[reticle]");
    if (t.contains("beside")) {
        for (const toml::node& n : List(t, "beside", source, "[reticle]")) {
            const auto gui = n.value<std::string>();
            if (!gui || gui->empty()) Fail(source, "[reticle] beside must be GUI GameObject names");
            if (*gui == r.gui) Fail(source, "[reticle] beside names the reticle's own GUI " + *gui);
            if (std::find(r.beside.begin(), r.beside.end(), *gui) != r.beside.end())
                Fail(source, "[reticle] beside names " + *gui + " twice");
            r.beside.push_back(Ascii(*gui, source, "[reticle] beside"));
        }
        if (r.beside.empty()) Fail(source, "[reticle] beside names no GUI");
    }
    for (const toml::node& n : List(t, "block_layers", source, "[reticle]")) {
        const auto layer = n.value<std::string>();
        if (!layer || layer->empty()) Fail(source, "[reticle] block_layers must be collision layer names");
        r.blockLayers.push_back(Ascii(*layer, source, "[reticle] block_layers"));
    }
    if (r.blockLayers.empty()) Fail(source, "[reticle] block_layers names no layer");
    if (t.contains("cast_filters")) r.castFilters = ReadCastFilters(t, source);
    r.lensDistortion = Flag(t, "lens_distortion", source, "[reticle]");
    if (const toml::node* fire = t.get("fire")) r.fire = ReadFire(*fire, source, hasPlayer);
    return r;
}

Markers ReadMarkers(const toml::table& t, const std::string& source) {
    OnlyKeys(t, {"gui", "node", "through", "drawn_view_for", "drawn_view_getter", "camera"}, source, "[markers]");
    Markers m;
    if (!t.contains("gui") && !t.contains("through") && !t.contains("drawn_view_for"))
        Fail(source, "[markers] needs gui, through or drawn_view_for");
    if (t.contains("gui")) {
        m.gui = AsciiText(t, "gui", source, "[markers]");
        m.node = OptionalAsciiText(t, "node", source, "[markers]");
    } else if (t.contains("node")) {
        Fail(source, "[markers] node is a node of the gui, so needs gui");
    }
    if (t.contains("through")) {
        for (const toml::node& n : List(t, "through", source, "[markers]")) {
            const auto method = n.value<std::string>();
            const std::size_t dot = method ? method->rfind('.') : std::string::npos;
            if (dot == std::string::npos || dot == 0 || dot + 1 == method->size())
                Fail(source, "[markers] through must be methods written Type.method");
            const std::string name = Ascii(*method, source, "[markers] through");
            if (std::find(m.through.begin(), m.through.end(), name) != m.through.end())
                Fail(source, "[markers] through names " + name + " twice");
            m.through.push_back(name);
        }
        if (m.through.empty()) Fail(source, "[markers] through names no method");
    }
    if (t.contains("drawn_view_for")) {
        for (const toml::node& n : List(t, "drawn_view_for", source, "[markers]")) {
            const auto type = n.value<std::string>();
            if (!type || type->empty() || type->front() == '.' || type->back() == '.' || type->find("..") != std::string::npos ||
                type->find(' ') != std::string::npos)
                Fail(source, "[markers] drawn_view_for must be type or namespace names, such as snow.gui");
            const std::string name = Ascii(*type, source, "[markers] drawn_view_for");
            if (std::find(m.drawnViewFor.begin(), m.drawnViewFor.end(), name) != m.drawnViewFor.end())
                Fail(source, "[markers] drawn_view_for names " + name + " twice");
            m.drawnViewFor.push_back(name);
        }
        if (m.drawnViewFor.empty()) Fail(source, "[markers] drawn_view_for names no type");
    }
    if (t.contains("drawn_view_getter")) {
        if (m.drawnViewFor.empty()) Fail(source, "[markers] drawn_view_getter is hooked for the drawn_view_for types, so needs drawn_view_for");
        if (!t.contains("camera")) Fail(source, "[markers] drawn_view_getter is a getter of the camera [markers.camera] names, so needs it");
        const std::string getter = AsciiText(t, "drawn_view_getter", source, "[markers]");
        const std::size_t dot = getter.rfind('.');
        if (dot == std::string::npos || dot == 0 || dot + 1 == getter.size())
            Fail(source, "[markers] drawn_view_getter must be a method written Type.method");
        m.drawnViewGetter = getter;
    }
    if (const toml::node* c = t.get("camera")) {
        const std::string where = "[markers.camera]";
        const toml::table* camera = c->as_table();
        if (!camera) Fail(source, where + " must be a table");
        if (m.through.empty() && m.drawnViewGetter.empty())
            Fail(source, where + " is the camera the HUD projects from, so needs through or drawn_view_getter");
        if (!m.drawnViewFor.empty() && m.drawnViewGetter.empty())
            Fail(source, where + " with drawn_view_for needs drawn_view_getter: via.Camera's view matrix is not that camera's");
        OnlyKeys(*camera, {"singleton", "method", "then", "matrix"}, source, where);
        m.camera = GetterChain(*camera, source, where, GateCheck::HoldsWhen::Null, "no camera the markers project from");
        m.cameraMatrix = AsciiText(*camera, "matrix", source, where);
    }
    return m;
}

Arm ReadArm(const toml::table& t, const std::string& source, bool hasPlayer, bool hasAds) {
    const std::string where = "[light.arm]";
    OnlyKeys(t, {"joints", "after", "held"}, source, where);
    if (!hasPlayer) Fail(source, where + " turns the player's skeleton, so it needs [player]");
    if (!hasAds) Fail(source, where + " turns the arm only while the sights are down, so it needs [ads]");
    Arm arm;
    for (const toml::node& n : List(t, "joints", source, where)) {
        const auto name = n.value<std::string>();
        if (!name || name->empty()) Fail(source, where + " joints must be joint names");
        const std::string joint = Ascii(*name, source, where + " joints");
        if (std::find(arm.joints.begin(), arm.joints.end(), joint) != arm.joints.end()) Fail(source, where + " joints names " + joint + " twice");
        arm.joints.push_back(joint);
    }
    if (arm.joints.empty()) Fail(source, where + " joints must name the arm's joints, shoulder to hand");
    arm.after = Text(t, "after", source, where);
    if (const toml::node* held = t.get("held")) {
        const toml::table* h = held->as_table();
        if (!h) Fail(source, "[light.arm.held] must be a table");
        OnlyKeys(*h, {"singleton", "method", "then", "field", "holds_when", "value"}, source, "[light.arm.held]");
        arm.held = ReadCheck(*h, source, "[light.arm.held]");
        arm.held->reason = "whether the light is in the hand";
    }
    return arm;
}

Light ReadLight(const toml::table& t, const std::string& source, bool hasPlayer, bool hasAds) {
    OnlyKeys(t, {"component", "field", "then", "also", "multiplier", "arm"}, source, "[light]");
    Light l{Text(t, "component", source, "[light]"), Text(t, "field", source, "[light]")};
    if (const toml::node* then = t.get("then")) {
        const toml::array* steps = then->as_array();
        if (!steps || steps->empty()) Fail(source, "[light] then must be a list of field names");
        for (const toml::node& step : *steps) {
            const auto name = step.value<std::string>();
            if (!name || name->empty()) Fail(source, "[light] then must be a list of field names");
            if (name->find(' ') != std::string::npos) Fail(source, "[light] then takes one field or @Type a step, with no spaces");
            l.then.push_back(Step(*name, source, "[light] then"));
        }
    }
    if (t.get("also")) l.also = FieldPaths(t, "also", source, "[light]");
    if (const toml::node* m = t.get("multiplier")) {
        const auto v = m->value<double>();
        if (!v || *v < 0.0 || *v > 5.0) Fail(source, "[light] multiplier must be from 0 to 5");
        l.multiplier = *v;
    }
    if (const toml::node* arm = t.get("arm")) {
        const toml::table* a = arm->as_table();
        if (!a) Fail(source, "[light.arm] must be a table");
        l.arm = ReadArm(*a, source, hasPlayer, hasAds);
    }
    return l;
}

Head ReadHead(const toml::table& t, const std::string& source, bool hasPlayer) {
    OnlyKeys(t, {"neck", "head", "after", "shadow_child", "shadow_after", "copies_under_root", "copies_component", "copies_fields"}, source, "[head]");
    if (!hasPlayer) Fail(source, "[head] turns the player's skeleton, so it needs [player]");
    Head h;
    h.neck = AsciiText(t, "neck", source, "[head]");
    h.head = AsciiText(t, "head", source, "[head]");
    h.after = Text(t, "after", source, "[head]");
    h.shadowChild = OptionalAsciiText(t, "shadow_child", source, "[head]");
    if (!h.shadowChild.empty() && (h.shadowChild.front() == '/' || h.shadowChild.back() == '/' || h.shadowChild.find("//") != std::string::npos))
        Fail(source, "[head] shadow_child must be child names separated by single '/'");
    h.shadowAfter = OptionalText(t, "shadow_after", source, "[head]");
    if (h.shadowChild.empty() != h.shadowAfter.empty()) Fail(source, "[head] shadow_child and shadow_after go together");
    h.copiesUnderRoot = Flag(t, "copies_under_root", source, "[head]");
    if (t.contains("copies_component") != t.contains("copies_fields"))
        Fail(source, "[head] copies_component and copies_fields go together: the player's component and the fields holding the head meshes");
    if (t.contains("copies_component")) {
        h.copiesComponent = AsciiText(t, "copies_component", source, "[head]");
        h.copiesFields = FieldPaths(t, "copies_fields", source, "[head]");
    }
    return h;
}

FirstPersonControls ReadControls(const toml::node& node, const std::string& source) {
    const toml::table* c = node.as_table();
    const std::string where = "[first_person.controls]";
    if (!c) Fail(source, where + " must be a table");
    OnlyKeys(*c, {"singleton", "method", "then", "controllers", "yaw", "pitch", "positions", "rotations", "controllable", "main",
                  "main_positions", "main_rotations", "switching", "held_component", "held_method"},
             source, where);
    FirstPersonControls k;
    k.controller = GetterChain(*c, source, where, GateCheck::HoldsWhen::Null, "no camera controller");
    const toml::array& types = List(*c, "controllers", source, where);
    if (types.empty()) Fail(source, where + " controllers must name the player camera controller's type");
    for (const toml::node& n : types) {
        const auto name = n.value<std::string>();
        if (!name || name->empty()) Fail(source, where + " controllers must be type names");
        k.controllers.push_back(Ascii(*name, source, where + " controllers"));
    }
    k.yaw = AsciiText(*c, "yaw", source, where);
    k.pitch = AsciiText(*c, "pitch", source, where);
    const auto fields = [&](const char* key) {
        std::vector<std::string> out;
        const toml::array& list = List(*c, key, source, where);
        if (list.empty()) Fail(source, where + " " + key + " must name at least one field");
        for (const toml::node& n : list) {
            const auto name = n.value<std::string>();
            if (!name || name->empty()) Fail(source, where + " " + key + " must be field names");
            out.push_back(Ascii(*name, source, where + " " + key));
        }
        return out;
    };
    k.positions = fields("positions");
    k.rotations = fields("rotations");
    if (c->contains("controllable")) k.controllable = AsciiText(*c, "controllable", source, where);
    if (c->contains("main") != c->contains("main_positions") || c->contains("main") != c->contains("main_rotations"))
        Fail(source, where + " main, main_positions and main_rotations go together: the main camera controller and its camera's fields");
    if (c->contains("main")) {
        k.main = AsciiText(*c, "main", source, where);
        k.mainPositions = fields("main_positions");
        k.mainRotations = fields("main_rotations");
    }
    if (c->contains("switching")) {
        if (k.main.empty()) Fail(source, where + " switching is a getter of the main camera controller, so it needs main");
        k.switching = AsciiText(*c, "switching", source, where);
    }
    if (c->contains("held_component") != c->contains("held_method"))
        Fail(source, where + " held_component and held_method go together: the player's component and its bool getter");
    if (c->contains("held_component")) {
        k.heldComponent = AsciiText(*c, "held_component", source, where);
        k.heldMethod = AsciiText(*c, "held_method", source, where);
    }
    return k;
}

// [[first_person.turn_body_unless]]: checks read as a [[gate]]'s are, each with
// the reason the log gives.
std::vector<GateCheck> ReadTurnBodyUnless(const toml::node& node, const std::string& source) {
    const std::string where = "[[first_person.turn_body_unless]]";
    const toml::array* checks = node.as_array();
    if (!checks || checks->empty()) Fail(source, "[first_person] turn_body_unless must be a list of " + where + " tables");
    std::vector<GateCheck> out;
    for (const toml::node& n : *checks) {
        const toml::table* t = n.as_table();
        if (!t) Fail(source, "[first_person] turn_body_unless must be a list of " + where + " tables");
        OnlyKeys(*t, {"singleton", "method", "then", "field", "holds_when", "value", "arg_enum", "arg", "reason"}, source, where);
        GateCheck c = ReadCheck(*t, source, where);
        c.reason = Text(*t, "reason", source, where);
        out.push_back(std::move(c));
    }
    return out;
}

FirstPerson ReadFirstPerson(const toml::table& t, const std::string& source, bool hasPlayer) {
    OnlyKeys(t, {"bone", "eye_offset_m", "fov", "near_clip_m", "start_on", "hide", "hide_component", "hide_fields", "turn_body",
                 "turn_body_after", "turn_body_unless", "controls"},
             source, "[first_person]");
    if (!hasPlayer) Fail(source, "[first_person] puts the eye on the player's skeleton, so it needs [player]");
    FirstPerson f;
    f.bone = AsciiText(t, "bone", source, "[first_person]");
    if (const toml::node* n = t.get("eye_offset_m")) {
        const toml::array* a = n->as_array();
        if (!a || a->size() != 3) Fail(source, "[first_person] eye_offset_m must be [right, up, ahead] in metres");
        for (std::size_t i = 0; i < 3; ++i) {
            const auto v = (*a)[i].value<double>();
            if (!v || !std::isfinite(*v) || std::fabs(*v) > 1.0) Fail(source, "[first_person] eye_offset_m must be [right, up, ahead] in metres, each within 1");
            f.eyeOffsetM[i] = *v;
        }
    }
    if (const toml::node* n = t.get("fov")) {
        const auto v = n->value<double>();
        if (!v || !std::isfinite(*v) || *v <= 0 || *v >= 180) Fail(source, "[first_person] fov must be above 0 and below 180, or left out to keep the game's");
        f.fov = *v;
    }
    if (const toml::node* n = t.get("near_clip_m")) {
        const auto v = n->value<double>();
        if (!v || !(*v > 0) || *v > 1) Fail(source, "[first_person] near_clip_m must be above 0 and at most 1");
        f.nearClipM = *v;
    }
    f.startOn = Flag(t, "start_on", source, "[first_person]", f.startOn);
    if (t.get("hide"))
        for (const toml::node& n : List(t, "hide", source, "[first_person]")) {
            const auto name = n.value<std::string>();
            if (!name || name->empty()) Fail(source, "[first_person] hide must be GameObject names");
            if (name->find('*') != std::string::npos && (name->find('*') != name->size() - 1 || name->size() == 1))
                Fail(source, "[first_person] hide takes a * only at the end of a name, after at least one letter");
            f.hide.push_back(Ascii(*name, source, "[first_person] hide"));
        }
    if (t.contains("hide_component") != t.contains("hide_fields"))
        Fail(source, "[first_person] hide_component and hide_fields go together: the player's component and the fields holding its head meshes");
    if (t.contains("hide_component")) {
        f.hideComponent = AsciiText(t, "hide_component", source, "[first_person]");
        f.hideFields = FieldPaths(t, "hide_fields", source, "[first_person]");
    }
    if (t.contains("turn_body") != t.contains("turn_body_after"))
        Fail(source, "[first_person] turn_body and turn_body_after go together: the joint and the stage after which it is turned");
    if (t.contains("turn_body")) {
        f.turnBody = AsciiText(t, "turn_body", source, "[first_person]");
        f.turnBodyAfter = Text(t, "turn_body_after", source, "[first_person]");
    }
    if (const toml::node* unless = t.get("turn_body_unless")) f.turnBodyUnless = ReadTurnBodyUnless(*unless, source);
    if (const toml::node* controls = t.get("controls")) f.controls = ReadControls(*controls, source);
    if (!f.turnBodyUnless.empty() && f.turnBody.empty() && !f.controls)
        Fail(source, "[[first_person.turn_body_unless]] says when the body is not turned, so it needs [first_person] turn_body or [first_person.controls]");
    return f;
}

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    toml::table doc;
    try {
        doc = toml::parse(text, source);
    } catch (const toml::parse_error& e) {
        Fail(source, std::string(e.description()) + " at line " + std::to_string(e.source().begin.line));
    }
    OnlyKeys(doc, {"schema", "game", "gate", "player", "ads", "collision", "reticle", "markers", "light", "head",
                    "first_person", "stereo"},
             source, "the profile");

    const auto schema = doc["schema"].value_exact<int64_t>();
    if (!schema || *schema != kSchema) Fail(source, "schema must be " + std::to_string(kSchema));

    Profile p;
    p.source = source;

    const toml::table* game = Section(doc, "game", source);
    if (!game) Fail(source, "needs [game]");
    ReadGame(*game, source, p);

    if (const toml::node* gate = doc.get("gate")) p.gate = ReadGates(*gate, source);
    uht::profile::LiftPvpGates(p.anticheat, p.gate);

    if (const toml::table* t = Section(doc, "player", source)) p.player = ReadPlayer(*t, source);
    const bool hasPlayer = p.player.has_value();
    if (const toml::table* t = Section(doc, "ads", source)) p.ads = ReadAds(*t, source, hasPlayer);
    if (const toml::table* t = Section(doc, "collision", source)) p.collision = ReadCollision(*t, source, hasPlayer);
    if (const toml::table* t = Section(doc, "reticle", source)) p.reticle = ReadReticle(*t, source, hasPlayer);
    if (const toml::table* t = Section(doc, "markers", source)) p.markers = ReadMarkers(*t, source);
    if (const toml::table* t = Section(doc, "light", source)) p.light = ReadLight(*t, source, hasPlayer, p.ads.has_value());
    if (const toml::table* t = Section(doc, "head", source)) p.head = ReadHead(*t, source, hasPlayer);
    if (const toml::table* t = Section(doc, "first_person", source)) p.firstPerson = ReadFirstPerson(*t, source, hasPlayer);
    if (const toml::table* t = Section(doc, "stereo", source)) p.stereo = ReadStereo(*t, source);
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName, const std::function<uht::profile::ExeFacts()>& exe) {
    if (std::optional<Profile> found = uht::profile::Find<Profile>(dir, exeName, Parse, exe)) return std::move(*found);
    Profile p;
    p.source = "engine defaults (no profile in " + uht::profile::Narrow(dir) + " names " + uht::profile::Narrow(exeName) + ")";
    return p;
}

}  // namespace uht::re::profile
