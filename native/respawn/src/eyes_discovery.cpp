// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "eyes_discovery.h"

#include <cstring>
#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>

#include "code_shapes.h"

namespace uht::respawn {
namespace {

using namespace shapes;

constexpr std::uint32_t kMethodBytes = 0x2000;
constexpr std::uint32_t kRenderViewBytes = 0x8000;
constexpr std::uint32_t kSmallBytes = 0x400;
constexpr std::uint32_t kGroupMakerBytes = 0x40;
constexpr std::size_t kGroupMakerMost = 8;  // instructions
constexpr std::uint32_t kLast = 0xC0;       // from a render view's own matrices to the last frame's
constexpr std::uint32_t kView = 0x40;       // a render view's view matrix, which its projection follows

// mov cl, imm8.
bool MovCl(const Insn& i) { return i.opcode == 0xB0 + kRcx; }
// movzx or movsx r32, word [mem].
bool LoadWord(const Insn& i) { return i.opcode == 0x0F && (i.opcode2 == 0xB7 || i.opcode2 == 0xBF) && i.Memory(); }
bool LoadQword(const Insn& i) { return i.opcode == 0x8B && i.rexW && i.Memory(); }
bool MulssFrom(const Insn& i) { return i.opcode == 0x0F && i.opcode2 == 0x59 && i.prefixF3 && i.Memory(); }
bool Lea(const Insn& i, int reg) { return i.opcode == 0x8D && i.RipRelative() && i.reg == reg; }

template <class T>
T TheOne(const std::set<T>& found, const std::string& what) {
    if (found.size() != 1) throw std::runtime_error(what + " was found " + std::to_string(found.size()) + " times, not once");
    return *found.begin();
}

std::set<Va> Callees(const Image& image, const std::vector<Insn>& code) {
    std::set<Va> out;
    for (const Insn& i : code)
        if (DirectCall(i) && image.InCode(Target(i))) out.insert(Target(i));
    return out;
}

void ReadPreparation(const Image& client, const RenderFound& render, EyesFound& f) {
    const std::vector<Insn> code = Linear(client, render.render, kMethodBytes);
    std::map<Va, std::set<std::uint32_t>> handed;
    for (std::size_t k = 1; k < code.size(); ++k)
        if (DirectCall(code[k]) && LeaOff(code[k - 1], kRcx) && code[k - 1].disp > 0)
            handed[Target(code[k])].insert(static_cast<std::uint32_t>(code[k - 1].disp));
    std::set<Va> of;
    for (const auto& [call, views] : handed)
        if (views.size() == f.views.size() && views.count(render.mainView)) of.insert(call);
    f.prepare = TheOne(of, "what Render gets its three views ready with");
    std::ranges::copy(handed[f.prepare], f.views.begin());

    // The updater ends in a jump through the vtable, with the main view in rdx.
    std::set<std::uint32_t> slots;
    for (const Insn& i : Linear(client, render.updater, kSmallBytes))
        if (i.opcode == 0xFF && i.reg == 4 && i.Memory() && i.base == kRax && i.disp > 0) slots.insert(static_cast<std::uint32_t>(i.disp));
    f.setUpSlot = TheOne(slots, "what the updater hands the main view on to");
}

// Between the build and the jump the updater hands four places in the main view to one call.
void ReadHudRect(const Image& client, const RenderFound& render, EyesFound& f) {
    std::set<std::uint32_t> places;
    for (const Insn& i : Linear(client, render.updater, kSmallBytes)) {
        if (i.at < render.mainBuildReturn) continue;
        if (Call(i)) break;
        if (i.opcode == 0x8D && !i.RipRelative() && i.disp > 0) places.insert(static_cast<std::uint32_t>(i.disp));
    }
    if (places.size() != 4 || *places.rbegin() - *places.begin() != 12 || *places.begin() <= render.mainView)
        throw std::runtime_error("the updater hands on no rectangle of the main view");
    f.hudRect = *places.begin();
}

// In Render, after it asks for the context: mov dl, 1; ...; call [rax + drawsOn]; ...; xor edx, edx; ...; call [rax + clears].
void ReadContextStart(const Image& client, const RenderFound& render, const std::vector<Insn>& renderView, EyesFound& f) {
    const std::vector<Insn> code = Linear(client, render.render, kMethodBytes);
    std::size_t k = 0;
    while (k < code.size() && !(IndirectCall(code[k]) && code[k].Memory() && static_cast<std::uint32_t>(code[k].disp) == f.contextSlot)) ++k;
    std::array<std::uint32_t, 2> slots{};
    std::size_t found = 0;
    std::optional<int> dl;
    for (++k; k < code.size() && found < slots.size(); ++k) {
        const Insn& i = code[k];
        if (i.opcode == 0xB0 + kRdx) dl = static_cast<int>(i.imm & 0xFF);
        else if ((i.opcode == 0x33 || i.opcode == 0x31) && i.mod == 3 && i.reg == kRdx && i.rm == kRdx) dl = 0;
        if (!Call(i)) continue;
        if (!IndirectCall(i) || !i.Memory() || i.base != kRax || dl != (found == 0 ? 1 : 0)) break;
        slots[found++] = static_cast<std::uint32_t>(i.disp);
        dl.reset();
    }
    const bool ends = std::ranges::any_of(renderView, [&](const Insn& i) {
        return IndirectCall(i) && i.Memory() && i.base == kRax && static_cast<std::uint32_t>(i.disp) == slots[0];
    });
    if (found != slots.size() || !ends) throw std::runtime_error("what Render tells the render context first was not found");
    f.drawsOn = slots[0], f.clears = slots[1];
}

// mov ecx, [group]; call [rip + EndGroup]: how a job group is waited for.
std::set<Va> GroupsEnded(const std::vector<Insn>& code) {
    std::set<Va> groups;
    for (std::size_t k = 0; k + 1 < code.size(); ++k)
        if (code[k].opcode == 0x8B && !code[k].rexW && code[k].reg == kRcx && code[k].RipRelative() && IndirectCall(code[k + 1]) && code[k + 1].RipRelative())
            groups.insert(code[k].RipTarget());
    return groups;
}

void ReadJobs(const Image& client, const std::vector<Insn>& renderView, EyesFound& f) {
    std::set<Va> begins;
    for (const Va group : GroupsEnded(renderView)) {
        for (const Va of : client.FunctionsReferring(group)) {
            const std::vector<Insn> code = Linear(client, of, kGroupMakerBytes);
            if (code.size() > kGroupMakerMost || code.empty() || code.back().opcode != 0xC3) continue;
            for (const Insn& i : code)
                if (i.opcode == 0x89 && i.RipRelative() && i.RipTarget() == group && i.reg == kRax) begins.insert(of);
        }
    }
    f.beginJobs = TheOne(begins, "what opens RenderView's job group");
}

void ReadHud(const Image& client, const std::vector<Insn>& renderView, const CrosshairFound& crosshair, EyesFound& f) {
    std::map<Va, std::set<std::uint32_t>> layers;
    std::map<Va, std::size_t> last;
    std::optional<std::uint32_t> cl;
    for (std::size_t k = 0; k < renderView.size(); ++k) {
        const Insn& i = renderView[k];
        if (MovCl(i)) cl = static_cast<std::uint32_t>(i.imm) & 0xFF;
        else if (Written(i) == kRcx) cl.reset();
        if (!Call(i)) continue;
        if (DirectCall(i) && cl) layers[Target(i)].insert(*cl), last[Target(i)] = k;
        cl.reset();
    }
    std::set<Va> of;
    for (const auto& [call, which] : layers)
        if (which == std::set<std::uint32_t>{2, 3, kHudLayer}) of.insert(call);
    f.hudElements = TheOne(of, "what RenderView draws the HUD's layers with");
    std::set<Va> after;
    for (std::size_t k = last[f.hudElements]; k < renderView.size(); ++k) {
        if (!DirectCall(renderView[k]) || Target(renderView[k]) != crosshair.submitter) continue;
        if (const auto n = FirstCallIsDirect(renderView, k + 1, k + 4)) after.insert(Target(renderView[*n]));
    }
    f.hint = TheOne(after, "what RenderView draws after the crosshair");
    if (!client.InCode(f.hint)) throw std::runtime_error("what RenderView draws after the crosshair is no code");
}

// The global that the texture called `name` is kept in: lea rdx, name; ...; call [rax + Find]; ...; mov [global], rax.
Va TextureCalled(const Image& client, const char* name) {
    const Va text = client.String(name);
    if (!text) throw std::runtime_error(std::string("client.dll does not name ") + name);
    std::set<Va> cells;
    for (const Va of : client.FunctionsReferring(text)) {
        const std::vector<Insn> code = Linear(client, of, kMethodBytes);
        for (std::size_t k = 0; k < code.size(); ++k) {
            if (!LeaRip(code[k], text) || code[k].reg != kRdx) continue;
            bool called = false;
            for (std::size_t n = k + 1; n < code.size(); ++n) {
                if (called && Call(code[n])) break;
                called = called || IndirectCall(code[n]);
                if (called && StoreQword(code[n]) && code[n].reg == kRax && code[n].RipRelative()) {
                    cells.insert(code[n].RipTarget());
                    break;
                }
            }
        }
    }
    return TheOne(cells, std::string("where client.dll keeps ") + name);
}

void ReadPost(const Image& client, const std::set<Va>& callees, EyesFound& f) {
    const Va frame = client.String("_rt_FullFrameFB"), resolved = client.String("_rt_MRT2_Resolved");
    std::set<Va> smooths;
    for (const Va callee : callees) {
        bool one = false, other = false;
        for (const Insn& i : Linear(client, callee, kMethodBytes)) one = one || LeaRip(i, frame), other = other || LeaRip(i, resolved);
        if (one && other) smooths.insert(callee);
    }
    f.antiAliasing = TheOne(smooths, "RenderView's anti-aliasing");

    std::set<Va> uses;
    const Va first = TextureCalled(client, "_rt_Exposure0"), second = TextureCalled(client, "_rt_Exposure1");
    const std::vector<Va> ofSecond = client.FunctionsReferring(second);
    for (const Va of : client.FunctionsReferring(first)) {
        if (!std::ranges::count(ofSecond, of)) continue;
        // The one that keeps them there writes them.
        bool writes = false;
        for (const Insn& i : Linear(client, of, kMethodBytes)) writes = writes || (StoreQword(i) && i.RipRelative() && i.RipTarget() == first);
        if (!writes) uses.insert(of);
    }
    f.exposure = TheOne(uses, "what eases the exposure on");
}

// mov r8b, 1; mov rcx, rax; mov rax, [the globals]; movss xmm1, [rax + the frame's time]; call
// Answers where the globals have the frame's time.
std::int32_t ReadParticles(const std::vector<Insn>& renderView, EyesFound& f) {
    std::set<Va> calls;
    std::set<std::int32_t> times;
    for (std::size_t k = 4; k < renderView.size(); ++k) {
        const Insn &late = renderView[k - 4], &self = renderView[k - 3], &globals = renderView[k - 2], &seconds = renderView[k - 1];
        if (!DirectCall(renderView[k]) || late.opcode != 0xB0 + kR8 - 8 || late.reg != kR8 || late.imm != 1) continue;
        if (Copy(self) != std::pair(kRcx, kRax) || !LoadQword(globals) || !globals.RipRelative()) continue;
        if (XmmLoad(seconds) && seconds.prefixF3 && seconds.reg == 1 && seconds.base == kRax)
            calls.insert(Target(renderView[k])), times.insert(static_cast<std::int32_t>(seconds.disp));
    }
    f.particles = TheOne(calls, "what RenderView moves the particles on with");
    return TheOne(times, "the frame's time");
}

// What else RenderView's own callees hand the frame's time to.
//   scripts: movss xmm2, [globals + time]; movss xmm1, [globals + now]; call
//   effects: movss xmm2, [globals + time]; ...; cvtps2pd xmm2, xmm2; call [the list's vtable + slot]
void ReadTimed(const Image& client, const std::set<Va>& callees, std::int32_t time, EyesFound& f) {
    const auto loads = [](const Insn& i, int reg) { return XmmLoad(i) && i.prefixF3 && i.reg == reg && i.base == kRax; };
    constexpr std::size_t kNear = 5;
    std::set<Va> scripts;
    std::set<std::uint32_t> slots;
    for (const Va callee : callees) {
        const std::vector<Insn> code = Linear(client, callee, kRenderViewBytes);
        for (std::size_t k = kNear; k < code.size(); ++k) {
            if (DirectCall(code[k]) && loads(code[k - 1], 1) && loads(code[k - 2], 2) && code[k - 2].disp == time) scripts.insert(Target(code[k]));
            const Insn& wide = code[k - 1];
            if (!IndirectCall(code[k]) || !code[k].Memory() || wide.opcode != 0x0F || wide.opcode2 != 0x5A || wide.mod != 3 || wide.reg != 2 || wide.rm != 2) continue;
            for (std::size_t n = k - kNear; n < k - 1; ++n)
                if (loads(code[n], 2) && code[n].disp == time) slots.insert(static_cast<std::uint32_t>(code[k].disp));
        }
    }
    f.scripts = TheOne(scripts, "the frame of the client's scripts");
    f.effectsSlot = TheOne(slots, "what draws the effects");
    const std::vector<Va> tables = client.Vtables(".?AVCEffectsList@@");
    if (tables.size() != 1) throw std::runtime_error("client.dll has " + std::to_string(tables.size()) + " vtables of the effects list, not one");
    const std::vector<Va> methods = client.Methods(tables.front());
    if (f.effectsSlot / sizeof(Va) >= methods.size()) throw std::runtime_error("the effects list has no method where it is drawn with");
    f.effects = methods[f.effectsSlot / sizeof(Va)];
}

// After HudElements for the HUD's layer RenderView builds the elements, which first waits for the ones before:
//   sub rsp, 28h; mov qword [cell], 0; call wait; ...; mov qword [cell], -1; add rsp, 28h; ret
// is what ends a frame of them.
void ReadEndElements(const Image& client, const std::vector<Insn>& renderView, EyesFound& f) {
    std::size_t k = renderView.size();
    while (k > 0 && !(DirectCall(renderView[k - 1]) && Target(renderView[k - 1]) == f.hudElements)) --k;
    if (k == renderView.size() || !DirectCall(renderView[k])) throw std::runtime_error("RenderView builds no HUD elements after naming their layer");
    const std::vector<Insn> build = Linear(client, Target(renderView[k]), kSmallBytes);
    const auto waits = FirstCallIsDirect(build, 0, build.size());
    if (!waits) throw std::runtime_error("the HUD's elements are built with no wait for the ones before");

    const auto sets = [](const Insn& i, std::int32_t to) { return i.opcode == 0xC7 && i.rexW && i.reg == 0 && i.RipRelative() && static_cast<std::int32_t>(i.imm) == to; };
    constexpr std::uint8_t kStart[] = {0x48, 0x83, 0xEC, 0x28, 0x48, 0xC7, 0x05};
    std::set<Va> ends;
    for (const Va at : client.FindAll(kStart, sizeof kStart)) {
        if (!client.InCode(at)) continue;
        const std::vector<Insn> code = Linear(client, at, kSmallBytes);
        if (code.size() < 6 || !sets(code[1], 0) || !DirectCall(code[2]) || Target(code[2]) != Target(build[*waits]) || code.back().opcode != 0xC3) continue;
        const Insn& last = code[code.size() - 3];
        if (sets(last, -1) && last.RipTarget() == code[1].RipTarget()) ends.insert(at);
    }
    f.endElements = TheOne(ends, "what ends a frame of the HUD's elements");
}

// Two calls in a row that copy a static view's own matrices to where it keeps the last frame's.
void ReadOwnViews(const Image& client, const std::vector<Insn>& renderView, const std::set<Va>& callees, EyesFound& f) {
    std::set<Va> views;
    const auto read = [&](const std::vector<Insn>& code) {
        for (std::size_t k = 0; k + 5 < code.size(); ++k) {
            const Insn &a = code[k], &b = code[k + 1], &c = code[k + 3], &d = code[k + 4];
            if (!Lea(a, kRdx) || !Lea(b, kRcx) || !DirectCall(code[k + 2]) || !Lea(c, kRdx) || !Lea(d, kRcx)) continue;
            if (!DirectCall(code[k + 5]) || Target(code[k + 5]) != Target(code[k + 2])) continue;
            if (b.RipTarget() - a.RipTarget() == kLast && c.RipTarget() == a.RipTarget() + kView && d.RipTarget() == b.RipTarget() + kView)
                views.insert(a.RipTarget() - kView);
        }
    };
    read(renderView);
    for (const Va callee : callees) read(Linear(client, callee, kMethodBytes));
    if (views.empty()) throw std::runtime_error("RenderView keeps no last matrices of the held gun's view");
    f.ownViews.assign(views.begin(), views.end());
}

// The updater's first call fits the setup to the picture's size: it scales each lens and says the picture's shape.
void ReadLenses(const Image& client, const RenderFound& render, EyesFound& f) {
    const std::vector<Insn> updater = Linear(client, render.updater, kSmallBytes);
    const auto first = FirstCallIsDirect(updater, 0, updater.size());
    if (!first) throw std::runtime_error("the updater fits its setup to no size");
    std::set<std::uint32_t> scaled, stored;
    for (const Insn& i : Linear(client, Target(updater[*first]), kSmallBytes)) {
        if (i.disp <= 0 || !PlainBase(i)) continue;
        if (MulssFrom(i)) scaled.insert(static_cast<std::uint32_t>(i.disp));
        if (XmmStore(i)) stored.insert(static_cast<std::uint32_t>(i.disp));
    }
    std::vector<std::uint32_t> lenses;
    for (const std::uint32_t at : scaled)
        if (stored.count(at) && at != render.tanFov) lenses.push_back(at);
    if (lenses.size() != f.ownLenses.size() || !scaled.count(render.tanFov))
        throw std::runtime_error("the setup has " + std::to_string(lenses.size()) + " lenses beside the main one, not two");
    std::ranges::copy(lenses, f.ownLenses.begin());

    for (const Insn& i : Linear(client, render.buildRenderView, kSmallBytes)) {
        if (!XmmLoad(i) || i.base != kRcx) continue;
        f.shape = static_cast<std::uint32_t>(i.disp);
        break;
    }
    if (!f.shape || !stored.count(f.shape)) throw std::runtime_error("BuildRenderView reads no shape that the updater says");
}

// mov rcx, [global]; mov rax, [rcx]; call [rax + slot], for the first time in `code`.
std::pair<Va, std::uint32_t> ContextIn(const std::vector<Insn>& code) {
    for (std::size_t k = 0; k + 2 < code.size(); ++k) {
        const Insn &a = code[k], &b = code[k + 1], &c = code[k + 2];
        if (!LoadQword(a) || a.reg != kRcx || !a.RipRelative() || !LoadQword(b) || b.reg != kRax || b.base != kRcx || b.disp != 0) continue;
        if (!IndirectCall(c) || !c.Memory() || c.base != kRax || c.disp <= 0) continue;
        return {a.RipTarget(), static_cast<std::uint32_t>(c.disp)};
    }
    throw std::runtime_error("no render context is asked for where one was looked for");
}

// push rbx; sub rsp; mov rbx, [rcx + inner]; mov edx, 10h; ...; lea rax, [call]; ..., where call is mov rax, [rcx]; jmp [rax + slot].
std::optional<std::uint32_t> QueuesItself(const Image& materials, Va method, std::uint32_t slot) {
    const std::vector<Insn> code = Linear(materials, method, kSmallBytes);
    if (code.size() < 5 || code[0].opcode != 0x53 || !SubRsp(code[1])) return std::nullopt;
    const Insn& inner = code[2];
    if (!LoadQword(inner) || inner.base != kRcx || inner.reg != 3 || inner.disp <= 0) return std::nullopt;
    // The engine is handed a stand-in for the context that has nothing else in it.
    for (std::size_t k = 3; k < code.size() && Written(code[k]) != kRcx; ++k)
        if (code[k].Memory() && code[k].base == kRcx) return std::nullopt;
    // The room for the call and the one it is made on: nothing else is queued with it.
    if (code[3].opcode != 0xB8 + kRdx || code[3].imm != 0x10 || !Jmp(code.back())) return std::nullopt;
    for (const Insn& i : code) {
        if (Lea(i, kRax) && materials.InCode(i.RipTarget())) {
            const std::vector<Insn> later = Linear(materials, i.RipTarget(), 16);
            if (later.size() < 2 || !LoadQword(later[0]) || later[0].reg != kRax || later[0].base != kRcx || later[0].disp != 0) return std::nullopt;
            const Insn& jump = later[1];
            if (jump.opcode == 0xFF && jump.reg == 4 && jump.Memory() && jump.base == kRax && static_cast<std::uint32_t>(jump.disp) == slot)
                return static_cast<std::uint32_t>(inner.disp);
            return std::nullopt;
        }
    }
    return std::nullopt;
}

// movzx eax, [rcx + frames]; cmp edx, eax; ...; movzx eax, [rcx + rax*2]; ret.
bool AnswersHandle(const Image& materials, Va method) {
    const std::vector<Insn> code = Linear(materials, method, kGroupMakerBytes);
    if (code.size() < 4 || !LoadWord(code[0]) || code[0].base != kRcx || code[1].opcode != 0x3B || code[1].reg != kRdx || code[1].rm != kRax) return false;
    const Insn& last = code[code.size() - 2];
    return code.back().opcode == 0xC3 && LoadWord(last) && last.reg == kRax && last.base == kRcx && last.index == kRax;
}

Va VtableOf(const Image& image, const char* type) {
    const std::vector<Va> tables = image.Vtables(type);
    if (tables.size() != 1) throw std::runtime_error(std::string("materialsystem_dx11.dll has ") + std::to_string(tables.size()) + " vtables of " + type + ", not one");
    return tables.front();
}

// A handle's record: its block is by the handle over 128, and it by the rest times 3 times 32.
void ReadTextures(const Image& materials, MaterialsFound& f) {
    constexpr std::uint8_t kOver128[] = {0x48, 0xC1, 0xE9, 0x07};  // shr rcx, 7
    constexpr int kFewest = 4, kNear = 12;
    std::map<Va, int> tables;
    std::map<Va, int> firsts;
    for (const Va at : materials.FindAll(kOver128, sizeof kOver128)) {
        const Va of = materials.InCode(at) ? materials.FunctionOf(at) : 0;
        if (!of) continue;
        const std::vector<Insn> code = Linear(materials, of, kMethodBytes);
        const auto here = std::ranges::find(code, at, &Insn::at);
        if (here == code.end()) continue;
        const std::size_t k = static_cast<std::size_t>(here - code.begin());
        std::optional<Va> table, first;
        bool by32 = false;
        for (std::size_t n = k > kNear ? k - kNear : 0; n < code.size() && n < k + kNear; ++n) {
            const Insn& i = code[n];
            if (n > k && !table && LoadQword(i) && i.RipRelative()) table = i.RipTarget();
            by32 = by32 || (i.opcode == 0xC1 && i.rexW && i.mod == 3 && i.reg == 4 && i.imm == 5);
        }
        for (const Insn& i : code)
            if (!first && LoadWord(i) && i.RipRelative()) first = i.RipTarget();
        if (table && first && by32) ++tables[*table], ++firsts[*first];
    }
    std::set<Va> table, first;
    for (const auto& [at, times] : tables)
        if (times >= kFewest) table.insert(at);
    const auto most = std::ranges::max_element(firsts, {}, [](const auto& p) { return p.second; });
    if (most != firsts.end() && most->second >= kFewest) first.insert(most->first);
    f.textures = TheOne(table, "where the engine keeps its textures");
    f.firstHandle = TheOne(first, "the first handle of a texture");
    f.textureSize = 3 * 32;
}

// The one function that is `return r_nearz.GetFloat()`: mov rax, [the setting's parent]; movss xmm0, [rax + its value]; ret. The
// setting is what the client registers under that name.
Va FindNearPlane(const Image& client) {
    const Va name = client.String("r_nearz");
    std::set<Va> settings;
    for (const Va f : client.FunctionsReferring(name)) {
        const std::vector<Insn> code = Linear(client, f, kMethodBytes);
        for (std::size_t k = 0; k + 1 < code.size(); ++k) {
            if (!LeaRip(code[k], name) || code[k].reg != kRdx) continue;
            for (std::size_t n = k + 1; n < code.size() && !Call(code[n]); ++n)
                if (code[n].opcode == 0x8D && code[n].RipRelative() && code[n].reg == kRcx) settings.insert(code[n].RipTarget());
        }
    }
    if (settings.size() != 1) throw std::runtime_error("client.dll registers " + std::to_string(settings.size()) + " settings named r_nearz, not one");
    constexpr std::uint32_t kParent = 0x38;
    constexpr std::uint8_t kLoad[] = {0x48, 0x8B, 0x05}, kValue[] = {0xF3, 0x0F, 0x10, 0x40};
    std::set<Va> getters;
    for (const Va at : client.FindAll(kLoad, sizeof(kLoad))) {
        if (!client.InCode(at) || !client.InCode(at + 12) || at + 7 + client.Read<std::int32_t>(at + 3) != *settings.begin() + kParent) continue;
        if (std::memcmp(client.Ptr(at + 7), kValue, sizeof(kValue)) == 0 && client.Read<std::uint8_t>(at + 12) == 0xC3) getters.insert(at);
    }
    if (getters.size() != 1) throw std::runtime_error("client.dll has " + std::to_string(getters.size()) + " functions that answer r_nearz, not one");
    return *getters.begin();
}

}  // namespace

EyesFound FindEyes(const Image& client, const RenderFound& render, const CrosshairFound& crosshair) {
    EyesFound f;
    ReadPreparation(client, render, f);
    const std::vector<Insn> renderView = Linear(client, render.renderView, kRenderViewBytes);
    const std::set<Va> callees = Callees(client, renderView);
    ReadJobs(client, renderView, f);
    ReadHud(client, renderView, crosshair, f);
    ReadPost(client, callees, f);
    ReadTimed(client, callees, ReadParticles(renderView, f), f);
    ReadOwnViews(client, renderView, callees, f);
    ReadLenses(client, render, f);
    std::tie(f.materialSystem, f.contextSlot) = ContextIn(renderView);
    if (ContextIn(Linear(client, f.antiAliasing, kMethodBytes)) != std::pair(f.materialSystem, f.contextSlot))
        throw std::runtime_error("RenderView and its anti-aliasing ask for their render context in two ways");
    ReadHudRect(client, render, f);
    ReadEndElements(client, renderView, f);
    ReadContextStart(client, render, renderView, f);
    f.nearPlane = FindNearPlane(client);
    return f;
}

ElementsFound FindElements(const Image& engine) {
    constexpr std::uint8_t kFirstLayer[] = {0xF6, 0xC1, 0x01, 0x74, 0x06, 0xFE, 0x05};  // test cl, 1; jz +6; inc byte [rip + the count]
    constexpr Va kBefore = 6 + 7 + 6;  // mov ecx, [the bits]; movzx eax, byte [mem]; mov [mem], al
    std::set<std::pair<Va, Va>> found;
    for (const Va at : engine.FindAll(kFirstLayer, sizeof kFirstLayer)) {
        // It calls nothing and so has no unwind data to tell where it starts.
        const Va of = at - kBefore;
        if (!engine.InCode(at) || engine.Read<std::uint8_t>(of - 1) != 0xCC) continue;
        const std::vector<Insn> code = Linear(engine, of, kSmallBytes);
        // It loads the bits first. A second function does the same after it has run a list of callbacks, and nothing at all
        // while that list is empty, as it is in play.
        if (code.empty() || code[0].opcode != 0x8B || code[0].reg != kRcx || !code[0].RipRelative() || code.back().opcode != 0xC3) continue;
        const Va begun = code[0].RipTarget();
        const bool turns = std::ranges::any_of(code, [&](const Insn& i) {
            return i.opcode == 0x83 && i.reg == 6 && i.RipRelative() && i.RipTarget() == begun - sizeof(std::uint32_t) && i.imm == 1;
        });
        const bool clears = std::ranges::any_of(code, [&](const Insn& i) { return i.opcode == 0x89 && i.rexW && i.RipRelative() && i.RipTarget() == begun; });
        if (turns && clears) found.emplace(of, begun);
    }
    const auto [endFrame, begun] = TheOne(found, "what ends a frame of the HUD's elements in the engine");
    return {endFrame, begun};
}

MaterialsFound FindMaterials(const Image& materials) {
    MaterialsFound f;
    f.queuedContext = VtableOf(materials, ".?AVCMatQueuedRenderContext@@");
    f.directContext = VtableOf(materials, ".?AVCMatRenderContext@@");
    const std::vector<Va> queued = materials.Methods(f.queuedContext);
    for (std::size_t k = 0; k < queued.size(); ++k) {
        const std::uint32_t slot = static_cast<std::uint32_t>(k * sizeof(Va));
        if (const auto inner = QueuesItself(materials, queued[k], slot)) f.queued = slot, f.queuedMethod = queued[k], f.inner = *inner;
    }
    if (!f.queued) throw std::runtime_error("the queued render context queues no method without arguments");
    std::set<std::uint32_t> handles;
    const std::vector<Va> texture = materials.Methods(VtableOf(materials, ".?AVCTexture@@"));
    for (std::size_t k = 0; k < texture.size(); ++k)
        if (AnswersHandle(materials, texture[k])) handles.insert(static_cast<std::uint32_t>(k * sizeof(Va)));
    f.handleSlot = TheOne(handles, "what answers a texture's handle");
    ReadTextures(materials, f);
    return f;
}

}  // namespace uht::respawn
