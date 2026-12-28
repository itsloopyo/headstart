// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_split_d3d12.h"

#include <MinHook.h>
#include <cameraunlock/logging/file_log.h>

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace uht::stereo {
namespace {

namespace log = cameraunlock::logging;
using Microsoft::WRL::ComPtr;

// ID3D12GraphicsCommandList's CopyResource and ResourceBarrier.
constexpr int kCopySlot = 17;
constexpr int kBarrierSlot = 26;
// Frames an engine may have on their way from the thread that draws them to Present.
constexpr int kOnTheirWay = 3;
// The Presents looked back on for the turn the engine's own back buffers come in, which has to hold one more than there are.
constexpr std::size_t kTurns = 9;
// Presents in a row that came in the turn foretold before anything of the engine's own is written to.
constexpr int kAgreed = 3;
// Presents in a row of pictures that are not followed, at the least, before Lost says why. A game that loads may
// stand still for longer than any patience.
constexpr int kLost = 60;
constexpr const char* kGenerated =
    "3D on Direct3D 12: the game shows pictures it did not draw, as with frame generation on; turn that off in the game's settings";

// Streamline's wrappers answer this interface id with the object they wrap. The queue under them is
// handed the lists under them, so those are the ones to know a list by.
constexpr GUID kStreamlineBase = {0xADEC44E2, 0x61F0, 0x45C3, {0xAD, 0x9F, 0x1B, 0x37, 0x37, 0x92, 0x84, 0xFF}};

using BarrierFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, const D3D12_RESOURCE_BARRIER*);
using CopyFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, ID3D12Resource*, ID3D12Resource*);
BarrierFn g_barrier = nullptr;
CopyFn g_copy = nullptr;
std::atomic<SplitD3D12*> g_split{nullptr};

// Direct3D's debug layer passes a call on through the same code, under the list it wraps. No queue is seen to be
// handed that one, and what was written down for it would be taken for a later list's at its address.
thread_local bool t_passing = false;
template <class Call>
bool Outermost(const Call& call) {
    const bool outermost = !std::exchange(t_passing, true);
    call();
    if (outermost) t_passing = false;
    return outermost;
}

}  // namespace

SplitD3D12::SplitD3D12(Clears12& shows, std::chrono::milliseconds patience) : shows_(&shows), patience_(patience) {
    if (g_split.exchange(this)) throw std::logic_error("a second SplitD3D12");
}

SplitD3D12::~SplitD3D12() {
    Unhook();
    if (barrier_) MH_RemoveHook(barrier_);
    if (copy_) MH_RemoveHook(copy_);
    g_split.store(nullptr, std::memory_order_release);
}

void SplitD3D12::Watch(ID3D12Resource* eyes) {
    const std::lock_guard<std::mutex> hold(lock_);
    coming_ = eyes;
    wanted_ = true;
    unwatch_ = false;
    ready_.store(false, std::memory_order_release);
}

void SplitD3D12::Unwatch() {
    const std::lock_guard<std::mutex> hold(lock_);
    if (!std::exchange(wanted_, false)) return;
    coming_.Reset();
    unwatch_ = true;
    ready_.store(false, std::memory_order_release);
}

void SplitD3D12::WatchAlso(ID3D12Resource* also, int which) {
    const std::lock_guard<std::mutex> hold(lock_);
    also_[which].store(also, std::memory_order_release);
    for (auto& [list, did] : recorded_) did.also[which].reset();
    alsoState_[which].reset();
    alsoUnnamed_[which] = 0;
}

// As for the eyes: where the engine never names it, it has been a render target all along.
std::optional<D3D12_RESOURCE_STATES> SplitD3D12::StateOfAlso(int which) {
    const std::lock_guard<std::mutex> hold(lock_);
    if (!also_[which].load(std::memory_order_relaxed)) return std::nullopt;
    if (!alsoState_[which] && ++alsoUnnamed_[which] > kOnTheirWay) alsoState_[which] = D3D12_RESOURCE_STATE_RENDER_TARGET;
    return alsoState_[which];
}

void SplitD3D12::Drew(int slot, bool wipes) {
    slot_.store(slot, std::memory_order_relaxed);
    wipes_.store(wipes, std::memory_order_relaxed);
    drew_.fetch_add(1, std::memory_order_release);
}

