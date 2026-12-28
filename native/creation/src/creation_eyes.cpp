// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_eyes.h"

#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <exception>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/process_memory.h>
#include <cameraunlock/memory/safe_memory.h>

#include "aim_marker_overlay.h"
#include "creation_view.h"
#include "feature_log.h"
#include "node_math.h"
#include "stereo/stereo_presenter.h"
#include "stereo/stereo_split_d3d11.h"

namespace uht::creation::eyes {
namespace {

namespace log = cameraunlock::logging;
namespace hooks = cameraunlock::hooks;
using Microsoft::WRL::ComPtr;

using DrawFn = void (*)(void* self, int marker);
using FrustumFn = void (*)(void* camera, float fov, float nearPlane, float farPlane, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t,
                           std::uintptr_t);
using UpdateFn = void (*)(void* node, float* time);

void Check(HRESULT hr, const char* what) {
    if (FAILED(hr)) throw std::runtime_error(std::string("3D: ") + what + " failed (" + std::to_string(static_cast<unsigned long>(hr)) + ")");
}

// The engine's array of the views it draws: each one's matrices now and as the last frame had them.
struct ViewArray {
    std::uint8_t* data;
    std::uint32_t room, unused, count;
};

class Eyes {
public:
    Eyes(const Layout& layout, Orientation orientation, const code::EyePasses& p, std::uintptr_t base, double screenUnits, const std::wstring& settingsFile)
        : L_(layout),
          o_(orientation),
          passes_(p),
          draw_(base + p.draw),
          setFrustum_(base + p.setFrustum),
          update_(reinterpret_cast<UpdateFn>(base + p.update)),
          armsEye_(reinterpret_cast<float*>(base + p.armsEye)),
          armsCamera_(reinterpret_cast<void**>(base + p.armsCamera)),
          views_(reinterpret_cast<ViewArray*>(base + p.viewState + p.viewsAt)),
          screenUnits_(screenUnits),
          presenter_(settingsFile, {false, false}, &uht::view::PresentOurOwn) {}

    // A few times a second, on a thread of ours.
    void Look();
    void Draw(void* self, int marker);
    void SetFrustum(void* camera);
    bool Present(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const uht::view::Mark& mark);

    DrawFn drawOriginal = nullptr;
    FrustumFn frustumOriginal = nullptr;

private:
    void PutIn();
    void TakeOut();
    void Refuse(const std::string& why);
    bool Prepare();
    bool DrawDeep(void* self, int marker);
    void Stand(std::uintptr_t node, const Transform& parent, const Transform& world);
    void KeepViews(std::size_t eye);
    void PutViews(std::size_t eye);
    void Take(UINT eye);
    void Say();

    const Layout L_;
    const Orientation o_;
    const code::EyePasses passes_;
    const std::uintptr_t draw_, setFrustum_;
    const UpdateFn update_;
    float* const armsEye_;
    void** const armsCamera_;
    ViewArray* const views_;
    const double screenUnits_;

    stereo::PresenterD3D11 presenter_;
    stereo::SplitD3D11 split_;
    std::atomic<bool> refused_{false}, in_{false};
    std::mutex hold_;  // over a frame drawn twice, and over the hooks going out
    bool made_ = false, composes_ = false;

