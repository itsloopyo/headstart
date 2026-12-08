// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "head_hide.h"

#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include <MinHook.h>
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "game.h"

namespace uht::asobo::head_hide {
namespace {
namespace hooks = ::cameraunlock::hooks;
namespace log = ::cameraunlock::logging;
using Microsoft::WRL::ComPtr;

// ID3D11DeviceContext's methods, by their place in its vtable (d3d11.h).
constexpr int kVSSetShaderResources = 25, kOMSetRenderTargets = 33, kOMSetRenderTargetsAndUnorderedAccessViews = 34, kExecuteCommandList = 58,
              kClearState = 110, kFinishCommandList = 114;

using SetSrvFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, ID3D11ShaderResourceView* const*);
using SetRtFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*);
using SetRtUavFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*, UINT, UINT,
                                            ID3D11UnorderedAccessView* const*, const UINT*);
using ClearFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*);
using ExecFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11CommandList*, BOOL);
using FinishFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, BOOL, ID3D11CommandList**);

// The immediate context's and the command lists' methods are separate
// functions in d3d11.dll, each hooked on its own.
struct Originals {
    SetSrvFn setSrv = nullptr;
    SetRtFn setRt = nullptr;
    SetRtUavFn setRtUav = nullptr;
    ClearFn clear = nullptr;
};
Originals g_immediate, g_deferred;
ExecFn g_exec = nullptr;
FinishFn g_finish = nullptr;

found::Palette g_layout;
ComPtr<ID3D11Buffer> g_ours;
ComPtr<ID3D11ShaderResourceView> g_oursView;
UINT g_bytes = 0;

// What a frame hid, kept with the frame buffer it filled: the passes that
// draw a frame can run while the next is set up.
struct Hide {
    bool on = false;
    std::uint64_t number = 0;
    std::vector<std::uint32_t> elements;
    std::array<float, 3> place{};
};
struct Frame {
    std::uintptr_t skeleton = 0;
    std::vector<ID3D11Buffer*> buffer;
    std::vector<std::uintptr_t> cpu;
    std::vector<Hide> hide;
};
std::atomic<std::shared_ptr<const Frame>> g_frame;
std::uint64_t g_number = 0;
// Whether any frame buffer's frame hides the head; while none does, every
// call passes straight through. Each time hiding starts again the generation
// moves on, and what a context tracked before is dropped.
std::atomic<bool> g_active{false};
std::atomic<std::uint64_t> g_generation{0};

// A context's state as far as the hide needs it: whether its render targets
// draw colour, the game's skin matrices bound in it (one reference held, so
// it can be bound again), whether ours stand in for them, and the hide whose
// matrices its command stream last filled our buffer with.
struct Context {
    bool colour = false;
    int slot = -1;
    ID3D11ShaderResourceView* game = nullptr;
    ID3D11Resource* resource = nullptr;
    bool ours = false;
    std::uint64_t uploaded = 0;
    std::uint64_t generation = 0;
};
std::mutex g_contextsLock;
std::unordered_map<ID3D11DeviceContext*, Context> g_contexts;
// A command list run on the immediate context may be played through its own
// methods, hooks and all; what it binds is the list's business.
thread_local bool t_playing = false;

std::atomic<std::uintptr_t> g_saidHidden{0};
std::atomic<bool> g_saidUnread{false};

// A context is used by one thread at a time (the game drives its immediate
// context from one render thread: every immediate call in rig runs plague-s4
// and plague-s5 came from one thread), and the map's elements stay put as it
// grows, so only the lookup is locked.
Context& Of(ID3D11DeviceContext* c) {
    std::lock_guard<std::mutex> l(g_contextsLock);
    return g_contexts[c];
}

void Forget(Context& ctx) {
    if (ctx.game) ctx.game->Release();
    ctx.slot = -1;
    ctx.game = nullptr;
    ctx.resource = nullptr;
    ctx.ours = false;
}

// Drops what the context tracked under an earlier generation.
void Current(Context& ctx) {
    const std::uint64_t now = g_generation.load();
    if (ctx.generation == now) return;
    Forget(ctx);
    ctx.uploaded = 0;
    ctx.generation = now;
}

