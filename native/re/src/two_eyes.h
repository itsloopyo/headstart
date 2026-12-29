// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/re_engine/scene.h>

#include "eye_pair12.h"
#include "eyes_math.h"
#include "headset_effects.h"
#include "hud_cover12.h"
#include "rt/rt.h"
#include "stereo/stereo_presenter.h"
#include "stereo/stereo_split_d3d12.h"
#include "stereo/waiting.h"
#include "vr/headset.h"

// 3D and VR on the RE Engine: both eyes are drawn in the one frame, each as a scene layer of the engine's own.
//
// The engine draws a camera's picture through the via.render.RenderOutput beside it, which keeps one scene layer with
// all of its passes, targets and history. For the right eye there is a second RenderOutput, on an object of ours, that is
// taken for one beside the game's own camera while the stage that draws runs: so it has the same lens, post effects and
// scene, and a layer of its own. Each eye has a render texture, as the engine draws over all of
// one whatever part of it an output is given, and EyePair12 puts the two side by side. Two more RenderOutputs draw no scene
// and only the HUD, which the engine does in a texture without alpha: once over black and once over white, and HudCover12
// makes of them the HUD by itself. The frame ends at the back buffer as ever, where SplitD3D12 takes it.
//
// What tells the eyes apart is the layer: the two functions a layer has its camera's view and projection from are
// hooked, and answer for the eye whose layer asks.
//
// All that is changed of the game's own is put back at the end of the stage, but for the tables of functions of its
// layers, which go back with the first flat frame after 3D.
namespace uht::re {

class TwoEyes {
public:
    // Finds all it needs. An engine that lacks a part of it is flat, and the log says why. One for the process.
    TwoEyes(rt::Scene& scene, headset::Headset& headset);
    TwoEyes(const TwoEyes&) = delete;
    TwoEyes& operator=(const TwoEyes&) = delete;

    // Any thread: whether the player has 3D or VR on and nothing has stopped it, and whether VR is.
    bool Wanted();
    bool Refused();
    bool VrOn() { return presenter_.VrOn(); }
    // The shape of the picture the HUD is drawn in, once one was shown.
    static std::optional<float> HudAspect();
    // Whether the player can stand inside the picture: the eyes can be drawn, and the frames are followed to the screen.
    bool CanStandInside();
    // From here on, with VR up, what the game shows reaches the headset, if only as a flat picture.
    void Compose();

    struct Shot {
        void* ctx = nullptr;
        void* camera = nullptr;
        void* object = nullptr;  // the camera's GameObject
    };
    // The game thread, at the start of the stage that draws, with the camera where it is drawn from. Whether the frame is
    // drawn in 3D; it is flat otherwise. `scaleX` is the first entry of the camera's projection.
    bool Depth(const Shot& shot, double screenM, double scaleX);
    // The same for a player who stands inside the game, with the camera where the head of headset::Headset::Now is.
    bool Inside(const Shot& shot);
    // The frame has one eye. Everything of ours in the game goes.
    void Flat(void* ctx);
    // At the end of the stage.
    void Drawn();
    // The engine has made the layers of a frame and draws none yet: those of our outputs become ours.
    void TakeNew();

    // While the frame is in 3D: where the crosshair is in the left eye's picture, 0 to 1 from the top left, and how far off
    // what it is on is, in metres.
    void AimAt(float x, float y, double distance);
    // While it is a player's inside the game.
    void MarkAt(const std::array<vr::Mark, 2>& marks);

#ifdef UHT_DEV_INPUT
    void Say();
#endif

private:
    using Static = void* (*)(void* ctx);
    using Getter = void* (*)(void* ctx, void* self);
    using Asker = bool (*)(void* ctx, void* self);
    using Taker = void (*)(void* ctx, void* self, void* value);
    using Maker = void* (*)(void* ctx, void* value);
    using Finder = void* (*)(void* ctx, void* self, void* type);
    using IntTaker = void (*)(void* ctx, void* self, std::int32_t value);

    // A RenderOutput on an object of ours.
    struct Extra {
        const wchar_t* name;
        void* object = nullptr;
        void* output = nullptr;
    };
    struct Kept {
        void* at;
        std::array<std::uint8_t, 16> was;
        std::size_t size;
    };
    struct Eye {
        Mat4 fromCamera{};
        std::optional<vr::Edges> edges;
    };

