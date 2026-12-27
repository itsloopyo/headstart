// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <bit>
#include <cstdint>
#include <optional>
#include <string>

#include "image.h"

namespace uht::source {

// Where one of the game's ConVars keeps its value, as its own GetInt and GetFloat read it.
struct Setting {
    std::uint32_t* number = nullptr;  // a float
    std::uint32_t* whole = nullptr;
    // Black Mesa keeps both exclusive-ored with the ConVar's own address; nothing elsewhere.
    std::uint32_t mask = 0;

    float Number() const { return std::bit_cast<float>(*number ^ mask); }
    int Whole() const { return static_cast<int>(*whole ^ mask); }
};

// The ConVar `name` of a running module that has made it. Empty with the reason in `why` where none, or more than one, is laid
// out as every branch's ConVar is and holds a value that agrees with its own text.
std::optional<Setting> FindSetting(const Image& module, const char* name, std::string& why);

// Holds a setting at `value` for the length of a call into the game.
class HeldAt {
public:
    HeldAt(const std::optional<Setting>& setting, int value) : setting_(setting) {
        if (!setting_) return;
        number_ = *setting_->number, whole_ = *setting_->whole;
        *setting_->number = std::bit_cast<std::uint32_t>(static_cast<float>(value)) ^ setting_->mask;
        *setting_->whole = static_cast<std::uint32_t>(value) ^ setting_->mask;
    }
    ~HeldAt() {
        if (setting_) *setting_->number = number_, *setting_->whole = whole_;
    }
    HeldAt(const HeldAt&) = delete;
    HeldAt& operator=(const HeldAt&) = delete;

private:
    const std::optional<Setting> setting_;
    std::uint32_t number_ = 0, whole_ = 0;
};

}  // namespace uht::source
