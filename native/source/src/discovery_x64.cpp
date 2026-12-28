// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// discovery.h for the 64-bit Source engine (Garry's Mod's x86-64 branch,
// gmod_win64.exe). The things found are the 32-bit build's, by the same
// anchors (RTTI, telemetry strings, MASK_SHOT); what changes is how a
// function's shape is read. The x64 calling convention pops nothing and
// passes the first arguments in rcx, rdx, r8 and r9, so where the 32-bit
// build counts what a return pops, this one counts the argument slots a
// function reads (Walk::slots, MethodArguments), and where it reads pushes it
// reads what is moved into the argument registers. Shapes only a 32-bit game
// has (Portal 2's painted crosshair, Black Mesa's weapon-drawn crosshair and
// deferred light, INFRA's held light, Left 4 Dead 2's game rules) are not
// looked for, and say so in `why`.

#include "discovery.h"
#include "walk_x64.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <tuple>

namespace uht::source {
namespace {

using x64::Decode;
using x64::Insn;

constexpr int kRax = 0, kRcx = 1, kRdx = 2, kRsp = 4, kRbp = 5, kR8 = 8, kR9 = 9;

std::optional<int> TryArguments(const Image& image, Va at, std::uint32_t limit) {
    try {
        return MethodArguments(image, at, limit);
    } catch (const std::runtime_error&) {
        return std::nullopt;
    }
}

std::optional<Insn> TryDecode(const Image& image, Va at) {
    if (!image.InCode(at)) return std::nullopt;
    try {
        return Decode(image, at);
    } catch (const std::runtime_error&) {
        return std::nullopt;
    }
}

bool Volatile(int reg) { return reg == 0 || reg == 1 || reg == 2 || (reg >= 8 && reg <= 11); }

// The general register an instruction writes as its destination, or -1. Not
// exact: what discovery tracks only needs to be forgotten when overwritten.
int Destination(const Insn& i) {
    const std::uint8_t op = i.opcode;
    if ((op >= 0x58 && op <= 0x5F) || (op >= 0xB0 && op <= 0xBF) || (op >= 0x91 && op <= 0x97)) return i.reg;
    if (!i.modrm) return op == 0x99 ? kRdx : (op < 0x40 && ((op & 7) == 4 || (op & 7) == 5)) || op == 0x98 ? kRax : -1;
    if (op == 0x8B || op == 0x8A || op == 0x8D || op == 0x63 || op == 0x69 || op == 0x6B) return i.reg;
    if (op < 0x40 && (op & 2) && (op & 7) < 4 && op < 0x38) return i.reg;
    if (op == 0x0F && (i.opcode2 == 0xB6 || i.opcode2 == 0xB7 || i.opcode2 == 0xBE || i.opcode2 == 0xBF || i.opcode2 == 0xAF ||
                       (i.opcode2 >= 0x40 && i.opcode2 <= 0x4F) || i.opcode2 == 0x2C || i.opcode2 == 0x2D))
        return i.reg;
    if (i.mod != 3) return -1;
    if (op == 0x0F && i.opcode2 >= 0x90 && i.opcode2 <= 0x9F) return i.rm;
    if (op == 0x0F && i.opcode2 == 0x7E) return i.rm;
    if (op == 0x88 || op == 0x89 || op == 0xC6 || op == 0xC7 || op == 0xC0 || op == 0xC1 || (op >= 0xD0 && op <= 0xD3)) return i.rm;
    if (op < 0x40 && !(op & 2) && (op & 7) < 2 && op < 0x38) return i.rm;
    if (op >= 0x80 && op <= 0x83 && i.reg != 7) return i.rm;
    if ((op == 0xF6 || op == 0xF7) && (i.reg == 2 || i.reg == 3)) return i.rm;
    if ((op == 0xFE || op == 0xFF) && i.reg <= 1) return i.rm;
    return -1;
}

bool Ends(const Insn& i) {
    return i.opcode == 0xC3 || i.opcode == 0xC2 || i.opcode == 0xCC || i.opcode == 0xE9 || i.opcode == 0xEB ||
           (i.opcode == 0xFF && (i.reg == 4 || i.reg == 5));
}

bool Branches(const Insn& i) {
    return (i.opcode >= 0x70 && i.opcode <= 0x7F) || (i.opcode == 0x0F && i.opcode2 >= 0x80 && i.opcode2 <= 0x8F);
}

std::string Only32(const char* what) {
    return std::string(what) + " is a 32-bit game's, and the 64-bit backend does not look for it";
}

}  // namespace

RenderBoundary FindRenderBoundary(const Image& client) {
    const std::vector<Va> tables = client.Vtables(".?AVCViewRender@@");
    if (tables.size() != 1) throw std::runtime_error("client.dll has " + std::to_string(tables.size()) + " CViewRender vtables, not one");
    RenderBoundary b;
    b.vtable = tables[0];
    const std::vector<Va> methods = client.Methods(b.vtable, 96);
    const Va marker = client.String("CViewRender::Render");
    if (!marker) throw std::runtime_error("client.dll has no \"CViewRender::Render\" telemetry");

    std::set<Va> renders;
    for (Va m : methods)
        if (const std::optional<Walk> w = TryWalk(client, m, 0x10000); w && w->immediates.count(marker)) renders.insert(m);
    if (renders.size() != 1)
        throw std::runtime_error(std::to_string(renders.size()) + " CViewRender methods open the CViewRender::Render span, not one");
    b.render = *renders.begin();

    // Render calls RenderView through its own vtable, or directly where the
    // compiler saw the final override.
    const Walk render = WalkFunction(client, b.render);
    std::set<Va> callees;
    for (Va target : render.calls)
        if (std::find(methods.begin(), methods.end(), target) != methods.end()) callees.insert(target);
    for (std::uint32_t offset : render.thisCalls)
        if (offset % 8 == 0 && offset / 8 < methods.size()) callees.insert(methods[offset / 8]);

    std::vector<std::pair<Va, int>> views;
    for (Va target : callees) {
        const std::optional<int> n = TryArguments(client, target, 0x10000);
        if (n && (*n == 3 || *n == 4)) views.emplace_back(target, *n);
    }
    if (views.size() != 1)
        throw std::runtime_error(std::to_string(views.size()) + " CViewRender methods that Render calls take three or four arguments, not one");
    b.renderView = views[0].first;
    b.arguments = views[0].second;
    b.renderViewSlot = static_cast<int>(std::find(methods.begin(), methods.end(), b.renderView) - methods.begin());
    return b;
}

std::vector<std::string> Describe(const RenderBoundary& b, const Image& client) {
    const Va base = client.Base();
    return {
        "CViewRender vtable at RVA " + Hex(b.vtable - base),
        "CViewRender::Render at RVA " + Hex(b.render - base),
        "CViewRender::RenderView at RVA " + Hex(b.renderView - base) + ", slot " + std::to_string(b.renderViewSlot) + ", " +
            std::to_string(b.arguments) + " arguments",
    };
}

Va FindCrosshair(const Image& client, std::string& why) {
    const std::vector<Image::Vtable> tables = client.AllVtables(".?AVCHudCrosshair@@");
    if (tables.empty()) {
        why = "client.dll has no CHudCrosshair";
        return 0;
    }
    // GetDrawPosition(float* x, float* y, bool* behind, QAngle offset): the
    // QAngle, 12 bytes, goes by address, so it reads rcx, rdx, r8 and r9.
    std::set<Va> found;
    for (const Image::Vtable& v : tables)
        for (Va method : client.Methods(v.table, 600)) {
            const std::optional<Walk> m = TryWalk(client, method, 0x10000);
            if (!m) continue;
            for (Va target : m->calls) {
                const std::optional<Walk> w = TryWalk(client, target, 0x4000);
                if (w && w->slots == 4 && w->immediates.count(kShotMask)) found.insert(target);
            }
        }
    if (found.size() != 1) {
        why = std::to_string(found.size()) + " functions CHudCrosshair calls trace with MASK_SHOT and take four arguments, not one";
        return 0;
    }
    return *found.begin();
}

namespace {

struct Slot {
    std::uint32_t offset;
    std::size_t index;
    Va method;
    Va table;
};

// The width and height getters are a handful of instructions around one
// call each; keyed by getter, the function it calls.
std::map<Va, Va> SizeGetters(const Image& client, Va method) {
    std::map<Va, Va> out;
    const std::optional<Walk> m = TryWalk(client, method, 0x10000);
    if (!m) return out;
    for (Va target : m->calls) {
        const std::optional<Walk> g = TryWalk(client, target, 0x60);
        if (g && Pops(*g, 0) && g->end - target <= 0x30 && g->calls.size() == 1) out[target] = *g->calls.begin();
    }
    return out;
}

int Calling(const std::map<Va, Va>& getters, Va inner) {
    int n = 0;
    for (const auto& [g, called] : getters) n += called == inner;
    return n;
}

Va SharedSizeCall(const Image& client, Va method) {
    const std::map<Va, Va> getters = SizeGetters(client, method);
    std::set<Va> shared;
    for (const auto& [g, inner] : getters)
        if (Calling(getters, inner) == 2) shared.insert(inner);
    return shared.size() == 1 ? *shared.begin() : 0;
}

}  // namespace

PaintedCrosshair FindQuickInfo(const Image& client, Va getDrawPosition, std::string& why) {
    std::vector<Slot> paints;
    for (const Image::Vtable& v : client.AllVtables(".?AVCHudCrosshair@@")) {
        const std::vector<Va> methods = client.Methods(v.table, 600);
        for (std::size_t i = 0; i < methods.size(); ++i) {
            const std::optional<Walk> w = TryWalk(client, methods[i], 0x10000);
            if (w && w->calls.count(getDrawPosition)) paints.push_back({v.offset, i, methods[i], v.table});
        }
    }
    if (paints.size() != 1) {
        why = std::to_string(paints.size()) + " CHudCrosshair methods call GetDrawPosition, not one Paint";
        return {};
    }
    PaintedCrosshair out;
    out.panel = {paints[0].method, "CHudCrosshair::Paint", paints[0].table};
    std::optional<Va> quick;
    Va quickTable = 0;
    for (const Image::Vtable& v : client.AllVtables(".?AVCHUDQuickInfo@@")) {
        if (v.offset != paints[0].offset) continue;
        const std::vector<Va> methods = client.Methods(v.table, 600);
        if (paints[0].index >= methods.size() || methods[paints[0].index] == paints[0].method) {
            why = "CHUDQuickInfo has no Paint of its own in slot " + std::to_string(paints[0].index);
            return out;
        }
        quick = methods[paints[0].index];
        quickTable = v.table;
    }
    if (!quick) {
        why = "client.dll has no CHUDQuickInfo";
        return out;
    }
    const Va size = SharedSizeCall(client, *quick);
    if (!size) {
        why = "CHUDQuickInfo::Paint at RVA " + Hex(*quick - client.Base()) + " has no one function two of its small callees both call";
        return out;
    }
    out.getScreenSize = size;
    out.paints.push_back({*quick, "CHUDQuickInfo::Paint", quickTable});
    return out;
}

PaintedCrosshair FindPaintedCrosshair(const Image&, std::string& why) {
    why = Only32("A crosshair its Paint centres on the screen size (Portal 2, Left 4 Dead 2, INFRA)");
    return {};
}

Va FindWeaponCrosshairPaint(const Image&, std::string& why) {
    why = Only32("A crosshair the weapon draws on vgui's surface (Black Mesa)");
    return 0;
}

SurfaceFill FindSurfaceFill(const Image&, const std::vector<Va>&, std::string& why) {
    why = Only32("The mark the backend draws where a game has no crosshair ([reticle] marker, Portal)");
    return {};
}

int FindTextFlush(const Image&, const std::vector<Va>&, std::string& why) {
    why = Only32("The reticle of a game with portals");
    return -1;
}

SurfaceDraws FindSurfaceDraws(const Image&, const std::vector<Va>&, std::string& why) {
    why = Only32("A crosshair the weapon draws on vgui's surface (Black Mesa)");
    return {};
}

Va ConVarNamed(const Image&, const char* name, std::string& why) {
    why = std::string("the ConVar ") + name + " is a 32-bit game's, and the 64-bit backend does not look for it";
    return 0;
}

Va FindDeferredFlashlight(const Image&, std::string& why) {
    why = Only32("A deferred flashlight (Black Mesa)");
    return 0;
}

Va FindHeldFlashlight(const Image&, std::string& why) {
    why = Only32("A held light of the player's own (INFRA)");
    return 0;
}

std::vector<Va> FunctionsNaming(const Image& client, const char* text, std::uint32_t reach) {
    const Va marker = client.String(text);
    if (!marker) return {};
    return FunctionsHolding(client, marker, reach);
}

std::vector<Va> FunctionsHolding(const Image& client, Va value, std::uint32_t reach) {
    std::vector<Va> found;
    for (Va f : client.FunctionsReferring(value)) {
        const std::optional<Walk> w = TryWalk(client, f, reach + 0x100);
        if (w && w->immediates.count(value)) found.push_back(f);
    }
    return found;
}

Flashlight FindFlashlight(const Image& client, std::string& why) {
    const std::vector<Va> tables = client.Vtables(".?AVCFlashlightEffect@@");
    if (tables.size() > 1) {
        why = "client.dll has " + std::to_string(tables.size()) + " CFlashlightEffect vtables, not one";
        return {};
    }
    const auto taking = [&](int n) {
        std::vector<Va> out;
        for (Va method : client.Methods(tables[0], 16))
            if (TryArguments(client, method, 0x10000) == n) out.push_back(method);
        return out;
    };
    if (!tables.empty()) {
        const std::vector<Va> five = taking(5);
        if (five.size() == 1) return {five, false};
        if (five.size() > 1) {
            why = std::to_string(five.size()) + " CFlashlightEffect methods take five arguments, not one";
            return {};
        }
    }
    Flashlight out;
    out.byEntity = true;
    for (Va f : FunctionsNaming(client, "CFlashlightEffect::UpdateLight", 0x200))
        if (TryArguments(client, f, 0x1000) == 10) out.updateLights.push_back(f);
    if (!out.updateLights.empty()) return out;
    if (tables.empty()) {
        why = "client.dll's CFlashlightEffect has no vtable, and no function opening the CFlashlightEffect::UpdateLight span takes ten "
              "arguments";
        return {};
    }

    // Garry's Mod: the six-argument method, every player's, told apart by the
    // owner the effect was made for.
    const std::vector<Va> six = taking(6);
    if (six.size() != 1) {
        why = "no CFlashlightEffect method takes five arguments, no function opening the CFlashlightEffect::UpdateLight span takes ten, "
              "and " +
              std::to_string(six.size()) + " methods take six, not one";
        return {};
    }
    std::set<std::uint32_t> fields;
    for (Va f : FunctionsHolding(client, tables[0], 0x40)) {
        if (TryArguments(client, f, 0x200) != 1) continue;
        if (const std::uint32_t field = StoredArgumentField(client, f)) fields.insert(field);
    }
    if (fields.size() != 1) {
        why = "CFlashlightEffect::UpdateLight at " + Hex(six[0]) + " takes six arguments, and " + std::to_string(fields.size()) +
              " fields hold the entity index a CFlashlightEffect constructor taking one argument stores, not one";
        return {};
    }
    out.byEntity = false;
    out.updateLights = six;
    out.ownerField = *fields.begin();
    return out;
}

std::uint32_t StoredArgumentField(const Image& image, Va ctor) {
    const std::optional<Walk> w = TryWalk(image, ctor, 0x200);
    if (!w) return 0;
    // The argument arrives in edx and `this` in rcx; either may be copied to
    // a register the calls keep (mov ebx, edx; mov rdi, rcx) before the store.
    std::set<int> self{kRcx}, argument{kRdx};
    std::set<std::uint32_t> fields;
    for (Va at = ctor; at < w->end;) {
        const std::optional<Insn> i = TryDecode(image, at);
        if (!i) break;
        at = i->next;
        const std::uint8_t op = i->opcode;
        if (op == 0x89 && i->Memory() && !i->rexW && !i->prefix66 && i->index < 0 && self.count(i->base) && argument.count(i->reg) &&
            i->disp > 0 && i->disp < 0x80)
            fields.insert(static_cast<std::uint32_t>(i->disp));
        if ((op == 0x8B || op == 0x89) && i->mod == 3 && !i->prefix66) {
            const int from = op == 0x8B ? i->rm : i->reg, to = op == 0x8B ? i->reg : i->rm;
            const bool isSelf = i->rexW && self.count(from), isArgument = !i->rexW && argument.count(from);
            self.erase(to);
            argument.erase(to);
            if (isSelf) self.insert(to);
            if (isArgument) argument.insert(to);
            continue;
        }
        if (op == 0xE8 || (op == 0xFF && i->reg == 2)) {
            for (int r : {0, 1, 2, 8, 9, 10, 11}) self.erase(r), argument.erase(r);
            continue;
        }
        if (const int d = Destination(*i); d >= 0) self.erase(d), argument.erase(d);
    }
    return fields.size() == 1 ? *fields.begin() : 0;
}

Va FindPlayerControlledZombies(const Image&, std::string& why) {
    why = Only32("Left 4 Dead's game rules");
    return 0;
}

int FindSignonTest(const Image& image, const std::vector<Va>& methods, std::uint8_t value) {
    int found = -1;
    for (std::size_t i = 0; i < methods.size(); ++i) {
        bool compared = false, set = false;
        for (Va at = methods[i]; at < methods[i] + 0x20;) {
            const std::optional<Insn> d = TryDecode(image, at);
            if (!d) break;
            at = d->next;
            if (d->opcode == 0x83 && d->reg == 7 && d->imm == value) compared = true;
            if (compared && d->opcode == 0x0F && d->opcode2 == 0x94) set = true;
            if (Ends(*d)) break;
        }
        if (!set) continue;
        if (found >= 0) return -1;
        found = static_cast<int>(i);
    }
    return found;
}

int FindCursorVisible(const Image& image, const std::vector<Va>& methods) {
    int found = -1;
    for (std::size_t i = 0; i < methods.size(); ++i) {
        bool byteZero = false, dwordOne = false, returns = false, other = false;
        for (Va at = methods[i]; at < methods[i] + 0x20;) {
            const std::optional<Insn> d = TryDecode(image, at);
            if (!d) {
                other = true;
                break;
            }
            at = d->next;
            // cmp byte ptr [rcx+d], 0 and cmp dword ptr [rcx+d], 1: fields of `this`.
            const bool onThis = d->Memory() && d->base == kRcx && d->index < 0 && d->reg == 7;
            if (d->opcode == 0x80 && onThis && d->imm == 0) byteZero = true;
            else if (d->opcode == 0x83 && onThis && !d->rexW && d->imm == 1) dwordOne = true;
            else if (d->opcode == 0xE8 || d->opcode == 0xFF) other = true;  // calls nothing
            if (d->opcode == 0xC3) returns = true;
            if (Ends(*d)) break;
        }
        if (!byteZero || !dwordOne || !returns || other) continue;
        // Takes nothing but `this`.
        if (TryArguments(image, methods[i], 0x40) != 0) continue;
        if (found >= 0) return -1;
        found = static_cast<int>(i);
    }
    return found;
}

namespace {

std::optional<std::vector<Insn>> Straight(const Image& image, Va at, Va limit) {
    std::vector<Insn> out;
    for (Va p = at; p < at + limit;) {
        const std::optional<Insn> d = TryDecode(image, p);
        if (!d) return std::nullopt;
        out.push_back(*d);
        if (Ends(*d)) break;
        p = d->next;
    }
    return out;
}

// mov eax, [rax+d]
bool LoadsFieldOfRax(const Insn& i) {
    return i.opcode == 0x8B && !i.rexW && i.reg == kRax && i.Memory() && i.base == kRax && i.index < 0;
}

// rsp, n as an 8-bit immediate of sub (reg 5) or add (reg 0)
bool AdjustsRsp(const Insn& i, int reg) {
    return i.opcode == 0x83 && i.rexW && i.mod == 3 && i.rm == kRsp && i.reg == reg;
}

std::optional<EngineGetter> ReadGetter(const Image& image, Va at) {
    const std::optional<std::vector<Insn>> code = Straight(image, at, 0x20);
    if (!code) return std::nullopt;
    const std::vector<Insn>& c = *code;
    std::size_t i = 0;
    const auto is = [&](std::uint8_t op) { return i < c.size() && c[i].opcode == op; };
    EngineGetter g;
    std::optional<std::int64_t> frame;
    if (i < c.size() && c[i].opcode == 0x8B && !c[i].rexW && c[i].reg == kRax && c[i].RipRelative()) {
        if (!image.InWritable(c[i].RipTarget(), 4)) return std::nullopt;
        g.global = c[i++].RipTarget();
    } else {
        if (i < c.size() && AdjustsRsp(c[i], 5)) frame = c[i++].imm;
        // mov ecx, imm32 or or ecx, imm8: the call's argument
        if (i < c.size() && ((c[i].opcode == 0xB9 && !c[i].rexW) || (c[i].opcode == 0x83 && c[i].mod == 3 && c[i].rm == kRcx && c[i].reg == 1)))
            ++i;
        if (!is(0xE8)) return std::nullopt;
        g.call = c[i].next + static_cast<Va>(c[i].imm);
        ++i;
        if (i == c.size() || !LoadsFieldOfRax(c[i])) return std::nullopt;
        g.field = c[i++].disp;
    }
    if (i < c.size() && c[i].opcode == 0xFF && c[i].mod == 3 && c[i].reg == 0 && c[i].rm == kRax && !c[i].rexW) {
        g.plusOne = true;
        ++i;
    }
    if (frame) {
        if (i == c.size() || !AdjustsRsp(c[i], 0) || c[i].imm != *frame) return std::nullopt;
        ++i;
    }
    return is(0xC3) && i + 1 == c.size() ? std::optional<EngineGetter>(g) : std::nullopt;
}

void ComparedSources(const Image& image, Va method, std::set<EngineGetter::Source>& out) {
    const std::optional<std::vector<Insn>> code = Straight(image, method, 0x40);
    if (!code) return;
    const std::vector<Insn>& c = *code;
    for (std::size_t i = 0; i < c.size(); ++i) {
        const Insn& d = c[i];
        if (d.opcode != 0x3B || d.rexW || !d.Memory()) continue;
        if (d.RipRelative()) out.insert(EngineGetter::Source{d.RipTarget(), 0, 0});
        else if (i > 0 && c[i - 1].opcode == 0xE8 && d.base == kRax && d.index < 0)
            out.insert(EngineGetter::Source{0, c[i - 1].next + static_cast<Va>(c[i - 1].imm), d.disp});
    }
}

}  // namespace

EngineClientGetters FindEngineClientGetters(const Image& engine, const std::vector<Va>& methods, std::string& why) {
    std::vector<int> localPlayer;
    std::map<EngineGetter::Source, std::vector<int>> plain;
    std::set<EngineGetter::Source> compared;
    for (std::size_t i = 0; i < methods.size(); ++i) {
        if (const std::optional<EngineGetter> g = ReadGetter(engine, methods[i])) {
            if (g->plusOne) localPlayer.push_back(static_cast<int>(i));
            else plain[g->Key()].push_back(static_cast<int>(i));
        }
        ComparedSources(engine, methods[i], compared);
    }
    return PickEngineClientGetters(methods, localPlayer, plain, compared, why);
}

EngineClientMethods FindEngineClientMethods(const Image& engine, const std::vector<Va>& methods, const std::string& interfaceName) {
    EngineClientMethods out;
    out.inGameSlot = FindSignonTest(engine, First(methods, kSignonSlots), 6);
    if (out.inGameSlot < 0) throw std::runtime_error(interfaceName + " has no single method testing the signon state against 6");
    out.isInGame = methods[static_cast<std::size_t>(out.inGameSlot)];
    const Walk w = WalkFunction(engine, out.isInGame, 0x40);
    if (!Pops(w, 0) || w.end - out.isInGame > 0x20 || w.slots > 1)
        throw std::runtime_error(interfaceName + " slot " + std::to_string(out.inGameSlot) + " at " + Hex(out.isInGame) +
                                 " is not shaped like IsInGame()");
    std::string why;
    const EngineClientGetters g = FindEngineClientGetters(engine, methods, why);
    if (!g.getLocalPlayer) throw std::runtime_error(interfaceName + ": " + why);
    out.getMaxClients = g.getMaxClients;
    out.getLocalPlayer = g.getLocalPlayer;
    return out;
}

namespace {

// What a register or a stack slot holds as ReadArguments follows it: an
// address on the stack, as bytes from rsp at the entry (the return address);
// the pointer the caller passed as an argument; the method's own `this`, its
// vtable, or one of its methods loaded from that vtable (by byte offset).
struct Held {
    enum Kind : std::uint8_t { Unknown, Stack, Argument, This, ThisVtable, OwnMethod } kind = Unknown;
    std::int64_t value = 0;
};

struct ArgState {
    Held reg[16];
    std::map<std::int64_t, Held> stack;
};

std::optional<std::int64_t> StackAddress(const ArgState& s, const Insn& i) {
    if (!i.Memory() || i.base < 0 || i.base >= 16 || i.index >= 0 || s.reg[i.base].kind != Held::Stack) return std::nullopt;
    return s.reg[i.base].value + i.disp;
}

Held LoadHeld(const ArgState& s, const Insn& i) {
    if (i.Memory() && i.base >= 0 && i.base < 16 && i.index < 0) {
        if (s.reg[i.base].kind == Held::This && i.disp == 0) return {Held::ThisVtable, 0};
        if (s.reg[i.base].kind == Held::ThisVtable) return {Held::OwnMethod, i.disp};
    }
    const std::optional<std::int64_t> at = StackAddress(s, i);
    if (!at) return {};
    const auto it = s.stack.find(*at);
    return it == s.stack.end() ? Held{} : it->second;
}

void StoreHeld(ArgState& s, const Insn& i, Held v) {
    if (const std::optional<std::int64_t> at = StackAddress(s, i)) s.stack[*at] = v;
}

// An access of a byte in memory: a load, compare or test, a store (mov, setcc),
// or byte arithmetic on it.
bool TouchesByte(const Insn& i) {
    const std::uint8_t op = i.opcode;
    if (op == 0x0F) return i.opcode2 == 0xB6 || i.opcode2 == 0xBE || (i.opcode2 >= 0x90 && i.opcode2 <= 0x9F);
    if (op < 0x40 && (op & 7) <= 3 && (op & 1) == 0) return true;  // add, or, adc, sbb, and, sub, xor, cmp on r/m8
    return op == 0x84 || op == 0x86 || op == 0x88 || op == 0x8A || op == 0x80 || op == 0xC6 || op == 0xF6 || op == 0xFE;
}

bool TouchesFloat(const Insn& i) {
    if (i.opcode == 0xC7) return i.reg == 0 && i.imm32 == 0x3F800000;
    if (i.opcode != 0x0F) return false;
    const std::uint8_t o = i.opcode2;
    if (o == 0x2E || o == 0x2F) return !i.prefix66;  // ucomiss, comiss
    return i.prefixF3 && (o == 0x10 || o == 0x11 || o == 0x58 || o == 0x59 || o == 0x5C || o == 0x5D || o == 0x5E || o == 0x5F);
}

// `opcode reg, [rip+d]; ret` with REX.W: the address it names when that is
// writable data, else 0.
Va RipLoadThenReturn(const Image& image, Va at, std::uint8_t opcode) {
    if (!image.InCode(at) || !image.InCode(at + 7)) return 0;
    const auto* b = static_cast<const std::uint8_t*>(image.Ptr(at));
    if (b[0] != 0x48 || b[1] != opcode || b[2] != 0x05 || b[7] != 0xC3) return 0;
    std::int32_t rel;
    std::memcpy(&rel, b + 3, sizeof(rel));
    const Va target = at + 7 + static_cast<Va>(static_cast<std::intptr_t>(rel));
    return image.InWritable(target, sizeof(Va)) ? target : 0;
}

constexpr int kRegisterArguments[] = {2, 8, 9};  // rdx, r8, r9 after `this` in rcx

// The walk of one method: `start` as it holds at the entry. Methods of
// `this`'s own vtable (`ownMethods`) that the method calls on `this` are read
// too, `depth` calls deep, with the arguments handed to them.
void ReadArgumentsFrom(const Image& image, Va entry, const ArgState& start, const std::vector<Va>& ownMethods, int depth,
                       ArgumentReads& out) {
    std::vector<std::pair<Va, ArgState>> todo{{entry, start}};
    std::set<Va> seen;
    const Va lo = entry, hi = entry + 0x10000;
    while (!todo.empty()) {
        auto [at, s] = std::move(todo.back());
        todo.pop_back();
        while (at >= lo && at < hi && image.InCode(at) && seen.insert(at).second) {
            const Insn i = x64::Decode(image, at);
            const std::uint8_t op = i.opcode;
            if (i.Memory() && i.base >= 0 && i.base < 16 && i.index < 0 && s.reg[i.base].kind == Held::Argument) {
                const int k = static_cast<int>(s.reg[i.base].value);
                if (TouchesByte(i)) out.bytes[k].insert(i.disp);
                if (TouchesFloat(i)) out.floats[k].insert(i.disp);
            }
            Held& rsp = s.reg[kRsp];
            const auto moveRsp = [&](std::int64_t by) {
                if (rsp.kind == Held::Stack) rsp.value += by;
            };
            if (op == 0xC3 || op == 0xC2 || op == 0xCC) break;
            if (op == 0xE9 || op == 0xEB) {
                todo.emplace_back(i.next + static_cast<Va>(i.imm), s);
                break;
            }
            if ((op >= 0x70 && op <= 0x7F) || op == 0xE3 || (op == 0x0F && i.opcode2 >= 0x80 && i.opcode2 <= 0x8F)) {
                todo.emplace_back(i.next + static_cast<Va>(i.imm), s);
            } else if (op == 0xFF && (i.reg == 4 || i.reg == 5)) {
                break;
            } else if (op == 0xE8 || (op == 0xFF && i.reg == 2)) {
                const Held via = op == 0xFF ? (i.Memory() ? LoadHeld(s, i) : s.reg[i.rm]) : Held{};
                if (via.kind == Held::OwnMethod && via.value >= 0 && via.value % 8 == 0 &&
                    static_cast<std::size_t>(via.value / 8) < ownMethods.size() && depth > 0 && s.reg[kRcx].kind == Held::This &&
                    rsp.kind == Held::Stack) {
                    ArgState callee;
                    callee.reg[kRsp] = {Held::Stack, 0};
                    callee.reg[kRcx] = {Held::This, 0};
                    for (int c = 0; c < 3; ++c)
                        if (s.reg[kRegisterArguments[c]].kind == Held::Argument) callee.reg[kRegisterArguments[c]] = s.reg[kRegisterArguments[c]];
                    for (int c = 3; c < 8; ++c) {
                        const auto it = s.stack.find(rsp.value + 0x20 + 8 * (c - 3));
                        if (it != s.stack.end() && it->second.kind == Held::Argument) callee.stack[0x28 + 8 * (c - 3)] = it->second;
                    }
                    ReadArgumentsFrom(image, image.Through(ownMethods[static_cast<std::size_t>(via.value / 8)]), callee, ownMethods,
                                      depth - 1, out);
                }
                for (int r : {0, 1, 2, 8, 9, 10, 11}) s.reg[r] = {};
            } else if (op >= 0x50 && op <= 0x57) {
                const Held v = s.reg[i.reg];
                moveRsp(-8);
                if (rsp.kind == Held::Stack) s.stack[rsp.value] = v;
            } else if (op >= 0x58 && op <= 0x5F) {
                Held v;
                if (rsp.kind == Held::Stack) {
                    const auto it = s.stack.find(rsp.value);
                    if (it != s.stack.end()) v = it->second;
                }
                moveRsp(8);
                s.reg[i.reg] = v;
            } else if (op == 0x68 || op == 0x6A) {
                moveRsp(-8);
                if (rsp.kind == Held::Stack) s.stack[rsp.value] = {};
            } else if ((op == 0x83 || op == 0x81) && i.mod == 3 && i.rm == kRsp) {
                if (i.reg == 0) moveRsp(i.imm);
                else if (i.reg == 5) moveRsp(-i.imm);
                else rsp = {};
            } else if (op == 0x8B) {
                s.reg[i.reg] = i.mod == 3 ? s.reg[i.rm] : (i.rexW ? LoadHeld(s, i) : Held{});
            } else if (op == 0x89) {
                const Held v = i.rexW ? s.reg[i.reg] : Held{};
                if (i.mod == 3) s.reg[i.rm] = v;
                else StoreHeld(s, i, v);
            } else if (op == 0x8D) {
                const std::optional<std::int64_t> address = StackAddress(s, i);
                s.reg[i.reg] = address && i.rexW ? Held{Held::Stack, *address} : Held{};
            } else if (op >= 0xD8 && op <= 0xDF) {
                // x87: a register form works on the FPU stack, but fnstsw ax; a memory form writes only as a store.
                if (op == 0xDF && i.mod == 3 && i.reg == 4 && i.rm == 0) s.reg[0] = {};
                else if (i.Memory() && X87Stores(op, i.reg)) StoreHeld(s, i, {});
            } else if (op == 0x0F && i.modrm) {
                const std::uint8_t o2 = i.opcode2;
                if (o2 == 0xB6 || o2 == 0xB7 || o2 == 0xBE || o2 == 0xBF || o2 == 0xAF || o2 == 0xBC || o2 == 0xBD ||
                    (o2 >= 0x40 && o2 <= 0x4F) || o2 == 0x2C || o2 == 0x2D)
                    s.reg[i.reg] = {};
                const bool writesRm = (o2 >= 0x90 && o2 <= 0x9F) || o2 == 0x7E || o2 == 0x11 || o2 == 0x13 || o2 == 0x17 ||
                                      o2 == 0x29 || o2 == 0x2B || o2 == 0x7F || o2 == 0xD6 || o2 == 0xE7;
                if (i.Memory()) {
                    if (writesRm) StoreHeld(s, i, {});
                } else if ((o2 >= 0x90 && o2 <= 0x9F) || o2 == 0x7E) {
                    s.reg[i.rm] = {};
                }
            } else if (i.modrm) {
                const bool compares = (op >= 0x38 && op <= 0x3B) || op == 0x84 || op == 0x85 || ((op >= 0x80 && op <= 0x83) && i.reg == 7) ||
                                      ((op == 0xF6 || op == 0xF7) && i.reg <= 1);
                if (!compares) {
                    const bool toReg = (op < 0x40 && (op & 2)) || op == 0x8A || op == 0x63 || op == 0x69 || op == 0x6B;
                    if (toReg || op == 0x86 || op == 0x87) s.reg[i.reg] = {};
                    if (!toReg) {
                        if (i.mod == 3) s.reg[i.rm] = {};
                        else StoreHeld(s, i, {});
                    }
                    if ((op == 0xF6 || op == 0xF7) && i.reg >= 4) s.reg[0] = s.reg[2] = {};
                }
            } else if ((op >= 0xB0 && op <= 0xBF) || (op >= 0x91 && op <= 0x97)) {
                s.reg[i.reg] = {};
                if (op >= 0x91 && op <= 0x97) s.reg[0] = {};
            } else if (op >= 0xA4 && op <= 0xA7) {  // movs, cmps
                s.reg[1] = s.reg[6] = s.reg[7] = {};
            } else if (op == 0xAA || op == 0xAB || op == 0xAE || op == 0xAF) {  // stos, scas
                s.reg[1] = s.reg[7] = {};
            } else if (op == 0xAC || op == 0xAD) {  // lods
                s.reg[0] = s.reg[1] = s.reg[6] = {};
            } else if (op == 0x99) {
                s.reg[2] = {};
            } else if (op == 0x98 || op == 0xA0 || op == 0xA1 || (op < 0x3C && ((op & 7) == 4 || (op & 7) == 5))) {
                s.reg[0] = {};
            }
            at = i.next;
        }
    }
}

}  // namespace

ArgumentReads ReadArguments(const Image& image, Va entry, int arguments, const std::vector<Va>& ownMethods) {
    ArgState start;
    start.reg[kRsp] = {Held::Stack, 0};
    start.reg[kRcx] = {Held::This, 0};
    for (int k = 0; k < arguments; ++k) {
        if (k < 3) start.reg[kRegisterArguments[k]] = {Held::Argument, k};
        else start.stack[0x28 + 8 * (k - 3)] = {Held::Argument, k};
    }
    ArgumentReads out;
    ReadArgumentsFrom(image, image.Through(entry), start, ownMethods, 2, out);
    return out;
}

int FindGetAllClasses(const Image& client, const std::vector<Va>& methods) {
    // return g_pClientClassHead; as mov rax, [rip+d]; ret.
    int found = -1;
    for (std::size_t i = 0; i < methods.size() && i < 16; ++i) {
        if (!RipLoadThenReturn(client, methods[i], 0x8B)) continue;
        if (found >= 0) return -1;
        found = static_cast<int>(i);
    }
    return found;
}

GetClientClassMethod FindGetClientClass(const Image& client) {
    // return &g_ClientClass; as lea rax, [rip+d]; ret.
    std::set<std::pair<int, Va>> found;
    for (const Image::Vtable& v : client.AllVtables(".?AVC_BaseEntity@@")) {
        const std::vector<Va> methods = client.Methods(v.table, 4);
        for (std::size_t i = 0; i < methods.size(); ++i)
            if (const Va loaded = RipLoadThenReturn(client, methods[i], 0x8D)) found.insert({static_cast<int>(i), loaded});
    }
    if (found.size() != 1) return {};
    return {found.begin()->first, found.begin()->second};
}

TraceRayMethod FindTraceRay(const Image& engine, const std::vector<Va>& methods, const std::string& interfaceName) {
    const Va marker = engine.String("TraceRay");
    if (!marker) throw std::runtime_error("engine.dll has no \"TraceRay\" telemetry");
    std::vector<Va> found;
    for (Va m : First(methods, kTraceRaySlots)) {
        const std::optional<Walk> w = TryWalk(engine, m, 0x10000);
        if (!w) continue;
        // TraceRay(const Ray_t&, unsigned mask, ITraceFilter*, trace_t*): this and four.
        if (w->immediates.count(marker) && w->slots == 5) found.push_back(m);
    }
    if (found.size() != 1)
        throw std::runtime_error(std::to_string(found.size()) + " methods of " + interfaceName +
                                 " open the TraceRay span and take four arguments, not one");
    TraceRayMethod out;
    out.traceRay = found[0];
    const Walk w = WalkFunction(engine, out.traceRay);
    // Portal 2's branch puts a world axis transform pointer before m_IsRay,
    // eight bytes wide here.
    const bool at40 = w.zeroByteTests.count(0x40) != 0, at48 = w.zeroByteTests.count(0x48) != 0;
    if (at40 == at48)
        throw std::runtime_error("TraceRay at " + Hex(out.traceRay) + " tests " + (at40 ? "both" : "neither") +
                                 " of Ray_t+0x40 and +0x48, so where m_IsRay is cannot be told");
    out.rayFlags = at40 ? 0x40 : 0x48;
    return out;
}

std::optional<StaticPropTest> ReadStaticPropTest(const Image& image, Va at) {
    // An adjustor thunk (sub rcx, n; jmp) leads to the method.
    if (const std::optional<Insn> sub = TryDecode(image, at);
        sub && sub->opcode == 0x83 && sub->mod == 3 && sub->rm == kRcx && sub->reg == 5)
        if (const std::optional<Insn> jmp = TryDecode(image, sub->next); jmp && jmp->opcode == 0xE9)
            at = jmp->next + static_cast<Va>(jmp->imm);
    const std::optional<Walk> w = TryWalk(image, at, 0x80);
    if (!w || w->slots != 2 || !w->calls.empty()) return std::nullopt;
    std::optional<int> slot;
    std::int32_t loadedSlot[16];
    std::fill(std::begin(loadedSlot), std::end(loadedSlot), -1);
    std::optional<std::uint32_t> mask;
    for (Va p = at; p < at + 0x40;) {
        const std::optional<Insn> decoded = TryDecode(image, p);
        if (!decoded) return std::nullopt;
        const Insn& i = *decoded;
        p = i.next;
        const std::uint8_t op = i.opcode;
        if (op == 0xCC || op == 0xC2 || op == 0xC3) break;
        if (op == 0x8B && i.rexW && i.Memory() && i.base >= 0 && i.base < 16 && i.index < 0) loadedSlot[i.reg] = i.disp;
        if (op == 0xFF && i.reg == 2) {
            if (slot) return std::nullopt;
            std::int32_t d = -1;
            if (i.Memory() && i.base >= 0 && i.base < 16 && i.index < 0) d = i.disp;
            else if (!i.Memory()) d = loadedSlot[i.rm];
            if (d < 0 || d % 8 != 0) return std::nullopt;
            slot = d / 8;
            continue;
        }
        if (!slot) continue;
        if (op == 0x25 || (op == 0x81 && i.reg == 4 && i.mod == 3)) mask = i.imm32;
        else if ((op == 0x3D || (op == 0x81 && i.reg == 7 && i.mod == 3)) && mask) return StaticPropTest{*slot, *mask, i.imm32};
        else if (op == 0xA9 || (op == 0xF7 && i.reg == 0)) return StaticPropTest{*slot, i.imm32, i.imm32};
    }
    return std::nullopt;
}

StaticPropTest FindStaticPropTest(const Image& engine, std::string& why) {
    const std::vector<Image::Vtable> tables = engine.AllVtables(".?AVCStaticPropMgr@@");
    if (tables.empty()) {
        why = "engine.dll has no CStaticPropMgr";
        return {};
    }
    std::set<std::tuple<int, std::uint32_t, std::uint32_t>> found;
    for (const Image::Vtable& v : tables)
        for (const Va m : engine.Methods(v.table, 64))
            if (const std::optional<StaticPropTest> t = ReadStaticPropTest(engine, m)) found.insert({t->refHandleSlot, t->mask, t->value});
    if (found.size() != 1) {
        why = std::to_string(found.size()) +
              " different CStaticPropMgr methods taking one argument call a method of it and test the handle that returns, not one";
        return {};
    }
    const auto& [slot, mask, value] = *found.begin();
    if (value == 0 || (value & ~mask) != 0) {
        why = "CStaticPropMgr's IsStaticProp tests the handle for " + Hex(value) + " under the mask " + Hex(mask) + ", which cannot match";
        return {};
    }
    return {slot, mask, value};
}

namespace {

ListMethodShape ReadListMethod(const Image& client, Va at) {
    ListMethodShape s;
    const std::optional<Walk> w = TryWalk(client, at, 0x200);
    // A FromHandle lookup hands its argument on to UnknownFromHandle unread,
    // which Walk::slots does not count; a lookup may end in a tail jump, with
    // no return of its own.
    if (!w || !(w->returns.empty() || Pops(*w, 0)) || w->slots > 2) return s;
    s.oneArgument = true;
    s.directCalls = !w->calls.empty();
    struct Path {
        Va at;
        ListTag reg[16];
    };
    Path start{at, {}};
    start.reg[kRcx] = {ListTag::This, 0};
    std::vector<Path> todo{start};
    std::set<Va> seen;
    while (!todo.empty()) {
        Path p = todo.back();
        todo.pop_back();
        while (p.at >= at && p.at < at + 0x200 && client.InCode(p.at) && seen.insert(p.at).second) {
            const std::optional<Insn> d = TryDecode(client, p.at);
            if (!d) return {};
            const Insn& i = *d;
            const std::uint8_t op = i.opcode;
            const bool frame = i.Memory() && (i.base == kRsp || i.base == kRbp || i.base == Insn::kRip || i.base < 0);
            ListTag* const r = p.reg;
            if (op == 0xC3 || op == 0xC2 || op == 0xCC) break;
            if (op == 0xFF && (i.reg == 2 || i.reg == 4)) {
                ListTag via;
                if (i.Memory() && !frame && i.index < 0)
                    via = r[i.base].kind == ListTag::ThisVtable ? ListTag{ListTag::OwnEntry, i.disp} : ListTag{ListTag::OtherEntry, i.disp};
                else if (!i.Memory())
                    via = r[i.rm];
                if (via.kind == ListTag::OwnEntry) s.ownCalls.insert(via.offset);
                else if (via.kind == ListTag::OtherEntry) s.otherCalls.insert(via.offset);
                else return {};
                if (i.reg == 4) break;
                for (const int c : {kRax, kRcx, kRdx, kR8, kR9, 10, 11}) r[c] = {};
            } else if (op == 0xE8) {
                for (const int c : {kRax, kRcx, kRdx, kR8, kR9, 10, 11}) r[c] = {};
            } else if (op == 0xE9 || op == 0xEB) {
                p.at = i.next + static_cast<Va>(i.imm);
                continue;
            } else if ((op >= 0x70 && op <= 0x7F) || op == 0xE3 || (op == 0x0F && i.opcode2 >= 0x80 && i.opcode2 <= 0x8F)) {
                todo.push_back(p);
                todo.back().at = i.next + static_cast<Va>(i.imm);
            } else if (op == 0x8B) {
                ListTag to;
                if (!i.Memory()) {
                    to = r[i.rm];
                } else if (i.index >= 0) {
                    // MSVC indexes a 16-byte EntityCacheInfo_t with either register as the base.
                    const bool offThis = (i.base >= 0 && i.base < 16 && r[i.base].kind == ListTag::This) || r[i.index].kind == ListTag::This;
                    if (i.reg == kRax && i.rexW && offThis) s.loadsIndexed = true;
                } else if (!frame) {
                    if (r[i.base].kind == ListTag::This && i.disp == 0) to = {ListTag::ThisVtable, 0};
                    else if (r[i.base].kind == ListTag::ThisVtable) to = {ListTag::OwnEntry, i.disp};
                    else to = {ListTag::OtherEntry, i.disp};
                }
                r[i.reg] = to;
            } else if (op == 0x89 && !i.Memory()) {
                r[i.rm] = r[i.reg];
            } else if ((op >= 0x58 && op <= 0x5F) || (op >= 0xB0 && op <= 0xBF)) {
                r[i.reg] = {};
            } else if ((op >= 0x91 && op <= 0x97) || op == 0x98 || op == 0x99 || (op < 0x40 && ((op & 7) == 4 || (op & 7) == 5))) {
                r[kRax] = r[kRdx] = {};
                if (op >= 0x91 && op <= 0x97) r[i.reg] = {};
            } else if (i.modrm && !(op >= 0xD8 && op <= 0xDF)) {
                const bool compares = (op >= 0x38 && op <= 0x3B) || op == 0x84 || op == 0x85 ||
                                      ((op == 0x80 || op == 0x81 || op == 0x83) && i.reg == 7) ||
                                      ((op == 0xF6 || op == 0xF7) && i.reg <= 1);
                if (!compares) {
                    // The ALU forms with the direction bit, mov r8, lea, movsxd, imul, xchg and the two-byte forms write the reg operand.
                    const bool toReg = (op < 0x40 && (op & 2)) || op == 0x8A || op == 0x8D || op == 0x63 || op == 0x69 || op == 0x6B ||
                                       op == 0x0F;
                    if (toReg || op == 0x86 || op == 0x87) r[i.reg] = {};
                    if ((!toReg || op == 0x0F) && !i.Memory()) r[i.rm] = {};
                    if ((op == 0xF6 || op == 0xF7) && i.reg >= 4) r[kRax] = r[kRdx] = {};
                }
            }
            p.at = i.next;
        }
    }
    return s;
}

}  // namespace

EntityListMethods FindEntityListMethods(const Image& client, const std::vector<Va>& methods, std::string& why) {
    std::vector<ListMethodShape> shapes;
    for (const Va m : methods) shapes.push_back(ReadListMethod(client, m));
    return PickEntityListMethods(shapes, why);
}

SplitScreenMethods FindSplitScreen(const Image& engine, const std::vector<Va>& engineClientMethods, std::string& why) {
    const std::vector<Va> tables = engine.Vtables(".?AVCSplitScreen@@");
    if (tables.empty()) {
        why = "the engine has no CSplitScreen";
        return {};
    }
    SplitScreenMethods out;
    out.engineHasOne = true;
    if (tables.size() != 1) {
        why = "engine.dll has " + std::to_string(tables.size()) + " CSplitScreen vtables, not one";
        return out;
    }
    const std::vector<Va> methods = engine.Methods(tables[0], 32);
    // What slots 5 to 11 take: GetActive, SetActive(slot), IsValid(slot), FirstValid, NextValid(previous), GetNum, GetPlayerEntity(slot).
    constexpr int kArguments[] = {0, 1, 1, 0, 1, 0, 1};
    if (methods.size() < 12) {
        why = "CSplitScreen's vtable at " + Hex(tables[0]) + " has " + std::to_string(methods.size()) + " methods, fewer than 12";
        return out;
    }
    for (std::size_t i = 0; i < std::size(kArguments); ++i) {
        const Va at = methods[5 + i];
        if (TryArguments(engine, at, 0x400) != kArguments[i]) {
            why = "CSplitScreen's slot " + std::to_string(5 + i) + " at " + Hex(at) + " does not take " + std::to_string(kArguments[i]) +
                  " arguments, as ISplitScreen's would";
            return out;
        }
    }
    // mov rcx, [rip+global]; mov reg, [rcx]; jmp [reg+0x28]
    std::set<Va> holders;
    for (const Va at : engineClientMethods) {
        const std::optional<Insn> a = TryDecode(engine, at);
        if (!a || a->opcode != 0x8B || !a->rexW || a->reg != kRcx || !a->RipRelative()) continue;
        const std::optional<Insn> b = TryDecode(engine, a->next);
        if (!b || b->opcode != 0x8B || !b->rexW || b->base != kRcx || b->index >= 0 || b->disp != 0) continue;
        const std::optional<Insn> c = TryDecode(engine, b->next);
        if (!c || c->opcode != 0xFF || c->reg != 4 || c->base != b->reg || c->index >= 0 || c->disp != 0x28) continue;
        if (engine.InWritable(a->RipTarget(), sizeof(Va))) holders.insert(a->RipTarget());
    }
    if (holders.size() != 1) {
        why = std::to_string(holders.size()) + " engine client methods forward to slot 5 of an object a global holds, not one";
        return out;
    }
    out.vtable = tables[0];
    out.holder = *holders.begin();
    out.getActive = methods[5];
    out.isValid = methods[7];
    out.playerEntity = methods[11];
    return out;
}

RendererPush FindPush3DView(const Image& engine, const std::vector<Va>& renderViewMethods, std::string& why) {
    // A method that keeps rdx, r8 and r9 as they came, copies each of its own
    // stack arguments to the same place in the call it makes (perhaps with
    // constants after them), and calls a slot of the renderer a global holds.
    std::set<std::pair<Va, std::uint32_t>> found;
    int arguments = 0;
    for (Va m : renderViewMethods) {
        Va holder = 0;
        int vtable = -1;
        std::optional<std::int64_t> rsp = 0;
        std::map<int, int> loaded;  // register -> the stack argument (0 = the fifth slot) it holds
        std::set<int> forwarded;
        bool bad = false, called = false;
        std::uint32_t at = 0;
        for (Va p = m; p < m + 0x60 && !bad && !called;) {
            const std::optional<Insn> i = TryDecode(engine, p);
            if (!i) {
                bad = true;
                break;
            }
            p = i->next;
            const std::uint8_t op = i->opcode;
            if (op == 0x8B && i->rexW && i->reg == kRcx && i->RipRelative()) {
                holder = i->RipTarget();
                continue;
            }
            if (op == 0x8B && i->rexW && holder && i->base == kRcx && i->index < 0 && i->disp == 0) {
                vtable = i->reg;
                continue;
            }
            if (op == 0xFF && i->reg == 2 && vtable >= 0 && i->base == vtable && i->index < 0 && i->disp >= 0) {
                at = static_cast<std::uint32_t>(i->disp);
                called = true;
                continue;
            }
            if (op == 0x83 && i->mod == 3 && i->rm == kRsp && (i->reg == 5 || i->reg == 0)) {
                if (rsp) *rsp += i->reg == 5 ? -i->imm : i->imm;
                continue;
            }
            if (op >= 0x50 && op <= 0x57) {
                if (rsp) *rsp -= 8;
                continue;
            }
            if (op == 0x8B && i->base == kRsp && i->index < 0 && rsp) {
                const std::int64_t entry = *rsp + i->disp;
                if (entry >= 0x28 && (entry - 0x28) % 8 == 0) loaded[i->reg] = static_cast<int>((entry - 0x28) / 8);
                else loaded.erase(i->reg);
                if (i->reg == kRdx || i->reg == kR8 || i->reg == kR9) bad = true;
                continue;
            }
            if (op == 0x89 && i->base == kRsp && i->index < 0) {
                const auto it = loaded.find(i->reg);
                if (it != loaded.end() && i->disp >= 0x20 && (i->disp - 0x20) % 8 == 0 && (i->disp - 0x20) / 8 == it->second)
                    forwarded.insert(it->second);
                continue;
            }
            if (op == 0xC7 && i->base == kRsp) continue;  // a constant argument after them
            if (op == 0xE8 || Ends(*i)) {
                bad = true;
                break;
            }
            const int d = Destination(*i);
            if (d == kRdx || d == kR8 || d == kR9 || d == kRcx) bad = true;
            if (d >= 0) loaded.erase(d);
        }
        if (bad || !called || !holder || forwarded.empty() || !engine.InWritable(holder, sizeof(Va))) continue;
        if (*forwarded.rbegin() + 1 != static_cast<int>(forwarded.size())) continue;  // in order, none skipped
        found.insert({holder, at});
        arguments = 3 + static_cast<int>(forwarded.size());
    }
    if (found.size() != 1) {
        why = std::to_string(found.size()) + " IVRenderView methods hand four or more of their own arguments to one renderer vtable slot, not one";
        return {};
    }
    return {found.begin()->first, found.begin()->second, arguments};
}

FlashlightShadow FindFlashlightShadow(const Image& client, const std::vector<Va>& updateLights, std::string& why) {
    std::set<Va> functions;
    for (Va u : updateLights) {
        functions.insert(u);
        if (const std::optional<Walk> w = TryWalk(client, u, 0x2000))
            for (Va c : w->calls)
                if (client.InCode(c)) functions.insert(c);
    }
    // (holder, slot) -> how the state went: 1 alone in rdx, 2 in r8 after a handle in rdx.
    std::map<std::pair<Va, std::uint32_t>, std::set<int>> found;
    for (Va f : functions) {
        const std::optional<Walk> w = TryWalk(client, f, 0x2000);
        if (!w) continue;
        Va holder[16] = {};          // per register: the global its object came from, or whose vtable it holds
        bool vtable[16] = {};
        std::uint32_t slot[16] = {};  // per register: the vtable offset it was loaded from (+1, so 0 is none)
        bool local[16] = {};          // per register: the address of one of the frame's locals
        bool set[16] = {};            // written since the last call
        const auto forget = [&](int r) { holder[r] = 0, vtable[r] = false, slot[r] = 0, local[r] = false, set[r] = true; };
        const auto block = [&] { std::fill(std::begin(set), std::end(set), false); };
        for (Va p = f; p < w->end;) {
            const std::optional<Insn> i = TryDecode(client, p);
            if (!i) break;
            p = i->next;
            const std::uint8_t op = i->opcode;
            if (op == 0x8B && i->rexW && i->RipRelative()) {  // mov reg, [global]
                forget(i->reg);
                holder[i->reg] = i->RipTarget();
            } else if (op == 0x8B && i->rexW && i->Memory() && i->base >= 0 && i->base < 16 && i->index < 0 && i->disp == 0 &&
                       holder[i->base] && !vtable[i->base] && !slot[i->base]) {  // mov reg, [object]: its vtable
                const Va g = holder[i->base];
                forget(i->reg);
                holder[i->reg] = g, vtable[i->reg] = true;
            } else if (op == 0x8B && i->rexW && i->Memory() && i->base >= 0 && i->base < 16 && i->index < 0 && vtable[i->base] && i->disp >= 0) {
                const Va g = holder[i->base];  // mov reg, [vtable+n]
                forget(i->reg);
                holder[i->reg] = g, slot[i->reg] = static_cast<std::uint32_t>(i->disp) + 1;
            } else if (op == 0x8D && (i->base == kRsp || i->base == kRbp) && i->index < 0) {
                forget(i->reg);
                local[i->reg] = true;  // lea reg, [rsp/rbp+n]
            } else if (op == 0xE8 || (op == 0xFF && i->reg == 2)) {
                Va g = 0;
                std::uint32_t at = 0;
                if (op == 0xFF && !i->Memory() && slot[i->rm]) g = holder[i->rm], at = slot[i->rm] - 1;
                else if (op == 0xFF && i->Memory() && i->base >= 0 && i->base < 16 && i->index < 0 && vtable[i->base] && i->disp >= 0)
                    g = holder[i->base], at = static_cast<std::uint32_t>(i->disp);
                const bool onObject = holder[kRcx] && !vtable[kRcx] && !slot[kRcx] && holder[kRcx] == g;
                if (g && onObject && client.InWritable(g, sizeof(Va))) {
                    if (set[kRdx] && local[kRdx] && !set[kR8]) found[{g, at}].insert(1);
                    if (set[kRdx] && !local[kRdx] && set[kR8] && local[kR8]) found[{g, at}].insert(2);
                }
                for (int r = 0; r < 16; ++r)
                    if (Volatile(r)) forget(r);
                block();
            } else if (Branches(*i) || Ends(*i)) {
                block();
            } else if (const int d = Destination(*i); d >= 0) {
                forget(d);
            } else if (i->modrm && i->mod == 3) {
                // An instruction Destination does not know may write either register.
                forget(i->reg);
                forget(i->rm);
            }
        }
    }
    std::set<Va> holders;
    std::set<std::uint32_t> creates, updates;
    for (const auto& [key, kinds] : found) {
        if (kinds.count(1)) creates.insert(key.second), holders.insert(key.first);
        if (kinds.count(2)) updates.insert(key.second), holders.insert(key.first);
    }
    if (holders.size() != 1 || creates.size() != 1 || updates.size() != 1 || *creates.begin() == *updates.begin()) {
        why = "UpdateLight and its callees hand a local to " + std::to_string(creates.size()) + " one-argument and " +
              std::to_string(updates.size()) + " two-argument slots of objects " + std::to_string(holders.size()) +
              " globals hold, not one of each on one";
        return {};
    }
    return {*holders.begin(), *creates.begin(), *updates.begin()};
}

int FindPushedView(const Image& engine, Va at) {
    // Which argument each register holds: rdx 0, r8 1, r9 2, a stack slot 3 on.
    std::map<int, int> holds{{kRdx, 0}, {kR8, 1}, {kR9, 2}};
    std::optional<std::int64_t> rsp = 0;
    std::set<int> handed;  // arguments moved into an argument register since the last call
    for (Va p = at; p < at + 0x100;) {
        const Insn i = Decode(engine, p);
        p = i.next;
        const std::uint8_t op = i.opcode;
        if (op == 0xE8) {
            if (handed.size() > 1) throw std::runtime_error("the renderer's Push3DView hands two of its arguments to its first call");
            if (handed.size() == 1) return *handed.begin();
            for (int r = 0; r < 16; ++r)
                if (Volatile(r)) holds.erase(r);
            continue;
        }
        if (op == 0xFF && (i.reg == 2 || i.reg == 3)) {
            if (!handed.empty()) throw std::runtime_error("the renderer's Push3DView hands its first argument to an indirect call");
            for (int r = 0; r < 16; ++r)
                if (Volatile(r)) holds.erase(r);
            continue;
        }
        if (Ends(i)) break;
        if (op >= 0x50 && op <= 0x57) {
            if (rsp) *rsp -= 8;
            continue;
        }
        if (op == 0x83 && i.mod == 3 && i.rm == kRsp && (i.reg == 5 || i.reg == 0)) {
            if (rsp) *rsp += i.reg == 5 ? -i.imm : i.imm;
            continue;
        }
        if ((op == 0x8B || op == 0x89) && i.mod == 3) {
            const int from = op == 0x8B ? i.rm : i.reg, to = op == 0x8B ? i.reg : i.rm;
            const auto it = holds.find(from);
            const std::optional<int> argument = it == holds.end() ? std::nullopt : std::optional<int>(it->second);
            holds.erase(to);
            if (argument) {
                holds[to] = *argument;
                if (to == kRcx || to == kRdx || to == kR8 || to == kR9) handed.insert(*argument);
            }
            continue;
        }
        if (op == 0x8B && i.base == kRsp && i.index < 0 && rsp) {
            const std::int64_t entry = *rsp + i.disp;
            holds.erase(i.reg);
            if (entry >= 0x28 && (entry - 0x28) % 8 == 0) holds[i.reg] = 3 + static_cast<int>((entry - 0x28) / 8);
            continue;
        }
        if (const int d = Destination(i); d >= 0) holds.erase(d);
    }
    throw std::runtime_error("the renderer's Push3DView hands none of its own arguments to a call in its first 0x100 bytes");
}

ViewModelCarry FindViewModelCarry(const Image&, std::string& why) {
    why = "the 64-bit backend does not look for C_BaseViewModel::CalcViewModelView, so the view model is not carried";
    return {};
}

}  // namespace uht::source
