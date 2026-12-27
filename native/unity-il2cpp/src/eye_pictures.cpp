// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "eye_pictures.h"

#include <d3d12.h>

#include <algorithm>
#include <iterator>
#include <stdexcept>
#include <utility>

#include "unity_vr_frames.h"

namespace uht::unity {
namespace {

constexpr int kDepthBits = 24;

}  // namespace

EyePictures::EyePictures(Runtime& rt, const VrEngine& vr, bool direct3D12) : rt_(rt), vr_(vr) {
    if (direct3D12) twelve_ = std::make_unique<Textures12>(rt);
}

bool EyePictures::Fit(int width, int height, int samples) const {
    if (width != width_ || height != height_ || samples != samples_) return false;
    return std::all_of(std::begin(drawn_), std::end(drawn_), [this](const Drawn& d) { return !d.texture || (!rt_.Destroyed(d.texture) && vr_.Created(d.texture)); });
}

EyePictures::Drawn EyePictures::MakeOne(int width, int height, int depthBits, int samples) const {
    Drawn d;
    d.texture = vr_.MakeTexture(width, height, depthBits, samples);
    d.hold = GcHold(rt_.Api(), d.texture);
    d.native = static_cast<IUnknown*>(vr_.Native(d.texture));
    if (!d.native) throw std::runtime_error("Unity made no texture of " + std::to_string(width) + " x " + std::to_string(height));
    return d;
}

void EyePictures::Make(int width, int height, int samples) {
    Drop();
    drawn_[0] = MakeOne(width, height, kDepthBits, samples);
    if (twelve_) {
        if (samples > 1) resolved_ = MakeOne(width, height, 0, 1);
        ID3D12Resource* const both = vr_frames::MakeEyes12(static_cast<ID3D12Resource*>(resolved_.texture ? resolved_.native : drawn_[0].native), width, height);
        both_ = both;
        ours_.texture = twelve_->Wrap(both, width * 2, height);
        ours_.hold = GcHold(rt_.Api(), ours_.texture);
    } else {
        drawn_[1] = MakeOne(width, height, kDepthBits, samples);
    }
    width_ = width;
    height_ = height;
    samples_ = samples;
}

void EyePictures::Drew(int eye) const {
    if (!twelve_) return;
    if (resolved_.texture) vr_.Resolve(drawn_[0].texture, resolved_.texture);
    twelve_->Copy(resolved_.texture ? resolved_.texture : drawn_[0].texture, width_, height_, ours_.texture, eye * width_);
}

il::Object* EyePictures::Glass(int size) {
    if (glass_.texture && glassSize_ == size && !rt_.Destroyed(glass_.texture) && vr_.Created(glass_.texture)) return glass_.texture;
    DropGlass();
    glass_ = MakeOne(size, size, kDepthBits, samples_);
    glassSize_ = size;
    if (!twelve_) return glass_.texture;
    if (samples_ > 1) glassResolved_ = MakeOne(size, size, 0, 1);
    ID3D12Resource* const ours = vr_frames::MakeGlass12(static_cast<ID3D12Resource*>(glassResolved_.texture ? glassResolved_.native : glass_.native), size);
    glassOurs_.native = ours;
    glassOurs_.texture = twelve_->Wrap(ours, size, size);
    glassOurs_.hold = GcHold(rt_.Api(), glassOurs_.texture);
    return glass_.texture;
}

IUnknown* EyePictures::DrewGlass() const {
    if (!twelve_) return glass_.native;
    if (glassResolved_.texture) vr_.Resolve(glass_.texture, glassResolved_.texture);
    twelve_->Copy(glassResolved_.texture ? glassResolved_.texture : glass_.texture, glassSize_, glassSize_, glassOurs_.texture, 0);
    return glassOurs_.native;
}

void EyePictures::DropGlass() {
    const bool ours = glassOurs_.native != nullptr;
    for (Drawn* d : {&glass_, &glassResolved_, &glassOurs_}) DropOne(*d);
    if (ours) vr_frames::FreeGlass12();
    glassSize_ = 0;
}

void EyePictures::DropOne(Drawn& d) const {
    if (d.texture && !rt_.Destroyed(d.texture)) vr_.Destroy(d.texture);
    d = {};
}

void EyePictures::Drop() {
    DropGlass();
    for (Drawn* d : {&drawn_[0], &drawn_[1], &resolved_, &ours_}) DropOne(*d);
    // Once no frame on its way uses it.
    if (std::exchange(both_, nullptr)) vr_frames::FreeEyes12();
    width_ = height_ = samples_ = 0;
}

}  // namespace uht::unity
