// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_split_d3d9.h"

#include <MinHook.h>

#include <algorithm>
#include <iterator>
#include <stdexcept>
#include <string>
#include <utility>

#include "d3d9_check.h"

namespace uht::stereo {
namespace {

using d3d9::Check;
using Microsoft::WRL::ComPtr;

// IDirect3DDevice9's, counted from IUnknown's QueryInterface.
constexpr std::size_t kStretchSlot = 34, kSetTargetSlot = 37, kSetViewportSlot = 47, kSetStateSlot = 57, kSetScissorSlot = 75;
// A picture the engine is done with is let go after this many frames that did not draw into it.
constexpr int kIdleFrames = 8;

using SetTargetFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, IDirect3DSurface9*);
using SetViewportFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const D3DVIEWPORT9*);
using SetScissorFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*);
using SetStateFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DRENDERSTATETYPE, DWORD);
using StretchFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, IDirect3DSurface9*, const RECT*, IDirect3DSurface9*, const RECT*, D3DTEXTUREFILTERTYPE);
SetTargetFn g_setTarget = nullptr;
SetViewportFn g_setViewport = nullptr;
SetScissorFn g_setScissor = nullptr;
SetStateFn g_setState = nullptr;
StretchFn g_stretch = nullptr;
SplitD3D9* g_split = nullptr;

// Both go back to all of the picture whenever the first render target is set.
class KeptRects {
public:
    explicit KeptRects(IDirect3DDevice9* device) : device_(device) {
        Check(device->GetViewport(&viewport_), "GetViewport");
        Check(device->GetScissorRect(&scissor_), "GetScissorRect");
    }
    ~KeptRects() {
        device_->SetViewport(&viewport_);
        device_->SetScissorRect(&scissor_);
    }
    KeptRects(const KeptRects&) = delete;
    KeptRects& operator=(const KeptRects&) = delete;

private:
    IDirect3DDevice9* device_;
    D3DVIEWPORT9 viewport_{};
    RECT scissor_{};
};

}  // namespace

Blend9 Blend9::ForLayer() const {
    Blend9 b = *this;
    if ((v[kWrite] & (D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE)) == 0) return b;
    b.v[kWrite] |= D3DCOLORWRITEENABLE_ALPHA;
    // What is drawn without blending covers as much as its own alpha says.
    if (!v[kOn]) return b;
    b.v[kSeparate] = TRUE;
    b.v[kOpAlpha] = D3DBLENDOP_ADD;
    // What lets nothing of the picture under it through its alpha, light that is added and a tint, covers nothing.
    const bool covers = v[kTarget] == D3DBLEND_INVSRCALPHA || v[kTarget] == D3DBLEND_INVSRCCOLOR;
    b.v[kSourceAlpha] = covers ? D3DBLEND_ONE : D3DBLEND_ZERO;
    b.v[kTargetAlpha] = covers ? D3DBLEND_INVSRCALPHA : D3DBLEND_ONE;
    return b;
}

RECT CutToShape(LONG width, LONG height, UINT across, UINT down) {
    const LONG wide = std::min<LONG>(width, static_cast<LONG>(std::int64_t{height} * across / down));
    const LONG tall = std::min<LONG>(height, static_cast<LONG>(std::int64_t{width} * down / across));
    const LONG left = (width - wide) / 2, top = (height - tall) / 2;
    return {left, top, left + wide, top + tall};
}

std::array<std::uintptr_t, 2> SurfaceTables(IDirect3DDevice9* device) {
    ComPtr<IDirect3DSurface9> alone, level;
    ComPtr<IDirect3DTexture9> texture;
    d3d9::Check(device->CreateRenderTarget(4, 4, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &alone, nullptr), "CreateRenderTarget (4 x 4)");
    d3d9::Check(device->CreateTexture(4, 4, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &texture, nullptr), "CreateTexture (4 x 4)");
    d3d9::Check(texture->GetSurfaceLevel(0, &level), "GetSurfaceLevel (4 x 4)");
    return {*reinterpret_cast<const std::uintptr_t*>(alone.Get()), *reinterpret_cast<const std::uintptr_t*>(level.Get())};
}

