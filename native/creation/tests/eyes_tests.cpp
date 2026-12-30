// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// What 3D and VR keep of each eye, look up in the depth buffer and ask of the swap chain, on Windows' own software
// renderer and a renderer's table laid out as Skyrim's.

#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <set>
#include <vector>

#include "check.h"
#include "aim_projection.h"
#include "creation_aim_depth.h"
#include "creation_history.h"
#include "creation_movies.h"
#include "creation_screen.h"

using namespace uht;
using namespace uht::creation;
using Microsoft::WRL::ComPtr;

namespace {

ComPtr<ID3D11Device> g_device;
ComPtr<ID3D11DeviceContext> g_context;

bool Made(HRESULT hr) {
    CHECK(SUCCEEDED(hr));
    return SUCCEEDED(hr);
}

constexpr float kNear = 15, kFar = 350000;

// What a depth buffer holds of a thing `z` ahead.
float Stored(float z) { return kFar * (z - kNear) / (z * (kFar - kNear)); }

ComPtr<ID3D11ShaderResourceView> DepthOf(const std::vector<float>& ahead, UINT width) {
    std::vector<float> stored;
    for (const float z : ahead) stored.push_back(Stored(z));
    const CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_R32_FLOAT, width, static_cast<UINT>(ahead.size()) / width, 1, 1, D3D11_BIND_SHADER_RESOURCE);
    const D3D11_SUBRESOURCE_DATA data{stored.data(), width * 4, 0};
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;
    if (Made(g_device->CreateTexture2D(&desc, &data, &texture))) Made(g_device->CreateShaderResourceView(texture.Get(), nullptr, &view));
    return view;
}

float Met(ID3D11ShaderResourceView* depth, const AimDepth::Ask& ask) {
    AimDepth looks;
    for (int i = 0; i < 200; ++i) {
        looks.Look(g_device.Get(), g_context.Get(), depth, ask);
        g_context->Flush();
        if (looks.Along()) return *looks.Along();
        Sleep(5);
    }
    return -1;
}

AimDepth::Ask Ahead() {
    AimDepth::Ask ask;
    ask.way = {0, 0, 1};
    ask.edges = {-1, 1, 0.5f, -0.5f};
    ask.zNear = kNear, ask.zFar = kFar, ask.nearest = 50, ask.farthest = 7000;
    return ask;
}

void TestAimMeetsWhatIsDrawn() {
    constexpr UINT kWidth = 64, kHeight = 32;
    std::vector<float> wall(kWidth * kHeight, 700);
    CHECK(std::abs(Met(DepthOf(wall, kWidth).Get(), Ahead()) - 700) < 7);
    // Nothing nearer than the sky.
    CHECK(Met(DepthOf(std::vector<float>(kWidth * kHeight, kFar), kWidth).Get(), Ahead()) == 7000);
    // A hand over the middle hides the wall, and is not what is aimed at.
    std::vector<float> hand = wall;
    for (UINT y = 12; y < 20; ++y)
        for (UINT x = 28; x < 36; ++x) hand[y * kWidth + x] = 30;
    CHECK(Met(DepthOf(hand, kWidth).Get(), Ahead()) == 7000);
    // The aim starts 100 to the left of the eye and passes a post on that side: at 400 ahead it is 0.25 to the left.
    std::vector<float> post = wall;
    for (UINT y = 0; y < kHeight; ++y)
        for (UINT x = 22; x < 26; ++x) post[y * kWidth + x] = 400;
    AimDepth::Ask aside = Ahead();
    aside.from = {-100, 0, 0};
    CHECK(std::abs(Met(DepthOf(post, kWidth).Get(), aside) - 400) < 8);
    // Up is up: a thing in the top half only.
    std::vector<float> top = wall;
    for (UINT y = 0; y < 8; ++y)
        for (UINT x = 0; x < kWidth; ++x) top[y * kWidth + x] = 200;
    AimDepth::Ask up = Ahead();
    const float s = 1 / std::sqrt(1 + 0.4f * 0.4f);
    up.way = {0, 0.4f * s, s};
    CHECK(std::abs(Met(DepthOf(top, kWidth).Get(), up) - 200 / s) < 6);
    up.way = {0, -0.4f * s, s};
    CHECK(std::abs(Met(DepthOf(top, kWidth).Get(), up) - 700 / s) < 12);
}

// A renderer's table of two targets, 1 and 2, and an effect that turns between them.
struct Table {
    static constexpr std::size_t kEntries = 0x18;  // before the first view to read
    struct Entry {
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11RenderTargetView> draw;
        ComPtr<ID3D11ShaderResourceView> read;
    };
    std::array<Entry, 3> made;
    std::array<void*, 6 * 3> slots{};
    std::uint32_t effect[4] = {0, 0, 0, 7};

    explicit Table(UINT size = 4) {
        for (std::size_t i = 0; i < made.size(); ++i) {
            const CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_R8G8B8A8_UNORM, size, size, 1, 1, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
            Entry& e = made[i];
            if (!Made(g_device->CreateTexture2D(&desc, nullptr, &e.texture))) return;
            Made(g_device->CreateRenderTargetView(e.texture.Get(), nullptr, &e.draw));
            Made(g_device->CreateShaderResourceView(e.texture.Get(), nullptr, &e.read));
            slots[i * 6] = e.texture.Get(), slots[i * 6 + 2] = e.draw.Get(), slots[i * 6 + 3] = e.read.Get();
        }
    }
    code::History Found() const {
        code::History h;
        h.flips = {4, 8};
        h.targets = {1, 2};
        h.readAt = kEntries;
        return h;
    }
    std::uintptr_t Base() const { return reinterpret_cast<std::uintptr_t>(slots.data()); }
};

void TestEachEyeHasItsOwnLastPicture() {
    Table t;
    const auto engines = t.slots;
    Histories h(t.Found(), t.Base());
    const auto frame = [&](std::size_t eye) {
        h.Before(t.effect, eye, g_device.Get(), g_context.Get());
        const auto during = t.slots;
        const std::uint32_t was = t.effect[1];
        t.effect[1] = 1 - t.effect[1];
        h.After(t.effect, eye);
        CHECK(t.slots == engines);
        return std::pair{during, was};
    };
    const auto [left, leftFlip] = frame(0);
    CHECK(left == engines && leftFlip == 0);
    const auto [right, rightFlip] = frame(1);
    for (const std::size_t at : {6, 8, 9, 12, 14, 15}) CHECK(right[at] && right[at] != engines[at]);
    CHECK(right[0] == engines[0] && right[2] == engines[2] && right[10] == nullptr);
    // Each eye turns between its own two, whatever the other did in between.
    CHECK(frame(0).second == 1);
    const auto [again, againFlip] = frame(1);
    CHECK(again == right && againFlip == 1 - rightFlip);
    CHECK(frame(0).second == 0);
    CHECK(t.effect[3] == 7);
    // A scope's view has pictures of its own beside both.
    const auto scope = frame(2).first;
    for (const std::size_t at : {6, 8, 9, 12, 14, 15}) CHECK(scope[at] && scope[at] != engines[at] && scope[at] != right[at]);
    CHECK(frame(2).first == scope);

    // Flat frames in between turn the engine's own, and the left eye goes on from there.
    CHECK(frame(1).second != againFlip);
    t.effect[1] = 1 - t.effect[1];
    const std::uint32_t turned = t.effect[1];
    CHECK(frame(0).second == turned);
    frame(1);

    // A flat frame after the right eye goes on as the left eye's.
    const std::uint32_t lefts = t.effect[1];
    frame(1);
    CHECK(t.effect[1] == lefts);

    // The engine makes its pictures anew at another size, and the right eye's follow.
    Table other(8);
    t.slots = other.slots;
    h.Before(t.effect, 1, g_device.Get(), g_context.Get());
    D3D11_TEXTURE2D_DESC follows{};
    static_cast<ID3D11Texture2D*>(t.slots[6])->GetDesc(&follows);
    CHECK(t.slots[6] != other.slots[6] && follows.Width == 8);
    h.After(t.effect, 1);
    CHECK(t.slots == other.slots);
}

