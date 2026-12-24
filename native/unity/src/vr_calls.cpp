// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "vr_calls.h"

#include <d3d11.h>
#include <wrl/client.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>

#include "aim_marker_overlay.h"
#include "unity_vr.h"

namespace uht::unity::vr_calls {
namespace {

using Microsoft::WRL::ComPtr;
namespace log = cameraunlock::logging;

// One frame on its way to the render thread.
struct Frame {
    vr::View view;
    Placed eyes[2];
    // Unity's own, which outlive the event: it lets go of them on the same thread, after it.
    ID3D11Texture2D* textures[2]{};
    vr::Mark marks[2]{};
    bool world = false;
    bool linear = false, alphaSquared = false;
};

// How long the game waits for the headset's next frame. The app hands one in every 14 ms at the most, and an app
// that has stalled does not stall the game.
constexpr double kNextFrameMs = 100;

// More than the render thread is ever behind.
constexpr int kFrames = 8;
constexpr int kEnd = kFrames;

// Never taken down, as at exit that would run under the loader lock.
vr::ViewReader& g_reader = *new vr::ViewReader;
ID3D11Device* g_device = nullptr;
void (*g_standAside)() = nullptr;

// The main thread's.
Frame g_frame;
int g_next = 0;
// The writing of the View that the last picture was drawn from.
std::uint32_t g_drawn = 0;

std::mutex g_lock;  // guards g_frames
Frame g_frames[kFrames];

std::atomic<bool> g_failed{false};

// The render thread's.
vr::PublisherD3D11* g_publisher = nullptr;
bool g_showing = false;
bool g_paceSaid = false;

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

void Show(const Frame& frame) {
    if (!g_publisher) {
        g_standAside();
        g_publisher = new vr::PublisherD3D11(g_device, g_reader);
    }
    ComPtr<ID3D11DeviceContext> context;
    g_device->GetImmediateContext(&context);
    const ComPtr<ID3D11Texture2D> screen = Screen(context.Get());
    vr::Drawn drawn;
    drawn.screen = screen.Get();
    drawn.linearBlend = frame.linear;
    drawn.alphaSquared = frame.alphaSquared;
    if (frame.world) {
        drawn.id = frame.view.id;
        // Unity's textures on Direct3D are.
        drawn.upsideDown = true;
        for (int eye = 0; eye < 2; ++eye) {
            drawn.eyes[eye] = frame.textures[eye];
            drawn.fov[eye] = frame.view.eyes[eye].fov;
            drawn.marks[eye] = frame.marks[eye];
        }
    }
    g_publisher->Show(drawn);
    // The headset sets the pace, and the monitor's may be slower.
    view::PresentUnsynced(true);
    if (!g_paceSaid && view::AimMarkerSettled() && !view::AimMarkerDraws()) {
        g_paceSaid = true;
        log::Line("vr: the overlay did not install, so with vsync on in the game the headset gets no more pictures than the monitor does");
    }
}

void LetGo() {
    delete g_publisher;
    g_publisher = nullptr;
    g_showing = false;
    view::PresentUnsynced(false);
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
        Show(frame);
    } catch (const std::exception& e) {
        LetGo();
        Fail(e);
    }
}

int Queue() {
    const int at = g_next;
    g_next = (g_next + 1) % kFrames;
    g_drawn = g_reader.Sequence();
    const std::lock_guard<std::mutex> hold(g_lock);
    g_frames[at] = g_frame;
    return at;
}

// The internal calls, all on the main thread. A managed bool arrives as one byte.

struct Seen {
    std::int64_t id;
    std::int32_t width, height;
    Vector3 head;
};

// `texture` is any of the game's, for the device it is on.
void Start(ID3D11Texture2D* texture, std::uint8_t linear, std::uint8_t alphaSquared) {
    if (!g_device) texture->GetDevice(&g_device);
    g_frame.linear = linear != 0;
    g_frame.alphaSquared = alphaSquared != 0;
}

// 1 with VR up and the newest View taken in, 0 with VR down, -1 once something has failed for good. `next` waits
// for one that no picture was drawn from yet.
int Look(std::uint8_t next, Seen* seen) {
    if (g_failed.load()) return -1;
    try {
        if (next) g_reader.Await(g_drawn, kNextFrameMs);
        const std::optional<vr::View> view = g_reader.Read(NowMs());
        if (!view) return 0;
        g_frame.view = *view;
        *seen = {static_cast<std::int64_t>(view->id), static_cast<std::int32_t>(view->width), static_cast<std::int32_t>(view->height), FromOpenXr(view->head.at)};
        return 1;
    } catch (const std::exception& e) {
        Fail(e);
        return -1;
    }
}

void LevelOf(const Quaternion* camera, Quaternion* level) { *level = Level(*camera); }

void Place(int eye, const Vector3* from, const Quaternion* level, const Vector3* lean, float scale, Placed* placed) {
    g_frame.eyes[eye] = EyeInWorld(*from, *level, *lean, g_frame.view.head, g_frame.view.eyes[eye].fromHead, scale);
    *placed = g_frame.eyes[eye];
}

vr::Edges EdgesOf(int eye) {
    const vr::Fov& f = g_frame.view.eyes[eye].fov;
    return vr::EdgesOf(f.left, f.right, f.up, f.down);
}

// Column by column is how Unity keeps a matrix.
void Projection(int eye, float nearPlane, float farPlane, std::array<float, 16>* matrix) {
    *matrix = vr::Projection(EdgesOf(eye), nearPlane, farPlane);
}

float FieldOfView(int eye, float aspect) { return FieldAround(EdgesOf(eye), aspect); }

void* Events() { return reinterpret_cast<void*>(&Event); }

// The event that hands both eyes over, with the HUD on the screen and a mark at `aim`, where the game is aimed.
int World(ID3D11Texture2D* left, ID3D11Texture2D* right, std::uint8_t aimed, const Vector3* aim) {
    g_frame.world = true;
    g_frame.textures[0] = left;
    g_frame.textures[1] = right;
    for (int eye = 0; eye < 2; ++eye) g_frame.marks[eye] = aimed ? MarkOn(g_frame.eyes[eye], *aim) : vr::Mark{};
    return Queue();
}

// The event that hands the screen over as it is.
int Flat() {
    g_frame.world = false;
    return Queue();
}

int End() { return kEnd; }

}  // namespace

bool Showing() { return g_showing; }

void Register(const mono::Api& api, void (*standAside)()) {
    g_standAside = standAside;
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::Start", reinterpret_cast<const void*>(&Start));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::Look", reinterpret_cast<const void*>(&Look));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::LevelOf", reinterpret_cast<const void*>(&LevelOf));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::Place", reinterpret_cast<const void*>(&Place));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::Projection", reinterpret_cast<const void*>(&Projection));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::FieldOfView", reinterpret_cast<const void*>(&FieldOfView));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::Events", reinterpret_cast<const void*>(&Events));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::World", reinterpret_cast<const void*>(&World));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::Flat", reinterpret_cast<const void*>(&Flat));
    api.add_internal_call("UniversalHeadTracking.Unity.Vr::End", reinterpret_cast<const void*>(&End));
}

}  // namespace uht::unity::vr_calls
