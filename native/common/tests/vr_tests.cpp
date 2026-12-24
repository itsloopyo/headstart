// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The game's side of standing inside it with a headset, engine apart: the block that says where the head
// is, the ring of pictures, the maths of an eye, and the pictures themselves, drawn on Windows' software
// renderer (WARP) and read back pixel by pixel.

#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <chrono>
#include <cmath>
#include <cstring>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#define CAMERAUNLOCK_DX11_OVERLAY_IMPLEMENTATION
#include <cameraunlock/rendering/dx11_overlay.h>

#include "aim_marker_overlay.h"
#include "check.h"
#include "gpu.h"
#include "stereo/stereo_share.h"
#include "unity_vr.h"
#include "vr/vr_math.h"
#include "vr/vr_publisher_d3d11.h"
#include "vr/vr_ring.h"
#include "vr/vr_view.h"
#include "wine.h"

using namespace uht::vr;
using Microsoft::WRL::ComPtr;
using uht::stereo::SharedPicture;
using uht::test::Gpu;
using uht::test::Image;
using uht::test::Near;
using uht::test::Px;
using uht::test::Same;

namespace {

constexpr float kDeg = 3.14159265358979f / 180;

// A turn of `degrees` about the axis `axis`.
Quat About(std::size_t axis, float degrees) {
    Quat q{0, 0, 0, std::cos(degrees * kDeg / 2)};
    q[axis] = std::sin(degrees * kDeg / 2);
    return q;
}

Quat Times(const Quat& a, const Quat& b) {
    return {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
            a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
}

bool SameTurn(const Quat& a, const Quat& b) {
    float dot = 0;
    for (std::size_t i = 0; i < 4; ++i) dot += a[i] * b[i];
    return std::fabs(dot) > 0.999999f;
}

void TestLevel() {
    std::printf("-- the level base\n");
    for (const float yaw : {0.0f, 35.0f, -120.0f, 179.0f})
        for (const float pitch : {0.0f, 40.0f, -89.0f, 90.0f, -90.0f})
            for (const float roll : {0.0f, 12.0f, -30.0f}) {
                // Straight up or down, a roll is a turn about the world's own axis: the two cannot be told apart.
                if (std::fabs(pitch) == 90 && roll != 0) continue;
                // Unity: y up, looking along z. Unreal: z up, looking along x.
                CHECK(SameTurn(Level(Times(Times(About(1, yaw), About(0, pitch)), About(2, roll)), 1), About(1, yaw)));
                CHECK(SameTurn(Level(Times(Times(About(2, yaw), About(1, pitch)), About(0, roll)), 2), About(2, yaw)));
            }
}

void TestProjection() {
    std::printf("-- an eye's projection from its angles\n");
    // As a Quest 3's left eye has them, more to the outside than to the nose.
    const float left = -54 * kDeg, right = 40 * kDeg, up = 44 * kDeg, down = -52 * kDeg;
    const Edges e = EdgesOf(left, right, up, down);
    const std::array<float, 16> m = Projection(e, 0.1f, 1000);
    const auto put = [&](float x, float y, float z) {
        float out[4];
        for (std::size_t row = 0; row < 4; ++row) out[row] = m[row] * x + m[4 + row] * y + m[8 + row] * z + m[12 + row];
        return std::array<float, 3>{out[0] / out[3], out[1] / out[3], out[2] / out[3]};
    };
    for (const float ahead : {0.1f, 3.0f, 1000.0f}) {
        CHECK(Near(put(std::tan(left) * ahead, 0, -ahead)[0], -1, 1e-4) && Near(put(std::tan(right) * ahead, 0, -ahead)[0], 1, 1e-4));
        CHECK(Near(put(0, std::tan(up) * ahead, -ahead)[1], 1, 1e-4) && Near(put(0, std::tan(down) * ahead, -ahead)[1], -1, 1e-4));
    }
    CHECK(Near(put(0, 0, -0.1f)[2], -1, 1e-4) && Near(put(0, 0, -1000)[2], 1, 1e-3));
    // What is straight ahead of the eye is right of the picture's middle.
    CHECK(put(0, 0, -5)[0] > 0.2f && put(0, 0, -5)[1] > 0.1f);
}

// The same head and eyes in Unity, whose z is ahead where OpenXR's is back.
void TestUnity() {
    std::printf("-- the player's eyes in Unity's world\n");
    namespace unity = uht::unity;
    const auto about = [](float x, float y, float z, float degrees) {
        const float half = degrees * kDeg / 2;
        return std::array<float, 4>{x * std::sin(half), y * std::sin(half), z * std::sin(half), std::cos(half)};
    };
    const auto at = [](const unity::Vector3& v, float x, float y, float z) { return Near(v.x, x, 1e-5) && Near(v.y, y, 1e-5) && Near(v.z, z, 1e-5); };
    const unity::Vector3 ahead{0, 0, 1}, above{0, 1, 0};

    // Turned to the left, looking up and tipped to the right, each by OpenXR's axes.
    std::array<float, 4> q = about(0, 1, 0, 30);
    CHECK(at(unity::Turned(unity::TurnFromOpenXr({q[0], q[1], q[2], q[3]}), ahead), -0.5f, 0, std::cos(30 * kDeg)));
    q = about(1, 0, 0, 30);
    CHECK(at(unity::Turned(unity::TurnFromOpenXr({q[0], q[1], q[2], q[3]}), ahead), 0, 0.5f, std::cos(30 * kDeg)));
    q = about(0, 0, 1, -30);
    CHECK(at(unity::Turned(unity::TurnFromOpenXr({q[0], q[1], q[2], q[3]}), above), 0.5f, std::cos(30 * kDeg), 0));

    // The game's camera faces along x, looks down and is tipped over: the eyes are level all the same.
    const unity::Quaternion camera = unity::Times({0, std::sin(45 * kDeg), 0, std::cos(45 * kDeg)},
                                                  unity::Times({std::sin(20 * kDeg), 0, 0, std::cos(20 * kDeg)}, {0, 0, std::sin(10 * kDeg), std::cos(10 * kDeg)}));
    const unity::Quaternion level = unity::Level(camera);
    CHECK(at(unity::Turned(level, ahead), 1, 0, 0) && at(unity::Turned(level, above), 0, 1, 0));

    Pose head{{0, 0, 0}, {0, 0, 0, 1}};
    const Pose rightEye{{0.032f, 0, 0}, {0, 0, 0, 1}};
    // At half the game's size, with the head leaned half a unit ahead. To the right of someone who faces along x is -z.
    unity::Placed eye = unity::EyeInWorld({10, 2, 5}, level, {0, 0, 0.5f}, head, rightEye, 0.5f);
    CHECK(at(eye.position, 10.5f, 2, 5 - 0.016f) && at(unity::Turned(eye.rotation, ahead), 1, 0, 0));
    // The head turned to the left by a right angle looks along z, and has its right eye to the right of that.
    q = about(0, 1, 0, 90);
    std::copy(q.begin(), q.end(), head.turn);
    eye = unity::EyeInWorld({10, 2, 5}, level, {0, 0, 0}, head, rightEye, 1);
    CHECK(at(eye.position, 10.032f, 2, 5) && at(unity::Turned(eye.rotation, ahead), 0, 0, 1));

    // A point is where a camera with that projection has it.
    const Mark mark = unity::MarkOn(eye, {11.032f, 1, 9});
    CHECK(mark.shown && Near(mark.right, 0.25, 1e-5) && Near(mark.up, -0.25, 1e-5));
    CHECK(!unity::MarkOn(eye, {10, 2, 4}).shown);

    // A camera that looks straight ahead has the whole of a lopsided picture in its own.
    const Edges e = EdgesOf(-54 * kDeg, 40 * kDeg, 44 * kDeg, -52 * kDeg);
    CHECK(Near(unity::FieldAround(e, 2), 104, 1e-3));
    CHECK(Near(unity::FieldAround(e, 0.5f), 2 * std::atan(2 * std::tan(54 * kDeg)) / kDeg, 1e-3));
}

void TestRing() {
    std::printf("-- the ring of pictures\n");
    Ring ring;
    CHECK(ring.Take(0) == 0);
    ring.Drew(0, 100, 1);
    // On its way through the graphics card.
    CHECK(ring.Take(0) == 1);
    CHECK(!ring.Finished(0));
    CHECK(ring.Finished(1) == 0);
    CHECK(!ring.Finished(1));
    // It is shown, and another is drawn meanwhile.
    CHECK(ring.Take(0) == 1);
    ring.Drew(1, 101, 2);
    CHECK(ring.Finished(2) == 1);
    CHECK(ring.Take(0) == 0);
    // The app has not let go of the first one.
    CHECK(ring.Take(100) == 2);
    ring.Drew(2, 102, 3);
    ring.Drew(3, 103, 4);
    ring.Drew(4, 104, 5);
    // The last one is shown, one is read and three are on their way: this frame is not drawn.
    CHECK(!ring.Take(100));
    CHECK(ring.Take(0) == 0);
    // Two at once: the newer is shown, and the older never is.
    CHECK(ring.Finished(4) == 3);
    CHECK(ring.Take(100) == 1 && ring.Take(101) == 0);
    CHECK(ring.Finished(9) == 4);
    // The one shown is never drawn into, held or not.
    for (const std::uint64_t holds : {0ull, 100ull, 104ull}) {
        const std::optional<int> free = ring.Take(holds);
        CHECK(free && *free != 4 && !(holds == 100 && *free == 0));
    }
}

// The app's side of the View, written at the offsets of the table in share.rs and not through ViewBlock.
class App {
public:
    explicit App(DWORD process) {
        const std::wstring name = L"Local\\HeadStart.View." + std::to_wstring(process);
        mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 160, name.c_str());
        at_ = static_cast<unsigned char*>(MapViewOfFile(mapping_, FILE_MAP_WRITE, 0, 0, 0));
    }
    ~App() {
        UnmapViewOfFile(at_);
        CloseHandle(mapping_);
    }
    template <class T>
    void Put(std::size_t at, T v) {
        std::memcpy(at_ + at, &v, sizeof v);
    }
    void Write(std::uint32_t flags, std::uint64_t id) {
        Put<std::uint32_t>(8, ++sequence_);
        Put<std::uint32_t>(0, 0x31565348);
        Put<std::uint32_t>(4, 1);
        Put<std::uint32_t>(12, flags);
        Put<std::uint64_t>(16, id);
        for (std::size_t i = 0; i < 29; ++i) Put<float>(24 + i * 4, static_cast<float>(i) + 0.5f);
        Put<std::uint32_t>(140, 2064);
        Put<std::uint32_t>(144, 2208);
        Put<std::uint32_t>(8, ++sequence_);
    }
    std::uint32_t sequence_ = 0;

private:
    HANDLE mapping_;
    unsigned char* at_;
};

void TestView() {
    std::printf("-- the View\n");
    constexpr DWORD kProcess = 0xFFFFFFF1;
    ViewReader reader(kProcess);
    CHECK(!reader.Read(0) && reader.Holds() == 0);
    App app(kProcess);
    app.Write(1, 0x2'0000'0003);
    // It is not looked for in every frame.
    CHECK(!reader.Read(100));
    // Whether it is written still, or was left behind, shows at its next change.
    CHECK(!reader.Read(400));
    CHECK(!reader.Read(500));
    app.Write(1, 0x2'0000'0003);
    const std::optional<View> v = reader.Read(600);
    CHECK(v && v->id == 0x2'0000'0003 && v->width == 2064 && v->height == 2208);
    if (v) {
        std::vector<float> read;
        const auto add = [&](const Pose& p) {
            read.insert(read.end(), std::begin(p.at), std::end(p.at));
            read.insert(read.end(), std::begin(p.turn), std::end(p.turn));
        };
        add(v->head);
        for (const Eye& eye : v->eyes) {
            add(eye.fromHead);
            read.insert(read.end(), {eye.fov.left, eye.fov.right, eye.fov.up, eye.fov.down});
        }
        CHECK(read.size() == 29);
        for (std::size_t i = 0; i < read.size(); ++i) CHECK(read[i] == static_cast<float>(i) + 0.5f);
    }
    app.Put<std::uint64_t>(152, 0x3'0000'0004);
    CHECK(reader.Holds() == 0x3'0000'0004);

    // It stands still: a second later the app is gone.
    CHECK(reader.Read(1600).has_value());
    CHECK(!reader.Read(1601));
    app.Write(1, 7);
    CHECK(reader.Read(5000).has_value());
    // Half written: what was read before, for as long as it is new enough.
    app.Put<std::uint32_t>(8, ++app.sequence_);
    app.Put<std::uint64_t>(16, 8);
    const std::optional<View> before = reader.Read(5100);
    CHECK(before && before->id == 7);
    CHECK(!reader.Read(6001));
    app.Put<std::uint32_t>(8, ++app.sequence_);
    CHECK(reader.Read(6100).has_value());
    // The session has ended.
    app.Write(0, 9);
    CHECK(!reader.Read(6200));
    app.Write(1, 10);
    CHECK(reader.Read(6300).has_value());
    // Another version of the block is none of ours.
    app.Write(1, 11);
    app.Put<std::uint32_t>(4, 2);
    CHECK(!reader.Read(9000));
}

void TestAwait() {
    std::printf("-- the headset's next frame\n");
    constexpr DWORD kProcess = 0xFFFFFFF3;
    const auto took = [](auto&& wait) {
        const auto from = std::chrono::steady_clock::now();
        wait();
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    };
    ViewReader reader(kProcess);
    // There is no app to wait for.
    CHECK(took([&] { reader.Await(0, 5000); }) < 1000);
    App app(kProcess);
    app.Write(1, 1);
    reader.Read(1000);
    CHECK(reader.Sequence() == 2);
    CHECK(took([&] { reader.Await(2, 60); }) >= 60);
    // One was written since.
    CHECK(took([&] { reader.Await(0, 5000); }) < 1000);
    std::thread writes;
    // Timed from before the thread starts, as a busy machine may run it first.
    const double waited = took([&] {
        writes = std::thread([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            app.Put<std::uint32_t>(8, ++app.sequence_);
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            app.Put<std::uint32_t>(8, ++app.sequence_);
        });
        reader.Await(2, 5000);
    });
    writes.join();
    CHECK(waited >= 95 && waited < 2000);
}

std::uint32_t U32(const unsigned char* block, std::size_t at) {
    std::uint32_t v;
    std::memcpy(&v, block + at, sizeof v);
    return v;
}
std::uint64_t U64(const unsigned char* block, std::size_t at) {
    std::uint64_t v;
    std::memcpy(&v, block + at, sizeof v);
    return v;
}
float F32(const unsigned char* block, std::size_t at) {
    float v;
    std::memcpy(&v, block + at, sizeof v);
    return v;
}

// The app's look at what this process shows.
class Shown {
public:
    Shown() {
        const std::wstring name = L"Local\\HeadStart.Stereo." + std::to_wstring(GetCurrentProcessId());
        mapping_ = OpenFileMappingW(FILE_MAP_READ, FALSE, name.c_str());
        if (!mapping_) throw std::runtime_error("the block is not there");
        // Refused where the mapping is shorter than version 2.
        at = static_cast<const unsigned char*>(MapViewOfFile(mapping_, FILE_MAP_READ, 0, 0, 104));
        if (!at) throw std::runtime_error("the block is short");
    }
    ~Shown() {
        UnmapViewOfFile(at);
        CloseHandle(mapping_);
    }
    // Once the frame after `frames` is there.
    bool After(std::uint64_t frames) const {
        for (int i = 0; i < 1000 && U64(at, 32) <= frames; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return U64(at, 32) == frames + 1 && U32(at, 8) % 2 == 0;
    }
    const unsigned char* at;

private:
    HANDLE mapping_;
};

// The byte offsets are those of the table in share.rs.
void TestBlock() {
    std::printf("-- the picture's block\n");
    uht::stereo::PictureShare share;
    const Shown block;
    const auto handle = [](std::uintptr_t v) { return reinterpret_cast<HANDLE>(v); };
    share.Shown(handle(0x1234), 4000, 2200);
    CHECK(std::memcmp(block.at, "HST3", 4) == 0 && U32(block.at, 4) == 1 && U32(block.at, 12) == 4000 && U32(block.at, 16) == 2200);
    CHECK(U64(block.at, 24) == 0x1234 && U64(block.at, 32) == 1 && U64(block.at, 48) == 0);
    uht::stereo::Inside inside;
    inside.id = 0x5'0000'0006;
    for (int i = 0; i < 8; ++i) inside.fov[i / 4][i % 4] = static_cast<float>(i) / 10;
    inside.hud = handle(0x77);
    inside.hudWidth = 1920;
    inside.hudHeight = 1080;
    share.Shown(handle(0x1238), 4128, 2208, inside);
    CHECK(U32(block.at, 4) == 2 && U32(block.at, 8) == 4 && U32(block.at, 12) == 4128 && U32(block.at, 16) == 2208);
    CHECK(U64(block.at, 24) == 0x1238 && U64(block.at, 32) == 2 && U64(block.at, 48) == 0x5'0000'0006);
    for (std::size_t i = 0; i < 8; ++i) CHECK(F32(block.at, 56 + i * 4) == static_cast<float>(i) / 10);
    CHECK(U64(block.at, 88) == 0x77 && U32(block.at, 96) == 1920 && U32(block.at, 100) == 1080);
    // What reads version 1 alone finds its own again.
    share.None();
    CHECK(U32(block.at, 4) == 1 && U64(block.at, 24) == 0 && U64(block.at, 48) == 0 && U64(block.at, 88) == 0 && U64(block.at, 32) == 2);
}

const Px kRed{200, 0, 0}, kBlue{0, 0, 200}, kGreen{0, 220, 0}, kGrey{100, 100, 100}, kNothing{0, 0, 0, 0};
constexpr int kW = 80, kH = 60;

struct Player {
    Gpu gpu;
    ViewReader view{0xFFFFFFF2};
    std::unique_ptr<PublisherD3D11> publisher = std::make_unique<PublisherD3D11>(gpu.device.Get(), view);
    Shown block;
    std::uint64_t frames = U64(block.at, 32);
    // Shows it and answers the picture at `handle` once the app may read it.
    Image Show(const Drawn& d, std::size_t handle = 24) {
        CHECK(publisher->Show(d));
        CHECK(block.After(frames));
        ++frames;
        return Open(handle);
    }
    Image Open(std::size_t handle) {
        ComPtr<ID3D11Texture2D> picture;
        if (FAILED(gpu.device->OpenSharedResource(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(U64(block.at, handle))), IID_PPV_ARGS(&picture))))
            throw std::runtime_error("OpenSharedResource");
        return gpu.Read(picture.Get());
    }
};

Drawn World(ID3D11Texture2D* left, ID3D11Texture2D* right, ID3D11Texture2D* hud) {
    Drawn d;
    d.id = 42;
    d.eyes[0] = left;
    d.eyes[1] = right;
    d.fov[0] = {-0.9f, 0.7f, 0.8f, -0.8f};
    d.fov[1] = {-0.7f, 0.9f, 0.8f, -0.8f};
    d.screen = hud;
    return d;
}

void TestPictures() {
    std::printf("-- the pictures\n");
    if (uht::test::SkippedUnderWine("its Direct3D 11 has no fence")) return;
    Player p;
    Image left(kW, kH, kRed), right(kW, kH, kBlue);
    left.Set(3, 5, kGreen);
    right.Set(3, 5, kGrey);
    // An sRGB target keeps what would go to a monitor, and it goes on as it is.
    const auto l = p.gpu.Texture(left, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB), r = p.gpu.Texture(right, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    const auto hud = p.gpu.Texture(Image(kW, kH, kNothing));
    Drawn d = World(l.Get(), r.Get(), hud.Get());
    Image both = p.Show(d);
    CHECK(both.w == kW * 2 && both.h == kH && Same(both.At(0, 0), kRed) && Same(both.At(kW - 1, kH - 1), kRed) && Same(both.At(kW, 0), kBlue));
    CHECK(Same(both.At(3, 5), kGreen) && Same(both.At(kW + 3, 5), kGrey) && both.At(3, 5).a == 255);
    CHECK(U32(p.block.at, 4) == 2 && U64(p.block.at, 48) == 42 && U32(p.block.at, 12) == kW * 2 && U32(p.block.at, 16) == kH);
    CHECK(F32(p.block.at, 56) == -0.9f && F32(p.block.at, 72 + 4) == 0.9f && U32(p.block.at, 96) == kW && U32(p.block.at, 100) == kH);
    const std::uint64_t first = U64(p.block.at, 24);

    d.upsideDown = true;
    d.id = 43;
    both = p.Show(d);
    CHECK(Same(both.At(3, kH - 6), kGreen) && Same(both.At(kW + 3, kH - 6), kGrey) && Same(both.At(3, 5), kRed));
    // A picture of its own, and not the one HeadStart may be reading.
    CHECK(U64(p.block.at, 24) != first && U64(p.block.at, 48) == 43);
    d.upsideDown = false;

    // Straight ahead of each eye, which is off the middle of its picture, and one that is up and to the right.
    constexpr int kWide = 1000, kTall = 750;
    const auto bigLeft = p.gpu.Texture(Image(kWide, kTall, kRed)), bigRight = p.gpu.Texture(Image(kWide, kTall, kBlue));
    Drawn aimed = World(bigLeft.Get(), bigRight.Get(), hud.Get());
    aimed.marks[0] = {true, 0, 0};
    aimed.marks[1] = {true, 0.3f, 0.4f};
    both = p.Show(aimed);
    const auto column = [](const Fov& f, float right) { return static_cast<int>(kWide * (right - std::tan(f.left)) / (std::tan(f.right) - std::tan(f.left))); };
    const auto row = [](const Fov& f, float up) { return static_cast<int>(kTall * (std::tan(f.up) - up) / (std::tan(f.up) - std::tan(f.down))); };
    const int x0 = column(aimed.fov[0], 0), y0 = row(aimed.fov[0], 0), x1 = column(aimed.fov[1], 0.3f), y1 = row(aimed.fov[1], 0.4f);
    CHECK(x0 > kWide / 2 + 50 && both.At(x0, y0).g > 200 && both.At(kWide + x1, y1).g > 200);
    CHECK(Same(both.At(x0 - 8, y0), kRed) && Same(both.At(x0, y0 + 8), kRed) && Same(both.At(kWide + x1 + 8, y1), kBlue));

    // No world: the whole screen, for each eye.
    Drawn flat;
    flat.screen = l.Get();
    both = p.Show(flat);
    CHECK(both.w == kW * 2 && Same(both.At(3, 5), kGreen) && Same(both.At(kW + 3, 5), kGreen) && Same(both.At(kW * 2 - 1, kH - 1), kRed));
    CHECK(U64(p.block.at, 48) == 0 && U64(p.block.at, 88) == 0 && U32(p.block.at, 4) == 2);

    // More frames than there are pictures.
    for (int i = 0; i < 12; ++i) p.Show(d);
    CHECK(p.gpu.Complaints() == 0);

    p.publisher.reset();
    CHECK(U32(p.block.at, 4) == 1 && U64(p.block.at, 24) == 0);
}

// A colour in linear light and back, 0 to 255.
float Light(int v) {
    const float c = static_cast<float>(v) / 255;
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}
int Stored(float light) { return static_cast<int>(std::lround(255 * (light <= 0.0031308f ? light * 12.92f : 1.055f * std::pow(light, 1 / 2.4f) - 0.055f))); }

void TestHud() {
    std::printf("-- the HUD's colour and cover\n");
    if (uht::test::SkippedUnderWine("its Direct3D 11 has no fence")) return;
    Player p;
    const auto eye = p.gpu.Texture(Image(kW, kH, kRed));
    const auto show = [&](const Image& i, bool linear, bool squared) {
        const auto hud = p.gpu.Texture(i);
        Drawn d = World(eye.Get(), eye.Get(), hud.Get());
        d.linearBlend = linear;
        d.alphaSquared = squared;
        return p.Show(d, 88);
    };
    const int half = Stored(Light(200) / 2);
    // White-ish text at half cover, blended with stored values: 100 over nothing is 200 at a half.
    Image i(kW, kH, {100, 100, 100, 128});
    i.Set(0, 0, kNothing);
    i.Set(1, 0, {200, 100, 0, 255});
    Image got = show(i, false, false);
    CHECK(Same(got.At(9, 9), {half, half, half}, 2) && std::abs(got.At(9, 9).a - 128) <= 1);
    CHECK(Same(got.At(0, 0), kNothing) && got.At(0, 0).a == 0 && Same(got.At(1, 0), {200, 100, 0}) && got.At(1, 0).a == 255);
    // Blended in linear light it is what the headset wants already.
    got = show(Image(kW, kH, {half, half, half, 128}), true, false);
    CHECK(Same(got.At(9, 9), {half, half, half}) && std::abs(got.At(9, 9).a - 128) <= 1);
    // The cover times itself: a quarter is a half.
    got = show(Image(kW, kH, {half, half, half, 64}), true, true);
    CHECK(std::abs(got.At(9, 9).a - 128) <= 1);

    // A wide screen's is made smaller, in linear light and with nothing left out.
    Image wide(5120, 1440, kNothing);
    wide.Fill(0, 0, 5120, 1, {255, 255, 255, 255});
    got = show(wide, true, false);
    CHECK(got.w == 5120 / 3 && got.h == 1440 / 3);
    const int third = Stored(1 / 3.0f);
    CHECK(Same(got.At(700, 0), {third, third, third}, 2) && std::abs(got.At(700, 0).a - 85) <= 1 && got.At(700, 1).a == 0);
}

UINT g_sync = 0, g_flags = 0;

HRESULT __stdcall PresentAsAsked(IDXGISwapChain*, UINT sync, UINT flags) {
    g_sync = sync;
    g_flags = flags;
    return DXGI_STATUS_OCCLUDED;
}

void TestPresentUnsynced() {
    auto& present = cameraunlock::rendering::detail::State().origPresent;
    present = &PresentAsAsked;
    const auto asked = [&](UINT sync, UINT flags) {
        const HRESULT hr = present(nullptr, sync, flags);
        return hr == DXGI_STATUS_OCCLUDED && g_flags == flags ? static_cast<int>(g_sync) : -1;
    };
    uht::view::PresentUnsynced(false);
    CHECK(present == &PresentAsAsked && asked(1, DXGI_PRESENT_TEST) == 1);
    // As each frame asks for it again.
    for (int i = 0; i < 2; ++i) {
        uht::view::PresentUnsynced(true);
        CHECK(asked(1, DXGI_PRESENT_TEST) == 0 && asked(2, 0) == 0 && asked(0, 0) == 0);
    }
    uht::view::PresentUnsynced(false);
    CHECK(present == &PresentAsAsked && asked(2, 0) == 2);
    uht::view::PresentUnsynced(true);
    CHECK(asked(1, 0) == 0);
    uht::view::PresentUnsynced(false);
    CHECK(asked(1, 0) == 1);
    present = nullptr;
}

}  // namespace

int main() {
    using uht::test::Run;
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    Run("TestLevel", TestLevel);
    Run("TestProjection", TestProjection);
    Run("TestUnity", TestUnity);
    Run("TestRing", TestRing);
    Run("TestView", TestView);
    Run("TestAwait", TestAwait);
    Run("TestBlock", TestBlock);
    Run("TestPictures", TestPictures);
    Run("TestHud", TestHud);
    Run("TestPresentUnsynced", TestPresentUnsynced);
    return uht::test::Tally();
}
