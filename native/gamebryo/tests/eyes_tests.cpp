// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The frame that src/view_eyes.cpp draws for two eyes, with the backend's own view and crosshair code round it. The game is
// a step that paints the screen and notes the camera it was drawn from, on Windows' software renderer.

#include <Windows.h>
#include <d3d9.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <numbers>
#include <stdexcept>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>

#include "aim_marker_overlay.h"
#include "check.h"
#include "gpu9.h"
#include "live.h"
#include "stereo/stereo_math.h"
#include "trackers.h"
#include "view_eyes.h"
#include "view_gates.h"
#include "view_passes.h"
#include "view_state.h"
#include "vr/vr_glass.h"
#include "vr_blocks.h"
#include "wine.h"
#include "world_query.h"

namespace vr = uht::vr;
namespace live = uht::gamebryo::live;
namespace gamebryo = uht::gamebryo;
namespace view = uht::gamebryo::view;
using uht::gamebryo::Addresses;
using uht::gamebryo::Bindings;
using uht::test::Gpu9;
using uht::test::Image;
using uht::test::Near;
using uht::test::Px;
using uht::test::Same;

namespace uht::gamebryo {

// Five metres to whatever is looked at.
WorldHit TraceWorld(const cameraunlock::math::Vec3&, const cameraunlock::math::Vec3&, float, bool collision) { return {true, !collision, 350}; }

}  // namespace uht::gamebryo

namespace {

constexpr float kClean[9]{0, 0, 1, 1, 0, 0, 0, 1, 0};  // ahead along y, up along z and right along x
constexpr float kEye[3]{100, 200, 300};
constexpr float kLens[7]{-1, 1, 0.5f, -0.5f, 5, 10000, 0};
constexpr float kUnits = 70;  // to a metre
const Px kFirst{200, 30, 30}, kSecond{30, 30, 200}, kThird{30, 200, 30}, kHud{255, 255, 255};

struct Drawn {
    float matrix[9], at[3], lens[4], aside;
    float gun[12];  // the rotation and place of the gun's camera as the gun is drawn
    bool scope;
    float seenFrom[16];  // the rotation, place and lens that the rooms in view were last asked for with
    int asked;           // how often in this frame, the game's own time included
};

struct Game {
    Gpu9 gpu;  // with a screen that has no alpha, as the game has
    alignas(4) std::array<std::uint8_t, 0x200> camera{}, scene{}, hud{}, gun{}, main{};
    std::uint8_t *cameraAt = camera.data(), *sceneAt = scene.data(), *hudAt = hud.data(), *gunAt = gun.data(), *mainAt = main.data();
    bool gunClean = false;  // the gun's camera is given the clean rotation, not the one that the world camera has by then
    float gunDrawn[12]{};
    void* none = nullptr;
    float setting = 75;
    std::int32_t frame = 0;  // the renderer's, as at Layout::rendererFrame
    std::int32_t* renderer = &frame;
    std::uint8_t menus[4]{};  // a conversation, and a trader's goods over it
    std::vector<Drawn> drawn;
    std::uint8_t world = 0, shadowScene = 0;
    void* worldAt = &world;
    bool forgotten = false, occluders = false;
    float seenFrom[16]{};
    int asked = 0;
    bool asks = true;
    std::filesystem::path file = std::filesystem::temp_directory_path() / (L"uht-gamebryo-eyes-" + std::to_wstring(GetCurrentProcessId()) + L".settings");
} * g_game = nullptr;

__declspec(noinline) void __cdecl DrawGun(void* camera, void*, std::uint32_t) {
    std::memcpy(g_game->gunDrawn, static_cast<std::uint8_t*>(camera) + 0x68, sizeof g_game->gunDrawn);
}
__declspec(noinline) void __fastcall NoSky(void*, void*, void*) { g_game->none = nullptr; }
__declspec(noinline) void __fastcall NoSkeleton(void*, void*) { g_game->none = &g_game->none, g_game->none = nullptr; }

__declspec(noinline) void __fastcall ForgetSeen(void* world, void*, bool cells, bool rooms) {
    CHECK(world == g_game->worldAt && cells && rooms);
    g_game->forgotten = true, g_game->occluders = false;
}
__declspec(noinline) void __fastcall SeeOccluders(void* scene, void*, void* camera) {
    CHECK(scene == &g_game->shadowScene && camera == g_game->cameraAt && g_game->forgotten);
    g_game->occluders = true;
}
__declspec(noinline) void __fastcall SeeRooms(void* world, void*, void* camera) {
    Game& game = *g_game;
    CHECK(world == game.worldAt && camera == game.cameraAt && game.forgotten && game.occluders);
    std::memcpy(game.seenFrom, game.cameraAt + 0x68, 12 * sizeof(float));
    std::memcpy(game.seenFrom + 12, game.cameraAt + 0xDC, 4 * sizeof(float));
    game.forgotten = game.occluders = false;
    ++game.asked;
}

// Of its own in the image, so that MinHook has room in it.
__declspec(noinline) void DrawWorld() {
    Game& game = *g_game;
    Drawn d;
    std::memcpy(d.matrix, game.cameraAt + 0x68, sizeof d.matrix);
    std::memcpy(d.at, game.cameraAt + 0x8C, sizeof d.at);
    std::memcpy(d.lens, game.cameraAt + 0xDC, sizeof d.lens);
    d.aside = view::g->weapon.aside;
    d.scope = game.hud[0x1FC] != 0;
    std::memcpy(d.seenFrom, game.seenFrom, sizeof d.seenFrom);
    d.asked = game.asked;
    // The gun's camera has the world camera's rotation and a place of its own, which knows nothing of the head.
    std::memcpy(game.gunAt + 0x68, game.gunClean ? kClean : d.matrix, sizeof d.matrix);
    std::memcpy(game.gunAt + 0x8C, kEye, sizeof kEye);
    reinterpret_cast<void(__cdecl*)(void*, void*, std::uint32_t)>(live::A().renderAccumulator)(game.gunAt, nullptr, 0);
    std::memcpy(d.gun, game.gunDrawn, sizeof d.gun);
    CHECK(game.frame == 0);
    game.frame = 1;
    const Px p = std::array{kFirst, kSecond, kThird}[game.drawn.size() % 3];
    game.gpu.device->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_ARGB(255, p.r, p.g, p.b), 1, 0);
    game.drawn.push_back(d);
}

