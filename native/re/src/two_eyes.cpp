// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "two_eyes.h"

#include <Psapi.h>
#include <MinHook.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/re_engine/exe.h>

#include "aim_marker_overlay.h"
#include "engine_code.h"
#include "feature_log.h"
#include "layer_turns.h"
#include "off_centre.h"
#include "paths.h"
#include "ray_tracing.h"
#include "stereo/stereo_pointer.h"

namespace uht::re {
namespace {

namespace log = cameraunlock::logging;
using Microsoft::WRL::ComPtr;

// A layer is a managed object, whose first word is its class's table: the type, then its functions.
constexpr int kTypeSlot = 3, kResizeSlot = 8, kEnabledSlot = 9, kSetupSlot = 14, kUpdateSlot = 15;
constexpr int kSlots = 16;
// A layer's list of its children, and how many.
constexpr std::size_t kParent = 0x40, kChildren = 0x48, kChildCount = 0x50;
// What draws a mesh reads the layer's type, its parent and the picture at +1f8, and nothing past it.
constexpr std::size_t kMeshLayerBytes = 0x200;
// The Composite layer, which has the HUD's picture: its set of targets and that set's colour. A set keeps a
// list of its colours and its rectangle.
constexpr std::size_t kHudSet = 0x88, kHudColour = 0x98, kSetColours = 0x10, kSetArea = 0x24;
// What the targets for the HUD's meshes are made from: a scene's set, a number that is handed on, and its rectangle.
constexpr std::size_t kSceneSet = 0x130, kSceneNumber = 0x1708, kSceneArea = 0x1738;
constexpr std::size_t kAreaBytes = 0x10;
// Where a RenderOutput of type database 70 keeps what the stage reads (Resident Evil 7, whose code that fills in a scene
// layer from it was read). What the setters write is checked against these before they are used.
constexpr std::size_t kObject = 0x10, kRegion = 0x48, kTarget = 0xb0, kLayers = 0xb8, kLayerCount = 0xc0;
constexpr std::size_t kOutputBytes = 0xd0;
// A camera's turn on the screen, of which the engine takes the highest for its main camera (exe+242f8e0 in Resident Evil
// 7). The stage writes it: twice the count of frames for a camera that is drawn on the screen, and -1 for another.
constexpr std::size_t kTurn = 0x48;
constexpr std::int32_t kTurnOfAFrame = 2;
// Where a resource counts who holds it, and says that it is loaded.
constexpr std::size_t kResourceHolders = 0x28, kResourceLoaded = 0x39;
// The engine cannot make the targets of a scene whose picture is so small that its smallest copies have no pixels.
constexpr int kLeast = 256;
constexpr int kDepthSlots = stereo::FramePlans::kSlots;
// Frames in a row whose layers were not both seen before 3D goes off.
constexpr int kMostUnseen = 120;
// Frames since the last one in 3D that were followed to the screen, and flat as a layer was missing, before 3D goes off. A
// start takes two of them.
constexpr int kMostStarting = 2000;
// The HUD's two in SplitD3D12::WatchAlso, where the right eye's is 0.
constexpr int kFirstHud = 1;

TwoEyes* g_eyes = nullptr;

using LayerFn = void* (*)(void* self, void* a, void* b, void* c);
using ReadFn = void* (*)(void* camera, void* out, void* c, void* d);

// A class's table for the layers of one eye. The engine's own starts `kBefore` bytes into a block, and its words before the
// first say where an object's fields are.
struct Table {
    static constexpr std::size_t kBefore = 0x40, kBytes = 0x200;
    int eye = 0;
    bool off = false;
    bool scene = false;
    LayerFn original[kSlots]{};
    void* was = nullptr;
    alignas(16) std::uint8_t bytes[kBefore + kBytes]{};
    void** Functions() { return reinterpret_cast<void**>(bytes + kBefore); }
};

std::mutex g_tablesLock;  // held around every use of Tables

// Made once for each class and eye and never freed: a layer that the engine has let go of may still be destroyed by it.
std::vector<Table*>& Tables() {
    static auto& tables = *new std::vector<Table*>;
    return tables;
}

Table* TableOf(void* layer) {
    void* const at = *static_cast<void**>(layer);
    for (Table* t : Tables())
        if (t->Functions() == at) return t;
    return nullptr;
}

// Whose layer a thread is working on: an eye's, 1 and 2, or one of the HUD's two.
constexpr int kHud = 0, kHudOnWhite = 3, kOwners = 4;
constexpr bool IsEye(int owner) { return owner == 1 || owner == 2; }
thread_local int t_eye = 0;     // 0 for no eye
thread_local int t_owner = -1;  // -1 for no layer of ours
void SayLate(int working, int waiting) {
    constexpr const char* kNames[kOwners] = {"the HUD", "the left eye", "the right eye", "the HUD on white"};
    log::Line("3d: %s has waited two seconds for %s to be drawn. If the picture stands still, they wait for each other", kNames[waiting], kNames[working]);
}
LayerTurns g_turns(&SayLate);
std::atomic<int> g_seen[kOwners];

struct Frame {
    void* camera = nullptr;
    Mat4 view[2]{};
    std::optional<vr::Edges> edges[2];
};
Frame g_frame;

// A layer that draws only the HUD has no scene above it, and the engine asks for one to choose how to steady what it
// draws. The left eye's is answered.
std::atomic<void*> g_hudOutputs[2]{}, g_eyeScenes[2]{};
std::atomic<bool> g_inTwo{false};  // the frame is drawn in 3D
// By owner: the outputs that draw with the game's camera in this frame, its own among them.
std::atomic<void*> g_lent[kOwners]{};
void* (*g_sceneAbove)(void* layer) = nullptr;

// The first layer of an output, over all it draws, or null. Asked of the output each time: the engine makes its layer and
// draws with it within one frame.
void* LayerIn(void* output) {
    std::uint32_t count = 0;
    void* const* list = nullptr;
    std::memcpy(&count, static_cast<std::uint8_t*>(output) + kLayerCount, sizeof count);
    std::memcpy(&list, static_cast<std::uint8_t*>(output) + kLayers, sizeof list);
    return count && list ? *list : nullptr;
}

// The layer of ours, over all it draws, that `layer` is in, or null.
void* HudOver(void* layer) {
    for (const std::atomic<void*>& hudOutput : g_hudOutputs) {
        void* const output = hudOutput.load(std::memory_order_acquire);
        void* const hud = output ? LayerIn(output) : nullptr;
        if (!hud) continue;
        for (void* at = layer; at; at = *reinterpret_cast<void**>(static_cast<std::uint8_t*>(at) + kParent))
            if (at == hud) return hud;
    }
    return nullptr;
}

thread_local void* t_sceneInstead = nullptr;  // while the targets for the HUD's meshes are made

void* HudScene(void* layer) { return HudOver(layer) ? g_eyeScenes[0].load(std::memory_order_acquire) : nullptr; }

void* OnSceneAbove(void* layer) {
    if (void* const scene = g_sceneAbove(layer)) return scene;
    return t_sceneInstead ? t_sceneInstead : HudScene(layer);
}

// What an overlay layer puts over its scene when it has meshes: colour correction and smoothing of the scene's pictures.
// For the HUD's own outputs those would be the left eye's.
void (*g_overScene)(void* layer, void* list, void* scene) = nullptr;

void OnOverScene(void* layer, void* list, void* scene) {
    if (!g_sceneAbove(layer) && HudOver(layer)) return;
    g_overScene(layer, list, scene);
}

std::uintptr_t Word(std::uintptr_t at) { return rt::Read<std::uintptr_t>(at).value_or(0); }

// The set of targets that the layer at `at` has if it is a Composite one, or null.
std::uintptr_t SetOf(std::uintptr_t at) {
    const std::uintptr_t set = Word(at + kHudSet), colour = Word(at + kHudColour);
    return set && colour && Word(Word(set + kSetColours)) == colour ? set : 0;
}

// The set of targets the HUD that `layer` is in is drawn with, which the Composite layer above it has, or null.
std::uintptr_t HudSet(void* layer) {
    for (std::uintptr_t at = Word(reinterpret_cast<std::uintptr_t>(layer) + kParent); at; at = Word(at + kParent))
        if (const std::uintptr_t set = SetOf(at)) return set;
    return 0;
}

// Where the engine puts bars on the screen (Resident Evil 3 below 16:9), a HUD of ours has a picture without them and is still
// drawn as far down as on the screen, so that its lowest part is cut off.
void HudToCorner(void* layer) {
    const std::uintptr_t set = SetOf(reinterpret_cast<std::uintptr_t>(layer));
    std::array<float, 4> area;
    if (!set || !rt::SafeRead(set + kSetArea, area.data(), sizeof area)) return;
    const std::array<float, 4> corner = eyes::AtCorner(area);
    if (corner != area) std::memcpy(reinterpret_cast<void*>(set + kSetArea), corner.data(), sizeof corner);
}

// The targets the HUD's meshes are drawn into (the visor in Not a Hero) are made once, from the picture and the size of the
// scene above. For the HUD's own outputs that would be the left eye's, where nobody sees them, so they are made from the
// HUD's picture.
void (*g_meshTargets)(void* layer, unsigned which) = nullptr;

void OnMeshTargets(void* layer, unsigned which) {
    const bool hud = !g_sceneAbove(layer) && HudOver(layer);
    void* const scene = g_eyeScenes[0].load(std::memory_order_acquire);
    if (!hud || !scene) return g_meshTargets(layer, which);
    const std::uintptr_t set = HudSet(layer);
    static std::atomic<int> said{0};
    const int now = set ? 1 : 2;
    if (said.exchange(now) != now) log::Line("3d: the HUD's meshes are drawn into %s", set ? "the HUD's picture" : "the left eye's, as the HUD's was not found, so they are not seen");
    if (!set) return g_meshTargets(layer, which);
    alignas(16) std::uint8_t instead[kSceneArea + kAreaBytes]{};
    std::memcpy(instead + kSceneSet, &set, sizeof set);
    std::memcpy(instead + kSceneNumber, static_cast<std::uint8_t*>(scene) + kSceneNumber, sizeof(std::uint32_t));
    std::memcpy(instead + kSceneArea, reinterpret_cast<const void*>(set + kSetArea), kAreaBytes);
    t_sceneInstead = instead;
    g_meshTargets(layer, which);
    t_sceneInstead = nullptr;
}

// What draws a mesh of the HUD (the visor in Not a Hero) looks for the scene above its layer by itself and reads from it
// without asking whether there is one. It is given a copy of the layer that has one: with the layer's own parent changed,
// the engine's walks through its tree of layers never end.
struct MeshDraw {
    void* list;
    std::uint64_t flag;
    void* layer;
    void* rest;
};
void* (*g_drawMesh)(void* mesh, void* bindings, const MeshDraw* draw) = nullptr;

// The list of the HUD's meshes: its entries, and how many.
constexpr std::size_t kMeshes = 0x28, kMeshCount = 0x30;
// Which layer a mesh goes into, a via.gui.RenderLayerType.
constexpr std::size_t kMeshLayer = 0x40;
constexpr std::int32_t kInOverlay = 0;
void (*g_meshLayers)(std::uint8_t* list) = nullptr;

void OnMeshLayers(std::uint8_t* list) {
    std::array<void*, 2> huds{}, outputs{};
    for (int i = 0; i < 2; ++i) {
        if (void* const output = g_hudOutputs[i].load(std::memory_order_acquire)) huds[i] = LayerIn(output);
        if (huds[i]) std::memcpy(&outputs[i], static_cast<std::uint8_t*>(huds[i]) + kParent, sizeof(void*));
    }
    if (g_inTwo.load(std::memory_order_acquire) && huds[0] && huds[1]) {
        eyes::HudMesh* entries;
        std::uint32_t count;
        std::memcpy(&entries, list + kMeshes, sizeof entries);
        std::memcpy(&count, list + kMeshCount, sizeof count);
        const std::array<void*, 2> scenes{g_eyeScenes[0].load(std::memory_order_acquire), g_eyeScenes[1].load(std::memory_order_acquire)};
        count = static_cast<std::uint32_t>(eyes::MeshIntoEachHud(std::span(entries, count), scenes, huds, outputs, [](void* mesh) {
            std::int32_t layer;
            std::memcpy(&layer, static_cast<std::uint8_t*>(mesh) + kMeshLayer, sizeof layer);
            return layer == kInOverlay;
        }));
        std::memcpy(list + kMeshCount, &count, sizeof count);
    }
    g_meshLayers(list);
}

void* OnDrawMesh(void* mesh, void* bindings, const MeshDraw* draw) {
    if (g_sceneAbove(draw->layer)) return g_drawMesh(mesh, bindings, draw);
    void* const scene = HudScene(draw->layer);
    if (!scene) return g_drawMesh(mesh, bindings, draw);
    alignas(16) std::uint8_t layer[kMeshLayerBytes];
    std::memcpy(layer, draw->layer, sizeof layer);
    std::memcpy(layer + kParent, &scene, sizeof scene);
    MeshDraw under = *draw;
    under.layer = layer;
    return g_drawMesh(mesh, bindings, &under);
}

// The automatic exposure belongs to the camera, whichever layer is drawn, and moves on with every picture measured. With
// the right eye's measured as well, Resident Evil 7 settles on a darker picture than its flat one wherever there is a bright
// window (half as light in run x25). So the left eye's is measured alone, as the flat one is, and both have the exposure it gives.
void (*g_metering)(void* mapping, void* list, void* scene, void* frame, int mode, bool resized) = nullptr;

void OnMetering(void* mapping, void* list, void* scene, void* frame, int mode, bool resized) {
    if (!eyes::Measured(t_owner, resized)) return;
    g_metering(mapping, list, scene, frame, mode, resized);
}

ReadFn g_view = nullptr, g_projection = nullptr;
// What a thread was last answered for an eye.
thread_local std::optional<Mat4> t_view, t_projection;

void* OnView(void* camera, void* out, void* c, void* d) {
    void* const answer = g_view(camera, out, c, d);
    if (t_eye && camera == g_frame.camera) {
        *static_cast<Mat4*>(out) = eyes::Times(*static_cast<Mat4*>(out), g_frame.view[t_eye - 1]);
        t_view = *static_cast<Mat4*>(out);
    }
    return answer;
}

void* OnProjection(void* camera, void* out, void* c, void* d) {
    void* const answer = g_projection(camera, out, c, d);
    if (t_eye && camera == g_frame.camera && g_frame.edges[t_eye - 1]) {
        eyes::SetEdges(*static_cast<Mat4*>(out), *g_frame.edges[t_eye - 1]);
        t_projection = *static_cast<Mat4*>(out);
    }
    return answer;
}

void (*g_matrices)(void* layer) = nullptr;
OffCentre g_offCentre;  // within an eye's turn
std::size_t g_layerFloats = 0;  // how much of a scene layer it is shown

void OnMatrices(void* layer) {
    t_view.reset();
    t_projection.reset();
    g_matrices(layer);
    if (!t_eye || !t_view || !t_projection) return;
    const bool looked = g_offCentre.Looked();
    g_offCentre.Give({static_cast<float*>(layer), g_layerFloats}, t_eye - 1, *t_view, *t_projection);
    if (!looked && g_offCentre.Looked())
        log::Line("vr: the engine leaves the off-centre part of an eye's picture out of %zu of a scene layer's matrices, and is given it back%s", g_offCentre.Places(),
                  g_offCentre.Places() ? "" : ". With none found, its TAA leaves halos");
}

template <int Slot>
void* OnLayer(void* self, void* a, void* b, void* c) {
    Table* const t = reinterpret_cast<Table*>(*static_cast<std::uint8_t**>(self) - Table::kBefore - offsetof(Table, bytes));
    if (Slot == kUpdateSlot && t->scene) g_seen[t->eye].fetch_add(1, std::memory_order_relaxed);
    const LayerTurns::Turn turn(g_turns, t->eye);
    const int before = std::exchange(t_eye, IsEye(t->eye) ? t->eye : 0), ownerBefore = std::exchange(t_owner, t->eye);
    if (Slot != kResizeSlot && (t->eye == kHud || t->eye == kHudOnWhite)) HudToCorner(self);
    void* const answer = t->original[Slot](self, a, b, c);
    t_eye = before;
    t_owner = ownerBefore;
    return answer;
}

// The engine makes an output's layer in the first frame the output has a camera, and draws with it in that frame. It takes
// turns from its first draw only if it is ours before that, and this comes between the two.
void (*g_layerList)(void* renderer, void* outputLayer, int* count) = nullptr;

void OnLayerList(void* renderer, void* outputLayer, int* count) {
    g_eyes->TakeNew();
    g_layerList(renderer, outputLayer, count);
}

// The HUD goes into pictures of its own while the frame is drawn in 3D, and not into the eyes'.
bool OnEnabled(void* self) {
    if (g_inTwo.load(std::memory_order_acquire)) return false;
    const Table* const t = reinterpret_cast<const Table*>(*static_cast<std::uint8_t**>(self) - Table::kBefore - offsetof(Table, bytes));
    return reinterpret_cast<bool (*)(void*)>(t->original[kEnabledSlot])(self);
}

// What the engine reads a file through, over what we hand it.
class Bytes {
public:
    Bytes(const void* data, std::size_t size) : functions_(Functions()), data_(static_cast<const std::uint8_t*>(data)), size_(size) {}

private:
    static void* const* Functions() {
        static void* const functions[16] = {
            reinterpret_cast<void*>(&None), reinterpret_cast<void*>(&None), reinterpret_cast<void*>(&Read), reinterpret_cast<void*>(&None),
            reinterpret_cast<void*>(&None), reinterpret_cast<void*>(&None), reinterpret_cast<void*>(&None), reinterpret_cast<void*>(&None),
            reinterpret_cast<void*>(&None), reinterpret_cast<void*>(&None), reinterpret_cast<void*>(&None), reinterpret_cast<void*>(&None),
            reinterpret_cast<void*>(&Size), reinterpret_cast<void*>(&None), reinterpret_cast<void*>(&None), reinterpret_cast<void*>(&None)};
        return functions;
    }
    static std::size_t None(Bytes*) { return 0; }
    static std::size_t Read(Bytes* self, void* to, std::size_t size) {
        const std::size_t taken = std::min(size, self->size_ - self->at_);
        std::memcpy(to, self->data_ + self->at_, taken);
        self->at_ += taken;
        return taken;
    }
    static std::size_t Size(Bytes* self) { return self->size_; }

