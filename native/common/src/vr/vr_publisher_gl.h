// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>

#include "stereo/gl_bridge.h"
#include "vr_publisher_d3d11.h"

namespace uht::vr {

struct GlPictures {
    // The left eye's and the right one's, of one size.
    stereo::GlPicture eyes[2];
    // As Drawn::screen has it.
    stereo::GlPicture screen;
    // As Drawn::magnified.
    std::optional<stereo::GlPicture> magnified{};
};

// PublisherD3D11 for a game on OpenGL. On the thread that has the game's context current, and in that context alone.
class PublisherGl {
public:
    // Throws std::runtime_error naming what the driver lacks, and stereo::NoGlPicture with no context current.
    explicit PublisherGl(const ViewReader& view) : publisher_(bridge_.Device(), view) {}

    // `drawn` has all of the frame but its pictures. False when every picture is still on its way. Throws as BridgeGl::Carry does.
    bool Show(Drawn drawn, const GlPictures& pictures) {
        const bool glass = drawn.id && pictures.magnified;
        bridge_.Carry(drawn.id ? pictures.eyes : nullptr, pictures.screen, glass ? &*pictures.magnified : nullptr);
        drawn.magnified = glass ? bridge_.Magnified() : nullptr;
        if (drawn.id) drawn.eyes[0] = bridge_.Eyes();
        drawn.together = true;
        drawn.screen = bridge_.Screen();
        return publisher_.Show(drawn);
    }

    // The game has not made or bound another context since.
    bool Here() const { return bridge_.Here(); }

private:
    stereo::BridgeGl bridge_;
    PublisherD3D11 publisher_;
};

}  // namespace uht::vr
