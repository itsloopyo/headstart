// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry1_discovery.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <tuple>

#include "hde/hde32.h"

namespace uht::cry1 {
namespace {

struct Insn {
    std::uintptr_t at = 0;
    hde32s h{};
    unsigned len = 0;
};

bool Decode(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& m, std::uintptr_t at, Insn& out) {
    if (!m.InCode(at)) return false;
    std::uint8_t buf[16]{};
    // An instruction near the end of a section reads short; hde reads at most its length.
    std::size_t n = sizeof buf;
    while (n && !mem.Read(at, buf, n)) --n;
    if (!n) return false;
    out.at = at;
    out.len = hde32_disasm(buf, &out.h);
    return out.len && !(out.h.flags & F_ERROR) && out.len <= n;
}

bool IsRet(const hde32s& h) { return h.opcode == 0xC3 || h.opcode == 0xC2; }
// push r32, push imm8, push imm32 and push r/m32.
bool IsPush(const hde32s& h) {
    return (h.opcode >= 0x50 && h.opcode <= 0x57) || h.opcode == 0x6A || h.opcode == 0x68 ||
           (h.opcode == 0xFF && h.modrm_reg == 6);
}

// `op r/m32` with a [reg+disp32] or [reg+disp8] operand and no index: the base
// register and displacement.
bool BaseDisp(const hde32s& h, int& base, std::int32_t& disp) {
    if (!(h.flags & F_MODRM) || h.modrm_mod == 3 || h.modrm_rm == 4) return false;
    if (h.modrm_mod == 0) {
        if (h.modrm_rm == 5) return false;
        base = h.modrm_rm;
        disp = 0;
        return true;
    }
    base = h.modrm_rm;
    disp = h.modrm_mod == 1 ? static_cast<std::int8_t>(h.disp.disp8) : static_cast<std::int32_t>(h.disp.disp32);
    return true;
}

std::string Hex(std::uintptr_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "0x%llX", static_cast<unsigned long long>(v));
    return b;
}

// Every aligned dword of the module's read-only data, with its address.
template <class F>
void EachReadOnlyDword(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& m, F f) {
    for (const cameraunlock::memory::Range& r : m.readonly) {
        std::vector<std::uint8_t> buf(r.end - r.begin);
        if (buf.size() < 4 || !mem.Read(r.begin, buf.data(), buf.size())) continue;
        for (std::size_t i = 0; i + 4 <= buf.size(); i += 4) {
            std::uint32_t v;
            std::memcpy(&v, &buf[i], 4);
            if (!f(r.begin + i, v)) return;
        }
    }
}

template <class F>
void EachCodeByte(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& m, F f) {
    for (const cameraunlock::memory::Range& r : m.code) {
        std::vector<std::uint8_t> buf(r.end - r.begin);
        if (buf.empty() || !mem.Read(r.begin, buf.data(), buf.size())) continue;
        for (std::size_t i = 0; i < buf.size(); ++i) f(r.begin + i, buf.data() + i, buf.size() - i);
    }
}

// The 32-bit immediate a `81 C1 imm32 E9 rel32` (add ecx, imm32; jmp) or a
// `8D 81 imm32 C3` (lea eax, [ecx+imm32]; ret) carries.
std::optional<std::uint32_t> AddEcxJmp(const cameraunlock::memory::Memory& mem, std::uintptr_t f) {
    std::uint8_t b[7];
    if (!mem.Read(f, b, sizeof b) || b[0] != 0x81 || b[1] != 0xC1 || b[6] != 0xE9) return std::nullopt;
    std::uint32_t v;
    std::memcpy(&v, b + 2, 4);
    return v;
}
std::optional<std::uint32_t> LeaEaxRet(const cameraunlock::memory::Memory& mem, std::uintptr_t f) {
    std::uint8_t b[7];
    if (!mem.Read(f, b, sizeof b) || b[0] != 0x8D || b[1] != 0x81 || b[6] != 0xC3) return std::nullopt;
    std::uint32_t v;
    std::memcpy(&v, b + 2, 4);
    return v;
}
// `8B 81 imm32 C3`: mov eax, [ecx+imm32]; ret.
std::optional<std::uint32_t> MovEaxRet(const cameraunlock::memory::Memory& mem, std::uintptr_t f) {
    std::uint8_t b[7];
    if (!mem.Read(f, b, sizeof b) || b[0] != 0x8B || b[1] != 0x81 || b[6] != 0xC3) return std::nullopt;
    std::uint32_t v;
    std::memcpy(&v, b + 2, 4);
    return v;
}

// Whether the code at `fn`, read straight on to its first return, takes the
// address `[reg+camera]` and loads a float from it in the next instruction.
bool TakesCameraAndReadsIt(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& m, std::uintptr_t fn, std::uint32_t camera) {
    std::uintptr_t at = fn;
    std::optional<int> leaReg;
    for (int i = 0; i < 400; ++i) {
        Insn in;
        if (!Decode(mem, m, at, in)) return false;
        if (leaReg) {
            int base = 0;
            std::int32_t disp = 0;
            // fld dword ptr [reg] (D9 /0)
            if (in.h.opcode == 0xD9 && in.h.modrm_reg == 0 && BaseDisp(in.h, base, disp) && base == *leaReg && disp == 0) return true;
            leaReg.reset();
        }
        if (in.h.opcode == 0x8D) {
            int base = 0;
            std::int32_t disp = 0;
            if (BaseDisp(in.h, base, disp) && static_cast<std::uint32_t>(disp) == camera) leaReg = in.h.modrm_reg;
        }
        if (IsRet(in.h)) return false;
        at += in.len;
    }
    return false;
}

}  // namespace