__declspec(noinline) void __fastcall RenderFrame(void*, void*, void*, bool, bool) { DrawWorld(); }
std::atomic<int> g_way = -1;
template <int N>
__declspec(noinline) void __fastcall RenderWay(void*, void*, void*, bool third) {
    g_way = N;
    CHECK(third == (N == 1));
    DrawWorld();
}

// What the game does for a frame: it takes one of the two ways itself, or goes through its step.
void Step(Game& game, void* texture = nullptr, bool menu = false, int way = 0) {
    game.asked = 0;
    if (game.asks) {
        const Addresses& a = live::A();
        reinterpret_cast<void(__fastcall*)(void*, void*, bool, bool)>(a.forgetSeen)(game.worldAt, nullptr, true, true);
        reinterpret_cast<void(__fastcall*)(void*, void*, void*)>(a.seeOccluders)(&game.shadowScene, nullptr, game.cameraAt);
        reinterpret_cast<void(__fastcall*)(void*, void*, void*)>(a.seeRooms)(game.worldAt, nullptr, game.cameraAt);
    }
    const auto& ways = live::A().renderWays;
    if (ways[0]) return reinterpret_cast<void(__fastcall*)(void*, void*, void*, bool)>(ways[way])(&game, nullptr, texture, way == 1);
    reinterpret_cast<void(__fastcall*)(void*, void*, void*, bool, bool)>(live::A().renderFrame)(&game, nullptr, texture, menu, false);
}

void __fastcall NoProjection(void*) {}

void __cdecl EndFrame() {
    if (g_game->frame == 2) g_game->frame = 0;
}

void Set(Game& game, const char* settings) {
    std::ofstream(game.file, std::ios::binary | std::ios::trunc) << settings;
    Sleep(300);
}