    void* const* functions_;
    const std::uint8_t* data_;
    std::size_t size_, at_ = 0;
};

HMODULE Self() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&Self), &self);
    return self;
}

// Whether the object at `at` is one of Direct3D 12's, by whose code its table of functions is.
bool IsDirect3D12(std::uintptr_t at) {
    const std::optional<std::uintptr_t> table = rt::Read<std::uintptr_t>(at);
    if (!table) return false;
    const std::optional<std::uintptr_t> first = rt::Read<std::uintptr_t>(*table);
    HMODULE module = nullptr;
    if (!first || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                      reinterpret_cast<LPCWSTR>(*first), &module))
        return false;
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(module, path, MAX_PATH);
    const wchar_t* const name = std::wcsrchr(path, L'\\');
    return name && _wcsnicmp(name + 1, L"d3d12", 5) == 0;
}

// What the engine draws a HUD into.
constexpr DXGI_FORMAT kHudFormat = DXGI_FORMAT_R11G11B10_FLOAT;

// What is known of a picture that is looked for. 0 is anything.
struct Sought {
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    UINT64 width = 0;
    UINT height = 0;
};

// The Direct3D 12 texture that is so at `at`, or null.
ID3D12Resource* PictureAt(std::uintptr_t at, const Sought& sought) {
    if (!IsDirect3D12(at)) return nullptr;
    ComPtr<ID3D12Resource> r;
    if (FAILED(reinterpret_cast<IUnknown*>(at)->QueryInterface(IID_PPV_ARGS(&r)))) return nullptr;
    const D3D12_RESOURCE_DESC d = r->GetDesc();
    const bool is = d.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && (!sought.format || d.Format == sought.format) && (!sought.width || d.Width == sought.width) &&
                    (!sought.height || d.Height == sought.height);
    return is ? r.Get() : nullptr;
}

