// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <utility>
#include <vector>

#include "code.h"

namespace uht::kexdark::found {
namespace {

namespace code = ::uht::exported::code;
using code::Insn;

constexpr int kRdx = 2;
constexpr std::uint64_t kOneF = 0x3F800000;  // 1.0f
// How many 8-byte slots past a name FunctionPast reads before it gives up on
// finding where the record ends.
constexpr int kMaxRecordSlots = 16;
// How far into a function its first read of the player's camera may be for it
// to be the world render (the render reads it in its first few dozen).
constexpr std::size_t kRenderReadsCameraWithin = 80;
// The largest a struct offset discovery reads out of an instruction may be.
constexpr std::int64_t kMaxMember = 0x1000;

std::string Hex(std::uintptr_t v) {
    char b[32];
    std::snprintf(b, sizeof(b), "0x%llX", static_cast<unsigned long long>(v));
    return b;
}

[[noreturn]] void Fail(const std::string& what) { throw std::runtime_error(what); }

struct At {
    std::uintptr_t at = 0;
    Insn in;
};

// The instructions of [part.begin, part.end), each handed to `f`. The
// compiler can put a switch's table of 32-bit offsets from the image base
// inside a function's code, after the jump through it or a return (the Epic
// build of System Shock 2 Remastered does); a run of offsets that land in the
// same part, after a return or an unconditional jump and any padding, is
// stepped over.
// Throws on code that does not decode. `f` returns false to stop.
template <class F>
void Walk(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::Range& part, F f) {
    for (std::uintptr_t a = part.begin; a < part.end;) {
        const Insn in = code::Decode(mem, a);
        if (in.error || in.len == 0) Fail("the code at " + Hex(a) + " does not decode");
        if (!f(a, in)) return;
        a += in.len;
        if (!(in.ret || (in.jump && !in.conditional))) continue;
        std::uintptr_t t = a;
        for (std::uint8_t pad = 0; t < part.end && mem.Get(t, pad) && (pad == 0x90 || pad == 0xCC);) ++t;
        const auto offsetAt = [&](std::uintptr_t at) {
            std::uint32_t offset = 0;
            return at + 4 <= part.end && mem.Get(at, offset) && map.base + offset >= part.begin && map.base + offset < part.end;
        };
        if (!offsetAt(t)) continue;
        while (offsetAt(t)) t += 4;
        a = t;
    }
}

// The instructions of every part of the function starting at `function`, in
// order, at most `limit` of them.
std::vector<At> Body(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t function, std::size_t limit = 4000) {
    std::vector<At> out;
    for (const cameraunlock::memory::Range& part : codeMap.Parts(function)) {
        if (out.size() >= limit) break;
        Walk(mem, map, part, [&](std::uintptr_t a, const Insn& in) {
            out.push_back({a, in});
            return out.size() < limit;
        });
    }
    return out;
}

struct Use {
    std::uintptr_t at = 0;
    std::uintptr_t function = 0;  // 0 in code no unwind entry covers
};

// The instructions in the module's code whose RIP-relative operand names
// `target`, as code::Uses finds them, with Walk's reading of a part.
std::vector<Use> Uses(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t target) {
    std::vector<Use> out;
    std::vector<std::uintptr_t> walked;
    for (const cameraunlock::memory::Range& r : map.code) {
        std::vector<std::uint8_t> bytes(r.end - r.begin);
        if (!mem.Read(r.begin, bytes.data(), bytes.size())) Fail("the code at " + Hex(r.begin) + " does not read");
        for (std::size_t i = 0; i + 4 <= bytes.size(); ++i) {
            std::int32_t rel;
            std::memcpy(&rel, bytes.data() + i, 4);
            const std::uintptr_t pos = r.begin + i;
            // The displacement ends the instruction, or comes before an immediate of 1, 2 or 4 bytes.
            bool candidate = false;
            for (const int tail : {0, 1, 2, 4}) candidate = candidate || pos + 4 + tail + rel == target;
            if (!candidate) continue;
            const cameraunlock::memory::Range part = codeMap.PartAt(pos);
            if (part.begin == part.end) {
                for (std::uintptr_t back = 2; back <= 7 && back <= i; ++back) {
                    const Insn in = code::Decode(mem, pos - back);
                    if (!in.error && in.ripRelative && in.ripTarget == target && pos - back + in.len >= pos + 4) {
                        out.push_back({pos - back, 0});
                        break;
                    }
                }
                continue;
            }
            if (std::find(walked.begin(), walked.end(), part.begin) != walked.end()) continue;
            walked.push_back(part.begin);
            const std::uintptr_t function = codeMap.RootOf(pos);
            Walk(mem, map, part, [&](std::uintptr_t a, const Insn& in) {
                if (in.ripRelative && in.ripTarget == target) out.push_back({a, function});
                return true;
            });
        }
    }
    return out;
}

// The functions `body` calls directly, each once, in the order it first calls them.
std::vector<std::uintptr_t> DirectCalls(const std::vector<At>& body) {
    std::vector<std::uintptr_t> out;
    for (const At& a : body)
        if (a.in.call && a.in.branchTarget && std::find(out.begin(), out.end(), a.in.branchTarget) == out.end())
            out.push_back(a.in.branchTarget);
    return out;
}

bool Legacy(const Insn& in, int map, std::uint8_t opcode) { return !in.vex && in.map == map && in.opcode == opcode; }
// mov r64, [rip + x]
bool LoadsGlobalQ(const Insn& in) { return Legacy(in, 0, 0x8B) && in.rexW && in.ripRelative; }
// mov [rip + x], r64
bool StoresGlobalQ(const Insn& in) { return Legacy(in, 0, 0x89) && in.rexW && in.ripRelative; }
bool Through(const Insn& in, int reg) { return in.Memory() && !in.ripRelative && in.base == reg && in.index < 0; }
// movss xmm, [m] and mulss xmm, [m]
bool Movss(const Insn& in) { return in.map == 1 && in.opcode == 0x10 && in.pp == 2 && in.Memory(); }
bool Mulss(const Insn& in) { return in.map == 1 && in.opcode == 0x59 && in.pp == 2 && in.Memory(); }
bool Cvtss2sd(const Insn& in) { return in.map == 1 && in.opcode == 0x5A && in.pp == 2; }
// movss [m], xmm
bool StoresSs(const Insn& in) { return in.map == 1 && in.opcode == 0x11 && in.pp == 2 && in.Memory(); }

// The module's data as its file holds it: each section that is not code, up
// to the bytes the file gives it. What a section has past those is zeroed at
// load and written only by the running game (.data's uninitialised tail),
// where a copy of a name the game made at run time would read as a second one.
std::vector<cameraunlock::memory::Range> FileData(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map) {
    const auto u32 = [&](std::uintptr_t at) {
        std::uint32_t v = 0;
        if (!mem.Get(at, v)) Fail("the module's headers at " + Hex(at) + " do not read");
        return v;
    };
    const std::uintptr_t nt = map.base + u32(map.base + 0x3C);
    const std::uint32_t counts = u32(nt + 4);  // machine, then the number of sections
    const std::uint32_t sizes = u32(nt + 0x14);  // the optional header's size, then characteristics
    const std::size_t sections = counts >> 16;
    const std::uintptr_t first = nt + 0x18 + (sizes & 0xFFFF);
    constexpr std::uint32_t kCode = 0x20;
    std::vector<cameraunlock::memory::Range> out;
    for (std::size_t i = 0; i < sections; ++i) {
        const std::uintptr_t h = first + i * 40;
        const std::uint32_t virtualSize = u32(h + 8), rva = u32(h + 12), rawSize = u32(h + 16), flags = u32(h + 36);
        const std::uint32_t size = std::min(virtualSize ? virtualSize : rawSize, rawSize);
        if ((flags & kCode) || size == 0) continue;
        out.push_back({map.base + rva, map.base + rva + size});
    }
    return out;
}

// Every place `text` is stored in the module's data as a whole string: a NUL
// before it and after it.
std::vector<std::uintptr_t> Strings(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& text) {
    std::vector<std::uintptr_t> out;
    const std::string needle = std::string(1, '\0') + text + std::string(1, '\0');
    for (const cameraunlock::memory::Range& r : FileData(mem, map)) {
        std::vector<char> data(r.end - r.begin);
        if (!mem.Read(r.begin, data.data(), data.size())) Fail("the module's data at " + Hex(r.begin) + " does not read");
        for (auto it = data.begin();;) {
            it = std::search(it, data.end(), needle.begin(), needle.end());
            if (it == data.end()) break;
            out.push_back(r.begin + static_cast<std::uintptr_t>(it - data.begin()) + 1);
            ++it;
        }
    }
    return out;
}

std::uintptr_t OneString(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const char* text) {
    const auto at = Strings(mem, map, text);
    if (at.size() != 1) Fail(std::string("\"") + text + "\" is in the image " + std::to_string(at.size()) + " times, not once");
    return at[0];
}

// The one function whose code names `target`.
Use OneUse(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t target, const char* what) {
    const auto uses = Uses(mem, map, codeMap, target);
    if (uses.size() != 1 || !uses[0].function)
        Fail(std::string(what) + " is named by " + std::to_string(uses.size()) + " instructions, not one in a function");
    return uses[0];
}

// A pointer in the module's data, as the module keeps it: against the image
// base its headers name.
std::uintptr_t PointerAt(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t at) {
    const std::uintptr_t v = mem.Ptr(at), headerBase = code::HeaderBase(mem, map.base);
    if (v < headerBase) return 0;
    const std::uintptr_t a = v - headerBase + map.base;
    return map.InModule(a) ? a : 0;
}

// The 8-byte slots of the module's data, as its file holds it, that point at `target`.
std::vector<std::uintptr_t> PointersTo(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t target) {
    std::vector<std::uintptr_t> out;
    const std::uint64_t value = target - map.base + code::HeaderBase(mem, map.base);
    for (const cameraunlock::memory::Range& r : FileData(mem, map)) {
        std::vector<std::uint64_t> data((r.end - r.begin) / 8);
        if (!mem.Read(r.begin, data.data(), data.size() * 8)) Fail("the module's data at " + Hex(r.begin) + " does not read");
        for (std::size_t i = 0; i < data.size(); ++i)
            if (data[i] == value) out.push_back(r.begin + i * 8);
    }
    return out;
}

// The function a record in the module's data holds past its name: the one
// slot from `from` on that points into the code, before the first that points
// at the module's data, which ends the search. 0 when no slot or more than
// one does, or no slot points at the data.
// The tables this reads keep a command's handler (name, argument kind,
// handler), a script binding's function (name, function) and a loop client's
// factory (its name inline, then its priority, interests and factory kind).
std::uintptr_t FunctionPast(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t from) {
    std::uintptr_t function = 0;
    int functions = 0;
    for (int i = 0; i < kMaxRecordSlots; ++i) {
        const std::uintptr_t p = PointerAt(mem, map, from + i * 8);
        if (!p) continue;
        if (!map.InCode(p)) return functions == 1 ? function : 0;
        function = p;
        ++functions;
    }
    return 0;
}

bool NamesGlobal(const std::vector<At>& body, std::uintptr_t global) {
    return std::any_of(body.begin(), body.end(), [&](const At& a) { return a.in.ripRelative && a.in.ripTarget == global; });
}

// Whether `in` copies one 64-bit register into another (mov r64, r64): the
// register it writes, and the one it reads, or -1.
std::pair<int, int> RegisterCopy(const Insn& in) {
    if (in.vex || in.map != 0 || !in.rexW || !in.modrm || in.mod != 3) return {-1, -1};
    if (in.opcode == 0x8B) return {in.reg, in.rm};
    if (in.opcode == 0x89) return {in.rm, in.reg};
    return {-1, -1};
}

// The player's camera: the function that reads "user_camera_offset" makes it,
// writing a zoom of 1.0 at +4 through a register that holds the new object,
// and keeps it in a global, the first one it stores that object in. The
// registers holding the object are those it was copied between just before
// the zoom's store, followed on until something else may write them.
std::uintptr_t PlayerCamera(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap) {
    const Use use = OneUse(mem, map, codeMap, OneString(mem, map, "user_camera_offset"), "\"user_camera_offset\"");
    const auto body = Body(mem, map, codeMap, use.function);
    std::vector<std::uintptr_t> globals;
    for (std::size_t k = 0; k < body.size(); ++k) {
        const Insn& zoom = body[k].in;
        if (!(Legacy(zoom, 0, 0xC7) && zoom.Memory() && !zoom.ripRelative && zoom.index < 0 && zoom.disp == kCameraZoom &&
              zoom.hasImm && zoom.imm == kOneF))
            continue;
        std::vector<int> holds{zoom.base};
        for (std::size_t j = k; j-- > 0 && j + 8 >= k;) {
            const auto [to, from] = RegisterCopy(body[j].in);
            if (to < 0) continue;
            if (std::find(holds.begin(), holds.end(), to) != holds.end()) holds.push_back(from);
            else if (std::find(holds.begin(), holds.end(), from) != holds.end()) holds.push_back(to);
        }
        for (std::size_t j = k + 1; j < body.size() && !holds.empty(); ++j) {
            const Insn& in = body[j].in;
            if (StoresGlobalQ(in) && std::find(holds.begin(), holds.end(), in.reg) != holds.end()) {
                if (std::find(globals.begin(), globals.end(), in.ripTarget) == globals.end()) globals.push_back(in.ripTarget);
                break;
            }
            const auto [to, from] = RegisterCopy(in);
            const bool copy = to >= 0 && std::find(holds.begin(), holds.end(), from) != holds.end();
            std::erase_if(holds, [&](int r) { return code::MayWrite(in, r); });
            if (copy) holds.push_back(to);
        }
    }
    if (globals.size() != 1)
        Fail("the code that reads \"user_camera_offset\" (" + Hex(use.function) + ") keeps " + std::to_string(globals.size()) +
             " new objects with a zoom of 1.0 at +4 in a global, not the player camera's one");
    return globals[0];
}

// The render client's per-frame world render. The loop client's descriptor
// holds its name ("Render Client") and its factory; the factory names the
// client's message handler, and of the handler's calls the one that reads the
// player's camera straight away is the world render.
std::uintptr_t RenderFrame(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, std::uintptr_t playerCamera) {
    const std::uintptr_t name = OneString(mem, map, "Render Client");
    const std::uintptr_t pastName = (name + std::strlen("Render Client") + 1 + 7) & ~std::uintptr_t{7};
    const std::uintptr_t factory = FunctionPast(mem, map, pastName);
    if (!factory) Fail("the render client's descriptor at " + Hex(name) + " holds not one factory in the code before the next descriptor");
    std::uintptr_t handler = 0;
    for (const At& a : Body(mem, map, codeMap, factory, 60))
        if (Legacy(a.in, 0, 0x8D) && a.in.ripRelative && map.InCode(a.in.ripTarget)) {
            handler = a.in.ripTarget;
            break;
        }
    if (!handler) Fail("the render client's factory at " + Hex(factory) + " names no message handler");
    std::vector<std::uintptr_t> readers;
    for (const std::uintptr_t callee : DirectCalls(Body(mem, map, codeMap, handler)))
        if (NamesGlobal(Body(mem, map, codeMap, callee, kRenderReadsCameraWithin), playerCamera)) readers.push_back(callee);
    if (readers.size() != 1)
        Fail("the render client's handler at " + Hex(handler) + " calls " + std::to_string(readers.size()) +
             " functions that read the player's camera straight away, not one");
    return readers[0];
}

// The float the render multiplies the camera's zoom by just before it hands
// the zoom on as a double.
std::uintptr_t ZoomScale(const std::vector<At>& render) {
    std::vector<std::uintptr_t> found;
    for (std::size_t i = 0; i < render.size(); ++i) {
        if (!Mulss(render[i].in) || !render[i].in.ripRelative) continue;
        for (std::size_t j = i + 1; j < render.size() && j <= i + 3; ++j)
            if (Cvtss2sd(render[j].in)) {
                if (std::find(found.begin(), found.end(), render[i].in.ripTarget) == found.end()) found.push_back(render[i].in.ripTarget);
                break;
            }
    }
    if (found.size() != 1)
        Fail("the world render multiplies the zoom by " + std::to_string(found.size()) + " globals before handing it on, not one");
    return found[0];
}

// The 3D library's zoom setter: the one function that loads the context,
// stores a float through it at the zoom and ends in a jump to the same
// function the view setup ends in (the frustum's update), in at most
// kZoomSetBytes of code (the Steam build's is 0x65 bytes). Longer functions
// store the zoom too and call that update themselves (the Steam build's
// 0x1A2B10, and the portal render at 0x45DCEE). The candidates are the functions with a
// jump (E9 rel32) to the update, and only those that short are decoded: code
// that names the context elsewhere keeps data the decoder stops on (the Steam
// build's, at 0x45A108).
constexpr std::uintptr_t kZoomSetBytes = 0x100;
std::vector<std::uintptr_t> ZoomSetters(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap,
                                        std::uintptr_t context, std::int32_t zoom, std::uintptr_t tail) {
    std::vector<std::uintptr_t> out, seen;
    for (const cameraunlock::memory::Range& r : map.code) {
        std::vector<std::uint8_t> bytes(r.end - r.begin);
        if (!mem.Read(r.begin, bytes.data(), bytes.size())) Fail("the code at " + Hex(r.begin) + " does not read");
        for (std::size_t i = 0; i + 5 <= bytes.size(); ++i) {
            std::int32_t rel;
            std::memcpy(&rel, bytes.data() + i + 1, 4);
            if (bytes[i] != 0xE9 || r.begin + i + 5 + rel != tail) continue;
            const std::uintptr_t function = codeMap.RootOf(r.begin + i);
            if (!function || std::find(seen.begin(), seen.end(), function) != seen.end()) continue;
            seen.push_back(function);
            std::uintptr_t size = 0;
            for (const cameraunlock::memory::Range& part : codeMap.Parts(function)) size += part.end - part.begin;
            if (size > kZoomSetBytes) continue;
            int reg = -1;
            bool stores = false, endsInUpdate = false;
            for (const At& a : Body(mem, map, codeMap, function)) {
                if (LoadsGlobalQ(a.in) && a.in.ripTarget == context) reg = a.in.reg;
                else if (reg >= 0 && StoresSs(a.in) && Through(a.in, reg) && a.in.disp == zoom) stores = true;
                else if (reg >= 0 && Legacy(a.in, 0, 0x8B) && a.in.reg == reg) reg = -1;
                else if (a.in.jump && !a.in.conditional && a.in.branchTarget == tail) endsInUpdate = true;
            }
            if (stores && endsInUpdate) out.push_back(function);
        }
    }
    return out;
}

// The view setup is the world render's call that starts by reading the
// angles' first word (movzx r32, word [rdx]) and the 3D library's context
// global; it ends in a jump to the function whose first call builds the
// frustum, which reads the zoom (the first float it loads through the
// context) and the ratio (the first float it multiplies by through it).
Part<View> FindView(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, const std::vector<At>& render) {
    Part<View> out;
    const std::vector<std::uintptr_t> callees = DirectCalls(render);
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> setups;  // function, context global
    for (const std::uintptr_t f : callees) {
        const auto head = Body(mem, map, codeMap, f, 8);
        const bool readsAngle = std::any_of(head.begin(), head.end(), [](const At& a) {
            return Legacy(a.in, 1, 0xB7) && Through(a.in, kRdx) && a.in.disp == 0;
        });
        const auto load = std::find_if(head.begin(), head.end(), [](const At& a) { return LoadsGlobalQ(a.in); });
        if (readsAngle && load != head.end()) setups.push_back({f, load->in.ripTarget});
    }
    if (setups.size() != 1) {
        out.why = "the world render makes " + std::to_string(setups.size()) + " calls that read an angle and a global first, not the view setup's one";
        return out;
    }
    const std::uintptr_t context = setups[0].second;
    const auto setup = Body(mem, map, codeMap, setups[0].first, 200);
    std::uintptr_t tail = 0;
    for (const At& a : setup)
        if (a.in.jump && !a.in.conditional && a.in.branchTarget) tail = a.in.branchTarget;
    if (!tail) {
        out.why = "the view setup at " + Hex(setups[0].first) + " ends in no jump";
        return out;
    }
    std::uintptr_t frustum = 0;
    for (const At& a : Body(mem, map, codeMap, tail, 40))
        if (a.in.call && a.in.branchTarget) {
            frustum = a.in.branchTarget;
            break;
        }
    if (!frustum) {
        out.why = "the function the view setup ends in (" + Hex(tail) + ") calls nothing";
        return out;
    }
    int reg = -1;
    View v;
    v.setup = setups[0].first;
    v.context = context;
    for (const At& a : Body(mem, map, codeMap, frustum, 60)) {
        if (LoadsGlobalQ(a.in) && a.in.ripTarget == context) reg = a.in.reg;
        else if (reg >= 0 && Through(a.in, reg) && !v.zoom && Movss(a.in)) v.zoom = static_cast<std::int32_t>(a.in.disp);
        else if (reg >= 0 && Through(a.in, reg) && !v.ratio && Mulss(a.in)) v.ratio = static_cast<std::int32_t>(a.in.disp);
    }
    if (v.zoom <= 0 || v.zoom >= kMaxMember || v.ratio <= 0 || v.ratio >= kMaxMember || v.zoom == v.ratio) {
        out.why = "the frustum at " + Hex(frustum) + " does not read a zoom and a ratio through the 3D library's context";
        return out;
    }
    const std::vector<std::uintptr_t> setters = ZoomSetters(mem, map, codeMap, context, v.zoom, tail);
    if (setters.size() != 1) {
        out.why = std::to_string(setters.size()) + " short functions store the 3D library's zoom and end in the frustum's update (" + Hex(tail) +
                  "), not the zoom setter's one";
        return out;
    }
    v.zoomSet = setters[0];
    out.value = v;
    return out;
}

// The function a script binding table entry for `name` calls.
std::uintptr_t Binding(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const char* name) {
    std::vector<std::uintptr_t> found;
    for (const std::uintptr_t s : Strings(mem, map, name))
        for (const std::uintptr_t slot : PointersTo(mem, map, s)) {
            const std::uintptr_t f = FunctionPast(mem, map, slot + 8);
            if (f) found.push_back(f);
        }
    return found.size() == 1 ? found[0] : 0;
}

// PortalRaycast's binding loads the portal service from a global into rcx,
// its vtable into a register and calls through one slot of it.
Part<Raycast> FindRaycast(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap) {
    Part<Raycast> out;
    const std::uintptr_t binding = Binding(mem, map, "PortalRaycast");
    if (!binding) {
        out.why = "no one script binding is named \"PortalRaycast\"";
        return out;
    }
    const auto body = Body(mem, map, codeMap, binding);
    std::vector<Raycast> calls;
    for (std::size_t i = 0; i < body.size(); ++i) {
        if (!LoadsGlobalQ(body[i].in) || body[i].in.reg != 1) continue;
        int vtable = -1;
        for (std::size_t j = i + 1; j < body.size() && j <= i + 16; ++j) {
            const Insn& in = body[j].in;
            if (Legacy(in, 0, 0x8B) && in.rexW && Through(in, 1) && in.disp == 0) vtable = in.reg;
            else if (in.call && vtable >= 0 && Legacy(in, 0, 0xFF) && Through(in, vtable)) {
                calls.push_back({body[i].in.ripTarget, static_cast<std::int32_t>(in.disp)});
                break;
            }
        }
    }
    if (calls.size() != 1) {
        out.why = "the \"PortalRaycast\" binding at " + Hex(binding) + " calls " + std::to_string(calls.size()) +
                  " services held in globals, not one";
        return out;
    }
    out.value = calls[0];
    return out;
}

// The handlers of the commands named "toggle_mouse". System Shock 2
// Remastered has two command tables, KEX's and the Dark Engine's.
std::vector<std::uintptr_t> ToggleMouse(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map) {
    std::vector<std::uintptr_t> found;
    for (const std::uintptr_t s : Strings(mem, map, "toggle_mouse"))
        for (const std::uintptr_t slot : PointersTo(mem, map, s)) {
            const std::uintptr_t f = FunctionPast(mem, map, slot + 8);
            if (f && std::find(found.begin(), found.end(), f) == found.end()) found.push_back(f);
        }
    return found;
}

// Whether the code at `at` returns within a few instructions, with no call or
// branch on the way (a function's epilogue).
bool Leaves(const cameraunlock::memory::Memory& mem, std::uintptr_t at) {
    for (int i = 0; i < 6; ++i) {
        const Insn in = code::Decode(mem, at);
        if (in.error || in.len == 0 || in.call || in.jump) return false;
        if (in.ret) return true;
        at += in.len;
    }
    return false;
}

// The Dark Engine's handler returns at once while the player is dead: it
// loads the player from a global, compares the mode in it with the dead
// mode's number and jumps out when they are equal, then flips the interface
// cursor on the byte it next compares with 0. Every handler with that shape must agree on all of it.
void FindModeAndCursor(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, Found& f) {
    const std::vector<std::uintptr_t> handlers = ToggleMouse(mem, map);
    std::vector<std::pair<PlayerMode, CursorMode>> found;
    const auto add = [&](const PlayerMode& mode, const CursorMode& cursor) {
        const bool seen = std::any_of(found.begin(), found.end(), [&](const auto& x) {
            return x.first.holder == mode.holder && x.first.offset == mode.offset && x.first.dead == mode.dead && x.second.flag == cursor.flag;
        });
        if (!seen) found.push_back({mode, cursor});
    };
    for (const std::uintptr_t handler : handlers) {
        const auto body = Body(mem, map, codeMap, handler, 200);
        std::uintptr_t holder = 0;
        int holderReg = -1;
        for (std::size_t i = 0; i < body.size(); ++i) {
            const Insn& in = body[i].in;
            if (LoadsGlobalQ(in)) {
                holder = in.ripTarget;
                holderReg = in.reg;
                continue;
            }
            if (holderReg >= 0 && code::MayWrite(in, holderReg)) holderReg = -1;
            if (holderReg < 0 || i + 2 >= body.size() || !(Legacy(in, 0, 0x83) && in.reg == 7 && Through(in, holderReg) && in.hasImm)) continue;
            const Insn& je = body[i + 1].in;
            const Insn& test = body[i + 2].in;
            if (!(je.jump && je.conditional && !je.vex && (je.opcode & 0x0F) == 0x04) || !Leaves(mem, je.branchTarget)) continue;
            if (!(Legacy(test, 0, 0x80) && test.reg == 7 && test.ripRelative && test.hasImm && test.imm == 0)) continue;
            add(PlayerMode{holder, static_cast<std::int32_t>(in.disp), static_cast<std::int32_t>(static_cast<std::int8_t>(in.imm))},
                CursorMode{test.ripTarget});
        }
    }
    if (found.size() != 1) {
        f.mode.why = f.cursor.why = "of the " + std::to_string(handlers.size()) + " commands named \"toggle_mouse\", " +
                                    std::to_string(found.size()) +
                                    " ways of leaving while the player's mode is one number and then testing a flag byte are found, not one";
        return;
    }
    f.mode.value = found[0].first;
    f.cursor.value = found[0].second;
}

// The overlay that draws the crosshair. Its setup is the one function that
// names "crosshai": it stores the bitmap it loads in a global, then the
// screen's centre as two 16-bit numbers side by side. The draw is the one
// other function that reads that centre and the bitmap.
Part<Crosshair> FindCrosshair(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap) {
    Part<Crosshair> out;
    const auto names = Strings(mem, map, "crosshai");
    if (names.size() != 1) {
        out.why = names.empty() ? "the game loads no \"crosshai\" bitmap, so it has no crosshair of its own"
                                : "\"crosshai\" is in the image more than once";
        out.lacks = names.empty();
        return out;
    }
    const auto uses = Uses(mem, map, codeMap, names[0]);
    if (uses.size() != 1 || !uses[0].function) {
        out.why = "\"crosshai\" is named by " + std::to_string(uses.size()) + " instructions, not one in a function";
        return out;
    }
    const std::uintptr_t setup = uses[0].function;
    Crosshair x;
    std::vector<std::uintptr_t> words;
    bool past = false, called = false;
    for (const At& a : Body(mem, map, codeMap, setup, 200)) {
        if (a.at == uses[0].at) past = true;
        if (!past) continue;
        if (a.in.call) called = true;
        else if (called && !x.bitmap && StoresGlobalQ(a.in) && a.in.reg == 0) x.bitmap = a.in.ripTarget;
        else if (Legacy(a.in, 0, 0x89) && !a.in.rexW && a.in.pp == 1 && a.in.ripRelative) words.push_back(a.in.ripTarget);
    }
    for (const std::uintptr_t w : words)
        if (std::find(words.begin(), words.end(), w + 2) != words.end()) x.centre = w;
    if (!x.bitmap || !x.centre) {
        out.why = "the crosshair's setup at " + Hex(setup) + " does not keep its bitmap and the screen's centre in globals";
        return out;
    }
    std::vector<std::uintptr_t> draws;
    for (const Use& u : Uses(mem, map, codeMap, x.centre)) {
        if (!u.function || u.function == setup || std::find(draws.begin(), draws.end(), u.function) != draws.end()) continue;
        if (NamesGlobal(Body(mem, map, codeMap, u.function, 200), x.bitmap)) draws.push_back(u.function);
    }
    if (draws.size() != 1) {
        out.why = std::to_string(draws.size()) + " functions draw the crosshair's bitmap round its centre, not one";
        return out;
    }
    x.draw = draws[0];
    out.value = x;
    return out;
}

// The global a property's object is kept in: the first 64-bit store to a
// global after the function names the property.
std::uintptr_t PropertyHandle(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap, const char* name) {
    const auto names = Strings(mem, map, name);
    if (names.size() != 1) return 0;
    const auto uses = Uses(mem, map, codeMap, names[0]);
    if (uses.size() != 1 || !uses[0].function) return 0;
    bool past = false;
    for (const At& a : Body(mem, map, codeMap, uses[0].function, 400)) {
        if (a.at == uses[0].at) past = true;
        else if (past && StoresGlobalQ(a.in)) return a.in.ripTarget;
    }
    return 0;
}

// The pick's scorer reads the "PickBias" property's object, then the pick's
// screen point, y and then x, as two 32-bit globals. One function writes both.
Part<PickCentre> FindPick(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap) {
    Part<PickCentre> out;
    const std::uintptr_t bias = PropertyHandle(mem, map, codeMap, "PickBias");
    if (!bias) {
        out.why = "the \"PickBias\" property's object is kept in no one global";
        return out;
    }
    std::vector<std::uintptr_t> scorers;
    for (const Use& u : Uses(mem, map, codeMap, bias)) {
        if (!u.function || std::find(scorers.begin(), scorers.end(), u.function) != scorers.end()) continue;
        const auto body = Body(mem, map, codeMap, u.function);
        const bool writes = std::any_of(body.begin(), body.end(), [&](const At& a) { return StoresGlobalQ(a.in) && a.in.ripTarget == bias; });
        if (!writes) scorers.push_back(u.function);
    }
    std::vector<PickCentre> found;
    for (const std::uintptr_t s : scorers) {
        std::vector<std::uintptr_t> loads;
        bool past = false;
        for (const At& a : Body(mem, map, codeMap, s)) {
            if (LoadsGlobalQ(a.in) && a.in.ripTarget == bias) past = true;
            else if (past && Legacy(a.in, 0, 0x8B) && !a.in.rexW && a.in.ripRelative &&
                     std::find(loads.begin(), loads.end(), a.in.ripTarget) == loads.end())
                loads.push_back(a.in.ripTarget);
            if (loads.size() == 2) break;
        }
        if (loads.size() == 2) found.push_back({loads[1], loads[0]});
    }
    if (found.size() != 1) {
        out.why = std::to_string(found.size()) + " readers of the \"PickBias\" property go on to read a screen point, not one";
        return out;
    }
    // The point's writer stores both, x first.
    const auto writers = [&](std::uintptr_t g) {
        std::vector<std::uintptr_t> w;
        for (const Use& u : Uses(mem, map, codeMap, g)) {
            const Insn in = code::Decode(mem, u.at);
            if (Legacy(in, 0, 0x89) && !in.rexW && in.ripRelative && u.function) w.push_back(u.function);
        }
        return w;
    };
    const auto wx = writers(found[0].x), wy = writers(found[0].y);
    const bool shared = std::any_of(wx.begin(), wx.end(), [&](std::uintptr_t f) { return std::find(wy.begin(), wy.end(), f) != wy.end(); });
    if (!shared) {
        out.why = "no one function writes both halves of the pick's screen point";
        return out;
    }
    out.value = found[0];
    return out;
}

// The camera's layout, from the world render's reads of the player's camera.
// From where it loads the camera into a register R, until R is written, the
// reads through R are sorted by what follows them: a dword compared with an
// immediate is the mode; a double and the dword 8 past it are an eye of three
// floats; a dword and the word 4 past it are the angles; a dword stored to a
// global is the object. The interpolated eye is the three floats read through a register lea'd off
// R; the eye those read through R itself. The two are the arms of one choice:
// both load the same registers, and the interpolated arm jumps over the eye's
// reads. Each must be found once, and no two fields may overlap.
CameraLayout FindCameraLayout(const std::vector<At>& render, std::uintptr_t playerCamera) {
    const auto load = std::find_if(render.begin(), render.end(),
                                   [&](const At& a) { return LoadsGlobalQ(a.in) && a.in.ripTarget == playerCamera; });
    if (load == render.end()) Fail("the world render does not load the player's camera into a register");
    const int camera = load->in.reg;
    struct Read {
        std::size_t i;
        int base;  // the register read through
        std::int64_t at;  // the offset in the camera
        int to;    // the register written
    };
    std::vector<Read> dwords, words, doubles;
    std::vector<std::pair<int, std::int64_t>> held{{camera, 0}};  // registers pointing into the camera, and where
    const std::size_t first = static_cast<std::size_t>(load - render.begin()) + 1;
    std::size_t end = first;
    for (; end < render.size(); ++end) {
        const Insn& in = render[end].in;
        for (const auto& [reg, at] : held) {
            if (!Through(in, reg)) continue;
            const Read r{end, reg, at + in.disp, in.reg};
            if (Legacy(in, 0, 0x8B) && !in.rexW && in.pp == 0) dwords.push_back(r);
            else if (Legacy(in, 1, 0xB7)) words.push_back(r);
            else if (in.map == 1 && in.opcode == 0x10 && in.pp == 3) doubles.push_back(r);
        }
        if (code::MayWrite(in, camera)) break;
        std::erase_if(held, [&](const auto& h) { return h.first != camera && code::MayWrite(in, h.first); });
        if (Legacy(in, 0, 0x8D) && in.rexW && Through(in, camera)) held.push_back({in.reg, in.disp});
    }
    const auto dwordAt = [&](int base, std::int64_t at) -> const Read* {
        const auto r = std::find_if(dwords.begin(), dwords.end(), [&](const Read& r) { return r.base == base && r.at == at; });
        return r == dwords.end() ? nullptr : &*r;
    };
    // What the register a read wrote is used for first, before anything else may write it.
    const auto usedBy = [&](const Read& r, const auto& use) {
        for (std::size_t j = r.i + 1; j < end; ++j) {
            if (use(render[j].in, r.to)) return true;
            if (code::MayWrite(render[j].in, r.to)) return false;
        }
        return false;
    };
    std::vector<std::int64_t> eyes, interpolated, angles, modes, objects;
    const auto once = [](std::vector<std::int64_t>& v, std::int64_t at) {
        if (std::find(v.begin(), v.end(), at) == v.end()) v.push_back(at);
    };
    std::vector<std::pair<Read, Read>> eyeReads, interpolatedReads;  // the floats' first two, then the third
    for (const Read& d : doubles)
        if (const Read* z = dwordAt(d.base, d.at + 8)) {
            once(d.base == camera ? eyes : interpolated, d.at);
            (d.base == camera ? eyeReads : interpolatedReads).push_back({d, *z});
        }
    for (const Read& w : words)
        if (w.base == camera && dwordAt(camera, w.at - 4)) once(angles, w.at - 4);
    for (const Read& d : dwords) {
        if (d.base != camera) continue;
        if (usedBy(d, [](const Insn& in, int r) { return Legacy(in, 0, 0x83) && in.reg == 7 && in.mod == 3 && in.rm == r; })) once(modes, d.at);
        if (usedBy(d, [](const Insn& in, int r) { return Legacy(in, 0, 0x89) && !in.rexW && in.ripRelative && in.reg == r; })) once(objects, d.at);
    }
    const auto one = [&](const std::vector<std::int64_t>& v, const char* what) {
        if (v.size() != 1 || v[0] < 0 || v[0] >= kMaxMember)
            Fail("the world render reads " + std::to_string(v.size()) + " places in the player's camera as " + what + ", not one");
        return static_cast<std::int32_t>(v[0]);
    };
    CameraLayout c;
    c.mode = one(modes, "a mode it compares");
    c.eye = one(eyes, "an eye");
    c.interpolatedEye = one(interpolated, "an eye through a pointer into it");
    c.angles = one(angles, "three angles");
    c.object = one(objects, "an object it keeps in a global");
    const auto armsOfOneChoice = [&](const std::pair<Read, Read>& inter, const std::pair<Read, Read>& eye) {
        if (inter.first.to != eye.first.to || inter.second.to != eye.second.to) return false;
        const std::size_t last = std::max(inter.first.i, inter.second.i);
        for (std::size_t j = last + 1; j < end && j <= last + 2; ++j) {
            const Insn& in = render[j].in;
            if (!(in.jump && !in.conditional)) continue;
            return render[j].at < render[std::min(eye.first.i, eye.second.i)].at &&
                   in.branchTarget > render[std::max(eye.first.i, eye.second.i)].at;
        }
        return false;
    };
    const bool arms = std::any_of(interpolatedReads.begin(), interpolatedReads.end(), [&](const auto& inter) {
        return std::any_of(eyeReads.begin(), eyeReads.end(), [&](const auto& eye) { return armsOfOneChoice(inter, eye); });
    });
    if (!arms) Fail("the world render's reads of the eye and of the interpolated eye are not the two arms of one choice");
    struct Field {
        std::int32_t at, size;
        const char* what;
    };
    const Field fields[] = {{c.mode, 4, "mode"},     {kCameraZoom, 4, "zoom"},  {c.eye, 12, "eye"},
                            {c.angles, 6, "angles"}, {c.object, 4, "object"}, {c.interpolatedEye, 12, "interpolated eye"}};
    for (const Field& a : fields)
        for (const Field& b : fields)
            if (&a < &b && a.at < b.at + b.size && b.at < a.at + a.size)
                Fail(std::string("the player's camera's ") + a.what + " and " + b.what + " as the world render reads them overlap");
    return c;
}

Found g_found;

}  // namespace

const Found& Get() { return g_found; }
void Install(Found found) { g_found = std::move(found); }

Found Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap) {
    Found f;
    f.core.playerCamera = PlayerCamera(mem, map, codeMap);
    f.core.renderFrame = RenderFrame(mem, map, codeMap, f.core.playerCamera);
    const auto render = Body(mem, map, codeMap, f.core.renderFrame);
    f.core.playerObject = f.core.playerCamera - 8;
    if (!NamesGlobal(Body(mem, map, codeMap, f.core.renderFrame, kRenderReadsCameraWithin), f.core.playerObject))
        Fail("the world render at " + Hex(f.core.renderFrame) + " does not read the player's object beside the camera at " +
             Hex(f.core.playerCamera));
    f.core.zoomScale = ZoomScale(render);
    f.core.camera = FindCameraLayout(render, f.core.playerCamera);
    f.view = FindView(mem, map, codeMap, render);
    f.raycast = FindRaycast(mem, map, codeMap);
    FindModeAndCursor(mem, map, codeMap, f);
    f.crosshair = FindCrosshair(mem, map, codeMap);
    f.pick = FindPick(mem, map, codeMap);
    return f;
}

}  // namespace uht::kexdark::found
