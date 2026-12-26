// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "vr_publisher_d3d9.h"

#include <wrl/client.h>

#include <cstddef>
#include <utility>

#include <cameraunlock/logging/file_log.h>

#include "stereo/d3d9_check.h"

namespace uht::vr {
namespace {

// Whether a Direct3D 9 device waits for the monitor changes only with a Reset, which is the game's to do.
void SayPace(IDirect3DDevice9* device) {
    static bool said = false;
    Microsoft::WRL::ComPtr<IDirect3DSwapChain9> chain;
    D3DPRESENT_PARAMETERS is{};
    stereo::d3d9::Check(device->GetSwapChain(0, &chain), "GetSwapChain");
    stereo::d3d9::Check(chain->GetPresentParameters(&is), "GetPresentParameters");
    if (is.PresentationInterval == D3DPRESENT_INTERVAL_IMMEDIATE || std::exchange(said, true)) return;
    ::cameraunlock::logging::Line("vr: vsync is on in the game, and on Direct3D 9 it stays on, so the headset gets no more pictures than the monitor does");
}

}  // namespace

PublisherD3D9::PublisherD3D9(IDirect3DDevice9* device, D3D_DRIVER_TYPE on, const ViewReader& view)
    : bridge_(device, on, stereo::BridgeD3D9::Order::Theirs), publisher_(bridge_.Device11(), view) {
    SayPace(device);
}

void PublisherD3D9::Show(const Drawn& drawn, const Pictures& pictures) {
    bridge_.Carry({pictures.screen, pictures.eyes[0], pictures.eyes[1]});
    std::optional<Drawn> before = std::exchange(onItsWay_, drawn);
    if (!before) return;
    before->screen = bridge_.Picture(0);
    for (std::size_t eye = 0; eye < 2; ++eye) before->eyes[eye] = bridge_.Picture(1 + eye);
    publisher_.Show(*before);
}

}  // namespace uht::vr
