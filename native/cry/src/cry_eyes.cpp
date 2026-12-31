// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_eyes.h"

#include <d3d12.h>
#include <wrl/client.h>

#include <intrin.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/camera/lean_clamp.h>
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_marker_overlay.h"
#include "cry_aim.h"
#include "cry_eye_lens.h"
#include "cry_eye_sites.h"
#include "cry_eyes_math.h"
#include "cry_screen_stub.h"
#include "cry_eye_fog.h"
#include "cry_eyes_switch.h"
#include "cry_kept_registers.h"
#include "cry_lean.h"
#include "cry_near_numbers.h"
#include "feature_log.h"
#include "paths.h"
#include "stereo/d3d12_bridge.h"
#include "stereo/stereo_d3d12.h"
#include "stereo/stereo_presenter.h"
#include "stereo/stereo_split_d3d12.h"
#include "vr/headset.h"

namespace uht::cryeyes {
namespace {

namespace log = cameraunlock::logging;
namespace cu = cameraunlock::unreal;
namespace eyes = cry::eyes;
using Microsoft::WRL::ComPtr;
using cry::eye_sites::Sites;

// Where the engine keeps what. Each is in the code that eye_sites::Find goes by, or is named there.
constexpr std::size_t kPassFlags = 0x4, kPassFrame = 0xC, kPassCamera = 0x18, kPassView = 0x20;
constexpr std::size_t kViewOutput = 0x8D78, kViewPipeline = 0x8D60, kViewFogs = 0x8C28;
constexpr std::size_t kPipelineView = 0x1978, kStagePipeline = 0x8;
constexpr std::uint32_t kTakeSettings = 0x10;                                    // of a pipeline's function table
constexpr std::size_t kPipelineSnow = 0x1488 + 0x3AC;
constexpr std::size_t kScreen = 0x2E50, kScreenElse = 0x2E70;                    // of the renderer
constexpr std::size_t kScreenWidth = 0x8C, kScreenHeight = 0x90;                 // of a screen
constexpr std::size_t kDrawnAcross = 0x80, kDrawnDown = 0x84, kDrawsSmaller = 0x88;
constexpr std::size_t kScreenBytes = 0xA8;                                       // as far as the engine is seen to read in one
constexpr std::size_t kLastCamera = 0x850;                                       // of the 3D engine
constexpr std::size_t kEffectsManager = 0x290;                                   // of what the global for it points to
constexpr std::size_t kManagerContext = 0x10, kManagerPipeline = 0x18, kManagerList = 0x68, kManagerBytes = 0x500;
constexpr std::size_t kStageManager = 0x30, kStageContext = 0x38;
constexpr std::size_t kTextureHolds = 0x80, kHeldWrap = 0x8, kWrapPicture = 0x70;
constexpr std::size_t kCameraBytes = 0x310, kLensAside = 0x74;  // of a camera: all of it, and what moves its lens to the side
constexpr std::size_t kPassBytes = 0x80;
// The kind of the pipeline that draws the game's world, and what it is made with.
struct PipelineKind { std::uint32_t kind = 1, flags = 0x303A5; };
constexpr int kTheirPipeline = 0;
constexpr int kTextureFlags = 0x41000;  // a render target that is kept
constexpr std::uint8_t kFormat = 2;     // R8G8B8A8, as the screen's

// How far off what sits on the screen is, in metres, before the player's own setting.
constexpr double kScreenAt = 2;
// A window whose edge is dragged has another size every frame, and what is made for one is never let go.
constexpr ULONGLONG kSizeMs = 500;
constexpr int kDepthSlots = stereo::FramePlans::kSlots;

template <class F> F* At(std::uintptr_t at) { return reinterpret_cast<F*>(at); }
template <class T> T Get(const void* p, std::size_t at) {
    T v;
    std::memcpy(&v, static_cast<const std::uint8_t*>(p) + at, sizeof v);
    return v;
}
template <class T> void Set(void* p, std::size_t at, T v) { std::memcpy(static_cast<std::uint8_t*>(p) + at, &v, sizeof v); }
template <class F> F* Slot(void* object, std::uint32_t at) { return Get<F*>(Get<void*>(object, 0), at); }

struct Shared { void* p = nullptr; void* count = nullptr; };

#pragma warning(push)
#pragma warning(disable : 4324)  // padded, as the engine's cameras are aligned to 16
// A pipeline of our own.
struct Side {
    int key = 0;
    std::atomic<void*> pipeline{nullptr};
    void* theirs = nullptr;      // the game's own, known before `pipeline` is
    std::array<int, 5> sized{};  // what it was asked for last: drawn at, as large as, and whether for a headset
    // The screen that the engine sizes it for, or none for the game's own: the width above the height.
    std::atomic<std::uint64_t> asked{0}, screen{0};  // what it is to be, and what it is on the thread that draws
    bool splitEffects = false;
    std::vector<void*> effects;
    alignas(16) std::uint8_t manager[kManagerBytes];
};

// Two pictures of one size, left and right, as the engine draws into them. Never let go: the engine may be asked for that size
// again, and it is a handful of sizes in a run.
struct Pair {
    int width = 0, height = 0;
    std::array<void*, 2> textures{};
    std::array<Shared, 2> outputs{};
    std::array<ComPtr<ID3D12Resource>, 2> pictures;
};

// A CCamera of our own, which is made by the engine's copying another.
struct Camera {
    alignas(16) std::uint8_t bytes[kCameraBytes];
    bool made = false;
    float* Floats() { return reinterpret_cast<float*>(bytes); }
};

struct Frame {
    bool begun = false;
    bool drawn = false;   // with two eyes
    bool inside = false;
    bool placed = false;  // the headset has been told of it
    int slot = 0;         // that of the plan, or kDepthSlots and the headset's
    float separation = 0;
    vr::View view;
    std::array<eyes::Matrix, 2> at{};
    std::optional<cry::lens::EyeLayout> lens;
    std::optional<cry::lens::SavedEye> own;
};

// What the HUD goes by, which is placed in the update after the frame.
struct Panel {
    eyes::Panel panel;
    std::array<float, 3> aimed{};
    ULONGLONG at = 0;
};
constexpr ULONGLONG kFreshMs = 250;

// What the movie over the whole screen is drawn into in VR, in place of the screen, which is a panel there.
struct Over {
    std::array<const Shared*, 2> outputs{};  // of a Pair, so never let go
    std::array<eyes::Cover, 2> covers;
    ULONGLONG at = 0;  // when the eyes were drawn
};

struct State {
    Sites sites;
    cry::eye_sites::MovieSites movies;
    std::uintptr_t updateFrustum = 0;
    std::uint32_t viewCamera = 0, fovField = 0, ratioField = 0;
    stereo::PresenterD3D11* presenter = nullptr;
    stereo::PresenterD3D12* presenter12 = nullptr;
    stereo::SplitD3D12* split = nullptr;
    headset::Headset headset;
    bool tried = false, works = false;

