// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "eyes.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <exception>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <utility>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_marker_overlay.h"
#include "d3d9_reset.h"
#include "feature_log.h"
#include "method.h"
#include "stereo/d3d9_check.h"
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
// Where IDirect3DDevice9 and IDirect3DSwapChain9 have their Present.
constexpr std::size_t kDevicePresent = 17, kChainPresent = 3;
// crates/headstart-core/src/status_reasons.toml has it.
constexpr const char* kOthersServer = "the game is on a server that is not its own";

using Paint = std::uintptr_t(__fastcall*)(UHT_THIS_TYPES, int);
Paint g_paint = nullptr;
Eyes* g_eyes = nullptr;

#ifdef UHT_DEV_INPUT
HMODULE Self() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&Self), &self);
    return self;
}

// How much of the headset's size an eye is drawn at, for a run that measures: HeadStartEyePart.txt beside the DLL. 0 is the
// window's size.
double EyePart() {
    static std::uint64_t asked = 0;
    static double part = 1;
    const std::uint64_t now = GetTickCount64();
    if (now - asked < 1000) return part;
    asked = now;
    wchar_t dll[MAX_PATH];
    if (!GetModuleFileNameW(Self(), dll, MAX_PATH)) return part;
    std::ifstream file(std::filesystem::path(dll).parent_path() / L"HeadStartEyePart.txt");
    if (double read = 1; file >> read) part = read;
    return part;
}
#endif

Va Slot(const void* object, int slot) { return (*static_cast<const Va* const*>(object))[slot]; }

void* Answer(void* object, int slot) {
    return reinterpret_cast<void*(__fastcall*)(UHT_THIS_TYPES)>(static_cast<std::uintptr_t>(Slot(object, slot)))(UHT_ON(object));
}

}  // namespace

Eyes::Eyes(const EyesFound& found, double screenUnits, const std::string& notDeep, const std::string& notInside, TwoEyes& frames, std::wstring settingsFile)
    : found_(found),
      screenUnits_(screenUnits),
      notDeep_(notDeep),
      frames_(frames),
      presenter_(std::move(settingsFile), {false, false}, &view::PresentOurOwn),
      hooks_([this] { return Wanted(); }, [this] { return ServerOf(found_.connection); },
             [this](bool held) {
                 if (refused_) return;
                 if (held) feature::Off("stereo", kOthersServer);
                 else if (notDeep_.empty()) feature::On("stereo");
                 else feature::Off("stereo", notDeep_);
             }) {
    if (g_eyes) throw std::logic_error("a second Eyes");
    headset_.Share9();
    if (!notInside.empty()) headset_.CannotBe(notInside);
    g_eyes = this;
    hooks_.Add({found.vguiPaint, reinterpret_cast<void*>(&OnPaint), reinterpret_cast<void**>(&g_paint), "the engine's vgui Paint",
                [this](const std::string& why) { Refuse(why); }});
    if (found.lists)
        hooks_.Add(WorldListsHook(frames, *found.lists, [this](const std::string& why) { headset_.CannotBe(kPartsMissing + why); }));
    if (found.blur)
        hooks_.Add(NoBlurHook(frames, found.blur, [](const std::string& why) { log::Line("3d: the game's motion blur stays on where it is, for the left eye alone: %s", why.c_str()); }));
    if (found.edges.bind)
        hooks_.Add(SharpEdgesHook(frames, found.edges, [](const std::string& why) { log::Line("vr: %s%s", kEdgesBlurred, why.c_str()); }));
    if (found.drawnThisFrame.size() == 2)
        for (LateHook& hook : GlowMarkHooks({found.drawnThisFrame[0], found.drawnThisFrame[1]}, [this] { return worldSeen_; },
                                            [](const std::string& why) { log::Line("3d: %s%s", kGlowFilled, why.c_str()); }))
            hooks_.Add(std::move(hook));
    if (found.zoomPicture)
        hooks_.Add(NoZoomPictureHook(frames, found.zoomPicture, [](const std::string& why) { log::Line("vr: the game's own zoom picture is on the HUD in the headset: %s", why.c_str()); }));
}

Eyes::~Eyes() { g_eyes = nullptr; }

// A player who has 3D alone on wants nothing of a game that is not drawn in 3D.
bool Eyes::Wanted() { return !refused_ && (presenter_.VrOn() || (notDeep_.empty() && presenter_.Wanted())); }

void Eyes::Refuse(const std::string& why) {
    if (!refused_.exchange(true)) feature::Off("stereo", why);
    presenter_.Fail("3D: " + why);
    headset_.CannotBe(why);
}

