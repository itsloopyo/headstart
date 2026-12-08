// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <set>

#include "discover_match.h"

namespace uht::obscure::found {

using namespace code;
using namespace match;

namespace {

// A call through the display's vtable: mov ecx, [display]; mov rV, [ecx];
// mov rF, [rV + slot]; call rF, with pushes between. The slot, else nothing.
std::optional<std::uintptr_t> DisplayCall(const std::vector<Insn>& b, std::size_t k, std::uintptr_t display) {
    if (k < 3 || !CallReg(b[k])) return std::nullopt;
    const int f = b[k].rm;
    for (std::size_t j = k; j-- > 0 && k - j <= 6;) {
        if (Load(b[j]) != f || b[j].base < 0 || !On(b[j], b[j].base)) continue;
        const int v = b[j].base;
        for (std::size_t i = j; i-- > 0 && j - i <= 3;) {
            if (Load(b[i]) != v || !At(b[i], kEcx, 0)) continue;
            for (std::size_t h = i; h-- > 0 && i - h <= 3;) {
                int r = -1;
                if (AbsLoad(b[h], &r) == display && r == kEcx) return Disp(b[j]);
            }
            return std::nullopt;
        }
        return std::nullopt;
    }
    return std::nullopt;
}

}  // namespace

Core FindCore(const Code& code) {
    Core c;
    const std::uintptr_t tm = Vtable(code, "CZoeRenderTM");
    const std::uintptr_t base = Vtable(code, "CZoeRender");
    const auto tmEntries = code.Entries(tm);
    const auto baseEntries = code.Entries(base);
    const std::set<std::uintptr_t> inBase(baseEntries.begin(), baseEntries.end());
    const auto inBoth = [&](std::uintptr_t f) {
        return inBase.count(f) && std::find(tmEntries.begin(), tmEntries.end(), f) != tmEntries.end();
    };

    // CZoeRenderTM's own Render is called once directly, on the static
    // render, by CGame::Draw.
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> drawCalls;
    for (const std::uintptr_t f : Distinct(tmEntries)) {
        if (inBase.count(f)) continue;
        for (const std::uintptr_t site : code.CallsTo(f)) {
            const std::optional<Insn> prev = code.Previous(site);
            if (prev && MovEcxImm(*prev)) drawCalls.emplace_back(site, Imm32(*prev));
        }
    }
    if (drawCalls.size() != 1)
        Fail(std::to_string(drawCalls.size()) + " direct calls on a static object to a CZoeRenderTM member it does not share with CZoeRender");
    const std::uintptr_t drawSite = drawCalls[0].first;
    c.render = drawCalls[0].second;
    c.draw = Decode(drawSite).value().target;

    const auto draw = code.Body(code.FunctionOf(drawSite));
    const std::size_t d = IndexOf(draw, drawSite);
    if (d < 8 || !Call(draw[d - 2]) || !MovEcxImm(draw[d - 3]) || Imm32(draw[d - 3]) != c.render || !inBoth(draw[d - 2].target))
        Fail("CGame::Draw does not set the camera on the render just before the level's Render");
    c.setCamera = draw[d - 2].target;
    c.levelSetCameraReturn = Next(draw[d - 2]);

    // SetWorld(display, world) on the same render, before SetCamera.
    std::size_t w = 0;
    for (std::size_t k = d - 3; k-- > 4;)
        if (Call(draw[k]) && MovEcxImm(draw[k - 1]) && Imm32(draw[k - 1]) == c.render) {
            w = k;
            break;
        }
    if (!w || !inBoth(draw[w].target) || draw[w].target == c.setCamera) Fail("CGame::Draw sets no world on the render before the level");
    const int displayReg = Pushed(draw[w - 2]), worldReg = Pushed(draw[w - 3]);
    for (std::size_t k = w - 3; k-- > 0 && w - k <= 8 && (!c.display || !c.levelWorld);) {
        int r = -1;
        if (const std::uintptr_t g = AbsLoad(draw[k], &r); g && r == displayReg && !c.display) c.display = g;
        if (Load(draw[k]) == worldReg && On(draw[k], kEsi) && !c.levelWorld) c.levelWorld = Disp(draw[k]);
    }
    if (!c.display || !c.levelWorld) Fail("the display and the level world handed to the render's SetWorld were not read");
    {
        const auto sw = code.Body(draw[w].target, 8);
        std::uintptr_t arg1 = 0, arg2 = 0;
        int r1 = -1, r2 = -1;
        for (const Insn& in : sw) {
            if (Load(in) >= 0 && At(in, kEsp, 4)) r1 = in.reg;
            if (Load(in) >= 0 && At(in, kEsp, 8)) r2 = in.reg;
            if (Store(in) && On(in, kEcx) && in.reg == r1) arg1 = Disp(in);
            if (Store(in) && On(in, kEcx) && in.reg == r2) arg2 = Disp(in);
        }
        if (!arg1 || !arg2) Fail("the render's SetWorld does not keep its display and world");
        c.renderDisplay = arg1;
        c.renderWorld = arg2;
    }

    // SetCamera: the world's camera onto the render, the camera's Update,
    // then the display's view and projection from it.
    {
        const auto sc = code.Body(c.setCamera, 80);
        std::size_t k = 0;
        int world = -1, camera = -1;
        for (; k < sc.size(); ++k)
            if (Load(sc[k]) >= 0 && At(sc[k], kEsi, c.renderWorld)) {
                world = sc[k].reg;
                break;
            }
        for (++k; k < sc.size() && camera < 0; ++k)
            if (Load(sc[k]) >= 0 && On(sc[k], world)) {
                camera = sc[k].reg;
                c.worldCamera = Disp(sc[k]);
            }
        for (; k < sc.size() && !c.renderCamera; ++k)
            if (Store(sc[k]) && On(sc[k], kEsi) && sc[k].reg == camera) c.renderCamera = Disp(sc[k]);
        std::uintptr_t update = 0;
        std::vector<std::uintptr_t> pushes;
        for (; k < sc.size(); ++k) {
            if (Call(sc[k]) && !update) update = sc[k].target;
            if (!update || !CallReg(sc[k])) continue;
            // mov ecx, [esi + display]; mov r, [ecx]; ...; mov r, [r + slot]; call r
            const auto slot = VtableCall(sc, k);
            bool fromDisplay = false;
            for (std::size_t j = k; j-- > 0 && k - j <= 6;)
                if (Load(sc[j]) == kEcx && At(sc[j], kEsi, c.renderDisplay)) fromDisplay = true;
            if (slot && fromDisplay) pushes.push_back(*slot);
        }
        if (!c.worldCamera || !c.renderCamera || !update || pushes.size() != 2)
            Fail("the render's SetCamera does not read as the world's camera, its Update and two display pushes");
        c.displaySetView = pushes[0];
        c.displaySetProjection = pushes[1];

        // Update: SetFov from an animation, then each build its dirty flag asks for.
        const auto up = code.Body(update, 120);
        std::vector<std::pair<std::uintptr_t, std::uintptr_t>> builds;
        for (std::size_t i = 0; i < up.size(); ++i) {
            if (Call(up[i]) && !c.setFov) c.setFov = up[i].target;
            if (i + 3 < up.size() && CmpImm(up[i]) && Imm32(up[i]) == 0 && On(up[i], kEsi) && Je(up[i + 1]) &&
                MovRegReg(up[i + 2], kEcx, kEsi) && Call(up[i + 3]))
                builds.emplace_back(Disp(up[i]), up[i + 3].target);
        }
        if (!c.setFov || builds.size() != 3) Fail("the camera's Update does not read as SetFov and three builds under dirty flags");
        c.camera.viewDirty = builds[0].first;
        c.camera.planesDirty = builds[2].first;
        c.buildView = builds[0].second;
        c.buildProjection = builds[1].second;
        c.buildPlanes = builds[2].second;

        std::vector<std::uintptr_t> fov;
        bool projectionDirty = false;
        for (const Insn& in : code.Body(c.setFov, 12)) {
            if (Fstp(in) && On(in, kEcx)) fov.push_back(Disp(in));
            if (StoreImm(in) && At(in, kEcx, builds[1].first) && Imm32(in) == 1) projectionDirty = true;
        }
        if (fov.size() != 2 || !projectionDirty) Fail("the camera's SetFov does not store two angles and flag the projection");
        c.camera.fovX = fov[0];
        c.camera.fovY = fov[1];
    }

    // BuildView copies the axes into the view, then dots the eye with each.
    {
        const auto bv = code.Body(c.buildView, 80);
        std::vector<std::uintptr_t> axes;
        bool cleared = false;
        for (std::size_t i = 0; i < bv.size(); ++i) {
            if (Fld(bv[i]) && On(bv[i], kEcx) && axes.size() < 3) axes.push_back(Disp(bv[i]));
            if (axes.size() == 3 && !c.camera.eye && i + 1 < bv.size() && Fld(bv[i]) && On(bv[i], kEcx) && Fmul(bv[i + 1]) &&
                At(bv[i + 1], kEcx, axes[0]))
                c.camera.eye = Disp(bv[i]);
            if (StoreImm(bv[i]) && At(bv[i], kEcx, c.camera.viewDirty) && Imm32(bv[i]) == 0) cleared = true;
        }
        if (axes.size() != 3 || !c.camera.eye || !cleared) Fail("the camera's view build does not read as three axes and an eye");
        c.camera.right = axes[0];
        c.camera.up = axes[1];
        c.camera.forward = axes[2];
    }

    // BuildProjection: tangents of the angles, near and far; the matrix is
    // zeroed, then [0][0] set from the first tangent.
    {
        const auto bp = code.Body(c.buildProjection, 80);
        std::uintptr_t lastFmul = 0, afterTan = 0;
        bool readsX = false, readsY = false, called = false;
        for (const Insn& in : bp) {
            if (Fld(in) && At(in, kEsi, c.camera.fovX)) readsX = true;
            if (Fmul(in) && At(in, kEsi, c.camera.fovY)) readsY = true;
            if (Fmul(in) && On(in, kEsi)) lastFmul = Disp(in);
            if (Call(in)) called = true;
            if (called && !afterTan && Fstp(in) && On(in, kEsi)) afterTan = Disp(in);
        }
        if (!readsX || !readsY || !afterTan || !lastFmul || lastFmul == c.camera.fovY)
            Fail("the camera's projection build does not read as its angles, near plane and matrix");
        c.camera.nearPlane = lastFmul;
        c.camera.projection = afterTan;
    }

    // After the level, each player's tint:
    // lea r, [esi + players]; mov ecx, [r]; test; je; cmp [ecx + character], 0; je; call tint
    {
        std::size_t lea = 0, tint = 0;
        for (std::size_t k = d + 1; k < draw.size() && !tint; ++k) {
            if (draw[k].opcode != 0x8D || !On(draw[k], kEsi)) continue;
            bool walks = false;
            std::uintptr_t character = 0;
            for (std::size_t j = k + 1; j < draw.size() && j - k <= 8; ++j) {
                if (Load(draw[j]) == kEcx && At(draw[j], draw[k].reg, 0)) walks = true;
                if (walks && CmpImm(draw[j]) && Imm32(draw[j]) == 0 && On(draw[j], kEcx)) character = Disp(draw[j]);
                if (Call(draw[j])) {
                    if (walks && character) {
                        lea = k;
                        tint = j;
                        c.playerCharacter = character;
                    }
                    break;
                }
            }
        }
        if (!tint) Fail("CGame::Draw has no loop over its players' tints after the level");
        c.players = Disp(draw[lea]);
        c.playerTint = draw[tint].target;
    }

    c.game = SingletonGlobal(code, Vtable(code, "CGame"), "the CGame");

    // The game's update runs each player's: mov ecx, [r + players]; push; call
    // Update; mov ecx, [r + players + 4]; push; call Update.
    {
        std::vector<std::uintptr_t> updates;
        for (const std::uintptr_t f : code.CallTargets()) {
            const auto sites = code.CallsTo(f);
            for (std::size_t i = 0; i + 1 < sites.size(); ++i) {
                const auto a = code.Before(sites[i], 2), b = code.Before(sites[i + 1], 2);
                if (a.size() != 2 || b.size() != 2 || Next(a[1]) != sites[i] || b[0].rva != Next(Decode(sites[i]).value())) continue;
                if (Load(a[0]) == kEcx && Load(b[0]) == kEcx && a[0].base == b[0].base && Disp(a[0]) == c.players &&
                    Disp(b[0]) == c.players + 4 && PushReg(a[1]) && PushReg(b[1]))
                    updates.push_back(f);
            }
        }
        c.playerUpdate = Agreed(updates, "the players' update");
    }
    return c;
}

Screen FindScreen(const Code& code, const Core& core) {
    Screen s;
    s.vtable = Vtable(code, "CZoeDisplayDX9");
    // Present: the device's Present(0, 0, 0, 0) through the display's device member.
    {
        std::vector<std::pair<std::uintptr_t, std::uintptr_t>> presents;
        constexpr std::uintptr_t kD3DPresent = 17 * 4;  // IDirect3DDevice9::Present
        for (const std::uintptr_t f : code.CallTargets()) {
            const auto b = code.Body(f, 11);
            if (b.size() != 10 || !Ret(b[9])) continue;
            const int dev = Load(b[0]);
            if (dev < 0 || !On(b[0], kEcx) || Load(b[1]) < 0 || !At(b[1], dev, 0)) continue;
            const int vt = b[1].reg;
            if (Load(b[2]) < 0 || !At(b[2], vt, kD3DPresent)) continue;
            bool zeros = true;
            for (int i = 3; i < 7; ++i) zeros = zeros && PushImm(b[i], 0);
            if (zeros && PushReg(b[7], dev) && CallReg(b[8], b[2].reg)) presents.emplace_back(f, Disp(b[0]));
        }
        if (presents.size() != 1) Fail(std::to_string(presents.size()) + " members that present a device held in the object");
        s.present = presents[0].first;
        s.device = presents[0].second;
    }

    // Around the players' tints after the level: Begin2D before, End2D after,
    // each called on the display; fades through Fill on the display.
    const auto [draw, d] = GameDraw(code, core);
    std::size_t tint = 0;
    for (std::size_t k = d + 1; k < draw.size() && !tint; ++k)
        if (Call(draw[k]) && draw[k].target == core.playerTint) tint = k;
    if (!tint) Fail("CGame::Draw does not call the players' tint after the level");
    for (std::size_t k = tint; k-- > d;)
        if (const auto slot = DisplayCall(draw, k, core.display)) {
            s.begin2D = *slot;
            break;
        }
    for (std::size_t k = tint + 1; k < draw.size(); ++k)
        if (const auto slot = DisplayCall(draw, k, core.display)) {
            s.end2D = *slot;
            break;
        }
    if (!s.begin2D || !s.end2D || s.begin2D == s.end2D) Fail("CGame::Draw's tints are not between two display calls");

    // mov ecx, [display]; mov rH, [ecx+H]; mov rW, [ecx+W]; mov rV, [ecx]; push argb; push rH; push rW; mov rF, [rV+F]; push 0; push 0; call rF
    std::vector<std::uintptr_t> fills, widths, heights;
    for (std::size_t k = d + 1; k < draw.size(); ++k) {
        int r = -1;
        if (k >= 10 && CallReg(draw[k]) && PushReg(draw[k - 1]) && PushReg(draw[k - 2]) && Load(draw[k - 3]) == draw[k].rm &&
            PushReg(draw[k - 4]) && PushReg(draw[k - 5]) && (draw[k - 6].opcode == 0x68) && Load(draw[k - 7]) >= 0 &&
            At(draw[k - 7], kEcx, 0) && draw[k - 3].base == draw[k - 7].reg && Load(draw[k - 8]) == Pushed(draw[k - 4]) &&
            On(draw[k - 8], kEcx) && Load(draw[k - 9]) == Pushed(draw[k - 5]) && On(draw[k - 9], kEcx) &&
            AbsLoad(draw[k - 10], &r) == core.display && r == kEcx) {
            fills.push_back(Disp(draw[k - 3]));
            widths.push_back(Disp(draw[k - 8]));
            heights.push_back(Disp(draw[k - 9]));
        }
    }
    if (fills.empty()) Fail("CGame::Draw makes no full-window Fill on the display");
    s.fill = Agreed(fills, "the display's Fill slot");
    s.width = Agreed(widths, "the display's 2D width");
    s.height = Agreed(heights, "the display's 2D height");
    const auto entries = code.Entries(s.vtable);
    for (const std::uintptr_t slot : {s.begin2D, s.end2D, s.fill})
        if (slot / 4 >= entries.size()) Fail("the display call at vtable +" + Hex(slot) + " is past CZoeDisplayDX9's vtable");
    return s;
}

}  // namespace uht::obscure::found