HRESULT SetViewportAsIs(IDirect3DDevice9* device, const D3DVIEWPORT9& viewport) {
    return g_setViewport ? g_setViewport(device, &viewport) : device->SetViewport(&viewport);
}

bool HoldsEyes(IDirect3DSurface9* surface, int width, int height) {
    D3DSURFACE_DESC desc;
    return SUCCEEDED(surface->GetDesc(&desc)) && desc.Width == static_cast<UINT>(width) && desc.Height == static_cast<UINT>(height) &&
           desc.Format == D3DFMT_A8R8G8B8 && (desc.Usage & D3DUSAGE_RENDERTARGET);
}

SplitD3D9::SplitD3D9() {
    if (g_split) throw std::logic_error("a second SplitD3D9");
    g_split = this;
}

SplitD3D9::~SplitD3D9() {
    Unhook();
    RemoveHooks();
    g_split = nullptr;
}

void SplitD3D9::Watch(IDirect3DSurface9* eyes, UINT width, UINT height, UINT beside) {
    const std::lock_guard<std::mutex> hold(lock_);
    coming_.push_back({eyes, width, height, beside});
    ready_.store(false, std::memory_order_release);
}

void SplitD3D9::Unwatch() {
    const std::lock_guard<std::mutex> hold(lock_);
    coming_.clear();
    unwatch_ = true;
    ready_.store(false, std::memory_order_release);
}

void SplitD3D9::ViewsAt(const RECT& right, const POINT& left) {
    const std::lock_guard<std::mutex> hold(lock_);
    viewsComing_ = {right, left};
}

void SplitD3D9::ScreenIs(UINT width, UINT height) {
    const std::lock_guard<std::mutex> hold(lock_);
    screenComing_ = {static_cast<LONG>(width), static_cast<LONG>(height)};
}

SIZE SplitD3D9::ScreenIn(const D3DSURFACE_DESC& backBuffer) const {
    const auto width = static_cast<LONG>(backBuffer.Width), height = static_cast<LONG>(backBuffer.Height);
    if (screenSize_.cx <= 0 || screenSize_.cy <= 0) return {width, height};
    return {std::min(screenSize_.cx, width), std::min(screenSize_.cy, height)};
}

void SplitD3D9::Blend(const Blend9& blend) {
    for (std::size_t i = 0; i < Blend9::kStates; ++i) g_setState(device_, Blend9::kTypes[i], blend.v[i]);
}

std::vector<SplitD3D9::Watched>::const_iterator SplitD3D9::Picture(const IDirect3DSurface9* surface) const {
    return std::ranges::find(watched_, surface, [](const Watched& w) { return w.surface.Get(); });
}

// All of `eyes`, to a scene that is drawn into it.
D3DVIEWPORT9 SplitD3D9::All(const IDirect3DSurface9* eyes) const {
    const Watched& picture = *Picture(eyes);
    if (!apart_) return {0, 0, picture.width, picture.height, 0, 1};
    return {second_ ? picture.width / 2 : 0, 0, picture.width / 2, picture.height, 0, 1};
}

// All of a picture that is larger than it was asked to be is the part that was asked for: its engine knows no other, and
// draws a scene's last step by shares of what is bound.
D3DVIEWPORT9 SplitD3D9::Used(const D3DVIEWPORT9& viewport) const {
    const auto picture = bound_ ? Picture(bound_) : watched_.end();
    D3DVIEWPORT9 used = viewport;
    if (picture == watched_.end() || viewport.X || viewport.Y || viewport.Width < picture->width || viewport.Height < picture->height) return used;
    used.Width = picture->width, used.Height = picture->height;
    return used;
}

