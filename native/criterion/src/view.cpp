// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>
#include <d3d9.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "constant_pose.h"
#include "constant_shadow.h"
#include "ctab.h"
#include "cull.h"
#include "device_methods.h"
#include "gates.h"
#include "pose_applier.h"
#include "projection.h"
#include "render_thread.h"
#ifdef UHT_DEV_INPUT
#include "view_dev.h"
#endif

namespace uht::criterion::view {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;

using device::kMulti;
using device::kSingle;
using device::kThreadings;
using device::Threading;
using render_thread::kNoCameraHandoverMs;
using render_thread::kUnpresentedMs;

// The game's world is in metres.
constexpr double kUnitsPerMetre = 1.0;
// How many projection shapes and registers the log names.
constexpr int kShapesLogged = 8;
// How many handovers of the main view between threads the log names.
constexpr unsigned kHandoversLogged = 4;
#ifdef UHT_DEV_INPUT
// The dev build logs the applied pose and reads the rig's knobs every this many frames.
constexpr unsigned kDevPoseFrames = 120;
constexpr unsigned kDevKnobFrames = 30;
#endif

using ResetFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
using SetConstantsFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, const float*, UINT);
using DrawPrimitiveFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
using DrawIndexedPrimitiveFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
using DrawPrimitiveUPFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
using DrawIndexedPrimitiveUPFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT,
                                                             const void*, UINT);
using CreateVertexShaderFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const DWORD*, IDirect3DVertexShader9**);
using SetVertexShaderFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, IDirect3DVertexShader9*);
using CreatePixelShaderFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const DWORD*, IDirect3DPixelShader9**);
using SetPixelShaderFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, IDirect3DPixelShader9*);

ResetFn g_reset[kThreadings] = {};
PresentFn g_present[kThreadings] = {};
SetConstantsFn g_setConstants[kThreadings] = {};
SetConstantsFn g_setPsConstants[kThreadings] = {};
DrawPrimitiveFn g_drawPrimitive[kThreadings] = {};
DrawIndexedPrimitiveFn g_drawIndexedPrimitive[kThreadings] = {};
DrawPrimitiveUPFn g_drawPrimitiveUP[kThreadings] = {};
DrawIndexedPrimitiveUPFn g_drawIndexedPrimitiveUP[kThreadings] = {};
CreateVertexShaderFn g_createVertexShader[kThreadings] = {};
SetVertexShaderFn g_setVertexShader[kThreadings] = {};
CreatePixelShaderFn g_createPixelShader[kThreadings] = {};
SetPixelShaderFn g_setPixelShader[kThreadings] = {};
// The SetVertexShaderConstantF methods hooked, to check the game's device against.
void* g_setConstantsHooked[kThreadings] = {};
// Set while a call is in a detour, so a method that calls the other passes
// the inner call through and a projection takes the pose once.
thread_local bool t_inSetConstants = false;
// The same for the other hooked methods: a draw, a shader made or bound, or a
// pixel shader upload, inside another hooked call.
thread_local bool t_inHook = false;
// Vertex constant uploads this thread made since its own last Present.
thread_local unsigned t_uploads = 0;

// The shader stages the camera constants are found in.
enum Stage { kVertex, kPixel, kStages };
// vs_3_0 has 256 float4 constants, ps_3_0 224.
constexpr UINT kRegisters[kStages] = {256, 224};
const char* const kStageNames[kStages] = {"vertex", "pixel"};

Stage StageOf(profile::CameraConstant::Shader shader) { return shader == profile::CameraConstant::Shader::kVertex ? kVertex : kPixel; }

// What the log has said of a camera constant, by bit.
constexpr unsigned kLoggedPosed = 1;
constexpr unsigned kLoggedRefused = 2;
constexpr unsigned kLoggedNot4x4 = 4;

// A camera constant a shader takes: its first register and the profile's entry.
struct Use {
    UINT reg;
    const profile::CameraConstant* constant;
};

