// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "headset.h"

#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <exception>
#include <utility>

#include <cameraunlock/logging/file_log.h>

#include "aim_marker_overlay.h"

namespace uht::headset {
namespace {

namespace log = ::cameraunlock::logging;

// The app may be gone, and then the game goes on by itself.
constexpr double kAwaitMs = 100;

double NowMs() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

}  // namespace

bool Headset::Begin() {
    if (Up()) reader_.Await(reader_.Sequence(), kAwaitMs);
    return Take();
}

bool Headset::Look() { return Take(); }

bool Headset::Take() {
    view_ = reader_.Read(NowMs());
    if (view_) {
        const std::lock_guard<std::mutex> hold(lock_);
        if (!cannot_.empty()) {
            view_.reset();
            if (!std::exchange(said_, true))
                log::Line("vr: the player cannot be inside this game: %s; it is drawn as without a VR headset", cannot_.c_str());
        }
    }
    if (up_.exchange(view_.has_value(), std::memory_order_acq_rel) != view_.has_value() && view_)
        log::Line("vr: up, %u x %u for each eye", view_->width, view_->height);
    return view_.has_value();
}

void Headset::CannotBe(const std::string& why) {
    const std::lock_guard<std::mutex> hold(lock_);
    if (cannot_.empty()) cannot_ = why;
}

void Headset::Fail(const std::string& why) {
    up_.store(false, std::memory_order_release);
    const std::lock_guard<std::mutex> hold(lock_);
    if (!cannot_.empty()) return;
    cannot_ = why;
    said_ = true;
    log::Line("vr: %s; the headset gets nothing more from this game until it is started again", why.c_str());
}

int Headset::Draw() {
    next_ = (next_ + 1) % kSlots;
    Frame frame;
    frame.id = view_->id;
    for (std::size_t eye = 0; eye < 2; ++eye) frame.fov[eye] = view_->eyes[eye].fov;
    const std::lock_guard<std::mutex> hold(lock_);
    frames_[static_cast<std::size_t>(next_)] = frame;
    return next_;
}

void Headset::MarkAt(int slot, const std::array<vr::Mark, 2>& marks) {
    const std::lock_guard<std::mutex> hold(lock_);
    frames_[static_cast<std::size_t>(slot)].marks = marks;
}

void Headset::Drop(int slot) {
    const std::lock_guard<std::mutex> hold(lock_);
    frames_[static_cast<std::size_t>(slot)].id = 0;
}

void Headset::Show(ID3D11Device* device, ID3D11Texture2D* screen, const std::optional<stereo::SplitD3D11::Pictures>& drawn, int slot) {
    try {
        shows_ = true;
        view::PresentUnsynced(true);
        vr::Drawn picture;
        picture.screen = screen;
        if (drawn) {
            const std::lock_guard<std::mutex> hold(lock_);
            const Frame& frame = frames_[static_cast<std::size_t>(slot)];
            if (!frame.id) return;
            picture.id = frame.id;
            picture.eyes[0] = drawn->eyes;
            picture.together = true;
            picture.screen = drawn->hud;
            std::ranges::copy(frame.fov, picture.fov);
            std::ranges::copy(frame.marks, picture.marks);
        }
        if (device != device_.Get()) publisher_.reset();
        if (!publisher_) {
            publisher_ = std::make_unique<vr::PublisherD3D11>(device, reader_);
            device_ = device;
        }
        publisher_->Show(picture);
    } catch (const std::exception& e) {
        Fail(e.what());
    }
}

void Headset::Down() {
    if (!std::exchange(shows_, false)) return;
    publisher_.reset();
    device_.Reset();
    view::PresentUnsynced(false);
    log::Line("vr: down, the game's picture is on its own screen again");
}

}  // namespace uht::headset