void SplitD3D9::SceneCopied(IDirect3DSurface9* to, const RECT* part) {
    D3DSURFACE_DESC desc;
    if (!bothEyes_ || apart_ || drawn_ || FAILED(to->GetDesc(&desc)) || desc.MultiSampleType != D3DMULTISAMPLE_NONE) return;
    const RECT all{0, 0, static_cast<LONG>(desc.Width), static_cast<LONG>(desc.Height)}, &p = part ? *part : all;
    if (p.left > 0 || p.top > 0 || p.right < static_cast<LONG>(right_.X + right_.Width) || p.bottom < static_cast<LONG>(right_.Y + right_.Height)) return;
    scene_ = to;
    other_.Reset();
    swaps_ = onScene_ = false;
}

void SplitD3D9::SceneStep(IDirect3DSurface9* target) {
    if (!scene_ || drawn_) return;
    D3DSURFACE_DESC scene, desc;
    if (FAILED(scene_->GetDesc(&scene)) || FAILED(target->GetDesc(&desc)) || desc.Width != scene.Width || desc.Height != scene.Height ||
        desc.Format != scene.Format || desc.MultiSampleType != scene.MultiSampleType)
        return;
    onScene_ = target == scene_.Get();
    if (onScene_) swaps_ = true;
    else other_ = target;
}

// Mirror's Edge's last steps read one surface and draw into the other by turns, each within its view, and the right eye's
// first step reads what the left one's last step drew into: the left eye is there, and the right one as it was a frame ago.
void SplitD3D9::LeftEyeDone() {
    if (std::exchange(leftDone_, true)) return;
    if (onLeftDone_) onLeftDone_();
    if (!swaps_ || onScene_ || !other_) return;
    const RECT right = RightPart(), beside = BesidePart();
    g_stretch(device_, scene_.Get(), &right, other_.Get(), &right, D3DTEXF_NONE);
    if (beside.right > beside.left) g_stretch(device_, scene_.Get(), &beside, other_.Get(), &beside, D3DTEXF_NONE);
}

// A last step that the game's own makers wrote may read its picture from the top left whichever eye it is for (Mirror's
// Edge's colours do). The left eye is done with that part by then, so what each step of the right eye's drew goes there as
// well. Direct3D 9 copies no surface onto itself, and the next step has no use for that part of the other one.
void SplitD3D9::LaterStep(IDirect3DSurface9* next) {
    if (!leftDone_ || !swaps_ || next == step_) return;
    const bool beside = std::exchange(stepBeside_, false);
    IDirect3DSurface9* const done = std::exchange(step_, next == scene_.Get() || next == other_.Get() ? next : nullptr);
    if (!done || !other_) return;
    IDirect3DSurface9* const by = done == scene_.Get() ? other_.Get() : scene_.Get();
    const RECT there = beside ? BesidePart() : RightPart(), first{0, 0, there.right - there.left, there.bottom - there.top};
    if (SUCCEEDED(g_stretch(device_, done, &there, by, &first, D3DTEXF_NONE))) g_stretch(device_, by, &first, done, &first, D3DTEXF_NONE);
}

RECT SplitD3D9::BesidePart() const {
    const auto picture = Picture(eyes_);
    const auto x = static_cast<LONG>(eyesWidth_), wide = picture == watched_.end() ? 0 : static_cast<LONG>(picture->beside);
    return {x, 0, x + wide, static_cast<LONG>(eyesHeight_)};
}

RECT SplitD3D9::RightPart() const {
    return {static_cast<LONG>(right_.X), static_cast<LONG>(right_.Y), static_cast<LONG>(right_.X + right_.Width), static_cast<LONG>(right_.Y + right_.Height)};
}

