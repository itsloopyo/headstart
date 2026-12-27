// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "setting.h"

#include <Windows.h>

#include <cstdlib>
#include <cstring>
#include <map>

#include "discovery.h"

namespace uht::source {
namespace {

// ConVar: a ConCommandBase of its vtable, the next one, whether it is registered, the name, the help and the flags; then its
// second vtable, its parent, the default's text, the value's text and that one's length, the value as a float and as an int.
constexpr std::size_t kWord = sizeof(Va);
constexpr std::size_t kName = 3 * kWord, kParent = 7 * kWord, kText = 9 * kWord, kNumber = 10 * kWord + 4, kWhole = kNumber + 4, kSize = kWhole + 4;

}  // namespace

std::optional<Setting> FindSetting(const Image& module, const char* name, std::string& why) {
    std::map<Va, Setting> found;
    for (const Va text : module.FindAll(name, std::strlen(name) + 1))
        for (const Va at : module.FindAll(&text, kWord)) {
            const Va object = at - kName;
            const auto* const self = reinterpret_cast<const std::uint8_t*>(static_cast<std::uintptr_t>(object));
            if (object % kWord || !module.InImage(object, kSize)) continue;
            Va parent = 0, value = 0, parentName = 0;
            std::memcpy(&parent, self + kParent, kWord);
            auto* const owner = reinterpret_cast<std::uint8_t*>(static_cast<std::uintptr_t>(parent));
            if (!parent || parent % kWord || !Readable(owner, kSize)) continue;
            std::memcpy(&parentName, owner + kName, kWord);
            std::memcpy(&value, owner + kText, kWord);
            if (!Readable(reinterpret_cast<const void*>(static_cast<std::uintptr_t>(parentName)), std::strlen(name) + 1) ||
                std::strcmp(reinterpret_cast<const char*>(static_cast<std::uintptr_t>(parentName)), name) != 0)
                continue;
            if (!Readable(reinterpret_cast<const void*>(static_cast<std::uintptr_t>(value)), 1)) continue;
            const double said = std::atof(reinterpret_cast<const char*>(static_cast<std::uintptr_t>(value)));
            for (const std::uint32_t mask : {0u, static_cast<std::uint32_t>(parent)}) {
                const Setting s{reinterpret_cast<std::uint32_t*>(owner + kNumber), reinterpret_cast<std::uint32_t*>(owner + kWhole), mask};
                if (s.Number() == static_cast<float>(said) && s.Whole() == static_cast<int>(said)) found.emplace(parent, s);
            }
        }
    if (found.size() != 1) {
        why = std::string("the game has ") + (found.empty() ? "no" : "more than one") + " " + name + " that is laid out as a ConVar";
        return std::nullopt;
    }
    return found.begin()->second;
}

}  // namespace uht::source
