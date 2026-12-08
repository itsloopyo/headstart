// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "game.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace uht::red2::game {
namespace {

std::uintptr_t g_base = 0;

using NativeFn = void(__fastcall*)(void* object, void* edx, void* frame, void* result);
using CreateFn = void(__stdcall*)(std::uint32_t* out, const wchar_t* text);
using GetFn = void*(__fastcall*)(void* self, void* edx);
using BoneByNameFn = int(__fastcall*)(void* skeleton, void* edx, const wchar_t* name);
using BoneMatrixFn = const float*(__fastcall*)(void* skeleton, void* edx, float* out, int index);

// A script stack frame as far as a native without parameters reads it: the
// code pointer (found::Native::frameCode), which the native steps past the
// parameters there are none of.
struct Frame {
    std::uint8_t bytes[found::kScriptFrameBytes] = {};
    std::uint8_t code[16] = {};
};

// The setter's and the trace's own conventions, called through a block of
// their arguments.
struct SetterCall {
    std::uintptr_t fn;      // +0
    void* camera;           // +4
    const float* position;  // +8
    const float* rotation;  // +12
    float fov;              // +16
    float aspect;           // +20
    float nearPlane;        // +24
    float farPlane;         // +28
    float extra;            // +32
};

// eax = position, ecx = rotation, xmm0 = FOV; on the stack the camera, the
// aspect, the near and far planes and the extra value, which it pops.
__declspec(naked) void __stdcall CallSetter(const SetterCall*) {
    __asm {
        push esi
        mov esi, [esp + 8]
        push dword ptr [esi + 32]
        push dword ptr [esi + 28]
        push dword ptr [esi + 24]
        push dword ptr [esi + 20]
        push dword ptr [esi + 4]
        movss xmm0, dword ptr [esi + 16]
        mov eax, [esi + 8]
        mov ecx, [esi + 12]
        call dword ptr [esi]
        pop esi
        ret 4
    }
}

struct TraceCall {
    std::uintptr_t fn;  // +0
    void* physics;      // +4
    const float* a;     // +8, 16-byte aligned
    const float* b;     // +12, 16-byte aligned
    void* result;       // +16
    std::uint32_t layer;  // +20
};

// On the stack the physics world, the first point and the layer, which it
// pops; edi = the second point, esi = the result; al = 1 on a hit.
__declspec(naked) int __stdcall CallTrace(const TraceCall*) {
    __asm {
        push ebx
        push esi
        push edi
        mov ebx, [esp + 16]
        push dword ptr [ebx + 20]
        push dword ptr [ebx + 8]
        push dword ptr [ebx + 4]
        mov edi, [ebx + 12]
        mov esi, [ebx + 16]
        call dword ptr [ebx]
        movzx eax, al
        pop edi
        pop esi
        pop ebx
        ret 4
    }
}

// What StaticTrace hands the trace, set up as the native sets it
// (found::Trace::initial).
struct alignas(16) TraceResult {
    std::uint8_t bytes[found::kTraceResultBytes] = {};
};

struct LookAtCall {
    std::uintptr_t construct;      // +0
    std::uintptr_t handOn;         // +4
    std::uintptr_t destroyMember;  // +8
    std::uintptr_t vtable;         // +12
    void* request;                 // +16
    void* actor;                   // +20
    float target[4];               // +24
    float seconds;                 // +40
    std::uint32_t source;          // +44
    std::uint32_t delayAt;         // +48
    std::uint32_t targetAt;        // +52
    std::uint32_t durationAt;      // +56
    std::uint32_t memberAt;        // +60
};

// As CActor.EnableStaticLookAt: the base constructor (esi = request, eax =
// source, the target type 0 it pops), the point and the duration, the static
// request's vtable, the hand-on (esi = request, the actor, popped; al =
// taken), then the request's member let go (eax). The delay the constructor
// rolls is cleared: a request with one goes on the controller's pending list
// and turns the head only once it runs out.
__declspec(naked) int __stdcall CallLookAt(const LookAtCall*) {
    __asm {
        push ebx
        push esi
        push edi
        mov ebx, [esp + 16]
        mov esi, [ebx + 16]
        push 0
        mov eax, [ebx + 44]
        call dword ptr [ebx]
        mov ecx, [ebx + 48]
        mov dword ptr [esi + ecx], 0
        mov ecx, [ebx + 52]
        mov eax, [ebx + 24]
        mov [esi + ecx], eax
        mov eax, [ebx + 28]
        mov [esi + ecx + 4], eax
        mov eax, [ebx + 32]
        mov [esi + ecx + 8], eax
        mov eax, [ebx + 36]
        mov [esi + ecx + 12], eax
        mov ecx, [ebx + 56]
        mov eax, [ebx + 40]
        mov [esi + ecx], eax
        mov eax, [ebx + 12]
        mov [esi], eax
        push dword ptr [ebx + 20]
        call dword ptr [ebx + 4]
        movzx edi, al
        mov eax, [ebx + 60]
        add eax, esi
        call dword ptr [ebx + 8]
        mov eax, edi
        pop edi
        pop esi
        pop ebx
        ret 4
    }
}

// The request as the native lays it out on its stack, with room past what
// it writes.
struct alignas(16) LookAtRequest {
    std::uint8_t bytes[found::kLookAtRequestBytes] = {};
};

}  // namespace