// Fallout 4 has one pair and no counts of the effect's own.
void TestAViewWithoutCountsHasItsOwnPictures() {
    Table t;
    code::History found = t.Found();
    found.flips.clear();
    Histories h(found, t.Base());
    CHECK(h.OverView());
    const auto engines = t.slots;
    h.Before(nullptr, 0, g_device.Get(), g_context.Get());
    CHECK(t.slots == engines);
    h.After(nullptr, 0);
    h.Before(nullptr, 1, g_device.Get(), g_context.Get());
    CHECK(t.slots[6] != engines[6] && t.slots[12] != engines[12]);
    h.After(nullptr, 1);
    CHECK(t.slots == engines);
}

// Fallout 4's table has a target where the engine put it, and elsewhere once it has made it anew.
void TestAViewsPicturesAreFoundByTheirNumber() {
    Table t;
    std::array<std::int32_t, 60> places;
    places.fill(-1);
    places[58] = 2, places[59] = 0;
    code::History found = t.Found();
    found.flips.clear();
    found.targets = {58, 59};
    // Both are said from the start of the game's image.
    found.table = 0x1000, found.places = static_cast<std::uint32_t>(found.table + sizeof t.slots);
    std::vector<std::uint8_t> image(found.places + sizeof places);
    auto* const slots = reinterpret_cast<void**>(image.data() + found.table);
    auto* const numbers = reinterpret_cast<std::int32_t*>(image.data() + found.places);
    std::copy(t.slots.begin(), t.slots.end(), slots);
    std::copy(places.begin(), places.end(), numbers);
    Histories h(found, reinterpret_cast<std::uintptr_t>(image.data()));
    const auto others = [&](const std::set<std::size_t>& want) {
        h.Before(nullptr, 1, g_device.Get(), g_context.Get());
        std::set<std::size_t> other;
        for (std::size_t i = 0; i < t.made.size(); ++i)
            if (slots[i * 6] != t.slots[i * 6]) other.insert(i);
        h.After(nullptr, 1);
        return other == want && std::equal(t.slots.begin(), t.slots.end(), slots);
    };
    CHECK(others({0, 2}));
    numbers[58] = 1;
    CHECK(others({0, 1}));
    // The engine's own go back where they were, whatever it has done since.
    h.Before(nullptr, 1, g_device.Get(), g_context.Get());
    numbers[58] = -1, numbers[59] = 2;
    h.After(nullptr, 1);
    CHECK(std::equal(t.slots.begin(), t.slots.end(), slots));
    numbers[58] = 1, numbers[59] = 0;
    // One that the engine has not made is nobody's.
    numbers[59] = -1;
    CHECK(others({1}));
}

void TestPicturesThatAreRefusedLeaveTheEngines() {
    Table t;
    // The second's view is not of its own texture.
    t.slots[2 * 6 + 2] = t.made[0].draw.Get();
    const auto engines = t.slots;
    Histories h(t.Found(), t.Base());
    bool threw = false;
    try {
        h.Before(t.effect, 1, g_device.Get(), g_context.Get());
    } catch (const std::exception&) {
        threw = true;
    }
    CHECK(threw && t.slots == engines);
}

void TestTheDepthBufferIsTheOneOfTheScreensSize() {
    const auto little = DepthOf(std::vector<float>(64, 100), 8), right = DepthOf(std::vector<float>(64, 100), 16);
    std::array<void*, 12> buffers{};
    buffers[1] = little.Get(), buffers[3] = right.Get();
    code::History found;
    Histories none(found, reinterpret_cast<std::uintptr_t>(buffers.data()));
    CHECK(!none.Depth(16, 4));
    found.depthBytes = sizeof(void*);
    Histories h(found, reinterpret_cast<std::uintptr_t>(buffers.data()));
    CHECK(h.Depth(16, 4) == right.Get() && h.Depth(8, 8) == little.Get() && !h.Depth(16, 8));
}

// One camera behind two eyes has in view what either has, whichever way they face and however their edges differ.
void TestOneCameraCoversBothEyes() {
    // The lenses turned out by `cant` radians in all, each eye seeing `outer` to its own side.
    const auto looking = [](Orientation o, double cant, float outer) {
        std::array<Lens, 2> eyes;
        for (int i = 0; i < 2; ++i) {
            const double yaw = 0.6 - (i ? cant : 0);
            SetAxis(eyes[i].at.rot, o, 0, {std::cos(yaw), std::sin(yaw), 0});
            SetAxis(eyes[i].at.rot, o, 1, {0, 0, 1});
            SetAxis(eyes[i].at.rot, o, 2, {std::sin(yaw), -std::cos(yaw), 0});
            double right[3];
            Axis(eyes[0].at.rot, o, 2, right);
            for (int k = 0; k < 3; ++k) eyes[i].at.t[k] = 100 * k + (i ? 4 * right[k] : 0);
        }
        eyes[0].edges = {-outer, 0.9f, 1.1f, -1.2f}, eyes[1].edges = {-0.9f, outer, 1.1f, -1.2f};
        return eyes;
    };
    for (const Orientation o : {Orientation::AxesInColumns, Orientation::AxesInRows})
        for (const double cant : {0.0, 0.1, 0.6}) {
            const std::array<Lens, 2> eyes = looking(o, cant, 1.3f);
            const Lens cover = CoverOf(eyes, o);
            const auto side = static_cast<float>(std::tan(std::atan(1.3) + cant / 2));
            CHECK(std::abs(cover.edges[1] - side) < 1e-3f && std::abs(cover.edges[0] + side) < 1e-3f);
            for (const Lens& eye : eyes)
                for (const int x : {0, 1})
                    for (const int y : {2, 3})
                        for (const double off : {0.0, 10.0, 5000.0}) {
                            const double corner[3] = {off, eye.edges[y] * off, eye.edges[x] * off};
                            double at[3], seen[3];
                            Rotate(eye.at.rot, o, corner, at);
                            for (int k = 0; k < 3; ++k) at[k] += eye.at.t[k] - cover.at.t[k];
                            RotateInverse(cover.at.rot, o, at, seen);
                            constexpr double kSlack = 2e-3;
                            CHECK(seen[0] > 0 && seen[2] >= cover.edges[0] * seen[0] - kSlack && seen[2] <= cover.edges[1] * seen[0] + kSlack &&
                                  seen[1] <= cover.edges[2] * seen[0] + kSlack && seen[1] >= cover.edges[3] * seen[0] - kSlack);
                        }
        }
    // Past a quarter turn to the side no flat edge has it all, and it stays on its own side.
    const Lens wide = CoverOf(looking(Orientation::AxesInColumns, 0.8, 3.1f), Orientation::AxesInColumns);
    CHECK(wide.edges[1] > 11 && wide.edges[1] < 12 && wide.edges[0] < -11 && wide.edges[0] > -12);
}