// One stage's constants as the game set them and as they were sent, with the
// blocks the backend has posed in the device since (constant_shadow.h), the
// camera constants of each of its shaders, and the bound one's.
struct StageState {
    explicit StageState(UINT registers) : shadow(registers) {}
    ConstantShadow shadow;
    std::unordered_map<const void*, std::vector<Use>> shaders;
    const std::vector<Use>* bound = nullptr;
    // The bound shader's camera constant registers before a draw, kept so a
    // draw makes no allocation.
    std::vector<unsigned> takes;
    // Shaders made since the render thread last looked, on any thread: a new
    // shader may take a released one's address, so what is known of that
    // address is read again. `anyMade` lets a bind skip the lock when there are none.
    std::mutex madeLock;
    std::vector<const void*> made;
    std::atomic<bool> anyMade{false};
};

struct State {
    std::unique_ptr<uht::view::PoseApplier> applier;
    // The thread that draws the main view: the only one whose uploads are
    // posed and whose Presents count frames (render_thread.h). The first to
    // present holds it: attached during the splash, the first frame comes
    // from a thread that draws no camera, and the game draws from another.
    // One that has drawn the city keeps it through menus and loads, where two
    // threads may present.
    std::atomic<DWORD> renderThread{0};
    std::atomic<std::uint64_t> renderSince{0};
    std::atomic<bool> renderDrewCamera{false};
    std::atomic<bool> loggedKept{false};
    std::atomic<unsigned> handovers{0};
    std::atomic<bool> loggedOtherThread{false};
    std::atomic<bool> loggedOtherPresent{false};
    unsigned frame = 0;
    std::atomic<std::uint64_t> presentedAt{0};
    // The pose is computed once a frame and every main view upload of the
    // frame takes it.
    unsigned computedFrame = ~0u;
    bool posed = false;
    Vec3 location;
    Rot rotation;
    bool loggedPose = false;
    bool loggedPacked = false;
    bool loggedUnpresented = false;
    // The city's main packed camera, voted on frame by frame.
    projection::MainCamera camera;
    bool hadCamera = false;
    // Each projection shape logged: its two scales and the register it went to.
    float shapes[kShapesLogged][3] = {};
    int shapeCount = 0;
    // The profile's [[camera_constant]]s and what is known of each stage.
    std::vector<profile::CameraConstant> cameraConstants;
    StageState stages[kStages] = {StageState(kRegisters[kVertex]), StageState(kRegisters[kPixel])};
    // Per camera constant, by its place in cameraConstants: the kLogged bits.
    std::vector<unsigned> loggedConstants;
    // Resets of the device not yet taken in by the render thread.
    std::atomic<bool> reset{false};
    // This frame's head pose on the city's camera (row-vector, view to the
    // drawn view).
    float h[projection::kFloats] = {};
    // This frame's scales, from its first main view block whose scales can
    // be read: the game widens its view as the car gathers speed, so the
    // camera voted on last frame has scales a little off this frame's.
    bool frameScalesSet = false;
    double frameSx = 0, frameSy = 0;
#ifdef UHT_DEV_INPUT
    view_dev::Knobs knobs;
#endif
};

State* g = nullptr;

// This frame's scales, or the voted camera's before a block of this frame gave them.
double FrameSx() { return g->frameScalesSet ? g->frameSx : g->camera.Sx(); }
double FrameSy() { return g->frameScalesSet ? g->frameSy : g->camera.Sy(); }

bool OnRenderThread() { return GetCurrentThreadId() == g->renderThread.load(std::memory_order_relaxed); }

const char* MapsName(profile::CameraConstant::Maps maps) {
    switch (maps) {
        case profile::CameraConstant::Maps::kIntoClip: return "into clip";
        case profile::CameraConstant::Maps::kFromClip: return "out of its clip";
        case profile::CameraConstant::Maps::kFromMainClip: return "out of the main view's clip";
    }
    return "?";
}

// A projection's shape, named in the log with its matrix the first time it is
// seen: the square one stays clean, every other one takes the pose.
void NoteShape(const float* p, UINT reg) {
    for (int i = 0; i < g->shapeCount; ++i)
        if (g->shapes[i][0] == p[0] && g->shapes[i][1] == p[5] && g->shapes[i][2] == static_cast<float>(reg)) return;
    if (g->shapeCount == kShapesLogged) return;
    g->shapes[g->shapeCount][0] = p[0];
    g->shapes[g->shapeCount][1] = p[5];
    g->shapes[g->shapeCount][2] = static_cast<float>(reg);
    ++g->shapeCount;
    log::Line("view: a perspective to c%u, scale %.3f by %.3f (%.1f degrees wide), %s; rows [%g %g %g %g] [%g %g %g %g] [%g %g %g %g] "
              "[%g %g %g %g]",
              reg, p[0], p[5], projection::FovXDeg(p), projection::IsSquare(p) ? "square, so it stays clean" : "takes the pose", p[0], p[1],
              p[2], p[3], p[4], p[5], p[6], p[7], p[8], p[9], p[10], p[11], p[12], p[13], p[14], p[15]);
}

