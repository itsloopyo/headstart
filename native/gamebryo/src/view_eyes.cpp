// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_eyes.h"

#include <wrl/client.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <exception>
#include <optional>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/time/qpc_clock.h>

#include "aim_marker_overlay.h"
#include "feature_log.h"
#include "head_bone.h"
#include "live.h"
#include "stereo/d3d9_check.h"
#include "stereo/stereo_pointer.h"
#include "stereo/stereo_presenter_d3d9.h"
#include "stereo/stereo_turns_d3d9.h"
#include "view_camera.h"
#include "view_crosshair.h"
#include "view_cull_fit.h"
#include "view_gates.h"
#include "view_pick.h"
#include "view_state.h"
#include "vr/headset.h"
#include "vr/standing.h"
#include "vr/vr_glass.h"
#include "vr/window_cut.h"
#include "world_query.h"

namespace uht::gamebryo::view::eyes {
namespace {

namespace log = cameraunlock::logging;
namespace hooks = cameraunlock::hooks;
namespace cu = ::cameraunlock::unreal;

// `texture` is what the frame is drawn into, null for the screen. With `menu` it is the still picture behind a menu.
using RenderFrameFn = void(__thiscall*)(void* main, void* texture, bool menu, bool third);
// Addresses::renderWays, neither of which draws that still picture.
using RenderWayFn = void(__thiscall*)(void* main, void* texture, bool third);

// Addresses::forgetSeen, seeOccluders and seeRooms.
using ForgetSeenFn = void(__thiscall*)(void* world, bool, bool);
using SeeFn = void(__thiscall*)(void* worldOrScene, void* camera);

constexpr double kCmPerMetre = 100;

class Eyes {
public:
    explicit Eyes(std::wstring settingsFile)
        : presenter_(std::move(settingsFile), {false, false}, &uht::view::PresentOurOwn) {
        headset_.Share9();
    }

    // `draw` is one drawing of the world by the game. It is made once more for each further eye.
    void Draw(bool still, const auto& draw);
    bool Present(IDirect3DDevice9* device);
    void LetGo();
    bool HeadsetUp() const { return in_ && headset_.Up(); }

    RenderFrameFn step = nullptr;
    std::array<RenderWayFn, 2> ways{};
    SeeFn seeOccluders = nullptr;
    void* scene = nullptr;  // that the game tested for the world camera in this frame

private:
    bool Wanted() { return !refused_ && !live::Failed() && presenter_.Wanted(); }
    void PutIn();
    void TakeOut();
    void Refuse(const std::string& why);
    void SeeRooms(std::uint8_t* camera);
    bool DrawDeep(std::uint8_t* camera, const auto& draw);
    bool DrawInside(std::uint8_t* camera, const auto& draw);
    bool PresentPictures(IDirect3DDevice9* device, IDirect3DSurface9* screen, bool up);

