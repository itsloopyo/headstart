// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <cctype>
#include <cmath>
#include <stdexcept>

#include "trackers.h"

namespace uht::mtf::profile {
namespace {

using uht::profile::PathRules;
using uht::profile::Reader;

bool IsName(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == ':')) return false;
    return true;
}

}  // namespace

namespace {
const std::string kStatusOpen = std::string(kPlayerRoot) + ".status(";
}

bool StatusActions::Is(const std::string& path) { return path.rfind(kStatusOpen, 0) == 0; }

StatusActions StatusActions::Parse(const std::string& path) {
    StatusActions out;
    const auto fail = [&] { throw std::invalid_argument("'" + path + "' is not " + kStatusOpen + "<action class>, ..., !<action class>)"); };
    if (!Is(path) || path.back() != ')') fail();
    std::string rest = path.substr(kStatusOpen.size(), path.size() - kStatusOpen.size() - 1) + ",";
    while (!rest.empty()) {
        std::string name = rest.substr(0, rest.find(','));
        rest.erase(0, name.size() + 1);
        name.erase(0, name.find_first_not_of(' '));
        const bool clear = !name.empty() && name.front() == '!';
        if (clear) name.erase(0, 1);
        if (!IsName(name)) fail();
        (clear ? out.clear : out.set).push_back(name);
    }
    if (out.set.empty()) fail();
    return out;
}

