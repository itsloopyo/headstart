// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <set>
#include <stdexcept>

namespace uht::aurora::found {
namespace {

using code::Insn;

// How far before its anchor a module's block may start.
constexpr std::uintptr_t kModuleReach = 0x4000;
// The camera's draw is a long function.
constexpr std::size_t kDrawBody = 4000;

std::string Hex(std::uintptr_t v) {
    char b[16];
    std::snprintf(b, sizeof(b), "%08X", static_cast<unsigned>(v));
    return b;
}

[[noreturn]] void Fail(const std::string& what) { throw std::runtime_error(what); }

bool PushImm(const Insn& in) { return in.opcode == 0x68 && in.has_imm; }
bool PushReg(const Insn& in) { return in.opcode >= 0x50 && in.opcode <= 0x57; }

// [ecx + disp] with nothing else.
bool OnEcx(const Insn& in) { return in.HasMemory() && in.base == code::kEcx && in.index < 0; }

std::string ReadText(const code::Code& c, std::uintptr_t at, std::size_t max = 120) {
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

// The pushes of the string `text`, wherever it is in the image. The linker
// packs some names straight after a constant with no NUL before them
// (NWCANIMBASE_CREATURE_BODY after a double), so any copy counts whatever
// byte comes before it.
std::vector<std::uintptr_t> PushesOf(const code::Code& c, const std::string& text) {
    std::vector<std::uintptr_t> copies;
    const std::size_t n = text.size() + 1;
    for (const code::Range& r : {c.image().rdata, c.image().data}) {
        const auto* p = static_cast<const char*>(code::Bytes(r.begin));
        for (std::uintptr_t o = 0; o + n <= r.end - r.begin; ++o)
            if (std::memcmp(p + o, text.c_str(), n) == 0) copies.push_back(r.begin + o);
    }
    std::vector<std::uintptr_t> out;
    for (const std::uintptr_t s : copies)
        for (const std::uintptr_t at : c.Naming(static_cast<std::uint32_t>(s)))
            if (PushImm(code::Decode(at).value())) out.push_back(at);
    std::sort(out.begin(), out.end());
    return out;
}

// After a push at `at`: `push reg; call target`, the call's target, or 0.
std::uintptr_t CallAfterPushes(std::uintptr_t at) {
    const std::optional<Insn> reg = code::Decode(code::Next(code::Decode(at).value()));
    if (!reg || !PushReg(*reg)) return 0;
    const std::optional<Insn> call = code::Decode(code::Next(*reg));
    return call && code::Call(*call) ? call->target : 0;
}

// The number tolua++ registers as the Lua constant `name`: the registration
// loads it on the FPU, stores it as the double argument, pushes the name and
// the Lua state and calls tolua_constant (whose address it also gives back in
// `registrar`). Loaded with fldz, fld1 or fld qword [address].
double LuaConstant(const code::Code& c, const std::string& name, std::uintptr_t& registrar) {
    std::vector<double> values;
    for (const std::uintptr_t push : PushesOf(c, name)) {
        const std::uintptr_t call = CallAfterPushes(push);
        if (!call) continue;
        const std::vector<Insn> before = c.Before(push, 3);
        if (before.empty()) continue;
        const Insn& store = before.back();
        if (store.opcode != 0xDD || store.reg != 3 || !store.HasMemory() || store.base != code::kEsp || store.index >= 0 || store.disp != 0) continue;
        std::optional<double> value;
        for (std::size_t i = before.size() - 1; i-- > 0 && !value;) {
            const Insn& in = before[i];
            if (in.opcode == 0xD9 && in.has_modrm && in.mod == 3 && in.reg == 5 && in.rm == 6) value = 0.0;
            else if (in.opcode == 0xD9 && in.has_modrm && in.mod == 3 && in.reg == 5 && in.rm == 0) value = 1.0;
            else if (in.opcode == 0xDD && in.reg == 0 && in.IsAbsolute()) value = *static_cast<const double*>(code::Bytes(static_cast<std::uint32_t>(in.disp)));
            else if (in.opcode == 0xD9 || in.opcode == 0xDD || in.opcode == 0xDB || in.opcode == 0xDF) break;
        }
        if (!value) continue;
        if (registrar && registrar != call) Fail("the Lua constants " + name + " and the one before are registered by different functions");
        registrar = call;
        values.push_back(*value);
    }
    if (values.size() != 1) Fail("the Lua constant " + name + " is registered with a number " + std::to_string(values.size()) + " times, not once");
    return values[0];
}

// The instructions of a function from its start, stopping at its first return.
std::vector<Insn> UpToRet(std::uintptr_t at, std::size_t n) {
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

// `<op> reg, [ecx + disp]; ret`: the displacement, when the function is that.
std::optional<std::int32_t> OneReadThenRet(std::uintptr_t f, unsigned op, int reg) {
    const std::vector<Insn> body = UpToRet(f, 3);
    if (body.size() != 2 || !code::Ret(body[1])) return std::nullopt;
    const Insn& in = body[0];
    if (in.opcode != op || !OnEcx(in) || (reg >= 0 && in.reg != reg)) return std::nullopt;
    return static_cast<std::int32_t>(in.disp);
}

// The first `mov [ecx + disp], reg` in a function, up to its first return.
std::optional<std::int32_t> FirstStoreOnEcx(std::uintptr_t f) {
    for (const Insn& in : UpToRet(f, 60))
        if (in.opcode == 0x89 && OnEcx(in)) return static_cast<std::int32_t>(in.disp);
    return std::nullopt;
}

// The first `fld dword [ecx + disp]` in a function, up to its first return.
std::optional<std::int32_t> FirstFldOnEcx(std::uintptr_t f) {
    for (const Insn& in : UpToRet(f, 20))
        if (in.opcode == 0xD9 && in.reg == 0 && OnEcx(in)) return static_cast<std::int32_t>(in.disp);
    return std::nullopt;
}

// The registers that hold `this` somewhere in a member: ecx, and each one a
// `mov r, ecx` copies it to.
std::set<int> ThisRegisters(const std::vector<Insn>& body) {
    std::set<int> out{code::kEcx};
    for (const Insn& in : body) {
        if (in.mod != 3) continue;
        if (in.opcode == 0x8B && in.rm == code::kEcx) out.insert(in.reg);
        if (in.opcode == 0x89 && in.reg == code::kEcx) out.insert(in.rm);
    }
    return out;
}

// [this + disp] for a `disp` in [from, from + size).
bool OnThis(const Insn& in, const std::set<int>& self, std::int32_t from, std::int32_t size) {
    return in.HasMemory() && in.index < 0 && self.count(in.base) && in.disp >= from && in.disp < from + size;
}

bool StoresAt(std::uintptr_t f, std::int32_t disp) {
    for (const Insn& in : UpToRet(f, 60))
        if (in.opcode == 0x89 && OnEcx(in) && in.disp == disp) return true;
    return false;
}

// A member function and the dwords it takes off the stack, read off its
// returns. Throws when it has none, or two that disagree.
// The detours pass a member's result back in eax and edx, so one that hands a
// float back on the x87 stack (an fld, fld1 or fldz within a few instructions
// before a return) is refused.
Member MemberAt(const code::Code& c, std::uintptr_t f, const std::string& what) {
    std::optional<int> args;
    const std::vector<Insn> body = c.Body(f, kDrawBody);
    for (std::size_t i = 0; i < body.size(); ++i) {
        const Insn& in = body[i];
        if (!code::Ret(in)) continue;
        for (std::size_t j = i >= 4 ? i - 4 : 0; j < i; ++j) {
            const Insn& x = body[j];
            const bool fld = (x.opcode == 0xD9 && x.HasMemory() && x.reg == 0) || (x.opcode == 0xDD && x.HasMemory() && x.reg == 0) ||
                             (x.opcode == 0xD9 && x.mod == 3 && x.reg == 5 && (x.rm == 0 || x.rm == 6));
            if (fld) Fail(what + " at " + Hex(f) + " hands a float back on the x87 stack, which the backend's detours do not pass through");
        }
        const int n = in.opcode == 0xC2 ? static_cast<int>(in.imm_raw) / 4 : 0;
        if (args && *args != n) Fail(what + " at " + Hex(f) + " returns popping both " + std::to_string(*args * 4) + " and " + std::to_string(n * 4) + " bytes");
        args = n;
    }
    if (!args) Fail(what + " at " + Hex(f) + " has no return the backend can read");
    return {f, *args};
}

// The vtable offset `f` calls through on the object at `field` of its own:
// `mov r1, [b + field]; mov r2, [r1]; mov r3, [r2 + slot]; call r3`.
std::optional<std::int32_t> CallOnField(const code::Code& c, std::uintptr_t f, std::int32_t field) {
    const std::vector<Insn> body = c.Body(f, kDrawBody);
    const std::set<int> self = ThisRegisters(body);
    for (std::size_t i = 0; i + 3 < body.size(); ++i) {
        const Insn& object = body[i];
        if (object.opcode != 0x8B || !OnThis(object, self, field, 1)) continue;
        const Insn& vtable = body[i + 1];
        const Insn& slot = body[i + 2];
        const Insn& call = body[i + 3];
        if (vtable.opcode != 0x8B || !vtable.HasMemory() || vtable.base != object.reg || vtable.disp != 0 || vtable.index >= 0) continue;
        if (slot.opcode != 0x8B || !slot.HasMemory() || slot.base != vtable.reg || slot.index >= 0) continue;
        if (code::IndirectCall(call) && call.mod == 3 && call.rm == slot.reg) return static_cast<std::int32_t>(slot.disp);
    }
    return std::nullopt;
}

std::uintptr_t Wrapper(const Module& m, const std::string& name) {
    const auto it = m.find(name);
    if (it == m.end()) Fail("the tolua++ module registers no " + name);
    return it->second;
}

// The vtables in .rdata: each run of pointers into .text that follows
// something that is not one, at least `minEntries` long.
std::vector<std::uintptr_t> VtableRuns(const code::Code& c, std::size_t minEntries) {
    const code::Image& im = c.image();
    std::vector<std::uintptr_t> out;
    for (std::uintptr_t at = im.rdata.begin + 4; at + 4 <= im.rdata.end;) {
        if (!im.text.Holds(code::U32(at)) || im.text.Holds(code::U32(at - 4))) {
            at += 4;
            continue;
        }
        std::size_t n = 0;
        while (at + 4 * (n + 1) <= im.rdata.end && im.text.Holds(code::U32(at + 4 * n))) ++n;
        if (n >= minEntries) out.push_back(at);
        at += 4 * n;
    }
    return out;
}

// The function a camera's code calls with its orientation (`lea r, [b +
// orientation]` within a few instructions before the call) from the most of
// its virtual members, and those members.
void ViewFromPose(const code::Code& c, const std::vector<std::uintptr_t>& entries, Camera& cam) {
    std::map<std::uintptr_t, std::set<std::uintptr_t>> by;
    for (const std::uintptr_t e : entries) {
        const std::vector<Insn> body = c.Body(e, kDrawBody);
        for (std::size_t i = 0; i < body.size(); ++i) {
            const Insn& lea = body[i];
            if (lea.opcode != 0x8D || !lea.HasMemory() || lea.base < 0 || lea.base == code::kEsp || lea.index >= 0 || lea.disp != cam.orientation) continue;
            for (std::size_t j = i + 1; j < body.size() && j <= i + 6; ++j)
                if (code::Call(body[j])) {
                    by[body[j].target].insert(e);
                    break;
                }
        }
    }
    std::uintptr_t best = 0;
    std::size_t most = 0, tie = 0;
    for (const auto& [target, from] : by) {
        if (from.size() > most) {
            tie = most;
            most = from.size();
            best = target;
        } else if (from.size() == most) {
            tie = most;
        }
    }
    if (most < 2 || tie == most) Fail("no one function builds the view from the camera's orientation in more of its members than any other");
    cam.viewFromPose = best;
    for (const std::uintptr_t e : entries) {
        const std::vector<Insn> body = c.Body(e, kDrawBody);
        if (!std::any_of(body.begin(), body.end(), [best](const Insn& in) { return code::Call(in) && in.target == best; })) continue;
        if (std::any_of(cam.draws.begin(), cam.draws.end(), [e](const Member& m) { return m.at == e; })) continue;
        cam.draws.push_back(MemberAt(c, e, "a draw of the camera"));
    }
}

// A load from memory: mov (8B, 8A), movzx and movsx of a byte (0F B6, 0F BE),
// fld (D9 /0) and fild of a dword (DB /0).
bool Load(const Insn& in) {
    if (!in.HasMemory()) return false;
    return in.opcode == 0x8B || in.opcode == 0x8A || (in.map == 1 && (in.opcode2 == 0xB6 || in.opcode2 == 0xBE)) ||
           ((in.opcode == 0xD9 || in.opcode == 0xDB) && in.reg == 0);
}

// The first field a wrapper reads off the object it was handed: tolua++
// leaves `self` in edi, and the wrapper reads [edi + offset].
std::int32_t FieldOf(const code::Code& c, std::uintptr_t wrapper, const std::string& what) {
    for (const Insn& in : c.Body(wrapper, 300))
        if (Load(in) && in.base == code::kEdi && in.index < 0 && in.disp > 0) return static_cast<std::int32_t>(in.disp);
    Fail("the wrapper of " + what + " at " + Hex(wrapper) + " reads no field of its object");
}

// The member function a wrapper calls on its object: the first direct call
// right after `mov ecx, r`.
std::uintptr_t NativeOf(const code::Code& c, std::uintptr_t wrapper, const std::string& what) {
    const std::vector<Insn> body = c.Body(wrapper, 300);
    for (std::size_t i = 1; i < body.size(); ++i) {
        const Insn& prev = body[i - 1];
        const bool toEcx = prev.mod == 3 && ((prev.opcode == 0x8B && prev.reg == code::kEcx) || (prev.opcode == 0x89 && prev.rm == code::kEcx));
        if (code::Call(body[i]) && toEcx) return body[i].target;
    }
    Fail("the wrapper of " + what + " at " + Hex(wrapper) + " calls no member function of its object");
}

// What a small getter reads, as a path from its object: pointer loads
// through ecx or eax, a jump on to another getter, and the field it ends on
// (a load, a byte load, or a compare of a dword with zero).
Path PathOf(std::uintptr_t getter, const std::string& what) {
    Path out;
    std::uintptr_t at = getter;
    int object = code::kEcx;
    for (int i = 0; i < 12; ++i) {
        const std::optional<Insn> decoded = code::Decode(at);
        if (!decoded) break;
        const Insn& in = *decoded;
        if ((in.opcode == 0x33 || in.opcode == 0x31) && in.mod == 3 && in.reg == in.rm) {  // xor r, r
            at = code::Next(in);
            continue;
        }
        const bool own = in.HasMemory() && in.base == object && in.index < 0;
        if (in.opcode == 0x8B && own) {
            const std::optional<Insn> next = code::Decode(code::Next(in));
            out.push_back(static_cast<std::int32_t>(in.disp));
            if (!next) break;
            if (code::Ret(*next)) return out;
            if (in.reg == code::kEcx && next->opcode == 0xE9) {  // mov ecx, [ecx + a]; jmp getter
                at = next->target;
                object = code::kEcx;
                continue;
            }
            if (next->opcode == 0x8B && next->HasMemory() && next->base == in.reg) {
                object = in.reg;
                at = next->rva;
                continue;
            }
            break;
        }
        if ((in.opcode == 0x8A || in.opcode == 0x39) && own) {  // mov r8, [ecx + a] / cmp [ecx + a], r
            out.push_back(static_cast<std::int32_t>(in.disp));
            return out;
        }
        break;
    }
    Fail("the getter of " + what + " at " + Hex(getter) + " is not a chain of fields the backend reads");
}

Path NativePath(const code::Code& c, const Module& m, const std::string& name) {
    const auto it = m.find(name);
    if (it == m.end()) Fail("no registration of " + name);
    return PathOf(NativeOf(c, it->second, name), name);
}

// The variable the game registers with its console under `name`: of the
// pushes of the name, the one right after a push of an address in .data.
std::uintptr_t ConsoleVariable(const code::Code& c, const std::string& name) {
    std::vector<std::uintptr_t> found;
    for (const std::uintptr_t at : PushesOf(c, name)) {
        const std::optional<Insn> variable = c.Previous(at);
        if (variable && PushImm(*variable) && c.image().data.Holds(static_cast<std::uint32_t>(variable->imm)))
            found.push_back(static_cast<std::uint32_t>(variable->imm));
    }
    if (found.size() != 1)
        Fail("\"" + name + "\" is pushed after the address of a variable " + std::to_string(found.size()) + " times, not once");
    return found[0];
}

// Whether the function at `fn` stores a register to the global at `global`;
// for a thunk (`mov ecx, [ecx + d]; jmp f`), whether f does.
bool Stores(const code::Code& c, std::uintptr_t fn, std::uintptr_t global) {
    const std::optional<Insn> first = code::Decode(fn);
    const std::optional<Insn> second = first ? code::Decode(code::Next(*first)) : std::nullopt;
    const bool thunk = first && second && first->opcode == 0x8B && first->reg == code::kEcx && OnEcx(*first) && second->opcode == 0xE9;
    for (const Insn& in : c.Body(thunk ? second->target : fn, 300))
        if (in.opcode == 0x89 && in.IsAbsolute() && static_cast<std::uint32_t>(in.disp) == global) return true;
    return false;
}

// The global the client app is read from: before the calls to `getter`,
// `mov r, [global]; mov ecx, [r + app]`, the pair most of them use.
void AppGlobal(const code::Code& c, std::uintptr_t getter, Client& client) {
    std::map<std::pair<std::uintptr_t, std::int32_t>, int> votes;
    for (const std::uintptr_t call : c.CallsTo(getter)) {
        const std::vector<Insn> before = c.Before(call, 4);
        for (std::size_t i = 0; i + 1 < before.size(); ++i) {
            const Insn& load = before[i];
            int reg = -1;
            std::uintptr_t global = 0;
            if (load.opcode == 0x8B && load.IsAbsolute()) {
                reg = load.reg;
                global = static_cast<std::uint32_t>(load.disp);
            } else if (load.opcode == 0xA1 && load.has_imm) {
                reg = code::kEax;
                global = static_cast<std::uint32_t>(load.imm);
            } else {
                continue;
            }
            for (std::size_t j = i + 1; j < before.size(); ++j) {
                const Insn& app = before[j];
                if (app.opcode == 0x8B && app.reg == code::kEcx && app.HasMemory() && app.base == reg && app.index < 0) {
                    ++votes[{global, static_cast<std::int32_t>(app.disp)}];
                    break;
                }
            }
        }
    }
    int most = 0, next = 0;
    for (const auto& [where, n] : votes)
        if (n > most) {
            next = most;
            most = n;
            client.manager = where.first;
            client.app = where.second;
        } else if (n > next) {
            next = n;
        }
    if (most < 3) Fail("no global the client app is read from before its GetModule (" + std::to_string(most) + " calls agree)");
    if (next == most) Fail("two globals the client app is read from before its GetModule are read as often (" + std::to_string(most) + " calls each)");
}

}  // namespace

int LuaInt(const code::Code& c, const std::string& name, std::uintptr_t& registrar) {
    const double v = LuaConstant(c, name, registrar);
    if (v != static_cast<int>(v)) Fail("the Lua constant " + name + " is " + std::to_string(v) + ", not a whole number");
    return static_cast<int>(v);
}

Module Registrations(const code::Code& c, const std::string& name, const std::string& anchor) {
    const std::vector<std::uintptr_t> anchors = PushesOf(c, anchor);
    if (anchors.size() != 1) Fail("\"" + anchor + "\" is pushed " + std::to_string(anchors.size()) + " times, not once");
    const std::uintptr_t registrar = CallAfterPushes(anchors[0]);
    if (!registrar) Fail("\"" + anchor + "\" at " + Hex(anchors[0]) + " is not registered as tolua++ registers a function");
    // The module's block starts after the last push of its name before the
    // anchor that is handed to a call other than the registrar (tolua_beginmodule).
    std::uintptr_t begin = 0, beginModule = 0;
    for (const std::uintptr_t at : PushesOf(c, name)) {
        if (at >= anchors[0] || anchors[0] - at > kModuleReach) continue;
        const std::uintptr_t call = CallAfterPushes(at);
        if (call && call != registrar) {
            begin = at;
            beginModule = call;
        }
    }
    if (!begin) Fail("no tolua++ module \"" + name + "\" begins before \"" + anchor + "\"");
    // Its functions are registered up to the next module's begin; constants
    // and variables between them go through other calls and are passed over.
    Module out;
    std::uintptr_t at = code::Next(code::Decode(code::Next(code::Decode(code::Next(code::Decode(begin).value())).value())).value());
    std::uintptr_t function = 0, text = 0;
    for (int i = 0; i < 8000; ++i) {
        const std::optional<Insn> decoded = code::Decode(at);
        if (!decoded || code::Ret(*decoded)) break;
        const Insn& in = *decoded;
        if (PushImm(in)) {
            if (c.image().text.Holds(static_cast<std::uint32_t>(in.imm))) function = static_cast<std::uint32_t>(in.imm);
            else text = static_cast<std::uint32_t>(in.imm);
        }
        if (code::Call(in) && in.target == beginModule) break;
        if (code::Call(in) && in.target == registrar && function && text) {
            std::string method = ReadText(c, text);
            if (!method.empty()) {
                // Overloads after the first are "name#2", "name#3" and on.
                const std::string first = method;
                for (int n = 2; out.count(method); ++n) method = first + "#" + std::to_string(n);
                out.emplace(method, function);
            }
        }
        if (code::Call(in) || code::IndirectCall(in)) function = text = 0;
        at = code::Next(in);
    }
    if (!out.count(anchor)) Fail("the tolua++ module \"" + name + "\" read from " + Hex(begin) + " does not hold \"" + anchor + "\"");
    return out;
}

std::int32_t SlotOf(const code::Code& c, std::uintptr_t wrapper, const std::string& what) {
    const std::vector<Insn> body = c.Body(wrapper, 400);
    for (std::size_t i = 0; i < body.size(); ++i) {
        const Insn& in = body[i];
        if (in.opcode != 0x8B || !in.HasMemory() || in.base < 0 || in.base == code::kEsp || in.base == code::kEbp || in.index >= 0 || in.mod == 0) continue;
        // The arguments are pushed between the load and the call.
        for (std::size_t j = i + 1; j < body.size() && j <= i + 12; ++j) {
            const Insn& call = body[j];
            if (code::IndirectCall(call) && call.mod == 3 && call.rm == in.reg) return static_cast<std::int32_t>(in.disp);
            if (code::Call(call) || code::IndirectCall(call) || ((call.opcode == 0x8B || call.opcode == 0x8D) && call.reg == in.reg)) break;
        }
    }
    Fail("the wrapper of " + what + " at " + Hex(wrapper) + " calls no virtual member");
}

int PopsOf(std::uintptr_t fn) {
    std::uintptr_t at = fn;
    for (int i = 0; i < 4000; ++i) {
        const std::optional<Insn> in = code::Decode(at);
        if (!in || code::Int3(*in)) return -1;
        if (code::Ret(*in)) return in->opcode == 0xC2 ? static_cast<int>(in->imm_raw) / 4 : 0;
        at = code::Jump(*in) ? in->target : code::Next(*in);
    }
    return -1;
}

Found Discover(const code::Code& c) {
    const Module m = Registrations(c, "CAurCamera", "GetViewAngle");
    const std::int32_t getScene = SlotOf(c, Wrapper(m, "GetScene"), "GetScene");
    const std::int32_t setPosition = SlotOf(c, Wrapper(m, "SetPosition"), "SetPosition");
    const std::int32_t setOrientation = SlotOf(c, Wrapper(m, "SetOrientation"), "SetOrientation");
    const std::int32_t getPosition = SlotOf(c, Wrapper(m, "GetPosition"), "GetPosition");
    const std::int32_t getAspect = SlotOf(c, Wrapper(m, "GetAspect"), "GetAspect");
    const std::int32_t mapToScreen = SlotOf(c, Wrapper(m, "MapToScreen"), "MapToScreen");
    const std::int32_t mapFromScreen = SlotOf(c, Wrapper(m, "MapFromScreen"), "MapFromScreen");
    const std::int32_t mapFromScreen2 = SlotOf(c, Wrapper(m, "MapFromScreen#2"), "MapFromScreen");
    const std::int32_t mouseDir = SlotOf(c, Wrapper(m, "MouseDir"), "MouseDir");
    const std::int32_t hitCheck = SlotOf(c, Wrapper(m, "HitCheck"), "HitCheck");
    const std::int32_t getClipDist = SlotOf(c, Wrapper(m, "GetClipDist"), "GetClipDist");
    const std::int32_t getViewAngle = SlotOf(c, Wrapper(m, "GetViewAngle"), "GetViewAngle");
    const std::int32_t slots[] = {getScene, setPosition, setOrientation, getPosition, getAspect, mapToScreen, mapFromScreen,
                                  mapFromScreen2, mouseDir, hitCheck, getClipDist, getViewAngle};
    for (const std::int32_t s : slots)
        if (s < 0 || s % 4) Fail("a CAurCamera wrapper calls through vtable offset " + std::to_string(s));
    const std::int32_t last = *std::max_element(std::begin(slots), std::end(slots));

    // The camera's vtable: GetPosition hands back the address of a field,
    // GetViewAngle loads a float field, and SetPosition stores into the field
    // GetPosition hands back.
    Found f;
    Camera& cam = f.camera;
    std::vector<std::uintptr_t> matches;
    for (const std::uintptr_t vt : VtableRuns(c, static_cast<std::size_t>(last / 4 + 1))) {
        const auto pos = OneReadThenRet(code::U32(vt + getPosition), 0x8D, code::kEax);
        const auto fov = OneReadThenRet(code::U32(vt + getViewAngle), 0xD9, 0);
        if (!pos || !fov || !StoresAt(code::U32(vt + setPosition), *pos)) continue;
        matches.push_back(vt);
        cam.vtable = vt;
        cam.position = *pos;
        cam.fov = *fov;
    }
    if (matches.size() != 1) Fail(std::to_string(matches.size()) + " vtables have CAurCamera's GetPosition, GetViewAngle and SetPosition, not one");
    const std::uintptr_t vt = cam.vtable;
    const auto orientation = FirstStoreOnEcx(code::U32(vt + setOrientation));
    const auto aspect = OneReadThenRet(code::U32(vt + getAspect), 0xD9, 0);
    const auto nearPlane = FirstFldOnEcx(code::U32(vt + getClipDist));
    const auto scene = OneReadThenRet(code::U32(vt + getScene), 0x8B, code::kEax);
    if (!orientation || !aspect || !nearPlane || !scene)
        Fail("the camera's vtable " + Hex(vt) + " does not read as SetOrientation, GetAspect, GetClipDist and GetScene should");
    cam.orientation = *orientation;
    cam.aspect = *aspect;
    cam.nearPlane = *nearPlane;
    cam.scene = *scene;
    // Each read reads the camera's position or orientation, or loads another
    // of the reads out of its own vtable (MapFromScreen in pixels hands on
    // to the one in screen fractions).
    const std::set<std::int32_t> readSlots{mapToScreen, mapFromScreen, mapFromScreen2, mouseDir, hitCheck};
    for (const std::int32_t s : readSlots) {
        const std::uintptr_t read = code::U32(vt + s);
        const std::vector<Insn> body = c.Body(read, kDrawBody);
        const std::set<int> self = ThisRegisters(body);
        bool reads = false;
        for (std::size_t i = 0; i < body.size() && !reads; ++i) {
            const Insn& in = body[i];
            if (in.opcode == 0x8D) continue;
            reads = OnThis(in, self, cam.position, 12) || OnThis(in, self, cam.orientation, 16);
            if (in.opcode != 0x8B || !OnThis(in, self, 0, 1)) continue;
            for (std::size_t j = i + 1; j < body.size() && j <= i + 3 && !reads; ++j)
                reads = body[j].opcode == 0x8B && body[j].HasMemory() && body[j].base == in.reg && body[j].index < 0 && body[j].disp != s &&
                        readSlots.count(static_cast<std::int32_t>(body[j].disp));
        }
        if (!reads)
            Fail("the camera's member at vtable +" + std::to_string(s) + " (" + Hex(read) + ") reads neither its position, its orientation nor another of its reads");
        for (const Member& r : cam.reads)
            if (r.at == read) Fail("two of the camera's reads are the one member at " + Hex(read));
        cam.reads.push_back(MemberAt(c, read, "the camera's member at vtable +" + std::to_string(s)));
    }
    const std::optional<std::int32_t> sceneHit = CallOnField(c, code::U32(vt + hitCheck), cam.scene);
    if (!sceneHit) Fail("the camera's HitCheck at " + Hex(code::U32(vt + hitCheck)) + " sends no ray through its scene");
    cam.sceneHitCheck = *sceneHit;
    std::uintptr_t registrar = 0;
    try {
        std::uintptr_t hitRegistrar = 0;
        const int none = LuaInt(c, "HITSTATUS_NOHIT", hitRegistrar);
        const int geometry = LuaInt(c, "HITSTATUS_STATICGEOMETRY", hitRegistrar);
        if (none == geometry) Fail("the Lua constants HITSTATUS_NOHIT and HITSTATUS_STATICGEOMETRY are both " + std::to_string(none));
        cam.hitNone = none;
        cam.hitGeometry = geometry;
        registrar = hitRegistrar;
    } catch (const std::runtime_error& e) {
        cam.hitWhy = e.what();
    }
    ViewFromPose(c, c.Entries(vt), cam);

    Client& client = f.client;
    const Module app = Registrations(c, "CClientExoApp", "GetActivePauseState");
    const Module gui = Registrations(c, "CGuiInGame", "IsFullScreenPanelActive");
    const Module module = Registrations(c, "CNWCModule", "GetCutSceneType");
    client.module = NativePath(c, app, "GetModule");
    client.pause = NativePath(c, app, "GetActivePauseState");
    client.gui = NativePath(c, app, "GetInGameGui");
    client.fullScreen = NativePath(c, gui, "IsFullScreenPanelActive");
    client.deathMenu = NativePath(c, gui, "IsDeathMenuOpen");
    client.moduleCamera = FieldOf(c, Wrapper(module, "GetCamera"), "CNWCModule's GetCamera");
    client.cutscene = FieldOf(c, Wrapper(module, "GetCutSceneType"), "GetCutSceneType");
    client.cutsceneNone = LuaInt(c, "CST_NONE", registrar);
    client.cutsceneStandard = LuaInt(c, "CST_STANDARD", registrar);
    if (client.cutsceneNone == client.cutsceneStandard)
        Fail("the Lua constants CST_NONE and CST_STANDARD are both " + std::to_string(client.cutsceneNone));
    AppGlobal(c, NativeOf(c, Wrapper(app, "GetModule"), "GetModule"), client);

    try {
        Player p;
        p.creature = NativeOf(c, Wrapper(app, "GetPlayerCreature"), "GetPlayerCreature");
        if (const int pops = PopsOf(p.creature); pops != 0)
            Fail("GetPlayerCreature at " + Hex(p.creature) + " pops " + std::to_string(pops) + " dwords, not none");
        p.model = SlotOf(c, Wrapper(Registrations(c, "CNWCObject", "GetActionInterruptable"), "GetModel"), "CNWCObject's GetModel");
        p.body = LuaInt(c, "NWCANIMBASE_CREATURE_BODY", registrar);
        if (p.body < 0 || p.body > 0xFF) Fail("the Lua constant NWCANIMBASE_CREATURE_BODY is " + std::to_string(p.body) + ", not a byte");
        const Module object = Registrations(c, "CAurObject", "HitCheckPart");
        p.partPosition = SlotOf(c, Wrapper(object, "GetPartPosition"), "CAurObject's GetPartPosition");
        try {
            p.partScale = SlotOf(c, Wrapper(object, "SetPartScale"), "CAurObject's SetPartScale");
        } catch (const std::exception& e) {
            p.partScaleWhy = e.what();
        }
        try {
            p.getOrientation = SlotOf(c, Wrapper(object, "GetOrientation"), "CAurObject's GetOrientation");
            p.setOrientation = SlotOf(c, Wrapper(object, "SetOrientation"), "CAurObject's SetOrientation");
        } catch (const std::exception& e) {
            p.getOrientation = p.setOrientation = 0;
            p.orientationWhy = e.what();
        }
        f.player.value = p;
    } catch (const std::exception& e) {
        f.player.why = e.what();
    }

    try {
        CameraMode mode;
        mode.switchMode = NativeOf(c, Wrapper(app, "SwitchCameraMode"), "SwitchCameraMode");
        if (const int pops = PopsOf(mode.switchMode); pops != 1)
            Fail("SwitchCameraMode at " + Hex(mode.switchMode) + " pops " + std::to_string(pops) + " dwords, not the mode's one");
        mode.setting = ConsoleVariable(c, "g_cAuroraSettings.m_nCameraMode");
        if (!Stores(c, mode.switchMode, mode.setting))
            Fail("SwitchCameraMode at " + Hex(mode.switchMode) + " does not store the camera mode setting at " + Hex(mode.setting));
        f.cameraMode.value = mode;
    } catch (const std::exception& e) {
        f.cameraMode.why = e.what();
    }
    return f;
}

}  // namespace uht::aurora::found
