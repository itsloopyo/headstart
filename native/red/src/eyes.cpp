// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "eyes.h"

#include <d3d12.h>
#include <intrin.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_marker_overlay.h"
#include "eye_lens.h"
#include "eye_stubs.h"
#include "game.h"
#include "lean.h"
#include "paths.h"
#include "pointer_fit.h"
#include "red_frame.h"
#include "vr/standing.h"
#include "stereo/d3d12_bridge.h"
#include "stereo/stereo_d3d12.h"
#include "stereo/stereo_presenter.h"
#include "stereo_sites.h"
#include "vr/headset.h"

namespace uht::red::eyes {
namespace {

namespace log = cameraunlock::logging;
namespace cu = cameraunlock::unreal;
using Microsoft::WRL::ComPtr;

// What the engine keeps where, each read in the code that Find goes by.
constexpr std::size_t kHolder = 0x4680, kScreenSoftware = 0x10;           // of the renderer, and of what it holds
using lens::Asking, lens::kApart, lens::kAspect, lens::kFov, lens::kLensAhead, lens::kZoom;
constexpr std::size_t kQuaternion = 0x10;                                 // of a camera, after its fixed point place
constexpr std::size_t kHasEyes = 0x399, kEyes = 0x3D0;                    // the first a flag in its lowest bit
constexpr std::uint8_t kIsEye = 2;                                        // its second bit
constexpr std::size_t kWhichEye = 0x398;                                  // 1 or 2, where the second bit of kHasEyes says it is one
constexpr std::size_t kViewCamera = 0xE0;                                 // of a view
constexpr std::size_t kSeparation = 0x50, kConvergence = 0x54;            // of an eye pair's params, in metres
constexpr std::size_t kNodeView = 0x18, kNodeFlags = 0x30;                // of a drawing step
constexpr std::size_t kViewBits = 0x25B8;                                 // of a view, the second word of them
constexpr std::uint64_t kStereoBit = 1ull << 34, kDepthStepBit = 1ull << 35;
constexpr std::size_t kTextureSize = 0xB0, kTexture = 0x2F1D8, kTargetView = 0x2F218, kOnlyTargetView = 0x2F1F0;
constexpr std::size_t kWantedWidth = 0x8C, kWantedHeight = 0x90, kWindowMode = 0x98;  // of an output; the last a byte
constexpr std::uint8_t kFullScreen = 2;
constexpr std::size_t kMadeUp = 0xCD;                                     // of an output: which maker's frame generation is wanted
constexpr std::size_t kDrawing = 0x198, kCommandList = 0x30;              // of the thread, and of its drawing state

// How far off what sits on the screen is, in metres, before the player's own setting.
constexpr double kScreenAt = 2;
// The engine turns each eye's lens towards a point this far ahead. The presenter moves the pictures apart itself.
constexpr float kAhead = 10000;

template <class T>
T At(const void* p, std::size_t o) {
    T v;
    std::memcpy(&v, static_cast<const std::uint8_t*>(p) + o, sizeof v);
    return v;
}

// A frame that a player stands inside, from the thread that places its camera to the one that has drawn it.
struct Placement {
    std::int32_t at[3]{};
    float q[4]{};
    std::array<std::int32_t, 3> eyes[2]{};
    int slot = -1;
    vr::View view;
};

struct State {
    std::uintptr_t base = 0;
    stereo_sites::Sites sites;
    std::uint32_t cullPair = 0;  // 0 where it was not found
    std::uint32_t stillMoved = 0;  // as well
    std::uint32_t shaded = 0;      // as well
    stereo::PresenterD3D11* presenter = nullptr;
    stereo::PresenterD3D12* presenter12 = nullptr;
    headset::Headset headset;
    // The main thread only.
    headset::FlatFor flatFor;
    std::optional<cu::FQuat4d> body;
    vr::AimDepth aimDepth;
    struct OffWalls {
        cameraunlock::camera::LeanClamp clamp;
        Vec3 from;
        std::uint64_t ms = 0;
    } lean, rest;
    uht::view::LeanQuery restQuery;
    bool stands = false, plays = false, enlarged = false;
    std::optional<stereo::Plan> plan;  // of this frame, in 3D
    struct {
        Vec3 from;
        Rot facing;
        std::array<headset::Place, 2> eyes;
        int slot = 0;
    } aim;

    bool tried = false, works = false;  // the hooks
    Asking asking;
    std::uint8_t wasOverridden = 0, wasStereo = 0;
    std::atomic<float> separation{0};
    std::atomic<float> shape{16.0f / 9};  // of the picture, which the HUD's own is
    std::atomic<int> slot{0};
    stubs::Told told{{-0.032f, 0, 0.6f, 0.001f}, {0.032f, 0, 0.6f, 0.001f}, {60, 34}};
    alignas(4) std::uint8_t drawing = 0;  // the engine is to draw both eyes; read by the stubs
    // From before the first frame with both eyes until after the last, no frames are to be made up from them. Read by the
    // stubs, and where the output is applied.
    std::uint8_t noMadeUp = 0;

    // What the picture is to be in place of the window's size, 0 for that.
    std::atomic<std::uint32_t> width{0}, height{0};
    // While it is that, what the window is to be all the same; read by a stub.
    alignas(4) std::uint32_t window[2]{};

