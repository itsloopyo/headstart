// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "vr_publisher_d3d12.h"

#include "stereo/stereo_shader.h"

#include <algorithm>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

namespace uht::vr {

using Microsoft::WRL::ComPtr;

namespace {

void Check(HRESULT hr, const char* what) {
    if (SUCCEEDED(hr)) return;
    char code[16];
    std::snprintf(code, sizeof code, "0x%08lX", static_cast<unsigned long>(hr));
    throw std::runtime_error(std::string("VR on Direct3D 12: ") + what + " failed with " + code);
}

}  // namespace

class PublisherD3D12::Progress12 : public Progress {
public:
    Progress12(ID3D12Device* device, stereo::Bridge12& bridge) : bridge_(bridge) {
        Check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)), "CreateFence");
    }
    void Take(ID3D11Resource* const (&wrapped)[4], UINT count) {
        std::copy(std::begin(wrapped), std::end(wrapped), wrapped_);
        count_ = count;
        bridge_.On12()->AcquireWrappedResources(wrapped_, count_);
    }
    // What was taken is Direct3D 12's again, and the queue has all that Direct3D 11 was handed.
    void GiveBack() {
        if (!count_) return;
        bridge_.On12()->ReleaseWrappedResources(wrapped_, std::exchange(count_, 0u));
        bridge_.Context11()->Flush();
    }
    void After(std::uint64_t ticket, HANDLE event) override {
        GiveBack();
        Check(bridge_.Queue()->Signal(fence_.Get(), ticket), "Signal");
        Check(fence_->SetEventOnCompletion(ticket, event), "SetEventOnCompletion");
    }
    std::uint64_t Reached() const override { return fence_->GetCompletedValue(); }

private:
    stereo::Bridge12& bridge_;
    ComPtr<ID3D12Fence> fence_;
    ID3D11Resource* wrapped_[4]{};
    UINT count_ = 0;
};

PublisherD3D12::PublisherD3D12(ID3D12Device* device, ID3D12CommandQueue* queue, const ViewReader& view) {
    bridge_.Make(device, queue);
    auto progress = std::make_unique<Progress12>(device, bridge_);
    progress_ = progress.get();
    publisher_.emplace(bridge_.Device11(), view, std::move(progress));
}

PublisherD3D12::~PublisherD3D12() {
    publisher_.reset();
    bridge_.LetGo({&eyes_[0], &eyes_[1], &magnified_, &screen_});
}

bool PublisherD3D12::Show(const Drawn12& drawn) {
    const stereo::Bridge12::Recording recording;
    ID3D12CommandQueue* const presents = bridge_.Queue();
    ID3D12CommandQueue* const drawnOn = drawn.id && drawn.drawnOn ? drawn.drawnOn : presents;
    const int pictures = !drawn.id ? 0 : drawn.together ? 1 : 2;
    bridge_.Match(screen_, drawn.screen, true);
    for (int i = 0; i < pictures; ++i) bridge_.Match(eyes_[i], drawn.eyes[i], true);
    ID3D12Resource* const magnified = drawn.id ? drawn.magnified : nullptr;
    if (magnified) bridge_.Match(magnified_, magnified, true);
    stereo::Bridge12::Submission* s = &bridge_.Open();
    if (drawn.hud) {
        bridge_.Copy(drawn.hud, drawn.hudState, screen_.texture.Get(), D3D12_RESOURCE_STATE_COMMON);
        s->holds[3] = drawn.hud;
    } else {
        bridge_.Copy(drawn.screen, drawn.screenState, screen_.texture.Get(), D3D12_RESOURCE_STATE_COMMON);
    }
    if (drawnOn != presents) {
        bridge_.Submit(*s, presents);
        s = &bridge_.Open();
    }
    for (int i = 0; i < pictures; ++i) bridge_.Copy(drawn.eyes[i], drawn.eyesState, eyes_[i].texture.Get(), D3D12_RESOURCE_STATE_COMMON);
    if (magnified) {
        bridge_.Copy(magnified, drawn.magnifiedState, magnified_.texture.Get(), D3D12_RESOURCE_STATE_COMMON);
        s->holds[2] = magnified;
    }
    // Not the screen: a back buffer of ours held would keep the game from resizing its swap chain.
    for (int i = 0; i < pictures; ++i) s->holds[i] = drawn.eyes[i];
    bridge_.Submit(*s, drawnOn);
    bridge_.Follow(presents);

    Drawn to;
    to.id = drawn.id;
    to.hudId = drawn.hudId;
    to.together = drawn.together;
    to.upsideDown = drawn.upsideDown;
    to.screen = screen_.wrapped.Get();
    to.linearBlend = drawn.linearBlend;
    to.alphaSquared = drawn.alphaSquared;
    to.eyeBehind = drawn.eyeBehind;
    std::ranges::copy(drawn.inside, to.inside);
    ID3D11Resource* wrapped[4] = {screen_.wrapped.Get()};
    for (int i = 0; i < pictures; ++i) wrapped[1 + i] = to.eyes[i] = eyes_[i].wrapped.Get();
    for (int eye = 0; eye < 2; ++eye) {
        to.fov[eye] = drawn.fov[eye];
        to.marks[eye] = drawn.marks[eye];
        to.glass[eye] = drawn.glass[eye];
    }
    UINT count = 1 + static_cast<UINT>(pictures);
    if (magnified) wrapped[count++] = to.magnified = magnified_.wrapped.Get();
    progress_->Take(wrapped, count);
    const bool shown = publisher_->Show(to);
    progress_->GiveBack();
    if (drawn.eyeBehind) {
        stereo::Bridge12::Submission& back = bridge_.Open();
        bridge_.Copy(screen_.texture.Get(), D3D12_RESOURCE_STATE_COMMON, drawn.screen, drawn.screenState);
        bridge_.Submit(back, presents);
    }
    return shown;
}

void PublisherD3D12::Clear(ID3D12Resource* next, ID3D12CommandQueue* queue) {
    const stereo::Bridge12::Recording recording;
    stereo::Bridge12::Submission& s = bridge_.Open();
    bridge_.Fill(next, D3D12_RESOURCE_STATE_PRESENT, {0, 0, 0, 0});
    bridge_.Submit(s, queue);
}

void PublisherD3D12::ClearEyes(ID3D12Resource* eyes, D3D12_RESOURCE_STATES state, ID3D12CommandQueue* drawnOn) {
    const stereo::Bridge12::Recording recording;
    stereo::Bridge12::Submission& s = bridge_.Open();
    bridge_.Fill(eyes, state, stereo::kEyesCleared);
    s.holds[0] = eyes;
    bridge_.Submit(s, drawnOn ? drawnOn : bridge_.Queue());
}

}  // namespace uht::vr
