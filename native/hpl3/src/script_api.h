// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// The game's own listing of its AngelScript API, the text the engine writes as
// hps_api.hps. It comes out of the same registration calls the engine makes at
// startup, so each class lists its methods (inherited ones included) in the
// order they were registered. Global functions are listed with
// their group as a prefix (cLux_GetPlayer), which the engine registers as the
// bare name (GetPlayer).
namespace uht::hpl3 {

struct ScriptApi {
    // Class name, or global group (cLux, cMath), to its function names in
    // registration order. Overloads appear once per registration.
    std::map<std::string, std::vector<std::string>> owners;
    // Enum name to its values' names and numbers, in listing order. A value
    // with no number is one more than the one before it, the first 0.
    std::map<std::string, std::vector<std::pair<std::string, long long>>> enums;

    const std::vector<std::string>* Of(const std::string& owner) const {
        const auto it = owners.find(owner);
        return it == owners.end() ? nullptr : &it->second;
    }

    // The number of `value` in enum `name`; nothing when the listing has no such enum or value.
    std::optional<long long> EnumValue(const std::string& name, const std::string& value) const {
        const auto it = enums.find(name);
        if (it == enums.end()) return std::nullopt;
        for (const auto& [n, v] : it->second)
            if (n == value) return v;
        return std::nullopt;
    }
};

// The identifier immediately before a declaration's opening bracket:
// "const cVector3f& GetPosition() const" gives GetPosition. Empty when there is
// no bracket or no identifier before it.
std::string FunctionName(const std::string& decl);

ScriptApi ParseScriptApi(const std::string& text);

}  // namespace uht::hpl3
