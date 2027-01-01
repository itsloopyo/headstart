// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "engine_frame.h"

#include <algorithm>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "code.h"
#include "discovery.h"

namespace uht::exported {
namespace {

using cameraunlock::memory::CodeMap;
using cameraunlock::memory::Memory;
using code::Insn;

struct Placed {
    std::uintptr_t at = 0;
    Insn in;
};

std::vector<Placed> Listing(const Memory& mem, const CodeMap& codeMap, std::uintptr_t function) {
    std::vector<Placed> out;
    const auto parts = codeMap.Parts(function);
    if (parts.empty()) throw std::runtime_error("the function at " + note::Hex(function) + " has no unwind entry");
    for (const auto& part : parts)
        for (std::uintptr_t at = part.begin; at < part.end;) {
            const Insn in = code::Decode(mem, at);
            if (in.error || !in.len) throw std::runtime_error("the code at " + note::Hex(at) + " does not decode");
            out.push_back({at, in});
            at += in.len;
        }
    return out;
}

// [base + disp], with no index.
bool Plain(const Insn& in) { return in.Memory() && !in.ripRelative && in.base >= 0 && in.index < 0; }
bool Op(const Insn& in, int map, int opcode) { return !in.vex && in.map == map && in.opcode == opcode; }
bool Load(const Insn& in) { return Op(in, 0, 0x8B) && in.Memory() && !in.ripRelative; }
bool DirectCall(const Insn& in) { return in.call && in.branchTarget; }

// The one value every place that says something agrees on.
template <class T>
T Agreed(const std::vector<T>& found, const char* what) {
    if (found.empty()) throw std::runtime_error(std::string(what) + " is not found");
    for (const T& f : found)
        if (!(f == found.front())) throw std::runtime_error(std::string("the code does not agree on ") + what);
    return found.front();
}

struct Shifted {
    std::uintptr_t cameraOf = 0, rebuild = 0;
    std::int64_t shift = 0;
    std::int64_t viewState = 0, active = 0;
    std::uintptr_t stateOf = 0, next = 0;
    bool operator==(const Shifted&) const = default;
};

// call cameraOf(view); three floats into what it returns; call rebuild. Before it, the view's state is asked for and
// the next active view taken if it is off.
std::optional<Shifted> ShiftAt(const std::vector<Placed>& l, std::size_t call) {
    std::vector<std::int64_t> stores;
    std::size_t k = call + 1;
    for (; k < l.size() && !l[k].in.call; ++k) {
        const Insn& in = l[k].in;
        const bool movss = !in.vex && in.map == 1 && in.opcode == 0x11 && in.pp == 2;
        if ((movss || Op(in, 0, 0xC7)) && Plain(in) && in.base == 0) stores.push_back(in.disp);
    }
    std::sort(stores.begin(), stores.end());
    if (k == l.size() || !DirectCall(l[k].in) || stores.size() != 3 || stores[1] != stores[0] + 4 || stores[2] != stores[0] + 8) return std::nullopt;
    Shifted s{l[call].in.branchTarget, l[k].in.branchTarget, stores[0]};
    std::vector<std::size_t> before;
    for (std::size_t i = call; i-- > 0 && before.size() < 2;)
        if (l[i].in.call) before.push_back(i);
    if (before.size() < 2 || !DirectCall(l[before[0]].in) || !DirectCall(l[before[1]].in)) return std::nullopt;
    s.next = l[before[0]].in.branchTarget;
    s.stateOf = l[before[1]].in.branchTarget;
    const Insn& lea = l[before[1] - 1].in;
    const Insn& test = l[before[1] + 1].in;
    // lea rcx, [view + n]; call; cmp byte [rax + n], 0
    if (!Op(lea, 0, 0x8D) || lea.reg != 1 || !Plain(lea) || !Op(test, 0, 0x80) || (test.reg & 7) != 7 || !Plain(test) || test.base != 0 || test.imm != 0)
        return std::nullopt;
    s.viewState = lea.disp;
    s.active = test.disp;
    return s;
}

}  // namespace

RepeatedFrame ReadRepeatedFrame(const Memory& mem, const CodeMap& codeMap, std::uintptr_t loop, std::uintptr_t frame) {
    const std::vector<Placed> l = Listing(mem, codeMap, loop);
    RepeatedFrame out;

    std::vector<std::size_t> calls, decs;
    for (std::size_t i = 0; i < l.size(); ++i) {
        const Insn& in = l[i].in;
        if (DirectCall(in) && in.branchTarget == frame) calls.push_back(i);
        // dec dword [level + n]
        if (Op(in, 0, 0xFF) && (in.reg & 7) == 1 && !in.rexW && Plain(in) && in.disp > 0) decs.push_back(i);
    }
    if (calls.size() != 1) throw std::runtime_error("the frame is called from " + std::to_string(calls.size()) + " places in the loop, not one");
    if (decs.size() != 2 || l[decs[0]].in.base != l[decs[1]].in.base || l[decs[0]].in.disp == l[decs[1]].in.disp || decs[0] < calls[0])
        throw std::runtime_error("the loop does not take one from two counters of a level after the frame");
    const int level = l[decs[0]].in.base;
    out.worldDrawn = l[decs[0]].in.disp;
    out.uiDrawn = l[decs[1]].in.disp;

    // mov list, [engine + levels]; mov level, [list + i * 8]
    int engine = -1;
    for (std::size_t i = decs[0]; i-- > calls[0] && engine < 0;) {
        const Insn& in = l[i].in;
        if (!Load(in) || !in.word || in.reg != level || in.index < 0 || in.scale != 8) continue;
        const Insn& list = l[i - 1].in;
        if (!Load(list) || !list.word || !Plain(list) || list.reg != in.base) break;
        engine = list.base;
        out.levels = list.disp;
    }
    if (engine < 0) throw std::runtime_error("the engine's list of levels is not found");

    std::vector<std::size_t> values;
    for (std::size_t i = decs[1] + 1; i < l.size() && values.size() < 2; ++i)
        if (l[i].in.call) values.push_back(i);
    if (values.size() < 2 || !DirectCall(l[values[0]].in) || l[values[0]].in.branchTarget != l[values[1]].in.branchTarget)
        throw std::runtime_error("the loop does not ask for two copies of the level's shader values");
    out.valuesOf = l[values[0]].in.branchTarget;
    std::vector<std::int64_t> held;
    std::vector<std::uint64_t> copies;
    for (std::size_t i = decs[1] + 1; i < values[1]; ++i) {
        const Insn& in = l[i].in;
        if (Load(in) && in.word && in.reg == 1 && Plain(in) && in.base == level) held.push_back(in.disp);
        if (!in.vex && in.map == 0 && in.opcode == 0xBA && in.hasImm) copies.push_back(in.imm);  // mov edx, n
    }
    out.shaderValues = Agreed(held, "where a level keeps its shader values");
    if (copies != std::vector<std::uint64_t>{1, 2}) throw std::runtime_error("the loop does not copy the game's shader values over the render thread's");

    for (std::size_t i = values[1] + 1; i < l.size() && !out.levelCount; ++i) {
        const Insn& in = l[i].in;
        if (Load(in) && !in.word && Plain(in) && in.base == engine) out.levelCount = in.disp;
    }
    if (!out.levelCount) throw std::runtime_error("the engine's count of levels is not found");

    std::vector<Shifted> shifts;
    for (std::size_t i = 0; i < l.size(); ++i)
        if (DirectCall(l[i].in))
            if (const auto s = ShiftAt(l, i)) shifts.push_back(*s);
    const Shifted s = Agreed(shifts, "how the camera is shifted");
    out.cameraOf = s.cameraOf;
    out.rebuildCamera = s.rebuild;
    out.screenShift = s.shift;
    out.viewState = s.viewState;
    out.active = s.active;
    out.stateOf = s.stateOf;
    out.nextActive = s.next;

    // cmp dword [thread's context], 2; je; at its target, mov view, [level + n]
    std::vector<std::int64_t> views;
    for (std::size_t i = 0; i + 1 < l.size(); ++i) {
        const Insn& cmp = l[i].in;
        const Insn& je = l[i + 1].in;
        if (!Op(cmp, 0, 0x83) || (cmp.reg & 7) != 7 || !Plain(cmp) || cmp.disp != 0 || cmp.imm != 2) continue;
        if (!je.branchTarget || !(Op(je, 0, 0x74) || Op(je, 1, 0x84))) continue;
        const auto to = std::find_if(l.begin(), l.end(), [&](const Placed& p) { return p.at == je.branchTarget; });
        if (to != l.end() && Load(to->in) && to->in.word && Plain(to->in) && to->in.disp > 0) views.push_back(to->in.disp);
    }
    out.views = Agreed(views, "where a level keeps its views");
    return out;
}

std::int64_t MatrixOffset(const Memory& mem, std::uintptr_t getter) {
    // mov rax, [rcx + 8]; test rax, rax; je; add rax, n; ret
    std::uintptr_t at = getter;
    bool loaded = false;
    for (int i = 0; i < 5; ++i) {
        const Insn in = code::Decode(mem, at);
        if (in.error || !in.len) break;
        if (i == 0) loaded = Load(in) && in.word && in.reg == 0 && Plain(in) && in.base == 1 && in.disp == 8;
        const bool add = in.rexW && in.hasImm && (Op(in, 0, 0x05) || (Op(in, 0, 0x83) && (in.reg & 7) == 0 && in.mod == 3 && in.rm == 0));
        if (loaded && add) return static_cast<std::int64_t>(in.imm);
        if (in.ret) break;
        at += in.len;
    }
    throw std::runtime_error("the function at " + note::Hex(getter) + " does not give a matrix of the camera");
}

void TurnBack(const RepeatedFrame& r, std::uint8_t* engine) {
    struct Values {
        void* data;
        std::uint32_t size, room;
    };
    struct Copies {
        std::uint8_t* level;
        Values *from, *to;
    };
    const auto valuesOf = reinterpret_cast<Values*(__fastcall*)(void*, int)>(r.valuesOf);
    auto** levels = *reinterpret_cast<std::uint8_t***>(engine + r.levels);
    const auto n = *reinterpret_cast<std::uint32_t*>(engine + r.levelCount);
    std::vector<Copies> all;
    all.reserve(n);
    for (std::uint32_t i = 0; i < n; ++i) {
        void* values = *reinterpret_cast<void**>(levels[i] + r.shaderValues);
        const Copies c{levels[i], valuesOf(values, 1), valuesOf(values, 2)};
        if (!c.from->data != !c.to->data || (c.from->data && c.from->size != c.to->size))
            throw std::runtime_error("the shader values of level " + std::to_string(i) + " are not alike: " + std::to_string(c.from->data ? c.from->size : 0) +
                                     " bytes and " + std::to_string(c.to->data ? c.to->size : 0));
        all.push_back(c);
    }
    for (const Copies& c : all) {
        if (c.from->data) std::memcpy(c.to->data, c.from->data, c.from->size);
        --*reinterpret_cast<std::uint32_t*>(c.level + r.worldDrawn);
        --*reinterpret_cast<std::uint32_t*>(c.level + r.uiDrawn);
    }
}

void MoveAside(const CameraMatrices& m, std::uint8_t* camera, float metres) {
    auto* world = reinterpret_cast<float*>(camera + m.world);
    for (int row = 0; row < 3; ++row) world[4 * row + 3] += metres * world[4 * row];
    reinterpret_cast<float*>(camera + m.view)[3] -= metres;
}

EngineFrame FindEngineFrame(const Game& game, const Memory& mem) {
    const std::string what = "the engine's frame";
    return Analyse(what, [&] {
        const auto using_ = [&](const code::ModuleCode& in, const char* text) {
            std::vector<std::uintptr_t> out;
            for (const std::uintptr_t s : code::Strings(mem, in.Map(), text))
                for (const code::CodeUse& u : code::Uses(mem, in.Map(), in, s))
                    if (u.function && std::find(out.begin(), out.end(), u.function) == out.end()) out.push_back(u.function);
            return out;
        };
        std::vector<std::pair<const code::ModuleCode*, std::uintptr_t>> jobs;
        for (const auto& m : game.Code())
            for (const std::uintptr_t f : using_(*m, "RenderToBackbufferTask")) jobs.emplace_back(m.get(), f);
        if (jobs.size() != 1) throw std::runtime_error(std::to_string(jobs.size()) + " functions name the render job, not one");
        const code::ModuleCode& engine = *jobs[0].first;
        EngineFrame out;
        out.job = jobs[0].second;
        // The job calls the frame, which names the scene its UI is drawn in.
        const std::vector<std::uintptr_t> ui = using_(engine, "Sprites");
        std::vector<std::uintptr_t> frames;
        for (const std::uintptr_t f : code::DirectCalls(mem, engine, out.job))
            if (std::find(ui.begin(), ui.end(), f) != ui.end()) frames.push_back(f);
        if (frames.size() != 1) throw std::runtime_error("the render job calls " + std::to_string(frames.size()) + " functions that draw the UI, not one");
        out.frame = frames[0];
        std::vector<std::uintptr_t> loops;
        for (const code::CallSite& site : code::CallSites(mem, engine.Map(), engine, out.frame))
            if (site.function != out.job && std::find(loops.begin(), loops.end(), site.function) == loops.end()) loops.push_back(site.function);
        if (loops.size() != 1 || !loops[0]) throw std::runtime_error("the frame has " + std::to_string(loops.size()) + " callers beside the render job, not one");
        out.loop = loops[0];
        out.repeat = ReadRepeatedFrame(mem, engine, out.loop, out.frame);
        const auto matrix = [&](const char* getter) { return MatrixOffset(mem, game.Names().Find(getter).address); };
        out.camera = {matrix("IBaseCamera::GetViewMatrix"), matrix("IBaseCamera::GetInvCameraMatrix"), matrix("IBaseCamera::GetProjectionMatrix"),
                      matrix("IBaseCamera::GetCombinedMatrix")};
        return out;
    });
}

}  // namespace uht::exported
