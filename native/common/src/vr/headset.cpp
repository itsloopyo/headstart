// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "headset.h"

#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <numbers>
#include <utility>

#include <cameraunlock/logging/file_log.h>

#include "aim_marker_overlay.h"
#include "stereo/d3d9_check.h"
#include "vr/headset_up.h"

namespace uht::headset {
namespace {

namespace log = ::cameraunlock::logging;

// The app may be gone, and then the game goes on by itself.
constexpr double kAwaitMs = 100;

double NowMs() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

void LogHeadset(const vr::View& v) {
    log::Line("vr: up, %u x %u for each eye", v.width, v.height);
    constexpr float kDegrees = 180 / std::numbers::pi_v<float>;
    for (int i = 0; i < 2; ++i) {
        const auto& [fromHead, f] = v.eyes[i];
        log::Line("vr: the %s eye sees %.1f degrees left, %.1f right, %.1f up and %.1f down, from %.1f mm %s of the middle, turned by %.1f", i ? "right" : "left",
                  -f.left * kDegrees, f.right * kDegrees, f.up * kDegrees, -f.down * kDegrees, std::fabs(fromHead.at[0]) * 1000, fromHead.at[0] < 0 ? "left" : "right",
                  2 * std::acos(std::min(std::fabs(fromHead.turn[3]), 1.0f)) * kDegrees);
    }
}

}  // namespace

bool Headset::Begin(bool on) {
    before_ = Now() ? view_ : std::nullopt;
    if (Up()) reader_.Await(reader_.Sequence(), kAwaitMs);
    return Look(on);
}

bool Headset::Look(bool on) {
    view_ = on || Up() ? reader_.Read(NowMs()) : std::nullopt;
    if (view_) {
        const std::lock_guard<std::mutex> hold(lock_);
        if (!cannot_.empty()) {
            view_.reset();
            if (!std::exchange(said_, true))
                log::Line("vr: the player cannot be inside this game: %s; it is drawn as without a VR headset", cannot_.c_str());
        }
    }
    vr::gHeadsetUp.store(view_.has_value(), std::memory_order_release);
    if (up_.exchange(view_.has_value(), std::memory_order_acq_rel) != view_.has_value() && view_)
        LogHeadset(*view_);
    return view_.has_value();
}

void Headset::CannotBe(const std::string& why) {
    const std::lock_guard<std::mutex> hold(lock_);
    if (cannot_.empty()) cannot_ = why;
}

std::string Headset::Cannot() {
    const std::lock_guard<std::mutex> hold(lock_);
    return cannot_;
}

void Headset::Fail(const std::string& why) {
    up_.store(false, std::memory_order_release);
    vr::gHeadsetUp.store(false, std::memory_order_release);
    const std::lock_guard<std::mutex> hold(lock_);
    if (!cannot_.empty()) return;
    cannot_ = why;
    said_ = true;
    log::Line("vr: %s; the headset gets nothing more from this game until it is started again", why.c_str());
}

bool Headset::KeepsGlass(bool through) { return vr::KeepsGlass(slowGlass_, through, reader_, *view_, NowMs()); }

int Headset::Draw() { return Draw({view_->eyes[0].fov, view_->eyes[1].fov}); }

int Headset::DrawWithHud() { return Queue({view_->eyes[0].fov, view_->eyes[1].fov}, view_->id); }

int Headset::Draw(const std::array<vr::Fov, 2>& fov) { return Queue(fov, OfHud()->id); }

int Headset::Queue(const std::array<vr::Fov, 2>& fov, std::uint64_t hudId) {
    next_ = (next_ + 1) % kSlots;
    Frame frame;
    frame.id = view_->id;
    frame.hudId = hudId;
    std::ranges::copy(fov, frame.fov);
    const std::lock_guard<std::mutex> hold(lock_);
    frames_[static_cast<std::size_t>(next_)] = frame;
    return next_;
}

void Headset::MarkAt(int slot, const std::array<vr::Mark, 2>& marks) {
    const std::lock_guard<std::mutex> hold(lock_);
    frames_[static_cast<std::size_t>(slot)].marks = marks;
}

void Headset::HudAt(int slot, std::uint64_t id) {
    const std::lock_guard<std::mutex> hold(lock_);
    frames_[static_cast<std::size_t>(slot)].hudId = id;
}

void Headset::GlassAt(int slot, const std::array<vr::Glass, 2>& glass) {
    const std::lock_guard<std::mutex> hold(lock_);
    frames_[static_cast<std::size_t>(slot)].glass = glass;
}

bool Headset::ThroughGlass(int slot) {
    const std::lock_guard<std::mutex> hold(lock_);
    const auto& glass = frames_[static_cast<std::size_t>(slot)].glass;
    return glass[0].shown || glass[1].shown;
}

void Headset::InsideAt(int slot, const std::array<int, 4>& inside) {
    const std::lock_guard<std::mutex> hold(lock_);
    frames_[static_cast<std::size_t>(slot)].inside = inside;
}

void Headset::Drop(int slot) {
    const std::lock_guard<std::mutex> hold(lock_);
    frames_[static_cast<std::size_t>(slot)].id = 0;
}

std::optional<Headset::Frame> Headset::Drawn(int slot) {
    const std::lock_guard<std::mutex> hold(lock_);
    const Frame& frame = frames_[static_cast<std::size_t>(slot)];
    return frame.id ? std::optional(frame) : std::nullopt;
}

namespace {

// What Drawn and Drawn12 have in common.
void Tell(auto& picture, const auto& frame) {
    picture.id = frame.id;
    picture.hudId = frame.hudId;
    picture.together = true;
    std::ranges::copy(frame.fov, picture.fov);
    std::ranges::copy(frame.marks, picture.marks);
    std::ranges::copy(frame.glass, picture.glass);
    std::ranges::copy(frame.inside, picture.inside);
}

}  // namespace

void Headset::Show(ID3D11Device* device, ID3D11Texture2D* screen, const std::optional<stereo::SplitD3D11::Pictures>& drawn, int slot,
                   ID3D11Texture2D* magnified) {
    try {
        shows_ = true;
        view::PresentUnsynced(true);
        vr::Drawn picture;
        picture.screen = screen;
        if (drawn) {
            const std::optional<Frame> frame = Drawn(slot);
            if (!frame) return;
            Tell(picture, *frame);
            picture.eyes[0] = drawn->eyes;
            picture.magnified = magnified;
            picture.screen = drawn->hud;
            picture.linearBlend = hudLayer_.linear;
            picture.alphaSquared = hudLayer_.alphaSquared;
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

void Headset::Show(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const std::optional<stereo::Pictures12>& drawn, std::optional<int> slot,
                   ID3D12Resource* magnified, D3D12_RESOURCE_STATES magnifiedState) {
    try {
        shows_ = true;
        view::PresentUnsynced(true);
        if (publisher12_ && !publisher12_->On(device, queue)) publisher12_.reset();
        if (!publisher12_) publisher12_ = std::make_unique<vr::PublisherD3D12>(device, queue, reader_);
        vr::Drawn12 picture;
        // Whichever picture the engine drew its HUD into, all of it is in the back buffer by now, but for hudOnlyHere.
        picture.screen = screen;
        std::optional<Frame> frame;
        if (drawn && slot) frame = Drawn(*slot);
        if (frame) {
            Tell(picture, *frame);
            picture.eyes[0] = drawn->eyes;
            picture.eyesState = drawn->eyesState;
            picture.magnified = magnified;
            picture.magnifiedState = magnifiedState;
            picture.drawnOn = drawn->drawnOn;
            picture.eyeBehind = true;
            picture.linearBlend = drawn->hudLinear;
            if (drawn->hudOnlyHere) {
                picture.hud = drawn->hud;
                picture.hudState = drawn->hudState;
            }
        }
        if (frame || !slot) publisher12_->Show(picture);
        if (drawn) publisher12_->ClearEyes(drawn->eyes, drawn->eyesState, drawn->drawnOn);
    } catch (const std::exception& e) {
        Fail(e.what());
    }
}

void Headset::Show(IDirect3DDevice9* device, IDirect3DSurface9* screen, IDirect3DSurface9* eyes, int slot, IDirect3DSurface9* magnified,
                   IDirect3DSurface9* reticle) {
    try {
        shows_ = true;
        view::PresentUnsynced(true);
        vr::Drawn picture;
        if (eyes) {
            const std::optional<Frame> frame = Drawn(slot);
            if (!frame) return;
            Tell(picture, *frame);
        }
        if (publisher9_ && publisher9_->Device() != device) publisher9_.reset();
        if (!publisher9_) publisher9_ = std::make_unique<vr::PublisherD3D9>(device, D3D_DRIVER_TYPE_HARDWARE, reader_, way9_);
        publisher9_->Show(picture, {screen, {eyes, nullptr}, eyes ? magnified : nullptr, eyes ? reticle : nullptr});
    } catch (const std::exception& e) {
        publisher9_.reset();
        // It can be lost in the middle of a frame.
        if (!stereo::d3d9::Lost(device)) Fail(e.what());
    }
}

bool Headset::KeepsTime(bool begun) {
    // Once it has gone there is nothing to wait for.
    if (!begun && watched_) watch_.Await(watch_.Sequence(), kAwaitMs);
    watched_ = watch_.Read(NowMs()).has_value();
    return watched_ || begun;
}

bool Headset::Show(const vr::GlPictures& pictures, std::optional<int> slot, bool alphaSquared) {
    if (!Cannot().empty()) return false;
    try {
        shows_ = true;
        vr::Drawn picture;
        picture.alphaSquared = alphaSquared;
        picture.plain = !Up();
        if (slot) {
            const std::optional<Frame> frame = Drawn(*slot);
            if (!frame) return false;
            Tell(picture, *frame);
        }
        if (publisherGl_ && !publisherGl_->Here()) publisherGl_.reset();
        if (!publisherGl_) publisherGl_ = std::make_unique<vr::PublisherGl>(reader_);
        return publisherGl_->Show(picture, pictures);
    } catch (const stereo::NoGlPicture&) {
        throw;
    } catch (const std::exception& e) {
        publisherGl_.reset();
        Fail(e.what());
        return false;
    }
}

bool Headset::Clear(ID3D12Resource* next, ID3D12CommandQueue* queue) {
    if (!publisher12_) return false;
    try {
        publisher12_->Clear(next, queue);
        return true;
    } catch (const std::exception& e) {
        Fail(e.what());
        return false;
    }
}

void Headset::ClearEyes(ID3D12Resource* eyes, D3D12_RESOURCE_STATES state, ID3D12CommandQueue* drawnOn) {
    if (!publisher12_) return;
    try {
        publisher12_->ClearEyes(eyes, state, drawnOn);
    } catch (const std::exception& e) {
        Fail(e.what());
    }
}

void Headset::Down() {
    if (!std::exchange(shows_, false)) return;
    publisher_.reset();
    device_.Reset();
    publisher12_.reset();
    publisher9_.reset();
    publisherGl_.reset();
    view::PresentUnsynced(false);
    log::Line("vr: down, the game's picture is on its own screen again");
}

}  // namespace uht::headset