// A direction through a frustum that is not centred, as the HUD's panel is seen from a head that has moved.
void TestAMarkGoesThroughThePanel() {
    Transform camera{};
    for (int k = 0; k < 3; ++k) camera.rot[k][k] = 1;
    constexpr auto o = Orientation::AxesInColumns;
    double ahead[3], up[3], right[3];
    Axis(camera.rot, o, 0, ahead), Axis(camera.rot, o, 1, up), Axis(camera.rot, o, 2, right);
    const float edges[4] = {-0.5f, 1.5f, 0.25f, -0.75f};
    const auto at = [&](double x, double y) {
        double dir[3], nx = 9, ny = 9;
        for (int k = 0; k < 3; ++k) dir[k] = 10 * (ahead[k] + right[k] * x + up[k] * y);
        CHECK(ProjectBetween(camera, o, edges, dir, nx, ny));
        return std::pair{nx, ny};
    };
    const auto falls = [](std::pair<double, double> a, double x, double y) { return std::abs(a.first - x) < 1e-5 && std::abs(a.second - y) < 1e-5; };
    CHECK(falls(at(0.5, -0.25), 0, 0));
    CHECK(falls(at(1.5, 0.25), 1, 1));
    CHECK(falls(at(-0.5, -0.75), -1, -1));
    CHECK(falls(at(0, 0), -0.5, 0.5));
}

// A swap chain that notes what it is asked.
struct FakeSwap {
    void** methods;
    std::array<void*, 41> own{};
    UINT width = 640, height = 480, asked[2] = {9, 9};
    int resizes = 0;
    bool refuses = false;
    ID3D11Texture2D* buffer = nullptr;
    IUnknown* ofBuffer = nullptr;  // a view of it
    ULONG held = 0;                // how many had that view as the size was changed
    ULONG others = 0;                 // how many have the buffer when nobody of ours does
};
HRESULT STDMETHODCALLTYPE FakeGetBuffer(IDXGISwapChain* swap, UINT, REFIID as, void** out) {
    const auto* s = reinterpret_cast<FakeSwap*>(swap);
    return s->buffer ? s->buffer->QueryInterface(as, out) : DXGI_ERROR_INVALID_CALL;
}
HRESULT STDMETHODCALLTYPE FakeQuery(IUnknown* swap, REFIID, void** out) {
    *out = swap;
    return S_OK;
}
ULONG STDMETHODCALLTYPE FakeRelease(IUnknown*) { return 1; }
HRESULT STDMETHODCALLTYPE FakeGetDesc(IDXGISwapChain* swap, DXGI_SWAP_CHAIN_DESC* desc) {
    const auto* s = reinterpret_cast<FakeSwap*>(swap);
    *desc = {};
    desc->BufferDesc.Width = s->width, desc->BufferDesc.Height = s->height;
    desc->OutputWindow = GetDesktopWindow();
    return S_OK;
}
HRESULT STDMETHODCALLTYPE FakeResize(IDXGISwapChain* swap, UINT, UINT width, UINT height, DXGI_FORMAT, UINT) {
    auto* s = reinterpret_cast<FakeSwap*>(swap);
    s->asked[0] = width, s->asked[1] = height;
    ++s->resizes;
    if (s->ofBuffer) s->ofBuffer->AddRef(), s->held = s->ofBuffer->Release();
    if (s->buffer) {
        s->buffer->AddRef();
        if (s->buffer->Release() > s->others) return DXGI_ERROR_INVALID_CALL;
    }
    if (s->refuses) return E_OUTOFMEMORY;
    s->width = width ? width : 640, s->height = height ? height : 480;
    return S_OK;
}

struct FakeRenderer {
    std::uint32_t window[2] = {640, 480};
    FakeSwap* swap = nullptr;
    // Of four targets: a picture, a copy, and the views to draw into it, to read it, to read the copy and to write into it.
    std::array<IUnknown*, 24> targets{};
    // Depth buffers of two members each, of which the engine lets go up to the first gap, then a cube map.
    std::array<IUnknown*, 8> kept{};
};
ComPtr<ID3D11UnorderedAccessView> Writable() {
    const CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_R8G8B8A8_UNORM, 4, 4, 1, 1, D3D11_BIND_UNORDERED_ACCESS);
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11UnorderedAccessView> view;
    if (Made(g_device->CreateTexture2D(&desc, nullptr, &texture))) Made(g_device->CreateUnorderedAccessView(texture.Get(), nullptr, &view));
    return view;
}
ComPtr<ID3D11RenderTargetView> Drawable() {
    const CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_R8G8B8A8_UNORM, 4, 4, 1, 1, D3D11_BIND_RENDER_TARGET);
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11RenderTargetView> view;
    if (Made(g_device->CreateTexture2D(&desc, nullptr, &texture))) Made(g_device->CreateRenderTargetView(texture.Get(), nullptr, &view));
    return view;
}
ComPtr<IUnknown> PictureOf(ID3D11View* view) {
    ComPtr<ID3D11Resource> of;
    view->GetResource(&of);
    return of;
}
ULONG References(IUnknown* of) {
    of->AddRef();
    return of->Release();
}
std::uint32_t g_drawnAt[2] = {};
UINT g_toldWidth = 0;

// The engine's resize, which does nothing while its window is of the size it knows.
void EngineResize(void* renderer, int) {
    auto* const r = static_cast<FakeRenderer*>(renderer);
    if (r->window[0] == 640 && r->window[1] == 480) return;
    auto* const swap = reinterpret_cast<IDXGISwapChain*>(r->swap);
    swap->ResizeBuffers(0, 0, 0, DXGI_FORMAT_UNKNOWN, 0);
    // Without letting go of the old one.
    if (r->targets[5]) r->targets[5] = Writable().Detach();
    if (r->targets[0]) r->targets[0] = PictureOf(static_cast<ID3D11UnorderedAccessView*>(r->targets[5])).Detach();
    for (std::size_t i = 0; i < r->kept.size(); i += 2) {
        if (!r->kept[i]) continue;
        if (i == 0) r->kept[0]->Release(), r->kept[1]->Release();
        const ComPtr<ID3D11RenderTargetView> made = Drawable();
        r->kept[i] = PictureOf(made.Get()).Detach(), r->kept[i + 1] = ComPtr<IUnknown>(made).Detach();
    }
    // One with a view to draw into it, which it does let go of.
    if (r->targets[20]) {
        r->targets[18]->Release(), r->targets[20]->Release();
        const ComPtr<ID3D11RenderTargetView> made = Drawable();
        r->targets[18] = PictureOf(made.Get()).Detach(), r->targets[20] = ComPtr<IUnknown>(made).Detach();
    }
}
std::uintptr_t EngineFrame(void* renderer, int) {
    DXGI_SWAP_CHAIN_DESC desc;
    reinterpret_cast<IDXGISwapChain*>(static_cast<FakeRenderer*>(renderer)->swap)->GetDesc(&desc);
    g_toldWidth = desc.BufferDesc.Width;
    g_drawnAt[0] = 640, g_drawnAt[1] = 480;
    return 5;
}