    // The thread of CSystem::Render only.
    eyes::Switch on;
    Frame frame;
    std::deque<Pair> pairs;
    Pair* pair = nullptr;     // what the eyes are drawn into, once it is there
    int width = 0, height = 0;  // of the pictures that are wanted
    std::array<int, 2> asked{};  // the same before it has stayed for kSizeMs
    ULONGLONG askedMs = 0;
    const char* waits = nullptr;  // for what the eyes are not drawn yet
    bool ready = false;         // the next frame can have two eyes
    bool drewRight = false, drewLast = false;  // the right eye, in this frame and in the one before
    bool wasVr = false;
    std::array<Side, 2> sides;  // the left one is made and used for VR alone
    eyes::CulledBy culledBy;
    Camera left, right, lastRight, lastTheirs, systemWas;
    std::uint8_t* system = nullptr;
    std::optional<cu::FQuat4d> body;
    vr::AimDepth aimDepth;
    struct OffWalls {
        cameraunlock::camera::LeanClamp clamp;
        cu::FVector from{};
        ULONGLONG ms = 0;
    } lean, rise;
    headset::FlatFor flatFor;
    Panel panel;

    std::atomic<bool> ours{false};
    std::atomic<Side*> making{nullptr};
    std::recursive_mutex sizing;  // guards what the detour of the screen answers with
    cry::ScreenDetour screen;
    int* lightSize = nullptr;  // across and down, for the engine's code
    bool lightNamed = false;   // that code was told to read them. The renderer's thread
    std::atomic<bool> hdr{false};
    eyes::FogList fog;
    std::atomic<bool> fogOurs{false};

    std::mutex lock;  // guards the three below
    struct Going { void* view = nullptr; int slot = 0; std::optional<Over> over; };
    std::array<Going, 16> going{};
    std::size_t nextGoing = 0;
    std::array<ComPtr<ID3D12Resource>, 2> watched;

    // The renderer's own thread.
    std::optional<Over> over;             // of the eyes drawn last, until the movie was drawn into them
    std::optional<std::size_t> overInto;  // the eye it is being drawn into
    int overDrawn = 0;                    // how many eyes it went into this time

    // What is known for ours by its address, by whatever thread asks.
    std::array<std::atomic<void*>, 32> outputs{};
    std::atomic<std::size_t> outputsMade{0};

