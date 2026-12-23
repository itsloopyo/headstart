// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_d3d12.h"

#include "stereo_shader.h"

#include <cstdio>
#include <stdexcept>
#include <string>
#include <utility>

namespace uht::stereo {
namespace {

using Microsoft::WRL::ComPtr;

// The queue stands still when a frame of ours is not drawn by then. A GPU that has hung is taken from
// the game by Windows, which ends the wait too: past this one it may still go on, and read what is ours.
constexpr DWORD kGpuWaitMs = 3000;

constexpr char kStoodStill[] = "3D on Direct3D 12: the GPU did not finish a frame in 3 s";

void Check(HRESULT hr, const char* what) {
    if (SUCCEEDED(hr)) return;
    char code[16];
    std::snprintf(code, sizeof code, "0x%08lX", static_cast<unsigned long>(hr));
    throw std::runtime_error(std::string("3D on Direct3D 12: ") + what + " failed with " + code);
}

constexpr float kEyesCleared[4] = {kNoScene[0], kNoScene[1], kNoScene[2], 0};

thread_local bool t_records = false;
struct Recording {
    Recording() { t_records = true; }
    ~Recording() { t_records = false; }
};

void Move(ID3D12GraphicsCommandList* list, ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
    if (from == to) return;
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition = {r, 0, from, to};
    list->ResourceBarrier(1, &barrier);
}

ComPtr<ID3D12Resource> Texture(ID3D12Device* device, UINT64 width, UINT height, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags, const char* what) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Flags = flags;
    ComPtr<ID3D12Resource> texture;
    Check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&texture)), what);
    return texture;
}

}  // namespace

ComPtr<ID3D12Resource> MakeEyes(ID3D12Device* device, UINT width, UINT height, DXGI_FORMAT format) {
    return Texture(device, width, height, format, D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS, "CreateCommittedResource (the eyes)");
}

PresenterD3D12::~PresenterD3D12() { Release(); }

bool PresenterD3D12::Records() { return t_records; }

void PresenterD3D12::Drew(const Pictures12& frame) {
    const std::lock_guard<std::mutex> hold(lock_);
    // More than may be on their way: the game has stopped presenting.
    if (queued_.size() >= PresenterD3D11::kSlots) {
        queued_.pop_front();
        stopped_ = true;
    }
    queued_.push_back({frame.eyes, frame.hud, frame});
}

std::optional<PresenterD3D12::Queued> PresenterD3D12::Next() {
    const std::lock_guard<std::mutex> hold(lock_);
    if (queued_.empty()) return std::nullopt;
    // Each frame would be shown with the plan of one some frames older from here on.
    if (std::exchange(stopped_, false)) {
        while (queued_.size() > ahead_ + 1) queued_.pop_front();
    }
    ahead_ = queued_.size() - 1;
    Queued q = std::move(queued_.front());
    queued_.pop_front();
    if (!q.eyes) return std::nullopt;
    return q;
}

bool PresenterD3D12::Present(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark) {
    const std::optional<Queued> next = Next();
    return Present(device, queue, screen, mark, next ? std::optional(next->frame) : std::nullopt);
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
    if (!device_ || !presenter_.Failure().empty()) return false;
    try {
        const Recording recording;
        Submission& s = Open();
        overBehind_ = std::exchange(behindDrawn_, false) && Fits(behind_, next) ? next : nullptr;
        if (overBehind_) Copy(behind_.texture.Get(), D3D12_RESOURCE_STATE_COMMON, next, D3D12_RESOURCE_STATE_PRESENT);
        else Fill(next, D3D12_RESOURCE_STATE_PRESENT, {0, 0, 0, 0});
        Submit(s, drawnOn ? drawnOn : queue_.Get());
        return true;
    } catch (const std::exception& e) {
        presenter_.Fail(e.what());
        return false;
    }
}

