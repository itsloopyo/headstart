// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Two eyes in Prism3D without a game: what the engine is told of each eye, the order of the device's functions, and the
// finders on code written here in the shapes the game has it in, with values of the tests' own.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "check.h"
#include "engine.h"
#include "eye_device.h"
#include "eyes_tests.h"

namespace {

using namespace uht::prism3d;
using uht::test::Near;
namespace vr = uht::vr;

vr::Pose About(float x, float y, float z, double degrees) {
    const float half = static_cast<float>(degrees / 2 / kDegrees);
    return {{0, 0, 0}, {x * std::sin(half), y * std::sin(half), z * std::sin(half), std::cos(half)}};
}

void TheHeadsetTurnsTheViewAsTheGamesOwnTrackerDoes() {
    const auto axis = [](const vr::Pose& head, std::size_t at, double value) {
        const Inputs in = ToGame(head);
        CHECK(in.on);
        for (std::size_t i = 0; i < in.axes.size(); ++i) CHECK(Near(in.axes[i], i == at ? value : 0.0, 1e-5));
    };
    axis(About(0, 1, 0, 90), 0, 0.5);   // to the left
    axis(About(1, 0, 0, 45), 1, 0.25);  // up
    axis(About(0, 0, 1, 18), 2, 0.1);   // over to the left
    axis({{0.2f, 0, 0}, {0, 0, 0, 1}}, 3, 0.2);
    axis({{0, 0.2f, 0}, {0, 0, 0, 1}}, 4, 0.2);
    axis({{0, 0, 0.2f}, {0, 0, 0, 1}}, 5, 0.2);

    // All three at once come back as they were put together: to the side, then up, then over.
    const auto times = [](const float (&a)[4], const float (&b)[4]) {
        return vr::Pose{{0, 0, 0},
                        {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
                         a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]}};
    };
    const vr::Pose side = About(0, 1, 0, 60), up = About(1, 0, 0, -30), over = About(0, 0, 1, 20);
    const Inputs all = ToGame(times(times(side.turn, up.turn).turn, over.turn));
    CHECK(Near(all.axes[0], 60.0 / 180, 1e-5));
    CHECK(Near(all.axes[1], -30.0 / 180, 1e-5));
    CHECK(Near(all.axes[2], 20.0 / 180, 1e-5));
}

void AnEyesPictureEndsWhereTheHeadsetsDoes() {
    const Edge e = EdgeOf(vr::Fov{-0.9f, 0.7f, 0.8f, -0.85f});
    CHECK(Near(e.left, 0.9 * kDegrees, 1e-3) && Near(e.right, 0.7 * kDegrees, 1e-3));
    CHECK(Near(e.up, 0.8 * kDegrees, 1e-3) && Near(e.down, 0.85 * kDegrees, 1e-3));
}

void WhatIsLookedThroughHoldsBothEyes() {
    const std::array<Edge, 2> eyes{{{54, 40, 43, 48}, {40, 54, 43, 48}}};
    const auto field = Around(eyes);
    CHECK(field[0] > 108 && field[0] < 120);
    CHECK(Near(field[1], 96, 1e-3));
    // No picture reaches half round.
    CHECK(Around({{{89, 89, 89, 89}, {89, 89, 89, 89}}})[0] <= 170);
}

void ThePanelOfTheUiFillsItsPicture() {
    const Edge e = EdgeOfPanel(40, {1920, 1080});
    CHECK(Near(e.left, 20, 1e-3) && Near(e.right, 20, 1e-3));
    CHECK(Near(std::tan(e.up / kDegrees) / std::tan(e.left / kDegrees), 1080.0 / 1920, 1e-4));
    CHECK(Near(e.up, e.down));
}

// Answers a number of its own from each function that the engine asks a value of.
class Numbered final : public EyeDevice {
public:
    int called = -1;
    void Destroy(unsigned) override { called = 0; }
    const char* const* Name() override { return called = 1, nullptr; }
    const char* const* Version() override { return called = 2, nullptr; }
    void SetSize(const Size*) override { called = 3; }
    Size* UiSize(Size* out) override { return called = 4, out; }
    void SetEyeScale(float) override { called = 5; }
    void SetUiMode(int) override { called = 6; }
    int UiMode() override { return called = 7; }
    std::int64_t* Wait(std::int64_t* out) override { return called = 8, out; }
    void Begin() override { called = 9; }
    void Drawn() override { called = 10; }
    void Prepared() override { called = 11; }
    Turned* Placement(Turned* out) override { return called = 12, out; }
    bool TracksHands() override { return called = 13, false; }
    void* Hand(std::uint32_t) override { return called = 14, nullptr; }
    void LetHandsGo() override { called = 15; }
    bool HandAt(void*, std::uint32_t) override { return called = 16, false; }
    bool Adapter(void*, void*) override { return called = 17, false; }
    bool MakePictures() override { return called = 18, true; }
    std::uint16_t* Picture(std::uint16_t* out, int) override { return called = 19, out; }
    void Marked() override { called = 20; }
    void LetPicturesGo() override { called = 21; }
    Size* WindowSize(Size* out) override { return called = 22, out; }
    Size* EyeSize(Size* out) override { return called = 23, out; }
    float Across() override { return called = 24, 0.0f; }
    float Up() override { return called = 25, 0.0f; }
    float EdgeLeft(int) override { return called = 26, 0.0f; }
    float EdgeRight(int) override { return called = 27, 0.0f; }
    float EdgeUp(int) override { return called = 28, 0.0f; }
    float EdgeDown(int) override { return called = 29, 0.0f; }
    float* Aside(float* out, int) override { return called = 30, out; }
};

