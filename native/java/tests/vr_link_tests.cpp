// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// include/headstart_vr.h as a mod has it: through the functions the backend's DLL exports, with a room drawn by OpenGL and
// the app's side of VR played by the test.

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>

#include "check.h"
#include "gpu.h"
#include "vr_blocks.h"
#include "vr_scene.h"
#include "wine.h"

using namespace uht::test;

namespace {

constexpr int kWidth = 600, kHeight = 640;

struct Seat {
    V3 at;
    std::array<float, 4> turn;
};

std::array<float, 4> About(std::size_t axis, float degrees) {
    const float half = degrees * 3.14159265f / 360;
    std::array<float, 4> q{0, 0, 0, std::cos(half)};
    q[axis] = std::sin(half);
    return q;
}

// The two eyes of a headset whose screens are angled outwards, 64 mm apart.
struct Lens {
    V3 at;
    std::array<float, 4> turn;
    float left, right, up, down;  // angles
};
const Lens kLenses[2] = {{{-0.032f, 0, -0.01f}, About(1, 5), -0.90f, 0.70f, 0.75f, -0.85f}, {{0.032f, 0, -0.01f}, About(1, -5), -0.70f, 0.90f, 0.75f, -0.85f}};

std::array<float, 33> Numbers(const Seat& head) {
    std::array<float, 33> n{};
    auto to = n.begin();
    const auto put = [&](const auto& list) { to = std::copy(std::begin(list), std::end(list), to); };
    put(head.at);
    put(head.turn);
    for (const Lens& l : kLenses) {
        put(l.at);
        put(l.turn);
        put(std::array{l.left, l.right, l.up, l.down});
    }
    put(About(1, 20));
    return n;
}

const float (&Four(const std::array<float, 4>& q))[4] { return *reinterpret_cast<const float(*)[4]>(q.data()); }

// Where a point of the room is in an eye's picture, worked out from the lens's angles and not through a matrix.
std::array<float, 2> Seen(const Seat& head, const Lens& l, const V3& point) {
    const V3 lean = Turn(Four(head.turn), l.at);
    V3 to{point[0] - head.at[0] - lean[0], point[1] - head.at[1] - lean[1], point[2] - head.at[2] - lean[2]};
    const auto back = [](std::array<float, 4> q) { return std::array{-q[0], -q[1], -q[2], q[3]}; };
    to = Turn(Four(back(l.turn)), Turn(Four(back(head.turn)), to));
    const float right = to[0] / -to[2], up = to[1] / -to[2];
    return {(right - std::tan(l.left)) / (std::tan(l.right) - std::tan(l.left)) * kWidth, (std::tan(l.up) - up) / (std::tan(l.up) - std::tan(l.down)) * kHeight};
}

// The middle of what has that colour in one eye's half.
std::optional<std::array<float, 2>> Middle(const Image& both, int eye, Px colour) {
    double x = 0, y = 0, n = 0;
    for (int j = 0; j < both.h; ++j)
        for (int i = 0; i < kWidth; ++i)
            if (Same(both.At(i + eye * kWidth, j), colour, 2)) {
                x += i + 0.5;
                y += j + 0.5;
                ++n;
            }
    if (n == 0) return std::nullopt;
    return std::array{static_cast<float>(x / n), static_cast<float>(y / n)};
}

// How far the middle of the aim mark is from `at` in one eye's half, over nothing but the sky.
float MarkOff(const Image& both, int eye, const std::array<float, 2>& at) {
    float x = 0, y = 0, light = 0;
    for (int j = -6; j <= 6; ++j)
        for (int i = -6; i <= 6; ++i) {
            const int column = static_cast<int>(at[0]) + i, row = static_cast<int>(at[1]) + j;
            const float white = static_cast<float>(std::max(0, both.At(column + eye * kWidth, row).g - kSky.g));
            x += white * (static_cast<float>(column) + 0.5f);
            y += white * (static_cast<float>(row) + 0.5f);
            light += white;
        }
    return light > 200 ? std::hypot(x / light - at[0], y / light - at[1]) : 1000.0f;
}

struct Rig {
    std::filesystem::path folder;
    VrFunctions vr;
    App app{GetCurrentProcessId()};
    std::uint64_t id = 0;

    Rig(const std::filesystem::path& dll, const std::filesystem::path& at) : folder(at), vr(LoadApart(dll, at)) {}

