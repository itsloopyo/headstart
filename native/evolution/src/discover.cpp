// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace uht::evolution::found {
namespace {

using code::Insn;

// An instruction of the 0F map with this second opcode byte, whatever its prefixes.
bool TwoByte(const Insn& in, unsigned opcode2) { return in.map == 1 && in.opcode2 == opcode2; }

constexpr unsigned kMovapsStore = 0x29;

std::string Hex(std::uintptr_t v) {
    char b[16];
    std::snprintf(b, sizeof(b), "%08X", static_cast<unsigned>(v));
    return b;
}

[[noreturn]] void Fail(const std::string& what) { throw std::runtime_error(what); }

bool Text(const code::Code& c, std::uintptr_t a) { return c.image().text.Holds(a); }
bool Rdata(const code::Code& c, std::uintptr_t a) { return c.image().rdata.Holds(a); }

std::uintptr_t OneString(const code::Code& c, const char* text) {
    const auto at = c.Strings(text);
    if (at.size() != 1) Fail(std::string("\"") + text + "\" is in the image " + std::to_string(at.size()) + " times, not once");
    return at[0];
}

bool PushOf(const Insn& in, std::uintptr_t value) {
    return in.opcode == 0x68 && in.has_imm && static_cast<std::uint32_t>(in.imm) == value;
}

// A store of an xmm register to [base+disp] (movaps), the base not esp.
bool StoresXmmAt(const Insn& in, std::int32_t disp) {
    return TwoByte(in, kMovapsStore) && in.HasMemory() && in.base >= 0 && in.base != code::kEsp && in.index < 0 && in.disp == disp;
}

// The type object a static initialiser registers as "<name>" under
// "<directory>": it pushes the two texts and calls the registration with the
// type object as `this`, and after the call stores the type object's vtable,
// which this returns.
std::uintptr_t TypeVtable(const code::Code& c, const char* name, const char* directory) {
    const std::uintptr_t nameAt = OneString(c, name), dirAt = OneString(c, directory);
    std::vector<std::uintptr_t> found;
    for (const std::uintptr_t at : c.Naming(static_cast<std::uint32_t>(nameAt))) {
        const auto push = code::Decode(at);
        if (!push || !PushOf(*push, nameAt)) continue;
        const auto dir = code::Decode(code::Next(*push));
        if (!dir || !PushOf(*dir, dirAt)) continue;
        const auto ecx = code::Decode(code::Next(*dir));
        if (!ecx || ecx->opcode != 0xB9 || !ecx->has_imm) continue;
        const auto call = code::Decode(code::Next(*ecx));
        if (!call || !code::Call(*call)) continue;
        std::uintptr_t next = code::Next(*call);
        for (int i = 0; i < 12; ++i) {
            const auto in = code::Decode(next);
            if (!in || code::Ret(*in)) break;
            if (in->opcode == 0xC7 && in->IsAbsolute() && static_cast<std::uint32_t>(in->disp) == static_cast<std::uint32_t>(ecx->imm) &&
                in->has_imm && Rdata(c, static_cast<std::uint32_t>(in->imm))) {
                found.push_back(static_cast<std::uint32_t>(in->imm));
                break;
            }
            next = code::Next(*in);
        }
    }
    if (found.size() != 1)
        Fail(std::string("the type \"") + directory + name + "\" is registered " + std::to_string(found.size()) +
             " times with a vtable stored after, not once");
    return found[0];
}

// The class a type makes: its first virtual allocates an instance and calls
// the class's constructor on it, which stores the class's vtable at +0 within
// its first dozen instructions, after its base constructor (FlashInstanceImpl's
// zeroes two registers and loads a float first).
std::uintptr_t InstanceVtable(const code::Code& c, std::uintptr_t typeVtable) {
    const std::uintptr_t factory = code::U32(typeVtable);
    if (!Text(c, factory)) Fail("the type's first virtual at " + Hex(typeVtable) + " is not in the code");
    std::vector<std::uintptr_t> vtables;
    for (const Insn& call : c.Body(factory, 60)) {
        if (!code::Call(call) || !Text(c, call.target)) continue;
        for (const Insn& in : c.Body(call.target, 12)) {
            if (in.opcode == 0xC7 && in.HasMemory() && in.mod == 0 && in.base == code::kEsi && in.index < 0 && in.has_imm &&
                Rdata(c, static_cast<std::uint32_t>(in.imm))) {
                vtables.push_back(static_cast<std::uint32_t>(in.imm));
                break;
            }
        }
        if (!vtables.empty()) break;
    }
    if (vtables.size() != 1) Fail("the type's factory at " + Hex(factory) + " calls no constructor that stores a vtable");
    return vtables[0];
}

// The SWIG wrappers of every script method with this name. SWIG lists each
// method of a class as {name, wrapper}.
std::vector<std::uintptr_t> ScriptWrappers(const code::Code& c, const char* method) {
    const std::uintptr_t nameAt = OneString(c, method);
    std::vector<std::uintptr_t> wrappers;
    for (const code::Range& r : {c.image().rdata, c.image().data})
        for (std::uintptr_t a = r.begin; a + 8 <= r.end; a += 4)
            if (code::U32(a) == nameAt && Text(c, code::U32(a + 4))) wrappers.push_back(code::U32(a + 4));
    return wrappers;
}

// The field of `this` a getter returns, for a getter that only loads a byte
// (`load` 0x8A) or a dword (0x8B) of `this` and returns.
std::optional<std::int32_t> GetterField(std::uintptr_t getter, unsigned load) {
    const auto in = code::Decode(getter);
    if (!in || in->opcode != load || in->reg != code::kEax || !in->HasMemory() || in->base != code::kEcx || in->index >= 0) return std::nullopt;
    const auto ret = code::Decode(code::Next(*in));
    if (!ret || ret->opcode != 0xC3) return std::nullopt;
    return static_cast<std::int32_t>(in->disp);
}

// The field a script method returns, for a method whose wrapper calls a
// getter of `load`'s kind directly.
std::int32_t ScriptField(const code::Code& c, const char* method, unsigned load) {
    std::vector<std::int32_t> found;
    for (const std::uintptr_t wrapper : ScriptWrappers(c, method))
        for (const Insn& call : c.Body(wrapper, 200))
            if (code::Call(call) && Text(c, call.target))
                if (const auto field = GetterField(call.target, load)) found.push_back(*field);
    if (found.size() != 1)
        Fail(std::string("the script method ") + method + " has " + std::to_string(found.size()) + " getters that return one field, not one");
    return found[0];
}

// The field a script method returns, for a method whose wrapper loads a
// vtable slot into a register and calls it, a virtual that, in the class
// with `vtable`, is a getter of `getter`'s kind (see GetterField).
std::int32_t ScriptVirtualField(const code::Code& c, const char* method, std::uintptr_t vtable, unsigned getter) {
    std::vector<std::int32_t> found;
    for (const std::uintptr_t wrapper : ScriptWrappers(c, method)) {
        const std::vector<Insn> body = c.Body(wrapper, 200);
        for (std::size_t i = 0; i + 1 < body.size(); ++i) {
            const Insn& load = body[i];
            const Insn& call = body[i + 1];
            if (load.opcode != 0x8B || !load.HasMemory() || load.base < 0 || load.index >= 0 || load.disp <= 0 || load.disp % 4) continue;
            if (!code::IndirectCall(call) || call.HasMemory() || call.rm != load.reg) continue;
            const std::uintptr_t slot = vtable + static_cast<std::uint32_t>(load.disp);
            if (!Rdata(c, slot) || !Text(c, code::U32(slot))) continue;
            if (const auto field = GetterField(code::U32(slot), getter))
                if (std::find(found.begin(), found.end(), *field) == found.end()) found.push_back(*field);
        }
    }
    if (found.size() != 1)
        Fail(std::string("the script method ") + method + " reaches " + std::to_string(found.size()) +
             " getters through the class's vtable, not one");
    return found[0];
}

bool NamesValue(const std::vector<Insn>& body, std::uint32_t value) {
    // An immediate of 8 or 16 bits names nothing in the image however it is widened: the image lies between 0x10000 and 0xFFFF8000.
    return std::any_of(body.begin(), body.end(), [&](const Insn& in) { return in.has_imm && static_cast<std::uint32_t>(in.imm) == value; });
}

// Every return in the function pops `bytes` of arguments, and there is one.
void Pops(const code::Code& c, std::uintptr_t function, std::uint32_t bytes, const char* what) {
    int returns = 0;
    for (const Insn& in : c.Body(function)) {
        if (!code::Ret(in)) continue;
        const std::uint32_t popped = in.opcode == 0xC3 ? 0u : static_cast<std::uint32_t>(in.imm_raw);
        if (popped != bytes)
            Fail(std::string(what) + " at " + Hex(function) + " returns popping " + std::to_string(popped) + " bytes of arguments, not " +
                 std::to_string(bytes));
        ++returns;
    }
    if (!returns) Fail(std::string(what) + " at " + Hex(function) + " has no return");
}


// The first return in `function` pops `bytes` of arguments. For a short
// function the next one runs on from with no padding between, which Body
// does not stop at.
void FirstReturnPops(const code::Code& c, std::uintptr_t function, std::uint32_t bytes, const char* what) {
    for (const Insn& in : c.Body(function, 40)) {
        if (!code::Ret(in)) continue;
        const std::uint32_t popped = in.opcode == 0xC3 ? 0u : static_cast<std::uint32_t>(in.imm_raw);
        if (popped != bytes)
            Fail(std::string(what) + " at " + Hex(function) + " returns popping " + std::to_string(popped) + " bytes of arguments, not " +
                 std::to_string(bytes));
        return;
    }
    Fail(std::string(what) + " at " + Hex(function) + " has no return in its first 40 instructions");
}

constexpr unsigned kMovapsLoad = 0x28;

// The xmm register an SSE instruction writes, -1 for none: the reg field for
// the loads and arithmetic, the r/m field for the shifts by an immediate.
int XmmWritten(const Insn& in) {
    if (!in.has_modrm || in.map != 1) return -1;
    const unsigned op = in.opcode2;
    if (op == 0x71 || op == 0x72 || op == 0x73) return in.HasMemory() ? -1 : in.rm;
    const bool sse = (op >= 0x10 && op <= 0x7F) || op == 0xC2 || op == 0xC6 || op == 0x38 || op == 0x3A;
    const bool notXmm = op == 0x11 || op == 0x13 || op == 0x17 || (op >= 0x18 && op <= 0x27) || op == 0x29 || op == 0x2B ||
                        op == 0x2C || op == 0x2D || op == 0x2E || op == 0x2F || (op >= 0x30 && op <= 0x37) ||
                        (op >= 0x40 && op <= 0x4F) || op == 0x77 || op == 0x7E || op == 0x7F;
    return sse && !notXmm ? in.reg : -1;
}

// Whether `in` changes the general register `reg`, other than by a mov from
// another register or a lea, which the callers follow themselves.
bool WritesGpr(const Insn& in, int reg) {
    if (code::Call(in) || code::IndirectCall(in)) return reg == code::kEax || reg == code::kEcx || reg == code::kEdx;
    if (in.map == 1) {
        const unsigned op = in.opcode2;
        return in.has_modrm && in.reg == reg &&
               (op == 0xAF || op == 0xB6 || op == 0xB7 || op == 0xBE || op == 0xBF || (op >= 0x40 && op <= 0x4F) || op == 0x2C || op == 0x2D ||
                op == 0x7E);
    }
    const unsigned op = in.opcode;
    if (!in.has_modrm) {
        const bool own = static_cast<int>(op & 7) == reg;
        if ((op >= 0x40 && op <= 0x4F) || (op >= 0x58 && op <= 0x5F) || (op >= 0xB8 && op <= 0xBF)) return own;
        if (op >= 0x91 && op <= 0x97) return own || reg == code::kEax;
        return false;
    }
    if (!in.HasMemory() && in.rm == reg) {
        if (op <= 0x3F && (op & 7) == 1 && op != 0x39) return true;
        if ((op == 0x81 || op == 0x83) && in.reg != 7) return true;
        if (op == 0xC1 || op == 0xD1 || op == 0xD3 || op == 0xC7 || op == 0x87) return true;
        if (op == 0xF7 && (in.reg == 2 || in.reg == 3)) return true;
        if (op == 0xFF && in.reg <= 1) return true;
    }
    if (in.reg == reg) {
        if (op <= 0x3F && (op & 7) == 3 && op != 0x3B) return true;
        if (op == 0x8A || op == 0x8B || op == 0x8D || op == 0x69 || op == 0x6B) return true;
    }
    return false;
}

bool IsLoadFrom(const Insn& in, int base) { return TwoByte(in, kMovapsLoad) && in.HasMemory() && in.base == base && in.index < 0; }

// The field of `base` the movaps store at body[store] copies: the nearest
// earlier SSE instruction that writes the stored register is a movaps load
// from [base+d].
std::optional<std::int32_t> StoredFrom(const std::vector<Insn>& body, std::size_t store, int base) {
    const int xmm = body[store].reg;
    for (std::size_t i = store; i-- > 0;) {
        const Insn& in = body[i];
        if (XmmWritten(in) != xmm) continue;
        if (IsLoadFrom(in, base)) return static_cast<std::int32_t>(in.disp);
        return std::nullopt;
    }
    return std::nullopt;
}

// Four matrix rows copied by consecutive movaps pairs from body[i]: each
// row k loaded from [fromBase+from+k] and stored to [toBase+to+k].
struct RowCopy {
    int fromBase = -1, toBase = -1;
    std::int32_t from = 0, to = 0;
};

std::optional<RowCopy> CopiesRows(const std::vector<Insn>& body, std::size_t i) {
    if (i + 8 > body.size()) return std::nullopt;
    const Insn& firstLoad = body[i];
    const Insn& firstStore = body[i + 1];
    for (std::int32_t k = 0; k < 4; ++k) {
        const Insn& load = body[i + 2 * static_cast<std::size_t>(k)];
        const Insn& store = body[i + 2 * static_cast<std::size_t>(k) + 1];
        if (!TwoByte(load, kMovapsLoad) || !load.HasMemory() || load.index >= 0 || load.base != firstLoad.base ||
            load.disp != firstLoad.disp + 0x10 * k)
            return std::nullopt;
        if (!TwoByte(store, kMovapsStore) || !store.HasMemory() || store.index >= 0 || store.base != firstStore.base || store.base == code::kEsp ||
            store.reg != load.reg || store.disp != firstStore.disp + 0x10 * k)
            return std::nullopt;
    }
    return RowCopy{firstLoad.base, firstStore.base, static_cast<std::int32_t>(firstLoad.disp), static_cast<std::int32_t>(firstStore.disp)};
}

// The field of `self` a movaps store at body[store] copies through a pointer
// to it: the stored register was loaded from [r] by movaps, and r was set
// with `lea r, [self+d]`.
std::optional<std::int32_t> StoredThroughLea(const std::vector<Insn>& body, std::size_t store, int self) {
    for (std::size_t j = store; j-- > 0;) {
        const Insn& load = body[j];
        if (XmmWritten(load) != body[store].reg) continue;
        if (!TwoByte(load, kMovapsLoad) || !load.HasMemory() || load.index >= 0 || load.disp != 0 || load.base == self) return std::nullopt;
        for (std::size_t k = j; k-- > 0;) {
            if (!WritesGpr(body[k], load.base)) continue;
            if (body[k].opcode == 0x8D && body[k].reg == load.base && body[k].HasMemory() && body[k].base == self && body[k].index < 0)
                return static_cast<std::int32_t>(body[k].disp);
            return std::nullopt;
        }
        return std::nullopt;
    }
    return std::nullopt;
}

// The camera's transform handler, by its shape: it calls the world matrix's
// inverse with ecx at the world matrix (`lea r, [this+world]`), copies the
// four rows the call returns (from [eax]) into the view, and copies the
// world's forward, up and right rows into three consecutive axes. In The
// Darkness II's Steam build the world is at +0x70, the view at +0x480 and
// the axes at +0x5C0.
struct Transform {
    int self = -1;
    std::int32_t view = 0, world = 0, axes = 0;
};

std::optional<Transform> TransformShape(const std::vector<Insn>& body) {
    std::vector<Transform> found;
    for (std::size_t i = 1; i < body.size(); ++i) {
        if (!code::Call(body[i - 1])) continue;
        const auto copy = CopiesRows(body, i);
        if (!copy || copy->fromBase != code::kEax || copy->from != 0) continue;
        Transform t;
        t.self = copy->toBase;
        t.view = copy->to;
        std::optional<std::int32_t> world;
        int reg = code::kEcx;
        for (std::size_t j = i - 1; j-- > 0 && !world;) {
            const Insn& in = body[j];
            if (in.opcode == 0x89 && in.has_modrm && !in.HasMemory() && in.rm == reg) {
                reg = in.reg;
                continue;
            }
            if (!WritesGpr(in, reg)) continue;
            if (in.opcode == 0x8D && in.HasMemory() && in.base == t.self && in.index < 0) world = static_cast<std::int32_t>(in.disp);
            else if (in.opcode == 0x8B && !in.HasMemory()) reg = in.rm;
            else break;
        }
        if (!world) continue;
        t.world = *world;
        std::map<std::int32_t, std::int32_t> rows;
        std::set<std::int32_t> rights;
        for (std::size_t s = 0; s < body.size(); ++s) {
            const Insn& in = body[s];
            if (!TwoByte(in, kMovapsStore) || !in.HasMemory() || in.base != t.self || in.index >= 0) continue;
            const auto at = static_cast<std::int32_t>(in.disp);
            if (const auto from = StoredFrom(body, s, t.self)) rows.emplace(at, *from);
            if (const auto through = StoredThroughLea(body, s, t.self); through && *through == t.world) rights.insert(at);
        }
        std::vector<std::int32_t> axes;
        for (const auto& [at, from] : rows) {
            const auto up = rows.find(at + 0x10);
            if (from == t.world + 0x20 && up != rows.end() && up->second == t.world + 0x10 && rights.count(at + 0x20)) axes.push_back(at);
        }
        if (axes.size() != 1) continue;
        t.axes = axes[0];
        found.push_back(t);
    }
    if (found.size() != 1) return std::nullopt;
    return found[0];
}

// The entity's place: between the transform handler's two stores of the
// view's last row it loads one field besides the view, the place it turns
// into that row. +0x30 in The Darkness II's Steam build.
void FindPlace(const code::Code& c, Core& core, int self) {
    const std::vector<Insn> body = c.Body(core.transformed, 400);
    std::vector<std::size_t> lastRow;
    for (std::size_t i = 0; i < body.size(); ++i)
        if (StoresXmmAt(body[i], core.cameraView + 0x30) && body[i].base == self) lastRow.push_back(i);
    if (lastRow.size() != 2)
        Fail("the camera's transform handler at " + Hex(core.transformed) + " stores the view's last row " + std::to_string(lastRow.size()) +
             " times, not twice");
    std::vector<std::int32_t> places;
    for (std::size_t i = lastRow[0] + 1; i < lastRow[1]; ++i) {
        const Insn& in = body[i];
        const auto disp = static_cast<std::int32_t>(in.disp);
        if (IsLoadFrom(in, self) && (disp < core.cameraView || disp >= core.cameraView + 0x40) &&
            std::find(places.begin(), places.end(), disp) == places.end())
            places.push_back(disp);
    }
    if (places.size() != 1)
        Fail("the camera's transform handler at " + Hex(core.transformed) + " loads " + std::to_string(places.size()) +
             " fields besides the view between its stores of the view's last row, not one (the entity's place)");
    core.entityPosition = places[0];
}

// The FOV the update stores after it names the "fov" channel, and the aspect
// its projection builder hands the perspective matrix beside it: the builder
// loads four of the camera's floats and stores them as the arguments, the
// FOV first and the aspect second. +0x5F8 and +0x5F4 in The Darkness II's
// Steam build.
void FindProjection(const code::Code& c, Core& core, const std::vector<std::uintptr_t>& fovNames, int self) {
    const std::vector<Insn> body = c.Body(core.update, 400);
    std::size_t i = 0;
    while (i < body.size() &&
           std::none_of(fovNames.begin(), fovNames.end(), [&](std::uintptr_t s) { return PushOf(body[i], static_cast<std::uint32_t>(s)); }))
        ++i;
    std::optional<std::int32_t> fov;
    for (; i < body.size(); ++i) {
        const Insn& in = body[i];
        // movss (F3 0F 11) to a field of the camera.
        if (TwoByte(in, 0x11) && in.HasMemory() && in.base == self && in.index < 0 && code::Bytes(in.rva) &&
            *static_cast<const std::uint8_t*>(code::Bytes(in.rva)) == 0xF3) {
            fov = static_cast<std::int32_t>(in.disp);
            break;
        }
    }
    if (!fov) Fail("the camera's update at " + Hex(core.update) + " stores no float of the camera after it names the \"fov\" channel");
    std::vector<std::int32_t> aspects;
    for (; i < body.size(); ++i) {
        if (!code::Call(body[i]) || !Text(c, body[i].target)) continue;
        // fld dword [reg+d], then fstp dword [esp+k]: argument k is field d.
        std::vector<std::pair<std::int32_t, std::int32_t>> args;
        std::optional<std::int32_t> loaded;
        for (const Insn& in : c.Body(body[i].target, 60)) {
            if (code::Call(in)) break;
            if (in.opcode == 0xD9 && in.reg == 0 && in.HasMemory() && in.base >= 0 && in.base != code::kEsp && in.base != code::kEbp && in.index < 0)
                loaded = static_cast<std::int32_t>(in.disp);
            else if (in.opcode == 0xD9 && in.reg == 3 && in.HasMemory() && in.base == code::kEsp && in.index < 0 && loaded) {
                args.emplace_back(static_cast<std::int32_t>(in.disp), *loaded);
                loaded.reset();
            }
        }
        const auto arg = [&](std::int32_t k) -> std::optional<std::int32_t> {
            for (const auto& [at, field] : args)
                if (at == k) return field;
            return std::nullopt;
        };
        if (args.size() == 4 && arg(0) == fov && arg(4)) aspects.push_back(*arg(4));
    }
    if (aspects.size() != 1)
        Fail("the camera's update at " + Hex(core.update) + " calls " + std::to_string(aspects.size()) +
             " projection builders that hand on the FOV it stored and an aspect, not one");
    core.cameraFov = *fov;
    core.cameraAspect = aspects[0];
}

// The field a getter hands back as a counted handle: `mov ecx, [ecx+d]`,
// it takes the out pointer, counts a reference at [ecx+4], stores ecx
// through the pointer and returns popping it.
std::optional<std::int32_t> HandleGetterField(const code::Code& c, std::uintptr_t getter) {
    const std::vector<Insn> body = c.Body(getter, 8);
    if (body.size() < 5) return std::nullopt;
    const Insn& load = body[0];
    if (load.opcode != 0x8B || load.reg != code::kEcx || !load.HasMemory() || load.base != code::kEcx || load.index >= 0) return std::nullopt;
    const Insn& out = body[1];
    if (out.opcode != 0x8B || !out.HasMemory() || out.base != code::kEsp || out.index >= 0 || out.disp != 4) return std::nullopt;
    const Insn& count = body[2];
    if (count.opcode != 0xFF || count.reg != 0 || !count.HasMemory() || count.base != code::kEcx || count.index >= 0 || count.disp != 4)
        return std::nullopt;
    const Insn& store = body[3];
    if (store.opcode != 0x89 || store.reg != code::kEcx || !store.HasMemory() || store.base != out.reg || store.index >= 0 || store.disp != 0)
        return std::nullopt;
    if (body[4].opcode != 0xC2 || body[4].imm != 4) return std::nullopt;
    return static_cast<std::int32_t>(load.disp);
}

// The handle the scripts' avatar GetPlayer returns, which its wrapper takes
// from a handle getter. +0x4E4 in The Darkness II's Steam build.
std::int32_t PlayerHandle(const code::Code& c) {
    std::vector<std::int32_t> found;
    for (const std::uintptr_t wrapper : ScriptWrappers(c, "GetPlayer"))
        for (const Insn& call : c.Body(wrapper, 200))
            if (code::Call(call) && Text(c, call.target))
                if (const auto field = HandleGetterField(c, call.target))
                    if (std::find(found.begin(), found.end(), *field) == found.end()) found.push_back(*field);
    if (found.size() != 1) Fail("the script method GetPlayer calls " + std::to_string(found.size()) + " handle getters, not one");
    return found[0];
}

// The posture bit of the scripts' constant PM_AIM, which SWIG registers as
// {1 (an integer), "PM_AIM", value}. The HUD script's zoom test reads that
// bit of the posture modifiers.
// 0 with the reason in `missing` when it is not registered once.
std::uint32_t ZoomBit(const code::Code& c, std::string& missing) {
    const auto names = c.Strings("PM_AIM");
    if (names.size() != 1) {
        missing = "\"PM_AIM\" is in the image " + std::to_string(names.size()) + " times, not once";
        return 0;
    }
    std::vector<std::uint32_t> values;
    for (const code::Range& r : {c.image().rdata, c.image().data})
        for (std::uintptr_t a = r.begin + 4; a + 8 <= r.end; a += 4)
            if (code::U32(a) == names[0] && code::U32(a - 4) == 1) values.push_back(code::U32(a + 4));
    if (values.size() != 1 || values[0] >= 32) {
        missing = "the constant PM_AIM is registered " + std::to_string(values.size()) + " times as an integer, not once below 32";
        return 0;
    }
    return 1u << values[0];
}

// The player vtable offset a FlashInstanceImpl virtual calls on to: it loads
// its player's vtable (`mov r1, [ecx]`), a slot of it (`mov r2, [r1+d]`) and
// calls or jumps to r2.
std::optional<std::int32_t> PlayerSlot(const code::Code& c, std::uintptr_t function) {
    int vtable = -1, slotReg = -1;
    std::int32_t slot = 0;
    for (const Insn& in : c.Body(function, 40)) {
        if (in.opcode == 0x8B && in.HasMemory() && in.base == code::kEcx && in.index < 0 && in.disp == 0 && in.mod == 0) {
            vtable = in.reg;
        } else if (vtable >= 0 && in.opcode == 0x8B && in.HasMemory() && in.base == vtable && in.index < 0) {
            slotReg = in.reg;
            slot = static_cast<std::int32_t>(in.disp);
        } else if (slotReg >= 0 && (code::IndirectCall(in) || code::IndirectJump(in)) && !in.HasMemory() && in.rm == slotReg) {
            return slot;
        }
    }
    return std::nullopt;
}

// The SWIG method table, {name, wrapper} pairs, holding the method `anchor`:
// each method's wrapper by name. Throws when the anchor is not in one table
// once, or a name in it is listed twice.
std::map<std::string, std::uintptr_t> ScriptClass(const code::Code& c, const char* anchor) {
    const std::uintptr_t nameAt = OneString(c, anchor);
    const auto pair = [&](std::uintptr_t a) { return Rdata(c, code::U32(a)) && Text(c, code::U32(a + 4)); };
    std::vector<std::uintptr_t> at;
    for (const code::Range& r : {c.image().rdata, c.image().data})
        for (std::uintptr_t a = r.begin; a + 8 <= r.end; a += 4)
            if (code::U32(a) == nameAt && Text(c, code::U32(a + 4))) at.push_back(a);
    if (at.size() != 1) Fail(std::string("the script method ") + anchor + " is listed " + std::to_string(at.size()) + " times, not once");
    const code::Range& r = c.image().rdata.Holds(at[0]) ? c.image().rdata : c.image().data;
    std::uintptr_t first = at[0];
    while (first >= r.begin + 8 && pair(first - 8)) first -= 8;
    std::map<std::string, std::uintptr_t> methods;
    for (std::uintptr_t a = first; a + 8 <= r.end && pair(a); a += 8) {
        const char* name = static_cast<const char*>(code::Bytes(code::U32(a)));
        if (!methods.emplace(name, code::U32(a + 4)).second)
            Fail(std::string("the script class with ") + anchor + " lists " + name + " twice");
    }
    return methods;
}

std::uintptr_t MethodOf(const std::map<std::string, std::uintptr_t>& methods, const char* name) {
    const auto it = methods.find(name);
    if (it == methods.end()) Fail(std::string("the Flash instance's script class has no ") + name);
    return it->second;
}

// The vtable offsets `function` calls through: `mov r, [base+d]` then, with
// no load into r or other call between, `call r`. With `afterDouble`, only a call whose arguments
// take a double stored by `fstp qword [esp+k]` in the eight instructions
// before the load.
std::vector<std::int32_t> SlotCalls(const code::Code& c, std::uintptr_t function, bool afterDouble) {
    const std::vector<Insn> body = c.Body(function, 400);
    std::vector<std::int32_t> slots;
    for (std::size_t i = 0; i < body.size(); ++i) {
        const Insn& load = body[i];
        if (load.opcode != 0x8B || !load.HasMemory() || load.base < 0 || load.base == code::kEsp || load.index >= 0 || load.disp <= 0 ||
            load.disp % 4)
            continue;
        const auto slot = static_cast<std::int32_t>(load.disp);
        for (std::size_t j = i + 1; j < body.size() && j <= i + 6; ++j) {
            const Insn& in = body[j];
            if (code::IndirectCall(in) && !in.HasMemory() && in.rm == load.reg) {
                bool takesDouble = false;
                for (std::size_t k = i >= 8 ? i - 8 : 0; k < i; ++k)
                    takesDouble |= body[k].opcode == 0xDD && body[k].reg == 3 && body[k].HasMemory() && body[k].base == code::kEsp && body[k].index < 0;
                if ((!afterDouble || takesDouble) && std::find(slots.begin(), slots.end(), slot) == slots.end()) slots.push_back(slot);
                break;
            }
            if (code::Call(in) || ((in.opcode == 0x8B || in.opcode == 0x8D || in.opcode == 0x8A) && in.reg == load.reg)) break;
        }
    }
    return slots;
}

std::int32_t OneSlot(const std::vector<std::int32_t>& slots, const char* what) {
    if (slots.size() != 1) Fail(std::string("the script method ") + what + " calls " + std::to_string(slots.size()) + " virtuals, not one");
    return slots[0];
}

// The stage scale and the screen size ProjectPosition maps the picture onto
// the stage by: each of its two outputs, the stores to [out] and [out+4], is
// a chain that multiplies by a screen size the function converts from an
// int field (cvtsi2ss) and lastly by a float field, the stage scale. Its
// first output is x.
struct Stage {
    std::int32_t scale = 0, size = 0;
};

std::optional<Stage> StageOf(const std::vector<Insn>& body, std::size_t store, int self) {
    constexpr unsigned kMulss = 0x59, kCvtsi2ss = 0x2A;
    // The instruction before `from` that last wrote register r, if any.
    const auto lastWrite = [&](std::size_t from, int r) -> const Insn* {
        for (std::size_t k = from; k-- > 0;)
            if (XmmWritten(body[k]) == r) return &body[k];
        return nullptr;
    };
    const int r = body[store].reg;
    std::optional<std::int32_t> scale;
    std::vector<std::int32_t> sizes;
    for (std::size_t j = store; j-- > 0;) {
        const Insn& in = body[j];
        if (XmmWritten(in) != r) continue;
        if (TwoByte(in, kMulss) && in.HasMemory() && in.base == self && in.index < 0) {
            if (!scale) scale = static_cast<std::int32_t>(in.disp);
        } else if (TwoByte(in, kMulss) && !in.HasMemory()) {
            const Insn* source = lastWrite(j, in.rm);
            if (source && TwoByte(*source, kCvtsi2ss) && source->HasMemory() && source->base == self && source->index < 0)
                sizes.push_back(static_cast<std::int32_t>(source->disp));
        } else if (TwoByte(in, kMovapsLoad) || TwoByte(in, 0x10) || TwoByte(in, kCvtsi2ss) || (TwoByte(in, 0x57) && !in.HasMemory() && in.rm == r)) {
            break;
        }
    }
    if (!scale || sizes.size() != 1) return std::nullopt;
    return Stage{*scale, sizes[0]};
}

void FindStage(const code::Code& c, std::uintptr_t project, Hud& h) {
    const std::vector<Insn> body = c.Body(project, 400);
    int self = -1;
    for (const Insn& in : body)
        if (in.opcode == 0x8B && !in.HasMemory() && in.rm == code::kEcx) {
            self = in.reg;
            break;
        }
    if (self < 0) Fail("the Flash instance's ProjectPosition at " + Hex(project) + " never copies its this pointer");
    std::vector<std::pair<Stage, Stage>> found;
    for (std::size_t i = 0; i < body.size(); ++i) {
        const Insn& x = body[i];
        if (!TwoByte(x, 0x11) || !x.HasMemory() || x.base < 0 || x.base == self || x.index >= 0 || x.disp != 0) continue;
        for (std::size_t j = i + 1; j < body.size() && j <= i + 3; ++j) {
            const Insn& y = body[j];
            if (!TwoByte(y, 0x11) || !y.HasMemory() || y.base != x.base || y.index >= 0 || y.disp != 4) continue;
            const auto sx = StageOf(body, i, self), sy = StageOf(body, j, self);
            if (sx && sy) found.emplace_back(*sx, *sy);
        }
    }
    if (found.size() != 1)
        Fail("the Flash instance's ProjectPosition at " + Hex(project) + " has " + std::to_string(found.size()) +
             " pairs of outputs scaled by a screen size and a stage scale, not one");
    h.scaleX = found[0].first.scale;
    h.width = found[0].first.size;
    h.scaleY = found[0].second.scale;
    h.height = found[0].second.size;
}

// The movie's player a FlashInstanceImpl virtual hands the call on to: its
// first instruction is `mov ecx, [ecx+d]`.
std::optional<std::int32_t> PlayerField(std::uintptr_t function) {
    const auto in = code::Decode(function);
    if (!in || in->opcode != 0x8B || in->reg != code::kEcx || !in->HasMemory() || in->base != code::kEcx || in->index >= 0) return std::nullopt;
    return static_cast<std::int32_t>(in->disp);
}

// The HUD's Flash instance, from the scripts' FlashInstance class: its
// SetVariable (the overload that takes a number), GetVariable and
// ProjectPosition wrappers give the virtuals' vtable offsets (0x9C, 0xB4 and
// 0x110 in The Darkness II's Steam build), which are looked up in
// FlashInstanceImpl's vtable.
Hud FindHud(const code::Code& c) {
    Hud h;
    h.flashVtable = InstanceVtable(c, TypeVtable(c, "FlashInstanceImpl", "/EE/Types/UISys/"));
    const auto methods = ScriptClass(c, "ProjectPosition");
    std::vector<std::int32_t> setSlots;
    const std::uintptr_t setWrapper = MethodOf(methods, "SetVariable");
    for (const Insn& call : c.Body(setWrapper, 200))
        if (code::Call(call) && Text(c, call.target))
            for (const std::int32_t s : SlotCalls(c, call.target, true))
                if (std::find(setSlots.begin(), setSlots.end(), s) == setSlots.end()) setSlots.push_back(s);
    const std::int32_t setSlot = OneSlot(setSlots, "SetVariable (a number)");
    const std::int32_t getSlot = OneSlot(SlotCalls(c, MethodOf(methods, "GetVariable"), false), "GetVariable");
    const std::int32_t projectSlot = OneSlot(SlotCalls(c, MethodOf(methods, "ProjectPosition"), false), "ProjectPosition");
    const auto slot = [&](std::int32_t offset, const char* what) {
        const std::uintptr_t at = h.flashVtable + static_cast<std::uint32_t>(offset);
        if (!Rdata(c, at) || !Text(c, code::U32(at))) Fail(std::string("the Flash instance's vtable has no ") + what + " at +" + Hex(offset));
        return static_cast<std::uintptr_t>(code::U32(at));
    };
    h.setNumber = slot(setSlot, "SetVariable");
    h.getVariable = slot(getSlot, "GetVariable");
    const std::uintptr_t project = slot(projectSlot, "ProjectPosition");
    // SetVariable takes the path and a double; GetVariable the path. Both
    // hand on to the movie's player.
    const std::vector<Insn> set = c.Body(h.setNumber, 40);
    const bool loadsDouble = std::any_of(set.begin(), set.end(), [](const Insn& in) {
        return in.opcode == 0xDD && in.reg == 0 && in.HasMemory() && in.base == code::kEsp && in.disp == 8;
    });
    const auto setPlayer = PlayerField(h.setNumber), getPlayer = PlayerField(h.getVariable);
    if (!setPlayer || !loadsDouble) Fail("the Flash instance's SetVariable at " + Hex(h.setNumber) + " does not hand a double to its player");
    if (getPlayer != setPlayer)
        Fail("the Flash instance's GetVariable at " + Hex(h.getVariable) + " does not ask the player its SetVariable hands on to");
    h.player = *setPlayer;
    FirstReturnPops(c, h.setNumber, 12, "the Flash instance's SetVariable");
    FirstReturnPops(c, h.getVariable, 4, "the Flash instance's GetVariable");
    const auto playerSet = PlayerSlot(c, h.setNumber), playerGet = PlayerSlot(c, h.getVariable);
    if (!playerSet || !playerGet)
        Fail("the Flash instance's SetVariable at " + Hex(h.setNumber) + " or GetVariable at " + Hex(h.getVariable) +
             " does not call on through its player's vtable");
    h.playerSetNumber = *playerSet;
    h.playerGetVariable = *playerGet;
    FindStage(c, project, h);
    h.text = c.image().text;
    h.rdata = c.image().rdata;
    return h;
}

}  // namespace

