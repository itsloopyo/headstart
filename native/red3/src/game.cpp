// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "game.h"

#include <Windows.h>

#include <cmath>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace uht::red3::game {
namespace {

std::uintptr_t g_base = 0;
std::uint32_t g_handleObject = 0;

using PoolFn = void*(__fastcall*)();
using CreateFn = std::uint32_t(__fastcall*)(void* pool, const char* text);
using BoneFn = void*(__fastcall*)(void* entity, int bone, float* matrix);
// (physics world, start, end, groups to hit, groups to skip, result): 1 on a hit.
using TraceFn = int(__fastcall*)(void* physics, const float* start, const float* end, std::uint64_t include, std::uint64_t exclude,
                                 void* result);

// A script stack frame as far as a native reads it: its object at +0 and the
// code pointer at +0x30, which the native steps through its parameters and
// one byte past them.
struct alignas(16) Frame {
    std::uint8_t bytes[0x100] = {};
    std::uint8_t code[16] = {};
};
constexpr std::size_t kFrameCode = 0x30;

using HandlerFn = void(__fastcall*)(void* context, void* frame, void* result);

// What StaticTrace hands the trace, set up as the native sets it up.
struct alignas(16) TraceResult {
    std::uint8_t bytes[found::kMostTraceResult] = {};
    explicit TraceResult(const found::Trace& t) {
        std::memcpy(bytes, reinterpret_cast<const void*>(At(t.resultStart)), 32);
        std::memset(bytes + t.resultUnset, 0xFF, 8);
    }
    float Float(std::size_t offset) const {
        float v;
        std::memcpy(&v, bytes + offset, sizeof v);
        return v;
    }
    V3 Vector(std::size_t offset) const { return {Float(offset), Float(offset + 4), Float(offset + 8)}; }
};

}  // namespace

void Init(std::uintptr_t imageBase) { g_base = imageBase; }

void InitHandles(std::uint32_t objectInBlock) { g_handleObject = objectInBlock; }

std::uintptr_t At(std::uint32_t rva) { return g_base + rva; }

std::uintptr_t Object(std::uintptr_t field) {
    const std::optional<std::uintptr_t> block = Read<std::uintptr_t>(field);
    if (!block || !*block) return 0;
    return Read<std::uintptr_t>(*block + g_handleObject).value_or(0);
}

void Call(const found::Native& native, std::uintptr_t object, void* result) {
    Frame frame;
    void* code = frame.code;
    std::memcpy(frame.bytes + kFrameCode, &code, sizeof code);
    reinterpret_cast<NativeFn>(At(native.rva))(reinterpret_cast<void*>(object + native.adjust), frame.bytes, result);
}

std::optional<script::CopyFourCodes> CopyFourCodes(const found::Script& script) {
    const std::uintptr_t table = At(script.opcodes);
    const std::uintptr_t leftOut = Read<std::uintptr_t>(table + 8 * script::kLeftOut).value_or(0);
    const std::uint8_t first = Read<std::uint8_t>(leftOut).value_or(0);
    if (first != 0xC2 && first != 0xC3) return std::nullopt;
    script::CopyFourCodes codes{};
    bool any = false;
    for (unsigned code = 0; code < 256; ++code)
        if (Read<std::uintptr_t>(table + 8 * code).value_or(0) == At(script.copyFour)) any = codes[code] = true;
    if (!any) return std::nullopt;
    return codes;
}

void CallWith(NativeFn fn, std::uintptr_t context, std::uint8_t copyFour, std::initializer_list<script::Arg> args, void* result) {
    Frame frame;
    const std::vector<std::uint8_t> code = script::ParameterCode(copyFour, args);
    const void* at = code.data();
    std::memcpy(frame.bytes, &context, sizeof context);
    std::memcpy(frame.bytes + kFrameCode, &at, sizeof at);
    fn(reinterpret_cast<void*>(context), frame.bytes, result);
}

const std::uint8_t* FrameCode(const void* frame) {
    const std::uint8_t* code;
    std::memcpy(&code, static_cast<const std::uint8_t*>(frame) + kFrameCode, sizeof code);
    return code;
}