    // The presenting thread only.
    ComPtr<ID3D12Resource> both;
    struct Copying {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        UINT64 done = 0;
    };
    ComPtr<ID3D12Fence> fence;
    UINT64 signalled = 0;
    std::array<Copying, 4> copies;
    std::size_t nextCopy = 0;
};
#pragma warning(pop)
State* g = nullptr;  // leaked, as the overlay is

void(__fastcall* g_drawWorld)(void*, void*, const char*) = nullptr;
void(__fastcall* g_step)(void*) = nullptr;
void(__fastcall* g_keepDrawn)(void*, int) = nullptr;
bool(__fastcall* g_culls)(void*) = nullptr;
std::uint16_t(__fastcall* g_addFog)(void*, const float*, void*) = nullptr;
void(__fastcall* g_fogOf)(void*, std::uint16_t, float*) = nullptr;
void(__fastcall* g_resize)(void*, int, int) = nullptr;
bool(__fastcall* g_upscales)(void*, void*, float*, float*) = nullptr;
void(__fastcall* g_beginPipeline)(void*, void*, const int*) = nullptr;
void(__fastcall* g_lookAtOutput)(void*) = nullptr;
void(__fastcall* g_askScreen)(void*, void*) = nullptr;
void(__fastcall* g_makeEffects)(void*) = nullptr;
void(__fastcall* g_drawView)(void*, void*) = nullptr;
void(__fastcall* g_drawMovie)(void*, int) = nullptr;
void(__fastcall* g_beginMovie)(void*, const void*, const int*, bool, const void*, const void*) = nullptr;

// For good in this run. The headset's side goes on by itself where it is not told.
void Refuse(const std::string& why) {
    g->presenter->Fail(why);
    g->headset.CannotBe(why);
}

void* Renderer() { return Get<void*>(At<void>(g->sites.renderer), 0); }
void* PipelineOf(void* renderer, int key) { return Slot<void*(void*, const int*)>(renderer, g->sites.pipelineOf)(renderer, &key); }

// Which of the eyes an output is, or -1 for the game's own.
int EyeOf(const void* output) {
    const std::size_t made = g->outputsMade.load(std::memory_order_acquire);
    for (std::size_t i = 0; output && i < made; ++i)
        if (g->outputs[i].load(std::memory_order_relaxed) == output) return static_cast<int>(i % 2);
    return -1;
}

void Copy(Camera& to, const void* from) {
    if (std::exchange(to.made, true)) At<void(void*, const void*)>(g->sites.assignCamera)(to.bytes, from);
    else At<void(void*, const void*)>(g->sites.copyCamera)(to.bytes, from);
}
void Give(void* to, const Camera& from) { At<void(void*, const void*)>(g->sites.assignCamera)(to, from.bytes); }

void Into(void* view, const Shared& output) {
    Shared ours;
    At<void(Shared*, const Shared*)>(g->sites.copyShared)(&ours, &output);
    At<void(void*, Shared*)>(g->sites.giveOutput)(view, &ours);
}

// -- what the engine is kept from

// The step from one frame's object data to the next: both eyes belong to one.
void __fastcall Step(void* renderer) {
    if (!g->ours.load(std::memory_order_relaxed)) g_step(renderer);
}

// What was drawn is kept for three frames, by the pass's number. The right eye has a number of its own, and with that the engine
// would let go of it twice as fast, while the threads that draw still have it.
void __fastcall KeepDrawn(void* kept, int frame) {
    if (!g->ours.load(std::memory_order_relaxed)) g_keepDrawn(kept, frame);
}

// The threads that cull what stands behind something have one coverage buffer a frame, the left eye's, and are done with it by
// the right eye's drawing. What is handed to them there is never drawn. With culling off the engine draws it at once.
// It then does not wait for the jobs that draw characters either, though it starts them. They go by the pass, whose list of
// shadows is on the stack of the scene's drawing, and by the camera. One that was late ended the game.
bool __fastcall Culls(void* engine) {
    if (!g->ours.load(std::memory_order_relaxed)) return g_culls(engine);
    if (reinterpret_cast<std::uintptr_t>(_ReturnAddress()) == g->sites.askedToWait) {
        void* const jobs = Get<void*>(At<void>(g->sites.jobs), 0);
        auto* const objects = Get<std::uint8_t*>(At<void>(g->sites.objects), 0);
        Slot<void(void*, void*, bool)>(jobs, 0x18)(jobs, objects + 0xAC0, true);
    }
    return false;
}

std::uint16_t __fastcall AddFog(void* view, const float* fog, void* pass) noexcept {
    if (g->fogOurs.load(std::memory_order_relaxed)) return g->fog.Add(fog);
    const std::uint16_t place = g_addFog(view, fog, pass);
    return eyes::FogList::Has(place) ? 0 : place;
}

void __fastcall FogOf(void* view, std::uint16_t place, float* out) noexcept {
    if (eyes::FogList::Has(place)) std::ranges::copy(g->fog.At(place), out);
    // As two eyes go on or off a thing can still have its place in another view's list.
    else if (eyes::InList(place, Get<std::uint32_t>(view, kViewFogs))) g_fogOf(view, place, out);
    else std::ranges::copy(eyes::kNoFog, out);
}

void* ScreenOf(void* renderer) {
    void* const screen = Get<void*>(renderer, kScreen);
    return screen ? screen : Get<void*>(renderer, kScreenElse);
}

std::optional<std::array<int, 2>> ScreenSize() {
    void* const renderer = Renderer();
    void* const screen = renderer ? ScreenOf(renderer) : nullptr;
    if (!screen) return std::nullopt;
    return std::array{Get<int>(screen, kScreenWidth), Get<int>(screen, kScreenHeight)};
}

// What the world is drawn at before the player's upscaler makes it so large.
std::array<int, 2> DrawnAt(void* renderer, int width, int height) {
    void* const screen = ScreenOf(renderer);
    if (!screen) return {width, height};
    return eyes::Drawn(width, height, Get<std::uint8_t>(screen, kDrawsSmaller) != 0, Get<float>(screen, kDrawnAcross), Get<float>(screen, kDrawnDown));
}

// The upscaler of a pipeline, and what comes after it, are as large as the screen, for which the engine asks the renderer. In VR
// ours have to be as large as the headset's pictures, so while one of them is sized this thread has a screen of that size.
Side* SideOf(const void* pipeline) {
    for (Side& side : g->sides)
        if (pipeline && side.pipeline.load(std::memory_order_acquire) == pipeline) return &side;
    return nullptr;
}

class SizedFor {
public:
    explicit SizedFor(std::uint64_t size) : hold_(g->sizing) {
        cry::ScreenStub& stub = *g->screen.data;
        was_ = stub.screen;
        wasOn_ = stub.thread;
        const void* const screen = size ? ScreenOf(Renderer()) : nullptr;
        if (!screen) return;
        std::memcpy(bytes_, screen, kScreenBytes);
        Set(bytes_, kScreenWidth, static_cast<int>(size >> 32));
        Set(bytes_, kScreenHeight, static_cast<int>(size & 0xffffffff));
        stub.screen = bytes_;
        stub.thread = GetCurrentThreadId();
    }
    ~SizedFor() {
        g->screen.data->thread = wasOn_;
        g->screen.data->screen = was_;
    }
    SizedFor(const SizedFor&) = delete;
    SizedFor& operator=(const SizedFor&) = delete;

private:
    const std::lock_guard<std::recursive_mutex> hold_;
    const void* was_;
    std::uint32_t wasOn_;
    std::uint64_t bytes_[0x40]{};
};

// The edges of what an output draws into are left, top, right, bottom.
std::array<int, 2> DrawnInto(const void* output) {
    const auto edges = Get<std::array<int, 4>>(output, 0x74);
    return DrawnAt(Renderer(), edges[2] - edges[0], edges[3] - edges[1]);
}

void __fastcall Resize(void* pipeline, int width, int height) {
    Side* const side = SideOf(pipeline);
    // What is on its way from before goes by the size it was drawn for.
    if (side) side->screen = side->asked.load();
    const SizedFor sized(side ? side->screen.load() : 0);
    g_resize(pipeline, width, height);
}

bool __fastcall Upscales(void* upscaler, void* settings, float* across, float* down) {
    const Side* const side = SideOf(Get<void*>(upscaler, kStagePipeline));
    const SizedFor sized(side ? side->screen.load() : 0);
    return g_upscales(upscaler, settings, across, down);
}

// A pipeline draws by a copy of the graphics settings that it took when it was made. The engine has only the game's own take what
// changed since, as a frame begins, so an eye's would keep the motion blur that is held off for it, or miss what the player sets.
void __fastcall BeginPipeline(void* renderer, void* colour, const int* key) {
    g_beginPipeline(renderer, colour, key);
    if (!key || *key != kTheirPipeline) return;
    for (const Side& side : g->sides) {
        void* const ours = side.pipeline.load(std::memory_order_acquire);
        if (!ours) continue;
        Slot<void(void*)>(ours, kTakeSettings)(ours);
        Set(ours, kPipelineSnow, Get<int>(side.theirs, kPipelineSnow));
    }
}

// An output without a screen is drawn at its whole size, and the player's upscaler is then asked for nothing.
void __fastcall LookAtOutput(void* view) {
    g_lookAtOutput(view);
    void* const output = Get<void*>(view, kViewOutput);
    if (EyeOf(output) < 0) return;
    const auto [w, h] = DrawnInto(output);
    At<void(void*, int, int)>(g->sites.sizeView)(view, w, h);
    const struct { float x, y; int width, height; float nearest, farthest; } viewport{0, 0, w, h, 0, 1};
    At<void(void*, const void*)>(g->sites.viewport)(view, &viewport);
}

// It asks the output for its screen once settings of the renderer change, and ours has none. Without an output it does not ask.
void __fastcall AskScreen(void* stage, void* settings) {
    void* const view = Get<void*>(Get<void*>(stage, kStagePipeline), kPipelineView);
    void* const output = view ? Get<void*>(view, kViewOutput) : nullptr;
    if (EyeOf(output) < 0) return g_askScreen(stage, settings);
    Set<void*>(view, kViewOutput, nullptr);
    g_askScreen(stage, settings);
    Set(view, kViewOutput, output);
}

// The renderer has one list of post effects. The stage of a pipeline that is being made adds a set of its own to it and points
// it at itself, and the game's pipeline would then draw both sets. So the list is put back as it was, and ours has its own.
void __fastcall MakeEffects(void* stage) {
    Side* const side = g->making.load(std::memory_order_relaxed);
    if (!side) return g_makeEffects(stage);
    void* const manager = Get<void*>(Get<void*>(At<void>(g->sites.effectsOwner), 0), kEffectsManager);
    const auto list = [&] { return Get<std::array<void**, 2>>(manager, kManagerList); };
    const std::vector<void*> before(list()[0], list()[1]);
    void* const context = Get<void*>(manager, kManagerContext);
    void* const pipeline = Get<void*>(manager, kManagerPipeline);
    g_makeEffects(stage);
    std::vector<void*> theirs;
    side->effects.clear();
    for (void** at = list()[0]; at != list()[1]; ++at) (std::ranges::find(before, *at) != before.end() ? theirs : side->effects).push_back(*at);
    void** const first = list()[0];
    std::ranges::copy(before, first);
    Set(manager, kManagerList + 8, first + before.size());
    Set(manager, kManagerContext, context);
    Set(manager, kManagerPipeline, pipeline);
    if (theirs != before || side->effects.size() != before.size()) return;
    std::memcpy(side->manager, manager, kManagerBytes);
    Set(side->manager, kManagerContext, static_cast<std::uint8_t*>(stage) + kStageContext);
    Set(side->manager, kManagerPipeline, Get<void*>(stage, kStagePipeline));
    void** const own = side->effects.data();
    Set(side->manager, kManagerList, std::array<void**, 3>{own, own + side->effects.size(), own + side->effects.size()});
    Set<void*>(stage, kStageManager, side->manager);
    side->splitEffects = true;
}

// The light bounced off the world goes by the engine's one size for the world and not by its pipeline's. With the window's it left
// a line across what is held near in the headset, at the window's height. The game's HUD, on another thread, goes by that size
// too, so it is not changed while an eye is drawn. The light is given one of its own, that is the world's but for an eye's drawing.
void LightAsTheWorld(bool forAnEye) {
    g->lightSize[0] = *At<int>(g->sites.drawnWidth), g->lightSize[1] = *At<int>(g->sites.drawnHeight);
    if (!forAnEye || std::exchange(g->lightNamed, true)) return;
    try {
        for (const auto& reads : g->sites.lightReads)
            for (std::size_t i = 0; i < reads.size(); ++i) cry::near_numbers::Name(At<void>(reads[i]), &g->lightSize[i]);
    } catch (const std::exception& e) {
        Refuse(std::string("3D: the bounced light cannot be given an eye's size: ") + e.what());
    }
}

// The renderer's own thread.
void __fastcall DrawView(void* renderer, void* view) {
    void* const output = Get<void*>(view, kViewOutput);
    const int eye = EyeOf(output);
    LightAsTheWorld(eye >= 0);
    if (eye < 0) return g_drawView(renderer, view);
    const eyes::SizeHeld drawn(g->lightSize[0], g->lightSize[1], DrawnInto(output));
    if (eye == 0) return g_drawView(renderer, view);
    // The light bounced off the world is worked out once a frame, in the pipeline that comes first. Ours has to have it too.
    *At<int>(g->sites.lightDone) = -1;
    g_drawView(renderer, view);
    const std::lock_guard hold(g->lock);
    for (State::Going& going : g->going)
        if (going.view == view) {
            going.view = nullptr;
            g->over = going.over;
            if (g->over) g->over->at = GetTickCount64();
            g->split->Drew(going.slot);
            return;
        }
}

// The game's HUD is drawn once the eyes are. On a headset's panel, what covers the whole screen would end at the panel's edges.
void __fastcall DrawMovie(void* movie, int eye) {
    // Eyes that are no longer drawn, as in a menu, are not looked at.
    if (g->over && GetTickCount64() - g->over->at > kFreshMs) g->over.reset();
    void* const player = static_cast<std::uint8_t*>(movie) - cry::eye_sites::MovieSites::kPlayer;
    if (!g->over || !eyes::CoversTheScreen(Slot<const char*(void*)>(player, cry::eye_sites::MovieSites::kPathSlot)(player))) return g_drawMovie(movie, eye);
    g->overDrawn = 0;
    for (std::size_t i = 0; i < 2; ++i) {
        g->overInto = i;
        g_drawMovie(movie, eye);
    }
    g->overInto.reset();
    g->over.reset();
    static bool said = false;
    if (g->overDrawn == 2 && !std::exchange(said, true)) log::Line("vr: what the game lays over the whole screen was drawn over all of both eyes");
}

void __fastcall BeginMovie(void* playback, const void* colour, const int* viewport, bool cut, const void* to, const void* edges) {
    auto* const output = reinterpret_cast<Shared*>(static_cast<std::uint8_t*>(playback) + cry::eye_sites::MovieSites::kOutput);
    const std::optional<std::array<int, 2>> screen = g->overInto ? ScreenSize() : std::nullopt;
    if (!screen || output->p) return g_beginMovie(playback, colour, viewport, cut, to, edges);
    // The playback lets go of it as the movie ends.
    At<void(Shared*, const Shared*)>(g->sites.copyShared)(output, g->over->outputs[*g->overInto]);
    const std::array<int, 4> covering = eyes::Covering(g->over->covers[*g->overInto], {viewport[0], viewport[1], viewport[2], viewport[3]}, *screen);
    g_beginMovie(playback, colour, covering.data(), false, to, edges);
    ++g->overDrawn;
}

// -- what is made for two eyes

ComPtr<ID3D12Resource> PictureOf(void* texture, int width, int height) {
    void* const held = Get<void*>(texture, kTextureHolds);
    void* const wrap = held ? Get<void*>(held, kHeldWrap) : nullptr;
    auto* const picture = wrap ? Get<IUnknown*>(wrap, kWrapPicture) : nullptr;
    // The renderer's thread makes it some frames after it was asked for.
    if (!picture) return nullptr;
    ComPtr<ID3D12Resource> resource;
    if (FAILED(picture->QueryInterface(IID_PPV_ARGS(&resource)))) throw std::runtime_error("3D: a texture of the engine's holds no Direct3D 12 picture where it is known to");
    const D3D12_RESOURCE_DESC d = resource->GetDesc();
    if (d.Width != static_cast<UINT64>(width) || d.Height != static_cast<UINT>(height) || !(d.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET))
        throw std::runtime_error("3D: the engine made another picture for an eye than it was asked for");
    return resource;
}

void MakePictures(Pair& pair) {
    for (std::size_t eye = 0; eye < 2; ++eye) {
        const std::string name = std::string("$HeadStartEye") + (eye ? "R" : "L") + std::to_string(g->pairs.size());
        void* black = nullptr;
        void* texture = At<void*(const char*, int, int, int, int, void*, std::uint8_t)>(g->sites.makeTexture)(name.c_str(), pair.width, pair.height, 1, kTextureFlags, &black, kFormat);
        if (!texture) throw std::runtime_error("3D: the engine made no picture for an eye");
        std::uint32_t clears = 7;
        alignas(16) float colour[4]{};
        float depth = 1;
        std::uint8_t reverse = 0;
        At<void(Shared*, void**, std::uint32_t*, float*, float*, std::uint8_t*)>(g->sites.makeOutput)(&pair.outputs[eye], &texture, &clears, colour, &depth, &reverse);
        if (!pair.outputs[eye].p) throw std::runtime_error("3D: the engine made no output for an eye");
        pair.textures[eye] = texture;
        g->outputs[g->outputsMade + eye].store(pair.outputs[eye].p, std::memory_order_relaxed);
    }
    g->outputsMade.fetch_add(2, std::memory_order_release);
    log::Line("3D: a picture of %d x %d for each eye", pair.width, pair.height);
}

void MakePipeline(void* renderer, Side& side, const char* whose) {
    int key = -1;
    const PipelineKind kind;
    g->making = &side;
    Slot<void(void*, int*, const PipelineKind*)>(renderer, g->sites.newPipeline)(renderer, &key, &kind);
    g->making = nullptr;
    if (!side.splitEffects) throw std::runtime_error("3D: the post effects of an eye could not be kept apart from the game's");
    void* const ours = key > 0 ? PipelineOf(renderer, key) : nullptr;
    void* const theirs = PipelineOf(renderer, kTheirPipeline);
    if (!ours || !theirs || Get<void*>(ours, 0) != Get<void*>(theirs, 0)) throw std::runtime_error("3D: the engine made no pipeline for an eye");
    side.key = key;
    side.theirs = theirs;
    side.pipeline = ours;
    side.sized = {};
    log::Line("3D: the %s eye has a pipeline of its own, %d", whose, key);
}

// Whether the frame can be drawn for two eyes, once all of it is there. A step at a time, in CSystem::Render.
bool Prepare(void* renderer) {
    State& s = *g;
    s.waits = "the game's picture is smaller than 320 x 200";
    if (s.width < 320 || s.height < 200) return false;
    s.waits = "the engine has not made the pictures for the eyes";
    if (!s.pair || s.pair->width != s.width || s.pair->height != s.height) {
        const auto had = std::ranges::find_if(s.pairs, [&](const Pair& p) { return p.width == s.width && p.height == s.height; });
        if (had != s.pairs.end()) {
            s.pair = &*had;
        } else if (s.outputsMade + 2 > s.outputs.size()) {
            s.waits = "the picture has had too many sizes. Start the game again for 3D and VR at this one";
            return false;
        } else {
            Pair made;
            made.width = s.width, made.height = s.height;
            MakePictures(made);
            s.pairs.push_back(std::move(made));
            s.pair = &s.pairs.back();
        }
        s.split->Unwatch();
        const std::lock_guard hold(s.lock);
        s.watched = {};
    }
    const bool vr = s.headset.Up();
    for (std::size_t eye = vr ? 0 : 1; eye < 2; ++eye) {
        Side& side = s.sides[eye];
        if (!side.key) MakePipeline(renderer, side, eye ? "right" : "left");
        const std::array<int, 2> drawn = DrawnAt(renderer, s.width, s.height);
        if (const std::array<int, 5> sized{drawn[0], drawn[1], s.width, s.height, vr}; std::exchange(side.sized, sized) != sized) {
            side.asked = vr ? static_cast<std::uint64_t>(s.width) << 32 | static_cast<std::uint32_t>(s.height) : 0;
            Slot<void(void*, const int*, int, int)>(renderer, s.sites.sizePipeline)(renderer, &side.key, drawn[0], drawn[1]);
        }
    }
    std::array<ComPtr<ID3D12Resource>, 2> now;
    for (std::size_t eye = 0; eye < 2; ++eye)
        if (!(now[eye] = PictureOf(s.pair->textures[eye], s.width, s.height))) return false;
    if (now != s.pair->pictures || !s.watched[0]) {
        s.pair->pictures = now;
        {
            const std::lock_guard hold(s.lock);
            s.watched = now;
        }
        s.split->Watch(now[0].Get());
        s.split->WatchAlso(now[1].Get());
    }
    s.waits = "the pictures for the eyes are not watched yet";
    if (!s.split->Ready()) return false;
    s.waits = nullptr;
    return true;
}

// -- the right eye

// The world's last camera, by which the engine knows what moved, and the system's view camera are the right eye's while it is drawn.
class Swapped {
public:
    explicit Swapped(void* engine) : last_(static_cast<std::uint8_t*>(engine) + kLastCamera), seen_(g->system + g->viewCamera) {
        Copy(g->lastTheirs, last_);
        Copy(g->systemWas, seen_);
        Give(last_, g->drewLast ? g->lastRight : g->right);
        Give(seen_, g->right);
        g->ours = true;
    }
    ~Swapped() {
        g->ours = false;
        Copy(g->lastRight, last_);
        g->drewRight = true;
        Give(last_, g->lastTheirs);
        Give(seen_, g->systemWas);
    }
    Swapped(const Swapped&) = delete;
    Swapped& operator=(const Swapped&) = delete;

private:
    void* last_;
    void* seen_;
};

// The world once more, from a pass of our own. In VR the left eye has one as well, in place of the game's.
void DrawEye(void* engine, void* pass, const char* name, std::size_t eye) {
    State& s = *g;
    const Side& side = s.sides[eye];
    Camera& at = eye ? s.right : s.left;
    Copy(at, Get<void*>(pass, kPassCamera));
    float* const camera = at.Floats();
    if (eye) {
        if (s.frame.inside) {
            std::ranges::copy(s.frame.at[1], camera);
            cry::lens::DrawEye(camera, *s.frame.lens, headset::EdgesOf(s.frame.view.eyes[1].fov));
        } else {
            cry::lens::Aside(camera, s.frame.separation);
        }
        At<void(void*)>(s.updateFrustum)(camera);
    }
    alignas(16) std::uint8_t ours[kPassBytes]{}, screen[16]{};
    At<void*(void*, int, void*, std::uint32_t, void*, void*)>(s.sites.makePass)(ours, side.key, camera, Get<std::uint32_t>(pass, kPassFlags), nullptr, screen);
    void* const view = Get<void*>(ours, kPassView);
    if (!view || view == Get<void*>(pass, kPassView) || Get<void*>(view, kViewPipeline) != side.pipeline.load())
        throw std::runtime_error("3D: the engine gave an eye no view of its own");
    Into(view, s.pair->outputs[eye]);
    if (eye) {
        const std::lock_guard hold(s.lock);
        // A view goes round, and one that was never drawn is not to be found under its next frame.
        for (State::Going& old : s.going)
            if (old.view == view) old.view = nullptr;
        std::optional<Over> over;
        if (s.frame.inside) over = Over{{&s.pair->outputs[0], &s.pair->outputs[1]}, eyes::CoversOf(s.frame.view)};
        s.going[s.nextGoing] = {view, s.frame.slot, over};
        s.nextGoing = (s.nextGoing + 1) % s.going.size();
    }
    if (eye) {
        const Swapped swapped(engine);
        Set<std::uint32_t>(ours, kPassFrame, eyes::RightNumber(Get<std::uint32_t>(ours, kPassFrame)));
        g_drawWorld(engine, ours, name);
    } else {
        g_drawWorld(engine, ours, name);
    }
    // As the engine's own pass lets go of its view: one holder less at +8, and the last one gives it back to its pool.
    if (InterlockedDecrement(reinterpret_cast<volatile LONG*>(static_cast<std::uint8_t*>(view) + 8)) == 0) Slot<void(void*)>(view, 8)(view);
}

void __fastcall DrawWorld(void* engine, void* pass, const char* name) {
    State& s = *g;
    void* const view = Get<void*>(pass, kPassView);
    // Views go round, and one that had an eye is given the screen, or what its own drawing gives it.
    if (view && EyeOf(Get<void*>(view, kViewOutput)) >= 0) Into(view, Shared{});
    const bool game = !s.ours && view && name && !std::strcmp(name, "CSystem::Render");
    if (game && !s.frame.inside) s.culledBy.Drew(false);
    if (!game || !s.frame.begun) return g_drawWorld(engine, pass, name);
    void* const renderer = Renderer();
    const bool wanted = s.on.Now() == eyes::Switch::Step::Starting || s.on.Now() == eyes::Switch::Step::On;
    if (s.frame.drawn && !s.frame.inside) Into(view, s.pair->outputs[0]);
    // The engine keeps the game's own pipeline at the size of its screen, so for a headset both eyes have one of ours.
    if (!s.frame.inside) g_drawWorld(engine, pass, name);
    try {
        if (s.frame.inside) {
            DrawEye(engine, pass, name, 0);
            s.culledBy.Drew(true);
        }
        if (s.frame.drawn) DrawEye(engine, pass, name, 1);
        s.ready = wanted && Prepare(renderer);
    } catch (const std::exception& e) {
        s.ready = false;
        Refuse(e.what());
    }
}

// -- the pictures, on the thread that presents

D3D12_RESOURCE_BARRIER Turns(ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
    return b;
}

void Check(HRESULT hr, const char* what) {
    if (FAILED(hr)) throw std::runtime_error(std::string("3D: Direct3D refused ") + what);
}

// Both eyes side by side, in the COMMON state.
ID3D12Resource* Join(ID3D12Device* device, ID3D12CommandQueue* queue, const std::array<ID3D12Resource*, 2>& from, const std::array<D3D12_RESOURCE_STATES, 2>& states) {
    State& s = *g;
    const D3D12_RESOURCE_DESC one = from[0]->GetDesc();
    const auto width = static_cast<UINT>(one.Width);
    if (!s.fence) Check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&s.fence)), "a fence");
    if (s.both) {
        const D3D12_RESOURCE_DESC has = s.both->GetDesc();
        if (has.Width != one.Width * 2 || has.Height != one.Height) {
            // Who shows it holds it until it is read. One that nobody showed may still be copied into.
            if (s.fence->GetCompletedValue() < s.signalled) Check(s.fence->SetEventOnCompletion(s.signalled, nullptr), "to wait for the graphics card");
            s.both.Reset();
        }
    }
    if (!s.both)
        s.both = stereo::MakeTexture12(device, width * 2, one.Height, one.Format, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS,
                                       "CreateCommittedResource (both eyes)");
    State::Copying& c = s.copies[s.nextCopy];
    s.nextCopy = (s.nextCopy + 1) % s.copies.size();
    const stereo::Bridge12::Recording recording;
    if (!c.allocator) {
        Check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&c.allocator)), "a command allocator");
        Check(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, c.allocator.Get(), nullptr, IID_PPV_ARGS(&c.list)), "a command list");
    } else {
        if (s.fence->GetCompletedValue() < c.done) Check(s.fence->SetEventOnCompletion(c.done, nullptr), "to wait for the graphics card");
        Check(c.allocator->Reset(), "to use a command allocator again");
        Check(c.list->Reset(c.allocator.Get(), nullptr), "to use a command list again");
    }
    std::vector<D3D12_RESOURCE_BARRIER> start{Turns(s.both.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST)};
    for (std::size_t eye = 0; eye < 2; ++eye)
        if (!(states[eye] & D3D12_RESOURCE_STATE_COPY_SOURCE)) start.push_back(Turns(from[eye], states[eye], D3D12_RESOURCE_STATE_COPY_SOURCE));
    c.list->ResourceBarrier(static_cast<UINT>(start.size()), start.data());
    for (UINT eye = 0; eye < 2; ++eye) {
        D3D12_TEXTURE_COPY_LOCATION to{}, of{};
        to.pResource = s.both.Get();
        of.pResource = from[eye];
        to.Type = of.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        c.list->CopyTextureRegion(&to, eye * width, 0, 0, &of, nullptr);
    }
    for (D3D12_RESOURCE_BARRIER& b : start) std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
    c.list->ResourceBarrier(static_cast<UINT>(start.size()), start.data());
    Check(c.list->Close(), "to end a command list");
    ID3D12CommandList* const lists[] = {c.list.Get()};
    queue->ExecuteCommandLists(1, lists);
    Check(queue->Signal(s.fence.Get(), ++s.signalled), "to signal a fence");
    c.done = s.signalled;
    return s.both.Get();
}

