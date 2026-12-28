// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d9.h>
#include <wrl/client.h>

#include <array>
#include <atomic>
#include <functional>
#include <mutex>
#include <optional>
#include <vector>

namespace uht::stereo {

// How Direct3D 9 is told to blend: the render states a HUD's own layer needs otherwise than the game sets them.
struct Blend9 {
    static constexpr std::size_t kStates = 9;
    static constexpr std::array<D3DRENDERSTATETYPE, kStates> kTypes{
        D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND,      D3DRS_DESTBLEND,      D3DRS_BLENDOP,       D3DRS_SEPARATEALPHABLENDENABLE,
        D3DRS_SRCBLENDALPHA,    D3DRS_DESTBLENDALPHA, D3DRS_BLENDOPALPHA, D3DRS_COLORWRITEENABLE};
    enum At { kOn, kSource, kTarget, kOp, kSeparate, kSourceAlpha, kTargetAlpha, kOpAlpha, kWrite };
    std::array<DWORD, kStates> v{FALSE, D3DBLEND_ONE, D3DBLEND_ZERO, D3DBLENDOP_ADD, FALSE, D3DBLEND_ONE, D3DBLEND_ZERO, D3DBLENDOP_ADD, 0xF};

    // The same for the colours, with how much of what is behind the layer each draw covers going into its alpha. A
    // game that draws its HUD over its scene has no use for that alpha and seldom writes it.
    Blend9 ForLayer() const;
    bool operator==(const Blend9&) const = default;
};

// The middle of a picture `width` x `height`, as much of it as has the shape of one `across` x `down`.
RECT CutToShape(LONG width, LONG height, UINT across, UINT down);

// The vtables of a device's surfaces: of a render target by itself, and of a texture's. Throws std::runtime_error.
std::array<std::uintptr_t, 2> SurfaceTables(IDirect3DDevice9* device);

// SetViewport past SplitD3D9, for a viewport that GetViewport answered.
HRESULT SetViewportAsIs(IDirect3DDevice9* device, const D3DVIEWPORT9& viewport);

// The `size` at the top left of a picture: itself where that is all of it, and otherwise a copy in `part`. The thread that draws.
IDirect3DSurface9* TopLeft(IDirect3DDevice9* device, IDirect3DSurface9* of, SIZE size, Microsoft::WRL::ComPtr<IDirect3DSurface9>& part);

// Whether it is a render target of just this size with 8 bits a colour. An engine's own scene can be as large as the picture
// it ends in, in colours that go past white.
bool HoldsEyes(IDirect3DSurface9* surface, int width, int height);

// SplitD3D11 for a game on Direct3D 9: the HUD of an engine that draws its scene into a picture of ours and then its
// HUD into the back buffer, taken by itself. From the first time such a picture is a frame's render target, what the
// game draws into the back buffer goes into a layer of ours that starts the frame at nothing. A frame that binds no
// such picture goes to the back buffer as it always did.
//
// An engine may keep its back buffer by itself and draw its scene's last step there whatever the frame is to be drawn
// into. Such a frame is known by its scene, which has the right eye's view in a picture that holds one of ours, and what
// goes to the back buffer after that goes into our picture, up to ScreenAsked.
//
// Everything but Watch, Unwatch and Ready is for the thread that draws. MinHook must be initialised. One for the process.
class SplitD3D9 {
public:
    struct Pictures {
        IDirect3DSurface9* eyes = nullptr;  // as large as Watch was told, without what lies beside them
        IDirect3DSurface9* hud = nullptr;   // as large as the screen
        bool leftOnly = false;  // the engine drew no second scene, and the right half is black
        // All of the picture handed to Watch, with what lies beside the eyes. Null for an engine that draws the eyes apart.
        IDirect3DSurface9* all = nullptr;
    };

    SplitD3D9();
    ~SplitD3D9();
    SplitD3D9(const SplitD3D9&) = delete;
    SplitD3D9& operator=(const SplitD3D9&) = delete;

