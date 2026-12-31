// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "eyes.h"

#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <exception>
#include <mutex>
#include <numbers>
#include <stdexcept>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_marker_overlay.h"
#include "feature_log.h"
#include "steady_clock.h"
#include "stereo/stereo_presenter.h"
#include "vr/headset.h"

namespace uht::respawn::eyes {
namespace {

namespace log = cameraunlock::logging;
namespace hooks = cameraunlock::hooks;
using Microsoft::WRL::ComPtr;

constexpr DWORD kLookMs = 250;
// What is drawn on something else for a frame or two, as the game makes its pictures anew, is nothing to tell.
constexpr int kElsewhere = 60;
// A main view that was not built for this long leaves the HUD's marks to the game.
constexpr double kPanelFreshMs = 250;
// How far off what sits on the screen itself is, as in the first person games on Source.
constexpr double kScreenInches = 100 / source::kInchToCm;
constexpr std::uintptr_t kHudBit = 2, kWeaponBit = 1;

enum Eye : std::size_t { kLeft, kRight, kGlass, kEyes };

using RenderViewFn = std::uintptr_t(__fastcall*)(std::uint8_t*, std::uint8_t*, std::uintptr_t, std::uintptr_t);
using HudFn = std::uintptr_t(__fastcall*)(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t);
using HintFn = std::uintptr_t(__fastcall*)(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t);
using SmoothFn = std::uintptr_t(__fastcall*)(void*, void**, void**, int*);
using ExposureFn = std::uintptr_t(__fastcall*)(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t);
using ParticlesFn = std::uintptr_t(__fastcall*)(void* self, float seconds, std::uintptr_t late);
using ScriptsFn = std::uintptr_t(__fastcall*)(void* self, float now, float seconds, int tick);
using EffectsFn = std::uintptr_t(__fastcall*)(void* self, void* view, double seconds);
using NearPlaneFn = float(__fastcall*)(void*);
using ViewFn = void(__fastcall*)(void*, void*);

void Check(HRESULT hr, const char* what) {
    if (FAILED(hr)) throw std::runtime_error(std::string(what) + " failed (" + std::to_string(static_cast<unsigned long>(hr)) + ")");
}

// The engine's textures that anti-aliasing keeps from one frame to the next.
struct Kept {
    void* colour = nullptr;
    void* motion = nullptr;
};

class Eyes {
public:
    Eyes(const RenderFound& render, const Found& found, const Game& game, const std::wstring& settingsFile)
        : render_(render), client_(found.client), materials_(found.materials), elements_(found.elements), game_(game), presenter_(settingsFile, {false, false}, &uht::view::PresentOurOwn) {
        table_.resize(materials_.queued / sizeof(void*) + 1);
        table_.back() = reinterpret_cast<void*>(&RunJob);
        stand_.resize(materials_.inner + sizeof(Job*));
    }

    // A few times a second, on a thread of ours.
    void Look();
    How Begin(bool world, bool plays);
    std::optional<Pass> BeginDeep(const FramePose& frame, const Aim& aim);
    std::optional<Inside> BeginInside(const Vec3& origin, const Rot& angles, const Aim& aim, const Stand& stand);
    std::uintptr_t RenderView(std::uint8_t* self, std::uint8_t* view, std::uintptr_t clear, std::uintptr_t draw);
    void HudBegins();
    std::uintptr_t Smooth(void* rect, void** colour, void** motion, int* scale);
    bool WithoutHud() const { return eye_ && *eye_ != kLeft; }
    bool WithoutCrosshair() const { return eye_ && !ShowsCrosshair(*eye_ == kLeft, drawing_->inside); }
    bool Eases() const { return !eye_ || *eye_ == kRight; }
    bool Again() const { return eye_ && again_; }
    // What the picture's last effects take the near plane for, which is a setting of the game's and not the view's own.
    float NearPlane(void* self) const {
        const float games = nearPlane(self);
        const std::optional<double> ours = eye_ ? drawing_->passes[*eye_]->nearInches : std::nullopt;
        return ours ? std::min(games, static_cast<float>(*ours)) : games;
    }
    std::optional<OnScreen> OnPanel(const Vec3& point);
    bool Present(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const uht::view::Mark& mark);
    void Refuse(const std::string& why);

