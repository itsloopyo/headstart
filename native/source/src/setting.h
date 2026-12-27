// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>

#include "image.h"

namespace uht::source {

// Where one of the game's ConVars keeps its value, as its own GetInt and GetFloat read it.
struct Setting {
    float* number = nullptr;
    int* whole = nullptr;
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
        *setting_->number = static_cast<float>(value), *setting_->whole = value;
    }
    ~HeldAt() {
        if (setting_) *setting_->number = number_, *setting_->whole = whole_;
    }
    HeldAt(const HeldAt&) = delete;
    HeldAt& operator=(const HeldAt&) = delete;

private:
    const std::optional<Setting> setting_;
    float number_ = 0;
    int whole_ = 0;
};

}  // namespace uht::source
