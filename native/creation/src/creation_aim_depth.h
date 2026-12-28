// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include <array>
#include <optional>

namespace uht::creation {

// How far along the aim the first thing drawn in its way is, by the depth of the picture it was drawn in. Answers come a
// few frames after they are asked for, so that the game never waits for the graphics card. The thread that draws only.
class AimDepth {
public:
    // Everything in one unit, from the eye the picture was drawn from: right, up, ahead.
    struct Ask {
        std::array<float, 3> from{}, way{};
        std::array<float, 4> edges{};  // left, right, top and bottom of the picture one unit ahead
        float zNear = 0, zFar = 0;
        float nearest = 0, farthest = 0;  // of what is looked for along `way`
    };
    // Throws std::runtime_error when Direct3D refuses a step.
    void Look(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11ShaderResourceView* depth, const Ask& ask);
    // The newest answer. `farthest` where nothing was in the way, and nothing before the first.
    std::optional<float> Along() const { return along_; }
    void LetGo();

private:
    static constexpr int kWaiting = 4;
    struct Constants {
        std::array<float, 4> from, way, edges, range;
    };
    void Make(ID3D11Device* device);

    Microsoft::WRL::ComPtr<ID3D11ComputeShader> shader_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> answer_;
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> write_;
    std::array<Microsoft::WRL::ComPtr<ID3D11Texture2D>, kWaiting> waiting_;
    std::array<bool, kWaiting> asked_{};
    int next_ = 0;
    std::optional<float> along_;
};

}  // namespace uht::creation