void TheEngineFindsEachOfTheDevicesFunctionsInItsPlace() {
    Numbered device;
    EyeDevice* const asked = &device;
    const auto* const table = *reinterpret_cast<const std::uintptr_t* const*>(asked);
    std::uint64_t out[8];
    for (std::size_t i = 0; i < kDeviceFunctions; ++i) {
        reinterpret_cast<void*(__fastcall*)(void*, void*, int)>(table[i])(asked, out, 1);
        CHECK(device.called == static_cast<int>(i));
    }
}

// Code and data in one piece of memory, as a module has them.
class Fake {
public:
    static constexpr std::size_t kCode = 0x1000, kData = 0x1000;

    Fake() : bytes_(kCode + kData, 0xCC) { std::fill(bytes_.begin() + kCode, bytes_.end(), std::uint8_t{0}); }

    std::uintptr_t Code(std::size_t at) const { return Base() + at; }
    std::uintptr_t Data(std::size_t at) const { return Base() + kCode + at; }

    // `text` as in engine.cpp's shapes, with the values in place of its letters in order. `?` becomes 0x11.
    std::uintptr_t Put(std::string_view text, std::vector<std::uintptr_t> values) {
        const std::uintptr_t start = Code(next_);
        std::size_t value = 0;
        for (std::size_t i = 0; i < text.size(); ++i) {
            const char c = text[i];
            if (c == ' ') continue;
            if (c == '?') {
                bytes_[next_++] = 0x11;
            } else if (c == 'b') {
                bytes_[next_++] = static_cast<std::uint8_t>(values.at(value++));
            } else if (c == 'd' || c == 'r') {
                const std::uintptr_t v = values.at(value++);
                const auto put = static_cast<std::uint32_t>(c == 'd' ? v : v - (Code(next_) + 4));
                std::memcpy(&bytes_[next_], &put, 4);
                next_ += 4;
            } else {
                bytes_[next_++] = static_cast<std::uint8_t>(std::stoi(std::string(text.substr(i++, 2)), nullptr, 16));
            }
        }
        next_ += 8;
        return start;
    }

    void Functions(std::size_t at, std::size_t count) {
        for (std::size_t i = 0; i < count; ++i) {
            const std::uintptr_t function = Code(0);
            std::memcpy(&bytes_[kCode + at + i * sizeof(function)], &function, sizeof(function));
        }
    }

    Engine Find() const {
        struct Here final : cameraunlock::memory::Memory {
            const Fake& fake;
            explicit Here(const Fake& f) : fake(f) {}
            bool Read(std::uintptr_t at, void* out, std::size_t size) const override {
                if (at < fake.Base() || at + size > fake.Base() + fake.bytes_.size()) return false;
                std::memcpy(out, reinterpret_cast<const void*>(at), size);
                return true;
            }
        };
        cameraunlock::memory::ModuleMap map;
        map.base = Base(), map.end = Base() + bytes_.size();
        map.code = {{Code(0), Code(kCode)}};
        map.writable = {{Data(0), Data(kData)}};
        return FindEngine(Here(*this), map);
    }

private:
    std::uintptr_t Base() const { return reinterpret_cast<std::uintptr_t>(bytes_.data()); }
    std::vector<std::uint8_t> bytes_;
    std::size_t next_ = 0x10;
};

struct Part {
    const char* name;
    const char* text;
    std::vector<std::uintptr_t> values;
};

constexpr std::size_t kGame = 0x100, kRenderer = 0x108, kDevice = 0x110, kCameras = 0x118, kPanel = 0x120, kTable = 0x200;