HRESULT STDMETHODCALLTYPE SplitD3D9::OnSetTarget(IDirect3DDevice9* device, DWORD index, IDirect3DSurface9* target) {
    SplitD3D9* const s = g_split;
    if (!s || s->ours_ || device != s->device_ || index != 0 || !target) return g_setTarget(device, index, target);
    // A game that binds what it found bound got it for its back buffer.
    if (target == s->eyes_ && target == s->drawn_ && !s->direct_) target = s->screen_;
    if (target != s->screen_ && s->Picture(target) == s->watched_.end()) s->SceneStep(target);
    // What is bound can be from the last frame still.
    if (s->drawn_ && s->bound_ && target != s->bound_) s->LeftEyeDone();
    s->LaterStep(target);
    if (s->Picture(target) != s->watched_.end()) s->drawn_ = target, s->direct_ = true;
    D3DSURFACE_DESC desc;
    s->sceneBound_ = s->eyes_ && !s->bothEyes_ && !s->apart_ && SUCCEEDED(target->GetDesc(&desc)) && desc.Width >= s->eyesWidth_ && desc.Height >= s->eyesHeight_;
    s->whole_ = target == s->screen_ && s->SceneEndsInScreen();
    s->instead_ = s->whole_;
    if (s->whole_) target = s->drawn_ = s->eyes_;
    const bool over = s->drawn_ && (target == s->screen_ || target == s->layer_.Get());
    const HRESULT set = g_setTarget(device, 0, over ? s->layer_.Get() : target);
    s->bound_ = SUCCEEDED(set) && target == s->drawn_ ? target : nullptr;
    // Direct3D has set the viewport to all of it.
    if (s->bound_) {
        const D3DVIEWPORT9 used = s->All(target);
        g_setViewport(device, &used);
    }
    if (SUCCEEDED(set) && over != s->over_) {
        s->over_ = over;
        // An overlay may have put some back by a state block, which goes by no function of the device's.
        if (over)
            for (std::size_t i = 0; i < Blend9::kStates; ++i) device->GetRenderState(Blend9::kTypes[i], &s->theirs_.v[i]);
        s->Blend(over ? s->theirs_.ForLayer() : s->theirs_);
    }
    return set;
}

// Shadow maps that share one target have their places in it anywhere else.
bool SplitD3D9::IsRightEye(const D3DVIEWPORT9& v) const {
    const RECT& r = views_.right;
    const auto x = static_cast<LONG>(v.X), y = static_cast<LONG>(v.Y);
    if (static_cast<LONG>(v.Width) == r.right - r.left && static_cast<LONG>(v.Height) == r.bottom - r.top && (x == r.left || x == r.left - views_.left.x) &&
        (y == r.top || y == r.top - views_.left.y))
        return true;
    // One that is drawn smaller than it is shown lies in the middle too.
    const auto middle = [](DWORD before, DWORD size, DWORD of) {
        if (size < of / 4 || before + size > of) return false;
        const DWORD after = of - size - before;
        return after <= before + 1 && before <= after + 1;
    };
    return v.X >= eyesWidth_ / 2 && middle(v.X - eyesWidth_ / 2, v.Width, eyesWidth_ / 2) && middle(v.Y, v.Height, eyesHeight_);
}

HRESULT STDMETHODCALLTYPE SplitD3D9::OnSetViewport(IDirect3DDevice9* device, const D3DVIEWPORT9* viewport) {
    SplitD3D9* const s = g_split;
    if (!s || s->ours_ || device != s->device_ || !viewport) return g_setViewport(device, viewport);
    if (s->step_) s->stepBeside_ = s->BesidePart().right > s->BesidePart().left && viewport->X >= s->eyesWidth_;
    if (s->sceneBound_ && s->IsRightEye(*viewport)) s->bothEyes_ = true, s->right_ = *viewport;
    // An engine that sets all of what it has bound, by the size it knows that to have.
    if (std::exchange(s->whole_, false) && s->bound_ && !viewport->X && !viewport->Y && static_cast<LONG>(viewport->Width) == s->used_.cx && static_cast<LONG>(viewport->Height) == s->used_.cy) {
        const D3DVIEWPORT9 all = s->All(s->bound_);
        return g_setViewport(device, &all);
    }
    D3DVIEWPORT9 used = s->Used(*viewport);
    if (s->bound_ && s->apart_) used.X += s->All(s->bound_).X;
    return g_setViewport(device, &used);
}

HRESULT STDMETHODCALLTYPE SplitD3D9::OnSetScissor(IDirect3DDevice9* device, const RECT* rect) {
    SplitD3D9* const s = g_split;
    if (!s || s->ours_ || device != s->device_ || !rect || !s->bound_ || !s->apart_) return g_setScissor(device, rect);
    const auto by = static_cast<LONG>(s->All(s->bound_).X);
    const RECT there{rect->left + by, rect->top, rect->right + by, rect->bottom};
    return g_setScissor(device, &there);
}