    std::string Log() const {
        for (const auto& f : std::filesystem::directory_iterator(folder))
            if (f.path().extension() == ".log") {
                std::ifstream file(f.path(), std::ios::binary);
                return {std::istreambuf_iterator<char>(file), {}};
            }
        return {};
    }
    // Has the app write what it says until the mod is told `state`.
    HeadStartVrFrame Until(std::int32_t state, std::uint32_t flags, const std::optional<Seat>& head) {
        HeadStartVrFrame frame;
        std::memset(&frame, 0xEE, sizeof frame);
        std::int32_t now = -9;
        for (int i = 0; i < 100 && now != state; ++i) {
            app.Write(flags, head ? ++id : 0, Numbers(head.value_or(Seat{{0, 0, 0}, {0, 0, 0, 1}})), kWidth, kHeight);
            now = vr.begin(&frame);
            if (now != state) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        CHECK(now == state && vr.state() == state);
        return frame;
    }
};

void TestSwitch(Rig& rig) {
    std::printf("-- the player's switch\n");
    CHECK(rig.vr.version() == HEADSTART_VR_VERSION && rig.vr.state() == HEADSTART_VR_OFF);
    HeadStartVrFrame frame;
    CHECK(rig.vr.begin(&frame) == HEADSTART_VR_OFF && frame.frame == 0);
    // No headset is looked for with VR off, whatever the app says.
    rig.Until(HEADSTART_VR_OFF, 1, Seat{{0, 0, 0}, {0, 0, 0, 1}});
    SwitchVr(rig.folder, true);
    rig.Until(HEADSTART_VR_WAITING, 0, std::nullopt);
    frame = rig.Until(HEADSTART_VR_FLAT, 1, std::nullopt);
    CHECK(frame.frame == 0 && frame.width == 0);
    // Nothing was drawn, and there is nothing to take back.
    rig.vr.end();
}

void TestFrame(Rig& rig) {
    std::printf("-- what a frame is drawn from\n");
    const Seat head{{0.1f, -0.2f, 0.3f}, About(1, 30)};
    rig.app.turnAt = 0.2f;
    const HeadStartVrFrame closer = rig.Until(HEADSTART_VR_WORLD, 1, head);
    CHECK(Near(closer.aim_left, -0.2f, 1e-6) && Near(closer.aim_right, 0.2f, 1e-6));
    rig.app.turnAt = 1.0f;
    // A mod from before the setting is not raised, and one that reads it is from its first picture on.
    rig.app.raiseMm = 200;
    HeadStartVrPictures none{};
    for (const std::uint32_t flags : {0u, HEADSTART_VR_READS_RAISE, 0u}) {
        none.flags = flags;
        rig.vr.show(&none);
        const HeadStartVrFrame raised = rig.Until(HEADSTART_VR_WORLD, 1, head);
        const float by = flags ? 0.2f : 0.0f;
        CHECK(Near(raised.head_raise, by, 1e-6) && Near(raised.head_at[1], head.at[1] - 0.2f + by, 1e-6));
    }
    rig.app.raiseMm = 0;
    const HeadStartVrFrame f = rig.Until(HEADSTART_VR_WORLD, 1, head);
    CHECK(f.head_raise == 0 && f.frame != 0 && f.width == kWidth && f.height == kHeight);
    for (std::size_t i = 0; i < 3; ++i) CHECK(f.head_at[i] == head.at[i]);
    for (std::size_t i = 0; i < 4; ++i) CHECK(f.head_turn[i] == head.turn[i]);
    for (std::size_t eye = 0; eye < 2; ++eye) {
        const HeadStartVrEye& e = f.eyes[eye];
        const Lens& l = kLenses[eye];
        CHECK(e.at[0] == l.at[0] && e.at[2] == l.at[2] && e.turn[1] == l.turn[1] && e.turn[3] == l.turn[3]);
        CHECK(Near(e.left, std::tan(l.left)) && Near(e.right, std::tan(l.right)) && Near(e.up, std::tan(l.up)) && Near(e.down, std::tan(l.down)));
    }
    const auto panel = About(1, 20);
    for (std::size_t i = 0; i < 4; ++i) CHECK(f.panel_turn[i] == panel[i]);
    CHECK(Near(f.panel_width, 2.8, 1e-5) && Near(f.panel_distance, 2, 1e-5));
    // Set further out than that, 15 degrees inside each edge, with the turn of that eye.
    const float inside = 15 * 3.14159265f / 180, cant = 5 * 3.14159265f / 180;
    CHECK(Near(f.aim_left, -0.90f - cant + inside, 1e-4) && Near(f.aim_right, 0.90f + cant - inside, 1e-4));

    // The headset sets the pace: the same one is not drawn from twice until a while has gone by.
    HeadStartVrFrame again;
    const auto from = std::chrono::steady_clock::now();
    CHECK(rig.vr.begin(&again) == HEADSTART_VR_WORLD && again.frame > f.frame);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    CHECK(ms >= 95 && ms < 1000);
}

void TestRoom(Rig& rig) {
    std::printf("-- the room as each eye sees it\n");
    const GlContext game;
    Scene scene(game);
    CardGpu gpu;
    std::uint64_t frames = 0;
    std::optional<Shown> block;
    const auto shown = [&](const HeadStartVrPictures& p) {
        CHECK(rig.vr.show(&p) == HEADSTART_VR_TAKEN);
        if (!block) block.emplace();
        CHECK(block->After(frames));
        ++frames;
        return gpu.Open(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(U64(block->at, 24))));
    };
    for (const Seat& head : {Seat{{0, 0, 0}, {0, 0, 0, 1}}, Seat{{0.2f, 0.1f, -0.3f}, About(1, 12)}, Seat{{-0.1f, 0, 0.2f}, About(0, -10)}, Seat{{0, 0, 0}, About(2, 15)}}) {
        const HeadStartVrFrame f = rig.Until(HEADSTART_VR_WORLD, 1, head);
        HeadStartVrPictures p = scene.Draw(f);
        const Image both = shown(p);
        CHECK(both.w == kWidth * 2 && both.h == kHeight);
        CHECK(U64(block->at, 48) == rig.id && U64(block->at, 40) == rig.id);
        for (int eye = 0; eye < 2; ++eye) {
            CHECK(F32(block->at, 56 + static_cast<std::size_t>(eye) * 16) == kLenses[eye].left);
            for (const Marker& m : kMarkers) {
                const std::optional<std::array<float, 2>> is = Middle(both, eye, m.colour);
                const std::array<float, 2> want = Seen(head, kLenses[eye], m.at);
                CHECK(is && std::hypot((*is)[0] - want[0], (*is)[1] - want[1]) < 0.8f);
            }
            // The aim mark, a dot of a few pixels at this size, is on what is aimed at.
            const std::array<float, 2> aim = Seen(head, kLenses[eye], kAim);
            CHECK(MarkOff(both, eye, aim) < 0.5f);
        }
        // White with half its cover, drawn over nothing and blended as its colours: a quarter is in alpha.
        const Image hud = gpu.Open(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(U64(block->at, 88))));
        CHECK(hud.w == Scene::kHudWidth && hud.h == Scene::kHudHeight);
        CHECK(std::abs(hud.At(320, 180).a - 128) <= 2 && std::abs(hud.At(1152, 648).a - 255) <= 1 && Same(hud.At(1152, 648), {255, 128, 0}, 2) && hud.At(320, 540).a == 0);

