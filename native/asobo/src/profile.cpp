// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <cmath>
#include <stdexcept>

namespace uht::asobo::profile {
namespace {

using uht::profile::Reader;

FirstPerson ReadFirstPerson(Reader& r, const toml::table& t) {
    FirstPerson f;
    const std::optional<std::string> key = r.String(t, "head_bone");
    if (!key || key->empty() || key->size() > 16 || key->find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
        r.Fail("[first_person] head_bone must be the head bone's name key as up to 16 hex digits");
    f.headBone = std::stoull(*key, nullptr, 16);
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
    if (!(f.nearClipM > 0)) r.Fail("[first_person] near_clip_m must be above 0");
    return f;
}

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::ReadSharedNoPath(r, "asobo", "the Asobo backend reads nothing by name", p, uht::profile::DrawsGameFov::Yes);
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

}  // namespace uht::asobo::profile
