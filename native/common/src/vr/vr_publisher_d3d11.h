// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "stereo/stereo_pointer.h"
#include "stereo/stereo_share.h"
#include "vr_glass.h"
#include "vr_ring.h"
#include "vr_view.h"

namespace uht::vr {

// Where the game's aim lands, in one eye: how far to the right of where the eye looks and how far above it,
// one unit ahead.
struct Mark {
    bool shown = false;
    float right = 0, up = 0;
    float opacity = 1;
    // How far from it a ring round it lies, one unit ahead too. 0 for no ring.
    float ring = 0;
    // How far ahead of the eye it is, in the engine's own units.
    float ahead = 0;
    // Where Drawn::reticle lies in the world, in any unit and by OpenXR's axes as this eye has them: x to the right, y up and
    // z back. From its middle to its right and upper edge.
    struct Reticle {
        bool shown = false;
        Vec middle{}, right{}, up{};
    } reticle;
};

// What the game has drawn of one frame.
struct Drawn {
    // The View it was drawn from. 0 is a frame with no world in it, whose picture is all of `screen`.
    std::uint64_t id = 0;
    // The View whose panel its HUD was laid out for.
    std::uint64_t hudId = 0;
    // One picture for each eye, of one size: 8 bits a colour, one sample, holding what would go to a monitor.
    ID3D11Texture2D* eyes[2]{};
    // Both are in the first, the left eye's on its left half.
    bool together = false;
    // Their first row is their bottom one.
    bool upsideDown = false;
    Fov fov[2]{};
    Mark marks[2]{};
    // What is seen in `glass`: square, and with its first row where the eyes have theirs. Without it there is no glass.
    ID3D11Texture2D* magnified = nullptr;
    // The game's own reticle, square, its colour times its cover, to lie round each eye's mark. Or null.
    ID3D11Texture2D* reticle = nullptr;
    Glass glass[2]{};
    // The game's screen: its HUD over nothing, or everything in a frame with no world.
    ID3D11Texture2D* screen = nullptr;
    // Where on `screen` the game's own picture lies: left, top, right and bottom, in pixels. An engine that keeps a shape
    // of its own paints black bars round it, which are left off the HUD. All of it where these are 0.
    int inside[4]{};
    // How the game's UI writes, as stereo::HudLayer has it.
    bool linearBlend = false, alphaSquared = false;
    // For a game whose window has only `screen` to show: the left eye is put behind the HUD there, stretched over
    // it, once the HUD has been read. `screen` must be a render target.
    bool eyeBehind = false;
    // A flat picture from before a headset is up, which no View had a part in. It is shared as a game's 3D is, and so
    // HeadStart's screen in SteamVR shows it too.
    bool plain = false;
};

// Tells when the graphics card is through with what it was handed.
class Progress {
public:
    virtual ~Progress() = default;
    // Hands the card all that was drawn so far, with `ticket` behind it, and has `event` set once the card has come to it.
    // Each ticket is higher than the last. Throws std::runtime_error.
    virtual void After(std::uint64_t ticket, HANDLE event) = 0;
    // The last ticket the card came to, or UINT64_MAX once it is lost. Any thread.
    virtual std::uint64_t Reached() const = 0;
};

// Hands HeadStart's app what a game on Direct3D 11 draws for a headset. A picture is said to be there only
// once the graphics card is through with it, which a thread of its own waits for and the game does not.
class PublisherD3D11 {
public:
    // The HUD's and a flat picture's longest side, for one eye. The app shows both on a panel that a headset
    // of today has about 1,000 pixels across for.
    static constexpr UINT kPanel = 2048;

    // `view` outlives this. The thread that owns the immediate context makes it, calls Show and lets it go.
    // Throws std::runtime_error naming what Direct3D refused.
    PublisherD3D11(ID3D11Device* device, const ViewReader& view);
    PublisherD3D11(ID3D11Device* device, const ViewReader& view, std::unique_ptr<Progress> progress);
    // Says that there is no picture any more, in version 1.
    ~PublisherD3D11();
    PublisherD3D11(const PublisherD3D11&) = delete;
    PublisherD3D11& operator=(const PublisherD3D11&) = delete;

    // Draws a picture of it and answers at once. None is drawn, and false answered, while every picture is
    // on its way or being read. Leaves the context as it was but for what Flush does. Throws std::runtime_error.
    bool Show(const Drawn& drawn, const std::optional<stereo::PointerNow>& pointer = stereo::PointerOver());

private:
    struct Target {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> view;
        HANDLE handle = nullptr;
        UINT width = 0, height = 0;
    };
    // Both kinds are kept: a menu that opens and closes makes no new textures.
    struct Slot {
        Target world, flat, hud;
        const Target* shown = nullptr;
        stereo::Inside inside;
        bool plain = false;
    };
    struct Source {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
        UINT width = 0, height = 0;
    };

    void Fit(Target& target, UINT width, UINT height);
    // `copy` is what a copy goes into, where the shader cannot read it as it is or it is `snapshot` that is wanted.
    Source Readable(ID3D11Texture2D* texture, Source& copy, bool snapshot = false);
    void DrawEyes(const Drawn& drawn, Slot& slot);
    void DrawPanel(const Drawn& drawn, const Source& source, Slot& slot, const std::optional<stereo::PointerNow>& pointer);
    void PutBehind(const Drawn& drawn);
    void Watch();

    const ViewReader& view_;
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    const std::unique_ptr<Progress> progress_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> ps_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> raster_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depth_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler_;
    Microsoft::WRL::ComPtr<ID3D11BlendState> behind_;
    // A copy of a screen that the shader cannot read as it is.
    Source copy_, hudCopy_, glassCopy_, reticleCopy_;
    bool glassShown_ = false;
    stereo::PointerLayer pointer_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> cursor_;
    std::uint64_t ticket_ = 0;
    stereo::PictureShare share_;

    std::mutex lock_;  // guards the three below
    Ring ring_;
    Slot slots_[Ring::kSlots];
    bool stop_ = false;

    HANDLE finished_ = nullptr;
    std::thread watch_;
};

}  // namespace uht::vr