std::vector<Part> Parts(const Fake& f, std::uintptr_t cameraAt, std::uintptr_t variable) {
    return {
        {"the game", "85 C0 48 8B 05 r 0F 95 C1 38 88 d 74 ? 88 88 d C6 80 ? ? ? ? 01", {f.Data(kGame), 0xBD9, 0xBD9}},
        {"the game's word that the part is old", "80 B9 d 00 48 8B F9 C6 81 d 00 75 09 80 B9 ? ? ? ? 00 74 15", {0xBDA, 0xBD8}},
        {"the game's world", "83 B9 d 00 77 ? 48 8B 81 d 48 85 C0 74 ? 48 8B 15", {0xAD4, 0xAB0}},
        {"the part of the picture the world is drawn on",
         "0F 10 45 ? 0F 10 4D ? 0F 11 87 ? ? ? ? 0F 10 45 ? 0F 11 8F d 0F 10 4D ? 0F 11 87 ? ? ? ? 0F 10 45 ? 0F 11 8F ? ? ? ? 0F 10 4D",
         {0x944}},
        {"the renderer", "48 8B 05 r 83 B8 d 01 75 04 B0 01 EB 02 32 C0", {f.Data(kRenderer), 0x9F8}},
        {"the making of the game's pictures", "83 F9 01 75 ? 49 8B 04 24 49 8B CC 41 89 B4 24 d FF 50 b", {0x34C, 0x48}},
        {"the game's headset", "48 8B 89 d 48 85 C9 74 ? 48 8B 01 FF 90 A8 00 00 00 48 8B 93 ? ? ? ?", {0xE18}},
        {"the renderer's headset", "48 8B 1D r 48 8B CF E8 r 48 8B 87 d 48 89 9F d 48 85 C0 74 04 48 89 58 b", {f.Data(kDevice), variable, 0x968, 0x9F0, 0x28}},
        {"the game's cameras", "48 8B 3D r 8B 57 b 83 FA ? 74 ? 48 8B CF E8 r", {f.Data(kCameras), 0x14, cameraAt}},
        {"the camera that is drawn from", "4C 39 60 b 75 ? 8B 50 b 48 8B C8 E8 r EB ? 48 8B 48 b 48 8B 40 b 48 8B 44 C8 F8", {0x78, 0x14, cameraAt, 0x78, 0x6C}},
        {"a camera by its number", "4C 63 C2 4C 3B 41 b 72 ? 33 C0 48 83 C4 ? C3 48 83 C1 ?", {0x44}},
        {"a camera's field of view",
         "48 85 D2 74 ? 48 89 5C 24 08 57 48 83 EC 20 C6 81 d 01 48 8B F9 48 8B 02 48 8B CA 48 8B DA FF 90 C0 00 00 00 F3 0F 11 47 b "
         "48 8B CB 48 8B 03 FF 90 C8 00 00 00 48 8B 5C 24 ? F3 0F 11 47 b",
         {0x156, 0x34, 0x38}},
        {"a camera's own field of view",
         "F3 0F 10 5B b 0F 57 C9 0F 2F D9 76 07 F3 0F 11 5B b EB 05 F3 0F 10 5B b F3 0F 10 43 b 0F 2F C1 76 07 F3 0F 11 43 b EB 05 F3 0F 10 43 b",
         {0x34, 0x3C, 0x3C, 0x38, 0x40, 0x40}},
        {"the giving of a camera's field of view", "45 33 C0 48 8B 15 r FF 90 d", {f.Data(kDevice), 0xD8}},
        {"the taking of a camera's field of view",
         "EB ? 48 8B 89 ? ? ? ? 48 85 C9 74 ? 48 8B 01 FF 90 d 48 8B 8B ? ? ? ? 48 85 C9 74 ? 48 8B 01 FF 90 d",
         {0xE0, 0xE0}},
        {"the engine's use of a picture of ours",
         "41 B9 03 02 00 00 88 44 24 ? 48 8B 06 0F 11 45 ? 48 C7 45 ? 01 00 00 00 4C 8B 11 48 89 44 24 20 41 FF 92 d",
         {0x1D0}},
        {"the engine's Direct3D device", "78 33 9B 3B 48 8B 01 FF 90 d", {0x340}},
        {"the engine's hold of a picture", "48 89 5C 24 18 57 48 83 EC 20 0F B7 DA 48 8B F9 66 3B 11 0F 84", {}},
        {"the panel of the UI", "FF 50 38 83 F8 01 0F 94 C3 75 ? 48 8D 0D r EB ? 40 84 FF 74 ? 48 8D 0D ? ? ? ? E8 r", {f.Data(kPanel), variable}},
        {"the size of the UI", "8B 1D r 48 8D 0D ? ? ? ? 8B 3D r E8 ? ? ? ? 0F 57 C9", {f.Data(0x130), f.Data(0x138)}},
        {"the engine's own test headset", "B9 50 00 00 00 E8 ? ? ? ? 48 8D 0D r 48 8D 50 40 48 89 08 48 89 50 28", {f.Data(kTable)}},
    };
}

