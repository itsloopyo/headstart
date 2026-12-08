// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <cctype>
#include <cstring>
#include <map>
#include <set>
#include <tuple>
#include <utility>

#include "discover.h"
#include "shape.h"

// HPL1, as the Penumbra games build it: no RTTI, so the classes the backend
// needs are reached through code that names them (a string a constructor or
// a function pushes, a function's own calls).
namespace uht::hpl::found {
namespace {

using code::Insn;
using namespace shape;

constexpr const char* kHealth = "GetPlayerHealth";
// A registration pushes its function within this many instructions of the
// " Name (" part of its declaration.
constexpr int kRegistrationReach = 30;
// MSVC 7.1's std::string: the characters at +4 while the capacity at +0x18 is
// under 16, else a pointer to them there; the length at +0x14.
constexpr std::int32_t kStringText = 0x04, kStringSize = 0x14, kStringCapacity = 0x18;
constexpr std::uint32_t kStringInline = 16;
// cButtonHandler::Update and cPlayer::OnDraw keep their this in a register
// they move ecx to after their frame and exception setup, further in than
// other functions do.
constexpr std::size_t kLongOpening = 32;
// cScene::UpdateRenderList(float), cScene::Render(updater, float) and
// cPlayer::OnDraw() pop one, two and no arguments.
constexpr std::uint32_t kCullPops = 4, kRenderPops = 8, kOnDrawPops = 0;
// The button handler's play branch tests at least this many panels before
// the player gets the input (Overture tests five, Black Plague and Requiem six).
constexpr std::size_t kMinPanels = 3;
// A panel's getter is a leaf this short.
constexpr std::size_t kGetterLength = 8;
// DrawGfxObject(gfx, position) and DrawGfxObject(gfx, position, size,
// colour, flip h, flip v, angle) pop two and seven arguments.
constexpr std::uint32_t kDrawPops = 8, kDrawSizedPops = 28;
// The gfx drawer is loaded into ecx this many instructions or fewer before a
// draw, past the pushes of its arguments.
constexpr std::size_t kDrawerReach = 10;
// cPhysicsWorldNewton::CastRay(callback, origin, end, calcDist, calcNormal,
// calcPoint, usePrefilter) pops seven.
constexpr std::uint32_t kCastRayPops = 28;

// fnstsw ax, the one x87 instruction that writes a general register.
bool FnstswAx(const Insn& in) { return in.opcode == 0xDF && in.mod == 3 && in.reg == 4 && in.rm == 0; }
bool IsFptan(const Insn& in) { return in.opcode == 0xD9 && in.mod == 3 && in.reg == 6 && in.rm == 2; }
// fmul dword [m]
bool FmulM32(const Insn& in) { return in.opcode == 0xD8 && in.HasMemory() && in.reg == 1; }
// test r8, r8 on the register `reg`.
bool TestSelf8(const Insn& in, int reg) { return in.opcode == 0x84 && in.mod == 3 && in.reg == reg && in.rm == reg; }
bool TestSelf32(const Insn& in, int reg) { return in.opcode == 0x85 && in.mod == 3 && in.reg == reg && in.rm == reg; }
// mov r8, byte [base + disp], no index.
bool LoadByte(const Insn& in) { return in.opcode == 0x8A && Own(in); }

// How many bytes of arguments the function's first return pops.
std::uint32_t Pops(std::uintptr_t function) {
    const std::vector<Insn> body = From(function, 2000);
    if (body.empty() || !code::Ret(body.back())) return ~0u;
    return body.back().opcode == 0xC2 ? static_cast<std::uint32_t>(body.back().imm_raw) : 0;
}

// " Name (" as HPL1 pushes the middle of a script declaration: the name.
std::string DeclaredName(const std::string& text) {
    if (text.size() < 4 || text[0] != ' ' || text.compare(text.size() - 2, 2, " (") != 0) return {};
    const std::string name = text.substr(1, text.size() - 3);
    if (std::isdigit(static_cast<unsigned char>(name[0]))) return {};
    for (const char ch : name)
        if (!std::isalnum(static_cast<unsigned char>(ch)) && ch != '_') return {};
    return name;
}

// A static std::string's length, and its text while it is held inline.
struct StaticString {
    std::uint32_t size = 0;
    std::optional<std::string> text;
};
std::optional<StaticString> ReadString(const code::Code& c, std::uintptr_t at) {
    if (!c.image().data.Holds(at) || !c.image().data.Holds(at + kStringCapacity + 3)) return std::nullopt;
    StaticString s;
    s.size = code::U32(at + kStringSize);
    const std::uint32_t capacity = code::U32(at + kStringCapacity);
    if (s.size > capacity) return std::nullopt;
    if (capacity < kStringInline) {
        const auto* p = static_cast<const char*>(code::Bytes(at + kStringText));
        if (p[s.size] != '\0') return std::nullopt;
        s.text = std::string(p, s.size);
    }
    return s;
}

// Every script function the game registers: ret + " Name (" + args + ")",
// each part a std::string, then the function pushed for the call that adds it.
std::map<std::string, ScriptFunction> Scripts(const code::Code& c) {
    std::map<std::string, ScriptFunction> out;
    std::set<std::string> twice;
    const code::Image& im = c.image();
    c.Sweep(1, [&](std::span<const Insn> w) {
        const Insn& in = w.back();
        const std::uintptr_t pushed = static_cast<std::uint32_t>(in.imm);
        if (in.opcode != 0x68 || !in.has_imm || !im.rdata.Holds(pushed)) return;
        const std::string name = DeclaredName(ReadText(c, pushed));
        if (name.empty()) return;
        std::vector<std::uintptr_t> strings;  // the return type's, then the arguments'
        std::uintptr_t at = code::Next(in);
        for (int i = 0; i < kRegistrationReach; ++i) {
            const std::optional<Insn> decoded = code::Decode(at);
            if (!decoded || code::Ret(*decoded)) return;
            const Insn& next = *decoded;
            const std::uintptr_t arg = static_cast<std::uint32_t>(next.imm);
            if (next.opcode == 0x68 && next.has_imm && im.rdata.Holds(arg) && !DeclaredName(ReadText(c, arg)).empty()) return;
            if (next.opcode == 0x68 && next.has_imm && im.data.Holds(arg)) strings.push_back(arg);
            if (next.opcode == 0x68 && next.has_imm && im.text.Holds(arg)) {
                if (strings.size() != 2) return;
                const auto type = ReadString(c, strings[0]);
                const auto args = ReadString(c, strings[1]);
                if (!type || !type->text || !args) return;
                char returns = 'v';
                if (*type->text == "void") returns = 'v';
                else if (*type->text == "bool") returns = 'b';
                else if (*type->text == "int") returns = 'i';
                else if (*type->text == "float") returns = 'f';
                else if (*type->text == "string") returns = 's';
                else return;
                const std::string list = args->size == 0 ? "" : args->text ? *args->text : "...";
                const std::string declaration = *type->text + " " + name + "(" + list + ")";
                const auto [it, added] = out.try_emplace(name, ScriptFunction{arg, returns, declaration, PopsNoArguments(arg)});
                if (!added && it->second.function != arg) twice.insert(name);
                return;
            }
            at = code::Next(next);
        }
    });
    for (const std::string& name : twice) out.erase(name);
    return out;
}

// cCamera3D::GetProjectionMatrix, by its shape: it tests its own byte, then
// takes the tangent of the FOV (fld [this + fov] ... fptan), multiplies it by
// the near clip it copied to a local, and the right edge by the aspect
// (fmul [this + aspect]).
bool ReadProjection(const code::Code& c, std::uintptr_t f, CameraLayout& out) {
    const std::vector<Insn> body = c.Body(f, 200);
    const int self = ThisRegister(body);
    if (!DirtyByte(body, self)) return false;
    std::optional<std::int32_t> fov, nearLocal;
    std::set<std::int32_t> aspects;
    // [esp + k] <- [this + x]: mov r, [this + x]; mov [esp + k], r, with only
    // x87 work that leaves the general registers alone between.
    std::map<std::int32_t, std::int32_t> copied;
    bool tangent = false;
    std::optional<std::int32_t> lastLoad;
    for (std::size_t i = 0; i < body.size(); ++i) {
        const Insn& in = body[i];
        if (code::Call(in) || code::Ret(in)) break;
        if (in.opcode == 0x8B && Member(in, self)) {
            std::size_t j = i + 1;
            while (j < body.size() && X87(body[j]) && !FnstswAx(body[j])) ++j;
            if (j < body.size()) {
                const Insn& store = body[j];
                if (store.opcode == 0x89 && store.HasMemory() && store.base == code::kEsp && store.index < 0 && store.reg == in.reg)
                    copied[static_cast<std::int32_t>(store.disp)] = static_cast<std::int32_t>(in.disp);
            }
        }
        if (FldM32(in) && in.base == self && in.index < 0) lastLoad = static_cast<std::int32_t>(in.disp);
        if (IsFptan(in) && !tangent) {
            tangent = true;
            fov = lastLoad;
            continue;
        }
        // The first local the tangent meets is the near clip.
        if (tangent && !nearLocal && X87(in) && in.HasMemory() && in.base == code::kEsp && in.index < 0) nearLocal = static_cast<std::int32_t>(in.disp);
        if (FmulM32(in) && in.base == self && in.index < 0) aspects.insert(static_cast<std::int32_t>(in.disp));
    }
    if (!fov || !nearLocal || !copied.count(*nearLocal) || aspects.size() != 1) return false;
    out.fov = *fov;
    out.nearClip = copied[*nearLocal];
    out.aspect = *aspects.begin();
    return true;
}

// The frustum getter among the callees of the renderer's UpdateRenderList:
// it calls the view's builder and the projection's.
std::uintptr_t ReadCamera(const code::Code& c, std::uintptr_t cull, CameraLayout& out) {
    std::set<std::uintptr_t> tried;
    std::uintptr_t found = 0;
    for (const Insn& in : c.Body(cull, 1500)) {
        if (!code::Call(in) || !tried.insert(in.target).second) continue;
        CameraLayout layout;
        std::uintptr_t viewAt = 0;
        bool projection = false;
        for (const Insn& call : c.Body(in.target, 300)) {
            if (!code::Call(call)) continue;
            if (!viewAt && ReadView(c, call.target, layout)) viewAt = call.target;
            else if (!projection && ReadProjection(c, call.target, layout)) projection = true;
        }
        if (!viewAt || !projection) continue;
        if (found) Fail("the renderer's cull at " + Hex(cull) + " calls two functions shaped as the camera's frustum getter: " + Hex(found) + " and " + Hex(in.target));
        out = layout;
        found = in.target;
    }
    if (!found) Fail("the renderer's cull at " + Hex(cull) + " calls no function shaped as the camera's frustum getter (the view and the projection)");
    return found;
}

// The camera's move byte: HPL1's angle setters raise the view byte and the
// move byte together after storing the angle, mov [r + roll], e; mov [r +
// view], r8; mov [r + move], r8.
std::int32_t SetterMoveByte(const code::Code& c, const CameraLayout& k) {
    std::set<std::int32_t> found;
    const std::int32_t view = k.dirty.front();
    c.Sweep(4, [&](std::span<const Insn> w) {
        if (w.size() < 4) return;
        const Insn& angle = w[0];
        if (angle.opcode != 0x89 || !Own(angle) || angle.disp != k.roll) return;
        const Insn& a = w[2];
        const Insn& b = w[3];
        if (a.opcode != 0x88 || b.opcode != 0x88 || !Own(a) || !Own(b) || a.base != angle.base || b.base != angle.base || a.reg != b.reg) return;
        if (a.disp == view && b.disp != view) found.insert(static_cast<std::int32_t>(b.disp));
    });
    if (found.size() != 1) Fail("the camera's roll setter raises " + std::to_string(found.size()) + " different bytes with its view byte, not one");
    return *found.begin();
}

// cScene::UpdateRenderList, by its shape: it tests its draw byte, then its
// camera (mov r, [this + camera]; test r, r) and asks its type, then its
// current world, and hands both to the renderer's cull, its last call.
void ReadScene(std::uintptr_t cull, std::uintptr_t render, Core& core, std::uintptr_t& rendererCull) {
    const std::vector<Insn> body = From(cull, 80);
    const int self = ThisRegister(body);
    std::vector<std::int32_t> tested;
    rendererCull = 0;
    for (std::size_t i = 0; i + 1 < body.size(); ++i) {
        std::int32_t d = 0;
        const int r = LoadFrom(body[i], self, d);
        if (r >= 0 && TestSelf32(body[i + 1], r)) tested.push_back(d);
        if (code::Call(body[i])) rendererCull = body[i].target;
    }
    if (tested.size() != 2 || !rendererCull)
        Fail("the scene's UpdateRenderList at " + Hex(cull) + " does not test a camera and a world of its own and hand them on as the backend knows it");
    core.sceneCamera = tested[0];
    core.sceneWorld = tested[1];
    // Render reads the same camera.
    const std::vector<Insn> drawn = From(render, 80);
    const int drawSelf = ThisRegister(drawn);
    for (const Insn& in : drawn) {
        std::int32_t d = 0;
        if (LoadFrom(in, drawSelf, d) >= 0 && d == core.sceneCamera) return;
    }
    Fail("the scene's Render at " + Hex(render) + " reads no camera at +" + Hex(static_cast<std::uint32_t>(core.sceneCamera)) + " as its UpdateRenderList does");
}

// The player's vtable: the last one the constructor that pushes the crosshair
// pointer's name stores into its object before it pushes it.
std::uintptr_t PlayerVtable(const code::Code& c) {
    const std::uintptr_t ref = OneNaming(c, "player_crosshair_pointer");
    const std::uintptr_t start = StartOf(c, ref);
    const std::vector<Insn> opening = c.Body(start, 4000);
    const int self = ThisRegister(opening);
    std::uintptr_t vtable = 0;
    for (const Insn& in : opening) {
        if (in.rva >= ref) break;
        const std::uintptr_t stored = static_cast<std::uint32_t>(in.imm);
        if (in.opcode == 0xC7 && in.HasMemory() && in.base == self && in.index < 0 && in.mod == 0 && in.has_imm && c.image().rdata.Holds(stored))
            vtable = stored;
    }
    if (!vtable || c.Entries(vtable).empty())
        Fail("the player's constructor at " + Hex(start) + " stores no vtable before it names \"player_crosshair_pointer\"");
    return vtable;
}

// The crosshair, out of cPlayer::OnDraw: the draws between its test of the
// active byte and where that test jumps when the player is not active, made
// on the one member (the gfx drawer) through a two-argument and a
// seven-argument function, at the one pair of floats the branch loads. The
// haptic branch's draw, at the hand's projection, is among them.
Part<Cursor> FindCursor(const code::Code& c, std::uintptr_t onDraw, const std::vector<Insn>& body, int self, const Core& core) {
    Part<Cursor> part;
    std::uintptr_t begin = 0, end = 0;
    for (std::size_t i = 0; i + 2 < body.size(); ++i)
        if (LoadByte(body[i]) && body[i].base == self && body[i].disp == core.active.offset && TestSelf8(body[i + 1], body[i].reg) &&
            code::ConditionalJump(body[i + 2]) && Condition(body[i + 2]) == 4) {
            begin = code::Next(body[i + 2]);
            end = body[i + 2].target;
            break;
        }
    if (!begin || end <= begin) {
        part.why = "the player's OnDraw at " + Hex(onDraw) + " does not test its active byte before its crosshair";
        return part;
    }
    std::map<std::int32_t, std::map<std::uintptr_t, std::vector<std::uintptr_t>>> byMember;  // member -> target -> return addresses
    std::set<std::int32_t> floats;
    for (std::size_t i = 0; i < body.size(); ++i) {
        const Insn& in = body[i];
        if (in.rva < begin || in.rva >= end) continue;
        if (FldM32(in) && in.base == self && in.index < 0) floats.insert(static_cast<std::int32_t>(in.disp));
        if (!code::Call(in)) continue;
        for (std::size_t back = 1; back <= kDrawerReach && back <= i; ++back) {
            const Insn& p = body[i - back];
            if (code::Call(p) || code::IndirectCall(p)) break;
            std::int32_t d = 0;
            if (LoadFrom(p, self, d) == code::kEcx) {
                byMember[d][in.target].push_back(code::Next(in));
                break;
            }
        }
    }
    std::optional<Cursor> found;
    for (const auto& [member, targets] : byMember) {
        if (targets.size() != 2) continue;
        Cursor x;
        for (const auto& [target, from] : targets) {
            const std::uint32_t pops = Pops(target);
            if (pops == kDrawPops) x.draw = target;
            else if (pops == kDrawSizedPops) x.drawSized = target;
        }
        if (!x.draw || !x.drawSized) continue;
        if (found) {
            part.why = "two members of the player are drawn through in its OnDraw's crosshair branch";
            return part;
        }
        found = x;
    }
    if (!found) {
        part.why = "the player's OnDraw at " + Hex(onDraw) + " draws its crosshair through no member with a two- and a seven-argument draw";
        return part;
    }
    if (floats.size() != 2 || *floats.rbegin() != *floats.begin() + 4) {
        part.why = "the player's OnDraw at " + Hex(onDraw) + " does not draw its crosshair at one pair of its floats";
        return part;
    }
    // Every draw through the two in the branch, whatever loads the drawer for it.
    for (const Insn& in : body)
        if (in.rva >= begin && in.rva < end && code::Call(in) && (in.target == found->draw || in.target == found->drawSized)) found->drawnFrom.push_back(code::Next(in));
    found->onDraw = onDraw;
    found->cursor = *floats.begin();
    // Where the cursor rests: mov dword [r + cursor], x; mov dword [r + cursor + 4], y, wherever it is put back.
    std::set<std::pair<std::uint32_t, std::uint32_t>> rests;
    c.Sweep(2, [&](std::span<const Insn> w) {
        if (w.size() < 2) return;
        const Insn& a = w[0];
        const Insn& b = w[1];
        if (a.opcode != 0xC7 || b.opcode != 0xC7 || !Own(a) || !Own(b) || a.base != b.base || !a.has_imm || !b.has_imm) return;
        if (a.disp == found->cursor && b.disp == found->cursor + 4) rests.insert({static_cast<std::uint32_t>(a.imm_raw), static_cast<std::uint32_t>(b.imm_raw)});
    });
    if (rests.size() != 1) {
        part.why = "the player's cursor is put back at " + std::to_string(rests.size()) + " different places, not one";
        return part;
    }
    std::memcpy(&found->centre[0], &rests.begin()->first, 4);
    std::memcpy(&found->centre[1], &rests.begin()->second, 4);
    if (!(found->centre[0] > 0) || !(found->centre[1] > 0)) {
        part.why = "the player's cursor rests at no point inside the screen";
        return part;
    }
    part.value = *found;
    return part;
}

// Whether some aligned dword of .rdata holds `value`, as a vtable holds its functions.
bool NamedByData(const code::Code& c, std::uintptr_t value) {
    const code::Range& r = c.image().rdata;
    for (std::uintptr_t at = (r.begin + 3) & ~std::uintptr_t{3}; at + 4 <= r.end; at += 4)
        if (code::U32(at) == value) return true;
    return false;
}

// A bool getter a panel test calls: a leaf of a few instructions that ends in a plain ret.
bool LeafGetter(std::uintptr_t f) {
    const std::vector<Insn> body = From(f, kGetterLength + 1);
    if (body.empty() || body.size() > kGetterLength || body.back().opcode != 0xC3) return false;
    for (const Insn& in : body)
        if (code::Call(in) || code::IndirectCall(in) || code::Jump(in) || code::IndirectJump(in)) return false;
    return true;
}

// The panel tests cButtonHandler::Update makes in play, from `at` on: each
// loads a path off the handler, tests a byte or a getter's result, and jumps
// to the next when it is false. The walk ends only at the player's own block,
// which pushes an input action's name; anything else it cannot read fails it.
std::vector<Panel> ReadPanels(const code::Code& c, std::uintptr_t at, int self, std::string& why) {
    std::vector<Panel> panels;
    std::map<int, std::vector<std::int32_t>> paths{{self, {}}};
    const auto onPath = [&](const Insn& in) { return in.HasMemory() && in.index < 0 && in.base != code::kEsp && paths.count(in.base); };
    const auto stop = [&](std::uintptr_t where, const char* what) {
        why = std::string("the walk stops at ") + Hex(where) + " on " + what + " after " + std::to_string(panels.size()) + " panels";
        return std::vector<Panel>{};
    };
    for (int block = 0; block < 16; ++block) {
        std::optional<Panel> pending;
        int testedReg = -1;  // the 8-bit register holding the panel's answer
        std::optional<std::uintptr_t> next;
        for (int i = 0; i < 16 && !next; ++i) {
            const std::optional<Insn> decoded = code::Decode(at);
            if (!decoded) return stop(at, "no instruction");
            const Insn& in = *decoded;
            at = code::Next(in);
            const std::uintptr_t pushed = static_cast<std::uint32_t>(in.imm);
            if (!pending && in.opcode == 0x68 && in.has_imm && c.image().rdata.Holds(pushed) && !ReadText(c, pushed).empty()) return panels;
            if (in.opcode == 0x8B && onPath(in)) {
                std::vector<std::int32_t> p = paths[in.base];
                p.push_back(static_cast<std::int32_t>(in.disp));
                paths[in.reg] = p;
                continue;
            }
            if (in.opcode == 0x8A && onPath(in)) {
                pending = Panel{paths[in.base], static_cast<std::int32_t>(in.disp), 0};
                testedReg = in.reg;
                paths.erase(in.reg & 3);
                continue;
            }
            if (code::Call(in)) {
                if (!paths.count(code::kEcx) || !LeafGetter(in.target)) return stop(in.rva, "a call that is not a getter on a path off the handler");
                pending = Panel{paths[code::kEcx], -1, in.target};
                testedReg = code::kEax;
                paths.erase(code::kEax);
                paths.erase(code::kEcx);
                paths.erase(code::kEdx);
                continue;
            }
            if (pending && testedReg >= 0 && TestSelf8(in, testedReg)) continue;
            if (pending && code::ConditionalJump(in) && Condition(in) == 4) {
                next = in.target;
                break;
            }
            // The frame bookkeeping the compiler puts between: sub esp, n;
            // mov ecx, esp; mov [esp + n], r; mov byte [esp + n], imm.
            if (in.opcode == 0x83 && in.mod == 3 && in.rm == code::kEsp) continue;
            if (MovToEcx(in) == code::kEsp) {
                paths.erase(code::kEcx);
                continue;
            }
            if ((in.opcode == 0x89 || in.opcode == 0xC6) && in.HasMemory() && in.base == code::kEsp) continue;
            return stop(in.rva, "an instruction a panel test does not make");
        }
        if (!next || !pending) return stop(at, "a block too long for a panel test");
        if (pending->path.empty()) {
            why = "a panel test reads the button handler's own byte";
            return {};
        }
        panels.push_back(*pending);
        at = *next;
    }
    return stop(at, "more panels than a handler tests");
}

// "PrintLog" is pushed once in code, in the handler's play branch, to ask
// the input for that action; the other push builds a static string of it
// (push; mov ecx, <the string in .data>). The pushes that ask.
std::vector<std::uintptr_t> PrintLogAsks(const code::Code& c) {
    std::vector<std::uintptr_t> pushes;
    for (const std::uintptr_t s : c.Strings("PrintLog")) {
        if (!c.image().rdata.Holds(s)) continue;
        for (const std::uintptr_t at : c.Naming(static_cast<std::uint32_t>(s))) {
            const Insn push = code::Decode(at).value();
            if (push.opcode != 0x68) continue;
            const std::vector<Insn> after = From(code::Next(push), 2);
            const bool builds = std::any_of(after.begin(), after.end(), [&](const Insn& in) {
                return in.opcode == 0xB9 && in.has_imm && c.image().data.Holds(static_cast<std::uint32_t>(in.imm));
            });
            if (!builds) pushes.push_back(at);
        }
    }
    return pushes;
}

// Whether the play compare at `play` is one link of the switch on the state
// that starts comparing at `at`: each cmp eax, n; jne (or mov r, n; cmp eax,
// r; jne) jumps to the next.
bool OnStateChain(std::uintptr_t at, std::uintptr_t play) {
    for (int link = 0; link < 16; ++link) {
        std::optional<Insn> cmp = code::Decode(at);
        if (!cmp) return false;
        if (cmp->opcode >= 0xB8 && cmp->opcode <= 0xBF) {
            const int r = cmp->opcode - 0xB8;
            cmp = code::Decode(code::Next(*cmp));
            if (!cmp || cmp->mod != 3 ||
                !((cmp->opcode == 0x3B && cmp->reg == code::kEax && cmp->rm == r) || (cmp->opcode == 0x39 && cmp->reg == r && cmp->rm == code::kEax)))
                return false;
        } else if (cmp->opcode != 0x83 || cmp->reg != 7 || cmp->mod != 3 || cmp->rm != code::kEax) {
            return false;
        }
        if (cmp->rva == play) return true;
        const std::optional<Insn> jump = code::Decode(code::Next(*cmp));
        if (!jump || !code::ConditionalJump(*jump) || Condition(*jump) != 5) return false;
        at = jump->target;
    }
    return false;
}

Part<ButtonHandler> FindButtons(const code::Code& c) {
    Part<ButtonHandler> part;
    const std::vector<std::uintptr_t> pushes = PrintLogAsks(c);
    if (pushes.size() != 1) {
        part.why = "\"PrintLog\" is pushed by " + std::to_string(pushes.size()) + " instructions, not one";
        return part;
    }
    const std::uintptr_t update = StartOf(c, pushes[0]);
    const std::vector<Insn> body = c.Body(update, 4000);
    const int self = ThisRegister(body, kLongOpening);
    ButtonHandler h;
    h.update = update;
    // The state switch: mov r, [this + state]; cmp r, n; jcc, on one member.
    std::set<std::int32_t> states;
    std::vector<std::uintptr_t> chains;  // where a switch on the state in eax starts comparing
    // The play branch: the nearest cmp eax, n; jne before "PrintLog" that jumps past it.
    const Insn* play = nullptr;
    for (std::size_t i = 0; i + 2 < body.size(); ++i) {
        std::int32_t d = 0;
        const int r = LoadFrom(body[i], self, d);
        if (r >= 0 && body[i + 1].opcode == 0x83 && body[i + 1].reg == 7 && body[i + 1].mod == 3 && body[i + 1].rm == r && code::ConditionalJump(body[i + 2])) {
            states.insert(d);
            if (r == code::kEax) chains.push_back(body[i + 1].rva);
        }
        const Insn& cmp = body[i];
        if (cmp.opcode == 0x83 && cmp.reg == 7 && cmp.mod == 3 && cmp.rm == code::kEax && code::ConditionalJump(body[i + 1]) &&
            Condition(body[i + 1]) == 5 && cmp.rva < pushes[0] && body[i + 1].target > pushes[0])
            play = &cmp;
    }
    if (states.size() != 1) {
        part.why = "the button handler's Update at " + Hex(update) + " switches on " + std::to_string(states.size()) + " members, not its one state";
        return part;
    }
    // "PrintLog"'s own test (its call; test al, al; je) jumps to the panels.
    std::uintptr_t panelsAt = 0;
    for (const Insn& in : body)
        if (in.rva > pushes[0] && code::ConditionalJump(in)) {
            panelsAt = in.target;
            break;
        }
    if (!play || !panelsAt) {
        part.why = "the button handler's Update at " + Hex(update) + " has no play branch round \"PrintLog\" as the backend knows it";
        return part;
    }
    // The play compare is one link of the switch on the state, from the load
    // of the state on.
    if (std::none_of(chains.begin(), chains.end(), [&](std::uintptr_t at) { return OnStateChain(at, play->rva); })) {
        part.why = "the play compare at " + Hex(play->rva) + " in the button handler's Update is not on the switch on its state";
        return part;
    }
    h.game = static_cast<std::int32_t>(play->imm);
    if (!NamedByData(c, update)) {
        part.why = "no vtable holds the button handler's Update at " + Hex(update);
        return part;
    }
    h.state = *states.begin();
    std::string why;
    h.panels = ReadPanels(c, panelsAt, self, why);
    if (!why.empty() || h.panels.size() < kMinPanels) {
        part.why = "the button handler's play branch at " + Hex(panelsAt) + " tests " + std::to_string(h.panels.size()) +
                   " panels before the player's input, not " + std::to_string(kMinPanels) + " or more" + (why.empty() ? "" : ": " + why);
        return part;
    }
    part.value = h;
    return part;
}

Part<Physics> FindPhysics(const code::Code& c) {
    Part<Physics> part;
    const std::vector<std::uintptr_t> casts = CallersOfImport(c, "Newton.dll", "NewtonWorldRayCast");
    if (casts.size() != 1) {
        part.why = std::to_string(casts.size()) + " functions call Newton's NewtonWorldRayCast, not one";
        return part;
    }
    if (const std::uint32_t pops = Pops(casts[0]); pops != kCastRayPops) {
        part.why = "the function at " + Hex(casts[0]) + " that calls NewtonWorldRayCast pops " + std::to_string(pops) + " bytes, not CastRay's " +
                   std::to_string(kCastRayPops);
        return part;
    }
    Physics p;
    p.castRay = casts[0];
    // The character mover's ray filter: mov r8, [body + character]; test; jne
    // (refused); mov r8, [body + collides]; test; je (refused); the same for
    // colliding with characters.
    std::set<std::pair<std::int32_t, std::int32_t>> found;
    c.Sweep(9, [&](std::span<const Insn> w) {
        if (w.size() < 9) return;
        for (int k = 0; k < 3; ++k)
            if (!LoadByte(w[k * 3]) || w[k * 3].base != w[0].base || !TestSelf8(w[k * 3 + 1], w[k * 3].reg) || !code::ConditionalJump(w[k * 3 + 2]) ||
                w[k * 3 + 2].target != w[2].target)
                return;
        if (Condition(w[2]) != 5 || Condition(w[5]) != 4 || Condition(w[8]) != 4) return;
        found.insert({static_cast<std::int32_t>(w[0].disp), static_cast<std::int32_t>(w[3].disp)});
    });
    if (found.size() != 1) {
        part.why = std::to_string(found.size()) + " different body filters refuse a character and keep what collides, not one";
        return part;
    }
    p.bodyIsCharacter = found.begin()->first;
    p.bodyCollides = found.begin()->second;
    part.value = p;
    return part;
}

// cPlayerFlashLight::SetActive's ask whether the hands' first current model
// is the flashlight before it puts it away: mov r, [flashlight + init]; mov
// m, [r + hands]; mov m, [m + slot]; test m, m; je; add m, name; push
// "Flashlight"; push m; call the string compare. Its `init` is the global object:
// the same function reads the player off it. Each as (hands, slot, name).
std::set<std::tuple<std::int32_t, std::int32_t, std::int32_t>> FlashlightTests(const code::Code& c, const Core& core) {
    constexpr std::size_t kSetActiveWindow = 6;
    // The player read a few instructions after its owner is loaded.
    constexpr std::size_t kPlayerReach = 3;
    std::set<std::tuple<std::int32_t, std::int32_t, std::int32_t>> found;
    for (const std::uintptr_t s : c.Strings("Flashlight")) {
        if (!c.image().rdata.Holds(s)) continue;
        for (const std::uintptr_t at : c.Naming(static_cast<std::uint32_t>(s))) {
            const Insn push = code::Decode(at).value();
            if (push.opcode != 0x68) continue;
            const std::vector<Insn> b = c.Before(at, kSetActiveWindow);
            if (b.size() != kSetActiveWindow) continue;
            std::int32_t member = 0, hands = 0, slot = 0;
            const int init = LoadFrom(b[0], b[0].base, member);
            if (init < 0 || !Own(b[0])) continue;
            const int m = LoadFrom(b[1], init, hands);
            std::int32_t d = 0;
            if (m < 0 || LoadFrom(b[2], m, slot) != m || !TestSelf32(b[3], m) || !code::ConditionalJump(b[4]) || Condition(b[4]) != 4) continue;
            if (b[5].opcode != 0x83 || b[5].mod != 3 || b[5].reg != 0 || b[5].rm != m || !b[5].has_imm) continue;
            const std::optional<Insn> after = code::Decode(code::Next(push));
            if (!after || after->opcode != 0x50 + static_cast<unsigned>(m)) continue;
            const int self = b[0].base;
            const std::vector<Insn> body = c.Body(StartOf(c, at), 2000);
            bool readsPlayer = false;
            for (std::size_t i = 0; i < body.size() && !readsPlayer; ++i) {
                const int r = LoadFrom(body[i], self, d);
                if (r < 0 || d != member) continue;
                for (std::size_t j = i + 1; j < body.size() && j <= i + kPlayerReach && !readsPlayer; ++j)
                    readsPlayer = LoadFrom(body[j], r, d) >= 0 && d == core.player;
            }
            if (readsPlayer) found.insert({hands, slot, static_cast<std::int32_t>(b[5].imm)});
        }
    }
    return found;
}

// cPlayerHands' current models: the constructor stores their count as an
// immediate, then clears them from the first `slot` (a lea of it) stepping a
// register by the slot's stride. Each as (count's offset, n, stride).
std::set<std::tuple<std::int32_t, std::int32_t, std::int32_t>> HandSlotClears(const code::Code& c, std::int32_t slot) {
    constexpr std::size_t kLeaReach = 3;
    constexpr std::size_t kStrideReach = 6;
    constexpr std::uint32_t kMostSlots = 8;
    constexpr std::uint32_t kWidestSlot = 0x40;
    std::set<std::tuple<std::int32_t, std::int32_t, std::int32_t>> found;
    c.Sweep(kLeaReach + 1, [&](std::span<const Insn> w) {
        const Insn& lea = w.back();
        if (lea.opcode != 0x8D || !Own(lea) || lea.disp != slot) return;
        for (std::size_t k = 0; k + 1 < w.size(); ++k) {
            const Insn& set = w[k];
            const std::uint32_t n = static_cast<std::uint32_t>(set.imm);
            if (set.opcode != 0xC7 || set.reg != 0 || !Own(set) || set.base != lea.base || !set.has_imm || n == 0 || n > kMostSlots) continue;
            for (const Insn& in : From(code::Next(lea), kStrideReach)) {
                const std::uint32_t stride = static_cast<std::uint32_t>(in.imm);
                if (in.opcode == 0x83 && in.mod == 3 && in.reg == 0 && in.rm == lea.reg && in.has_imm && stride > 0 && stride <= kWidestSlot) {
                    found.insert({static_cast<std::int32_t>(set.disp), static_cast<std::int32_t>(n), static_cast<std::int32_t>(stride)});
                    break;
                }
            }
        }
    });
    return found;
}

// cPlayerHands::Update, the function that walks the current models from
// their first `slot` (lea r, [this + slot]) up to their `count`, and sets
// each one's mesh entity where the camera holds it: mov ecx, [model +
// entity]; call SetMatrix. Each as (entity, SetMatrix,
// its local matrix).
std::set<std::tuple<std::int32_t, std::uintptr_t, std::int32_t>> HandModelSetters(const code::Code& c, std::int32_t slot, std::int32_t count) {
    std::map<std::uintptr_t, std::optional<std::int32_t>> shaped;
    std::map<std::uintptr_t, bool> walkers;  // by function: whether it walks the slots
    std::set<std::tuple<std::int32_t, std::uintptr_t, std::int32_t>> setters;
    c.Sweep(2, [&](std::span<const Insn> w) {
        if (w.size() < 2 || !code::Call(w[1])) return;
        const Insn& load = w[0];
        if (load.opcode != 0x8B || load.reg != code::kEcx || !Own(load) || load.mod == 0) return;
        auto it = shaped.find(w[1].target);
        if (it == shaped.end()) it = shaped.emplace(w[1].target, SetMatrixLocal(w[1].target)).first;
        if (!it->second) return;
        const std::uintptr_t start = StartOf(c, w[1].rva);
        auto walker = walkers.find(start);
        if (walker == walkers.end()) {
            const std::vector<Insn> body = c.Body(start, 2000);
            const int self = ThisRegister(body);
            bool walks = false, counts = false;
            for (const Insn& in : body) {
                walks = walks || (in.opcode == 0x8D && Member(in, self) && in.disp == slot);
                counts = counts || (in.opcode == 0x8B && Member(in, self) && in.disp == count);
            }
            walker = walkers.emplace(start, walks && counts).first;
        }
        if (walker->second) setters.insert({static_cast<std::int32_t>(load.disp), w[1].target, *it->second});
    });
    return setters;
}

// The hands, out of cPlayerFlashLight::SetActive (FlashlightTests), the
// models' slots out of cPlayerHands' constructor (HandSlotClears), and the
// SetMatrix cPlayerHands::Update sets each model's entity with
// (HandModelSetters).
Part<Hands> FindHands1(const code::Code& c, const Core& core) {
    Part<Hands> part;
    const auto found = FlashlightTests(c, core);
    if (found.size() != 1) {
        part.why = std::to_string(found.size()) + " places ask whether the hands' first model is the flashlight as the backend knows it, not one";
        return part;
    }
    const auto [hands, slot, name] = *found.begin();
    const auto clears = HandSlotClears(c, slot);
    if (clears.size() != 1) {
        part.why = std::to_string(clears.size()) + " different counts and strides are set where the hands' models are cleared from +" +
                   Hex(static_cast<std::uint32_t>(slot)) + ", not cPlayerHands' constructor's one";
        return part;
    }
    const auto [count, slots, stride] = *clears.begin();
    const auto setters = HandModelSetters(c, slot, count);
    if (setters.size() != 1) {
        part.why = std::to_string(setters.size()) + " functions walk the hands' models and set a member of each through SetMatrix, not one";
        return part;
    }
    Hands h;
    h.chain = {hands};
    for (std::int32_t i = 0; i < slots; ++i) h.held.push_back(slot + i * stride);
    h.name = name;
    h.text = StringLayout{kStringText, kStringSize, kStringCapacity};
    std::tie(h.entity, h.setMatrix, h.localMatrix) = *setters.begin();
    part.value = h;
    return part;
}

}  // namespace

Found shape::DiscoverHpl1(const code::Code& c, const std::vector<std::uintptr_t>& calls) {
    Found f;
    Core& core = f.core;
    core.generation = Generation::Hpl1;
    core.updateRenderList = calls[0];
    core.render = calls[1];
    if (Pops(calls[0]) != kCullPops || Pops(calls[1]) != kRenderPops)
        Fail("the main loop's two calls on the scene at " + Hex(calls[0]) + " and " + Hex(calls[1]) + " do not pop UpdateRenderList's " +
             std::to_string(kCullPops) + " and Render's " + std::to_string(kRenderPops) + " bytes");
    std::uintptr_t rendererCull = 0;
    ReadScene(core.updateRenderList, core.render, core, rendererCull);
    ReadCamera(c, rendererCull, core.camera);
    core.camera.dirty.push_back(SetterMoveByte(c, core.camera));
    f.scripts = Scripts(c);
    BaseAndPlayer(Script(f.scripts, kHealth), core);
    const Part<PlayerActive> active = FindActive(c, f.scripts);
    if (!active.value) Fail(active.why);
    core.active = *active.value;
    const std::uintptr_t player = PlayerVtable(c);
    const std::uintptr_t onDraw = c.Entries(player)[0];
    if (Pops(onDraw) != kOnDrawPops) Fail("the player's OnDraw at " + Hex(onDraw) + " pops arguments; it takes none");
    const std::vector<Insn> drawBody = c.Body(onDraw, 3000);
    const int self = ThisRegister(drawBody, kLongOpening);
    const Part<ButtonHandler> buttons = FindButtons(c);
    if (!buttons.value) Fail(buttons.why);
    core.buttons = *buttons.value;
    f.physics = FindPhysics(c);
    f.cursor = FindCursor(c, onDraw, drawBody, self, core);
    f.crosshair.why = "HPL1 draws its crosshair through the player's cursor";
    f.hands = FindHands1(c, core);
    return f;
}

}  // namespace uht::hpl::found