    // The engine is about to draw its scenes into the `width` x `height` at the top left of `eyes`. A reference is held until
    // a few frames after Unwatch, so that a new surface at its address is not taken for it. The last `beside` pixels of the
    // width are no part of the eyes: the engine has a view of its own there.
    void Watch(IDirect3DSurface9* eyes, UINT width, UINT height, UINT beside = 0);
    // The engine is told to draw no more into any of them. Frames on their way still count.
    void Unwatch();
    // Whether a frame drawn into the last picture handed to Watch would be split.
    bool Ready() const { return ready_.load(std::memory_order_acquire); }

    // Where in `eyes` the right eye's view of the frames to come lies, and where the left one's begins. The engine draws its
    // scene there, or as far to the top left as that leaves room for. Without it the view is known by lying in the middle of
    // the right half. Any thread.
    void ViewsAt(const RECT& right, const POINT& left);

    // How large the engine takes its screen to be, from the next frame on. It keeps its back buffer when its window gets smaller
    // and draws at the top left of it from then on. Without it, or with 0, that is all of the back buffer, as it is with one that
    // is no smaller. Any thread.
    void ScreenIs(UINT width, UINT height);
    // As much of a back buffer of that size as this frame's screen has. The thread that draws.
    SIZE ScreenIn(const D3DSURFACE_DESC& backBuffer) const;

    // The game asks its window for the surface it is about to draw into, as its HUD does and its scene does not. For an
    // engine whose scene may end in the back buffer, which is taken for that only in a game that has asked before. Any
    // thread; only the one that draws counts.
    void ScreenAsked();

    // For an engine that draws the eyes as two scenes one after the other, each as if it were all of the screen: one of
    // those is about to be drawn. What it ends with in the back buffer goes into our picture whatever views it has, up to
    // ScreenAsked: the first scene of a frame into the left half and the second into the right one. Any thread; only the one
    // that draws counts.
    void SceneBegins();

    // For what a game's own last steps remember of the view they drew before: `leftDone` runs between the left eye's last step
    // and the right one's first, and `frameDone` at the end of every frame. The thread that draws calls both. Before the
    // first Present.
    void Between(std::function<void()> leftDone, std::function<void()> frameDone);

    // In Present, before anything of ours is drawn into `screen`: this frame's pictures, or nothing for a flat one.
    // What is drawn from here to Presented is ours and goes where it is told, and the next frame starts with both pictures
    // empty. Throws std::runtime_error when Direct3D or MinHook refuses a step.
    std::optional<Pictures> Presenting(IDirect3DDevice9* device, IDirect3DSurface9* screen);
    void Presented();
    // Before the device is reset, which fails while a surface is held.
    void LetGo();

private:
    struct Watched {
        Microsoft::WRL::ComPtr<IDirect3DSurface9> surface;
        UINT width = 0, height = 0, beside = 0;
        bool wanted = true;
        int idle = 0;
    };
    static HRESULT STDMETHODCALLTYPE OnSetTarget(IDirect3DDevice9* device, DWORD index, IDirect3DSurface9* target);
    static HRESULT STDMETHODCALLTYPE OnSetState(IDirect3DDevice9* device, D3DRENDERSTATETYPE state, DWORD value);
    static HRESULT STDMETHODCALLTYPE OnStretch(IDirect3DDevice9* device, IDirect3DSurface9* from, const RECT* fromPart, IDirect3DSurface9* to,
                                               const RECT* toPart, D3DTEXTUREFILTERTYPE filter);
    static HRESULT STDMETHODCALLTYPE OnSetViewport(IDirect3DDevice9* device, const D3DVIEWPORT9* viewport);
    static HRESULT STDMETHODCALLTYPE OnSetScissor(IDirect3DDevice9* device, const RECT* rect);
    bool IsRightEye(const D3DVIEWPORT9& viewport) const;
    void SceneCopied(IDirect3DSurface9* to, const RECT* part);
    void SceneStep(IDirect3DSurface9* target);
    void LeftEyeDone();
    void LaterStep(IDirect3DSurface9* next);
    RECT RightPart() const;
    RECT BesidePart() const;
    std::vector<Watched>::const_iterator Picture(const IDirect3DSurface9* surface) const;
    D3DVIEWPORT9 All(const IDirect3DSurface9* eyes) const;
    D3DVIEWPORT9 Used(const D3DVIEWPORT9& viewport) const;
    bool SceneEndsInScreen() const { return bothEyes_ && !direct_ && !asked_ && asks_; }
    void Blend(const Blend9& blend);
    void BindScreen();
    void PutBehind();
    void NextFrame();
    void MatchLayer(IDirect3DSurface9* screen);
    void ClearLayer();
    bool Switch(bool on);
    void Hook(IDirect3DDevice9* device);
    void RemoveHooks();
    void Unhook();

