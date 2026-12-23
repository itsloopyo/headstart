// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include "runtime.h"
#include "stereo/stereo_d3d12.h"
#include "stereo/stereo_presenter.h"
#include "stereo_engine.h"

namespace uht::unity {

// Takes a frame's three pictures off the screen on Direct3D 12; the Mono host's StereoPicturesD3D12. Only
// the engine knows what state its back buffer is in there, so it makes the copies itself, into textures of
// ours that need no state. The presenter packs those as the frame is shown.
class StereoScreen12 {
public:
    using Step = stereo::PresenterD3D11::Step;

    StereoScreen12(Runtime& rt, const StereoEngine& engine);

    // The first member this build has no way to; empty when the screen can be taken.
    const std::string& Missing() const { return missing_; }

    // What the game thread has drawn is `step` of `slot`'s frame, and the screen is cleared for the next one.
    void Take(Step step, int slot);
    // A frame that was planned has no pictures.
    void Flat() const;
    // No more frames for now: the textures go once the GPU is through with them. The next Take makes others.
    void LetGo();

private:
    struct Texture {
        il::Object* object = nullptr;
        GcHold hold;
    };

    void FindWrap(il::Class* texture);
    void Lacks(const std::string& member);
    void Match(int width, int height);
    void Drop(Texture& t) const;
    Texture Keep(il::Object* made) const;
    // A texture of ours on the device `like` is on, as the engine's own.
    Texture Ours(int which, void* like, int width, int height) const;

    Runtime& rt_;
    const StereoEngine& engine_;
    std::string missing_;

    il::Class* renderTexture_ = nullptr;
    il::Class* texture2D_ = nullptr;
    StaticMember capture_, copy_;
    EngineMember native_;
    const il::Method *newTarget_ = nullptr, *create_ = nullptr, *wrap_ = nullptr, *clear_ = nullptr, *viewport_ = nullptr, *destroy_ = nullptr;
    // What the constructor takes after the native texture.
    enum class Rest { None, Bool, BoolBoolString, BoolLimit } rest_ = Rest::None;

    int width_ = 0, height_ = 0, pair_ = 0;
    Texture screen_, eyes_, hud_;
};

// The process's one presenter for Direct3D 12, over the one that plans the frames; made with the first call.
void StartPresenter12(stereo::PresenterD3D11& presenter);
// Our hook on Present goes in.
void ShowPresenter12();

}  // namespace uht::unity
