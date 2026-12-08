// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <algorithm>
#include <initializer_list>
#include <iterator>
#include <stdexcept>

namespace uht::cathode::profile {
namespace {

using uht::profile::Reader;

// The follow modifier is an enum the game keeps in 16 bits.
constexpr std::int64_t kModifierValueMax = 0xFFFF;

std::string LayerName(Reader& r, const toml::table& t, const char* section, const std::string& fallback) {
    const std::string name = r.String(t, "layer").value_or(fallback);
    if (name.rfind("COL_", 0) != 0 || name.size() < 5) r.Fail(std::string("[") + section + "] layer must be a COL_ name, not '" + name + "'");
    return name;
}

std::vector<std::uint32_t> Values(Reader& r, const toml::table& t, const char* key) {
    std::vector<std::uint32_t> out;
    const toml::node* n = r.Node(t, key);
    if (!n) return out;
    const toml::array* a = n->as_array();
    if (!a) r.Fail(std::string("[modifier] ") + key + " must be a list of whole numbers");
    for (const toml::node& v : *a) {
        const auto i = v.value<std::int64_t>();
        if (!i || *i < 0 || *i > kModifierValueMax) r.Fail(std::string("[modifier] ") + key + " must be a list of whole numbers from 0 to 65535");
        out.push_back(static_cast<std::uint32_t>(*i));
    }
    return out;
}

void ReadHud(Reader& r, const toml::table& t, Profile& p) {
    p.hud.overlays = r.Strings(t, "overlays");
    if (p.hud.overlays.empty()) r.Fail("[hud] needs overlays, the names of the overlays to move");
    if (p.reticleLayer.empty()) r.Fail("[hud] moves overlays onto the aim, which needs [reticle]");
    p.hud.whileAiming = r.Strings(t, "while_aiming");
    for (const std::string& n : p.hud.whileAiming)
        if (std::find(p.hud.overlays.begin(), p.hud.overlays.end(), n) == p.hud.overlays.end())
            r.Fail("[hud] while_aiming names '" + n + "', which is not one of its overlays");
    for (const std::vector<std::string>* names : {&p.hud.overlays, &p.hud.whileAiming})
        for (auto it = names->begin(); it != names->end(); ++it)
            if (std::find(std::next(it), names->end(), *it) != names->end()) r.Fail("[hud] names the overlay '" + *it + "' twice");
}

Modifier ReadModifier(Reader& r, const toml::table& t) {
    Modifier m;
    m.gate = Values(r, t, "gate");
    m.aiming = Values(r, t, "aiming");
    if (m.gate.empty() && m.aiming.empty()) r.Fail("[modifier] needs gate or aiming, the values it reads as");
    for (std::uint32_t g : m.gate)
        for (std::uint32_t a : m.aiming)
            if (g == a) r.Fail("[modifier] " + std::to_string(g) + " cannot both hold the pose off and be the sights up");
    return m;
}

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::ReadSharedNoPath(r, "cathode", "the CATHODE backend reads nothing by name", p);
    if (const toml::table* t = r.Section("collision")) {
        uht::profile::ReadCollision(r, *t, p.collision);
        p.collisionLayer = LayerName(r, *t, "collision", p.collisionLayer);
    }
    if (const toml::table* t = r.Section("reticle")) {
        uht::profile::ReadReticle(r, *t, p.reticle);
        if (!r.String(*t, "layer")) r.Fail("[reticle] needs the layer the aim's ray runs on");
        p.reticleLayer = LayerName(r, *t, "reticle", "");
    }
    if (const toml::table* t = r.Section("hud")) ReadHud(r, *t, p);
    if (const toml::table* t = r.Section("modifier")) p.modifier = ReadModifier(r, *t);
    if (!p.hud.whileAiming.empty() && (!p.modifier || p.modifier->aiming.empty()))
        r.Fail("[hud] while_aiming needs [modifier] aiming, which says when the sights are up");
    if (p.modifier && !p.modifier->aiming.empty() && !p.adsAbsent.empty())
        r.Fail("[absent] ads says the game has no sights, and [modifier] aiming says when they are up");
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    if (std::optional<Profile> p = uht::profile::Find<Profile>(dir, exeName, Parse)) return std::move(*p);
    Profile p;
    p.source = uht::profile::EngineDefaultsSource(dir, exeName);
    return p;
}

}  // namespace uht::cathode::profile