    RenderViewFn renderView = nullptr;
    HudFn hud = nullptr;
    HintFn hint = nullptr;
    SmoothFn smooth = nullptr;
    ExposureFn exposure = nullptr;
    ParticlesFn particles = nullptr;
    ScriptsFn scripts = nullptr;
    EffectsFn effects = nullptr;
    NearPlaneFn nearPlane = nullptr;

private:
    struct Frame {
        bool inside = false;
        int slot = 0;
        std::array<std::optional<Pass>, kEyes> passes;
    };
    struct Step {
        enum class At { Before, After, Scene } at = At::Scene;
        Eye eye = kLeft;
        Kept kept;       // for Before what is about to be read, for After what was written
        int slot = 0;    // for Scene, as the next
        bool inside = false, glass = false;
        std::uint32_t since = 0;  // which run of frames drawn twice it is of
    };
    // What a queued call finds where it expects the engine's own context: a table with our function in the one slot it uses.
    struct Job {
        void** table = nullptr;
        Step step;
    };
    // One eye's own copies of what anti-aliasing keeps.
    struct History {
        ComPtr<ID3D11Texture2D> colour, motion;
        bool has = false;
    };

    struct Hooked {
        Va at;
        void* detour;
        void** original;
        const char* what;
    };
    std::vector<Hooked> Hooks();
    void PutIn();
    void TakeOut();
    static void __fastcall RunJob(Job* job);
    void* Context();
    static void Release(void* context);
    void StartContext();
    void EndElements();
    void Queue(const Step& step);
    void Run(const Step& step);
    void* At(Va address) const { return reinterpret_cast<void*>(address); }
    ComPtr<ID3D11Texture2D> Texture(void* texture);
    static bool Fits(ID3D11Texture2D* a, ID3D11Texture2D* b);
    void Prepare();
    ComPtr<ID3D11RenderTargetView> Screen();
    void TakeScene(const Step& step);
    void LetGo();

    const RenderFound render_;
    const EyesFound client_;
    const MaterialsFound materials_;
    const ElementsFound elements_;
    const Game game_;
    stereo::PresenterD3D11 presenter_;
    headset::Headset headset_;
    std::atomic<bool> refused_{false}, on_{false}, in_{false}, world_{false};
    bool made_ = false, composes_ = false;
    std::vector<void*> table_;

    // Over a frame drawn twice, and over the hooks going in and out. The drawing thread never takes it: the game's waits for that.
    std::mutex hold_;
    // The game's thread, and the watcher's with hold_.
    std::optional<Frame> frame_, drawing_;  // built for and not drawn yet, and what RenderView draws
    std::optional<Eye> eye_;  // whose picture RenderView is drawing
    bool again_ = false;      // and whether the frame had one before it
    LastMatrices<kEyes> matrices_;
    Kept last_;
    std::array<Job, 256> jobs_;
    std::size_t nextJob_ = 0;
    std::vector<std::uint8_t> stand_;
    std::optional<::cameraunlock::unreal::FQuat4d> body_;
    vr::AimDepth aimDepth_;
    vr::GlassDepth glassDepth_;
    std::atomic<std::uint32_t> begun_{0};  // frames the headset was asked for
    How before_ = How::Once;
    std::uint32_t since_ = 0;

    std::mutex panelLock_;
    std::optional<Panel> panel_;
    double panelAtMs_ = 0;

