// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace uht::red3::profile {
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
    if (f.fov < 0 || f.fov >= 180) r.Fail("[first_person] fov must be above 0 and below 180 (degrees high), or left out to keep the game's");
    f.nearClipM = r.Number(t, "near_clip_m").value_or(f.nearClipM);
    if (!(f.nearClipM > 0)) r.Fail("[first_person] near_clip_m must be above 0");
    const bool faceView = t.contains("face_view_in");
    FaceView face;
    face.states = r.Strings(t, "face_view_in");
    if (faceView && face.states.empty()) r.Fail("[first_person] face_view_in must name a state, or be left out");
    for (std::size_t i = 0; i < face.states.size(); ++i) {
        if (face.states[i].empty()) r.Fail("[first_person] face_view_in names a state with no name");
        if (std::find(face.states.begin(), face.states.begin() + i, face.states[i]) != face.states.begin() + i)
            r.Fail("[first_person] face_view_in names " + face.states[i] + " twice");
    }
    const auto walk = r.String(t, "walk_ahead");
    if (walk && !faceView) r.Fail("[first_person] walk_ahead needs face_view_in: the variable is held only while the body is");
    if (faceView) {
        if (!walk || walk->empty()) r.Fail("[first_person] face_view_in needs walk_ahead, the behaviour variable the game's locomotion sets");
        face.walkAhead = *walk;
        f.faceView = std::move(face);
    }
    return f;
}

Markers ReadMarkers(Reader& r, const toml::table& t) {
    Markers m;
    m.functions = r.Strings(t, "drawn_view_for");
    if (m.functions.empty()) r.Fail("[markers] needs drawn_view_for, the script functions that place something on the HUD");
    for (std::size_t i = 0; i < m.functions.size(); ++i) {
        if (m.functions[i].empty()) r.Fail("[markers] drawn_view_for names a function with no name");
        if (std::find(m.functions.begin(), m.functions.begin() + i, m.functions[i]) != m.functions.begin() + i)
            r.Fail("[markers] drawn_view_for names " + m.functions[i] + " twice");
    }
    m.keptFunctions = r.Strings(t, "game_camera_inside");
    for (std::size_t i = 0; i < m.keptFunctions.size(); ++i) {
        const std::string& name = m.keptFunctions[i];
        if (name.empty()) r.Fail("[markers] game_camera_inside names a function with no name");
        if (std::find(m.keptFunctions.begin(), m.keptFunctions.begin() + i, name) != m.keptFunctions.begin() + i)
            r.Fail("[markers] game_camera_inside names " + name + " twice");
        if (std::find(m.functions.begin(), m.functions.end(), name) != m.functions.end())
            r.Fail("[markers] " + name + " is in drawn_view_for and in game_camera_inside");
    }
    if (m.keptFunctions.size() > kMostKeptFunctions) r.Fail("[markers] game_camera_inside names more than " + std::to_string(kMostKeptFunctions) + " functions");
    return m;
}

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::ReadSharedNoPath(r, "red3", "the REDengine 3 backend reads nothing by name", p);
    if (const toml::table* t = r.Section("collision")) uht::profile::ReadCollision(r, *t, p.collision);
    if (const toml::table* t = r.Section("first_person")) p.firstPerson = ReadFirstPerson(r, *t);
    if (const toml::table* t = r.Section("markers")) p.markers = ReadMarkers(r, *t);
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

}  // namespace uht::red3::profile
