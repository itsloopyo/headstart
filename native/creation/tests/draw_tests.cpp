// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The class that draws the eyes, on an engine of a few functions and a camera in this process.
#include <MinHook.h>
#include <d3d11_1.h>

#include <filesystem>
#include <fstream>
#include <functional>

#include "aim_marker_overlay.h"
namespace uht::view {
void NoOverlay(ComposeD3D11) {}
}  // namespace uht::view
#define ComposeD3D11Frames NoOverlay
#include "../src/creation_eyes.cpp"
#undef ComposeD3D11Frames

#include "check.h"
#include "gpu.h"
#include "vr_blocks.h"
#include "wine.h"

namespace uht::creation::view {
namespace {
Shot g_shot;
std::uintptr_t g_node = 0;
bool g_flat = false, g_drawing = false;
int g_edgesSet = 0;  // in the drawing
constexpr std::size_t kEdgesAt = 0xB0;
}  // namespace
Shot LastShot() { return g_shot; }
std::uintptr_t Node() { return g_node; }
bool EdgesAreSet(std::uintptr_t node) {
    g_edgesSet += g_drawing;
    if (!g_flat || node != g_node) return false;
    // Twice as wide as the game sets them.
    auto* const edges = reinterpret_cast<float*>(node + kEdgesAt);
    const bool own = edges[1] <= 2 * edges[2];
    if (own) edges[0] *= 2, edges[1] *= 2;
    return own;
}
bool WriteTransform(std::uintptr_t at, const Transform& t, Storage s) {
    for (int r = 0; r < 3; ++r) {
        const float row[3] = {static_cast<float>(t.rot[r][0]), static_cast<float>(t.rot[r][1]), static_cast<float>(t.rot[r][2])};
        std::memcpy(reinterpret_cast<void*>(at + r * RowStride(s)), row, sizeof row);
    }
    const float place[3] = {static_cast<float>(t.t[0]), static_cast<float>(t.t[1]), static_cast<float>(t.t[2])};
    std::memcpy(reinterpret_cast<void*>(at + TranslateAt(s)), place, sizeof place);
    return true;
}
}  // namespace uht::creation::view

namespace {

namespace test = uht::test;
using namespace uht::creation;
using Microsoft::WRL::ComPtr;

constexpr int kW = 64, kH = 32;
constexpr test::Px kRed{255, 0, 0}, kBlue{0, 0, 255}, kGreen{0, 255, 0};

// A node: its local at 0x10, its world at 0x50, its parent at 0xA0 and a camera's frustum at 0xB0.
struct Node {
    alignas(16) std::array<std::uint8_t, 0x100> raw{};
    std::uintptr_t At(std::size_t offset = 0) const { return reinterpret_cast<std::uintptr_t>(raw.data()) + offset; }
    float& F(std::size_t offset) { return *reinterpret_cast<float*>(raw.data() + offset); }
};
constexpr std::size_t kLocal = 0x10, kWorld = 0x50, kParent = 0xA0, kFrustum = 0xB0, kPlace = 0x24, kName = 0xE0;

struct Views {
    std::uint8_t* data;
    std::uint32_t room, unused, count;
};

// The engine.
Node g_camera, g_root, g_arms;
float g_armsEye[3];
void* g_armsCamera = nullptr;
std::uint32_t g_matrices[2];
Views g_views{reinterpret_cast<std::uint8_t*>(g_matrices), 2, 0, 1};
test::Gpu* g_gpu = nullptr;
ComPtr<ID3D11Texture2D> g_screen;
ComPtr<ID3D11RenderTargetView> g_target;
void (*volatile g_after)() = nullptr;

// What the engine's other threads are told, and how many worlds were drawn by then and where the camera was.
struct Told {
    std::uint32_t with;
    std::size_t worlds;
    float camera;
    bool operator==(const Told&) const = default;
};
std::vector<Told> g_told;
constexpr std::uint32_t kSafe = 1000;

struct Drawn {
    float camera, arms, sky;  // along the camera's right, which is Z here
    float edge;               // the camera's own to the right
    std::uint32_t lastFrames;
    int marker;
    void* list = nullptr;
    std::uint32_t count = 0;
    float top = 0, armsEdge = 0, armsTop = 0;
};
std::vector<Drawn> g_drawn;

const void* g_updated = nullptr;
std::vector<const void*> g_updates;
void (*g_inUpdate)() = nullptr;
__declspec(noinline) void EngineUpdate(void* node, float*) {
    g_updates.push_back(g_updated = node);
    if (g_inUpdate) g_inUpdate();
}
__declspec(noinline) void EngineFrustum(void* camera, float fov, float, float, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t) {
    const float edges[4] = {-fov, fov, fov / 2, -fov / 2};
    std::memcpy(static_cast<Node*>(camera)->raw.data() + kFrustum, edges, sizeof edges);
}
void (*volatile g_setFrustum)(void*, float, float, float, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t) = &EngineFrustum;

__declspec(noinline) std::uintptr_t EngineSignal(std::uint32_t event) {
    g_told.push_back({event, g_drawn.size(), g_camera.F(kWorld + kPlace + 8)});
    return 1;
}
std::uintptr_t (*volatile g_signal)(std::uint32_t) = &EngineSignal;
__declspec(noinline) std::uintptr_t EngineSafe(bool drawing) {
    g_told.push_back({kSafe + (drawing ? 1 : 0), g_drawn.size(), g_camera.F(kWorld + kPlace + 8)});
    return 2;
}
std::uintptr_t (*volatile g_safe)(bool) = &EngineSafe;
bool g_drawThrows = false;
std::size_t g_throwAt = 1;  // the view of the frame
bool g_onceAFrame = false;

// Fallout 4's way: the world is drawn into a target of the engine's own, and brought to the back buffer after it.
ComPtr<ID3D11Texture2D> g_own;
ComPtr<ID3D11RenderTargetView> g_ownTarget;
int g_finishes = 0;
// Its search for what is in sight, its lists of that and the HUD it draws as it finishes.
int g_lists[8];
std::size_t g_made = 0, g_letGo = 0;
void* g_list[3];
std::uint32_t g_count[3];
__declspec(noinline) void EngineBegin() {
    for (void*& list : g_list) list = &g_lists[++g_made % 8];
}
__declspec(noinline) void EngineRelease() {
    for (int i = 0; i < 3; ++i) g_letGo += g_list[i] != nullptr, g_list[i] = nullptr, g_count[i] = 0;
}
void (*volatile g_begin)() = &EngineBegin;
void (*volatile g_release)() = &EngineRelease;
std::vector<int> g_huds;
template <int I>
void EngineHud(int target) {
    g_huds.push_back(I * 100 + target);
}
void (*g_hud[3])(int) = {&EngineHud<1>, &EngineHud<2>, &EngineHud<3>};
int g_finalTarget = 42;
struct Searched {
    float at, left, right;
};
std::vector<Searched> g_searched;
__declspec(noinline) void EngineSearch(void*, void* camera) {
    Node& n = *static_cast<Node*>(camera);
    g_searched.push_back({n.F(kWorld + kPlace + 8), n.F(kFrustum), n.F(kFrustum + 4)});
}
void (*volatile g_search)(void*, void*) = &EngineSearch;

// The one lamp is told whether the frame's search has found it, which is forgotten with that.
bool g_lampInSight = true, g_lampFound = false, g_lampLit = false;
std::vector<bool> g_lit;
__declspec(noinline) void EngineTellSight() { g_lampLit = std::exchange(g_lampFound, false); }
void (*volatile g_tellSight)() = &EngineTellSight;
__declspec(noinline) void EngineFinish() {
    ++g_finishes;
    g_hud[1](1);
    g_hud[2](g_finalTarget);
    g_gpu->context->CopyResource(g_screen.Get(), g_own.Get());
}
void (*volatile g_finish)() = &EngineFinish;

__declspec(noinline) void EngineDraw(void*, int marker) {
    view::g_drawing = true;
    g_signal(5);
    g_tellSight();
    g_lit.push_back(g_lampLit);
    g_setFrustum(g_armsCamera, 1, 1, 100, 0, 0, 0, 0, 0);
    g_drawn.push_back({g_camera.F(kWorld + kPlace + 8), g_armsEye[2], g_root.F(kLocal + kPlace + 8), g_camera.F(kFrustum + 4), g_matrices[0], marker, g_list[0], g_count[0],
                       g_camera.F(kFrustum + 8), g_arms.F(kFrustum + 4), g_arms.F(kFrustum + 8)});
    g_matrices[0] = static_cast<std::uint32_t>(100 + g_drawn.size());
    const float colour[2][4] = {{1, 0, 0, 1}, {0, 0, 1, 1}};
    ID3D11RenderTargetView* const to = g_ownTarget ? g_ownTarget.Get() : g_target.Get();
    g_gpu->context->OMSetRenderTargets(1, &to, nullptr);
    g_gpu->context->ClearRenderTargetView(to, colour[g_drawn.size() % 2 ? 0 : 1]);
    if (g_onceAFrame && g_drawn.size() == 1) g_signal(11);
    view::g_drawing = false;
    g_signal(7);
    g_safe(false);
    if (g_drawn.size() == g_throwAt && std::exchange(g_drawThrows, false)) throw std::runtime_error("a test's");
}
void (*volatile g_draw)(void*, int) = &EngineDraw;
__declspec(noinline) std::uintptr_t EngineFrame(void*, int window) { return 7 + static_cast<std::uintptr_t>(window); }
std::uintptr_t (*volatile g_frame)(void*, int) = &EngineFrame;
__declspec(noinline) void EngineResize(void*, int) {}

std::uint32_t Rva(const void* at) { return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(at) - reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr))); }
template <class Fn>
std::array<std::uint8_t, 16> CodeOf(Fn* fn) {
    std::array<std::uint8_t, 16> code;
    std::memcpy(code.data(), reinterpret_cast<const void*>(fn), code.size());
    return code;
}