void SplitD3D9::SceneBegins() {
    if (GetCurrentThreadId() != thread_.load(std::memory_order_acquire)) return;
    apart_ = true;
    bothEyes_ = eyes_ != nullptr;
    // Whatever the engine had yet to draw on the screen goes there before each scene.
    asked_ = false;
    second_ = drawn_ != nullptr;
}

void SplitD3D9::ScreenAsked() {
    if (GetCurrentThreadId() != thread_.load(std::memory_order_acquire)) return;
    asks_ = true;
    asked_ = bothEyes_;
}

HRESULT STDMETHODCALLTYPE SplitD3D9::OnSetState(IDirect3DDevice9* device, D3DRENDERSTATETYPE state, DWORD value) {
    SplitD3D9* const s = g_split;
    if (!s || s->ours_ || device != s->device_) return g_setState(device, state, value);
    const auto at = std::ranges::find(Blend9::kTypes, state);
    if (at == Blend9::kTypes.end()) return g_setState(device, state, value);
    if (!s->over_) return g_setState(device, state, value);
    DWORD& theirs = s->theirs_.v[static_cast<std::size_t>(at - Blend9::kTypes.begin())];
    const Blend9 before = s->theirs_.ForLayer();
    theirs = value;
    const Blend9 now = s->theirs_.ForLayer();
    for (std::size_t i = 0; i < Blend9::kStates; ++i)
        if (now.v[i] != before.v[i])
            if (const HRESULT set = g_setState(device, Blend9::kTypes[i], now.v[i]); FAILED(set)) return set;
    return D3D_OK;
}

// The left eye's picture is the screen's size in 3D, and the lens's for a player inside the game. The game's own copy goes
// on without it where Direct3D refuses.
void SplitD3D9::PutBehind() {
    const auto eyes = Picture(drawn_);
    const RECT left = CutToShape(static_cast<LONG>((eyes->width - eyes->beside) / 2), static_cast<LONG>(eyes->height), static_cast<UINT>(used_.cx), static_cast<UINT>(used_.cy));
    const bool same = left.right - left.left == used_.cx && left.bottom - left.top == used_.cy;
    const RECT there{0, 0, used_.cx, used_.cy};
    g_stretch(device_, drawn_, &left, screen_, &there, same ? D3DTEXF_NONE : D3DTEXF_LINEAR);
}

// A HUD that blurs what is behind it reads the back buffer, and finds the scene there as it does without 3D.
HRESULT STDMETHODCALLTYPE SplitD3D9::OnStretch(IDirect3DDevice9* device, IDirect3DSurface9* from, const RECT* fromPart, IDirect3DSurface9* to,
                                               const RECT* toPart, D3DTEXTUREFILTERTYPE filter) {
    SplitD3D9* const s = g_split;
    if (!s || s->ours_ || device != s->device_) return g_stretch(device, from, fromPart, to, toPart, filter);
    RECT there;
    if (to == s->screen_ && s->SceneEndsInScreen()) {
        to = s->drawn_ = s->eyes_;
        const D3DVIEWPORT9 all = s->All(to);
        const auto x = static_cast<LONG>(all.X);
        if (toPart && (toPart->left || toPart->top || toPart->right != s->used_.cx || toPart->bottom != s->used_.cy))
            there = {toPart->left + x, toPart->top, toPart->right + x, toPart->bottom};
        else there = {x, 0, x + static_cast<LONG>(all.Width), static_cast<LONG>(all.Height)};
        toPart = &there;
    }
    if (to) s->SceneCopied(to, toPart);
    if (!s->drawn_) return g_stretch(device, from, fromPart, to, toPart, filter);
    if (from == s->screen_ && !std::exchange(s->behind_, true)) s->PutBehind();
    return g_stretch(device, from, fromPart, to == s->screen_ ? s->layer_.Get() : to, toPart, filter);
}