// The statics are further from the function than an RVA of this image may say, so the size is reached from there too.
std::uint32_t SizeFrom(std::uintptr_t base) { return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(g_drawnAt) - base); }

void TestTheGameDrawsAtTheHeadsetsSize() {
    FakeSwap swap;
    swap.own[9] = reinterpret_cast<void*>(&FakeGetBuffer), swap.own[12] = reinterpret_cast<void*>(&FakeGetDesc), swap.own[13] = reinterpret_cast<void*>(&FakeResize);
    swap.own[0] = reinterpret_cast<void*>(&FakeQuery), swap.own[2] = reinterpret_cast<void*>(&FakeRelease);
    swap.methods = swap.own.data();
    FakeRenderer renderer;
    renderer.swap = &swap;
    code::ScreenSize found;
    const auto base = reinterpret_cast<std::uintptr_t>(&EngineResize) - 0x1000;
    found.resize = 0x1000;
    found.swapAt = offsetof(FakeRenderer, swap);
    found.size = SizeFrom(base);
    Screen screen(found, std::nullopt, base);
    const auto frame = [&] { return screen.FrameStarts(&renderer, 0, &EngineFrame); };

    CHECK(frame() == 5 && swap.resizes == 0 && !screen.Changed());
    screen.Want(2064, 2208);
    CHECK(frame() == 5 && swap.resizes == 1 && swap.asked[0] == 2064 && swap.asked[1] == 2208);
    CHECK(g_drawnAt[0] == 2064 && g_drawnAt[1] == 2208 && screen.Changed());
    // The engine is told that its back buffer is as large as its window, and nothing of it is left on the swap chain.
    RECT desktop;
    GetClientRect(GetDesktopWindow(), &desktop);
    CHECK(g_toldWidth == static_cast<UINT>(desktop.right));
    CHECK(swap.methods == swap.own.data() && renderer.window[0] == 640 && renderer.window[1] == 480);
    CHECK(frame() == 5 && swap.resizes == 1 && g_drawnAt[0] == 2064);
    // Two sizes that take turns are not followed, and one that lasts is.
    for (int i = 0; i < 300; ++i) {
        screen.Want(i % 2 ? 2064 : 2112, i % 2 ? 2208 : 2304);
        frame();
    }
    CHECK(swap.resizes == 1 && g_drawnAt[0] == 2064);
    for (int i = 0; i < 90; ++i) {
        screen.Want(2112, 2304);
        frame();
    }
    CHECK(swap.resizes == 2 && g_drawnAt[0] == 2112);
    screen.Want(0, 0);
    CHECK(frame() == 5 && swap.resizes == 3 && swap.width == 640 && g_drawnAt[0] == 640 && !screen.Changed());
    CHECK(frame() == 5 && swap.resizes == 3 && g_toldWidth == 640);

    // Refused, it is not asked again and the game keeps drawing at the size it has.
    swap.refuses = true;
    screen.Want(4000, 4000);
    CHECK(frame() == 5 && swap.resizes == 4 && swap.width == 640 && g_drawnAt[0] == 640 && !screen.Changed());
    screen.Want(4000, 4000);
    CHECK(frame() == 5 && swap.resizes == 4 && g_drawnAt[0] == 640);

    // Refused while it draws at another headset's size, it stays at that one and still goes back.
    swap.refuses = false;
    screen.Want(2064, 2208);
    CHECK(frame() == 5 && swap.resizes == 5 && g_drawnAt[0] == 2064);
    swap.refuses = true;
    for (int i = 0; i < 90; ++i) {
        screen.Want(3000, 3000);
        frame();
    }
    CHECK(swap.resizes == 6 && swap.width == 2064 && g_drawnAt[0] == 2064 && screen.Changed());
    // The way back refused is asked for again, now and then, and is not forgotten.
    const auto back = [&](int frames) {
        for (int i = 0; i < frames; ++i) {
            screen.Want(0, 0);
            frame();
        }
    };
    back(100);
    CHECK(swap.resizes == 7 && screen.Changed() && g_drawnAt[0] == 2064);
    swap.refuses = false;
    back(100);
    CHECK(swap.resizes == 8 && swap.width == 640 && !screen.Changed() && g_drawnAt[0] == 640);
}

struct Tiles {
    void* renderer;
    std::uint32_t bytes, count;
    bool writes, let;
};
std::array<Tiles, 8> g_tiles;
std::size_t g_tilesMade = 0;
char g_tilesRenderer;
void* g_tilesAt[2] = {};
void* MakeTiles(void* renderer, std::uint32_t bytes, std::uint32_t count, bool writes, bool, const void* data, bool, bool) {
    CHECK(!data && g_tilesMade < g_tiles.size());
    g_tiles[g_tilesMade] = {renderer, bytes, count, writes, false};
    return &g_tiles[g_tilesMade++];
}
void ReleaseTiles(void* renderer, void* buffer) {
    CHECK(renderer == &g_tilesRenderer && !static_cast<Tiles*>(buffer)->let);
    static_cast<Tiles*>(buffer)->let = true;
}

// In Fallout 4 the lamps lit only the top of a headset's picture that is larger than the game's window.
void TestEveryTileOfTheHeadsetsPictureHasItsLights() {
    FakeSwap swap;
    swap.own[9] = reinterpret_cast<void*>(&FakeGetBuffer), swap.own[12] = reinterpret_cast<void*>(&FakeGetDesc), swap.own[13] = reinterpret_cast<void*>(&FakeResize);
    swap.own[0] = reinterpret_cast<void*>(&FakeQuery), swap.own[2] = reinterpret_cast<void*>(&FakeRelease);
    swap.methods = swap.own.data();
    FakeRenderer renderer;
    renderer.swap = &swap;
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto rva = [&](auto* at) { return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(at) - base); };
    code::ScreenSize found;
    found.resize = rva(&EngineResize), found.size = rva(&g_drawnAt[0]), found.swapAt = offsetof(FakeRenderer, swap);
    code::LightTiles tiles;
    tiles.renderer = rva(&g_tilesRenderer), tiles.make = rva(&MakeTiles), tiles.release = rva(&ReleaseTiles);
    tiles.buffers = {{rva(&g_tilesAt[0]), 0x200}, {rva(&g_tilesAt[1]), 8}};
    Screen screen(found, tiles, base);
    const auto frame = [&](UINT width, UINT height) {
        screen.Want(width, height);
        screen.FrameStarts(&renderer, 0, &EngineFrame);
    };
    // With tiled lighting off there are none, and none are made.
    frame(2064, 2204), frame(0, 0);
    CHECK(g_tilesMade == 0 && !g_tilesAt[0] && !g_tilesAt[1]);

    for (int i = 0; i < 2; ++i) g_tilesAt[i] = MakeTiles(&g_tilesRenderer, i ? 8 : 0x200, 80 * 60, true, false, nullptr, false, false);
    frame(2064, 2204), frame(2064, 2204);
    CHECK(g_tilesMade == 4 && g_tilesAt[0] == &g_tiles[2] && g_tilesAt[1] == &g_tiles[3] && g_tiles[0].let && g_tiles[1].let);
    for (int i = 0; i < 2; ++i) {
        const Tiles& now = g_tiles[2 + i];
        CHECK(now.renderer == &g_tilesRenderer && now.bytes == (i ? 8u : 0x200u) && now.count == 258 * 276 && now.writes && !now.let);
    }
    // Back at the window's size they are as they were.
    frame(0, 0), frame(0, 0);
    CHECK(g_tilesMade == 6 && g_tiles[4].count == 80 * 60 && g_tiles[5].count == 80 * 60 && g_tiles[2].let && g_tiles[3].let && !g_tiles[4].let && !g_tiles[5].let);
}

