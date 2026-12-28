// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The class that draws the eyes, on an engine of a few functions and a camera in this process.
#include <MinHook.h>
#include <d3d11_1.h>

#include <filesystem>
#include <fstream>

#include "aim_marker_overlay.h"
namespace uht::view {
void NoOverlay(ComposeD3D11) {}
}  // namespace uht::view
#define ComposeD3D11Frames NoOverlay
#include "../src/creation_eyes.cpp"
#undef ComposeD3D11Frames

#include "check.h"
#include "gpu.h"

namespace uht::creation::view {
namespace {
Shot g_shot;
std::uintptr_t g_node = 0;
}  // namespace
Shot LastShot() { return g_shot; }
std::uintptr_t Node() { return g_node; }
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
constexpr std::size_t kLocal = 0x10, kWorld = 0x50, kParent = 0xA0, kFrustum = 0xB0, kPlace = 0x24;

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
    std::uint32_t lastFrames;
    int marker;
    void* list = nullptr;
    std::uint32_t count = 0;
};
std::vector<Drawn> g_drawn;

__declspec(noinline) void EngineUpdate(void*, float*) {}
__declspec(noinline) void EngineFrustum(void* camera, float fov, float, float, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t) {
    static_cast<Node*>(camera)->F(kFrustum) = -fov;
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

__declspec(noinline) void EngineFinish() {
    ++g_finishes;
    g_hud[1](1);
    g_hud[2](g_finalTarget);
    g_gpu->context->CopyResource(g_screen.Get(), g_own.Get());
}
void (*volatile g_finish)() = &EngineFinish;

__declspec(noinline) void EngineDraw(void*, int marker) {
    g_signal(5);
    g_setFrustum(g_armsCamera, 1, 1, 100, 0, 0, 0, 0, 0);
    g_drawn.push_back({g_camera.F(kWorld + kPlace + 8), g_armsEye[2], g_root.F(kLocal + kPlace + 8), g_matrices[0], marker, g_list[0], g_count[0]});
    g_matrices[0] = static_cast<std::uint32_t>(100 + g_drawn.size());
    const float colour[2][4] = {{1, 0, 0, 1}, {0, 0, 1, 1}};
    ID3D11RenderTargetView* const to = g_ownTarget ? g_ownTarget.Get() : g_target.Get();
    g_gpu->context->OMSetRenderTargets(1, &to, nullptr);
    g_gpu->context->ClearRenderTargetView(to, colour[g_drawn.size() % 2 ? 0 : 1]);
    if (g_onceAFrame && g_drawn.size() == 1) g_signal(11);
    g_signal(7);
    g_safe(false);
    if (std::exchange(g_drawThrows, false)) throw std::runtime_error("a test's");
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

struct FakeSwap {
    void** methods;
    std::array<void*, 18> own{};
};
HRESULT STDMETHODCALLTYPE GetBuffer(IDXGISwapChain*, UINT, REFIID as, void** out) { return g_screen->QueryInterface(as, out); }

struct Game {
    std::filesystem::path file = std::filesystem::temp_directory_path() / ("uht-creation-draw-" + std::to_string(GetCurrentProcessId()) + ".settings");
    FakeSwap swap;
    void* renderer[1] = {&swap};
    std::unique_ptr<eyes::Eyes> eyes;

    explicit Game(const char* settings, bool finishes = false) {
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
        swap.own[9] = reinterpret_cast<void*>(&GetBuffer), swap.methods = swap.own.data();
        MakeScreen(kW, kH);
        if (finishes) {
            g_own = g_gpu->Texture(test::Image(kW, kH));
            if (FAILED(g_gpu->device->CreateRenderTargetView(g_own.Get(), nullptr, &g_ownTarget))) throw std::runtime_error("CreateRenderTargetView");
        }

        Layout layout;
        layout.unitsPerMetre = 70, layout.storage = Storage::Packed, layout.transformSize = 0x34;
        layout.local = kLocal, layout.world = kWorld, layout.parent = kParent;
        layout.frustum = kFrustum, layout.frustumRight = kFrustum + 4, layout.frustumTop = kFrustum + 8, layout.frustumNear = kFrustum + 16;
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
            found.hud = code::HudCalls{{Rva(&g_hud[0]), Rva(&g_hud[1]), Rva(&g_hud[2])}, Rva(&g_finalTarget)};
        }
        p.armsEye = Rva(g_armsEye), p.armsCamera = Rva(&g_armsCamera), p.viewState = Rva(&g_views), p.viewBytes = 4;
        found.screen.frame = p.frame, found.screen.resize = Rva(reinterpret_cast<const void*>(&EngineResize));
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
                               reinterpret_cast<void*>(&EngineSearch)})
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
        g_huds.clear(), g_searched.clear();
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
    CHECK(g_searched.size() == 1 && std::abs(g_searched[0].at - g_drawn[1].camera / 2) < 1e-4f && g_searched[0].left == -1);
    CHECK(g_camera.F(kWorld + kPlace + 8) == 0);
    // The HUD is left out of both eyes and drawn once, over them.
    CHECK(g_huds == (std::vector<int>{242, 342}));
    CHECK(g_hud[0] == &EngineHud<1> && g_hud[1] == &EngineHud<2> && g_hud[2] == &EngineHud<3>);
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
    cameraunlock::hooks::InitializeHooksOrThrow();
    test::Run("nothing of the game is hooked until 3D is wanted", TestNothingIsHookedUntilItIsWanted);
    test::Run("both eyes are drawn and everything is put back", TestBothEyesAreDrawnAndEverythingIsPutBack);
    test::Run("the engine's threads are told by the second eye", TestTheEnginesThreadsAreToldByTheSecondEye);
    test::Run("each eye is brought to the back buffer", TestEachEyeIsBroughtToTheBackBuffer);
    test::Run("both eyes draw from the frame's one search", TestBothEyesDrawFromTheFramesOneSearch);
    test::Run("another size lets go of the last one's pictures", TestAnotherSizeLetsGoOfTheLastOnesPictures);
    g_screen.Reset(), g_target.Reset();
    return test::Tally();
}