void PlaceCamera(Game& game, float zoom = 1) {
    float lens[7];
    std::memcpy(lens, kLens, sizeof lens);
    for (int i = 0; i < 4; ++i) lens[i] /= zoom;
    std::memcpy(game.cameraAt + 0x68, kClean, sizeof kClean);
    std::memcpy(game.cameraAt + 0x8C, kEye, sizeof kEye);
    std::memcpy(game.cameraAt + 0xDC, lens, sizeof lens);
}

// A frame of the game's: the world, a HUD bar along the top, and Present. Answers what is on the screen then.
Image Frame(Game& game) {
    game.drawn.clear();
    Step(game);
    CHECK(game.frame == 1);
    const D3DRECT bar{0, 0, Gpu9::kWidth, 4};
    game.gpu.device->Clear(1, &bar, D3DCLEAR_TARGET, D3DCOLOR_ARGB(255, 255, 255, 255), 1, 0);
    view::eyes::Present(game.gpu.device.Get());
    game.frame = 0;
    view::g->hasRotation = view::g->hasPosition = view::g->untracked = false;
    PlaceCamera(game);
    Microsoft::WRL::ComPtr<IDirect3DSurface9> screen;
    game.gpu.device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &screen);
    return game.gpu.Read(screen.Get());
}

bool At(const Drawn& d, float right, float ahead = 0, float up = 0) {
    return Near(d.at[0], kEye[0] + right, 1e-2) && Near(d.at[1], kEye[1] + ahead, 1e-2) && Near(d.at[2], kEye[2] + up, 1e-2);
}
bool Turned(const Drawn& d, const float (&m)[9]) {
    for (int i = 0; i < 9; ++i)
        if (!Near(d.matrix[i], m[i], 1e-4)) return false;
    return true;
}
bool Lens(const Drawn& d, float left, float right, float up, float down) {
    return Near(d.lens[0], left, 1e-4) && Near(d.lens[1], right, 1e-4) && Near(d.lens[2], up, 1e-4) && Near(d.lens[3], down, 1e-4);
}

// The rooms that the game takes for seen are the ones that this picture's own camera sees.
bool RoomsOfItsOwn(const Drawn& d) {
    return std::memcmp(d.seenFrom, d.matrix, sizeof d.matrix) == 0 && std::memcmp(d.seenFrom + 9, d.at, sizeof d.at) == 0 &&
           std::memcmp(d.seenFrom + 12, d.lens, sizeof d.lens) == 0;
}

// The gun is seen from where the world is, so it stays where it points as the head turns.
bool GunWithWorld(const Drawn& d) {
    for (int i = 0; i < 9; ++i)
        if (!Near(d.gun[i], d.matrix[i], 1e-4)) return false;
    for (int i = 0; i < 3; ++i)
        if (!Near(d.gun[9 + i], d.at[i], 1e-2)) return false;
    return true;
}

void TestFlat(Game& game) {
    std::printf("-- with 3D and VR off the frame is the game's own\n");
    const Image i = Frame(game);
    CHECK(game.drawn.size() == 1 && At(game.drawn[0], 0) && Lens(game.drawn[0], -1, 1, 0.5f, -0.5f));
    CHECK(game.drawn[0].asked == 1 && RoomsOfItsOwn(game.drawn[0]));
    CHECK(Same(i.At(20, 20), kFirst) && Same(i.At(60, 20), kFirst) && Same(i.At(20, 1), kHud));
}

void TestDeep(Game& game) {
    std::printf("-- 3D: two eyes side by side, and the HUD over both\n");
    Set(game, "Enabled=true\nOutput=half-side-by-side\nDepth=2.5\n");
    Frame(game);
    Frame(game);
    const Image i = Frame(game);
    CHECK(game.drawn.size() == 2);
    if (game.drawn.size() != 2) return;
    const Drawn &left = game.drawn[0], &right = game.drawn[1];
    // 2.5% of the picture's width for what is farthest off, with the screen three metres away.
    const float apart = right.at[0] - kEye[0];
    CHECK(At(left, 0) && At(right, apart) && apart > 1 && apart < 40);
    CHECK(Turned(left, kClean) && Turned(right, kClean));
    CHECK(left.aside == 0 && Near(right.aside, apart, 1e-3));
    CHECK(RoomsOfItsOwn(left) && RoomsOfItsOwn(right));
    CHECK(Lens(left, -1, 1, 0.5f, -0.5f) && Lens(right, -1, 1, 0.5f, -0.5f));
    CHECK(Same(i.At(20, 20), kFirst) && Same(i.At(60, 20), kSecond));
    CHECK(Same(i.At(20, 1), kHud) && Same(i.At(60, 1), kHud));
    // The still picture behind a menu, and one drawn into a texture, are drawn once.
    game.drawn.clear();
    const bool still = !live::A().renderWays[0];
    if (still) Step(game, nullptr, true);
    game.frame = 0;
    Step(game, &game);
    CHECK(game.drawn.size() == (still ? 2u : 1u) && At(game.drawn.front(), 0) && At(game.drawn.back(), 0));
    view::eyes::Present(game.gpu.device.Get());
    game.frame = 0;
}

