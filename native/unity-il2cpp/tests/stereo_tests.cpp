// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "check.h"
#include "engine_member.h"
#include "field_way.h"
#include "player_loop.h"
#include "spent.h"
#include "stereo_engine.h"
#include "stereo_layers.h"
#include "switched_off.h"

namespace {

using namespace uht::unity;

int g_types[8];

LoopSystem System(int type, int under) { return {&g_types[type], nullptr, nullptr, nullptr, under}; }

LoopSystem Ours() { return {&g_types[7], &g_types[7], nullptr, nullptr, 5}; }

// The loop as "type:under" in a row, ours as "o".
std::string Text(const std::vector<LoopSystem>& loop) {
    std::string out;
    for (const LoopSystem& s : loop) {
        const auto type = static_cast<const int*>(s.type) - g_types;
        out += (out.empty() ? "" : " ") + (type == 7 ? std::string("o") : std::to_string(type)) + ":" + std::to_string(s.under);
    }
    return out;
}

// 0 holds 1 (which holds 2 and 3, and 3 holds 4) and 5 (which holds 6).
std::vector<LoopSystem> Loop() { return {System(0, 6), System(1, 3), System(2, 0), System(3, 1), System(4, 0), System(5, 1), System(6, 0)}; }

void PlayerLoops() {
    std::vector<LoopSystem> loop = Loop();
    CHECK(InsertAfter(loop, &g_types[2], Ours()).empty());
    CHECK(Text(loop) == "0:7 1:4 2:0 o:0 3:1 4:0 5:1 6:0");
    CHECK(loop[3].updateDelegate == &g_types[7]);

    // After a system that holds others comes after those too, in the same parent.
    loop = Loop();
    CHECK(InsertAfter(loop, &g_types[3], Ours()).empty());
    CHECK(Text(loop) == "0:7 1:4 2:0 3:1 4:0 o:0 5:1 6:0");

    // The last of the row, and a system right under the root.
    loop = Loop();
    CHECK(InsertAfter(loop, &g_types[6], Ours()).empty());
    CHECK(Text(loop) == "0:7 1:3 2:0 3:1 4:0 5:2 6:0 o:0");
    loop = Loop();
    CHECK(InsertAfter(loop, &g_types[1], Ours()).empty());
    CHECK(Text(loop) == "0:7 1:3 2:0 3:1 4:0 o:0 5:1 6:0");

    // A game may have the same system twice: the first is the one.
    loop = {System(0, 2), System(2, 0), System(2, 0)};
    CHECK(InsertAfter(loop, &g_types[2], Ours()).empty());
    CHECK(Text(loop) == "0:3 2:0 o:0 2:0");
}

void PlayerLoopRefusals() {
    const auto refused = [](std::vector<LoopSystem> loop, int after) {
        const std::string before = Text(loop);
        return !InsertAfter(loop, &g_types[after], Ours()).empty() && Text(loop) == before;
    };
    CHECK(refused({}, 2));
    CHECK(refused(Loop(), 7));
    CHECK(refused(Loop(), 0));
    // Counts of direct children alone, or anything else that does not add up, is a layout nobody knows.
    CHECK(refused({System(0, 2), System(1, 2), System(2, 0), System(3, 0), System(5, 0)}, 2));
    CHECK(refused({System(0, 2), System(1, 2), System(2, 0)}, 2));
    CHECK(refused({System(0, 2), System(1, -1), System(2, 0)}, 2));
}

void Routes() {
    // The managed method wherever the build kept it.
    CHECK(RouteOf(true, true, true, false) == Route::Compiled);
    CHECK(RouteOf(true, false, true, true) == Route::Compiled);
    // Sons of the Forest (2022.2): Camera::Render, and Camera::get_rect_Injected on the managed camera.
    CHECK(RouteOf(false, true, false, false) == Route::Call);
    CHECK(RouteOf(false, false, true, false) == Route::InjectedObject);
    // Blue Prince (6000.0): Camera::Render_Injected on the native one.
    CHECK(RouteOf(false, false, true, true) == Route::InjectedPointer);
    CHECK(RouteOf(false, false, false, true) == Route::None);
}

struct Three {
    float x, y, z;
};

struct Fake {
    float depth = 3;
    Three at{1, 2, 3};
};

float GetDepth(void* self) { return static_cast<Fake*>(self)->depth; }
void SetDepth(void* self, float v) { static_cast<Fake*>(self)->depth = v; }
void GetAt(void* self, Three* out) { *out = static_cast<Fake*>(self)->at; }
void SetAt(void* self, const Three* v) { static_cast<Fake*>(self)->at = *v; }

template <class F>
void* Code(F f) {
    return reinterpret_cast<void*>(f);
}

int Region(void* from, int x, const Three* at) { return from == at ? x : x + static_cast<int>(at->z); }

// The engine's side of a call takes and gives a struct by pointer, and anything else as it is.
void EngineCalls() {
    Fake fake;
    CHECK(CallEngine<float>(Code(&GetDepth), &fake) == 3);
    CallEngine<void>(Code(&SetDepth), &fake, 5.0f);
    CHECK(fake.depth == 5);
    const Three at = CallEngine<Three>(Code(&GetAt), &fake);
    CHECK(at.x == 1 && at.y == 2 && at.z == 3);
    CallEngine<void>(Code(&SetAt), &fake, Three{7, 8, 9});
    CHECK(fake.at.x == 7 && fake.at.y == 8 && fake.at.z == 9);
    CHECK(CallEngineStatic<int>(Code(&Region), static_cast<void*>(&fake), 4, Three{1, 2, 3}) == 7);
}

// The Mono host's StereoLayersTests.
void Layers() {
    // The picture is taken after the last camera with depth and before the HUD's.
    StereoLayers l = StereoLayers::Of({-1, 0, 1, 5}, {false, false, true, true});
    CHECK(l.scene == 2 && l.splitDepth > 0 && l.splitDepth < 1);
    // With no HUD camera, after every camera.
    l = StereoLayers::Of({0, 3}, {false, false});
    CHECK(l.scene == 2 && l.splitDepth > 3);
    // A flat camera under one with depth is part of the scene.
    CHECK(StereoLayers::Of({-5, 0, 1}, {true, false, true}).scene == 2);
    // A game drawn by flat cameras alone has no scene.
    CHECK(StereoLayers::Of({0, 1}, {true, true}).scene == 0);
    CHECK(StereoLayers::Of({}, {}).scene == 0);
    // A HUD camera level with the scene is drawn with it.
    l = StereoLayers::Of({0, 0, 2}, {false, true, true});
    CHECK(l.scene == 2 && l.splitDepth > 0 && l.splitDepth < 2);
    l = StereoLayers::Of({0, 0}, {false, true});
    CHECK(l.scene == 2 && l.splitDepth > 0);
    // No float lies between the two, so no camera of ours can draw between them.
    CHECK(StereoLayers::Of({1, std::nextafter(1.0f, 2.0f)}, {false, true}).scene == 2);
}

// URP's cameras stacked over the scene's.
void StackedHuds() {
    constexpr int world = 1 << 24, uiAndOne = kUiLayer | 1 << 23;
    // Gang Beasts' pause menu, which has a layer of its own beside the UI's, and the camera that draws one layer of its world.
    CHECK(IsHud({.cullingMask = uiAndOne}));
    CHECK(!IsHud({.cullingMask = world}));
    // The gun's, with the UI layer on it.
    CHECK(!IsHud({.goesWithHead = true, .cullingMask = uiAndOne}));
    // Prompts that stand in the world, drawn over it.
    CHECK(!IsHud({.goesWithHead = true, .cullingMask = kUiLayer}));
    // An orthographic one shows both eyes the same wherever it hangs.
    CHECK(IsHud({.orthographic = true, .goesWithHead = true, .cullingMask = world}));
    // What it runs over the picture is the scene's.
    CHECK(!IsHud({.post = true, .cullingMask = uiAndOne}));
    CHECK(!IsHud({.orthographic = true, .post = true, .cullingMask = kUiLayer}));
}

// Cameras by number: what each is, and what is stacked over it.
struct Cameras {
    struct One {
        Stacked is;
        uht::unity::Rect part{0, 0, 1, 1};
        std::vector<int> over;
        bool overlay = false;
        bool goesWithHead = false;
    };
    std::vector<One> all;
    mutable int asked = 0;

