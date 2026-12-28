// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "user_settings.h"

#include <stdexcept>

namespace uht::ue {

UserSettings::UserSettings(const cameraunlock::unreal::Reflection& refl) : refl_(refl) {
    const auto found = refl.Objs().FindPaths({"/Script/Engine.Engine", "/Script/Engine.GameUserSettings"});
    const auto settings = found[0] ? refl.Find(found[0], "GameUserSettings") : std::nullopt;
    if (!settings || settings->type != "ObjectProperty") throw std::runtime_error("the engine object does not say where its user settings are");
    settingsAt_ = settings->offset;
    const auto vsync = found[1] ? refl.Find(found[1], "bUseVSync") : std::nullopt;
    if (!vsync || !refl.BoolBit(*vsync, vsyncByte_, vsyncMask_)) throw std::runtime_error("the user settings have no bUseVSync");
    const auto limit = refl.Find(found[1], "FrameRateLimit");
    if (limit && limit->type == "FloatProperty") limitAt_ = limit->offset;
}

bool UserSettings::Has(std::wstring_view setting) const { return setting != L"t.MaxFPS" || limitAt_; }

std::optional<float> UserSettings::At(std::wstring_view setting) const {
    if (!engine_) return std::nullopt;
    const cameraunlock::memory::Memory& mem = *refl_.Objs().mem;
    const auto settings = mem.Or0<std::uintptr_t>(engine_ + settingsAt_);
    if (!settings) return std::nullopt;
    if (setting == L"r.VSync") return (mem.Or0<std::uint8_t>(settings + vsyncByte_) & vsyncMask_) != 0 ? 1.f : 0.f;
    if (setting == L"t.MaxFPS" && limitAt_) return mem.Or0<float>(settings + *limitAt_);
    return std::nullopt;
}

}  // namespace uht::ue