std::vector<std::uintptr_t> StringPushes(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& m, const std::string& text, bool packed) {
    std::vector<std::uintptr_t> strings;
    const std::size_t n = text.size() + 1;
    for (const cameraunlock::memory::Range& r : m.readonly) {
        std::vector<std::uint8_t> buf(r.end - r.begin);
        if (buf.size() < n || !mem.Read(r.begin, buf.data(), buf.size())) continue;
        for (std::size_t i = 0; i + n <= buf.size(); ++i)
            if ((packed || i == 0 || buf[i - 1] == 0) && std::memcmp(&buf[i], text.c_str(), n) == 0) strings.push_back(r.begin + i);
    }
    std::vector<std::uintptr_t> pushes;
    if (strings.empty()) return pushes;
    EachCodeByte(mem, m, [&](std::uintptr_t at, const std::uint8_t* p, std::size_t left) {
        if (left < 5 || p[0] != 0x68) return;
        std::uint32_t v;
        std::memcpy(&v, p + 1, 4);
        if (std::find(strings.begin(), strings.end(), static_cast<std::uintptr_t>(v)) != strings.end()) pushes.push_back(at);
    });
    return pushes;
}

Found<System> FindSystem(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& m) {
    Found<System> out;
    struct Pair {
        std::uintptr_t at;
        std::uint32_t camera;
    };
    std::vector<Pair> pairs;
    std::uint32_t prev = 0;
    std::uintptr_t prevAt = 0;
    EachReadOnlyDword(mem, m, [&](std::uintptr_t at, std::uint32_t v) {
        if (prevAt + 4 == at && m.InCode(prev) && m.InCode(v)) {
            const auto set = AddEcxJmp(mem, prev);
            const auto get = LeaEaxRet(mem, v);
            if (set && get && *set == *get && *set > 0 && *set < 0x100000) pairs.push_back({prevAt, *set});
        }
        prev = v;
        prevAt = at;
        return true;
    });
    if (pairs.size() != 1) {
        out.why = "found " + std::to_string(pairs.size()) + " SetViewCamera/GetViewCamera pairs, not one";
        return out;
    }
    const Pair pair = pairs.front();

    // The vtable starts where a constructor stores it: `mov dword ptr [reg], imm32`.
    // Every such store also marks where another class's vtable starts, which ends
    // this one's getter scan below.
    std::uintptr_t vtable = 0;
    std::vector<std::uintptr_t> stored;
    EachCodeByte(mem, m, [&](std::uintptr_t, const std::uint8_t* p, std::size_t left) {
        if (left < 6 || p[0] != 0xC7 || p[1] > 0x07 || p[1] == 0x04 || p[1] == 0x05) return;
        std::uint32_t v;
        std::memcpy(&v, p + 2, 4);
        if (v > pair.at && v - pair.at < 0x1000) stored.push_back(v);
        if (v <= pair.at && pair.at - v < 0x400 && v > vtable) vtable = v;
    });
    std::uintptr_t nextVtable = vtable + 0x1000;
    for (const std::uintptr_t v : stored)
        if (v < nextVtable) nextVtable = v;
    if (!vtable) {
        out.why = "no constructor stores a vtable at or below the view camera pair at " + Hex(pair.at);
        return out;
    }
    for (std::uintptr_t at = vtable; at <= pair.at + 4; at += 4) {
        const std::uintptr_t f = mem.Ptr(at);
        if (!m.InCode(f)) {
            out.why = "the vtable at " + Hex(vtable) + " has a non-code entry at +" + Hex(at - vtable);
            return out;
        }
    }

    System s;
    s.vtable = vtable;
    s.setViewCameraSlot = static_cast<std::uint32_t>(pair.at - vtable);
    s.cameraOffset = pair.camera;
    std::vector<std::uint32_t> renders;
    for (std::uint32_t slot = 0; slot < s.setViewCameraSlot; slot += 4)
        if (TakesCameraAndReadsIt(mem, m, mem.Ptr(vtable + slot), pair.camera)) renders.push_back(slot);
    if (renders.size() != 1) {
        out.why = std::to_string(renders.size()) + " slots before the pair take the view camera and read it, not one";
        return out;
    }
    s.renderSlot = renders.front();
    s.render = mem.Ptr(vtable + s.renderSlot);
    // The getters, up to where the vtable's entries stop being code or the next
    // vtable a constructor stores starts.
    for (std::uintptr_t at = vtable; at < nextVtable; at += 4) {
        const std::uintptr_t f = mem.Ptr(at);
        if (!m.InCode(f)) break;
        if (const auto field = MovEaxRet(mem, f)) {
            s.getterFields.push_back(*field);
            s.getterSlots.emplace_back(static_cast<std::uint32_t>(at - vtable), *field);
        }
    }
    std::sort(s.getterFields.begin(), s.getterFields.end());
    s.getterFields.erase(std::unique(s.getterFields.begin(), s.getterFields.end()), s.getterFields.end());
    out.value = s;
    return out;
}

