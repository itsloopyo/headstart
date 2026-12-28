// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d12.h>

#include <cstdint>
#include <optional>

#include "stereo/d3d12_bridge.h"
#include "vr_publisher_d3d11.h"

namespace uht::vr {

// Drawn, for a game on Direct3D 12. What the game owns is left in the state that is given here.
struct Drawn12 {
    std::uint64_t id = 0, hudId = 0;
    ID3D12Resource* eyes[2]{};
    D3D12_RESOURCE_STATES eyesState = D3D12_RESOURCE_STATE_COMMON;
    bool together = false;
    bool upsideDown = false;
    Fov fov[2]{};
    Mark marks[2]{};
    ID3D12Resource* magnified = nullptr;
    D3D12_RESOURCE_STATES magnifiedState = D3D12_RESOURCE_STATE_COMMON;
    Glass glass[2]{};
    int inside[4]{};
    ID3D12Resource* screen = nullptr;
    D3D12_RESOURCE_STATES screenState = D3D12_RESOURCE_STATE_PRESENT;
    // The HUD over nothing, where `screen` has it over something opaque. As large as that one, and of its format's family.
    ID3D12Resource* hud = nullptr;
    D3D12_RESOURCE_STATES hudState = D3D12_RESOURCE_STATE_COMMON;
    bool linearBlend = false, alphaSquared = false;
    // The left eye is put behind the HUD in `screen`.
    bool eyeBehind = false;
    // The queue the eyes are drawn on, where that is not the one the swap chain presents on.
    ID3D12CommandQueue* drawnOn = nullptr;
};

// PublisherD3D11 for a game on Direct3D 12: its passes run on Direct3D 11 on the game's own device and queue.
class PublisherD3D12 {
public:
    // `view` outlives this. `queue` is the one the swap chain presents on. One thread makes it, calls the others and
    // lets it go. Throws std::runtime_error naming what Direct3D refused.
    PublisherD3D12(ID3D12Device* device, ID3D12CommandQueue* queue, const ViewReader& view);
    ~PublisherD3D12();
    PublisherD3D12(const PublisherD3D12&) = delete;
    PublisherD3D12& operator=(const PublisherD3D12&) = delete;

    bool On(ID3D12Device* device, ID3D12CommandQueue* queue) const { return bridge_.Is(device, queue); }

    // PublisherD3D11::Show. All that draws the pictures has been submitted. Throws std::runtime_error.
    bool Show(const Drawn12& drawn);
    // After a Present: makes `next`, the back buffer the game draws into now and which is in the PRESENT state,
    // nothing, for a HUD to be drawn over, as PresenterD3D12::Clear. Throws std::runtime_error.
    void Clear(ID3D12Resource* next, ID3D12CommandQueue* queue);
    // After a Show of `eyes`, or in place of one: they are to be known for eyes that nothing was drawn into, as
    // PresenterD3D12::ClearEyes. Throws std::runtime_error.
    void ClearEyes(ID3D12Resource* eyes, D3D12_RESOURCE_STATES state, ID3D12CommandQueue* drawnOn = nullptr);

private:
    class Progress12;

    stereo::Bridge12 bridge_{"VR on Direct3D 12"};
    stereo::Bridge12::Shared eyes_[2], magnified_, screen_;
    Progress12* progress_ = nullptr;  // publisher_'s
    std::optional<PublisherD3D11> publisher_;
};

}  // namespace uht::vr