void Init(std::uintptr_t imageBase) { g_base = imageBase; }

std::uintptr_t At(std::uint32_t rva) { return g_base + rva; }

void Call(const found::Native& native, std::uintptr_t object, void* result) {
    Frame frame;
    void* code = frame.code;
    std::memcpy(frame.bytes + native.frameCode, &code, sizeof code);
    reinterpret_cast<NativeFn>(At(native.rva))(reinterpret_cast<void*>(object + native.adjust), nullptr, frame.bytes, result);
}

bool CallBool(const found::Native& native, std::uintptr_t object) {
    std::uint32_t result = 0;
    Call(native, object, &result);
    return (result & 0xFF) != 0;
}

std::uint32_t Name(const found::Player& player, const wchar_t* text) {
    std::uint32_t name = 0;
    reinterpret_cast<CreateFn>(At(player.nameCreate))(&name, text);
    return name;
}

namespace {

// The function in slot `offset` of the object's vtable, or 0 when it does not read.
std::uintptr_t Virtual(std::uintptr_t object, std::uint32_t offset) {
    const std::uintptr_t vtable = Read<std::uintptr_t>(object).value_or(0);
    return vtable ? Read<std::uintptr_t>(vtable + offset).value_or(0) : 0;
}

}  // namespace

std::uintptr_t Skeleton(const found::Head& head, std::uintptr_t entity) {
    const std::uintptr_t animatedFn = Virtual(entity, head.animated);
    if (!animatedFn) return 0;
    const auto animated = reinterpret_cast<std::uintptr_t>(reinterpret_cast<GetFn>(animatedFn)(reinterpret_cast<void*>(entity), nullptr));
    const std::uintptr_t skeletonFn = animated ? Virtual(animated, head.skeleton) : 0;
    if (!skeletonFn) return 0;
    return reinterpret_cast<std::uintptr_t>(reinterpret_cast<GetFn>(skeletonFn)(reinterpret_cast<void*>(animated), nullptr));
}

int BoneIndex(const found::Head& head, std::uintptr_t skeleton, const wchar_t* name) {
    const std::uintptr_t fn = Virtual(skeleton, head.boneByName);
    if (!fn) return -1;
    return reinterpret_cast<BoneByNameFn>(fn)(reinterpret_cast<void*>(skeleton), nullptr, name);
}

std::optional<V3> BoneWorld(const found::Head& head, std::uintptr_t skeleton, int index) {
    const std::uintptr_t fn = Virtual(skeleton, head.boneMatrix);
    if (!fn) return std::nullopt;
    alignas(16) float out[16] = {};
    const float* m = reinterpret_cast<BoneMatrixFn>(fn)(reinterpret_cast<void*>(skeleton), nullptr, out, index);
    float row[4];
    if (!m || !cameraunlock::memory::SafeCopy(row, reinterpret_cast<std::uintptr_t>(m + 12), sizeof row)) return std::nullopt;
    if (!std::isfinite(row[0]) || !std::isfinite(row[1]) || !std::isfinite(row[2])) return std::nullopt;
    return V3{row[0], row[1], row[2]};
}

