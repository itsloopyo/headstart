// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "id_profile.h"

#include <stdexcept>

namespace uht::idt::profile {
namespace {

using Gate = uht::profile::BasicGate<Path>;

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    uht::profile::Reader r(text, source);
    Profile p;
    uht::profile::PathRules<Path> rules{
        [](const std::string& s) { return ParsePath(s); },
        [](const std::string& s) -> Path { throw std::invalid_argument("path '" + s + "' names a root alone, which an id Tech 5 gate cannot use"); },
    };
    uht::profile::ReadShared(r, kEngine, rules, p);

    // What the shared shape allows and this backend cannot do yet is refused
    // here, so a profile never asks for something that silently does nothing.
    for (const Gate& g : p.gates) {
        if (g.kind == Gate::Kind::Class || g.kind == Gate::Kind::ViewNear)
            r.Fail("gate '" + g.path.text + "': class and view_near gates are not in the id Tech 5 backend");
        if (g.unreadable == Gate::Unreadable::PassIfMissing)
            r.Fail("gate '" + g.path.text + "': pass_if_missing has no meaning here, every name is checked against the type tables at load");
    }
    if (!p.follows.empty()) r.Fail("[[follow]] is not in the id Tech 5 backend yet");
    if (p.zoom.base) r.Fail("[zoom] base is not in the id Tech 5 backend yet");

    if (const toml::table* t = r.Section("gates")) {
        p.levelGate = r.Bool(*t, "level").value_or(p.levelGate);
        p.pausedGate = r.Bool(*t, "paused").value_or(p.pausedGate);
    }
    if (const toml::table* t = r.Section("collision")) {
        uht::profile::ReadCollision(r, *t, p.collision);
        if (const auto mask = r.Integer(*t, "mask")) {
            if (*mask <= 0 || *mask > 0xFFFFFFFFll) r.Fail("[collision] mask must be a 32-bit contents mask above 0");
            p.collision.mask = static_cast<std::uint32_t>(*mask);
        }
    }
    if (const toml::table* t = r.Section("reticle")) {
        Reticle ret;
        uht::profile::ReadReticle(r, *t, ret);
        const auto path = [&](const std::string& s) {
            try {
                return ParsePath(s);
            } catch (const std::invalid_argument& e) {
                r.Fail(e.what());
            }
        };
        const auto sprite = r.String(*t, "sprite");
        const auto view = r.String(*t, "view");
        const auto element = r.String(*t, "element");
        const auto mask = r.Integer(*t, "mask");
        const std::vector<std::string> follow = r.Strings(*t, "follow");
        if (element) {
            if (sprite || view || !follow.empty()) r.Fail("[reticle] element stands alone: no sprite, view or follow");
            if (element->empty()) r.Fail("[reticle] element is empty");
            if (!mask) r.Fail("[reticle] needs a mask");
            ret.element = *element;
        } else {
            if (!sprite || !view || !mask) r.Fail("[reticle] needs sprite, view and mask, or element and mask");
            ret.sprite = path(*sprite);
            ret.view = path(*view);
            for (const std::string& s : follow) ret.follow.push_back(path(s));
        }
        if (*mask <= 0 || *mask > 0xFFFFFFFFll) r.Fail("[reticle] mask must be a 32-bit contents mask above 0");
        ret.mask = static_cast<std::uint32_t>(*mask);
        p.reticle = std::move(ret);
    }
    if (const toml::table* t = r.Section("ads")) {
        const auto origin = r.String(*t, "rig_origin");
        const auto function = r.String(*t, "rig_function");
        const auto onlyWhile = r.String(*t, "rig_while");
        const auto equals = r.Number(*t, "rig_while_equals");
        if (origin || function || onlyWhile || equals) {
            if (!origin || !function) r.Fail("[ads] rig_origin and rig_function go together");
            if (onlyWhile.has_value() != equals.has_value()) r.Fail("[ads] rig_while and rig_while_equals go together");
            Rig rig;
            try {
                rig.origin = ParsePath(*origin);
                if (onlyWhile) rig.onlyWhile = ParsePath(*onlyWhile);
            } catch (const std::invalid_argument& e) {
                r.Fail(e.what());
            }
            if (function->empty()) r.Fail("[ads] rig_function is empty");
            rig.function = *function;
            rig.onlyWhileEquals = equals.value_or(0);
            if (!rig.origin.classRoot) r.Fail("[ads] rig_origin starts from the object the function builds it in, a <Class>");
            if (rig.onlyWhile && (!rig.onlyWhile->classRoot || rig.onlyWhile->root != rig.origin.root))
                r.Fail("[ads] rig_while starts from the same <Class> as rig_origin");
            p.rig = std::move(rig);
        }
    }
    if (const toml::table* t = r.Section("view")) {
        p.unitsPerMetre = r.Number(*t, "units_per_metre").value_or(p.unitsPerMetre);
        if (!(p.unitsPerMetre > 0)) r.Fail("[view] units_per_metre must be above 0");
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

}  // namespace uht::idt::profile
