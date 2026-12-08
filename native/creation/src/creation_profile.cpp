// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_profile.h"

#include <cameraunlock/memory/x64_analysis.h>

#include <stdexcept>

namespace uht::creation::profile {
namespace {

Path ParsePath(const std::string& text) {
    if (text == "camera_state" || text == "spot_light" || text == "gun_state" || text == "iron_sights") return Path{text, {}};
    Path p;
    for (std::size_t at = 0;;) {
        const std::size_t dot = text.find('.', at);
        p.nodes.push_back(text.substr(at, dot == std::string::npos ? std::string::npos : dot - at));
        if (p.nodes.back().empty())
            throw std::invalid_argument("path '" + text + "' has an empty node name (camera_state, or node names joined by dots)");
        if (dot == std::string::npos) break;
        at = dot + 1;
    }
    if (p.nodes.size() < 2)
        throw std::invalid_argument("path '" + text + "' names one node: a path goes from a node PlayerCharacter holds to a child of it");
    return p;
}

std::string Need(uht::profile::Reader& r, const toml::table& t, const char* where, const char* key) {
    auto v = r.String(t, key);
    if (!v || v->empty()) r.Fail(std::string(where) + " needs " + key);
    return *v;
}

// A C++ class name ("HUDCrosshair::FXCrosshairBase") whose RTTI name can be
// formed.
std::string ClassName(uht::profile::Reader& r, const toml::table& t, const char* where, const char* key) {
    std::string name = Need(r, t, where, key);
    try {
        cameraunlock::memory::x64::MangledClass(name);
    } catch (const std::invalid_argument& e) {
        r.Fail(std::string(where) + " " + key + ": " + e.what());
    }
    return name;
}

// Setting names ("fActivatePickLength:Interface") whose one common reader is
// the function a section finds.
std::vector<std::string> Reads(uht::profile::Reader& r, const toml::table& t, const char* where, const char* key = "reads") {
    std::vector<std::string> names = r.Strings(t, key);
    if (names.empty()) r.Fail(std::string(where) + " needs " + key + ", the settings its function reads");
    for (const std::string& n : names)
        if (n.empty()) r.Fail(std::string(where) + " " + key + " has an empty setting name");
    return names;
}

// The keys every Scaleform clip mover ([ship_reticle], [hud_reticle],
// [scope_reticle]) reads.
ShipReticle ReadClip(uht::profile::Reader& r, const toml::table& t, const char* w) {
    ShipReticle c;
    c.menu = ClassName(r, t, w, "menu");
    c.movieClass = ClassName(r, t, w, "movie_class");
    c.rootClass = ClassName(r, t, w, "root_class");
    c.clip = Need(r, t, w, "clip");
    c.scaledBy = r.Strings(t, "scaled_by");
    if (c.scaledBy.empty()) r.Fail(std::string(w) + " needs scaled_by, the clips from the movie's root down to the clip's parent");
    c.beside = r.Strings(t, "beside");
    if (c.beside.size() > 4) r.Fail(std::string(w) + " beside names more than 4 clips");
    for (std::size_t i = 0; i < c.beside.size(); ++i) {
        const std::string& b = c.beside[i];
        if (b.empty() || b == c.clip) r.Fail(std::string(w) + " beside names the clip itself or an empty clip");
        for (const std::string& s : c.scaledBy)
            if (b == s) r.Fail(std::string(w) + " beside names " + b + ", which is in scaled_by: it would move the clip too");
        for (std::size_t j = 0; j < i; ++j)
            if (b == c.beside[j]) r.Fail(std::string(w) + " beside names " + b + " twice");
    }
    return c;
}

// Two clip movers move clips of one Scaleform: the same movie and root classes.
bool SameScaleform(const ShipReticle& a, const ShipReticle& b) { return a.movieClass == b.movieClass && a.rootClass == b.rootClass; }

void ReadHudReticle(uht::profile::Reader& r, const toml::table& t, Profile& p) {
    p.hudReticle = ReadClip(r, t, "[hud_reticle]");
    p.hudReticle->marker = r.Bool(t, "marker").value_or(false);
    if (p.hudReticle->marker && !p.ads) r.Fail("[hud_reticle] marker shows the crosshair while the sights are up, and there is no [ads]");
    if (p.shipReticle && !SameScaleform(*p.shipReticle, *p.hudReticle))
        r.Fail("[hud_reticle] and [ship_reticle] move clips of one Scaleform: their movie and root classes must agree");
    if (p.shipReticle && p.shipReticle->menu == p.hudReticle->menu)
        r.Fail("[hud_reticle] and [ship_reticle] name the same menu, " + p.hudReticle->menu + "; each moves a clip of its own menu");
}

void ReadScopeReticle(uht::profile::Reader& r, const toml::table& t, Profile& p) {
    p.scopeReticle = ReadClip(r, t, "[scope_reticle]");
    ShipReticle& s = *p.scopeReticle;
    s.kept = r.Strings(t, "kept");
    if (s.kept.size() > 4) r.Fail("[scope_reticle] kept names more than 4 clips");
    for (std::size_t i = 0; i < s.kept.size(); ++i) {
        // A child's place is in the clip's units; a grandchild's would need its parent's scale too.
        if (s.kept[i].size() <= s.clip.size() + 1 || s.kept[i].compare(0, s.clip.size() + 1, s.clip + ".") != 0 ||
            s.kept[i].find('.', s.clip.size() + 1) != std::string::npos)
            r.Fail("[scope_reticle] kept names " + s.kept[i] + ", which is not a child of " + s.clip);
        for (std::size_t j = 0; j < i; ++j)
            if (s.kept[i] == s.kept[j]) r.Fail("[scope_reticle] kept names " + s.kept[i] + " twice");
    }
    for (const ShipReticle* o : {p.shipReticle ? &*p.shipReticle : nullptr, p.hudReticle ? &*p.hudReticle : nullptr}) {
        if (!o) continue;
        if (!SameScaleform(*o, s))
            r.Fail("[scope_reticle] moves a clip of the same Scaleform as the other reticles: their movie and root classes must agree");
        if (o->menu == s.menu) r.Fail("[scope_reticle] names the menu another reticle moves, " + s.menu);
    }
}

ReticleDisplay ReadReticleDisplay(uht::profile::Reader& r, const toml::table& t) {
    ReticleDisplay c;
    c.className = ClassName(r, t, "[reticle_display]", "class");
    c.clipClass = ClassName(r, t, "[reticle_display]", "clip_class");
    c.movie = Need(r, t, "[reticle_display]", "movie");
    c.stageWidth = r.Number(t, "stage_width").value_or(0);
    c.stageHeight = r.Number(t, "stage_height").value_or(0);
    if (c.stageWidth <= 0 || c.stageHeight <= 0) r.Fail("[reticle_display] needs stage_width and stage_height, the HUD movie's authored size");
    return c;
}

HitMarker ReadHitMarker(uht::profile::Reader& r, const toml::table& t, const Profile& p) {
    HitMarker c;
    c.className = ClassName(r, t, "[hit_marker]", "class");
    c.sink = ClassName(r, t, "[hit_marker]", "sink");
    c.event = ClassName(r, t, "[hit_marker]", "event");
    const auto impact = r.Integer(t, "impact_at");
    if (!impact || *impact < 0 || *impact > 0x1000) r.Fail("[hit_marker] needs impact_at, the event's impact point, from 0 to 0x1000");
    c.impactAt = static_cast<std::uint64_t>(impact.value_or(0));
    if (!p.reticleDisplay) r.Fail("[hit_marker] moves its marker through [reticle_display]'s scope, and there is none");
    return c;
}

Reticle ReadReticle(uht::profile::Reader& r, const toml::table& t) {
    Reticle c;
    c.menu = Need(r, t, "[reticle]", "menu");
    c.movie = Need(r, t, "[reticle]", "movie");
    c.clip = Need(r, t, "[reticle]", "clip");
    c.beside = r.Strings(t, "beside");
    return c;
}

Menu ReadMenu(uht::profile::Reader& r, const toml::table& t) {
    Menu m;
    m.className = Need(r, t, "[[menu]]", "class");
    const auto hold = r.Integer(t, "hold_after_ms").value_or(0);
    if (hold < 0 || hold > 10000) r.Fail("[[menu]] " + m.className + " hold_after_ms must be from 0 to 10000");
    m.holdAfterMs = static_cast<int>(hold);
    m.reason = Need(r, t, "[[menu]]", "reason");
    m.freezes = r.Bool(t, "freezes").value_or(false);
    m.stockSights = r.Bool(t, "stock_sights").value_or(false);
    if (m.stockSights && (m.freezes || m.holdAfterMs))
        r.Fail("[[menu]] " + m.className + " stock_sights does not hold the pose, so it takes neither freezes nor hold_after_ms");
    return m;
}

Collision ReadCollision(uht::profile::Reader& r, const toml::table& t) {
    Collision c;
    uht::profile::ReadCollision(r, t, c.shared);
    c.placeText = Need(r, t, "[collision]", "place_text");
    const auto layer = r.Integer(t, "layer");
    if (!layer || *layer < 0 || *layer > 127) r.Fail("[collision] needs layer, the collision layer the lean's ray is cast on, 0 to 127");
    c.layer = static_cast<std::uint32_t>(layer.value_or(0));
    const toml::node* list = r.Node(t, "blocking_layers");
    const toml::array* layers = list ? list->as_array() : nullptr;
    if (!layers || layers->empty()) r.Fail("[collision] needs blocking_layers, the collision layers of the level geometry a lean stops at");
    for (const toml::node& n : *layers) {
        const auto v = n.value<std::int64_t>();
        if (!v || *v < 0 || *v > 127) r.Fail("[collision] blocking_layers holds collision layers, 0 to 127");
        c.blockingLayers.push_back(static_cast<std::uint32_t>(*v));
    }
    return c;
}

FirstPersonRig ReadFirstPersonRig(uht::profile::Reader& r, const toml::table& t) {
    FirstPersonRig c;
    c.className = ClassName(r, t, "[first_person_rig]", "class");
    c.baseClass = ClassName(r, t, "[first_person_rig]", "base_class");
    c.state = ClassName(r, t, "[first_person_rig]", "state");
    return c;
}

Head ReadHead(uht::profile::Reader& r, const toml::table& t) {
    Head h;
    h.bone = Need(r, t, "[head]", "bone");
    const bool cls = r.Node(t, "class") != nullptr, base = r.Node(t, "base_class") != nullptr;
    if (cls != base) r.Fail("[head] names the player's class and the class its 3D is inherited from together, class and base_class");
    if (cls) {
        h.className = ClassName(r, t, "[head]", "class");
        h.baseClass = ClassName(r, t, "[head]", "base_class");
    }
    return h;
}

// Sections the shared reader takes that this backend does not carry out
// yet: refused, so a profile never promises what the game will not get.
void RefuseUnsupported(uht::profile::Reader& r, const Profile& p) {
    for (const auto& g : p.gates)
        if (g.kind != uht::profile::BasicGate<Path>::Kind::Class || g.path.root != "camera_state" || !g.unless.empty() ||
            !g.unlessAny.empty())
            r.Fail("the Creation backend has only class gates on camera_state so far");
    for (const auto& f : p.follows) {
        if (f.component.root == "spot_light") {
            if (p.lightReads.empty()) r.Fail("[[follow]] spot_light needs [player_light], whose reads find the light");
            continue;
        }
        if (f.component.nodes.empty()) r.Fail("[[follow]] component must be a node path or spot_light, not camera_state");
    }
}

// [ads] aiming names one of the two aiming tests, and each test is read only
// as it.
void CheckAimingTest(uht::profile::Reader& r, const Profile& p) {
    if (p.ads) {
        if (p.ads->aiming.size() != 1 || (p.ads->aiming[0].root != "gun_state" && p.ads->aiming[0].root != "iron_sights"))
            r.Fail("[ads] aiming is one of gun_state and iron_sights, the aiming tests the Creation backend has");
        else if (p.ads->aiming[0].root == "gun_state" && !p.gunState)
            r.Fail("[ads] aiming = \"gun_state\" needs [gun_state], whose read_by finds it");
        else if (p.ads->aiming[0].root == "iron_sights" && !p.ironSights)
            r.Fail("[ads] aiming = \"iron_sights\" needs [iron_sights], whose read_by finds it");
    }
    if (p.gunState && (!p.ads || p.ads->aiming.empty() || p.ads->aiming[0].root != "gun_state"))
        r.Fail("[gun_state] is read only as the [ads] aiming test, and [ads] aiming is not gun_state");
    if (p.ironSights && (!p.ads || p.ads->aiming.empty() || p.ads->aiming[0].root != "iron_sights"))
        r.Fail("[iron_sights] is read only as the [ads] aiming test, and [ads] aiming is not iron_sights");
}

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    uht::profile::Reader r(text, source);
    const uht::profile::PathRules<Path> rules{ParsePath, ParsePath};
    Profile p;
    uht::profile::ReadShared(r, "creation", rules, p);
    if (const toml::table* gates = r.Section("gates")) p.cursorGate = r.Bool(*gates, "cursor").value_or(p.cursorGate);

