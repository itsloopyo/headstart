// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "shape.h"

#include <algorithm>
#include <cstdio>
#include <set>
#include <stdexcept>

namespace uht::hpl::found::shape {

namespace {

bool Fchs(const Insn& in) { return in.opcode == 0xD9 && in.mod == 3 && in.reg == 4 && in.rm == 0; }

}  // namespace

std::string Hex(std::uintptr_t v) {
    char b[16];
    std::snprintf(b, sizeof(b), "%08X", static_cast<unsigned>(v));
    return b;
}

void Fail(const std::string& what) { throw std::runtime_error(what); }

bool Own(const Insn& in) { return in.HasMemory() && in.base >= 0 && in.base != code::kEsp && in.base != code::kEbp && in.index < 0; }

bool Member(const Insn& in, int self) { return in.HasMemory() && in.base == self && in.index < 0; }

std::optional<std::uintptr_t> LoadAbs(const Insn& in, int& reg) {
    if (in.opcode == 0x8B && in.IsAbsolute()) {
        reg = in.reg;
        return static_cast<std::uintptr_t>(static_cast<std::uint32_t>(in.disp));
    }
    if (in.opcode == 0xA1 && in.has_imm) {
        reg = code::kEax;
        return static_cast<std::uint32_t>(in.imm);
    }
    return std::nullopt;
}

int LoadFrom(const Insn& in, int base, std::int32_t& disp) {
    if (in.opcode != 0x8B || !in.HasMemory() || in.base != base || in.index >= 0) return -1;
    disp = static_cast<std::int32_t>(in.disp);
    return in.reg;
}

int MovToEcx(const Insn& in) {
    if (in.opcode == 0x8B && in.mod == 3 && in.reg == code::kEcx) return in.rm;
    if (in.opcode == 0x89 && in.mod == 3 && in.rm == code::kEcx) return in.reg;
    return -1;
}

bool X87(const Insn& in) { return in.opcode >= 0xD8 && in.opcode <= 0xDF; }
bool FldM32(const Insn& in) { return in.opcode == 0xD9 && in.HasMemory() && in.reg == 0; }
bool FstpM32(const Insn& in) { return in.opcode == 0xD9 && in.HasMemory() && in.reg == 3; }
bool CmpByteZero(const Insn& in) { return in.opcode == 0x80 && in.reg == 7 && Own(in) && in.has_imm && in.imm == 0; }


namespace {

std::uintptr_t OneString(const code::Code& c, const char* text) {
    const auto at = c.Strings(text);
    if (at.size() != 1) Fail(std::string("\"") + text + "\" is in the image " + std::to_string(at.size()) + " times, not once");
    return at[0];
}

}  // namespace

std::uintptr_t OneNaming(const code::Code& c, const char* text) {
    const auto refs = c.Naming(static_cast<std::uint32_t>(OneString(c, text)));
    if (refs.size() != 1) Fail(std::string("\"") + text + "\" is named by " + std::to_string(refs.size()) + " instructions, not one");
    return refs[0];
}

std::vector<Insn> From(std::uintptr_t at, std::size_t n) {
    std::vector<Insn> out;
    while (out.size() < n) {
        const std::optional<Insn> in = code::Decode(at);
        if (!in) break;
        out.push_back(*in);
        if (code::Ret(*in)) break;
        at = code::Next(*in);
    }
    return out;
}

std::string ReadText(const code::Code& c, std::uintptr_t at, std::size_t max) {
    const code::Image& im = c.image();
    const code::Range& r = im.rdata.Holds(at) ? im.rdata : im.data;
    if (!r.Holds(at)) return {};
    const auto* p = static_cast<const char*>(code::Bytes(at));
    std::string out;
    for (std::size_t i = 0; i < max && at + i < r.end; ++i) {
        if (p[i] == '\0') return out;
        out.push_back(p[i]);
    }
    return {};
}

bool PopsNoArguments(std::uintptr_t function) {
    const std::vector<Insn> body = From(function, 200);
    return !body.empty() && body.back().opcode == 0xC3;
}

std::uintptr_t StartOf(const code::Code& c, std::uintptr_t at) {
    const std::uintptr_t floor = c.FunctionOf(at);
    while (at > floor) {
        const std::optional<Insn> p = c.Previous(at);
        if (!p || code::Int3(*p)) break;
        at = p->rva;
    }
    return at;
}

int ThisRegister(const std::vector<Insn>& body, std::size_t opening) {
    for (std::size_t i = 0; i < body.size() && i < opening; ++i) {
        const Insn& in = body[i];
        if (in.opcode == 0x8B && in.mod == 3 && in.rm == code::kEcx) return in.reg;
        if (in.opcode == 0x89 && in.mod == 3 && in.reg == code::kEcx) return in.rm;
        if (in.HasMemory() && in.base == code::kEcx) return code::kEcx;
    }
    return code::kEcx;
}

std::optional<std::int32_t> DirtyByte(const std::vector<Insn>& body, int self) {
    for (std::size_t i = 0; i < body.size() && i < 16; ++i) {
        const Insn& in = body[i];
        if (in.opcode == 0x80 && in.reg == 7 && Member(in, self) && in.has_imm && in.imm == 0) return static_cast<std::int32_t>(in.disp);
        // mov r8, [self + x], then test r8, r8 within the next few.
        if (in.opcode == 0x8A && Member(in, self))
            for (std::size_t j = i + 1; j < body.size() && j <= i + 3; ++j)
                if (body[j].opcode == 0x84 && body[j].mod == 3 && body[j].reg == in.reg && body[j].rm == in.reg)
                    return static_cast<std::int32_t>(in.disp);
    }
    return std::nullopt;
}

bool ReadView(const code::Code& c, std::uintptr_t f, CameraLayout& out) {
    const std::vector<Insn> body = c.Body(f, 400);
    const int self = ThisRegister(body);
    const auto dirty = DirtyByte(body, self);
    if (!dirty) return false;
    std::vector<std::int32_t> angles, before;
    std::optional<std::int32_t> mode;
    for (std::size_t i = 0; i < body.size(); ++i) {
        const Insn& in = body[i];
        if (!mode && in.opcode == 0x8B && Member(in, self) && i + 1 < body.size() && body[i + 1].opcode == 0x85 &&
            body[i + 1].mod == 3 && body[i + 1].reg == in.reg && body[i + 1].rm == in.reg)
            mode = static_cast<std::int32_t>(in.disp);
        // fld [this + angle], then fchs as the next x87 instruction, a few on.
        if (FldM32(in) && in.base == self && in.index < 0) {
            bool negated = false;
            for (std::size_t j = i + 1; j < body.size() && j <= i + 4; ++j) {
                if (!X87(body[j])) continue;
                negated = Fchs(body[j]);
                break;
            }
            if (negated) {
                angles.push_back(static_cast<std::int32_t>(in.disp));
                if (angles.size() == 3) break;
                continue;
            }
        }
        if (angles.empty() && X87(in) && in.HasMemory() && in.base == self && in.index < 0) before.push_back(static_cast<std::int32_t>(in.disp));
    }
    if (angles.size() != 3 || !mode) return false;
    std::sort(before.begin(), before.end());
    before.erase(std::unique(before.begin(), before.end()), before.end());
    if (before.size() != 3 || before[1] != before[0] + 4 || before[2] != before[0] + 8) return false;
    out.position = before[0];
    out.yaw = angles[0];
    out.pitch = angles[1];
    out.roll = angles[2];
    out.rotateMode = *mode;
    out.dirty.push_back(*dirty);
    return true;
}

std::int32_t MoveByte(const code::Code& c, const CameraLayout& k) {
    std::set<std::int32_t> found;
    c.Sweep(5, [&](std::span<const Insn> w) {
        if (w.size() < 5) return;
        const Insn& test = w[0];
        if (!CmpByteZero(test) || !code::ConditionalJump(w[1])) return;
        const Insn& mode = w[2];
        if (mode.opcode != 0x83 || mode.reg != 7 || !Own(mode) || mode.base != test.base || mode.disp != k.rotateMode || mode.imm != 0) return;
        if (!code::ConditionalJump(w[3]) || !FldM32(w[4]) || w[4].base != test.base || w[4].disp != k.yaw) return;
        const std::int32_t at = static_cast<std::int32_t>(test.disp);
        if (std::find(k.dirty.begin(), k.dirty.end(), at) != k.dirty.end()) return;
        found.insert(at);
    });
    if (found.size() != 1) Fail("the camera's move matrix is built behind " + std::to_string(found.size()) + " different bytes, not one");
    return *found.begin();
}

std::int32_t SceneOffset(const code::Code& c) {
    const std::uintptr_t log = OneNaming(c, " Creating scene module\n");
    bool called = false;
    for (const Insn& in : From(log, 60)) {
        if (code::IndirectCall(in) || code::Call(in)) {
            if (code::IndirectCall(in)) called = true;
            continue;
        }
        if (called && in.opcode == 0x89 && in.reg == code::kEax && Own(in)) return static_cast<std::int32_t>(in.disp);
    }
    Fail("the engine's \" Creating scene module\" at " + Hex(log) + " is not followed by a virtual call whose result it stores");
}

std::vector<std::uintptr_t> SceneCalls(const code::Code& c, std::int32_t scene) {
    const std::uintptr_t run = StartOf(c, OneNaming(c, "Game Running\n"));
    std::vector<std::uintptr_t> out;
    const std::vector<Insn> body = From(run, 3000);
    for (std::size_t i = 0; i < body.size(); ++i) {
        if (!code::Call(body[i])) continue;
        for (std::size_t back = 1; back <= 5 && back <= i; ++back) {
            const Insn& p = body[i - back];
            if (p.opcode == 0x8B && p.reg == code::kEcx && Own(p) && p.disp == scene) {
                out.push_back(body[i].target);
                break;
            }
            if (code::Call(p) || code::IndirectCall(p)) break;
        }
    }
    if (out.empty()) Fail("the main loop at " + Hex(run) + " makes no call on the scene (+" + Hex(static_cast<std::uint32_t>(scene)) + ")");
    return out;
}

Part<PlayerActive> FindActive(const code::Code& c, const std::map<std::string, ScriptFunction>& scripts) {
    Part<PlayerActive> part;
    const auto it = scripts.find("SetPlayerActive");
    if (it == scripts.end()) {
        part.why = "the game registers no SetPlayerActive";
        return part;
    }
    std::uintptr_t target = 0;
    for (const Insn& in : From(it->second.function, 16))
        if ((code::Call(in) || in.opcode == 0xE9) && c.image().text.Holds(in.target)) {
            target = in.target;
            break;
        }
    if (!target) {
        part.why = "SetPlayerActive at " + Hex(it->second.function) + " hands on to no member function";
        return part;
    }
    const std::vector<Insn> body = From(target, 12);
    const int self = ThisRegister(body);
    for (const Insn& in : body)
        if (in.opcode == 0x88 && Own(in) && in.base == self) {
            part.value = PlayerActive{static_cast<std::int32_t>(in.disp)};
            return part;
        }
    part.why = "the player's SetActive at " + Hex(target) + " stores no byte in its object";
    return part;
}

std::vector<std::uintptr_t> CallersOfImport(const code::Code& c, const std::string& dll, const std::string& name) {
    std::vector<std::uintptr_t> out;
    const std::uintptr_t slot = c.ImportSlot(dll, name);
    if (!slot) return out;
    for (const std::uintptr_t at : c.Naming(static_cast<std::uint32_t>(slot))) {
        const Insn in = code::Decode(at).value();
        if (!code::IndirectCall(in) || !in.IsAbsolute() || static_cast<std::uint32_t>(in.disp) != slot) continue;
        const std::uintptr_t start = StartOf(c, at);
        if (std::find(out.begin(), out.end(), start) == out.end()) out.push_back(start);
    }
    return out;
}

void BaseAndPlayer(const ScriptFunction& health, Core& core) {
    const std::vector<Insn> body = From(health.function, 12);
    for (std::size_t i = 0; i + 1 < body.size(); ++i) {
        int reg = -1;
        const auto base = LoadAbs(body[i], reg);
        if (!base) continue;
        std::int32_t player = 0;
        if (LoadFrom(body[i + 1], reg, player) < 0) continue;
        core.base = *base;
        core.player = player;
        return;
    }
    Fail("GetPlayerHealth at " + Hex(health.function) + " does not read the player off a global as the backend knows it");
}

std::optional<std::int32_t> SetMatrixLocal(std::uintptr_t f) {
    constexpr std::size_t kOpening = 12;
    constexpr std::uint32_t kMatrixDwords = 16;
    const std::vector<Insn> body = From(f, kOpening);
    // The argument, the first one past the return address: [esp + 8] after one
    // push, or [ebp + 8] in a frame.
    constexpr std::int32_t kFirstArgument = 8;
    std::optional<std::int32_t> local;
    bool sourced = false, counted = false, copied = false;
    for (const Insn& in : body) {
        if (!sourced && in.opcode == 0x8B && in.reg == code::kEsi && in.HasMemory() && (in.base == code::kEsp || in.base == code::kEbp) &&
            in.index < 0 && in.disp == kFirstArgument)
            sourced = true;
        else if (sourced && !local && in.opcode == 0x8D && in.reg == code::kEdi && Own(in) && in.mod != 0) local = static_cast<std::int32_t>(in.disp);
        else if (local && !counted && in.opcode == 0xB9 && in.has_imm && in.imm == kMatrixDwords) counted = true;
        else if (counted && !copied && in.opcode == 0xA5) copied = true;
        else if (copied && (code::Call(in) || code::Jump(in))) return local;
        if (code::Ret(in)) break;
    }
    return std::nullopt;
}

const ScriptFunction& Script(const std::map<std::string, ScriptFunction>& scripts, const char* name) {
    const auto it = scripts.find(name);
    if (it == scripts.end()) Fail(std::string("the game registers no script function ") + name + " (or two by that name)");
    return it->second;
}

}  // namespace uht::hpl::found::shape