    std::mutex lock;  // guards the four below
    std::deque<Placement> placed;  // newest first
    std::array<vr::View, headset::Headset::kSlots> views;
    ComPtr<ID3D12Resource> hud;
    std::deque<ComPtr<ID3D12Resource>> old;
    std::atomic<int> inside{-1};         // the slot of the player who stands inside it, below 0 for a frame in 3D
    std::atomic<bool> composed{false};  // the frame on its way has both eyes, and its HUD is in `hud`

    // The presenting thread only.
    ComPtr<ID3D12Resource> eyes;
    ComPtr<ID3D12Fence> fence;
    UINT64 signalled = 0;
    int odd = 0;  // frames in a row with a HUD that is no copy for the back buffer
    struct Copying {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        UINT64 done = 0;
    };
    std::array<Copying, 4> copies;
    std::size_t nextCopy = 0;
};
State* g = nullptr;  // leaked, as the overlay is

void (*g_eyePair)(std::uint8_t* camera, std::uint8_t* params) = nullptr;
float* (*g_onScreen)(void* interfaces, float* out, const float* world) = nullptr;
float* (*g_onScreenOfEye)(void* interfaces, float* out, const float* world) = nullptr;  // never called
std::uint8_t* (*g_viewBits)(void* renderer, std::uint8_t* out, void* view, void* scene) = nullptr;

void (*g_heldLens)(const std::uint8_t* lens, std::uint8_t* camera) = nullptr;
void (*g_outputSize)(std::uint8_t* output) = nullptr;
void (*g_cullPair)(std::uint8_t* camera) = nullptr;

// For good in this run. The headset's side goes on by itself where it is not told.
void Refuse(const std::string& why) {
    g->presenter->Fail(why);
    g->headset.CannotBe(why);
}

std::uint8_t* Global(std::uint32_t rva) { return reinterpret_cast<std::uint8_t*>(g->base + rva); }

bool ScreenSoftwareRuns() {
    const auto* renderer = At<std::uint8_t*>(Global(g->sites.renderer), 0);
    const auto* holder = renderer ? At<std::uint8_t*>(renderer, kHolder) : nullptr;
    return !holder || At<void*>(holder, kScreenSoftware);
}

// Puts `code` in the way of `site`. Its last eight bytes are where it goes on from, and are filled in here.
void Divert(std::uint32_t site, stubs::Code code, const char* what) {
    code.Jump(0);
    const std::vector<std::uint8_t>& c = code.All();
    auto* stub = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, c.size(), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!stub) throw std::runtime_error(std::string("no memory for the hook of ") + what);
    std::memcpy(stub, c.data(), c.size());
    const auto protect = [&](DWORD to) {
        DWORD old;
        if (!VirtualProtect(stub, c.size(), to, &old)) throw std::runtime_error(std::string("the memory of the hook of ") + what + " could not be changed");
    };
    // MinHook takes only a detour that is executable already.
    protect(PAGE_EXECUTE_READ);
    void* trampoline = nullptr;
    cameraunlock::hooks::CreateHookOrThrow(Global(site), stub, &trampoline, what);
    protect(PAGE_READWRITE);
    std::memcpy(stub + c.size() - 8, &trampoline, 8);
    protect(PAGE_EXECUTE_READ);
    FlushInstructionCache(GetCurrentProcess(), stub, c.size());
}

template <class T>
void Put(std::uint8_t* p, std::size_t o, T v) {
    std::memcpy(p + o, &v, sizeof v);
}

// What the engine calls a frame's camera may have been moved a little since it was placed.
Placement* PlacedAt(const std::uint8_t* camera) {
    std::array<std::int32_t, 3> at;
    std::array<float, 4> q;
    std::memcpy(at.data(), camera, sizeof at);
    std::memcpy(q.data(), camera + kQuaternion, sizeof q);
    Placement* best = nullptr;
    double least = 0;
    for (Placement& p : g->placed) {
        const std::optional<double> off = lens::Apart(at, q, std::to_array(p.at), std::to_array(p.q));
        if (off && (!best || *off < least)) best = &p, least = *off;
    }
    return best;
}

std::array<vr::Fov, 2> Fovs(const vr::View& v) { return {lens::Drawn(v.eyes[0].fov), lens::Drawn(v.eyes[1].fov)}; }

void StandPair(std::uint8_t* camera, std::uint8_t* params, Placement& p) {
    const auto update = reinterpret_cast<void (*)(std::uint8_t*)>(g->base + g->sites.update);
    const auto place = reinterpret_cast<void (*)(std::uint8_t*, const std::int32_t*, const float*)>(g->base + g->sites.place);
    const std::array<vr::Fov, 2> drawn = Fovs(p.view);
    const lens::Camera around = lens::Around(drawn);
    Put(camera, kFov, around.fov);
    Put(camera, kAspect, around.aspect);
    Put(camera, kZoom, 1.0f);  // a headset's whole view is never magnified
    update(camera);
    g_eyePair(camera, params);
    const cu::FQuat4d turn = frame::QuatFromRed(p.q);
    for (std::size_t i = 0; i < 2; ++i) {
        auto* eye = At<std::uint8_t*>(camera, kEyes + 8 * i);
        lens::Give(eye, lens::Of(drawn[i], i == 1));
        const headset::Place to = headset::EyeOf(p.view, i, {{0, 0, 0}, turn}, 100);
        double metres[3];
        frame::ToRed({to.at.X, to.at.Y, to.at.Z}, metres);
        std::int32_t fixed[3];
        for (int k = 0; k < 3; ++k) fixed[k] = p.at[k] + static_cast<std::int32_t>(std::llround(metres[k] * frame::kFixedPerMetre));
        float q[4];
        frame::QuatToRed(to.turn, q);
        place(eye, fixed, q);
        update(eye);
        std::copy(fixed, fixed + 3, p.eyes[i].begin());
    }
}

void EyePair(std::uint8_t* camera, std::uint8_t* params) {
    {
        const std::lock_guard hold(g->lock);
        if (Placement* p = PlacedAt(camera)) {
            StandPair(camera, params, *p);
            return;
        }
    }
    // The engine has none between them for the camera of what is held.
    Put(params, kSeparation, g->separation.load(std::memory_order_relaxed));
    Put(params, kConvergence, kAhead);
    g_eyePair(camera, params);
}

lens::Camera Seeing(const vr::View& view) {
    std::array<lens::Seat, 2> seats;
    for (std::size_t i = 0; i < 2; ++i) {
        const headset::Place eye = headset::EyeOf(view, i, {{0, 0, 0}, {0, 0, 0, 1}}, 1);
        seats[i] = {lens::Drawn(view.eyes[i].fov), eye.at, eye.turn};
    }
    return lens::Seeing(seats);
}

void CullBy(std::uint8_t* camera, const std::optional<lens::Camera>& sees) {
    lens::Cull(camera, sees, g_cullPair, reinterpret_cast<void (*)(std::uint8_t*)>(g->base + g->sites.update));
}

void CullPair(std::uint8_t* camera) {
    std::optional<lens::Camera> sees;
    {
        const std::lock_guard hold(g->lock);
        if (const Placement* p = PlacedAt(camera)) sees = Seeing(p->view);
    }
    CullBy(camera, sees);
}

// How a camera stands, and what it sees by.
struct Pose {
    std::int32_t at[3];
    float q[4], fov, aspect, zoom, apart, ahead;
    explicit Pose(const std::uint8_t* c)
        : fov(At<float>(c, kFov)), aspect(At<float>(c, kAspect)), zoom(At<float>(c, kZoom)), apart(At<float>(c, kApart)), ahead(At<float>(c, kLensAhead)) {
        std::memcpy(at, c, sizeof at);
        std::memcpy(q, c + kQuaternion, sizeof q);
    }
    void See(std::uint8_t* c) const {
        Put(c, kFov, fov);
        Put(c, kAspect, aspect);
        Put(c, kZoom, zoom);
    }
};

// What the player holds is drawn by copies of the frame's camera with a lens of their own. Giving them that puts both eyes
// where the camera is, which would leave what is held flat and further off than the world: they go back where they were,
// and in a headset see by their own lenses.
void HeldLens(const std::uint8_t* lens, std::uint8_t* camera) {
    if (!(At<std::uint8_t>(camera, kHasEyes) & 1)) return g_heldLens(lens, camera);
    std::uint8_t* const eyes[] = {At<std::uint8_t*>(camera, kEyes), At<std::uint8_t*>(camera, kEyes + 8)};
    const Pose whole(camera), was[] = {Pose(eyes[0]), Pose(eyes[1])};
    g_heldLens(lens, camera);
    bool inside;
    {
        const std::lock_guard hold(g->lock);
        inside = PlacedAt(camera) != nullptr;
    }
    const auto update = reinterpret_cast<void (*)(std::uint8_t*)>(g->base + g->sites.update);
    const auto place = reinterpret_cast<void (*)(std::uint8_t*, const std::int32_t*, const float*)>(g->base + g->sites.place);
    if (inside) {
        whole.See(camera);
        update(camera);
    }
    for (std::size_t i = 0; i < 2; ++i) {
        if (inside) was[i].See(eyes[i]);
        Put(eyes[i], kApart, was[i].apart);
        Put(eyes[i], kLensAhead, was[i].ahead);
        place(eyes[i], was[i].at, was[i].q);
        update(eyes[i]);
    }
}

// Where the interface asks for a place in the world on its picture, to mark it there. That picture hangs on a panel in the
// room, so what the player looks at through it is not where the frame's camera, which turns with the head, has it.
float* OnScreen(void* interfaces, float* out, const float* world) {
    g_onScreen(interfaces, out, world);
    const std::lock_guard hold(g->lock);
    if (g->placed.empty()) return out;
    const Placement& p = g->placed.front();
    const cu::FQuat4d panel = headset::Turn(p.view.panel);
    const cu::FQuat4d faces = cu::QuatMul(cu::QuatMul(frame::QuatFromRed(p.q), cu::QuatInv(headset::Turn(p.view.head.turn))), panel);
    double off[3];
    for (int k = 0; k < 3; ++k) off[k] = world[k] - p.at[k] / frame::kFixedPerMetre;
    const Vec3 cm = frame::FromRed(off);
    const cu::FVector to = cu::QuatRotateVec(cu::QuatInv(faces), {cm.x / 100, cm.y / 100, cm.z / 100});
    const vr::Edges edges = vr::EdgesOfHud(vr::FromPanel(p.view, p.view.panel), g->shape.load(std::memory_order_relaxed));
    std::ranges::copy(lens::Through(edges, {static_cast<float>(to.X), static_cast<float>(to.Y), static_cast<float>(to.Z)}), out);
    return out;
}

// The same for one eye. A mark goes as far to the other side of the first as this is from it, to seem as far off as its
// place. The HUD is one picture for both eyes, so it is to stay.
float* OnScreenOfEye(void* interfaces, float* out, const float* world) { return OnScreen(interfaces, out, world); }

// The volume that haze in the air is worked out in is one for both eyes, and is seen wrong by eyes that are not turned
// alike, as in a headset with its screens at an angle: one eye had a white sky and the other a blue one.
bool TurnedApart(const std::uint8_t* camera) {
    if (!(At<std::uint8_t>(camera, kHasEyes) & 1)) return false;
    std::array<float, 4> q[2];
    for (std::size_t i = 0; i < 2; ++i) std::memcpy(q[i].data(), At<const std::uint8_t*>(camera, kEyes + 8 * i) + kQuaternion, sizeof q[i]);
    return lens::TurnedApart(q[0], q[1]);
}

std::uint8_t* ViewBits(void* renderer, std::uint8_t* out, void* view, void* scene) {
    std::uint8_t* bits = g_viewBits(renderer, out, view, scene);
    auto second = At<std::uint64_t>(bits, 8);
    if (second & kStereoBit) {
        second &= ~kDepthStepBit;  // it reads the screen's software
        std::memcpy(bits + 8, &second, sizeof second);
        const std::uint64_t first = lens::Effects(At<std::uint64_t>(bits, 0), g->headset.Up(),
                                                  TurnedApart(static_cast<const std::uint8_t*>(view) + kViewCamera));
        std::memcpy(bits, &first, sizeof first);
    }
    return bits;
}

// A thread that draws, in the step that works out how far still things moved from how the camera did.
void StillMoved(float* matrix, const std::uint8_t* camera) {
    if (At<std::uint8_t>(camera, kHasEyes) & kIsEye) lens::Still(matrix, At<float>(camera, lens::kLeft), At<float>(camera, lens::kRight));
}

// A thread that draws, in the step that darkens corners and creases.
void Shade(float* both, const float* eyes) {
    lens::Shade(both, eyes);
}

void DarkensWalls(const std::exception& e) { log::Line("3D: in a headset walls in the shade may go dark near the middle of each eye: %s", e.what()); }

void SmearsStill(const std::exception& e) { log::Line("3D: in a headset the ground and walls may smear as the head turns: %s", e.what()); }

// The window stays as it is, and shows the picture scaled to it. What the game wanted is what it reads afterwards.
void Resized(std::uint8_t* output) {
    const std::uint32_t width = g->width.load(std::memory_order_relaxed), height = g->height.load(std::memory_order_relaxed);
    if (!width || output[kWindowMode] == kFullScreen) {
        pointer::Picture({});
        return g_outputSize(output);
    }
    const auto wide = At<std::uint32_t>(output, kWantedWidth), tall = At<std::uint32_t>(output, kWantedHeight);
    g->window[0] = wide, g->window[1] = tall;
    std::memcpy(output + kWantedWidth, &width, sizeof width);
    std::memcpy(output + kWantedHeight, &height, sizeof height);
    g_outputSize(output);
    g->window[0] = 0;
    pointer::Picture({static_cast<LONG>(width), static_cast<LONG>(height)});
    std::memcpy(output + kWantedWidth, &wide, sizeof wide);
    std::memcpy(output + kWantedHeight, &tall, sizeof tall);
}

// Frames made up from ours would be of two eyes side by side, with no HUD. NVIDIA's and Intel's are held off at the stubs,
// and AMD's here, where the output is given what makes them.
void OutputSize(std::uint8_t* output) {
    const std::uint8_t madeUp = output[kMadeUp];
    if (g->noMadeUp) output[kMadeUp] = lens::WithoutAmds(madeUp);
    Resized(output);
    output[kMadeUp] = madeUp;
}

D3D12_RESOURCE_BARRIER Turns(ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
    return b;
}

// A render target, as Headset::Show clears the eyes it has taken.
ComPtr<ID3D12Resource> Like(ID3D12Resource* r) {
    ComPtr<ID3D12Device> device;
    if (FAILED(r->GetDevice(IID_PPV_ARGS(&device)))) throw std::runtime_error("3D: a picture of the game's has no Direct3D 12 device");
    const D3D12_RESOURCE_DESC d = r->GetDesc();
    return stereo::MakeTexture12(device.Get(), d.Width, d.Height, d.Format,
                                 D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS | D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, "a picture for 3D");
}

bool Same(ID3D12Resource* a, ID3D12Resource* b) {
    const D3D12_RESOURCE_DESC x = a->GetDesc(), y = b->GetDesc();
    return x.Width == y.Width && x.Height == y.Height && x.Format == y.Format;
}

// Whether one can be copied over the other: their formats may differ in being sRGB.
bool Copies(ID3D12Resource* a, ID3D12Resource* b) {
    const auto plain = [](DXGI_FORMAT f) {
        return f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ? DXGI_FORMAT_R8G8B8A8_UNORM : f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ? DXGI_FORMAT_B8G8R8A8_UNORM : f;
    };
    const D3D12_RESOURCE_DESC x = a->GetDesc(), y = b->GetDesc();
    return x.Width == y.Width && x.Height == y.Height && plain(x.Format) == plain(y.Format);
}

// A thread that draws, in the step that has just drawn the HUD into the texture `id`, which it keeps as a render
// target: keeps a copy, and leaves nothing for the game to lay over the eyes.
void HudDrawn(std::uint32_t id, const std::uint8_t* node) try {
    const auto* view = (At<std::uint8_t>(node, kNodeFlags) & 1) ? nullptr : At<const std::uint8_t*>(node, kNodeView);
    if (!id || !view || !(At<std::uint64_t>(view, kViewBits) & kStereoBit)) return;
    const std::uint8_t* row = At<const std::uint8_t*>(Global(g->sites.textures), 0) + (id - 1) * kTextureSize;
    auto* texture = At<ID3D12Resource*>(row, kTexture);
    // One of many views is kept through two pointers, an only one by itself.
    std::uint64_t target = At<std::uint64_t>(row, kOnlyTargetView);
    if (const auto* many = At<const std::uint8_t*>(row, kTargetView))
        if (const auto* first = At<const std::uint8_t*>(many, 0)) target = At<std::uint64_t>(first, 0);
    const auto* thread = *reinterpret_cast<const std::uint8_t* const*>(__readgsqword(0x58));
    auto* list = At<ID3D12GraphicsCommandList*>(At<const std::uint8_t*>(thread, kDrawing), kCommandList);
    if (!texture || !target || !list) return;

    const std::uint8_t* camera = view + kViewCamera;
    const auto* left = (At<std::uint8_t>(camera, kHasEyes) & 1) ? At<const std::uint8_t*>(camera, kEyes) : nullptr;
    int slot = -1;
    ID3D12Resource* hud;
    {
        const std::lock_guard hold(g->lock);
        for (const Placement& p : g->placed)
            if (left && !std::memcmp(left, p.eyes[0].data(), sizeof p.eyes[0])) {
                slot = p.slot;
                break;
            }
        if (!g->hud || !Same(g->hud.Get(), texture)) {
            if (g->hud) g->old.push_back(std::move(g->hud));
            g->hud = Like(texture);
            const D3D12_RESOURCE_DESC d = texture->GetDesc();
            g->shape.store(static_cast<float>(d.Width) / static_cast<float>(d.Height), std::memory_order_relaxed);
            log::Line("3D: the HUD is %llu x %u, format %d", d.Width, d.Height, static_cast<int>(d.Format));
        }
        hud = g->hud.Get();
    }
    const D3D12_RESOURCE_BARRIER to = Turns(texture, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
    const D3D12_RESOURCE_BARRIER back = Turns(texture, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    const D3D12_RESOURCE_BARRIER ours = Turns(hud, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
    const D3D12_RESOURCE_BARRIER done[] = {back, Turns(hud, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON)};
    const D3D12_RESOURCE_BARRIER start[] = {to, ours};
    list->ResourceBarrier(2, start);
    list->CopyResource(hud, texture);
    list->ResourceBarrier(2, done);
    constexpr float kNothing[4] = {};
    list->ClearRenderTargetView({static_cast<SIZE_T>(target)}, kNothing, 0, nullptr);
    g->inside.store(slot, std::memory_order_relaxed);
    g->composed.store(true, std::memory_order_release);
} catch (const std::exception& e) {
    Refuse(e.what());
}

// The presenting thread: the back buffer, which has both eyes in it, into a picture of ours. A `hud` is left in it in
// their place, where the headset looks for one.
void TakeEyes(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, ID3D12Resource* hud) {
    const auto check = [](HRESULT hr, const char* what) {
        if (FAILED(hr)) throw std::runtime_error(std::string("3D: Direct3D refused ") + what);
    };
    State& s = *g;
    if (!s.eyes || !Same(s.eyes.Get(), screen)) {
        if (s.eyes) {
            const std::lock_guard hold(s.lock);
            s.old.push_back(std::move(s.eyes));
        }
        s.eyes = Like(screen);
        const D3D12_RESOURCE_DESC d = screen->GetDesc();
        log::Line("3D: both eyes are in %llu x %u, format %d", d.Width, d.Height, static_cast<int>(d.Format));
    }
    if (!s.fence) check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&s.fence)), "a fence");
    State::Copying& c = s.copies[s.nextCopy];
    s.nextCopy = (s.nextCopy + 1) % s.copies.size();
    if (!c.allocator) {
        check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&c.allocator)), "a command allocator");
        check(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, c.allocator.Get(), nullptr, IID_PPV_ARGS(&c.list)), "a command list");
    } else {
        if (s.fence->GetCompletedValue() < c.done) check(s.fence->SetEventOnCompletion(c.done, nullptr), "to wait for the graphics card");
        check(c.allocator->Reset(), "to use a command allocator again");
        check(c.list->Reset(c.allocator.Get(), nullptr), "to use a command list again");
    }
    const D3D12_RESOURCE_BARRIER start[] = {Turns(screen, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE),
                                            Turns(s.eyes.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST)};
    const D3D12_RESOURCE_BARRIER done[] = {Turns(screen, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT),
                                           Turns(s.eyes.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON)};
    c.list->ResourceBarrier(2, start);
    c.list->CopyResource(s.eyes.Get(), screen);
    c.list->ResourceBarrier(2, done);
    if (hud) {
        const D3D12_RESOURCE_BARRIER over[] = {Turns(screen, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_DEST),
                                               Turns(hud, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE)};
        const D3D12_RESOURCE_BARRIER laid[] = {Turns(screen, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PRESENT),
                                               Turns(hud, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON)};
        c.list->ResourceBarrier(2, over);
        c.list->CopyResource(screen, hud);
        c.list->ResourceBarrier(2, laid);
    }
    check(c.list->Close(), "to end a command list");
    ID3D12CommandList* lists[] = {c.list.Get()};
    queue->ExecuteCommandLists(1, lists);
    check(queue->Signal(s.fence.Get(), ++s.signalled), "to signal a fence");
    c.done = s.signalled;
}

