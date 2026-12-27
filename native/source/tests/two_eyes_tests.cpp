// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// What one RenderView of the game becomes, with a stand-in for the game and for what has the two pictures. Each draw is
// kept with what the game would have read from the view it is handed.

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "two_eyes.h"

using namespace uht;
using namespace uht::source;
using test::Near;
namespace cu = ::cameraunlock::unreal;

namespace {

// The 2013 branch's.
const ViewFields kView{0x38, 0x10, 0x18};
EyeFields EyeAt() {
    EyeFields f;
    f.top = 0x74, f.bottom = 0x78, f.left = 0x7C, f.right = 0x80, f.aspect = 0x6C, f.flag = 0x70, f.flagMask = 0xFF, f.fov = 0x38, f.zNear = 0x58;
    return f;
}

using Setup = std::vector<std::uint8_t>;
template <class T>
T At(const std::uint8_t* setup, std::uint32_t offset) {
    T v;
    std::memcpy(&v, setup + offset, sizeof v);
    return v;
}

Setup View(int width = 1600, int height = 900, float fov = 90) {
    Setup s(0x100);
    Put(s.data(), kView.width, width);
    Put(s.data(), kView.height, height);
    Put(s.data(), kView.fov, fov);
    Put(s.data(), kView.FovViewmodel(), 54.0f);
    Put(s.data(), kView.ZNear(), 7.0f);
    Put(s.data(), 0x6C, static_cast<float>(width) / static_cast<float>(height));
    WriteView(s.data(), kView, {100, 200, 64}, {10, 30, 0});
    return s;
}

struct Drawn {
    int what = 0;
    SourceView view{};
    bool cut = false, twice = false;
    float left = 0, right = 0;
};

struct Playing final : TwoEyes::Game {
    int slot = 0;
    std::array<PlayerView, 2> players;
    bool alone = true, found = true, plays = true;
    double headTurn = 25;  // degrees the pose turns a view to the right
    double aimed = 400;
    unsigned views = 0;
    int stood = 0;

    int Slot() const override { return slot; }
    PlayerView* ViewOf(int s) override { return s < 2 ? &players[static_cast<std::size_t>(s)] : nullptr; }
    bool Alone() const override { return alone; }
    const ViewFields* Fields() const override { return found ? &kView : nullptr; }
    bool Pose(std::uint8_t* setup, SavedView& saved) override {
        if (!found) return false;
        const SourceView clean = ReadView(setup, kView);
        std::memcpy(saved.data(), setup + kView.fov, saved.size());
        Rot turned = clean.angles;
        turned.yaw -= headTurn;
        WriteView(setup, kView, clean.origin, turned);
        FrameViews f = NewFrame();
        f.cleanOrigin = f.posedOrigin = clean.origin, f.cleanAngles = clean.angles, f.posedAngles = turned;
        f.fov = clean.fov, f.width = At<int>(setup, kView.width), f.height = At<int>(setup, kView.height), f.fovViewmodel = 54;
        players[static_cast<std::size_t>(slot)].last = f;
        return true;
    }
    bool Plays() override { return plays; }
    cu::FVector Lean(const Vec3&, const cu::FVector& lean, float) override { return lean; }
    void Stands(const pose::HeadPose&) override { ++stood; }
    FrameViews NewFrame() override {
        FrameViews f{};
        f.serial = ++views;
        return f;
    }
    double AimedAt(const FrameViews&, double reach) override { return std::min(aimed, reach); }
    double NowMs() override { return 1000.0 * views; }

};

struct Pictures final : TwoEyes::Screen {
    EyeFields eye = EyeAt();
    bool deep = false, headset = false, ready = true;
    std::string refused;
    std::vector<std::string> said;
    vr::View lenses;

    const EyeFields& Fields() const override { return eye; }
    bool FrameBegins() override { return deep || headset; }
    bool Ready(int width, int height) override { return ready && width == 1600 && height == 900; }
    void Refuse(const std::string& why) override { refused = why, deep = headset = false; }
    bool HeadsetUp() const override { return headset; }
    const vr::View* Lenses() const override { return headset ? &lenses : nullptr; }
    int BeginInside(int width, int height, const std::array<vr::Mark, 2>&) override {
        said.push_back("inside " + std::to_string(width) + "x" + std::to_string(height));
        return 3;
    }
    std::optional<stereo::Plan> BeginDeep() override {
        if (!deep) return std::nullopt;
        stereo::Plan plan;
        plan.slot = 2, plan.depth.horizon = 0.02, plan.depth.screen = 100;
        return plan;
    }
    stereo::Depth AimAt(int, float x, float, double) override {
        said.push_back("aim " + std::to_string(std::lround(x * 1000)));
        return {0.02, 100};
    }
    void LeftDrawn() override { said.push_back("left"); }
    void RightDraws(int s, bool inside, double) override { said.push_back("right of " + std::to_string(s) + (inside ? " inside" : "")); }
    void RightDrawn() override { said.push_back("done"); }
};

struct Rig {
    Playing game;
    Pictures screen;
    TwoEyes eyes{game, {2000, 100}};
    std::vector<Drawn> drawn;
    std::function<void(int)> meanwhile;  // in the middle of the draw of that number

