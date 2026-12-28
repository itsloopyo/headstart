// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "vr_publisher_d3d9.h"

#include <cstddef>
#include <utility>

namespace uht::vr {

PublisherD3D9::PublisherD3D9(IDirect3DDevice9* device, D3D_DRIVER_TYPE on, const ViewReader& view, stereo::BridgeD3D9::Way way)
    : bridge_(device, on, stereo::BridgeD3D9::Order::Theirs, way), publisher_(bridge_.Device11(), view) {}

void PublisherD3D9::Show(const Drawn& drawn, const Pictures& pictures) {
    bridge_.Carry({pictures.screen, pictures.eyes[0], pictures.eyes[1], pictures.magnified, pictures.reticle});
    std::optional<Drawn> before = std::exchange(onItsWay_, drawn);
    // The frame on its way is not brought out where the bridge has just changed from one way to the other.
    if (!before || !bridge_.Picture(0)) return;
    before->screen = bridge_.Picture(0);
    for (std::size_t eye = 0; eye < 2; ++eye) before->eyes[eye] = bridge_.Picture(1 + eye);
    before->magnified = bridge_.Picture(3);
    before->reticle = bridge_.Picture(4);
    publisher_.Show(*before);
}

}  // namespace uht::vr