bool Compose(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark) {
    std::optional<stereo::Pictures12> frame;
    int inside = -1;
    if (g->composed.exchange(false, std::memory_order_acquire)) {
        try {
            inside = g->inside.load(std::memory_order_relaxed);
            ComPtr<ID3D12Resource> hud;
            if (g->headset.Up() && inside >= 0) {
                const std::lock_guard hold(g->lock);
                hud = g->hud;
            }
            // As the picture changes its size the HUD follows some frames later.
            constexpr int kOddFrames = 300;
            const bool odd = hud && !Copies(hud.Get(), screen);
            g->odd = odd ? g->odd + 1 : 0;
            if (g->odd > kOddFrames) g->headset.CannotBe("the game's HUD is not drawn as its picture is");
            if (odd) hud.Reset(), inside = -1;
            TakeEyes(device, queue, screen, hud.Get());
            const std::lock_guard hold(g->lock);
            frame.emplace();
            frame->eyes = g->eyes.Get();
            frame->hud = g->hud.Get();
            frame->slot = g->slot.load(std::memory_order_relaxed);
            // The graphics card is never more frames behind than there are lists to copy with.
            while (g->old.size() > 8) g->old.pop_front();
        } catch (const std::exception& e) {
            frame.reset();
            Refuse(e.what());
        }
    }
    headset::Headset& headset = g->headset;
    if (headset.Up()) {
        if (!headset.Shows()) g->presenter12->Release();
        // The first frames may be of a player who does not stand inside yet, and are both eyes in one: the last picture stays.
        if (!frame || inside >= 0) headset.Show(device, queue, screen, frame, frame ? std::optional(inside) : std::nullopt);
        return true;
    }
    headset.Down();
    return g->presenter12->Present(device, queue, screen, mark, frame);
}