int BufferOf(const Frame& f, const ID3D11Resource* r) {
    for (std::size_t k = 0; k < f.buffer.size(); ++k)
        if (r && r == f.buffer[k]) return static_cast<int>(k);
    return -1;
}

// Fills our buffer, in the context's own command stream, with buffer `k`'s
// skin matrices and the head's folded to its place. False when the game's
// copy does not read.
bool Upload(ID3D11DeviceContext* c, Context& ctx, const Frame& f, int k) {
    const Hide& h = f.hide[k];
    if (ctx.uploaded == h.number) return true;
    thread_local std::vector<std::uint8_t> data;
    data.resize(g_bytes);
    if (!cameraunlock::memory::GuardedMemcpy(data.data(), reinterpret_cast<const void*>(f.cpu[k]), g_bytes)) {
        if (!g_saidUnread.exchange(true)) log::Line("first person: the game's copy of the skin matrices did not read, so the head shows at the eye");
        return false;
    }
    for (const std::uint32_t e : h.elements) {
        for (const std::uint32_t at : {g_layout.current, g_layout.previous}) {
            float* m = reinterpret_cast<float*>(data.data() + std::size_t{e} * g_layout.elementSize + at);
            for (int row = 0; row < 3; ++row) {
                m[row * 4] = m[row * 4 + 1] = m[row * 4 + 2] = 0;
                m[row * 4 + 3] = h.place[row];
            }
        }
    }
    // The whole buffer: a box on a command list is offset wrongly by some drivers.
    c->UpdateSubresource(g_ours.Get(), 0, nullptr, data.data(), 0, 0);
    ctx.uploaded = h.number;
    if (g_saidHidden.exchange(f.skeleton) != f.skeleton)
        log::Line("first person: the head is hidden from the view (%zu skin matrices), its shadows keep it", h.elements.size());
    return true;
}

// Whether the context draws the game's skin matrices, bound in it, with ours.
bool Wanted(ID3D11DeviceContext* c, Context& ctx, const Frame& f) {
    const int k = BufferOf(f, ctx.resource);
    return k >= 0 && ctx.colour && f.hide[k].on && Upload(c, ctx, f, k);
}

void SetSrv(const Originals& o, ID3D11DeviceContext* c, UINT start, UINT n, ID3D11ShaderResourceView* const* views) {
    if (t_playing || !g_active.load() || !views || n > D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT) return o.setSrv(c, start, n, views);
    const std::shared_ptr<const Frame> f = g_frame.load();
    Context& ctx = Of(c);
    Current(ctx);
    if (ctx.slot >= static_cast<int>(start) && ctx.slot < static_cast<int>(start + n)) Forget(ctx);
    ID3D11ShaderResourceView* out[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT];
    for (UINT i = 0; i < n; ++i) {
        out[i] = views[i];
        if (!views[i] || ctx.slot >= 0) continue;
        ID3D11Resource* r = nullptr;
        views[i]->GetResource(&r);
        r->Release();
        if (BufferOf(*f, r) < 0) continue;
        ctx.slot = static_cast<int>(start + i);
        ctx.game = views[i];
        ctx.game->AddRef();
        ctx.resource = r;
        ctx.ours = Wanted(c, ctx, *f);
        if (ctx.ours) out[i] = g_oursView.Get();
    }
    o.setSrv(c, start, n, out);
}

// Where a pass changes between colour and depth alone with the skin matrices
// still bound, the other set is bound in their place.
void Targets(const Originals& o, ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* rtv) {
    if (t_playing || n == D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL) return;
    bool colour = false;
    for (UINT i = 0; i < n && rtv && !colour; ++i) colour = rtv[i] != nullptr;
    Context& ctx = Of(c);
    if (ctx.colour == colour) return;
    ctx.colour = colour;
    if (!g_active.load()) return;
    Current(ctx);
    if (ctx.slot < 0) return;
    const std::shared_ptr<const Frame> f = g_frame.load();
    const bool ours = Wanted(c, ctx, *f);
    if (ours == ctx.ours) return;
    ctx.ours = ours;
    ID3D11ShaderResourceView* view = ours ? g_oursView.Get() : ctx.game;
    o.setSrv(c, static_cast<UINT>(ctx.slot), 1, &view);
}