// Whether this frame's pose is on; computed once a frame at the view's FOV.
// What holds it off is the profile's [gates], read from the game's own state.
bool PoseOn(double fovDeg) {
    if (g->frame == g->computedFrame) return g->posed;
    g->computedFrame = g->frame;
    // With no Present for a while the pose would stay as it was, so it is held off.
    if (GetTickCount64() - g->presentedAt > kUnpresentedMs) {
        if (!g->loggedUnpresented) {
            g->loggedUnpresented = true;
            log::Line("view: a camera upload came %llu ms or more after the last Present: the pose is held off until one comes",
                      static_cast<unsigned long long>(kUnpresentedMs));
        }
        g->posed = false;
        return false;
    }
    Vec3 location{};
    Rot rotation{};
    g->applier->Compute(1, location, rotation, fovDeg, gates::HeldBy, uht::view::LeanQuery{});
    pose::HeadPose head;
    g->posed = g->applier->Last(head);
    g->location = g->posed ? location : Vec3{};
    g->rotation = g->posed ? rotation : Rot{};
    projection::PackedHead(g->location, g->rotation, kUnitsPerMetre, g->h);
#ifdef UHT_DEV_INPUT
    // The rig reads the pose as applied (after the lean limits and zoom) from here.
    if (g->posed && g->frame % kDevPoseFrames == 0)
        log::Line("view: dev pose lean %.1f %.1f %.1f cm, turn yaw %.1f pitch %.1f roll %.1f, %.1f degrees wide", location.x, location.y,
                  location.z, rotation.yaw, rotation.pitch, rotation.roll, fovDeg);
#endif
    return g->posed;
}

// A packed per-object transform, posed into `out` when the main camera draws it.
bool PosePackedBlock(const float* data, UINT reg, float* out) {
    double sx = 0, sy = 0;
    const bool readable = projection::PackedScales(data, sx, sy);
    if (readable) g->camera.Tally(data, sx, sy);
    if (!g->camera.Draws(data, readable, sx, sy)) return false;
    if (readable && !g->frameScalesSet) {
        g->frameScalesSet = true;
        g->frameSx = sx;
        g->frameSy = sy;
    }
    const double usx = FrameSx(), usy = FrameSy();
    if (!PoseOn(projection::FovXDegFromScale(usx))) return false;
    if (!g->loggedPacked) {
        g->loggedPacked = true;
        log::Line("view: posing the main view's packed transforms (first to c%u, %.1f degrees wide)", reg,
                  projection::FovXDegFromScale(g->camera.Sx()));
    }
    projection::PosePacked(g->h, data, usx, usy, out);
    return true;
}

// A perspective projection, posed into `out` unless it is the square cubemap one.
bool PoseProjectionBlock(const float* data, UINT reg, float* out) {
    NoteShape(data, reg);
    if (projection::IsSquare(data)) return false;
    if (!PoseOn(projection::FovXDeg(data))) return false;
    if (!g->loggedPose) {
        g->loggedPose = true;
        log::Line("view: posing the main view's projection to c%u (%.1f degrees wide)", reg, projection::FovXDeg(data));
    }
    float h[projection::kFloats];
    projection::Head(g->location, g->rotation, kUnitsPerMetre, data, h);
    projection::Mul(h, data, out);
    return true;
}

// One four-register block of an upload: posed into `out` when it is the main
// view's projection or one of its packed transforms. False leaves it as it came.
bool PoseBlock(const float* data, UINT reg, float* out) {
#ifdef UHT_DEV_INPUT
    view_dev::NoteUpload(data, reg, g->frame);
#endif
    if (projection::IsPacked(data)) return PosePackedBlock(data, reg, out);
    if (!projection::IsPerspective(data)) return false;
    return PoseProjectionBlock(data, reg, out);
}

unsigned& Logged(const profile::CameraConstant& cc) {
    return g->loggedConstants[static_cast<std::size_t>(&cc - g->cameraConstants.data())];
}

