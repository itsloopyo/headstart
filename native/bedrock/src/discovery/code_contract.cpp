// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "code_contract.h"

#include <cstring>
#include <optional>
#include <vector>

#include "cameraunlock/logging/file_log.h"
#include "code_bytes.h"

namespace uht::bedrock::discovery {

std::optional<std::uint32_t> FindUnique(const ModuleImage& image, const AnchoredContract& f) {
    const unsigned char* const text = image.Base + image.TextRva;
    const auto anchor = static_cast<const unsigned char*>(f.Anchor);
    std::vector<std::uint32_t> found;
    ForEachByte(text, f.AnchorAt, image.TextSize, f.Contract.Size - f.AnchorAt, anchor[0], [&](std::size_t i) {
        if (std::memcmp(text + i, anchor, f.AnchorSize) != 0) return;
        if (MatchesContract(text + i - f.AnchorAt, f.Contract.Size, f.Contract)) {
            found.push_back(image.TextRva + static_cast<std::uint32_t>(i - f.AnchorAt));
        }
    });
    if (found.size() != 1) {
        cameraunlock::logging::Line("  %s: %zu matches, need exactly one.", f.Name, found.size());
        return std::nullopt;
    }
    cameraunlock::logging::Line("  %s at RVA 0x%X.", f.Name, found.front());
    return found.front();
}

}  // namespace uht::bedrock::discovery
