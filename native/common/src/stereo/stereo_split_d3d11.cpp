// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_split_d3d11.h"

#include <MinHook.h>
#include <d3d11_4.h>
#include <cameraunlock/logging/file_log.h>

#include <algorithm>
#include <array>
#include <stdexcept>
#include <string>
#include <utility>

#include "stereo_d3d11.h"

namespace uht::stereo {
namespace {

namespace log = cameraunlock::logging;
using Microsoft::WRL::ComPtr;

// ID3D11DeviceContext's, counted from IUnknown's QueryInterface.
constexpr std::size_t kSetTargetsSlot = 33, kCopyPartSlot = 46, kCopySlot = 47, kClearSlot = 50;
// The most functions of one call that are hooked. Windows 11 was seen to use four.
constexpr std::size_t kForms = 8;
// A picture the engine is done with is let go after this many frames that did not draw into it.
constexpr int kIdleFrames = 8;

using SetTargetsFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*);
using ClearFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11RenderTargetView*, const FLOAT[4]);
using CopyFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, ID3D11Resource*);
using CopyPartFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, UINT, UINT, UINT, ID3D11Resource*, UINT, const D3D11_BOX*);
SetTargetsFn g_setTargets[kForms]{};
ClearFn g_clear[kForms]{};
CopyFn g_copy[kForms]{};
CopyPartFn g_copyPart[kForms]{};
SplitD3D11* g_split = nullptr;
// One form of a call may lead to another that is hooked as well, which has nothing left to do. With multithread
// protection another thread may be in a call of its own.
thread_local bool t_passing = false;

void Check(HRESULT hr, const char* what) {
    if (FAILED(hr)) throw std::runtime_error(std::string("3D: ") + what + " failed for the HUD's layer");
}

// The address of what a view is of. Nothing is read through it.
ID3D11Resource* ResourceOf(ID3D11View* view) {
    ComPtr<ID3D11Resource> r;
    view->GetResource(&r);
    return r.Get();
}

// Whether the left half of `eyes` can be copied to `screen` as it is.
bool Copies(ID3D11Texture2D* eyes, ID3D11Texture2D* screen) {
    D3D11_TEXTURE2D_DESC from, to;
    eyes->GetDesc(&from);
    screen->GetDesc(&to);
    return RawFormat(from.Format) == RawFormat(to.Format) && from.Width / 2 == to.Width && from.Height == to.Height;
}

constexpr GUID kGone{0x3c1d7b52, 0x6a0f, 0x4d0e, {0x9b, 0x27, 0x58, 0xe1, 0x04, 0xc6, 0xfa, 0x93}};

// Kept by a back buffer as private data, which Direct3D lets go of as it destroys it.
class Gone final : public IUnknown {
public:
    explicit Gone(std::shared_ptr<std::atomic<bool>> gone) : gone_(std::move(gone)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        *out = iid == __uuidof(IUnknown) ? this : nullptr;
        if (!*out) return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++count_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --count_;
        if (left == 0) {
            gone_->store(true, std::memory_order_release);
            delete this;
        }
        return left;
    }

private:
    ~Gone() = default;
    std::atomic<ULONG> count_{0};
    const std::shared_ptr<std::atomic<bool>> gone_;
};

ID3D11Resource* AsResource(ID3D11Texture2D* t) {
    ComPtr<ID3D11Resource> r;
    t->QueryInterface(IID_PPV_ARGS(&r));
    return r.Get();
}

}  // namespace

SplitD3D11::SplitD3D11() {
    if (g_split) throw std::logic_error("a second SplitD3D11");
    g_split = this;
}

SplitD3D11::~SplitD3D11() {
    Unhook();
    RemoveHooks();
    g_split = nullptr;
}

void SplitD3D11::Watch(ID3D11Texture2D* eyes) {
    const std::lock_guard<std::mutex> hold(lock_);
    coming_.emplace_back(eyes);
    ready_.store(false, std::memory_order_release);
}

void SplitD3D11::Unwatch() {
    const std::lock_guard<std::mutex> hold(lock_);
    coming_.clear();
    unwatch_ = true;
    ready_.store(false, std::memory_order_release);
}

// The view to use in place of `view`, which is `view` itself for everything but the back buffer of a
// frame whose scene is drawn.
ID3D11RenderTargetView* SplitD3D11::InPlaceOf(ID3D11RenderTargetView* view) {
    if (!view) return view;
    ID3D11Resource* const resource = ResourceOf(view);
    for (const Watched& w : watched_)
        if (w.resource == resource) {
            drawn_ = w.texture.Get();
            return view;
        }
    if (!drawn_ || resource != screen_) return view;
    if (!behind_) PutBehind(static_cast<ID3D11Texture2D*>(resource));
    hudOver_ = true;
    D3D11_RENDER_TARGET_VIEW_DESC desc;
    view->GetDesc(&desc);
    return IsSrgb(desc.Format) ? srgb_.Get() : plain_.Get();
}

