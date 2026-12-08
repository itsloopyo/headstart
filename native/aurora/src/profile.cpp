// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <cmath>
#include <stdexcept>

namespace uht::aurora::profile {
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
    f.hideParts = r.Strings(t, "hide_parts");
    f.faceView = r.Bool(t, "face_view").value_or(false);
    if (const std::optional<std::int64_t> mode = r.Integer(t, "camera_mode")) {
        if (*mode < 0 || *mode > 2) r.Fail("[first_person] camera_mode must be one of the game's camera modes, 0 (F1), 1 (F2) or 2 (F3)");
        f.cameraMode = static_cast<int>(*mode);
    }
    return f;
}

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::ReadSharedNoPath(r, "aurora", "the Witcher backend reads nothing by name", p, uht::profile::DrawsGameFov::Yes);
    if (const toml::table* t = r.Section("collision")) uht::profile::ReadCollision(r, *t, p.collision);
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

}  // namespace uht::aurora::profile
