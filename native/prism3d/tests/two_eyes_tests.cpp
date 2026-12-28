// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The device in a game and a renderer made here, which hold it and ask it as Prism3D does, and draw on Windows' software
// renderer: put in and taken out by the game's own Resize, one frame's pictures shown with that frame, and everything of the
// game's as it was afterwards.

#include <Windows.h>
#include <d3d11.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>

#include "check.h"
#include "eyes_tests.h"
#include "gpu.h"
#include "two_eyes.h"
#include "vr_blocks.h"

namespace uht::prism3d {

using Microsoft::WRL::ComPtr;
using test::Near;
using test::Px;
using test::Same;

constexpr int kWidth = 640, kHeight = 360;

struct TwoEyesRig {
    static constexpr std::uint32_t kGameDevice = 0x100, kResizeIn = 0x90, kMenus = 0x94, kResizeSlot = 0x40, kRendererDevice = 0x200, kEyes = 0x208, kContext = 0x210,
                                   kContextDevice = 0x20, kWrapSlot = 0x1C0, kD3dSlot = 0x330, kBorrowed = 0x68, kBorrowedCount = 0x70, kCurrent = 0x10, kCount = 0x40,
                                   kAcross = 0x30, kUp = 0x34, kOwnAcross = 0x38, kOwnUp = 0x3C, kPart = 0x140, kPartIsOld = 0x95, kDriving = 0x96, kWorld = 0x98, kScreens = 0xA0, kHeld = 0x146, kHoldSlot = 0xC8, kLetSlot = 0xD0;

    // Objects of the game's: a virtual table each, and fields at the offsets above.
    struct Object {
        alignas(8) std::array<std::uint8_t, 0x400> bytes{};
        std::array<const void*, 0x80> table{};
        Object() { At<const void*>(0) = table.data(); }
        template <class T>
        T& At(std::size_t at) {
            return *reinterpret_cast<T*>(bytes.data() + at);
        }
        void Does(std::size_t slot, const void* function) { table[slot / 8] = function; }
        std::uintptr_t Address() { return reinterpret_cast<std::uintptr_t>(bytes.data()); }
    };

    static inline TwoEyesRig* now = nullptr;

    test::Gpu gpu;
    Object game, renderer, context, cameras;
    std::array<Object, 2> camera;
    std::array<std::uintptr_t, 3> globals{};
    std::uintptr_t device = 0;
    std::array<std::uint32_t, 2> uiSize{1440, 900}, panel{};  // what the UI is made for, and what its panel was
    const char* drawsWith = "dx11";
    std::map<std::uint16_t, std::pair<ID3D11Texture2D*, int>> images;  // what is held of each
    std::uint16_t nextImage = 7;
    int resized = 0, settled = 0;
    float larger = 1;  // the config's size of an eye
    static constexpr std::array<float, 4> kWindow{0, kWidth, kHeight, 0};
    std::array<float, 4> part{};  // of its picture, that the last frame's world is drawn on
    std::filesystem::path folder;
    std::unique_ptr<TwoEyes> eyes;
    ComPtr<ID3D11Texture2D> screen;