void STDMETHODCALLTYPE SplitD3D12::OnBarrier(ID3D12GraphicsCommandList* list, UINT count, const D3D12_RESOURCE_BARRIER* barriers) {
    const bool outermost = Outermost([&] { g_barrier(list, count, barriers); });
    SplitD3D12* const s = outermost ? g_split.load(std::memory_order_acquire) : nullptr;
    ID3D12Resource* const eyes = s ? s->watched_.load(std::memory_order_acquire) : nullptr;
    if (!eyes || Bridge12::Records()) return;
    ID3D12Resource* const screen = s->screen_.load(std::memory_order_acquire);
    std::array<ID3D12Resource*, kAlso> others;
    std::ranges::transform(s->also_, others.begin(), [](const auto& a) { return a.load(std::memory_order_acquire); });
    const bool copies = s->copies_.load(std::memory_order_acquire);
    for (UINT i = 0; i < count; ++i) {
        const D3D12_RESOURCE_BARRIER& b = barriers[i];
        if (b.Type != D3D12_RESOURCE_BARRIER_TYPE_TRANSITION || b.Flags & D3D12_RESOURCE_BARRIER_FLAG_BEGIN_ONLY) continue;
        ID3D12Resource* const what = b.Transition.pResource;
        const D3D12_RESOURCE_STATES to = b.Transition.StateAfter;
        const auto also = what ? std::ranges::find(others, what) : others.end();
        if (what != eyes && what != screen && also == others.end() && !(copies && (to == D3D12_RESOURCE_STATE_RENDER_TARGET || to == D3D12_RESOURCE_STATE_COPY_DEST))) continue;
        const std::lock_guard<std::mutex> hold(s->lock_);
        if (what == eyes) {
            s->recorded_[list].eyes = to;
        } else if (also != others.end()) {
            s->recorded_[list].also[also - others.begin()] = to;
        } else if (what == screen) {
            s->copiedInto_ |= to == D3D12_RESOURCE_STATE_COPY_DEST;
            s->drawnInto_ |= to == D3D12_RESOURCE_STATE_RENDER_TARGET;
        } else if (const auto known = std::ranges::find(s->copied_, what, &Copied::picture); known != s->copied_.end()) {
            if (to == D3D12_RESOURCE_STATE_RENDER_TARGET) s->recorded_[list].draws = what;
            else known->copiedInto = true;
        }
    }
}

void STDMETHODCALLTYPE SplitD3D12::OnCopy(ID3D12GraphicsCommandList* list, ID3D12Resource* to, ID3D12Resource* from) {
    const bool outermost = Outermost([&] { g_copy(list, to, from); });
    SplitD3D12* const s = outermost ? g_split.load(std::memory_order_acquire) : nullptr;
    if (!s || Bridge12::Records() || to != s->screen_.load(std::memory_order_acquire)) return;
    const std::lock_guard<std::mutex> hold(s->lock_);
    s->copiedFrom_ = from;
    s->recorded_[list].copies = true;
}

void SplitD3D12::Submitted(ID3D12CommandQueue* queue, UINT count, ID3D12CommandList* const* lists) {
    if (!watched_.load(std::memory_order_acquire)) return;
    const std::lock_guard<std::mutex> hold(lock_);
    if (recorded_.empty()) return;
    for (UINT i = 0; i < count; ++i) {
        const auto found = recorded_.find(lists[i]);
        if (found == recorded_.end()) continue;
        const Recorded& did = found->second;
        if (did.eyes) {
            state_ = did.eyes;
            neverNamed_ = false;
            // An engine may move them from one state to another on its compute queue as well.
            if (eyesOn_.Get() != queue && queue->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT) eyesOn_ = queue;
        }
        for (int k = 0; k < kAlso; ++k)
            if (did.also[k]) alsoState_[k] = did.also[k];
        if (did.copies) copiedOn_ = queue;
        if (const auto drawn = std::ranges::find(copied_, did.draws, &Copied::picture); drawn != copied_.end()) drawn->drawnOn = queue;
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
        void** const calls = *reinterpret_cast<void***>(under);
        if (MH_CreateHook(calls[kCopySlot], reinterpret_cast<void*>(&OnCopy), reinterpret_cast<void**>(&g_copy)) != MH_OK)
            throw std::runtime_error("3D on Direct3D 12: CopyResource could not be hooked");
        copy_ = calls[kCopySlot];
        if (MH_CreateHook(calls[kBarrierSlot], reinterpret_cast<void*>(&OnBarrier), reinterpret_cast<void**>(&g_barrier)) != MH_OK)
            throw std::runtime_error("3D on Direct3D 12: ResourceBarrier could not be hooked");
        barrier_ = calls[kBarrierSlot];
    }
    hooked_ = true;
    // Both in one go, as MinHook stops every thread of the game for each.
    if (MH_QueueEnableHook(copy_) != MH_OK || MH_QueueEnableHook(barrier_) != MH_OK || MH_ApplyQueued() != MH_OK)
        throw std::runtime_error("3D on Direct3D 12: the hooks on CopyResource and ResourceBarrier could not be put in");
}

