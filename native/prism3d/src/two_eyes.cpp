// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "two_eyes.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/process_memory.h>

#include "aim_marker_overlay.h"
#include "feature_log.h"
#include "truckersmp.h"

namespace uht::prism3d {
namespace {

namespace log = cameraunlock::logging;
using Microsoft::WRL::ComPtr;

constexpr DWORD kLookMs = 250;
// How long the first Present may take before the log says that none is seen.
constexpr std::uint64_t kMostUnpresentedMs = 20000;
// What sits on the screen in 3D: the windscreen, about, as the driver has it.
constexpr double kScreenMetres = 1.0;
constexpr std::size_t kMostWaiting = 4;
constexpr std::uint16_t kNoPicture = 0x3FFF;
// An image by itself, and not a texture of the engine's.
constexpr std::uint16_t kImage = 0x4000;
constexpr std::size_t kHud = 2;
// To one side of the player, where nothing of the panel is in sight.
constexpr float kAwayMetres = 1000;
constexpr float kMostLarger = 1.5f;
constexpr std::size_t kNameSlot = 0x8;

TwoEyes* g_eyes = nullptr;
using Resize = std::uintptr_t(__fastcall*)(void*);
std::atomic<Resize> g_resize{nullptr};

// The engine's description of an image that it did not make.
struct ImageOf {
    std::uint8_t format, seenAs, drawnAs, unused = 0;
    std::uint32_t type = 1, width, height, flags = 0x100081;
    std::uint32_t none[4]{};
    std::uint32_t one = 1, last = 0;
};
static_assert(sizeof(ImageOf) == 0x2C);

template <class T>
T& At(std::uintptr_t object, std::uint32_t offset) {
    return *reinterpret_cast<T*>(object + offset);
}

std::uintptr_t Object(std::uintptr_t global) { return *reinterpret_cast<const std::uintptr_t*>(global); }

template <class Fn>
Fn Method(std::uintptr_t object, std::size_t slot) {
    return reinterpret_cast<Fn>(*reinterpret_cast<const std::uintptr_t*>(*reinterpret_cast<const std::uintptr_t*>(object) + slot));
}

void Check(HRESULT result, const char* what) {
    if (FAILED(result)) {
        char text[96];
        snprintf(text, sizeof(text), "%s failed, 0x%08lX", what, static_cast<unsigned long>(result));
        throw std::runtime_error(text);
    }
}

std::optional<std::array<TurnedLens, 2>> Lenses(const vr::View& view) {
    if (!IsTurned(view.eyes[0].fromHead) && !IsTurned(view.eyes[1].fromHead)) return std::nullopt;
    return std::array{LensOf(view.eyes[0]), LensOf(view.eyes[1])};
}

}  // namespace

// The UI is drawn into a picture that takes linear light, and blended there.
TwoEyes::TwoEyes(std::wstring settingsFile) : presenter_(std::move(settingsFile), {true, false}, &view::PresentOurOwn) {
    if (g_eyes) throw std::logic_error("a second TwoEyes");
    images_.fill(kNoPicture);
    headset_.HudWrites({true, false});
    g_eyes = this;
}

TwoEyes::~TwoEyes() { g_eyes = nullptr; }

void TwoEyes::Start() {
    const HANDLE thread = CreateThread(nullptr, 0, &Watching, this, 0, nullptr);
    if (!thread) throw std::runtime_error("CreateThread failed, error " + std::to_string(GetLastError()));
    CloseHandle(thread);
}

DWORD WINAPI TwoEyes::Watching(LPVOID self) {
    TwoEyes& eyes = *static_cast<TwoEyes*>(self);
    for (;;) {
        try {
            eyes.Look();
        } catch (const std::exception& e) {
            eyes.Refuse(e.what());
        }
        Sleep(kLookMs);
    }
}

void TwoEyes::Refuse(const std::string& why) {
    refused_ = true;
    presenter_.Fail(why);
    headset_.CannotBe(why);
}

void TwoEyes::Look() {
    if (!std::exchange(found_, true)) {
        const cameraunlock::memory::LoadedModule game(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
        engine_ = FindEngine(cameraunlock::memory::ProcessMemory(), game.Map());
    }
    if (!refused_ && truckersmp::Loaded()) Refuse("TruckersMP is running in the game");
    if (!refused_ && !ready_ && !Ready()) return;
    const bool want = !refused_ && presenter_.Wanted();
    if (want && !std::exchange(started_, true)) {
        cameraunlock::hooks::InitializeHooksOrThrow();
        view::StartAimMarker(view::Renderer::D3D11, "Direct3D 11");
        view::ComposeD3D11Frames(&Compose);
        if (engine_.adviser) cameraunlock::hooks::InstallHookOrThrow(engine_.adviser, &OnAdviser, &adviser_, "the layout of the route adviser");
        else log::Line("3d: the layout of the route adviser was not found, and it may come up in the middle of the screen");
        waitingSinceMs_ = GetTickCount64();
    }
    if (want && !screen_) {
        if (view::AimMarkerSettled() && !view::AimMarkerDraws()) Refuse("the overlay that shows it did not install");
        else if (GetTickCount64() - waitingSinceMs_ > kMostUnpresentedMs && !std::exchange(saidUnpresented_, true))
            log::Line("3d: none of the game's frames is seen on its way to the screen yet, and 3D starts with the first one");
        return;
    }
    wanted_ = want;
    if (want == in_) {
        if (!want && swaps_.Count()) swaps_.RestoreAll();
        return;
    }
    const std::uintptr_t game = Object(engine_.game);
    if (!game) return;  // it is closing
    if (!swaps_.Count()) {
        void** const slot = reinterpret_cast<void**>(*reinterpret_cast<const std::uintptr_t*>(game) + engine_.resizeSlot);
        g_resize = reinterpret_cast<Resize>(*slot);
        swaps_.Swap(slot, reinterpret_cast<void*>(&OnResize), "the game's Resize");
    }
    At<volatile int>(game, engine_.resizeIn) = 1;
}

// Whether the game is far enough on to say what it draws with, which is said once.
bool TwoEyes::Ready() {
    const std::uintptr_t renderer = Object(engine_.renderer);
    if (!renderer || !Object(engine_.game)) return false;
    ready_ = true;
    if (Object(engine_.device)) {
        Refuse("the game was started for a VR headset of its own");
    } else if (const char* const name = Method<const char*(__fastcall*)(std::uintptr_t)>(renderer, kNameSlot)(renderer); std::strcmp(name, "dx11") != 0) {
        Refuse(std::string("the game draws with ") + name + ", and 3D needs Direct3D 11");
    } else {
        feature::On("stereo");
    }
    return true;
}

std::uintptr_t __fastcall TwoEyes::OnResize(void* game) {
    const std::uintptr_t at = reinterpret_cast<std::uintptr_t>(game);
    TwoEyes& eyes = *g_eyes;
    const bool out = eyes.in_ && !eyes.wanted_;
    if (out) eyes.TakeOut(at);
    else if (eyes.wanted_) eyes.PutIn(at);
    eyes.resizing_ = eyes.in_ && !out;
    const std::uintptr_t answer = g_resize.load()(game);
    eyes.resizing_ = false;
    eyes.ShapePanel(false);
    if (out) {
        // Behind the game, which has let go of what it drew by now.
        eyes.Release();
        {
            const std::lock_guard<std::mutex> hold(eyes.lock_);
            eyes.waiting_.clear();
        }
        eyes.in_ = false;
        log::Line("3d: the game draws one picture again");
    }
    return answer;
}

// The game thread. The engine has a layout of the route adviser for a headset, which it would keep after 3D is off.
std::uintptr_t __fastcall TwoEyes::OnAdviser(void* self) {
    TwoEyes& eyes = *g_eyes;
    if (!eyes.in_) return adviser_(self);
    const std::uintptr_t renderer = Object(eyes.engine_.renderer);
    reinterpret_cast<void(__fastcall*)(std::uintptr_t)>(eyes.engine_.settle)(renderer);
    int& each = At<int>(renderer, eyes.engine_.eyes);
    const int was = std::exchange(each, 0);
    const std::uintptr_t answer = adviser_(self);
    each = was;
    return answer;
}

void TwoEyes::SetDevice(std::uintptr_t game, EyeDevice* device, int eyes) {
    const std::uintptr_t renderer = Object(engine_.renderer);
    // The drawing thread may still be at the last frame, and asks the device too.
    reinterpret_cast<void(__fastcall*)(std::uintptr_t)>(engine_.settle)(renderer);
    At<EyeDevice*>(game, engine_.gameDevice) = device;
    *reinterpret_cast<EyeDevice**>(engine_.device) = device;
    At<EyeDevice*>(renderer, engine_.rendererDevice) = device;
    if (const std::uintptr_t context = At<std::uintptr_t>(renderer, engine_.context)) At<EyeDevice*>(context, engine_.contextDevice) = device;
    At<int>(renderer, engine_.eyes) = eyes;
}

void TwoEyes::PutIn(std::uintptr_t game) {
    made_ = Wished();
    Cameras();
    if (in_) return;
    eyesBefore_ = At<int>(Object(engine_.renderer), engine_.eyes);
    // The engine would lay a menu on a panel in an empty sky. It is shown flat instead.
    menusBefore_ = std::exchange(At<bool>(game, engine_.menus), false);
    if (!At<std::uintptr_t>(game, engine_.world) || At<int>(game, engine_.screens)) {
        // In a menu that opened with no headset there, which the engine would still draw for each eye.
        At<bool>(game, engine_.driving) = false;
        At<bool>(game, engine_.partIsOld) = true;
    }
    SetDevice(game, this, 1);
    in_ = true;
}

void TwoEyes::TakeOut(std::uintptr_t game) {
    SetDevice(game, nullptr, eyesBefore_);
    At<bool>(game, engine_.menus) = menusBefore_;
    HoldCameras(false);
    DrawOnAll(false);
    headset_.Begin(false);
    building_.reset();
    begun_ = false;
}

TwoEyes::Made TwoEyes::Wished() const {
    const std::uint64_t screen = screen_;
    Made made;
    made.screen = {static_cast<std::uint32_t>(screen >> 32), static_cast<std::uint32_t>(screen)};
    made.eye = made.screen;
    if (const vr::View* const view = headset_.Now(); view && view->width && view->height) {
        made.inside = true;
        made.eye = made.seen = {view->width, view->height};
        if (const auto lenses = Lenses(*view)) {
            // As fine in its middle as what is taken out of it.
            float across = 1, up = 1;
            for (const TurnedLens& l : *lenses) {
                across = std::fmax(across, (l.drawn.right - l.drawn.left) / (l.shown.right - l.shown.left));
                up = std::fmax(up, (l.drawn.up - l.drawn.down) / (l.shown.up - l.shown.down));
            }
            const auto larger = [](std::uint32_t size, float by) { return (static_cast<std::uint32_t>(static_cast<float>(size) * std::fmin(by, kMostLarger)) + 7) & ~7u; };
            made.eye = {larger(view->width, across), larger(view->height, up)};
        }
    }
    return made;
}

const char* const* TwoEyes::Name() {
    static const char* const name = "HeadStart";
    return &name;
}

Size* TwoEyes::UiSize(Size* out) {
    *out = made_.screen;
    return out;
}

Size* TwoEyes::EyeSize(Size* out) {
    ShapePanel(false);
    *out = made_.eye;
    return out;
}

std::int64_t* TwoEyes::Wait(std::int64_t* out) {
    *out = std::numeric_limits<std::int64_t>::max();
    return out;
}

Turned* TwoEyes::Placement(Turned* out) {
    *out = {0, 0, 0, 0, 1, 0, 0, 0};
    return out;
}

std::optional<Inputs> TwoEyes::Head() {
    if (!in_) return std::nullopt;
    begun_ = true;
    headset_.Begin(presenter_.VrOn());
    const vr::View* const view = headset_.Now();
    if (!view || !made_.inside) return std::nullopt;
    return ToGame(view->head);
}

// Where the frame is looked through from, and what each eye sees of it.
void TwoEyes::Cameras() {
    const vr::View* const view = made_.inside ? headset_.Now() : nullptr;
    if (view) {
        lenses_ = Lenses(*view);
        for (std::size_t eye = 0; eye < 2; ++eye) {
            edges_[eye] = EdgeOf(lenses_ ? FovOf((*lenses_)[eye].drawn) : view->eyes[eye].fov);
            std::copy_n(view->eyes[eye].fromHead.at, 3, aside_[eye].begin());
        }
        field_ = Around(edges_);
    }
    if (made_.inside) return HoldCameras(true);
    HoldCameras(false);
    const std::uintptr_t cameras = Object(engine_.cameras);
    if (!cameras) return;
    const std::size_t borrowed = At<std::size_t>(cameras, engine_.borrowedCount);
    const std::uintptr_t camera = borrowed ? At<const std::uintptr_t*>(cameras, engine_.borrowed)[borrowed - 1]
                                           : reinterpret_cast<std::uintptr_t(__fastcall*)(std::uintptr_t, int)>(engine_.cameraAt)(cameras, At<int>(cameras, engine_.current));
    if (!camera) return;
    const std::array<float, 2> field{At<float>(camera, engine_.ownAcross), At<float>(camera, engine_.ownUp)};
    // One that was not drawn from yet has none.
    if (field[0] <= 0 || field[1] <= 0) return;
    field_ = field;
    edges_.fill(EdgeOf(field_[0], field_[1]));
}

// The game gives its cameras a headset's field of view as it makes them, and takes it back from none.
void TwoEyes::HoldCameras(bool hold) {
    const std::uintptr_t cameras = Object(engine_.cameras);
    if (!cameras) return;
    const int count = static_cast<int>(At<std::size_t>(cameras, engine_.count));
    for (int i = 0; i < count; ++i) {
        const std::uintptr_t camera = reinterpret_cast<std::uintptr_t(__fastcall*)(std::uintptr_t, int)>(engine_.cameraAt)(cameras, i);
        if (!camera) continue;
        if (hold) Method<void(__fastcall*)(std::uintptr_t, EyeDevice*, int)>(camera, engine_.holdSlot)(camera, this, 0);
        else if (At<bool>(camera, engine_.held)) Method<void(__fastcall*)(std::uintptr_t)>(camera, engine_.letSlot)(camera);
    }
}

// The game draws the world on a part of its picture that it works out from its window. An eye's picture has another size: a
// headset's own, and the window's rounded up to eights, times what the game's config makes of a headset's picture.
void TwoEyes::DrawOnAll(bool all) {
    const std::uintptr_t game = Object(engine_.game);
    if (all) At<std::array<float, 4>>(game, engine_.part) = {0, static_cast<float>(size_.width), static_cast<float>(size_.height), 0};
    else if (onAll_) At<bool>(game, engine_.partIsOld) = true;
    onAll_ = all;
}

void TwoEyes::Begin() {
    ui_ = false;
    if (!std::exchange(begun_, false)) {
        // The game reads no head tracker in some of its menus.
        Head();
        begun_ = false;
    }
    if (made_ != Wished()) At<int>(Object(engine_.game), engine_.resizeIn) = 1;
    Cameras();
    DrawOnAll(true);
    building_ = std::make_shared<Frame>();
    building_->pictures = pictures_;
    building_->inside = made_.inside;
    if (made_.inside) {
        if (headset_.Now()) {
            building_->slot = headset_.Draw();
            building_->lenses = lenses_;
        }
    } else if (const std::optional<stereo::Plan> plan = presenter_.Begin(kScreenMetres)) {
        building_->slot = plan->slot;
        const double apart = stereo::Separation(plan->depth, 1 / std::tan(field_[0] / 2 / kDegrees));
        aside_ = {{{static_cast<float>(-apart / 2)}, {static_cast<float>(apart / 2)}}};
    }
    const std::lock_guard<std::mutex> hold(lock_);
    waiting_.push_back(building_);
    if (waiting_.size() > kMostWaiting) waiting_.pop_front();
}

int TwoEyes::UiMode() {
    ui_ = true;
    return 1;
}

Edge TwoEyes::EdgeNow(int eye) const {
    if (!ui_) return edges_[eye == static_cast<int>(Eye::Right)];
    const float across = reinterpret_cast<float(__fastcall*)(std::uintptr_t)>(engine_.variable)(engine_.panel);
    return EdgeOfPanel(across, made_.screen);
}

float* TwoEyes::Aside(float* out, int eye) {
    const bool right = eye == static_cast<int>(Eye::Right);
    if (!ui_ && building_) building_->world = true;
    // The UI is wanted once, and the engine draws it for each eye.
    const std::array<float, 3> aside = !ui_ ? aside_[right] : std::array<float, 3>{right ? kAwayMetres : 0};
    std::ranges::copy(aside, out);
    return out;
}

float TwoEyes::EdgeDown(int eye) { return EdgeNow(eye).down; }

std::uint16_t* TwoEyes::Picture(std::uint16_t* out, int eye) {
    const std::uint16_t image = images_[ui_ ? kHud : eye == static_cast<int>(Eye::Right)];
    *out = image;
    return out;
}

bool TwoEyes::MakePictures() {
    try {
        const std::uintptr_t renderer = Object(engine_.renderer);
        ID3D11Device* const device = Method<ID3D11Device*(__fastcall*)(std::uintptr_t)>(renderer, engine_.d3dSlot)(renderer);
        MakePictures(device);
        log::Line("%s: the game draws each eye at %u x %u, and its window is %u x %u", made_.inside ? "vr" : "3d", size_.width, size_.height, made_.screen.width,
                  made_.screen.height);
        return true;
    } catch (const std::exception& e) {
        Refuse(e.what());
        return false;
    }
}

void TwoEyes::MakePictures(ID3D11Device* device) {
    Release();
    const auto pictures = std::make_shared<Pictures>();
    pictures->seen = made_.seen;
    const std::uintptr_t renderer = Object(engine_.renderer);
    for (std::size_t i = 0; i < images_.size(); ++i) {
        const Size size = i == kHud ? made_.screen : size_;
        ComPtr<ID3D11Texture2D>& picture = i == kHud ? pictures->hud : pictures->eyes[i];
        const CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_R8G8B8A8_TYPELESS, size.width, size.height, 1, 1, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
        // The HUD is wiped only once it has been shown.
        const std::vector<std::uint32_t> nothing(i == kHud ? std::size_t{size.width} * size.height : 0);
        const D3D11_SUBRESOURCE_DATA empty{nothing.data(), size.width * 4, 0};
        Check(device->CreateTexture2D(&desc, i == kHud ? &empty : nullptr, &picture), "CreateTexture2D (an eye)");
        ImageOf image{DXGI_FORMAT_R8G8B8A8_TYPELESS, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB};
        image.width = size.width, image.height = size.height;
        std::uint16_t made = 0xFFFF;
        // The engine's own usage of a headset's pictures.
        constexpr int kUsage = 0x203;
        using Wrap = std::uint16_t*(__fastcall*)(std::uintptr_t, std::uint16_t*, const ImageOf*, int, ID3D11Texture2D*);
        Method<Wrap>(renderer, engine_.wrapSlot)(renderer, &made, &image, kUsage, picture.Get());
        if (made == 0xFFFF) throw std::runtime_error("the engine took no picture of ours");
        reinterpret_cast<void(__fastcall*)(std::uint16_t*, std::uint16_t)>(engine_.assign)(&images_[i], made | kImage);
    }
    const CD3D11_RENDER_TARGET_VIEW_DESC view(D3D11_RTV_DIMENSION_TEXTURE2D, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    Check(device->CreateRenderTargetView(pictures->hud.Get(), &view, &pictures->hudView), "CreateRenderTargetView (the HUD)");
    pictures_ = pictures;
}

// The engine lets go of its old pictures, makes the UI's panel and asks for the size of an eye, in that order. The panel
// has the shape of the UI's own units, which is not the window's, and only while it is made are they given that.
void TwoEyes::ShapePanel(bool ours) {
    std::uint32_t& width = *reinterpret_cast<std::uint32_t*>(engine_.uiWidth);
    if (ours && !uiWidth_) {
        const double height = *reinterpret_cast<const std::uint32_t*>(engine_.uiHeight);
        uiWidth_ = std::exchange(width, static_cast<std::uint32_t>(std::lround(height * made_.screen.width / made_.screen.height)));
    } else if (!ours && uiWidth_) {
        width = std::exchange(uiWidth_, 0);
    }
}

void TwoEyes::LetPicturesGo() {
    Release();
    if (resizing_) ShapePanel(true);
}

void TwoEyes::Release() {
    for (std::uint16_t& image : images_) reinterpret_cast<void(__fastcall*)(std::uint16_t*, std::uint16_t)>(engine_.assign)(&image, kNoPicture);
    pictures_.reset();
}

void TwoEyes::Drawn() {
    const std::lock_guard<std::mutex> hold(lock_);
    if (waiting_.empty()) return;
    drawing_ = std::move(waiting_.front());
    waiting_.pop_front();
}

bool TwoEyes::Compose(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const view::Mark& mark) {
    return g_eyes->Present(device, context, screen, mark);
}

ID3D11Texture2D* TwoEyes::Together(ID3D11Device* device, ID3D11DeviceContext* context, const Frame& frame) {
    const Pictures& pictures = *frame.pictures;
    D3D11_TEXTURE2D_DESC eye, had{};
    pictures.eyes[0]->GetDesc(&eye);
    if (frame.lenses) eye.Width = pictures.seen.width, eye.Height = pictures.seen.height;
    ComPtr<ID3D11Device> of;
    if (together_) together_->GetDevice(&of);
    if (of.Get() == device) together_->GetDesc(&had);
    if (had.Width != eye.Width * 2 || had.Height != eye.Height) {
        const CD3D11_TEXTURE2D_DESC desc(eye.Format, eye.Width * 2, eye.Height, 1, 1, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
        Check(device->CreateTexture2D(&desc, nullptr, together_.ReleaseAndGetAddressOf()), "CreateTexture2D (both eyes)");
    }
    if (frame.lenses) {
        if (!lens_ || lens_->Device() != device) lens_ = std::make_unique<LensPass>(device);
        for (UINT i = 0; i < 2; ++i) {
            const CD3D11_VIEWPORT part(static_cast<float>(eye.Width * i), 0, static_cast<float>(eye.Width), static_cast<float>(eye.Height));
            lens_->Draw(context, pictures.eyes[i].Get(), (*frame.lenses)[i], together_.Get(), part);
        }
        return together_.Get();
    }
    for (UINT i = 0; i < 2; ++i) context->CopySubresourceRegion(together_.Get(), 0, eye.Width * i, 0, 0, pictures.eyes[i].Get(), 0, nullptr);
    return together_.Get();
}

bool TwoEyes::Present(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const view::Mark& mark) {
    D3D11_TEXTURE2D_DESC desc;
    screen->GetDesc(&desc);
    screen_ = static_cast<std::uint64_t>(desc.Width) << 32 | desc.Height;
    const std::shared_ptr<Frame> frame = std::exchange(drawing_, nullptr);
    if (!in_) {
        if (std::exchange(shown_, false)) {
            headset_.Down();
            presenter_.LetGo();
            together_.Reset();
            lens_.reset();
        }
        return false;
    }
    shown_ = true;
    const bool up = headset_.Up();
    bool drawn = false;
    try {
        const bool whole = frame && frame->world && frame->slot && frame->pictures;
        if (whole && frame->inside == up) {
            ID3D11Texture2D* const eyes = Together(device, context, *frame);
            if (!up) {
                presenter_.TookAll(device, context, eyes, frame->pictures->hud.Get(), *frame->slot);
            } else {
                if (!headset_.Shows()) presenter_.LetGo();
                headset_.Show(device, screen, stereo::SplitD3D11::Pictures{eyes, frame->pictures->hud.Get()}, *frame->slot);
            }
        } else if (up) {
            if (!headset_.Shows()) presenter_.LetGo();
            headset_.Show(device, screen, std::nullopt, 0);
        }
        if (!up) {
            headset_.Down();
            drawn = presenter_.Present(device, context, screen, mark);
        }
        if (frame && frame->pictures) {
            const FLOAT nothing[4]{};
            context->ClearRenderTargetView(frame->pictures->hudView.Get(), nothing);
        }
    } catch (const std::exception& e) {
        Refuse(e.what());
    }
    return drawn;
}

}  // namespace uht::prism3d