bool Eyes::FrameBegins() {
    worldSeen_ = false;
    worldDrawn_ = true;
    const bool in = hooks_.Check();
    const bool up = headset_.Begin(in && presenter_.VrOn());
    if (!in || (!up && !presenter_.Wanted())) {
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

int Eyes::BeginInside(int width, int height, const std::array<vr::Mark, 2>& marks, const std::optional<std::array<vr::Glass, 2>>& glass) {
    const int slot = headset_.Draw();
    headset_.InsideAt(slot, {0, 0, width, height});
    headset_.MarkAt(slot, marks);
    if (glass) headset_.GlassAt(slot, *glass);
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
        // What came before is for the picture that is bound now. This is queued as the step is, where there is a queue.
        if (found_.queue.flush >= 0 && (step.at == Step::At::ReticleBegins || step.at == Step::At::ReticleDone))
            reinterpret_cast<void(__fastcall*)(UHT_THIS_TYPES, bool)>(static_cast<std::uintptr_t>(Slot(context, found_.queue.flush)))(UHT_ON(context), false);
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
    // One that was queued before the hooks came out, and would put those on the device in again.
    if (!device_ || !hooks_.In()) return;
    try {
        // It comes after the frame's last scene, and the frame is still the same.
        if (step.at == Step::At::ReticleBegins || step.at == Step::At::ReticleDone) return KeepReticle(step.at == Step::At::ReticleBegins);
        frame_.reset();
        if (step.at == Step::At::GlassBegins) return turns_.MagnifiedBegins(device_);
        if (step.at == Step::At::GlassDone) return KeepMagnified(step.width);
        if (step.at == Step::At::LeftBegins) return turns_.LeftBegins(device_, step.width, step.height);
        if (step.at == Step::At::LeftDone) return turns_.LeftDone(device_);
        turns_.RightDone(device_);
        frame_ = step;
    } catch (const std::exception& e) {
        if (!stereo::d3d9::Lost(device_)) Refuse(e.what());
    }
}

// The eyes are drawn all the same without it.
void Eyes::KeepMagnified(UINT size) {
    try {
        turns_.MagnifiedDone(device_, size);
    } catch (const std::exception& e) {
        if (!stereo::d3d9::Lost(device_) && !noGlass_.exchange(true)) log::Line("vr: the game's zoom magnifies nothing in the headset: %s", e.what());
    }
}

// Nor do they need this.
void Eyes::KeepReticle(bool begins) {
    try {
        if (begins) turns_.ReticleBegins(device_);
        else turns_.ReticleDone(device_);
    } catch (const std::exception& e) {
        if (!stereo::d3d9::Lost(device_) && !noReticle_.exchange(true)) log::Line("vr: the headset has a dot for the game's reticle: %s", e.what());
    }
}

bool Eyes::Reticle(bool begins) {
    if (begins && noReticle_) return false;
    Queue({.at = begins ? Step::At::ReticleBegins : Step::At::ReticleDone});
    return true;
}

void Eyes::GlassDraws() {
    glassSize_ = static_cast<UINT>(vr::GlassPixels(*headset_.Now()));
    Queue({.at = Step::At::GlassBegins});
}

void Eyes::GlassDrawn() {
    worldSeen_ = true;
    Queue({.at = Step::At::GlassDone, .width = glassSize_, .height = glassSize_});
}

void Eyes::LeftDraws() {
    const vr::View* const view = headset_.Now();
    if (!view || !view->width || !view->height) return;
    Step step;
    step.at = Step::At::LeftBegins, step.width = view->width, step.height = view->height;
#ifdef UHT_DEV_INPUT
    const double part = EyePart();
    if (part <= 0) return;
    step.width = static_cast<UINT>(std::lround(step.width * part)), step.height = static_cast<UINT>(std::lround(step.height * part));
#endif
    Queue(step);
}

void Eyes::LeftDrawn() {
    worldSeen_ = true;
    Queue({});
}

void Eyes::RightDraws(int slot, bool inside, double shape) { right_ = Step{Step::At::RightDone, inside, slot, shape}; }

void Eyes::RightDrawn() {
    worldSeen_ = false;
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
        g_eyes->frames_.Abandon();
        g_eyes->right_.reset();
        g_eyes->worldSeen_ = false;
        if (!std::exchange(g_eyes->worldDrawn_, false)) {
            g_eyes->FrameBegins();
            g_eyes->worldDrawn_ = false;
        } else if (!g_eyes->hooks_.Check()) {
            g_eyes->headset_.Begin(false);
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
    if (!hooks_.In()) {
        LetGo(device);
        return false;
    }
    let_ = false;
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

// The hooks on the device go out behind the game's own.
void Eyes::LetGo(IDirect3DDevice9* device) {
    if (std::exchange(let_, true)) return;
    frame_.reset();
    turns_.LetGo();
    headset_.Down();
    presenter_.LetGo();
    void* const* const methods = *reinterpret_cast<void***>(device);
    Microsoft::WRL::ComPtr<IDirect3DSwapChain9> chain;
    void* const chainPresent = SUCCEEDED(device->GetSwapChain(0, &chain)) ? (*reinterpret_cast<void***>(chain.Get()))[kChainPresent] : nullptr;
    hooks_.AlsoOut({methods[d3d9_reset::kResetSlot], methods[kDevicePresent], chainPresent});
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
            headset_.Show(device, pictures->hud, pictures->eyes, frame->slot, headset_.ThroughGlass(frame->slot) ? pictures->magnified : nullptr,
                          pictures->reticle);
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
    turns_.ScreenSized();
    if (!whole && !presenter_.Wanted()) turns_.LetGo();
    return (whole && !deep) || presenter_.Present(device, mark);
}

}  // namespace uht::source
