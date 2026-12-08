// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <cctype>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <tuple>
#include <utility>

#include "discover.h"
#include "shape.h"

// HPL2, as Amnesia: The Dark Descent builds it: its own classes are found
// through their RTTI.
namespace uht::hpl::found {
namespace {

using code::Insn;
using namespace shape;

// The script functions registered with no arguments are the ones a profile's
// paths can call; these few, with arguments, are read for what their code says.
constexpr const char* kHealth = "GetPlayerHealth";
constexpr const char* kBodyMass = "GetBodyMass";
// A registration names its function within this many instructions of
// pushing its declaration.
constexpr int kRegistrationReach = 10;
// The player's camera offset must be read before this many of the frustum's calls.
constexpr int kMinCameraVotes = 2;
// "<type> <Name>(" at the start of a script declaration: the name and what it returns.
bool ParseDeclaration(const std::string& d, std::string& name, char& returns) {
    const std::size_t space = d.find(' ');
    const std::size_t paren = d.find('(');
    if (space == std::string::npos || paren == std::string::npos || paren <= space + 1) return false;
    const std::string type = d.substr(0, space);
    if (type == "void") returns = 'v';
    else if (type == "bool") returns = 'b';
    else if (type == "int") returns = 'i';
    else if (type == "float") returns = 'f';
    else if (type == "string" || type == "string&") returns = 's';
    else return false;
    name = d.substr(space + 1, paren - space - 1);
    if (name.empty()) return false;
    for (const char ch : name)
        if (!std::isalnum(static_cast<unsigned char>(ch)) && ch != '_') return false;
    return d.back() == ')';
}

// Every script function the game registers: the push of its declaration,
// then within a few instructions the push of its function.
std::map<std::string, ScriptFunction> Scripts(const code::Code& c) {
    std::map<std::string, ScriptFunction> out;
    std::set<std::string> twice;
    const code::Image& im = c.image();
    c.Sweep(1, [&](std::span<const Insn> w) {
        const Insn& in = w.back();
        const std::uintptr_t pushed = static_cast<std::uint32_t>(in.imm);
        if (in.opcode != 0x68 || !in.has_imm || !im.rdata.Holds(pushed)) return;
        const std::string decl = ReadText(c, pushed);
        std::string name;
        char returns = 'v';
        if (!ParseDeclaration(decl, name, returns)) return;
        // The declaration's string is built with one call; the call that
        // registers the pair comes after the function's push. A second call,
        // or another string pushed, is the next registration.
        std::uintptr_t at = code::Next(in);
        int calls = 0;
        for (int i = 0; i < kRegistrationReach; ++i) {
            const std::optional<Insn> decoded = code::Decode(at);
            if (!decoded || code::Ret(*decoded)) return;
            const Insn& next = *decoded;
            const std::uintptr_t arg = static_cast<std::uint32_t>(next.imm);
            if (code::Call(next) || code::IndirectCall(next)) {
                if (++calls == 2) return;
            }
            if (next.opcode == 0x68 && next.has_imm && im.rdata.Holds(arg)) return;
            if (next.opcode == 0x68 && next.has_imm && im.text.Holds(arg)) {
                const auto [it, added] = out.try_emplace(name, ScriptFunction{arg, returns, decl, PopsNoArguments(arg)});
                if (!added && it->second.function != arg) twice.insert(name);
                return;
            }
            at = code::Next(next);
        }
    });
    for (const std::string& name : twice) out.erase(name);
    return out;
}

// cCamera::GetProjectionMatrix, by its shape: it tests its own byte, then
// hands the perspective builder (near, far, FOV, aspect) as the first four
// floats on the stack, each loaded from the camera.
bool ReadProjection(const code::Code& c, std::uintptr_t f, CameraLayout& out) {
    const std::vector<Insn> body = c.Body(f, 200);
    const int self = ThisRegister(body);
    if (!DirtyByte(body, self)) return false;
    std::map<std::int32_t, std::int32_t> slot;  // [esp + k] <- [this + x]
    std::optional<std::int32_t> loaded;  // the camera member on the x87 stack
    for (const Insn& in : body) {
        if (code::Call(in)) break;
        if (!X87(in)) continue;
        if (FldM32(in) && in.base == self && in.index < 0) {
            loaded = static_cast<std::int32_t>(in.disp);
            continue;
        }
        if (loaded && FstpM32(in) && in.base == code::kEsp && in.index < 0) slot.emplace(static_cast<std::int32_t>(in.disp), *loaded);
        loaded.reset();
    }
    if (!slot.count(0) || !slot.count(4) || !slot.count(8) || !slot.count(12)) return false;
    out.nearClip = slot[0];
    out.fov = slot[8];
    out.aspect = slot[12];
    return true;
}

// The frustum getter among the render's callees: it tests its own byte and
// calls the view's builder; its other callee builds the projection.
std::uintptr_t ReadCamera(const code::Code& c, std::uintptr_t render, CameraLayout& out) {
    std::set<std::uintptr_t> tried;
    std::uintptr_t found = 0;
    for (const Insn& in : c.Body(render, 1500)) {
        if (!code::Call(in) || !tried.insert(in.target).second) continue;
        const std::vector<Insn> body = c.Body(in.target, 300);
        const int self = ThisRegister(body);
        const auto frustumDirty = DirtyByte(body, self);
        if (!frustumDirty) continue;
        CameraLayout layout;
        bool view = false, projection = false;
        for (const Insn& call : body) {
            if (!code::Call(call)) continue;
            if (!view && ReadView(c, call.target, layout)) view = true;
            else if (!projection && ReadProjection(c, call.target, layout)) projection = true;
        }
        if (!view || !projection) continue;
        if (found) Fail("the render at " + Hex(render) + " calls two functions shaped as the camera's frustum getter: " + Hex(found) + " and " + Hex(in.target));
        layout.dirty.push_back(*frustumDirty);
        out = layout;
        found = in.target;
    }
    if (!found) Fail("the render at " + Hex(render) + " calls no function shaped as the camera's frustum getter (a tested byte, the view and the projection)");
    return found;
}

// The player's camera offset: the member read off [[base] + player] for the
// frustum getter's this, before the most of its calls.
std::int32_t PlayerCamera(const code::Code& c, std::uintptr_t frustum, const Core& core) {
    std::map<std::int32_t, int> votes;
    for (const std::uintptr_t site : c.CallsTo(frustum)) {
        const std::vector<Insn> before = c.Before(site, 7);
        int baseReg = -1, playerReg = -1, cameraReg = -1;
        std::int32_t camera = 0;
        for (const Insn& in : before) {
            int reg = -1;
            std::int32_t d = 0;
            if (const auto a = LoadAbs(in, reg); a && *a == core.base) {
                baseReg = reg;
                continue;
            }
            if (baseReg >= 0 && LoadFrom(in, baseReg, d) >= 0 && d == core.player) {
                playerReg = in.reg;
                continue;
            }
            if (playerReg >= 0 && LoadFrom(in, playerReg, d) >= 0) {
                cameraReg = in.reg;
                camera = d;
                continue;
            }
            if (cameraReg >= 0 && MovToEcx(in) == cameraReg) cameraReg = code::kEcx;
        }
        if (cameraReg == code::kEcx) ++votes[camera];
    }
    std::int32_t best = 0;
    int most = 0, next = 0;
    for (const auto& [offset, n] : votes) {
        if (n > most) {
            next = most;
            most = n;
            best = offset;
        } else if (n > next) {
            next = n;
        }
    }
    if (most < kMinCameraVotes || next == most)
        Fail("no one member of the player is read for the frustum getter's this often enough (" + std::to_string(most) + " calls, the next " +
             std::to_string(next) + ")");
    return best;
}

// cLuxInputHandler::Update's switch on the state: mov r, [this + state];
// dec r; cmp r, 8; ja; jmp [r*4 + table]. The state's offset, or nothing.
std::optional<std::int32_t> StateSwitch(const code::Code& c, std::uintptr_t f) {
    const std::vector<Insn> body = c.Body(f, 80);
    const int self = ThisRegister(body);
    for (std::size_t i = 0; i + 3 < body.size(); ++i) {
        std::int32_t state = 0;
        const int r = LoadFrom(body[i], self, state);
        if (r < 0) continue;
        std::size_t j = i + 1;
        if (body[j].opcode == 0x48 + static_cast<unsigned>(r) || (body[j].opcode == 0xFF && body[j].mod == 3 && body[j].reg == 1 && body[j].rm == r)) ++j;
        const Insn& cmp = body[j];
        const bool cmp8 = (cmp.opcode == 0x83 && cmp.reg == 7 && cmp.mod == 3 && cmp.rm == r && cmp.imm == 8);
        if (!cmp8 || !code::ConditionalJump(body[j + 1])) continue;
        if (j + 2 >= body.size() || !code::IndirectJump(body[j + 2]) || body[j + 2].index != r) continue;
        return state;
    }
    return std::nullopt;
}

// The state the constructor starts the handler in, the one it is in during
// play: the immediates stored to [this + state] by the functions that store
// the vtable into their object.
std::set<std::uint32_t> StartingStates(const code::Code& c, std::uintptr_t vtable, std::int32_t state) {
    std::set<std::uint32_t> values;
    for (const std::uintptr_t at : c.Naming(static_cast<std::uint32_t>(vtable))) {
        const Insn store = code::Decode(at).value();
        if (store.opcode != 0xC7 || store.reg != 0 || !Own(store) || store.disp != 0 || static_cast<std::uint32_t>(store.imm_raw) != vtable) continue;
        for (const Insn& in : c.Body(StartOf(c, at), 2000))
            if (in.opcode == 0xC7 && in.reg == 0 && Member(in, store.base) && in.disp == state && in.has_imm) values.insert(static_cast<std::uint32_t>(in.imm_raw));
    }
    return values;
}

Part<InputState> FindInput(const code::Code& c) {
    Part<InputState> part;
    const auto vtables = c.Vtables(".?AVcLuxInputHandler@@");
    if (vtables.size() != 1) {
        part.why = "the game has " + std::to_string(vtables.size()) + " vtables for cLuxInputHandler, not one";
        return part;
    }
    std::map<std::uintptr_t, std::int32_t> updates;
    for (const std::uintptr_t e : c.Entries(vtables[0]))
        if (const auto state = StateSwitch(c, e)) updates.emplace(e, *state);
    if (updates.size() != 1) {
        part.why = std::to_string(updates.size()) +
                   " entries of cLuxInputHandler's vtable switch on a member of their own over the nine input states, not Update alone";
        return part;
    }
    const std::int32_t state = updates.begin()->second;
    const std::set<std::uint32_t> starts = StartingStates(c, vtables[0], state);
    if (starts.size() != 1) {
        part.why = "cLuxInputHandler's constructor stores " + std::to_string(starts.size()) + " different states to +" +
                   Hex(static_cast<std::uint32_t>(state)) + ", not the game state alone";
        return part;
    }
    part.value = InputState{vtables[0], state, static_cast<std::int32_t>(*starts.begin())};
    return part;
}

Part<Physics> FindPhysics(const code::Code& c, const std::map<std::string, ScriptFunction>& scripts, const Core& core) {
    Part<Physics> part;
    Physics p;
    // The chain to the current map's physics world, off GetBodyMass:
    // mov r, [base]; mov r, [r + a]; ...; then a call with the world as this.
    const auto mass = scripts.find(kBodyMass);
    if (mass == scripts.end()) {
        part.why = "the game registers no GetBodyMass";
        return part;
    }
    int reg = -1;
    bool started = false;
    for (const Insn& in : From(mass->second.function, 24)) {
        int r = -1;
        if (!started) {
            if (const auto a = LoadAbs(in, r); a && *a == core.base) {
                reg = r;
                started = true;
            }
            continue;
        }
        std::int32_t d = 0;
        if (LoadFrom(in, reg, d) >= 0) {
            p.chain.push_back(d);
            reg = in.reg;
            continue;
        }
        if (code::Call(in)) break;
    }
    if (p.chain.empty() || reg != code::kEcx) {
        part.why = "GetBodyMass at " + Hex(mass->second.function) + " does not reach the physics world off the global object as the backend knows it";
        return part;
    }
    // CastRay: the one entry of the Newton world's vtable that calls NewtonWorldRayCast.
    const std::uintptr_t rayCast = c.ImportSlot("Newton.dll", "NewtonWorldRayCast");
    const auto worlds = c.Vtables(".?AVcPhysicsWorldNewton@hpl@@");
    if (!rayCast || worlds.size() != 1) {
        part.why = "the game imports no NewtonWorldRayCast, or has no one vtable for cPhysicsWorldNewton";
        return part;
    }
    const auto entries = c.Entries(worlds[0]);
    std::optional<std::size_t> slot;
    for (std::size_t i = 0; i < entries.size(); ++i)
        for (const Insn& in : c.Body(entries[i], 200))
            if (code::IndirectCall(in) && in.IsAbsolute() && static_cast<std::uint32_t>(in.disp) == rayCast) {
                if (slot && *slot != i) {
                    part.why = "two entries of the Newton world's vtable call NewtonWorldRayCast";
                    return part;
                }
                slot = i;
            }
    if (!slot) {
        part.why = "no entry of the Newton world's vtable calls NewtonWorldRayCast";
        return part;
    }
    p.worldVtable = worlds[0];
    p.castRaySlot = static_cast<std::int32_t>(*slot * 4);
    // The attack ray's BeforeIntersect: cmp byte [body + character], 0; jne
    // (refused); cmp byte [body + collides], 0; je (refused).
    const auto attacks = c.Vtables(".?AVcLuxAttackRayCallback@@");
    if (attacks.size() != 1 || c.Entries(attacks[0]).empty()) {
        part.why = "the game has no one vtable for cLuxAttackRayCallback";
        return part;
    }
    const std::vector<Insn> before = c.Body(c.Entries(attacks[0])[0], 30);
    std::vector<std::pair<std::int32_t, unsigned>> tests;
    for (std::size_t i = 0; i + 1 < before.size(); ++i)
        if (CmpByteZero(before[i]) && before[i].base != code::kEcx && code::ConditionalJump(before[i + 1]))
            tests.emplace_back(static_cast<std::int32_t>(before[i].disp), Condition(before[i + 1]));
    // jne is 75 / 0F 85, je 74 / 0F 84.
    if (tests.size() < 2 || tests[0].second != 5 || tests[1].second != 4) {
        part.why = "cLuxAttackRayCallback::BeforeIntersect does not test a body's character and collide bytes as the backend knows it";
        return part;
    }
    p.bodyIsCharacter = tests[0].first;
    p.bodyCollides = tests[1].first;
    part.value = p;
    return part;
}

// Whether `in` is a call or writes ecx. Callers look for their own load of
// ecx before asking.
bool ClobbersEcx(const Insn& in) {
    if (code::Call(in) || code::IndirectCall(in)) return true;
    // mov ecx, imm; inc, dec, pop ecx; xchg eax, ecx.
    if (in.opcode == 0xB9 || in.opcode == 0x41 || in.opcode == 0x49 || in.opcode == 0x59 || in.opcode == 0x91) return true;
    if (!in.has_modrm) return false;
    // Opcodes that write their reg operand: mov, lea, the ALU ops, movzx,
    // movsx, imul, xchg and cmovcc.
    static const std::set<unsigned> toReg = {0x8B, 0x8D, 0x03, 0x0B, 0x13, 0x1B, 0x23, 0x2B, 0x33, 0x69, 0x6B, 0x87};
    static const std::set<unsigned> toReg0F = {0xB6, 0xB7, 0xBE, 0xBF, 0xAF};
    const bool writesReg = in.map == 1 ? toReg0F.contains(in.opcode2) || (in.opcode2 >= 0x40 && in.opcode2 <= 0x4F) : toReg.contains(in.opcode);
    if (in.reg == code::kEcx && writesReg) return true;
    if (in.mod != 3 || in.rm != code::kEcx) return false;
    // Opcodes that write their register r/m operand: mov, the ALU ops, xchg,
    // the immediate ALU group (not cmp), shifts, not and neg, inc and dec.
    static const std::set<unsigned> toRm = {0x89, 0x01, 0x09, 0x11, 0x19, 0x21, 0x29, 0x31, 0x87, 0xC1, 0xD1, 0xD3};
    if (in.map == 0 && toRm.contains(in.opcode)) return true;
    if ((in.opcode == 0x81 || in.opcode == 0x83) && in.reg != 7) return true;
    if (in.opcode == 0xF7 && (in.reg == 2 || in.reg == 3)) return true;
    return in.opcode == 0xFF && (in.reg == 0 || in.reg == 1);
}

// cLuxPlayer::DrawHud, by its shape: it reads the HUD's centre size off the
// global object first, and draws the crosshair through the first call on the
// game HUD set. The crosshair with all but its virtual size, or nothing.
std::optional<Crosshair> ReadDrawHud(const code::Code& c, std::uintptr_t drawHud, const Core& core) {
    Crosshair x;
    x.drawHud = drawHud;
    const std::vector<Insn> body = c.Body(drawHud, 200);
    int baseReg = -1;
    std::vector<std::int32_t> sizes;
    for (std::size_t i = 0; i < body.size(); ++i) {
        const Insn& in = body[i];
        int r = -1;
        if (const auto a = LoadAbs(in, r); a && *a == core.base) {
            baseReg = r;
            continue;
        }
        if (sizes.size() < 2 && baseReg >= 0 && FldM32(in) && in.base == baseReg && in.index < 0) {
            sizes.push_back(static_cast<std::int32_t>(in.disp));
            continue;
        }
        std::int32_t set = 0;
        if (baseReg >= 0 && LoadFrom(in, baseReg, set) == code::kEcx) {
            for (std::size_t j = i + 1; j < body.size() && j < i + 8; ++j) {
                if (code::Call(body[j])) {
                    x.drawGfx = body[j].target;
                    x.drawnFrom = code::Next(body[j]);
                    x.hudSet = set;
                    break;
                }
                if (code::IndirectCall(body[j])) break;
            }
            if (x.drawGfx) break;
        }
    }
    if (sizes.size() != 2 || sizes[1] != sizes[0] + 4 || !x.drawGfx) return std::nullopt;
    return x;
}

// "GameHud" sits straight after a float constant in .rdata, with no NUL
// before it, so Code::Strings does not see it: each place in .rdata the
// NUL-terminated name starts.
std::vector<std::uintptr_t> RdataText(const code::Code& c, const std::string& text) {
    std::vector<std::uintptr_t> out;
    const auto& r = c.image().rdata;
    const auto* bytes = static_cast<const char*>(code::Bytes(r.begin));
    for (std::uintptr_t o = 0; o + text.size() + 1 <= r.end - r.begin; ++o)
        if (std::memcmp(bytes + o, text.c_str(), text.size() + 1) == 0) out.push_back(r.begin + o);
    return out;
}

// The HUD's virtual size: the function that names the "GameHud" set hands a
// member of the global object first to the set's SetVirtualSize, by a lea of
// that member pushed for a call on the set held at hudSet, with only x87
// stores between the lea and the push. Each member so handed.
std::set<std::int32_t> HudVirtualSizes(const code::Code& c, std::int32_t hudSet) {
    std::set<std::int32_t> found;
    for (const std::uintptr_t text : RdataText(c, "GameHud")) {
        for (const std::uintptr_t at : c.Naming(static_cast<std::uint32_t>(text))) {
            if (code::Decode(at).value().opcode != 0x68) continue;
            const std::vector<Insn> whole = c.Body(StartOf(c, at), 2000);
            // InitGame sets up its exception frame before it moves this out of ecx.
            const int self = ThisRegister(whole, 32);
            bool onSet = false;
            std::optional<std::pair<int, std::int32_t>> lea;  // (register, member)
            std::optional<std::int32_t> pushed;
            for (const Insn& in : whole) {
                if (in.rva <= at) continue;
                if (code::Call(in)) {
                    if (onSet && pushed) found.insert(*pushed);
                    onSet = false;
                    pushed.reset();
                    lea.reset();
                    continue;
                }
                if (in.opcode == 0x8B && in.reg == code::kEcx && in.HasMemory()) {
                    onSet = Member(in, self) && in.disp == hudSet;
                    continue;
                }
                if (in.opcode == 0x8D && Member(in, self)) {
                    if (in.reg == code::kEcx) onSet = false;
                    lea = std::pair{static_cast<int>(in.reg), static_cast<std::int32_t>(in.disp)};
                    pushed.reset();
                    continue;
                }
                if (in.opcode >= 0x50 && in.opcode <= 0x57) {
                    pushed.reset();
                    if (lea && lea->first == static_cast<int>(in.opcode - 0x50)) pushed = lea->second;
                    lea.reset();
                    continue;
                }
                if (!X87(in)) {
                    lea.reset();
                    pushed.reset();
                }
                if (ClobbersEcx(in)) onSet = false;
            }
        }
    }
    return found;
}

Part<Crosshair> FindCrosshair(const code::Code& c, const Core& core) {
    Part<Crosshair> part;
    const auto players = c.Vtables(".?AVcLuxPlayer@@");
    if (players.size() != 1) {
        part.why = "the game has " + std::to_string(players.size()) + " vtables for cLuxPlayer, not one";
        return part;
    }
    // OnDraw ends by drawing the HUD: the entry whose last direct call is shaped as DrawHud.
    std::map<std::uintptr_t, Crosshair> huds;
    for (const std::uintptr_t e : c.Entries(players[0])) {
        std::uintptr_t last = 0;
        for (const Insn& in : c.Body(e, 200))
            if (code::Call(in)) last = in.target;
        if (!last || huds.count(last)) continue;
        if (const auto x = ReadDrawHud(c, last, core)) huds.emplace(last, *x);
    }
    if (huds.size() != 1) {
        part.why = std::to_string(huds.size()) +
                   " entries of cLuxPlayer's vtable end by calling a function shaped as DrawHud (the HUD's centre size and a draw on a HUD set off "
                   "the global object), not OnDraw alone";
        return part;
    }
    Crosshair x = huds.begin()->second;
    const std::set<std::int32_t> sizes = HudVirtualSizes(c, x.hudSet);
    if (sizes.size() != 1) {
        part.why = std::to_string(sizes.size()) + " members are handed first to SetVirtualSize on the game HUD set at +" +
                   Hex(static_cast<std::uint32_t>(x.hudSet)) + " after \"GameHud\" is named, not the HUD's virtual size alone";
        return part;
    }
    x.virtualSize = *sizes.begin();
    part.value = x;
    return part;
}

// VS2008's std::string keeps short names inline while their capacity is
// under this, and its length right before its capacity.
constexpr std::uint32_t kInlineCapacity = 16;
constexpr std::int32_t kSizeBeforeCapacity = 4;

// GetHandObject: the one caller of the function that names
// "/models/hand_objects/" (LoadHandObject). 0, with `why`, when there is not one.
std::uintptr_t HandObjectGetter(const code::Code& c, std::string& why) {
    std::set<std::uintptr_t> loaders;
    for (const std::uintptr_t text : c.Strings("/models/hand_objects/"))
        for (const std::uintptr_t at : c.Naming(static_cast<std::uint32_t>(text))) loaders.insert(StartOf(c, at));
    if (loaders.size() != 1) {
        why = std::to_string(loaders.size()) + " functions name \"/models/hand_objects/\", not LoadHandObject alone";
        return 0;
    }
    const std::uintptr_t load = *loaders.begin();
    std::set<std::uintptr_t> getters;
    for (const std::uintptr_t site : c.CallsTo(load)) getters.insert(StartOf(c, site));
    if (getters.size() != 1) {
        why = std::to_string(getters.size()) + " functions call the hand object loader at " + Hex(load) + ", not GetHandObject alone";
        return 0;
    }
    return *getters.begin();
}

// Where a hand object keeps its name, from GetHandObject's compare of each
// loaded one's: add r, name; cmp dword [r + capacity], 16. False when it
// makes none.
bool ReadHandObjectName(const code::Code& c, std::uintptr_t getter, Hands& h) {
    const std::vector<Insn> body = c.Body(getter, 400);
    for (std::size_t i = 0; i + 1 < body.size() && !h.text.capacity; ++i) {
        const Insn& add = body[i];
        const Insn& cmp = body[i + 1];
        if (add.opcode == 0x83 && add.mod == 3 && add.reg == 0 && add.has_imm && cmp.opcode == 0x83 && cmp.reg == 7 && cmp.HasMemory() && cmp.base == add.rm &&
            cmp.index < 0 && cmp.has_imm && cmp.imm == kInlineCapacity) {
            h.name = static_cast<std::int32_t>(add.imm);
            h.text = StringLayout{0, static_cast<std::int32_t>(cmp.disp) - kSizeBeforeCapacity, static_cast<std::int32_t>(cmp.disp)};
        }
    }
    return h.text.capacity != 0;
}

// SetActiveHandObject: the caller of GetHandObject that opens by testing the
// arms' mesh entity (cmp dword [this + entity], 0), with that member's
// offset in `entity`. 0, with `why`, when there is not one.
std::uintptr_t SetActiveHandObject(const code::Code& c, std::uintptr_t getter, std::int32_t& entity, std::string& why) {
    constexpr std::size_t kOpening = 8;
    std::set<std::uintptr_t> setters;
    std::optional<std::int32_t> tested;
    for (const std::uintptr_t site : c.CallsTo(getter)) {
        const std::uintptr_t start = StartOf(c, site);
        const std::vector<Insn> body = c.Body(start, 200);
        const int self = ThisRegister(body);
        for (std::size_t i = 0; i < body.size() && i < kOpening; ++i)
            if (body[i].opcode == 0x83 && body[i].reg == 7 && Member(body[i], self) && body[i].has_imm && body[i].imm == 0) {
                setters.insert(start);
                tested = static_cast<std::int32_t>(body[i].disp);
                break;
            }
    }
    if (setters.size() != 1) {
        why = std::to_string(setters.size()) + " callers of GetHandObject open by testing a member of the hands, not SetActiveHandObject alone";
        return 0;
    }
    entity = *tested;
    return *setters.begin();
}

// The hands' current object: SetActiveHandObject hands the object to the
// call after GetHandObject's (SetCurrentHandObject), which first compares its
// current object with it.
std::optional<std::int32_t> CurrentHandObject(const code::Code& c, std::uintptr_t setActive, std::uintptr_t getter) {
    std::uintptr_t setCurrent = 0;
    bool past = false;
    for (const Insn& in : c.Body(setActive, 200)) {
        if (code::Call(in) && in.target == getter) past = true;
        else if (past && code::Call(in)) {
            setCurrent = in.target;
            break;
        }
    }
    const std::vector<Insn> body = setCurrent ? c.Body(setCurrent, 60) : std::vector<Insn>{};
    const int self = ThisRegister(body);
    int argument = -1;
    std::optional<std::int32_t> current;
    for (std::size_t i = 0; i + 1 < body.size() && !current; ++i) {
        const Insn& in = body[i];
        if (in.opcode == 0x8B && in.HasMemory() && (in.base == code::kEbp || in.base == code::kEsp) && in.index < 0 && in.disp > 0) argument = in.reg;
        std::int32_t d = 0;
        const int r = LoadFrom(in, self, d);
        const Insn& cmp = body[i + 1];
        if (r >= 0 && argument >= 0 && cmp.mod == 3 &&
            ((cmp.opcode == 0x3B && cmp.reg == r && cmp.rm == argument) || (cmp.opcode == 0x39 && cmp.reg == argument && cmp.rm == r)))
            current = d;
    }
    return current;
}

// The members each call of SetActiveHandObject loads ecx from.
std::set<std::int32_t> HandsMembers(const code::Code& c, std::uintptr_t setActive) {
    constexpr std::size_t kLoadReach = 6;
    std::set<std::int32_t> members;
    for (const std::uintptr_t site : c.CallsTo(setActive)) {
        const std::vector<Insn> before = c.Before(site, kLoadReach);
        for (auto it = before.rbegin(); it != before.rend(); ++it) {
            if (it->opcode == 0x8B && it->reg == code::kEcx && Own(*it)) {
                members.insert(static_cast<std::int32_t>(it->disp));
                break;
            }
            if (ClobbersEcx(*it)) break;
        }
    }
    return members;
}

// SetMatrix on the arms' entity: the latest load of ecx before the call is
// mov ecx, [this + entity], in a function of the hands' vtable or one it
// calls. Each as (SetMatrix, its local matrix).
std::set<std::pair<std::uintptr_t, std::int32_t>> ArmsSetMatrix(const code::Code& c, const Hands& h) {
    std::set<std::uintptr_t> functions;
    for (const std::uintptr_t e : c.Entries(h.vtable)) {
        functions.insert(e);
        for (const Insn& in : c.Body(e, 400))
            if (code::Call(in)) functions.insert(in.target);
    }
    std::set<std::pair<std::uintptr_t, std::int32_t>> found;
    for (const std::uintptr_t f : functions) {
        const std::vector<Insn> body = c.Body(f, 1000);
        const int self = ThisRegister(body);
        bool onEntity = false;
        for (const Insn& in : body) {
            if (code::Call(in) && onEntity)
                if (const auto local = SetMatrixLocal(in.target)) found.insert({in.target, *local});
            if (in.opcode == 0x8B && in.reg == code::kEcx && in.HasMemory()) onEntity = Member(in, self) && in.disp == h.entity;
            else if (ClobbersEcx(in)) onEntity = false;
        }
    }
    return found;
}

// Amnesia's hands, by the steps above: the hand object lookup's name compare,
// the test of the arms' entity before the current object is handed on, the
// player's member the hands are, and SetMatrix on the arms' entity.
Part<Hands> FindHands2(const code::Code& c, const Core& core) {
    Part<Hands> part;
    const auto vtables = c.Vtables(".?AVcLuxPlayerHands@@");
    if (vtables.size() != 1) {
        part.why = "the game has " + std::to_string(vtables.size()) + " vtables for cLuxPlayerHands, not one";
        return part;
    }
    const std::uintptr_t getter = HandObjectGetter(c, part.why);
    if (!getter) return part;
    Hands h;
    h.vtable = vtables[0];
    h.entityOfHands = true;
    if (!ReadHandObjectName(c, getter, h)) {
        part.why = "GetHandObject at " + Hex(getter) + " does not compare a hand object's name as the backend knows it";
        return part;
    }
    const std::uintptr_t setActive = SetActiveHandObject(c, getter, h.entity, part.why);
    if (!setActive) return part;
    const std::optional<std::int32_t> current = CurrentHandObject(c, setActive, getter);
    if (!current) {
        part.why = "SetActiveHandObject at " + Hex(setActive) + " hands the object to no function that compares its current one with it";
        return part;
    }
    h.held = {*current};
    const std::set<std::int32_t> members = HandsMembers(c, setActive);
    if (members.size() != 1) {
        part.why = "the calls of SetActiveHandObject load ecx from " + std::to_string(members.size()) + " different members, not the player's one";
        return part;
    }
    h.chain = {core.player, *members.begin()};
    const auto found = ArmsSetMatrix(c, h);
    if (found.size() != 1) {
        part.why = std::to_string(found.size()) + " functions shaped as SetMatrix are called on the arms' mesh entity, not one";
        return part;
    }
    std::tie(h.setMatrix, h.localMatrix) = *found.begin();
    part.value = h;
    return part;
}

}  // namespace

Found shape::DiscoverHpl2(const code::Code& c, std::uintptr_t render) {
    Found f;
    f.core.generation = Generation::Hpl2;
    f.scripts = Scripts(c);
    BaseAndPlayer(Script(f.scripts, kHealth), f.core);
    f.core.render = render;
    const std::uintptr_t frustum = ReadCamera(c, f.core.render, f.core.camera);
    f.core.camera.dirty.push_back(MoveByte(c, f.core.camera));
    f.core.playerCamera = PlayerCamera(c, frustum, f.core);
    const Part<PlayerActive> active = FindActive(c, f.scripts);
    if (!active.value) Fail(active.why);
    f.core.active = *active.value;
    const Part<InputState> input = FindInput(c);
    if (!input.value) Fail(input.why);
    f.core.input = *input.value;
    f.physics = FindPhysics(c, f.scripts, f.core);
    f.crosshair = FindCrosshair(c, f.core);
    f.cursor.why = "HPL2 draws its crosshair in the player's DrawHud";
    f.hands = FindHands2(c, f.core);
    return f;
}

}  // namespace uht::hpl::found
