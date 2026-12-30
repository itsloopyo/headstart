// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_eyes.h"

#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <exception>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/process_memory.h>
#include <cameraunlock/memory/safe_memory.h>

#include "aim_marker_overlay.h"
#include "creation_aim_depth.h"
#include "creation_history.h"
#include "creation_movies.h"
#include "creation_screen.h"
#include "creation_view.h"
#include "feature_log.h"
#include "node_math.h"
#include "pose_applier.h"
#include "stereo/stereo_presenter.h"
#include "stereo/stereo_split_d3d11.h"
#include "vr/headset.h"

namespace uht::creation::eyes {
namespace {

namespace log = cameraunlock::logging;
namespace hooks = cameraunlock::hooks;
using Microsoft::WRL::ComPtr;

using BeginFn = void (*)();
using DrawFn = void (*)(void* self, int marker);
using FrustumFn = void (*)(void* camera, float fov, float nearPlane, float farPlane, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t,
                           std::uintptr_t);
using FinishFn = void (*)();
using SearchFn = void (*)(void* manager, void* camera);
using HudFn = void (*)(int target);
using SignalFn = std::uintptr_t (*)(std::uint32_t event);
using SafeFn = std::uintptr_t (*)(bool drawing);
using MovieFn = float (*)(void* movie, float seconds, std::uint32_t catchUp, bool capture);
using ShadeFn = void (*)(void* menu, float seconds, void* more);
using PointerFn = void* (*)(void* queue, std::int32_t type, std::int32_t button, std::int32_t x, std::int32_t y, float wheel, std::int32_t key);
using RayFn = bool (*)(const void* camera, std::int32_t x, std::int32_t y, float* from, float* way, float width, float height);
using MenuFn = void (*)(void* menu, int target);
using HistoryFn = std::uintptr_t (*)(void* effect, std::uintptr_t from, std::uintptr_t to);

// Nothing nearer than this along the aim is what it lands on: it is the player's own hands.
constexpr double kNearestAimMetres = 0.75;
// The view after the two eyes', of what a scope magnifies.
constexpr std::size_t kGlass = 2;

void Check(HRESULT hr, const char* what) {
    if (FAILED(hr)) throw std::runtime_error(std::string("3D: ") + what + " failed (" + std::to_string(static_cast<unsigned long>(hr)) + ")");
}

// The engine's array of the views it draws: each one's matrices now and as the last frame had them.
struct ViewArray {
    std::uint8_t* data;
    std::uint32_t room, unused, count;
};

Movies::Size AsSigned(const std::array<UINT, 2>& size) { return {static_cast<std::int32_t>(size[0]), static_cast<std::int32_t>(size[1])}; }

// What stands in for the functions that draw the HUD while an eye is finished, and which of them were called.
std::array<bool, 3> g_hudLeft{};
template <std::size_t I>
void LeaveHud(int) {
    g_hudLeft[I] = true;
}
constexpr std::array<HudFn, 3> kLeaveHud{&LeaveHud<0>, &LeaveHud<1>, &LeaveHud<2>};

class Eyes {
public:
    Eyes(const Layout& layout, Orientation orientation, const Found& found, std::uintptr_t base, double screenUnits, const std::wstring& settingsFile)
        : L_(layout),
          o_(orientation),
          found_(found),
          update_(reinterpret_cast<UpdateFn>(base + found.passes.update)),
          begin_(found.passes.begin ? reinterpret_cast<BeginFn>(base + found.passes.begin) : nullptr),
          armsEye_(reinterpret_cast<float*>(base + found.passes.armsEye)),
          armsCamera_(reinterpret_cast<void**>(base + found.passes.armsCamera)),
          views_(reinterpret_cast<ViewArray*>(base + found.passes.viewState + found.passes.viewsAt)),
          base_(base),
          screenUnits_(screenUnits),
          presenter_(settingsFile, {false, false}, &uht::view::PresentOurOwn),
          size_(found.screen, found.lightTiles, base) {
        if (found.history) histories_.emplace(*found.history, base);
        if (found.movies) movies_.emplace(*found.movies, base);
        if (found.lightGrids) lightGrids_.emplace(*found.lightGrids, base);
        if (found.lightShafts) lightShafts_.emplace(*found.lightShafts, base);
    }

    // A few times a second, on a thread of ours.
    void Look();
    void Draw(void* self, int marker);
    void SetFrustum(void* camera);
    std::uintptr_t FrameStarts(void* renderer, int window);
    std::uintptr_t DrawHistory(void* effect, std::uintptr_t from, std::uintptr_t to);
    // Whether the picture that the engine is about to bring to the back buffer is there already, for each eye.
    bool Finished() { return std::exchange(finished_, false); }
    // The HUD that was left out of the eyes, over them.
    void DrawHud();
    void SetSearch(void* manager, void* camera);
    // Whether what the drawing tells the engine's other threads is kept from them, as it is the first eye's.
    bool Holds(bool isSafe, std::uint32_t with) {
        const DWORD thread = GetCurrentThreadId();
        if (thread == holder_) {
            held_.push_back({isSafe, with});
            return true;
        }
        if (thread == teller_)
            if (const auto same = std::find_if(held_.begin(), held_.end(), [&](const Told& t) { return t.isSafe == isSafe && t.with == with; }); same != held_.end())
                held_.erase(same);
        return false;
    }
    void MovieShown(void* movie) { movies_->Shown(movie, shading_); }
    // The menu's movie is shown within this.
    void ShowShade(void* menu, float seconds, void* more) {
        shading_ = *static_cast<const std::uintptr_t*>(menu) == base_ + found_.movies->shade;
        shadeOriginal(menu, seconds, more);
        shading_ = false;
    }
    std::array<std::int32_t, 2> Pointer(std::int32_t x, std::int32_t y) { return movies_->Pointer(x, y); }
    void DrawMenu(MenuFn draw, void* menu, int target);
    bool PointerRay(const void* camera, std::int32_t x, std::int32_t y, float* from, float* way, float width, float height);
    bool Present(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const uht::view::Mark& mark);

    // The views of a frame have one search, and the first of them has told the lamps what it found. What the others add to that is
    // the same again, and stays until the next frame's first.
    void TellSight() {
        if (!twice_ || eye_ == 0) sightTellerOriginal();
    }

    bool HeadsetUp() const { return in_ && Up(); }
    // Whether the view being drawn has a lens' edges, the arms' as well as the world's.
    bool ThroughLens() const { return twice_ && edges_; }
    const vr::View* FrameBegins();
    // The same, by the thread that is `drawing` the frame or by the one that places its camera.
    const vr::View* Begins(bool drawing);
    // The thread that draws, before it goes by where the player stands.
    void TakeStanding();
    void Stand(const Standing& standing) {
        const std::lock_guard<std::mutex> hold(frameLock_);
        next_ = standing;
        nextAhead_ = worldDrawn_;
    }
    // Where the player stands in the frame whose camera was placed last. Any thread.
    std::optional<Standing> Stands() const {
        const std::lock_guard<std::mutex> hold(frameLock_);
        return next_ ? next_ : standing_;
    }
    bool Inside() const { return Stands() || wasInside_; }
    // The edges that the game's camera would have in its window, which is how wide a flat view is drawn in the headset.
    std::optional<std::array<float, 4>> WindowsEdges(const std::array<float, 4>& edges) const {
        return in_ && Up() && Cropped() ? std::optional(AsInWindow(edges)) : std::nullopt;
    }
    double Shape() const { return screenDesc_.Height ? static_cast<double>(screenDesc_.Width) / screenDesc_.Height : 16.0 / 9; }