void Hook() {
    using cameraunlock::hooks::CreateHookOrThrow;
    using cameraunlock::hooks::EnableHookOrThrow;
    const stereo_sites::Sites& s = g->sites;
    CreateHookOrThrow(Global(s.eyePair), reinterpret_cast<void*>(&EyePair), reinterpret_cast<void**>(&g_eyePair), "what makes a camera's eyes");
    CreateHookOrThrow(Global(s.viewBits), reinterpret_cast<void*>(&ViewBits), reinterpret_cast<void**>(&g_viewBits), "what a view is drawn with");
    CreateHookOrThrow(Global(s.outputSize), reinterpret_cast<void*>(&OutputSize), reinterpret_cast<void**>(&g_outputSize), "what applies the picture's size");
    if (g->cullPair) {
        CreateHookOrThrow(Global(g->cullPair), reinterpret_cast<void*>(&CullPair), reinterpret_cast<void**>(&g_cullPair), "what makes one camera of both eyes");
        EnableHookOrThrow(Global(g->cullPair), "what makes one camera of both eyes");
    }
    CreateHookOrThrow(Global(s.heldLens), reinterpret_cast<void*>(&HeldLens), reinterpret_cast<void**>(&g_heldLens), "what gives a camera the lens for what is held");
    CreateHookOrThrow(Global(s.onScreen), reinterpret_cast<void*>(&OnScreen), reinterpret_cast<void**>(&g_onScreen), "where the interface asks for a place on its picture");
    CreateHookOrThrow(Global(s.onScreenOfEye), reinterpret_cast<void*>(&OnScreenOfEye), reinterpret_cast<void**>(&g_onScreenOfEye), "where the interface asks for a place in one eye");
    Divert(s.windowAsks, stubs::Sizes(&g->window, g->base + s.windowTold), "where the window's size is asked");
    Divert(s.asksEyes, stubs::Tells(&g->told, g->base + s.eyesTold), "where the frame asks for the eyes");
    // rcx and not rdx is what the first loads, and rdx is unused there as well.
    Divert(s.asksScreen, stubs::Skips(&g->drawing, g->base + s.screenYes), "where the frame asks for a 3D screen");
    if (g->stillMoved) try {
        Divert(g->stillMoved, stubs::Moves(&StillMoved), "what works out how far still things moved");
        EnableHookOrThrow(Global(g->stillMoved), "what works out how far still things moved");
    } catch (const std::exception& e) {
        SmearsStill(e);
    }
    if (g->shaded) try {
        Divert(g->shaded, stubs::Shades(&Shade), "what darkens corners and creases");
        EnableHookOrThrow(Global(g->shaded), "what darkens corners and creases");
    } catch (const std::exception& e) {
        DarkensWalls(e);
    }
    for (const auto& f : s.frames) {
        Divert(f.at, stubs::Skips(&g->noMadeUp, g->base + f.no), "where frame generation is told what to do");
        EnableHookOrThrow(Global(f.at), "where frame generation is told what to do");
    }
    // Always, as a frame with both eyes may be on its way still when ours are off.
    Divert(s.hudAsks, stubs::GoesTo(g->base + s.hudOnce), "where the HUD is drawn for each eye");
    Divert(s.hudDone, stubs::Calls(&HudDrawn), "where the HUD is drawn");
    for (const std::uint32_t at : {s.eyePair, s.viewBits, s.heldLens, s.onScreen, s.onScreenOfEye, s.outputSize, s.windowAsks, s.asksEyes, s.asksScreen, s.hudAsks, s.hudDone}) EnableHookOrThrow(Global(at), "the game's own 3D");
    try {
        pointer::Install();
    } catch (const std::exception& e) {
        log::Line("3D: the mouse may not reach all of the menus in a headset: %s", e.what());
    }
}