// The one that an object of the engine's was made into. It has the engine's texture, that one a holder of what Direct3D
// made, and the holder that: in Resident Evil 7 at 0x50, 0x98 and 0x10 of a render texture. The way is searched for once,
// and is the same for every object of the class.
class PathTo {
public:
    ID3D12Resource* Picture(std::uintptr_t object, const Sought& sought) {
        if (steps_) {
            for (std::size_t i = 0; i < steps_; ++i) {
                const std::optional<std::uintptr_t> next = rt::Read<std::uintptr_t>(object + way_[i]);
                if (!next || *next < kLowest) return nullptr;
                object = *next;
            }
            return PictureAt(object, sought);
        }
        return Search(object, sought, 0);
    }

private:
    static constexpr std::array<std::size_t, 3> kBytes = {0x100, 0x100, 0x40};
    static constexpr std::uintptr_t kLowest = 0x10000;

    ID3D12Resource* Search(std::uintptr_t object, const Sought& sought, std::size_t deep) {
        for (std::size_t i = 8; i < kBytes[deep]; i += 8) {
            const std::optional<std::uintptr_t> at = rt::Read<std::uintptr_t>(object + i);
            if (!at) break;
            if (*at < kLowest || *at % 8) continue;
            way_[deep] = i;
            ID3D12Resource* r = PictureAt(*at, sought);
            if (r) steps_ = deep + 1;
            else if (deep + 1 < kBytes.size()) r = Search(*at, sought, deep + 1);
            if (r) return r;
        }
        return nullptr;
    }

    std::array<std::size_t, 3> way_{};
    std::size_t steps_ = 0;  // 0 while it is not known
};

// The textures the HUD's layers draw into, as they clear them, and how large the game's screen is.
struct HudPictures {
    std::mutex lock;
    std::array<ComPtr<ID3D12Resource>, 2> now;  // over black, over white
    UINT64 width = 0;
    UINT height = 0;
    PathTo path;
    ScreenLevels levels;  // the eyes' as well
    int withNone = 0;  // the clears before any texture was found
};
HudPictures g_huds;
void (*g_clear)(void* list, void* target, const float* colour, bool whole) = nullptr;