void SkipParameters(const found::Script& script, void* frame, unsigned count) {
    auto& code = *reinterpret_cast<const std::uint8_t**>(static_cast<std::uint8_t*>(frame) + kFrameCode);
    const auto* handlers = reinterpret_cast<const HandlerFn*>(At(script.opcodes));
    alignas(16) std::uint8_t unused[64] = {};
    for (unsigned i = 0; i < count; ++i)
        if (const HandlerFn handler = handlers[*code++]) handler(*static_cast<void**>(frame), frame, unused);
    ++code;
}

std::uint32_t Name(const found::Player& player, const char* text) {
    void* pool = reinterpret_cast<PoolFn>(At(player.namesPool))();
    if (!pool) throw std::runtime_error("the game has no names pool");
    return reinterpret_cast<CreateFn>(At(player.nameCreate))(pool, text);
}

std::optional<std::array<float, 16>> BoneMatrix(const found::Head& head, std::uintptr_t entity, int index) {
    const std::optional<std::uintptr_t> vtable = Read<std::uintptr_t>(entity);
    if (!vtable) return std::nullopt;
    const std::optional<std::uintptr_t> fn = Read<std::uintptr_t>(*vtable + head.boneMatrixSlot);
    if (!fn || !*fn) return std::nullopt;
    alignas(16) std::array<float, 16> m{};
    reinterpret_cast<BoneFn>(*fn)(reinterpret_cast<void*>(entity), index, m.data());
    if (!std::isfinite(m[12]) || !std::isfinite(m[13]) || !std::isfinite(m[14])) return std::nullopt;
    return m;
}

std::optional<V3> BoneWorld(const found::Head& head, std::uintptr_t entity, int index) {
    const std::optional<std::array<float, 16>> m = BoneMatrix(head, entity, index);
    if (!m) return std::nullopt;
    return V3{(*m)[12], (*m)[13], (*m)[14]};
}

std::uint64_t DefaultGroups(const found::Trace& t) {
    const std::uintptr_t table = Read<std::uintptr_t>(At(t.groups)).value_or(0);
    if (!table) return 0;
    const std::uintptr_t names = Read<std::uintptr_t>(table + t.groupNames).value_or(0);
    const std::uint32_t count = Read<std::uint32_t>(table + t.groupCount).value_or(0);
    if (!names || count == 0 || count > 64) return 0;
    std::uint64_t mask = 0;
    for (const std::uint32_t global : t.defaultGroup) {
        const std::uint32_t name = Read<std::uint32_t>(At(global)).value_or(0);
        for (std::uint32_t i = 0; i < count; ++i)
            if (Read<std::uint32_t>(names + 4ull * i).value_or(~0u) == name) mask |= 1ull << i;
    }
    return mask;
}

std::optional<Physics> PhysicsOf(const found::Trace& trace, std::uintptr_t world) {
    const std::uintptr_t physics = Read<std::uintptr_t>(world + trace.physics).value_or(0);
    const std::uintptr_t vtable = physics ? Read<std::uintptr_t>(physics).value_or(0) : 0;
    const std::uintptr_t fn = vtable ? Read<std::uintptr_t>(vtable + trace.slot).value_or(0) : 0;
    if (!fn) return std::nullopt;
    return Physics{physics, fn};
}

std::optional<Hit> StaticTrace(const found::Trace& trace, const Physics& p, std::uint64_t groups, const V3& a, const V3& b) {
    alignas(16) const float from[4] = {static_cast<float>(a.x), static_cast<float>(a.y), static_cast<float>(a.z), 1.0f};
    alignas(16) const float to[4] = {static_cast<float>(b.x), static_cast<float>(b.y), static_cast<float>(b.z), 1.0f};
    TraceResult hit(trace);
    // StaticTrace takes a hit as eax == 1, the whole register.
    if (reinterpret_cast<TraceFn>(p.trace)(reinterpret_cast<void*>(p.physics), from, to, groups, 0, &hit) != 1) return std::nullopt;
    return Hit{hit.Vector(trace.hitPosition), hit.Vector(trace.hitNormal)};
}

}  // namespace uht::red3::game