    explicit TwoEyesRig(const char* settings = "Enabled=true\n") {
        now = this;
        folder = std::filesystem::temp_directory_path() / ("uht-prism3d-eyes-" + std::to_string(GetCurrentProcessId()));
        std::filesystem::create_directories(folder);
        Say(settings);
        eyes = std::make_unique<TwoEyes>((folder / "stereo.settings").wstring());
        globals = {game.Address(), renderer.Address(), cameras.Address()};
        game.Does(kResizeSlot, reinterpret_cast<const void*>(&Resize));
        game.At<bool>(kDriving) = true;
        game.At<std::uintptr_t>(kWorld) = 1;
        game.At<bool>(kMenus) = game.At<bool>(kPartIsOld) = true;
        renderer.Does(0x8, reinterpret_cast<const void*>(&Name));
        renderer.Does(kWrapSlot, reinterpret_cast<const void*>(&Wrap));
        renderer.Does(kD3dSlot, reinterpret_cast<const void*>(&Device));
        renderer.At<std::uintptr_t>(kContext) = context.Address();
        for (Object& c : camera) {
            c.At<float>(kOwnAcross) = 80, c.At<float>(kOwnUp) = 50;
            c.Does(kHoldSlot, reinterpret_cast<const void*>(&Hold));
            c.Does(kLetSlot, reinterpret_cast<const void*>(&Let));
        }
        cameras.At<std::size_t>(kCount) = camera.size();
        cameras.At<int>(kCurrent) = 1;
        screen = gpu.Texture(test::Image(kWidth, kHeight, Px{9, 9, 9}));

        Engine& e = eyes->engine_;
        e.game = reinterpret_cast<std::uintptr_t>(&globals[0]), e.renderer = reinterpret_cast<std::uintptr_t>(&globals[1]);
        e.cameras = reinterpret_cast<std::uintptr_t>(&globals[2]), e.device = reinterpret_cast<std::uintptr_t>(&device);
        e.gameDevice = kGameDevice, e.menus = kMenus, e.resizeIn = kResizeIn, e.resizeSlot = kResizeSlot;
        e.driving = kDriving, e.world = kWorld, e.screens = kScreens, e.part = kPart, e.partIsOld = kPartIsOld;
        e.uiWidth = reinterpret_cast<std::uintptr_t>(&uiSize[0]), e.uiHeight = reinterpret_cast<std::uintptr_t>(&uiSize[1]);
        TwoEyes::adviser_ = &Adviser;
        e.rendererDevice = kRendererDevice, e.eyes = kEyes, e.context = kContext, e.contextDevice = kContextDevice;
        e.wrapSlot = kWrapSlot, e.d3dSlot = kD3dSlot;
        e.current = kCurrent, e.borrowed = kBorrowed, e.borrowedCount = kBorrowedCount, e.count = kCount, e.cameraAt = reinterpret_cast<std::uintptr_t>(&CameraAt);
        e.settle = reinterpret_cast<std::uintptr_t>(&Settle);
        e.across = kAcross, e.up = kUp, e.ownAcross = kOwnAcross, e.ownUp = kOwnUp, e.held = kHeld, e.holdSlot = kHoldSlot, e.letSlot = kLetSlot;
        e.assign = reinterpret_cast<std::uintptr_t>(&Assign), e.variable = reinterpret_cast<std::uintptr_t>(&Variable);
        // As after the first Present behind the overlay.
        eyes->found_ = eyes->started_ = true;
        eyes->screen_ = static_cast<std::uint64_t>(kWidth) << 32 | kHeight;
    }
    ~TwoEyesRig() {
        eyes->swaps_.RestoreAll();
        eyes.reset();
        std::filesystem::remove(folder / "stereo.settings");
        std::filesystem::remove(folder);
        now = nullptr;
    }

    void Say(const std::string& settings) const { std::ofstream(folder / "stereo.settings", std::ios::binary) << "[Stereo]\n" << settings; }
    // What the watching thread does, a while after the settings changed.
    void Look() {
        Sleep(300);
        eyes->Look();
    }

    void Refuse() { eyes->Refuse("a test"); }
    void PutIn() { eyes->PutIn(game.Address()); }
    void Ready() { eyes->Ready(); }