void MakeScreen(int w, int h) {
    g_target.Reset();
    g_screen = g_gpu->Texture(test::Image(w, h));
    if (FAILED(g_gpu->device->CreateRenderTargetView(g_screen.Get(), nullptr, &g_target))) throw std::runtime_error("CreateRenderTargetView");
}

// The menus: a movie's viewport, and what the pointer is told and looks along.
// A call takes the register that a second argument is in when it is a float.
volatile float g_spoilt = 0;
__declspec(noinline) void Spoil(int, float with) { g_spoilt = with; }
void (*volatile g_spoil)(int, float) = &Spoil;
Movies::Viewport g_seen{}, g_given{};
__declspec(noinline) void GetView(const void*, Movies::Viewport* view) {
    *view = g_seen;
    g_spoil(0, 1000);
}
__declspec(noinline) void SetView(void*, const Movies::Viewport* view) { g_given = *view; }
// Fallout 4's: the time that the movie is moved on by.
__declspec(noinline) float EngineMovie(void* movie, float seconds, std::uint32_t catchUp, bool capture) {
    return movie && catchUp == 2 && capture ? seconds : -1;
}
float (*volatile g_movie)(void*, float, std::uint32_t, bool) = &EngineMovie;
// What shows a menu's movie, of the shade's and of another's: the first of each is what tells which it is.
int g_shadeTable, g_otherTable;
struct MenuWithMovie {
    const void* table;
    float moved = 0;
};
__declspec(noinline) void EngineShows(void* menu, float seconds, void* more) {
    if (more == menu) static_cast<MenuWithMovie*>(menu)->moved = g_movie(menu, seconds, 2, true);
}
void (*volatile g_shows)(void*, float, void*) = &EngineShows;
std::array<std::int32_t, 6> g_toldPointer{};
float g_toldWheel = 0;
__declspec(noinline) void* EnginePointer(void* queue, std::int32_t type, std::int32_t button, std::int32_t x, std::int32_t y, float wheel, std::int32_t key) {
    g_toldPointer = {type, button, x, y, key}, g_toldWheel = wheel;
    return queue;
}
void* (*volatile g_pointer)(void*, std::int32_t, std::int32_t, std::int32_t, std::int32_t, float, std::int32_t) = &EnginePointer;
__declspec(noinline) bool EngineRay(const void* camera, std::int32_t x, std::int32_t y, float* from, float* way, float width, float height) {
    const auto* const edges = reinterpret_cast<const float*>(static_cast<const std::uint8_t*>(camera) + kFrustum);
    from[0] = 0;
    way[0] = edges[0] + (edges[1] - edges[0]) * x / width, way[1] = edges[2] - (edges[2] - edges[3]) * y / height;
    return true;
}
bool (*volatile g_ray)(const void*, std::int32_t, std::int32_t, float*, float*, float, float) = &EngineRay;

// A menu with something solid in it: what draws it, its two cameras, and the edges each was drawn with.
std::array<std::int32_t, 2> g_pointerIs{-1, -1};
std::array<std::int32_t, 2>* g_pointerAt = &g_pointerIs;
struct NameEntry {
    std::uint64_t references = 1;
    char text[32];
};
const NameEntry g_near{1, "UI Camera (Native)"}, g_far{1, "UI Camera (Native/Far)"}, g_wrist{1, "UI Camera (Pipboy)"};
const NameEntry g_dashboard{1, "PowerArmorRenderer"}, g_sheet{1, "HUDScreenModel"};
struct FakeMenu {
    const void* other = nullptr;
    const NameEntry* name = &g_dashboard;
    std::array<Node*, 2> cameras{};
};
struct DrawnMenu {
    int by, target;
    std::array<std::array<float, 4>, 2> edges;
};
std::vector<DrawnMenu> g_menus;
template <int I>
__declspec(noinline) void EngineMenu(void* menu, int target) {
    DrawnMenu d{I, target, {}};
    const auto& cameras = static_cast<const FakeMenu*>(menu)->cameras;
    for (std::size_t i = 0; i < 2; ++i)
        if (cameras[i]) std::memcpy(d.edges[i].data(), cameras[i]->raw.data() + kFrustum, sizeof d.edges[i]);
    // Asked while the menu is drawn, on another thread in the game.
    float from[3], way[3];
    g_pointerIs = {128, 0};
    if (cameras[0]) CHECK(g_ray(cameras[0]->raw.data(), 128, 0, from, way, kW, kH) && way[0] == 1 && way[1] == 0.25f);
    g_menus.push_back(d);
}
void (*volatile g_menu[2])(void*, int) = {&EngineMenu<1>, &EngineMenu<2>};