// A HUD that blurs what is behind it reads the back buffer, and finds the scene there as it does without 3D.
void SplitD3D11::PutBehind(ID3D11Texture2D* screen) {
    behind_ = true;
    D3D11_TEXTURE2D_DESC eyes;
    drawn_->GetDesc(&eyes);
    const D3D11_BOX left{0, 0, 0, eyes.Width / 2, eyes.Height, 1};
    if (Copies(drawn_, screen)) {
        context_->CopySubresourceRegion(screen, 0, 0, 0, 0, drawn_, 0, &left);
        return;
    }
    DrawInside([&] {
        behindBy_->Take(CompositorD3D11::Layer::Left, drawn_, left);
        behindBy_->DrawBehind(screen, false);
    });
}

// The engine may be about to read what it has drawn into its back buffer.
void SplitD3D11::PutHudBehind() {
    hudOver_ = false;
    if (gone_->load(std::memory_order_acquire)) return;
    D3D11_TEXTURE2D_DESC eyes;
    drawn_->GetDesc(&eyes);
    DrawInside([&] {
        behindBy_->Take(CompositorD3D11::Layer::Left, drawn_, {0, 0, 0, eyes.Width / 2, eyes.Height, 1});
        behindBy_->Take(CompositorD3D11::Layer::Hud, layer_.Get());
        behindBy_->DrawWithHud(static_cast<ID3D11Texture2D*>(screen_));
    });
}

template <class Call>
void SplitD3D11::DrawInside(const Call& call) {
    ours_ = true;
    try {
        call();
    } catch (...) {
        // Presenting is where it can be thrown.
        failed_ = std::current_exception();
    }
    ours_ = false;
}

// Null for a call that is not the game's own on its immediate context.
SplitD3D11* SplitD3D11::Watching(ID3D11DeviceContext* context) {
    SplitD3D11* const s = g_split;
    return s && !t_passing && !s->ours_ && context == s->context_ ? s : nullptr;
}

template <class Call>
void SplitD3D11::Pass(const Call& call) {
    const bool within = std::exchange(t_passing, true);
    call();
    t_passing = within;
}

template <std::size_t Form>
void STDMETHODCALLTYPE SplitD3D11::OnSetTargets(ID3D11DeviceContext* context, UINT count, ID3D11RenderTargetView* const* views,
                                                ID3D11DepthStencilView* depth) {
    SplitD3D11* const s = Watching(context);
    if (!s || !views || count > D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT) {
        Pass([&] { g_setTargets[Form](context, count, views, depth); });
        return;
    }
    std::array<ID3D11RenderTargetView*, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> to{};
    // Unreal binds nothing before every Present, where the HUD is done and nothing reads it.
    bool elsewhere = false;
    for (UINT i = 0; i < count; ++i) {
        to[i] = s->InPlaceOf(views[i]);
        elsewhere |= views[i] && to[i] == views[i];
    }
    if (elsewhere && s->hudOver_) s->PutHudBehind();
    Pass([&] { g_setTargets[Form](context, count, to.data(), depth); });
}

template <std::size_t Form>
void STDMETHODCALLTYPE SplitD3D11::OnCopy(ID3D11DeviceContext* context, ID3D11Resource* to, ID3D11Resource* from) {
    SplitD3D11* const s = Watching(context);
    if (s && s->hudOver_ && from == s->screen_) s->PutHudBehind();
    Pass([&] { g_copy[Form](context, to, from); });
}

template <std::size_t Form>
void STDMETHODCALLTYPE SplitD3D11::OnCopyPart(ID3D11DeviceContext* context, ID3D11Resource* to, UINT toPart, UINT x, UINT y, UINT z, ID3D11Resource* from,
                                              UINT fromPart, const D3D11_BOX* box) {
    SplitD3D11* const s = Watching(context);
    if (s && s->hudOver_ && from == s->screen_) s->PutHudBehind();
    Pass([&] { g_copyPart[Form](context, to, toPart, x, y, z, from, fromPart, box); });
}