// The camera constants the shader `code` names, from its constant table.
std::vector<Use> UsesOf(Stage stage, const void* code, std::size_t bytes) {
    std::vector<Use> uses;
    for (const ctab::Constant& c : ctab::Read(code, bytes)) {
        if (c.set != ctab::kFloat4) continue;
        for (const profile::CameraConstant& cc : g->cameraConstants) {
            if (cc.name != c.name || StageOf(cc.shader) != stage) continue;
            if (c.count < 4 || c.reg + 4u > kRegisters[stage]) {
                if (!(Logged(cc) & kLoggedNot4x4)) {
                    Logged(cc) |= kLoggedNot4x4;
                    log::Line("view: a %s shader names %s at c%u with %u registers, not a 4x4: it is left as it is", kStageNames[stage],
                              c.name.c_str(), static_cast<unsigned>(c.reg), static_cast<unsigned>(c.count));
                }
                continue;
            }
            uses.push_back({c.reg, &cc});
        }
    }
    return uses;
}

// The camera constants of a shader object, read from its code the first time
// it is bound after it was made.
template <class Shader>
const std::vector<Use>* ShaderUses(Stage stage, Shader* shader) {
    StageState& st = g->stages[stage];
    if (st.anyMade.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lock(st.madeLock);
        for (const void* made : st.made) {
            const auto it = st.shaders.find(made);
            if (it == st.shaders.end()) continue;
            if (st.bound == &it->second) st.bound = nullptr;
            st.shaders.erase(it);
        }
        st.made.clear();
        st.anyMade.store(false, std::memory_order_relaxed);
    }
    if (!shader) return nullptr;
    if (const auto it = st.shaders.find(shader); it != st.shaders.end()) return it->second.empty() ? nullptr : &it->second;
    UINT bytes = 0;
    std::vector<Use> uses;
    if (SUCCEEDED(shader->GetFunction(nullptr, &bytes)) && bytes > 0) {
        std::vector<unsigned char> code(bytes);
        if (SUCCEEDED(shader->GetFunction(code.data(), &bytes))) uses = UsesOf(stage, code.data(), bytes);
    }
    auto& slot = st.shaders[shader];
    slot = std::move(uses);
    return slot.empty() ? nullptr : &slot;
}

// The posed value of camera constant `use` of `stage` for this frame, into
// `out`; false when it goes as the game set it.
bool PosedConstant(Stage stage, const Use& use, float out[projection::kFloats]) {
    const StageState& st = g->stages[stage];
    if (!st.shadow.Known(use.reg)) return false;
    if (!g->camera.Valid()) return false;
    if (!PoseOn(projection::FovXDegFromScale(g->camera.Sx()))) return false;
    const profile::CameraConstant& cc = *use.constant;
    const constant_pose::MainView main{g->camera.Sx(), g->camera.Sy(), g->camera.A(), g->camera.B(), g->frameScalesSet, g->frameSx, g->frameSy};
    double m[projection::kFloats];
    const constant_pose::Result result = constant_pose::Pose(st.shadow.Raw(use.reg), cc, g->h, main, m);
    unsigned& logged = Logged(cc);
    if (result == constant_pose::Result::kNotCamera || result == constant_pose::Result::kOtherCamera) {
        if (!(logged & kLoggedRefused)) {
            logged |= kLoggedRefused;
            log::Line("view: %s (%s c%u) is %s, so it stays as it is: [%g %g %g %g] [%g %g %g %g] [%g %g %g %g] [%g %g %g %g]", cc.name.c_str(),
                      kStageNames[stage], use.reg,
                      result == constant_pose::Result::kOtherCamera ? "another camera's (its scales are not the main view's)"
                                                                    : "not a perspective camera's",
                      m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8], m[9], m[10], m[11], m[12], m[13], m[14], m[15]);
        }
        return false;
    }
    if (result != constant_pose::Result::kPosed) return false;
    if (!(logged & kLoggedPosed)) {
        logged |= kLoggedPosed;
        log::Line("view: posing %s (%s c%u, %s) with the main view", cc.name.c_str(), kStageNames[stage], use.reg, MapsName(cc.maps));
    }
    projection::FromRows(m, cc.layout, out);
    return true;
}

