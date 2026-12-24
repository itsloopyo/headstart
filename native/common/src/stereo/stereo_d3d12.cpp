// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_d3d12.h"

#include "stereo_shader.h"

#include <stdexcept>
#include <utility>

namespace uht::stereo {
namespace {

using Microsoft::WRL::ComPtr;

constexpr float kEyesCleared[4] = {kNoScene[0], kNoScene[1], kNoScene[2], 0};

}  // namespace

ComPtr<ID3D12Resource> MakeEyes(ID3D12Device* device, UINT width, UINT height, DXGI_FORMAT format) {
    return MakeTexture12(device, width, height, format, D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS, "CreateCommittedResource (the eyes)");
}

PresenterD3D12::~PresenterD3D12() { Release(); }

void PresenterD3D12::Drew(const Pictures12& frame) {
    const std::lock_guard<std::mutex> hold(lock_);
    drawn_ = Drawn{frame.eyes, frame.hud, frame};
}

bool PresenterD3D12::Present(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark) {
    std::optional<Drawn> drawn;
    {
        const std::lock_guard<std::mutex> hold(lock_);
        drawn = std::exchange(drawn_, std::nullopt);
    }
    return Present(device, queue, screen, mark, drawn && drawn->eyes ? std::optional(drawn->frame) : std::nullopt);
}

bool PresenterD3D12::Present(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark,
                             const std::optional<Pictures12>& frame) {
    // Switched off, the frames on their way are still in two pictures and are packed as they were planned.
    if (!presenter_.Failure().empty() || (!frame && !presenter_.Wanted())) {
        Release();
        return false;
    }
    try {
        return Show(device, queue, screen, mark, frame);
    } catch (const std::exception& e) {
        presenter_.Fail(e.what());
        return false;
    }
}

bool PresenterD3D12::Clear(ID3D12Resource* next, ID3D12CommandQueue* drawnOn) {
    if (!bridge_.Made() || !presenter_.Failure().empty()) return false;
    try {
        const Bridge12::Recording recording;
        Bridge12::Submission& s = bridge_.Open();
        overBehind_ = std::exchange(behindDrawn_, false) && Bridge12::Fits(behind_, next) ? next : nullptr;
        if (overBehind_) bridge_.Copy(behind_.texture.Get(), D3D12_RESOURCE_STATE_COMMON, next, D3D12_RESOURCE_STATE_PRESENT);
        else bridge_.Fill(next, D3D12_RESOURCE_STATE_PRESENT, {0, 0, 0, 0});
        bridge_.Submit(s, drawnOn ? drawnOn : bridge_.Queue());
        return true;
    } catch (const std::exception& e) {
        presenter_.Fail(e.what());
        return false;
    }
}

void PresenterD3D12::ClearEyes(ID3D12Resource* eyes, D3D12_RESOURCE_STATES state, ID3D12CommandQueue* drawnOn) {
    if (!bridge_.Made() || !presenter_.Failure().empty()) return;
    try {
        const Bridge12::Recording recording;
        Bridge12::Submission& s = bridge_.Open();
        bridge_.Fill(eyes, state, kEyesCleared);
        s.holds[0] = eyes;
        bridge_.Submit(s, drawnOn);
    } catch (const std::exception& e) {
        presenter_.Fail(e.what());
    }
}

bool PresenterD3D12::Show(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark,
                          const std::optional<Pictures12>& frame) {
    const Bridge12::Recording recording;
    Use(device, queue);
    bridge_.Follow(queue);
    bridge_.Match(screen_, screen);
    ID3D12Resource* const drawnInto = frame && frame->hud ? frame->hud : screen;
    // A back buffer made since then starts at nothing.
    const bool over = std::exchange(overBehind_, nullptr) == drawnInto && frame && Bridge12::Fits(behind_, drawnInto);
    const bool behind = frame && frame->clearEyes && !frame->wipes;
    if (behind) bridge_.Match(behind_, drawnInto);
    if (frame) bridge_.Match(eyes_, frame->eyes);
    if (frame && frame->hud) bridge_.Match(hud_, frame->hud);
    ID3D12CommandQueue* const drawnOn = frame && frame->drawnOn ? frame->drawnOn : queue;
    Bridge12::Submission* s = &bridge_.Open();
    bridge_.Copy(screen, D3D12_RESOURCE_STATE_PRESENT, screen_.texture.Get(), D3D12_RESOURCE_STATE_COMMON);
    if (drawnOn != queue) {
        bridge_.Submit(*s, queue);
        s = &bridge_.Open();
    }
    if (frame) {
        // Taken and cleared on any other queue, the engine's next frame could be in the eyes already.
        bridge_.Copy(frame->eyes, frame->eyesState, eyes_.texture.Get(), D3D12_RESOURCE_STATE_COMMON);
        if (frame->clearEyes) bridge_.Fill(frame->eyes, frame->eyesState, kEyesCleared);
        s->holds[0] = frame->eyes;
    }
    if (frame && frame->hud) {
        bridge_.Copy(frame->hud, frame->hudState, hud_.texture.Get(), D3D12_RESOURCE_STATE_COMMON);
        s->holds[1] = frame->hud;
    }
    bridge_.Submit(*s, drawnOn);
    bridge_.Follow(queue);
    ID3D11Resource* wrapped[4] = {screen_.wrapped.Get()};
    UINT count = 1;
    if (frame) wrapped[count++] = eyes_.wrapped.Get();
    if (frame && frame->hud) wrapped[count++] = hud_.wrapped.Get();
    if (over || behind) wrapped[count++] = behind_.wrapped.Get();
    bridge_.On12()->AcquireWrappedResources(wrapped, count);
    if (frame)
        presenter_.TookAll(bridge_.Device11(), bridge_.Context11(), eyes_.wrapped.Get(), frame->hud ? hud_.wrapped.Get() : screen_.wrapped.Get(), frame->slot,
                           frame->eyesUpsideDown, over ? behind_.wrapped.Get() : nullptr, frame->clearEyes, frame->wipes);
    const bool drew = presenter_.Present(bridge_.Device11(), bridge_.Context11(), screen_.wrapped.Get(), mark);
    behindDrawn_ = behind && presenter_.DrawBehind(behind_.wrapped.Get());
    bridge_.On12()->ReleaseWrappedResources(wrapped, count);
    // It is this that puts Direct3D 11's work on the queue, before the copy to the screen.
    bridge_.Context11()->Flush();
    if (drew) {
        s = &bridge_.Open();
        bridge_.Copy(screen_.texture.Get(), D3D12_RESOURCE_STATE_COMMON, screen, D3D12_RESOURCE_STATE_PRESENT);
        bridge_.Submit(*s, queue);
    }
    return drew;
}

void PresenterD3D12::Use(ID3D12Device* device, ID3D12CommandQueue* queue) {
    if (bridge_.Is(device, queue)) return;
    Release();
    bridge_.Make(device, queue);
}

void PresenterD3D12::Release() {
    if (bridge_.Made()) presenter_.LetGo();
    bridge_.LetGo({&eyes_, &hud_, &screen_, &behind_});
    behindDrawn_ = false;
    overBehind_ = nullptr;
}

}  // namespace uht::stereo
