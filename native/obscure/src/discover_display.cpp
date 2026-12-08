// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <set>

#include "discover_match.h"

namespace uht::obscure::found {

using namespace code;
using namespace match;

Wide FindWide(const Code& code, const Core& core, const Screen& screen) {
    Wide w;
    w.height = screen.height;
    // UpdateRect: in fullscreen and kept 4:3, the width is height * 4 / 3
    // (lea edx, [h*4]; mov eax, 0xAAAAAAAB; mul edx), centred.
    std::vector<std::uintptr_t> rects;
    std::set<std::uintptr_t> thirds;
    for (const std::uintptr_t site : code.Naming(0xAAAAAAABu)) thirds.insert(code.FunctionOf(site));
    for (const std::uintptr_t f : thirds) {
        const auto b = code.Body(f, 160);
        for (std::size_t i = 2; i + 2 < b.size(); ++i) {
            if (!(b[i].opcode == 0x8D && b[i].base < 0 && b[i].index >= 0 && b[i].scale == 4 && b[i + 1].opcode == 0xB8 &&
                  Imm32(b[i + 1]) == 0xAAAAAAABu && b[i + 2].opcode == 0xF7 && b[i + 2].reg == 4))
                continue;
            // The flags and the left edge are the display's own (its this register).
            std::vector<std::uintptr_t> flags;
            int self = -1;
            for (std::size_t j = 0; j < i; ++j)
                if (b[j].opcode == 0x39 && b[j].HasMemory() && b[j].index < 0 && b[j].base >= 0 && Je(b[j + 1])) {
                    if (self >= 0 && b[j].base != self) flags.clear();
                    self = b[j].base;
                    flags.push_back(Disp(b[j]));
                }
            std::uintptr_t left = 0;
            for (std::size_t j = i + 3; j < b.size() && !left && self >= 0; ++j)
                if (Store(b[j]) && On(b[j], self)) left = Disp(b[j]);
            if (flags.size() < 2 || !left) continue;
            rects.push_back(f);
            w.updateRect = f;
            w.fullscreen = flags[flags.size() - 2];
            w.keep43 = flags.back();
            w.left = left;
        }
    }
    if (rects.size() != 1) Fail(std::to_string(rects.size()) + " members that centre a 4:3 rect in fullscreen");

    // After the level, CGame::Draw draws the HUD's item world through a
    // second static render: mov ecx, render2; call SetCamera; mov ecx, render2; call Draw.
    {
        const auto [draw, d] = GameDraw(code, core);
        std::vector<std::uintptr_t> items, returns;
        for (std::size_t k = d + 1; k + 2 < draw.size(); ++k)
            if (Call(draw[k]) && draw[k].target == core.setCamera && MovEcxImm(draw[k - 1]) && Imm32(draw[k - 1]) != core.render &&
                MovEcxImm(draw[k + 1]) && Imm32(draw[k + 1]) == Imm32(draw[k - 1]) && Call(draw[k + 2])) {
                items.push_back(draw[k + 2].target);
                returns.push_back(Next(draw[k + 2]));
            }
        if (items.size() != 1) Fail(std::to_string(items.size()) + " worlds drawn through another render after the level");
        w.itemDraw = items[0];
        w.itemDrawReturn = returns[0];
    }

    // The screenshot: a picture as big as the 2D area, then the screen copied into it:
    // mov r1, [display + height]; mov r2, [display + width]; push 1; push 24; push r1; push r2; ... call.
    std::vector<std::uintptr_t> shots;
    for (const std::uintptr_t f : Distinct(code.Entries(screen.vtable))) {
        const auto b = code.Body(f, 30);
        for (std::size_t i = 0; i + 4 < b.size(); ++i) {
            if (!PushImm(b[i], 1) || !PushImm(b[i + 1], 24) || Pushed(b[i + 2]) < 0 || Pushed(b[i + 3]) < 0) continue;
            bool call = false, width = false, height = false;
            for (std::size_t k = i + 4; k < b.size() && k <= i + 7 && !call; ++k) call = Call(b[k]);
            for (std::size_t j = i; j-- > 0 && i - j <= 4;) {
                if (Load(b[j]) == Pushed(b[i + 3]) && b[j].base >= 0 && b[j].index < 0 && Disp(b[j]) == screen.width) width = true;
                if (Load(b[j]) == Pushed(b[i + 2]) && b[j].base >= 0 && b[j].index < 0 && Disp(b[j]) == screen.height) height = true;
            }
            if (call && width && height) shots.push_back(f);
        }
    }
    w.screenshot = Agreed(shots, "the display's screenshot");
    // It takes one argument, the file's name.
    const auto shot = code.Body(w.screenshot, 120);
    if (std::none_of(shot.begin(), shot.end(), [](const Insn& in) { return in.opcode == 0xC2 && in.imm_raw == 4; }) ||
        std::any_of(shot.begin(), shot.end(), [](const Insn& in) { return Ret(in) && !(in.opcode == 0xC2 && in.imm_raw == 4); }))
        Fail("the screenshot at " + Hex(w.screenshot) + " does not return as a member with one argument");

    // CZoeWorld::SetScreen keeps its camera's x and takes y from its two
    // arguments: fild [esp + w]; fidiv [esp + w + 4]; ... call SetFov.
    std::vector<std::uintptr_t> screens;
    for (const std::uintptr_t site : code.CallsTo(core.setFov)) {
        const std::uintptr_t f = code.FunctionOf(site);
        const auto b = code.Before(site, 30);
        for (std::size_t i = 0; i + 1 < b.size(); ++i)
            if (b[i].rva >= f && Fild(b[i]) && Fidiv(b[i + 1]) && On(b[i], kEsp) && At(b[i + 1], kEsp, Disp(b[i]) + 4)) {
                screens.push_back(f);
                break;
            }
    }
    w.worldSetScreen = Agreed(screens, "CZoeWorld's SetScreen");
    const auto world = code.Entries(Vtable(code, "CZoeWorld"));
    if (std::find(world.begin(), world.end(), w.worldSetScreen) == world.end()) Fail("the SetScreen found at " + Hex(w.worldSetScreen) + " is not one of CZoeWorld's members");
    return w;
}

Hud FindHud(const Code& code, const Core& core, const Wide& wide) {
    Hud h;
    h.left = wide.left;
    // CGame::Draw draws each player's HUD after the level:
    // mov eax, [esi + player]; mov eax, [eax + hud]; mov ecx, eax; call draw.
    {
        const auto [draw, d] = GameDraw(code, core);
        std::vector<std::uintptr_t> hudFor[2], hudMember[2];
        for (std::size_t k = d + 1; k < draw.size(); ++k) {
            if (!Call(draw[k]) || k < 4 || !MovRegReg(draw[k - 1], kEcx, kEax)) continue;
            for (std::size_t j = k - 1; j-- > 0 && k - j <= 6;) {
                if (Load(draw[j]) != kEax || !On(draw[j], kEax)) continue;
                for (std::size_t i = j; i-- > 0 && j - i <= 3;)
                    if (Load(draw[i]) == kEax && On(draw[i], kEsi)) {
                        const std::uintptr_t p = Disp(draw[i]);
                        for (int seat = 0; seat < 2; ++seat)
                            if (p == core.players + 4 * seat) {
                                hudFor[seat].push_back(draw[k].target);
                                hudMember[seat].push_back(Disp(draw[j]));
                            }
                        break;
                    }
                break;
            }
        }
        if (hudFor[0].empty() || hudFor[1].empty()) Fail("CGame::Draw draws no HUD for each player");
        h.draw = Agreed({hudFor[0][0], hudFor[1][0]}, "the players' HUD draw");
        h.playerHud = Agreed({hudMember[0][0], hudMember[1][0]}, "a player's HUD member");
    }
    // The HUD's draw draws its two inventory sections through their vtables,
    // then its item labels: mov ecx, [esi]; mov rV, [ecx]; mov rF, [rV + slot]; call rF ... lea ecx, [r + labels]; call draw.
    const auto f = code.Body(h.draw, 400);
    std::optional<std::uintptr_t> slot;
    std::size_t k = 0;
    for (; k < f.size() && !slot; ++k)
        if (CallReg(f[k]) && k >= 3 && Load(f[k - 3]) == kEcx && At(f[k - 3], f[k - 3].base, 0) && f[k - 3].base != kEcx)
            slot = VtableCall(f, k);
    if (!slot) Fail("the HUD draw draws no sections through a vtable");
    std::uintptr_t labels = 0;
    for (; k < f.size() && !labels; ++k)
        if (Call(f[k]) && f[k - 1].opcode == 0x8D && f[k - 1].reg == kEcx) labels = f[k].target;
    if (!labels) Fail("the HUD draw calls no label draw after its sections");
    for (const char* section : {"CInventorySectionWeapon", "CInventorySectionItems"}) {
        const std::uintptr_t vtable = Vtable(code, section);
        if (*slot / 4 >= code.Entries(vtable).size()) Fail(std::string("the section draw slot is past ") + section + "'s vtable");
        h.labelDraws.push_back(U32(vtable + *slot));
    }
    h.labelDraws.push_back(labels);
    if (Distinct(h.labelDraws).size() != h.labelDraws.size()) Fail("the HUD's label draws are not three different functions (" + List(h.labelDraws) + ")");
    return h;
}

Files FindFiles(const Code& code) {
    Files fl;
    // The file open tries the image extensions it reads loose ("tga", "bmp", "hvi").
    std::set<std::uintptr_t> common;
    bool first = true;
    for (const char* ext : {"tga", "bmp", "hvi"}) {
        std::set<std::uintptr_t> fns;
        for (const std::uintptr_t s : code.Strings(ext))
            for (const std::uintptr_t site : code.Naming(static_cast<std::uint32_t>(s)))
                if (PushImm(Decode(site).value(), static_cast<std::uint32_t>(s))) fns.insert(code.FunctionOf(site));
        if (first) common = fns;
        else {
            std::set<std::uintptr_t> both;
            for (const auto x : fns)
                if (common.count(x)) both.insert(x);
            common = both;
        }
        first = false;
    }
    if (common.size() != 1) Fail(std::to_string(common.size()) + " functions that try tga, bmp and hvi");
    fl.open = *common.begin();
    // Its second argument is the mode: mov r, [ebp + 0xC]; ...; cmp r, read.
    const auto b = code.Body(fl.open, 200);
    std::vector<std::uintptr_t> modes;
    for (std::size_t i = 0; i + 1 < b.size(); ++i)
        if (Load(b[i]) >= 0 && At(b[i], kEbp, 0xC))
            for (std::size_t j = i + 1; j < b.size() && j <= i + 3; ++j)
                if (CmpRegImm(b[j], b[i].reg)) {
                    modes.push_back(Imm32(b[j]));
                    break;
                }
    fl.readMode = static_cast<int>(Agreed(modes, "the file open's read mode"));
    return fl;
}

Dev FindDev(const Code& code, const Core& core, const Screen& screen) {
    Dev d;
    // SetFog: turns D3DRS_FOGENABLE (28) off through SetRenderState (slot 57) for a null fog.
    {
        std::vector<std::uintptr_t> fogs;
        for (const std::uintptr_t e : Distinct(code.Entries(screen.vtable))) {
            const auto f = code.Body(e, 16);
            for (std::size_t i = 0; i + 2 < f.size(); ++i)
                if (PushImm(f[i], 28) && PushReg(f[i + 1]) && CallReg(f[i + 2])) {
                    for (std::size_t j = i; j-- > 0 && i - j <= 3;)
                        if (Load(f[j]) == f[i + 2].rm && f[j].base >= 0 && Disp(f[j]) == 57 * 4) fogs.push_back(e);
                }
        }
        d.setFog = Agreed(fogs, "the display's SetFog");
    }
    // EndFrame stores the frame rate it counted before it presents.
    {
        std::vector<std::uintptr_t> fps;
        const auto entries = code.Entries(screen.vtable);
        for (const std::uintptr_t site : code.CallsTo(screen.present)) {
            const std::uintptr_t fn = code.FunctionOf(site);
            if (std::find(entries.begin(), entries.end(), fn) == entries.end()) continue;
            for (const Insn& in : code.Body(fn, 200))
                if (Fstp(in) && On(in, kEsi)) fps.push_back(Disp(in));
        }
        d.fps = Agreed(fps, "the display's frame rate");
    }
    // The game's update is handed the frame timer's last frame length:
    // mov ecx, [timer]; mov eax, [ecx + ms]; push eax; mov ecx, game; call update.
    {
        std::vector<std::uintptr_t> timers, lengths;
        std::set<std::uintptr_t> updates;
        for (const std::uintptr_t site : code.CallsTo(core.playerUpdate)) updates.insert(code.FunctionOf(site));
        for (const std::uintptr_t u : updates)
            for (const std::uintptr_t site : code.CallsTo(u)) {
                const auto b = code.Before(site, 4);
                int r = -1;
                if (b.size() == 4 && AbsLoad(b[0], &r) && r == kEcx && Load(b[1]) >= 0 && On(b[1], kEcx) && PushReg(b[2], b[1].reg)) {
                    timers.push_back(AbsLoad(b[0]));
                    lengths.push_back(Disp(b[1]));
                }
            }
        d.timer = Agreed(timers, "the frame timer");
        d.frameMs = Agreed(lengths, "the frame timer's last frame");
    }
    return d;
}

}  // namespace uht::obscure::found