    Rig() {
        eyes.Show(&screen);
        const auto rad = [](double tangent) { return static_cast<float>(std::atan(tangent)); };
        vr::View& v = screen.lenses;
        v.id = 1, v.head.turn[3] = 1;
        for (int i = 0; i < 2; ++i) v.eyes[i].fromHead.turn[3] = 1, v.eyes[i].fromHead.at[0] = i ? 0.032f : -0.032f;
        v.eyes[0].fov = {rad(-1.4), rad(0.9), rad(1.0), rad(-1.2)};
        v.eyes[1].fov = {rad(-0.9), rad(1.4), rad(1.0), rad(-1.2)};
    }
    void Draw(std::uint8_t* setup, int what) {
        drawn.push_back({what, ReadView(setup, kView), IsCut(setup, screen.eye), eyes.Twice(), At<float>(setup, 0x7C), At<float>(setup, 0x80)});
        if (meanwhile) meanwhile(static_cast<int>(drawn.size()));
    }
    // One RenderView. The game gets its view back as it was.
    void Frame(Setup view = View(), int what = 3) {
        const Setup had = view;
        eyes.DrawFrame(view.data(), what, [this](std::uint8_t* setup, int w) { Draw(setup, w); });
        CHECK(view == had);
    }
    std::vector<Drawn> Next(Setup view = View(), int what = 3) {
        drawn.clear(), screen.said.clear();
        Frame(std::move(view), what);
        return drawn;
    }
};

constexpr double kDegree = 3.14159265358979323846 / 180;

// How far along the right of `a` the view of `b` stands from it.
double Aside(const Drawn& a, const Drawn& b) {
    const Vec3 r = RightOf(a.view.angles);
    return (b.view.origin.x - a.view.origin.x) * r.x + (b.view.origin.y - a.view.origin.y) * r.y + (b.view.origin.z - a.view.origin.z) * r.z;
}

void TestFlat() {
    std::printf("-- a frame with 3D and VR off\n");
    Rig r;
    const auto flat = [&](const std::vector<Drawn>& d, int what = 3) {
        return d.size() == 1 && d[0].what == what && !d[0].cut && !d[0].twice && Near(d[0].view.angles.yaw, 5, 1e-4) && r.screen.said.empty();
    };
    CHECK(flat(r.Next()));
    r.eyes.Show(nullptr);
    CHECK(flat(r.Next()));
    r.eyes.Show(&r.screen);
    // With 3D on: a picture within the picture, another size than the screen, a second player and a view before the fields are known.
    r.screen.deep = true;
    CHECK(flat(r.Next(View(), 1), 1));
    CHECK(flat(r.Next(View(800, 600))));
    r.game.alone = false;
    CHECK(flat(r.Next()));
    r.game.alone = true, r.game.slot = 1;
    CHECK(flat(r.Next()));
    r.game.slot = 0, r.game.found = false;
    const std::vector<Drawn> unknown = r.Next();
    CHECK(unknown.size() == 1 && Near(unknown[0].view.angles.yaw, 30, 1e-4));
    r.game.found = true;
    CHECK(r.Next().size() == 2);
}

void TestDeep() {
    std::printf("-- a frame in 3D\n");
    Rig r;
    r.screen.deep = true;
    const std::vector<Drawn> d = r.Next();
    CHECK(d.size() == 2);
    if (d.size() != 2) return;
    // The left eye has no HUD, and the right one has it and draws no monitor again. Both look the way the head is turned.
    CHECK(d[0].what == 1 && d[1].what == (3 | kNoMonitors));
    CHECK(d[0].twice && d[1].twice && !d[0].cut && !d[1].cut && !r.eyes.Twice());
    CHECK(Near(d[0].view.angles.yaw, 5, 1e-4) && Near(d[1].view.angles.yaw, 5, 1e-4) && Near(d[0].view.angles.pitch, d[1].view.angles.pitch, 1e-4));
    CHECK(Near(Aside(d[0], d[1]), 2 * 0.02 * 100, 1e-3));
    CHECK(r.screen.said.size() == 4 && r.screen.said[0].starts_with("aim ") && r.screen.said[1] == "left" && r.screen.said[2] == "right of 2" && r.screen.said[3] == "done");
    CHECK(!r.eyes.Eye());
    // The held weapon's own pass goes with the eye, by as much less as its lens is narrower.
    std::optional<EyeDrawn> left, right;
    r.drawn.clear();
    r.meanwhile = [&](int n) { (n == 1 ? left : right) = r.eyes.Eye(); };
    r.Frame();
    const double apart = 2 * 0.02 * 100;
    CHECK(!left && right && !right->inside);
    if (right) {
        const Drawn eye{0, {0, r.game.players[0].last->posedOrigin, r.game.players[0].last->posedAngles, 0}}, weapon{0, {0, right->weapon, right->angles, 0}};
        CHECK(Near(Aside(eye, weapon), WeaponSeparation(apart, 90, 54), 1e-3));
    }
}

void TestInside() {
    std::printf("-- a frame for the lenses of a headset\n");
    Rig r;
    r.screen.headset = true;
    const std::vector<Drawn> d = r.Next();
    CHECK(d.size() == 2 && r.game.stood == 1);
    if (d.size() != 2) return;
    CHECK(d[0].what == 1 && d[1].what == (3 | kNoMonitors) && d[0].twice && d[1].twice);
    CHECK((r.screen.said == std::vector<std::string>{"inside 1600x900", "left", "right of 3 inside", "done"}));
    // One field of view for both, as wide as the further side of either lens, and each lens's part of it.
    CHECK(d[0].cut && d[1].cut && Near(std::tan(d[0].view.fov * kDegree / 2), 1.4, 1e-4) && d[0].view.fov == d[1].view.fov);
    CHECK(Near(d[0].left, 0, 1e-5) && Near(d[0].right, 0.5 + 0.9 / 2.8, 1e-5) && Near(d[1].left, 0.5 - 0.9 / 2.8, 1e-5) && Near(d[1].right, 1, 1e-5));
    CHECK(Near(Aside(d[0], d[1]), 6.4 / kInchToCm, 1e-3));
    CHECK(r.game.players[0].last && r.game.players[0].last->inside);
    // The clean aim is the game's own, whichever way the head looks.
    CHECK(Near(r.game.players[0].last->cleanAngles.yaw, 30, 1e-4));
    // Out of play it is one flat frame, with nothing of 3D.
    r.game.plays = false, r.screen.deep = true;
    CHECK(r.Next().size() == 1 && !r.drawn[0].cut && r.screen.said.empty());
}

// f22f395d: a camera the game draws in the middle of the right eye's view took that eye for its own, and left its own frame
// behind for the player's.
void TestNested() {
    std::printf("-- a camera drawn in the middle of a frame\n");
    for (const bool inside : {false, true}) {
        Rig r;
        (inside ? r.screen.headset : r.screen.deep) = true;
        std::optional<EyeDrawn> before, during, after;
        std::optional<FrameViews> mine;
        std::vector<int> whats;
        r.meanwhile = [&](int n) {
            if (n != 2) return;
            before = r.eyes.Eye(), mine = r.game.players[0].last, r.game.players[0].carried = true;
            Setup camera = View(1600, 900, 40);
            const Setup had = camera;
            // It asks for the HUD as well, as a script can.
            r.eyes.DrawFrame(camera.data(), 3, [&](std::uint8_t* setup, int what) {
                during = r.eyes.Eye();
                whats.push_back(what);
                CHECK(!IsCut(setup, r.screen.eye) && Near(ReadView(setup, kView).fov, 40));
            });
            CHECK(camera == had);
            after = r.eyes.Eye();
            CHECK(r.game.players[0].last && r.game.players[0].last->serial == mine->serial && r.game.players[0].carried);
        };
        CHECK(r.Next().size() == 2);
        CHECK((whats == std::vector<int>{3}));
        CHECK(before && before->inside == inside && !during && after && after->origin.x == before->origin.x && after->inside == inside);
        CHECK(!r.game.players[0].carried);
        r.meanwhile = nullptr;
        CHECK(r.Next().size() == 2);
    }
}

// A stack of its own. What runs on it can be left for good in the middle, with nothing in it destroyed.
struct Apart {
    std::function<void()> body;
    void* back = nullptr;
    void* fiber = nullptr;
    Va at = 0;

