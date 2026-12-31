// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "vr_view.h"

#include <chrono>
#include <cstring>
#include <string>
#include <utility>

#include <cameraunlock/logging/file_log.h>

#include "stereo/stereo_share.h"

namespace uht::vr {

ViewReader::~ViewReader() {
    if (ViewBlock* const at = at_.load()) UnmapViewOfFile(at);
    if (mapping_) CloseHandle(mapping_);
    if (timer_) CloseHandle(timer_);
    if (told_) CloseHandle(told_);
}

bool ViewReader::Open(double nowMs) {
    if (at_.load(std::memory_order_relaxed)) return true;
    if (looked_ && nowMs - *looked_ < kLookMs) return false;
    looked_ = nowMs;
    const std::wstring name = L"Local\\HeadStart.View." + std::to_wstring(process_);
    if (!mapping_) mapping_ = OpenFileMappingW(FILE_MAP_READ, FALSE, name.c_str());
    if (!mapping_) return false;
    at_.store(static_cast<ViewBlock*>(MapViewOfFile(mapping_, FILE_MAP_READ, 0, 0, sizeof(ViewBlock))), std::memory_order_release);
    return at_.load(std::memory_order_relaxed) != nullptr;
}

// Answers false when the app wrote meanwhile.
bool ViewReader::Copy(ViewBlock& to) const {
    ViewBlock* const at = at_.load(std::memory_order_relaxed);
    std::atomic_ref<std::uint32_t> sequence(at->sequence);
    const std::uint32_t before = sequence.load(std::memory_order_acquire);
    if (before % 2) return false;
    std::uint32_t words[sizeof(ViewBlock) / 4];
    auto* const from = reinterpret_cast<std::uint32_t*>(at);
    for (std::size_t i = 0; i < std::size(words); ++i) words[i] = std::atomic_ref<std::uint32_t>(from[i]).load(std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_acquire);
    if (sequence.load(std::memory_order_relaxed) != before) return false;
    std::memcpy(&to, words, sizeof to);
    return true;
}

// HeadStart may have been updated since the game was started, and the game goes on with the one it has.
void ViewReader::Found(std::uint32_t version) {
    if (!std::exchange(found_, true)) {
        told_ = stereo::TellViewVersion(process_, ViewBlock::kVersion);
        if (!told_)
            cameraunlock::logging::Line("vr: HeadStart cannot be told which version of its View this game reads, Win32 error %lu", GetLastError());
    }
    if (version == ViewBlock::kVersion || std::exchange(other_, true)) return;
    cameraunlock::logging::Line("vr: the HeadStart that runs says where the head is in version %u of the layout, and the one in this game reads version %u; "
                                "restart the game for VR", version, ViewBlock::kVersion);
}

std::optional<View> ViewReader::Read(double nowMs) {
    std::optional<View> view = Newest(nowMs);
    if (view) Settle(*view, nowMs);
    if (view && !up_) ++ups_;
    up_ = view.has_value();
    return view;
}

void ViewReader::Settle(View& view, double nowMs) {
    const Size now{view.width, view.height};
    if (now != asked_) asked_ = now, askedMs_ = nowMs;
    if (!up_ || nowMs - askedMs_ >= kSizeMs) size_ = now;
    view.width = size_.width, view.height = size_.height;
}

std::optional<View> ViewReader::Newest(double nowMs) {
    if (!Open(nowMs)) return std::nullopt;
    // The app takes well under a microsecond to write it. One that died half way leaves it odd, and what was
    // read before goes on until it is too old.
    ViewBlock now{};
    bool whole = false;
    for (int tries = 0; tries < 100 && !whole; ++tries) whole = Copy(now);
    whole = whole && now.magic == ViewBlock::kMagic;
    if (whole) Found(now.version);
    if (whole && now.version == ViewBlock::kVersion) {
        // What an earlier HeadStart left behind stands still, so the first look says nothing.
        if (read_ && now.sequence != last_.sequence) changed_ = nowMs;
        last_ = now;
        read_ = true;
    }
    if (!changed_ || nowMs - *changed_ > kSilentMs || !(last_.flags & ViewBlock::kUp)) return std::nullopt;
    View v;
    v.id = last_.id;
    v.head = last_.head;
    v.raise = static_cast<float>(last_.flags >> ViewBlock::kRaiseShift & ViewBlock::kRaiseMask) / 1000;
    v.eyes[0] = last_.eyes[0];
    v.eyes[1] = last_.eyes[1];
    std::memcpy(v.panel, last_.panel, sizeof v.panel);
    v.width = last_.width;
    v.height = last_.height;
    if (last_.flags & ViewBlock::kTurnAt) v.turnAt = last_.turnAt;
    return v;
}

void ViewReader::Await(std::uint32_t sequence, double mostMs) {
    ViewBlock* const at = at_.load(std::memory_order_relaxed);
    if (!at) return;
    // Sleep takes 15 ms in a program none of whose windows is seen, whatever it has asked of timeBeginPeriod. The
    // kind of timer that does not came with Windows 10 1803.
    if (!timer_) timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double, std::milli>(mostMs);
    // Half written counts as before.
    while (std::atomic_ref<std::uint32_t>(at->sequence).load(std::memory_order_relaxed) / 2 == sequence / 2 && std::chrono::steady_clock::now() < until) {
        LARGE_INTEGER halfMs;
        halfMs.QuadPart = -5000;
        if (timer_ && SetWaitableTimer(timer_, &halfMs, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer_, 20);
        else Sleep(1);
    }
}

std::uint64_t ViewReader::Holds() const {
    ViewBlock* const at = at_.load(std::memory_order_acquire);
    return at ? std::atomic_ref<std::uint64_t>(at->holds).load(std::memory_order_seq_cst) : 0;
}

}  // namespace uht::vr
