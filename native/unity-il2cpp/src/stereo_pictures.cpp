// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_pictures.h"

#include <Windows.h>

#include "aim_marker_overlay.h"
#include "paths.h"

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace uht::unity {
namespace {

// One for the process: the render thread calls it, whatever becomes of the backend. Leaked, as the
// overlays are: taking it down at exit would run under the loader lock.
stereo::PresenterD3D11* g_presenter = nullptr;
bool g_shown = false;

bool Present(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const view::Mark& mark) {
    return g_presenter->Present(device, context, screen, mark);
}

constexpr int kSteps = 3;

void __stdcall Took(int id) { g_presenter->Took(static_cast<StereoPictures::Step>(id % kSteps), id / kSteps); }

}  // namespace

StereoPictures::StereoPictures(Runtime& rt, const StereoEngine& engine, const std::string& renderer) : rt_(rt), engine_(engine) {
    if (renderer == "Direct3D12") {
        screen12_ = std::make_unique<StereoScreen12>(rt, engine);
        if (!screen12_->Missing().empty()) refused_ = "this game's build cannot copy its own screen on Direct3D 12, for want of " + screen12_->Missing();
    } else if (renderer != "Direct3D11") {
        refused_ = "the game draws with " + renderer + ", and 3D needs Direct3D 11 or 12";
    }
    if (!refused_.empty()) return;
    const auto self = reinterpret_cast<HMODULE>(&__ImageBase);
    if (!g_presenter) g_presenter = new stereo::PresenterD3D11(stereo::SettingsFile(paths::ForModule(self)), stereo::HudLayer{}, &view::PresentOurOwn);
    if (screen12_) StartPresenter12(*g_presenter);
}

bool StereoPictures::Wanted() const { return g_presenter->Wanted(); }

std::optional<stereo::Plan> StereoPictures::Begin(double screenM) {
    if (view::AimMarkerSettled() && !view::AimMarkerDraws()) {
        g_presenter->Fail("3D: the overlay that shows it did not install");
        return std::nullopt;
    }
    return g_presenter->Begin(screenM);
}

void StereoPictures::Show() {
    if (g_shown) return;
    g_shown = true;
    if (screen12_) ShowPresenter12();
    else view::ComposeD3D11Frames(&Present);
}

void StereoPictures::HudWrites(stereo::HudLayer hud) { g_presenter->HudWrites(hud); }

stereo::Depth StereoPictures::AimAt(int slot, float x, float y, double distance) { return g_presenter->AimAt(slot, x, y, distance); }

void StereoPictures::SplitAt(float depth, const std::vector<il::Object*>& hud) {
    for (il::Object* cam : hud) {
        if (!engine_.Hdr(cam)) continue;
        engine_.SetHdr(cam, false);
        hdr_.push_back({cam, GcHold(rt_.Api(), cam)});
    }
    if (!split_ || rt_.Destroyed(split_)) {
        split_ = engine_.MakeEmptyCamera();
        splitHold_ = GcHold(rt_.Api(), split_);
    }
    engine_.SetDepth(split_, depth);
    // Every frame: a game that turns off all the cameras there are turns this one off with them.
    engine_.SetEnabled(split_, true);
    splitOn_ = true;
}

void StereoPictures::Rest() {
    if (splitOn_ && !rt_.Destroyed(split_)) engine_.SetEnabled(split_, false);
    splitOn_ = false;
}

void StereoPictures::GiveBack() {
    for (const Hdr& h : hdr_)
        if (!rt_.Destroyed(h.cam)) engine_.SetHdr(h.cam, true);
    hdr_.clear();
}

void StereoPictures::Flat() const {
    if (screen12_) screen12_->Flat();
}

void StereoPictures::LetGo() {
    if (screen12_) screen12_->LetGo();
}

void StereoPictures::Take(Step step, int slot) {
    engine_.BindScreen();
    if (screen12_) screen12_->Take(step, slot);
    else engine_.OnRenderThread(&Took, slot * kSteps + static_cast<int>(step));
}

}  // namespace uht::unity