void Ask(bool on) {
    State& s = *g;
    std::uint8_t* overridden = Global(s.sites.overridden);
    std::uint8_t* stereo = Global(s.sites.stereo);
    switch (s.asking.Tick(on)) {
        case Asking::Step::None: break;
        case Asking::Step::Take:
            s.wasOverridden = *overridden;
            s.wasStereo = *stereo;
            // Never taken back: a frame of ours may be on its way whenever ours is let go.
            *Global(s.sites.keepsFrame) = 1;
            *stereo = 1;
            *overridden = 1;
            s.noMadeUp = 1;
            log::Line("3D: the game is asked for both eyes");
            break;
        case Asking::Step::Draw: s.drawing = 1; break;
        case Asking::Step::Stop:
            s.drawing = 0;
            log::Line("3D: the game draws one eye again");
            break;
        case Asking::Step::GiveBack:
            *overridden = s.wasOverridden;
            *stereo = s.wasStereo;
            s.noMadeUp = 0;
            break;
    }
}

// Half the picture is one eye's. It keeps the shape that the game lays its HUD out in on most screens, in which half of it
// is near what a headset's eye has.
void Enlarge(const vr::View& view) {
    constexpr std::uint32_t kTallest = 2160;
    const std::uint32_t tall = std::min(view.height, kTallest) / 9 * 9;
    g->height.store(tall, std::memory_order_relaxed);
    g->width.store(tall / 9 * 16, std::memory_order_relaxed);
}

