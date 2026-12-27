// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Unknwn.h>

#include <memory>
#include <string>

#include "runtime.h"
#include "stereo_engine.h"
#include "textures12.h"
#include "vr_engine.h"

namespace uht::unity {

// What the scene is drawn into for each eye, and what HeadStart's app gets of it: on Direct3D 11 those textures
// themselves, on Direct3D 12 one with the two side by side.
class EyePictures {
public:
    EyePictures(Runtime& rt, const VrEngine& vr, bool direct3D12);

    // The first member this build has no way to.
    std::string Missing() const { return twelve_ ? twelve_->Missing() : std::string(); }

    // There, and of this size with these samples to a pixel. Unity loses what it drew into with the device.
    bool Fit(int width, int height, int samples) const;
    void Make(int width, int height, int samples);
    void Drop();

    il::Object* Target(int eye) const { return twelve_ ? drawn_[0].texture : drawn_[eye].texture; }
    // What Target answers for `eye` has its picture.
    void Drew(int eye) const;
    // What is seen through a glass is drawn into this, which is `size` wide and high and has the eyes' samples to a pixel.
    il::Object* Glass(int size);
    // That is drawn. Its Direct3D texture.
    IUnknown* DrewGlass() const;
    // The Direct3D texture of the left eye, or of both in one; and of the right eye, or null.
    IUnknown* Left() const { return twelve_ ? both_ : drawn_[0].native; }
    IUnknown* Right() const { return drawn_[1].native; }

private:
    struct Drawn {
        il::Object* texture = nullptr;
        GcHold hold;
        IUnknown* native = nullptr;
    };
    Drawn MakeOne(int width, int height, int depthBits, int samples) const;
    void DropOne(Drawn& d) const;
    void DropGlass();

    Runtime& rt_;
    const VrEngine& vr_;
    // Null on Direct3D 11.
    std::unique_ptr<Textures12> twelve_;
    // The first alone on Direct3D 12, as each eye is copied before the other is drawn.
    Drawn drawn_[2];
    // Direct3D 12's: that one with a single sample to a pixel, where it has more; and ours, as the engine's own.
    Drawn resolved_, ours_;
    IUnknown* both_ = nullptr;
    int width_ = 0, height_ = 0, samples_ = 0;
    // Glass', and Direct3D 12's as the two above.
    Drawn glass_, glassResolved_, glassOurs_;
    int glassSize_ = 0;
};

}  // namespace uht::unity
