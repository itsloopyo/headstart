// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>

namespace uht::mtf::view {

// Whether a viewport is drawn: by its mVisible byte where sCamera::Viewport
// registers one (`visible`), else by bit 0 of its mAttr, the bit the camera
// system's own draw loop skips a viewport on (re5dx9.exe 0x442036 to
// 0x442056; the byte before mNo it also tests is set to 1 when the viewport
// is made, 0x439953, and not written by the camera code after that, read
// 2026-12-09).
inline bool ViewportDrawn(std::optional<std::uint8_t> visible, std::uint32_t attr) { return visible ? *visible != 0 : (attr & 1) != 0; }

}  // namespace uht::mtf::view