struct FakeMovie {
    Movies::Viewport view{};
    int set = 0;
};
void GetView(const void* movie, Movies::Viewport* view) { *view = static_cast<const FakeMovie*>(movie)->view; }
void SetView(void* movie, const Movies::Viewport* view) { static_cast<FakeMovie*>(movie)->view = *view, ++static_cast<FakeMovie*>(movie)->set; }
float g_cursor[8];
void* g_cursorAt = g_cursor;

void TestMenusFillTheHeadsetsPictureInTheWindowsShape() {
    using Size = Movies::Size;
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto rva = [&](auto* at) { return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(at) - base); };
    code::MovieViews found;
    found.get = rva(&GetView), found.set = rva(&SetView), found.cursor = rva(&g_cursorAt), found.cursorAt = 4;
    Movies movies(found, base);
    const auto movie = [](Size picture, Size at, Size size) {
        FakeMovie m;
        m.view.picture = picture, m.view.at = at, m.view.size = size, m.view.rest[4] = 77;
        return m;
    };
    const auto near1 = [](Size a, Size b) { return std::abs(a[0] - b[0]) <= 1 && std::abs(a[1] - b[1]) <= 1; };
    const auto is = [&](const FakeMovie& m, Size picture, Size at, Size size) {
        return m.view.picture == picture && near1(m.view.at, at) && near1(m.view.size, size) && m.view.rest[4] == 77;
    };
    const auto pointer = [](std::array<float, 6> want) {
        for (std::size_t i = 0; i < want.size(); ++i)
            if (std::fabs(g_cursor[i + 1] - want[i]) > 0.1f) return false;
        return g_cursor[0] == 3 && g_cursor[7] == 5;
    };
    const Size window{1280, 720}, headset{2064, 2208};
    FakeMovie hud = movie(window, {0, 0}, window), part = movie(window, {640, 360}, {320, 180}), own = movie({876, 700}, {0, 0}, {876, 700});
    const float cursor[] = {3, 640, 360, 0, 0, 1280, 720, 5};
    std::copy(std::begin(cursor), std::end(cursor), g_cursor);

    // Nothing is touched while the game has always drawn at its window's size.
    movies.SizeIs({}, {});
    movies.Shown(&hud);
    CHECK(!movies.Changed() && hud.set == 0);

    movies.SizeIs(headset, window);
    movies.Shown(&hud), movies.Shown(&part), movies.Shown(&own);
    CHECK((movies.Pointer(640, 360) == Size{1032, 1104}) && (movies.Pointer(0, 720) == Size{0, 1685}) && (movies.Pointer(-1, -1) == Size{-1, -1}));
    CHECK((movies.Inside() == std::array{0, 524, 2064, 1685}));
    CHECK(movies.Changed() && is(hud, headset, {0, 523}, {2064, 1161}) && is(part, headset, {1032, 1104}, {516, 290}));
    // One that draws into a picture of its own keeps it.
    CHECK(own.set == 0);
    CHECK(pointer({1032, 580.5f, 0, 0, 2064, 1161}));
    movies.SizeIs(headset, window);
    movies.Shown(&hud), movies.Shown(&part);
    CHECK(hud.set == 1 && part.set == 1 && pointer({1032, 580.5f, 0, 0, 2064, 1161}));
    // One that is loaded meanwhile is handed all of the picture by the game.
    FakeMovie late = movie(headset, {0, 0}, headset);
    movies.Shown(&late), movies.Shown(&late);
    CHECK(late.set == 1 && is(late, headset, {0, 523}, {2064, 1161}));

    // What shades the whole picture has all of it, whatever its shape, and so has one that was in the middle.
    FakeMovie shade = movie(window, {0, 0}, window), boxed = movie(headset, {0, 523}, {2064, 1161});
    movies.Shown(&shade, true), movies.Shown(&boxed, true);
    CHECK(is(shade, headset, {0, 0}, headset) && is(boxed, headset, {0, 0}, headset));
    movies.Shown(&shade, true), movies.Shown(&boxed, true);
    CHECK(shade.set == 1 && boxed.set == 1);

    // Another size, wider than the window is.
    movies.SizeIs({3000, 1000}, window);
    movies.Shown(&late);
    CHECK(is(late, {3000, 1000}, {611, 0}, {1778, 1000}));

    // The way back, also for those that were not shown for a while.
    movies.SizeIs(window, window);
    movies.Shown(&hud), movies.Shown(&late), movies.Shown(&part), movies.Shown(&shade), movies.Shown(&boxed, true);
    CHECK(is(shade, window, {0, 0}, window) && is(boxed, window, {0, 0}, window));
    CHECK(is(hud, window, {0, 0}, window) && is(late, window, {0, 0}, window) && is(part, window, {640, 360}, {320, 180}));
    CHECK(pointer({640, 360, 0, 0, 1280, 720}));
}