    if (const toml::table* t = r.Section("scene")) {
        if (const auto axes = r.String(*t, "axes")) {
            if (*axes == "rows") p.axes = Orientation::AxesInRows;
            else if (*axes == "columns") p.axes = Orientation::AxesInColumns;
            else r.Fail("[scene] axes must be \"rows\" or \"columns\", how a node's rotation holds the camera's axes");
        }
        const auto units = r.Number(*t, "units_per_metre");
        if (!units || !(*units > 0)) r.Fail("[scene] needs units_per_metre, the world units in a metre, above 0");
        p.scene = Scene{*units};
    }
    if (const toml::table* t = r.Section("pick")) p.pickReads = Reads(r, *t, "[pick]");
    if (const toml::table* t = r.Section("activate")) p.activateReads = Reads(r, *t, "[activate]");
    if (const toml::table* t = r.Section("player_light")) p.lightReads = Reads(r, *t, "[player_light]");
    if (const toml::table* t = r.Section("fire")) p.fire = Fire{Reads(r, *t, "[fire]", "auto_aim_reads")};
    if (const toml::table* t = r.Section("aim_projection")) p.projectionReads = Reads(r, *t, "[aim_projection]");
    if (const toml::table* t = r.Section("sky_camera")) {
        p.skyCamera = SkyCamera{ClassName(r, *t, "[sky_camera]", "sky_class"), ClassName(r, *t, "[sky_camera]", "camera_class")};
        if (p.projectionReads.empty())
            r.Fail("[sky_camera] needs [aim_projection], which puts the clean camera back after the sky has taken the view");
    }
    if (const toml::table* t = r.Section("ship_aim")) {
        p.shipAim = ShipAim{Reads(r, *t, "[ship_aim]"), ClassName(r, *t, "[ship_aim]", "camera_class"), Need(r, *t, "[ship_aim]", "pilot_text")};
        if (p.projectionReads.empty())
            r.Fail("[ship_aim] needs [aim_projection], which puts the clean camera back after the frame is drawn");
    }
    if (const toml::table* t = r.Section("ship_reticle")) {
        p.shipReticle = ReadClip(r, *t, "[ship_reticle]");
        if (!p.shipAim) r.Fail("[ship_reticle] keeps the circle where [ship_aim]'s shots go, and there is no [ship_aim]");
    }
    if (const toml::table* t = r.Section("hud_reticle")) ReadHudReticle(r, *t, p);
    if (const toml::table* t = r.Section("scope_reticle")) ReadScopeReticle(r, *t, p);
    if (const toml::table* t = r.Section("ship_lock")) {
        p.shipLock = ShipLock{Need(r, *t, "[ship_lock]", "targeting_text")};
        if (!p.shipAim) r.Fail("[ship_lock] matches its cameras against [ship_aim]'s conversions, and there is no [ship_aim]");
    }
    if (const toml::table* t = r.Section("weapon_pass"))
        p.weaponPass = WeaponPass{ClassName(r, *t, "[weapon_pass]", "scene_class"), ClassName(r, *t, "[weapon_pass]", "camera_class")};
    if (const toml::table* t = r.Section("laser_sight")) {
        p.laserSight = LaserSight{ClassName(r, *t, "[laser_sight]", "camera_class")};
        if (!p.weaponPass) r.Fail("[laser_sight] moves the beam onto the weapon as [weapon_pass] draws it, and there is no [weapon_pass]");
    }
    if (p.shipAim && !p.shipReticle)
        r.Fail("[ship_aim] needs [ship_reticle]: shots aimed clean under a circle left on the head's view would land off it");

