// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "headset_effects.h"

#include <cameraunlock/logging/file_log.h>

#include <exception>
#include <iterator>
#include <string>
#include <utility>

namespace uht::re {
namespace {

namespace log = cameraunlock::logging;
constexpr const char* kConfig = "via.render.RenderConfig";
// The engine's own spelling.
constexpr const char* kNames[] = {"MotionBlurEnable", "DepthOfFiledEnable", "LensFlareEnable", "ChromaticAberration", "FilmGrainEnable"};

}  // namespace

void HeadsetEffects::Find() {
    static_assert(std::size(kNames) == kSwitches);
    std::string lacks;
    const auto each = [&](const char* name, const auto& find) {
        try {
            find();
        } catch (const std::exception& e) {
            lacks += (lacks.empty() ? "" : "; ") + std::string(name) + " (" + e.what() + ")";
        }
    };
    each(kConfig, [&] {
        type_ = &rt::TypeNamed("vr", kConfig);
        config_ = reinterpret_cast<Static>(rt::StaticMethodCode("via.render.Renderer", "get_RenderConfig", 0));
    });
    for (int i = 0; i < kSwitches; ++i)
        each(kNames[i], [&] {
            const auto is = reinterpret_cast<Asker>(rt::MethodCode(kConfig, (std::string("get_") + kNames[i]).c_str(), 0, "System.Boolean"));
            set_[i] = reinterpret_cast<Switch>(rt::MethodCodeTaking("vr", kConfig, (std::string("set_") + kNames[i]).c_str(), "System.Boolean"));
            is_[i] = is;
        });
    each("LensDistortionSetting", [&] {
        lensOff_ = static_cast<std::int32_t>(rt::Tdb::Get().EnumConstant(rt::TypeNamed("vr", "via.render.RenderConfig.LensDistortionSetting"), "OFF"));
        const auto is = reinterpret_cast<IntAsker>(rt::MethodCode(kConfig, "getLensDistortionSetting", 0));
        setLens_ = reinterpret_cast<IntSwitch>(rt::MethodCode(kConfig, "setLensDistortionSetting", 1));
        lens_ = is;
    });
    if (!lacks.empty()) log::Line("vr: these effects stay as the game has them: %s", lacks.c_str());
}

void HeadsetEffects::Off(void* ctx) {
    if (!std::exchange(looked_, true)) Find();
    if (!config_) return;
    void* const config = config_(ctx);
    if (!rt::Scene::Is(config, type_)) return;
    for (int i = 0; i < kSwitches; ++i)
        if (is_[i] && held_.Hold(config, i, is_[i](ctx, config), 0)) set_[i](ctx, config, false);
    if (lens_ && held_.Hold(config, kLens, lens_(ctx, config), lensOff_)) setLens_(ctx, config, lensOff_);
    if (held_.Any() && !std::exchange(said_, true))
        log::Line("vr: the game's motion blur, depth of field, lens flares, colour fringes, film grain and lens distortion are off where it had them on, for as long as the player is inside the game");
}

void HeadsetEffects::Back(void* ctx) {
    held_.GiveBack([&](void* config, int which, std::int32_t value) {
        if (!rt::Scene::Is(config, type_)) return;
        if (which == kLens) setLens_(ctx, config, value);
        else set_[which](ctx, config, value != 0);
    });
}

}  // namespace uht::re