    static const char* Name(void*) { return now->drawsWith; }
    static ID3D11Device* Device(void*) { return now->gpu.device.Get(); }
    static std::uint16_t* Wrap(void*, std::uint16_t* out, const std::uint8_t* image, int usage, ID3D11Texture2D* picture) {
        D3D11_TEXTURE2D_DESC desc;
        picture->GetDesc(&desc);
        std::uint32_t size[2];
        std::memcpy(size, image + 8, sizeof(size));
        CHECK(size[0] == desc.Width && size[1] == desc.Height && image[0] == desc.Format && image[1] == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB && usage == 0x203);
        picture->AddRef();
        now->images[*out = now->nextImage++] = {picture, 0};
        return out;
    }
    static void Assign(std::uint16_t* image, std::uint16_t next) {
        if (*image == next) return;
        if (next != 0x3FFF) ++now->images.at(next & 0x3FFF).second;
        if (*image != 0x3FFF) {
            auto& had = now->images.at(*image & 0x3FFF);
            if (--had.second == 0) {
                had.first->Release();
                now->images.erase(*image & 0x3FFF);
            }
        }
        *image = next;
    }
    static float Variable(const void*) { return 40; }
    static Object* CameraAt(void*, int i) { return &now->camera[static_cast<std::size_t>(i)]; }
    // The drawing thread's last frame still asks the device for what it was begun with.
    static void Settle(void* renderer) {
        CHECK(renderer == now->renderer.bytes.data() && now->Held() == reinterpret_cast<EyeDevice*>(now->device));
        ++now->settled;
    }
    // The game's layout for a headset, or the one for a screen.
    static std::uintptr_t __fastcall Adviser(void*) { return now->renderer.At<int>(kEyes) == 1; }
    static bool LaidOutForAHeadset() { return TwoEyes::OnAdviser(nullptr) != 0; }
    static void Hold(Object* c, EyeDevice* d, int) { c->At<bool>(kHeld) = true, c->At<float>(kAcross) = d->Across(), c->At<float>(kUp) = d->Up(); }
    static void Let(Object* c) { c->At<bool>(kHeld) = false, c->At<float>(kAcross) = c->At<float>(kUp) = 0; }

    EyeDevice* Held() { return game.At<EyeDevice*>(kGameDevice); }

    static std::uintptr_t Resize(void*) {
        ++now->resized;
        if (EyeDevice* const d = now->Held()) {
            d->LetPicturesGo();
            now->panel = now->uiSize;
            Size size;
            d->EyeSize(&size);
            for (std::uint32_t* const side : {&size.width, &size.height}) *side = (static_cast<std::uint32_t>(static_cast<float>(*side) * now->larger) + 7) & ~7u;
            d->SetSize(&size);
            CHECK(d->MakePictures());
        }
        return 1;
    }

    struct Seen {
        std::array<Edge, 2> edges{};
        std::array<float, 2> aside{};
        std::array<float, 3> right{};
        Edge ui{};
        std::optional<Inputs> head;
    };

    void Paint(std::uint16_t image, Px colour) {
        const CD3D11_RENDER_TARGET_VIEW_DESC as(D3D11_RTV_DIMENSION_TEXTURE2D, DXGI_FORMAT_R8G8B8A8_UNORM);
        ComPtr<ID3D11RenderTargetView> view;
        CHECK(SUCCEEDED(gpu.device->CreateRenderTargetView(images.at(image & 0x3FFF).first, &as, &view)));
        const float to[4] = {colour.r / 255.0f, colour.g / 255.0f, colour.b / 255.0f, colour.a / 255.0f};
        gpu.context->ClearRenderTargetView(view.Get(), to);
    }