    stereo::PresenterD3D9 presenter_;
    headset::Headset headset_;
    stereo::TurnsD3D9 turns_;
    bool made_ = false, in_ = false, refused_ = false;
    IDirect3DDevice9* device_ = nullptr;  // the last presented
    bool begun_ = false;                  // this frame waited for the headset
    bool drawing_ = false;
    struct Frame {
        int slot = 0;
        bool inside = false;
        double shape = 1;  // of what the left lens shows
    };
    std::optional<Frame> frame_;
    // Outside the game the player may turn round or load a save, so the headset faces where they do as they come back.
    void Leave() { body_.reset(), aimDepth_ = {}; }
    std::optional<cu::FQuat4d> body_;
    vr::AimDepth aimDepth_;
    vr::GlassDepth glassDepth_;
    vr::Zoom zoom_;
    bool scopeDown_ = false;  // the scope that is up is not drawn until Present: its glass is
};

// Made on the backend's thread and used on the game's.
std::atomic<Eyes*> g_eyes{nullptr};

double NowMs() { return static_cast<double>(cameraunlock::time::QpcNowMicros()) / 1000; }

// The game's step leaves its frame open on the screen, for the HUD. With that frame still open a second step would draw the
// world, and neither the image space effects that put it on the screen nor the HUD.
void EndFrame() {
    std::uint8_t* const renderer = *reinterpret_cast<std::uint8_t**>(live::A().renderer);
    auto& frame = *reinterpret_cast<std::int32_t*>(renderer + live::L().rendererFrame);
    if (frame == 1) frame = 2;
    reinterpret_cast<void(__cdecl*)()>(live::A().endFrame)();
}

void __fastcall RenderFrame(void* main, void*, void* texture, bool menu, bool third) {
    Eyes& eyes = *g_eyes.load();
    eyes.Draw(texture || menu, [&] { eyes.step(main, texture, menu, third); });
}

template <std::size_t N>
void __fastcall RenderWay(void* main, void*, void* texture, bool third) {
    Eyes& eyes = *g_eyes.load();
    eyes.Draw(texture != nullptr, [&] { eyes.ways[N](main, texture, third); });
}

void __fastcall SeeOccluders(void* scene, void*, void* camera) {
    Eyes& eyes = *g_eyes.load();
    if (camera == live::Camera()) eyes.scene = scene;
    eyes.seeOccluders(scene, camera);
}

std::vector<std::uintptr_t> Hooked() {
    const Addresses& a = live::A();
    std::vector<std::uintptr_t> all{a.renderFrame};
    if (a.renderWays[0]) all.assign(a.renderWays.begin(), a.renderWays.end());
    if (a.seeOccluders) all.push_back(a.seeOccluders);
    return all;
}

void Eyes::Refuse(const std::string& why) {
    if (!std::exchange(refused_, true)) feature::Off("stereo", why);
    presenter_.Fail("3D: " + why);
    headset_.CannotBe(why);
}

void Eyes::PutIn() {
    try {
        if (!std::exchange(made_, true)) {
            const auto& both = live::A().renderWays;
            if (both[0]) {
                hooks::CreateHookOrThrow(both[0], &RenderWay<0>, &ways[0], "a way to draw the world");
                hooks::CreateHookOrThrow(both[1], &RenderWay<1>, &ways[1], "the other way to draw the world");
            } else {
                hooks::CreateHookOrThrow(live::A().renderFrame, &RenderFrame, &step, "the step that draws a frame");
            }
            if (live::A().seeOccluders) hooks::CreateHookOrThrow(live::A().seeOccluders, &SeeOccluders, &seeOccluders, "the test of the occluders");
        }
        for (const std::uintptr_t at : Hooked()) hooks::EnableHookOrThrow(reinterpret_cast<void*>(at), "the drawing of a frame");
    } catch (const std::exception& e) {
        return Refuse(e.what());
    }
    in_ = true;
    log::Line("3d: the game's frame is drawn once for each eye from here");
}

void Eyes::TakeOut() {
    for (const std::uintptr_t at : Hooked())
        if (const auto s = hooks::HookManager::Instance().DisableHook(reinterpret_cast<void*>(at)); s != hooks::HookStatus::Ok)
            log::Line("3d: the hook on the game's frame did not come out (%s); it passes everything on", hooks::HookStatusToString(s));
    in_ = false;
    Leave();
    LetGo();
    headset_.Begin(false);
    headset_.Down();
    presenter_.LetGo();
    log::Line("3d: the game's frame is its own again");
}

void Eyes::LetGo() {
    frame_.reset();
    turns_.LetGo();
    headset_.LetGo9();
}

void Eyes::Draw(bool still, const auto& draw) {
    if (still || drawing_ || !device_ || !in_ || live::Failed()) return draw();
    const bool up = headset_.Begin(!refused_ && presenter_.VrOn());
    begun_ = true;
    if (!up) Leave();
    if (refused_ || stereo::d3d9::Lost(device_)) return draw();
    std::uint8_t* const camera = live::Camera();
    if (!camera) return draw();
    frame_.reset();
    drawing_ = true;
    const bool drawn = up ? DrawInside(camera, draw) : DrawDeep(camera, draw);
    drawing_ = false;
    if (!drawn) draw();
}

// The game keeps which rooms and groups of objects are in view from before the frame is drawn, and leaves out whatever is in one
// that was not. Its own camera's answer is not the eye's, so it is asked again from the camera as it is now.
void Eyes::SeeRooms(std::uint8_t* camera) {
    if (!scene) return;
    void* const world = *reinterpret_cast<void**>(live::A().tesWorld);
    reinterpret_cast<ForgetSeenFn>(live::A().forgetSeen)(world, true, true);
    seeOccluders(scene, camera);
    reinterpret_cast<SeeFn>(live::A().seeRooms)(world, camera);
}

// The frame's two pictures, from the posed camera and from one aside from it. What the game draws after it is the HUD.
bool Eyes::DrawDeep(std::uint8_t* camera, const auto& draw) {
    const std::optional<stereo::Plan> plan = presenter_.Begin(g->profile.stereo.screenM * kUnitsPerMetre);
    if (!plan || !PoseForEyes(camera)) return false;
    float position[3];
    std::memcpy(position, camera + live::L().cameraPosition, sizeof position);
    stereo::Depth depth = plan->depth;
    float x = 0, y = 0;
    if (g->aim.valid && AimOnScreen(g->aim.inCamera, g->aim.tanX, g->aim.tanY, x, y))
        depth = presenter_.AimAt(plan->slot, (x + 1) / 2, (y + 1) / 2, g->aim.inCamera[0]);
    try {
        draw();
        turns_.LeftDone(device_);
        EndFrame();
        PutEyeAside(camera, position, stereo::Separation(depth, 1 / g->aim.tanX));
        SeeRooms(camera);
        draw();
        turns_.RightDone(device_);
        frame_ = Frame{plan->slot};
    } catch (const std::exception& e) {
        if (!stereo::d3d9::Lost(device_)) Refuse(e.what());
    }
    PutEyeAside(camera, position, 0);
    cull_fit::Forget();
    return true;
}

bool Eyes::DrawInside(std::uint8_t* camera, const auto& draw) {
    const vr::View* const lenses = headset_.Now();
    if (!lenses || !HeldInside(g->profile).empty()) {
        Leave();
        return false;
    }
    const Layout& l = live::L();
    float clean[9], position[3], edges[4];
    std::memcpy(clean, camera + l.cameraTransform, sizeof clean);
    std::memcpy(position, camera + l.cameraPosition, sizeof position);
    std::memcpy(edges, camera + l.cameraFrustum, sizeof edges);
    // The eye may carry the rig's share of a lean from before the headset came up.
    const V3 rig = g->rig.Applied();
    g->rig.Stop();
    const float cleanEye[3] = {position[0] - rig.x, position[1] - rig.y, position[2] - rig.z};
    pick::AtFirstCull(camera, clean, cleanEye);

    Vec3 eye;
    Rot rot;
    ToShared(clean, cleanEye, eye, rot);
    const cu::FVector from{eye.x, eye.y, eye.z};
    const cu::FRotator faces{rot.pitch, rot.yaw, rot.roll};
    const cu::FQuat4d base = headset::Base(faces, vr::AimLimitsOf(*lenses), body_);
    body_ = base;
    const headset::Place head = headset::Head(
        *lenses, base, from,
        headset::FromClean(from, headset::Rise(*lenses, base, kCmPerMetre), headset::Lean(*lenses, base, kCmPerMetre), &StandingRise, &StandingLean));
    const std::array<headset::Place, 2> eyes{headset::EyeOf(*lenses, 0, head, kCmPerMetre), headset::EyeOf(*lenses, 1, head, kCmPerMetre)};
    const cu::FRotator looks = cu::QuatToRotator(head.turn);
    g->applier->Stand(headset::HeadOff(looks, faces), headset::kInside);
    float turned[9], unused[3];
    FromShared(eye, {looks.Pitch, looks.Yaw, looks.Roll}, turned, unused);
    head::Turn(clean, turned);

    const V3 ahead = Axis(clean, 0);
    const float farthest = static_cast<float>(vr::kFarAimMetres * kUnitsPerMetre);
    const WorldHit hit = TraceWorld({cleanEye[0], cleanEye[1], cleanEye[2]}, ahead, farthest, false);
    const double along = (hit.queried && hit.blocked ? hit.distance : farthest) * kCmPerUnit;
    const cu::FVector way = cu::QuatRotateVec(cu::QuatFromEulerDeg(faces.Pitch, faces.Yaw, faces.Roll), {1, 0, 0});
    const int slot = headset_.Draw();
    D3DSURFACE_DESC screen{};
    Microsoft::WRL::ComPtr<IDirect3DSurface9> back;
    if (SUCCEEDED(device_->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back))) back->GetDesc(&screen);
    headset_.InsideAt(slot, {0, 0, static_cast<int>(screen.Width), static_cast<int>(screen.Height)});
    // Nothing is aimed in a conversation, which the player stays inside for.
    if (HeldBy(g->profile).empty()) headset_.MarkAt(slot, headset::AimMarks(eyes, from, way, kCmPerMetre, along, aimDepth_, NowMs()));

