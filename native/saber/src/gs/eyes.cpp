// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "eyes.h"

#include <Windows.h>
#include <d3d12.h>
#include <intrin.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <intrin.h>
#include <cmath>
#include <cstring>
#include <exception>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_marker_overlay.h"
#include "combine/eyes_math.h"
#include "eye_pictures.h"
#include "feature_log.h"
#include "frame_tag.h"
#include "hook.h"
#include "jitter.h"
#include "light_results.h"
#include "next_frame.h"
#include "skip.h"
#include "stereo/stereo_d3d12.h"
#include "stereo/stereo_presenter.h"
#include "vr/headset.h"

namespace uht::saber::gs::eyes {
namespace {

namespace log = cameraunlock::logging;
namespace hooks = cameraunlock::hooks;

constexpr DWORD kLookMs = 250;
constexpr int kLeft = 0, kRight = 1;
// What sits on the screen in 3D is this far off, in metres.
constexpr double kScreenAway = 5;
constexpr int kPlayersSlot = 0;
constexpr unsigned kListed = 8;  // the first view, in the game's list
constexpr int kMostViews = 64;
constexpr std::size_t kListRoom = 0x40000;
constexpr std::size_t kPlaced = 0x40;  // of a camera: its three axes and its place

using BuildFn = void(__fastcall*)(std::uint8_t* scene, std::uint8_t* list);
using SetFovFn = void(__fastcall*)(void* camera, float degrees);
using MakeViewFn = int(__fastcall*)(std::uint8_t* list, void* camera, std::uint64_t flags, int slot, float, float, const void*, const void*, std::uint16_t, std::uint16_t,
                                    std::uint16_t, std::uint8_t, std::uint32_t);
using DrawSceneFn = void(__fastcall*)(std::uint8_t* renderer, unsigned options);
using DrawViewFn = void(__fastcall*)(std::uint8_t* renderer, std::uint64_t options, int index);
using SizeCellsFn = void(__fastcall*)(std::uint8_t* cells, int width, int height);
using OwnCellsFn = void(__fastcall*)(std::uint8_t* cells);
using TakePictureFn = void*(__fastcall*)(std::uint8_t* pictures, int which, std::uint64_t options);
using GivePictureFn = void(__fastcall*)(std::uint8_t* pictures, void* picture);
using ToScreenFn = void(__fastcall*)(std::uint8_t* picture, void* view, bool);
using StepLightFn = void(__fastcall*)(void* light, void* context, void* view, float seconds);
using SimulatesFn = bool(__fastcall*)();
using BeginNextFn = void(__fastcall*)(std::uint8_t* renderer, bool wait, bool aside);
using CopiesAsideFn = bool(__fastcall*)();
using AwaitNextFn = void(__fastcall*)(void* waiter, void* ready, bool);
using MeasureShadowsFn = void(__fastcall*)(std::uint8_t* shadows, void* view, void* depth);
using ReadyLightsFn = void(__fastcall*)(std::uint8_t* shadows, int view, bool again, std::uint8_t player);
using SmoothingFn = int(__fastcall*)(const void* settings);
using ResetFn = bool(__fastcall*)(void* device, void* window, std::uint64_t);
using HudIsEarlyFn = bool(__fastcall*)(const void* settings);
using FileResultsFn = std::uint64_t(__fastcall*)(void* device);
using AddResultFn = void(__fastcall*)(std::uint8_t* table, std::uint64_t lightAndView, int count);
struct Name {
    const char* text;
    unsigned length;
};
using TellFn = void(__fastcall*)(void* commands, const Name* name, unsigned mode);
using CreateNamedFn = void*(__fastcall*)(void* all, const Name* name, std::uint64_t flags, bool, std::uint64_t);
using SequenceFn = float(__fastcall*)(unsigned frame, int down);
using OnScreenFn = bool(__fastcall*)(void* camera, const float* place, float* point);
using FromScreenFn = void(__fastcall*)(void* camera, float x, float y, float* place);

struct Eye {
    basis::Basis at{};
    std::optional<combine::eyes::Lens> lens;
};

// Set while the first of a list of views is worked out for the right eye, which leaves the small pictures out.
std::uint8_t g_noSmallPictures = 0;

class Eyes {
public:
    Eyes(const DiscoveryResult& camera, const EyesCode& code, const SightCode& sight, std::uintptr_t base, const std::wstring& settingsFile)
        : camera_(camera), code_(code), sight_(sight), base_(base), presenter_(settingsFile, {false, false}, &view::PresentOurOwn), presenter12_(presenter_), pictures_(code, base), kept_{Kept(code, base), Kept(code, base)} {
        cameras_[kLeft].resize(camera.camera_size), cameras_[kRight].resize(camera.camera_size);
        keptRight_.resize(code.hasKept - code.kept + 1);
        list_.resize(kListed + code.viewSize * kMostViews + kListRoom);
        cells_.resize(code.cellsOn - code.cellSize);
    }

    void Look();
    void Build(std::uint8_t* scene, std::uint8_t* list);
    int MakeView(const void* from, std::uint8_t* list, void* camera, std::uint64_t flags, int slot, float a, float b, const void* c, const void* d, std::uint16_t e,
                 std::uint16_t f, std::uint16_t g, std::uint8_t h, std::uint32_t i);
    void DrawScene(std::uint8_t* renderer, unsigned options);
    void DrawView(std::uint8_t* renderer, std::uint64_t options, int index);
    void InstancesDone(int eye) const;
    void ToScreen(std::uint8_t* picture, void* view, bool last);
    bool Present(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark);
    void Refuse(const std::string& why);
    std::optional<basis::Basis> HeadFrom(const basis::Basis& clean);
    int Smoothing(const void* from, const void* settings) const;
    bool Reset(void* device, void* window, std::uint64_t c);
    float Sequence(unsigned frame, int down) const;
    std::uint64_t FileResults(void* device) const;
    void* CreateNamed(const void* from, void* all, const Name* name, std::uint64_t flags, bool a, std::uint64_t b) const;
    void MeasureShadows(std::uint8_t* shadows, void* view, void* depth);
    void ReadyLights(std::uint8_t* shadows, int view, bool again, std::uint8_t player) const;
    // The camera that the HUD is to place its marks by and find what is under them: `camera`, or in VR one in `own` that sees
    // the HUD's panel as the player does.
    void* ForHud(void* camera, std::vector<std::uint8_t>& own);
    void BeginNext(std::uint8_t* renderer, bool wait, bool aside) const;
    void Follow(std::uint8_t* sight);
    // Whether this thread draws the right eye.
    bool DrawingEye() const { return drawing_ >= 0 && GetCurrentThreadId() == drawingOn_; }
    bool DrawingRight() const { return drawing_ == kRight && GetCurrentThreadId() == drawingOn_; }