    // The game thread's part of a frame, which answers what is drawn once the drawing thread takes it up.
    std::function<void()> Build(bool world, Px left, Px right, Px ui, Seen& seen) {
        if (int& in = game.At<int>(kResizeIn); in && --in == 0) reinterpret_cast<std::uintptr_t (*)(void*)>(const_cast<void*>(game.table[kResizeSlot / 8]))(&game);
        if (std::exchange(game.At<bool>(kPartIsOld), false)) game.At<std::array<float, 4>>(kPart) = kWindow;
        part = game.At<std::array<float, 4>>(kPart);
        seen = {};
        seen.head = eyes->Head();
        EyeDevice* const d = Held();
        if (!d) return [] {};
        d->Begin();
        part = game.At<std::array<float, 4>>(kPart);
        std::array<std::uint16_t, 3> to{};
        if (world) {
            for (int eye = 1; eye < 3; ++eye) {
                const std::size_t i = static_cast<std::size_t>(eye) - 1;
                seen.edges[i] = {d->EdgeLeft(eye), d->EdgeRight(eye), d->EdgeUp(eye), d->EdgeDown(eye)};
                float aside[3];
                seen.aside[i] = d->Aside(aside, eye)[0];
                if (i) std::ranges::copy(aside, seen.right.begin());
                d->Picture(&to[i], eye);
            }
            CHECK(d->UiMode() == 1);
            d->Picture(&to[2], 1);
            seen.ui = {d->EdgeLeft(1), d->EdgeRight(1), d->EdgeUp(1), d->EdgeDown(1)};
            float aside[3];
            CHECK(d->Aside(aside, 1)[0] == 0);
            // The second eye's panel is out of sight.
            CHECK(d->Aside(aside, 2)[0] > 100);
        }
        return [=, this] {
            d->Drawn();
            if (!world) return;
            Paint(to[0], left), Paint(to[1], right);
            if (ui.a) Paint(to[2], ui);
        };
    }

