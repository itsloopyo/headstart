// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include <cameraunlock/unreal/ue_reflection.h>

namespace uht::ue {

// What the game's own menu has vsync and the frame limit at, read out of the UGameUserSettings that the engine object
// keeps. Older engines have no functions to ask for them: What Remains of Edith Finch and The Vanishing of Ethan Carter
// have neither GetGameUserSettings nor IsVSyncEnabled.
class UserSettings {
public:
    // `refl` must outlive this. Throws std::runtime_error where the engine does not say where they are.
    explicit UserSettings(const cameraunlock::unreal::Reflection& refl);

    // The live UEngine, which is there for as long as the game. Until it is known nothing can be read.
    void Of(std::uintptr_t engine) { engine_ = engine; }
    bool Known() const { return engine_ != 0; }

    // False for t.MaxFPS where the engine has no frame limit among them, which could then not be given back.
    bool Has(std::wstring_view setting) const;
    // r.VSync or t.MaxFPS as the menu has it. Nothing for another, and before the engine has made its settings.
    std::optional<float> At(std::wstring_view setting) const;

private:
    const cameraunlock::unreal::Reflection& refl_;
    std::uintptr_t engine_ = 0;
    std::int32_t settingsAt_ = 0, vsyncByte_ = 0;
    std::uint8_t vsyncMask_ = 0;
    std::optional<std::int32_t> limitAt_;
};

}  // namespace uht::ue