void STDMETHODCALLTYPE ImmediateSetSrv(ID3D11DeviceContext* c, UINT s, UINT n, ID3D11ShaderResourceView* const* v) { SetSrv(g_immediate, c, s, n, v); }
void STDMETHODCALLTYPE DeferredSetSrv(ID3D11DeviceContext* c, UINT s, UINT n, ID3D11ShaderResourceView* const* v) { SetSrv(g_deferred, c, s, n, v); }
void STDMETHODCALLTYPE ImmediateSetRt(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* r, ID3D11DepthStencilView* d) {
    Targets(g_immediate, c, n, r);
    g_immediate.setRt(c, n, r, d);
}
void STDMETHODCALLTYPE DeferredSetRt(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* r, ID3D11DepthStencilView* d) {
    Targets(g_deferred, c, n, r);
    g_deferred.setRt(c, n, r, d);
}
void STDMETHODCALLTYPE ImmediateSetRtUav(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* r, ID3D11DepthStencilView* d, UINT a, UINT b,
                                         ID3D11UnorderedAccessView* const* u, const UINT* i) {
    Targets(g_immediate, c, n, r);
    g_immediate.setRtUav(c, n, r, d, a, b, u, i);
}
void STDMETHODCALLTYPE DeferredSetRtUav(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* r, ID3D11DepthStencilView* d, UINT a, UINT b,
                                        ID3D11UnorderedAccessView* const* u, const UINT* i) {
    Targets(g_deferred, c, n, r);
    g_deferred.setRtUav(c, n, r, d, a, b, u, i);
}

void Cleared(ID3D11DeviceContext* c) {
    Context& ctx = Of(c);
    ctx.colour = false;
    ctx.uploaded = 0;
    Forget(ctx);
}
void STDMETHODCALLTYPE ImmediateClear(ID3D11DeviceContext* c) {
    g_immediate.clear(c);
    if (!t_playing) Cleared(c);
}
void STDMETHODCALLTYPE DeferredClear(ID3D11DeviceContext* c) {
    g_deferred.clear(c);
    Cleared(c);
}

// With the context's state kept and ours bound, our buffer holds what another
// stream put in it: it is filled again at once, or the game's bound back.
void Refill(const Originals& o, ID3D11DeviceContext* c, Context& ctx) {
    ctx.uploaded = 0;
    if (!ctx.ours || !g_active.load() || ctx.generation != g_generation.load()) return;
    const std::shared_ptr<const Frame> f = g_frame.load();
    const int k = BufferOf(*f, ctx.resource);
    if (k >= 0 && f->hide[k].on && Upload(c, ctx, *f, k)) return;
    ctx.ours = false;
    o.setSrv(c, static_cast<UINT>(ctx.slot), 1, &ctx.game);
}

// A command list leaves its own content in our buffer, and unless the
// context's state is kept, nothing bound.
void STDMETHODCALLTYPE Exec(ID3D11DeviceContext* c, ID3D11CommandList* list, BOOL restore) {
    const bool outer = t_playing;
    t_playing = true;
    g_exec(c, list, restore);
    t_playing = outer;
    if (!restore) Cleared(c);
    else Refill(g_immediate, c, Of(c));
}
// The next command list recorded on the context runs in an order of its own,
// so it fills our buffer again before drawing with it.
HRESULT STDMETHODCALLTYPE Finish(ID3D11DeviceContext* c, BOOL restore, ID3D11CommandList** list) {
    const HRESULT hr = g_finish(c, restore, list);
    if (!restore) Cleared(c);
    else Refill(g_deferred, c, Of(c));
    return hr;
}

// Makes the detour and queues it, so every hook goes in under one freeze of
// the game's threads.
void Hook(void** vtable, int index, void* detour, void** original, const char* what) {
    hooks::InitializeHooksOrThrow();
    hooks::CreateHookOrThrow(vtable[index], detour, original, what);
    if (const MH_STATUS s = MH_QueueEnableHook(vtable[index]); s != MH_OK)
        throw std::runtime_error(std::string(what) + " was not queued: " + MH_StatusToString(s));
}

std::string Hr(HRESULT hr) {
    char text[16];
    std::snprintf(text, sizeof text, "0x%08lX", static_cast<unsigned long>(hr));
    return text;
}