    // The thread that draws and presents.
    std::mutex drawLock_;
    ComPtr<ID3D11Device> device_;
    ID3D11DeviceContext* context_ = nullptr;
    ID3D11Texture2D* screen_ = nullptr;  // not held: a game that resizes needs every reference to it gone
    D3D11_TEXTURE2D_DESC desc_{};
    ComPtr<ID3D11Texture2D> eyes_, glass_;
    std::array<History, kEyes> histories_;
    std::optional<Step> whole_;  // both eyes were drawn since the last Present
    bool saidTexture_ = false, saidScene_ = false;
    int elsewhere_ = 0;  // pictures on end
    std::uint32_t begunSeen_ = 0;
    std::atomic<double> shape_{16.0 / 9};
    std::uint32_t drawnSince_ = 0;
};

Eyes* g = nullptr;

std::uintptr_t __fastcall RenderViewDetour(std::uint8_t* self, std::uint8_t* view, std::uintptr_t clear, std::uintptr_t draw) {
    return g->RenderView(self, view, clear, draw);
}
std::uintptr_t __fastcall HudDetour(std::uintptr_t layer, std::uintptr_t block, std::uintptr_t c, std::uintptr_t d) {
    if (static_cast<std::uint8_t>(layer) == kHudLayer) g->HudBegins();
    return g->hud(layer, block, c, d);
}
std::uintptr_t __fastcall HintDetour(std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d) {
    return g->WithoutHud() ? 0 : g->hint(a, b, c, d);
}
std::uintptr_t __fastcall SmoothDetour(void* rect, void** colour, void** motion, int* scale) { return g->Smooth(rect, colour, motion, scale); }
// It eases by the frame's time, so once a frame.
std::uintptr_t __fastcall ExposureDetour(std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d) {
    return g->Eases() ? g->exposure(a, b, c, d) : 0;
}
// It moves the particles on by the frame's time. It also swaps two lists of them that the next frame empties one of: run
// twice, the full one is never emptied, and after 4096 it writes past its end.
std::uintptr_t __fastcall ParticlesDetour(void* self, float seconds, std::uintptr_t late) {
    return g->Again() ? 0 : g->particles(self, seconds, late);
}
// It runs every script that waits for the next frame. In the last pass, as the elements of both eyes are then of one state.
std::uintptr_t __fastcall ScriptsDetour(void* self, float now, float seconds, int tick) {
    return g->WithoutHud() ? 0 : g->scripts(self, now, seconds, tick);
}
std::uintptr_t __fastcall EffectsDetour(void* self, void* view, double seconds) { return g->effects(self, view, g->Again() ? 0 : seconds); }
float __fastcall NearPlaneDetour(void* self) { return g->NearPlane(self); }
bool PresentFrame(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const uht::view::Mark& mark) {
    return g->Present(device, context, screen, mark);
}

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

std::vector<Eyes::Hooked> Eyes::Hooks() {
    return {{render_.renderView, reinterpret_cast<void*>(&RenderViewDetour), reinterpret_cast<void**>(&renderView), "CViewRender::RenderView"},
            {client_.hudElements, reinterpret_cast<void*>(&HudDetour), reinterpret_cast<void**>(&hud), "the HUD's layers"},
            {client_.hint, reinterpret_cast<void*>(&HintDetour), reinterpret_cast<void**>(&hint), "what is drawn after the crosshair"},
            {client_.antiAliasing, reinterpret_cast<void*>(&SmoothDetour), reinterpret_cast<void**>(&smooth), "anti-aliasing"},
            {client_.exposure, reinterpret_cast<void*>(&ExposureDetour), reinterpret_cast<void**>(&exposure), "the exposure"},
            {client_.particles, reinterpret_cast<void*>(&ParticlesDetour), reinterpret_cast<void**>(&particles), "the particles"},
            {client_.scripts, reinterpret_cast<void*>(&ScriptsDetour), reinterpret_cast<void**>(&scripts), "the scripts"},
            {client_.effects, reinterpret_cast<void*>(&EffectsDetour), reinterpret_cast<void**>(&effects), "the effects"},
            {client_.nearPlane, reinterpret_cast<void*>(&NearPlaneDetour), reinterpret_cast<void**>(&nearPlane), "the near plane"}};
}

void Eyes::Look() {
    const bool on = !refused_ && presenter_.Wanted();
    if (on && !std::exchange(composes_, true)) uht::view::ComposeD3D11Frames(&PresentFrame);
    on_ = on;
    // Nothing is drawn twice in a level that does not track, and nothing of the game is hooked for it.
    const bool wanted = on && world_;
    if (wanted == in_) return;
    const std::lock_guard<std::mutex> hold(hold_);
    // A main view was built for an eye and is not drawn yet.
    if (frame_) return;
    if (wanted) PutIn();
    else TakeOut();
}

void Eyes::PutIn() {
    try {
        if (!made_) {
            for (const Hooked& h : Hooks()) hooks::CreateHookOrThrow(At(h.at), h.detour, h.original, h.what);
            made_ = true;
        }
        for (const Hooked& h : Hooks())
            if (const auto s = hooks::HookManager::Instance().EnableHook(At(h.at)); s != hooks::HookStatus::Ok)
                throw std::runtime_error(std::string("the hook on ") + h.what + " did not go in: " + hooks::HookStatusToString(s));
    } catch (const std::exception& e) {
        return Refuse(e.what());
    }
    last_ = {};
    in_ = true;
    log::Line("3d: the world is drawn once for each eye from here");
}

void Eyes::TakeOut() {
    for (const Hooked& h : Hooks())
        if (made_)
            if (const auto s = hooks::HookManager::Instance().DisableHook(At(h.at)); s != hooks::HookStatus::Ok)
                log::Line("3d: the hook on %s did not come out (%s); it passes everything on", h.what, hooks::HookStatusToString(s));
    in_ = false;
    log::Line("3d: the world is drawn once again");
}

How Eyes::Begin(bool world, bool plays) {
    const std::lock_guard<std::mutex> hold(hold_);
    frame_.reset();
    eye_.reset();  // left over where the game jumped out of the last picture after an error of its own
    How how = How::Once;
    world_ = world;
    if (on_ && !refused_) {
        ++begun_;
        if (headset_.Begin(presenter_.VrOn())) how = in_ && plays && headset_.Now() ? How::Inside : How::Once;
        else how = in_ ? How::Deep : How::Once;
    } else if (headset_.Up()) {
        headset_.Look(false);
    }
    if (std::exchange(before_, how) != how) {
        matrices_.Forget();
        ++since_;
    }
    if (how != How::Inside) {
        body_.reset();
        aimDepth_ = {};
        const std::lock_guard<std::mutex> lock(panelLock_);
        panel_.reset();
    }
    return how;
}

std::optional<Pass> Eyes::BeginDeep(const FramePose& f, const Aim& aim) {
    const std::lock_guard<std::mutex> hold(hold_);
    if (!in_) return std::nullopt;
    const Vec3 shot = Along(f.cleanOrigin, f.cleanAngles, aim.reach);
    const std::optional<stereo::Plan> plan = presenter_.Begin(kScreenInches);
    if (!plan) return std::nullopt;
    stereo::Depth depth = plan->depth;
    constexpr int kWidth = 10000;
    const int height = static_cast<int>(kWidth / shape_.load());
    double x = 0, y = 0;
    if (source::Project(shot, f.posedOrigin, f.posedAngles, f.fovDeg, kWidth, height, x, y)) {
        const Vec3 ahead = source::Forward(f.posedAngles);
        const double distance = (shot.x - f.posedOrigin.x) * ahead.x + (shot.y - f.posedOrigin.y) * ahead.y + (shot.z - f.posedOrigin.z) * ahead.z;
        if (distance > 1) depth = presenter_.AimAt(plan->slot, static_cast<float>(x / kWidth), static_cast<float>(y / height), distance);
    }
    const double scaleX = 1 / std::tan(f.fovDeg * std::numbers::pi / 360);
    Frame frame;
    frame.slot = plan->slot;
    frame.passes[kLeft] = Pass{f.posedOrigin, f.posedAngles, std::nullopt, std::nullopt};
    frame.passes[kRight] = Pass{Aside(f.posedOrigin, f.posedAngles, stereo::Separation(depth, scaleX)), f.posedAngles, std::nullopt, std::nullopt};
    frame_ = frame;
    return frame.passes[kRight];
}

std::optional<Inside> Eyes::BeginInside(const Vec3& origin, const Rot& angles, const Aim& aim, const Stand& stand) {
    const std::lock_guard<std::mutex> hold(hold_);
    const vr::View* const view = in_ ? headset_.Now() : nullptr;
    if (!view) return std::nullopt;
    const Clean clean = CleanOf(origin, angles);
    const double up = stand.up({clean.at.x, clean.at.y, clean.at.z}, view->raise * kCmPerMetre);
    const Standing s = StandIn(clean, *view, body_, up, stand.stopLean);
    body_ = s.base;
    {
        const std::lock_guard<std::mutex> lock(panelLock_);
        panel_ = PanelOf(s, *view, shape_);
        panelAtMs_ = NowMs();
    }
    const std::array lenses{vr::Centred(view->eyes[0].fov), vr::Centred(view->eyes[1].fov)};
    const Vec3 way = source::ToNeutral(source::Forward(angles));
    const cameraunlock::unreal::FVector from{clean.at.x, clean.at.y, clean.at.z},
        ahead{way.x / source::kInchToCm, way.y / source::kInchToCm, way.z / source::kInchToCm};
    const double along = aim.reach * source::kInchToCm, now = NowMs();
    const auto marks = headset::AimMarks(s.eyes, from, ahead, kCmPerMetre, along, aimDepth_, now);

    Frame frame;
    frame.inside = true;
    if (headset_.KeepsGlass(aim.times > 1)) {
        const double depth = glassDepth_.Update(static_cast<float>(along / kCmPerMetre), now) * kCmPerMetre;
        const cameraunlock::unreal::FVector aimed{from.X + ahead.X * depth, from.Y + ahead.Y * depth, from.Z + ahead.Z * depth};
        auto glass = headset::GlassAt(s.eyes, s.head.at, aimed, cameraunlock::unreal::QuatFromEulerDeg(clean.faces.Pitch, clean.faces.Yaw, clean.faces.Roll), kCmPerMetre);
        if (glass[0].shown) {
            for (vr::Glass& one : glass) one.cross = aim.cross;
            const double half = vr::GlassLens(aim.times);
            frame.passes[kGlass] = Pass{origin, angles, Lens{half, half}, std::nullopt};
            frame.slot = headset_.Draw({lenses[0], lenses[1]});
            headset_.GlassAt(frame.slot, glass);
        }
    }
    if (!frame.passes[kGlass]) frame.slot = headset_.Draw({lenses[0], lenses[1]});
    headset_.MarkAt(frame.slot, aim.mark ? marks : std::array<vr::Mark, 2>{});
    headset_.HudAt(frame.slot, view->id);
    const cameraunlock::unreal::FVector still{clean.at.x, clean.at.y, clean.at.z + up};
    const auto both = PassesIn(s, {LensOf(lenses[0]), LensOf(lenses[1])}, {still, stand.over(still)});
    for (const std::size_t i : {0u, 1u}) frame.passes[i] = both[i];
    frame_ = frame;
    return Inside{frame.passes[kGlass] ? *frame.passes[kGlass] : *frame.passes[kRight], AnglesOf(s.head)};
}

std::optional<OnScreen> Eyes::OnPanel(const Vec3& point) {
    const std::lock_guard<std::mutex> lock(panelLock_);
    if (!panel_ || NowMs() - panelAtMs_ > kPanelFreshMs) return std::nullopt;
    return Seen(point, *panel_);
}

// The HUD's elements, the ones in the world and the cockpit with them, are laid out for one view at a time. The engine tells
// the builds of a layer apart by the frames that ended: a second one in the same frame would be written over the first before
// it is drawn, and after 128 such frames the thread that draws takes what is built for not built yet and stops for good.
void Eyes::EndElements() {
    reinterpret_cast<void(__fastcall*)()>(client_.endElements)();
    auto& begun = *static_cast<std::uint32_t*>(At(elements_.begun));
    const std::uint32_t others = begun & ~kViewLayers;  // begun for the whole frame
    begun &= kViewLayers;
    reinterpret_cast<void(__fastcall*)()>(elements_.endFrame)();
    begun |= others;
}

std::uintptr_t Eyes::RenderView(std::uint8_t* self, std::uint8_t* view, std::uintptr_t clear, std::uintptr_t draw) {
    if (view != self + render_.mainView) return renderView(self, view, clear, draw);
    const std::lock_guard<std::mutex> hold(hold_);
    eye_.reset();
    drawing_ = std::exchange(frame_, std::nullopt);
    if (!drawing_) return renderView(self, view, clear, draw);

    // The game may have copied the main view into the world's before this, with the last matrices of the eye drawn last.
    std::vector<std::uint8_t*> views;
    for (const std::uint32_t at : client_.views) views.push_back(self + at + kLastMatrices);
    for (const Va own : client_.ownViews) views.push_back(static_cast<std::uint8_t*>(At(own)) + kLastMatrices);
    // The gun and its own scope would be before the eye, where the glass is instead.
    if (drawing_->passes[kGlass]) draw &= ~kWeaponBit;
    else matrices_.Forget(kGlass);
    const std::uint32_t begunBefore = *static_cast<const std::uint32_t*>(At(elements_.begun));
    std::uintptr_t result = 0;
    again_ = false;
    std::array<std::uint8_t, 16> hudRect;
    std::memcpy(hudRect.data(), self + client_.hudRect, hudRect.size());
    for (const Eye eye : {kGlass, kRight, kLeft}) {
        const std::optional<Pass>& pass = drawing_->passes[eye];
        if (!pass) continue;
        if (again_) {
            const std::uint32_t stray = StrayLayers(begunBefore, *static_cast<const std::uint32_t*>(At(elements_.begun)));
            if (stray) Refuse("the engine builds a layer of the HUD for each view that is not known (" + std::to_string(stray) + ")");
            EndElements();
            reinterpret_cast<void(__fastcall*)()>(client_.beginJobs)();
            game_.buildAgain(*pass);
            std::memcpy(self + client_.hudRect, hudRect.data(), hudRect.size());
            StartContext();
            reinterpret_cast<ViewFn>((*reinterpret_cast<Va**>(self))[client_.setUpSlot / sizeof(Va)])(self, view);
            for (const std::uint32_t at : client_.views) reinterpret_cast<void(__fastcall*)(void*)>(client_.prepare)(self + at);
        }
        eye_ = eye;
        matrices_.Put(eye, views);
        result = renderView(self, view, clear, eye == kLeft ? draw : draw & ~kHudBit);
        matrices_.Keep(eye, views);
        again_ = true;
    }
    eye_.reset();
    drawing_.reset();
    return result;
}

void* Eyes::Context() {
    void* const system = *static_cast<void**>(At(client_.materialSystem));
    return reinterpret_cast<void*(__fastcall*)(void*)>((*static_cast<Va**>(system))[client_.contextSlot / sizeof(Va)])(system);
}
void Eyes::Release(void* context) {
    constexpr std::size_t kRelease = 1;
    reinterpret_cast<void(__fastcall*)(void*)>((*static_cast<Va**>(context))[kRelease])(context);
}

// As the game's Render does before the first RenderView.
void Eyes::StartContext() {
    void* const context = Context();
    const Va* const table = *static_cast<Va**>(context);
    reinterpret_cast<void(__fastcall*)(void*, bool)>(table[client_.drawsOn / sizeof(Va)])(context, true);
    reinterpret_cast<void(__fastcall*)(void*, int)>(table[client_.clears / sizeof(Va)])(context, 0);
    Release(context);
}

void Eyes::HudBegins() {
    if (!eye_) return;
    Step step;
    step.at = Step::At::Scene;
    step.eye = *eye_;
    step.slot = drawing_->slot;
    step.inside = drawing_->inside;
    step.glass = drawing_->passes[kGlass].has_value();
    Queue(step);
}

std::uintptr_t Eyes::Smooth(void* rect, void** colour, void** motion, int* scale) {
    const Kept given{*colour, *motion};
    if (eye_ && last_.colour) Queue({Step::At::Before, *eye_, last_});
    const std::uintptr_t result = smooth(rect, colour, motion, scale);
    // With another kind of anti-aliasing it writes nothing, and keeps nothing.
    const Kept wrote{*colour, *motion};
    last_ = wrote.colour != given.colour && wrote.motion != given.motion ? wrote : Kept{};
    if (eye_ && last_.colour) Queue({Step::At::After, *eye_, last_});
    return result;
}

void __fastcall Eyes::RunJob(Job* job) { g->Run(job->step); }

void Eyes::Queue(const Step& step) {
    Job& job = jobs_[nextJob_++ % jobs_.size()];
    job.table = table_.data();
    job.step = step;
    job.step.since = since_;
    void* const context = Context();
    const Va table = *static_cast<Va*>(context);
    if (table == materials_.queuedContext) {
        // All it reads of the context is which one the call is to be made on later.
        Job* const named = &job;
        std::memcpy(stand_.data() + materials_.inner, &named, sizeof named);
        reinterpret_cast<void(__fastcall*)(void*)>(materials_.queuedMethod)(stand_.data());
    } else if (table == materials_.directContext) {
        Run(job.step);
    } else {
        Refuse("the engine draws through a render context that is not known");
    }
    Release(context);
}

void Eyes::Run(const Step& step) {
    const std::lock_guard<std::mutex> lock(drawLock_);
    if (!context_ || refused_) return;
    if (std::exchange(drawnSince_, step.since) != step.since) histories_ = {};
    try {
        if (step.at == Step::At::Scene) {
            if (!step.glass) histories_[kGlass] = {};  // the next scope that is raised looks at something else
            return TakeScene(step);
        }
        History& own = histories_[step.eye];
        if (step.at == Step::At::Before) {
            if (!own.has) return;
            const auto put = [&](const ComPtr<ID3D11Texture2D>& from, void* to) {
                const ComPtr<ID3D11Texture2D> texture = Texture(to);
                if (Fits(from.Get(), texture.Get())) context_->CopyResource(texture.Get(), from.Get());
            };
            put(own.colour, step.kept.colour);
            put(own.motion, step.kept.motion);
            return;
        }
        const auto keep = [&](ComPtr<ID3D11Texture2D>& to, void* from) {
            const ComPtr<ID3D11Texture2D> texture = Texture(from);
            if (!Fits(to.Get(), texture.Get())) {
                D3D11_TEXTURE2D_DESC desc;
                texture->GetDesc(&desc);
                desc.MiscFlags = 0;
                Check(device_->CreateTexture2D(&desc, nullptr, to.ReleaseAndGetAddressOf()), "CreateTexture2D (an eye's last picture)");
            }
            context_->CopyResource(to.Get(), texture.Get());
        };
        keep(own.colour, step.kept.colour);
        keep(own.motion, step.kept.motion);
        own.has = true;
    } catch (const std::exception& e) {
        Refuse(e.what());
    }
}

bool Eyes::Fits(ID3D11Texture2D* a, ID3D11Texture2D* b) {
    if (!a || !b) return false;
    D3D11_TEXTURE2D_DESC x, y;
    a->GetDesc(&x), b->GetDesc(&y);
    return x.Width == y.Width && x.Height == y.Height && x.Format == y.Format && x.MipLevels == y.MipLevels && x.SampleDesc.Count == y.SampleDesc.Count;
}

// The Direct3D texture of one of the engine's. Its records are read as the engine reads them, and what is there has to be
// Direct3D's own.
ComPtr<ID3D11Texture2D> Eyes::Texture(void* texture) {
    using HandleFn = std::uint16_t(__fastcall*)(void*, int);
    const std::uint16_t handle = reinterpret_cast<HandleFn>((*static_cast<Va**>(texture))[materials_.handleSlot / sizeof(Va)])(texture, 0);
    const auto at = static_cast<std::uint16_t>(handle - *static_cast<const std::uint16_t*>(At(materials_.firstHandle)));
    std::uint8_t* const block = (*static_cast<std::uint8_t***>(At(materials_.textures)))[at / kTexturesInBlock];
    void* const picture = block ? *reinterpret_cast<void**>(block + at % kTexturesInBlock * materials_.textureSize + kTexturePicture) : nullptr;
    const auto moduleOf = [](void* object) {
        HMODULE module = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, *static_cast<LPCWSTR*>(object), &module);
        return module;
    };
    if (!picture || moduleOf(picture) != moduleOf(device_.Get()))
        throw std::runtime_error("the engine's texture " + std::to_string(handle) + " has no picture where it is looked for");
    ComPtr<ID3D11Resource> resource;
    static_cast<ID3D11ShaderResourceView*>(picture)->GetResource(&resource);
    ComPtr<ID3D11Texture2D> flat;
    Check(resource.As(&flat), "reading a texture of the engine's");
    if (!std::exchange(saidTexture_, true)) {
        D3D11_TEXTURE2D_DESC d;
        flat->GetDesc(&d);
        log::Line("3d: each eye keeps its own of what anti-aliasing blends with, %u x %u, format %d", d.Width, d.Height, static_cast<int>(d.Format));
    }
    return flat;
}

void Eyes::Prepare() {
    if (desc_.SampleDesc.Count != 1) throw std::runtime_error("the game's back buffer is antialiased, which 3D cannot take apart");
    const auto fit = [&](ComPtr<ID3D11Texture2D>& texture, UINT width) {
        D3D11_TEXTURE2D_DESC have{};
        if (texture) texture->GetDesc(&have);
        if (texture && have.Width == width && have.Height == desc_.Height && have.Format == desc_.Format) return;
        const CD3D11_TEXTURE2D_DESC desc(desc_.Format, width, desc_.Height, 1, 1, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
        Check(device_->CreateTexture2D(&desc, nullptr, texture.ReleaseAndGetAddressOf()), "CreateTexture2D (both eyes)");
    };
    fit(eyes_, desc_.Width * 2);
    fit(glass_, desc_.Width);
}

// What the engine draws on, where that is the back buffer of the last Present. One that was made anew since is known from
// its own Present on, and the old one is gone.
ComPtr<ID3D11RenderTargetView> Eyes::Screen() {
    ComPtr<ID3D11RenderTargetView> target;
    context_->OMGetRenderTargets(1, &target, nullptr);
    if (!target) return nullptr;
    ComPtr<ID3D11Resource> of;
    target->GetResource(&of);
    ComPtr<ID3D11Texture2D> texture;
    if (FAILED(of.As(&texture))) return nullptr;
    D3D11_TEXTURE2D_DESC now;
    texture->GetDesc(&now);
    const bool same = texture.Get() == screen_ && now.Width == desc_.Width && now.Height == desc_.Height && now.Format == desc_.Format;
    if (!same && elsewhere_ < kElsewhere && ++elsewhere_ == kElsewhere)
        log::Line("3d: the game draws its world on %u x %u, format %d, and not on its back buffer, and stays flat meanwhile", now.Width, now.Height, static_cast<int>(now.Format));
    return same ? target : nullptr;
}

void Eyes::TakeScene(const Step& step) {
    const ComPtr<ID3D11RenderTargetView> target = Screen();
    if (!target) return;
    elsewhere_ = 0;
    Prepare();
    if (step.eye == kGlass) return context_->CopySubresourceRegion(glass_.Get(), 0, 0, 0, 0, screen_, 0, nullptr);
    context_->CopySubresourceRegion(eyes_.Get(), 0, step.eye == kRight ? desc_.Width : 0, 0, 0, screen_, 0, nullptr);
    if (step.eye == kRight) return;
    constexpr float kNothing[4] = {};
    context_->ClearRenderTargetView(target.Get(), kNothing);
    whole_ = step;
    if (!std::exchange(saidScene_, true))
        log::Line("3d: both eyes were drawn on thread %lu, %u x %u, format %d", GetCurrentThreadId(), desc_.Width, desc_.Height, static_cast<int>(desc_.Format));
}

void Eyes::LetGo() {
    eyes_.Reset();
    glass_.Reset();
    histories_ = {};
}

bool Eyes::Present(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const uht::view::Mark& mark) {
    const std::lock_guard<std::mutex> lock(drawLock_);
    if (device_.Get() != device) LetGo();
    device_ = device;
    context_ = context;
    screen_ = screen;
    screen->GetDesc(&desc_);
    shape_ = static_cast<double>(desc_.Width) / desc_.Height;
    const std::optional<Step> whole = std::exchange(whole_, std::nullopt);
    const std::uint32_t count = begun_;
    const bool begun = std::exchange(begunSeen_, count) != count;
    if (!refused_ && headset_.Up() && headset_.KeepsTime(begun)) {
        try {
            uht::view::PresentUnsynced(true);
            // Both hand their pictures to HeadStart by the same name.
            if (!headset_.Shows()) presenter_.LetGo();
            // One that was still drawn in 3D as VR came up goes by, and the headset keeps what it has.
            if (whole && whole->inside) headset_.Show(device, screen, stereo::SplitD3D11::Pictures{eyes_.Get(), screen}, whole->slot, whole->glass ? glass_.Get() : nullptr);
            else if (!whole) headset_.Show(device, screen, std::nullopt, 0);
        } catch (const std::exception& e) {
            Refuse(e.what());
        }
        return true;
    }
    headset_.Down();
    uht::view::PresentUnsynced(false);
    if (whole && !whole->inside) presenter_.TookAll(device, context, eyes_.Get(), screen, whole->slot);
    if (!in_) LetGo();
    return presenter_.Present(device, context, screen, mark);
}

}  // namespace

How Begin(bool world, bool plays) { return g ? g->Begin(world, plays) : How::Once; }
std::optional<Pass> BeginDeep(const FramePose& frame, const Aim& aim) { return g->BeginDeep(frame, aim); }
std::optional<Inside> BeginInside(const Vec3& origin, const Rot& angles, const Aim& aim, const Stand& stand) { return g->BeginInside(origin, angles, aim, stand); }
bool WithoutCrosshair() { return g && g->WithoutCrosshair(); }
std::optional<OnScreen> OnPanel(const Vec3& point) { return g ? g->OnPanel(point) : std::nullopt; }

void Install(const RenderFound& render, const Found& found, const Game& game, const std::wstring& settingsFile) {
    g = new Eyes(render, found, game, settingsFile);
    const HANDLE thread = CreateThread(nullptr, 0, &Watching, nullptr, 0, nullptr);
    if (!thread) throw std::runtime_error("CreateThread failed, error " + std::to_string(GetLastError()));
    CloseHandle(thread);
}

}  // namespace uht::respawn::eyes
