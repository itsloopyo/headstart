// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

// The game's own data files, read as the game reads them: a file in its
// override folder when there is one, else the copy chitin.key places in a
// BIF. keymap.2da is its table of key actions: an action's number is the one
// in its row's label ("action284a" is CameraRotateLeft, action 284), and the
// two keys of a pair share it. nwscript.nss declares the script language's
// constants, which compiled scripts carry as numbers.
namespace uht::odyssey::resources {

struct Row {
    std::string label;
    std::string name;
};

// The rows of a binary 2DA (V2.b) file's bytes, by label and the `name`
// column. Throws when the bytes are not one.
std::vector<Row> ParseRows(const std::vector<std::uint8_t>& bytes);

// The number of the action whose pair of rows is named `first` and `second`
// in `rows`. Throws when either is missing or named twice, or their labels
// do not give one number.
std::uint32_t PairAction(const std::vector<Row>& rows, const std::string& first, const std::string& second);

// The bytes of the resource `name`.`extension` (chitin.key's type number
// `type`) from the game in `gameDir`: the override folder's copy first when
// `overrideFirst`, else only the one chitin.key places. Throws when it is in
// none of the places looked.
std::vector<std::uint8_t> Read(const std::filesystem::path& gameDir, const std::string& name, const std::string& extension, std::uint16_t type,
                               bool overrideFirst);

inline constexpr std::uint16_t kTwoDa = 2017;
inline constexpr std::uint16_t kScriptSource = 2009;

// The value nwscript.nss's text gives the integer constant `name`
// (`int NAME = 8;`), comments left out. Throws when it declares none, or more
// than one.
int ScriptInteger(const std::string& text, const std::string& name);

}  // namespace uht::odyssey::resources