CameraFields ReadCamera(const found::Camera& c, std::uintptr_t camera) {
    const auto f = [camera](std::uint32_t offset) { return *reinterpret_cast<const float*>(camera + offset); };
    CameraFields out;
    for (int i = 0; i < 4; ++i) out.position[i] = f(c.position + 4 * i);
    for (int i = 0; i < 3; ++i) out.rotation[i] = f(c.rotation + 4 * i);
    out.fov = f(c.fov);
    out.aspect = f(c.aspect);
    out.nearPlane = f(c.nearPlane);
    out.farPlane = f(c.farPlane);
    out.extra = f(c.extra);
    return out;
}

void SetCamera(const found::View& v, std::uintptr_t camera, const CameraFields& fields) {
    auto* kept0 = reinterpret_cast<std::uint32_t*>(camera + v.camera.kept[0]);
    auto* kept1 = reinterpret_cast<std::uint32_t*>(camera + v.camera.kept[1]);
    const std::uint32_t was[2] = {*kept0, *kept1};
    alignas(16) float position[4];
    std::memcpy(position, fields.position, sizeof position);
    const SetterCall call{At(v.setter), reinterpret_cast<void*>(camera), position, fields.rotation, fields.fov, fields.aspect, fields.nearPlane,
                          fields.farPlane, fields.extra};
    CallSetter(&call);
    *kept0 = was[0];
    *kept1 = was[1];
}

std::optional<Hit> StaticTrace(const found::Trace& trace, std::uintptr_t physics, const V3& a, const V3& b) {
    alignas(16) const float from[4] = {static_cast<float>(a.x), static_cast<float>(a.y), static_cast<float>(a.z), 1.0f};
    alignas(16) const float to[4] = {static_cast<float>(b.x), static_cast<float>(b.y), static_cast<float>(b.z), 1.0f};
    TraceResult result;
    for (const auto& [at, value] : trace.initial) std::memcpy(result.bytes + at, &value, sizeof value);
    const TraceCall call{At(trace.fn), reinterpret_cast<void*>(physics), from, to, &result, trace.layer};
    if (!CallTrace(&call)) return std::nullopt;
    float position[3], normal[3];
    std::memcpy(position, result.bytes + trace.positionAt, sizeof position);
    std::memcpy(normal, result.bytes + trace.normalAt, sizeof normal);
    return Hit{{position[0], position[1], position[2]}, {normal[0], normal[1], normal[2]}};
}

bool LookAt(const found::LookAt& l, std::uintptr_t actor, const V3& target, float seconds) {
    LookAtRequest request;
    const LookAtCall call{At(l.construct), At(l.handOn), At(l.destroyMember), At(l.vtable), request.bytes, reinterpret_cast<void*>(actor),
                          {static_cast<float>(target.x), static_cast<float>(target.y), static_cast<float>(target.z), 1.0f}, seconds, l.source,
                          l.delayAt, l.targetAt, l.durationAt, l.memberAt};
    return CallLookAt(&call) != 0;
}

namespace {

// A point target's vtable and point, as its constructor puts them in.
struct LookAtPoint {
    std::uintptr_t vtable = 0;
    float point[4] = {};
};

std::optional<LookAtPoint> ReadPoint(const found::LookAt& l, std::uintptr_t target) {
    LookAtPoint p;
    if (!cameraunlock::memory::SafeCopy(&p.vtable, target, sizeof p.vtable) || !cameraunlock::memory::SafeCopy(p.point, target + l.pointInTarget, sizeof p.point)) return std::nullopt;
    return p;
}

std::array<float, 4> Point(const V3& v) { return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z), 1.0f}; }