// After a Reset of the device, on the render thread: the constants it holds
// are its defaults, nothing the game or the backend set, and no shader is
// bound. A Reset on another thread is taken in at the render thread's next call.
void Settle() {
    if (!g->reset.exchange(false)) return;
    for (StageState& st : g->stages) {
        st.shadow.Forget();
        st.bound = nullptr;
    }
}

// Before a draw on the render thread: each camera constant the bound shaders
// take holds this frame's posed value, and every block posed for an earlier
// shader that this one does not take as a camera is put back as the game set it.
template <Threading T>
void BeforeDraw(IDirect3DDevice9* device) {
    if (!OnRenderThread()) return;
    Settle();
    for (int s = 0; s < kStages; ++s) {
        const Stage stage = static_cast<Stage>(s);
        StageState& st = g->stages[s];
        if (!st.bound && st.shadow.HeldCount() == 0) continue;
        const SetConstantsFn upload = stage == kVertex ? g_setConstants[T] : g_setPsConstants[T];
        st.takes.clear();
        if (st.bound)
            for (const Use& u : *st.bound) st.takes.push_back(u.reg);
        st.shadow.BeforeDraw(
            st.takes, g->frame,
            [&](unsigned reg, float* posed) {
                for (const Use& u : *st.bound)
                    if (u.reg == reg) return PosedConstant(stage, u, posed);
                return false;
            },
            [&](unsigned reg, const float* block) { upload(device, reg, block, 4); });
    }
}

// The constants as they go to the device: each block of four registers that
// is the main view's projection or packed transform with the head pose
// applied, everything else as it came.
HRESULT Posed(SetConstantsFn original, IDirect3DDevice9* device, UINT reg, const float* data, UINT count) {
    if (data == nullptr) return original(device, reg, data, count);
    ++t_uploads;
    // Only the thread that presents draws the main view; an upload from
    // another (a loader's, say) goes as it came.
    const DWORD self = GetCurrentThreadId();
    const DWORD render = g->renderThread.load(std::memory_order_relaxed);
    if (render == 0) return original(device, reg, data, count);
    if (self != render) {
        if (!g->loggedOtherThread.exchange(true))
            log::Line("view: thread %lu uploads vertex constants (to c%u) and is not the one the main view is drawn on; only thread %lu's "
                      "take the pose",
                      self, reg, render);
        return original(device, reg, data, count);
    }
    Settle();
    ConstantShadow& shadow = g->stages[kVertex].shadow;
    if (count < 4) {
        shadow.Record(reg, data, data, count);
        return original(device, reg, data, count);
    }
    // Room for every vs_3_0 register, so only an upload past them goes to the heap; kept per thread
    // rather than on the stack, where 4 KB would add a stack probe to every upload.
    static thread_local float t_sent[kRegisters[kVertex] * 4];
    std::unique_ptr<float[]> heap;
    float* out = nullptr;
    for (UINT block = 0; block + 4 <= count; block += 4) {
        const float* in = data + block * 4;
        if (!projection::IsPacked(in) && !projection::IsPerspective(in)) continue;
        float posed[projection::kFloats];
        if (!PoseBlock(in, reg + block, posed)) continue;
        if (!out) {
            out = t_sent;
            if (count * 4 > std::size(t_sent)) {
                heap = std::make_unique<float[]>(count * 4);
                out = heap.get();
            }
            std::memcpy(out, data, count * 4 * sizeof(float));
        }
        std::memcpy(out + block * 4, posed, sizeof posed);
    }
    const float* const sent = out ? out : data;
    shadow.Record(reg, data, sent, count);
    return original(device, reg, sent, count);
}

template <Threading T>
HRESULT STDMETHODCALLTYPE SetConstants(IDirect3DDevice9* device, UINT reg, const float* data, UINT count) {
    if (t_inSetConstants || t_inHook) return g_setConstants[T](device, reg, data, count);
    t_inSetConstants = true;
    const HRESULT hr = Posed(g_setConstants[T], device, reg, data, count);
    t_inSetConstants = false;
    return hr;
}

// The device that presents is the game's: its constants must go through a
// hooked method, or no camera upload is ever seen. As the log names it.
const char* HookedText(IDirect3DDevice9* device) {
    void* const own = (*reinterpret_cast<void***>(device))[device::kSetVertexShaderConstantF];
    return own == g_setConstantsHooked[kSingle] || own == g_setConstantsHooked[kMulti] ? "hooked"
                                                                                       : "NOT one the backend hooked, so no pose can be applied";
}