    std::uint8_t* const scope = crosshair::ScopeUp();
    const double setting = g->profile.zoom.base ? live::Number(*g->profile.zoom.base).value_or(0) : 0;
    const double times = zoom_.Update(SettingFovOfFrustum(edges[2]), scope != nullptr, live::Aiming(), NowMs(), setting);
    bool glass = headset_.KeepsGlass(times > 1);
    if (glass) {
        const double depth = glassDepth_.Update(static_cast<float>(along / kCmPerMetre), NowMs()) * kCmPerMetre;
        const cu::FVector aimed{from.X + way.X * depth, from.Y + way.Y * depth, from.Z + way.Z * depth};
        auto seen = headset::GlassAt(eyes, head.at, aimed, cu::QuatFromEulerDeg(faces.Pitch, faces.Yaw, faces.Roll), kCmPerMetre);
        glass = seen[0].shown;
        for (vr::Glass& one : seen) one.cross = true;
        if (glass) headset_.GlassAt(slot, seen);
    }
    // The game would draw the world inside its scope alone. Its scope itself is drawn after this step, over the HUD's layer.
    if (scope) *scope = 0;

    const auto put = [&](std::size_t i) {
        const cu::FRotator way = cu::QuatToRotator(eyes[i].turn);
        float matrix[9], at[3];
        FromShared({eyes[i].at.X, eyes[i].at.Y, eyes[i].at.Z}, {way.Pitch, way.Yaw, way.Roll}, matrix, at);
        const vr::Edges e = headset::EdgesOf(lenses->eyes[i].fov);
        const float lens[4] = {e.left, e.right, e.up, e.down};
        PutEyeInside(camera, clean, cleanEye, matrix, at, lens);
        SeeRooms(camera);
    };
    const vr::Edges left = headset::EdgesOf(lenses->eyes[0].fov);
    try {
        if (glass) {
            // From the clean eye along the clean aim: nothing of the head goes into it.
            const float across = vr::GlassLens(times), square[4] = {-across, across, across, -across};
            turns_.MagnifiedBegins(device_);
            PutEyeInside(camera, clean, cleanEye, clean, cleanEye, square);
            SeeRooms(camera);
            draw();
            turns_.MagnifiedDone(device_, static_cast<UINT>(vr::GlassPixels(*lenses)));
            EndFrame();
        }
        put(0);
        draw();
        turns_.LeftDone(device_);
        EndFrame();
        put(1);
        draw();
        turns_.RightDone(device_);
        frame_ = Frame{slot, true, (left.right - left.left) / (left.up - left.down)};
    } catch (const std::exception& e) {
        if (!stereo::d3d9::Lost(device_)) Refuse(e.what());
    }
    TakeEyesOff(camera, clean, position, edges);
    // The picture of a save is drawn from the game's camera, with no answer asked for before it.
    SeeRooms(camera);
    if (scope && glass) scopeDown_ = true;
    else if (scope) *scope = 1;
    return true;
}

bool Eyes::Present(IDirect3DDevice9* device) {
    device_ = device;
    scene = nullptr;
    if (std::exchange(scopeDown_, false)) crosshair::PutScopeUp();
    if (const bool wanted = Wanted(); wanted != in_) wanted ? PutIn() : TakeOut();
    if (!in_) return false;
    const bool begun = std::exchange(begun_, false);
    if (!begun) headset_.Look(!refused_ && presenter_.VrOn());
    const bool up = headset_.Up() && headset_.KeepsTime(begun);
    // A menu over a still picture and a loading screen come here with no world drawn.
    if (!headset_.Up() || !HeldInside(g->profile).empty()) Leave();
    Microsoft::WRL::ComPtr<IDirect3DSurface9> screen;
    if (FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &screen))) return false;
    try {
        return PresentPictures(device, screen.Get(), up);
    } catch (const std::exception& e) {
        // What a lost device refuses comes right with the reset that follows.
        if (!stereo::d3d9::Lost(device)) Refuse(e.what());
    }
    return false;
}