// Said once, after enough of the HUD's clears that its texture has had time to be made.
void SayNoHud() {
    constexpr int kClears = 600;
    const std::lock_guard<std::mutex> hold(g_huds.lock);
    if ((g_huds.now[0] && g_huds.now[1]) || g_huds.withNone > kClears || ++g_huds.withNone <= kClears) return;
    log::Line("3d: no target the HUD's layers cleared is one of theirs with a texture of the kind that is known, so the HUD is not seen");
}

void OnClear(void* list, void* target, const float* colour, bool whole) {
    bool white = false;
    if (g_inTwo.load(std::memory_order_acquire) && (t_owner == kHud || t_owner == kHudOnWhite)) {
        const bool onWhite = t_owner == kHudOnWhite;
        void* const output = g_hudOutputs[onWhite].load(std::memory_order_acquire);
        void* const layer = output ? LayerIn(output) : nullptr;
        // The layer may clear other targets in its turn.
        if (layer && Word(reinterpret_cast<std::uintptr_t>(layer) + kHudColour) == reinterpret_cast<std::uintptr_t>(target)) {
            const std::lock_guard<std::mutex> hold(g_huds.lock);
            if (ID3D12Resource* const picture = g_huds.path.Picture(reinterpret_cast<std::uintptr_t>(target), {kHudFormat})) {
                white = onWhite;
                ComPtr<ID3D12Resource>& now = g_huds.now[white];
                if (now.Get() != picture) now = picture;
            }
        }
        if (layer) SayNoHud();
    }
    static constexpr float kWhite[4] = {1, 1, 1, 1};
    g_clear(list, target, white ? kWhite : colour, whole);
}

// The one function that both the camera's getter `method` and a scene layer's update have their matrix from, and that
// `other` has nothing to do with. The getter's own calls come before what those call.
void* Source(const char* method, const char* other, std::uintptr_t update) {
    constexpr int kDeep = 3;
    const auto code = [](const char* name) { return reinterpret_cast<std::uintptr_t>(rt::MethodCode("via.Camera", name, 0, "via.mat4")); };
    const std::vector<std::uintptr_t> updates = code::CallsUnder(update, 2), others = code::CallsUnder(code(other), kDeep);
    for (int deep = 1; deep <= kDeep; ++deep) {
        const std::vector<std::uintptr_t> found = eyes::SharedOnly(code::CallsUnder(code(method), deep), updates, others);
        if (found.size() == 1) return reinterpret_cast<void*>(found[0]);
        if (!found.empty()) break;
    }
    throw std::runtime_error("a scene layer and via.Camera." + std::string(method) + " have no one function in common");
}

const rt::Type& TypeNamed(const char* name) {
    const rt::Type* t = rt::Tdb::Get().FindType(name);
    if (!t) throw std::runtime_error(std::string("the type database has no ") + name);
    return *t;
}

}  // namespace

TwoEyes::TwoEyes(rt::Scene& scene, headset::Headset& headset)
    : scene_(scene), headset_(headset),
      presenter_(stereo::SettingsFile(paths::ForModule(Self())), {/*linear*/ true, false}, &view::PresentOurOwn, stereo::OutputWindow::Chain::Flipped) {
    if (g_eyes) throw std::logic_error("a second TwoEyes");
    g_eyes = this;
    try {
        Find();
        stereo::GameDrawsPointer();  // app.MouseCursorGUI, while Windows' counts as shown in play as well
    } catch (const std::exception& e) {
        Refuse(e.what());
    }
}

void TwoEyes::Find() {
    if (rt::Tdb::Get().Version() != 70) throw std::runtime_error("the engine's render layers are known for type database 70 alone");
    outputType_ = &TypeNamed("via.render.RenderOutput");
    sceneLayer_ = &TypeNamed("via.render.layer.Scene");
    g_layerFloats = std::min(OffCentre::kFloats, rt::Tdb::Get().Size(*sceneLayer_) / sizeof(float));
    overlayLayer_ = &TypeNamed("via.render.layer.Overlay");
    layerType_ = &TypeNamed("via.render.RenderLayer");
    compositeKind_ = static_cast<std::int32_t>(rt::Tdb::Get().EnumConstant(TypeNamed("via.render.RenderOutput.OutputType"), "Composite"));
    mainView_ = reinterpret_cast<Static>(rt::StaticMethodCode("via.SceneManager", "get_MainView", 0));
    const auto level = [](const char* name) { return reinterpret_cast<Level>(rt::StaticMethodCode("via.render.Renderer", name, 0, "System.Single")); };
    gamma_ = level("get_Gamma");
    low_ = level("get_OutputLowerLimit");
    high_ = level("get_OutputUpperLimit");
    viewSize_ = reinterpret_cast<decltype(viewSize_)>(rt::MethodCode("via.SceneView", "get_Size", 0, "via.Size"));
    rt::Tdb::Get().RequireFloats(TypeNamed("via.Size"), {"w", "h"}, 8);
    create_ = reinterpret_cast<Maker>(rt::StaticMethodCode("via.GameObject", "create", 1, "via.GameObject"));
    destroy_ = reinterpret_cast<Maker>(rt::StaticMethodCode("via.GameObject", "destroy", 1));
    valid_ = reinterpret_cast<Asker>(rt::MethodCode("via.GameObject", "get_Valid", 0, "System.Boolean"));
    createComponent_ = reinterpret_cast<Finder>(rt::MethodCode("via.GameObject", "createComponent", 1, "via.Component"));
    getComponent_ = reinterpret_cast<Finder>(rt::MethodCode("via.GameObject", "getComponent", 1, "via.Component"));
    setKind_ = reinterpret_cast<IntTaker>(rt::MethodCode("via.render.RenderOutput", "setOutputType", 1));
    setRegion_ = reinterpret_cast<Taker>(rt::MethodCode("via.render.RenderOutput", "set_Region", 1));
    const code::RenderTextures textures = code::FindRenderTextures();
    textures_ = textures.type;
    loadSlot_ = textures.loadSlot;
}

std::optional<float> TwoEyes::HudAspect() {
    const std::lock_guard<std::mutex> hold(g_huds.lock);
    if (!g_huds.now[0]) return std::nullopt;
    const D3D12_RESOURCE_DESC d = g_huds.now[0]->GetDesc();
    return static_cast<float>(d.Width) / static_cast<float>(d.Height);
}

bool TwoEyes::Refused() {
    const std::lock_guard<std::mutex> hold(lock_);
    return !refused_.empty() || !presenter_.Failure().empty();
}

void TwoEyes::Refuse(const std::string& why) {
    {
        const std::lock_guard<std::mutex> hold(lock_);
        if (!refused_.empty()) return;
        refused_ = why;
    }
    headset_.CannotBe(why);
    feature::Off("stereo", why);
}

bool TwoEyes::Wanted() { return !Refused() && presenter_.Wanted(); }

void TwoEyes::Compose() {
    if (std::exchange(composes_, true)) return;
    view::ComposeD3D12Frames(&Compose12);
}

void TwoEyes::Write(void* at, const void* value, std::size_t size) {
    Kept k{at, {}, size};
    std::memcpy(k.was.data(), at, size);
    kept_.push_back(k);
    std::memcpy(at, value, size);
}

std::vector<void*> TwoEyes::Children(void* layer) const {
    const auto at = reinterpret_cast<std::uintptr_t>(layer);
    const std::optional<std::uintptr_t> list = rt::Read<std::uintptr_t>(at + kChildren);
    const std::optional<std::uint32_t> count = rt::Read<std::uint32_t>(at + kChildCount);
    constexpr std::uint32_t kMost = 256;
    if (!list || !count || *count > kMost) return {};
    std::vector<void*> children(*count);
    if (*count && !rt::SafeRead(*list, children.data(), children.size() * sizeof(void*))) return {};
    std::erase_if(children, [&](void* c) { return !rt::Scene::IsA(c, layerType_); });
    return children;
}