    explicit Apart(void* from) : back(from), fiber(CreateFiber(0x20000, &Start, this)) {
        SwitchToFiber(fiber);  // as far as its address
    }
    ~Apart() { DeleteFiber(fiber); }
    Apart(const Apart&) = delete;
    Apart& operator=(const Apart&) = delete;
    void Run(std::function<void()> f) {
        body = std::move(f);
        SwitchToFiber(fiber);
    }
    void Leave() const { SwitchToFiber(back); }

private:
    static void WINAPI Start(void* self) {
        auto* const a = static_cast<Apart*>(self);
        int here = 0;
        a->at = reinterpret_cast<Va>(&here);
        for (;;) {
            a->Leave();
            a->body();
        }
    }
};

// The engine jumps out of a frame, and in the 32-bit builds no destructor runs.
void TestAbandoned() {
    std::printf("-- a frame the engine jumps out of\n");
    void* const here = ConvertThreadToFiber(nullptr);
    for (const bool menus : {false, true}) {
        Rig r;
        Apart a(here), b(here);
        // The game draws its next frame from no lower than the last one. Where it does, its menus have been drawn since.
        Apart& first = (a.at < b.at) != menus ? a : b;
        Apart& next = &first == &a ? b : a;
        r.screen.deep = true;
        r.meanwhile = [&](int n) {
            if (n == 2) first.Leave();
        };
        first.Run([&] { r.Frame(); });
        CHECK(r.drawn.size() == 2 && r.eyes.Twice() && r.eyes.Eye());
        r.meanwhile = nullptr;
        if (menus) {
            r.eyes.Abandon();
            CHECK(!r.eyes.Twice() && !r.eyes.Eye());
        }
        next.Run([&] { r.Next(); });
        CHECK(r.drawn.size() == 2 && !r.eyes.Twice() && !r.eyes.Eye());
        // The clean view of the frame after is its own, and not the one that was left.
        const unsigned serial = r.game.players[0].last->serial;
        next.Run([&] { r.Next(); });
        CHECK(r.game.players[0].last->serial > serial);
    }
    ConvertFiberToThread();
}

void TestUnfit() {
    std::printf("-- a view whose fields are not where they were found\n");
    {
        Rig r;
        r.screen.deep = true, r.screen.eye.fov = 0x3C;
        CHECK(r.Next().size() == 1 && r.screen.refused.find("0x3c") != std::string::npos && r.screen.refused.find("0x38") != std::string::npos);
    }
    const auto shaped = [](float aspect, int width = 1600, int height = 900) {
        Setup s = View(width, height);
        Put(s.data(), 0x6C, aspect);
        return s;
    };
    {
        // A script's picture of any shape turns nothing off, and one of another size than the screen is not judged by.
        Rig r;
        r.screen.deep = true;
        for (int i = 0; i < 10; ++i) CHECK(r.Next(shaped(90)).size() == 1);
        for (int i = 0; i < 100; ++i) r.Next(shaped(90, 512, 512));
        CHECK(r.screen.refused.empty() && r.Next().size() == 2);
        // Once one has fitted, none is judged by.
        for (int i = 0; i < 100; ++i) r.Next(shaped(90));
        CHECK(r.screen.refused.empty());
    }
    {
        Rig r;
        r.screen.headset = true;
        for (int i = 0; i < 100; ++i) CHECK(r.Next(shaped(90)).size() == 1);
        CHECK(r.screen.refused.find("1600 x 900") != std::string::npos);
    }
}

// 06e997e1: 64-bit Garry's Mod's RenderView takes the view, the clear flags and what to draw, and its count of arguments was
// read as one more, so what to draw was taken from a register the game leaves anything in.
void TestDrawArguments() {
    std::printf("-- which argument of an x64 RenderView says what to draw\n");
    const DrawArguments three{7, 3, 0xDEAD, true}, four{0x1000, 7, 3, false};
    CHECK(three.What() == 3 && four.What() == 3);
    const DrawArguments a = three.With(1), b = four.With(3 | kNoMonitors);
    CHECK(a.second == 7 && a.third == 1 && a.fourth == 0xDEAD && a.What() == 1);
    CHECK(b.second == 0x1000 && b.third == 7 && b.fourth == 7 && b.What() == 7);
}

void TestPushed() {
    std::printf("-- the views RenderView hands the renderer\n");
    Rig r;
    r.screen.headset = true;
    int seen = 0;
    r.meanwhile = [&](int) {
        const EyeDrawn eye = *r.eyes.Eye();
        const auto pushed = [&](const Vec3& at, const Rot& angles, float fov, float aspect, const std::function<void(const std::uint8_t*)>& check) {
            Setup v = View(1600, 900, fov);
            WriteView(v.data(), kView, at, angles);
            PutPart(v.data(), r.screen.eye, {}, aspect);
            const Setup had = v;
            {
                const PushedForLens lens(r.eyes, v.data());
                check(v.data());
            }
            CHECK(v == had);
            ++seen;
        };
        pushed(eye.origin, eye.angles, eye.fov, 1.77f, [&](const std::uint8_t* v) {
            CHECK(IsCut(v, r.screen.eye) && At<float>(v, 0x6C) == eye.aspect && At<float>(v, 0x7C) == eye.part.left && At<float>(v, 0x74) == eye.part.top);
        });
        const Vec3 under{eye.origin.x, eye.origin.y, -eye.origin.z};
        pushed(under, {-eye.angles.pitch, eye.angles.yaw, -eye.angles.roll}, eye.fov, 1.77f,
               [&](const std::uint8_t* v) { CHECK(Near(At<float>(v, 0x74), 1 - eye.part.bottom, 1e-6)); });
        pushed({1, 2, 3}, {0, 0, 0}, 40, 1, [&](const std::uint8_t* v) { CHECK(!IsCut(v, r.screen.eye)); });
        // One that is not cut is as it was.
        Setup whole = View();
        const Setup had = whole;
        const PushedForLens lens(r.eyes, whole.data());
        CHECK(whole == had);
    };
    r.Frame();
    CHECK(seen == 6);
    Setup v = View();
    PutPart(v.data(), r.screen.eye, {}, 1);
    const Setup had = v;
    const PushedForLens lens(r.eyes, v.data());
    CHECK(v == had);
}

void TestWorldList() {
    std::printf("-- what the world draws is listed by a lens's whole view\n");
    Rig r;
    std::vector<std::string> did;
    bool cut = true;
    const auto list = [&](const std::uint8_t* top) {
        did.clear();
        r.eyes.ListWorld(
            top, 0x100,
            [&](const std::uint8_t* whole) {
                did.push_back("push");
                cut = IsCut(whole, r.screen.eye);
                const SourceView is = ReadView(whole, kView), was = ReadView(top, kView);
                CHECK(is.fov == was.fov && is.origin.x == was.origin.x && is.angles.yaw == was.angles.yaw && At<float>(whole, 0x6C) == At<float>(top, 0x6C));
            },
            [&] { did.push_back("pop"); }, [&] { did.push_back("build"); });
        return did;
    };
    const std::vector<std::string> asItWas{"build"}, whole{"push", "build", "pop"};
    Setup lens = View(), flat = View();
    PutPart(lens.data(), r.screen.eye, {}, 1.2f);
    const Setup had = lens;
    CHECK(list(lens.data()) == asItWas);
    r.screen.deep = true;
    r.meanwhile = [&](int) { CHECK(list(flat.data()) == asItWas); };
    r.Frame();
    r.screen.headset = true;
    r.meanwhile = [&](int) {
        CHECK(list(lens.data()) == whole && !cut && lens == had);
        CHECK(list(flat.data()) == asItWas);
    };
    r.Frame();
    CHECK(list(lens.data()) == asItWas);
}

// r_portalsopenall is one of the engine's cheats, and Left 4 Dead 2's co-op servers are VAC secured. HeadStart writes no
// setting of a game's, whosever session it is, so it has no way of finding one.
void TestNoSettings() {
    std::printf("-- no setting of the game's is written\n");
    int files = 0;
    for (const auto& entry : std::filesystem::directory_iterator(UHT_SOURCE_DIR)) {
        std::ifstream in(entry.path(), std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(in), {}};
        ++files;
        for (const char* const name : {"r_portalsopenall", "mat_motion_blur_enabled", "ICvar", "VEngineCvar", "FindVar"})
            if (text.find(name) != std::string::npos) {
                std::printf("%s names %s\n", entry.path().filename().string().c_str(), name);
                CHECK(false);
            }
    }
    CHECK(files > 30);
}

}  // namespace

void TwoEyesTests() {
    TestFlat();
    TestDeep();
    TestInside();
    TestNested();
    TestAbandoned();
    TestUnfit();
    TestDrawArguments();
    TestPushed();
    TestWorldList();
    TestNoSettings();
}