void TestThePicturesTheEngineForgetsAreLetGoOf() {
    FakeSwap swap;
    swap.own[9] = reinterpret_cast<void*>(&FakeGetBuffer), swap.own[12] = reinterpret_cast<void*>(&FakeGetDesc), swap.own[13] = reinterpret_cast<void*>(&FakeResize);
    swap.own[0] = reinterpret_cast<void*>(&FakeQuery), swap.own[2] = reinterpret_cast<void*>(&FakeRelease);
    swap.methods = swap.own.data();
    FakeRenderer renderer;
    renderer.swap = &swap;
    const ComPtr<ID3D11UnorderedAccessView> old = Writable(), stays = Writable();
    renderer.targets[5] = ComPtr<IUnknown>(old).Detach(), renderer.targets[11] = ComPtr<IUnknown>(stays).Detach();
    renderer.targets[0] = PictureOf(old.Get()).Detach();
    CHECK(References(old.Get()) == 2 && References(stays.Get()) == 2);
    // Somebody else's, whom the engine still has: `old` is held by this test as well.
    code::ScreenSize found;
    const auto base = reinterpret_cast<std::uintptr_t>(&EngineResize) - 0x1000;
    found.resize = 0x1000, found.swapAt = offsetof(FakeRenderer, swap);
    found.size = SizeFrom(base);
    found.targetsAt = offsetof(FakeRenderer, targets) + 3 * sizeof(void*), found.targets = 4;
    Screen screen(found, std::nullopt, base);
    screen.Want(2064, 2208);
    screen.FrameStarts(&renderer, 0, &EngineFrame);
    CHECK(References(old.Get()) == 2 && References(stays.Get()) == 2);

    // Nobody but the engine's lost pointer has the next: a note on its picture says when it goes.
    struct Note final : IUnknown {
        ULONG references = 1;
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
        ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
        ULONG STDMETHODCALLTYPE Release() override { return --references; }
    } note;
    static constexpr GUID kNote = {0x5b1b0c2e, 0x7a1d, 0x4c55, {0x9e, 0x11, 0x20, 0x31, 0x42, 0x53, 0x64, 0x75}};
    static_cast<ID3D11Texture2D*>(renderer.targets[0])->SetPrivateDataInterface(kNote, &note);
    CHECK(note.references == 2);
    screen.Want(0, 0);
    screen.FrameStarts(&renderer, 0, &EngineFrame);
    g_context->Flush();
    CHECK(note.references == 1 && References(stays.Get()) == 2);

    // Nor one that only the table has and the engine has not made anew, or that it still has in another entry.
    renderer.targets[17] = Writable().Detach();
    static_cast<ID3D11UnorderedAccessView*>(renderer.targets[17])->SetPrivateDataInterface(kNote, &note);
    static_cast<ID3D11Texture2D*>(renderer.targets[0])->SetPrivateDataInterface(kNote, &note);
    IUnknown* const shared = renderer.targets[19] = renderer.targets[0];
    CHECK(note.references == 3);
    screen.Want(2064, 2208);
    screen.FrameStarts(&renderer, 0, &EngineFrame);
    g_context->Flush();
    CHECK(note.references == 3 && renderer.targets[0] != shared);
    shared->Release(), renderer.targets[17]->Release();
    renderer.targets[0]->Release(), renderer.targets[5]->Release(), renderer.targets[11]->Release();
}

void TestDepthBuffersAfterAGapAreLetGoOf() {
    FakeSwap swap;
    swap.own[9] = reinterpret_cast<void*>(&FakeGetBuffer), swap.own[12] = reinterpret_cast<void*>(&FakeGetDesc), swap.own[13] = reinterpret_cast<void*>(&FakeResize);
    swap.own[0] = reinterpret_cast<void*>(&FakeQuery), swap.own[2] = reinterpret_cast<void*>(&FakeRelease);
    swap.methods = swap.own.data();
    FakeRenderer renderer;
    renderer.swap = &swap;
    struct Note final : IUnknown {
        ULONG references = 1;
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
        ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
        ULONG STDMETHODCALLTYPE Release() override { return --references; }
    };
    std::array<Note, 8> notes;
    static constexpr GUID kNote = {0x5b1b0c2e, 0x7a1d, 0x4c55, {0x9e, 0x11, 0x20, 0x31, 0x42, 0x53, 0x64, 0x75}};
    for (const std::size_t i : {0, 4, 6}) {
        const ComPtr<ID3D11RenderTargetView> made = Drawable();
        renderer.kept[i] = PictureOf(made.Get()).Detach(), renderer.kept[i + 1] = ComPtr<IUnknown>(made).Detach();
        for (const std::size_t member : {i, i + 1}) static_cast<ID3D11DeviceChild*>(renderer.kept[member])->SetPrivateDataInterface(kNote, &notes[member]);
    }
    // Somebody else has the cube map as well, and one that the engine lets go of itself, and keeps them.
    const ComPtr<IUnknown> held = renderer.kept[7], heldToo = renderer.kept[1];
    code::ScreenSize found;
    const auto base = reinterpret_cast<std::uintptr_t>(&EngineResize) - 0x1000;
    found.resize = 0x1000, found.swapAt = offsetof(FakeRenderer, swap);
    found.size = SizeFrom(base);
    found.targetsAt = offsetof(FakeRenderer, targets) + 3 * sizeof(void*), found.targets = 4;
    found.keptAt = offsetof(FakeRenderer, kept), found.kept = 8;
    Screen screen(found, std::nullopt, base);
    screen.Want(2064, 2208);
    screen.FrameStarts(&renderer, 0, &EngineFrame);
    g_context->Flush();
    for (const std::size_t i : {4, 5}) CHECK(notes[i].references == 1);
    CHECK(notes[7].references == 2 && notes[1].references == 2 && References(heldToo.Get()) == 1);
    for (IUnknown* const now : renderer.kept)
        if (now) now->Release();
}

void TestTheWindowsPictureIsFreeAsItsSizeChanges() {
    FakeSwap swap;
    swap.own[9] = reinterpret_cast<void*>(&FakeGetBuffer), swap.own[12] = reinterpret_cast<void*>(&FakeGetDesc), swap.own[13] = reinterpret_cast<void*>(&FakeResize);
    swap.own[0] = reinterpret_cast<void*>(&FakeQuery), swap.own[2] = reinterpret_cast<void*>(&FakeRelease);
    swap.methods = swap.own.data();
    FakeRenderer renderer;
    renderer.swap = &swap;
    const ComPtr<ID3D11UnorderedAccessView> buffers = Writable();
    ComPtr<ID3D11Texture2D> buffer;
    PictureOf(buffers.Get()).As(&buffer);
    swap.buffer = buffer.Get(), swap.ofBuffer = buffers.Get(), swap.others = References(buffer.Get());
    renderer.targets[17] = buffers.Get();
    // As the right eye's last pictures keep the engine's: the only one left to have it once the engine lets go.
    const ComPtr<ID3D11RenderTargetView> drawn = Drawable();
    ComPtr<IUnknown> kept = PictureOf(drawn.Get());
    renderer.targets[18] = ComPtr<IUnknown>(kept).Detach(), renderer.targets[20] = ComPtr<IUnknown>(drawn).Detach();
    code::ScreenSize found;
    const auto base = reinterpret_cast<std::uintptr_t>(&EngineResize) - 0x1000;
    found.resize = 0x1000, found.swapAt = offsetof(FakeRenderer, swap);
    found.size = SizeFrom(base);
    found.targetsAt = offsetof(FakeRenderer, targets) + 3 * sizeof(void*), found.targets = 4;
    Screen screen(found, std::nullopt, base);
    CHECK(References(kept.Get()) == 2);
    screen.Want(2064, 2208);
    screen.FrameStarts(&renderer, 0, &EngineFrame);
    CHECK(swap.resizes == 1 && swap.held == 1 && swap.width == 2064);
    kept->AddRef();
    CHECK(kept->Release() == 1 && References(drawn.Get()) == 1);
    renderer.targets[18]->Release(), renderer.targets[20]->Release();
}

