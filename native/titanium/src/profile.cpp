// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <cmath>
#include <stdexcept>

namespace uht::titanium::profile {
namespace {

using uht::profile::Reader;

FirstPerson ReadFirstPerson(Reader& r, const toml::table& t) {
    FirstPerson f;
    const std::optional<std::string> joint = r.String(t, "joint");
    if (!joint || joint->empty()) r.Fail("[first_person] joint must name the joint of the player's skeleton the eye is put at");
    f.joint = *joint;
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
    f.nearClipM = r.Number(t, "near_clip_m").value_or(f.nearClipM);
    if (!(f.nearClipM >= 0) || f.nearClipM > 1) r.Fail("[first_person] near_clip_m must be above 0 and at most 1, or 0 or left out to keep the game's");
    f.hide = r.Strings(t, "hide");
    for (const std::string& j : f.hide)
        if (j.empty()) r.Fail("[first_person] hide must name joints of the player's skeleton");
    return f;
}

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::ReadSharedNoPath(r, "titanium", "the Titanium backend reads nothing by name", p, uht::profile::DrawsGameFov::Yes);
    if (const toml::table* t = r.Section("first_person")) p.firstPerson = ReadFirstPerson(r, *t);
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

}  // namespace uht::titanium::profile