Found Discover(const code::Code& c) {
    Found f;
    Core& core = f.core;
    core.cameraVtable = InstanceVtable(c, TypeVtable(c, "Camera", "/EE/Types/Engine/"));
    const auto fovNames = c.Strings("fov");
    std::vector<std::pair<std::uintptr_t, Transform>> transforms;
    for (const std::uintptr_t entry : c.Entries(core.cameraVtable)) {
        if (std::any_of(transforms.begin(), transforms.end(), [&](const auto& t) { return t.first == entry; })) continue;
        if (const auto t = TransformShape(c.Body(entry, 400))) transforms.emplace_back(entry, *t);
    }
    if (transforms.size() != 1)
        Fail("the camera's vtable at " + Hex(core.cameraVtable) + " has " + std::to_string(transforms.size()) +
             " virtuals that rebuild the view from the world matrix's inverse and copy its rows into the axes, not one");
    const Transform& t = transforms[0].second;
    core.transformed = transforms[0].first;
    core.cameraView = t.view;
    core.cameraAxes = t.axes;
    core.entityWorld = t.world;
    // The update keeps last frame's view: it copies the view's four rows to
    // another block of the camera, and names the "fov" channel.
    std::vector<std::uintptr_t> updates;
    int updateSelf = -1;
    for (const std::uintptr_t entry : c.Entries(core.cameraVtable)) {
        if (std::find(updates.begin(), updates.end(), entry) != updates.end()) continue;
        const std::vector<Insn> body = c.Body(entry, 400);
        if (std::none_of(fovNames.begin(), fovNames.end(), [&](std::uintptr_t s) { return NamesValue(body, static_cast<std::uint32_t>(s)); }))
            continue;
        for (std::size_t i = 0; i < body.size(); ++i) {
            const auto copy = CopiesRows(body, i);
            if (copy && copy->fromBase == copy->toBase && copy->from == core.cameraView && copy->to != core.cameraView) {
                updates.push_back(entry);
                updateSelf = copy->toBase;
                break;
            }
        }
    }
    if (updates.size() != 1)
        Fail("the camera's vtable at " + Hex(core.cameraVtable) + " has " + std::to_string(updates.size()) +
             " virtuals that keep last frame's view and read the \"fov\" channel, not one");
    core.update = updates[0];
    // The transform handler's first call after it stores the right axis.
    bool stored = false;
    for (const Insn& in : c.Body(core.transformed, 400)) {
        if (StoresXmmAt(in, core.cameraAxes + 0x20) && in.base == t.self) stored = true;
        else if (stored && code::Call(in) && Text(c, in.target)) {
            core.viewProjection = in.target;
            break;
        }
    }
    if (!core.viewProjection) Fail("the camera's transform handler at " + Hex(core.transformed) + " calls nothing after it stores the axes");
    const auto upd = c.Body(core.update, 400);
    if (std::none_of(upd.begin(), upd.end(), [&](const Insn& in) { return code::Call(in) && in.target == core.viewProjection; }))
        Fail("the camera's update at " + Hex(core.update) + " does not call the matrix update " + Hex(core.viewProjection) +
             " its transform handler calls");
    // The hooks take the update as thiscall with one float on the stack and the
    // others with none, so a function that pops anything else is not them.
    Pops(c, core.update, 4, "the camera's update");
    Pops(c, core.transformed, 0, "the camera's transform handler");
    Pops(c, core.viewProjection, 0, "the camera's matrix update");
    FindPlace(c, core, t.self);
    FindProjection(c, core, fovNames, updateSelf);
    f.player.avatarVtable = InstanceVtable(c, TypeVtable(c, "Jackie", "/D2/Types/Game/"));
    f.player.reticleShown = ScriptField(c, "ReticuleIsVisible", 0x8A);
    f.player.posture = ScriptField(c, "GetPostureModifiers", 0x8B);
    f.player.health = ScriptVirtualField(c, "GetHealth", f.player.avatarVtable, 0x8B);
    try {
        const std::uintptr_t human = InstanceVtable(c, TypeVtable(c, "HumanPlayer", "/EE/Types/Engine/"));
        f.player.isLocal = ScriptVirtualField(c, "IsLocal", human, 0x8A);
        f.player.humanPlayerVtable = human;
    } catch (const std::runtime_error& e) {
        f.localMissing = e.what();
    }
    f.player.playerHandle = PlayerHandle(c);
    f.player.zoomBit = ZoomBit(c, f.zoomMissing);
    f.player.vtables = c.image().rdata;
    try {
        f.hud = FindHud(c);
    } catch (const std::runtime_error& e) {
        f.hudMissing = e.what();
    }
    return f;
}

namespace {
Found* g_found = nullptr;
}

const Found& Get() { return *g_found; }
void Install(Found found) { g_found = new Found(std::move(found)); }

}  // namespace uht::evolution::found