// The thread that draws the main view once `self` presents, having uploaded
// `uploads` vertex constants since its own last Present (render_thread.h).
DWORD TakeRenderThread(IDirect3DDevice9* device, DWORD self, unsigned uploads) {
    DWORD render = 0;
    if (g->renderThread.compare_exchange_strong(render, self)) {
        g->renderSince.store(GetTickCount64());
        log::Line("view: the game's first frame is presented (thread %lu); its device's SetVertexShaderConstantF is %s", self,
                  HookedText(device));
        return self;
    }
    if (render == self || uploads == 0) return render;
    const std::uint64_t now = GetTickCount64();
    const render_thread::Handover why = render_thread::Decide(now, g->presentedAt.load(), g->renderSince.load(), g->renderDrewCamera.load());
    if (why != render_thread::Handover::kKeep && g->renderThread.compare_exchange_strong(render, self)) {
        // Everything the backend tracked of the bound shaders and their
        // constants was the other thread's, perhaps on another device.
        g->reset.store(true);
        g->renderDrewCamera.store(false);
        g->renderSince.store(now);
        if (g->handovers.fetch_add(1) < kHandoversLogged)
            log::Line("view: thread %lu presents and uploaded vertex constants, and thread %lu %s: the main view is thread %lu's now; "
                      "its device's SetVertexShaderConstantF is %s",
                      self, render,
                      why == render_thread::Handover::kQuiet ? "has stopped presenting" : "has drawn no city camera since it took the main view",
                      self, HookedText(device));
        return self;
    }
    if (!g->loggedKept.exchange(true))
        log::Line("view: thread %lu presents and uploaded vertex constants, but thread %lu presents and has drawn the city's camera, or took "
                  "the main view under %llu ms ago, so it keeps it",
                  self, render, static_cast<unsigned long long>(kNoCameraHandoverMs));
    return render;
}

// The end of a frame the main view's thread presented.
void EndFrame() {
    // The camera the city's uploads voted for is the next frame's.
    g->camera.EndFrame();
    if (g->camera.Valid() != g->hadCamera) {
        g->hadCamera = g->camera.Valid();
        if (g->hadCamera)
            log::Line("view: the city's main camera is drawn with scales %.3f by %.3f (%.1f degrees wide)", g->camera.Sx(), g->camera.Sy(),
                      projection::FovXDegFromScale(g->camera.Sx()));
        else
            log::Line("view: no packed camera this frame (a menu or a load)");
    }
    // The game thread culls its next frames with this frame's drawn view.
    cull::Publish(g->computedFrame == g->frame && g->posed && g->camera.Valid(), g->h, g->camera.A(), g->camera.B());
#ifdef UHT_DEV_INPUT
    if (g->frame % kDevKnobFrames == 0) g->knobs.ReadIfChanged();
#endif
    g->frameScalesSet = false;
    if (g->camera.Valid()) g->renderDrewCamera.store(true);
    g->presentedAt = GetTickCount64();
    ++g->frame;
}

template <Threading T>
HRESULT STDMETHODCALLTYPE Present(IDirect3DDevice9* device, const RECT* from, const RECT* to, HWND window, const RGNDATA* dirty) {
    const DWORD self = GetCurrentThreadId();
    const unsigned uploads = std::exchange(t_uploads, 0u);
    const DWORD render = TakeRenderThread(device, self, uploads);
    if (self == render) EndFrame();
    else if (!g->loggedOtherPresent.exchange(true))
        log::Line("view: thread %lu presents too; only thread %lu's frames are counted and posed", self, render);
    return g_present[T](device, from, to, window, dirty);
}

// The other hooked methods. Each passes a call made inside another hooked
// call straight through, so d3d9's own calls between its methods (and the
// backend's uploads) are not taken for the game's.
struct Inside {
    Inside() { t_inHook = true; }
    ~Inside() { t_inHook = false; }
    Inside(const Inside&) = delete;
    Inside& operator=(const Inside&) = delete;
};

// A shader was made, on whichever thread: the render thread reads its
// constant table again when it is next bound.
void Made(Stage stage, const void* shader) {
    StageState& st = g->stages[stage];
    std::lock_guard<std::mutex> lock(st.madeLock);
    st.made.push_back(shader);
    st.anyMade.store(true, std::memory_order_release);
}