void* TwoEyes::OutputOf(void* ctx, void* object) {
    void* const output = getComponent_(ctx, object, scene_.RuntimeType(ctx, *outputType_));
    return rt::Scene::Is(output, outputType_) ? output : nullptr;
}

void* TwoEyes::LayerOf(void* output) const {
    const auto at = static_cast<std::uint8_t*>(output);
    std::uint32_t count = 0;
    std::uintptr_t list = 0;
    std::memcpy(&count, at + kLayerCount, sizeof count);
    std::memcpy(&list, at + kLayers, sizeof list);
    if (!count || !list) return nullptr;
    const std::optional<void*> first = rt::Read<void*>(list);
    return first && rt::Scene::IsA(*first, layerType_) ? *first : nullptr;
}

void TwoEyes::TakeNew() {
    try {
        for (int owner = 0; owner < kOwners; ++owner)
            if (void* const output = g_lent[owner].load(std::memory_order_acquire))
                if (void* const layer = LayerOf(output)) {
                    // The engine may have made the game's own anew as well.
                    if (owner == 1) left_ = layer;
                    if (IsEye(owner)) g_eyeScenes[owner - 1].store(layer, std::memory_order_release);
                    Wrap(layer, owner);
                }
    } catch (const std::exception& e) {
        Refuse(e.what());
    }
}

void TwoEyes::Wrap(void* layer, int eye) {
    const std::lock_guard<std::mutex> hold(g_tablesLock);
    WrapAll(layer, eye);
}

void TwoEyes::WrapAll(void* layer, int eye) {
    void* const now = *static_cast<void**>(layer);
    const bool off = IsEye(eye) && rt::Scene::IsA(layer, overlayLayer_);
    const Table* const has = TableOf(layer);
    if (!has || has->eye != eye) {
        void* const was = has ? has->was : now;
        auto t = std::ranges::find_if(Tables(), [&](const Table* k) { return k->was == was && k->eye == eye; });
        if (t == Tables().end()) {
            auto* made = new Table;
            made->eye = eye;
            made->off = off;
            made->scene = rt::Scene::IsA(layer, sceneLayer_);
            made->was = was;
            const auto from = reinterpret_cast<std::uintptr_t>(was) - Table::kBefore;
            // The engine's table may end before ours does, and with it what can be read.
            if (!rt::SafeRead(from, made->bytes, sizeof made->bytes) && !rt::SafeRead(from, made->bytes, Table::kBefore + kSlots * sizeof(void*)))
                throw std::runtime_error("a render layer's table of functions does not read");
            void** const f = made->Functions();
            for (int i = 0; i < kSlots; ++i) made->original[i] = reinterpret_cast<LayerFn>(f[i]);
            f[kResizeSlot] = reinterpret_cast<void*>(&OnLayer<kResizeSlot>);
            f[kSetupSlot] = reinterpret_cast<void*>(&OnLayer<kSetupSlot>);
            f[kUpdateSlot] = reinterpret_cast<void*>(&OnLayer<kUpdateSlot>);
            if (off) f[kEnabledSlot] = reinterpret_cast<void*>(&OnEnabled);
            Tables().push_back(made);
            t = std::prev(Tables().end());
        }
        *static_cast<void**>(layer) = (*t)->Functions();
    }
    for (void* child : Children(layer)) WrapAll(child, eye);
}

void TwoEyes::Unwrap(void* layer) {
    const std::lock_guard<std::mutex> hold(g_tablesLock);
    UnwrapAll(layer);
}

void TwoEyes::UnwrapAll(void* layer) {
    if (const Table* t = TableOf(layer)) *static_cast<void**>(layer) = t->was;
    for (void* child : Children(layer)) UnwrapAll(child);
}

void* TwoEyes::MakeTexture() {
    using MakeFn = void** (*)(void* type, void** out, void* place);
    void* made = nullptr;
    (*static_cast<MakeFn**>(textures_))[1](textures_, &made, nullptr);
    if (!made) throw std::runtime_error("the engine made no render texture");
    InterlockedIncrement(reinterpret_cast<volatile LONG*>(static_cast<std::uint8_t*>(made) + kResourceHolders));
    return made;
}

void TwoEyes::Load(void* texture, int width, int height) {
    const auto file = eyes::RenderTexture(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), DXGI_FORMAT_R16G16B16A16_FLOAT);  // the engine writes linear light
    Bytes bytes(file.data(), sizeof file);
    Bytes* stream = &bytes;
    using LoadFn = bool (*)(void* self, Bytes** stream);
    if (!(*static_cast<LoadFn**>(texture))[loadSlot_](texture, &stream)) throw std::runtime_error("the engine refused a render texture for the eyes");
    static_cast<std::uint8_t*>(texture)[kResourceLoaded] = 1;
}

ID3D12Resource* TwoEyes::PictureOf(int eye) const {
    PathTo path;
    return path.Picture(reinterpret_cast<std::uintptr_t>(targets_[eye]), {DXGI_FORMAT_UNKNOWN, static_cast<UINT64>(width_), static_cast<UINT>(height_)});
}

bool TwoEyes::Alive(void* ctx, Extra& extra) {
    if (extra.object && rt::Scene::Live(extra.object) && valid_(ctx, extra.object) && rt::Scene::Is(extra.output, outputType_)) return true;
    extra.object = extra.output = nullptr;
    return false;
}

bool TwoEyes::Make(void* ctx, Extra& extra, bool hudOnly) {
    if (Alive(ctx, extra)) return true;
    void* const name = scene_.NewString(ctx, extra.name);
    if (!name) return false;
    void* const object = create_(ctx, name);
    if (!rt::Scene::Live(object)) return false;
    void* const output = createComponent_(ctx, object, scene_.RuntimeType(ctx, *outputType_));
    if (!rt::Scene::Is(output, outputType_)) {
        destroy_(ctx, object);
        return false;
    }
    extra.object = object;
    extra.output = output;
    if (!placesChecked_) CheckPlaces(ctx, output);
    if (hudOnly) setKind_(ctx, output, compositeKind_);
    return true;
}

void TwoEyes::Destroy(void* ctx, Extra& extra) {
    if (extra.object && rt::Scene::Live(extra.object) && valid_(ctx, extra.object)) destroy_(ctx, extra.object);
    extra.object = extra.output = nullptr;
}

void TwoEyes::CheckPlaces(void* ctx, void* output) {
    alignas(16) const float region[4] = {0.125f, 0.25f, 0.625f, 0.875f};
    setRegion_(ctx, output, const_cast<float*>(region));
    std::uint8_t bytes[kOutputBytes];
    if (!rt::SafeRead(reinterpret_cast<std::uintptr_t>(output), bytes, sizeof bytes)) throw std::runtime_error("a RenderOutput does not read");
    const auto at = [&](const void* value, std::size_t size) { return eyes::OnlyPlace(bytes, {static_cast<const std::uint8_t*>(value), size}); };
    if (at(region, sizeof region) != kRegion || at(&right_.object, sizeof(void*)) != kObject)
        throw std::runtime_error("a RenderOutput keeps its object and region elsewhere than is known");
    placesChecked_ = true;
}

