// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "two_eyes.h"

// Stand-ins for the game and for what has the two pictures, and a TwoEyes between them.
namespace uht::source::rig {

namespace cu = ::cameraunlock::unreal;

// The 2013 branch's.
inline const ViewFields kView{0x38, 0x10, 0x18};
inline EyeFields EyeAt() {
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

inline Setup View(int width = 1600, int height = 900, float fov = 90) {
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
    float left = 0, right = 0, aspect = 0;
};

struct Playing final : TwoEyes::Game {
    int slot = 0;
    std::array<PlayerView, 2> players;
    bool alone = true, found = true, plays = true;
    float widens = 0;      // what GameFov adds to the view's own
    double headTurn = 25;  // degrees the pose turns a view to the right
    double aimed = 400;
    double times = 1;  // that a scope magnifies
    float hip = 0;     // the view that was asked about
    std::uint8_t ownScope = 0;  // the game's flag that it draws a scope over the picture
    bool sawOwnScope = false;   // when it was asked how many times it magnifies
    unsigned views = 0;
    int stood = 0;
    double rises = 1;  // the share of a rise that what is over the player leaves
    Vec3 leansFrom{};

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
        Put(setup, kView.fov, clean.fov + widens);
        FrameViews f = NewFrame();
        f.cleanOrigin = f.posedOrigin = clean.origin, f.cleanAngles = clean.angles, f.posedAngles = turned;
        f.fov = clean.fov, f.width = At<int>(setup, kView.width), f.height = At<int>(setup, kView.height), f.fovViewmodel = 54;
        players[static_cast<std::size_t>(slot)].last = f;
        return true;
    }
    bool Plays() override { return plays; }
    double Magnifies(const SourceView& clean, int, int) override {
        hip = clean.fov, sawOwnScope = ownScope != 0;
        return times;
    }
    std::uint8_t* OwnScope() override { return ownScope ? &ownScope : nullptr; }
    cu::FVector Lean(const Vec3& from, const cu::FVector& lean, float) override {
        leansFrom = from;
        return lean;
    }
    cu::FVector Rise(const Vec3&, const cu::FVector& rise, float) override { return {rise.X * rises, rise.Y * rises, rise.Z * rises}; }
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
    bool deep = false, headset = false, ready = true, keeps = true;
    std::array<vr::Mark, 2> marks{};
    std::optional<std::array<vr::Glass, 2>> glass;
    std::string refused;
    std::vector<std::string> said;
    vr::View lenses;

    const EyeFields& Fields() const override { return eye; }
    bool FrameBegins() override { return deep || headset; }
    bool Ready(int width, int height) override { return ready && width == 1600 && height == 900; }
    void Refuse(const std::string& why) override { refused = why, deep = headset = false; }
    bool HeadsetUp() const override { return headset; }
    const vr::View* Lenses() const override { return headset ? &lenses : nullptr; }
    bool KeepsGlass(bool through) override { return through && keeps; }
    void GlassDraws() override { said.push_back("scope begins"); }
    void GlassDrawn() override { said.push_back("scope"); }
    int BeginInside(int width, int height, const std::array<vr::Mark, 2>& aim, const std::optional<std::array<vr::Glass, 2>>& through) override {
        marks = aim, glass = through;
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
    void LeftDraws() override { said.push_back("begins"); }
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
        drawn.push_back({what, ReadView(setup, kView), IsCut(setup, screen.eye), eyes.Twice(), At<float>(setup, 0x7C), At<float>(setup, 0x80), At<float>(setup, 0x6C)});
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

}  // namespace uht::source::rig
