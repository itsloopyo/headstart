// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "d3d12_bridge.h"

#include "stereo_d3d11.h"

#include <cstdio>

namespace uht::stereo {
namespace {

using Microsoft::WRL::ComPtr;

// The queue stands still when a frame of ours is not drawn by then. A GPU that has hung is taken from
// the game by Windows, which ends the wait too: past this one it may still go on, and read what is ours.
constexpr DWORD kGpuWaitMs = 3000;

thread_local bool t_records = false;

[[noreturn]] void Refused(const std::string& who, const char* what, HRESULT hr) {
    char code[16];
    std::snprintf(code, sizeof code, "0x%08lX", static_cast<unsigned long>(hr));
    throw std::runtime_error(who + ": " + what + " failed with " + code);
}

void Move(ID3D12GraphicsCommandList* list, ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
    if (from == to) return;
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition = {r, 0, from, to};
    list->ResourceBarrier(1, &barrier);
}

}  // namespace

ComPtr<ID3D12Resource> MakeTexture12(ID3D12Device* device, UINT64 width, UINT height, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags, const char* what) {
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
    const HRESULT hr = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&texture));
    if (FAILED(hr)) Refused("Direct3D 12", what, hr);
    return texture;
}

Bridge12::Recording::Recording() { t_records = true; }
Bridge12::Recording::~Recording() { t_records = false; }
bool Bridge12::Records() { return t_records; }

Bridge12::~Bridge12() { LetGo({}); }

void Bridge12::Check(HRESULT hr, const char* what) const {
    if (FAILED(hr)) Refused(who_, what, hr);
}

void Bridge12::StoodStill() const { throw std::runtime_error(who_ + ": the GPU did not finish a frame in 3 s"); }

void Bridge12::Make(ID3D12Device* device, ID3D12CommandQueue* queue) {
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
    if (!passed_) throw std::runtime_error(who_ + ": CreateEvent failed");
    device_ = device;
    queue_ = queue;
    last_ = queue;
}

bool Bridge12::Fits(const Shared& s, ID3D12Resource* other) {
    const D3D12_RESOURCE_DESC desc = other->GetDesc();
    return s.texture && s.desc.Width == desc.Width && s.desc.Height == desc.Height && s.desc.Format == desc.Format;
}

void Bridge12::Match(Shared& s, ID3D12Resource* from, bool read) {
    const D3D12_RESOURCE_DESC desc = from->GetDesc();
    if (desc.SampleDesc.Count > 1) throw std::runtime_error(who_ + ": a picture of the game's is multisampled");
    if (Fits(s, from)) return;
    if (s.texture) {
        // The GPU may still be reading the old one, and Direct3D 11 keeps what it wrapped until its next flush.
        context_->ClearState();
        context_->Flush();
        Check(queue_->Signal(fence_.Get(), ++signalled_), "Signal");
        if (!Reached(signalled_)) StoodStill();
        s = {};
    }
    s.texture = MakeTexture12(device_.Get(), desc.Width, desc.Height, read ? Typeless(desc.Format) : desc.Format, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                              "CreateCommittedResource (a layer)");
    const UINT bind = D3D11_BIND_RENDER_TARGET | (read ? D3D11_BIND_SHADER_RESOURCE : 0);
    const D3D11_RESOURCE_FLAGS flags{bind, 0, 0, 0};
    Check(on12_->CreateWrappedResource(s.texture.Get(), &flags, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COMMON, IID_PPV_ARGS(&s.wrapped)),
          "CreateWrappedResource");
    s.desc = desc;
}

Bridge12::Submission& Bridge12::Open() {
    Submission& s = submissions_[next_];
    next_ = (next_ + 1) % kSubmissions;
    if (!Reached(s.done)) StoodStill();
    for (Com<ID3D12Resource>& held : s.holds) held.Reset();
    Check(s.allocator->Reset(), "Reset (a command allocator)");
    Check(list_->Reset(s.allocator.Get(), nullptr), "Reset (a command list)");
    return s;
}

void Bridge12::Copy(ID3D12Resource* from, D3D12_RESOURCE_STATES fromState, ID3D12Resource* to, D3D12_RESOURCE_STATES toState) {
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

void Bridge12::Fill(ID3D12Resource* r, D3D12_RESOURCE_STATES state, const float (&colour)[4]) {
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

void Bridge12::Submit(Submission& s, ID3D12CommandQueue* on) {
    Check(list_->Close(), "Close (a command list)");
    Follow(on);
    ID3D12CommandList* const lists[1] = {list_.Get()};
    on->ExecuteCommandLists(1, lists);
    Check(on->Signal(fence_.Get(), ++signalled_), "Signal");
    s.done = signalled_;
}

void Bridge12::Follow(ID3D12CommandQueue* on) { Check(TryFollow(on), "Wait (one queue for another)"); }

HRESULT Bridge12::TryFollow(ID3D12CommandQueue* on) {
    if (on == last_.Get()) return S_OK;
    HRESULT hr = last_->Signal(fence_.Get(), ++signalled_);
    if (SUCCEEDED(hr)) hr = on->Wait(fence_.Get(), signalled_);
    if (SUCCEEDED(hr)) last_ = on;
    return hr;
}

bool Bridge12::Reached(UINT64 value) {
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

void Bridge12::LetGo(std::initializer_list<Shared*> shared) {
    if (!device_ && !d3d11_) return;
    bool idle = true;
    if (device_) {
        context_->ClearState();
        context_->Flush();
        idle = SUCCEEDED(TryFollow(queue_.Get())) && SUCCEEDED(queue_->Signal(fence_.Get(), ++signalled_)) ? Reached(signalled_)
                                                                                                           : FAILED(device_->GetDeviceRemovedReason());
    }
    if (!idle) {
        // The GPU will read these when it goes on, and Direct3D 11's device cannot be let go of before that
        // without waiting for as long as it takes. So they are left to the process.
        for (Shared* const s : shared) s->texture.Detach(), s->wrapped.Detach();
        for (Submission& s : submissions_) {
            s.allocator.Detach();
            for (Com<ID3D12Resource>& held : s.holds) held.Detach();
        }
        list_.Detach(), targets_.Detach(), fence_.Detach(), on12_.Detach(), context_.Detach(), d3d11_.Detach(), last_.Detach(), queue_.Detach(), device_.Detach();
        passed_ = nullptr;
    }
    for (Shared* const s : shared) *s = {};
    if (context_) context_->Flush();
    for (Submission& s : submissions_) s = {};
    list_.Reset(), targets_.Reset(), fence_.Reset(), on12_.Reset(), context_.Reset(), d3d11_.Reset(), last_.Reset(), queue_.Reset(), device_.Reset();
    if (passed_) CloseHandle(passed_);
    passed_ = nullptr;
    signalled_ = 0;
    stuck_ = false;
}

}  // namespace uht::stereo
