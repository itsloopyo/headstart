// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <map>
#include <set>

#include "discover_match.h"

namespace uht::obscure::found {

using namespace code;
using namespace match;

Collision FindCollision(const Code& code) {
    Collision c;
    // The player's query ahead of a character drops two collision types:
    // mov r, [hit + object]; mov r, [r + collision]; mov r, [r + type]; cmp r, a; je; cmp r, b
    std::vector<std::uintptr_t> worlds, segments, objects, collisions, types, passA, passB;
    code.Sweep(20, [&](const std::vector<Insn>& w) {
        const std::size_t n = w.size();
        if (n < 7) return;
        const Insn& o = w[n - 6];
        const Insn& col = w[n - 5];
        const Insn& t = w[n - 4];
        if (!(Load(o) >= 0 && o.HasMemory() && o.index < 0 && Load(col) >= 0 && col.base == o.reg && col.index < 0 && Load(t) >= 0 &&
              t.base == col.reg && t.index < 0 && CmpRegImm(w[n - 3], t.reg) && Je(w[n - 2]) && CmpRegImm(w[n - 1], t.reg)))
            return;
        // The segment query this list came from: mov ecx, [r + world]; call segment.
        std::uintptr_t at = o.rva;
        for (int back = 0; back < 16; ++back) {
            const std::optional<Insn> p = code.Previous(at);
            if (!p) return;
            if (Call(*p)) {
                const std::optional<Insn> q = code.Previous(p->rva);
                if (q && Load(*q) == kEcx && q->HasMemory() && q->index < 0 && q->base >= 0) {
                    worlds.push_back(Disp(*q));
                    segments.push_back(p->target);
                    objects.push_back(Disp(o));
                    collisions.push_back(Disp(col));
                    types.push_back(Disp(t));
                    passA.push_back(Imm32(w[n - 3]));
                    passB.push_back(Imm32(w[n - 1]));
                    return;
                }
            }
            at = p->rva;
        }
    });
    if (segments.empty()) Fail("no segment query followed by a test of each hit's collision type");
    c.world = Agreed(worlds, "the collision world");
    c.segment = Agreed(segments, "the segment query");
    c.hitObject = Agreed(objects, "a hit's object");
    c.objectCollision = Agreed(collisions, "an object's collision");
    c.collisionType = Agreed(types, "a collision's type");
    c.passes[0] = static_cast<std::uint32_t>(Agreed(passA, "the first type passed through"));
    c.passes[1] = static_cast<std::uint32_t>(Agreed(passB, "the second type passed through"));

    // Where a caller of the query keeps the nearest hit: it copies the hit's
    // point and normal (six floats from one hit), then clears the list.
    std::vector<std::uintptr_t> points, normals, clears;
    std::set<std::uintptr_t> callers;
    for (const std::uintptr_t site : code.CallsTo(c.segment)) callers.insert(code.FunctionOf(site));
    for (const std::uintptr_t fn : callers) {
        const auto f = code.Body(fn, 4000);
        for (std::size_t i = 0; i < f.size(); ++i) {
            if (!Fld(f[i]) || f[i].base < 0) continue;
            const int r = f[i].base;
            std::vector<std::uintptr_t> run;
            std::size_t j = i;
            for (; j < f.size() && j < i + 16 && run.size() < 6; ++j)
                if (Fld(f[j]) && On(f[j], r)) run.push_back(Disp(f[j]));
            if (run.size() != 6) continue;
            const std::uintptr_t p = run[0], nrm = run[3];
            if (run[1] != p + 4 || run[2] != p + 8 || run[4] != nrm + 4 || run[5] != nrm + 8 || nrm != p + 12) continue;
            for (; j < f.size() && j < i + 24; ++j)
                if (Call(f[j])) {
                    if (f[j - 1].opcode == 0x8D && f[j - 1].reg == kEcx) {
                        points.push_back(p);
                        normals.push_back(nrm);
                        clears.push_back(code.Through(f[j].target));
                    }
                    break;
                }
            i = j;
        }
    }
    if (points.empty()) Fail("no caller of the segment query keeps a hit's point and normal");
    c.hitPoint = Agreed(points, "a hit's point");
    c.hitNormal = Agreed(normals, "a hit's normal");
    c.clear = Agreed(clears, "the hit list's clear");

    // How a caller makes and walks the list it hands the query (the push
    // nearest the call, lea r, [list]; push r): the list is constructed before
    // the query, the only call on it there, and the first calls on it after
    // are back to back: lea ecx, [list]; call rewind; lea ecx, [list]; call next.
    std::vector<std::uintptr_t> constructs, rewinds, nexts;
    for (const std::uintptr_t site : code.CallsTo(c.segment)) {
        const auto f = code.Body(code.FunctionOf(site), 4000);
        std::size_t s = 0;
        while (s < f.size() && f[s].rva != site) ++s;
        if (s == f.size()) continue;
        // The push nearest the call, of whatever kind, with nothing between
        // that could have come from elsewhere.
        const auto pushes = [](const Insn& in) { return PushReg(in) || in.opcode == 0x68 || in.opcode == 0x6A || (in.opcode == 0xFF && in.reg == 6); };
        const auto leaves = [](const Insn& in) { return Jcc(in) || in.opcode == 0xE9 || in.opcode == 0xEB || Call(in) || Ret(in); };
        std::size_t push = s;
        while (push-- > 0 && !pushes(f[push]) && !leaves(f[push])) {
        }
        if (push >= s || !PushReg(f[push])) continue;
        const int handed = Pushed(f[push]);
        // The instruction that last set the pushed register.
        const auto sets = [&](const Insn& in) {
            return ((in.opcode == 0x8B || in.opcode == 0x8D || in.opcode == 0x33) && in.reg == handed) || (in.opcode == 0x89 && in.mod == 3 && in.rm == handed) ||
                   Jcc(in) || Call(in) || Ret(in);
        };
        std::size_t made = push;
        while (made-- > 0 && !sets(f[made])) {
        }
        // A list on esp is named by a different displacement at each depth of the stack.
        if (made >= push || f[made].opcode != 0x8D || f[made].reg != handed || !f[made].HasMemory() || f[made].index >= 0 || f[made].base == kEsp)
            continue;
        const Insn& list = f[made];
        const auto onList = [&](std::size_t k) {
            return f[k].opcode == 0x8D && f[k].reg == kEcx && f[k].HasMemory() && f[k].index < 0 && f[k].base == list.base && f[k].disp == list.disp &&
                   Call(f[k + 1]);
        };
        std::vector<std::size_t> after;
        for (std::size_t k = s + 1; k + 1 < f.size() && after.size() < 2 && !Ret(f[k]); ++k)
            if (onList(k)) after.push_back(k);
        if (after.size() != 2 || after[1] != after[0] + 2) continue;
        rewinds.push_back(code.Through(f[after[0] + 1].target));
        nexts.push_back(code.Through(f[after[1] + 1].target));
        std::vector<std::uintptr_t> built;
        for (std::size_t k = 0; k + 1 < s; ++k)
            if (onList(k)) built.push_back(code.Through(f[k + 1].target));
        if (built.size() == 1) constructs.push_back(built[0]);
    }
    c.rewind = Agreed(rewinds, "the hit list's rewind");
    c.next = Agreed(nexts, "the hit list's next");
    c.construct = Agreed(constructs, "the hit list's constructor");
    ReadList(code, c.rewind, c.next, "the hit list");

    // The constructor is called with nothing on the stack and only `this` in
    // ecx, so it reads no argument, returns with a plain ret, calls nothing but
    // the clear (which empties the list), and writes nothing but dwords inside
    // the room given it. Anything else it does refuses it.
    {
        const auto f = code.Body(c.construct, 64);
        const auto refuse = [&](const char* why, std::uintptr_t at) { Fail("the hit list's constructor " + std::string(why) + " at " + Hex(at)); };
        if (f.empty() || !Ret(f.back())) refuse("runs on past its end", c.construct);
        std::set<int> self{kEcx};
        bool emptied = false;
        for (const Insn& in : f) {
            if (Ret(in) && in.opcode != 0xC3) refuse("returns popping arguments", in.rva);
            if (in.HasMemory() && (in.base == kEsp || in.base == kEbp || in.index == kEsp || in.index == kEbp)) refuse("reads its stack", in.rva);
            if (Call(in)) {
                if (code.Through(in.target) != c.clear) refuse("calls something other than the clear", in.rva);
                emptied = true;
                self.erase(kEax), self.erase(kEcx), self.erase(kEdx);
                continue;
            }
            if (in.HasMemory()) {
                const bool reads = in.opcode == 0x8B || in.opcode == 0x8D || in.opcode == 0x3B || in.opcode == 0x39 || in.opcode == 0x85 || (in.map == 1 && in.opcode2 == 0xB6) ||
                                   (in.map == 1 && in.opcode2 == 0xB7) || (in.opcode == 0xD9 && in.reg == 0);
                const bool stores = (Store(in) || StoreImm(in)) && !in.opsize16;
                if (!reads && !stores) refuse("does something to memory other than read it or store a dword", in.rva);
                if (stores && !(in.index < 0 && self.count(in.base) && Disp(in) + 4 <= kHitListRoom)) refuse("writes outside its list", in.rva);
            } else if (in.opcode == 0xAA || in.opcode == 0xAB || in.opcode == 0xA2 || in.opcode == 0xA3) {
                refuse("stores where it cannot be read", in.rva);
            }
            // What a register holds after the instruction: `this` only when copied from it.
            int written = -1;
            if ((in.opcode == 0x8B || in.opcode == 0x8D || in.opcode == 0x33 || in.opcode == 0x2B || in.opcode == 0x03 || in.opcode == 0x0B) && in.has_modrm) written = in.reg;
            else if ((in.opcode == 0x89 || in.opcode == 0x31 || in.opcode == 0x29 || in.opcode == 0x01 || in.opcode == 0x09) && in.mod == 3) written = in.rm;
            else if (in.opcode >= 0xB8 && in.opcode <= 0xBF) written = static_cast<int>(in.opcode) - 0xB8;
            else if (in.opcode >= 0x58 && in.opcode <= 0x5F) written = static_cast<int>(in.opcode) - 0x58;
            else if (in.opcode == 0x87 || (in.opcode >= 0x91 && in.opcode <= 0x97)) refuse("exchanges registers", in.rva);
            if (written < 0) continue;
            const bool copied = in.mod == 3 && ((in.opcode == 0x8B && self.count(in.rm)) || (in.opcode == 0x89 && self.count(in.reg)));
            if (copied) self.insert(written);
            else self.erase(written);
        }
        if (!emptied) refuse("does not empty the list with the clear", c.construct);
    }
    return c;
}

Input FindInput(const Code& code) {
    Input in;
    const std::uintptr_t inputVt = Vtable(code, "CHVInputDX9");
    in.input = SingletonGlobal(code, inputVt, "the CHVInputDX9");
    const auto entries = code.Entries(inputVt);

    // Its update walks its controllers, polling each of a type it takes:
    // lea ecx, [esi + list]; call first; lea ecx, [esi + list]; call next; ...
    // mov eax, [c + type]; cmp eax, keyboard; ...; cmp eax, mouse; ...; cmp eax, pads...
    std::vector<std::uintptr_t> lists, typeAt, polls, rewinds, nexts;
    std::vector<std::vector<std::uint32_t>> kinds;
    for (const std::uintptr_t e : Distinct(entries)) {
        const auto f = code.Body(e, 200);
        for (std::size_t i = 3; i < f.size(); ++i) {
            if (!(Load(f[i]) == kEax && f[i].HasMemory() && f[i].index < 0)) continue;
            std::vector<std::uint32_t> seen;
            std::size_t j = i + 1;
            for (; j < f.size() && j < i + 24; ++j) {
                if (CmpRegImm(f[j], kEax)) seen.push_back(Imm32(f[j]));
                if (CallReg(f[j])) break;
            }
            if (seen.size() < 4 || j >= f.size() || !CallReg(f[j])) continue;
            const auto slot = VtableCall(f, j);
            // The list rewound then stepped: lea ecx, [esi + list] with a call one or two after.
            std::vector<std::pair<std::uintptr_t, std::uintptr_t>> walked;
            for (std::size_t k = 0; k + 2 < i; ++k)
                if (f[k].opcode == 0x8D && f[k].reg == kEcx && On(f[k], kEsi) && (Call(f[k + 1]) || Call(f[k + 2])))
                    walked.emplace_back(Disp(f[k]), code.Through(Call(f[k + 1]) ? f[k + 1].target : f[k + 2].target));
            const std::size_t w = walked.size();
            const std::uintptr_t list = w >= 2 && walked[w - 1].first == walked[w - 2].first ? walked.back().first : 0;
            if (!slot || !list) continue;
            lists.push_back(list);
            rewinds.push_back(walked[w - 2].second);
            nexts.push_back(walked[w - 1].second);
            typeAt.push_back(Disp(f[i]));
            polls.push_back(*slot);
            kinds.push_back(seen);
            break;
        }
    }
    if (kinds.size() != 1) Fail(std::to_string(kinds.size()) + " input members that poll their controllers by type");
    in.controllers = lists[0];
    try {
        const ListLayout chain = ReadList(code, rewinds[0], nexts[0], "the controller list");
        in.firstNode = chain.first;
        in.nodeController = chain.item;
        in.nodeNext = chain.link;
    } catch (const std::runtime_error& e) {
        in.nodesWhy = e.what();
    }
    in.type = typeAt[0];
    const auto& k = kinds[0];
    in.keyboard = k[0];
    in.mouseType = k[1];
    in.firstPad = k[2];
    in.lastPad = k.back();
    for (std::size_t i = 2; i < k.size(); ++i)
        if (k[i] != in.firstPad + (i - 2)) Fail("the pad types the input polls are not consecutive");

    // The poll: GetDeviceState into the mouse state (DIMOUSESTATE2, 0x14
    // bytes); success marked in the poll's result; when the result is not a
    // read, the sticks are zeroed (left x, left y, right x, right y):
    // cmp [esi + result], read; jne zero ... zero: mov [esi + lx], r; ... [esi + ry], r.
    {
        const std::uintptr_t poll = U32(Vtable(code, "CHVControlerDX9") + polls[0]);
        const auto f = code.Body(poll, 1200);
        std::vector<std::uintptr_t> mice, results, values, sticks;
        for (std::size_t i = 0; i + 2 < f.size(); ++i) {
            if (f[i].opcode == 0x8D && On(f[i], kEsi) && PushReg(f[i + 1], f[i].reg) && PushImm(f[i + 2], 0x14)) mice.push_back(Disp(f[i]));
            if (f[i].opcode == 0x79 || (f[i].map == 1 && f[i].opcode2 == 0x89)) {
                for (const Insn& t : f)
                    if (t.rva == f[i].target && StoreImm(t) && On(t, kEsi)) {
                        results.push_back(Disp(t));
                        values.push_back(Imm32(t));
                    }
            }
        }
        in.mouse = Agreed(mice, "the mouse state");
        in.polled = Agreed(results, "the poll's result");
        in.pollRead = static_cast<std::uint32_t>(Agreed(values, "the poll's read value"));
        for (std::size_t i = 0; i + 1 < f.size(); ++i) {
            if (!(CmpImm(f[i]) && At(f[i], kEsi, in.polled) && Imm32(f[i]) == in.pollRead && (f[i + 1].opcode == 0x75 || (f[i + 1].map == 1 && f[i + 1].opcode2 == 0x85))))
                continue;
            std::size_t t = 0;
            while (t < f.size() && f[t].rva != f[i + 1].target) ++t;
            if (t + 3 >= f.size() || !Store(f[t]) || !On(f[t], kEsi)) continue;
            bool run = true;
            for (int s = 1; s < 4; ++s) run = run && Store(f[t + s]) && f[t + s].reg == f[t].reg && At(f[t + s], kEsi, Disp(f[t]) + 4 * s);
            if (run) sticks.push_back(Disp(f[t]) + 8);
        }
        in.rightX = Agreed(sticks, "the right stick");
        in.rightY = in.rightX + 4;
    }

    // A player's axes: the binding asks the input for its axes, then keeps
    // each in its slot on the player (mov [esi + slot], edx, a dozen times).
    // The axes' getter reads each axis's controller and tests its type.
    {
        std::vector<std::uintptr_t> firsts, getters;
        for (const std::uintptr_t site : code.Naming(static_cast<std::uint32_t>(in.input))) {
            const Insn g = Decode(site).value();
            int r = -1;
            if (AbsLoad(g, &r) != in.input || r != kEcx) continue;
            const auto f = code.Body(site, 160);
            if (f.size() < 4 || !CallReg(f[3])) continue;
            const auto slot = VtableCall(f, 3);
            if (!slot) continue;
            std::vector<std::uintptr_t> kept;
            for (const Insn& x : f)
                if (Store(x) && On(x, kEsi) && x.reg == kEdx) kept.push_back(Disp(x));
            if (kept.size() < 8) continue;
            firsts.push_back(*std::min_element(kept.begin(), kept.end()));
            getters.push_back(*slot);
        }
        in.firstAxis = Agreed(firsts, "a player's first axis");
        const std::uintptr_t getter = U32(inputVt + Agreed(getters, "the input's axis getter"));
        std::vector<std::uintptr_t> controllers;
        const auto f = code.Body(getter, 400);
        for (std::size_t i = 0; i + 1 < f.size(); ++i)
            if (Load(f[i]) >= 0 && f[i].HasMemory() && f[i].index < 0 && CmpImm(f[i + 1]) && At(f[i + 1], f[i].reg, in.type) &&
                Imm32(f[i + 1]) == in.keyboard)
                controllers.push_back(Disp(f[i]));
        in.axisController = Agreed(controllers, "an axis's controller");
    }
    return in;
}

Actions FindActions(const Code& code, const Input& in) {
    Actions a;
    const std::uintptr_t inputVt = Vtable(code, "CHVInputDX9");

    // The update of the bound axes: a keyboard axis is held while its key's
    // DirectInput byte has 0x80 set, and then holds 1000:
    // mov r, [axis + code]; mov t, [this + table]; mov r, [t + r*4]; mov c, [axis + controller];
    // test byte [r + c + keys], 0x80; ... setz; mov [axis + pressed], r; mov [axis + value], 1000;
    // mov r, [this + ms]; add [axis + held], r; ... neg r; mov [axis + released], r.
    std::vector<std::uintptr_t> evaluates, flags, ms, keys, tables, codes, values, pressed, released, held;
    for (const std::uintptr_t e : Distinct(code.Entries(inputVt))) {
        const auto f = code.Body(e, 200);
        std::size_t t = 0;
        while (t < f.size() && !(f[t].opcode == 0xF6 && f[t].reg == 0 && f[t].HasMemory() && f[t].index >= 0 && f[t].imm_raw == 0x80)) ++t;
        if (t < 4 || t >= f.size()) continue;
        bool stores1000 = false;
        for (std::size_t i = t; i < f.size() && i < t + 16; ++i) stores1000 = stores1000 || (StoreImm(f[i]) && Imm32(f[i]) == 1000);
        if (!stores1000) continue;
        const Insn& lookup = f[t - 2];
        const Insn& table = f[t - 3];
        const Insn& keyCode = f[t - 4];
        if (Load(lookup) < 0 || lookup.index < 0 || lookup.scale != 4 || Load(table) < 0 || !On(table, table.base) ||
            lookup.base != table.reg || Load(keyCode) != lookup.index || !On(keyCode, keyCode.base))
            continue;
        if (!At(f[t - 1], keyCode.base, in.axisController)) Fail("the axes' update reads an axis's controller elsewhere");
        const int self = table.base;
        evaluates.push_back(e);
        keys.push_back(Disp(f[t]));
        tables.push_back(Disp(table));
        codes.push_back(Disp(keyCode));
        for (std::size_t i = 0; i < f.size() && i < t; ++i)
            if (StoreImm(f[i]) && On(f[i], self) && Imm32(f[i]) == 1) flags.push_back(Disp(f[i]));
        for (std::size_t i = t + 1; i + 1 < f.size() && i < t + 20; ++i) {
            if (StoreImm(f[i]) && f[i].HasMemory() && Imm32(f[i]) == 1000) values.push_back(Disp(f[i]));
            if (f[i].map == 1 && f[i].opcode2 == 0x94 && Store(f[i + 1])) pressed.push_back(Disp(f[i + 1]));
            if (f[i].opcode == 0xF7 && f[i].reg == 3 && f[i].mod == 3 && Store(f[i + 1])) released.push_back(Disp(f[i + 1]));
            if (Load(f[i]) >= 0 && On(f[i], self) && f[i + 1].opcode == 0x01 && f[i + 1].HasMemory() && f[i + 1].reg == f[i].reg) {
                ms.push_back(Disp(f[i]));
                held.push_back(Disp(f[i + 1]));
            }
        }
    }
    a.evaluate = Agreed(evaluates, "the input's update of the bound axes");
    a.evaluated = Agreed(flags, "the axes' once-a-frame flag");
    a.frameMs = Agreed(ms, "the frame's milliseconds");
    a.keys = Agreed(keys, "the keyboard's key state");
    a.keyTable = Agreed(tables, "the DirectInput key of each key code");
    a.code = Agreed(codes, "an axis's key code");
    a.value = Agreed(values, "an axis's value");
    a.pressed = Agreed(pressed, "an axis's press");
    a.released = Agreed(released, "an axis's release");
    a.held = Agreed(held, "how long an axis has been held");

    // Binding a player keeps each axis by its number past the player's id
    // (+8, 100 for player one; tm_input.ipt saves the axes under these too):
    // mov ecx, [esi + 8]; mov eax, [axis + id]; lea ebx, [ecx + n]; cmp eax, ebx; jnz; mov [esi + slot], edx
    // and last add ecx, n in place of the lea.
    std::vector<std::map<std::uint32_t, std::uintptr_t>> ladders;
    for (const std::uintptr_t site : code.Naming(static_cast<std::uint32_t>(in.input))) {
        int r = -1;
        if (AbsLoad(Decode(site).value(), &r) != in.input || r != kEcx) continue;
        const auto f = code.Body(site, 400);
        std::map<std::uint32_t, std::uintptr_t> ladder;
        for (std::size_t k = 3; k < f.size(); ++k) {
            if (!(Store(f[k]) && On(f[k], kEsi) && f[k].reg == kEdx)) continue;
            const Insn& jnz = f[k - 1];
            const Insn& cmp = f[k - 2];
            const Insn& n = f[k - 3];
            if (!(jnz.opcode == 0x75 || (jnz.map == 1 && jnz.opcode2 == 0x85)) || !((cmp.opcode == 0x3B || cmp.opcode == 0x39) && cmp.mod == 3)) continue;
            const bool lea = n.opcode == 0x8D && On(n, kEcx);
            const bool add = n.opcode == 0x83 && n.reg == 0 && n.mod == 3 && n.rm == kEcx;
            if (!lea && !add) continue;
            // The cmp compares the id with the number just made.
            const int made = lea ? n.reg : kEcx;
            if ((cmp.opcode == 0x3B ? cmp.rm : cmp.reg) != made) continue;
            ladder[lea ? static_cast<std::uint32_t>(n.disp) : Imm32(n)] = Disp(f[k]);
            // The add moves the player's id itself, so a lea after it counts from elsewhere.
            if (add) break;
        }
        if (ladder.size() >= 8) ladders.push_back(ladder);
    }
    if (ladders.size() != 1) Fail(std::to_string(ladders.size()) + " bindings that keep a player's axes by number");
    const auto& ladder = ladders[0];
    // What CRealPlayer's update does with each (44C2B0 in the Steam exe):
    // 6 is the game's action, whose press fires while aiming (435180 sets
    // the shot state 0x67); 9 held aims (43BF30 sets the aim state 0x65);
    // 27 pressed while aiming moves the lock to the next target (435250);
    // 5 pressed swaps this player's character for the next (44B110, 44B7E0).
    const auto slot = [&](std::uint32_t n, const char* what) {
        const auto it = ladder.find(n);
        if (it == ladder.end()) Fail(std::string("the player keeps no axis ") + std::to_string(n) + " (" + what + ")");
        return it->second;
    };
    a.action = slot(6, "action");
    a.aim = slot(9, "aim");
    a.target = slot(27, "change target");
    a.character = slot(5, "change character");
    for (const auto& [n, s] : ladder) a.slots.push_back(s);
    return a;
}

}  // namespace uht::obscure::found
