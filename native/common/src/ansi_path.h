// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>

// For a path handed to code that opens files by the ANSI code page: the JVM, an old game.
namespace uht::ansi {

// `w` in the ANSI code page, or nullopt when a character in it has no spelling there.
std::optional<std::string> Spell(const std::wstring& w);

// `path` in the ANSI code page. One the code page cannot spell goes by its short (8.3) name,
// which only a file or folder that exists has; throws when that cannot be spelt either.
std::string Path(const std::wstring& path);

}  // namespace uht::ansi