    void Show() {
        eyes->Present(gpu.device.Get(), gpu.context.Get(), screen.Get(), {});
        if (const std::string why = eyes->presenter_.Failure(); !why.empty()) throw std::runtime_error(why);
    }
    Seen Frame(bool world, Px left, Px right, Px ui = {0, 0, 0, 0}) {
        Seen seen;
        Build(world, left, right, ui, seen)();
        gpu.context->UpdateSubresource(screen.Get(), 0, nullptr, test::Image(kWidth, kHeight, Px{9, 9, 9}).px.data(), kWidth * 4, 0);
        Show();
        return seen;
    }
    std::array<Px, 2> Halves() {
        const test::Image image = gpu.Read(screen.Get());
        return {image.At(kWidth / 4, kHeight / 2), image.At(kWidth * 3 / 4, kHeight / 2)};
    }
    bool Untouched() {
        return !Held() && !device && !renderer.At<void*>(kRendererDevice) && !context.At<void*>(kContextDevice) && !renderer.At<int>(kEyes) && game.At<bool>(kMenus) &&
               images.empty() && uiSize == std::array<std::uint32_t, 2>{1440, 900} && !camera[0].At<bool>(kHeld) && !camera[1].At<bool>(kHeld);
    }
    bool Hooked() const { return game.table[kResizeSlot / 8] != reinterpret_cast<const void*>(&Resize); }
};

namespace {

constexpr Px kRed{200, 20, 20}, kGreen{20, 200, 20}, kBlue{20, 20, 200}, kWhite{220, 220, 220}, kNothing{0, 0, 0, 0};

void NothingOfTheGameIsTouchedUntilItIsWanted() {
    TwoEyesRig rig("Enabled=false\n");
    rig.Look();
    rig.Frame(true, kRed, kGreen);
    CHECK(rig.Untouched() && !rig.Hooked() && rig.resized == 0 && !rig.game.At<int>(TwoEyesRig::kResizeIn));
}

void BothEyesAreShownAndTheGameIsAsItWasAfterwards() {
    TwoEyesRig rig;
    for (int round = 0; round < 3; ++round) {
        rig.Say("Enabled=true\n");
        rig.Look();
        CHECK(!rig.Held() && rig.Hooked());
        for (int i = 0; i < 3; ++i) rig.Frame(true, kRed, kGreen);
        CHECK(rig.Held() == rig.eyes.get() && rig.device && rig.renderer.At<int>(TwoEyesRig::kEyes) == 1 && !rig.game.At<bool>(TwoEyesRig::kMenus));
        CHECK((rig.panel == std::array<std::uint32_t, 2>{1600, 900} && rig.uiSize == std::array<std::uint32_t, 2>{1440, 900}));
        CHECK(rig.images.size() == 3 && rig.part == TwoEyesRig::kWindow);
        const int settled = rig.settled;
        CHECK(!TwoEyesRig::LaidOutForAHeadset() && rig.renderer.At<int>(TwoEyesRig::kEyes) == 1 && rig.settled == settled + 1);
        const auto halves = rig.Halves();
        CHECK(Same(halves[0], kRed) && Same(halves[1], kGreen));

        rig.Say("Enabled=false\n");
        rig.Look();
        const auto seen = rig.Frame(true, kBlue, kBlue);
        CHECK(rig.Untouched() && !seen.head);
        CHECK(Same(rig.Halves()[0], Px{9, 9, 9}));
        rig.Look();
        CHECK(!rig.Hooked());
    }
    CHECK(rig.resized == 6 && rig.settled == 9);
    CHECK(rig.gpu.Complaints() == 0);
}

void TheWorldFillsAnEyeOfAnotherSizeThanTheWindow() {
    TwoEyesRig rig;
    rig.larger = 1.01f;
    rig.Look();
    for (int i = 0; i < 3; ++i) rig.Frame(true, kRed, kGreen);
    CHECK((rig.part == std::array<float, 4>{0, 648, 368, 0}));
    CHECK(Same(rig.Halves()[0], kRed) && Same(rig.Halves()[1], kGreen));
    rig.Say("Enabled=false\n");
    rig.Look();
    for (int i = 0; i < 2; ++i) rig.Frame(true, kRed, kGreen);
    CHECK(rig.part == TwoEyesRig::kWindow);
}

void ARefusalTakesTheDeviceOut() {
    TwoEyesRig rig;
    rig.Look();
    for (int i = 0; i < 3; ++i) rig.Frame(true, kRed, kGreen);
    CHECK(rig.Held());
    rig.Refuse();
    rig.Look();
    // Shown by hand, as Show takes a refusal for a fault.
    TwoEyesRig::Seen seen;
    rig.Build(true, kBlue, kBlue, kNothing, seen)();
    CHECK(rig.Untouched());
    rig.Look();
    CHECK(!rig.Hooked());

    // The game was in its Resize as 3D was refused, and puts the device in behind that.
    rig.PutIn();
    CHECK(rig.Held());
    rig.Look();
    rig.Build(true, kBlue, kBlue, kNothing, seen)();
    CHECK(rig.Untouched());
}

void AClosingGameIsNotAsked() {
    TwoEyesRig rig;
    rig.Ready();
    rig.globals[0] = 0;
    rig.Look();
    CHECK(!rig.Hooked() && !rig.game.At<int>(TwoEyesRig::kResizeIn));
}

void TheEyesLookFromEitherSideOfTheGamesOwn() {
    TwoEyesRig rig;
    rig.Look();
    for (int i = 0; i < 2; ++i) rig.Frame(true, kRed, kGreen);
    auto seen = rig.Frame(true, kRed, kGreen);
    CHECK(seen.aside[0] < 0 && Near(seen.aside[0], -seen.aside[1]));
    // Two percent of the width at the horizon and the screen a metre away.
    CHECK(Near(seen.aside[1] - seen.aside[0], 2 * 0.02 * std::tan(40 / kDegrees), 1e-5));
    CHECK(Near(seen.edges[0].left, 40) && Near(seen.edges[1].right, 40) && Near(seen.edges[0].up, 25) && Near(seen.edges[1].down, 25));
    CHECK(Near(seen.ui.left, 20, 1e-3) && Near(std::tan(seen.ui.up / kDegrees) / std::tan(seen.ui.left / kDegrees), static_cast<double>(kHeight) / kWidth, 1e-4));

    // One made while the device is there takes its field of view, and is to have the game's.
    TwoEyesRig::Hold(&rig.camera[1], rig.Held(), 0);
    rig.Frame(true, kRed, kGreen);
    CHECK(!rig.camera[1].At<bool>(TwoEyesRig::kHeld) && !rig.camera[1].At<float>(TwoEyesRig::kAcross));
    // The game's own zoom.
    rig.camera[1].At<float>(TwoEyesRig::kOwnAcross) = 60, rig.camera[1].At<float>(TwoEyesRig::kOwnUp) = 36;
    seen = rig.Frame(true, kRed, kGreen);
    CHECK(Near(seen.edges[0].left, 30) && Near(seen.edges[1].up, 18));
}

void AFrameIsShownWithItsOwnPicturesAndAMenuFlat() {
    TwoEyesRig rig;
    rig.Look();
    for (int i = 0; i < 3; ++i) rig.Frame(true, kRed, kGreen);
    // The game is a frame ahead of the drawing: a menu is built while a world is still to be shown.
    TwoEyesRig::Seen seen;
    const auto world = rig.Build(true, kGreen, kRed, kNothing, seen);
    const auto menu = rig.Build(false, kNothing, kNothing, kNothing, seen);
    world();
    rig.Show();
    CHECK(Same(rig.Halves()[0], kGreen) && Same(rig.Halves()[1], kRed));
    menu();
    rig.gpu.context->UpdateSubresource(rig.screen.Get(), 0, nullptr, test::Image(kWidth, kHeight, kWhite).px.data(), kWidth * 4, 0);
    rig.Show();
    CHECK(Same(rig.Halves()[0], kWhite) && Same(rig.Halves()[1], kWhite));
}

// A menu that opened before 3D was on is not laid on the panel of the cab, as the engine would.
void SwitchedOnInAMenuTheMenuIsFlat() {
    for (const bool world : {true, false}) {
        TwoEyesRig rig;
        rig.game.At<std::uintptr_t>(TwoEyesRig::kWorld) = world;
        rig.game.At<int>(TwoEyesRig::kScreens) = world;
        rig.Look();
        for (int i = 0; i < 2; ++i) rig.Frame(false, kNothing, kNothing);
        CHECK(rig.Held() && !rig.game.At<bool>(TwoEyesRig::kDriving));
    }
    TwoEyesRig cab;
    cab.Look();
    for (int i = 0; i < 2; ++i) cab.Frame(true, kRed, kGreen);
    CHECK(cab.Held() && cab.game.At<bool>(TwoEyesRig::kDriving));
}

void TheUiIsOverBothEyesAndGoneFromTheNextFrame() {
    TwoEyesRig rig;
    rig.Look();
    for (int i = 0; i < 2; ++i) rig.Frame(true, kRed, kGreen);
    rig.Frame(true, kRed, kGreen, {220, 220, 220, 255});
    CHECK(Same(rig.Halves()[0], kWhite, 2) && Same(rig.Halves()[1], kWhite, 2));
    rig.Frame(true, kRed, kGreen);
    CHECK(Same(rig.Halves()[0], kRed) && Same(rig.Halves()[1], kGreen));
}

void InAHeadsetTheEyesAreItsOwn() {
    test::App app(GetCurrentProcessId());
    std::array<float, 33> numbers{};
    const auto pose = [&](std::size_t at, float x) { numbers[at] = x, numbers[at + 6] = 1; };
    pose(0, 0.1f);
    numbers[4] = std::sin(15 / kDegrees), numbers[6] = std::cos(15 / kDegrees);  // 30 degrees to the left
    pose(7, -0.032f), pose(18, 0.032f);
    numbers[19] = 0.002f, numbers[20] = -0.01f;
    const std::array<float, 4> left{-0.9f, 0.7f, 0.8f, -0.85f}, right{-0.7f, 0.9f, 0.8f, -0.85f};
    std::ranges::copy(left, numbers.begin() + 14);
    std::ranges::copy(right, numbers.begin() + 25);
    numbers[32] = 1;
    app.Write(1, 5, numbers, 512, 544);

    TwoEyesRig rig("Headset=true\n");
    rig.Look();
    // It goes in as 3D does, finds the headset, and has its pictures made anew for that.
    for (std::uint64_t id = 6; id < 10; ++id) app.Write(1, id, numbers, 512, 544), rig.Frame(true, kRed, kGreen);
    const auto seen = rig.Frame(true, kRed, kGreen);
    CHECK(rig.resized == 2);
    Size size;
    CHECK(rig.Held()->EyeSize(&size)->width == 512 && size.height == 544);
    CHECK((rig.part == std::array<float, 4>{0, 512, 544, 0}));
    CHECK(rig.Held()->UiSize(&size)->width == kWidth && size.height == kHeight);
    CHECK(Near(seen.aside[0], -0.032) && Near(seen.aside[1], 0.032) && Near(seen.right[1], 0.002) && Near(seen.right[2], -0.01));
    CHECK(Near(seen.edges[0].left, 0.9 * kDegrees, 1e-3) && Near(seen.edges[1].left, 0.7 * kDegrees, 1e-3));
    CHECK(seen.head && Near(seen.head->axes[0], 30.0 / 180, 1e-5) && Near(seen.head->axes[3], 0.1));
    CHECK(rig.camera[0].At<bool>(TwoEyesRig::kHeld) && rig.camera[1].At<float>(TwoEyesRig::kAcross) > 2 * 0.9 * kDegrees);

    // What the headset has been given last is a frame of the world, with its own left and right.
    const test::Shown block;
    for (int i = 0; i < 200 && test::U64(block.at, 48) < 9; ++i) Sleep(5);
    CHECK(test::U64(block.at, 48) >= 9);
    ComPtr<ID3D11Texture2D> given;
    CHECK(SUCCEEDED(rig.gpu.device->OpenSharedResource(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(test::U64(block.at, 24))), IID_PPV_ARGS(&given))));
    const test::Image both = rig.gpu.Read(given.Get());
    CHECK(both.w == 1024 && both.h == 544 && Same(both.At(256, 272), kRed) && Same(both.At(768, 272), kGreen));