        // Without the mark.
        p.flags = 0;
        const Image bare = shown(p);
        const std::array<float, 2> aim = Seen(head, kLenses[0], kAim);
        CHECK(Same(bare.At(static_cast<int>(aim[0]), static_cast<int>(aim[1])), kSky));
    }

    // A mod that holds the head back from a wall adds the difference to its aim, and the mark is on what it aims at.
    HeadStartVrFrame held = rig.Until(HEADSTART_VR_WORLD, 1, Seat{{0.3f, 0.1f, -0.4f}, About(1, 8)});
    const V3 given{held.head_at[0], held.head_at[1], held.head_at[2]};
    const Seat drawn{{0.05f, 0.1f, -0.1f}, About(1, 8)};
    std::copy(drawn.at.begin(), drawn.at.end(), held.head_at);
    HeadStartVrPictures back = scene.Draw(held);
    for (std::size_t i = 0; i < 3; ++i) back.aim[i] += given[i] - drawn.at[i];
    const Image walled = shown(back);
    for (int eye = 0; eye < 2; ++eye) {
        const std::array<float, 2> want = Seen(drawn, kLenses[eye], kAim);
        CHECK(MarkOff(walled, eye, want) < 0.5f);
    }

    // A HUD laid out by the frame before is on the panel as it was then, and the world is the newer frame's.
    const HeadStartVrFrame before = rig.Until(HEADSTART_VR_WORLD, 1, Seat{{0, 0, 0}, {0, 0, 0, 1}});
    const std::uint64_t beforeId = rig.id;
    HeadStartVrPictures late = scene.Draw(rig.Until(HEADSTART_VR_WORLD, 1, Seat{{0, 0, 0}, About(1, 12)}));
    CHECK(late.frame != before.frame && rig.id != beforeId);
    late.hud_frame = before.frame;
    shown(late);
    CHECK(U64(block->at, 48) == rig.id && U64(block->at, 40) == beforeId);
    late.hud_frame = 0;
    shown(late);
    CHECK(U64(block->at, 48) == rig.id && U64(block->at, 40) == rig.id);

