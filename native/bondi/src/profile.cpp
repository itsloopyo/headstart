// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <algorithm>
#include <iterator>
#include <stdexcept>

namespace uht::bondi::profile {
namespace {

using uht::profile::Reader;

// The features a profile may say the game does not have. The sights are read
// by the shared reader ([absent] ads).
constexpr const char* kAbsent[] = {"head", "light-follow", "first-person"};

double Strength(Reader& r, const toml::table& t, const char* key, double lo, double hi) {
    const auto v = r.Number(t, key);
    if (!v) r.Fail(std::string("[post] needs ") + key);
    if (!(*v >= lo && *v <= hi)) r.Fail(std::string("[post] ") + key + " must be from " + std::to_string(lo) + " to " + std::to_string(hi));
    return *v;
}

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::ReadSharedNoPath(r, "bondi", "the Team Bondi backend reads nothing by name", p, uht::profile::DrawsGameFov::Yes);
    if (const toml::table* t = r.Section("collision")) uht::profile::ReadCollision(r, *t, p.collision);
    if (const toml::table* t = r.Section("reticle")) uht::profile::ReadReticle(r, *t, p.reticle);

    const toml::table* cameras = r.Section("cameras");
    if (!cameras) r.Fail("[cameras] is needed: player names the camera modes the pose is on in, walking the un-zoomed one");
    p.cameras.player = r.Strings(*cameras, "player");
    if (p.cameras.player.empty()) r.Fail("[cameras] player must name at least one camera class");
    p.cameras.walking = r.String(*cameras, "walking").value_or(std::string{});
    if (p.cameras.walking.empty()) r.Fail("[cameras] needs walking, the class of the camera the player walks with");
    if (std::find(p.cameras.player.begin(), p.cameras.player.end(), p.cameras.walking) == p.cameras.player.end())
        r.Fail("[cameras] walking must be one of the player cameras");
    for (const std::string& name : p.cameras.player)
        if (name.rfind(".?AV", 0) != 0) r.Fail("[cameras] '" + name + "' is not an MSVC class name (.?AV...@@)");

    if (const toml::table* t = r.Section("frame_rate")) {
        p.frameRate.present = true;
        const auto max = r.Integer(*t, "max");
        if (!max) r.Fail("[frame_rate] needs max, the most frames per second the unlock runs at");
        if (*max < 31 || *max > 1000) r.Fail("[frame_rate] max must be from 31 to 1000");
        p.frameRate.max = static_cast<int>(*max);
    }
    if (const toml::table* t = r.Section("post")) {
        p.post.present = true;
        p.post.ambientOcclusion = Strength(r, *t, "ambient_occlusion", 0, 1);
        p.post.sharpening = Strength(r, *t, "sharpening", 0, 1);
        p.post.vibrance = Strength(r, *t, "vibrance", -1, 1);
        p.post.contrast = Strength(r, *t, "contrast", -1, 1);
    }
    if (const toml::table* t = r.Section("screen_fit")) {
        const auto on = r.Bool(*t, "enabled");
        if (!on) r.Fail("[screen_fit] needs enabled");
        p.screenFit = *on;
    }
    if (const toml::table* t = r.Section("display_modes")) {
        const auto on = r.Bool(*t, "enabled");
        if (!on) r.Fail("[display_modes] needs enabled");
        p.displayModes = *on;
    }
    if (const toml::table* t = r.Section("absent")) {
        for (const auto& [k, node] : *t) {
            const std::string name(k.str());
            if (name == "ads") continue;
            if (std::find_if(std::begin(kAbsent), std::end(kAbsent), [&](const char* f) { return name == f; }) == std::end(kAbsent))
                r.Fail("[absent] " + name + " is not a feature [absent] can name here");
            const std::string why = r.String(*t, name.c_str()).value_or(std::string{});
            if (why.find_first_not_of(" \t") == std::string::npos) r.Fail("[absent] " + name + " must say what the game does not have");
            p.absent[name] = why;
        }
    }
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    if (std::optional<Profile> p = uht::profile::Find<Profile>(dir, exeName, Parse)) return std::move(*p);
    throw std::runtime_error("no profile names " + uht::profile::Narrow(exeName) + ": the Team Bondi backend runs only in L.A. Noire, through its profile (" +
                             uht::profile::EngineDefaultsSource(dir, exeName) + ")");
}

}  // namespace uht::bondi::profile