struct FakeSwap {
    void** methods;
    std::array<void*, 41> own{};
};
HRESULT STDMETHODCALLTYPE GetBuffer(IDXGISwapChain*, UINT, REFIID as, void** out) { return g_screen->QueryInterface(as, out); }
HRESULT STDMETHODCALLTYPE Query(IUnknown* swap, REFIID, void** out) {
    *out = swap;
    return S_OK;
}
ULONG STDMETHODCALLTYPE Release(IUnknown*) { return 1; }
HWND g_window = nullptr;  // never seen
std::uint32_t g_size[2];  // that the engine draws at
UINT g_backBuffer = kW;
HRESULT STDMETHODCALLTYPE GetDesc(IDXGISwapChain*, DXGI_SWAP_CHAIN_DESC* desc) {
    *desc = {};
    desc->BufferDesc.Width = g_backBuffer, desc->BufferDesc.Height = kH, desc->OutputWindow = g_window;
    return S_OK;
}

// Between the drawing of a frame's world and its Present.
std::function<void()> g_beforePresent;

struct Game {
    std::filesystem::path file = std::filesystem::temp_directory_path() / ("uht-creation-draw-" + std::to_string(GetCurrentProcessId()) + ".settings");
    FakeSwap swap;
    void* renderer[2] = {&swap, nullptr};  // and the size it draws at
    std::unique_ptr<eyes::Eyes> eyes;

    explicit Game(const char* settings, bool finishes = false, bool menus = false) {
        for (Node* const n : {&g_camera, &g_root, &g_arms}) {
            *n = {};
            for (const std::size_t at : {kLocal, kWorld})
                for (int k = 0; k < 3; ++k) n->F(at + 16 * k) = 1;
            for (const std::size_t at : {kLocal, kWorld}) n->F(at + 0x30) = 1;
        }
        g_root.F(kLocal + kPlace) = 5, g_root.F(kWorld + kPlace) = 5;
        g_camera.F(kLocal + kPlace) = 2, g_camera.F(kWorld + kPlace) = 7;
        *reinterpret_cast<std::uintptr_t*>(g_camera.raw.data() + kParent) = g_root.At();
        const float frustum[6] = {-1, 1, 0.5f, -0.5f, 1, 10000};
        std::memcpy(g_camera.raw.data() + kFrustum, frustum, sizeof frustum);
        g_armsEye[0] = 40, g_armsEye[1] = 50, g_armsEye[2] = 60;
        g_armsCamera = &g_arms;
        g_matrices[0] = 11;
        g_drawn.clear();
        view::g_node = g_camera.At();
        view::g_shot = {};
        view::g_shot.valid = true, view::g_shot.right = 1, view::g_shot.top = 0.5;
        const cameraunlock::memory::ProcessMemory mem;
        ReadTransform(mem, g_camera.At(kWorld), Storage::Packed, view::g_shot.clean);
        view::g_shot.view = view::g_shot.clean;
        swap.own[0] = reinterpret_cast<void*>(&Query), swap.own[2] = reinterpret_cast<void*>(&Release);
        swap.own[9] = reinterpret_cast<void*>(&GetBuffer), swap.own[12] = reinterpret_cast<void*>(&GetDesc), swap.methods = swap.own.data();
        MakeScreen(kW, kH);
        if (finishes) {
            g_own = g_gpu->Texture(test::Image(kW, kH));
            if (FAILED(g_gpu->device->CreateRenderTargetView(g_own.Get(), nullptr, &g_ownTarget))) throw std::runtime_error("CreateRenderTargetView");
        }

        Layout layout;
        layout.unitsPerMetre = 70, layout.storage = Storage::Packed, layout.transformSize = 0x34;
        layout.local = kLocal, layout.world = kWorld, layout.parent = kParent;
        layout.frustum = kFrustum, layout.frustumRight = kFrustum + 4, layout.frustumTop = kFrustum + 8, layout.frustumNear = kFrustum + 16;
        layout.nodeName = kName, layout.nameText = offsetof(NameEntry, text);
        eyes::Found found;
        code::EyePasses& p = found.passes;
        p.draw = Rva(reinterpret_cast<const void*>(&EngineDraw)), p.setFrustum = Rva(reinterpret_cast<const void*>(&EngineFrustum));
        found.signals.signal = Rva(reinterpret_cast<const void*>(&EngineSignal)), found.signals.safe = Rva(reinterpret_cast<const void*>(&EngineSafe));
        p.update = Rva(reinterpret_cast<const void*>(&EngineUpdate)), p.frame = Rva(reinterpret_cast<const void*>(&EngineFrame));
        if (finishes) {
            p.finish = Rva(reinterpret_cast<const void*>(&EngineFinish)), p.begin = Rva(reinterpret_cast<const void*>(&EngineBegin));
            found.sight = code::SightLists{Rva(reinterpret_cast<const void*>(&EngineRelease)), {Rva(&g_list[0]), Rva(&g_list[1]), Rva(&g_list[2])},
                                           {Rva(&g_count[0]), Rva(&g_count[1]), Rva(&g_count[2])}};
            found.search = Rva(reinterpret_cast<const void*>(&EngineSearch));
            found.sightTeller = Rva(reinterpret_cast<const void*>(&EngineTellSight));
            found.hud = code::HudCalls{{Rva(&g_hud[0]), Rva(&g_hud[1]), Rva(&g_hud[2])}, Rva(&g_finalTarget)};
        }
        if (menus) {
            code::MovieViews& m = found.movies.emplace();
            m.shown = Rva(reinterpret_cast<const void*>(&EngineMovie)), m.get = Rva(reinterpret_cast<const void*>(&GetView)), m.set = Rva(reinterpret_cast<const void*>(&SetView));
            m.tells = Rva(reinterpret_cast<const void*>(&EnginePointer)), m.ray = Rva(reinterpret_cast<const void*>(&EngineRay)), m.pointer = Rva(&g_pointerAt);
            m.shade = Rva(&g_shadeTable), m.shadeShown = Rva(reinterpret_cast<const void*>(&EngineShows));
            found.menuCameras = code::MenuCameras{{offsetof(FakeMenu, cameras), offsetof(FakeMenu, cameras) + sizeof(Node*)}, offsetof(FakeMenu, name),
                                                  {Rva(reinterpret_cast<const void*>(&EngineMenu<1>)), Rva(reinterpret_cast<const void*>(&EngineMenu<2>))}};
        }
        p.armsEye = Rva(g_armsEye), p.armsCamera = Rva(&g_armsCamera), p.viewState = Rva(&g_views), p.viewBytes = 4;
        found.screen.size = Rva(g_size), found.screen.windowAt = sizeof(void*), found.screen.frame = p.frame, found.screen.resize = Rva(reinterpret_cast<const void*>(&EngineResize));
        std::ofstream(file, std::ios::binary | std::ios::trunc) << settings;
        eyes = std::make_unique<eyes::Eyes>(layout, Orientation::AxesInColumns, found, reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)), 70.0, file.wstring());
        eyes::g = eyes.get();
    }
    ~Game() {
        Set("Enabled=false\n");
        eyes->Look();
        // There is one of these in a game, whose hooks stay made.
        for (void* const at : {reinterpret_cast<void*>(&EngineDraw), reinterpret_cast<void*>(&EngineFrustum), reinterpret_cast<void*>(&EngineFrame),
                               reinterpret_cast<void*>(&EngineSignal), reinterpret_cast<void*>(&EngineSafe), reinterpret_cast<void*>(&EngineFinish),
                               reinterpret_cast<void*>(&EngineSearch), reinterpret_cast<void*>(&EngineTellSight), reinterpret_cast<void*>(&EngineMovie), reinterpret_cast<void*>(&EnginePointer),
                               reinterpret_cast<void*>(&EngineShows), reinterpret_cast<void*>(&EngineRay), reinterpret_cast<void*>(&EngineMenu<1>), reinterpret_cast<void*>(&EngineMenu<2>)})
            cameraunlock::hooks::HookManager::Instance().RemoveHook(at);
        eyes::g = nullptr;
        eyes.reset();
        g_ownTarget.Reset(), g_own.Reset();
        std::filesystem::remove(file);
    }
    void Set(const char* settings) {
        std::ofstream(file, std::ios::binary | std::ios::trunc) << settings;
        Sleep(300);
    }
    bool Present() { return eyes->Present(g_gpu->device.Get(), g_gpu->context.Get(), g_screen.Get(), {}); }
    // A frame of the engine's: its start, the world, a green line of menu across the top, and Present.
    void Frame() {
        CHECK(g_frame(renderer, 0) == 7);
        g_drawn.clear(), g_told.clear();
        g_finishes = 0;
        g_huds.clear(), g_searched.clear(), g_lit.clear();
        g_lampFound = g_lampInSight;
        if (g_own) {
            g_search(nullptr, g_camera.raw.data());
            g_begin();
            for (std::uint32_t& count : g_count) count = 9;
        }
        g_draw(nullptr, 3);
        if (g_own) g_finish(), g_release();
        const FLOAT green[4] = {0, 1, 0, 1};
        g_gpu->context->OMSetRenderTargets(1, g_target.GetAddressOf(), nullptr);
        ComPtr<ID3D11DeviceContext1> with;
        const D3D11_RECT line{0, 0, 4096, 4};
        ComPtr<ID3D11RenderTargetView> bound;
        g_gpu->context->OMGetRenderTargets(1, &bound, nullptr);
        if (SUCCEEDED(g_gpu->context.As(&with))) with->ClearView(bound.Get(), green, &line, 1);
        if (g_beforePresent) g_beforePresent();
        Present();
    }
};