template <Threading T>
HRESULT STDMETHODCALLTYPE Reset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* parameters) {
    if (t_inHook) return g_reset[T](device, parameters);
    Inside inside;
    const HRESULT hr = g_reset[T](device, parameters);
    g->reset.store(true);
    if (OnRenderThread()) Settle();
    return hr;
}

template <Threading T>
HRESULT STDMETHODCALLTYPE SetPsConstants(IDirect3DDevice9* device, UINT reg, const float* data, UINT count) {
    if (t_inHook || data == nullptr || !OnRenderThread()) return g_setPsConstants[T](device, reg, data, count);
    Inside inside;
    Settle();
    g->stages[kPixel].shadow.Record(reg, data, data, count);
    return g_setPsConstants[T](device, reg, data, count);
}

template <Threading T>
HRESULT STDMETHODCALLTYPE CreateVertexShader(IDirect3DDevice9* device, const DWORD* code, IDirect3DVertexShader9** shader) {
    if (t_inHook) return g_createVertexShader[T](device, code, shader);
    Inside inside;
    const HRESULT hr = g_createVertexShader[T](device, code, shader);
    if (SUCCEEDED(hr) && shader && *shader) Made(kVertex, *shader);
    return hr;
}

template <Threading T>
HRESULT STDMETHODCALLTYPE CreatePixelShader(IDirect3DDevice9* device, const DWORD* code, IDirect3DPixelShader9** shader) {
    if (t_inHook) return g_createPixelShader[T](device, code, shader);
    Inside inside;
    const HRESULT hr = g_createPixelShader[T](device, code, shader);
    if (SUCCEEDED(hr) && shader && *shader) Made(kPixel, *shader);
    return hr;
}

template <Threading T>
HRESULT STDMETHODCALLTYPE SetVertexShader(IDirect3DDevice9* device, IDirect3DVertexShader9* shader) {
    if (t_inHook || !OnRenderThread()) return g_setVertexShader[T](device, shader);
    Inside inside;
    Settle();
    g->stages[kVertex].bound = ShaderUses(kVertex, shader);
    return g_setVertexShader[T](device, shader);
}

template <Threading T>
HRESULT STDMETHODCALLTYPE SetPixelShader(IDirect3DDevice9* device, IDirect3DPixelShader9* shader) {
    if (t_inHook || !OnRenderThread()) return g_setPixelShader[T](device, shader);
    Inside inside;
    Settle();
    g->stages[kPixel].bound = ShaderUses(kPixel, shader);
    return g_setPixelShader[T](device, shader);
}

template <Threading T>
HRESULT STDMETHODCALLTYPE DrawPrimitive(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, UINT start, UINT count) {
    if (t_inHook) return g_drawPrimitive[T](device, type, start, count);
    Inside inside;
    BeforeDraw<T>(device);
    return g_drawPrimitive[T](device, type, start, count);
}

template <Threading T>
HRESULT STDMETHODCALLTYPE DrawIndexedPrimitive(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, INT base, UINT minIndex, UINT vertices,
                                               UINT start, UINT count) {
    if (t_inHook) return g_drawIndexedPrimitive[T](device, type, base, minIndex, vertices, start, count);
    Inside inside;
    BeforeDraw<T>(device);
    return g_drawIndexedPrimitive[T](device, type, base, minIndex, vertices, start, count);
}

template <Threading T>
HRESULT STDMETHODCALLTYPE DrawPrimitiveUP(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, UINT count, const void* data, UINT stride) {
    if (t_inHook) return g_drawPrimitiveUP[T](device, type, count, data, stride);
    Inside inside;
    BeforeDraw<T>(device);
    return g_drawPrimitiveUP[T](device, type, count, data, stride);
}

template <Threading T>
HRESULT STDMETHODCALLTYPE DrawIndexedPrimitiveUP(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, UINT minIndex, UINT vertices, UINT count,
                                                 const void* indices, D3DFORMAT format, const void* data, UINT stride) {
    if (t_inHook) return g_drawIndexedPrimitiveUP[T](device, type, minIndex, vertices, count, indices, format, data, stride);
    Inside inside;
    BeforeDraw<T>(device);
    return g_drawIndexedPrimitiveUP[T](device, type, minIndex, vertices, count, indices, format, data, stride);
}