bool EightBit(DXGI_FORMAT f) {
    return f == DXGI_FORMAT_R8G8B8A8_TYPELESS || f == DXGI_FORMAT_R8G8B8A8_UNORM || f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8A8_TYPELESS ||
           f == DXGI_FORMAT_B8G8R8A8_UNORM || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
}

bool Compose(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark) {
    static constexpr view::Follow12 kFollow = {[](ID3D12CommandQueue* q, UINT count, ID3D12CommandList* const* lists) { g->split->Submitted(q, count, lists); },
                                               [](ID3D12Resource* next, ID3D12CommandQueue* q) { g->split->Presented(next, q); }};
    State& s = *g;
    headset::Headset& headset = s.headset;
    // The other thread may change it meanwhile.
    const bool up = headset.Up();
    // Both hand their pictures to HeadStart by the same name.
    if (up && !headset.Shows()) {
        s.presenter12->Release();
        s.split->ShownBy(headset);
    }
    std::optional<stereo::Pictures12> frame;
    std::array<ComPtr<ID3D12Resource>, 2> eyes;
    std::array<D3D12_RESOURCE_STATES, 2> states{};
    ID3D12CommandQueue* drawnOn = nullptr;
    try {
        frame = s.split->Presenting(device, queue, screen);
        const std::optional<D3D12_RESOURCE_STATES> right = s.split->StateOfAlso();
        {
            const std::lock_guard hold(s.lock);
            eyes = s.watched;
        }
        // One of another size is of an earlier frame.
        s.hdr = !EightBit(screen->GetDesc().Format);
        if (frame && !s.hdr && right && eyes[1] && frame->eyes == eyes[0].Get()) {
            states = {frame->eyesState, *right};
            drawnOn = frame->drawnOn;
            frame->eyes = Join(device, drawnOn ? drawnOn : queue, {eyes[0].Get(), eyes[1].Get()}, states);
            frame->eyesState = D3D12_RESOURCE_STATE_COMMON;
            // It is cleared as well, and with it stays the mark of a frame that had no scene drawn.
            frame->clearEyes = true;
        } else {
            frame.reset();
        }
        view::FollowD3D12(s.split->Watches() ? &kFollow : nullptr);
    } catch (const std::exception& e) {
        frame.reset();
        Refuse(e.what());
    }
    const bool inside = frame && frame->slot >= kDepthSlots;
    const auto clear = [&](stereo::Clears12& by) {
        if (frame)
            for (std::size_t eye = 0; eye < 2; ++eye) by.ClearEyes(eyes[eye].Get(), states[eye], drawnOn ? drawnOn : queue);
    };
    if (up) {
        // One that was still drawn in 3D as VR came up goes by, and the headset keeps what it has.
        if (!frame || inside) headset.Show(device, queue, screen, frame, frame ? std::optional(frame->slot - kDepthSlots) : std::nullopt);
        clear(headset);
        return true;
    }
    if (headset.Shows()) {
        s.split->ShownBy(*s.presenter12);
        headset.Down();
    }
    // Drawn for the headset as VR went down, so the presenter has no plan for it.
    if (inside) {
        clear(*s.presenter12);
        return true;
    }
    if (!frame && !s.presenter->Failure().empty()) {
        s.presenter12->Release();
        return false;
    }
    const bool drawn = s.presenter12->Present(device, queue, screen, mark, frame);
    clear(*s.presenter12);
    return drawn;
}