void SplitD3D12::Unhook() {
    if (!hooked_) return;
    MH_QueueDisableHook(barrier_);
    MH_QueueDisableHook(copy_);
    MH_ApplyQueued();
    hooked_ = false;
}

void SplitD3D12::Forget() {
    {
        const std::lock_guard<std::mutex> hold(lock_);
        recorded_.clear();
        state_.reset();
        alsoState_ = {};
        alsoUnnamed_ = {};
        copiedInto_ = drawnInto_ = false;
        copiedFrom_.Reset();
        copied_.clear();
        copiedOn_.Reset(), eyesOn_.Reset();
        copies_.store(false, std::memory_order_release);
    }
    screen_.store(nullptr, std::memory_order_release);
    turns_.clear();
    drawnOn_.Reset();
    cleared_ = foretold_ = nullptr;
    seenWhole_ = false;
    madeUp_ = overwritten_ = copiedUnder_ = false;
    unnamed_ = lost_ = agreed_ = 0;
    lostWhy_.store(nullptr, std::memory_order_release);
}

ID3D12Resource* SplitD3D12::Expected(ID3D12Resource* next) const {
    if (!seenWhole_) return nullptr;
    if (turns_.empty()) return next;
    for (std::size_t i = turns_.size() - 1; i-- > 0;) {
        if (turns_[i] == turns_.back()) return turns_[i + 1].Get();
    }
    return nullptr;
}

ID3D12Resource* SplitD3D12::Drawn(ID3D12CommandQueue* queue, ID3D12Resource* screen) {
    ComPtr<ID3D12Resource> picture;
    ComPtr<ID3D12CommandQueue> drawnOn;
    bool copiedInto = false, drawnInto = false, handedOver = false, elsewhere = false, isNew = false, overwritten = false;
    {
        const std::lock_guard<std::mutex> hold(lock_);
        picture = std::move(copiedFrom_);
        copiedInto = std::exchange(copiedInto_, false) || picture;
        drawnInto = std::exchange(drawnInto_, false);
        if (picture) {
            const auto known = std::ranges::find(copied_, picture.Get(), &Copied::picture);
            isNew = known == copied_.end();
            if (!isNew) {
                drawnOn = std::move(known->drawnOn);
                overwritten = std::exchange(known->copiedInto, false);
            } else {
                if (copied_.size() == kTurns) copied_.erase(copied_.begin());
                copied_.push_back({picture.Get(), nullptr});
                copies_.store(true, std::memory_order_release);
            }
        }
        // An engine with one queue may copy its scene into its back buffer, and then draws its HUD over that.
        handedOver = drawnOn && drawnOn != copiedOn_;
        overwritten_ = handedOver ? overwritten : copiedInto;
        elsewhere = eyesOn_ && eyesOn_.Get() != queue;
    }
    const char* why = nullptr;
    // Not watched from its start, or made anew since. The next one is, but for a game that shows them out of turn.
    const bool other = screen_.load(std::memory_order_acquire) != screen;
    if (other) {
        why = "3D on Direct3D 12: which back buffer the game shows next cannot be told";
    } else if (handedOver) {
        drawnOn_ = drawnOn;
        agreed_ = picture.Get() == foretold_ ? agreed_ + 1 : 0;
        turns_.push_back(picture);
        if (turns_.size() > kTurns) turns_.pop_front();
        if (agreed_ < kAgreed) why = madeUp_ ? kGenerated : "3D on Direct3D 12: the pictures the game draws into come in no turn";
    } else {
        turns_.clear();
        agreed_ = 0;
        // Another program's overlay may have drawn over the copy, which so says nothing of what was copied.
        if (picture && !drawnOn && drawnOn_) {
            why = kGenerated;
            madeUp_ = true;
        } else if (picture && !drawnOn && (!drawnInto || (isNew && !copiedUnder_))) {
            why = "3D on Direct3D 12: the queue the game draws its picture on is not known";
        } else if (copiedInto && !drawnInto) {
            why = "3D on Direct3D 12: the game's picture is copied to the screen in a way that is not followed";
        } else if (elsewhere) {
            why = "3D on Direct3D 12: the game's picture is drawn to the screen on another queue than its scene";
        }
    }
    seenWhole_ = !other && (handedOver || !why);
    copiedUnder_ |= picture && !isNew && !handedOver && !why;
    lost_ = why ? lost_ + 1 : 0;
    madeUp_ &= why != nullptr;
    const auto now = std::chrono::steady_clock::now();
    if (lost_ <= 1) lostSince_ = now;
    if (!why || (lost_ > kLost && now - lostSince_ >= patience_)) lostWhy_.store(why, std::memory_order_release);
    if (!seenWhole_) return nullptr;
    return handedOver ? picture.Get() : screen;
}