    // A slow game's HUD is of one frame while many are drawn, and longer than the panel is known at last.
    const HeadStartVrFrame slow = rig.Until(HEADSTART_VR_WORLD, 1, Seat{{0, 0, 0}, {0, 0, 0, 1}});
    const std::uint64_t slowId = rig.id;
    for (int i = 1; i <= 140; ++i) {
        late = scene.Draw(rig.Until(HEADSTART_VR_WORLD, 1, Seat{{0, 0, 0}, {0, 0, 0, 1}}));
        if (i != 7 && i != 40 && i < 120) continue;
        late.hud_frame = slow.frame;
        shown(late);
        const std::uint64_t oldest = std::max(slowId, rig.id - 128);
        const std::uint64_t is = U64(block->at, 40);
        CHECK(U64(block->at, 48) == rig.id && (rig.id - slowId <= 128 ? is == slowId : is >= oldest && is <= oldest + 4));
    }
    // The app counts on for each frame of the headset, and a game that draws few of them is behind sooner.
    rig.id += 120;
    late = scene.Draw(rig.Until(HEADSTART_VR_WORLD, 1, Seat{{0, 0, 0}, {0, 0, 0, 1}}));
    late.hud_frame = slow.frame;
    shown(late);
    CHECK(rig.id - U64(block->at, 40) <= 128);

    // A menu, in both eyes and with no eyes' pictures.
    const Image menu = shown(scene.Flat());
    CHECK(U64(block->at, 48) == 0 && Same(menu.At(1152, 648), {255, 128, 0}, 2) && Same(menu.At(1152 + Scene::kHudWidth, 648), {255, 128, 0}, 2) && menu.At(320, 540).a == 255);

    std::printf("-- before there is a headset\n");
    // The app opens the headset for a game that has a picture.
    rig.Until(HEADSTART_VR_WAITING, 0, std::nullopt);
    rig.vr.end();
    CHECK(U64(block->at, 24) == 0);
    frames = U64(block->at, 32);
    // HeadStart's screen in SteamVR reads version 1 alone.
    const auto version = [&] { return U32(block->at, 4); };
    CHECK(Same(shown(scene.Flat()).At(1152, 648), {255, 128, 0}, 2) && version() == 1);
    rig.Until(HEADSTART_VR_FLAT, 1, std::nullopt);
    shown(scene.Flat());
    CHECK(version() == 3);

    std::printf("-- what a mod gets wrong\n");
    const Seat still{{0, 0, 0}, {0, 0, 0, 1}};
    const HeadStartVrFrame first = rig.Until(HEADSTART_VR_WORLD, 1, still);
    const HeadStartVrPictures good = scene.Draw(first);
    HeadStartVrPictures bad = good;
    bad.frame += 100;
    CHECK(rig.vr.show(&bad) == HEADSTART_VR_MISUSED);
    // Its HUD is of no frame there was, and the world is shown all the same.
    bad = good;
    bad.hud_frame = good.frame + 100;
    shown(bad);
    CHECK(U64(block->at, 48) == rig.id && U64(block->at, 40) == rig.id);
    bad = good;
    bad.eyes[1] = 0;
    CHECK(rig.vr.show(&bad) == HEADSTART_VR_MISUSED);
    CHECK(rig.vr.show(&bad) == HEADSTART_VR_MISUSED);
    CHECK(glGetError() == GL_NO_ERROR);
    std::thread([&] { CHECK(rig.vr.show(&good) == HEADSTART_VR_MISUSED); }).join();
    // It is no failure, and the thread with the context goes on.
    shown(good);
    for (int i = 0; i < 6; ++i) rig.Until(HEADSTART_VR_WORLD, 1, still);
    CHECK(rig.vr.show(&good) == HEADSTART_VR_BUSY);
    CHECK(glGetError() == GL_NO_ERROR);