void Hook() {
    using cameraunlock::hooks::CreateHookOrThrow;
    using cameraunlock::hooks::EnableHookOrThrow;
    const Sites& s = g->sites;
    cameraunlock::hooks::InitializeHooksOrThrow();
    g->screen = cry::ScreenDetour::Make();
    const auto [first, last] = std::ranges::minmax(s.lightReads, {}, [](const auto& reads) { return reads[0]; });
    g->lightSize = static_cast<int*>(cry::near_numbers::Page(first[0], last[1] - first[0]));
    const struct { std::uintptr_t at; void* with; void** was; const char* what; } all[] = {
        {s.step, reinterpret_cast<void*>(&Step), reinterpret_cast<void**>(&g_step), "the renderer's step to the next frame"},
        {s.keepDrawn, reinterpret_cast<void*>(&KeepDrawn), reinterpret_cast<void**>(&g_keepDrawn), "how long the 3D engine keeps what was drawn"},
        {s.screenOf, g->screen.code, &g->screen.data->original, "how the renderer answers for its screen"},
        {s.resize, reinterpret_cast<void*>(&Resize), reinterpret_cast<void**>(&g_resize), "what sizes a pipeline's stages"},
        {s.upscales, reinterpret_cast<void*>(&Upscales), reinterpret_cast<void**>(&g_upscales), "what sizes an upscaler"},
        {s.culls, reinterpret_cast<void*>(&Culls), reinterpret_cast<void**>(&g_culls), "whether the world is culled by what stands before it"},
        {s.addFog, cry::KeepingRegisters(reinterpret_cast<void*>(&AddFog)), reinterpret_cast<void**>(&g_addFog), "how a view keeps the fog on a thing"},
        {s.fogOf, cry::KeepingRegisters(reinterpret_cast<void*>(&FogOf)), reinterpret_cast<void**>(&g_fogOf), "where the fog on a thing is read"},
        {s.beginPipeline, reinterpret_cast<void*>(&BeginPipeline), reinterpret_cast<void**>(&g_beginPipeline), "what a frame begins with"},
        {s.lookAtOutput, reinterpret_cast<void*>(&LookAtOutput), reinterpret_cast<void**>(&g_lookAtOutput), "how a view is sized by its output"},
        {s.askScreen, reinterpret_cast<void*>(&AskScreen), reinterpret_cast<void**>(&g_askScreen), "the stage that asks for the screen"},
        {s.makeEffects, reinterpret_cast<void*>(&MakeEffects), reinterpret_cast<void**>(&g_makeEffects), "how a pipeline adds its post effects"},
        {s.drawView, reinterpret_cast<void*>(&DrawView), reinterpret_cast<void**>(&g_drawView), "the drawing of a view"},
        {s.drawWorld, reinterpret_cast<void*>(&DrawWorld), reinterpret_cast<void**>(&g_drawWorld), "the drawing of the world"}};
    for (const auto& h : all) CreateHookOrThrow(At<void>(h.at), h.with, h.was, h.what);
    for (const auto& h : all) EnableHookOrThrow(At<void>(h.at), h.what);
    if (!g->movies.draw) return;
    const char* const begins = "how a Flash movie takes its output";
    const char* const draws = "the drawing of a Flash movie";
    CreateHookOrThrow(At<void>(g->movies.begin), reinterpret_cast<void*>(&BeginMovie), reinterpret_cast<void**>(&g_beginMovie), begins);
    CreateHookOrThrow(At<void>(g->movies.draw), reinterpret_cast<void*>(&DrawMovie), reinterpret_cast<void**>(&g_drawMovie), draws);
    EnableHookOrThrow(At<void>(g->movies.begin), begins);
    EnableHookOrThrow(At<void>(g->movies.draw), draws);
}

