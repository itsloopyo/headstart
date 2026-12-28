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
#include <optional>
#include <stdexcept>
#include <utility>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_marker_overlay.h"
#include "camera_hook.h"
#include "dialog_gate.h"
#include "eyes_math.h"
#include "eyes_size.h"
#include "feature_log.h"
#include "look_at.h"
#include "stereo/stereo_presenter.h"
#include "vr/headset.h"

namespace uht::saber::combine::eyes {
namespace {

namespace log = cameraunlock::logging;
namespace hooks = cameraunlock::hooks;
using Microsoft::WRL::ComPtr;

constexpr DWORD kLookMs = 250;
// What is drawn on something else for a frame or two, as the game makes its pictures anew, is nothing to tell.
constexpr int kElsewhere = 60;
constexpr UINT kLeft = 0, kRight = 1;

// A function object of the engine's, which holds nothing where `held` is null.
struct Callback {
    std::uint8_t room[0x18];
    const void* held;
};
static_assert(sizeof(Callback) == 0x20);
using HudCameraFn = std::uint8_t*(__fastcall*)();
using SceneFn = void(__fastcall*)(void* renderer, float seconds, Callback* hudMayStart, Callback* updateMayStart);

void Check(HRESULT hr, const char* what) {
    if (FAILED(hr)) throw std::runtime_error(std::string(what) + " failed (" + std::to_string(static_cast<unsigned long>(hr)) + ")");
}

// What anti-aliasing keeps for one eye between its frames.
struct History {
    std::array<std::uint8_t, kHistoryBytes> state{};
    ComPtr<ID3D11Texture2D> kept, depth;
    bool has = false;
};

class Eyes {
public:
    Eyes(const Discovery& camera, const Code& code, std::uintptr_t base, const std::wstring& settingsFile)
        : camera_(camera), code_(code.scene), effects_(code.effects), hudCamera_(code.hudCamera), base_(base),
          presenter_(settingsFile, {false, false}, &view::PresentOurOwn) {
        if (code.size) size_.emplace(*code.size, base);
    }

    // A few times a second, on a thread of ours.
    void Look();
    void Scene(void* renderer, float seconds, Callback* hudMayStart, Callback* updateMayStart);
    bool Present(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const view::Mark& mark);
    void Refuse(const std::string& why);
    std::optional<basis::Basis> HeadFrom(const basis::Basis& clean);
    std::optional<Wide> LensOfBoth();
    std::uint8_t* HudCamera(std::uint8_t* game);

    SceneFn sceneOriginal = nullptr;
    HudCameraFn hudCameraOriginal = nullptr;

private:
    // The view, the projection, the two matrices worked out from them, and what the projection is made from.
    static constexpr std::size_t kCamera = 0x120;
    class Borrowed;
    class Without;

    void NoSize(const std::string& why);
    void PutIn();
    void TakeOut();
    bool DrawTwice(void* renderer, float seconds, Callback* hudMayStart, Callback* updateMayStart);
    bool DrawDeep(void* renderer, float seconds, Callback* hudMayStart, Callback* updateMayStart);
    bool DrawInside(void* renderer, float seconds, Callback* hudMayStart, Callback* updateMayStart);
    // What the right eye was drawn on, or nothing where that is not the game's back buffer.
    ComPtr<ID3D11RenderTargetView> DrawRight(void* renderer);
    // The game's own frame after the right eye, with the camera where the left one is.
    void DrawLeft(void* renderer, float seconds, Callback* hudMayStart, Callback* updateMayStart, ID3D11RenderTargetView* screen);
    void Aside(std::uint8_t* camera, float right) const;
    void Place(std::uint8_t* camera, const basis::Basis& at) const;
    ComPtr<ID3D11RenderTargetView> Screen();
    std::string Bound() const;
    bool Ready(const std::uint8_t* camera);
    void Prepare();
    void Take(UINT eye);
    void BeforeEye(void* renderer, UINT eye);
    void AfterEye(void* renderer, UINT eye);
    ComPtr<ID3D11Texture2D> Picture(void* renderer, unsigned member) const;
    void LetGo();
    bool Stale(void* renderer, const History& own) const;
    void PutCameraBack();
    // Both eyes start from what the game has. The pictures to keep it in stay.
    void ForgetHistories() {
        for (History& h : histories_) h.has = false;
    }