void PresenterD3D12::ClearEyes(ID3D12Resource* eyes, D3D12_RESOURCE_STATES state, ID3D12CommandQueue* drawnOn) {
    if (!device_ || !presenter_.Failure().empty()) return;
    try {
        const Recording recording;
        Submission& s = Open();
        Fill(eyes, state, kEyesCleared);
        s.eyes = eyes;
        Submit(s, drawnOn);
    } catch (const std::exception& e) {
        presenter_.Fail(e.what());
    }
}

bool PresenterD3D12::Show(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark,
                          const std::optional<Pictures12>& frame) {
    const Recording recording;
    Use(device, queue);
    Check(Follow(queue), "Wait (the swap chain's queue)");
    Match(screen_, screen);
    ID3D12Resource* const drawnInto = frame && frame->hud ? frame->hud : screen;
    // A back buffer made since then starts at nothing.
    const bool over = std::exchange(overBehind_, nullptr) == drawnInto && frame && Fits(behind_, drawnInto);
    const bool behind = frame && frame->clearEyes && !frame->wipes;
    if (behind) Match(behind_, drawnInto);
    if (frame) Match(eyes_, frame->eyes);
    if (frame && frame->hud) Match(hud_, frame->hud);
    ID3D12CommandQueue* const drawnOn = frame && frame->drawnOn ? frame->drawnOn : queue;
    Submission* s = &Open();
    Copy(screen, D3D12_RESOURCE_STATE_PRESENT, screen_.texture.Get(), D3D12_RESOURCE_STATE_COMMON);
    if (drawnOn != queue) {
        Submit(*s, queue);
        s = &Open();
    }
    if (frame) {
        // Taken and cleared on any other queue, the engine's next frame could be in the eyes already.
        Copy(frame->eyes, frame->eyesState, eyes_.texture.Get(), D3D12_RESOURCE_STATE_COMMON);
        if (frame->clearEyes) Fill(frame->eyes, frame->eyesState, kEyesCleared);
        s->eyes = frame->eyes;
    }
    if (frame && frame->hud) {
        Copy(frame->hud, frame->hudState, hud_.texture.Get(), D3D12_RESOURCE_STATE_COMMON);
        s->hud = frame->hud;
    }
    Submit(*s, drawnOn);
    Check(Follow(queue), "Wait (the swap chain's queue)");
    ID3D11Resource* wrapped[4] = {screen_.wrapped.Get()};
    UINT count = 1;
    if (frame) wrapped[count++] = eyes_.wrapped.Get();
    if (frame && frame->hud) wrapped[count++] = hud_.wrapped.Get();
    if (over || behind) wrapped[count++] = behind_.wrapped.Get();
    on12_->AcquireWrappedResources(wrapped, count);
    if (frame)
        presenter_.TookAll(d3d11_.Get(), context_.Get(), eyes_.wrapped.Get(), frame->hud ? hud_.wrapped.Get() : screen_.wrapped.Get(), frame->slot,
                           frame->eyesUpsideDown, over ? behind_.wrapped.Get() : nullptr, frame->clearEyes, frame->wipes);
    const bool drew = presenter_.Present(d3d11_.Get(), context_.Get(), screen_.wrapped.Get(), mark);
    behindDrawn_ = behind && presenter_.DrawBehind(behind_.wrapped.Get());
    on12_->ReleaseWrappedResources(wrapped, count);
    // It is this that puts Direct3D 11's work on the queue, before the copy to the screen.
    context_->Flush();
    if (drew) {
        s = &Open();
        Copy(screen_.texture.Get(), D3D12_RESOURCE_STATE_COMMON, screen, D3D12_RESOURCE_STATE_PRESENT);
        Submit(*s, queue);
    }
    return drew;
}