bool SplitD3D9::Switch(bool on) {
    // All in one go, as MinHook stops every thread of the game for each.
    const auto queue = on ? &MH_QueueEnableHook : &MH_QueueDisableHook;
    return std::ranges::all_of(hooks_, [&](void* h) { return queue(h) == MH_OK; }) && MH_ApplyQueued() == MH_OK;
}

void SplitD3D9::Hook(IDirect3DDevice9* device) {
    void** const vtable = *reinterpret_cast<void***>(device);
    if (hooks_.empty()) {
        const auto hook = [&](std::size_t slot, auto* ours, auto& theirs, const char* name) {
            if (MH_CreateHook(vtable[slot], reinterpret_cast<void*>(ours), reinterpret_cast<void**>(&theirs)) != MH_OK) {
                RemoveHooks();
                throw std::runtime_error(std::string("3D: ") + name + " could not be hooked");
            }
            hooks_.push_back(vtable[slot]);
        };
        hook(kStretchSlot, &OnStretch, g_stretch, "StretchRect");
        hook(kSetTargetSlot, &OnSetTarget, g_setTarget, "SetRenderTarget");
        hook(kSetViewportSlot, &OnSetViewport, g_setViewport, "SetViewport");
        hook(kSetStateSlot, &OnSetState, g_setState, "SetRenderState");
        hook(kSetScissorSlot, &OnSetScissor, g_setScissor, "SetScissorRect");
    }
    if (!Switch(true)) {
        Switch(false);
        throw std::runtime_error("3D: the hooks on the Direct3D 9 device could not be put in");
    }
    hooked_ = true;
}

void SplitD3D9::RemoveHooks() {
    for (void* const h : hooks_) MH_RemoveHook(h);
    hooks_.clear();
    g_setViewport = nullptr;
}

void SplitD3D9::Unhook() {
    if (!hooked_) return;
    Switch(false);
    hooked_ = false;
}

void SplitD3D9::ClearLayer() {
    // Clear would take the game's other render targets along.
    Check(device_->ColorFill(layer_.Get(), nullptr, 0), "ColorFill (the HUD's layer)");
}

void SplitD3D9::MatchLayer(IDirect3DSurface9* screen) {
    D3DSURFACE_DESC desc;
    Check(screen->GetDesc(&desc), "GetDesc (the screen)");
    if (desc.MultiSampleType != D3DMULTISAMPLE_NONE) throw std::runtime_error("3D: the game's back buffer is multisampled");
    if (layer_ && layerDesc_.Width == desc.Width && layerDesc_.Height == desc.Height) return;
    layer_.Reset();
    Check(device_->CreateRenderTarget(desc.Width, desc.Height, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &layer_, nullptr), "CreateRenderTarget (the HUD's layer)");
    layerDesc_ = desc;
    ClearLayer();
}

IDirect3DSurface9* TopLeft(IDirect3DDevice9* device, IDirect3DSurface9* of, SIZE size, ComPtr<IDirect3DSurface9>& part) {
    D3DSURFACE_DESC desc, had{};
    Check(of->GetDesc(&desc), "GetDesc (a picture to take a part of)");
    const UINT width = static_cast<UINT>(size.cx), height = static_cast<UINT>(size.cy);
    if (desc.Width == width && desc.Height == height) {
        part.Reset();
        return of;
    }
    if (part) Check(part->GetDesc(&had), "GetDesc (a picture's part)");
    if (had.Width != width || had.Height != height || had.Format != desc.Format) {
        part.Reset();
        Check(device->CreateRenderTarget(width, height, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &part, nullptr), "CreateRenderTarget (a picture's part)");
    }
    const RECT used{0, 0, size.cx, size.cy};
    Check(device->StretchRect(of, &used, part.Get(), nullptr, D3DTEXF_NONE), "StretchRect (a picture's part)");
    return part.Get();
}