namespace {

// "<class>.<field>[.<field>...]": names only, letters, digits, '_' and "::";
// or "<class>.archive(<archive path>)", the class's flag for an archive; or
// "<class>.switch(<text>)", the class's dword a switch naming the text reads;
// or "player.action(<class>)", the action the player plays now in the
// controller holding that class's actions (action.h); or
// "player.status(...)", a bit of the player's status (status_find.h).
Path ParsePath(const std::string& text) {
    if (text.empty()) throw std::invalid_argument("a path is empty");
    if (text.find('.') == std::string::npos) throw std::invalid_argument("'" + text + "' names no field: give <class>.<field>");
    if (StatusActions::Is(text)) {
        StatusActions::Parse(text);
        return Path{text};
    }
    if (text.rfind(std::string(kPlayerRoot) + ".", 0) == 0) {
        const std::string open = std::string(kPlayerRoot) + ".action(";
        const std::string inside = text.size() > open.size() ? text.substr(open.size(), text.size() - open.size() - 1) : "";
        if (text.rfind(open, 0) != 0 || text.back() != ')' || !IsName(inside))
            throw std::invalid_argument("'" + text + "' is not " + kPlayerRoot + ".action(<class>)");
        return Path{text};
    }
    for (const std::string kind : {"archive", "switch"}) {
        const std::string open = "." + kind + "(";
        if (const std::size_t at = text.find(open); at != std::string::npos) {
            const std::string inside = text.substr(at + open.size(), text.size() - at - open.size() - (text.back() == ')' ? 1 : 0));
            if (!IsName(text.substr(0, at)) || text.back() != ')' || inside.empty() || inside.find_first_of("()\"") != std::string::npos)
                throw std::invalid_argument("'" + text + "' is not <class>." + kind + "(<" + (kind == "archive" ? "archive path" : "text") + ">)");
            return Path{text};
        }
    }
    for (char c : text)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.' || c == ':'))
            throw std::invalid_argument("'" + text + "' has a character a class or field name cannot have");
    return Path{text};
}

// A class gate's path: a class named alone, or the action the player plays.
Path ParseRoot(const std::string& text) {
    if (text.rfind(std::string(kPlayerRoot) + ".", 0) == 0) return ParsePath(text);
    if (text.empty() || text.find('.') != std::string::npos) throw std::invalid_argument("'" + text + "' is not a class name");
    return Path{text};
}

// A joint number, 0 to 254 (255 is the number table's "none").
int JointNumber(Reader& r, const std::optional<std::int64_t>& v, const char* what) {
    if (!v || *v < 0 || *v > 254) r.Fail(std::string(what) + " must be a joint number, 0 to 254");
    return static_cast<int>(*v);
}

FirstPersonControls ReadControls(Reader& r, const toml::table& c) {
    const std::string where = "[first_person.controls] ";
    FirstPersonControls k;
    const auto name = [&](const char* key, const char* what) {
        const std::string v = r.String(c, key).value_or("");
        if (!IsName(v)) r.Fail(where + key + " must name " + what);
        return v;
    };
    k.camera = name("camera", "the play camera's class");
    k.angles = name("angles", "the class of the sub-camera inside the play camera that the mouse turns");
    const bool byLine = c.contains("look_from") || c.contains("look_at");
    if (byLine && (c.contains("yaw") || c.contains("pitch") || c.contains("pitch_deg")))
        r.Fail(where + "takes either yaw, pitch and pitch_deg or look_from and look_at, not both");
    const std::optional<std::int64_t> args = r.Integer(c, "move_args");
    if (!args || (*args != 0 && *args != 2)) r.Fail(where + "move_args must be how many dwords the move takes on the stack: 0 or 2");
    k.moveArgs = static_cast<int>(*args);
    if (byLine) {
        k.lookFrom = name("look_from", "the angles class's vector field the sub-camera looks from");
        k.lookAt = name("look_at", "the angles class's vector field the sub-camera looks at");
    } else {
        k.yaw = name("yaw", "the angles class's field holding the yaw, in radians");
        k.pitch = name("pitch", "the angles class's field holding the pitch");
        k.pitchDeg = r.Number(c, "pitch_deg").value_or(0);
        if (!(k.pitchDeg > 0) || k.pitchDeg > 360)
            r.Fail(where + "pitch_deg must be the degrees one unit of pitch stands for, above 0 and at most 360");
    }
    k.turnBody = r.Bool(c, "turn_body").value_or(false);
    return k;
}

FirstPerson ReadFirstPerson(Reader& r, const toml::table& t) {
    FirstPerson f;
    f.bone = JointNumber(r, r.Integer(t, "bone"), "[first_person] bone");
    if (const toml::node* o = r.Node(t, "eye_offset_m")) {
        const toml::array* a = o->as_array();
        if (!a || a->size() != 3) r.Fail("[first_person] eye_offset_m must be [right, up, ahead] in metres");
        for (std::size_t i = 0; i < 3; ++i) {
            const std::optional<double> v = (*a)[i].value<double>();
            if (!v || !std::isfinite(*v) || std::fabs(*v) > 1.0)
                r.Fail("[first_person] eye_offset_m must be [right, up, ahead] in metres, each within 1");
            f.eyeOffsetM[i] = *v;
        }
    }
    f.fov = r.Number(t, "fov").value_or(f.fov);
    if (f.fov < 0 || f.fov >= 180) r.Fail("[first_person] fov must be above 0 and below 180 (degrees high), or left out to keep the game's");
    f.nearClipM = r.Number(t, "near_clip_m").value_or(f.nearClipM);
    if (!(f.nearClipM > 0)) r.Fail("[first_person] near_clip_m must be above 0");
    f.startOn = r.Bool(t, "start_on").value_or(f.startOn);
    f.follow = r.String(t, "follow").value_or("");
    if (const toml::node* o = r.Node(t, "hide")) {
        const toml::array* a = o->as_array();
        if (!a) r.Fail("[first_person] hide must be a list of joint numbers");
        for (const toml::node& n : *a) f.hide.push_back(JointNumber(r, n.value<std::int64_t>(), "[first_person] hide"));
    }
    if (const toml::table* c = r.Table(t, "controls", "[first_person.controls]")) {
        if (f.follow.empty()) r.Fail("[first_person.controls] turns the player [first_person] follows, so it needs [first_person] follow");
        f.controls = ReadControls(r, *c);
    }
    return f;
}

Reticle ReadGuiReticle(Reader& r, const toml::table& t) {
    Reticle ret;
    const toml::array* a = r.Node(t, "gui") ? r.Node(t, "gui")->as_array() : nullptr;
    if (!a || a->empty()) r.Fail("[reticle] gui must list the classes of the HUD units that are the crosshair");
    for (const toml::node& n : *a) {
        const std::optional<std::string> name = n.value<std::string>();
        if (!name || !IsName(*name)) r.Fail("[reticle] gui must list class names");
        ret.gui.push_back(*name);
    }
    ret.canvas = r.String(t, "canvas").value_or("");
    const std::size_t dot = ret.canvas.find('.');
    if (dot == std::string::npos || !IsName(ret.canvas.substr(0, dot)) || !IsName(ret.canvas.substr(dot + 1)))
        r.Fail("[reticle] canvas must name the rect field the HUD's canvas is read from: <class>.<field>");
    for (const char* other : {"sprites", "parts", "shooter", "hit", "eased_anchor"})
        if (t.contains(other)) r.Fail(std::string("[reticle] gui moves a HUD of the game's by the aim alone, so it takes no ") + other);
    return ret;
}

Reticle ReadReticle(Reader& r, const toml::table& t) {
    if (t.contains("gui")) return ReadGuiReticle(r, t);
    Reticle ret;
    ret.sprites = r.String(t, "sprites").value_or("");
    ret.parts = r.String(t, "parts").value_or("");
    ret.shooter = r.String(t, "shooter").value_or("");
    ret.hit = r.String(t, "hit").value_or("");
    if (ret.sprites.empty() == ret.parts.empty())
        r.Fail("[reticle] takes one of sprites (the crosshair's cSprites) and parts (the unit class whose cIdParts are the crosshair)");
    if (!ret.sprites.empty() && !IsName(ret.sprites)) r.Fail("[reticle] sprites must name the crosshair's cSprites (their mName)");
    if (!ret.parts.empty() && !IsName(ret.parts)) r.Fail("[reticle] parts must name the unit class whose cIdParts are the crosshair");
    if (ret.shooter.empty() || !IsName(ret.shooter)) r.Fail("[reticle] shooter must name the unit class that holds the shot's trace");
    if (r.Node(t, "hit") && !IsName(ret.hit)) r.Fail("[reticle] hit must name the shooter's field that holds where the shot lands");
    ret.easedAnchor = r.Bool(t, "eased_anchor").value_or(false);
    if (ret.easedAnchor && ret.sprites.empty()) r.Fail("[reticle] eased_anchor is about a crosshair of sprites, so it needs sprites");
    return ret;
}

Head ReadHead(Reader& r, const toml::table& t, const std::optional<FirstPerson>& firstPerson) {
    Head h;
    h.neck = JointNumber(r, r.Integer(t, "neck"), "[head] neck");
    h.head = JointNumber(r, r.Integer(t, "head"), "[head] head");
    if (h.neck == h.head) r.Fail("[head] neck and head must be different joints");
    h.models = r.String(t, "models").value_or("");
    if (r.Node(t, "models") && !IsName(h.models))
        r.Fail("[head] models must name the unit class of the models attached to the player that carry its neck and head joints");
    if (!firstPerson || firstPerson->follow.empty())
        r.Fail("[head] turns the player [first_person] follows, so it needs [first_person] with follow");
    return h;
}

// An [ads] aiming path on the crosshair ("crosshair.<field>") needs a
// [reticle] with sprites, and names one field.
void CheckCrosshairAiming(Reader& r, const Profile& p) {
    if (!p.ads) return;
    const std::string root = std::string(kCrosshairRoot) + ".";
    for (const Path& a : p.ads->aiming) {
        if (a.text.rfind(root, 0) != 0) continue;
        if (!p.reticle || p.reticle->sprites.empty())
            r.Fail("[ads] aiming '" + a.text + "' reads the crosshair's sprites, so it needs a [reticle] with sprites");
        if (a.text.size() == root.size() || a.text.find('.', root.size()) != std::string::npos)
            r.Fail("[ads] aiming '" + a.text + "' names one field of the crosshair's sprites: " + kCrosshairRoot + ".<field>");
    }
}

Players ReadPlayers(Reader& r, const toml::table& t, const Profile& p) {
    Players out;
    const std::optional<std::int64_t> n = r.Integer(t, "viewports");
    if (!n || *n < 2 || *n > uht::view::Trackers::kMaxPlayers)
        r.Fail("[players] viewports must be how many of the camera system's viewports are a local player's, 2 to " +
               std::to_string(uht::view::Trackers::kMaxPlayers));
    out.viewports = static_cast<int>(*n);
    if (!p.firstPerson || p.firstPerson->follow.empty())
        r.Fail("[players] tells the players apart by the one each camera belongs to, so it needs [first_person] with follow");
    if (p.reticle && p.reticle->parts.empty() && p.reticle->sprites.empty())
        r.Fail("[players] moves a crosshair of parts or sprites for each player; a [reticle] gui is player one's alone");
    return out;
}

// A path on the player ("player.action(...)") reads the player the camera
// belongs to, which [first_person] follow finds.
void CheckPlayerPaths(Reader& r, const Profile& p) {
    const std::string root = std::string(kPlayerRoot) + ".";
    const bool follows = p.firstPerson && !p.firstPerson->follow.empty();
    const auto check = [&](const Path& path) {
        if (!follows && path.text.rfind(root, 0) == 0)
            r.Fail("'" + path.text + "' reads the player the camera belongs to, so it needs [first_person] with follow");
    };
    for (const auto& gate : p.gates) {
        check(gate.path);
        if (gate.kind == uht::profile::BasicGate<Path>::Kind::Class && StatusActions::Is(gate.path.text))
            r.Fail("'" + gate.path.text + "' is a bit, and a class gate looks at an object");
        for (const Path& u : gate.unless) check(u);
        for (const Path& u : gate.unlessAny) check(u);
    }
    if (p.ads)
        for (const Path& a : p.ads->aiming) check(a);
}

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::ReadShared(r, "mtf", PathRules<Path>{ParsePath, ParseRoot}, p, uht::profile::DrawsGameFov::Yes);
    if (const toml::table* t = r.Section("first_person")) p.firstPerson = ReadFirstPerson(r, *t);
    if (const toml::table* t = r.Section("reticle")) p.reticle = ReadReticle(r, *t);
    if (const toml::table* t = r.Section("head")) p.head = ReadHead(r, *t, p.firstPerson);
    if (const toml::table* t = r.Section("players")) p.players = ReadPlayers(r, *t, p);
    CheckCrosshairAiming(r, p);
    CheckPlayerPaths(r, p);
    if (const toml::table* t = r.Section("collision")) uht::profile::ReadCollision(r, *t, p.collision);
    // Read here rather than with the shared hotkeys: only a game with first person takes the key.
    if (const toml::table* t = r.Section("hotkeys")) {
        if (const auto key = r.String(*t, "first_person")) {
            if (!p.firstPerson) r.Fail("[hotkeys] first_person needs a [first_person] section");
            p.firstPerson->key = *key;
        }
    }
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    if (std::optional<Profile> p = uht::profile::Find<Profile>(dir, exeName, Parse)) return std::move(*p);
    throw std::runtime_error("no profile in " + uht::profile::Narrow(dir) + " names " + uht::profile::Narrow(exeName));
}

}  // namespace uht::mtf::profile