const char* const k3D = "Enabled=true\nOutput=half-side-by-side\nDepth=2.5\n";

void TestNothingIsHookedUntilItIsWanted() {
    const auto now = [] {
        return std::array{CodeOf(&EngineDraw),   CodeOf(&EngineFrustum), CodeOf(&EngineFrame),  CodeOf(&EngineSignal),
                          CodeOf(&EngineSafe),   CodeOf(&EngineFinish),  CodeOf(&EngineSearch)};
    };
    const auto before = now();
    const auto own = [&] { return now() == before; };
    Game game("Enabled=false\n", true);
    game.eyes->Look();
    CHECK(own());
    game.Frame();
    CHECK(g_drawn.size() == 1);
    game.Set(k3D);
    game.eyes->Look();
    const auto during = now();
    for (std::size_t i = 0; i < before.size(); ++i) CHECK(during[i] != before[i]);
    game.Set("Enabled=false\n");
    game.eyes->Look();
    CHECK(own());
}

void TestBothEyesAreDrawnAndEverythingIsPutBack() {
    Game game(k3D);
    game.eyes->Look();
    for (int i = 0; i < 3; ++i) game.Frame();
    const Node camera = g_camera, root = g_root;
    const std::array<float, 3> arms{g_armsEye[0], g_armsEye[1], g_armsEye[2]};
    game.Frame();
    CHECK(g_drawn.size() == 2);
    if (g_drawn.size() != 2) return;
    // The left eye is the game's own camera. The right one is as far to the side with all of it: camera, arms and sky.
    const Drawn left = g_drawn[0], right = g_drawn[1];
    CHECK(left.marker == 3 && right.marker == 3);
    CHECK(left.camera == 0 && left.arms == 60 && left.sky == 0);
    CHECK(right.camera > 0.1f && std::abs(right.arms - 60 - right.camera) < 1e-4f && std::abs(right.sky - right.camera) < 1e-4f);
    // Each eye finds its own matrices of the frame before.
    const std::uint32_t lefts = g_drawn[0].lastFrames, rights = g_drawn[1].lastFrames;
    CHECK(lefts == 101 && rights == 102);
    CHECK(g_camera.raw == camera.raw && g_root.raw == root.raw);
    CHECK(g_armsEye[0] == arms[0] && g_armsEye[1] == arms[1] && g_armsEye[2] == arms[2]);
    // The left eye's picture is on the left half and the right eye's on the right, with the menu over both.
    const test::Image shown = g_gpu->Read(g_screen.Get());
    CHECK(test::Same(shown.At(16, 24), kRed) && test::Same(shown.At(48, 24), kBlue));
    if (!test::SkippedUnderWine("its ClearView, which draws the line of menu, does nothing"))
        CHECK(test::Same(shown.At(16, 1), kGreen) && test::Same(shown.At(48, 1), kGreen));
}

void TestEachEyeIsBroughtToTheBackBuffer() {
    Game game("Enabled=false\n", true);
    game.eyes->Look();
    game.Frame();
    CHECK(g_drawn.size() == 1 && g_finishes == 1);
    game.Set(k3D);
    game.eyes->Look();
    for (int i = 0; i < 4; ++i) game.Frame();
    // Once for each eye, and the engine's own after them not again.
    CHECK(g_drawn.size() == 2 && g_finishes == 2);
    const test::Image shown = g_gpu->Read(g_screen.Get());
    CHECK(test::Same(shown.At(16, 24), kRed) && test::Same(shown.At(48, 24), kBlue));
    if (!test::SkippedUnderWine("its ClearView, which draws the line of menu, does nothing"))
        CHECK(test::Same(shown.At(16, 1), kGreen) && test::Same(shown.At(48, 1), kGreen));
    // Given up half way, the engine finishes its one picture itself.
    g_drawThrows = true;
    game.Frame();
    CHECK(g_drawn.size() == 1 && g_finishes == 1);
}