// The head 25 cm to the right and turned 30 degrees left, in a headset whose lenses are wider on the outside.
std::array<float, 33> Headset(float x, float yawDeg) {
    const float half = yawDeg * std::numbers::pi_v<float> / 360;
    std::array<float, 33> v{x, 0, 0, 0, std::sin(half), 0, std::cos(half)};
    const auto eye = [&v](std::size_t at, float aside, float left, float right) {
        const float all[11]{aside, 0, 0, 0, 0, 0, 1, std::atan(left), std::atan(right), std::atan(1.1f), std::atan(-1.2f)};
        std::memcpy(&v[at], all, sizeof all);
    };
    eye(7, -0.032f, -1.3f, 0.9f);
    eye(18, 0.032f, -0.9f, 1.3f);
    v[32] = 1;
    return v;
}

void TestInside(Game& game) {
    std::printf("-- VR: each eye where the head has it, through its own lens\n");
    uht::test::App app(GetCurrentProcessId());
    Set(game, "Enabled=true\nHeadset=true\nDepth=2.5\n");
    std::uint64_t id = 0;
    const auto frame = [&](float x, float yaw) {
        app.Write(1, ++id, Headset(x, yaw), 640, 720);
        return Frame(game);
    };
    frame(0, 0);
    frame(0, 0);
    Image i = frame(0, 0);
    CHECK(game.drawn.size() == 2);
    if (game.drawn.size() != 2) return;
    CHECK(At(game.drawn[0], -0.032f * kUnits) && At(game.drawn[1], 0.032f * kUnits));
    CHECK(Turned(game.drawn[0], kClean) && Turned(game.drawn[1], kClean));
    CHECK(Lens(game.drawn[0], -1.3f, 0.9f, 1.1f, -1.2f) && Lens(game.drawn[1], -0.9f, 1.3f, 1.1f, -1.2f));
    // The window has the left eye's.
    CHECK(Same(i.At(20, 20), kFirst) && Same(i.At(60, 20), kFirst));

    frame(0.25f, 30);
    CHECK(game.drawn.size() == 2);
    if (game.drawn.size() != 2) return;
    const float c = std::cos(std::numbers::pi_v<float> / 6), s = std::sin(std::numbers::pi_v<float> / 6), out = 0.032f * kUnits;
    CHECK(At(game.drawn[0], 0.25f * kUnits - out * c, -out * s) && At(game.drawn[1], 0.25f * kUnits + out * c, out * s));
    const float turned[9]{-s, 0, c, c, 0, s, 0, 1, 0};
    CHECK(Turned(game.drawn[0], turned) && Turned(game.drawn[1], turned));
    CHECK(GunWithWorld(game.drawn[0]) && GunWithWorld(game.drawn[1]));
    CHECK(RoomsOfItsOwn(game.drawn[0]) && RoomsOfItsOwn(game.drawn[1]) && game.drawn[1].asked == 3);
    game.gunClean = true;
    frame(0.25f, 30);
    CHECK(game.drawn.size() == 2 && Turned(game.drawn[0], turned) && GunWithWorld(game.drawn[0]) && GunWithWorld(game.drawn[1]));
    game.gunClean = false;

    // As the frame is done the camera is the game's own again.
    game.drawn.clear();
    app.Write(1, ++id, Headset(0.25f, 30), 640, 720);
    Step(game);
    CHECK(std::memcmp(game.cameraAt + 0x68, kClean, sizeof kClean) == 0 && std::memcmp(game.cameraAt + 0x8C, kEye, sizeof kEye) == 0 &&
          std::memcmp(game.cameraAt + 0xDC, kLens, sizeof kLens) == 0);
    CHECK(std::memcmp(game.seenFrom, kClean, sizeof kClean) == 0 && std::memcmp(game.seenFrom + 12, kLens, 4 * sizeof(float)) == 0);
    view::eyes::Present(game.gpu.device.Get());
    game.frame = 0;

    // A frame before which the game asked for no scene, as while it loads, is drawn without asking either.
    game.asks = false;
    frame(0.25f, 30);
    CHECK(game.drawn.size() == 2 && game.drawn[1].asked == 0);
    game.asks = true;

    std::printf("-- VR: a scope magnifies in its glass alone\n");
    game.hud[0x1FC] = 1;
    const float unzoomed = 0.75f * std::tan(75 * std::numbers::pi_v<float> / 360), zoom = 0.5f / (unzoomed / 2);
    for (int n = 0; n < 2; ++n) {
        PlaceCamera(game, zoom);
        frame(0, 0);
        CHECK(game.hud[0x1FC] == 1);
    }
    CHECK(game.drawn.size() == 3);
    if (game.drawn.size() != 3) return;
    const float across = vr::GlassLens(2);
    CHECK(At(game.drawn[0], 0) && Turned(game.drawn[0], kClean) && Lens(game.drawn[0], -across, across, across, -across));
    CHECK(Lens(game.drawn[1], -1.3f, 0.9f, 1.1f, -1.2f) && Lens(game.drawn[2], -0.9f, 1.3f, 1.1f, -1.2f));
    // With the flag up the game would draw a band of the picture and the scope over it.
    for (const Drawn& d : game.drawn) CHECK(!d.scope && RoomsOfItsOwn(d));
    game.hud[0x1FC] = 0;

    std::printf("-- VR: where the headset has no glass for it, the game's own scope is over the HUD\n");
    game.hud[0x1FC] = 1;
    PlaceCamera(game, 0.5f / unzoomed);
    app.Write(1, ++id, Headset(0, 0), 640, 720);
    game.drawn.clear();
    Step(game);
    CHECK(game.drawn.size() == 2 && !game.drawn[0].scope && !game.drawn[1].scope && game.hud[0x1FC] == 1);
    view::eyes::Present(game.gpu.device.Get());
    game.frame = 0;
    PlaceCamera(game);
    game.hud[0x1FC] = 0;

    std::printf("-- VR: the player stays inside in a conversation, and not in a menu over it\n");
    // The aim mark goes with the first of the two, and the player's place with the second.
    CHECK(view::HeldBy(view::g->profile).empty() && view::HeldInside(view::g->profile).empty());
    game.menus[1] = 1;
    CHECK(view::HeldBy(view::g->profile) == "a conversation" && view::HeldInside(view::g->profile).empty());
    frame(0.25f, 30);
    uht::pose::HeadPose head;
    CHECK(game.drawn.size() == 2 && view::g->applier->Last(head) && std::fabs(head.yaw) > 29);
    game.menus[2] = 1;
    frame(0.25f, 30);
    CHECK(game.drawn.size() == 1 && At(game.drawn[0], 0) && Lens(game.drawn[0], -1, 1, 0.5f, -0.5f));
    CHECK(view::g->applier->Last(head) && head.yaw == 0);
    game.menus[1] = game.menus[2] = 0;

    // Neither zoom without a scope, nor the headset taken off.
    PlaceCamera(game, zoom);
    i = frame(0, 0);
    CHECK(game.drawn.size() == 2 && Lens(game.drawn[0], -1.3f, 0.9f, 1.1f, -1.2f));

    std::printf("-- VR: put on again, the headset faces where the player does by then\n");
    app.Write(0, ++id, Headset(0, 0), 640, 720);
    Frame(game);
    const float left[9]{-1, 0, 0, 0, 0, 1, 0, 1, 0};
    for (int n = 0; n < 3; ++n) {
        std::memcpy(game.cameraAt + 0x68, left, sizeof left);
        frame(0, 0);
    }
    CHECK(game.drawn.size() == 2 && Turned(game.drawn[0], left) && Turned(game.drawn[1], left));

    std::printf("-- VR: so it does after a menu, a headset taken off or VR switched off, that no world was drawn in\n");
    const auto still = [&](int on) {
        app.Write(on, ++id, Headset(0, 0), 640, 720);
        view::eyes::Present(game.gpu.device.Get());
    };
    enum class Away { HeadsetOff, Menu, SwitchedOff };
    for (const Away away : {Away::HeadsetOff, Away::Menu, Away::SwitchedOff}) {
        app.Write(0, ++id, Headset(0, 0), 640, 720);
        Frame(game);
        for (int n = 0; n < 3; ++n) {
            std::memcpy(game.cameraAt + 0x68, left, sizeof left);
            frame(0, 0);
        }
        CHECK(game.drawn.size() == 2 && Turned(game.drawn[0], left));
        game.menus[1] = game.menus[2] = away == Away::Menu;
        if (away == Away::SwitchedOff) Set(game, "Enabled=false\n");
        for (int n = 0; n < 2; ++n) still(away != Away::HeadsetOff);
        if (away == Away::SwitchedOff) Set(game, "Enabled=true\nHeadset=true\nDepth=2.5\n");
        game.menus[1] = game.menus[2] = 0;
        for (int n = 0; n < 2; ++n) still(1);
        frame(0, 0);
        CHECK(game.drawn.size() == 2 && Turned(game.drawn[0], kClean) && Turned(game.drawn[1], kClean));
    }
    app.Write(0, ++id, Headset(0, 0), 640, 720);

    std::printf("-- with VR and 3D off again the frame is the game's own\n");
    Set(game, "Enabled=false\n");
    Frame(game);
    i = Frame(game);
    CHECK(game.drawn.size() == 1 && At(game.drawn[0], 0) && Same(i.At(20, 20), kFirst) && Same(i.At(60, 20), kFirst));
}

