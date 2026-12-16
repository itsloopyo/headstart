// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "idtech_profile.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <stdexcept>

namespace uht::idtech::profile {

Profile Parse(const std::string& text, const std::string& source) {
    uht::profile::Reader r(text, source);
    Profile p;
    constexpr char kPaths[] = "': the id Tech 4/6/7 backend reads console variables, as cvar.<name>, and fields of a live object, as <Class>.field";
    const auto gatePath = [&kPaths](const std::string& s) -> Path {
        if (!s.empty() && s.front() == '<') {
            uht::idt::Path object = uht::idt::ParsePath(s);
            if (!object.classRoot || object.fields.empty()) throw std::invalid_argument("path '" + s + kPaths);
            return Path{s, {}, std::move(object)};
        }
        constexpr char kRoot[] = "cvar.";
        const std::string name = s.rfind(kRoot, 0) == 0 ? s.substr(sizeof kRoot - 1) : std::string{};
        const bool word = !name.empty() && std::all_of(name.begin(), name.end(), [](unsigned char c) { return std::isalnum(c) || c == '_'; });
        if (!word) throw std::invalid_argument("path '" + s + kPaths);
        return Path{s, name, std::nullopt};
    };
    const auto noRoot = [&kPaths](const std::string& s) -> Path { throw std::invalid_argument("path '" + s + kPaths); };
    uht::profile::ReadShared(r, kEngine, uht::profile::PathRules<Path>{gatePath, noRoot}, p);
    // The [[gate]] tables in the order ReadShared made p.gates from them, to
    // tell a key written out from its default.
    const std::vector<const toml::table*> gateTables = r.List("gate");
    for (std::size_t i = 0; i < p.gates.size(); ++i) {
        const auto& g = p.gates[i];
        using Kind = uht::profile::BasicGate<Path>::Kind;
        if (g.kind == Kind::Class) r.Fail("[[gate]] " + g.path.text + ": the id Tech 4/6/7 backend has no class gate");
        if (g.kind == Kind::ViewNear && !g.path.object)
            r.Fail("[[gate]] " + g.path.text + ": a view_near gate reads a point, an idVec3 named by a <Class>.field path, not a cvar");
        // The point is a position alone; nothing says which way it looks.
        if (g.kind == Kind::ViewNear && i < gateTables.size() && gateTables[i]->contains("max_deg"))
            r.Fail("[[gate]] " + g.path.text + ": max_deg has no meaning for an id Tech view_near gate, which measures the distance to a point alone");
        // A gate reads one kind of state: its unless paths are the same kind
        // as its path, so one thread finds everything it reads.
        const bool object = g.path.object.has_value();
        for (const auto* list : {&g.unless, &g.unlessAny})
            for (const Path& u : *list)
                if (u.object.has_value() != object)
                    r.Fail("[[gate]] " + g.path.text + ": " + u.text + " reads " + (object ? "a cvar" : "an object") + " and the gate " +
                           (object ? "an object" : "a cvar") + "; a gate and its unless paths read the same kind");
        if (object) {
            // Every name is checked against the type tables at startup, so a
            // link is never missing by name, only null.
            if (g.unreadable == uht::profile::BasicGate<Path>::Unreadable::PassIfMissing)
                r.Fail("[[gate]] " + g.path.text + ": pass_if_missing has no meaning for an object path, every name is checked against the type tables; use block or pass");
            continue;
        }
        // A cvar has no chain of links that could be null short of the name,
        // so there is nothing for pass_if_missing to tell from a missing name.
        if (g.unreadable == uht::profile::BasicGate<Path>::Unreadable::PassIfMissing)
            r.Fail("[[gate]] " + g.path.text + ": unreadable = \"pass_if_missing\" means nothing for a cvar; use block or pass");
        // A cvar is read as an integer, so a fraction could never equal it.
        if (g.value != std::floor(g.value) || std::fabs(g.value) > 2147483647.0)
            r.Fail("[[gate]] " + g.path.text + ": value " + std::to_string(g.value) + " is not a whole number, and a cvar reads as one");
    }
    if (!p.follows.empty()) r.Fail("[[follow]]: the id Tech 4/6/7 backend turns no light named by path");
    // The sights are read off a live object through the type tables, which
    // id Tech 4 does not have.
    if (p.ads)
        for (const Path& a : p.ads->aiming)
            if (!a.object) r.Fail("[ads] aiming " + a.text + ": the id Tech 4/6/7 backend reads the sights from a field of a live object, a <Class>.field path, which only id Tech 6 and later name");
    if (p.zoom.base) r.Fail("[zoom] base: the id Tech 4/6/7 backend takes the zoom reference from the views it draws");
    if (const toml::table* t = r.Section("gates")) {
        p.playerViewGate = r.Bool(*t, "player_view").value_or(p.playerViewGate);
        if (const toml::node* n = r.Node(*t, "menu_eyes")) {
            const std::string shape = "[gates] menu_eyes must be a list of cameras, each six numbers: the eye's x, y and z, then the way it looks";
            const toml::array* eyes = n->as_array();
            if (!eyes) r.Fail(shape);
            for (const toml::node& e : *eyes) {
                const toml::array* a = e.as_array();
                if (!a || a->size() != 6) r.Fail(shape);
                double v[6];
                for (std::size_t i = 0; i < 6; ++i) {
                    const std::optional<double> x = (*a)[i].value<double>();
                    if (!x) r.Fail(shape);
                    v[i] = *x;
                }
                const double length = std::sqrt(v[3] * v[3] + v[4] * v[4] + v[5] * v[5]);
                if (std::fabs(length - 1.0) > 0.01) r.Fail("[gates] menu_eyes: the way a menu camera looks must be a unit vector");
                p.menuEyes.push_back({{v[0], v[1], v[2]}, {v[3], v[4], v[5]}});
            }
        }
    }
    if (const toml::table* t = r.Section("view")) {
        p.unitsPerMetre = r.Number(*t, "units_per_metre").value_or(p.unitsPerMetre);
        if (!(p.unitsPerMetre > 0)) r.Fail("[view] units_per_metre must be above 0");
    }
    if (const toml::table* t = r.Section("collision")) uht::profile::ReadCollision(r, *t, p.collision);
    if (const toml::table* t = r.Section("reticle")) {
        uht::profile::ReadReticle(r, *t, p.reticle);
        p.reticleSprites = r.Strings(*t, "sprites");
        for (const std::string& s : p.reticleSprites)
            if (s.empty() || s.front() == ':' || s.back() == ':')
                r.Fail("[reticle] sprites: a sprite is given by its name, or as \"file.swf:name\" with both");
        p.reticleGuis = r.Strings(*t, "guis");
        for (const std::string& g : p.reticleGuis)
            if (g.empty()) r.Fail("[reticle] guis: a GUI is named by the path the game loads it by");
        p.reticleWindows = r.Strings(*t, "windows");
        for (const std::string& w : p.reticleWindows)
            if (w.empty()) r.Fail("[reticle] windows: a window is named by the name its windowDef gives it");
        if (!p.reticleWindows.empty() && (!p.reticleSprites.empty() || !p.reticleGuis.empty()))
            r.Fail("[reticle] windows: a crosshair of sdUI windows is not also Doom 3 GUIs or Flash sprites; give one or the other");
        p.reticleInWorld = r.Bool(*t, "placed_in_world").value_or(false);
        if (p.reticleInWorld && (!p.reticleSprites.empty() || !p.reticleGuis.empty() || !p.reticleWindows.empty()))
            r.Fail("[reticle] placed_in_world: a crosshair the game places in the world is not also a HUD sprite, GUI or window to move; give one or the other");
        // The game puts the model at its own distance; nothing is traced.
        if (p.reticleInWorld && t->contains("distance_m"))
            r.Fail("[reticle] placed_in_world: distance_m has no meaning for a crosshair the game places itself");
        p.reticleCanvas = r.String(*t, "canvas").value_or(std::string{});
        if (t->contains("canvas")) {
            if (p.reticleCanvas.empty()) r.Fail("[reticle] canvas: name the idUIWidget class of the HUD screen that holds the crosshairs");
            if (p.reticleInWorld || !p.reticleSprites.empty() || !p.reticleGuis.empty() || !p.reticleWindows.empty() || t->contains("element"))
                r.Fail("[reticle] canvas: an idUi canvas crosshair is not also placed in the world, a Flash sprite, a GUI, a window or a logic UI element; give one or the other");
        }
        if (const std::optional<std::string> aim = r.String(*t, "aim_point")) {
            if (!p.reticleInWorld && p.reticleSprites.empty() && p.reticleCanvas.empty())
                r.Fail("[reticle] aim_point: only a crosshair placed_in_world, drawn as sprites or on an idUi canvas is moved against the aim's end");
            if (aim->empty() || aim->front() != '<') r.Fail("[reticle] aim_point: the point is an idVec3 named by a <Class>.field path");
            p.reticleAimPoint = gatePath(*aim);
        }
        if (p.reticleInWorld && !p.reticleAimPoint)
            r.Fail("[reticle] placed_in_world: give the aim_point, where the game's aim trace ends; the crosshair, placed from the clean eye, swings off the shot under a lean without it");
        if (const std::optional<std::string> element = r.String(*t, "element")) {
            const std::size_t dot = element->find('.');
            if (dot == std::string::npos || dot == 0 || dot + 1 == element->size() || element->find('.', dot + 1) != std::string::npos)
                r.Fail("[reticle] element: name the controller class and its field that holds the crosshair element, Class.field");
            if (p.reticleInWorld || !p.reticleSprites.empty() || !p.reticleGuis.empty() || !p.reticleWindows.empty())
                r.Fail("[reticle] element: a logic UI crosshair is not also placed in the world, a Flash sprite, a GUI or a window; give one or the other");
            p.reticleElementClass = element->substr(0, dot);
            p.reticleElementField = element->substr(dot + 1);
            p.reticleElementUpdate = r.String(*t, "element_update").value_or(std::string{});
            if (p.reticleElementUpdate.empty())
                r.Fail("[reticle] element: give element_update, a field the controller's per-frame update writes, which is how that update is found");
        } else if (t->contains("element_update")) {
            r.Fail("[reticle] element_update: only a logic UI crosshair named by element has an update to find");
        }
    }
    if (const toml::table* t = r.Section("markers")) {
        const std::optional<std::string> element = r.String(*t, "element"), hud = r.String(*t, "hud");
        if (element.has_value() == hud.has_value()) r.Fail("[markers]: give element, the logic UI's world marker element class, or hud, the Flash HUD class that draws markers, one of the two");
        if (element && element->empty()) r.Fail("[markers] element: name the logic UI's world marker element class");
        if (hud && hud->empty()) r.Fail("[markers] hud: name the Flash HUD class that draws markers");
        p.markerElement = element.value_or(std::string{});
        p.markerHud = hud.value_or(std::string{});
    }
    if (const toml::table* t = r.Section("lacks")) {
        p.lacksLight = r.String(*t, "light");
        p.lacksHead = r.String(*t, "head");
        if ((p.lacksLight && p.lacksLight->empty()) || (p.lacksHead && p.lacksHead->empty()))
            r.Fail("[lacks]: say what the game lacks");
    }
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    const std::function<Profile(const std::string&, const std::string&)> parse = Parse;
    if (std::optional<Profile> found = uht::profile::Find<Profile>(dir, exeName, parse)) return std::move(*found);
    Profile p;
    p.source = "engine defaults (no profile in " + uht::profile::Narrow(dir) + " names " + uht::profile::Narrow(exeName) + ")";
    return p;
}

}  // namespace uht::idtech::profile