// As PoseApplier's lean: a camera cut or a gap brings no walls along.
cu::FVector OutOfWalls(State::OffWalls& hold, double skinCm, const cu::FVector& from, const cu::FVector& lean, const view::LeanQuery& query) {
    constexpr double kCutCm = 100;
    constexpr ULONGLONG kCutMs = 250, kMostMs = 100;
    const ULONGLONG now = GetTickCount64(), gap = now - std::exchange(hold.ms, now);
    const cu::FVector had = std::exchange(hold.from, from);
    if (gap > kCutMs || std::hypot(from.X - had.X, from.Y - had.Y, from.Z - had.Z) > kCutCm) hold.clamp.Reset();
    if (!query.query || !view::CollisionEnabled()) return lean;
    // An eye is off to the side of the head's middle, and is held that much further off the walls.
    crylean::Widen(headset::kEyeAsideCm);
    struct Back { ~Back() { crylean::Widen(0); } } back;
    hold.clamp.SetSettings({static_cast<float>(skinCm), view::CollisionReleaseSmoothing()});
    const cameraunlock::math::Vec3 allowed =
        hold.clamp.Apply({static_cast<float>(from.X), static_cast<float>(from.Y), static_cast<float>(from.Z)},
                         {static_cast<float>(lean.X), static_cast<float>(lean.Y), static_cast<float>(lean.Z)},
                         static_cast<float>(std::min(gap, kMostMs)) / 1000, query.query, query.context);
    return {allowed.x, allowed.y, allowed.z};
}