template <std::size_t Form>
void STDMETHODCALLTYPE SplitD3D11::OnClear(ID3D11DeviceContext* context, ID3D11RenderTargetView* view, const FLOAT color[4]) {
    SplitD3D11* const s = Watching(context);
    ID3D11RenderTargetView* const to = s ? s->InPlaceOf(view) : view;
    Pass([&] { g_clear[Form](context, to, color); });
}

bool SplitD3D11::Switch(bool on) {
    // All in one go, as MinHook stops every thread of the game for each.
    const auto queue = on ? &MH_QueueEnableHook : &MH_QueueDisableHook;
    return std::ranges::all_of(hooks_, [&](void* h) { return queue(h) == MH_OK; }) && MH_ApplyQueued() == MH_OK;
}

SplitD3D11::Addresses SplitD3D11::Now(ID3D11DeviceContext* context) {
    void** const table = *reinterpret_cast<void***>(context);
    return {table[kSetTargetsSlot], table[kClearSlot], table[kCopySlot], table[kCopyPartSlot]};
}

bool SplitD3D11::Knows(const Addresses& now) const {
    return std::ranges::all_of(now, [&](void* at) { return std::ranges::find(hooks_, at) != hooks_.end(); });
}

void SplitD3D11::Learn(const Addresses& now) {
    static constexpr const char* kNames[] = {"OMSetRenderTargets", "ClearRenderTargetView", "CopyResource", "CopySubresourceRegion"};
    const auto refuse = [&](std::size_t call, const std::string& why) { throw std::runtime_error(std::string("3D: ") + kNames[call] + why); };
    [&]<std::size_t... Form>(std::index_sequence<Form...>) {
        void* const ours[][kForms] = {{reinterpret_cast<void*>(&OnSetTargets<Form>)...},
                                      {reinterpret_cast<void*>(&OnClear<Form>)...},
                                      {reinterpret_cast<void*>(&OnCopy<Form>)...},
                                      {reinterpret_cast<void*>(&OnCopyPart<Form>)...}};
        void** const theirs[] = {reinterpret_cast<void**>(g_setTargets), reinterpret_cast<void**>(g_clear), reinterpret_cast<void**>(g_copy),
                                 reinterpret_cast<void**>(g_copyPart)};
        for (std::size_t call = 0; call < now.size(); ++call) {
            if (std::ranges::find(hooks_, now[call]) != hooks_.end()) continue;
            const std::size_t form = forms_[call];
            if (form == kForms) refuse(call, " has more forms than there is room for");
            if (const MH_STATUS s = MH_CreateHook(now[call], ours[call][form], &theirs[call][form]); s != MH_OK)
                refuse(call, std::string(" could not be hooked: ") + MH_StatusToString(s));
            hooks_.push_back(now[call]);
            ++forms_[call];
        }
    }(std::make_index_sequence<kForms>());
}

// Direct3D writes a context's table over as it goes. After a Flush it has other addresses for the calls that start a
// new batch, until one of them is made, and all of them change with multithread protection.
void SplitD3D11::Hook(ID3D11Device* device, ID3D11DeviceContext* context) {
    Unhook();
    if (const Addresses now = Now(context); !Knows(now)) {
        const CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, 1, 1, D3D11_BIND_RENDER_TARGET);
        ComPtr<ID3D11Texture2D> spare;
        ComPtr<ID3D11RenderTargetView> view;
        Check(device->CreateTexture2D(&desc, nullptr, &spare), "CreateTexture2D");
        Check(device->CreateRenderTargetView(spare.Get(), nullptr, &view), "CreateRenderTargetView");
        Learn(now);
        context->Flush();
        Learn(Now(context));
        constexpr FLOAT kNothing[4] = {0, 0, 0, 0};
        context->ClearRenderTargetView(view.Get(), kNothing);
        Learn(Now(context));
        ComPtr<ID3D11Multithread> threads;
        const bool guarded = SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&threads))) && threads->GetMultithreadProtected();
        log::Line("3d: %zu of Direct3D 11's functions are hooked, with multithread protection %s", hooks_.size(), guarded ? "on" : "off");
    }
    if (!Switch(true)) {
        Switch(false);
        throw std::runtime_error("3D: the hooks on the immediate context could not be put in");
    }
    hooked_ = true;
}

void SplitD3D11::RemoveHooks() {
    for (void* const h : hooks_) MH_RemoveHook(h);
    hooks_.clear();
    forms_ = {};
}

void SplitD3D11::Unhook() {
    if (!hooked_) return;
    Switch(false);
    hooked_ = false;
}