void PresenterD3D12::Use(ID3D12Device* device, ID3D12CommandQueue* queue) {
    if (device_.Get() == device && queue_.Get() == queue) return;
    Release();
    const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    IUnknown* const queues[1] = {queue};
    Check(D3D11On12CreateDevice(device, 0, &level, 1, queues, 1, 0, &d3d11_, &context_, nullptr), "D3D11On12CreateDevice");
    Check(d3d11_.As(&on12_), "ID3D11On12Device");
    for (Submission& s : submissions_)
        Check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s.allocator)), "CreateCommandAllocator");
    Check(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, submissions_[0].allocator.Get(), nullptr, IID_PPV_ARGS(&list_)), "CreateCommandList");
    Check(list_->Close(), "Close (a new command list)");
    Check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)), "CreateFence");
    const D3D12_DESCRIPTOR_HEAP_DESC targets{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    Check(device->CreateDescriptorHeap(&targets, IID_PPV_ARGS(&targets_)), "CreateDescriptorHeap");
    passed_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!passed_) throw std::runtime_error("3D on Direct3D 12: CreateEvent failed");
    device_ = device;
    queue_ = queue;
    last_ = queue;
}

bool PresenterD3D12::Fits(const Shared& s, ID3D12Resource* other) {
    const D3D12_RESOURCE_DESC desc = other->GetDesc();
    return s.texture && s.desc.Width == desc.Width && s.desc.Height == desc.Height && s.desc.Format == desc.Format;
}

// A texture of ours to copy `from` into, of its size and format.
void PresenterD3D12::Match(Shared& s, ID3D12Resource* from) {
    const D3D12_RESOURCE_DESC desc = from->GetDesc();
    if (desc.SampleDesc.Count > 1) throw std::runtime_error("3D on Direct3D 12: a picture of the game's is multisampled");
    if (Fits(s, from)) return;
    if (s.texture) {
        // The GPU may still be reading the old one, and Direct3D 11 keeps what it wrapped until its next flush.
        context_->ClearState();
        context_->Flush();
        Check(queue_->Signal(fence_.Get(), ++signalled_), "Signal");
        if (!Reached(signalled_)) throw std::runtime_error(kStoodStill);
        s = {};
    }
    s.texture = Texture(device_.Get(), desc.Width, desc.Height, desc.Format, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, "CreateCommittedResource (a layer)");
    const D3D11_RESOURCE_FLAGS flags{D3D11_BIND_RENDER_TARGET, 0, 0, 0};
    Check(on12_->CreateWrappedResource(s.texture.Get(), &flags, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COMMON, IID_PPV_ARGS(&s.wrapped)),
          "CreateWrappedResource");
    s.desc = desc;
}

PresenterD3D12::Submission& PresenterD3D12::Open() {
    Submission& s = submissions_[next_];
    next_ = (next_ + 1) % kSubmissions;
    if (!Reached(s.done)) throw std::runtime_error(kStoodStill);
    s.eyes.Reset();
    s.hud.Reset();
    Check(s.allocator->Reset(), "Reset (a command allocator)");
    Check(list_->Reset(s.allocator.Get(), nullptr), "Reset (a command list)");
    return s;
}