    if (const toml::table* t = r.Section("reticle_display")) p.reticleDisplay = ReadReticleDisplay(r, *t);
    if (const toml::table* t = r.Section("hit_marker")) p.hitMarker = ReadHitMarker(r, *t, p);
    if (const toml::table* t = r.Section("reticle")) p.reticle = ReadReticle(r, *t);
    if (p.hudReticle && (p.reticle || p.reticleDisplay))
        r.Fail("[hud_reticle] moves the crosshair, and [reticle] or [reticle_display] moves one too");

    for (const toml::table* t : r.List("menu")) p.menus.push_back(ReadMenu(r, *t));
    if (const toml::table* t = r.Section("collision")) p.collision = ReadCollision(r, *t);
    if (const toml::table* t = r.Section("first_person_rig")) p.firstPersonRig = ReadFirstPersonRig(r, *t);
    if (const toml::table* t = r.Section("frame_rate")) p.timerClamp = Need(r, *t, "[frame_rate]", "timer_clamp");
    if (const toml::table* t = r.Section("head")) p.head = ReadHead(r, *t);

    RefuseUnsupported(r, p);
    if (const toml::table* t = r.Section("gun_state")) p.gunState = GunState{Need(r, *t, "[gun_state]", "read_by")};
    if (const toml::table* t = r.Section("iron_sights")) p.ironSights = IronSights{Need(r, *t, "[iron_sights]", "read_by")};
    CheckAimingTest(r, p);
    for (const Menu& m : p.menus)
        if (m.stockSights && !p.ads) r.Fail("[[menu]] " + m.className + " stock_sights shapes the pose for the sights, and there is no [ads]");
    if (p.firstPersonRig && !p.ads) r.Fail("[first_person_rig] carries the lean while the sights are up, and there is no [ads]");
    if (p.zoom.base) r.Fail("the Creation backend does not read [zoom] base yet");
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    if (auto p = uht::profile::Find<Profile>(dir, exeName, Parse)) return std::move(*p);
    Profile p;
    p.source = "engine defaults (no profile in " + uht::profile::Narrow(dir) + " names " + uht::profile::Narrow(exeName) + ")";
    return p;
}

}  // namespace uht::creation::profile
