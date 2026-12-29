// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "particle_lights.h"

#include <array>
#include <chrono>
#include <format>
#include <stdexcept>
#include <string>
#include <string_view>

#include <cameraunlock/logging/file_log.h>

#include "stereo_detour.h"

namespace uht::eyes {

namespace {

namespace log = ::cameraunlock::logging;

constexpr const char* kName = "the renderer's gathering of particle lights";
constexpr int kRcx = 1, kRdx = 2, kRsp = 4, kRbp = 5, kR8 = 8;
// The loop's instructions before the call take no more than this, nor do the call and the step after it.
constexpr std::size_t kBefore = 32, kAfter = 16;
// Of the renderer, which holds its frame among its first fields.
constexpr std::size_t kFrameWithin = 0x200;
// Of a view, which says whose it is in its first field, or in its third in Dead Island 2.
constexpr std::size_t kFamilyWithin = 0x20;

ParticleLights* g_lights = nullptr;

// A 64-bit move between a register and a register or memory: `to` from what `from` holds (`load`), from its address (`lea`), or from it.
struct Move {
    enum Kind { Load, Lea, Copy } kind;
    int to, from, by;
    std::size_t size;
};

std::optional<Move> MoveAt(std::span<const std::uint8_t> code, std::size_t at) {
    if (at + 3 > code.size() || (code[at] & 0xfa) != 0x48) return std::nullopt;
    const int rex = code[at], op = code[at + 1], modrm = code[at + 2];
    if (op != 0x8b && op != 0x8d) return std::nullopt;
    const int mod = modrm >> 6, to = (modrm >> 3 & 7) | (rex & 4 ? 8 : 0), low = modrm & 7, from = low | (rex & 1 ? 8 : 0);
    if (mod == 3) return op == 0x8b ? std::optional(Move{Move::Copy, to, from, 0, 3}) : std::nullopt;
    if (mod == 2 || (mod == 0 && low == 5)) return std::nullopt;
    std::size_t size = 3;
    if (low == kRsp) {
        // A plain base alone: rsp or r12.
        if (at + size >= code.size() || code[at + size] != 0x24) return std::nullopt;
        ++size;
    }
    int by = 0;
    if (mod == 1) {
        if (at + size >= code.size()) return std::nullopt;
        by = static_cast<std::int8_t>(code[at + size++]);
    }
    return Move{op == 0x8b ? Move::Load : Move::Lea, to, from, by, size};
}

// The register that takes a step of 8 at `at`, or -1.
int StepAt(std::span<const std::uint8_t> code, std::size_t at) {
    if (const auto m = MoveAt(code, at); m && m->kind == Move::Lea && m->to == m->from && m->by == 8) return m->to;
    const bool adds = at + 4 <= code.size() && (code[at] & 0xfe) == 0x48 && code[at + 1] == 0x83 && (code[at + 2] & 0xf8) == 0xc0 && code[at + 3] == 8;
    return adds ? (code[at + 2] & 7) | (code[at] & 1 ? 8 : 0) : -1;
}

}  // namespace

std::optional<std::size_t> GathersLights(std::span<const std::uint8_t> code, std::size_t at) {
    // mov rax, [rcx], and a call by an entry of what that is.
    if (at + 6 > code.size() || code[at] != 0x48 || code[at + 1] != 0x8b || code[at + 2] != 0x01 || code[at + 3] != 0xff) return std::nullopt;
    if (code[at + 4] != 0x50 && code[at + 4] != 0x90) return std::nullopt;
    const int step = StepAt(code, at + (code[at + 4] == 0x50 ? 6 : 9));
    if (step < 0) return std::nullopt;
    for (std::size_t from = at > kBefore ? at - kBefore : 0; from < at; ++from) {
        const auto item = MoveAt(code, from);
        if (!item || item->kind != Move::Load || item->from != step || item->by) continue;
        bool proxy = false, frame = false;
        std::optional<std::size_t> list;
        std::size_t next = from + item->size;
        while (next < at) {
            const auto m = MoveAt(code, next);
            if (!m) break;
            if (m->to == kRcx && !proxy) proxy = m->kind == Move::Load && m->from == item->to && m->by > 0;
            else if (m->to == kRdx && !frame) frame = m->kind != Move::Load;
            // A list on the function's own stack is not in its second argument.
            else if (m->to == kR8 && !list && m->kind != Move::Load && m->by >= 0 && m->from != kRsp && m->from != kRbp) list = static_cast<std::size_t>(m->by);
            else break;
            next += m->size;
        }
        if (next == at && proxy && frame && list) return list;
    }
    return std::nullopt;
}

std::set<LightGatherer> LightGatherers(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code,
                                       const cameraunlock::memory::ModuleMap& module) {
    std::set<LightGatherer> found;
    for (const std::string_view call : {std::string_view("\x48\x8b\x01\xff\x50", 5), std::string_view("\x48\x8b\x01\xff\x90", 5)})
        for (const std::uintptr_t at : cameraunlock::memory::FindBytes(mem, module.code, call)) {
            std::array<std::uint8_t, kBefore + kAfter> round;
            if (!mem.Read(at - kBefore, round.data(), round.size())) continue;
            if (const auto listAt = GathersLights(round, kBefore))
                if (const std::uintptr_t root = code.RootOf(at)) found.insert({root, *listAt});
        }
    return found;
}

std::optional<std::size_t> FrameOfTwoIn(const cameraunlock::memory::Memory& mem, std::uintptr_t renderer) {
    for (std::size_t at = 8; at < kFrameWithin; at += 8)
        for (const std::size_t past : {0, 8}) {  // UE 5.7 has given the frame a vtable
            const std::uintptr_t family = renderer + at, views = mem.Ptr(family + past);
            if (mem.Or0<std::int32_t>(family + past + 8) != 2 || !views) continue;
            const std::uintptr_t left = mem.Ptr(views), right = mem.Ptr(views + 8);
            if (!left || !right || left == right) continue;
            for (std::size_t field = 0; field < kFamilyWithin; field += 8)
                if (mem.Ptr(left + field) == family && mem.Ptr(right + field) == family) return at;
        }
    return std::nullopt;
}

ParticleLights::ParticleLights(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::LoadedModule& code) : mem_(mem), code_(code) {
    if (g_lights) throw std::logic_error("a second ParticleLights");
    g_lights = this;
}

void ParticleLights::Find() {
    const auto from = std::chrono::steady_clock::now();
    const std::set<LightGatherer> found = LightGatherers(mem_, code_, code_.Map());
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - from).count();
    if (found.size() != 1)
        throw std::runtime_error(std::format("{} functions look like the one that gathers them, where one is expected (a look of {} ms)", found.size(), took));
    gatherer_ = *found.begin();
    engines_ = reinterpret_cast<GatherFn>(DetourInPlace(gatherer_.function, reinterpret_cast<void*>(&GatherDetour), 0, kName));
    if (const std::string why = SwitchInPlace(gatherer_.function, true, kName); !why.empty()) throw std::runtime_error(why);
    log::Line("stereo: particle lights are gathered at RVA 0x%llx (a look of %lld ms)",
              static_cast<unsigned long long>(gatherer_.function - code_.Map().base), static_cast<long long>(took));
}