void TwoEyes::HookCamera(void* layer) {
    if (g_view) return;
    const auto update = reinterpret_cast<std::uintptr_t>((*static_cast<void***>(layer))[kUpdateSlot]);
    void* const view = Source("get_ViewMatrix", "get_ProjectionMatrix", update);
    void* const projection = Source("get_ProjectionMatrix", "get_ViewMatrix", update);
    const auto typeOf = reinterpret_cast<const void* (*)(void*)>((*static_cast<void***>(layer))[kTypeSlot]);
    void* const above = reinterpret_cast<void*>(code::FindLayerAbove(typeOf(layer)));
    void* const drawMesh = reinterpret_cast<void*>(code::FindMeshDraw(typeOf(layer)));
    void* const meshTargets = reinterpret_cast<void*>(code::FindMeshTargets(reinterpret_cast<std::uintptr_t>(above)));
    void* const meshLayers = reinterpret_cast<void*>(code::FindMeshLayers());
    void* const layerList = reinterpret_cast<void*>(code::FindLayerList());
    void* const overScene = reinterpret_cast<void*>(code::FindOverScene());
    void* const metering = reinterpret_cast<void*>(code::FindMetering());
    void* const clear = reinterpret_cast<void*>(code::FindClear());
    void* const matrices = reinterpret_cast<void*>(code::FindMatrices(update, reinterpret_cast<std::uintptr_t>(view), reinterpret_cast<std::uintptr_t>(projection)));
    if (MH_CreateHook(matrices, reinterpret_cast<void*>(&OnMatrices), reinterpret_cast<void**>(&g_matrices)) != MH_OK || MH_QueueEnableHook(matrices) != MH_OK ||
        MH_CreateHook(view, reinterpret_cast<void*>(&OnView), reinterpret_cast<void**>(&g_view)) != MH_OK ||
        MH_CreateHook(projection, reinterpret_cast<void*>(&OnProjection), reinterpret_cast<void**>(&g_projection)) != MH_OK ||
        MH_CreateHook(above, reinterpret_cast<void*>(&OnSceneAbove), reinterpret_cast<void**>(&g_sceneAbove)) != MH_OK || MH_QueueEnableHook(above) != MH_OK ||
        MH_CreateHook(drawMesh, reinterpret_cast<void*>(&OnDrawMesh), reinterpret_cast<void**>(&g_drawMesh)) != MH_OK || MH_QueueEnableHook(drawMesh) != MH_OK ||
        MH_CreateHook(meshTargets, reinterpret_cast<void*>(&OnMeshTargets), reinterpret_cast<void**>(&g_meshTargets)) != MH_OK || MH_QueueEnableHook(meshTargets) != MH_OK ||
        MH_CreateHook(meshLayers, reinterpret_cast<void*>(&OnMeshLayers), reinterpret_cast<void**>(&g_meshLayers)) != MH_OK || MH_QueueEnableHook(meshLayers) != MH_OK ||
        MH_CreateHook(layerList, reinterpret_cast<void*>(&OnLayerList), reinterpret_cast<void**>(&g_layerList)) != MH_OK || MH_QueueEnableHook(layerList) != MH_OK ||
        MH_CreateHook(overScene, reinterpret_cast<void*>(&OnOverScene), reinterpret_cast<void**>(&g_overScene)) != MH_OK || MH_QueueEnableHook(overScene) != MH_OK ||
        MH_CreateHook(metering, reinterpret_cast<void*>(&OnMetering), reinterpret_cast<void**>(&g_metering)) != MH_OK || MH_QueueEnableHook(metering) != MH_OK ||
        MH_CreateHook(clear, reinterpret_cast<void*>(&OnClear), reinterpret_cast<void**>(&g_clear)) != MH_OK || MH_QueueEnableHook(clear) != MH_OK ||
        MH_QueueEnableHook(view) != MH_OK || MH_QueueEnableHook(projection) != MH_OK || MH_ApplyQueued() != MH_OK)
        throw std::runtime_error("the functions a scene layer has its camera's view and projection from, or the ones that fill in its matrices, answer the scene above a layer, draw a mesh, choose its layer and make its targets, list the layers, finish the scene under an overlay, measure a picture and clear a target, could not be hooked");
    const auto from = [](void* f) { return static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(f) - rt::Game().base); };
    log::Line("3d: a scene layer has its camera's view from exe+%llx and its projection from exe+%llx, the scene above a layer is answered at exe+%llx, a mesh is drawn at exe+%llx into targets made at exe+%llx and layers chosen at exe+%llx, the layers are listed at exe+%llx, the scene under an overlay is finished at exe+%llx, a picture is measured at exe+%llx, and a target is cleared at exe+%llx", from(view), from(projection), from(above), from(drawMesh), from(meshTargets), from(meshLayers), from(layerList), from(overScene), from(metering), from(clear));
}

void TwoEyes::LetGo() {
    if (!pictures_[0]) return;
    split_.Unwatch();
    split_.WatchAlso(nullptr);
    const std::lock_guard<std::mutex> hold(picturesLock_);
    pictures_ = {};
}

void TwoEyes::Prepare(const Shot& shot, void* layer, int width, int height) {
    Compose();
    if (view::AimMarkerSettled() && !view::AimMarkerDraws()) throw std::runtime_error("the overlay that shows it did not install");
    const std::optional<view::Renderer> renderer = view::OverlayRenderer();
    if (!renderer) return;
    if (*renderer != view::Renderer::D3D12) throw std::runtime_error("the game draws with something other than Direct3D 12");
    HookCamera(layer);
    for (void*& t : targets_)
        if (!t) t = MakeTexture();
    if (width != width_ || height != height_) {
        LetGo();
        width_ = height_ = 0;
        for (void* t : targets_) Load(t, width, height);
        width_ = width;
        height_ = height;
        log::Line("3d: a picture of %d x %d for each eye", width, height);
    }
    if (!pictures_[0]) {
        ID3D12Resource* const left = PictureOf(0);
        ID3D12Resource* const right = PictureOf(1);
        if (!left || !right || left == right) throw std::runtime_error("the Direct3D 12 textures of the render textures for the two eyes were not found");
        {
            const std::lock_guard<std::mutex> hold(picturesLock_);
            pictures_ = {left, right};
        }
        split_.Watch(left);
        split_.WatchAlso(right);
    }
    // In the one frame in which the engine makes the layers of the HUD's outputs they are on the screen, over nothing. So
    // these come last.
    if (split_.Ready() && Make(shot.ctx, right_, false) && LayerOf(right_.output) && Make(shot.ctx, hud_, true)) Make(shot.ctx, hudOnWhite_, true);
}

void TwoEyes::OneScene() {
    g_inTwo.store(false, std::memory_order_release);
    for (std::atomic<void*>& output : g_lent) output.store(nullptr, std::memory_order_release);
    turnsOnly_ = false;
    FreeLeft();
}

void TwoEyes::NameHuds() {
    g_hudOutputs[0].store(hud_.output, std::memory_order_release);
    g_hudOutputs[1].store(hudOnWhite_.output, std::memory_order_release);
}

void TwoEyes::Look(void* ctx) {
    for (Extra* const extra : {&right_, &hud_, &hudOnWhite_}) Alive(ctx, *extra);
    NameHuds();
}

void TwoEyes::FreeLeft() {
    if (left_ && rt::Scene::Live(left_)) Unwrap(left_);
    left_ = nullptr;
}