namespace {

// The first `call dword ptr [eax+disp32]` within the instructions after the
// push of a binding's own name, called on the object `mov ecx, [r32+0x10]`
// took from the binding (its IGame).
std::optional<std::uint32_t> BindingCallSlot(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& m, std::uintptr_t push) {
    std::uintptr_t at = push;
    bool gameInEcx = false;
    for (int i = 0; i < 60; ++i) {
        Insn in;
        if (!Decode(mem, m, at, in)) return std::nullopt;
        int base = 0;
        std::int32_t disp = 0;
        if (in.h.opcode == 0x8B && in.h.modrm_reg == 1 && BaseDisp(in.h, base, disp) && disp == 0x10) gameInEcx = true;
        if (in.h.opcode == 0xFF && in.h.modrm_reg == 2 && in.h.modrm_mod == 2 && in.h.modrm_rm == 0 && gameInEcx)
            return in.h.disp.disp32;
        at += in.len;
    }
    return std::nullopt;
}

}  // namespace

Found<GameSlots> FindGameSlots(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& m) {
    Found<GameSlots> out;
    GameSlots g;
    const std::pair<const char*, std::uint32_t*> wanted[] = {{"CScriptObjectGame::IsInMenu", &g.isInMenu},
                                                             {"CScriptObjectGame::IsMultiplayer", &g.isMultiplayer}};
    for (const auto& [name, slot] : wanted) {
        const auto pushes = StringPushes(mem, m, name);
        if (pushes.size() != 1) {
            out.why = std::string(name) + " is pushed " + std::to_string(pushes.size()) + " times, not once";
            return out;
        }
        const auto s = BindingCallSlot(mem, m, pushes.front());
        if (!s || *s >= 0x1000 || (*s & 3)) {
            out.why = std::string(name) + " makes no IGame call after naming itself";
            return out;
        }
        *slot = *s;
    }
    out.value = g;
    return out;
}

Found<Script> FindScript(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& m) {
    Found<Script> out;
    const auto pushes = StringPushes(mem, m, "__script_buffer__");
    if (pushes.size() != 1) {
        out.why = "\"__script_buffer__\" is pushed " + std::to_string(pushes.size()) + " times, not once";
        return out;
    }
    // ExecuteBuffer opens with `push esi` and then names its chunk; the code
    // before it ends a function (`ret` or `ret imm16`).
    const std::uintptr_t start = pushes.front() - 1;
    std::uint8_t b[4]{};
    if (!mem.Read(start - 3, b, sizeof b) || b[3] != 0x56 || !(b[2] == 0xC3 || b[0] == 0xC2)) {
        out.why = "the function naming \"__script_buffer__\" does not open with push esi after a return";
        return out;
    }
    out.value = Script{start};
    return out;
}

Found<RayHit> FindRayHit(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& m) {
    Found<RayHit> out;
    const auto names = [&](const char* text) { return StringPushes(mem, m, text); };
    const std::vector<std::uintptr_t> posPushes = names("pos"), normalPushes = names("normal"), distPushes = names("dist");
    const auto among = [](const std::vector<std::uintptr_t>& v, std::uintptr_t at) { return std::find(v.begin(), v.end(), at) != v.end(); };
    std::vector<std::uint32_t> found;
    for (const std::uintptr_t pos : posPushes) {
        std::uintptr_t at = pos;
        std::optional<int> lastReg, normalReg;
        std::optional<std::int32_t> distDisp;
        for (int i = 0; i < 40; ++i) {
            Insn insn;
            if (!Decode(mem, m, at, insn) || IsRet(insn.h)) break;
            int base = 0;
            std::int32_t disp = 0;
            if (insn.h.opcode >= 0x50 && insn.h.opcode <= 0x57) {
                lastReg = insn.h.opcode - 0x50;
            } else if (insn.h.opcode == 0x68 && among(normalPushes, at)) {
                if (!lastReg || normalReg) break;
                normalReg = lastReg;
            } else if (normalReg && insn.h.opcode == 0xD9 && insn.h.modrm_reg == 0 && BaseDisp(insn.h, base, disp) &&
                       base == *normalReg) {
                // fld dword [reg+disp]: the distance, at the hit's start.
                distDisp = disp;
            } else if (insn.h.opcode == 0x68 && among(distPushes, at)) {
                if (normalReg && distDisp && *distDisp < 0 && *distDisp >= -0x40 && *distDisp % 4 == 0)
                    found.push_back(static_cast<std::uint32_t>(-*distDisp));
                break;
            }
            at += insn.len;
        }
    }
    if (found.size() != 1) {
        out.why = "System:RayWorldIntersection's pos, normal and dist pushes give " + std::to_string(found.size()) +
                  " places for a ray hit's normal, not one";
        return out;
    }
    out.value = RayHit{found.front()};
    return out;
}