void ParticleLights::Hold() {
    if (std::exchange(tried_, true)) return;
    try {
        Find();
    } catch (const std::exception& e) {
        log::Line("stereo: particle lights are left to the engine, which can stop at those of a Cascade emitter: %s", e.what());
    }
}

std::uintptr_t __fastcall ParticleLights::GatherDetour(std::uintptr_t renderer, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c) {
    ParticleLights& l = *g_lights;
    std::uintptr_t result = 0;
    const auto gather = [&] { result = l.engines_(renderer, a, b, c); };
    const auto frame = [&]() -> std::uintptr_t {
        if (!l.frameAt_) l.frameAt_ = FrameOfTwoIn(l.mem_, renderer);
        if (!l.frameAt_ && !std::exchange(l.saidLost_, true))
            log::Line("stereo: a particle light has a place for each eye, and the renderer's frame was not found to gather it for one");
        return l.frameAt_ ? renderer + *l.frameAt_ : 0;
    };
    if (GatherReadable(*reinterpret_cast<LightList*>(a + l.gatherer_.listAt), frame, gather) && !std::exchange(l.said_, true))
        log::Line("stereo: both eyes are lit by the particle lights of the left one (the renderer's frame is at +0x%zx)", *l.frameAt_);
    return result;
}

}  // namespace uht::eyes
