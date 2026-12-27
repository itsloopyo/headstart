// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <atomic>
#include <mutex>
#include <optional>
#include <set>
#include <string>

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
    void End() { headset_.Down(); }
    void CannotBe(const std::string& why);
    // Something threw that nobody expected.
    void Broke(const char* what);

private:
    struct Begun {
        std::uint64_t frame = 0;
        int slot = 0;
        vr::View view;
    };
    std::int32_t Look(HeadStartVrFrame& out);
    // What was begun as `frame`, or what to answer for one that is not kept any more or never was.
    std::int32_t Find(std::uint64_t frame, const char* what, std::optional<Begun>& begun);
    std::int32_t Misused(const std::string& why);
    std::array<vr::Mark, 2> MarksAt(const vr::View& view, const HeadStartVrPictures& pictures);

    stereo::SettingsWatch settings_;
    headset::Headset headset_;
    std::atomic<std::int32_t> state_{HEADSTART_VR_OFF};

    std::mutex lock_;  // guards the two below
    std::array<Begun, headset::Headset::kSlots> begun_{};
    bool featureOff_ = false;

    // The thread that begins frames.
    std::uint64_t frames_ = 0;
    bool featureOn_ = false;

    // The thread that shows them.
    vr::AimDepth depth_;
    std::set<std::string> said_;
};

}  // namespace uht::java
