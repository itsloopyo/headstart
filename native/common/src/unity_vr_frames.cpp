// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "unity_vr_frames.h"

#include <d3d11.h>
#include <d3d9.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <chrono>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "aim_marker_overlay.h"
#include "d3d9_reset.h"
#include "stereo/d3d9_check.h"
#include "stereo/stereo_d3d12.h"
#include "vr/vr_publisher_d3d12.h"
#include "vr/vr_publisher_d3d9.h"
#include "vr/vr_slow_glass.h"

namespace uht::unity::vr_frames {
namespace {

using Microsoft::WRL::ComPtr;
namespace log = cameraunlock::logging;

// One frame on its way to the render thread.
struct Frame {
    vr::View view;
    // Where the HUD's panel is, and the View that says so.
    std::uint64_t hudId = 0;
    Quaternion panel{0, 0, 0, 1};
    Placed eyes[2];
    // Unity's own, which outlive the event: it lets go of them on the same thread, after it.
    IUnknown* textures[2]{};
    std::array<vr::Mark, 2> marks{};
    IUnknown* magnified = nullptr;
    std::array<vr::Glass, 2> glass{};
    bool world = false;
    bool linear = false, alphaSquared = false;
};

// How long the game waits for the headset's next frame. The app hands one in every 14 ms at the most, and an app
// that has stalled does not stall the game.
constexpr double kNextFrameMs = 100;

// More than the render thread is ever behind.
constexpr int kFrames = 8;
constexpr int kEnd = kFrames;

// More than the render thread and the GPU are ever behind the main thread.
constexpr std::uint64_t kPresentsOnTheWay = 60;

// Frames in a row that may go by on Direct3D 12 with no Present seen: the overlay is in, and does not know the game's
// swap chain or its queue. Some three seconds.
constexpr int kUnpresented = 300;

// Never taken down, as at exit that would run under the loader lock.
vr::ViewReader& g_reader = *new vr::ViewReader;
ID3D11Device* g_device = nullptr;
IDirect3DDevice9* g_device9 = nullptr;
bool g_lostSaid = false;
bool g_direct3D12 = false;
Hooks g_hooks;
D3D_DRIVER_TYPE g_bridgeOn = D3D_DRIVER_TYPE_HARDWARE;

// The main thread's.
Frame g_frame;
// What g_frame's View was read with, and how much less than that the player is raised.
float g_toldRaise = 0, g_lessRaise = 0;
Vector3 g_bodyForward{};
vr::Ground g_ground;
vr::AimLimits g_aimLimits;
Vector3 g_aimFrom{};
float g_aimScale = 1;
vr::AimDepth g_aimDepth;
vr::Zoom g_zoom;
bool g_through = false;
double g_mostTimes = 1;
vr::SlowGlass g_slowGlass;
vr::GlassDepth g_glassDepth;
int g_next = 0;
// The writing of the View that the last picture was drawn from.
std::uint32_t g_drawn = 0;

std::mutex g_lock;  // guards g_frames
Frame g_frames[kFrames];

std::atomic<bool> g_failed{false};
std::atomic<int> g_unpresented{0};

// The render thread's, which presents as well on Direct3D 9 and 12.
vr::PublisherD3D11* g_publisher = nullptr;
vr::PublisherD3D12* g_publisher12 = nullptr;
vr::PublisherD3D9* g_publisher9 = nullptr;
// What the next Present shows, on Direct3D 12: the frame's own command lists reach the queue only before that.
std::optional<Frame>& g_toPresent = *new std::optional<Frame>;
DWORD g_thread = 0;
bool g_showing = false;
bool g_paceSaid = false;

struct Spent {
    ComPtr<ID3D12Resource> texture;
    std::uint64_t goesAt;
};
std::mutex g_eyesLock;  // guards the four below
ComPtr<ID3D12Resource>& g_eyes12 = *new ComPtr<ID3D12Resource>;
ComPtr<ID3D12Resource>& g_glass12 = *new ComPtr<ID3D12Resource>;
std::vector<Spent>& g_spent = *new std::vector<Spent>;
std::uint64_t g_presents = 0;

void Fail(const std::exception& e) {
    if (!g_failed.exchange(true)) log::Line("vr: %s; the headset gets nothing more from this game until it is started again", e.what());
}

double NowMs() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

ComPtr<ID3D11Texture2D> Screen(ID3D11DeviceContext* context) {
    ComPtr<ID3D11RenderTargetView> view;
    context->OMGetRenderTargets(1, &view, nullptr);
    if (!view) throw std::runtime_error("the game had no screen bound where its frame was to be taken");
    ComPtr<ID3D11Resource> resource;
    view->GetResource(&resource);
    ComPtr<ID3D11Texture2D> texture;
    if (FAILED(resource.As(&texture))) throw std::runtime_error("the game's screen is not a 2D picture");
    return texture;
}

// What Drawn and Drawn12 have in common. The eyes are the caller's to name.
template <class D>
D Told(const Frame& frame) {
    D drawn;
    drawn.linearBlend = frame.linear;
    drawn.alphaSquared = frame.alphaSquared;
    if (!frame.world) return drawn;
    drawn.id = frame.view.id;
    drawn.hudId = frame.hudId;
    // Unity's textures on Direct3D are.
    drawn.upsideDown = true;
    for (int eye = 0; eye < 2; ++eye) {
        drawn.fov[eye] = frame.view.eyes[eye].fov;
        drawn.marks[eye] = frame.marks[eye];
        drawn.glass[eye] = frame.glass[eye];
    }
    return drawn;
}

void TakePace() {
    // The headset sets the pace, and the monitor's may be slower.
    view::PresentUnsynced(true);
    if (!g_paceSaid && view::AimMarkerSettled() && !view::AimMarkerDraws()) {
        g_paceSaid = true;
        log::Line("vr: the overlay did not install, so with vsync on in the game the headset gets no more pictures than the monitor does");
    }
}

void Show(const Frame& frame) {
    if (!g_publisher) {
        g_hooks.standAside();
        g_publisher = new vr::PublisherD3D11(g_device, g_reader);
    }
    ComPtr<ID3D11DeviceContext> context;
    g_device->GetImmediateContext(&context);
    const ComPtr<ID3D11Texture2D> screen = Screen(context.Get());
    vr::Drawn drawn = Told<vr::Drawn>(frame);
    drawn.screen = screen.Get();
    drawn.eyeBehind = frame.world;
    for (int eye = 0; frame.world && eye < 2; ++eye) drawn.eyes[eye] = static_cast<ID3D11Texture2D*>(frame.textures[eye]);
    if (frame.world) drawn.magnified = static_cast<ID3D11Texture2D*>(frame.magnified);
    g_publisher->Show(drawn);
    TakePace();
}

void LetGo() {
    delete g_publisher;
    g_publisher = nullptr;
    delete g_publisher9;
    g_publisher9 = nullptr;
    delete g_publisher12;
    g_publisher12 = nullptr;
    g_toPresent.reset();
    g_showing = false;
    view::PresentUnsynced(false);
}

void BeforeReset9(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS*) {
    if (g_publisher9 && g_publisher9->Device() == device) LetGo();
}

void Show9(const Frame& frame) {
    if (!g_publisher9) {
        g_hooks.standAside();
        d3d9_reset::Listen(g_device9, &BeforeReset9);
        g_publisher9 = new vr::PublisherD3D9(g_device9, g_bridgeOn, g_reader);
    }
    ComPtr<IDirect3DSurface9> screen, eyes[2], magnified;
    if (FAILED(g_device9->GetRenderTarget(0, &screen))) throw std::runtime_error("the game had no screen bound where its frame was to be taken");
    stereo::d3d9::RefuseWithoutAlpha(screen.Get());
    for (int eye = 0; frame.world && eye < 2; ++eye)
        if (FAILED(static_cast<IDirect3DTexture9*>(frame.textures[eye])->GetSurfaceLevel(0, &eyes[eye]))) throw std::runtime_error("an eye's texture has no picture");
    if (frame.world && frame.magnified && FAILED(static_cast<IDirect3DTexture9*>(frame.magnified)->GetSurfaceLevel(0, &magnified)))
        throw std::runtime_error("the glass' texture has no picture");
    g_publisher9->Show(Told<vr::Drawn>(frame), {screen.Get(), {eyes[0].Get(), eyes[1].Get()}, magnified.Get()});
    TakePace();
}

void __stdcall Event(int id) {
    if (id == kEnd) {
        LetGo();
        return;
    }
    if (g_failed.load()) return;
    g_showing = true;
    Frame frame;
    {
        const std::lock_guard<std::mutex> hold(g_lock);
        frame = g_frames[id];
    }
    try {
        if (g_device9) {
            if (!stereo::d3d9::Lost(g_device9)) Show9(frame);
            else if (!std::exchange(g_lostSaid, true))
                log::Line("vr: the game has lost its Direct3D 9 device for now, as when a player leaves its full screen; no frame goes to the headset until it is back");
            return;
        }
        if (!g_direct3D12) {
            Show(frame);
            return;
        }
        if (view::AimMarkerSettled()) {
            if (!view::AimMarkerDraws()) throw std::runtime_error("the overlay that sees the game's frames did not install");
            if (++g_unpresented > kUnpresented) throw std::runtime_error("the overlay sees none of the game's frames go to the screen");
        }
        g_thread = GetCurrentThreadId();
        g_toPresent = frame;
    } catch (const std::exception& e) {
        LetGo();
        // It can be lost in the middle of a frame.
        if (!g_device9 || !stereo::d3d9::Lost(g_device9)) Fail(e);
    }
}

void StandHudBy(const vr::View& view) {
    g_frame.hudId = view.id;
    g_frame.panel = TurnFromOpenXr(view.panel);
}

int Queue() {
    const int at = g_next;
    g_next = (g_next + 1) % kFrames;
    g_drawn = g_reader.Sequence();
    {
        const std::lock_guard<std::mutex> hold(g_lock);
        g_frames[at] = g_frame;
    }
    // The game's scripts lay out the next frame's HUD before its first Look.
    StandHudBy(g_frame.view);
    return at;
}

vr::Edges EdgesOf(int eye) {
    const vr::Fov& f = g_frame.view.eyes[eye].fov;
    return vr::EdgesOf(f.left, f.right, f.up, f.down);
}

void Spend(ComPtr<ID3D12Resource>& texture) {
    if (texture) g_spent.push_back({std::move(texture), g_presents + kPresentsOnTheWay});
    texture.Reset();
}

ID3D12Resource* Make12(ComPtr<ID3D12Resource>& in, ID3D12Resource* like, int width, int height) {
    ComPtr<ID3D12Device> device;
    if (FAILED(like->GetDevice(IID_PPV_ARGS(&device)))) throw std::runtime_error("a texture of the game's has no Direct3D 12 device");
    ComPtr<ID3D12Resource> made = stereo::MakeEyes(device.Get(), static_cast<UINT>(width), static_cast<UINT>(height), like->GetDesc().Format);
    const std::lock_guard<std::mutex> hold(g_eyesLock);
    Spend(in);
    in = made;
    return made.Get();
}

}  // namespace

void Begin(const Hooks& hooks, D3D_DRIVER_TYPE bridgeOn) {
    g_hooks = hooks;
    g_bridgeOn = bridgeOn;
}

void Start(IUnknown* texture, bool linear, bool alphaSquared) {
    g_frame.linear = linear;
    g_frame.alphaSquared = alphaSquared;
    if (g_device || g_device9 || g_direct3D12) return;
    ComPtr<IDirect3DTexture9> texture9;
    ComPtr<ID3D11Texture2D> texture11;
    ComPtr<ID3D12Resource> texture12;
    if (SUCCEEDED(texture->QueryInterface(IID_PPV_ARGS(&texture11)))) {
        texture11->GetDevice(&g_device);
    } else if (SUCCEEDED(texture->QueryInterface(IID_PPV_ARGS(&texture12)))) {
        g_direct3D12 = true;
        g_hooks.compose12();
    } else if (SUCCEEDED(texture->QueryInterface(IID_PPV_ARGS(&texture9)))) {
        texture9->GetDevice(&g_device9);
    } else {
        throw std::runtime_error("a texture of the game's is not Direct3D 9's, 11's or 12's");
    }
}

bool Direct3D12() { return g_direct3D12; }

int Look(bool next, bool centred, Seen* seen) {
    if (g_failed.load()) return -1;
    try {
        if (next) g_reader.Await(g_drawn, kNextFrameMs);
        const std::optional<vr::View> view = g_reader.Read(NowMs());
        if (!view) {
            g_bodyForward = {};
            g_aimDepth = {};
            g_frame.hudId = 0;
            return 0;
        }
        g_aimLimits = vr::AimLimitsOf(*view);
        g_frame.view = *view;
        // The first with a pose. After that only a frame that goes out moves it (Queue): where the last was never handed
        // over, the game's scripts have laid this one's HUD out by the one before that.
        if (!g_frame.hudId) StandHudBy(*view);
        for (vr::Eye& eye : g_frame.view.eyes)
            if (centred) eye.fov = vr::Centred(eye.fov);
        *seen = {static_cast<std::int64_t>(view->id), static_cast<std::int32_t>(view->width), static_cast<std::int32_t>(view->height),
                 FromOpenXr({view->head.at[0], view->head.at[1] - view->raise, view->head.at[2]}), view->raise};
        g_toldRaise = view->raise;
        RaisedBy(std::max(0.0f, g_toldRaise - g_lessRaise));
        return 1;
    } catch (const std::exception& e) {
        Fail(e);
        return -1;
    }
}

void RaisedBy(float metres) {
    vr::View& view = g_frame.view;
    view.head.at[1] += metres - view.raise;
    view.raise = metres;
    g_lessRaise = g_toldRaise - metres;
}

Quaternion Body(const Quaternion& camera, const Vector3& up, bool hasAim) {
    return Level(camera, up, g_aimLimits, hasAim ? g_bodyForward : Vector3{});
}

void Stand(std::int64_t ground, const Quaternion& turned) {
    const vr::Vec to = g_ground.Turn({g_bodyForward.x, g_bodyForward.y, g_bodyForward.z}, ground, {turned.x, turned.y, turned.z, turned.w});
    g_bodyForward = {to[0], to[1], to[2]};
}

Placed Place(int eye, const Vector3& from, const Quaternion& level, const Vector3& lean, float scale) {
    // HUD queries can preview the next heading before the game finishes moving its camera.
    if (eye == 0) {
        g_bodyForward = Turned(level, {0, 0, 1});
        g_aimFrom = from;
        g_aimScale = scale;
    }
    g_frame.eyes[eye] = EyeInWorld(from, level, lean, g_frame.view.head, g_frame.view.eyes[eye].fromHead, scale);
    return g_frame.eyes[eye];
}

std::array<float, 16> Projection(int eye, float nearPlane, float farPlane) { return vr::Projection(EdgesOf(eye), nearPlane, farPlane); }

float FieldOfView(int eye, float aspect) { return FieldAround(EdgesOf(eye), aspect); }

Sight SightOf(bool hud, const Vector3& from, const Quaternion& level, float scale, float aspect) {
    const vr::View& v = g_frame.view;
    const Vector3 head = FromOpenXr(v.head.at);
    if (hud) return SightOfHud(from, level, g_frame.panel, head, scale, aspect, v.raise);
    const Vector3 lean{head.x * scale, head.y * scale, head.z * scale};
    const Placed eyes[2]{EyeInWorld(from, level, lean, v.head, v.eyes[0].fromHead, scale), EyeInWorld(from, level, lean, v.head, v.eyes[1].fromHead, scale)};
    return SightOfEyes(eyes, {EdgesOf(0), EdgesOf(1)}, static_cast<float>(v.width) / static_cast<float>(v.height));
}

OnPanel CanvasOnPanel(const Vector3& eye, const Vector3& from, const Quaternion& level, float scale, float reach, float across) {
    // The world is as much lower to the player as their eyes are raised, and the panel is not.
    const Vector3 up = Turned(level, {0, g_frame.view.raise * scale, 0});
    return unity::CanvasOnPanel(eye, {from.x + up.x, from.y + up.y, from.z + up.z}, level, g_frame.panel, scale, reach, across);
}

EventFn Events() { return &Event; }

float GlassField(float field, bool through, bool aiming, float setting) {
    const double times = g_zoom.Update(field, through, aiming, NowMs(), setting);
    if (through) g_mostTimes = std::max(g_mostTimes, times);
    if (through != g_through) {
        g_through = through;
        if (through) log::Line("vr: the player looks through a scope: the game's view is %.1f degrees, and %.1f without the zoom", field, g_zoom.Unzoomed());
        else log::Line("vr: the scope is down, after magnifying %.1f times at most", std::exchange(g_mostTimes, 1.0));
    }
    return vr::KeepsGlass(g_slowGlass, times > 1, g_reader, g_frame.view, NowMs()) ? vr::GlassFovDeg(times) : 0;
}

int GlassPixels() { return vr::GlassPixels(g_frame.view); }

void Magnify(IUnknown* picture, const Quaternion& clean, const Vector3& aim) {
    const Vector3 ray{aim.x - g_aimFrom.x, aim.y - g_aimFrom.y, aim.z - g_aimFrom.z};
    const float along = std::hypot(ray.x, ray.y, ray.z);
    if (!(along > 0)) return;
    const float part = g_glassDepth.Update(along / g_aimScale, NowMs()) * g_aimScale / along;
    g_frame.glass = GlassAt(g_frame.eyes, {g_aimFrom.x + ray.x * part, g_aimFrom.y + ray.y * part, g_aimFrom.z + ray.z * part}, clean, g_aimScale);
    if (g_frame.glass[0].shown) g_frame.magnified = picture;
}

int World(IUnknown* left, IUnknown* right, bool aimed, const Vector3& aim) {
    g_frame.world = true;
    g_frame.textures[0] = left;
    g_frame.textures[1] = right;
    if (aimed && !g_frame.magnified) g_frame.marks = AimMarks(g_frame.eyes, g_aimFrom, aim, g_aimScale, g_aimDepth, NowMs());
    else {
        g_frame.marks = {};
        g_aimDepth = {};
    }
    const int at = Queue();
    g_frame.magnified = nullptr;
    g_frame.glass = {};
    return at;
}

int Flat() {
    g_bodyForward = {};
    g_aimDepth = {};
    g_frame.world = false;
    return Queue();
}

int End() { return kEnd; }

ID3D12Resource* MakeEyes12(ID3D12Resource* like, int width, int height) {
    return Make12(g_eyes12, like, width * 2, height);
}

void FreeEyes12() {
    const std::lock_guard<std::mutex> hold(g_eyesLock);
    Spend(g_eyes12);
}

ID3D12Resource* MakeGlass12(ID3D12Resource* like, int size) { return Make12(g_glass12, like, size, size); }

void FreeGlass12() {
    const std::lock_guard<std::mutex> hold(g_eyesLock);
    Spend(g_glass12);
}

bool Showing() { return g_showing; }

bool Present12(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen) {
    {
        const std::lock_guard<std::mutex> hold(g_eyesLock);
        const std::uint64_t now = ++g_presents;
        std::erase_if(g_spent, [&](const Spent& s) { return s.goesAt <= now; });
    }
    g_unpresented = 0;
    if (!g_showing) return false;
    const std::optional<Frame> frame = std::exchange(g_toPresent, std::nullopt);
    if (!frame) return true;
    try {
        if (GetCurrentThreadId() != g_thread) throw std::runtime_error("the game presents on another thread than it draws on");
        if (g_publisher12 && !g_publisher12->On(device, queue)) {
            delete g_publisher12;
            g_publisher12 = nullptr;
        }
        if (!g_publisher12) {
            g_hooks.standAside();
            g_publisher12 = new vr::PublisherD3D12(device, queue, g_reader);
        }
        vr::Drawn12 drawn = Told<vr::Drawn12>(*frame);
        drawn.screen = screen;
        if (frame->world) {
            drawn.eyes[0] = static_cast<ID3D12Resource*>(frame->textures[0]);
            drawn.magnified = static_cast<ID3D12Resource*>(frame->magnified);
            drawn.together = true;
            drawn.eyeBehind = true;
        }
        g_publisher12->Show(drawn);
        TakePace();
    } catch (const std::exception& e) {
        LetGo();
        Fail(e);
    }
    return true;
}

}  // namespace uht::unity::vr_frames