std::unique_ptr<Fake> Whole(const std::string& without = {}) {
    auto f = std::make_unique<Fake>();
    for (const Part& part : Parts(*f, f->Code(0x800), f->Code(0x900)))
        if (part.name != without) f->Put(part.text, part.values);
    f->Functions(kTable, kDeviceFunctions);
    return f;
}

std::string WhyNot(const Fake& f) {
    try {
        f.Find();
    } catch (const std::exception& e) {
        return e.what();
    }
    return {};
}

void EachPartOfTheEngineIsFound() {
    const auto f = Whole();
    const Engine e = f->Find();
    CHECK(e.game == f->Data(kGame) && e.renderer == f->Data(kRenderer) && e.device == f->Data(kDevice) && e.cameras == f->Data(kCameras));
    CHECK(e.gameDevice == 0xE18 && e.menus == 0xBD9 && e.resizeIn == 0x34C && e.resizeSlot == 0x48);
    CHECK(e.rendererDevice == 0x9F0 && e.eyes == 0x9F8 && e.context == 0x968 && e.contextDevice == 0x28);
    CHECK(e.driving == 0xBDA && e.screens == 0xAD4 && e.world == 0xAB0 && e.partIsOld == 0xBD8 && e.part == 0x944);
    CHECK(e.wrapSlot == 0x1D0 && e.d3dSlot == 0x340);
    CHECK(e.current == 0x14 && e.borrowed == 0x6C && e.borrowedCount == 0x78 && e.count == 0x44 && e.cameraAt == f->Code(0x800));
    CHECK(e.held == 0x156 && e.across == 0x34 && e.up == 0x38 && e.ownAcross == 0x3C && e.ownUp == 0x40 && e.settle == e.variable && e.holdSlot == 0xD8 && e.letSlot == 0xE0);
    CHECK(e.uiWidth == f->Data(0x130) && e.uiHeight == f->Data(0x138));
    CHECK(e.assign && e.panel == f->Data(kPanel) && e.variable == f->Code(0x900));
}

void AMissingPartIsNamed() {
    const Fake names;
    for (const Part& part : Parts(names, 0, 0)) CHECK(WhyNot(*Whole(part.name)) == std::string(part.name) + " was not found");
}

// The game's own layout of the adviser is a lesser thing than 3D.
void WithoutTheAdviserTheRestIsFound() {
    const auto f = Whole();
    CHECK(!f->Find().adviser);
    const std::uintptr_t at = f->Put("40 55 41 56 48 8D AC 24 ? ? ? ? 48 81 EC ? ? ? ? 48 8B 81 ? ? ? ? 4C 8B F1 48 85 C0 74 0E 8B 40 08 C1 E8 1F 84 C0 74 04 "
                                     "32 C0 EB 02 B0 01 84 C0 0F 85 ? ? ? ? 48 8B 81 ? ? ? ? 48 8B 48 20",
                                     {});
    CHECK(f->Find().adviser == at);
}

void APartThatSaysTwoThingsIsRefused() {
    const auto f = Whole();
    f->Put("48 8B 05 r 83 B8 d 01 75 04 B0 01 EB 02 32 C0", {f->Data(kRenderer), 0x9F8});
    CHECK(WhyNot(*f).empty());
    f->Put("48 8B 05 r 83 B8 d 01 75 04 B0 01 EB 02 32 C0", {f->Data(kRenderer), 0x9FC});
    CHECK(WhyNot(*f) == "the renderer is there in two ways");
}

void ADeviceWithMoreToDoIsRefused() {
    const auto f = Whole();
    f->Functions(kTable, kDeviceFunctions + 1);
    CHECK(WhyNot(*f) == "the engine's headsets have 32 functions, not 31");
}

}  // namespace

void RunEyesTests() {
    uht::test::Run("a headset's head", TheHeadsetTurnsTheViewAsTheGamesOwnTrackerDoes);
    uht::test::Run("an eye's edges", AnEyesPictureEndsWhereTheHeadsetsDoes);
    uht::test::Run("both eyes' field of view", WhatIsLookedThroughHoldsBothEyes);
    uht::test::Run("the UI's panel", ThePanelOfTheUiFillsItsPicture);
    uht::test::Run("the device's functions", TheEngineFindsEachOfTheDevicesFunctionsInItsPlace);
    uht::test::Run("the engine's parts", EachPartOfTheEngineIsFound);
    uht::test::Run("a missing part", AMissingPartIsNamed);
    uht::test::Run("the route adviser", WithoutTheAdviserTheRestIsFound);
    uht::test::Run("a part in two ways", APartThatSaysTwoThingsIsRefused);
    uht::test::Run("a device with more to do", ADeviceWithMoreToDoIsRefused);
}