// How far apart the eyes are, for the lens the game draws with now.
void Separate(const stereo::Depth& depth) {
    const double fov = game::Fov();
    if (fov <= 0) return;  // no player, and nothing in depth
    const double across = std::tan(fov * std::numbers::pi / 360) * g->shape.load(std::memory_order_relaxed);
    g->separation.store(static_cast<float>(stereo::Separation(depth, 1 / across)), std::memory_order_relaxed);
}

// As PoseApplier's lean: a camera cut or a gap brings no walls along.
cu::FVector OutOfWalls(State::OffWalls& hold, double skinCm, const cu::FVector& from, const cu::FVector& lean, const uht::view::LeanQuery& query) {
    constexpr double kCutCm = 100;
    constexpr std::uint64_t kCutMs = 250, kMostMs = 100;
    const std::uint64_t now = GetTickCount64(), gap = now - std::exchange(hold.ms, now);
    const Vec3 had = std::exchange(hold.from, Vec3{from.X, from.Y, from.Z});
    if (gap > kCutMs || std::hypot(from.X - had.x, from.Y - had.y, from.Z - had.z) > kCutCm) hold.clamp.Reset();
    if (!query.query || !uht::view::CollisionEnabled()) return lean;
    hold.clamp.SetSettings({static_cast<float>(skinCm), uht::view::CollisionReleaseSmoothing()});
    const cameraunlock::math::Vec3 allowed =
        hold.clamp.Apply({static_cast<float>(from.X), static_cast<float>(from.Y), static_cast<float>(from.Z)},
                         {static_cast<float>(lean.X), static_cast<float>(lean.Y), static_cast<float>(lean.Z)},
                         static_cast<float>(std::min(gap, kMostMs)) / 1000, query.query, query.context);
    return {allowed.x, allowed.y, allowed.z};
}

}  // namespace

