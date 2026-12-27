// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "eyes.h"

#include <Windows.h>

#include <algorithm>
#include <exception>
#include <filesystem>
#include <stdexcept>
#include <utility>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_marker_overlay.h"
#include "d3d9_reset.h"
#include "feature_log.h"
#include "method.h"
#include "paths.h"
#include "stereo/d3d9_check.h"
#include "stereo/stereo_settings.h"
#ifdef UHT_DEV_INPUT
#include "dev_frame9.h"
#endif

namespace uht::source {
namespace {

namespace log = cameraunlock::logging;

// IVGui's PaintMode_t.
constexpr int kPaintUi = 1, kPaintInGame = 2;
// How long the first Present may take before 3D says that it sees none.
constexpr std::uint64_t kMostUnpresentedMs = 20000;

using Paint = std::uintptr_t(__fastcall*)(UHT_THIS_TYPES, int);
Paint g_paint = nullptr;
Eyes* g_eyes = nullptr;

HMODULE Self() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&Self), &self);
    return self;
}

Va Slot(const void* object, int slot) { return (*static_cast<const Va* const*>(object))[slot]; }

void* Answer(void* object, int slot) {
    return reinterpret_cast<void*(__fastcall*)(UHT_THIS_TYPES)>(static_cast<std::uintptr_t>(Slot(object, slot)))(UHT_ON(object));
}

}  // namespace

Eyes::Eyes(const EyesFound& found, double screenUnits, const std::string& notDeep, const std::string& notInside, void (*between)())
    : found_(found), screenUnits_(screenUnits), notDeep_(notDeep), between_(between), presenter_(stereo::SettingsFile(paths::ForModule(Self())), {false, false}, &view::PresentOurOwn) {
    if (g_eyes) throw std::logic_error("a second Eyes");
    if (!notInside.empty()) headset_.CannotBe(notInside);
    g_eyes = this;
    cameraunlock::hooks::InstallHookOrThrow(found.vguiPaint, Paint{&OnPaint}, &g_paint, "the engine's vgui Paint");
}

void Eyes::Refuse(const std::string& why) {
    if (!std::exchange(refused_, true)) feature::Off("stereo", why);
    presenter_.Fail("3D: " + why);
    headset_.CannotBe(why);
}

bool Eyes::FrameBegins() {
    worldDrawn_ = true;
    const bool up = headset_.Begin(presenter_.VrOn());
    if (!up && !presenter_.Wanted()) {
        waitingSinceMs_ = 0;
        return false;
    }
    if (!std::exchange(started_, true)) {
        view::StartAimMarker(view::Renderer::D3D9, "Direct3D 9");
        view::ComposeD3D9Frames(&Present9);
    }
    return true;
}

bool Eyes::Ready(int width, int height) {
    const std::uint64_t screen = screen_.load();
    if (!screen) {
        const std::uint64_t now = GetTickCount64();
        if (!waitingSinceMs_) waitingSinceMs_ = now;
        if (view::AimMarkerSettled() && !view::AimMarkerDraws()) Refuse("the overlay that shows it did not install");
        else if (now - waitingSinceMs_ > kMostUnpresentedMs) Refuse("none of the game's frames is seen on its way to the screen");
        return false;
    }
    if (screen != (static_cast<std::uint64_t>(width) << 32 | static_cast<std::uint32_t>(height))) return false;
    if (std::exchange(checked_, true)) return true;
    try {
        void* const context = Context();
        void* const queue = Answer(context, found_.queue.slot);
        if (found_.context.counted) Answer(context, 1);
        log::Line("3d: the game draws %s; its picture is %d x %d", queue ? "on a thread of its own, a frame behind" : "on the thread it runs on", width, height);
    } catch (const std::exception& e) {
        Refuse(e.what());
        return false;
    }
    return true;
}

int Eyes::BeginInside(int width, int height, const std::array<vr::Mark, 2>& marks) {
    const int slot = headset_.Draw();
    headset_.InsideAt(slot, {0, 0, width, height});
    headset_.MarkAt(slot, marks);
    return slot;
}

std::optional<stereo::Plan> Eyes::BeginDeep() {
    if (!notDeep_.empty() || !presenter_.Wanted()) return std::nullopt;
    return presenter_.Begin(screenUnits_);
}

void* Eyes::Context() {
    void* const context = Answer(found_.materials, found_.context.slot);
    if (!context) throw std::runtime_error("the material system has no render context");
    if (std::ranges::find(found_.queue.contexts, *static_cast<const Va*>(context)) == found_.queue.contexts.end())
        throw std::runtime_error("the material system's render context is not of a class that was found");
    return context;
}

void Eyes::Queue(const Step& step) {
    Functor& functor = functors_[next_];
    next_ = (next_ + 1) % kFunctors;
    functor.step = step;
    try {
        void* const context = Context();
        void* const queue = Answer(context, found_.queue.slot);
        if (!queue) {
            Run(step);
        } else {
            if (found_.queue.queueVtable && *static_cast<const Va*>(queue) != found_.queue.queueVtable)
                throw std::runtime_error("the material system's queue is not the one that was found");
            const Va put = found_.queue.enqueue ? found_.queue.enqueue : Slot(queue, 0);
            reinterpret_cast<void(__fastcall*)(UHT_THIS_TYPES, void*)>(static_cast<std::uintptr_t>(put))(UHT_ON(queue), &functor);
        }
        if (found_.context.counted) Answer(context, 1);
    } catch (const std::exception& e) {
        Refuse(e.what());
    }
}

