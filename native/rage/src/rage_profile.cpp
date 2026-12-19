// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "rage_profile.h"

#include <stdexcept>

#include <cameraunlock/input/key_bindings.h>

namespace uht::rage::profile {

Profile Parse(const std::string& text, const std::string& source) {
    uht::profile::Reader r(text, source);
    Profile p;
    const toml::table* natives = r.Section("natives");
    if (!natives) r.Fail("[natives] is missing: the online guard reads the game through it");
    for (const auto& [key, node] : *natives) {
        const std::string name(key.str());
        const auto hex = r.String(*natives, name.c_str());
        if (!hex || hex->size() < 3 || hex->size() > 18 || hex->compare(0, 2, "0x") != 0)
            r.Fail("[natives] " + name + " must be a 64-bit hash written as \"0x...\"");
        if (hex->find_first_not_of("0123456789abcdefABCDEF", 2) != std::string::npos)
            r.Fail("[natives] " + name + " is not a hexadecimal hash: " + *hex);
        const std::uint64_t hash = std::stoull(hex->substr(2), nullptr, 16);
        p.natives.emplace(name, hash);
    }
    const uht::profile::PathRules<std::string> rules{
        [&p](const std::string& text) {
            if (!p.natives.count(text)) throw std::invalid_argument("'" + text + "' is not a native named in [natives]");
            return text;
        },
        [](const std::string& text) -> std::string {
            throw std::invalid_argument("'" + text + "': a RAGE profile has no roots, only natives");
        }};
    uht::profile::ReadShared(r, "rage", rules, p);
    if (p.zoom.base) r.Fail("[zoom] base: a RAGE view's FOV is read from its projection, so a profile gives no base");
    const toml::table* online = r.Section("online");
    if (!online) r.Fail("[online] is missing: name the natives that read true in an online session");
    for (const std::string& name : r.Strings(*online, "while_true", true)) p.online.push_back(rules.path(name));
    if (p.online.empty()) r.Fail("[online] while_true names no native");
    using Gate = uht::profile::BasicGate<std::string>;
    for (const Gate& g : p.gates)
        if (g.kind == Gate::Kind::Class || g.kind == Gate::Kind::ViewNear)
            r.Fail("gate '" + g.reason + "': a RAGE gate reads a native, so it cannot be a class or view_near gate");
    if (const toml::table* t = r.Section("collision")) {
        uht::profile::ReadCollision(r, *t, p.collision);
        const auto native = [&](const char* key) -> std::string {
            const auto name = r.String(*t, key);
            if (!name) return {};
            return uht::profile::detail::ParseWith(r, rules.path, *name);
        };
        const auto flags = r.Integer(*t, "flags");
        const auto options = r.Integer(*t, "options");
        LineProbe probe{native("player"), native("probe"), native("result"), flags.value_or(0), options.value_or(0)};
        if (!probe.player.empty() || !probe.start.empty() || !probe.result.empty() || flags || options) {
            if (probe.player.empty() || probe.start.empty() || probe.result.empty() || !flags || !options)
                r.Fail("[collision] needs player, probe, result, flags and options together");
            p.lineProbe = std::move(probe);
        }
    }
    if (const toml::table* t = r.Section("first_person")) {
        FirstPerson f;
        const auto force = r.String(*t, "force");
        if (!force) r.Fail("[first_person] needs force, the native that keeps the first-person camera up this frame");
        f.force = uht::profile::detail::ParseWith(r, rules.path, *force);
        f.startOn = r.Bool(*t, "start_on").value_or(false);
        const bool active = r.Node(*t, "active") != nullptr;
        const auto back = r.Number(*t, "back_cm");
        if (active != back.has_value())
            r.Fail("[first_person] needs active and back_cm together: the natives that read true in first person, and how far back the eye goes");
        if (back) {
            if (!(*back > 0.0 && *back <= 30.0)) r.Fail("[first_person] back_cm must be above 0 and at most 30");
            for (const std::string& name : r.Strings(*t, "active", true)) f.active.push_back(uht::profile::detail::ParseWith(r, rules.path, name));
            if (f.active.empty()) r.Fail("[first_person] active names no native");
            f.backCm = *back;
        }
        p.firstPerson = std::move(f);
    }
    // Read here rather than with the shared hotkeys: only a game with
    // [first_person] takes the key.
    if (const toml::table* t = r.Section("hotkeys")) {
        if (const auto key = r.String(*t, "first_person")) {
            if (!p.firstPerson) r.Fail("[hotkeys] first_person needs a [first_person] section");
            if (const auto parsed = cameraunlock::input::ParseKeyBindings(*key); !parsed.ok())
                r.Fail("[hotkeys] first_person '" + *key + "': " + parsed.error);
            p.firstPerson->key = *key;
        }
    }
    if (const toml::table* t = r.Section("script")) {
        const auto tick = r.String(*t, "tick");
        if (!tick) r.Fail("[script] needs tick, a native the game's scripts call");
        p.scriptTick = uht::profile::detail::ParseWith(r, rules.path, *tick);
    }
    if (const toml::table* t = r.Section("reticle")) uht::profile::ReadReticle(r, *t, p.reticle.emplace());
    if (const toml::table* t = r.Section("head")) {
        const auto native = [&](const char* key) {
            const auto name = r.String(*t, key);
            if (!name) r.Fail(std::string("[head] needs ") + key + ": player, look and clear name natives");
            return uht::profile::detail::ParseWith(r, rules.path, *name);
        };
        HeadLook h{native("player"), native("look"), native("clear")};
        const auto flags = r.Integer(*t, "flags");
        const auto priority = r.Integer(*t, "priority");
        if (!flags || !priority) r.Fail("[head] needs flags and priority, the look native's arguments");
        h.flags = *flags;
        h.priority = *priority;
        p.headLook = std::move(h);
    }
    if (!p.scriptTick.empty() && !p.headLook && !p.firstPerson)
        r.Fail("[script] tick has nothing to run: give [head] or [first_person]");
    if (p.headLook && p.scriptTick.empty())
        r.Fail("[head] needs [script] tick: its natives act only inside a running script");
    if (p.firstPerson && p.scriptTick.empty())
        r.Fail("[first_person] needs [script] tick: its native acts only inside a running script");
    if (p.collision.enabled && !p.lineProbe)
        r.Fail("[collision] needs the line probe natives (player, probe, result), or enabled = false");
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    const auto found = uht::profile::Find<Profile>(dir, exeName, &Parse);
    if (!found) throw std::runtime_error("no profile for " + uht::profile::Narrow(exeName) + " in " + uht::profile::Narrow(dir));
    return *found;
}

}  // namespace uht::rage::profile