// The skeleton slots `slots` fill these elements, from the skeleton's lists;
// false, with `why`, when the lists do not read as the game keeps them.
bool Elements(std::uintptr_t skeleton, const std::vector<std::uint32_t>& slots, std::vector<std::uint32_t>& out, std::string& why) {
    const std::size_t elements = g_bytes / g_layout.elementSize;
    std::size_t walked = 0;
    for (std::uint32_t list = 0; list < g_layout.listCount; ++list) {
        for (std::uintptr_t e = game::Read<std::uintptr_t>(skeleton + g_layout.lists + 8 * std::uintptr_t{list}).value_or(0); e;
             e = game::Read<std::uintptr_t>(e + g_layout.entryNext).value_or(0)) {
            if (++walked > elements) {
                why = "its skin matrix lists hold more entries than its buffer has matrices";
                return false;
            }
            const auto element = game::Read<std::int32_t>(e + g_layout.entryElement), bone = game::Read<std::int32_t>(e + g_layout.entryBone);
            if (!element || !bone || *element < 0 || static_cast<std::size_t>(*element) >= elements) {
                why = "an entry of its skin matrix lists does not read as one";
                return false;
            }
            if (std::find(slots.begin(), slots.end(), static_cast<std::uint32_t>(*bone)) != slots.end())
                out.push_back(static_cast<std::uint32_t>(*element));
        }
    }
    if (out.empty()) {
        why = "no skin matrix of its lists is the head's";
        return false;
    }
    return true;
}

}  // namespace

void Install(const found::Palette& palette, void* buffer) {
    g_layout = palette;
    auto* theirs = static_cast<ID3D11Buffer*>(buffer);
    D3D11_BUFFER_DESC desc;
    theirs->GetDesc(&desc);
    if (!(desc.MiscFlags & D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) || desc.StructureByteStride != palette.elementSize || desc.Usage != D3D11_USAGE_DEFAULT)
        throw std::runtime_error("the skin matrices' buffer is not a default structured buffer of " + std::to_string(palette.elementSize) + "-byte elements");
    ComPtr<ID3D11Device> device;
    theirs->GetDevice(&device);
    if (const HRESULT hr = device->CreateBuffer(&desc, nullptr, &g_ours); FAILED(hr))
        throw std::runtime_error("our skin matrix buffer was not made: " + Hr(hr));
    D3D11_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format = DXGI_FORMAT_UNKNOWN;
    view.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    view.Buffer.NumElements = desc.ByteWidth / desc.StructureByteStride;
    if (const HRESULT hr = device->CreateShaderResourceView(g_ours.Get(), &view, &g_oursView); FAILED(hr))
        throw std::runtime_error("our skin matrix buffer has no view: " + Hr(hr));
    g_bytes = desc.ByteWidth;

    ComPtr<ID3D11DeviceContext> immediate, deferred;
    device->GetImmediateContext(&immediate);
    if (const HRESULT hr = device->CreateDeferredContext(0, &deferred); FAILED(hr))
        throw std::runtime_error("no command list context to read its methods from: " + Hr(hr));
    void** i = *reinterpret_cast<void***>(immediate.Get());
    void** d = *reinterpret_cast<void***>(deferred.Get());
    Hook(i, kVSSetShaderResources, reinterpret_cast<void*>(&ImmediateSetSrv), reinterpret_cast<void**>(&g_immediate.setSrv), "VSSetShaderResources");
    Hook(i, kOMSetRenderTargets, reinterpret_cast<void*>(&ImmediateSetRt), reinterpret_cast<void**>(&g_immediate.setRt), "OMSetRenderTargets");
    Hook(i, kOMSetRenderTargetsAndUnorderedAccessViews, reinterpret_cast<void*>(&ImmediateSetRtUav), reinterpret_cast<void**>(&g_immediate.setRtUav),
         "OMSetRenderTargetsAndUnorderedAccessViews");
    Hook(i, kClearState, reinterpret_cast<void*>(&ImmediateClear), reinterpret_cast<void**>(&g_immediate.clear), "ClearState");
    Hook(i, kExecuteCommandList, reinterpret_cast<void*>(&Exec), reinterpret_cast<void**>(&g_exec), "ExecuteCommandList");
    // Where a command list's method is the immediate context's own function, its hook covers both.
    const auto both = [&](int index, void* detour, void** original, void* immediateOriginal, const char* what) {
        if (d[index] != i[index]) Hook(d, index, detour, original, what);
        else *original = immediateOriginal;
    };
    both(kVSSetShaderResources, reinterpret_cast<void*>(&DeferredSetSrv), reinterpret_cast<void**>(&g_deferred.setSrv),
         reinterpret_cast<void*>(g_immediate.setSrv), "VSSetShaderResources");
    both(kOMSetRenderTargets, reinterpret_cast<void*>(&DeferredSetRt), reinterpret_cast<void**>(&g_deferred.setRt), reinterpret_cast<void*>(g_immediate.setRt),
         "OMSetRenderTargets");
    both(kOMSetRenderTargetsAndUnorderedAccessViews, reinterpret_cast<void*>(&DeferredSetRtUav), reinterpret_cast<void**>(&g_deferred.setRtUav),
         reinterpret_cast<void*>(g_immediate.setRtUav), "OMSetRenderTargetsAndUnorderedAccessViews");
    both(kClearState, reinterpret_cast<void*>(&DeferredClear), reinterpret_cast<void**>(&g_deferred.clear), reinterpret_cast<void*>(g_immediate.clear),
         "ClearState");
    Hook(d, kFinishCommandList, reinterpret_cast<void*>(&Finish), reinterpret_cast<void**>(&g_finish), "FinishCommandList");
    if (const MH_STATUS s = MH_ApplyQueued(); s != MH_OK)
        throw std::runtime_error(std::string("the Direct3D 11 hooks were not enabled: ") + MH_StatusToString(s));
    log::Line("first person: hooked the Direct3D 11 calls that bind the skin matrices, to hide the head from the view alone");
}