    std::printf("-- VR is turned off\n");
    late = scene.Draw(rig.Until(HEADSTART_VR_WORLD, 1, still));
    rig.Until(HEADSTART_VR_WAITING, 0, std::nullopt);
    CHECK(rig.vr.show(&late) == HEADSTART_VR_BUSY);
    rig.vr.end();
    CHECK(U32(block->at, 4) == 1 && U64(block->at, 24) == 0);
    SwitchVr(rig.folder, false);
    rig.Until(HEADSTART_VR_OFF, 0, std::nullopt);
    HeadStartVrPictures flat = scene.Flat();
    CHECK(rig.vr.show(&flat) == HEADSTART_VR_BUSY && U64(block->at, 24) == 0);
    // And on again.
    SwitchVr(rig.folder, true);
    late = scene.Draw(rig.Until(HEADSTART_VR_WORLD, 1, still));
    frames = U64(block->at, 32);
    shown(late);
    rig.vr.end();
    const std::string log = rig.Log();
    CHECK(log.find("feature: vr on") != std::string::npos);
    const std::string line = "vr: the mod handed over a picture that cannot be shown: the right eye's picture (texture 0";
    CHECK(log.find(line) != std::string::npos && log.find(line) == log.rfind(line));
}

// As a game does that lays its frames out on one thread and draws them on another.
void TestTwoThreads(Rig& rig) {
    std::printf("-- two threads\n");
    std::atomic<bool> stop{false};
    std::thread app([&] {
        while (!stop) {
            rig.app.Write(1, ++rig.id, Numbers({{0, 0, 0}, {0, 0, 0, 1}}), kWidth, kHeight);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    });
    std::mutex lock;
    std::optional<HeadStartVrFrame> next;
    std::thread game([&] {
        while (!stop) {
            HeadStartVrFrame frame;
            if (rig.vr.begin(&frame) != HEADSTART_VR_WORLD) continue;
            const std::lock_guard<std::mutex> hold(lock);
            next = frame;
        }
    });
    const GlContext context;
    Scene scene(context);
    int answers[4]{};
    for (const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2); std::chrono::steady_clock::now() < until;) {
        std::optional<HeadStartVrFrame> frame;
        {
            const std::lock_guard<std::mutex> hold(lock);
            frame = std::exchange(next, std::nullopt);
        }
        if (!frame) continue;
        const HeadStartVrPictures pictures = scene.Draw(*frame);
        ++answers[rig.vr.show(&pictures) + 2];
    }
    stop = true;
    game.join();
    app.join();
    rig.vr.end();
    std::printf("%d taken, %d left out\n", answers[3], answers[2]);
    // How many are left out goes by how busy the graphics card is with other programs, so only the taken ones are counted.
    CHECK(answers[3] > 20 && answers[1] == 0 && answers[0] == 0);
    CHECK(glGetError() == GL_NO_ERROR);
}

bool CanDrawDisplay() {
    return std::atoi(reinterpret_cast<const char*>(glGetString(GL_VERSION))) >= 3;
}