std::optional<Standing> Stand(const Vec3& eye, const Rot& facing, bool plays, uht::view::PoseApplier& applier, const uht::view::LeanQuery& query) {
    if (!g) return std::nullopt;
    State& s = *g;
    s.plays = plays;
    const vr::View* now = s.headset.Up() && plays && s.drawing ? s.headset.Now() : nullptr;
    if (!now) {
        lean::SetAside(0);
        s.body.reset();
        s.aimDepth = {};
        const std::lock_guard hold(s.lock);
        s.placed.clear();
        return std::nullopt;
    }
    s.flatFor.Tell(false, 0);
    lean::SetAside(headset::kEyeAsideCm);
    const cu::FRotator faces{facing.pitch, facing.yaw, facing.roll};
    const cu::FQuat4d base = headset::Base(faces, vr::AimLimitsOf(*now), s.body);
    s.body = base;
    const cu::FVector from{eye.x, eye.y, eye.z};
    const cu::FVector lean = headset::FromClean(
        from, headset::Rise(*now, base, 100), headset::Lean(*now, base, 100),
        [&](const cu::FVector& at, const cu::FVector& way) { return OutOfWalls(s.rest, headset::kRiseSkinCm, at, way, s.restQuery); },
        [&](const cu::FVector& at, const cu::FVector& way) { return OutOfWalls(s.lean, 0, at, way, query); });
    const headset::Place head = headset::Head(*now, base, from, lean);
    applier.Stand(headset::HeadOff(cu::QuatToRotator(head.turn), faces), headset::kInside);
    const int slot = s.headset.Draw(Fovs(*now));
    {
        const std::lock_guard hold(s.lock);
        s.views[static_cast<std::size_t>(slot)] = *now;
    }
    s.stands = true;
    s.aim = {eye, facing, {headset::EyeOf(*now, 0, head, 100), headset::EyeOf(*now, 1, head, 100)}, slot};
    return Standing{lean, head.turn, slot};
}