// Each of the actor's active look-at items, until `each` returns true; that item.
template <class F>
std::uintptr_t EachLookAt(const found::LookAt& l, std::uintptr_t actor, F each) {
    const std::uintptr_t controller = actor + l.controller;
    const std::uintptr_t list = Read<std::uintptr_t>(controller + l.list).value_or(0);
    const std::uint32_t count = Read<std::uint32_t>(controller + l.count).value_or(0);
    for (std::uint32_t i = 0; list && i < count; ++i) {
        const std::uintptr_t item = Read<std::uintptr_t>(list + i * 4).value_or(0);
        if (item && each(item)) return item;
    }
    return 0;
}

}  // namespace

HeldLookAt FindLookAt(const found::LookAt& l, std::uintptr_t actor, const V3& target) {
    const std::array<float, 4> want = Point(target);
    HeldLookAt held;
    held.item = EachLookAt(l, actor, [&](std::uintptr_t item) {
        if (Read<std::uint32_t>(item + l.itemSource).value_or(~0u) != l.source) return false;
        const std::uintptr_t to = Read<std::uintptr_t>(item + l.itemTarget).value_or(0);
        const std::optional<LookAtPoint> point = to ? ReadPoint(l, to) : std::nullopt;
        if (!point || point->vtable != At(l.pointTarget) || std::memcmp(point->point, want.data(), sizeof point->point) != 0) return false;
        held.target = to;
        held.point = want;
        return true;
    });
    return held;
}

namespace {

// Checked down to the point last put in it, so a look-at of the game's that
// has since taken the same addresses is not taken for ours.
bool Ours(const found::LookAt& l, std::uintptr_t item, const HeldLookAt& held) {
    if (!held.item || item != held.item || Read<std::uintptr_t>(item + l.itemTarget).value_or(0) != held.target) return false;
    const std::optional<LookAtPoint> point = ReadPoint(l, held.target);
    return point && point->vtable == At(l.pointTarget) && std::memcmp(point->point, held.point.data(), sizeof point->point) == 0;
}

}  // namespace

bool OtherLookAt(const found::LookAt& l, std::uintptr_t actor, const HeldLookAt& held) {
    // An item without a target is passed over, as the controller's own match does.
    return EachLookAt(l, actor, [&](std::uintptr_t item) { return Read<std::uintptr_t>(item + l.itemTarget).value_or(0) && !Ours(l, item, held); }) != 0;
}

bool MoveLookAt(const found::LookAt& l, std::uintptr_t actor, HeldLookAt& held, const V3& target) {
    // Called on the window's thread. In rig run r8 a held item's seconds stayed
    // at 0 through 20 ms spent here, six times out of six, while the window's
    // thread ran about 800 camera calculations a second: nothing ran the
    // look-at items on another thread meanwhile.
    if (!EachLookAt(l, actor, [&](std::uintptr_t item) { return Ours(l, item, held); })) return false;
    held.point = Point(target);
    std::memcpy(reinterpret_cast<void*>(held.target + l.pointInTarget), held.point.data(), sizeof held.point);
    *reinterpret_cast<float*>(held.item + l.itemSeconds) = 0.0f;
    return true;
}

float Heading(const found::LookAt& l, std::uintptr_t node) {
    float heading = 0;
    Call(l.heading, node, &heading);
    return heading;
}

namespace {

struct OrientationCall {
    std::uintptr_t setter;  // +0
    void* goal;             // +4
    void* agent;            // +8
    float degrees;          // +12
};

// The goal's orientation setter: esi = goal, al = 1, then the agent, the
// orientation and alwaysSet (0) on the stack, which it pops.
__declspec(naked) void __stdcall CallOrientation(const OrientationCall*) {
    __asm {
        push esi
        push ebx
        mov ebx, [esp + 12]
        mov esi, [ebx + 4]
        push 0
        push dword ptr [ebx + 12]
        push dword ptr [ebx + 8]
        mov al, 1
        call dword ptr [ebx]
        pop ebx
        pop esi
        ret 4
    }
}

}  // namespace

std::uintptr_t TargeterAgent(const found::Walk& w, std::uintptr_t targeter) {
    const std::uintptr_t block = Read<std::uintptr_t>(targeter + w.agentInTargeter).value_or(0);
    return block ? Read<std::uintptr_t>(block + w.agentInHandle).value_or(0) : 0;
}