Found<Physics> FindPhysics(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& m) {
    Found<Physics> out;
    const auto pushes = StringPushes(mem, m, "CScriptObjectSystem::RayTraceCheck");
    if (pushes.size() != 1) {
        out.why = "CScriptObjectSystem::RayTraceCheck is pushed " + std::to_string(pushes.size()) + " times, not once";
        return out;
    }
    std::uintptr_t at = pushes.front();
    std::optional<std::uint32_t> lastImm8, objtypes, flags;
    for (int i = 0; i < 300; ++i) {
        Insn in;
        if (!Decode(mem, m, at, in)) break;
        // The object types are a small mask of the ent_ bits with the terrain's
        // (0x100) among them; any other imm32 is not this call's.
        if (in.h.opcode == 0x68 && lastImm8 && !objtypes && (in.h.imm.imm32 & 0x100) && in.h.imm.imm32 <= 0x1FF) {
            // The objtypes are pushed last of the integers, straight after the flags.
            objtypes = in.h.imm.imm32;
            flags = lastImm8;
        }
        if (objtypes && in.h.opcode == 0xFF && in.h.modrm_reg == 2 && in.h.modrm_rm == 0 && in.h.modrm_mod == 1) {
            out.value = Physics{static_cast<std::uint8_t>(in.h.disp.disp8), *objtypes, *flags};
            return out;
        }
        if (IsRet(in.h)) break;
        // The flags are the push before the objtypes. The compiler puts loads
        // and x87 stores between the two, so only another push drops them.
        if (IsPush(in.h)) {
            lastImm8.reset();
            // push imm8 sign-extends.
            if (in.h.opcode == 0x6A) lastImm8 = static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int8_t>(in.h.imm.imm8)));
        }
        at += in.len;
    }
    out.why = "RayTraceCheck makes no physical world call after pushing its ray's object types";
    return out;
}

namespace {

// `call dword ptr [reg+disp8]` (FF /2, mod 1, no SIB): the register and slot.
bool CallSlot8(const hde32s& h, int& reg, std::uint32_t& slot) {
    if (h.opcode != 0xFF || !(h.flags & F_MODRM) || h.modrm_reg != 2 || h.modrm_mod != 1 || h.modrm_rm == 4) return false;
    reg = h.modrm_rm;
    slot = static_cast<std::uint8_t>(h.disp.disp8);
    return true;
}

// The slot of the first `call [reg+disp8]` from `at` on, before a return.
std::optional<std::uint32_t> FirstCallSlot(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& m, std::uintptr_t at) {
    for (int i = 0; i < 20; ++i) {
        Insn in;
        if (!Decode(mem, m, at, in) || IsRet(in.h)) return std::nullopt;
        int reg = 0;
        std::uint32_t slot = 0;
        if (CallSlot8(in.h, reg, slot)) return slot;
        at += in.len;
    }
    return std::nullopt;
}

}  // namespace

Found<Console> FindConsole(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& m) {
    Found<Console> out;
    const auto pushes = StringPushes(mem, m, "GetVariable invalid variable name \"%s\": no such variable found");
    if (pushes.size() != 1) {
        out.why = "Game:GetVariable's unknown-name error is pushed " + std::to_string(pushes.size()) + " times, not once";
        return out;
    }
    const std::uintptr_t error = pushes.front();
    // The binding's start: the nearest `push ebp; mov ebp, esp` before the
    // error whose instructions, read straight on, arrive at it.
    std::vector<std::uint32_t> calls;
    bool started = false;
    for (std::uintptr_t start = error - 3; start + 0x400 > error && start > m.base; --start) {
        std::uint8_t b[3]{};
        if (!mem.Read(start, b, sizeof b) || b[0] != 0x55 || b[1] != 0x8B || b[2] != 0xEC) continue;
        calls.clear();
        std::uintptr_t at = start;
        while (at < error) {
            Insn in;
            if (!Decode(mem, m, at, in)) break;
            int reg = 0;
            std::uint32_t slot = 0;
            if (CallSlot8(in.h, reg, slot)) calls.push_back(slot);
            at += in.len;
        }
        if (at == error) {
            started = true;
            break;
        }
    }
    if (!started || calls.size() < 2) {
        out.why = "Game:GetVariable's code before its unknown-name error does not read as a function asking for the console and a variable";
        return out;
    }
    Console c;
    c.systemConsoleSlot = calls[calls.size() - 2];
    c.getCVarSlot = calls.back();
    // After the error: the variable's type, then `dec eax; je` for 1 and 2,
    // `dec eax; jne` past 3, and each type's value getter first in its branch.
    std::uintptr_t at = error;
    bool typed = false;
    for (int i = 0; i < 40 && !typed; ++i) {
        Insn in;
        if (!Decode(mem, m, at, in)) break;
        int reg = 0;
        std::uint32_t slot = 0;
        if (CallSlot8(in.h, reg, slot)) {
            c.typeSlot = slot;
            typed = true;
        }
        at += in.len;
    }
    std::optional<std::uintptr_t> branch[2];
    for (int k = 0; typed && k < 3; ++k) {
        Insn dec, jump;
        if (!Decode(mem, m, at, dec) || dec.h.opcode != 0x48 || !Decode(mem, m, at + dec.len, jump)) {
            typed = false;
            break;
        }
        const std::uintptr_t next = at + dec.len + jump.len;
        if (k < 2) {
            if (jump.h.opcode == 0x74) branch[k] = next + static_cast<std::int8_t>(jump.h.imm.imm8);
            else if (jump.h.opcode == 0x0F && jump.h.opcode2 == 0x84) branch[k] = next + static_cast<std::int32_t>(jump.h.imm.imm32);
            else typed = false;
        } else if (!(jump.h.opcode == 0x75 || (jump.h.opcode == 0x0F && jump.h.opcode2 == 0x85))) {
            typed = false;
        }
        at = next;
    }
    const auto i = typed ? FirstCallSlot(mem, m, *branch[0]) : std::nullopt;
    const auto f = typed ? FirstCallSlot(mem, m, *branch[1]) : std::nullopt;
    const auto s = typed ? FirstCallSlot(mem, m, at) : std::nullopt;
    if (!i || !f || !s) {
        out.why = "Game:GetVariable does not switch on the variable's type with a getter for each of its three types";
        return out;
    }
    c.intSlot = *i;
    c.floatSlot = *f;
    c.stringSlot = *s;
    out.value = c;
    return out;
}