void TestDisplay(Rig& rig, bool& skipped) {
    SwitchVr(rig.folder, false);
    rig.Until(HEADSTART_VR_OFF, 0, std::nullopt);
    // The display shaders need OpenGL 3.0, independently of Direct3D sharing.
    const GlContext game(GlContext::Kind::Card, GlContext::Use::Probe);
    if (!CanDrawDisplay()) {
        skipped = true;
        std::printf("skipped the 3D display: OpenGL %s is older than 3.0\n", reinterpret_cast<const char*>(glGetString(GL_VERSION)));
        return;
    }
    const auto pixel = [](int x, int y) {
        std::uint8_t c[4];
        glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, c);
        return Px{c[0], c[1], c[2]};
    };
    std::ofstream(rig.folder / "stereo.settings") << "[Stereo]\nEnabled=true\nOutput=half-side-by-side\n";
    rig.Until(HEADSTART_VR_WAITING, 0, std::nullopt);
    HeadStartVrPictures p{};
    p.screen_width = p.screen_height = 64;
    p.screen = GlContext::Texture(Image(64, 64, {0, 0, 255}));
    CHECK(rig.vr.show(&p) == HEADSTART_VR_TAKEN);
    CHECK(Same(pixel(48, 32), {0, 0, 255}));
    const auto f = rig.Until(HEADSTART_VR_WORLD, 0, std::nullopt);
    CHECK(f.width == 64 && f.height == 64 && f.frame != 0);
    CHECK(f.eyes[0].at[0] < 0 && f.eyes[1].at[0] > 0);
    for (const auto& eye : f.eyes) CHECK(Near(eye.at[0] + (eye.left + eye.right) / 2, 0, 1e-6));
    p.frame = f.frame;
    p.eye_width = p.eye_height = 64;
    p.eyes[0] = GlContext::Texture(Image(64, 64, {255, 0, 0}));
    p.eyes[1] = GlContext::Texture(Image(64, 64, {0, 255, 0}));
    p.screen = GlContext::Texture(Image(64, 64, {0, 0, 0, 0}));
    CHECK(rig.vr.show(&p) == HEADSTART_VR_TAKEN);
    CHECK(Same(pixel(16, 32), {255, 0, 0}));
    CHECK(Same(pixel(48, 32), {0, 255, 0}));
    const auto change = [&](const char* output) {
        std::ofstream(rig.folder / "stereo.settings") << "[Stereo]\nEnabled=true\nOutput=" << output << "\nDepth=4\nPopOut=2\n";
        std::this_thread::sleep_for(std::chrono::milliseconds(270));
        const auto next = rig.Until(HEADSTART_VR_WORLD, 0, std::nullopt);
        CHECK(Near(next.eyes[1].at[0], 4 * f.eyes[1].at[0], 1e-6));
        p.frame = next.frame;
        CHECK(rig.vr.show(&p) == HEADSTART_VR_TAKEN);
    };
    change("half-side-by-side\nSwapEyes=true");
    CHECK(Same(pixel(16, 32), {0, 255, 0}) && Same(pixel(48, 32), {255, 0, 0}));
    change("top-bottom");
    CHECK(Same(pixel(32, 48), {255, 0, 0}) && Same(pixel(32, 16), {0, 255, 0}));
    change("row-interleaved");
    CHECK(Same(pixel(32, 63), {255, 0, 0}) && Same(pixel(32, 62), {0, 255, 0}));
    change("red-cyan");
    CHECK(Same(pixel(32, 32), {170, 218, 0}, 2));
    CHECK(glGetError() == GL_NO_ERROR);
    SwitchVr(rig.folder, false);
    rig.Until(HEADSTART_VR_OFF, 0, std::nullopt);
    CHECK(rig.vr.show(&p) == HEADSTART_VR_BUSY);
    rig.vr.end();
}

void TestCannot(Rig& rig) {
    std::printf("-- a mod that cannot\n");
    rig.vr.cannotBe("the game runs on its software renderer");
    rig.vr.cannotBe("another reason");
    HeadStartVrFrame frame;
    rig.app.Write(1, ++rig.id, Numbers({{0, 0, 0}, {0, 0, 0, 1}}), kWidth, kHeight);
    CHECK(rig.vr.begin(&frame) == HEADSTART_VR_FAILED && rig.vr.state() == HEADSTART_VR_FAILED && frame.frame == 0);
    const HeadStartVrPictures none{};
    CHECK(rig.vr.show(&none) == HEADSTART_VR_FAILED);
    const std::string log = rig.Log();
    CHECK(log.find("feature: vr off: the game runs on its software renderer") != std::string::npos && log.find("another reason") == std::string::npos);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 3) {
        std::printf("uht_java_vr_tests <UniversalHeadTracking.Java.dll> <a folder of its own>\n");
        return 2;
    }
    bool skipped = false;
    Run("the interface", [&] {
        std::filesystem::create_directories(argv[2]);
        SwitchVr(argv[2], false);
        Rig rig(argv[1], argv[2]);
        Run("TestSwitch", [&] { TestSwitch(rig); });
        Run("TestFrame", [&] { TestFrame(rig); });
        if (const std::string why = NoSharedGl(); why.empty()) {
            Run("TestRoom", [&] { TestRoom(rig); });
            Run("TestTwoThreads", [&] { TestTwoThreads(rig); });
        } else {
            skipped = true;
            std::printf("skipped the pictures: this PC's OpenGL (%s) shares nothing with Direct3D 11\n", why.c_str());
        }
        if (!UnderWine()) Run("TestOldDisplay", [] {
            const GlContext generic(GlContext::Kind::Generic, GlContext::Use::Probe);
            CHECK(!CanDrawDisplay());
        });
        Run("TestDisplay", [&] { TestDisplay(rig, skipped); });
        Run("TestCannot", [&] { TestCannot(rig); });
    });
    const int failed = Tally();
    return !failed && skipped ? kSkipped : failed;
}