void SetOrientation(const found::Walk& w, std::uintptr_t goal, std::uintptr_t agent, float degrees) {
    const OrientationCall call{At(w.orientationSetter), reinterpret_cast<void*>(goal), reinterpret_cast<void*>(agent), degrees};
    CallOrientation(&call);
}

std::vector<std::uintptr_t> Components(const found::Hide& h, std::uintptr_t entity) {
    constexpr std::uint32_t kMost = 1024;
    const std::uintptr_t array = Read<std::uintptr_t>(entity + h.componentsInEntity).value_or(0);
    const std::uint32_t count = Read<std::uint32_t>(entity + h.componentsInEntity + 4).value_or(0);
    std::vector<std::uintptr_t> out(count <= kMost ? count : 0);
    if (!array || out.empty() || !cameraunlock::memory::SafeCopy(out.data(), array, out.size() * sizeof(std::uintptr_t))) return {};
    return out;
}

std::wstring ComponentName(const found::Hide& h, std::uintptr_t component) {
    constexpr std::uint32_t kLongest = 256;
    const std::uintptr_t text = Read<std::uintptr_t>(component + h.nameInComponent).value_or(0);
    const std::uint32_t length = Read<std::uint32_t>(component + h.nameInComponent + 4).value_or(0);
    if (!text || length < 2 || length > kLongest) return {};
    std::wstring name(length - 1, wchar_t{});
    if (!cameraunlock::memory::SafeCopy(name.data(), text, name.size() * sizeof(wchar_t))) return {};
    return name;
}

bool Drawable(const found::Hide& h, std::uintptr_t component) {
    const std::uintptr_t vtable = Read<std::uintptr_t>(component).value_or(0);
    if (vtable < At(0)) return false;
    return std::binary_search(h.drawables.begin(), h.drawables.end(), static_cast<std::uint32_t>(vtable - At(0)));
}

namespace {

// The drawable's visibility setter: eax = component, the shown byte on the
// stack, which it pops.
__declspec(naked) void __stdcall CallSetVisible(std::uintptr_t, std::uintptr_t, int) {
    __asm {
        mov ecx, [esp + 4]
        mov eax, [esp + 8]
        push dword ptr [esp + 12]
        call ecx
        ret 12
    }
}

}  // namespace

void SetVisible(const found::Hide& h, std::uintptr_t component, bool shown) { CallSetVisible(At(h.setVisible), component, shown ? 1 : 0); }

std::uintptr_t ComponentOf(const found::Hide& h, std::uintptr_t entity, std::uint32_t vtable) {
    for (const std::uintptr_t c : Components(h, entity))
        if (Read<std::uintptr_t>(c).value_or(0) == At(vtable)) return c;
    return 0;
}

std::vector<MountedItem> MountedItems(const found::Hide& h, std::uintptr_t inventory) {
    using ResolveFn = std::uintptr_t(__stdcall*)(std::uintptr_t manager, std::uintptr_t proxy);
    // A character carries tens of items; more is an array that did not read right.
    constexpr std::uint32_t kMost = 4096;
    std::vector<MountedItem> out;
    const std::uintptr_t items = Read<std::uintptr_t>(inventory + h.itemsInInventory).value_or(0);
    const std::uint32_t count = Read<std::uint32_t>(inventory + h.itemsInInventory + 4).value_or(0);
    const std::uintptr_t manager = Read<std::uintptr_t>(At(h.proxyManager)).value_or(0);
    if (!items || !count || count > kMost || !manager) return out;
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uintptr_t item = items + static_cast<std::uintptr_t>(i) * h.itemSize;
        const std::optional<std::uint8_t> flags = Read<std::uint8_t>(item + h.flagsInItem);
        const std::optional<std::uint32_t> category = Read<std::uint32_t>(item + h.categoryInItem);
        if (!flags || !category || !(*flags & h.mountedMask)) continue;
        const std::uintptr_t proxy = Read<std::uintptr_t>(item + h.proxyInItem).value_or(0);
        out.push_back({*category, proxy ? reinterpret_cast<ResolveFn>(At(h.entityOfProxy))(manager, proxy) : 0});
    }
    return out;
}

}  // namespace uht::red2::game