    struct Views {
        RECT right{};
        POINT left{};
    };
    std::mutex lock_;  // guards the four below, which any thread writes and the drawing thread takes from
    std::vector<Watched> coming_;
    bool unwatch_ = false;
    Views viewsComing_;
    SIZE screenComing_{};
    std::atomic<bool> ready_{false};

    std::vector<Watched> watched_;
    IDirect3DDevice9* device_ = nullptr;
    IDirect3DSurface9* screen_ = nullptr;  // for its address: a reference would stop the game resetting its device
    IDirect3DSurface9* drawn_ = nullptr;   // the one of watched_ this frame is drawn into
    IDirect3DSurface9* eyes_ = nullptr;    // the last of watched_, and how much of it is drawn into
    UINT eyesWidth_ = 0, eyesHeight_ = 0;
    Microsoft::WRL::ComPtr<IDirect3DSurface9> part_;  // that much of a larger one
    Views views_;
    SIZE screenSize_{};                    // as ScreenIs was told
    SIZE used_{};                          // that much of the back buffer
    Microsoft::WRL::ComPtr<IDirect3DSurface9> hudPart_;
    std::atomic<DWORD> thread_{0};         // that draws
    IDirect3DSurface9* bound_ = nullptr;   // the one of watched_ that is bound, for its address
    D3DVIEWPORT9 right_{};                 // that made bothEyes_ true
    // The frame's scene with both eyes, as the engine copied it for its last steps, and the other surface they draw into.
    Microsoft::WRL::ComPtr<IDirect3DSurface9> scene_, other_;
    bool swaps_ = false;                   // one of those steps drew into scene_
    bool onScene_ = false;                 // and was the last of them
    bool leftDone_ = false;
    std::function<void()> onLeftDone_, onFrameDone_;
    IDirect3DSurface9* step_ = nullptr;    // the one of the two that a step after the left eye's is drawing into
    bool stepBeside_ = false;              // and it is the view's beside the eyes
    bool whole_ = false;                   // eyes_ was bound for the screen, and no viewport was set since
    bool instead_ = false;                 // it is bound for the screen still
    bool apart_ = false;                   // SceneBegins at all
    bool second_ = false;                  // and the frame's first scene was in our picture by then
    bool sceneBound_ = false;              // what is bound is as large as eyes_
    bool bothEyes_ = false;                // the frame's scene has a right eye's view in one of those
    bool direct_ = false;                  // the frame has bound drawn_ by itself
    bool asked_ = false;                   // ScreenAsked since bothEyes_
    bool asks_ = false;                    // ScreenAsked at all
    bool over_ = false;                    // the layer is bound where the game has bound its back buffer
    bool behind_ = false;                  // the back buffer has the left eye
    bool ours_ = false;
    Blend9 theirs_;                        // as the game has set it, while over_
    bool hooked_ = false;
    std::vector<void*> hooks_;
    Microsoft::WRL::ComPtr<IDirect3DSurface9> layer_;
    D3DSURFACE_DESC layerDesc_{};
};

}  // namespace uht::stereo