void TestAPictureStandsInForOneThatIsHeld() {
    FakeSwap swap;
    swap.own[9] = reinterpret_cast<void*>(&FakeGetBuffer), swap.own[12] = reinterpret_cast<void*>(&FakeGetDesc), swap.own[13] = reinterpret_cast<void*>(&FakeResize);
    swap.own[0] = reinterpret_cast<void*>(&FakeQuery), swap.own[2] = reinterpret_cast<void*>(&FakeRelease);
    swap.methods = swap.own.data();
    FakeRenderer renderer;
    renderer.swap = &swap;
    RECT desktop;
    GetClientRect(GetDesktopWindow(), &desktop);
    swap.width = static_cast<UINT>(desktop.right), swap.height = static_cast<UINT>(desktop.bottom);
    const CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_R8G8B8A8_UNORM, swap.width, swap.height, 1, 1, D3D11_BIND_RENDER_TARGET);
    ComPtr<ID3D11Texture2D> buffer;
    Made(g_device->CreateTexture2D(&desc, nullptr, &buffer));
    swap.buffer = buffer.Get();  // and nobody else may have it, but this test does
    code::ScreenSize found;
    const auto base = reinterpret_cast<std::uintptr_t>(&EngineResize) - 0x1000;
    found.resize = 0x1000, found.swapAt = offsetof(FakeRenderer, swap);
    found.size = SizeFrom(base);
    Screen screen(found, std::nullopt, base);
    const auto frame = [&] { return screen.FrameStarts(&renderer, 0, &EngineFrame); };
    screen.Want(64, 32);
    frame();
    CHECK(swap.resizes == 1 && screen.StandIn() && screen.Drawn() == (std::array<UINT, 2>{64, 32}));
    if (!screen.StandIn()) return;
    CHECK(screen.Has(&renderer, screen.StandIn(), 64, 32) && !screen.Has(&renderer, buffer.Get(), 64, 32));

    // It is shown in the window whole, also while the game still has it as its target, which it gets back.
    ComPtr<ID3D11RenderTargetView> draw;
    Made(g_device->CreateRenderTargetView(screen.StandIn(), nullptr, &draw));
    const float red[] = {1, 0, 0, 1};
    g_context->ClearRenderTargetView(draw.Get(), red);
    g_context->OMSetRenderTargets(1, draw.GetAddressOf(), nullptr);
    screen.ToWindow(g_device.Get(), g_context.Get(), buffer.Get());
    ComPtr<ID3D11RenderTargetView> bound;
    g_context->OMGetRenderTargets(1, &bound, nullptr);
    CHECK(bound == draw);
    g_context->ClearState();
    CD3D11_TEXTURE2D_DESC read = desc;
    read.BindFlags = 0, read.Usage = D3D11_USAGE_STAGING, read.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> copy;
    Made(g_device->CreateTexture2D(&read, nullptr, &copy));
    g_context->CopyResource(copy.Get(), buffer.Get());
    D3D11_MAPPED_SUBRESOURCE at{};
    Made(g_context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &at));
    const auto pixel = [&](UINT x, UINT y) { return *reinterpret_cast<const std::uint32_t*>(static_cast<const std::uint8_t*>(at.pData) + y * at.RowPitch + x * 4); };
    CHECK(pixel(0, 0) == 0xFF0000FF && pixel(desc.Width - 1, desc.Height - 1) == 0xFF0000FF);
    g_context->Unmap(copy.Get(), 0);

    // The window's own picture still has the window's size.
    screen.Want(0, 0);
    frame();
    CHECK(!screen.StandIn() && !screen.Changed());
}

ComPtr<ID3D11Texture2D> g_engines;  // what the engine draws on

// A frame in which the engine finds that its window has another size.
std::uintptr_t EngineFrameAnew(void* renderer, int) {
    auto* const swap = reinterpret_cast<IDXGISwapChain*>(static_cast<FakeRenderer*>(renderer)->swap);
    swap->ResizeBuffers(0, 0, 0, DXGI_FORMAT_UNKNOWN, 0);
    swap->GetBuffer(0, IID_PPV_ARGS(g_engines.ReleaseAndGetAddressOf()));
    return 5;
}

// The window has changed while its picture was held, so one of the window's new size is still ours after VR.
void TestAPictureThatStandsInAfterVrGoesWithTheNextSize() {
    FakeSwap swap;
    swap.own[9] = reinterpret_cast<void*>(&FakeGetBuffer), swap.own[12] = reinterpret_cast<void*>(&FakeGetDesc), swap.own[13] = reinterpret_cast<void*>(&FakeResize);
    swap.own[0] = reinterpret_cast<void*>(&FakeQuery), swap.own[2] = reinterpret_cast<void*>(&FakeRelease);
    swap.methods = swap.own.data();
    FakeRenderer renderer;
    renderer.swap = &swap;
    CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_R8G8B8A8_UNORM, 48, 24, 1, 1, D3D11_BIND_RENDER_TARGET);
    ComPtr<ID3D11Texture2D> buffer;
    Made(g_device->CreateTexture2D(&desc, nullptr, &buffer));
    swap.buffer = buffer.Get();
    code::ScreenSize found;
    const auto base = reinterpret_cast<std::uintptr_t>(&EngineResize) - 0x1000;
    found.resize = 0x1000, found.swapAt = offsetof(FakeRenderer, swap);
    found.size = SizeFrom(base);
    Screen screen(found, std::nullopt, base);
    screen.Want(64, 32);
    screen.FrameStarts(&renderer, 0, &EngineFrameAnew);
    CHECK(screen.StandIn() && g_engines.Get() == screen.StandIn());
    screen.Want(0, 0);
    screen.FrameStarts(&renderer, 0, &EngineFrame);
    CHECK(screen.StandIn() && screen.Changed());

    // Still held, the engine gets another of ours. Free, it has the window's own again.
    screen.FrameStarts(&renderer, 0, &EngineFrameAnew);
    CHECK(screen.StandIn() && g_engines.Get() == screen.StandIn() && screen.Changed());
    swap.others = References(buffer.Get());
    screen.FrameStarts(&renderer, 0, &EngineFrameAnew);
    CHECK(!screen.StandIn() && g_engines == buffer && !screen.Changed());
    g_engines.Reset();

    // One that ToWindow could not read is refused.
    desc.SampleDesc.Count = 4;
    Made(g_device->CreateTexture2D(&desc, nullptr, &buffer));
    swap.buffer = buffer.Get(), swap.others = 0;
    screen.Want(64, 32);
    screen.FrameStarts(&renderer, 0, &EngineFrame);
    CHECK(!screen.StandIn());
}

int g_updated = 0;

// As Fallout 4's, which clears and marks what lies past the time.
void FakeUpdate(void* node, void* time) {
    auto* const bytes = static_cast<std::uint8_t*>(time);
    CHECK(node == &g_updated && std::all_of(bytes, bytes + 0x20, [](std::uint8_t b) { return b == 0; }));
    std::memset(bytes, 0xFF, 0x20);
    ++g_updated;
}

void TestAnUpdateHasRoomForWhatTheEngineWrites() {
    UpdateNode(&FakeUpdate, reinterpret_cast<std::uintptr_t>(&g_updated));
    UpdateNode(&FakeUpdate, reinterpret_cast<std::uintptr_t>(&g_updated));
    CHECK(g_updated == 2);
}