void TestTheEnginesThreadsAreToldByTheSecondEye() {
    Game game("Enabled=false\n");
    game.eyes->Look();
    game.Frame();
    CHECK((g_told == std::vector<Told>{{5, 0, 0}, {7, 1, 0}, {kSafe, 1, 0}}));
    game.Set(k3D);
    game.eyes->Look();
    for (int i = 0; i < 4; ++i) game.Frame();
    CHECK(g_drawn.size() == 2 && g_drawn[1].camera > 0.1f);
    // Nothing while the left eye is drawn, and each once as the right eye is.
    const float right = g_drawn.size() == 2 ? g_drawn[1].camera : 0;
    CHECK((g_told == std::vector<Told>{{5, 1, right}, {7, 2, right}, {kSafe, 2, right}}));
    // One that only the first drawing of a frame sets is not lost.
    g_onceAFrame = true;
    game.Frame();
    g_onceAFrame = false;
    CHECK(g_told.size() == 4 && g_told[2].with == kSafe && g_told[3].with == 11);
    // Another thread's are not the drawing's, and the drawing's own are only held while it draws.
    g_told.clear();
    CHECK(g_signal(9) == 1 && g_safe(true) == 2 && g_told.size() == 2);
    // Given up half way, nobody is left waiting.
    g_drawThrows = true;
    game.Frame();
    CHECK(g_drawn.size() == 1 && (g_told == std::vector<Told>{{5, 1, 0}, {7, 1, 0}, {kSafe, 1, 0}}));
    game.Frame();
    CHECK(g_drawn.size() == 1 && g_told.size() == 3);
}

// What is in sight was found once for the frame: the right eye draws from the same lists, none is lost, and the search saw
// what both eyes do.
void TestBothEyesDrawFromTheFramesOneSearch() {
    g_made = g_letGo = 0;
    Game game("Enabled=false\n", true);
    game.eyes->Look();
    game.Frame();
    CHECK(g_searched.size() == 1 && g_searched[0].at == 0 && g_searched[0].left == -1 && g_searched[0].right == 1);
    CHECK(g_huds == (std::vector<int>{201, 342}));
    game.Set(k3D);
    game.eyes->Look();
    for (int i = 0; i < 4; ++i) game.Frame();
    CHECK(g_drawn.size() == 2);
    if (g_drawn.size() != 2) return;
    CHECK(g_drawn[0].list && g_drawn[0].list == g_drawn[1].list && g_drawn[0].count == 9 && g_drawn[1].count == 9);
    CHECK(g_made == g_letGo && g_made > 0);
    // A lamp that the search has found lights both, and one that is out of sight neither.
    CHECK((g_lit == std::vector<bool>{true, true}));
    g_lampInSight = false;
    game.Frame();
    CHECK((g_lit == std::vector<bool>{false, false}));
    g_lampInSight = true;
    game.Frame();
    CHECK((g_lit == std::vector<bool>{true, true}));
    CHECK(g_searched.size() == 1 && std::abs(g_searched[0].at - g_drawn[1].camera / 2) < 1e-4f && g_searched[0].left == -1);
    CHECK(g_camera.F(kWorld + kPlace + 8) == 0);
    // The HUD is left out of both eyes and drawn once, over them.
    CHECK(g_huds == (std::vector<int>{242, 342}));
    CHECK(g_hud[0] == &EngineHud<1> && g_hud[1] == &EngineHud<2> && g_hud[2] == &EngineHud<3>);
}

// In VR a scope is one more view, from the game's own camera, and the round glass before both eyes has it.
void TestAScopeMagnifiesInItsGlassAlone() {
    if (test::SkippedUnderWine("its Direct3D 11 has no CreateFence and its DXGI no GetSharedHandle, which a headset's pictures need")) return;
    test::App app(GetCurrentProcessId());
    Game game("Enabled=false\nHeadset=true\n", true);
    game.eyes->Look();
    const Node camera = g_camera;
    eyes::Standing stands;
    stands.clean = view::g_shot.clean;
    // The head is 30 cm to the right, and what is aimed at is far off.
    stands.way = {1, 0, 0}, stands.turn = {0, 0, 0, 1}, stands.head = {0, 30, 0};
    for (int i = 0; i < 2; ++i) {
        const double aside = i ? 3 : -3;
        stands.places[i] = {{0, 30 + aside, 0}, {0, 0, 0, 1}};
        stands.eyes[i] = {stands.clean, {-1.03f, 1.03f, 1.03f, -1.03f}};
        stands.eyes[i].at.t[2] += aside * 0.7;
    }
    std::array<float, 33> numbers{};
    numbers[6] = numbers[13] = numbers[24] = numbers[32] = 1;
    for (const int eye : {14, 25}) numbers[eye] = numbers[eye + 3] = -0.8f, numbers[eye + 1] = numbers[eye + 2] = 0.8f;
    std::uint64_t id = 0;
    const auto frames = [&](double times) {
        for (int i = 0; i < 4; ++i) {
            app.Write(1, ++id, numbers, kW, kH);
            if (game.eyes->FrameBegins()) stands.times = times, game.eyes->Stand(stands);
            game.Frame();
        }
    };
    const test::Gpu headset;
    // How much of each eye's picture is what the second view of the frame drew, and how far to the right that is.
    std::array<double, 2> middle{};
    const auto blue = [&] {
        const test::Shown block;
        // A frame goes by while the headset has none of the pictures back.
        for (int tries = 0; tries < 10 && test::U64(block.at, 48) != id; ++tries) {
            if (tries) frames(stands.times);
            for (int i = 0; i < 100 && test::U64(block.at, 48) != id; ++i) Sleep(5);
        }
        CHECK(test::U64(block.at, 48) == id);
        ComPtr<ID3D11Texture2D> picture;
        if (FAILED(headset.device->OpenSharedResource(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(test::U64(block.at, 24))), IID_PPV_ARGS(&picture))))
            throw std::runtime_error("OpenSharedResource");
        const test::Image shown = const_cast<test::Gpu&>(headset).Read(picture.Get());
        std::array<int, 2> count{};
        middle = {};
        for (int y = 0; y < shown.h; ++y)
            for (int x = 0; x < shown.w; ++x)
                if (test::Same(shown.At(x, y), kBlue, 8)) ++count[x * 2 / shown.w], middle[x * 2 / shown.w] += x % kW + 0.5;
        for (int i = 0; i < 2; ++i) middle[i] /= count[i];
        return count;
    };
    // All of it but the aim's mark.
    const auto theRights = [](const std::array<int, 2>& count) { return count[0] == 0 && count[1] > kW * kH * 9 / 10; };
    frames(1);
    CHECK(g_drawn.size() == 2);
    CHECK(theRights(blue()));

    frames(4);
    CHECK(g_drawn.size() == 3 && g_finishes == 3 && (g_lit == std::vector<bool>{true, true, true}));
    if (g_drawn.size() != 3) return;
    CHECK(std::abs(g_drawn[0].camera + 2.1f) < 1e-4f && g_drawn[1].camera == 0 && std::abs(g_drawn[2].camera - 2.1f) < 1e-4f);
    CHECK(g_drawn[0].edge == 1.03f && std::abs(g_drawn[1].edge - std::tan(15 * 3.14159265f / 180) / 4) < 1e-5f && g_drawn[2].edge == 1.03f);
    // Each view finds its own matrices of the frame before, and the engine's threads are told once, by the last.
    CHECK(g_drawn[0].lastFrames == 101 && g_drawn[1].lastFrames == 102 && g_drawn[2].lastFrames == 103);
    CHECK((g_told == std::vector<Told>{{5, 2, g_drawn[2].camera}, {7, 3, g_drawn[2].camera}, {kSafe, 3, g_drawn[2].camera}}));
    CHECK(g_huds == (std::vector<int>{242, 342}) && g_camera.raw == camera.raw);
    const std::array<int, 2> glass = blue();
    CHECK(glass[0] > 40 && glass[0] < 200 && glass[1] > 40 && glass[1] < 200);
    // Straight ahead at a metre, 3 cm to the side of each eye.
    const double off = 0.03 / std::tan(0.8) * kW / 2;
    CHECK(std::abs(middle[0] - kW / 2 - off) < 0.5 && std::abs(middle[1] - kW / 2 + off) < 0.5);
    // The search sees what is magnified where that is to the side, and the eyes alone where no camera sees both.
    const auto sees = [&](double turn) {
        for (Lens& eye : stands.eyes) {
            SetAxis(eye.at.rot, Orientation::AxesInColumns, 0, {std::cos(turn), 0, std::sin(turn)});
            SetAxis(eye.at.rot, Orientation::AxesInColumns, 2, {-std::sin(turn), 0, std::cos(turn)});
        }
        frames(4);
        return g_searched.empty() ? 0 : std::atan(g_searched[0].right) - std::atan(g_searched[0].left);
    };
    CHECK(sees(0) < 1.7 && sees(1.0) > 1.8 && sees(1.5) < 1.7);
    sees(0);
    // One that only the first view of a frame sets is not lost.
    g_onceAFrame = true;
    frames(4);
    g_onceAFrame = false;
    CHECK(g_told.size() == 4 && g_told[3].with == 11);

    frames(1);
    CHECK(g_drawn.size() == 2 && theRights(blue()));
    CHECK(g_gpu->Complaints() == 0);

    // Given up as the scope's view is drawn, nobody is left waiting for what the left eye alone set.
    stands.times = 4;
    g_onceAFrame = g_drawThrows = true, g_throwAt = 2;
    app.Write(1, ++id, numbers, kW, kH);
    if (game.eyes->FrameBegins()) game.eyes->Stand(stands);
    game.Frame();
    g_onceAFrame = false, g_throwAt = 1;
    CHECK(g_drawn.size() == 2 && g_told.size() == 4 && !g_drawThrows);
}