    // The game's own thread only, which draws and presents.
    ID3D11DeviceContext* context_ = nullptr;
    ID3D11Texture2D* screen_ = nullptr;  // for its address: it is only looked at while the frame it was presented in is the last
    D3D11_TEXTURE2D_DESC screenDesc_{};
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11Texture2D> eyes_;
    ComPtr<ID3D11RenderTargetView> eyesView_;
    std::array<std::vector<std::uint8_t>, 2> kept_;
    std::array<float, 3> armsBy_{};            // the eye being drawn is this far from the game's own camera
    std::optional<std::array<float, 3>> armsAt_;  // what was written there for it
    int slot_ = 0;
    bool twice_ = false, said_ = false;
};

Eyes* g = nullptr;

void DrawDetour(void* self, int marker) { g->Draw(self, marker); }

void FrustumDetour(void* camera, float fov, float nearPlane, float farPlane, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d,
                   std::uintptr_t e) {
    g->frustumOriginal(camera, fov, nearPlane, farPlane, a, b, c, d, e);
    g->SetFrustum(camera);
}

bool PresentFrame(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const uht::view::Mark& mark) {
    return g->Present(device, context, screen, mark);
}

void Eyes::Refuse(const std::string& why) {
    if (refused_.exchange(true)) return;
    feature::Off("stereo", why);
    presenter_.Fail(why);
}

void Eyes::Look() {
    const bool wanted = !refused_ && presenter_.Wanted();
    if (wanted == in_) return;
    const std::lock_guard<std::mutex> hold(hold_);
    if (wanted) PutIn();
    else TakeOut();
}

void Eyes::PutIn() {
    try {
        auto& hm = hooks::HookManager::Instance();
        if (!made_) {
            hooks::CreateHookOrThrow(draw_, reinterpret_cast<void*>(&DrawDetour), &drawOriginal, "what draws the world's view");
            hooks::CreateHookOrThrow(setFrustum_, reinterpret_cast<void*>(&FrustumDetour), &frustumOriginal, "what sets a camera's frustum");
            made_ = true;
        }
        for (const std::uintptr_t at : {draw_, setFrustum_})
            if (const auto s = hm.EnableHook(reinterpret_cast<void*>(at)); s != hooks::HookStatus::Ok)
                throw std::runtime_error(std::string("a hook that 3D needs did not go in: ") + hooks::HookStatusToString(s));
        if (!std::exchange(composes_, true)) uht::view::ComposeD3D11Frames(&PresentFrame);
    } catch (const std::exception& e) {
        Refuse(e.what());
        return;
    }
    in_ = true;
    log::Line("3d: the world's view is drawn once for each eye from here");
}

void Eyes::TakeOut() {
    auto& hm = hooks::HookManager::Instance();
    for (const std::uintptr_t at : {draw_, setFrustum_})
        if (const auto s = hm.DisableHook(reinterpret_cast<void*>(at)); s != hooks::HookStatus::Ok)
            log::Line("3d: a hook did not come out (%s); it passes everything on", hooks::HookStatusToString(s));
    in_ = false;
    log::Line("3d: the world's view is the game's own again");
}

void Eyes::Draw(void* self, int marker) {
    const std::lock_guard<std::mutex> hold(hold_);
    twice_ = false;
    bool drawn = false;
    try {
        drawn = in_ && !refused_ && Prepare() && DrawDeep(self, marker);
    } catch (const std::exception& e) {
        Refuse(e.what());
        drawn = twice_;
    }
    twice_ = false;
    if (!drawn) drawOriginal(self, marker);
}

// The picture of both eyes, once a Present has shown what the game draws with.
bool Eyes::Prepare() {
    if (!context_) return false;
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

bool Eyes::DrawDeep(void* self, int marker) {
    const std::uintptr_t node = view::Node();
    const view::Shot shot = view::LastShot();
    if (!node || !shot.valid || !(shot.right > 0)) return false;
    const std::optional<stereo::Plan> plan = presenter_.Begin(screenUnits_);
    if (!plan) return false;

    const cameraunlock::memory::ProcessMemory mem;
    Transform local, world, parent;
    std::uint8_t localRaw[0x40], worldRaw[0x40];
    const std::uintptr_t root = mem.Ptr(node + L_.parent);
    if (!root || !ReadTransform(mem, node + L_.local, L_.storage, local) || !ReadTransform(mem, node + L_.world, L_.storage, world) ||
        !ReadTransform(mem, root + L_.world, L_.storage, parent) || !mem.Read(node + L_.local, localRaw, L_.transformSize) ||
        !mem.Read(node + L_.world, worldRaw, L_.transformSize))
        return false;

    const double apart = stereo::Separation(plan->depth, 1 / shot.right);
    double right[3];
    Axis(world.rot, o_, 2, right);
    slot_ = plan->slot;
    twice_ = true;

    PutViews(0);
    drawOriginal(self, marker);
    KeepViews(0);
    if (!said_) Say();
    Take(0);

    Transform there = world;
    for (int k = 0; k < 3; ++k) {
        there.t[k] += right[k] * apart;
        armsBy_[k] = static_cast<float>(right[k] * apart);
    }
    Stand(node, parent, there);
    PutViews(1);
    drawOriginal(self, marker);
    KeepViews(1);
    Take(1);

    if (armsAt_ && std::memcmp(armsEye_, armsAt_->data(), 12) == 0)
        for (int k = 0; k < 3; ++k) armsEye_[k] -= armsBy_[k];
    armsAt_.reset();
    armsBy_ = {};
    if (!cameraunlock::memory::SafeWriteBytes(node + L_.local, localRaw, L_.transformSize) ||
        !cameraunlock::memory::SafeWriteBytes(node + L_.world, worldRaw, L_.transformSize))
        throw std::runtime_error("3D: the game's camera could not be put back");
    float time[2] = {};
    update_(reinterpret_cast<void*>(node), time);

    // Says that the frame has both eyes: what the game draws on its back buffer from here is its menus.
    std::array<ID3D11RenderTargetView*, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> targets{};
    ComPtr<ID3D11DepthStencilView> depth;
    context_->OMGetRenderTargets(static_cast<UINT>(targets.size()), targets.data(), &depth);
    context_->OMSetRenderTargets(1, eyesView_.GetAddressOf(), nullptr);
    context_->OMSetRenderTargets(static_cast<UINT>(targets.size()), targets.data(), depth.Get());
    for (ID3D11RenderTargetView* const t : targets)
        if (t) t->Release();
    return true;
}

// The engine works the camera's world and its matrices out from the local each time it sets the frustum.
void Eyes::Stand(std::uintptr_t node, const Transform& parent, const Transform& world) {
    if (!view::WriteTransform(node + L_.local, LocalFor(parent, world, o_), L_.storage) || !view::WriteTransform(node + L_.world, world, L_.storage))
        throw std::runtime_error("3D: the camera could not be moved to the right eye");
    float time[2] = {};
    update_(reinterpret_cast<void*>(node), time);
}

void Eyes::KeepViews(std::size_t eye) { kept_[eye].assign(views_->data, views_->data + views_->count * passes_.viewBytes); }

// Last frame's matrices of the eye that is about to be drawn, for what is told from how a picture has moved.
void Eyes::PutViews(std::size_t eye) {
    if (!kept_[eye].empty() && kept_[eye].size() == views_->count * passes_.viewBytes) std::memcpy(views_->data, kept_[eye].data(), kept_[eye].size());
}

// The arms' camera gets its frustum just before it is put where the first-person skeleton has the eye.
void Eyes::SetFrustum(void* camera) {
    if (!twice_ || camera != *armsCamera_ || (armsAt_ && std::memcmp(armsEye_, armsAt_->data(), 12) == 0)) return;
    armsAt_.emplace();
    for (int k = 0; k < 3; ++k) (*armsAt_)[k] = armsEye_[k] += armsBy_[k];
}

void Eyes::Take(UINT eye) {
    const D3D11_BOX all{0, 0, 0, screenDesc_.Width, screenDesc_.Height, 1};
    context_->CopySubresourceRegion(eyes_.Get(), 0, eye * screenDesc_.Width, 0, 0, screen_, 0, &all);
}

void Eyes::Say() {
    said_ = true;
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
}

bool Eyes::Present(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const uht::view::Mark& mark) {
    std::optional<stereo::SplitD3D11::Pictures> frame;
    try {
        if (!in_ && eyes_) {
            split_.Unwatch();
            eyesView_.Reset(), eyes_.Reset();
        }
        frame = split_.Presenting(device, context, screen);
        if (frame) presenter_.TookAll(device, context, frame->eyes, frame->hud, slot_);
    } catch (const std::exception& e) {
        Refuse(e.what());
    }
    device_ = device;
    context_ = context;
    screen_ = screen;
    screen->GetDesc(&screenDesc_);
    const bool over = !frame && refused_;
    if (over) presenter_.LetGo();
    const bool drawn = !over && presenter_.Present(device, context, screen, mark);
    split_.Presented();
    return drawn;
}

}  // namespace

void Install(const Layout& layout, Orientation orientation, const code::EyePasses& passes, std::uintptr_t base, double screenUnits, const std::wstring& settingsFile) {
    g = new Eyes(layout, orientation, passes, base, screenUnits, settingsFile);
    std::thread([] {
        for (;;) {
            g->Look();
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
    }).detach();
}

}  // namespace uht::creation::eyes