Found<Flashlight> FindFlashlight(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& m) {
    Found<Flashlight> out;
    const auto pushes = StringPushes(mem, m, "CPlayer::ProceedFLight", true);
    if (pushes.size() != 1) {
        out.why = "CPlayer::ProceedFLight is pushed " + std::to_string(pushes.size()) + " times, not once";
        return out;
    }
    Flashlight f;
    std::optional<std::uint32_t> lastSlot, slotAtPush;
    int sincePush = -1;
    std::uintptr_t at = pushes.front();
    for (int i = 0; i < 800 && !f.addLightSlot; ++i) {
        Insn in;
        if (!Decode(mem, m, at, in) || IsRet(in.h)) break;
        const hde32s& h = in.h;
        // add edi, imm32 (81 /0): the first is the projector angles' offset.
        if (!f.projectorAngles && h.opcode == 0x81 && h.modrm_mod == 3 && h.modrm_reg == 0 && h.modrm_rm == 7)
            f.projectorAngles = h.imm.imm32;
        int reg = 0;
        std::uint32_t slot = 0;
        if (CallSlot8(h, reg, slot)) lastSlot = slot;
        if (sincePush >= 0) ++sincePush;
        if (sincePush > 3) sincePush = -1;
        // push dword ptr [ebx+disp32], the light, last of the call's four.
        if (h.opcode == 0xFF && h.modrm_reg == 6 && h.modrm_mod == 2 && h.modrm_rm == 3) {
            sincePush = 0;
            slotAtPush = lastSlot;
        }
        // call dword ptr [edx+disp32] on the 3D engine.
        if (sincePush > 0 && slotAtPush && h.opcode == 0xFF && h.modrm_reg == 2 && h.modrm_mod == 2 && h.modrm_rm == 2) {
            f.addLightSlot = h.disp.disp32;
            f.addLightReturn = in.at + in.len;
            f.system3DEngineSlot = *slotAtPush;
        }
        at += in.len;
    }
    if (!f.addLightSlot || !f.projectorAngles || f.projectorAngles > 0x1000 || f.addLightSlot > 0x1000 || (f.addLightSlot & 3) ||
        f.system3DEngineSlot > 0x1000) {
        out.why = "CPlayer::ProceedFLight does not write a projector's angles and hand its light to the 3D engine";
        return out;
    }
    out.value = f;
    return out;
}

Found<EntitySlots> FindEntitySlots(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& m) {
    Found<EntitySlots> out;
    // ISystem slot -> the slots called with an id after it, one per call site.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> sites;
    for (const cameraunlock::memory::Range& r : m.code) {
        std::vector<std::uint8_t> buf(r.end - r.begin + 16);
        if (buf.size() <= 16 || !mem.Read(r.begin, buf.data(), r.end - r.begin)) continue;
        const std::size_t size = r.end - r.begin;
        // A straight sweep: data in the code may throw it off for a few
        // instructions, and a site must still match the whole pattern.
        std::vector<std::pair<std::size_t, hde32s>> insns;
        for (std::size_t i = 0; i < size;) {
            hde32s h{};
            const unsigned len = hde32_disasm(&buf[i], &h);
            if (!len || (h.flags & F_ERROR)) {
                ++i;
                continue;
            }
            insns.emplace_back(i, h);
            i += len;
        }
        for (std::size_t k = 0; k < insns.size(); ++k) {
            const hde32s& c = insns[k].second;
            // call dword ptr [reg+disp8 or disp32], no SIB.
            if (c.opcode != 0xFF || !(c.flags & F_MODRM) || c.modrm_reg != 2 || c.modrm_rm == 4 ||
                (c.modrm_mod != 1 && c.modrm_mod != 2))
                continue;
            const std::uint32_t systemSlot = c.modrm_mod == 1 ? static_cast<std::uint8_t>(c.disp.disp8) : c.disp.disp32;
            bool word = false, thisFromResult = false;
            for (std::size_t n = k + 1; n < insns.size() && n <= k + 8; ++n) {
                const hde32s& h = insns[n].second;
                if (IsRet(h) || h.opcode == 0xE9 || h.opcode == 0xEB || h.opcode == 0xE8) break;
                if ((h.p_66 && h.opcode == 0x8B) || (h.opcode == 0x0F && h.opcode2 == 0xB7)) word = true;
                if (h.opcode == 0x8B && (h.flags & F_MODRM) && h.modrm_mod == 3 && h.modrm_reg == 1)
                    thisFromResult = true;
                int reg = 0;
                std::uint32_t slot = 0;
                if (CallSlot8(h, reg, slot)) {
                    // A lookup's answer is read straight after (`mov r, eax`,
                    // `cmp eax, r`, `test eax, eax`, a store of eax); a call
                    // that answers nothing, a removal, is not counted.
                    const hde32s* next = n + 1 < insns.size() ? &insns[n + 1].second : nullptr;
                    const bool readsAnswer =
                        next && (next->flags & F_MODRM) &&
                        ((next->opcode == 0x8B && next->modrm_mod == 3 && next->modrm_rm == 0) ||
                         ((next->opcode == 0x89 || next->opcode == 0x85 || next->opcode == 0x3B || next->opcode == 0x39) &&
                          next->modrm_reg == 0));
                    if (word && thisFromResult && readsAnswer) sites.emplace_back(systemSlot, slot);
                    break;
                }
                if (h.opcode == 0xFF && (h.flags & F_MODRM) && h.modrm_reg == 2) break;
            }
        }
    }
    std::sort(sites.begin(), sites.end());
    // Each ISystem slot whose sites all call one slot, at three sites or more.
    for (std::size_t i = 0; i < sites.size();) {
        std::size_t j = i;
        bool agree = true;
        while (j < sites.size() && sites[j].first == sites[i].first) {
            agree = agree && sites[j].second == sites[i].second;
            ++j;
        }
        if (agree && j - i >= 3) {
            if (!out.value) out.value.emplace();
            out.value->idCalls.push_back(sites[i]);
        }
        i = j;
    }
    if (!out.value) out.why = "no ISystem getter's object is called with an entity id at one slot from three places or more";
    return out;
}

