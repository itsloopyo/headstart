// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <stdexcept>

namespace uht::pdb::profile {
namespace {

using uht::profile::Reader;

Path ParsePath(Reader& r, const std::string& text) {
    try {
        return Path::Parse(text);
    } catch (const std::runtime_error& e) {
        r.Fail(e.what());
    }
}

std::optional<Path> OptionalPath(Reader& r, const toml::table& t, const char* key) {
    const auto text = r.String(t, key);
    if (!text) return std::nullopt;
    return ParsePath(r, *text);
}

std::string Required(Reader& r, const toml::table& t, const char* key, const char* where) {
    const auto s = r.String(t, key);
    if (!s || s->empty()) r.Fail(std::string(where) + " needs " + key);
    return *s;
}

void ReadView(Reader& r, Profile& p) {
    const toml::table* t = r.Section("view");
    if (!t) r.Fail("needs [view]: where the view is and which function to put the head pose in");
    View& v = p.view;
    v.hook = Required(r, *t, "hook", "[view]");
    const std::string mode = Required(r, *t, "mode", "[view]");
    if (mode == "around") v.mode = View::Mode::Around;
    else if (mode == "rebuild") v.mode = View::Mode::Rebuild;
    else r.Fail("[view] mode must be around or rebuild, not " + mode);
    try {
        v.convention = ParseConvention(Required(r, *t, "convention", "[view]"));
    } catch (const std::runtime_error& e) {
        r.Fail(std::string("[view] ") + e.what());
    }
    v.unitsPerMetre = r.Number(*t, "units_per_metre").value_or(0.0);
    if (!(v.unitsPerMetre > 0)) r.Fail("[view] needs units_per_metre above 0: how many of the game's units make a metre");
    v.position = ParsePath(r, Required(r, *t, "position", "[view]"));
    v.angles = OptionalPath(r, *t, "angles");
    v.yaw = OptionalPath(r, *t, "yaw");
    v.pitch = OptionalPath(r, *t, "pitch");
    v.roll = OptionalPath(r, *t, "roll");
    const bool separate = v.yaw || v.pitch || v.roll;
    if (separate == v.angles.has_value()) r.Fail("[view] needs either angles, or yaw, pitch and roll");
    if (separate && !(v.yaw && v.pitch && v.roll)) r.Fail("[view] yaw, pitch and roll go together");
    v.fov = OptionalPath(r, *t, "fov");
    v.frame = OptionalPath(r, *t, "frame");
    if (const auto when = r.String(*t, "active_when")) {
        const std::size_t eq = when->find("==");
        const std::size_t amp = eq == std::string::npos ? eq : when->find('&', eq);
        const auto trim = [](std::string s) {
            s.erase(0, s.find_first_not_of(" \t"));
            s.erase(s.find_last_not_of(" \t") + 1);
            return s;
        };
        const std::string pointer = eq == std::string::npos ? std::string{} : trim(when->substr(0, eq));
        const std::string target = amp == std::string::npos ? std::string{} : trim(when->substr(amp + 1));
        if (pointer.empty() || target.empty() || !trim(when->substr(eq + 2, amp - eq - 2)).empty())
            r.Fail("[view] active_when must read \"<pointer path> == &<global>\", not \"" + *when + "\"");
        v.activePointer = ParsePath(r, pointer);
        v.activeTarget = target;
    }
    v.derived = r.Strings(*t, "derived", true);
    if (v.mode == View::Mode::Rebuild && v.derived.empty())
        r.Fail("[view] mode rebuild needs derived: the globals the hook builds from the view");
    if (v.mode == View::Mode::Around && !v.derived.empty()) r.Fail("[view] derived is for mode rebuild");
}

std::string Trim(const std::string& s) {
    const std::size_t from = s.find_first_not_of(" \t");
    if (from == std::string::npos) return {};
    return s.substr(from, s.find_last_not_of(" \t") - from + 1);
}

// The trace's named arguments; `once` for those a cast takes one of.
struct TraceWord {
    const char* word;
    Trace::Arg arg;
    bool once;
};
constexpr TraceWord kTraceWords[] = {
    {"from", Trace::Arg::From, true}, {"direction", Trace::Arg::Direction, true}, {"distance", Trace::Arg::Distance, true},
    {"to", Trace::Arg::To, true},     {"result", Trace::Arg::Result, true},       {"zero", Trace::Arg::Zero, false},
};

void CheckGates(Reader& r, const Profile& p) {
    for (const Gate& g : p.gates) {
        if (g.kind == Gate::Kind::Class || g.kind == Gate::Kind::ViewNear)
            r.Fail("the PDB backend has no class or view_near gates; read the game's own state with while_true and the like");
        if (g.unreadable == Gate::Unreadable::PassIfMissing)
            r.Fail("unreadable = pass_if_missing means nothing here: every name is bound at load, and a missing one stops the load");
    }
}

void ReadFollows(Reader& r, Profile& p) {
    for (const toml::table* t : r.List("follow")) {
        Follow f;
        f.hook = Required(r, *t, "hook", "[[follow]]");
        f.owner = OptionalPath(r, *t, "owner");
        f.from = OptionalPath(r, *t, "from");
        f.to = OptionalPath(r, *t, "to");
        if ((f.owner || f.from || f.to) && !(f.owner && f.from && f.to))
            r.Fail("[[follow]] owner, from and to go together; leave all three out when component is the light's angles");
        p.followHooks.push_back(std::move(f));
    }
    for (const auto& f : p.follows)
        if (f.component.IsArgRooted())
            r.Fail("[[follow]] component " + f.component.Text() + " names the carried thing outside any call, not an argument");
}

void ReadScopes(Reader& r, Profile& p) {
    for (const toml::table* t : r.List("scope")) {
        Scope s;
        s.function = Required(r, *t, "function", "[[scope]]");
        const std::string view = Required(r, *t, "view", "[[scope]]");
        if (view != "clean") r.Fail("[[scope]] view must be clean, not " + view);
        if (p.view.mode != View::Mode::Rebuild)
            r.Fail("[[scope]] needs [view] mode rebuild: in mode around the view is the game's outside the hook already");
        p.scopes.push_back(std::move(s));
    }
}

Condition ParseCondition(Reader& r, const std::string& text, const std::string& where) {
    Condition c;
    const std::size_t eq = text.find("=="), ne = text.find("!=");
    const std::size_t op = ne == std::string::npos ? eq : eq == std::string::npos ? ne : std::string::npos;
    c.equal = op == eq;
    const std::string path = op == std::string::npos ? std::string{} : Trim(text.substr(0, op));
    c.value = op == std::string::npos ? std::string{} : Trim(text.substr(op + 2));
    if (path.empty() || c.value.empty() || c.value.find_first_of(" \t=!") != std::string::npos)
        r.Fail(where + " must read \"<path> == <enumerator or whole number>\", or with !=, not \"" + text + "\"");
    c.path = ParsePath(r, path);
    return c;
}

void ReadReticle(Reader& r, Profile& p) {
    const toml::table* t = r.Section("reticle");
    if (!t) return;
    Reticle ret;
    ret.hook = Required(r, *t, "hook", "[reticle]");
    ret.x = ParsePath(r, Required(r, *t, "x", "[reticle]"));
    ret.y = ParsePath(r, Required(r, *t, "y", "[reticle]"));
    ret.relative = r.Bool(*t, "relative").value_or(false);
    ret.aspect = OptionalPath(r, *t, "aspect");
    ret.width = OptionalPath(r, *t, "width");
    ret.height = OptionalPath(r, *t, "height");
    ret.fov = OptionalPath(r, *t, "fov");
    ret.aim = OptionalPath(r, *t, "aim");
    if (const auto when = r.String(*t, "when")) ret.when = ParseCondition(r, *when, "[reticle] when");
    uht::profile::ReadReticle(r, *t, ret.shared);
    if (ret.relative) {
        if (!ret.width || !ret.height) r.Fail("[reticle] relative needs width and height, the screen x and y count across");
        if (ret.aspect) r.Fail("[reticle] with relative the aspect is width / height; leave aspect out");
    } else {
        if (!ret.aspect) r.Fail("[reticle] needs aspect");
        if (ret.width || ret.height) r.Fail("[reticle] width and height are for relative");
    }
    if (!ret.fov && !p.view.fov) r.Fail("[reticle] needs fov, or [view] fov, to project the aim");
    p.reticle = std::move(ret);
}

void ReadReticleFollows(Reader& r, Profile& p) {
    const char* where = "[[reticle_follow]]";
    for (const toml::table* t : r.List("reticle_follow")) {
        if (!p.reticle) r.Fail("[[reticle_follow]] moves with the crosshair, so it needs [reticle]");
        ReticleFollow f;
        f.hook = Required(r, *t, "hook", where);
        f.x = ParsePath(r, Required(r, *t, "x", where));
        f.y = ParsePath(r, Required(r, *t, "y", where));
        f.width = ParsePath(r, Required(r, *t, "width", where));
        f.height = ParsePath(r, Required(r, *t, "height", where));
        for (const std::string& w : r.Strings(*t, "when", true)) f.when.push_back(ParseCondition(r, w, "[[reticle_follow]] when"));
        f.unlessInside = r.Strings(*t, "unless_inside", true);
        f.pincushion = OptionalPath(r, *t, "pincushion");
        if (const auto when = r.String(*t, "pincushion_when"))
            f.pincushionWhen = ParseCondition(r, *when, "[[reticle_follow]] pincushion_when");
        if (f.pincushionWhen && !f.pincushion) r.Fail("[[reticle_follow]] pincushion_when needs pincushion, the warp's curve");
        if (f.pincushion && f.pincushion->IsArgRooted())
            r.Fail("[[reticle_follow]] pincushion " + f.pincushion->Text() + " names the warp's curve outside any call, not an argument");
        p.reticleFollows.push_back(std::move(f));
    }
    if (p.reticleFollows.empty()) return;
    if (p.reticle->aim && p.reticle->aim->IsArgRooted())
        r.Fail("[[reticle_follow]] needs the [reticle] aim outside its hook's arguments, to read it in other hooks too");
    if (p.reticle->fov && p.reticle->fov->IsArgRooted())
        r.Fail("[[reticle_follow]] needs the [reticle] fov outside its hook's arguments, to read it in other hooks too");
}

void ReadWeapon(Reader& r, Profile& p) {
    const toml::table* t = r.Section("weapon");
    if (!t) return;
    Weapon w;
    w.matrix = Required(r, *t, "matrix", "[weapon]");
    w.inverse = Required(r, *t, "inverse", "[weapon]");
    w.worldFov = ParsePath(r, Required(r, *t, "world_fov", "[weapon]"));
    w.draw = Required(r, *t, "draw", "[weapon]");
    w.pass = Required(r, *t, "pass", "[weapon]");
    w.passFov = ParsePath(r, Required(r, *t, "pass_fov", "[weapon]"));
    w.tags = Required(r, *t, "tags", "[weapon]");
    w.muzzle = ParsePath(r, Required(r, *t, "muzzle", "[weapon]"));
    if (!w.passFov.IsArgRooted()) r.Fail("[weapon] pass_fov is an argument of pass, the FOV that pass is drawn at");
    if (!w.muzzle.IsArgRooted()) r.Fail("[weapon] muzzle is in the arguments of tags, the call that reads it back");
    if (w.worldFov.IsArgRooted()) r.Fail("[weapon] world_fov names the world's FOV outside any call, not an argument");
    const std::vector<std::string>& derived = p.view.derived;
    if (std::find(derived.begin(), derived.end(), w.matrix) == derived.end())
        r.Fail("[weapon] matrix " + w.matrix + " is not in [view] derived, so the clean view of it is not kept");
    p.weapon = std::move(w);
}

void ReadCollision(Reader& r, Profile& p) {
    const toml::table* collision = r.Section("collision");
    if (collision) uht::profile::ReadCollision(r, *collision, p.collision);
    if (!p.collision.enabled) {
        if (collision && (r.Node(*collision, "trace") || r.Node(*collision, "normal") || r.Node(*collision, "fraction")))
            r.Fail("[collision] trace, normal and fraction mean nothing with enabled = false");
        return;
    }
    const auto trace = collision ? r.String(*collision, "trace") : std::nullopt;
    if (!trace) r.Fail("[collision] needs trace: the game's line cast that keeps the lean out of walls, or set enabled = false");
    try {
        p.trace = ParseTrace(*trace);
    } catch (const std::runtime_error& e) {
        r.Fail(std::string("[collision] ") + e.what());
    }
    p.trace->normal = OptionalPath(r, *collision, "normal");
    p.trace->fraction = OptionalPath(r, *collision, "fraction");
    if (p.trace->FillsResult() && !p.trace->fraction)
        r.Fail("[collision] needs fraction: where the trace's result says how far along the line it went");
    if (!p.trace->FillsResult() && p.trace->fraction)
        r.Fail("[collision] fraction is for a trace that fills a result; this one returns the distance it went");
}

}  // namespace

bool Trace::FillsResult() const {
    for (Arg a : args)
        if (a == Arg::Result) return true;
    return false;
}

Trace ParseTrace(const std::string& text) {
    const auto fail = [&](const std::string& why) { return std::runtime_error("trace \"" + text + "\": " + why); };
    const std::size_t open = text.find('('), close = text.rfind(')');
    if (open == std::string::npos || close == std::string::npos || close < open || !Trim(text.substr(close + 1)).empty())
        throw fail("write it as a call, function(arguments)");
    Trace t;
    t.function = Trim(text.substr(0, open));
    if (t.function.empty()) throw fail("names no function");
    const auto has = [&t](Trace::Arg a) { return std::find(t.args.begin(), t.args.end(), a) != t.args.end(); };
    const std::string inside = text.substr(open + 1, close - open - 1);
    for (std::size_t at = 0; at <= inside.size();) {
        std::size_t comma = inside.find(',', at);
        if (comma == std::string::npos) comma = inside.size();
        const std::string arg = Trim(inside.substr(at, comma - at));
        at = comma + 1;
        std::uint64_t literal = 0;
        std::vector<std::string> names;
        const auto word = std::find_if(std::begin(kTraceWords), std::end(kTraceWords),
                                       [&arg](const TraceWord& w) { return arg == w.word; });
        if (word != std::end(kTraceWords)) {
            if (word->once && has(word->arg)) throw fail(arg + " is passed twice");
            t.args.push_back(word->arg);
        } else if (arg == "true" || arg == "false") {
            literal = arg == "true";
            t.args.push_back(Trace::Arg::Literal);
        } else if (!arg.empty() && (std::isalpha(static_cast<unsigned char>(arg[0])) || arg[0] == '_')) {
            for (std::size_t from = 0; from <= arg.size();) {
                std::size_t bar = arg.find('|', from);
                if (bar == std::string::npos) bar = arg.size();
                const std::string name = Trim(arg.substr(from, bar - from));
                from = bar + 1;
                const bool ident = !name.empty() && !std::isdigit(static_cast<unsigned char>(name[0])) &&
                                   std::all_of(name.begin(), name.end(), [](char c) {
                                       return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
                                   });
                if (!ident)
                    throw fail("\"" + arg + "\" is not from, direction, distance, to, result, zero, an integer or enumerators joined by |");
                names.push_back(name);
            }
            t.args.push_back(Trace::Arg::Literal);
        } else {
            std::size_t used = 0;
            try {
                literal = static_cast<std::uint64_t>(std::stoll(arg, &used, 0));
            } catch (const std::logic_error&) {
                used = 0;
            }
            if (arg.empty() || used != arg.size())
                throw fail("\"" + arg + "\" is not from, direction, distance, to, result, zero, an integer or enumerators joined by |");
            t.args.push_back(Trace::Arg::Literal);
        }
        t.literals.push_back(literal);
        t.literalNames.push_back(std::move(names));
    }
    const bool from = has(Trace::Arg::From), direction = has(Trace::Arg::Direction), distance = has(Trace::Arg::Distance),
               to = has(Trace::Arg::To), result = has(Trace::Arg::Result);
    if (to || result) {
        if (!from || !to || !result || direction || distance)
            throw fail("a cast that fills a result takes from, to and result, and no direction or distance");
    } else if (!from || !direction || !distance) {
        throw fail("needs from, direction and distance among its arguments, or from, to and result");
    }
    return t;
}

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::PathRules<Path> rules{
        [](const std::string& text) {
            try {
                return Path::Parse(text);
            } catch (const std::runtime_error& e) {
                throw std::invalid_argument(e.what());
            }
        },
        [](const std::string& text) -> Path {
            throw std::invalid_argument("\"" + text + "\" names no value; a PDB path starts from a global, a call or an argument");
        },
        true};
    uht::profile::ReadShared(r, "pdb", rules, p);
    if (p.exes.empty()) r.Fail("[game] needs exe");
    if (const toml::table* game = r.Section("game")) p.pdbDirs = r.Strings(*game, "pdb_dirs");

    CheckGates(r, p);
    ReadFollows(r, p);
    ReadView(r, p);
    ReadScopes(r, p);
    ReadReticle(r, p);
    ReadReticleFollows(r, p);
    ReadWeapon(r, p);
    ReadCollision(r, p);
    if (p.zoom.enabled && !p.view.fov) r.Fail("zoom compensation needs [view] fov; name it, or set [zoom] enabled = false");
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    std::optional<Profile> p = uht::profile::Find<Profile>(dir, exeName, &Parse);
    if (!p)
        throw std::runtime_error("no profile for " + uht::profile::Narrow(exeName) + " in " + uht::profile::Narrow(dir) +
                                 ": the PDB backend needs one to know where the game keeps its view");
    return std::move(*p);
}

}  // namespace uht::pdb::profile