std::optional<Pictures12> SplitD3D12::Presenting(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen) {
    ComPtr<ID3D12Resource> coming;
    {
        const std::lock_guard<std::mutex> hold(lock_);
        coming = std::move(coming_);
        if (unwatch_) leaving_ = kOnTheirWay + 1;
        unwatch_ = false;
    }
    if (coming) {
        leaving_ = 0;
        eyes_ = coming;
        Forget();
        watched_.store(eyes_.Get(), std::memory_order_release);
        Hook(device);
    }
    const unsigned drew = drew_.load(std::memory_order_acquire);
    idle_ = drew == seen_ ? idle_ + 1 : 0;
    seen_ = drew;
    if (leaving_ > 0 && --leaving_ == 0) {
        watched_.store(nullptr, std::memory_order_release);
        eyes_.Reset();
        Unhook();
        Forget();
    }
    // Drawn into for the first time since it was handed over: before that nothing is known of it.
    if (!eyes_ || coming) return std::nullopt;
    ID3D12Resource* const drawn = Drawn(queue, screen);
    // What did not start at nothing has the frames before it under its HUD.
    if (std::exchange(cleared_, nullptr) != drawn || !drawn) {
        if (idle_ <= kOnTheirWay) Drop(queue);
        return std::nullopt;
    }
    if (idle_ > kOnTheirWay) return std::nullopt;
    Pictures12 frame;
    {
        const std::lock_guard<std::mutex> hold(lock_);
        // The engine names it to make it a render target, and where it says nothing it was one all along. Until
        // that is known a frame goes by without its scene, so it is found out once and not each time 3D goes on.
        if (!state_ && (neverNamed_ || ++unnamed_ > kOnTheirWay)) {
            state_ = D3D12_RESOURCE_STATE_RENDER_TARGET;
            if (!std::exchange(neverNamed_, true)) log::Line("3d: the engine never says what state it leaves the eyes' picture in, so it is taken to be a render target");
        }
        if (!state_) return std::nullopt;
        frame.eyesState = *state_;
    }
    frame.eyes = eyes_.Get();
    frame.clearEyes = true;
    if (!turns_.empty()) {
        frame.hud = drawn;
        frame.hudState = D3D12_RESOURCE_STATE_PRESENT;
        frame.drawnOn = drawnOn_.Get();
    }
    frame.wipes = wipes_.load(std::memory_order_relaxed) || overwritten_;
    frame.slot = slot_.load(std::memory_order_relaxed);
    return frame;
}

void SplitD3D12::Drop(ID3D12CommandQueue* queue) {
    ComPtr<ID3D12CommandQueue> on;
    D3D12_RESOURCE_STATES state{};
    {
        const std::lock_guard<std::mutex> hold(lock_);
        if (!state_) return;
        on = eyesOn_ ? eyesOn_ : drawnOn_;
        // An engine that draws into the back buffer itself does so on the queue that presents it.
        if (!on && copied_.empty()) on = queue;
        state = *state_;
    }
    if (on) shows_->ClearEyes(eyes_.Get(), state, on.Get());
}

void SplitD3D12::Presented(ID3D12Resource* next, ID3D12CommandQueue* queue) {
    if (!eyes_) return;
    screen_.store(next, std::memory_order_release);
    {
        const std::lock_guard<std::mutex> hold(lock_);
        // Whatever filled the back buffer until now was drawing over the frame before.
        copiedInto_ = drawnInto_ = false;
        copiedFrom_.Reset();
    }
    foretold_ = queue ? Expected(next) : nullptr;
    ID3D12Resource* const hud = turns_.empty() || agreed_ >= kAgreed ? foretold_ : nullptr;
    cleared_ = hud && shows_->Clear(hud, turns_.empty() ? queue : drawnOn_.Get()) ? hud : nullptr;
    const std::lock_guard<std::mutex> hold(lock_);
    ready_.store(cleared_ && !coming_ && !unwatch_ && leaving_ == 0, std::memory_order_release);
}

}  // namespace uht::stereo
