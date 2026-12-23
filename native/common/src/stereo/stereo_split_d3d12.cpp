// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_split_d3d12.h"

#include <MinHook.h>

#include <stdexcept>

namespace uht::stereo {
namespace {

using Microsoft::WRL::ComPtr;

// ID3D12GraphicsCommandList::ResourceBarrier.
constexpr int kBarrierSlot = 26;
// Frames an engine may have on their way from the thread that draws them to Present.
constexpr int kOnTheirWay = 3;

// Streamline's wrappers answer this interface id with the object they wrap. The queue under them is
// handed the lists under them, so those are the ones to know a list by.
constexpr GUID kStreamlineBase = {0xADEC44E2, 0x61F0, 0x45C3, {0xAD, 0x9F, 0x1B, 0x37, 0x37, 0x92, 0x84, 0xFF}};

using BarrierFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, const D3D12_RESOURCE_BARRIER*);
BarrierFn g_barrier = nullptr;
std::atomic<SplitD3D12*> g_split{nullptr};

}  // namespace

SplitD3D12::SplitD3D12(PresenterD3D12& presenter) : presenter_(presenter) {
    if (g_split.exchange(this)) throw std::logic_error("a second SplitD3D12");
}

SplitD3D12::~SplitD3D12() {
    Unhook();
    if (barrier_) MH_RemoveHook(barrier_);
    g_split.store(nullptr, std::memory_order_release);
}

void SplitD3D12::Watch(ID3D12Resource* eyes) {
    const std::lock_guard<std::mutex> hold(lock_);
    coming_ = eyes;
    unwatch_ = false;
    ready_.store(false, std::memory_order_release);
}

void SplitD3D12::Unwatch() {
    const std::lock_guard<std::mutex> hold(lock_);
    coming_.Reset();
    unwatch_ = true;
    ready_.store(false, std::memory_order_release);
}

void SplitD3D12::Drew(int slot) {
    slot_.store(slot, std::memory_order_relaxed);
    drew_.fetch_add(1, std::memory_order_release);
}

void STDMETHODCALLTYPE SplitD3D12::OnBarrier(ID3D12GraphicsCommandList* list, UINT count, const D3D12_RESOURCE_BARRIER* barriers) {
    g_barrier(list, count, barriers);
    SplitD3D12* const s = g_split.load(std::memory_order_acquire);
    ID3D12Resource* const eyes = s ? s->watched_.load(std::memory_order_acquire) : nullptr;
    if (!eyes) return;
    for (UINT i = 0; i < count; ++i) {
        const D3D12_RESOURCE_BARRIER& b = barriers[i];
        if (b.Type != D3D12_RESOURCE_BARRIER_TYPE_TRANSITION || b.Transition.pResource != eyes || b.Flags & D3D12_RESOURCE_BARRIER_FLAG_BEGIN_ONLY) continue;
        const std::lock_guard<std::mutex> hold(s->lock_);
        s->recorded_[list] = b.Transition.StateAfter;
    }
}

void SplitD3D12::Submitted(UINT count, ID3D12CommandList* const* lists) {
    if (!watched_.load(std::memory_order_acquire)) return;
    const std::lock_guard<std::mutex> hold(lock_);
    if (recorded_.empty()) return;
    for (UINT i = 0; i < count; ++i) {
        const auto found = recorded_.find(lists[i]);
        if (found == recorded_.end()) continue;
        state_ = found->second;
        recorded_.erase(found);
    }
}

void SplitD3D12::Hook(ID3D12Device* device) {
    if (hooked_) return;
    if (!barrier_) {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) ||
            FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list))))
            throw std::runtime_error("3D on Direct3D 12: a command list could not be made");
        list->Close();
        ComPtr<IUnknown> base;
        IUnknown* const under = SUCCEEDED(list->QueryInterface(kStreamlineBase, reinterpret_cast<void**>(base.GetAddressOf()))) && base ? base.Get() : list.Get();
        void* const target = (*reinterpret_cast<void***>(under))[kBarrierSlot];
        if (MH_CreateHook(target, reinterpret_cast<void*>(&OnBarrier), reinterpret_cast<void**>(&g_barrier)) != MH_OK)
            throw std::runtime_error("3D on Direct3D 12: ResourceBarrier could not be hooked");
        barrier_ = target;
    }
    if (MH_EnableHook(barrier_) != MH_OK) throw std::runtime_error("3D on Direct3D 12: the hook on ResourceBarrier could not be put in");
    hooked_ = true;
}

void SplitD3D12::Unhook() {
    if (!hooked_) return;
    MH_DisableHook(barrier_);
    hooked_ = false;
}

std::optional<Pictures12> SplitD3D12::Presenting(ID3D12Device* device) {
    ComPtr<ID3D12Resource> coming;
    {
        const std::lock_guard<std::mutex> hold(lock_);
        coming = std::move(coming_);
        if (unwatch_) leaving_ = kOnTheirWay + 1;
        unwatch_ = false;
        if (coming) {
            leaving_ = 0;
            unnamed_ = 0;
            eyes_ = coming;
            recorded_.clear();
            state_.reset();
            watched_.store(eyes_.Get(), std::memory_order_release);
        }
    }
    if (coming) Hook(device);
    const unsigned drew = drew_.load(std::memory_order_acquire);
    idle_ = drew == seen_ ? idle_ + 1 : 0;
    seen_ = drew;
    if (leaving_ > 0 && --leaving_ == 0) {
        watched_.store(nullptr, std::memory_order_release);
        eyes_.Reset();
        Unhook();
    }
    // Drawn into for the first time since it was handed over: before that nothing is known of it.
    if (!eyes_ || coming || idle_ > kOnTheirWay) return std::nullopt;
    Pictures12 frame;
    {
        const std::lock_guard<std::mutex> hold(lock_);
        // The engine names it to make it a render target, and where it says nothing it was one all along.
        if (!state_ && ++unnamed_ > kOnTheirWay) state_ = D3D12_RESOURCE_STATE_RENDER_TARGET;
        if (!state_) return std::nullopt;
        frame.eyesState = *state_;
    }
    frame.eyes = eyes_.Get();
    frame.clearEyes = true;
    frame.slot = slot_.load(std::memory_order_relaxed);
    return frame;
}

void SplitD3D12::Presented(ID3D12Resource* next) {
    if (!eyes_ || !presenter_.Clear(next)) return;
    const std::lock_guard<std::mutex> hold(lock_);
    if (!coming_ && !unwatch_ && leaving_ == 0) ready_.store(true, std::memory_order_release);
}

}  // namespace uht::stereo
