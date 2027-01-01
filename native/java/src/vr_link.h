// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <atomic>
#include <mutex>
#include <optional>
#include <set>
#include <string>

#include "display.h"
#include "headstart_vr.h"
#include "stereo/stereo_settings.h"
#include "vr/headset.h"

namespace uht::java {

// What include/headstart_vr.h says, behind its functions. One for the process.
class VrLink {
public:
    // `settings` is the player's 3D and VR settings, stereo.settings.
    explicit VrLink(std::wstring settings) : settings_(std::move(settings)) {}

    std::int32_t State() const { return state_.load(std::memory_order_acquire); }
    std::int32_t Begin(HeadStartVrFrame& out);
    std::int32_t Show(const HeadStartVrPictures& pictures);
    void End() { display_.End(); headset_.Down(); }
    void CannotBe(const std::string& why);
    // Something threw that nobody expected.
    void Broke(const char* what);

private:
    struct Begun {
        std::uint64_t frame = 0;
        int slot = 0;
        vr::View view;
    };
    // A game lays its HUD out once for each of its own frames, and a mod may draw many of the headset's from one. The app
    // remembers the last 256 Views (session.rs), and shows nothing of a picture whose HUD has an older one. Half of them
    // leave it as many for the picture's own way there.
    static constexpr std::uint64_t kPanelViews = 128;
    struct Panel {
        std::uint64_t frame = 0, view = 0;
    };
    std::int32_t Look(HeadStartVrFrame& out);
    // The View whose panel the HUD of `frame` is on: that frame's, or the oldest after it that the app still knows.
    std::uint64_t PanelView(std::uint64_t frame, const Begun& world);
    std::int32_t Misused(const std::string& why);
    std::array<vr::Mark, 2> MarksAt(const vr::View& view, const HeadStartVrPictures& pictures);

    stereo::SettingsWatch settings_;
    headset::Headset headset_;
    Display display_;
    std::atomic<bool> monitor_{false};
    std::atomic<std::int32_t> state_{HEADSTART_VR_OFF};

    std::mutex lock_;  // guards the three below
    std::array<Begun, headset::Headset::kSlots> begun_{};
    std::array<Panel, kPanelViews + 1> panels_{};
    bool featureOff_ = false;
    // What the last Show had of HEADSTART_VR_READS_RAISE.
    std::atomic<bool> readsRaise_{false};

    // The thread that begins frames.
    std::uint64_t frames_ = 0;
    bool featureOn_ = false;

    // The thread that shows them.
    vr::AimDepth depth_;
    std::set<std::string> said_;
};

}  // namespace uht::java