// `why` once it has been so for five seconds.
const char* Lasting(const char* why) {
    static const char* was = nullptr;
    static ULONGLONG since = 0;
    const ULONGLONG now = GetTickCount64();
    if (std::exchange(was, why) != why) since = now;
    return now - since > 5000 ? why : nullptr;
}

void TellLost(const char* why) {
    static const char* said = nullptr;
    if (std::exchange(said, why) == why) return;
    if (why) log::Line("3D: the game is flat for now: %s", why);
    else log::Line("3D: the game is in 3D again");
}

}  // namespace

void Install(const cry::Module& module, const cry::Discovery& discovery, HMODULE self) {
    auto* s = new State;
    try {
        s->sites = cry::eye_sites::Find(module);
    } catch (const std::exception& e) {
        delete s;
        log::Line("3D: the game stays flat: %s", e.what());
        feature::Off("stereo", e.what());
        return;
    }
    try {
        s->movies = cry::eye_sites::FindMovies(module);
    } catch (const std::exception& e) {
        log::Line("vr: what the game lays over the whole screen, as blood, stays on the HUD's panel: %s", e.what());
    }
    s->updateFrustum = discovery.updateFrustum;
    s->viewCamera = discovery.viewCamera;
    s->fovField = discovery.fovField;
    s->ratioField = discovery.ratioField;
    s->presenter = new stereo::PresenterD3D11(stereo::SettingsFile(paths::ForModule(self)), stereo::HudLayer{}, &view::PresentOurOwn);
    s->presenter12 = new stereo::PresenterD3D12(*s->presenter);
    s->split = new stereo::SplitD3D12(*s->presenter12);
    g = s;
    log::Line("3D: found what draws the world, for each eye to have a drawing of its own");
    feature::On("stereo");
}

void Begin(void* system) {
    if (!g) return;
    State& s = *g;
    if (s.frame.begun) return;
    const bool wanted = s.presenter->Wanted();
    if (!s.tried) {
        if (!wanted) return;
        s.tried = true;
        try {
            Hook();
            view::ComposeD3D12Frames(&Compose);
            s.works = true;
        } catch (const std::exception& e) {
            Refuse(e.what());
        }
    }
    if (!s.works) return;
    s.system = static_cast<std::uint8_t*>(system);
    s.frame.begun = true;
    const bool vr = s.headset.Begin(s.presenter->VrOn());
    const vr::View* const now = vr ? s.headset.Now() : nullptr;
    if (now) s.width = static_cast<int>(now->width), s.height = static_cast<int>(now->height);
    else if (const auto screen = ScreenSize(); !vr && screen) {
        const ULONGLONG at = GetTickCount64();
        if (std::exchange(s.asked, *screen) != *screen) s.askedMs = at;
        if (!s.width || at - s.askedMs >= kSizeMs) s.width = (*screen)[0], s.height = (*screen)[1];
        // Until then a picture of the old size would be stretched over the new one.
        else if (s.width != (*screen)[0] || s.height != (*screen)[1]) s.ready = false;
    }
    // VR takes a pipeline more than 3D, and other sizes.
    if (std::exchange(s.wasVr, vr) != vr) s.ready = false;
    const eyes::Switch::Step was = s.on.Now(), step = s.on.Tick(wanted && !s.hdr && (!vr || now));
    s.fogOurs.store(step != eyes::Switch::Step::Off, std::memory_order_relaxed);
    static bool full = false;
    if (s.fog.Next() && !std::exchange(full, true)) log::Line("eyes: a frame had more fog on things than there is room for, and the rest had none");
    if (step == eyes::Switch::Step::Stopping && was != step) {
        s.ready = false;
        s.pair = nullptr;
        s.split->Unwatch();
    }
    if (s.pair && (s.pair->width != s.width || s.pair->height != s.height)) s.ready = false;
    if (wanted && s.hdr) TellLost("the game's picture is not an 8 bit one, as with its HDR on. 3D and VR need HDR off");
    else if (step == eyes::Switch::Step::On) TellLost(s.split->Lost() ? s.split->Lost() : s.ready ? nullptr : Lasting(s.waits));
}