void Set(std::uintptr_t skeleton, const std::vector<std::uint32_t>& slots, const std::array<float, 3>& place) {
    const std::shared_ptr<const Frame> was = g_frame.load();
    auto f = std::make_shared<Frame>(was ? *was : Frame{});
    if (f->hide.empty()) {
        f->buffer.resize(g_layout.bufferCount);
        f->cpu.resize(g_layout.bufferCount);
        f->hide.resize(g_layout.bufferCount);
    }
    // The other buffers' decisions were for another skeleton's buffers.
    if (skeleton && skeleton != f->skeleton)
        for (Hide& other : f->hide) other = Hide{};
    const int k = static_cast<int>(game::Read<std::uint32_t>(game::At(g_layout.counter)).value_or(0) % g_layout.bufferCount);
    Hide& h = f->hide[k];
    h = Hide{false, ++g_number, {}, place};
    if (skeleton) {
        f->skeleton = skeleton;
        bool read = true;
        for (std::uint32_t b = 0; b < g_layout.bufferCount; ++b) {
            const std::uintptr_t z = game::Read<std::uintptr_t>(skeleton + g_layout.buffers + b * std::uintptr_t{g_layout.bufferStride}).value_or(0);
            f->buffer[b] = reinterpret_cast<ID3D11Buffer*>(z ? game::Read<std::uintptr_t>(z + g_layout.gpu).value_or(0) : 0);
            f->cpu[b] = z ? game::Read<std::uintptr_t>(z + g_layout.cpu).value_or(0) : 0;
            read = read && f->buffer[b] && f->cpu[b] && (z ? game::Read<std::uint32_t>(z + g_layout.cpuSize).value_or(0) : 0) == g_bytes;
        }
        std::string why = read ? "" : "its skin matrix buffers do not read, or are not the size of ours";
        h.on = read && Elements(skeleton, slots, h.elements, why);
        // Said again only when the outcome changes.
        static std::uintptr_t saidSkeleton = 0;
        static bool saidOn = true;
        if (skeleton != saidSkeleton || h.on != saidOn) {
            saidSkeleton = skeleton;
            saidOn = h.on;
            if (!h.on) log::Line("first person: the player's skeleton cannot hide its head (%s), so the head shows at the eye", why.c_str());
        }
    }
    const bool active = std::any_of(std::begin(f->hide), std::end(f->hide), [](const Hide& x) { return x.on; });
    g_frame.store(std::move(f));
    if (active && !g_active.load()) g_generation.fetch_add(1);
    g_active.store(active);
}

}  // namespace uht::asobo::head_hide
