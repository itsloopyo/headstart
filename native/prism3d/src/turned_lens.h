// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include <array>
#include <cmath>

#include "vr/vr_math.h"
#include "vr/vr_view.h"

// Some headsets have their lenses turned outwards. Prism3D draws both eyes looking the way the head does, so for one of
// those each eye is drawn wide enough to hold what its lens shows, and that is taken out of it here.
namespace uht::prism3d {

struct Tangents {
    float left, right, up, down;  // left and down below zero
};

inline Tangents TangentsOf(const vr::Fov& f) { return {std::tan(f.left), std::tan(f.right), std::tan(f.up), std::tan(f.down)}; }

struct TurnedLens {
    Tangents shown, drawn;
    vr::Quat turn;
};

// Less than a tenth of a degree is no turn.
inline bool IsTurned(const vr::Pose& eye) { return std::hypot(eye.turn[0], eye.turn[1], eye.turn[2]) > 0.00087f; }

// What to draw, looking straight ahead, for all that a lens turned like this shows.
inline TurnedLens LensOf(const vr::Eye& eye) {
    TurnedLens lens;
    lens.shown = TangentsOf(eye.fov);
    lens.turn = {eye.fromHead.turn[0], eye.fromHead.turn[1], eye.fromHead.turn[2], eye.fromHead.turn[3]};
    lens.drawn = {INFINITY, -INFINITY, -INFINITY, INFINITY};
    for (const float x : {lens.shown.left, lens.shown.right})
        for (const float y : {lens.shown.up, lens.shown.down}) {
            const vr::Vec ray = vr::Turned(lens.turn, {x, y, -1});
            // A corner beside or behind the head has no place in a picture that looks ahead, which ends 84 degrees out.
            const float ahead = std::fmax(-ray[2], 0.1f);
            lens.drawn.left = std::fmin(lens.drawn.left, ray[0] / ahead);
            lens.drawn.right = std::fmax(lens.drawn.right, ray[0] / ahead);
            lens.drawn.up = std::fmax(lens.drawn.up, ray[1] / ahead);
            lens.drawn.down = std::fmin(lens.drawn.down, ray[1] / ahead);
        }
    return lens;
}

inline vr::Fov FovOf(const Tangents& t) { return {std::atan(t.left), std::atan(t.right), std::atan(t.up), std::atan(t.down)}; }

class LensPass {
public:
    explicit LensPass(ID3D11Device* device);
    ID3D11Device* Device() const { return device_.Get(); }
    // Draws what the lens shows of `eye`, a picture of DXGI_FORMAT_R8G8B8A8_TYPELESS, into `part` of `to`, which is another.
    void Draw(ID3D11DeviceContext* context, ID3D11Texture2D* eye, const TurnedLens& lens, ID3D11Texture2D* to, const D3D11_VIEWPORT& part);

private:
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> ps_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> raster_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depth_;
};

}  // namespace uht::prism3d