void TestEachEyeHasItsOwnVolumetricLight() {
    ComPtr<ID3D11Texture3D> texture;
    ComPtr<ID3D11UnorderedAccessView> write;
    ComPtr<ID3D11ShaderResourceView> read;
    const auto make = [&](UINT size) {
        const CD3D11_TEXTURE3D_DESC desc(DXGI_FORMAT_R8G8B8A8_UNORM, size, size, size, 1, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
        Made(g_device->CreateTexture3D(&desc, nullptr, texture.ReleaseAndGetAddressOf()));
        Made(g_device->CreateUnorderedAccessView(texture.Get(), nullptr, write.ReleaseAndGetAddressOf()));
        Made(g_device->CreateShaderResourceView(texture.Get(), nullptr, read.ReleaseAndGetAddressOf()));
        return std::array<IUnknown*, 3>{texture.Get(), write.Get(), read.Get()};
    };
    // The second one is not made, as neither is while the game's volumetric light is off.
    std::array<std::array<IUnknown*, 3>, 2> entries{make(4), {}};
    const auto engines = entries;
    LightGrids grids({0, sizeof entries[0]}, reinterpret_cast<std::uintptr_t>(entries.data()));
    const auto of = [](IUnknown* view) {
        ComPtr<ID3D11View> as;
        ComPtr<ID3D11Resource> resource;
        view->QueryInterface(IID_PPV_ARGS(&as));
        as->GetResource(&resource);
        return resource;
    };
    grids.Before(1, g_device.Get(), g_context.Get());
    const auto rights = entries;
    CHECK(rights[0][0] != engines[0][0] && rights[1] == engines[1]);
    CHECK(of(rights[0][1]).Get() == rights[0][0] && of(rights[0][2]).Get() == rights[0][0]);
    ComPtr<ID3D11UnorderedAccessView> writes;
    CHECK(SUCCEEDED(rights[0][1]->QueryInterface(IID_PPV_ARGS(&writes))));
    grids.After();
    CHECK(entries == engines);
    grids.After();
    CHECK(entries == engines);
    // The same pair in the next frame, or nothing would add up.
    grids.Before(1, g_device.Get(), g_context.Get());
    CHECK(entries == rights);
    grids.After();
    grids.Before(2, g_device.Get(), g_context.Get());
    CHECK(entries[0][0] != engines[0][0] && entries[0][0] != rights[0][0]);
    grids.After();
    CHECK(entries == engines);
    // The engine has made its own anew, at another size.
    const ComPtr<IUnknown> old = texture;
    entries[0] = make(8);
    grids.Before(1, g_device.Get(), g_context.Get());
    D3D11_TEXTURE3D_DESC desc{};
    static_cast<ID3D11Texture3D*>(entries[0][0])->GetDesc(&desc);
    CHECK(desc.Width == 8 && entries[0][0] != texture.Get());
    grids.After();
    CHECK(entries[0][0] == texture.Get());
}

int g_opened = 0;
int FakeOpen(unsigned version, void** context, ID3D11Device* device, unsigned, void*) {
    CHECK(version == 7 && device == g_device.Get());
    *context = &g_opened;
    return g_opened++ < 0 ? -1 : 0;
}

void TestTheRightEyeHasALightContextOfItsOwn() {
    int engines = 0;
    struct {
        void* open = reinterpret_cast<void*>(&FakeOpen);
        void* context = nullptr;
    } exe;
    code::LightShafts found;
    found.open = 8, found.context = 16, found.version = 7;
    LightShafts light(found, reinterpret_cast<std::uintptr_t>(&exe) - 8);
    // None while the game's volumetric light is off.
    light.Before(1, g_device.Get(), g_context.Get());
    light.After();
    CHECK(g_opened == 0 && !exe.context);
    exe.context = &engines;
    for (int i = 0; i < 2; ++i) {
        light.Before(1, g_device.Get(), g_context.Get());
        CHECK(g_opened == 1 && exe.context == &g_opened);
        light.After();
        CHECK(exe.context == &engines);
        light.After();
        CHECK(exe.context == &engines);
    }
    // What a scope magnifies has another.
    light.Before(2, g_device.Get(), g_context.Get());
    CHECK(g_opened == 2 && exe.context == &g_opened);
    light.After();
    CHECK(exe.context == &engines);
    // Refused, the engine keeps its own.
    LightShafts refused(found, reinterpret_cast<std::uintptr_t>(&exe) - 8);
    g_opened = -5;
    bool threw = false;
    try {
        refused.Before(1, g_device.Get(), g_context.Get());
    } catch (const std::runtime_error&) {
        threw = true;
    }
    refused.After();
    CHECK(threw && exe.context == &engines);
}

void TestTheSkysRootMovesWithTheEye() {
    for (const Storage s : {Storage::Packed, Storage::Padded}) {
        std::array<float, 16> t;
        for (std::size_t i = 0; i < t.size(); ++i) t[i] = static_cast<float>(i) + 0.5f;
        const std::array<float, 16> before = t;
        const std::size_t place = TranslateAt(s) / 4;
        const std::array<float, 3> own = {t[place], t[place + 1], t[place + 2]};
        const auto at = reinterpret_cast<std::uintptr_t>(t.data());
        CHECK(ShiftedFrom(at, s, own, {2, 0, -1}) && ShiftedFrom(at, s, own, {2, 0, -1}));
        std::array<float, 16> moved = before;
        moved[place] += 2, moved[place + 2] -= 1;
        CHECK(t == moved);
        CHECK(ShiftedFrom(at, s, own, {}) && t == before);
    }
}

}  // namespace

int main() {
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &g_device, nullptr, &g_context))) {
        std::printf("no software renderer\n");
        return 1;
    }
    test::Run("the aim meets what is drawn", TestAimMeetsWhatIsDrawn);
    test::Run("each eye has its own last picture", TestEachEyeHasItsOwnLastPicture);
    test::Run("a view without counts has its own pictures", TestAViewWithoutCountsHasItsOwnPictures);
    test::Run("a view's pictures are found by their number", TestAViewsPicturesAreFoundByTheirNumber);
    test::Run("pictures that are refused leave the engine's", TestPicturesThatAreRefusedLeaveTheEngines);
    test::Run("the depth buffer is the one of the screen's size", TestTheDepthBufferIsTheOneOfTheScreensSize);
    test::Run("one camera covers both eyes", TestOneCameraCoversBothEyes);
    test::Run("a mark goes through the panel", TestAMarkGoesThroughThePanel);
    test::Run("the menus fill the headset's picture in the window's shape", TestMenusFillTheHeadsetsPictureInTheWindowsShape);
    test::Run("the pictures the engine forgets are let go of", TestThePicturesTheEngineForgetsAreLetGoOf);
    test::Run("depth buffers after a gap and cube maps are let go of as the size changes", TestDepthBuffersAfterAGapAreLetGoOf);
    test::Run("the window's picture and one that somebody has are left alone as the size changes", TestTheWindowsPictureIsFreeAsItsSizeChanges);
    test::Run("a picture stands in for one that is held as the size changes", TestAPictureStandsInForOneThatIsHeld);
    test::Run("a picture that stands in after VR goes with the next size", TestAPictureThatStandsInAfterVrGoesWithTheNextSize);
    test::Run("each eye has its own volumetric light", TestEachEyeHasItsOwnVolumetricLight);
    test::Run("the right eye has a light context of its own", TestTheRightEyeHasALightContextOfItsOwn);
    test::Run("an update has room for what the engine writes", TestAnUpdateHasRoomForWhatTheEngineWrites);
    test::Run("the sky's root moves with the eye", TestTheSkysRootMovesWithTheEye);
    test::Run("the game draws at the headset's size", TestTheGameDrawsAtTheHeadsetsSize);
    test::Run("every tile of the headset's picture has its lights", TestEveryTileOfTheHeadsetsPictureHasItsLights);
    return test::Tally();
}