bool TwoEyes::Draw(const Shot& shot, int width, int height, const std::array<Eye, 2>& eyes, int slot) {
    {
        const ScreenLevels levels{gamma_(shot.ctx), low_(shot.ctx), high_(shot.ctx)};
        const std::lock_guard<std::mutex> hold(g_huds.lock);
        g_huds.levels = levels;
    }
    void* const own = OutputOf(shot.ctx, shot.object);
    void* const left = own ? LayerOf(own) : nullptr;
    std::uintptr_t itsTarget = 0;
    if (own) std::memcpy(&itsTarget, static_cast<std::uint8_t*>(own) + kTarget, sizeof itsTarget);
    // A camera the game draws into a picture of its own is not what the player sees.
    if (!left || !rt::Scene::IsA(left, sceneLayer_) || itsTarget) {
        flatFor_ = "the game's camera has no scene of its own on the screen";
        Flat(shot.ctx);
        return false;
    }
    flatFor_ = "the engine has not made what the right eye and the HUD are drawn with, or its frames are not followed to the screen yet";
    Prepare(shot, left, width, height);
    if (!right_.output) return false;
    void* const other = LayerOf(right_.output);
    const eyes::Lent lent = eyes::LentTo(split_.Ready(), split_.Lost(), other, hud_.output && LayerOf(hud_.output) && hudOnWhite_.output && LayerOf(hudOnWhite_.output));
    auto* const main = static_cast<std::uint8_t*>(own);
    auto* const right = static_cast<std::uint8_t*>(right_.output);
    if (lent.right) Write(right + kObject, &shot.object, sizeof(void*));
    for (const Extra* const hud : {&hud_, &hudOnWhite_}) {
        if (!hud->output) continue;
        eyes::TakeId(static_cast<std::uint8_t*>(hud->output), main);
        if (lent.huds) Write(static_cast<std::uint8_t*>(hud->output) + kObject, &shot.object, sizeof(void*));
    }
    eyes::TakeSettings(right, main);
    const float all[4] = {0, 0, 1, 1};
    Write(right + kRegion, all, sizeof all);
    Write(right + kTarget, &targets_[1], sizeof(void*));
    g_eyeScenes[0].store(left, std::memory_order_release);
    g_eyeScenes[1].store(other, std::memory_order_release);
    NameHuds();
    if (lent.right) {
        if (left_ != left) FreeLeft();
        left_ = left;
        Wrap(left, 1);
    }
    g_lent[1].store(lent.right ? own : nullptr, std::memory_order_release);
    g_lent[2].store(lent.right ? right_.output : nullptr, std::memory_order_release);
    g_lent[kHud].store(lent.huds ? hud_.output : nullptr, std::memory_order_release);
    g_lent[kHudOnWhite].store(lent.huds ? hudOnWhite_.output : nullptr, std::memory_order_release);
    // The stage gives a camera whose output has a target of its own no turn on the screen, and the engine then has no
    // main camera in the next frame. It is left with what a frame on the screen gives it.
    if (lent.right) {
        auto* const turn = static_cast<std::uint8_t*>(shot.camera) + kTurn;
        std::int32_t is;
        std::memcpy(&is, turn, sizeof is);
        if (is > 0) {
            is += kTurnOfAFrame;
            std::memcpy(turn, &is, sizeof is);
            Write(turn, &is, sizeof is);
        }
    }
    g_inTwo.store(lent.drawn, std::memory_order_release);
    if (!lent.drawn) {
        g_frame = {};
        turnsOnly_ = lent.right;
        if (split_.Ready() && ++starting_ == kMostStarting) throw std::runtime_error("the engine did not keep the layers for the right eye and the HUD");
        return false;
    }
    starting_ = 0;
    g_frame.camera = shot.camera;
    for (int i = 0; i < 2; ++i) {
        g_frame.view[i] = eyes[i].fromCamera;
        g_frame.edges[i] = eyes[i].edges;
    }
    Write(main + kRegion, all, sizeof all);
    Write(main + kTarget, &targets_[0], sizeof(void*));
    for (std::atomic<int>& s : g_seen) s.store(0, std::memory_order_relaxed);
    slot_ = slot;
    drawing_ = true;
    return true;
}

bool TwoEyes::Tell(bool drawn) {
    if (drawn) {
        if (waiting_.Over()) log::Line("3d: the game is in 3D again");
        return true;
    }
    // The game's own layer would go on drawing with the left eye's lens.
    if (!std::exchange(turnsOnly_, false)) OneScene();
    const char* const lost = split_.Lost();
    const std::uint64_t now = GetTickCount64();
    if (lost ? waiting_.Tell(now) : waiting_.Frame(now)) log::Line("3d: the game is flat for now: %s", lost ? lost : flatFor_);
    return false;
}

bool TwoEyes::CanStandInside() {
    if (Refused()) return false;
    if (stands_.Frame(!pictures_[0] || split_.Ready(), GetTickCount64())) return true;
    flatFor_ = "its frames are not followed to the headset";
    return Tell(false);
}

bool TwoEyes::Depth(const Shot& shot, double screenM, double scaleX) {
    if (Refused()) return false;
    try {
        Look(shot.ctx);
        alignas(16) float size[4] = {};
        void* const view = mainView_(shot.ctx);
        flatFor_ = "the game has no window to draw in, or a very small one";
        if (!rt::Scene::Live(view)) return Tell(false);
        viewSize_(size, shot.ctx, view);
        const int width = static_cast<int>(size[0]), height = static_cast<int>(size[1]);
        if (width < kLeast || height < kLeast) return Tell(false);
        Compose();
        effects_.Back(shot.ctx);
        ray_tracing::Hold(true, scene_, shot.ctx);
        const std::optional<stereo::Plan> plan = presenter_.Begin(screenM);
        flatFor_ = "the frames before have not reached the screen yet";
        if (!plan) return Tell(false);
        std::array<Eye, 2> eyes;
        eyes[0].fromCamera = eyes::CameraToRight(0);
        eyes[1].fromCamera = eyes::CameraToRight(static_cast<float>(stereo::Separation(plan->depth, scaleX)));
        return Tell(Draw(shot, width, height, eyes, plan->slot));
    } catch (const std::exception& e) {
        Fail(e.what());
        return false;
    }
}

bool TwoEyes::Inside(const Shot& shot) {
    const vr::View* const view = headset_.Now();
    if (!view || Refused()) return false;
    try {
        std::array<Eye, 2> eyes;
        for (std::size_t i = 0; i < 2; ++i) {
            const vr::Fov& f = view->eyes[i].fov;
            eyes[i] = {eyes::CameraToEye(eyes::On({}, view->eyes[i].fromHead, 1)), vr::EdgesOf(f.left, f.right, f.up, f.down)};
        }
        Look(shot.ctx);
        effects_.Off(shot.ctx);
        ray_tracing::Hold(true, scene_, shot.ctx);
        const int slot = headset_.Draw();
        const bool drawn = Tell(Draw(shot, static_cast<int>(view->width), static_cast<int>(view->height), eyes, kDepthSlots + slot));
        if (!drawn) headset_.Drop(slot);
        return drawn;
    } catch (const std::exception& e) {
        Fail(e.what());
        return false;
    }
}

void TwoEyes::Fail(const std::string& why) {
    Drawn();
    OneScene();
    Refuse(why);
}

void TwoEyes::Flat(void* ctx) {
    OneScene();
    for (std::atomic<void*>& hud : g_hudOutputs) hud.store(nullptr, std::memory_order_release);
    Destroy(ctx, right_);
    Destroy(ctx, hud_);
    Destroy(ctx, hudOnWhite_);
    effects_.Back(ctx);
    if (Wanted()) return;
    ray_tracing::Hold(false, scene_, ctx);
    LetGo();
    const std::lock_guard<std::mutex> hold(g_huds.lock);
    g_huds.now = {};
}

