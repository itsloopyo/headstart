// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "iv_profile.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <stdexcept>

namespace uht::rage::iv::profile {

std::optional<std::uint32_t> CameraType(const std::string& path) {
    static const std::string kPrefix = "camera_type=";
    if (path.compare(0, kPrefix.size(), kPrefix) != 0) return std::nullopt;
    const std::string digits = path.substr(kPrefix.size());
    if (digits.empty() || digits.size() > 3 || digits.find_first_not_of("0123456789") != std::string::npos)
        throw std::invalid_argument("'" + path + "': camera_type= takes a camera type 0 to 255 (the camera type getter)");
    const unsigned long type = std::stoul(digits);
    if (type > 255) throw std::invalid_argument("'" + path + "': camera_type= takes a camera type 0 to 255 (the camera type getter)");
    return static_cast<std::uint32_t>(type);
}

std::optional<std::string> AimBlendNative(const std::string& path) {
    static const std::string kPrefix = "aim_blend=";
    if (path.compare(0, kPrefix.size(), kPrefix) != 0) return std::nullopt;
    return path.substr(kPrefix.size());
}

Profile Parse(const std::string& text, const std::string& source) {
    uht::profile::Reader r(text, source);
    Profile p;
    const toml::table* natives = r.Section("natives");
    if (!natives) r.Fail("[natives] is missing: the online guard reads the game through it");
    for (const auto& [key, node] : *natives) {
        const std::string name(key.str());
        const auto hex = r.String(*natives, name.c_str());
        if (!hex || hex->size() < 3 || hex->size() > 10 || hex->compare(0, 2, "0x") != 0)
            r.Fail("[natives] " + name + " must be a 32-bit hash written as \"0x...\"");
        if (hex->find_first_not_of("0123456789abcdefABCDEF", 2) != std::string::npos)
            r.Fail("[natives] " + name + " is not a hexadecimal hash: " + *hex);
        const unsigned long hash = std::stoul(hex->substr(2), nullptr, 16);
        p.natives.emplace(name, static_cast<std::uint32_t>(hash));
    }
    const uht::profile::PathRules<std::string> rules{
        [&p](const std::string& text) {
            const auto blend = AimBlendNative(text);
            if (!p.natives.count(blend ? *blend : text) && !CameraType(text))
                throw std::invalid_argument("'" + text + "' is not a native named in [natives], camera_type=<camera type> "
                                            "or aim_blend=<a native named in [natives]>");
            return text;
        },
        [](const std::string& text) -> std::string {
            throw std::invalid_argument("'" + text + "': a GTA IV profile has no roots, only natives");
        }};
    uht::profile::ReadShared(r, "rage", rules, p);
    if (p.zoom.base) r.Fail("[zoom] base: the view's FOV is read from its projection, so a profile gives no base");
    if (p.ads)
        for (const std::string& a : p.ads->aiming) {
            if (const auto blend = AimBlendNative(a)) {
                if (p.ads->aiming.size() != 1)
                    r.Fail("[ads] aiming " + a + ": the aim camera's blend is the game's whole aim state, so it stands alone");
                p.adsAimBlend = *blend;
                continue;
            }
            const auto type = CameraType(a);
            if (!type)
                r.Fail("[ads] aiming " + a + ": the sights are read from GTA IV's camera tree, as camera_type=<camera type>, "
                       "or Max Payne 3's aim camera, as aim_blend=<native>");
            p.adsCameraTypes.push_back(*type);
        }
    if (!p.follows.empty()) r.Fail("[[follow]]: the GTA IV backend turns no carried light");
    using Gate = uht::profile::BasicGate<std::string>;
    for (const Gate& g : p.gates) {
        if (g.kind == Gate::Kind::Class || g.kind == Gate::Kind::ViewNear)
            r.Fail("gate '" + g.reason + "': a GTA IV gate reads a native, so it cannot be a class or view_near gate");
        const auto special = [](const std::string& path) { return CameraType(path) || AimBlendNative(path); };
        bool camera = special(g.path);
        for (const std::string& u : g.unless) camera = camera || special(u);
        for (const std::string& u : g.unlessAny) camera = camera || special(u);
        if (camera)
            r.Fail("gate '" + g.reason + "': a GTA IV gate reads natives; camera_type= and aim_blend= are read only by [ads] aiming");
    }
    const toml::table* online = r.Section("online");
    if (!online) r.Fail("[online] is missing: name the natives that read true in a multiplayer game");
    for (const std::string& name : r.Strings(*online, "while_true", true)) {
        if (CameraType(name) || AimBlendNative(name))
            r.Fail("[online] while_true names natives; camera_type= and aim_blend= are read only by [ads] aiming");
        p.online.push_back(rules.path(name));
    }
    if (p.online.empty()) r.Fail("[online] while_true names no native");
    const toml::table* viewport = r.Section("viewport");
    if (!viewport) r.Fail("[viewport] is missing: its class names the game CViewport's RTTI class");
    const auto cls = r.String(*viewport, "class");
    if (!cls || cls->empty()) r.Fail("[viewport] class must name the game CViewport's RTTI class");
    p.viewport.viewportClass = *cls;
    const auto native = [&](const toml::table& t, const char* section, const char* key) {
        const auto name = r.String(t, key);
        if (!name || !p.natives.count(*name))
            r.Fail(std::string("[") + section + "] " + key + " must name a native in [natives]");
        return *name;
    };
    const auto mask = [&](const toml::table& t, const char* section) {
        const auto flags = r.Integer(t, "line_flags");
        if (!flags || *flags <= 0 || *flags > 0xFFFFFFFFll)
            r.Fail(std::string("[") + section + "] line_flags must name what the trace hits, a non-zero 32-bit mask");
        return static_cast<std::uint32_t>(*flags);
    };
    const toml::table* collision = r.Section("collision");
    if (collision) uht::profile::ReadCollision(r, *collision, p.collision);
    if (p.collision.enabled) {
        if (!collision) r.Fail("[collision] is missing: give line_flags and in_vehicle, or enabled = false");
        p.collision.lineFlags = mask(*collision, "collision");
        p.collision.inVehicle = native(*collision, "collision", "in_vehicle");
    }
    if (const toml::table* fp = r.Section("first_person")) {
        FirstPerson& f = p.firstPerson.emplace();
        f.bonePosition = native(*fp, "first_person", "bone_position");
        const auto bone = r.Integer(*fp, "head_bone");
        if (!bone || *bone <= 0 || *bone > 0xFFFF) r.Fail("[first_person] head_bone must be the head's bone tag, like 0x4b5");
        f.headBone = static_cast<std::uint32_t>(*bone);
        const toml::node* eye = r.Node(*fp, "eye_m");
        const toml::array* eyes = eye ? eye->as_array() : nullptr;
        if (!eyes || eyes->size() != 3) r.Fail("[first_person] eye_m must be three numbers: right, up and ahead of the head bone");
        for (std::size_t i = 0; i < 3; ++i) {
            const auto v = (*eyes)[i].value<double>();
            if (!v || !(std::abs(*v) <= 0.5)) r.Fail("[first_person] eye_m values are metres from the head bone, within 0.5");
            f.eyeM[i] = *v;
        }
        const auto nearClip = r.Number(*fp, "near_clip_m");
        if (!nearClip || !(*nearClip > 0.0 && *nearClip <= 0.5))
            r.Fail("[first_person] near_clip_m must be above 0 and at most 0.5");
        f.nearClipM = *nearClip;
        f.startOn = r.Bool(*fp, "start_on").value_or(false);
        const auto types = [&](const char* key) {
            std::vector<std::uint32_t> out;
            const toml::node* n = r.Node(*fp, key);
            const toml::array* a = n ? n->as_array() : nullptr;
            if (!a || a->empty()) r.Fail(std::string("[first_person] ") + key + " must list camera types (the camera type getter)");
            for (const toml::node& e : *a) {
                const auto v = e.value<std::int64_t>();
                if (!v || *v < 0 || *v > 255) r.Fail(std::string("[first_person] ") + key + " holds camera types 0 to 255");
                out.push_back(static_cast<std::uint32_t>(*v));
            }
            return out;
        };
        if (r.Node(*fp, "yield_while")) {
            if (r.Node(*fp, "draw_under") || r.Node(*fp, "yield_to"))
                r.Fail("[first_person] yield_while is for a game whose camera tree is not read; give it or draw_under and yield_to, not both");
            for (const std::string& name : r.Strings(*fp, "yield_while", true)) {
                if (!p.natives.count(name)) r.Fail("[first_person] yield_while: '" + name + "' is not a native named in [natives]");
                // A gate already hands the view back while it reads true, so first person never reads it.
                for (const Gate& g : p.gates)
                    if (g.kind == Gate::Kind::WhileTrue && g.path == name && g.unless.empty() && g.unlessAny.empty())
                        r.Fail("[first_person] yield_while: '" + name + "' is already the gate '" + g.reason + "'");
                f.yieldWhile.push_back(name);
            }
        } else {
            f.drawUnder = types("draw_under");
            f.yieldTo = types("yield_to");
        }
        for (std::uint32_t t : f.drawUnder)
            if (std::find(f.yieldTo.begin(), f.yieldTo.end(), t) != f.yieldTo.end())
                r.Fail("[first_person] camera type " + std::to_string(t) + " is in both draw_under and yield_to");
        const auto className = [&](const char* key, const char* what) -> std::string {
            if (!r.Node(*fp, key)) return {};
            const auto name = r.String(*fp, key);
            const bool named = name && !name->empty() &&
                               std::all_of(name->begin(), name->end(), [](unsigned char c) { return std::isalnum(c) || c == '_'; });
            if (!named) r.Fail(std::string("[first_person] ") + key + " must name the RTTI class of " + what);
            return *name;
        };
        f.strafeTask = className("strafe_task", "the player's move task, like CTaskSimpleMovePlayer");
        f.followCamera = className("follow_camera", "the camera that follows the player on foot, like CCamFollowPed");
        if (!f.followCamera.empty() && f.strafeTask.empty())
            r.Fail("[first_person] follow_camera needs strafe_task, where the player's position is found");
        if (p.collision.enabled && f.nearClipM * 100.0 >= p.collision.radiusCm)
            r.Fail("[first_person] near_clip_m must be under [collision] radius_cm, or a wall the lean stops at is still cut");
    }
    if (const toml::table* absent = r.Section("absent")) {
        if (const auto why = r.String(*absent, "light-follow")) {
            if (why->find_first_not_of(" 	") == std::string::npos) r.Fail("[absent] light-follow must say what the game does not have");
            p.lightAbsent = *why;
        }
    }
    if (const toml::table* reticle = r.Section("reticle")) {
        Reticle& out = p.reticle.emplace();
        uht::profile::ReadReticle(r, *reticle, out);
        out.lineFlags = mask(*reticle, "reticle");
    }
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    const auto found = uht::profile::Find<Profile>(dir, exeName, &Parse);
    if (!found) throw std::runtime_error("no profile for " + uht::profile::Narrow(exeName) + " in " + uht::profile::Narrow(dir));
    return *found;
}

}  // namespace uht::rage::iv::profile