namespace {

// `call dword ptr [reg+disp32]` (FF /2, mod 2, no SIB): the slot.
bool CallSlot32(const hde32s& h, std::uint32_t& slot) {
    if (h.opcode != 0xFF || !(h.flags & F_MODRM) || h.modrm_reg != 2 || h.modrm_mod != 2 || h.modrm_rm == 4) return false;
    slot = h.disp.disp32;
    return true;
}

// SetCamera's view matrix, FOV and projection ratio offsets, read straight on
// from `fn` to its first return.
std::optional<NearPass> ReadSetCamera(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& m, std::uintptr_t fn) {
    NearPass p;
    std::optional<std::int32_t> matrix;
    int sinceLea = -1;
    bool count = false;
    std::optional<Insn> prev;
    std::uintptr_t at = fn;
    for (int i = 0; i < 120; ++i) {
        Insn in;
        if (!Decode(mem, m, at, in) || IsRet(in.h)) break;
        const hde32s& h = in.h;
        int base = 0;
        std::int32_t disp = 0;
        // lea esi, [reg+disp32]
        if (h.opcode == 0x8D && h.modrm_reg == 6 && h.modrm_mod == 2 && BaseDisp(h, base, disp)) {
            matrix = disp;
            sinceLea = 0;
            count = false;
        } else if (sinceLea >= 0 && ++sinceLea > 5) {
            sinceLea = -1;
        }
        if (sinceLea >= 0 && h.opcode == 0xB9 && h.imm.imm32 == 0x10) count = true;
        if (sinceLea >= 0 && count && h.p_rep == 0xF3 && h.opcode == 0xA5 && !p.viewMatrix && matrix && *matrix > 0)
            p.viewMatrix = static_cast<std::uint32_t>(*matrix);
        // fld dword [reg+disp8], then fmul dword [the same reg+disp8]
        int prevBase = 0, mulBase = 0;
        std::int32_t prevDisp = 0, mulDisp = 0;
        if (!p.fov && prev && prev->h.opcode == 0xD9 && prev->h.modrm_reg == 0 && prev->h.modrm_mod == 1 &&
            BaseDisp(prev->h, prevBase, prevDisp) && h.opcode == 0xD8 && h.modrm_reg == 1 && h.modrm_mod == 1 &&
            BaseDisp(h, mulBase, mulDisp) && mulBase == prevBase && prevDisp > 0 && mulDisp > 0) {
            p.fov = static_cast<std::uint32_t>(prevDisp);
            p.projRatio = static_cast<std::uint32_t>(mulDisp);
        }
        prev = in;
        at += in.len;
    }
    if (!p.viewMatrix || !p.fov) return std::nullopt;
    p.setCamera = fn;
    return p;
}

}  // namespace