// Fallout 4 places the next frame's camera on another thread, now and then ahead of this one's Present. That frame is drawn
// from inside too, from where the head is in it.
void TestAFrameIsPlacedAheadOfTheLastOnesPresent() {
    if (test::SkippedUnderWine("its Direct3D 11 has no CreateFence and its DXGI no GetSharedHandle, which a headset's pictures need")) return;
    test::App app(GetCurrentProcessId());
    Game game("Enabled=false\nHeadset=true\n", true);
    game.eyes->Look();
    std::array<float, 33> numbers{};
    numbers[6] = numbers[13] = numbers[24] = numbers[32] = 1;
    for (const int eye : {14, 25}) numbers[eye] = numbers[eye + 3] = -0.8f, numbers[eye + 1] = numbers[eye + 2] = 0.8f;
    std::uint64_t id = 0;
    // Where the head is, to the right, is the View's number.
    const auto place = [&] {
        app.Write(1, ++id, numbers, kW, kH);
        const auto* const placed = game.eyes->FrameBegins();
        if (!placed) return false;
        eyes::Standing stands;
        stands.clean = view::g_shot.clean;
        stands.way = {1, 0, 0}, stands.turn = {0, 0, 0, 1};
        for (int i = 0; i < 2; ++i) {
            stands.places[i] = {{0, i ? 3.0 : -3.0, 0}, {0, 0, 0, 1}};
            stands.eyes[i] = {stands.clean, {-1.03f, 1.03f, 1.03f, -1.03f}};
            stands.eyes[i].at.t[2] += static_cast<double>(placed->id) + i;
        }
        game.eyes->Stand(stands);
        return placed->id == id;
    };
    const auto drawnFrom = [](std::uint64_t view) {
        return g_drawn.size() == 2 && g_drawn[0].camera == static_cast<float>(view) && g_drawn[1].camera == static_cast<float>(view + 1);
    };
    for (int i = 0; i < 4; ++i) place(), game.Frame();
    CHECK(drawnFrom(id));
    // What is in sight may be searched for by then as well, and that is for where the head is in the new one.
    g_beforePresent = [&] {
        CHECK(place());
        g_search(nullptr, g_camera.raw.data());
        CHECK(!g_searched.empty() && g_searched.back().at == static_cast<float>(id) + 0.5f);
    };
    game.Frame();
    for (int i = 0; i < 5; ++i) {
        const std::uint64_t placed = id;
        game.Frame();
        CHECK(drawnFrom(placed) && id == placed + 1);
    }
    g_beforePresent = nullptr;
    // Placed after the Present again.
    game.Frame();
    CHECK(drawnFrom(id));
    CHECK(place());
    game.Frame();
    CHECK(drawnFrom(id));

    // One that then draws no world leaves nothing behind for a frame that nobody has placed.
    CHECK(place());
    app.Write(1, ++id, numbers, kW, kH), game.Present();
    app.Write(1, ++id, numbers, kW, kH);
    game.Frame();
    CHECK(g_drawn.size() == 1);
    // Nor does one that was placed ahead.
    CHECK(place());
    g_beforePresent = [&] { CHECK(place()); };
    game.Frame();
    g_beforePresent = nullptr;
    app.Write(1, ++id, numbers, kW, kH), game.Present();
    app.Write(1, ++id, numbers, kW, kH);
    game.Frame();
    CHECK(g_drawn.size() == 1);
    CHECK(g_gpu->Complaints() == 0);
}