void MakeState(uht::view::Trackers& trackers, const profile::Profile& profile) {
    g = new State();
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetHorizonLean(profile.position.horizon);
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->cameraConstants = profile.cameraConstants;
    g->loggedConstants.assign(g->cameraConstants.size(), 0u);
    for (const profile::CameraConstant& c : g->cameraConstants)
        log::Line("view: the %s shaders' %s takes the head pose (%s, %s)", kStageNames[StageOf(c.shader)], c.name.c_str(),
                  c.layout == projection::Layout::kRows ? "rows" : "columns", MapsName(c.maps));
}

// Present and SetVertexShaderConstantF: the main view's projections and packed transforms.
void HookUploads(const device::Methods& m) {
    using device::HookBoth;
    HookBoth(m.Of(device::kPresent), &Present<kSingle>, &Present<kMulti>, g_present, "IDirect3DDevice9::Present");
    HookBoth(m.Of(device::kSetVertexShaderConstantF), &SetConstants<kSingle>, &SetConstants<kMulti>, g_setConstants,
             "IDirect3DDevice9::SetVertexShaderConstantF");
}

// The shaders, the pixel constants and the draws: what the [[camera_constant]]s need.
void HookCameraConstants(const device::Methods& m) {
    using device::HookBoth;
    HookBoth(m.Of(device::kReset), &Reset<kSingle>, &Reset<kMulti>, g_reset, "IDirect3DDevice9::Reset");
    HookBoth(m.Of(device::kSetPixelShaderConstantF), &SetPsConstants<kSingle>, &SetPsConstants<kMulti>, g_setPsConstants,
             "IDirect3DDevice9::SetPixelShaderConstantF");
    HookBoth(m.Of(device::kCreateVertexShader), &CreateVertexShader<kSingle>, &CreateVertexShader<kMulti>, g_createVertexShader,
             "IDirect3DDevice9::CreateVertexShader");
    HookBoth(m.Of(device::kSetVertexShader), &SetVertexShader<kSingle>, &SetVertexShader<kMulti>, g_setVertexShader,
             "IDirect3DDevice9::SetVertexShader");
    HookBoth(m.Of(device::kCreatePixelShader), &CreatePixelShader<kSingle>, &CreatePixelShader<kMulti>, g_createPixelShader,
             "IDirect3DDevice9::CreatePixelShader");
    HookBoth(m.Of(device::kSetPixelShader), &SetPixelShader<kSingle>, &SetPixelShader<kMulti>, g_setPixelShader,
             "IDirect3DDevice9::SetPixelShader");
    HookBoth(m.Of(device::kDrawPrimitive), &DrawPrimitive<kSingle>, &DrawPrimitive<kMulti>, g_drawPrimitive, "IDirect3DDevice9::DrawPrimitive");
    HookBoth(m.Of(device::kDrawIndexedPrimitive), &DrawIndexedPrimitive<kSingle>, &DrawIndexedPrimitive<kMulti>, g_drawIndexedPrimitive,
             "IDirect3DDevice9::DrawIndexedPrimitive");
    HookBoth(m.Of(device::kDrawPrimitiveUP), &DrawPrimitiveUP<kSingle>, &DrawPrimitiveUP<kMulti>, g_drawPrimitiveUP,
             "IDirect3DDevice9::DrawPrimitiveUP");
    HookBoth(m.Of(device::kDrawIndexedPrimitiveUP), &DrawIndexedPrimitiveUP<kSingle>, &DrawIndexedPrimitiveUP<kMulti>,
             g_drawIndexedPrimitiveUP, "IDirect3DDevice9::DrawIndexedPrimitiveUP");
}

}  // namespace

void Install(uht::view::Trackers& trackers, const profile::Profile& profile) {
    MakeState(trackers, profile);
    const device::Methods m = device::Probe();
    for (int t = 0; t < kThreadings; ++t) g_setConstantsHooked[t] = m.Of(device::kSetVertexShaderConstantF)[t];
    hooks::InitializeHooksOrThrow();
    HookUploads(m);
    // Only a profile that names camera constants needs the shaders and the draws.
    if (!g->cameraConstants.empty()) HookCameraConstants(m);
}

}  // namespace uht::criterion::view