Found<NearPass> FindNearPass(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& m) {
    Found<NearPass> out;
    std::vector<NearPass> sites;
    for (const cameraunlock::memory::Range& r : m.code) {
        const std::size_t size = r.end - r.begin;
        std::vector<std::uint8_t> buf(size + 16);
        if (!size || !mem.Read(r.begin, buf.data(), size)) continue;
        // A sliding window of decoded instructions: the renderer's code is
        // over a megabyte, too much to hold decoded in a 32-bit game.
        struct At {
            std::uintptr_t at = 0;
            hde32s h{};
            unsigned len = 0;
        };
        constexpr std::size_t kWindow = 24, kRing = 64;
        std::vector<At> ring(kRing);
        std::size_t n = 0;
        const auto insn = [&](std::size_t j) -> const At& { return ring[j % kRing]; };
        const auto examine = [&](std::size_t k) {
            const hde32s& mul = insn(k).h;
            // fmul dword ptr [abs] after fld dword ptr [esp+disp], with no x87
            // instruction between (Far Cry's D3D9 renderer loads a register there).
            if (k == 0 || mul.opcode != 0xD8 || mul.modrm_reg != 1 || mul.modrm_mod != 0 || mul.modrm_rm != 5) return;
            bool loaded = false;
            for (std::size_t j = k; j-- > 0 && k - j <= 3;) {
                const hde32s& ld = insn(j).h;
                if (ld.opcode < 0xD8 || ld.opcode > 0xDF) continue;
                loaded = ld.opcode == 0xD9 && ld.modrm_reg == 0 && ld.modrm_mod != 0 && ld.modrm_mod != 3 && ld.modrm_rm == 4 &&
                         (ld.flags & F_SIB) && ld.sib_base == 4;
                break;
            }
            if (!loaded) return;
            float scale = 0;
            if (!mem.Get(mul.disp.disp32, scale) || !(scale > 0.1f && scale < 1.0f)) return;
            bool nearPlane = false, farPlane = false;
            std::optional<std::uint32_t> get;
            for (std::size_t j = k > kWindow ? k - kWindow : 0; j < n && j <= k + kWindow; ++j) {
                const hde32s& h = insn(j).h;
                if (h.opcode == 0xC7 && (h.flags & F_MODRM) && h.modrm_reg == 0 && h.modrm_mod != 3) {
                    nearPlane = nearPlane || h.imm.imm32 == 0x3C23D70A;
                    farPlane = farPlane || h.imm.imm32 == 0x42200000;
                }
                std::uint32_t slot = 0;
                if (j + 1 < k && CallSlot32(h, slot)) get = slot;
            }
            if (!nearPlane || !farPlane || !get) return;
            for (std::size_t j = k + 1; j < n && j <= k + 16; ++j) {
                std::uint32_t slot = 0;
                if (IsRet(insn(j).h)) break;
                if (!CallSlot32(insn(j).h, slot)) continue;
                NearPass p;
                p.getCameraSlot = *get;
                p.setCameraSlot = slot;
                p.setCameraReturn = insn(j).at + insn(j).len;
                p.fovScale = scale;
                sites.push_back(p);
                break;
            }
        };
        for (std::size_t i = 0; i < size;) {
            hde32s h{};
            const unsigned len = hde32_disasm(&buf[i], &h);
            if (!len || (h.flags & F_ERROR)) {
                ++i;
                continue;
            }
            ring[n % kRing] = {r.begin + i, h, len};
            ++n;
            i += len;
            if (n > kWindow) examine(n - 1 - kWindow);
        }
        for (std::size_t k = n > kWindow ? n - kWindow : 0; k < n; ++k) examine(k);
    }
    if (sites.size() != 1) {
        out.why = std::to_string(sites.size()) + " places scale a camera's FOV and give it a 1 cm near and 40 m far plane before "
                  "handing it to the renderer, not one";
        return out;
    }
    NearPass p = sites.front();
    if (p.getCameraSlot > 0x1000 || p.setCameraSlot > 0x1000 || (p.getCameraSlot & 3) || (p.setCameraSlot & 3) ||
        p.getCameraSlot == p.setCameraSlot) {
        out.why = "the near pass's GetCamera and SetCamera slots read " + Hex(p.getCameraSlot) + " and " + Hex(p.setCameraSlot);
        return out;
    }
    // SetCamera: the entry `setCamera - getCamera` bytes from a GetCamera in
    // a vtable, whose code reads like SetCamera. A base class's pure entry does
    // not.
    const std::int64_t delta = static_cast<std::int64_t>(p.getCameraSlot) - static_cast<std::int64_t>(p.setCameraSlot);
    std::vector<NearPass> found;
    EachReadOnlyDword(mem, m, [&](std::uintptr_t at, std::uint32_t v) {
        if (!m.InCode(v)) return true;
        const std::uintptr_t get = mem.Ptr(static_cast<std::uintptr_t>(static_cast<std::int64_t>(at) + delta));
        if (!m.InCode(get) || !LeaEaxRet(mem, get)) return true;
        const auto read = ReadSetCamera(mem, m, v);
        if (!read) return true;
        if (std::none_of(found.begin(), found.end(), [&](const NearPass& f) { return f.setCamera == v; })) found.push_back(*read);
        return true;
    });
    if (found.size() != 1) {
        out.why = std::to_string(found.size()) + " functions beside a GetCamera in the renderer's vtables load a view matrix and "
                  "build a projection from the FOV, not one";
        return out;
    }
    p.setCamera = found.front().setCamera;
    p.viewMatrix = found.front().viewMatrix;
    p.fov = found.front().fov;
    p.projRatio = found.front().projRatio;
    out.value = p;
    return out;
}

