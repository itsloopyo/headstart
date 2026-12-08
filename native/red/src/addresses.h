// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "image.h"

// cyberpunk2077_addresses.json, the address list CD Projekt ships beside the
// game's exe for each build: about a million entries, each a 32-bit hash that
// names a function or a global and stays the same from patch to patch, the
// section and offset it has in this build, and for a few dozen the symbol
// itself. The backend names everything it uses by hash or symbol and reads
// where it is from this file, so a patch needs nothing from us unless the
// game renames what we use.
namespace uht::red::addresses {

class File {
public:
    // Parses the file's text. `sections` gives each section's RVA in header
    // order (the file's "0001" is the first). Throws on text that is not the
    // shape this file has always had.
    static File Parse(std::string_view text, const std::vector<image::Section>& sections);

    // The linker timestamp the file was made for ("Linker map timestamp").
    std::uint32_t Timestamp() const { return timestamp_; }
    std::size_t Count() const { return count_; }

    // The RVA of the one entry with this hash. Nothing when no entry has it, or
    // when more than one does (`why` then says which).
    std::optional<std::uint32_t> Rva(std::uint32_t hash, std::string* why = nullptr) const;
    std::optional<std::uint32_t> Rva(std::string_view symbol, std::string* why = nullptr) const;

private:
    std::uint32_t timestamp_ = 0;
    std::size_t count_ = 0;
    // hash -> rva, with kAmbiguous for a hash given twice and kOutside for an offset past the end
    // of its section, which would put a read or a hook outside the exe
    std::unordered_map<std::uint32_t, std::uint32_t> byHash_;
    std::unordered_map<std::string, std::uint32_t> bySymbol_;
};

inline constexpr std::uint32_t kAmbiguous = 0xFFFFFFFFu;
inline constexpr std::uint32_t kOutside = 0xFFFFFFFEu;

// Reads `path` and checks it was made for `image` (its timestamp is the exe's).
// Throws with what is wrong.
File Load(const std::wstring& path, const image::Image& image);

}  // namespace uht::red::addresses
