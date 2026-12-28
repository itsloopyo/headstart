// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "gates.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>

#include "profile_shared.h"

#include "game_math.h"

namespace uht::unity {
namespace {

namespace log = ::cameraunlock::logging;
using profile::Gate;

// CursorLockMode.Locked.
constexpr int kCursorLocked = 1;

bool ContainsNoCase(const std::string& haystack, const std::string& needle) {
    auto it = std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
                          [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); });
    return it != haystack.end();
}

}  // namespace

Gates::Gates(Runtime& rt, Engine& engine, const profile::Profile& profile, const Runtime::Roots& roots)
    : rt_(rt), engine_(engine), profile_(profile), roots_(roots) {}

void Gates::CheckAtStart() const {
    if (profile_.cursorGate) log::Line("gate: the cursor gate reads %s", engine_.CursorSource().c_str());
    if (profile_.scenes.empty()) return;
    std::string names;
    for (const std::string& n : profile_.scenes) names += (names.empty() ? "" : ", ") + n;
    if (!engine_.CanReadScene())
        throw std::runtime_error("profile " + profile_.name + " (" + profile_.source + ") holds the view in scenes named " + names +
                                 " ([gates] scenes, or its default), and this game's build cannot name the active scene: " + engine_.SceneSource() +
                                 ". A profile whose own gates cover menus and loading sets [gates] scenes = []");
    log::Line("gate: the scene gate (%s) reads %s", names.c_str(), engine_.SceneSource().c_str());
}

bool Gates::AllTruthy(const std::vector<MemberPath>& paths) {
    if (paths.empty()) return false;
    for (const MemberPath& p : paths) {
        const PathValue v = rt_.Evaluate(p, roots_);
        if (!v.Ok() || !rt_.Truthy(v.value)) return false;
    }
    return true;
}

bool Gates::EqualsValue(const Gate& g, const Value& value) {
    for (const auto& want : g.values) {
        if (const std::string* name = std::get_if<std::string>(&want)) {
            if (rt_.Api().class_is_enum(value.klass)) {
                if (rt_.EnumName(value) == *name) return true;
            } else if (rt_.IsString(value.klass)) {
                if (rt_.Text(value) == *name) return true;
            } else {
                throw std::runtime_error(g.path.text + " reads a " + rt_.FullName(value.klass) + ", which a name cannot be compared with");
            }
        } else if (rt_.Number(value) == std::get<double>(want)) {
            return true;
        }
    }
    return false;
}

std::string Gates::Check(const Gate& g, const GateView& view, const char* section) {
    if (profile::StandsAside(g, inHeadset_)) return {};
    if (!g.unless.empty() && AllTruthy(g.unless)) return {};
    for (const MemberPath& p : g.unlessAny) {
        const PathValue u = rt_.Evaluate(p, roots_);
        if (u.Ok() && rt_.Truthy(u.value)) return {};
    }
    const PathValue v = rt_.Evaluate(g.path, roots_);
    if (!v.Ok()) {
        once_.Line(g.path.text + "|" + v.detail, std::string(section) + ": " + g.path.text + " unreadable: " + v.detail);
        switch (g.unreadable) {
            case Gate::Unreadable::Pass: return {};
            case Gate::Unreadable::PassIfMissing: return v.status == PathStatus::Missing ? std::string{} : g.reason;
            default: return g.reason;
        }
    }
    // No target or no camera to measure from is no value to judge, as an unreadable path.
    if (g.kind == Gate::Kind::ViewNear && (!engine_.TransformOfValue(v.value) || !view.camera)) return g.reason;
    const std::string held = ValueHolds(g, v, view);
    return held.empty() || !::uht::profile::CutsceneLifted(g) ? held : std::string{};
}

std::string Gates::ValueHolds(const Gate& g, const PathValue& v, const GateView& view) {
    using K = Gate::Kind;
    switch (g.kind) {
        case K::WhileTrue: return rt_.Truthy(v.value) ? g.reason : std::string{};
        case K::WhileFalse: return rt_.Truthy(v.value) ? std::string{} : g.reason;
        case K::WhileEquals: return EqualsValue(g, v.value) ? g.reason : std::string{};
        case K::UnlessEquals: return EqualsValue(g, v.value) ? std::string{} : g.reason;
        case K::WhileAbove: return rt_.Number(v.value) > g.number ? g.reason : std::string{};
        case K::WhileBelow: return rt_.Number(v.value) < g.number ? g.reason : std::string{};
        case K::Class: return ClassHolds(g, v.value.klass) ? g.reason : std::string{};
        case K::ViewNear: {
            il::Object* target = engine_.TransformOfValue(v.value);
            const Vector3 a = view.position, b = engine_.Position(target);
            const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
            const double cm = std::sqrt(dx * dx + dy * dy + dz * dz) * 100.0;
            const Vector3 fa = Rotate(view.rotation, {0, 0, 1}), fb = Rotate(engine_.Rotation(target), {0, 0, 1});
            const double dot = std::clamp(fa.x * fb.x + fa.y * fb.y + fa.z * fb.z, -1.0f, 1.0f);
            const double deg = std::acos(dot) * 180.0 / kPi;
            return cm <= g.maxCm && deg <= g.maxDeg ? std::string{} : g.reason;
        }
    }
    return {};
}

bool Gates::ClassHolds(const Gate& g, il::Class* klass) {
    const auto key = std::make_pair(&g, klass);
    if (auto it = classHolds_.find(key); it != classHolds_.end()) return it->second;
    bool required = g.require.empty();
    bool holds = false;
    for (il::Class* c = klass; c; c = rt_.Api().class_get_parent(c)) {
        const std::string simple = rt_.ClassName(c), full = rt_.FullName(c);
        auto named = [&](const std::vector<std::string>& names) {
            return std::find(names.begin(), names.end(), simple) != names.end() || std::find(names.begin(), names.end(), full) != names.end();
        };
        if (named(g.forbid)) {
            holds = true;
            break;
        }
        if (named(g.require)) required = true;
    }
    holds = holds || !required;
    classHolds_.emplace(key, holds);
    return holds;
}

std::string Gates::GameHeld(const GateView& view) {
    if (profile_.pausedGate && engine_.TimeScale() <= 0.f) return "game paused";
    if (profile_.cursorGate && engine_.CursorVisible() && engine_.CursorLockState() != kCursorLocked && !AllTruthy(profile_.cursorUnless))
        return "cursor is up";
    if (!profile_.scenes.empty()) {
        const std::string scene = engine_.ActiveSceneName();
        for (const std::string& pattern : profile_.scenes)
            if (ContainsNoCase(scene, pattern)) return "scene " + scene;
    }
    for (const Gate& g : profile_.gates) {
        if (g.perPlayer) continue;
        std::string reason = Check(g, view);
        if (!reason.empty()) return reason;
    }
    return {};
}

std::string Gates::PvpHeld(const GateView& view) {
    for (const Gate& g : profile_.gates) {
        if (!g.pvp || g.perPlayer) continue;
        std::string reason = Check(g, view);
        if (!reason.empty()) return reason;
    }
    return {};
}

std::string Gates::PlayerHeld(const GateView& view) {
    for (const Gate& g : profile_.gates) {
        if (!g.perPlayer) continue;
        std::string reason = Check(g, view);
        if (!reason.empty()) return reason;
    }
    return {};
}

std::string Gates::CameraYaw(const GateView& view) {
    for (const Gate& g : profile_.cameraYaw) {
        std::string reason = Check(g, view, "camera yaw");
        if (!reason.empty()) return reason;
    }
    return {};
}

}  // namespace uht::unity