Found<CameraLayout> FindCameraLayout(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& m) {
    Found<CameraLayout> out;
    // The same layout found twice (Update inlined or kept twice) is one answer.
    std::set<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t>> sites;
    constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
    for (const cameraunlock::memory::Range& r : m.code) {
        const std::size_t size = r.end - r.begin;
        std::vector<std::uint8_t> buf(size + 16);
        if (!size || !mem.Read(r.begin, buf.data(), size)) continue;
        struct At {
            hde32s h{};
        };
        // kReach: the last place load looked at may be followed by its fchs three later.
        constexpr std::size_t kBack = 30, kAhead = 80, kReach = kAhead + 3, kRing = 256;
        std::vector<At> ring(kRing);
        std::size_t n = 0;
        const auto insn = [&](std::size_t j) -> const hde32s& { return ring[j % kRing].h; };
        // fld/fstp dword ptr [reg+disp] into an object, no index and not through
        // esp or ebp (the stack's): the register and the displacement.
        const auto x87 = [](const hde32s& h, std::uint8_t op, std::uint8_t reg, int& base, std::int32_t& disp) {
            constexpr int kEsp = 4, kEbp = 5;
            return h.opcode == op && (h.flags & F_MODRM) && h.modrm_reg == reg && BaseDisp(h, base, disp) && base != kEsp &&
                   base != kEbp && disp >= 0;
        };
        const auto examine = [&](std::size_t k) {
            const hde32s& mul = insn(k);
            // fmul dword ptr [abs] by a degree in radians.
            if (mul.opcode != 0xD8 || !(mul.flags & F_MODRM) || mul.modrm_reg != 1 || mul.modrm_mod != 0 || mul.modrm_rm != 5) return;
            float scale = 0;
            if (!mem.Get(mul.disp.disp32, scale) || std::fabs(scale - kDegToRad) > 1e-7) return;
            std::map<int, std::set<std::int32_t>> loaded;
            for (std::size_t j = k > 12 ? k - 12 : 0; j < k; ++j) {
                int base = 0;
                std::int32_t disp = 0;
                if (x87(insn(j), 0xD9, 0, base, disp)) loaded[base].insert(disp);
            }
            for (const auto& [base, disps] : loaded)
                for (const std::int32_t a : disps) {
                    if (!disps.count(a + 4) || !disps.count(a + 8)) continue;
                    // The viewport size handed in, int to float: fild [esp+arg]; fstp
                    // [base+field], by the argument's place on the stack.
                    std::map<std::int32_t, std::int32_t> stored;
                    for (std::size_t j = k > kBack ? k - kBack : 0; j + 1 < k; ++j) {
                        int sb = 0;
                        std::int32_t sd = 0;
                        const hde32s& load = insn(j);
                        const bool fromStack = load.opcode == 0xDB && (load.flags & F_MODRM) && load.modrm_reg == 0 &&
                                               load.modrm_mod != 3 && load.modrm_rm == 4 && (load.flags & F_SIB) && load.sib_base == 4 &&
                                               load.sib_index == 4;
                        const std::int32_t arg = load.modrm_mod == 1   ? static_cast<std::int8_t>(load.disp.disp8)
                                                 : load.modrm_mod == 2 ? static_cast<std::int32_t>(load.disp.disp32)
                                                                       : 0;
                        if (fromStack && x87(insn(j + 1), 0xD9, 3, sb, sd) && sb == base) stored[arg] = sd;
                    }
                    // The place, negated for the view matrix: fld [base+p], fchs within three.
                    std::set<std::int32_t> negated;
                    for (std::size_t j = k + 1; j < n && j <= k + kAhead; ++j) {
                        int b = 0;
                        std::int32_t d = 0;
                        if (!x87(insn(j), 0xD9, 0, b, d) || b != base) continue;
                        for (std::size_t f = j + 1; f < n && f <= j + 3; ++f)
                            if (insn(f).opcode == 0xD9 && insn(f).modrm == 0xE0) {
                                negated.insert(d);
                                break;
                            }
                    }
                    if (stored.size() != 2) continue;
                    const std::int32_t width = stored.begin()->second, height = stored.rbegin()->second;
                    std::optional<std::int32_t> place;
                    for (const std::int32_t p : negated)
                        if (negated.count(p + 4) && negated.count(p + 8)) place = place ? std::optional<std::int32_t>{-1} : p;
                    if (!place || *place < 0) continue;
                    // Place, angles and viewport are fields of their own, none inside another.
                    const auto apart = [](std::int32_t x, std::int32_t xn, std::int32_t y, std::int32_t yn) { return x + xn <= y || y + yn <= x; };
                    if (!apart(*place, 12, a, 12) || !apart(width, 4, height, 4) || !apart(*place, 12, width, 4) ||
                        !apart(*place, 12, height, 4) || !apart(a, 12, width, 4) || !apart(a, 12, height, 4))
                        continue;
                    sites.insert({static_cast<std::uint32_t>(*place), static_cast<std::uint32_t>(a), static_cast<std::uint32_t>(width),
                                  static_cast<std::uint32_t>(height)});
                }
        };
        for (std::size_t i = 0; i < size;) {
            hde32s h{};
            const unsigned len = hde32_disasm(&buf[i], &h);
            if (!len || (h.flags & F_ERROR)) {
                ++i;
                continue;
            }
            ring[n % kRing] = {h};
            ++n;
            i += len;
            if (n > kReach) examine(n - 1 - kReach);
        }
        for (std::size_t k = n > kReach ? n - kReach : 0; k < n; ++k) examine(k);
    }
    if (sites.size() != 1) {
        out.why = std::to_string(sites.size()) + " places in the 3D engine store the viewport size into a camera, turn three "
                  "of its angles from degrees to radians and negate its place, not one (CCamera::Update)";
        return out;
    }
    const auto& [position, angles, width, height] = *sites.begin();
    out.value = CameraLayout{position, angles, width, height};
    return out;
}

}  // namespace uht::cry1