void End() {
    if (!g) return;
    g->drewLast = std::exchange(g->drewRight, false);
    g->frame = {};
}

cry::profile::Eyes Drawing() {
    if (HeadsetUp()) return cry::profile::Eyes::Vr;
    return g && g->on.Now() == eyes::Switch::Step::On ? cry::profile::Eyes::Stereo : cry::profile::Eyes::Flat;
}

bool HeadsetUp() { return g && g->headset.Up(); }

std::string HeldBy(std::string held) {
    if (!g || !g->headset.Up()) return held;
    // Up between a menu that closes and the first frame for the eyes.
    if (held.empty()) held = g->flatFor.Tell(true, GetTickCount64()) ? headset::kInsideFlat : headset::kInside;
    return held;
}

bool Stand(const float* camera, const cry::lens::Layout* lens, bool plays, view::PoseApplier& applier, const view::LeanQuery& query, float headAt[12]) {
    if (!g || !g->frame.begun) return false;
    State& s = *g;
    const bool known = lens && lens->edges[2] * 4 + 12 == kLensAside;
    if (!known && plays) {
        static std::atomic<bool> said{false};
        if (!said.exchange(true)) log::Line("vr: the picture is flat while the camera's lens is not where the eyes' offsets are known to follow it");
    }
    const bool can = s.headset.Up() && plays && known && s.ready && s.on.Now() == eyes::Switch::Step::On;
    const vr::View* const now = can ? s.headset.Now() : nullptr;
    if (!now) {
        s.body.reset();
        s.aimDepth = {};
        s.frame.drawn = s.frame.inside = false;
        return false;
    }
    s.flatFor.Tell(false, 0);
    Vec3 eye;
    Rot facing;
    cry::frame::FromMatrix(camera, eye, facing);
    const cu::FRotator faces{facing.pitch, facing.yaw, facing.roll};
    const cu::FQuat4d base = headset::Base(faces, vr::AimLimitsOf(*now), s.body);
    s.body = base;
    const cu::FVector from{eye.x, eye.y, eye.z};
    const cu::FVector lean = headset::FromClean(
        from, headset::Rise(*now, base, 100), headset::Lean(*now, base, 100),
        [&](const cu::FVector& at, const cu::FVector& way) { return OutOfWalls(s.rise, headset::kRiseSkinCm, at, way, query); },
        [&](const cu::FVector& at, const cu::FVector& way) { return OutOfWalls(s.lean, 0, at, way, query); });
    const headset::Place head = headset::Head(*now, base, from, lean);
    applier.Stand(headset::HeadOff(cu::QuatToRotator(head.turn), faces), headset::kInside);
    // The camera may be moved between two askings of one frame.
    if (!std::exchange(s.frame.placed, true)) s.frame.slot = kDepthSlots + s.headset.Draw();
    s.frame.drawn = s.frame.inside = true;
    s.frame.view = *now;
    s.frame.lens = cry::lens::EyeLayout{*lens, kLensAside / 4};
    const std::array places{headset::EyeOf(*now, 0, head, 100), headset::EyeOf(*now, 1, head, 100)};
    for (std::size_t i = 0; i < 2; ++i) s.frame.at[i] = eyes::MatrixOf(places[i]);
    std::ranges::copy(eyes::MatrixOf(head), headAt);

    const cu::FVector ahead = cu::QuatRotateVec(cu::QuatFromEulerDeg(faces.Pitch, faces.Yaw, faces.Roll), {1, 0, 0});
    const double along = 100 * crylean::AimDistance(eye, {ahead.X, ahead.Y, ahead.Z}, vr::kFarAimMetres);
    const auto screen = ScreenSize();
    s.panel.panel = eyes::PanelOf(*now, base, head, screen ? static_cast<float>((*screen)[0]) / static_cast<float>((*screen)[1]) : 16.0f / 9);
    const cu::FVector hit = cry::frame::Swap((eye.x + ahead.X * along) / 100, (eye.y + ahead.Y * along) / 100, (eye.z + ahead.Z * along) / 100);
    s.panel.aimed = {static_cast<float>(hit.X), static_cast<float>(hit.Y), static_cast<float>(hit.Z)};
    s.panel.at = GetTickCount64();
    s.headset.MarkAt(s.frame.slot - kDepthSlots, headset::AimMarks(places, from, ahead, 100, along, s.aimDepth, static_cast<double>(view::SteadyNowUs()) / 1000));
    return true;
}

bool Inside() { return g && g->frame.inside; }
void Outside() {
    if (g) g->frame.drawn = g->frame.inside = false;
}

void PutLeft(float* camera) {
    Frame& f = g->frame;
    f.own = cry::lens::SaveEye(camera, *f.lens);
    std::ranges::copy(f.at[0], camera);
    cry::lens::DrawEye(camera, *f.lens, headset::EdgesOf(f.view.eyes[0].fov));
}

void PutCulling(float* camera) {
    std::ranges::copy(g->frame.at[0], camera);
    cry::lens::DrawEye(camera, *g->frame.lens, eyes::Around(g->frame.view));
}

const int* CullsBy(const int* key) { return g && g->culledBy.Eye() ? &g->sides[0].key : key; }

void GiveBack(float* camera) {
    Frame& f = g->frame;
    if (f.own) cry::lens::PutEye(camera, *f.lens, *f.own);
    f.own.reset();
}

void Depth(const float clean[12], const float drawn[12], float fov, float ratio) {
    if (!g || !g->frame.begun || g->headset.Up()) return;
    State& s = *g;
    if (!s.ready || s.on.Now() != eyes::Switch::Step::On || !(fov > 0.05f && fov < 3 && ratio > 0.1f && ratio < 10)) return;
    const std::optional<stereo::Plan> plan = s.presenter->Begin(kScreenAt);
    if (!plan) return;
    Vec3 eye;
    Rot facing;
    cry::frame::FromMatrix(clean, eye, facing);
    const cu::FVector ahead = cu::QuatRotateVec(cu::QuatFromEulerDeg(facing.pitch, facing.yaw, facing.roll), {1, 0, 0});
    const cry::aim::Point aim = cry::aim::AimPoint(clean, drawn, 0.5f, 0.5f, fov, ratio);
    stereo::Depth depth = plan->depth;
    if (aim.inFront) depth = s.presenter->AimAt(plan->slot, aim.x, aim.y, crylean::AimDistance(eye, {ahead.X, ahead.Y, ahead.Z}, vr::kFarAimMetres));
    s.frame.separation = static_cast<float>(stereo::Separation(depth, 1 / (std::tan(fov / 2) * ratio)));
    s.frame.slot = plan->slot;
    s.frame.drawn = true;
}

bool AimOnPanel(float& x, float& y) {
    if (!g || GetTickCount64() - g->panel.at > kFreshMs) return false;
    return eyes::OnPanel(g->panel.panel, g->panel.aimed.data(), x, y);
}

bool ThroughPanel(const float* camera, const float point[3], float out[3]) {
    if (!g || GetTickCount64() - g->panel.at > kFreshMs) return false;
    float x = 0, y = 0;
    // One behind the panel's camera is put behind the game's own.
    const bool seen = eyes::OnPanel(g->panel.panel, point, x, y);
    eyes::PointAt(camera, camera[g->fovField / 4], camera[g->ratioField / 4], seen ? x : 0.5f, seen ? y : 0.5f, seen ? 10.0f : -10.0f, out);
    return true;
}

}  // namespace uht::cryeyes