std::string HeldBy(std::string held) {
    if (!g || !g->headset.Up()) return held;
    // Up between a menu that closes and the first frame for the eyes.
    if (held.empty()) held = g->flatFor.Tell(true, GetTickCount64()) ? headset::kInsideFlat : headset::kInside;
    return held;
}

static_assert(headset::Headset::kSlots <= 8, "lens::Marked has three bits for a slot");

void Placed(const std::int32_t fixed[3], const float q[4], int slot) {
    const std::lock_guard hold(g->lock);
    Placement p;
    std::copy(fixed, fixed + 3, p.at);
    std::copy(q, q + 4, p.q);
    p.slot = slot;
    p.view = g->views[static_cast<std::size_t>(slot)];
    g->placed.push_front(p);
    if (g->placed.size() > headset::Headset::kSlots) g->placed.pop_back();
}

void See(std::uint8_t* camera, int slot) {
    vr::View view;
    {
        const std::lock_guard hold(g->lock);
        view = g->views[static_cast<std::size_t>(slot)];
    }
    CullBy(camera, Seeing(view));
}

bool Inside() { return g && g->stands; }

bool InDepth() { return g && g->plan.has_value(); }

void CrosshairAt(float x, float y, double metres) {
    g->plan->depth = g->presenter->AimAt(g->plan->slot, x, y, metres, true);
}

void Settle() {
    if (!InDepth()) return;
    State& s = *g;
    Separate(s.plan->depth);
    s.slot.store(s.plan->slot, std::memory_order_relaxed);
}

void Aim() {
    if (!Inside()) return;
    State& s = *g;
    const cu::FVector ahead = cu::QuatRotateVec(cu::QuatFromEulerDeg(s.aim.facing.pitch, s.aim.facing.yaw, s.aim.facing.roll), {1, 0, 0});
    const Vec3 end{s.aim.from.x + ahead.X * 100 * vr::kFarAimMetres, s.aim.from.y + ahead.Y * 100 * vr::kFarAimMetres,
                   s.aim.from.z + ahead.Z * 100 * vr::kFarAimMetres};
    double a[3], b[3];
    frame::ToRed(s.aim.from, a);
    frame::ToRed(end, b);
    const float from[3] = {static_cast<float>(a[0]), static_cast<float>(a[1]), static_cast<float>(a[2])};
    const float to[3] = {static_cast<float>(b[0]), static_cast<float>(b[1]), static_cast<float>(b[2])};
    float hit[3];
    double along = 100 * vr::kFarAimMetres;
    if (game::Raycast(from, to, game::Against::Shot, hit) == game::Cast::Hit) along = 100 * std::hypot(hit[0] - from[0], hit[1] - from[1], hit[2] - from[2]);
    s.headset.MarkAt(s.aim.slot, headset::AimMarks(s.aim.eyes, {s.aim.from.x, s.aim.from.y, s.aim.from.z}, ahead, 100, along, s.aimDepth,
                                                   static_cast<double>(uht::view::SteadyNowUs()) / 1000));
}

void Install(std::uintptr_t base, const image::Image& image, HMODULE self, const uht::view::LeanQuery& restQuery) {
    auto* s = new State;
    s->base = base;
    s->restQuery = restQuery;
    try {
        s->sites = stereo_sites::Find(image);
    } catch (const std::exception& e) {
        delete s;
        log::Line("3D: the game stays flat: %s", e.what());
        return;
    }
    try {
        s->cullPair = stereo_sites::FindCullPair(image);
    } catch (const std::exception& e) {
        log::Line("3D: in a headset walls and things may be missing at the edges of the view, or go out of sight nearer than on a screen: %s", e.what());
    }
    try {
        s->stillMoved = stereo_sites::FindStillMoved(image);
    } catch (const std::exception& e) {
        SmearsStill(e);
    }
    try {
        s->shaded = stereo_sites::FindShaded(image);
    } catch (const std::exception& e) {
        DarkensWalls(e);
    }
    s->presenter = new stereo::PresenterD3D11(stereo::SettingsFile(paths::ForModule(self)), stereo::HudLayer{}, &view::PresentOurOwn);
    s->presenter12 = new stereo::PresenterD3D12(*s->presenter);
    g = s;
    log::Line("3D: found the game's own way of drawing both eyes");
}

void Tick() {
    if (!g) return;
    State& s = *g;
    const bool wanted = s.presenter->Wanted();
    if (!s.tried) {
        if (!wanted) return;
        s.tried = true;
        try {
            if (ScreenSoftwareRuns()) throw std::runtime_error("3D: the software of a 3D screen runs, and the game's own 3D is left to it");
            cameraunlock::hooks::InitializeHooksOrThrow();
            Hook();
            view::ComposeD3D12Frames(&Compose);
            s.works = true;
        } catch (const std::exception& e) {
            Refuse(e.what());
        }
    }
    if (!s.works) return;
    s.stands = false;
    s.plan.reset();
    if (s.headset.Begin(s.presenter->VrOn())) {
        const vr::View* now = s.headset.Now();
        if (now) s.enlarged = true, Enlarge(*now);
        Ask(now && s.plays);
        return;
    }
    s.body.reset();
    s.aimDepth = {};
    if (std::exchange(s.enlarged, false)) s.width.store(0, std::memory_order_relaxed);
    s.plan = s.presenter->Begin(kScreenAt);
    Ask(s.plan.has_value());
}

}  // namespace uht::red::eyes