void TestWays(Game& game) {
    std::printf("-- the game's frame takes the ways to draw the world itself: two eyes by either, once into a texture\n");
    Set(game, "Enabled=true\nOutput=half-side-by-side\nDepth=2.5\n");
    Frame(game);
    Frame(game);
    for (const int way : {0, 1}) {
        game.drawn.clear();
        g_way = -1;
        Step(game, nullptr, false, way);
        CHECK(g_way == way && game.drawn.size() == 2 && At(game.drawn[0], 0) && game.drawn[1].at[0] > kEye[0] + 1);
        view::eyes::Present(game.gpu.device.Get());
        game.frame = 0;
        PlaceCamera(game);
    }
    Set(game, "Enabled=false\n");
    Frame(game);
    Frame(game);
    CHECK(game.drawn.size() == 1);
    // Both are the game's own code again: a hook begins with a jump.
    for (const std::uintptr_t at : live::A().renderWays) CHECK(*reinterpret_cast<const std::uint8_t*>(at) != 0xE9);
}

}  // namespace

int main(int count, char**) {
    // With an argument the game is one whose own frame takes the ways to draw the world, as Fallout 3 is.
    const bool ways = count > 1;
    if (uht::test::SkippedUnderWine("it has no Direct3D 9 on Direct3D 12")) return uht::test::Tally();
    cameraunlock::hooks::InitializeHooksOrThrow();
    Game game;
    g_game = &game;
    Bindings b;
    b.addr.sceneGraphBase = reinterpret_cast<std::uintptr_t>(&game.sceneAt);
    b.addr.hudMainMenu = reinterpret_cast<std::uintptr_t>(&game.hudAt);
    b.addr.playerBase = reinterpret_cast<std::uintptr_t>(&game.none);
    b.addr.gameMain = reinterpret_cast<std::uintptr_t>(&game.mainAt);
    b.addr.renderAccumulator = reinterpret_cast<std::uintptr_t>(&DrawGun);
    b.addr.setupSkyGeometry = reinterpret_cast<std::uintptr_t>(&NoSky);
    b.addr.updateFirstPerson = reinterpret_cast<std::uintptr_t>(&NoSkeleton);
    b.addr.fovSetting = reinterpret_cast<std::uintptr_t>(&game.setting);
    b.addr.updateCameraProjection = reinterpret_cast<std::uintptr_t>(&NoProjection);
    b.addr.renderFrame = reinterpret_cast<std::uintptr_t>(&RenderFrame);
    if (ways) b.addr.renderWays = {reinterpret_cast<std::uintptr_t>(&RenderWay<0>), reinterpret_cast<std::uintptr_t>(&RenderWay<1>)};
    b.addr.renderer = reinterpret_cast<std::uintptr_t>(&game.renderer);
    b.addr.endFrame = reinterpret_cast<std::uintptr_t>(&EndFrame);
    b.addr.tesWorld = reinterpret_cast<std::uintptr_t>(&game.worldAt);
    b.addr.forgetSeen = reinterpret_cast<std::uintptr_t>(&ForgetSeen);
    b.addr.seeOccluders = reinterpret_cast<std::uintptr_t>(&SeeOccluders);
    b.addr.seeRooms = reinterpret_cast<std::uintptr_t>(&SeeRooms);
    b.addr.menuVisibility = reinterpret_cast<std::uintptr_t>(game.menus);
    b.menus = {{"DialogMenu", 1}, {"BarterMenu", 2}};
    b.layout.sceneCamera = 0x10;
    b.layout.cameraTransform = 0x68;
    b.layout.cameraPosition = 0x8C;
    b.layout.cameraFrustum = 0xDC;
    b.layout.frustumBytes = 28;
    b.layout.mainWeaponCamera = 0xA0;
    b.layout.hudScope = 0x1FC;
    b.layout.hudCrosshair = 0x20;
    b.sceneVtable = 0x11111111, b.cameraVtable = 0x22222222, b.hudVtable = 0x33333333;
    b.playerVtables = {0x44444444};
    b.tileVtables = {0x55555555};
    std::memcpy(game.sceneAt, &b.sceneVtable, 4);
    std::memcpy(game.cameraAt, &b.cameraVtable, 4);
    std::memcpy(game.hudAt, &b.hudVtable, 4);
    std::memcpy(game.sceneAt + 0x10, &game.cameraAt, 4);
    std::memcpy(game.gunAt, &b.cameraVtable, 4);
    std::memcpy(game.gunAt + 0xDC, std::array{-0.7f, 0.7f, 0.35f, -0.35f, 5.0f, 10000.0f, 0.0f}.data(), 28);
    std::memcpy(game.mainAt + 0xA0, &game.gunAt, 4);
    live::Set(b);
    PlaceCamera(game);

    uht::Config config;
    config.udp_port = 47561;  // not one that a tracker sends to
    uht::view::Trackers trackers(config);
    gamebryo::view::g = new gamebryo::view::State{gamebryo::profile::Parse(
        "schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"gamebryo\"\n[zoom]\nbase = \"setting.fDefaultWorldFOV:Display\"\n"
        "[vr]\nstays_in = [\"menu.DialogMenu\"]\n"
        "[[gate]]\nkind = \"while_true\"\npath = \"menu.DialogMenu\"\nreason = \"a conversation\"\n"
        "[[gate]]\nkind = \"while_true\"\npath = \"menu.BarterMenu\"\nreason = \"goods\"\n", "test")};
    gamebryo::view::g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    uht::view::OwnPresents9();
    std::ofstream(game.file) << "Enabled=false\n";
    gamebryo::view::eyes::Install(game.file.wstring());
    gamebryo::view::passes::Install();
    if (cameraunlock::hooks::HookManager::Instance().EnableAllHooks() != cameraunlock::hooks::HookStatus::Ok) throw std::runtime_error("the hooks were not enabled");

    uht::test::Run("TestFlat", [&] { TestFlat(game); });
    uht::test::Run("TestDeep", [&] { TestDeep(game); });
    uht::test::Run("TestInside", [&] { TestInside(game); });
    if (ways) uht::test::Run("TestWays", [&] { TestWays(game); });
    gamebryo::view::eyes::LetGo();
    std::filesystem::remove(game.file);
    return uht::test::Tally();
}