bool Eyes::PresentPictures(IDirect3DDevice9* device, IDirect3DSurface9* screen, bool up) {
    const auto pictures = turns_.Presenting(device);
    const std::optional<Frame> frame = std::exchange(frame_, std::nullopt);
    const bool whole = pictures && frame;
    const bool inside = whole && frame->inside;
    const bool deep = whole && !inside && !up && presenter_.Failure().empty();
    if (deep) {
        crosshair::Show(device, pictures->hud);
        presenter_.TookAll(device, pictures->eyes, pictures->hud, frame->slot);
    } else if (whole) {
        // The window has the left eye's, and so has a frame that was still drawn the other way as the headset came or went.
        D3DSURFACE_DESC desc;
        stereo::d3d9::Check(screen->GetDesc(&desc), "GetDesc (the screen)");
        const LONG width = static_cast<LONG>(desc.Width), height = static_cast<LONG>(desc.Height);
        const vr::Cut cut = vr::CutForWindow(width, height, inside ? frame->shape : static_cast<double>(width) / height);
        if (up && inside) {
            if (!headset_.Shows()) presenter_.LetGo();
            headset_.Show(device, pictures->hud, pictures->eyes, frame->slot, headset_.ThroughGlass(frame->slot) ? pictures->magnified : nullptr);
        }
        turns_.ShowLeft({cut.left, cut.top, cut.right, cut.bottom});
    }
    if (up) {
        if (!whole && !stereo::d3d9::Lost(device)) {
            // Both hand their pictures to HeadStart by the same name.
            if (!headset_.Shows()) presenter_.LetGo();
            headset_.Show(device, screen, nullptr, 0);
        }
        if (inside) {
            crosshair::Inside();
        } else {
            const std::string held = HeldInside(g->profile);
            g->applier->Stand({}, held.empty() ? headset::kInsideFlat : held);
        }
        return inside;
    }
    headset_.Down();
    if (!whole) crosshair::Show(device);
    presenter_.Present(device, {});
    return true;
}

}  // namespace

void Install(std::wstring settingsFile) {
    // Its menus have a pointer of their own. Windows' is over the window all the same, as whatever it was at the start.
    stereo::GameDrawsPointer();
    g_eyes = new Eyes(std::move(settingsFile));
}

bool HeadsetUp() {
    const Eyes* const eyes = g_eyes.load();
    return eyes && eyes->HeadsetUp();
}

bool Present(IDirect3DDevice9* device) {
    Eyes* const eyes = g_eyes.load();
    return eyes && eyes->Present(device);
}

void LetGo() {
    if (Eyes* const eyes = g_eyes.load()) eyes->LetGo();
}

}  // namespace uht::gamebryo::view::eyes