    BuildFn build = nullptr;
    MakeViewFn makeView = nullptr;
    DrawSceneFn drawScene = nullptr;
    DrawViewFn drawView = nullptr;
    ToScreenFn toScreen = nullptr;
    StepLightFn stepLight = nullptr;
    SimulatesFn simulates = nullptr;
    BeginNextFn beginNext = nullptr;
    MeasureShadowsFn measureShadows = nullptr;
    ReadyLightsFn readyLights = nullptr;
    SmoothingFn smoothing = nullptr;
    ResetFn reset = nullptr;
    void(__fastcall* follow)(std::uint8_t* sight) = nullptr;
    HudIsEarlyFn hudIsEarly = nullptr;
    SequenceFn sequence = nullptr;
    FileResultsFn fileResults = nullptr;
    CreateNamedFn createNamed = nullptr;
    OnScreenFn onScreen = nullptr;
    std::array<FromScreenFn, 2> fromScreen{};

private:
    template <class T>
    T* At(unsigned rva) const { return reinterpret_cast<T*>(base_ + rva); }
    std::uint8_t* Global(unsigned rva) const { return *At<std::uint8_t*>(rva); }
    std::vector<unsigned> Hooked() const {
        std::vector<unsigned> all{code_.buildFrame, code_.makeView, code_.drawScene, code_.drawView, code_.toScreen, code_.stepLight, code_.simulates, code_.beginNext, code_.measureShadows, code_.readyLights, code_.smoothing, code_.reset, code_.hudIsEarly, code_.sequence, code_.fileResults, code_.createNamed, code_.smallPictures};
        if (sight_.toScreen) all.insert(all.end(), {sight_.toScreen, sight_.fromScreen[0], sight_.fromScreen[1], sight_.follow});
        return all;
    }

    void PutIn();
    void Stop();
    void Disable(const std::vector<unsigned>& hooked);
    void TakeOut();
    void Make();
    bool Plan(void* camera);
    void KeepCameraOf(int eye, std::uint8_t* scene);
    void Alone(const std::string& why);
    void Once(const std::string& what);
    void Second(std::uint8_t* scene, std::uint8_t* list);
    void MovedInEyesPixels(std::uint8_t* list) const;
    void* CameraOf(int eye, const void* game);
    std::uint8_t* TagIn(std::uint8_t* list, unsigned views) const { return list + views + code_.viewSize * (kMostViews - 1); }
    int Row(int eye) const;
    void DrawOn(std::pair<int, int> size, bool sized);
    void SizeTiles(std::uint8_t* renderer) const { reinterpret_cast<void(__fastcall*)(std::uint8_t*)>(base_ + code_.sizeTiles)(renderer); }
    void DrawSized(std::uint8_t* renderer, std::uint64_t options, int index);
    // Each stage that a frame of both eyes comes to is said the first time.
    enum Stage { kPlanned, kWorkedOut, kDrawnLeft, kDrawnRight, kWhole, kPresented, kShown, kMarked, kStages };
    void Reached(Stage stage, const char* what) {
        if (!reached_[stage].exchange(true)) log::Line("3d: %s, on thread %lu", what, GetCurrentThreadId());
    }
    const DiscoveryResult camera_;
    const EyesCode code_;
    const SightCode sight_;
    std::mutex followLock_;
    std::map<const void*, std::vector<std::uint8_t>> followed_;  // the cameras that the HUD's marks are given
    const std::uintptr_t base_;
    stereo::PresenterD3D11 presenter_;
    stereo::PresenterD3D12 presenter12_;
    headset::Headset headset_;
    std::atomic<bool> refused_{false}, in_{false};
    std::atomic<unsigned> run_{0};
    std::atomic<int> quiet_{0};  // how many frames were drawn since both eyes were switched off, with no right eye in any
    std::mutex planLock_;  // over what the headset is asked of on the thread that builds the frames
    bool made_ = false, hooked_ = false;

    std::mutex viewLock_;
    std::optional<vr::View> view_;  // the last that both eyes were drawn from, while they are

    // The thread that builds the frames.
    std::array<std::vector<std::uint8_t>, 2> cameras_;
    std::vector<std::uint8_t> list_;       // a list for the right eye alone
    std::vector<std::uint8_t> keptRight_;  // what the scene keeps of the last frame's, for the right eye
    std::optional<Tag> next_;
    std::array<Eye, 2> eyesOf_{};
    int right_ = -1;  // the right eye's view in the list being built
    bool second_ = false;
    bool insideBefore_ = false;
    bool building_ = false;
    Jitter jitter_;
    std::atomic<Jitter::Size> eyesSize_{};  // what the last frame's eyes were drawn at
    std::atomic<bool> sharesSun_{false};  // the second view of the last list is the right eye's
    std::atomic<DWORD> moving_{0};  // the thread, while it works out the eyes' views
    std::array<std::uint8_t, kPlaced> gameCamera_{};
    std::string alone_;  // why one eye is drawn
    std::mutex onceLock_;
    std::set<std::string> once_;