    void Find();
    void Refuse(const std::string& why);
    // On the game thread, in a frame that could not be drawn in 3D: the game's own things go back, and 3D is refused.
    void Fail(const std::string& why);
    bool Draw(const Shot& shot, int width, int height, const std::array<Eye, 2>& eyes, int slot);
    // After a frame that is not drawn in 3D the game's layer is its own again, unless it takes turns. Says why the
    // frames are flat once that has lasted. Answers `drawn`.
    bool Tell(bool drawn);
    // The pictures are drawn into no more.
    void LetGo();
    void Prepare(const Shot& shot, void* layer, int width, int height);
    void HookCamera(void* layer);
    // Whether what was made of it is still the engine's. Forgets it if not.
    bool Alive(void* ctx, Extra& extra);
    bool Make(void* ctx, Extra& extra, bool hudOnly);
    void Destroy(void* ctx, Extra& extra);
    // Forgets what went with a scene of the game's.
    void Look(void* ctx);
    void NameHuds();
    void FreeLeft();
    // The game draws one scene again, in its own layer.
    void OneScene();
    void CheckPlaces(void* ctx, void* output);
    void* MakeTexture();
    void Load(void* texture, int width, int height);
    ID3D12Resource* PictureOf(int eye) const;
    ID3D12Resource* HudNow(ID3D12Device* device, ID3D12CommandQueue* queue, const D3D12_RESOURCE_DESC& screen, bool flatScreen);
    void* LayerOf(void* output) const;
    void* OutputOf(void* ctx, void* object);
    std::vector<void*> Children(void* layer) const;
    void Wrap(void* layer, int eye);
    void WrapAll(void* layer, int eye);
    void Unwrap(void* layer);
    void UnwrapAll(void* layer);
    void Write(void* at, const void* value, std::size_t size);
    static bool Compose12(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark);
    bool Present12(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark);

    rt::Scene& scene_;
    headset::Headset& headset_;
    stereo::PresenterD3D11 presenter_;
    stereo::PresenterD3D12 presenter12_{presenter_};
    stereo::SplitD3D12 split_{presenter12_};

    Static mainView_ = nullptr;
    using Level = float (*)(void* ctx);
    Level gamma_ = nullptr, low_ = nullptr, high_ = nullptr;
    void* (*viewSize_)(void* out, void* ctx, void* self) = nullptr;
    Maker create_ = nullptr;
    Maker destroy_ = nullptr;
    Asker valid_ = nullptr;
    Finder createComponent_ = nullptr, getComponent_ = nullptr;
    IntTaker setKind_ = nullptr;
    Taker setRegion_ = nullptr;
    std::int32_t compositeKind_ = 0;
    const rt::Type* outputType_ = nullptr;
    const rt::Type* sceneLayer_ = nullptr;
    const rt::Type* overlayLayer_ = nullptr;
    const rt::Type* layerType_ = nullptr;
    void* textures_ = nullptr;
    int loadSlot_ = 0;

    Extra right_{L"HeadStart right eye"}, hud_{L"HeadStart HUD"}, hudOnWhite_{L"HeadStart HUD on white"};
    bool placesChecked_ = false;
    // The render textures the eyes are drawn into. Kept for as long as the process runs.
    std::array<void*, 2> targets_{};
    // The game's own scene layer, while its table is ours.
    void* left_ = nullptr;
    int width_ = 0, height_ = 0;
    std::mutex picturesLock_;
    // Their Direct3D 12 textures, which the presenting thread takes. The engine lets go of them as it makes others.
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, 2> pictures_;
    EyePair12 pair_;
    HudCover12 cover_;
    // The presenting thread: the HUD's two pictures as split_ watches them.
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, 2> huds_;
    HeadsetEffects effects_;
    bool composes_ = false;
    bool drawing_ = false;
    bool turnsOnly_ = false;  // the frame is flat, and its two scenes take turns
    int starting_ = 0;        // flat frames since the last one in 3D that a layer was missing for
    eyes::Steady stands_;
    int slot_ = 0;
    int unseen_ = 0;
    const char* flatFor_ = "";
    ::uht::eyes::Waiting waiting_;
    bool saidDrawn_ = false;
    std::vector<Kept> kept_;

    std::mutex lock_;  // guards refused_
    std::string refused_;
};

}  // namespace uht::re