    rig.Say("Enabled=false\n");
    rig.Look();
    rig.Frame(true, kRed, kGreen);
    CHECK(rig.Untouched());
    rig.Frame(true, kRed, kGreen);
    CHECK(rig.part == TwoEyesRig::kWindow);
    app.Write(0, 0, numbers, 512, 544);
}

// A lens turned out: each point of its picture is what the wider one, drawn straight ahead, has in that direction.
void ATurnedLensIsTakenOutOfAWiderPicture() {
    test::Gpu gpu;
    vr::Eye eye;
    const float out = -10 / kDegrees;  // the right eye's, to the right
    eye.fromHead = {{0.032f, 0, 0}, {0, std::sin(out / 2), 0, std::cos(out / 2)}};
    eye.fov = {-0.7f, 0.9f, 0.8f, -0.85f};
    CHECK(IsTurned(eye.fromHead) && !IsTurned({{}, {0, 0, 0, 1}}));
    const TurnedLens lens = LensOf(eye);
    CHECK(Near(std::atan(lens.drawn.right), 0.9 + 10 / kDegrees, 1e-3) && lens.drawn.up > lens.shown.up && lens.drawn.down < lens.shown.down);

    // A lens so far out that a corner of it is behind the head.
    vr::Eye wide = eye;
    wide.fromHead = {{0.032f, 0, 0}, {0, std::sin(-35 / kDegrees), 0, std::cos(-35 / kDegrees)}};
    const TurnedLens behind = LensOf(wide);
    CHECK(behind.drawn.right > behind.drawn.left && behind.drawn.right < 20 && behind.drawn.up > behind.drawn.down && behind.drawn.up < 20);

    // A white bar straight ahead of the head, on red to its left and blue to its right.
    test::Image drawn(400, 400, kRed);
    const auto column = [&](double tangent) { return static_cast<int>((tangent - lens.drawn.left) / (lens.drawn.right - lens.drawn.left) * drawn.w); };
    drawn.Fill(column(0.03), 0, drawn.w, drawn.h, kBlue);
    drawn.Fill(column(-0.03), 0, column(0.03), drawn.h, kWhite);
    const auto typeless = [&](const test::Image& i) {
        const CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_R8G8B8A8_TYPELESS, static_cast<UINT>(i.w), static_cast<UINT>(i.h), 1, 1, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
        const D3D11_SUBRESOURCE_DATA data{i.px.data(), static_cast<UINT>(i.w) * 4, 0};
        ComPtr<ID3D11Texture2D> t;
        CHECK(SUCCEEDED(gpu.device->CreateTexture2D(&desc, &data, &t)));
        return t;
    };
    const auto to = typeless(test::Image(600, 300, kGreen));
    LensPass(gpu.device.Get()).Draw(gpu.context.Get(), typeless(drawn).Get(), lens, to.Get(), CD3D11_VIEWPORT(300.0f, 0.0f, 300.0f, 300.0f));
    const auto read = gpu.Texture(test::Image(600, 300));
    gpu.context->CopyResource(read.Get(), to.Get());
    const test::Image seen = gpu.Read(read.Get());
    // Straight ahead is 10 degrees to the left of where the lens looks.
    const int bar = 300 + static_cast<int>((std::tan(-10 / kDegrees) - lens.shown.left) / (lens.shown.right - lens.shown.left) * 300);
    for (const int y : {5, 150, 294}) CHECK(Same(seen.At(bar, y), kWhite, 3) && Same(seen.At(bar - 15, y), kRed, 3) && Same(seen.At(bar + 15, y), kBlue, 3));
    CHECK(Same(seen.At(299, 150), kGreen) && Same(seen.At(301, 298), kRed, 3) && Same(seen.At(598, 1), kBlue, 3));
    CHECK(gpu.Complaints() == 0);
}

void OnlyTheGameItWasSeenInHasIt() {
    CHECK(HeldBack(L"amtrucks") && HeldBack(L"AMTRUCKS") && !HeldBack(L"eurotrucks2"));
}

void AGameThatCannotIsLeftAlone() {
    {
        TwoEyesRig rig;
        rig.drawsWith = "dx12";
        rig.Look();
        rig.Look();
        CHECK(rig.Untouched() && !rig.Hooked());
    }
    TwoEyesRig own;
    own.device = own.game.Address();
    own.Look();
    own.Look();
    CHECK(!own.Hooked() && own.device == own.game.Address());
}

}  // namespace
}  // namespace uht::prism3d