void SplitD3D11::MatchLayer(ID3D11Device* device, ID3D11Texture2D* screen) {
    D3D11_TEXTURE2D_DESC desc;
    screen->GetDesc(&desc);
    if (desc.SampleDesc.Count > 1) throw std::runtime_error("3D: the game's back buffer is multisampled");
    // Throws for a format that is not handled, here and not in the hook that copies to the back buffer.
    RawFormat(desc.Format);
    if (layer_ && layerDesc_.Width == desc.Width && layerDesc_.Height == desc.Height) return;
    layer_.Reset();
    const CD3D11_TEXTURE2D_DESC layer(DXGI_FORMAT_R8G8B8A8_TYPELESS, desc.Width, desc.Height, 1, 1,
                                      D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
    Check(device->CreateTexture2D(&layer, nullptr, &layer_), "CreateTexture2D");
    const CD3D11_RENDER_TARGET_VIEW_DESC plain(D3D11_RTV_DIMENSION_TEXTURE2D, DXGI_FORMAT_R8G8B8A8_UNORM);
    const CD3D11_RENDER_TARGET_VIEW_DESC srgb(D3D11_RTV_DIMENSION_TEXTURE2D, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    Check(device->CreateRenderTargetView(layer_.Get(), &plain, plain_.ReleaseAndGetAddressOf()), "CreateRenderTargetView");
    Check(device->CreateRenderTargetView(layer_.Get(), &srgb, srgb_.ReleaseAndGetAddressOf()), "CreateRenderTargetView (sRGB)");
    layerDesc_ = layer;
    constexpr FLOAT kNothing[4] = {0, 0, 0, 0};
    context_->ClearRenderTargetView(plain_.Get(), kNothing);
}

void SplitD3D11::Know(ID3D11Texture2D* screen) {
    screen_ = AsResource(screen);
    gone_ = std::make_shared<std::atomic<bool>>(false);
    const ComPtr<Gone> gone = new Gone(gone_);
    Check(screen->SetPrivateDataInterface(kGone, gone.Get()), "SetPrivateDataInterface");
}

std::optional<SplitD3D11::Pictures> SplitD3D11::Presenting(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, bool mirror) {
    ours_ = true;
    if (failed_) std::rethrow_exception(std::exchange(failed_, nullptr));
    std::optional<Pictures> frame;
    if (drawn_) frame = Pictures{drawn_, layer_.Get()};
    for (Watched& w : watched_) w.idle = w.texture.Get() == drawn_ ? 0 : w.idle + 1;
    std::erase_if(watched_, [&](const Watched& w) { return !w.wanted && w.idle > kIdleFrames; });

    {
        const std::lock_guard<std::mutex> hold(lock_);
        if (unwatch_ || !coming_.empty())
            for (Watched& w : watched_) w.wanted = false;
        unwatch_ = false;
        for (ComPtr<ID3D11Texture2D>& t : coming_) {
            ID3D11Resource* const resource = AsResource(t.Get());
            watched_.push_back({std::move(t), resource, true, 0});
        }
        coming_.clear();
    }
    if (watched_.empty()) {
        Unhook();
        // Each view keeps the layer as well.
        plain_.Reset(), srgb_.Reset(), layer_.Reset();
        behindBy_.reset();
        if (std::exchange(screen_, nullptr)) screen->SetPrivateDataInterface(kGone, nullptr);
        return frame;
    }
    context_ = context;
    // A swap chain that was just resized or made again had its HUD drawn into a back buffer this did
    // not know, so there is no layer for that frame.
    const ID3D11Resource* const known = screen_;
    const ComPtr<ID3D11Texture2D> before = layer_;
    MatchLayer(device, screen);
    if (known != AsResource(screen) || gone_->load(std::memory_order_acquire)) Know(screen);
    if (known != screen_ || before != layer_) frame.reset();
    if (!behindBy_) behindBy_ = std::make_unique<CompositorD3D11>(device, context);
    if (mirror && frame && (!behind_ || hudOver_)) {
        PutHudBehind();
        ours_ = true;
        if (failed_) std::rethrow_exception(std::exchange(failed_, nullptr));
    }
    if (!hooked_ || !Knows(Now(context))) Hook(device, context);
    const std::lock_guard<std::mutex> hold(lock_);
    if (coming_.empty() && !unwatch_ && watched_.back().wanted) ready_.store(true, std::memory_order_release);
    return frame;
}

void SplitD3D11::Presented() {
    if (drawn_ && layer_) {
        constexpr FLOAT kNothing[4] = {0, 0, 0, 0};
        context_->ClearRenderTargetView(plain_.Get(), kNothing);
    }
    drawn_ = nullptr;
    behind_ = hudOver_ = false;
    ours_ = false;
}

}  // namespace uht::stereo