    DrawFn drawOriginal = nullptr;
    FrustumFn frustumOriginal = nullptr;
    HistoryFn historyOriginal = nullptr;
    Screen::FrameFn frameOriginal = nullptr;
    FinishFn finishOriginal = nullptr;
    SearchFn searchOriginal = nullptr;
    void (*sightTellerOriginal)() = nullptr;
    SignalFn signalOriginal = nullptr;
    SafeFn safeOriginal = nullptr;
    MovieFn movieOriginal = nullptr;
    ShadeFn shadeOriginal = nullptr;
    PointerFn pointerOriginal = nullptr;
    RayFn rayOriginal = nullptr;
    std::array<MenuFn, 2> menuOriginal{};

private:
    bool Up() const { return headset_.Up() && !gone_; }
    void PutIn();
    void TakeOut();
    void Refuse(const std::string& why);
    bool Prepare();
    // The game's camera as it was before the eyes were drawn.
    struct Camera {
        std::uintptr_t node = 0;
        Transform world, parent;
        std::uintptr_t root = 0;
        std::array<float, 3> rootAt{};  // in the root's local
        std::uint8_t localRaw[0x40], worldRaw[0x40], frustumRaw[0x18];
        float zNear = 0, zFar = 0;
    };
    // One eye: where its camera is, how far that is from where the arms' would be, and its own edges.
    struct Eye {
        const Transform* at = nullptr;
        std::array<double, 3> arms{};
        const std::array<float, 4>* edges = nullptr;
    };
    // Around the drawing of both eyes, whether or not something is refused half way. The engine lets its other threads change
    // the world as soon as it is done with drawing it, by events that it sets on its way through: after the first eye, things
    // would be taken from one node and hung under another while the next view is culled, and one that is met twice ends in a
    // list of passes that has no end. So what the views before the last tell them is kept, and the last tells them as it goes on.
    class Borrowed {
    public:
        Borrowed(Eyes& eyes, const Camera& camera) : eyes_(eyes), camera_(camera) {}
        ~Borrowed() {
            eyes_.PutBack(camera_);
            eyes_.TellHeld();
        }
        Borrowed(const Borrowed&) = delete;
        Borrowed& operator=(const Borrowed&) = delete;

    private:
        Eyes& eyes_;
        const Camera& camera_;
    };
    std::optional<Camera> ReadCamera() const;
    bool DrawDeep(void* self, int marker);
    bool DrawInside(void* self, int marker);
    bool DrawFlat(void* self, int marker);
    void DrawEye(void* self, int marker, std::size_t eye, const Camera& camera, const Eye& drawn);
    void DrawGlass(void* self, int marker, const Camera& camera, double along);
    void PutBack(const Camera& camera);
    void KeepBefore();
    void TellHeld();
    void HudFromHere();
    // How far along the clean aim what it meets was drawn, in the game's units, with a look at it in the picture just drawn.
    double AimedAt(const Camera& camera, const Transform& eye, const std::array<float, 4>& edges, const Transform& clean);
    void Place(std::uintptr_t node, const Transform& parent, const Transform& world);
    bool Cropped() const { return begin_ && movies_ && movies_->Shape() > Shape(); }
    std::array<float, 4> AsWideAsWindow(const std::array<float, 4>& edges) const;
    std::array<float, 4> AsInWindow(const std::array<float, 4>& edges) const;
    bool IsMenuCamera(std::uintptr_t node) const;
    bool IsSheet(const void* menu) const;
    void WindowsWidth(std::uintptr_t node);
    void KeepLock(bool keep);
    void ArmsAside();
    void ArmsBack();
    void BeginAgain();
    void Finish();
    void KeepViews(std::size_t eye);
    void PutViews(std::size_t eye);
    void Take(UINT eye);
    void TakeGlass();
    void LetGoOfGlass();
    void Say(const Transform& clean);

    const Layout L_;
    const Orientation o_;
    const Found found_;
    const UpdateFn update_;
    const BeginFn begin_;
    float* const armsEye_;
    void** const armsCamera_;
    ViewArray* const views_;
    const std::uintptr_t base_;
    const double screenUnits_;
    std::vector<std::uintptr_t> hooked_;

    stereo::PresenterD3D11 presenter_;
    headset::Headset headset_;
    stereo::SplitD3D11 split_;
    std::atomic<bool> refused_{false}, in_{false};
    std::atomic<DWORD> holder_{0}, teller_{0};  // the thread that is drawing the first eye, and the second
    std::atomic<bool> gone_{false};  // the headset, in frames that draw no world, where nothing else finds it out
    std::atomic<DWORD> drawer_{0};  // the thread that is in the drawing of a frame, or 0
    std::mutex hold_;  // over a frame drawn twice, and over the hooks going out
    bool made_ = false, composes_ = false;