void TwoEyes::Drawn() {
    for (auto k = kept_.rbegin(); k != kept_.rend(); ++k) std::memcpy(k->at, k->was.data(), k->size);
    kept_.clear();
    if (!std::exchange(drawing_, false)) return;
    if (g_seen[1].load(std::memory_order_relaxed) && g_seen[2].load(std::memory_order_relaxed)) {
        unseen_ = 0;
        split_.Drew(slot_);
        if (!std::exchange(saidDrawn_, true)) {
            log::Line("3d: a frame was drawn with a scene layer for each eye");
            feature::On("stereo");
        }
    } else if (++unseen_ == kMostUnseen) {
        Refuse("the engine did not draw both eyes' scene layers");
    }
}

void TwoEyes::AimAt(float x, float y, double distance) {
    if (!drawing_ || slot_ >= kDepthSlots) return;
    Bars bars;
    {
        const std::lock_guard<std::mutex> hold(g_huds.lock);
        if (g_huds.width && g_huds.height) bars = BarsFor(static_cast<UINT64>(width_), static_cast<UINT>(height_), g_huds.width, g_huds.height);
    }
    presenter_.AimAt(slot_, x, UnderBars(y, static_cast<UINT>(height_), bars), distance);
}

void TwoEyes::MarkAt(const std::array<vr::Mark, 2>& marks) {
    if (drawing_ && slot_ >= kDepthSlots) headset_.MarkAt(slot_ - kDepthSlots, marks);
}

bool TwoEyes::Compose12(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark) {
    return g_eyes->Present12(device, queue, screen, mark);
}

bool TwoEyes::Present12(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark) {
    static constexpr view::Follow12 kFollow = {[](ID3D12CommandQueue* q, UINT count, ID3D12CommandList* const* lists) { g_eyes->split_.Submitted(q, count, lists); },
                                               [](ID3D12Resource* next, ID3D12CommandQueue* q) { g_eyes->split_.Presented(next, q); }};
    std::optional<stereo::Pictures12> frame;
    // The game thread may change it meanwhile.
    const bool up = headset_.Up();
    // Both hand their pictures to HeadStart by the same name.
    if (up && !headset_.Shows()) {
        presenter12_.Release();
        split_.ShownBy(headset_);
    }
    try {
        frame = split_.Presenting(device, queue, screen);
        const std::optional<D3D12_RESOURCE_STATES> rightState = split_.StateOfAlso();
        std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, 2> pictures;
        {
            const std::lock_guard<std::mutex> hold(picturesLock_);
            pictures = pictures_;
        }
        // One of another size or another making is for a later frame.
        if (frame && rightState && pictures[1] && frame->eyes == pictures[0].Get()) {
            const DXGI_FORMAT shown = screen->GetDesc().Format;
            if (shown != DXGI_FORMAT_R8G8B8A8_UNORM && shown != DXGI_FORMAT_R8G8B8A8_UNORM_SRGB && shown != DXGI_FORMAT_R8G8B8A8_TYPELESS)
                throw std::runtime_error((shown == DXGI_FORMAT_R10G10B10A2_UNORM || shown == DXGI_FORMAT_R16G16B16A16_FLOAT ? "the game's picture is in HDR"
                                                                                                                         : "the game's picture is not an 8 bit one") +
                                         (" (format " + std::to_string(shown) + ")"));
            ScreenLevels levels;
            {
                const std::lock_guard<std::mutex> hold(g_huds.lock);
                levels = g_huds.levels;
            }
            const bool flatScreen = frame->slot < kDepthSlots;
            const auto bars = [&](ID3D12Resource* p) {
                const D3D12_RESOURCE_DESC d = p->GetDesc(), s = screen->GetDesc();
                return flatScreen ? BarsFor(d.Width, d.Height, s.Width, s.Height) : Bars{};
            };
            frame->eyes = pair_.Join(device, frame->drawnOn ? frame->drawnOn : queue, {frame->eyes, frame->eyesState}, {pictures[1].Get(), *rightState}, levels,
                                     bars(pictures[1].Get()));
            frame->eyesState = EyePair12::kState;
            frame->hud = HudNow(device, frame->drawnOn ? frame->drawnOn : queue, screen->GetDesc(), flatScreen);
            frame->hudState = HudCover12::kState;
            frame->hudOnlyHere = frame->hudLinear = true;
        } else {
            frame.reset();
        }
        if (!split_.Watches() && huds_[0]) {
            for (int i = 0; i < 2; ++i) split_.WatchAlso(nullptr, kFirstHud + i);
            huds_ = {};
        }
        view::FollowD3D12(split_.Watches() ? &kFollow : nullptr);
    } catch (const std::exception& e) {
        frame.reset();
        Refuse(e.what());
    }
    if (up) {
        if (frame && frame->slot < kDepthSlots) headset_.ClearEyes(frame->eyes, frame->eyesState, frame->drawnOn);
        else headset_.Show(device, queue, screen, frame, frame ? std::optional(frame->slot - kDepthSlots) : std::nullopt);
        return true;
    }
    if (frame && frame->slot >= kDepthSlots) {
        // Drawn for the headset as VR went down, so the presenter has no plan for it.
        headset_.ClearEyes(frame->eyes, frame->eyesState, frame->drawnOn);
        return true;
    }
    if (headset_.Shows()) {
        split_.ShownBy(presenter12_);
        headset_.Down();
    }
    if (!frame && Refused()) {
        presenter12_.Release();
        return false;
    }
    return presenter12_.Present(device, queue, screen, mark, frame);
}

ID3D12Resource* TwoEyes::HudNow(ID3D12Device* device, ID3D12CommandQueue* queue, const D3D12_RESOURCE_DESC& screen, bool flatScreen) {
    std::array<HudCover12::Picture, 2> pictures;
    ScreenLevels levels;
    bool known = true;
    {
        const std::lock_guard<std::mutex> hold(g_huds.lock);
        levels = g_huds.levels;
        g_huds.width = screen.Width;
        g_huds.height = screen.Height;
        for (int i = 0; i < 2; ++i) {
            if (huds_[i] != g_huds.now[i]) {
                huds_[i] = g_huds.now[i];
                split_.WatchAlso(huds_[i].Get(), kFirstHud + i);
            }
            const std::optional<D3D12_RESOURCE_STATES> state = split_.StateOfAlso(kFirstHud + i);
            known &= state.has_value();
            pictures[i] = {huds_[i].Get(), state.value_or(D3D12_RESOURCE_STATE_COMMON)};
        }
    }
    if (!known || !pictures[0].texture || !pictures[1].texture) return cover_.Nothing(device, queue, static_cast<UINT>(screen.Width), screen.Height);
    const D3D12_RESOURCE_DESC black = pictures[0].texture->GetDesc(), white = pictures[1].texture->GetDesc();
    if (black.Width != white.Width || black.Height != white.Height) return cover_.Nothing(device, queue, static_cast<UINT>(screen.Width), screen.Height);
    return cover_.Take(device, queue, pictures[0], pictures[1], levels, flatScreen ? BarsFor(black.Width, black.Height, screen.Width, screen.Height) : Bars{});
}

#ifdef UHT_DEV_INPUT
void TwoEyes::Say() {
    log::Line("dev: eyes: drawing slot %d, seen %d and %d, target %p of %d x %d, right %p with layer %p, hud %p with layer %p, ready %d, lost %s", slot_,
              g_seen[1].load(), g_seen[2].load(), static_cast<void*>(pictures_[0].Get()), width_, height_, right_.output, right_.output ? LayerOf(right_.output) : nullptr,
              hud_.output, hud_.output ? LayerOf(hud_.output) : nullptr, split_.Ready(), split_.Lost() ? split_.Lost() : "no");
}
#endif

}  // namespace uht::re