void RunTwoEyesTests() {
    using namespace uht::prism3d;
    cameraunlock::hooks::InitializeHooksOrThrow();
    uht::test::Run("nothing until it is wanted", NothingOfTheGameIsTouchedUntilItIsWanted);
    uht::test::Run("on and off", BothEyesAreShownAndTheGameIsAsItWasAfterwards);
    uht::test::Run("an eye of another size", TheWorldFillsAnEyeOfAnotherSizeThanTheWindow);
    uht::test::Run("a refusal while in", ARefusalTakesTheDeviceOut);
    uht::test::Run("a game that closes", AClosingGameIsNotAsked);
    uht::test::Run("either side", TheEyesLookFromEitherSideOfTheGamesOwn);
    uht::test::Run("a frame's own pictures", AFrameIsShownWithItsOwnPicturesAndAMenuFlat);
    uht::test::Run("on in a menu", SwitchedOnInAMenuTheMenuIsFlat);
    uht::test::Run("the UI", TheUiIsOverBothEyesAndGoneFromTheNextFrame);
    uht::test::Run("a headset", InAHeadsetTheEyesAreItsOwn);
    uht::test::Run("a turned lens", ATurnedLensIsTakenOutOfAWiderPicture);
    uht::test::Run("a game not seen in it", OnlyTheGameItWasSeenInHasIt);
    uht::test::Run("a game that cannot", AGameThatCannotIsLeftAlone);
}