    // The game's own thread only, which draws and presents.
    ID3D11DeviceContext* context_ = nullptr;
    ID3D11Texture2D* screen_ = nullptr;  // for its address: it is only looked at while the frame it was presented in is the last
    D3D11_TEXTURE2D_DESC screenDesc_{};
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11Texture2D> eyes_;
    ComPtr<ID3D11RenderTargetView> eyesView_;
    // What a scope magnifies, as large as it was drawn and half as large.
    ComPtr<ID3D11Texture2D> glassDrawn_, glass_;
    ComPtr<ID3D11ShaderResourceView> glassRead_;
    std::array<std::vector<std::uint8_t>, 1 + kMoreViews> kept_;
    std::optional<Histories> histories_;
    std::optional<LightGrids> lightGrids_;
    std::optional<LightShafts> lightShafts_;
    struct Told {
        bool isSafe;
        std::uint32_t with;
        bool operator==(const Told&) const = default;
    };
    std::vector<Told> held_, before_;  // of the views so far, and of the left eye while the scope's is drawn
    std::optional<Movies> movies_;
    static inline thread_local bool shading_ = false;
    // The menus' own cameras while they are drawn, and the edges the game gave them, for who asks where the pointer is meanwhile.
    struct MenuCamera {
        std::uintptr_t node;
        std::array<float, 4> edges;
    };
    std::vector<MenuCamera> menuCameras_;
    std::mutex menuLock_;
    bool movieStays_ = false;  // its hook is in while 3D and VR are off
    Screen size_;
    ComPtr<ID3D11Texture2D> notShown_;  // the picture in place of the window's that could not be brought there
    std::optional<std::uint8_t> lock_;  // the frame lock's own value while the headset is up
    std::size_t eye_ = 0;
    std::array<float, 3> armsBy_{};               // the eye being drawn is this far from the game's own camera
    std::optional<std::array<float, 3>> armsAt_;  // what was written there for it
    std::uintptr_t node_ = 0;
    const std::array<float, 4>* edges_ = nullptr;  // of the eye being drawn, where they are not the game's
    bool flat_ = false;  // the view being drawn is the headset's flat one
    AimDepth aimDepth_;
    bool looks_ = true;
    vr::AimDepth aimEase_;
    vr::GlassDepth glassEase_;
    int slot_ = 0;
    // Fallout 4 places the camera of a frame on another thread than draws it, as soon as the world of the one before is drawn. That
    // may be ahead of that one's Present, which must not take it for its own.
    mutable std::mutex frameLock_;  // guards the six below
    std::optional<Standing> standing_;         // of the frame that is drawn, and only the thread that draws changes it
    std::optional<Standing> next_;             // of the frame whose world is drawn next
    bool nextAhead_ = false;                   // it was placed ahead of the last one's Present
    bool begun_ = false, worldDrawn_ = false;  // of this frame
    bool nextBegun_ = false;
    bool inside_ = false;                  // of this frame
    bool wasInside_ = false;               // of the last
    bool twice_ = false, said_ = false, noGlassLight_ = false;
    bool reached_ = false;  // the engine has drawn a world for this view
    bool finished_ = false;  // both eyes are on the back buffer, ahead of the engine bringing its picture there
    double apart_ = 0;       // the eyes of the last frame in 3D, in the game's units; 0 where there was none
    bool holds_ = false;    // pictures for the eyes, or some of them
    bool paired_ = false, saidMore_ = false;  // both eyes were drawn since the last Present
};

Eyes* g = nullptr;

void DrawDetour(void* self, int marker) { g->Draw(self, marker); }

void FrustumDetour(void* camera, float fov, float nearPlane, float farPlane, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d,
                   std::uintptr_t e) {
    g->frustumOriginal(camera, fov, nearPlane, farPlane, a, b, c, d, e);
    g->SetFrustum(camera);
}

std::uintptr_t HistoryDetour(void* effect, std::uintptr_t from, std::uintptr_t to) { return g->DrawHistory(effect, from, to); }

void FinishDetour() {
    if (g->Finished()) g->DrawHud();
    else g->finishOriginal();
}

void SearchDetour(void* manager, void* camera) { g->SetSearch(manager, camera); }

void SightTellerDetour() { g->TellSight(); }

std::uintptr_t SignalDetour(std::uint32_t event) { return g->Holds(false, event) ? 0 : g->signalOriginal(event); }

std::uintptr_t SafeDetour(bool drawing) { return g->Holds(true, drawing) ? 0 : g->safeOriginal(drawing); }

float MovieDetour(void* movie, float seconds, std::uint32_t catchUp, bool capture) {
    g->MovieShown(movie);
    return g->movieOriginal(movie, seconds, catchUp, capture);
}

void ShadeDetour(void* menu, float seconds, void* more) { g->ShowShade(menu, seconds, more); }

void* PointerDetour(void* queue, std::int32_t type, std::int32_t button, std::int32_t x, std::int32_t y, float wheel, std::int32_t key) {
    const std::array<std::int32_t, 2> at = g->Pointer(x, y);
    return g->pointerOriginal(queue, type, button, at[0], at[1], wheel, key);
}

template <std::size_t I>
void MenuDetour(void* menu, int target) {
    g->DrawMenu(g->menuOriginal[I], menu, target);
}

bool RayDetour(const void* camera, std::int32_t x, std::int32_t y, float* from, float* way, float width, float height) {
    return g->PointerRay(camera, x, y, from, way, width, height);
}

std::uintptr_t FrameDetour(void* renderer, int window) { return g->FrameStarts(renderer, window); }

bool PresentFrame(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const uht::view::Mark& mark) {
    return g->Present(device, context, screen, mark);
}

void Eyes::Refuse(const std::string& why) {
    if (refused_.exchange(true)) return;
    feature::Off("stereo", why);
    presenter_.Fail("3D: " + why);
    headset_.CannotBe(why);
}

void Eyes::Look() {
    const bool wanted = !refused_ && presenter_.Wanted();
    if (wanted == in_) return;
    // The game goes back to its window's size in a frame of its own.
    const std::lock_guard<std::mutex> hold(hold_);
    if (!wanted && size_.Changed()) return;
    if (wanted) PutIn();
    else TakeOut();
}

void Eyes::PutIn() {
    try {
        auto& hm = hooks::HookManager::Instance();
        if (!made_) {
            const auto make = [&](std::uint32_t rva, auto detour, auto* original, const char* what) {
                hooks::CreateHookOrThrow(base_ + rva, reinterpret_cast<void*>(detour), original, what);
                hooked_.push_back(base_ + rva);
            };
            make(found_.passes.draw, &DrawDetour, &drawOriginal, "what draws the world's view");
            make(found_.passes.setFrustum, &FrustumDetour, &frustumOriginal, "what sets a camera's frustum");
            if (found_.passes.finish) make(found_.passes.finish, &FinishDetour, &finishOriginal, "what brings the picture to the back buffer");
            if (found_.search) make(found_.search, &SearchDetour, &searchOriginal, "what sets the search for what is in sight going");
            if (found_.sightTeller) make(found_.sightTeller, &SightTellerDetour, &sightTellerOriginal, "what tells lamps whether they are in sight");
            make(found_.signals.signal, &SignalDetour, &signalOriginal, "what tells the engine's threads how far the drawing is");
            if (found_.signals.safe) make(found_.signals.safe, &SafeDetour, &safeOriginal, "what marks a thread as drawing");
            if (histories_ && !histories_->OverView()) make(found_.history->draw, &HistoryDetour, &historyOriginal, "temporal anti-aliasing");
            if (!histories_)
                log::Line("3d: what temporal anti-aliasing keeps from frame to frame was not found (%s), so it mixes the two eyes; turn it off in the game",
                           found_.noHistory.c_str());
            make(found_.screen.frame, &FrameDetour, &frameOriginal, "what starts a frame");
            if (movies_) make(found_.movies->shown, &MovieDetour, &movieOriginal, "what shows a menu's movie");
            if (movies_ && found_.movies->shade) make(found_.movies->shadeShown, &ShadeDetour, &shadeOriginal, "what shows the shade over the picture");
            if (movies_ && found_.movies->tells) make(found_.movies->tells, &PointerDetour, &pointerOriginal, "what tells the menus of the pointer");
            if (movies_ && found_.movies->ray) make(found_.movies->ray, &RayDetour, &rayOriginal, "what finds what the pointer is on");
            if (movies_ && found_.menuCameras) {
                make(found_.menuCameras->draws[0], &MenuDetour<0>, &menuOriginal[0], "what draws a menu with something solid in it");
                make(found_.menuCameras->draws[1], &MenuDetour<1>, &menuOriginal[1], "what draws a menu with something solid in it");
            }
            made_ = true;
        }
        for (const std::uintptr_t at : hooked_) {
            if (movieStays_ && at == base_ + found_.movies->shown) continue;
            if (const auto s = hm.EnableHook(reinterpret_cast<void*>(at)); s != hooks::HookStatus::Ok && s != hooks::HookStatus::ErrorEnabled)
                throw std::runtime_error(std::string("a hook that 3D needs did not go in: ") + hooks::HookStatusToString(s));
        }
        if (!std::exchange(composes_, true)) uht::view::ComposeD3D11Frames(&PresentFrame);
    } catch (const std::exception& e) {
        Refuse(e.what());
        for (const std::uintptr_t at : hooked_) hooks::HookManager::Instance().DisableHook(reinterpret_cast<void*>(at));
        return;
    }
    in_ = true;
    log::Line("3d: the world's view is drawn once for each eye from here");
}

void Eyes::TakeOut() {
    auto& hm = hooks::HookManager::Instance();
    for (const std::uintptr_t at : hooked_) {
        // A menu that is closed now is given the window's size back when it is next shown.
        if (movies_ && movies_->Changed() && at == base_ + found_.movies->shown) {
            movieStays_ = true;
            continue;
        }
        if (const auto s = hm.DisableHook(reinterpret_cast<void*>(at)); s != hooks::HookStatus::Ok)
            log::Line("3d: a hook did not come out (%s); it passes everything on", hooks::HookStatusToString(s));
    }
    in_ = false;
    apart_ = 0;
    // No frame's start may come after the headset is off to do it.
    KeepLock(true);
    log::Line("3d: the world's view is the game's own again");
}

const vr::View* Eyes::FrameBegins() {
    return Begins(false);
}

const vr::View* Eyes::Begins(bool drawing) {
    bool begins;
    {
        const std::lock_guard<std::mutex> hold(frameLock_);
        begins = !std::exchange(worldDrawn_ && !drawing ? nextBegun_ : begun_, true);
    }
    if (begins) headset_.Begin(in_ && !refused_ && presenter_.VrOn()), gone_ = false;
    return Up() ? headset_.Now() : nullptr;
}

void Eyes::TakeStanding() {
    const std::lock_guard<std::mutex> hold(frameLock_);
    if (next_ && !worldDrawn_) standing_ = std::exchange(next_, std::nullopt);
}

std::uintptr_t Eyes::FrameStarts(void* renderer, int window) {
    const std::lock_guard<std::mutex> hold(hold_);
    if (window == 0) {
        const vr::View* const view = Up() && !refused_ ? headset_.Now() : nullptr;
        if (view) size_.Want(view->width, view->height);
        else if (!Up() || refused_) size_.Want(0, 0);
        KeepLock(!view && (!Up() || refused_));
    }
    const std::uintptr_t result = size_.FrameStarts(renderer, window, frameOriginal);
    if (movies_) movies_->SizeIs(AsSigned(size_.Drawn()), AsSigned(size_.Window()));
    // A back buffer made anew is known from its own Present on.
    if (window == 0 && context_ && !size_.Has(renderer, screen_, screenDesc_.Width, screenDesc_.Height)) context_ = nullptr;
    return result;
}

// The headset asks for more frames than the game lets itself draw.
void Eyes::KeepLock(bool keep) {
    if (!found_.frameLock || keep == !lock_) return;
    auto* const lock = reinterpret_cast<std::uint8_t*>(base_ + found_.frameLock);
    if (keep) *lock = *std::exchange(lock_, std::nullopt);
    else lock_ = std::exchange(*lock, std::uint8_t{0});
}

void Eyes::Draw(void* self, int marker) {
    const std::lock_guard<std::mutex> hold(hold_);
    twice_ = reached_ = finished_ = false;
    drawer_ = GetCurrentThreadId();
    bool drawn = false;
    try {
        if (in_ && !refused_) {
            Begins(true);
            TakeStanding();
            if (Prepare()) drawn = Up() ? DrawInside(self, marker) || DrawFlat(self, marker) : DrawDeep(self, marker);
            finished_ = drawn && finishOriginal;
            if (drawn && std::exchange(paired_, true) && !std::exchange(saidMore_, true)) log::Line("3d: the game draws its world more than once for a picture");
        }
    } catch (const std::exception& e) {
        Refuse(e.what());
        drawn = reached_;
    }
    twice_ = false;
    if (!drawn) drawOriginal(self, marker);
    drawer_ = 0;
    {
        const std::lock_guard<std::mutex> frames(frameLock_);
        worldDrawn_ = true;
    }
    // The game's own thread may have set its camera while this one put it back, and does not set it again until it moves.
    if (const std::uintptr_t node = in_ && !refused_ && Up() ? view::Node() : 0; node && view::EdgesAreSet(node)) UpdateNode(update_, node);
}

// The picture of both eyes, once a Present has shown what the game draws with.
bool Eyes::Prepare() {
    if (!context_) return false;
    holds_ = true;
    D3D11_TEXTURE2D_DESC have{};
    if (eyes_) eyes_->GetDesc(&have);
    if (!eyes_ || have.Width != screenDesc_.Width * 2 || have.Height != screenDesc_.Height || have.Format != screenDesc_.Format) {
        eyesView_.Reset(), eyes_.Reset();
        const CD3D11_TEXTURE2D_DESC desc(screenDesc_.Format, screenDesc_.Width * 2, screenDesc_.Height, 1, 1, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
        Check(device_->CreateTexture2D(&desc, nullptr, &eyes_), "CreateTexture2D (both eyes)");
        Check(device_->CreateRenderTargetView(eyes_.Get(), nullptr, &eyesView_), "CreateRenderTargetView (both eyes)");
        split_.Watch(eyes_.Get());
    }
    return split_.Ready();
}

std::optional<Eyes::Camera> Eyes::ReadCamera() const {
    const cameraunlock::memory::ProcessMemory mem;
    Camera c;
    c.node = view::Node();
    c.root = c.node ? mem.Ptr(c.node + L_.parent) : 0;
    if (!c.root || !ReadTransform(mem, c.node + L_.world, L_.storage, c.world) || !ReadTransform(mem, c.root + L_.world, L_.storage, c.parent) ||
        !mem.Read(c.root + L_.local + TranslateAt(L_.storage), c.rootAt.data(), sizeof c.rootAt) ||
        !mem.Read(c.node + L_.local, c.localRaw, L_.transformSize) || !mem.Read(c.node + L_.world, c.worldRaw, L_.transformSize) ||
        !mem.Read(c.node + L_.frustum, c.frustumRaw, sizeof c.frustumRaw))
        return std::nullopt;
    std::memcpy(&c.zNear, c.frustumRaw + 0x10, 4);
    std::memcpy(&c.zFar, c.frustumRaw + 0x14, 4);
    return c;
}

bool Eyes::DrawDeep(void* self, int marker) {
    const view::Shot shot = view::LastShot();
    const std::optional<Camera> camera = shot.valid && shot.right > 0 ? ReadCamera() : std::nullopt;
    const std::optional<stereo::Plan> plan = camera ? presenter_.Begin(screenUnits_) : std::nullopt;
    if (!plan) return false;
    double right[3];
    Axis(camera->world.rot, o_, 2, right);
    slot_ = plan->slot;
    const Borrowed borrowed(*this, *camera);
    twice_ = true;
    DrawEye(self, marker, 0, *camera, {});
    if (!std::exchange(said_, true)) Say(shot.clean);

    // As wide as the picture is, whatever the game's own numbers were read before.
    std::array<float, 4> edges;
    std::memcpy(edges.data(), reinterpret_cast<const void*>(camera->node + L_.frustum), sizeof edges);
    const double along = AimedAt(*camera, camera->world, edges, shot.clean);
    stereo::Depth depth = plan->depth;
    double ahead[3], up[3], way[3];
    Axis(camera->world.rot, o_, 0, ahead);
    Axis(camera->world.rot, o_, 1, up);
    Axis(shot.clean.rot, o_, 0, way);
    std::array<double, 3> at{};
    for (int k = 0; k < 3; ++k) {
        const double off = shot.clean.t[k] + way[k] * along - camera->world.t[k];
        at[0] += off * right[k], at[1] += off * up[k], at[2] += off * ahead[k];
    }
    if (at[2] > 1)
        depth = presenter_.AimAt(plan->slot, static_cast<float>((at[0] / at[2] - edges[0]) / (edges[1] - edges[0])),
                                 static_cast<float>((edges[2] - at[1] / at[2]) / (edges[2] - edges[3])), at[2]);

    const double apart = apart_ = stereo::Separation(depth, 1 / shot.right);
    Transform there = camera->world;
    Eye eye{&there};
    for (int k = 0; k < 3; ++k) there.t[k] += eye.arms[k] = right[k] * apart;
    DrawEye(self, marker, 1, *camera, eye);
    HudFromHere();
    return true;
}

bool Eyes::DrawInside(void* self, int marker) {
    const std::optional<Camera> camera = standing_ && headset_.Now() ? ReadCamera() : std::nullopt;
    if (!camera) return false;
    const Standing& s = *standing_;
    slot_ = headset_.DrawWithHud();
    const Borrowed borrowed(*this, *camera);
    twice_ = inside_ = true;
    const auto eye = [&](std::size_t i) {
        Eye e{&s.eyes[i].at, {}, &s.eyes[i].edges};
        for (int k = 0; k < 3; ++k) e.arms[k] = s.eyes[i].at.t[k] - s.clean.t[k];
        DrawEye(self, marker, i, *camera, e);
    };
    eye(0);
    if (!std::exchange(said_, true)) Say(s.clean);
    const double cm = 100 / L_.unitsPerMetre;
    const double along = AimedAt(*camera, s.eyes[0].at, s.eyes[0].edges, s.clean) * cm;
    headset_.MarkAt(slot_, headset::AimMarks(s.places, s.from, s.way, 100, along, aimEase_, static_cast<double>(uht::view::SteadyNowUs()) / 1000));
    headset_.InsideAt(slot_, {0, 0, static_cast<int>(screenDesc_.Width), static_cast<int>(screenDesc_.Height)});
    if (headset_.KeepsGlass(s.times > 1)) DrawGlass(self, marker, *camera, along);
    eye(1);
    HudFromHere();
    return true;
}

// The engine keeps what a view has up and down and cuts its sides to the picture's shape. At a headset's that loses half of what
// a flat view shows, the left of the Pip-Boy with it, so it is given all of the window's width, and more above and below.
bool Eyes::DrawFlat(void* self, int marker) {
    if (!Cropped()) return false;
    const std::optional<Camera> camera = ReadCamera();
    if (!camera) return false;
    flat_ = true;
    const Borrowed borrowed(*this, *camera);
    twice_ = true;
    DrawEye(self, marker, 0, *camera, {&camera->world});
    return true;
}

// What the scope magnifies, from the game's own camera, which the head has no part in. `along` in cm.
void Eyes::DrawGlass(void* self, int marker, const Camera& camera, double along) {
    const Standing& s = *standing_;
    const double depth = glassEase_.Update(static_cast<float>(along / 100), static_cast<double>(uht::view::SteadyNowUs()) / 1000) * 100.0;
    const cameraunlock::unreal::FVector aimed{s.from.X + s.way.X * depth, s.from.Y + s.way.Y * depth, s.from.Z + s.way.Z * depth};
    headset_.GlassAt(slot_, headset::GlassAt(s.places, s.head, aimed, s.turn, 100));
    if (!headset_.ThroughGlass(slot_)) return;
    // The game's own scope is black round its middle, and is known by its corners.
    if (movies_) headset_.InsideAt(slot_, movies_->Inside());
    const float lens = vr::GlassLens(s.times);
    const std::array<float, 4> edges{-lens, lens, lens, -lens};
    DrawEye(self, marker, kGlass, camera, {&s.clean, {}, &edges});
}

void Eyes::DrawEye(void* self, int marker, std::size_t eye, const Camera& camera, const Eye& drawn) {
    eye_ = eye;
    node_ = camera.node;
    edges_ = drawn.edges;
    for (int k = 0; k < 3; ++k) armsBy_[k] = static_cast<float>(drawn.arms[k]);
    if (edges_ && !cameraunlock::memory::SafeWriteBytes(camera.node + L_.frustum, edges_->data(), sizeof *edges_))
        throw std::runtime_error("the camera could not be given an eye's own edges");
    if (flat_) WindowsWidth(camera.node);
    if (drawn.at) Place(camera.node, camera.parent, *drawn.at);
    // The sky is a small dome that the engine puts round where the root's local says, for each world it draws.
    if (!ShiftedFrom(camera.root + L_.local, L_.storage, camera.rootAt, drawn.arms)) throw std::runtime_error("the sky could not be put round an eye");
    PutViews(eye);
    if (begin_ && drawn.at) BeginAgain();
    const bool own = histories_ && histories_->OverView();
    if (own) histories_->Before(nullptr, eye, device_.Get(), context_);
    const auto ownLight = [&](auto& light) {
        if (!light || eye == 0 || (eye == kGlass && noGlassLight_)) return;
        try {
            light->Before(eye, device_.Get(), context_);
        } catch (const std::exception& e) {
            light->After();
            if (eye == kGlass) {
                noGlassLight_ = true;
                log::Line("3d: what a scope magnifies has no volumetric light of its own: %s", e.what());
                return;
            }
            light.reset();
            log::Line("3d: only the left eye has volumetric light of its own (%s), so shafts of light mix the two eyes; turn it off in the game", e.what());
        }
    };
    ownLight(lightGrids_), ownLight(lightShafts_);
    reached_ = true;
    // The scope's view comes between the eyes' and tells again what the left one did.
    if (eye == kGlass) before_ = std::exchange(held_, {});
    (eye == 1 ? teller_ : holder_) = GetCurrentThreadId();
    drawOriginal(self, marker);
    if (finishOriginal) Finish();
    holder_ = 0;
    KeepBefore();
    // What the second had no cause to tell again, of something that is done once a frame.
    if (eye == 1) TellHeld();
    if (lightGrids_) lightGrids_->After();
    if (lightShafts_) lightShafts_->After();
    if (own) histories_->After(nullptr, eye);
    KeepViews(eye);
    ArmsBack();
    if (!flat_) eye == kGlass ? TakeGlass() : Take(static_cast<UINT>(eye));
}

void Eyes::PutBack(const Camera& camera) {
    edges_ = nullptr;
    const bool flat = std::exchange(flat_, false);
    if (lightGrids_) lightGrids_->After();
    if (lightShafts_) lightShafts_->After();
    if (histories_) histories_->PutBack();
    ArmsBack();
    // A flat frame after this one starts from the left eye's, whose pictures are the engine's own.
    PutViews(0);
    if (!ShiftedFrom(camera.root + L_.local, L_.storage, camera.rootAt, {}) ||
        !cameraunlock::memory::SafeWriteBytes(camera.node + L_.local, camera.localRaw, L_.transformSize) ||
        !cameraunlock::memory::SafeWriteBytes(camera.node + L_.world, camera.worldRaw, L_.transformSize) ||
        ((inside_ || flat) && !cameraunlock::memory::SafeWriteBytes(camera.node + L_.frustum, camera.frustumRaw, sizeof camera.frustumRaw)))
        return Refuse("the game's camera could not be put back");
    UpdateNode(update_, camera.node);
}

void Eyes::KeepBefore() {
    for (const Told& t : std::exchange(before_, {}))
        if (std::find(held_.begin(), held_.end(), t) == held_.end()) held_.push_back(t);
}

void Eyes::TellHeld() {
    holder_ = teller_ = 0;
    KeepBefore();
    for (const Told& t : held_) t.isSafe ? safeOriginal(t.with != 0) : signalOriginal(t.with);
    held_.clear();
}

// Says that the frame has both eyes: what the game draws on its back buffer from here is its menus.
void Eyes::HudFromHere() {
    std::array<ID3D11RenderTargetView*, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> targets{};
    ComPtr<ID3D11DepthStencilView> depth;
    context_->OMGetRenderTargets(static_cast<UINT>(targets.size()), targets.data(), &depth);
    context_->OMSetRenderTargets(1, eyesView_.GetAddressOf(), nullptr);
    context_->OMSetRenderTargets(static_cast<UINT>(targets.size()), targets.data(), depth.Get());
    for (ID3D11RenderTargetView* const t : targets)
        if (t) t->Release();
}

double Eyes::AimedAt(const Camera& camera, const Transform& eye, const std::array<float, 4>& edges, const Transform& clean) {
    const float farthest = static_cast<float>(vr::kFarAimMetres * L_.unitsPerMetre);
    ID3D11ShaderResourceView* const depth = histories_ && looks_ ? histories_->Depth(screenDesc_.Width, screenDesc_.Height) : nullptr;
    if (!depth) return farthest;
    AimDepth::Ask ask;
    double way[3];
    Axis(clean.rot, o_, 0, way);
    constexpr int kAxes[] = {2, 1, 0};  // right, up, ahead
    for (int i = 0; i < 3; ++i) {
        double axis[3];
        Axis(eye.rot, o_, kAxes[i], axis);
        for (int k = 0; k < 3; ++k) {
            ask.from[i] += static_cast<float>((clean.t[k] - eye.t[k]) * axis[k]);
            ask.way[i] += static_cast<float>(way[k] * axis[k]);
        }
    }
    ask.edges = edges;
    ask.zNear = camera.zNear, ask.zFar = camera.zFar;
    ask.nearest = static_cast<float>(kNearestAimMetres * L_.unitsPerMetre), ask.farthest = farthest;
    try {
        aimDepth_.Look(device_.Get(), context_, depth, ask);
    } catch (const std::exception& e) {
        looks_ = false;
        log::Line("3d: %s, so the aim's mark is as far off as it can be", e.what());
    }
    return aimDepth_.Along().value_or(farthest);
}

// The engine works the camera's world and its matrices out from the local each time it sets the frustum.
void Eyes::Place(std::uintptr_t node, const Transform& parent, const Transform& world) {
    if (!view::WriteTransform(node + L_.local, LocalFor(parent, world, o_), L_.storage) || !view::WriteTransform(node + L_.world, world, L_.storage))
        throw std::runtime_error("the camera could not be moved to an eye");
    UpdateNode(update_, node);
}

std::uintptr_t Eyes::DrawHistory(void* effect, std::uintptr_t from, std::uintptr_t to) {
    if (!twice_ || !device_) return historyOriginal(effect, from, to);
    bool own = false;
    try {
        histories_->Before(effect, eye_, device_.Get(), context_);
        own = true;
    } catch (const std::exception& e) {
        Refuse(e.what());
    }
    const std::uintptr_t result = historyOriginal(effect, from, to);
    if (own) histories_->After(effect, eye_);
    return result;
}

void Eyes::KeepViews(std::size_t eye) { kept_[eye].assign(views_->data, views_->data + views_->count * found_.passes.viewBytes); }

// Last frame's matrices of the eye that is about to be drawn, for what is told from how a picture has moved.
void Eyes::PutViews(std::size_t eye) {
    if (!kept_[eye].empty() && kept_[eye].size() == views_->count * found_.passes.viewBytes) std::memcpy(views_->data, kept_[eye].data(), kept_[eye].size());
}

// The arms' camera gets its frustum just before it is put where the first-person skeleton has the eye.
void Eyes::SetFrustum(void* camera) {
    const auto node = reinterpret_cast<std::uintptr_t>(camera);
    if (!twice_) {
        if (in_ && drawer_ != GetCurrentThreadId() && view::EdgesAreSet(node)) UpdateNode(update_, node);
        return;
    }
    const bool arms = camera == *armsCamera_;
    if (edges_ && (arms || node == node_)) {
        std::memcpy(reinterpret_cast<void*>(node + L_.frustum), edges_->data(), sizeof *edges_);
        UpdateNode(update_, node);
    } else if (flat_ && (arms || node == node_)) {
        WindowsWidth(node);
        UpdateNode(update_, node);
    }
    if (arms) ArmsAside();
}

// The window's width in the picture's shape, from the edges that the game has set up and down.
std::array<float, 4> Eyes::AsWideAsWindow(const std::array<float, 4>& edges) const {
    const std::array<float, 4> own = AsInWindow(edges);
    const float taller = static_cast<float>(movies_->Shape() / Shape());
    return {own[0], own[1], own[2] * taller, own[3] * taller};
}

std::array<float, 4> Eyes::AsInWindow(const std::array<float, 4>& edges) const {
    const float across = edges[1] - edges[0];
    // A camera that has not been set yet.
    if (!(across > 0)) return edges;
    const float wider = static_cast<float>(movies_->Shape()) * (edges[2] - edges[3]) / across;
    return {edges[0] * wider, edges[1] * wider, edges[2], edges[3]};
}

void Eyes::WindowsWidth(std::uintptr_t node) {
    std::array<float, 4> edges;
    std::memcpy(edges.data(), reinterpret_cast<const void*>(node + L_.frustum), sizeof edges);
    edges = AsWideAsWindow(edges);
    std::memcpy(reinterpret_cast<void*>(node + L_.frustum), edges.data(), sizeof edges);
}

// Of the cameras that a menu with something solid in it is drawn with, those that draw it over the whole picture.
bool Eyes::IsMenuCamera(std::uintptr_t node) const {
    if (!found_.menuCameras) return false;
    const cameraunlock::memory::ProcessMemory mem;
    const std::uintptr_t name = mem.Ptr(node + L_.nodeName);
    return cameraunlock::memory::PlausiblePtr(name) && std::ranges::any_of(code::kMenuCameras, [&](const char* is) { return AsciiIs(mem, name + L_.nameText, is); });
}

// The sheets that the backgrounds of the menus' text are drawn on: FlatScreenModel, HUDScreenModel and BackgroundScreenModel.
bool Eyes::IsSheet(const void* menu) const {
    const cameraunlock::memory::ProcessMemory mem;
    const std::uintptr_t name = mem.Ptr(reinterpret_cast<std::uintptr_t>(menu) + found_.menuCameras->name);
    return cameraunlock::memory::PlausiblePtr(name) && mem.Ascii(name + L_.nameText, 64).ends_with("ScreenModel");
}

// A menu with something solid in it is drawn over the whole picture by a camera of the shape that the picture had when the menu was
// made. In the headset it is given the window's width, as a flat view is, which puts it where the movies are. A sheet stays as it is:
// it fills the picture, and the game places what is on it by where the movies are.
void Eyes::DrawMenu(MenuFn draw, void* menu, int target) {
    if (!Up() || !Cropped() || IsSheet(menu)) return draw(menu, target);
    const auto give = [&](const MenuCamera& camera, const std::array<float, 4>& edges) {
        std::memcpy(reinterpret_cast<void*>(camera.node + L_.frustum), edges.data(), sizeof edges);
        UpdateNode(update_, camera.node);
    };
    {
        const std::lock_guard<std::mutex> hold(menuLock_);
        for (const std::uint64_t at : found_.menuCameras->at) {
            MenuCamera camera{*reinterpret_cast<const std::uintptr_t*>(static_cast<const std::uint8_t*>(menu) + at), {}};
            if (!camera.node) continue;
            std::memcpy(camera.edges.data(), reinterpret_cast<const void*>(camera.node + L_.frustum), sizeof camera.edges);
            give(camera, AsWideAsWindow(camera.edges));
            menuCameras_.push_back(camera);
        }
    }
    draw(menu, target);
    const std::lock_guard<std::mutex> hold(menuLock_);
    for (const MenuCamera& camera : menuCameras_) give(camera, camera.edges);
    menuCameras_.clear();
}

// What is under a point of a flat view, or where in a menu something solid belongs, is seen through the edges that the window's own
// picture would have.
bool Eyes::PointerRay(const void* camera, std::int32_t x, std::int32_t y, float* from, float* way, float width, float height) {
    const auto node = reinterpret_cast<std::uintptr_t>(camera);
    if (!Up() || !Cropped() || (node == view::Node() ? Inside() : !IsMenuCamera(node))) return rayOriginal(camera, x, y, from, way, width, height);
    std::vector<std::uint8_t> seen;
    std::array<float, 4> edges;
    {
        const std::lock_guard<std::mutex> hold(menuLock_);
        seen.assign(static_cast<const std::uint8_t*>(camera), static_cast<const std::uint8_t*>(camera) + L_.frustum + 0x40);
        std::memcpy(edges.data(), seen.data() + L_.frustum, sizeof edges);
        for (const MenuCamera& drawn : menuCameras_)
            if (drawn.node == node) edges = drawn.edges;
    }
    edges = AsInWindow(edges);
    std::memcpy(seen.data() + L_.frustum, edges.data(), sizeof edges);
    // The size that the game asks with is its back buffer's, the headset's here. The pointer is in the window's pixels. In a view of
    // the world it is asked about as the event that moved it has it, which may be before it is kept, and what else is asked about
    // there is the middle of the back buffer. A menu asks where it is kept, and of its other points in the back buffer's pixels.
    bool pointer = false;
    if (node == view::Node()) {
        pointer = x != static_cast<std::int32_t>(width) / 2 || y != static_cast<std::int32_t>(height) / 2;
    } else if (const auto* const kept = *reinterpret_cast<const std::uint8_t* const*>(base_ + found_.movies->pointer)) {
        std::array<std::int32_t, 2> at;
        std::memcpy(at.data(), kept + found_.movies->pointerAt, sizeof at);
        pointer = at == std::array{x, y};
    }
    if (pointer) std::tie(width, height) = movies_->Window();
    return rayOriginal(seen.data(), x, y, from, way, width, height);
}

void Eyes::ArmsAside() {
    if (armsAt_ && std::memcmp(armsEye_, armsAt_->data(), 12) == 0) return;
    armsAt_.emplace();
    for (int k = 0; k < 3; ++k) (*armsAt_)[k] = armsEye_[k] += armsBy_[k];
}

// The game has begun this frame's view already, for its own camera. The frame it counts stays the same one.
// The search for what is in sight has run for this frame and is not run again, so what it found stays for this eye too.
void Eyes::BeginAgain() {
    ArmsAside();
    auto* const state = reinterpret_cast<std::uint8_t*>(base_ + found_.passes.viewState);
    const std::vector<std::uint8_t> counted(state, state + found_.passes.viewsAt);
    std::vector<std::pair<std::uint32_t, void*>> lists;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> counts;
    for (const std::uint32_t at : found_.sight->lists) lists.emplace_back(at, *reinterpret_cast<void**>(base_ + at));
    for (const std::uint32_t at : found_.sight->counts) counts.emplace_back(at, *reinterpret_cast<std::uint32_t*>(base_ + at));
    begin_();
    // The new lists it made.
    reinterpret_cast<void (*)()>(base_ + found_.sight->release)();
    for (const auto& [at, list] : lists) *reinterpret_cast<void**>(base_ + at) = list;
    for (const auto& [at, count] : counts) *reinterpret_cast<std::uint32_t*>(base_ + at) = count;
    std::memcpy(state, counted.data(), counted.size());
}

// Brings an eye's picture to the back buffer. The engine draws its HUD on the way, which would be in each eye at no depth.
void Eyes::Finish() {
    if (!found_.hud) return finishOriginal();
    std::array<HudFn, kLeaveHud.size()> own;
    for (std::size_t i = 0; i < own.size(); ++i) own[i] = std::exchange(*reinterpret_cast<HudFn*>(base_ + found_.hud->at[i]), kLeaveHud[i]);
    finishOriginal();
    for (std::size_t i = 0; i < own.size(); ++i) *reinterpret_cast<HudFn*>(base_ + found_.hud->at[i]) = own[i];
}

void Eyes::DrawHud() {
    for (std::size_t i = 0; i < g_hudLeft.size(); ++i)
        if (std::exchange(g_hudLeft[i], false)) (*reinterpret_cast<HudFn*>(base_ + found_.hud->at[i]))(*reinterpret_cast<const int*>(base_ + found_.hud->target));
}

// The engine looks once a frame for what is in sight, ahead of the drawing and for one camera, which has to see what both eyes do.
void Eyes::SetSearch(void* manager, void* camera) {
    const auto node = reinterpret_cast<std::uintptr_t>(camera);
    const std::optional<Camera> own = in_ && !refused_ && node && node == view::Node() ? ReadCamera() : std::nullopt;
    std::optional<std::array<Lens, 2>> eyes;
    // It may be the next frame's already, whose camera is placed.
    const std::optional<Standing> stands = Stands();
    if (own && Up() && stands) {
        eyes = stands->eyes;
    } else if (own && Up() && Cropped()) {
        Lens flat{own->world, {}};
        std::memcpy(flat.edges.data(), own->frustumRaw, sizeof flat.edges);
        flat.edges = AsWideAsWindow(flat.edges);
        eyes = {flat, flat};
    } else if (own && !Up() && apart_ != 0) {
        Lens eye{own->world, {}};
        std::memcpy(eye.edges.data(), own->frustumRaw, sizeof eye.edges);
        eyes = {eye, eye};
        double right[3];
        Axis(own->world.rot, o_, 2, right);
        for (int k = 0; k < 3; ++k) (*eyes)[1].at.t[k] += right[k] * apart_;
    }
    if (!eyes) return searchOriginal(manager, camera);
    Lens cover = CoverOf(*eyes, o_);
    if (Up() && stands && stands->times > 1) {
        const float lens = vr::GlassLens(stands->times);
        const Lens all = CoverOf({cover, Lens{stands->clean, {-lens, lens, lens, -lens}}}, o_);
        // With the head turned too far from the aim no one camera sees both, and the eyes come first.
        if (std::ranges::all_of(all.edges, [](float edge) { return std::fabs(edge) < static_cast<float>(kWidestCover); })) cover = all;
    }
    const bool sees = view::WriteTransform(node + L_.world, cover.at, L_.storage) &&
                      cameraunlock::memory::SafeWriteBytes(node + L_.frustum, cover.edges.data(), sizeof cover.edges);
    searchOriginal(manager, camera);
    if (!sees || !cameraunlock::memory::SafeWriteBytes(node + L_.world, own->worldRaw, L_.transformSize) ||
        !cameraunlock::memory::SafeWriteBytes(node + L_.frustum, own->frustumRaw, sizeof cover.edges))
        Refuse("the game's camera could not be put back");
}

void Eyes::ArmsBack() {
    if (armsAt_ && std::memcmp(armsEye_, armsAt_->data(), 12) == 0)
        for (int k = 0; k < 3; ++k) armsEye_[k] -= armsBy_[k];
    armsAt_.reset();
}

void Eyes::Take(UINT eye) {
    const D3D11_BOX all{0, 0, 0, screenDesc_.Width, screenDesc_.Height, 1};
    context_->CopySubresourceRegion(eyes_.Get(), 0, eye * screenDesc_.Width, 0, 0, screen_, 0, &all);
}

// Half as large, by the average of four: it is seen much smaller than an eye's whole picture, and would shimmer.
void Eyes::TakeGlass() {
    D3D11_TEXTURE2D_DESC have{};
    if (glassDrawn_) glassDrawn_->GetDesc(&have);
    if (have.Width != screenDesc_.Width || have.Height != screenDesc_.Height || have.Format != screenDesc_.Format) {
        glassRead_.Reset(), glassDrawn_.Reset(), glass_.Reset();
        const CD3D11_TEXTURE2D_DESC drawn(screenDesc_.Format, screenDesc_.Width, screenDesc_.Height, 1, 2, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE,
                                          D3D11_USAGE_DEFAULT, 0, 1, 0, D3D11_RESOURCE_MISC_GENERATE_MIPS);
        const CD3D11_TEXTURE2D_DESC half(screenDesc_.Format, screenDesc_.Width / 2, screenDesc_.Height / 2, 1, 1, D3D11_BIND_SHADER_RESOURCE);
        Check(device_->CreateTexture2D(&drawn, nullptr, &glassDrawn_), "CreateTexture2D (what a scope magnifies)");
        Check(device_->CreateShaderResourceView(glassDrawn_.Get(), nullptr, &glassRead_), "CreateShaderResourceView (what a scope magnifies)");
        Check(device_->CreateTexture2D(&half, nullptr, &glass_), "CreateTexture2D (half of what a scope magnifies)");
    }
    const D3D11_BOX all{0, 0, 0, screenDesc_.Width, screenDesc_.Height, 1};
    context_->CopySubresourceRegion(glassDrawn_.Get(), 0, 0, 0, 0, screen_, 0, &all);
    context_->GenerateMips(glassRead_.Get());
    context_->CopySubresourceRegion(glass_.Get(), 0, 0, 0, 0, glassDrawn_.Get(), 1, nullptr);
}

// It is drawn from the left eye's last matrices and pictures when it comes back, which are of the same frame. Only Fallout 4's
// shafts of light go on from where the last glass left them, since a context of that library's cannot be started again.
void Eyes::LetGoOfGlass() {
    if (!glassDrawn_) return;
    glassRead_.Reset(), glassDrawn_.Reset(), glass_.Reset();
    kept_[kGlass].clear();
    if (histories_) histories_->LetGo(kGlass);
    if (lightGrids_) lightGrids_->LetGo(kGlass);
}

void Eyes::Say(const Transform& clean) {
    std::array<ID3D11RenderTargetView*, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> targets{};
    context_->OMGetRenderTargets(static_cast<UINT>(targets.size()), targets.data(), nullptr);
    for (std::size_t i = 0; i < targets.size(); ++i) {
        if (!targets[i]) continue;
        ComPtr<ID3D11Resource> resource;
        targets[i]->GetResource(&resource);
        ComPtr<ID3D11Texture2D> texture;
        D3D11_TEXTURE2D_DESC desc{};
        if (SUCCEEDED(resource.As(&texture))) texture->GetDesc(&desc);
        log::Line("3d: after the world's view target %zu is %u x %u, format %d, %s", i, desc.Width, desc.Height, static_cast<int>(desc.Format),
                  texture.Get() == screen_ ? "the back buffer" : "not the back buffer");
        targets[i]->Release();
    }
    log::Line("3d: the back buffer is %u x %u, format %d; %u views are kept", screenDesc_.Width, screenDesc_.Height, static_cast<int>(screenDesc_.Format),
              views_->count);
    log::Line("3d: the arms' eye is at %.2f %.2f %.2f and the clean camera at %.2f %.2f %.2f", armsEye_[0], armsEye_[1], armsEye_[2], clean.t[0], clean.t[1],
              clean.t[2]);
}

bool Eyes::Present(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* windows, const uht::view::Mark& mark) {
    ID3D11Texture2D* const screen = size_.StandIn() ? size_.StandIn() : windows;
    const bool inside = std::exchange(inside_, false);
    bool begun;
    {
        const std::lock_guard<std::mutex> hold(frameLock_);
        begun = std::exchange(begun_, std::exchange(nextBegun_, false));
        worldDrawn_ = false;
        standing_.reset();
        // Any other was this frame's, which drew no world.
        if (!std::exchange(nextAhead_, false)) next_.reset();
    }
    const bool up = headset_.Up() && headset_.KeepsTime(begun);
    gone_ = !up;
    paired_ = finished_ = false;
    if (holds_ && device_ && device != device_.Get()) Refuse("the game made its Direct3D device anew");
    wasInside_ = inside;
    device_ = device;
    context_ = context;
    screen_ = screen;
    screen->GetDesc(&screenDesc_);
    std::optional<stereo::SplitD3D11::Pictures> frame;
    bool drawn = up;
    try {
        if (!in_ && std::exchange(holds_, false)) {
            split_.Unwatch();
            eyesView_.Reset(), eyes_.Reset();
            aimDepth_.LetGo();
            if (histories_) histories_->LetGo();
            if (lightGrids_) lightGrids_->LetGo();
            kept_ = {};
        }
        frame = split_.Presenting(device, context, screen, up);
        if (up) {
            // Both hand their pictures to HeadStart by the same name.
            if (!headset_.Shows()) presenter_.LetGo();
            // One that was still drawn in 3D as VR came up goes by, and the headset keeps what it has.
            if (!frame) headset_.Show(device, screen, frame, 0);
            else if (inside) headset_.Show(device, screen, frame, slot_, headset_.ThroughGlass(slot_) ? glass_.Get() : nullptr);
        } else {
            headset_.Down();
            if (frame && !inside) presenter_.TookAll(device, context, frame->eyes, frame->hud, slot_);
        }
    } catch (const std::exception& e) {
        Refuse(e.what());
    }
    if (!up) {
        const bool over = !frame && refused_;
        if (over) presenter_.LetGo();
        drawn = !over && presenter_.Present(device, context, screen, mark);
    }
    if (!inside || !headset_.ThroughGlass(slot_)) LetGoOfGlass();
    split_.Presented();
    if (screen != notShown_.Get()) notShown_.Reset();
    if (screen != windows && !notShown_) {
        try {
            size_.ToWindow(device, context, windows);
        } catch (const std::exception& e) {
            notShown_ = screen;
            log::Line("vr: the window on the monitor stands still: %s", e.what());
        }
    }
    return drawn;
}

}  // namespace

bool HeadsetUp() { return g && g->HeadsetUp(); }
const vr::View* FrameBegins() { return g ? g->FrameBegins() : nullptr; }
void Stand(const Standing& standing) { g->Stand(standing); }
bool Inside() { return g && g->Inside(); }
std::optional<std::array<float, 4>> WindowsEdges(const std::array<float, 4>& edges) { return g ? g->WindowsEdges(edges) : std::nullopt; }
bool ThroughLens() { return g && g->ThroughLens(); }
double Shape() { return g->Shape(); }

void Install(const Layout& layout, Orientation orientation, const Found& found, std::uintptr_t base, double screenUnits, const std::wstring& settingsFile) {
    g = new Eyes(layout, orientation, found, base, screenUnits, settingsFile);
    std::thread([] {
        for (;;) {
            g->Look();
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
    }).detach();
}

}  // namespace uht::creation::eyes