void PresenterD3D12::Copy(ID3D12Resource* from, D3D12_RESOURCE_STATES fromState, ID3D12Resource* to, D3D12_RESOURCE_STATES toState) {
    // A state that takes copies already (one of several readable ones at once) is left as it is.
    const D3D12_RESOURCE_STATES source = fromState & D3D12_RESOURCE_STATE_COPY_SOURCE ? fromState : D3D12_RESOURCE_STATE_COPY_SOURCE;
    Move(list_.Get(), from, fromState, source);
    Move(list_.Get(), to, toState, D3D12_RESOURCE_STATE_COPY_DEST);
    const D3D12_TEXTURE_COPY_LOCATION source0{from, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
    const D3D12_TEXTURE_COPY_LOCATION dest0{to, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
    list_->CopyTextureRegion(&dest0, 0, 0, 0, &source0, nullptr);
    Move(list_.Get(), to, D3D12_RESOURCE_STATE_COPY_DEST, toState);
    Move(list_.Get(), from, source, fromState);
}

void PresenterD3D12::Fill(ID3D12Resource* r, D3D12_RESOURCE_STATES state, const float (&colour)[4]) {
    D3D12_RENDER_TARGET_VIEW_DESC view{};
    view.Format = RawFormat(r->GetDesc().Format);
    view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    // The list takes the view in as it is recorded, so the one place for it serves every clear.
    const D3D12_CPU_DESCRIPTOR_HANDLE at = targets_->GetCPUDescriptorHandleForHeapStart();
    device_->CreateRenderTargetView(r, &view, at);
    Move(list_.Get(), r, state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    list_->ClearRenderTargetView(at, colour, 0, nullptr);
    Move(list_.Get(), r, D3D12_RESOURCE_STATE_RENDER_TARGET, state);
}

void PresenterD3D12::Submit(Submission& s, ID3D12CommandQueue* on) {
    Check(list_->Close(), "Close (a command list)");
    Check(Follow(on), "Wait (the game's queue)");
    ID3D12CommandList* const lists[1] = {list_.Get()};
    on->ExecuteCommandLists(1, lists);
    Check(on->Signal(fence_.Get(), ++signalled_), "Signal");
    s.done = signalled_;
}

HRESULT PresenterD3D12::Follow(ID3D12CommandQueue* on) {
    if (on == last_.Get()) return S_OK;
    HRESULT hr = last_->Signal(fence_.Get(), ++signalled_);
    if (SUCCEEDED(hr)) hr = on->Wait(fence_.Get(), signalled_);
    if (SUCCEEDED(hr)) last_ = on;
    return hr;
}

bool PresenterD3D12::Reached(UINT64 value) {
    const ULONGLONG until = GetTickCount64() + (stuck_ ? 0 : kGpuWaitMs);
    // The event may have been set for an earlier value, by a wait that was given up.
    while (fence_->GetCompletedValue() < value) {
        const ULONGLONG now = GetTickCount64();
        if (now >= until || FAILED(fence_->SetEventOnCompletion(value, passed_))) {
            stuck_ = true;
            return false;
        }
        WaitForSingleObject(passed_, static_cast<DWORD>(until - now));
    }
    return true;
}

void PresenterD3D12::Release() {
    if (!device_ && !d3d11_) return;
    presenter_.LetGo();
    bool idle = true;
    if (device_) {
        context_->ClearState();
        context_->Flush();
        idle = SUCCEEDED(Follow(queue_.Get())) && SUCCEEDED(queue_->Signal(fence_.Get(), ++signalled_)) ? Reached(signalled_)
                                                                                                        : FAILED(device_->GetDeviceRemovedReason());
    }
    if (!idle) {
        // The GPU will read these when it goes on, and Direct3D 11's device cannot be let go of before that
        // without waiting for as long as it takes. So they are left to the process.
        for (Shared* const s : {&eyes_, &hud_, &screen_, &behind_}) s->texture.Detach(), s->wrapped.Detach();
        for (Submission& s : submissions_) s.allocator.Detach(), s.eyes.Detach(), s.hud.Detach();
        list_.Detach(), targets_.Detach(), fence_.Detach(), on12_.Detach(), context_.Detach(), d3d11_.Detach(), last_.Detach(), queue_.Detach(), device_.Detach();
        passed_ = nullptr;
    }
    eyes_ = {}, hud_ = {}, screen_ = {}, behind_ = {};
    behindDrawn_ = false;
    overBehind_ = nullptr;
    if (context_) context_->Flush();
    for (Submission& s : submissions_) s = {};
    list_.Reset(), targets_.Reset(), fence_.Reset(), on12_.Reset(), context_.Reset(), d3d11_.Reset(), last_.Reset(), queue_.Reset(), device_.Reset();
    if (passed_) CloseHandle(passed_);
    passed_ = nullptr;
    signalled_ = 0;
    stuck_ = false;
}

}  // namespace uht::stereo
