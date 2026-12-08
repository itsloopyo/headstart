// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "widescreen.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <stdexcept>

#include <cameraunlock/camera/fov_axis.h>
#include <cameraunlock/logging/file_log.h>

#include "feature_log.h"
#include "unity_math.h"

namespace uht::unity {
namespace {

namespace log = ::cameraunlock::logging;
namespace fov = ::cameraunlock::camera::fov;
using ::cameraunlock::camera::FovAxis;

std::string Format(const char* format, ...) {
    char buffer[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    return buffer;
}

}  // namespace

Widescreen::Widescreen(Runtime& rt, const Engine& engine, const profile::Widescreen& section, const Runtime::Roots& roots, bool on)
    : rt_(rt), engine_(engine), section_(section), roots_(roots), on_(on) {
    behaviour_ = rt_.Require(kCoreModule, "UnityEngine", "Behaviour");
    enabledGet_ = rt_.RequireMethod(behaviour_, "get_enabled", {}, false);
    enabledSet_ = rt_.RequireMethod(behaviour_, "set_enabled", {"System.Boolean"}, false);
    // Without these there is no telling whether the camera draws the whole screen, so the bars stay.
    il::Class* screen = rt_.Require(kCoreModule, "UnityEngine", "Screen");
    screenWidth_ = rt_.RequireMethod(screen, "get_width", {}, true);
    screenHeight_ = rt_.RequireMethod(screen, "get_height", {}, true);
    pixelWidth_ = rt_.RequireMethod(engine_.CameraClass(), "get_pixelWidth", {}, false);
    pixelHeight_ = rt_.RequireMethod(engine_.CameraClass(), "get_pixelHeight", {}, false);
    targetTexture_ = rt_.RequireMethod(engine_.CameraClass(), "get_targetTexture", {}, false);
    for (const il::Method* m : {screenWidth_, screenHeight_, pixelWidth_, pixelHeight_, targetTexture_})
        if (!m->pointer)
            throw std::runtime_error("this game's build has no compiled code for " + rt_.FullName(rt_.Api().method_get_class(m)) + "." +
                                     rt_.Api().method_get_name(m));
    unreadable_.resize(section_.bars.size());
}

void Widescreen::Frame(il::Object* camera, bool on) {
    const il::Api& api = rt_.Api();
    for (auto it = off_.begin(); it != off_.end();) {
        if (!rt_.Destroyed(it->bar)) {
            ++it;
            continue;
        }
        api.gchandle_free(it->handle);
        it = off_.erase(it);
    }
    if (on != on_) {
        on_ = on;
        if (on) feature::On("widescreen");
        else feature::Off("widescreen", kOffInSettings);
    }
    if (!on || !Fills(camera)) {
        Restore();
        return;
    }
    for (std::size_t i = 0; i < section_.bars.size(); ++i) TurnOff(i);
}

void Widescreen::TurnOff(std::size_t i) {
    const MemberPath& path = section_.bars[i];
    const PathValue v = rt_.Evaluate(path, roots_);
    if (!v.Ok()) {
        if (unreadable_[i] != v.detail) {
            unreadable_[i] = v.detail;
            once_.Line("bars|" + path.text + "|" + v.detail, "widescreen: bars " + path.text + " unreadable: " + v.detail);
        }
        return;
    }
    unreadable_[i].clear();
    const il::Api& api = rt_.Api();
    if (!api.class_is_assignable_from(behaviour_, v.value.klass)) {
        once_.Line("bars|" + path.text + "|type",
                   "widescreen: bars " + path.text + " reads a " + rt_.FullName(v.value.klass) + ", not a Behaviour, so it is left as it is");
        return;
    }
    if (!Call<bool>(enabledGet_, v.value.object)) return;
    Call<void>(enabledSet_, v.value.object, false);
    for (const Off& o : off_)
        if (o.bar == v.value.object) return;
    off_.push_back({v.value.object, api.gchandle_new(v.value.object, false)});
    log::Line("widescreen: %s on %s turned off (bars %s), so the picture fills the screen", rt_.FullName(v.value.klass).c_str(),
              engine_.Name(v.value.object).c_str(), path.text.c_str());
}

bool Widescreen::Fills(il::Object* camera) {
    if (!camera || rt_.Destroyed(camera)) {
        if (!saidNoCamera_) {
            saidNoCamera_ = true;
            said_ = {};
            log::Line("widescreen: the game's bars stay on until the player's camera is found and draws the whole screen");
        }
        return fills_ = false;
    }
    saidNoCamera_ = false;
    const int screenW = Call<int>(screenWidth_), screenH = Call<int>(screenHeight_);
    if (screenW < 2 || screenH < 2) return fills_;
    const int cameraW = Call<int>(pixelWidth_, camera), cameraH = Call<int>(pixelHeight_, camera);
    il::Object* texture = Call<il::Object*>(targetTexture_, camera);
    const Said now{camera, screenW, screenH, cameraW, cameraH, texture && !rt_.Destroyed(texture)};
    fills_ = DrawsWholeScreen(screenW, screenH, cameraW, cameraH, now.texture);
    if (now == said_ || cameraH <= 0) return fills_;
    said_ = now;
    const double screenAspect = static_cast<double>(screenW) / screenH;
    const double cameraAspect = static_cast<double>(cameraW) / cameraH;
    std::string angles;
    if (!engine_.Orthographic(camera)) {
        const double vertical = engine_.FieldOfView(camera);
        angles = Format(", at its own field of view %.1f degrees high and so %.1f wide", vertical,
                        fov::FromVertical(vertical, FovAxis::Horizontal, cameraAspect));
    }
    const std::string name = engine_.Name(camera);
    if (fills_) {
        log::Line("widescreen: the screen is %dx%d (%.2f:1) and camera %s draws all of it%s, so the game's bars go", screenW, screenH,
                  screenAspect, name.c_str(), angles.c_str());
    } else {
        log::Line("widescreen: the screen is %dx%d (%.2f:1) and camera %s draws %dx%d (%.2f:1)%s%s, so the game's bars stay on: they cover "
                  "what the camera leaves undrawn",
                  screenW, screenH, screenAspect, name.c_str(), cameraW, cameraH, cameraAspect, now.texture ? " into a texture" : "",
                  angles.c_str());
    }
    return fills_;
}

void Widescreen::Restore() {
    const il::Api& api = rt_.Api();
    int on = 0;
    for (const Off& o : off_) {
        if (!rt_.Destroyed(o.bar)) {
            Call<void>(enabledSet_, o.bar, true);
            ++on;
        }
        api.gchandle_free(o.handle);
    }
    off_.clear();
    if (on > 0) log::Line("widescreen: %d of the game's bars turned back on", on);
}

}  // namespace uht::unity