    const Discovery camera_;
    const EyesCode code_;
    const std::optional<EffectsCode> effects_;
    const unsigned hudCamera_;
    const std::uintptr_t base_;
    stereo::PresenterD3D11 presenter_;
    headset::Headset headset_;
    std::mutex viewLock_;  // over the views, and over the HUD's camera
    std::optional<Size> size_;  // nothing where the game cannot be made to draw at another
    std::optional<vr::View> view_;  // the last that both eyes were drawn from, while they are
    std::optional<PanelSight> panel_;  // of that view
    std::size_t nextHudCamera_ = 0;
    std::atomic<bool> refused_{false}, in_{false};
    std::mutex hold_;  // over a frame drawn twice, and over the hook going in and out
    bool made_ = false;

    // The thread that draws and presents.
    ComPtr<ID3D11Device> device_;
    ID3D11DeviceContext* context_ = nullptr;
    ID3D11Texture2D* screen_ = nullptr;  // for its address, which is compared with what the game draws on
    D3D11_TEXTURE2D_DESC desc_{};
    ComPtr<ID3D11Texture2D> eyes_;
    std::array<History, 2> histories_;
    int slot_ = 0;
    bool whole_ = false;    // both eyes were drawn since the last Present
    bool inside_ = false;   // for a headset
    bool begun_ = false;    // the headset was asked for its next frame since the last Present
    bool reached_ = false;  // the game has drawn a world for this call
    bool said_ = false;
    bool insideBefore_ = false;  // the last that both eyes were drawn for was a headset
    int elsewhere_ = 0;  // frames on end
};

Eyes* g = nullptr;

// The HUD keeps the camera it is given until it asks for the next.
constexpr std::size_t kHudCameras = 8, kHudCamera = 0x400;
alignas(16) std::uint8_t g_hudCameras[kHudCameras][kHudCamera];

void __fastcall SceneDetour(void* renderer, float seconds, Callback* hudMayStart, Callback* updateMayStart) {
    g->Scene(renderer, seconds, hudMayStart, updateMayStart);
}

std::uint8_t* __fastcall HudCameraDetour() { return g->HudCamera(g->hudCameraOriginal()); }

bool PresentFrame(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const view::Mark& mark) {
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

void Eyes::Look() {
    const bool wanted = !refused_ && presenter_.Wanted();
    if (wanted == in_) return;
    // The game goes back to its window's size in a frame of its own.
    if (!wanted && size_) {
        size_->Want({});
        if (size_->Changed()) return;
    }
    // The same for its camera.
    if (!wanted && LensOfBoth()) return;
    const std::lock_guard<std::mutex> hold(hold_);
    if (wanted) PutIn();
    else TakeOut();
}

void Eyes::NoSize(const std::string& why) {
    size_.reset();
    log::Line("vr: the game cannot be made to draw at the headset's size (%s) and draws at its window's", why.c_str());
}

void Eyes::PutIn() {
    void* const scene = reinterpret_cast<void*>(base_ + code_.scene);
    try {
        if (!made_) {
            hooks::CreateHookOrThrow(scene, reinterpret_cast<void*>(&SceneDetour), &sceneOriginal, "what draws the world");
            view::ComposeD3D11Frames(&PresentFrame);
            made_ = true;
            if (hudCamera_) hooks::CreateHookOrThrow(reinterpret_cast<void*>(base_ + hudCamera_), reinterpret_cast<void*>(&HudCameraDetour), &hudCameraOriginal, "the HUD's camera");
            if (size_) {
                try {
                    size_->Make();
                } catch (const std::exception& e) {
                    NoSize(e.what());
                }
            }
        }
        if (hudCamera_ && hudCameraOriginal)
            if (const auto s = hooks::HookManager::Instance().EnableHook(reinterpret_cast<void*>(base_ + hudCamera_)); s != hooks::HookStatus::Ok)
                throw std::runtime_error(std::string("the hook on the HUD's camera did not go in: ") + hooks::HookStatusToString(s));
        if (size_) size_->PutIn();
        if (const auto s = hooks::HookManager::Instance().EnableHook(scene); s != hooks::HookStatus::Ok)
            throw std::runtime_error(std::string("the hook on what draws the world did not go in: ") + hooks::HookStatusToString(s));
    } catch (const std::exception& e) {
        return Refuse(e.what());
    }
    in_ = true;
    log::Line("3d: the world is drawn once for each eye from here");
}

void Eyes::TakeOut() {
    for (const unsigned at : {code_.scene, hudCameraOriginal ? hudCamera_ : 0u})
        if (const auto s = at ? hooks::HookManager::Instance().DisableHook(reinterpret_cast<void*>(base_ + at)) : hooks::HookStatus::Ok; s != hooks::HookStatus::Ok)
            log::Line("3d: a hook did not come out (%s); it passes everything on", hooks::HookStatusToString(s));
    if (size_) size_->TakeOut();
    in_ = false;
    log::Line("3d: the world is drawn once again");
}

// The game's camera as it was, whether or not something is refused half way.
class Eyes::Borrowed {
public:
    explicit Borrowed(std::uint8_t* camera) : camera_(camera) { std::memcpy(was_.data(), camera, was_.size()); }
    ~Borrowed() {
        // The game's next update may have moved the camera on while the left eye was still being drawn.
        if (left_ && std::memcmp(camera_, left_->data(), left_->size()) != 0) return;
        std::memcpy(camera_, was_.data(), was_.size());
    }
    Borrowed(const Borrowed&) = delete;
    Borrowed& operator=(const Borrowed&) = delete;
    // The camera is where the left eye is.
    void Left() { std::memcpy(left_.emplace().data(), camera_, sizeof *left_); }

private:
    std::uint8_t* const camera_;
    std::array<std::uint8_t, kCamera> was_;
    std::optional<std::array<std::uint8_t, 16 * sizeof(float)>> left_;
};

// The world without what cannot be drawn for two eyes: motion blur, which takes the way from one eye to the other for the
// camera's own, and for a headset all that is centred on a picture. The game's settings are as they were after.
class Eyes::Without {
public:
    Without(const Eyes& eyes, void* renderer, bool inside) {
        if (!eyes.effects_) return;
        const EffectsCode& e = *eyes.effects_;
        auto* const quality = *reinterpret_cast<std::uint8_t**>(eyes.base_ + e.quality);
        if (!quality) return;
        Put(quality + e.motionBlur, 0, 4);
        if (!inside) return;
        Put(quality + e.depthOfField, 0, 1);
        Put(quality + e.filmGrain, 0, 1);
        Put(quality + e.post, 0, 4);
        Put(static_cast<std::uint8_t*>(renderer) + e.vignette, 0, 4);
    }
    ~Without() {
        while (count_) {
            const auto& w = was_[--count_];
            // One that the player has changed meanwhile stays as they have it.
            if (std::memcmp(w.at, &w.put, w.size) == 0) std::memcpy(w.at, &w.value, w.size);
        }
    }
    Without(const Without&) = delete;
    Without& operator=(const Without&) = delete;

private:
    struct Was {
        std::uint8_t* at;
        std::uint32_t value, put;
        std::size_t size;
    };
    void Put(std::uint8_t* at, std::uint32_t value, std::size_t size) {
        Was& w = was_[count_++];
        w = {at, 0, value, size};
        std::memcpy(&w.value, at, size);
        std::memcpy(at, &value, size);
    }
    std::array<Was, 5> was_;
    std::size_t count_ = 0;
};

void Eyes::Scene(void* renderer, float seconds, Callback* hudMayStart, Callback* updateMayStart) {
    const std::lock_guard<std::mutex> hold(hold_);
    const struct Drawing {
        Drawing() { DrawnBy(GetCurrentThreadId()); }
        ~Drawing() { DrawnBy(0); }
    } drawing;
    reached_ = false;
    try {
        if (in_ && !refused_ && !whole_ && DrawTwice(renderer, seconds, hudMayStart, updateMayStart)) return;
    } catch (const std::exception& e) {
        Refuse(e.what());
        // The callbacks have been called by now.
        if (reached_) return;
    }
    PutCameraBack();
    ForgetHistories();
    sceneOriginal(renderer, seconds, hudMayStart, updateMayStart);
}

// What the game last drew on, where that is its back buffer. Its renderer binds a target no sooner than with the first
// draw on it, so before a scene this is whatever was drawn on last.
ComPtr<ID3D11RenderTargetView> Eyes::Screen() {
    ComPtr<ID3D11RenderTargetView> target;
    context_->OMGetRenderTargets(1, &target, nullptr);
    if (!target) return nullptr;
    ComPtr<ID3D11Resource> of;
    target->GetResource(&of);
    ComPtr<ID3D11Texture2D> texture;
    if (FAILED(of.As(&texture)) || texture.Get() != screen_) return nullptr;
    // One that was made anew is known from its own Present on.
    D3D11_TEXTURE2D_DESC now;
    texture->GetDesc(&now);
    if (now.Width != desc_.Width || now.Height != desc_.Height || now.Format != desc_.Format) return nullptr;
    return target;
}

// The same in words.
std::string Eyes::Bound() const {
    ComPtr<ID3D11RenderTargetView> target;
    context_->OMGetRenderTargets(1, &target, nullptr);
    if (!target) return "nothing";
    ComPtr<ID3D11Resource> of;
    target->GetResource(&of);
    ComPtr<ID3D11Texture2D> texture;
    if (FAILED(of.As(&texture))) return "no flat picture";
    D3D11_TEXTURE2D_DESC now;
    texture->GetDesc(&now);
    return std::to_string(now.Width) + " x " + std::to_string(now.Height) + ", format " + std::to_string(now.Format) + (texture.Get() == screen_ ? ", the back buffer" : "");
}

void Eyes::Prepare() {
    D3D11_TEXTURE2D_DESC have{};
    if (eyes_) eyes_->GetDesc(&have);
    if (eyes_ && have.Width == desc_.Width * 2 && have.Height == desc_.Height && have.Format == desc_.Format) return;
    eyes_.Reset();
    if (desc_.SampleDesc.Count != 1) throw std::runtime_error("the game's back buffer is antialiased, which 3D cannot take apart");
    const CD3D11_TEXTURE2D_DESC desc(desc_.Format, desc_.Width * 2, desc_.Height, 1, 1, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
    Check(device_->CreateTexture2D(&desc, nullptr, &eyes_), "CreateTexture2D (both eyes)");
}

bool Eyes::DrawTwice(void* renderer, float seconds, Callback* hudMayStart, Callback* updateMayStart) {
    begun_ = true;
    const bool inside = headset_.Begin(presenter_.VrOn());
    if (std::exchange(insideBefore_, inside) != inside) ForgetHistories();
    if (inside) return DrawInside(renderer, seconds, hudMayStart, updateMayStart);
    PutCameraBack();
    return DrawDeep(renderer, seconds, hudMayStart, updateMayStart);
}

ComPtr<ID3D11RenderTargetView> Eyes::DrawRight(void* renderer) {
    // With no time gone by and nothing let go of: the game goes on from the left eye, as from a frame of its own.
    Callback nothing{}, alsoNothing{};
    BeforeEye(renderer, kRight);
    sceneOriginal(renderer, 0, &nothing, &alsoNothing);
    AfterEye(renderer, kRight);
    ComPtr<ID3D11RenderTargetView> target = Screen();
    if (target) Take(kRight), elsewhere_ = 0;
    else BeforeEye(renderer, kLeft);  // the game goes on flat from what it had before the right eye
    if (!target && elsewhere_ < kElsewhere && ++elsewhere_ == kElsewhere)
        log::Line("3d: the game draws its world on %s and not on its back buffer, and stays flat meanwhile", Bound().c_str());
    return target;
}

void Eyes::DrawLeft(void* renderer, float seconds, Callback* hudMayStart, Callback* updateMayStart, ID3D11RenderTargetView* screen) {
    BeforeEye(renderer, kLeft);
    reached_ = true;
    sceneOriginal(renderer, seconds, hudMayStart, updateMayStart);
    AfterEye(renderer, kLeft);
    Take(kLeft);
    constexpr float kNothing[4] = {};
    context_->ClearRenderTargetView(screen, kNothing);
    whole_ = true;
}

bool Eyes::DrawDeep(void* renderer, float seconds, Callback* hudMayStart, Callback* updateMayStart) {
    std::uint8_t* const camera = MainCamera();
    float scaleX = 0;
    if (Ready(camera)) std::memcpy(&scaleX, camera + camera_.projection, sizeof scaleX);
    const std::optional<stereo::Plan> plan = scaleX > 0 ? presenter_.Begin(ScreenAway(LookedAtAway())) : std::nullopt;
    if (!plan) return false;
    slot_ = plan->slot;
    const float apart = static_cast<float>(stereo::Separation(plan->depth, scaleX));
    const Without without(*this, renderer, false);
    ComPtr<ID3D11RenderTargetView> target;
    {
        const Borrowed borrowed(camera);
        Aside(camera, apart);
        target = DrawRight(renderer);
    }
    if (!target) return false;
    DrawLeft(renderer, seconds, hudMayStart, updateMayStart, target.Get());
    if (!std::exchange(said_, true)) {
        const auto now = Screen();
        log::Line("3d: both eyes were drawn on thread %lu, %u x %u, format %d, %.4f apart; the back buffer is %s bound after them", GetCurrentThreadId(),
                  desc_.Width, desc_.Height, static_cast<int>(desc_.Format), apart, now ? "still" : "not");
    }
    return true;
}

bool Eyes::DrawInside(void* renderer, float seconds, Callback* hudMayStart, Callback* updateMayStart) {
    const vr::View* const view = headset_.Now();
    std::uint8_t* const camera = MainCamera();
    const std::optional<basis::Basis> clean = view && !MenuOpen() ? CleanView() : std::nullopt;
    const bool ready = clean && Ready(camera);
    {
        const std::lock_guard<std::mutex> hold(viewLock_);
        if (ready) view_ = *view, panel_ = ThroughPanel(*clean, *view, static_cast<float>(desc_.Width) / static_cast<float>(desc_.Height));
        else view_.reset(), panel_.reset();
    }
    if (!ready) return false;
    if (size_) size_->Want({view->width, view->height});
    const Standing standing = StandIn(*clean, *view);
    const std::array lenses{LensOf(view->eyes[kLeft].fov), LensOf(view->eyes[kRight].fov)};
    const auto put = [&](UINT eye) {
        SetEdges(camera, lenses[eye].vertical, lenses[eye].aspect);
        Place(camera, standing.eyes[eye]);
    };
    const Without without(*this, renderer, true);
    Borrowed borrowed(camera);
    KeepLens(camera);
    put(kRight);
    const ComPtr<ID3D11RenderTargetView> target = DrawRight(renderer);
    if (!target) {
        const std::lock_guard<std::mutex> hold(viewLock_);
        view_.reset(), panel_.reset();
        return false;
    }
    slot_ = headset_.Draw({lenses[kLeft].fov, lenses[kRight].fov});
    // The HUD is laid out once the scene lets it.
    headset_.HudAt(slot_, view->id);
    headset_.InsideAt(slot_, {0, 0, static_cast<int>(desc_.Width), static_cast<int>(desc_.Height)});
    inside_ = true;
    put(kLeft);
    borrowed.Left();
    DrawLeft(renderer, seconds, hudMayStart, updateMayStart, target.Get());
    return true;
}

// Both eyes can be drawn now.
bool Eyes::Ready(const std::uint8_t* camera) {
    if (!context_ || !camera || !DriveViewLive()) return false;
    Prepare();
    return true;
}

std::optional<basis::Basis> Eyes::HeadFrom(const basis::Basis& clean) {
    const std::lock_guard<std::mutex> hold(viewLock_);
    if (!view_) return std::nullopt;
    return StandIn(clean, *view_).head;
}

std::optional<Wide> Eyes::LensOfBoth() {
    const std::lock_guard<std::mutex> hold(viewLock_);
    if (!view_) return std::nullopt;
    return eyes::LensOfBoth(*view_);
}

// A copy of the camera that the HUD puts its markers on the screen by, looking at the panel.
std::uint8_t* Eyes::HudCamera(std::uint8_t* game) {
    const std::lock_guard<std::mutex> hold(viewLock_);
    if (!game || !panel_) return game;
    std::uint8_t* const own = g_hudCameras[nextHudCamera_++ % kHudCameras];
    std::memcpy(own, game, kCamera);
    float projection[16];
    std::memcpy(projection, own + camera_.projection, sizeof projection);
    PutEdges(panel_->edges, projection);
    std::memcpy(own + camera_.projection, projection, sizeof projection);
    Place(own, panel_->from);
    return own;
}

void Eyes::Place(std::uint8_t* camera, const basis::Basis& at) const {
    constexpr int kStale = -1;
    std::array<float, 16> matrix;
    look_at::ToView(at, matrix.data());
    std::memcpy(camera, matrix.data(), sizeof matrix);
    std::memcpy(camera + camera_.inverseView, &kStale, sizeof kStale);
    std::memcpy(camera + camera_.inverseView + 0x40, &kStale, sizeof kStale);
}

// The camera `right` metres to its own right, looking the same way.
void Eyes::Aside(std::uint8_t* camera, float right) const {
    constexpr int kStale = -1;
    float x = 0;
    std::memcpy(&x, camera + 12 * sizeof(float), sizeof x);
    x -= right;
    std::memcpy(camera + 12 * sizeof(float), &x, sizeof x);
    std::memcpy(camera + camera_.inverseView, &kStale, sizeof kStale);
    std::memcpy(camera + camera_.inverseView + 0x40, &kStale, sizeof kStale);
}

void Eyes::Take(UINT eye) { context_->CopySubresourceRegion(eyes_.Get(), 0, eye * desc_.Width, 0, 0, screen_, 0, nullptr); }

// One of the renderer's pictures, or nothing where it has none.
ComPtr<ID3D11Texture2D> Eyes::Picture(void* renderer, unsigned member) const {
    const auto* const picture = *reinterpret_cast<std::uint8_t* const*>(static_cast<std::uint8_t*>(renderer) + member);
    auto* const view = picture ? *reinterpret_cast<ID3D11ShaderResourceView* const*>(picture + kPictureView) : nullptr;
    if (!view) return nullptr;
    ComPtr<ID3D11Resource> of;
    view->GetResource(&of);
    ComPtr<ID3D11Texture2D> texture;
    Check(of.As(&texture), "reading what anti-aliasing keeps");
    return texture;
}

// Whether that is of pictures of another size than the game has now.
bool Eyes::Stale(void* renderer, const History& own) const {
    const auto other = [&](const ComPtr<ID3D11Texture2D>& kept, unsigned member) {
        const ComPtr<ID3D11Texture2D> now = Picture(renderer, member);
        if (!kept || !now) return kept.Get() != now.Get();
        D3D11_TEXTURE2D_DESC a, b;
        kept->GetDesc(&a), now->GetDesc(&b);
        return a.Width != b.Width || a.Height != b.Height || a.Format != b.Format;
    };
    return other(own.kept, code_.kept) || other(own.depth, code_.keptDepth);
}

// The game's camera as the game had it, where it was last made ready for a headset.
void Eyes::PutCameraBack() {
    std::uint8_t* const camera = MainCamera();
    const std::optional<basis::Basis> clean = CleanView();
    if (camera && clean && PutLensBack(camera)) Place(camera, *clean);
}

void Eyes::BeforeEye(void* renderer, UINT eye) {
    if (!code_.history) return;
    History& own = histories_[eye];
    // Both start from what the game has.
    if (!own.has || Stale(renderer, own))
        for (const UINT each : {kRight, kLeft}) AfterEye(renderer, each);
    std::memcpy(reinterpret_cast<void*>(base_ + code_.history), own.state.data(), own.state.size());
    const auto put = [&](const ComPtr<ID3D11Texture2D>& from, unsigned member) {
        const ComPtr<ID3D11Texture2D> to = Picture(renderer, member);
        if (from && to) context_->CopyResource(to.Get(), from.Get());
    };
    put(own.kept, code_.kept);
    put(own.depth, code_.keptDepth);
}

void Eyes::AfterEye(void* renderer, UINT eye) {
    if (!code_.history) return;
    History& own = histories_[eye];
    std::memcpy(own.state.data(), reinterpret_cast<const void*>(base_ + code_.history), own.state.size());
    const auto keep = [&](ComPtr<ID3D11Texture2D>& to, unsigned member) {
        const ComPtr<ID3D11Texture2D> from = Picture(renderer, member);
        if (!from) {
            to.Reset();
            return;
        }
        D3D11_TEXTURE2D_DESC a, b{};
        from->GetDesc(&a);
        if (to) to->GetDesc(&b);
        if (a.Width != b.Width || a.Height != b.Height || a.Format != b.Format) {
            to.Reset();
            a.MiscFlags = 0;
            Check(device_->CreateTexture2D(&a, nullptr, &to), "CreateTexture2D (an eye's last picture)");
        }
        context_->CopyResource(to.Get(), from.Get());
    };
    keep(own.kept, code_.kept);
    keep(own.depth, code_.keptDepth);
    own.has = true;
}

void Eyes::LetGo() {
    eyes_.Reset();
    histories_ = {};
}

bool Eyes::Present(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const view::Mark& mark) {
    const std::lock_guard<std::mutex> hold(hold_);
    if (device_.Get() != device) LetGo();
    device_ = device;
    context_ = context;
    screen_ = screen;
    screen->GetDesc(&desc_);
    const bool whole = std::exchange(whole_, false), inside = std::exchange(inside_, false), begun = std::exchange(begun_, false);
    // It goes down with the rest.
    if (refused_ && headset_.Up()) headset_.Look(false);
    if (headset_.Up() && headset_.KeepsTime(begun)) {
        if (size_) size_->Drawn({desc_.Width, desc_.Height});
        try {
            view::PresentUnsynced(true);
            // Both hand their pictures to HeadStart by the same name.
            if (!headset_.Shows()) presenter_.LetGo();
            // One that was still drawn in 3D as VR came up goes by, and the headset keeps what it has.
            if (whole && inside) headset_.Show(device, screen, stereo::SplitD3D11::Pictures{eyes_.Get(), screen}, slot_);
            else if (!whole) headset_.Show(device, screen, std::nullopt, 0);
        } catch (const std::exception& e) {
            Refuse(e.what());
        }
        return true;
    }
    headset_.Down();
    view::PresentUnsynced(false);
    if (size_) size_->Want({});
    {
        const std::lock_guard<std::mutex> view(viewLock_);
        view_.reset(), panel_.reset();
    }
    if (whole && !inside) presenter_.TookAll(device, context, eyes_.Get(), screen, slot_);
    if (!in_) LetGo();
    return presenter_.Present(device, context, screen, mark);
}

}  // namespace

std::optional<basis::Basis> HeadFrom(const basis::Basis& clean) { return g ? g->HeadFrom(clean) : std::nullopt; }

std::optional<Wide> LensOfBoth() { return g ? g->LensOfBoth() : std::nullopt; }

void Install(const Discovery& camera, const Code& code, std::uintptr_t moduleBase, const std::wstring& settingsFile) {
    g = new Eyes(camera, code, moduleBase, settingsFile);
    const HANDLE thread = CreateThread(nullptr, 0, &Watching, nullptr, 0, nullptr);
    if (!thread) throw std::runtime_error("CreateThread failed, error " + std::to_string(GetLastError()));
    CloseHandle(thread);
}

}  // namespace uht::saber::combine::eyes