// A flat view in the headset, whose picture is half as wide for its height as the window here: all of the window's width is in
// it, the pointer is where the menus are, and what it is over is found as in the window.
void TestAFlatViewInTheHeadsetHasAllOfTheWindowsWidth() {
    if (test::SkippedUnderWine("its Direct3D 11 has no CreateFence and its DXGI no GetSharedHandle, which a headset's pictures need")) return;
    test::App app(GetCurrentProcessId());
    SetWindowPos(g_window, nullptr, 0, 0, kW * 2, kH, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    Game game("Enabled=false\nHeadset=true\n", true, true);
    game.eyes->Look();
    const Node camera = g_camera;
    std::array<float, 33> numbers{};
    numbers[6] = numbers[13] = numbers[24] = numbers[32] = 1;
    for (const int eye : {14, 25}) numbers[eye] = numbers[eye + 3] = -0.8f, numbers[eye + 1] = numbers[eye + 2] = 0.8f;
    view::g_edgesSet = 0;
    for (std::uint64_t id = 1; id <= 4; ++id) {
        app.Write(1, id, numbers, kW, kH);
        const bool up = game.eyes->FrameBegins() != nullptr;
        CHECK(up || id == 1);
        game.Frame();
    }
    // What is set in the drawing is for the picture that is drawn, in the first frame too, which the game draws by itself.
    CHECK(view::g_edgesSet == 0);
    CHECK(g_drawn.size() == 1 && g_finishes == 1 && g_huds == (std::vector<int>{242, 342}));
    if (g_drawn.size() != 1) return;
    const Drawn d = g_drawn[0];
    CHECK(d.camera == 0 && d.arms == 60 && d.edge == 2 && d.top == 1 && d.armsEdge == 2 && d.armsTop == 1 && d.lastFrames == 101);
    CHECK(g_searched.size() == 1 && std::abs(g_searched[0].left + 2) < 1e-4f && std::abs(g_searched[0].right - 2) < 1e-4f && g_searched[0].at == 0);
    CHECK(g_camera.raw == camera.raw && g_told.size() == 3 && g_made == g_letGo);
    const test::Image shown = g_gpu->Read(g_screen.Get());
    CHECK(test::Same(shown.At(16, 24), kRed) && test::Same(shown.At(48, 24), kRed));

    int queue = 0;
    const auto pointer = [&](std::int32_t x, std::int32_t y) {
        CHECK(g_pointer(&queue, 3, 1, x, y, 2.5f, 9) == &queue);
        CHECK(g_toldPointer[0] == 3 && g_toldPointer[1] == 1 && g_toldPointer[4] == 9 && g_toldWheel == 2.5f);
        return std::array{g_toldPointer[2], g_toldPointer[3]};
    };
    CHECK((pointer(0, 0) == std::array{0, 8}) && (pointer(128, 32) == std::array{64, 24}) && (pointer(-1, -1) == std::array{-1, -1}));
    // Without its time a menu stands still: no page of the Pip-Boy, and nothing that is pressed does anything.
    CHECK(g_movie(&queue, 0.25f, 2, true) == 0.25f);
    float from[3], way[3]{};
    // A menu is given the middle of the picture and the shade, which is shown by the same function, all of it.
    const Movies::Size drawn{static_cast<std::int32_t>(kW), static_cast<std::int32_t>(kH)};
    MenuWithMovie shade{&g_shadeTable}, other{&g_otherTable};
    g_seen = {drawn, {0, 0}, drawn}, g_given = {};
    g_shows(&other, 0.5f, &other);
    CHECK(other.moved == 0.5f && g_given.picture == drawn && g_given.at[1] > 0 && g_given.size[0] == drawn[0] && g_given.size[1] < drawn[1]);
    g_seen = g_given, g_given = {};
    g_shows(&shade, 0.5f, &shade);
    CHECK(shade.moved == 0.5f && g_given.picture == drawn && g_given.at == (Movies::Size{0, 0}) && g_given.size == drawn);
    g_seen = {drawn, {0, 0}, drawn}, g_given = {};
    g_shows(&shade, 0.5f, &shade);
    CHECK(g_given.picture == (Movies::Size{0, 0}));
    g_seen = {};

    // The pointer in the window's pixels with the size of the back buffer, and any other point in the back buffer's.
    const auto pointed = [&](const Node& n, std::int32_t x, std::int32_t y) {
        g_pointerIs = {x, y};
        CHECK(g_ray(n.raw.data(), x, y, from, way, kW, kH));
        g_pointerIs = {-1, -1};
    };
    // VATS hands on where the event has the pointer, whether or not it is kept there yet.
    CHECK(g_ray(g_camera.raw.data(), 128, 0, from, way, kW, kH) && way[0] == 2);
    pointed(g_camera, 128, 0);
    CHECK(way[0] == 2 && way[1] == 0.5f && g_camera.raw == camera.raw);
    pointed(g_camera, 64, 8);
    CHECK(way[0] == 0 && way[1] == 0.25f);
    CHECK(g_ray(g_camera.raw.data(), kW / 2, kH / 2, from, way, kW, kH) && way[0] == 0 && way[1] == 0);
    // A menu with something solid in it has the window's width too, whatever shape its cameras were made for, and the pointer lies on
    // what it is drawn over: the window's corner is the corner of what the window would show.
    std::array<Node, 2> own{};
    for (Node& n : own) n.F(kFrustum + 8) = 0.25f, n.F(kFrustum + 12) = -0.25f;
    own[0].F(kFrustum) = -1, own[0].F(kFrustum + 4) = 1, own[1].F(kFrustum) = -0.5f, own[1].F(kFrustum + 4) = 0.5f;
    const auto named = [](Node& n, const NameEntry& name) { *reinterpret_cast<const NameEntry**>(n.raw.data() + kName) = &name; };
    named(own[0], g_near), named(own[1], g_far);
    const std::array<Node, 2> made = own;
    // What stands at three quarters across and at the top is placed there before the menu is first drawn.
    CHECK(g_ray(own[0].raw.data(), kW * 3 / 4, 0, from, way, kW, kH) && way[0] == 0.5f && way[1] == 0.25f);
    FakeMenu menu{nullptr, &g_dashboard, {&own[0], &own[1]}};
    g_menus.clear(), g_updates.clear();
    g_menu[0](&menu, 7), g_menu[1](&menu, 8);
    CHECK(g_menus.size() == 2 && g_menus[0].by == 1 && g_menus[0].target == 7 && g_menus[1].by == 2 && g_menus[1].target == 8);
    for (const DrawnMenu& m : g_menus) CHECK(m.edges[0] == (std::array{-1.0f, 1.0f, 0.5f, -0.5f}) && m.edges[1] == m.edges[0]);
    // Each is worked out anew as it gets its edges and as it has its own back.
    const void* const both[] = {own[0].raw.data(), own[1].raw.data()};
    CHECK(g_updates == (std::vector{both[0], both[1], both[0], both[1], both[0], both[1], both[0], both[1]}));
    for (std::size_t i = 0; i < 2; ++i) CHECK(own[i].raw == made[i].raw);
    pointed(own[1], 64, 32);
    CHECK(way[0] == 0 && way[1] == -0.25f);
    CHECK(g_ray(own[1].raw.data(), kW * 3 / 4, 0, from, way, kW, kH) && way[0] == 0.5f && way[1] == 0.25f);
    // The one that draws on the Pip-Boy's own screen is that screen's shape.
    named(own[1], g_wrist);
    pointed(own[1], kW, 0);
    CHECK(way[0] == 0.5f);
    named(own[1], g_far);
    // The sheet that the backgrounds of the text are on fills the picture as the game draws it.
    menu.name = &g_sheet;
    g_menu[0](&menu, 7);
    CHECK(g_menus.size() == 3 && g_menus[2].edges[0] == (std::array{-1.0f, 1.0f, 0.25f, -0.25f}) && g_menus[2].edges[1] == (std::array{-0.5f, 0.5f, 0.25f, -0.25f}));
    menu = {nullptr, &g_dashboard, {}};
    g_menu[0](&menu, 7);
    CHECK(g_menus.size() == 4);
    // Any other camera is drawn as it is, and one that is not set yet stays as it is.
    g_arms.F(kFrustum) = -1, g_arms.F(kFrustum + 4) = 1;
    CHECK(g_ray(g_arms.raw.data(), 128, 0, from, way, 128, 32) && way[0] == 1);
    const std::optional<std::array<float, 4>> marks = eyes::WindowsEdges({-1, 1, 0.5f, -0.5f}), unset = eyes::WindowsEdges({0, 0, 0, 0});
    CHECK(marks && *marks == (std::array{-2.0f, 2.0f, 0.5f, -0.5f}) && unset && *unset == (std::array{0.0f, 0.0f, 0.0f, 0.0f}));
    // Nor are they others for a menu that stops the game with the eyes of the last frame still to be drawn.
    app.Write(1, 5, numbers, kW, kH);
    CHECK(game.eyes->FrameBegins());
    game.eyes->Stand({});
    CHECK(eyes::WindowsEdges({-1, 1, 0.5f, -0.5f}) == marks);
    game.Frame();
    // What is made of the edges that the game sets between the frames is known to the camera that they are of.
    const auto sets = [](Node& node, bool flat) {
        view::g_flat = flat, g_updated = nullptr;
        g_setFrustum(&node, 1, 1, 100, 0, 0, 0, 0, 0);
        return std::exchange(view::g_flat, false), g_updated == node.raw.data();
    };
    CHECK(sets(g_camera, true) && !sets(g_camera, false) && !sets(g_arms, true));
    g_camera.raw = camera.raw;
    // Nor do those stay that it sets on another thread while its camera is put back.
    app.Write(1, 7, numbers, kW, kH);
    CHECK(game.eyes->FrameBegins());
    view::g_flat = true;
    g_inUpdate = [] {
        if (g_updated != &g_camera || g_drawn.empty() || view::g_drawing) return;
        g_inUpdate = nullptr;
        g_setFrustum(&g_camera, 0.5f, 1, 100, 0, 0, 0, 0, 0);
    };
    game.Frame();
    g_inUpdate = nullptr, view::g_flat = false;
    CHECK(g_camera.F(kFrustum + 4) == 1 && g_camera.F(kFrustum + 8) == 0.25f);
    g_camera.raw = camera.raw;
    // That is asked for between the frames alone.
    view::g_edgesSet = 0;

    // Half way through the drawing the game's own camera comes back as well.
    g_drawThrows = true;
    app.Write(1, 6, numbers, kW, kH);
    game.eyes->FrameBegins();
    game.Frame();
    CHECK(g_drawn.size() == 1 && g_camera.raw == camera.raw && view::g_edgesSet == 0);

    game.Set("Enabled=false\n");
    g_backBuffer = kW * 2;
    for (int i = 0; i < 3; ++i) game.eyes->Look(), game.Frame();
    CHECK(g_drawn.size() == 1 && g_drawn[0].edge == 1 && g_drawn[0].armsEdge == 1);
    CHECK((pointer(128, 32) == std::array{128, 32}) && !eyes::WindowsEdges({-1, 1, 0.5f, -0.5f}));
    CHECK(g_ray(g_camera.raw.data(), 128, 0, from, way, 128, 32) && way[0] == 1);
    menu.cameras = {nullptr, &own[1]};
    g_menu[1](&menu, 8);
    CHECK(g_menus.size() == 5 && g_menus[4].edges[1] == (std::array{-0.5f, 0.5f, 0.25f, -0.25f}));
    CHECK(g_ray(own[1].raw.data(), 128, 0, from, way, 128, 32) && way[0] == 0.5f);
    g_backBuffer = kW;
    SetWindowPos(g_window, nullptr, 0, 0, kW, kH, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

ULONG References(IUnknown* of) {
    of->AddRef();
    return of->Release();
}

void TestAnotherSizeLetsGoOfTheLastOnesPictures() {
    Game game(k3D);
    game.eyes->Look();
    for (int i = 0; i < 3; ++i) game.Frame();
    CHECK(g_drawn.size() == 2);
    const ComPtr<ID3D11Texture2D> old = g_screen;
    MakeScreen(kW * 2, kH * 2);
    // The first frame at the new size is drawn once: nothing is known of what it is drawn on.
    game.Frame();
    CHECK(g_drawn.size() == 1);
    for (int i = 0; i < 12; ++i) game.Frame();
    CHECK(g_drawn.size() == 2);
    const test::Image shown = g_gpu->Read(g_screen.Get());
    CHECK(shown.w == kW * 2 && test::Same(shown.At(32, 48), kRed) && test::Same(shown.At(96, 48), kBlue));
    g_gpu->context->ClearState();
    g_gpu->context->Flush();
    CHECK(References(old.Get()) == 1);
    // Off again, the world is drawn once and the screen is the game's alone.
    game.Set("Enabled=false\n");
    game.eyes->Look();
    for (int i = 0; i < 12; ++i) game.Frame();
    CHECK(g_drawn.size() == 1);
}

}  // namespace

int main() {
    test::Gpu gpu;
    g_gpu = &gpu;
    g_window = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, kW, kH, nullptr, nullptr, nullptr, nullptr);
    cameraunlock::hooks::InitializeHooksOrThrow();
    test::Run("nothing of the game is hooked until 3D is wanted", TestNothingIsHookedUntilItIsWanted);
    test::Run("both eyes are drawn and everything is put back", TestBothEyesAreDrawnAndEverythingIsPutBack);
    test::Run("the engine's threads are told by the second eye", TestTheEnginesThreadsAreToldByTheSecondEye);
    test::Run("each eye is brought to the back buffer", TestEachEyeIsBroughtToTheBackBuffer);
    test::Run("both eyes draw from the frame's one search", TestBothEyesDrawFromTheFramesOneSearch);
    test::Run("a frame is placed ahead of the last one's Present", TestAFrameIsPlacedAheadOfTheLastOnesPresent);
    test::Run("a scope magnifies in its glass alone", TestAScopeMagnifiesInItsGlassAlone);
    test::Run("a flat view in the headset has all of the window's width", TestAFlatViewInTheHeadsetHasAllOfTheWindowsWidth);
    test::Run("another size lets go of the last one's pictures", TestAnotherSizeLetsGoOfTheLastOnesPictures);
    g_screen.Reset(), g_target.Reset();
    DestroyWindow(g_window);
    return test::Tally();
}