void Eyes::Functor::Call() { g_eyes->Run(step); }

void Eyes::Run(const Step& step) {
    if (!device_) return;
    try {
        frame_.reset();
        if (!step.right) return turns_.LeftDone(device_);
        turns_.RightDone(device_);
        frame_ = step;
    } catch (const std::exception& e) {
        if (!stereo::d3d9::Lost(device_)) Refuse(e.what());
    }
}

void Eyes::LeftDrawn() { Queue({}); }

void Eyes::RightDraws(int slot, bool inside, double shape) { right_ = Step{true, inside, slot, shape}; }

void Eyes::RightDrawn() {
    if (const std::optional<Step> step = std::exchange(right_, std::nullopt)) Queue(*step);
}

#ifdef _WIN64
std::uintptr_t __fastcall Eyes::OnPaint(void* self, int mode) {
#else
std::uintptr_t __fastcall Eyes::OnPaint(void* self, void* edx, int mode) {
#endif
    if (mode & kPaintInGame) g_eyes->RightDrawn();
    // A menu or a load with no world behind it is shown flat, and VR is looked for all the same.
    if (mode & kPaintUi) {
        g_eyes->between_();
        g_eyes->right_.reset();
        if (!std::exchange(g_eyes->worldDrawn_, false)) {
            g_eyes->FrameBegins();
            g_eyes->worldDrawn_ = false;
        }
    }
    return g_paint(UHT_PASS, mode);
}

bool Eyes::Present9(IDirect3DDevice9* device, const view::Mark& mark) { return g_eyes->PresentFrame(device, mark); }

void Eyes::BeforeReset(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*) {
    g_eyes->turns_.LetGo();
    g_eyes->headset_.LetGo9();
    g_eyes->frame_.reset();
}

bool Eyes::PresentFrame(IDirect3DDevice9* device, const view::Mark& mark) {
    Microsoft::WRL::ComPtr<IDirect3DSurface9> screen;
    D3DSURFACE_DESC desc;
    if (FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &screen)) || FAILED(screen->GetDesc(&desc))) return false;
    bool drawn = false;
    try {
        d3d9_reset::Listen(device, &BeforeReset);
        device_ = device;
        screen_.store(static_cast<std::uint64_t>(desc.Width) << 32 | desc.Height);
        drawn = PresentPictures(device, screen.Get(), mark);
    } catch (const std::exception& e) {
        // What a lost device refuses comes right with the reset that follows.
        if (!stereo::d3d9::Lost(device)) Refuse(e.what());
    }
#ifdef UHT_DEV_INPUT
    wchar_t dll[MAX_PATH];
    if (GetModuleFileNameW(Self(), dll, MAX_PATH)) dev::SaveFrameIfAsked(device, std::filesystem::path(dll).parent_path().wstring());
#endif
    return drawn;
}

bool Eyes::PresentPictures(IDirect3DDevice9* device, IDirect3DSurface9* screen, const view::Mark& mark) {
    // The game thread may change it meanwhile.
    const bool up = headset_.Up();
    const auto pictures = turns_.Presenting(device);
    const std::optional<Step> frame = std::exchange(frame_, std::nullopt);
    const bool whole = pictures && frame;
    const bool deep = whole && !frame->inside && !up && presenter_.Failure().empty();
    if (deep) {
        presenter_.TookAll(device, pictures->eyes, pictures->hud, frame->slot);
    } else if (whole) {
        // The window has the left eye's, and so has a frame that was still drawn the other way as the headset took over or let go.
        D3DSURFACE_DESC desc;
        stereo::d3d9::Check(screen->GetDesc(&desc), "GetDesc (the screen)");
        const LONG width = static_cast<LONG>(desc.Width), height = static_cast<LONG>(desc.Height);
        const Cut cut = CutForWindow(width, height, frame->inside ? frame->shape : static_cast<double>(width) / height);
        const RECT seen{cut.left, cut.top, cut.right, cut.bottom};
        if (up && frame->inside) {
            if (!headset_.Shows()) presenter_.LetGo();
            headset_.Show(device, pictures->hud, pictures->eyes, frame->slot);
        }
        turns_.ShowLeft(seen);
    }
    if (up) {
        if (!whole && !stereo::d3d9::Lost(device)) {
            // Both hand their pictures to HeadStart by the same name.
            if (!headset_.Shows()) presenter_.LetGo();
            headset_.Show(device, screen, nullptr, 0);
        }
        return true;
    }
    headset_.Down();
    if (!whole && !presenter_.Wanted()) turns_.LetGo();
    return (whole && !deep) || presenter_.Present(device, mark);
}

}  // namespace uht::source