    // The thread that draws them.
    std::atomic<int> drawing_{-1};
    std::atomic<DWORD> drawingOn_{0};
    bool both_ = false;  // the frame being drawn is of both eyes
    Tag tag_;            // and what goes with it
    std::vector<std::uint8_t> cells_;  // the engine's for a view of another size, for an eye's
    EyePictures pictures_;
    std::array<Kept, 2> kept_;
    std::mutex wholeLock_;
    std::optional<Tag> whole_;  // both eyes were drawn since the last Present
    std::pair<int, int> drawnAt_{0, 0};  // the size of an eye
    bool sized_ = false;                 // whether both eyes have rows of their own, and not the left one the game's
    bool saidDrawn_ = false, saidApart_ = false;
    std::atomic<bool> begun_{false};
    std::array<std::atomic<bool>, kStages> reached_{};
};

Eyes* g = nullptr;

void __fastcall BuildDetour(std::uint8_t* scene, std::uint8_t* list) { g->Build(scene, list); }
int __fastcall MakeViewDetour(std::uint8_t* list, void* camera, std::uint64_t flags, int slot, float a, float b, const void* c, const void* d, std::uint16_t e, std::uint16_t f,
                              std::uint16_t h, std::uint8_t i, std::uint32_t j) {
    return g->MakeView(_ReturnAddress(), list, camera, flags, slot, a, b, c, d, e, f, h, i, j);
}
void __fastcall DrawSceneDetour(std::uint8_t* renderer, unsigned options) { g->DrawScene(renderer, options); }
void __fastcall DrawViewDetour(std::uint8_t* renderer, std::uint64_t options, int index) { g->DrawView(renderer, options, index); }
void __fastcall ToScreenDetour(std::uint8_t* picture, void* view, bool last) { g->ToScreen(picture, view, last); }
void __fastcall StepLightDetour(void* light, void* context, void* view, float seconds) {
    if (!g->DrawingRight()) g->stepLight(light, context, view, seconds);
}
void __fastcall BeginNextDetour(std::uint8_t* renderer, bool wait, bool aside) { g->BeginNext(renderer, wait, aside); }
bool __fastcall SimulatesDetour() { return !g->DrawingRight() && g->simulates(); }
void __fastcall MeasureShadowsDetour(std::uint8_t* shadows, void* view, void* depth) { g->MeasureShadows(shadows, view, depth); }
void __fastcall ReadyLightsDetour(std::uint8_t* shadows, int view, bool again, std::uint8_t player) { g->ReadyLights(shadows, view, again, player); }
int __fastcall SmoothingDetour(const void* settings) { return g->Smoothing(_ReturnAddress(), settings); }
bool __fastcall ResetDetour(void* device, void* window, std::uint64_t c) { return g->Reset(device, window, c); }
// The thread that draws the HUD looks for its pictures among those of the size that is being drawn at, and by then that is the
// other eye's: with none there the game goes down. After the views it is the screen's.
bool __fastcall HudIsEarlyDetour(const void* settings) { return !g->DrawingEye() && g->hudIsEarly(settings); }
float __fastcall SequenceDetour(unsigned frame, int down) { return g->Sequence(frame, down); }
std::uint64_t __fastcall FileResultsDetour(void* device) { return g->FileResults(device); }
void* __fastcall CreateNamedDetour(void* all, const Name* name, std::uint64_t flags, bool a, std::uint64_t b) {
    return g->CreateNamed(_ReturnAddress(), all, name, flags, a, b);
}
// The HUD's marks are placed on more than one thread.
thread_local std::vector<std::uint8_t> t_forHud;
bool __fastcall OnScreenDetour(void* camera, const float* place, float* point) { return g->onScreen(g->ForHud(camera, t_forHud), place, point); }
void __fastcall FollowDetour(std::uint8_t* sight) { g->Follow(sight); }
template <std::size_t K>
void __fastcall FromScreenDetour(void* camera, float x, float y, float* place) { g->fromScreen[K](g->ForHud(camera, t_forHud), x, y, place); }
bool PresentFrame(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark) { return g->Present(device, queue, screen, mark); }

DWORD WINAPI Watching(LPVOID) {
    for (;;) {
        g->Look();
        Sleep(kLookMs);
    }
}

void Eyes::Refuse(const std::string& why) {
    if (refused_.exchange(true)) return;
    feature::Off("stereo", why);
    presenter_.Fail("3D: " + why);
    headset_.CannotBe(why);
}

void Eyes::Look() {
    const bool wanted = !refused_ && presenter_.Wanted();
    if (wanted && !in_) PutIn();
    else if (!wanted && in_) Stop();
    // Frames with a right eye's view in them may be on their way for as long as the game draws none.
    else if (!in_ && hooked_ && quiet_ >= kQuietFrames) TakeOut();
}

void Eyes::Make() {
    hooks::CreateHookOrThrow(At<void>(code_.buildFrame), reinterpret_cast<void*>(&BuildDetour), &build, "what makes the views of a frame");
    hooks::CreateHookOrThrow(At<void>(code_.makeView), reinterpret_cast<void*>(&MakeViewDetour), &makeView, "what makes a view");
    hooks::CreateHookOrThrow(At<void>(code_.drawScene), reinterpret_cast<void*>(&DrawSceneDetour), &drawScene, "what draws the scene");
    hooks::CreateHookOrThrow(At<void>(code_.drawView), reinterpret_cast<void*>(&DrawViewDetour), &drawView, "what draws a view");
    hooks::CreateHookOrThrow(At<void>(code_.toScreen), reinterpret_cast<void*>(&ToScreenDetour), &toScreen, "what puts a view on the screen");
    hooks::CreateHookOrThrow(At<void>(code_.stepLight), reinterpret_cast<void*>(&StepLightDetour), &stepLight, "the step of the bounced light");
    hooks::CreateHookOrThrow(At<void>(code_.beginNext), reinterpret_cast<void*>(&BeginNextDetour), &beginNext, "what begins the next frame");
    hooks::CreateHookOrThrow(At<void>(code_.simulates), reinterpret_cast<void*>(&SimulatesDetour), &simulates, "the simulation on the graphics card");
    hooks::CreateHookOrThrow(At<void>(code_.measureShadows), reinterpret_cast<void*>(&MeasureShadowsDetour), &measureShadows, "what measures the shadows");
    hooks::CreateHookOrThrow(At<void>(code_.readyLights), reinterpret_cast<void*>(&ReadyLightsDetour), &readyLights, "what makes the lights of a view ready");
    hooks::CreateHookOrThrow(At<void>(code_.smoothing), reinterpret_cast<void*>(&SmoothingDetour), &smoothing, "how edges are smoothed");
    hooks::CreateHookOrThrow(At<void>(code_.reset), reinterpret_cast<void*>(&ResetDetour), &reset, "what fits the back buffers to the window");
    hooks::CreateHookOrThrow(At<void>(code_.hudIsEarly), reinterpret_cast<void*>(&HudIsEarlyDetour), &hudIsEarly, "when the HUD is drawn");
    hooks::CreateHookOrThrow(At<void>(code_.sequence), reinterpret_cast<void*>(&SequenceDetour), &sequence, "what moves a view for smoothing");
    hooks::CreateHookOrThrow(At<void>(code_.fileResults), reinterpret_cast<void*>(&FileResultsDetour), &fileResults, "what files how much of a light is seen");
    hooks::CreateHookOrThrow(At<void>(code_.createNamed), reinterpret_cast<void*>(&CreateNamedDetour), &createNamed, "what makes a picture by its name");
    if (sight_.toScreen) {
        hooks::CreateHookOrThrow(At<void>(sight_.toScreen), reinterpret_cast<void*>(&OnScreenDetour), &onScreen, "what puts a place on the screen");
        hooks::CreateHookOrThrow(At<void>(sight_.fromScreen[0]), reinterpret_cast<void*>(&FromScreenDetour<0>), &fromScreen[0], "what finds a place under the screen");
        hooks::CreateHookOrThrow(At<void>(sight_.fromScreen[1]), reinterpret_cast<void*>(&FromScreenDetour<1>), &fromScreen[1], "what finds a place under the screen");
        hooks::CreateHookOrThrow(At<void>(sight_.follow), reinterpret_cast<void*>(&FollowDetour), &follow, "how the HUD's marks get their camera");
    }
    // Where the engine asks whether a list is to have its small pictures.
    MakeSkip(At<void>(code_.smallPictures), At<void>(code_.noSmallPictures), &g_noSmallPictures, "the small pictures");
    view::ComposeD3D12Frames(&PresentFrame);
    made_ = true;
}

void Eyes::PutIn() {
    if (!hooked_) {
        std::vector<unsigned> done;
        try {
            if (!made_) Make();
            for (const unsigned at : Hooked()) {
                if (const auto s = hooks::HookManager::Instance().EnableHook(At<void>(at)); s != hooks::HookStatus::Ok)
                    throw std::runtime_error(std::string("a hook did not go in: ") + hooks::HookStatusToString(s));
                done.push_back(at);
            }
        } catch (const std::exception& e) {
            Disable(done);
            return Refuse(e.what());
        }
        ++run_, hooked_ = true;
    }
    in_ = true;
    log::Line("3d: a second view is made for the right eye from here");
}

void Eyes::Stop() {
    in_ = false, quiet_ = 0;
    const std::lock_guard<std::mutex> hold(viewLock_);
    view_.reset();
}

void Eyes::Disable(const std::vector<unsigned>& hooked) {
    for (const unsigned at : hooked)
        if (const auto s = hooks::HookManager::Instance().DisableHook(At<void>(at)); s != hooks::HookStatus::Ok)
            log::Line("3d: a hook did not come out (%s); it passes everything on", hooks::HookStatusToString(s));
}

void Eyes::TakeOut() {
    Disable(Hooked());
    hooked_ = false;
    pictures_.LetGo();
    log::Line("3d: the world is drawn once again");
}

// Where both eyes are to be in the frame that is being built, and whether they are to be drawn at all.
bool Eyes::Plan(void* camera) {
    const std::optional<Live> live = LiveView();
    begun_ = true;
    const bool up = headset_.Begin(presenter_.VrOn());
    if (std::exchange(insideBefore_, up) != up) std::fill(keptRight_.begin(), keptRight_.end(), std::uint8_t{0});
    const vr::View* const view = up && live ? headset_.Now() : nullptr;
    {
        const std::lock_guard<std::mutex> hold(viewLock_);
        if (view && in_) view_ = *view;
        else view_.reset();
    }
    Tag tag;
    if (view) {
        const combine::eyes::Standing standing = combine::eyes::StandIn(live->clean, *view);
        std::array<vr::Fov, 2> fov;
        for (const int e : {kLeft, kRight}) {
            eyesOf_[e] = {standing.eyes[e], combine::eyes::LensOf(view->eyes[e].fov)};
            fov[e] = eyesOf_[e].lens->fov;
        }
        tag.slot = headset_.Draw(fov);
        headset_.HudAt(tag.slot, view->id);
        tag.inside = true;
        tag.width = view->width & ~7, tag.height = view->height & ~7;
    } else {
        if (up || !live) return Alone(up ? "the headset is up and has no view yet" : "a menu, a load or another camera"), false;
        const float across = Read<float>(camera, camera_.offsets.camera_horizontal_fov);
        if (!(across > 1 && across < 170)) return Alone("the camera has a lens of " + std::to_string(across) + " degrees"), false;
        const double scaleX = 1 / std::tan(across * 3.14159265358979 / 360);
        const std::optional<stereo::Plan> plan = presenter_.Begin(kScreenAway);
        if (!plan) return Alone("the monitor's 3D is not up"), false;
        const float apart = static_cast<float>(stereo::Separation(plan->depth, scaleX));
        basis::Basis at{};
        const auto row = [&](float(&to)[3], std::size_t offset) { std::memcpy(to, static_cast<const std::uint8_t*>(camera) + offset, sizeof to); };
        row(at.right, 0x00), row(at.up, 0x10), row(at.forward, 0x20), row(at.eye, 0x30);
        eyesOf_[kLeft] = {at, std::nullopt};
        for (int k = 0; k < 3; ++k) at.eye[k] += apart * at.right[k];
        eyesOf_[kRight] = {at, std::nullopt};
        tag.slot = plan->slot;
    }
    tag.mark = Tag::kMark, tag.run = run_, tag.both = true;
    next_ = tag;
    Alone({});
    Reached(kPlanned, tag.inside ? "a frame of both eyes is begun, for the headset" : "a frame of both eyes is begun");
    return true;
}

void Eyes::Alone(const std::string& why) {
    if (std::exchange(alone_, why) != why && !why.empty()) log::Line("3d: one eye is drawn: %s", why.c_str());
}

void Eyes::Once(const std::string& what) {
    const std::lock_guard<std::mutex> hold(onceLock_);
    if (once_.insert(what).second) log::Line("3d: %s", what.c_str());
}

// The scene keeps where the game's own camera was, and the next frame's view is told how far it has come since. Each eye was
// somewhere else.
void Eyes::KeepCameraOf(int eye, std::uint8_t* scene) {
    std::uint8_t* const end = scene + code_.hasKept;
    std::uint8_t* const at = std::search(scene + code_.kept, end, gameCamera_.begin(), gameCamera_.end());
    if (at == end) return Once("the camera of the last frame is not among what the scene keeps, so what moves with the camera may smear");
    std::memcpy(at, cameras_[eye].data(), kPlaced);
}

void* Eyes::CameraOf(int eye, const void* game) {
    std::vector<std::uint8_t>& own = cameras_[eye];
    std::memcpy(own.data(), game, own.size());
    if (const auto& lens = eyesOf_[eye].lens) {
        const float vertical = lens->vertical, across = 2 * std::atan(std::tan(vertical / 2) * lens->aspect);
        constexpr float kDegrees = 57.2957795f;
        Write(own.data(), camera_.camera_aspect, 1 / lens->aspect);
        reinterpret_cast<SetFovFn>(base_ + camera_.camera_set_fov)(own.data(), across * kDegrees);
    }
    Place(own.data(), eyesOf_[eye].at);
    return own.data();
}

void Eyes::Build(std::uint8_t* scene, std::uint8_t* list) {
    next_.reset(), right_ = -1;
    building_ = true;
    build(scene, list);
    building_ = false;
    const bool two = next_ && right_ == kRight;
    if (two)
        for (const unsigned count : {code_.listCount, code_.listSlots}) Write(list, count, std::min(Read<int>(list, count), kLitViews));
    sharesSun_ = two;
    if (two) MovedInEyesPixels(list), KeepCameraOf(kLeft, scene), Second(scene, list);
    else std::fill(keptRight_.begin(), keptRight_.end(), std::uint8_t{0});
    moving_ = 0;
    Tag tag = next_ && right_ > 0 ? *next_ : Tag{};
    tag.right = right_;
    if (next_ && right_ != kRight) tag.both = false, Once("one eye is drawn: the right eye's view came to place " + std::to_string(right_));
    if (Read<int>(list, code_.listCount) < kMostViews) Write(TagIn(list, kListed), 0, tag);
    next_.reset();
}

int Eyes::MakeView(const void* from, std::uint8_t* list, void* camera, std::uint64_t flags, int slot, float a, float b, const void* c, const void* d, std::uint16_t e,
                   std::uint16_t f, std::uint16_t h, std::uint8_t i, std::uint32_t j) {
    const auto passAt = [&](void* with, std::uint64_t as, int at) { return makeView(list, with, as, at, a, b, c, d, e, f, h, i, j); };
    const auto pass = [&](void* with, std::uint64_t as) { return passAt(with, as, slot); };
    // The right eye's view is in there.
    if (second_ && list == list_.data()) return 0;
    if (from != At<void>(code_.playerViewReturn) || !building_ || !in_ || refused_) {
        const int own = SlotFor(Read<Tag>(TagIn(list, kListed)), run_, slot);
        const int made = passAt(camera, flags, own);
        // The engine tells what each view shows by a name that has the slot in it, and the left eye's shadows have that one.
        if (own != slot) Write(list, kListed + code_.viewSize * made + code_.viewName, slot);
        return made;
    }
    if (Read<int>(list, code_.listCount) != 0) return Alone("the player's view is not the first"), pass(camera, flags);
    std::memcpy(gameCamera_.data(), camera, kPlaced);
    try {
        const std::lock_guard<std::mutex> hold(planLock_);
        if (!Plan(camera)) return pass(camera, flags);
    } catch (const std::exception& e) {
        Refuse(e.what());
        next_.reset();
        return pass(camera, flags);
    }
    const auto* const device = Global(code_.device);
    const auto drawn = Read<std::array<int, 2>>(device, code_.drawnSize), shown = Read<std::array<int, 2>>(device, code_.shownSize);
    // Before the first is drawn, an eye that asks for no size is taken to be as large as the screen.
    Jitter::Size size = next_->width ? Jitter::Size{next_->width, next_->height} : eyesSize_.load();
    if (!size.width) size = {shown[0], shown[1]};
    jitter_ = Jitter::For(drawn[0], drawn[1], size.width, size.height);
    moving_ = GetCurrentThreadId();
    const int left = pass(CameraOf(kLeft, camera), flags);
    // Asked for none, the engine would give it a slot of its own, and the cab from inside and what casts the sun's shadows are
    // there for the player's alone. The lights are found for the first views of the list, as many as there are slots, so the
    // right eye's has to be counted for the sun to shine in it.
    right_ = passAt(CameraOf(kRight, camera), flags & ~kPlayers, kPlayersSlot);
    if (right_ == kRight) Write(list, code_.listSlots, std::max(Read<int>(list, code_.listSlots), kRight + 1));
    return left;
}

// The engine works out the rest of the first view in a list alone: what it was a frame ago, and by how little its picture is
// moved for anti-aliasing. So the right eye's is made the first of a list of its own, with what is kept of its last frame.
void Eyes::Second(std::uint8_t* scene, std::uint8_t* list) {
    std::uint8_t* const mine = list + kListed + code_.viewSize * kRight;
    std::memcpy(list_.data() + kListed, mine, code_.viewSize);
    Write(list_.data(), code_.listCount, 1);
    std::vector<std::uint8_t> keptLeft(scene + code_.kept, scene + code_.hasKept + 1);
    std::memcpy(scene + code_.kept, keptRight_.data(), keptRight_.size());
    int* const callbacks = At<int>(code_.cameraCallbacks);
    const int many = std::exchange(*callbacks, 0);
    second_ = true, g_noSmallPictures = 1;
    build(scene, list_.data());
    second_ = false, g_noSmallPictures = 0;
    *callbacks = many;
    MovedInEyesPixels(list_.data());
    KeepCameraOf(kRight, scene);
    std::memcpy(keptRight_.data(), scene + code_.kept, keptRight_.size());
    std::memcpy(scene + code_.kept, keptLeft.data(), keptLeft.size());
    std::memcpy(mine, list_.data() + kListed, code_.viewSize);
    Reached(kWorkedOut, "the right eye's view is worked out");
}

int Eyes::Row(int eye) const {
    if (!HasOwnRow(eye, sized_)) return 0;
    return RowFor(code_, base_, drawnAt_.first, drawnAt_.second, sized_ ? eye : 0);
}

// Before anything of a frame is drawn. The rows that the eyes were on go where they are of another size, and what is kept of
// them first: the engine would come back to pictures that are no more.
void Eyes::DrawOn(std::pair<int, int> size, bool sized) {
    if (drawnAt_ == size && sized_ == sized) return;
    for (const int eye : {kLeft, kRight})
        if (HasOwnRow(eye, sized_)) kept_[eye].LetGo(FindRow(code_, base_, drawnAt_.first, drawnAt_.second, sized_ ? eye : 0));
    // An eye's pictures are named for it, and without a size of their own the first set of a size is the right one's.
    if (sized_ != sized) DropRows(code_, base_, 0, 0);
    drawnAt_ = size, sized_ = sized;
    eyesSize_ = Jitter::Size{size.first, size.second};
    DropRows(code_, base_, size.first, size.second);
}

void Eyes::DrawScene(std::uint8_t* renderer, unsigned options) {
    std::uint8_t* const frame = Global(code_.frame);
    tag_ = Read<int>(frame, code_.viewCount) < kMostViews ? Read<Tag>(TagIn(frame, code_.views)) : Tag{};
    both_ = tag_.Of(run_) && tag_.both && !refused_;
    try {
        const auto* const own = Read<std::uint8_t*>(Global(code_.pictures), code_.rows);
        const bool gone = RowsGone(code_, base_);
        for (Kept& kept : kept_)
            if (gone || kept.MadeAnew()) kept.LetGo(-1), Once("an eye starts afresh, as the engine made its pictures anew");
        if (both_) {
            if (Read<bool>(own, code_.enlarges)) tag_.Upscaled(Read<int>(own, code_.enlarges + 4), Read<int>(own, code_.enlarges + 8));
            DrawOn(tag_.width ? std::pair(tag_.width, tag_.height) : std::pair(Read<int>(own), Read<int>(own, 4)), tag_.width != 0);
        } else if (!in_ || refused_) {
            DrawOn({0, 0}, false);
        }
    } catch (const std::exception& e) {
        Refuse(e.what());
    }
    drawScene(renderer, options);
    if (!in_) quiet_ = Quiet(quiet_, tag_, run_);
}

void Eyes::DrawView(std::uint8_t* renderer, std::uint64_t options, int index) {
    const Draw how = HowToDraw(tag_, run_, both_ && !refused_, index);
    if (how == Draw::AsTheGame) return drawView(renderer, options, index);
    if (how == Draw::NotAtAll) return;
    const int eye = index == kLeft ? kLeft : kRight;
    std::uint8_t* const pictures = Global(code_.pictures);
    int row = 0;
    try {
        row = Row(eye);
    } catch (const std::exception& e) {
        Refuse(e.what());
        if (eye == kLeft) drawView(renderer, options, index);
        return;
    }
    // An eye on a row of its own is drawn as the game's picture would be if it were of that size.
    const int was = Read<int>(pictures, code_.row);
    Write(pictures, code_.row, sized_ ? 0 : row);
    if (sized_) SwapRows(code_, base_, row), SizeTiles(renderer);
    if (HasOwnRow(eye, sized_)) kept_[eye].Before(renderer);
    drawingOn_ = GetCurrentThreadId(), drawing_ = eye;
    float* const step = At<float>(code_.timeStep);
    const float seconds = *step;
    if (eye == kRight) *step = 0;
    if (sized_) DrawSized(renderer, options, index);
    else drawView(renderer, options, index);
    if (eye == kRight) *step = seconds;
    InstancesDone(eye);
    drawing_ = -1;
    if (HasOwnRow(eye, sized_)) kept_[eye].After(renderer);
    if (sized_) SwapRows(code_, base_, row);
    Write(pictures, code_.row, was);
    if (sized_) SizeTiles(renderer);
    Reached(eye == kLeft ? kDrawnLeft : kDrawnRight, eye == kLeft ? "the left eye is drawn" : "the right eye is drawn");
}

void Eyes::InstancesDone(int eye) const {
    LetTheCopyGo(eye, reinterpret_cast<CopiesAsideFn>(base_ + code_.copiesAside)(), [&] {
        void* const commands = *At<void*>(code_.context);
        const Name name{At<const char>(code_.doneName), ~0u};
        Read<TellFn>(Read<std::uint8_t*>(commands), code_.tell)(commands, &name, code_.doneMode);
    });
}

// What the engine does around a view of another size than the game's picture. It has cells for one such size, which the small
// pictures in the cab use too: the eyes' are kept apart, as cells are made again whenever the size changes.
void Eyes::DrawSized(std::uint8_t* renderer, std::uint64_t options, int index) {
    std::uint8_t *const pictures = Global(code_.pictures), *const cells = At<std::uint8_t>(code_.cells), *const sized = cells + code_.cellSize;
    std::swap_ranges(cells_.begin(), cells_.end(), sized);
    reinterpret_cast<SizeCellsFn>(base_ + code_.sizeCells)(cells, drawnAt_.first, drawnAt_.second);
    void* const games = Read<void*>(renderer, code_.finishes);
    void* const finish = reinterpret_cast<TakePictureFn>(base_ + code_.takePicture)(pictures, static_cast<int>(code_.finish), 0);
    Write(renderer, code_.finishes, finish);
    drawView(renderer, options, index);
    Write(renderer, code_.finishes, games);
    reinterpret_cast<GivePictureFn>(base_ + code_.givePicture)(pictures, finish);
    reinterpret_cast<OwnCellsFn>(base_ + code_.ownCells)(cells);
    std::swap_ranges(cells_.begin(), cells_.end(), sized);
}

void Eyes::ToScreen(std::uint8_t* picture, void* view, bool last) {
    const int eye = GetCurrentThreadId() == drawingOn_ ? drawing_.load() : -1;
    if (eye < 0 || refused_) return toScreen(picture, view, last);
    // A picture of the headset's own size does not fit the back buffer.
    const bool own = tag_.inside;
    if (!own) toScreen(picture, view, last);
    try {
        // A frame that was not presented yet is drawn over.
        const std::lock_guard<std::mutex> hold(wholeLock_);
        if (eye == kLeft) whole_.reset();
        std::uint8_t* const screen = pictures_.BackBuffer();
        if (!picture || !screen || !pictures_.Resource(picture) || !pictures_.Resource(screen)) throw std::runtime_error("the engine finished an eye without a picture");
        if (!saidDrawn_ && eye == kLeft) {
            saidDrawn_ = true;
            const D3D12_RESOURCE_DESC a = pictures_.Resource(picture)->GetDesc(), b = pictures_.Resource(screen)->GetDesc();
            log::Line("3d: an eye is finished on thread %lu at %llu x %u, format %d; the back buffer is %llu x %u, format %d", GetCurrentThreadId(), a.Width, a.Height,
                      static_cast<int>(a.Format), b.Width, b.Height, static_cast<int>(b.Format));
        }
        if (!pictures_.Take(own ? picture : screen, eye)) {
            if (eye == kRight && !std::exchange(saidApart_, true)) log::Line("3d: the eyes' pictures are not of one size, so a frame goes by");
            return;
        }
        pictures_.Wipe();
        whole_ = tag_;
        Reached(kWhole, "both eyes are taken");
    } catch (const std::exception& e) {
        Refuse(e.what());
    }
}

// An upscaler keeps one history, and so does the making of frames in between, which goes with it: with two eyes the engine's
// own way takes over, whose history is in each eye's pictures. The settings and their menu, which ask with a copy or not
// straight from the global, are told what the player chose.
int Eyes::Smoothing(const void* from, const void* settings) const {
    const auto* const call = static_cast<const std::uint8_t*>(from) - 12;
    const bool drawing = call[0] == 0x48 && call[1] == 0x8b && call[2] == 0x0d && call + 7 + Read<int>(call, 3) == At<std::uint8_t>(code_.settings);
    return drawing && both_ ? 0 : smoothing(settings);
}

// The engine's own way of smoothing is another kind of swap chain than an upscaler's. A window that changed its size with two
// eyes had the engine throw its swap chain away for a new one, which it did not get, and the game went down with nothing to draw
// on. The next frame of both eyes puts this back.
bool Eyes::Reset(void* device, void* window, std::uint64_t c) {
    both_ = false;
    return reset(device, window, c);
}

// Other threads ask it for things of their own.
float Eyes::Sequence(unsigned frame, int down) const {
    const float value = sequence(frame, down);
    return moving_ == GetCurrentThreadId() ? jitter_.Sequence(value, down != 0) : value;
}

void Eyes::MovedInEyesPixels(std::uint8_t* list) const {
    float moved[2];
    std::memcpy(moved, list + code_.moved, sizeof moved);
    jitter_.InEyesPixels(moved);
    std::memcpy(list + code_.moved, moved, sizeof moved);
}

void* Eyes::CreateNamed(const void* from, void* all, const Name* name, std::uint64_t flags, bool a, std::uint64_t b) const {
    const bool ofASet = from == At<void>(code_.namedReturns[0]) || from == At<void>(code_.namedReturns[1]);
    if (!ofASet || drawing_ < 0 || drawingOn_ != GetCurrentThreadId() || !HasOwnRow(drawing_, sized_)) return createNamed(all, name, flags, a, b);
    const std::string own = NameForEye({name->text, name->length}, drawing_);
    const Name with{own.c_str(), static_cast<unsigned>(own.size())};
    return createNamed(all, &with, flags, a, b);
}

// The engine empties the table for each view it draws in full, and then only the last one drawn would have shadows of the sun.
std::uint64_t Eyes::FileResults(void* device) const {
    if (!both_ || drawing_ < 0 || drawingOn_ != GetCurrentThreadId()) return fileResults(device);
    std::uint8_t* const table = Global(code_.results);
    const std::vector<LightResult> others = OthersResults(table, code_.resultMarks, drawing_);
    const std::uint64_t answer = fileResults(device);
    for (const LightResult& r : NotCounted(others, table, code_.resultMarks)) reinterpret_cast<AddResultFn>(base_ + code_.addResult)(table, r.lightAndView, r.count);
    return answer;
}

void Eyes::BeginNext(std::uint8_t* renderer, bool wait, bool aside) const {
    const bool held = *At<bool>(code_.nextHeld[0]) && *At<bool>(code_.nextHeld[1]);
    AskForNext(DrawingEye() ? drawing_.load() : -1, *reinterpret_cast<std::uint64_t*>(Global(code_.frame) + code_.views + code_.viewSize * kRight), wait && !held && !Read<bool>(renderer, code_.nextBegun),
               [&] { beginNext(renderer, wait, aside); },
               [&] { reinterpret_cast<AwaitNextFn>(base_ + code_.awaitNext)(At<void>(code_.nextWaiter), At<void>(code_.nextReady), false); });
}

// The sun's shadows are cut to what one view shows, measured on a buffer that a headset's picture does not fit. For two eyes
// they are left whole, as the engine has them before its first measure. The right eye's first view must not be measured at all:
// the sun is put to a view a frame after its first, and until then the shader is told of four billion cascades, which hangs the
// graphics card.
void Eyes::MeasureShadows(std::uint8_t* shadows, void* view, void* depth) {
    if (!both_) return measureShadows(shadows, view, depth);
    Write(shadows, code_.cascades, std::uint8_t{0});
    Write(shadows, code_.measured, 0);
}

// Without it the right eye's shadows of the sun are cast from the middle of the world, where nothing is.
void Eyes::ReadyLights(std::uint8_t* shadows, int view, bool again, std::uint8_t player) const {
    readyLights(shadows, view, again, player);
    if (view == kRight && !again && sharesSun_) ShareSun(shadows, code_.sun);
}

void* Eyes::ForHud(void* camera, std::vector<std::uint8_t>& own) {
    const std::optional<vr::View> view = [&] {
        const std::lock_guard<std::mutex> hold(viewLock_);
        return view_;
    }();
    if (!view || !IsPlayers(camera)) return camera;
    const std::optional<Live> live = LiveView();
    if (!live) return camera;
    own.resize(camera_.camera_size);
    std::memcpy(own.data(), camera, own.size());
    const combine::eyes::PanelSight panel = combine::eyes::ThroughPanel(live->clean, *view, Read<float>(camera, sight_.width) / Read<float>(camera, sight_.height));
    Place(own.data(), panel.from);
    LookThrough(own.data(), sight_, panel.edges);
    Reached(kMarked, "the HUD's marks are placed on its panel");
    return own.data();
}

// The camera of its own that it is given stays, as others may be asking it for something.
void Eyes::Follow(std::uint8_t* sight) {
    follow(sight);
    void* const camera = Read<void*>(sight, sight_.followed);
    if (!camera) return;
    const std::lock_guard<std::mutex> hold(followLock_);
    // Another thread may be reading the one that this object was given before.
    std::vector<std::uint8_t> made;
    void* const seen = ForHud(camera, made);
    if (seen == camera) return;
    std::vector<std::uint8_t>& kept = followed_[sight];
    kept.resize(made.size());
    std::memcpy(kept.data(), made.data(), made.size());
    Write<void*>(sight, sight_.followed, kept.data());
}

std::optional<basis::Basis> Eyes::HeadFrom(const basis::Basis& clean) {
    const std::lock_guard<std::mutex> hold(viewLock_);
    if (!view_) return std::nullopt;
    return combine::eyes::StandIn(clean, *view_).head;
}

bool Eyes::Present(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark) {
    const auto [eyes, whole] = [&] {
        const std::lock_guard<std::mutex> hold(wholeLock_);
        return std::pair(pictures_.Presenting(), std::exchange(whole_, std::nullopt));
    }();
    const bool begun = begun_.exchange(false);
    if (whole) Reached(kPresented, "a frame of both eyes is presented");
    std::optional<stereo::Pictures12> frame;
    if (whole) {
        frame.emplace();
        frame->eyes = eyes.Get();
        frame->slot = whole->slot;
    }
    // It goes down with the rest.
    if ((refused_ || !in_) && headset_.Up()) {
        const std::unique_lock<std::mutex> hold(planLock_, std::try_to_lock);
        if (hold) headset_.Look(false);
    }
    if (headset_.Up() && headset_.KeepsTime(begun)) {
        try {
            view::PresentUnsynced(true);
            // Both hand their pictures to HeadStart by the same name.
            if (!headset_.Shows()) presenter12_.Release();
            // One that was still drawn in 3D as VR came up goes by, and the headset keeps what it has.
            if (whole && whole->inside) headset_.Show(device, queue, screen, frame, whole->slot);
            else if (!whole) headset_.Show(device, queue, screen, std::nullopt, std::nullopt);
        } catch (const std::exception& e) {
            Refuse(e.what());
        }
        return true;
    }
    if (headset_.Shows()) headset_.Down();
    view::PresentUnsynced(false);
    {
        const std::lock_guard<std::mutex> hold(viewLock_);
        view_.reset();
    }
    if (whole && whole->inside) frame.reset();
    if (frame) Reached(kShown, "both eyes are shown in 3D");
    return presenter12_.Present(device, queue, screen, mark, frame);
}

}  // namespace

std::optional<basis::Basis> HeadFrom(const basis::Basis& clean) { return g ? g->HeadFrom(clean) : std::nullopt; }

void Install(const DiscoveryResult& camera, const EyesCode& code, const SightCode& sight, std::uintptr_t moduleBase, const std::wstring& settingsFile) {
    g = new Eyes(camera, code, sight, moduleBase, settingsFile);
    const HANDLE thread = CreateThread(nullptr, 0, &Watching, nullptr, 0, nullptr);
    if (!thread) throw std::runtime_error("CreateThread failed, error " + std::to_string(GetLastError()));
    CloseHandle(thread);
}

}  // namespace uht::saber::gs::eyes