std::optional<SplitD3D9::Pictures> SplitD3D9::Presenting(IDirect3DDevice9* device, IDirect3DSurface9* screen) {
    ours_ = true;
    thread_.store(GetCurrentThreadId(), std::memory_order_release);
    std::optional<Pictures> frame;
    if (drawn_) {
        const auto eyes = Picture(drawn_);
        frame = Pictures{TopLeft(device, drawn_, {static_cast<LONG>(eyes->width - eyes->beside), static_cast<LONG>(eyes->height)}, part_),
                         TopLeft(device, layer_.Get(), used_, hudPart_), apart_ && !second_, apart_ ? nullptr : drawn_};
    }
    for (Watched& w : watched_) w.idle = w.surface.Get() == drawn_ ? 0 : w.idle + 1;
    std::erase_if(watched_, [&](const Watched& w) { return !w.wanted && w.idle > kIdleFrames; });
    {
        const std::lock_guard<std::mutex> hold(lock_);
        if (unwatch_ || !coming_.empty())
            for (Watched& w : watched_) w.wanted = false;
        unwatch_ = false;
        std::ranges::move(coming_, std::back_inserter(watched_));
        coming_.clear();
        views_ = viewsComing_;
        screenSize_ = screenComing_;
    }
    eyes_ = nullptr;
    if (!watched_.empty()) {
        const Watched& last = watched_.back();
        eyes_ = last.surface.Get();
        eyesWidth_ = last.width - last.beside, eyesHeight_ = last.height;
    }
    if (watched_.empty()) {
        Unhook();
        layer_.Reset();
        part_.Reset();
        hudPart_.Reset();
        return frame;
    }
    if (hooked_ && device_ != device) Unhook();
    device_ = device;
    const IDirect3DSurface9* const known = std::exchange(screen_, screen);
    const ComPtr<IDirect3DSurface9> before = layer_;
    MatchLayer(screen);
    used_ = ScreenIn(layerDesc_);
    // A back buffer this did not know had the frame's HUD drawn into it.
    if (known != screen_ || before != layer_) frame.reset();
    if (!hooked_) Hook(device);
    const std::lock_guard<std::mutex> hold(lock_);
    if (coming_.empty() && !unwatch_ && watched_.back().wanted) ready_.store(true, std::memory_order_release);
    return frame;
}

// The engine takes its back buffer to be bound still.
void SplitD3D9::BindScreen() {
    std::optional<KeptRects> rects;
    if (std::exchange(over_, false)) {
        Blend(theirs_);
        rects.emplace(device_);
    } else if (!instead_) {
        return;
    }
    instead_ = false;
    bound_ = nullptr;
    Check(device_->SetRenderTarget(0, screen_), "SetRenderTarget (the screen)");
}

void SplitD3D9::Presented() {
    const struct Next {
        SplitD3D9& split;
        ~Next() { split.NextFrame(); }
    } next{*this};
    BindScreen();
    if (drawn_ && layer_) {
        Check(device_->ColorFill(drawn_, nullptr, 0), "ColorFill (the eyes)");
        ClearLayer();
    }
}

void SplitD3D9::Between(std::function<void()> leftDone, std::function<void()> frameDone) {
    onLeftDone_ = std::move(leftDone);
    onFrameDone_ = std::move(frameDone);
}

void SplitD3D9::NextFrame() {
    if (onFrameDone_) onFrameDone_();
    drawn_ = nullptr;
    scene_.Reset(), other_.Reset();
    swaps_ = onScene_ = leftDone_ = stepBeside_ = false;
    step_ = nullptr;
    whole_ = second_ = sceneBound_ = bothEyes_ = direct_ = asked_ = behind_ = ours_ = false;
}

void SplitD3D9::LetGo() {
    ours_ = true;
    // The reset fails while one of ours is bound. A lost device may refuse this and is reset all the same.
    const bool over = std::exchange(over_, false), instead = std::exchange(instead_, false);
    if (over) Blend(theirs_);
    if (over || instead) device_->SetRenderTarget(0, screen_);
    Unhook();
    watched_.clear();
    layer_.Reset();
    part_.Reset();
    hudPart_.Reset();
    screen_ = eyes_ = bound_ = nullptr;
    NextFrame();
    Unwatch();
}

}  // namespace uht::stereo