    const One& At(int c) const { return all[static_cast<std::size_t>(c)]; }
    bool DrawnWithAnother(int c) const { return At(c).overlay; }
    uht::unity::Rect Part(int c) const { return At(c).part; }
    bool Flat(int c) const { return At(c).is.orthographic; }
    std::vector<int> Over(int c) const { return At(c).over; }
    Stacked Looks(int c) const { return At(c).is; }
    bool GoesWithHead(int c) const {
        ++asked;
        return At(c).goesWithHead;
    }
};

void StackedHudsFound() {
    constexpr int world = 1;
    constexpr uht::unity::Rect whole{0, 0, 1, 1}, corner{0.7f, 0.7f, 0.3f, 0.3f};
    const Cameras::One scene{.is = {.cullingMask = world}}, flat{.is = {.orthographic = true, .cullingMask = kUiLayer}, .overlay = true},
        ui{.is = {.cullingMask = kUiLayer}, .overlay = true}, gun{.is = {.cullingMask = world}, .overlay = true, .goesWithHead = true};
    const auto over = [](Cameras::One c, std::vector<int> stack) {
        c.over = std::move(stack);
        return c;
    };

    // The scene, the gun, and a HUD with depth and a flat one. The gun is not asked whether it goes along: no HUD looks like it.
    Cameras of{{over(scene, {1, 2, 3}), gun, ui, flat}};
    const auto found = [&](const std::vector<int>& screen, const uht::unity::Rect& view, const std::vector<int>& hud) { return StackedHud(screen, view, of) == hud; };
    CHECK(found({0, 1, 2, 3}, whole, {2, 3}));
    CHECK(of.asked == 2);
    // The gun with the ammo count on it.
    of.all[1].is.cullingMask |= kUiLayer;
    CHECK(found({0, 1, 2, 3}, whole, {2, 3}));

    // A flat backdrop under a flat camera, the scene, and the HUD: nothing is a HUD until something with depth is drawn.
    of = {{over(flat, {1, 2, 3}), flat, gun, flat}};
    of.all[0].overlay = false;
    CHECK(found({0, 1, 2, 3}, whole, {3}));
    of.all[0].over = {1, 3};
    CHECK(found({0, 1, 2, 3}, whole, {}));

    // A map in a corner, with the frame around it stacked over it.
    of = {{over(scene, {2}), over(scene, {3}), flat, flat}};
    of.all[1].part = corner;
    CHECK(found({0, 1, 2, 3}, whole, {2}));
    CHECK(found({0, 1, 2, 3}, corner, {3}));

    // One HUD over two cameras of the scene, and twice over one, is one HUD.
    of = {{over(scene, {2}), over(scene, {2, 2}), flat}};
    CHECK(found({0, 1, 2}, whole, {2}));

    // What a stacked camera has in a stack of its own, from when it was none, is not drawn.
    of = {{over(scene, {1}), over(gun, {2}), flat}};
    CHECK(found({0, 1, 2}, whole, {}));
    // One that draws into a texture is not on the screen.
    of = {{over(scene, {1, 2}), flat, flat}};
    CHECK(found({0, 2}, whole, {2}));
}

void HudsUnderTheScene() {
    float over = 0;
    // The Forest: the world, the HUD, the prompts that stand in the world.
    CHECK(HudUnderScene({0, 1, 2}, {false, true, false}, over) == 1 && over > 2);
    // Under a HUD camera that is over the scene already.
    CHECK(HudUnderScene({0, 1, 2, 3}, {false, true, false, true}, over) == 1 && over > 2 && over < 3);
    // The last of two, so that the first goes under it in its turn.
    CHECK(HudUnderScene({0, 1, 2, 3}, {false, true, true, false}, over) == 2);

    // A background, and a HUD over everything, stay where they are.
    CHECK(HudUnderScene({-1, 0, 1}, {true, false, false}, over) == -1);
    CHECK(HudUnderScene({0, 1}, {false, true}, over) == -1);
    CHECK(HudUnderScene({0, 1}, {true, true}, over) == -1);
    CHECK(HudUnderScene({}, {}, over) == -1);
    // Level with a camera with depth, which may draw before it or after.
    CHECK(HudUnderScene({0, 0, 1}, {false, true, false}, over) == -1);
    CHECK(HudUnderScene({0, 1, 1}, {false, true, false}, over) == -1);
}

void Views() {
    const uht::unity::Rect whole{0, 0, 1, 1}, left{0, 0, 0.5f, 1}, right{0.5f, 0, 0.5f, 1}, top{0, 0.5f, 1, 0.5f}, bottom{0, 0, 1, 0.5f};
    // Two players' views.
    CHECK(!OnePicture({left, right}));
    CHECK(!OnePicture({top, bottom}));
    CHECK(!OnePicture({whole, left, right}));
    CHECK(!OnePicture({whole, right}));
    // Four, and three side by side, of whom one is in the middle.
    CHECK(!OnePicture({{0, 0, 0.5f, 0.5f}, {0.5f, 0, 0.5f, 0.5f}, {0, 0.5f, 0.5f, 0.5f}, {0.5f, 0.5f, 0.5f, 0.5f}}));
    CHECK(!OnePicture({{0, 0, 1 / 3.0f, 1}, {1 / 3.0f, 0, 1 / 3.0f, 1}, {2 / 3.0f, 0, 1 / 3.0f, 1}}));
    CHECK(!OnePicture({}));
    // Black bars, and mirrors in the corners.
    const uht::unity::Rect barred{0, 0.1f, 1, 0.8f};
    CHECK(OnePicture({whole, whole}));
    CHECK(OnePicture({barred, barred}));
    CHECK(OnePicture({whole, barred}));
    CHECK(OnePicture({{0.125f, 0, 0.75f, 1}}));
    CHECK(OnePicture({whole, {0.05f, 0.7f, 0.2f, 0.2f}, {0.75f, 0.7f, 0.2f, 0.2f}}));
    CHECK(OnePicture({whole, {0.7f, 0.7f, 0.25f, 0.2f}}));
}

// The second eye stands so that the screen and the horizon come out where the player set them.
void EyeMoves() {
    const auto near = [](double a, double b) { return std::fabs(a - b) < 1e-6; };
    // What a camera `across` sees at `distance` moves over the whole picture, as a share of its width.
    const auto seen = [](double move, double across, double width, double distance) { return move * across / distance / 2 * width; };
    for (const double width : {1.0, 0.25}) {
        const double move = EyeMove(false, 1.2, width, 0.02, 1.5, 0);
        CHECK(near(seen(move, 1.2, width, 1.5), 0.02));
        CHECK(near(seen(move, 1.2, width, 3), 0.01));
    }
    // The picture's own shift takes the horizon's share off again, which leaves a flat camera's at the HUD's.
    CHECK(near(0.02 - seen(EyeMove(true, 0.3, 1, 0.02, 1.5, 0.005), 0.3, 1, 1), 0.005));
    // A canvas of the scene's own camera, held where the HUD is however near to the camera the game has it.
    for (const double reach : {0.2, 1.5}) {
        const double eye = EyeMove(false, 1.2, 0.5, 0.02, 1.5, 0.005), canvas = CanvasMove(false, 1.2, 0.5, 0.02, 1.5, 0.005, reach);
        CHECK(near(0.02 - seen(eye - canvas, 1.2, 0.5, reach), 0.005));
    }
    CHECK(CanvasMove(false, 1.2, 0.5, 0.02, 1.5, 0.005, 100) == 0);
    CHECK(CanvasMove(true, 0.3, 1, 0.02, 1.5, 0.005, 1) == 0);
}

// The frame tick can come from the game's Update as well, by Canvas.ForceUpdateCanvases.
void FrameStarts() {
    constexpr int kNever = -2;
    // Both places in the player loop were passed in frame 9. In 10 the tick comes early, and again in its own time.
    CHECK(!MayBegin(10, 9, 9) && AwaitsLateUpdate(10, 9, 9));
    CHECK(MayBegin(10, 10, 9) && !AwaitsLateUpdate(10, 10, 9));
    // 3D has only now been switched on: the first end is still to come, and the head pose does not wait for it.
    CHECK(!MayBegin(10, kNever, kNever) && !AwaitsLateUpdate(10, kNever, kNever));
    CHECK(!MayBegin(10, 10, kNever) && !AwaitsLateUpdate(10, 10, kNever));
    // The game sets a player loop without them, or without one: a frame is lost, and no more than that.
    CHECK(AwaitsLateUpdate(10, 9, 9) && !AwaitsLateUpdate(11, 9, 9) && !MayBegin(11, 9, 9));
    CHECK(!AwaitsLateUpdate(11, 9, 10) && !MayBegin(11, 9, 10));
    CHECK(!AwaitsLateUpdate(11, 10, 9) && !MayBegin(11, 11, 9));
}

// A camera the head's pose moves by `lean`, and a light under it that is put back in the world, as the backend
// puts a [[follow]] back: before the pose comes off the camera.
void EyesAndPose() {
    constexpr float kLean = 0.25f, kEye = 0.06f;
    float camera = 1, light = 0.5f, before = 0;
    const auto undo = [&, clean = camera, lit = camera + light] {
        light = lit + kLean - camera;
        camera -= kLean;
        CHECK(camera == clean);
    };
    const auto draw = [&](bool through) {
        CHECK(camera == 1 + kLean);
        camera += kEye;
        return through;
    };
    CHECK(DrawAgain([&] { camera += kLean; }, [&] { before = camera; }, [&] { return draw(true); }, [&] { camera = before; }));
    undo();
    CHECK(light == 0.5f);
    CHECK(!DrawAgain([&] { camera += kLean; }, [&] { before = camera; }, [&] { return draw(false); }, [&] { camera = before; }));
    // What stopped it has put the cameras back itself.
    CHECK(camera == 1 + kLean + kEye);
}

// A camera moved aside with what is under it, all in one line: 0 is the camera, 1 the gun, 2 a holder of the camera
// that draws the item (3), 4 the item, 5 a camera under that one, with 6 under it, and 7 one the gun holds.
void WhatRides() {
    const std::vector<int> parents{-1, 0, 0, 2, 3, 3, 5, 1};
    std::vector<float> local{100, 1, 2, 3, 4, 5, 6, 7};
    const auto at = [&](int t) {
        float sum = 0;
        for (; t >= 0; t = parents[t]) sum += local[t];
        return sum;
    };
    const auto put = [&](int t, float to) { local[t] += to - at(t); };
    const std::vector<float> before = local;
    struct Noted {
        int t;
        float local, at;
        bool rides;
    };
    std::vector<Noted> noted;
    EachUnder(
        0, std::vector<int>{7, 3, 5},
        [&](int t, auto&& each) {
            for (int c = 0; c < static_cast<int>(parents.size()); ++c)
                if (parents[c] == t) each(c);
        },
        [&](int t, bool rides) { noted.push_back({t, local[t], at(t), rides}); });
    std::vector<float> stood;
    for (int t = 0; t < 8; ++t) stood.push_back(at(t));

    constexpr float kAlong = 0.5f;
    put(0, stood[0] + kAlong);
    for (const Noted& n : noted) put(n.t, n.rides ? n.at + kAlong : n.at);
    for (const int t : {0, 3, 5, 7}) CHECK(at(t) == stood[t] + kAlong);
    for (const int t : {1, 2, 4, 6}) CHECK(at(t) == stood[t]);

    local[0] = before[0];
    for (const Noted& n : noted) local[n.t] = n.local;
    CHECK(local == before);
}

// PostProcessingBehaviour.profile.antialiasing.m_Settings.method, where the profile and the anti-aliasing are objects
// and the settings a struct inside the latter; and a field of the behaviour's own.
void FieldWays() {
    constexpr std::size_t kHeader = 16;
    FieldWay way;
    way.IntoObject(24);
    CHECK(way.through.empty() && way.offset == 24);
    way.IntoObject(32);
    way.IntoObject(40);
    way.IntoStruct(kHeader + 4, kHeader);
    CHECK(way.through == std::vector<std::size_t>({24, 32}) && way.offset == 44);
}

void PutsBack() {
    int back = 0;
    DrawAndPutBack([&] { CHECK(back == 0); }, [&] { ++back; });
    CHECK(back == 1);
    CHECK(uht::test::Throws([&] { DrawAndPutBack([] { throw std::runtime_error("no such texture"); }, [&] { ++back; }); }));
    CHECK(back == 2);
}

void TemporalKinds() {
    CHECK(IsTemporal("TemporalAntialiasing"));
    CHECK(IsTemporal("TemporalAntiAliasing"));
    CHECK(IsTemporal("Taa"));
    CHECK(IsTemporal("STP"));
    for (const char* kind : {"None", "Fxaa", "FastApproximateAntialiasing", "SubpixelMorphologicalAntiAliasing", "Auto", "Linear", "Point", "FSR"}) CHECK(!IsTemporal(kind));
}

void Paths() {
    constexpr int kForward = 1, kDeferred = 3;
    CHECK(DrawsAside(true, kDeferred));
    CHECK(DrawsAside(true, kForward));
    CHECK(!DrawsAside(true, kPlayerSettings));
    // URP, which draws to the screen whatever it is, and the built-in pipeline, which draws by it.
    CHECK(!DrawsAside(false, kDeferred));
}

// A texture nothing more is drawn into goes once the frames it is in are shown and the GPU has drawn them.
void SpentTextures() {
    std::uint64_t mark = 0, passed = 0;
    const auto present = [&](Spent<int>& s) { s.Presented([&] { return ++mark; }, [&] { return passed; }); };
    Spent<int> spent;
    spent.Add(1, 2);
    present(spent);
    present(spent);
    CHECK(mark == 0);
    present(spent);
    CHECK(mark == 1);
    // The GPU is behind, for as long as it likes.
    for (int i = 0; i < 5; ++i) present(spent);
    CHECK(mark == 1 && !spent.Empty());
    // Another one in the meantime waits for a mark of its own.
    spent.Add(2, 0);
    present(spent);
    passed = 1;
    present(spent);
    CHECK(mark == 2 && !spent.Empty());
    passed = 2;
    present(spent);
    CHECK(spent.Empty());
    // A device that is gone takes no mark, and has nothing left to draw.
    spent.Add(3, 0);
    for (int i = 0; i < 2; ++i) spent.Presented([] { return 0; }, [] { return 0; });
    CHECK(spent.Empty());
}

// Unity 6 gives a pointer for a handle: it goes back whole, and once.
std::vector<il::GcHandle> g_freed;

void Holds() {
    il::Api api{};
    api.gchandle_new = [](il::Object*, bool) -> il::GcHandle { return 0x1D2'3456'7898; };
    api.gchandle_free = [](il::GcHandle h) { g_freed.push_back(h); };
    il::Object object{};
    {
        GcHold first(api, &object), second = std::move(first), none;
        none = std::move(second);
        CHECK(g_freed.empty());
    }
    CHECK(g_freed == std::vector<il::GcHandle>{0x1D2'3456'7898});
}

// What the player puts away, of which the game itself has 3 switched off.
void SwitchesOff() {
    using Hold = std::unique_ptr<int, std::function<void(int*)>>;
    std::multiset<int> held;
    std::set<int> off{3}, gone, refuses;
    std::vector<int> now{1, 2, 3}, told;
    SwitchedOff<int, Hold> things({
        [&](int t) {
            held.insert(t);
            return Hold(new int(t), [&](int* p) {
                CHECK(held.contains(*p));
                held.erase(held.find(*p));
                delete p;
            });
        },
        [&](int t) {
            // Asking may have the garbage collector run, which takes what nothing holds.
            for (int each : now) CHECK(held.contains(each));
            return off.contains(t);
        },
        [&](int t, bool hide) {
            CHECK(!gone.contains(t));
            if (refuses.contains(t)) throw std::runtime_error("refused");
            if (hide) off.insert(t);
            else off.erase(t);
        },
        [&](int t) { return gone.contains(t); },
    });
    const auto look = [&] { things.Only(now, [&](int t) { told.push_back(t); }); };
    look();
    look();
    CHECK(off == std::set({1, 2, 3}) && told == std::vector({1, 2}) && held == std::multiset({1, 2}));
    // The game switches one on again, and it goes off again as the one it was.
    off.erase(1);
    look();
    CHECK(off.contains(1) && told.size() == 2 && held.size() == 2);
    // One is taken out of the thing and another put into it.
    now = {2, 3, 4};
    look();
    CHECK(off == std::set({2, 3, 4}) && held == std::multiset({2, 4}));
    // A level goes, and one of them with it.
    gone = {2};
    things.None();
    CHECK(off == std::set({2, 3}) && held.empty());
    things.None();

    // One that cannot be switched on again is let go of once, and does not keep the others off (Backend::DropPutAway).
    now = {5, 6, 7};
    off.clear();
    look();
    refuses = {6};
    CHECK(uht::test::Throws([&] { things.None(); }));
    things.None();
    CHECK(off == std::set({6}) && held.empty());
}

void Covers() {
    CHECK(CoverSquared(64 / 255.0f));
    CHECK(!CoverSquared(128 / 255.0f));
    CHECK(uht::test::Throws([] { CoverSquared(0); }));
    CHECK(uht::test::Throws([] { CoverSquared(1); }));
}

}  // namespace

void RunStereoTests() {
    PlayerLoops();
    PlayerLoopRefusals();
    Routes();
    EngineCalls();
    Layers();
    StackedHuds();
    StackedHudsFound();
    HudsUnderTheScene();
    Views();
    EyeMoves();
    FrameStarts();
    EyesAndPose();
    WhatRides();
    FieldWays();
    PutsBack();
    TemporalKinds();
    Paths();
    SpentTextures();
    SwitchesOff();
    Holds();
    Covers();
}
