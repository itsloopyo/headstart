// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <cmath>
#include <stdexcept>

namespace uht::odyssey::profile {
namespace {

using uht::profile::Reader;

FirstPerson ReadFirstPerson(Reader& r, const toml::table& t) {
    FirstPerson f;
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
    if (f.fov < 0 || f.fov >= 180) r.Fail("[first_person] fov must be below 180 degrees high, or 0 or left out to keep the game's");
    f.nearClipM = r.Number(t, "near_clip_m").value_or(f.nearClipM);
    if (!(f.nearClipM > 0)) r.Fail("[first_person] near_clip_m must be above 0");
    f.shooterControls = r.Bool(t, "shooter_controls").value_or(false);
    return f;
}

Head ReadHead(Reader& r, const toml::table& t) {
    const toml::node* o = r.Node(t, "arc_deg");
    const toml::array* a = o ? o->as_array() : nullptr;
    if (!a || a->size() != 2) r.Fail("[head] arc_deg must be [across, up and down] in degrees");
    Head h;
    const std::optional<double> across = (*a)[0].value<double>(), upDown = (*a)[1].value<double>();
    if (!across || !upDown || !(*across > 0 && *across <= 89) || !(*upDown > 0 && *upDown <= 89))
        r.Fail("[head] arc_deg must be [across, up and down], each above 0 and at most 89, where the look-at holds it");
    h.arcAcrossDeg = *across;
    h.arcUpDownDeg = *upDown;
    return h;
}

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::ReadSharedNoPath(r, "odyssey", "the KotOR backend reads nothing by name", p);
    if (const toml::table* t = r.Section("collision")) uht::profile::ReadCollision(r, *t, p.collision);
    if (const toml::table* t = r.Section("first_person")) p.firstPerson = ReadFirstPerson(r, *t);
    if (const toml::table* t = r.Section("head")) p.head = ReadHead(r, *t);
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

}  // namespace uht::odyssey::profile
