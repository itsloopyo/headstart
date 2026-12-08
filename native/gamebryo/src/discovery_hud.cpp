// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery_steps.h"

namespace uht::gamebryo::discovery {

bool FloatTileSetter(Image& image, uint32_t target) {
    const auto& code = image.Function(target);
    if (code.size() > 60) return false;
    bool trait = false, value = false, propagate = false, cleanup = false;
    for (const auto& i : code) {
        trait |= (i.Op() == 0x8B || (i.Op() == 0xFF && i.decoded.modrm_reg == 6)) && i.Base() == 5 && i.Disp() == 8;
        value |= FloatLoad(i) && i.Base() == 5 && i.Disp() == 12;
        propagate |= ((i.Op() == 0x0F && i.decoded.opcode2 == 0xB6) || (i.Op() == 0x80 && i.decoded.modrm_reg == 7)) &&
            i.Base() == 5 && i.Disp() == 16;
        cleanup |= i.Op() == 0xC2 && i.decoded.imm.imm16 == 12;
    }
    return trait && value && propagate && cleanup && ReturnsPopping(image, target, 12);
}

void DiscoverReticle(Image& image, Bindings& bindings) {
    auto& p = bindings.addr;
    auto& l = bindings.layout;
    bindings.tileVtables = DerivedVtables(image, "Tile");
    std::vector<std::pair<uint32_t, uint32_t>> reticles;
    for (uint32_t text : image.Strings("ReticleCenter")) for (uint32_t reference : image.CodeReferences(text)) {
        if (image.Read<uint8_t>(reference - 1) != 0x68) continue;
        for (uint32_t entry : image.Enclosing(reference - 1, 0x8000)) {
            const auto& code = image.Function(entry);
            // push "ReticleCenter"; push id; call; ...; push eax; call; then
            // mov R,[hud]; mov [R+member],eax within the next three (Fallout 3
            // puts an add esp between them).
            for (size_t n = 0; n + 9 < code.size(); ++n) if (code[n].address == reference - 1) {
                if (code[n+1].Op() != 0x68 || !code[n+2].Call() || code[n+4].Op() != 0x50 || !code[n+5].Call()) continue;
                for (size_t k = n + 6; k + 1 < code.size() && k <= n + 8; ++k) {
                    const auto& load = code[k];
                    if ((load.Op() != 0x8B && load.Op() != 0xA1) || load.Absolute() != p.hudMainMenu) continue;
                    const int reg = load.Op() == 0xA1 ? 0 : load.decoded.modrm_reg;
                    for (size_t s = k + 1; s < code.size() && s <= n + 9; ++s) {
                        const auto& store = code[s];
                        if (store.Op() == 0x89 && store.Base() == reg && store.decoded.modrm_reg == 0 && store.Disp() > 0) {
                            reticles.emplace_back(entry, static_cast<uint32_t>(store.Disp()));
                            break;
                        }
                    }
                }
            }
        }
    }
    // Fallout 3's code has functions that start straight after a ret, so a
    // padding byte inside an instruction can stand as a second entry over the
    // same code: the member must agree across every entry.
    std::vector<uint32_t> members;
    for (const auto& r : reticles) members.push_back(r.second);
    l.hudCrosshair = Unique(members, "named HUD reticle ownership");
    std::vector<uint32_t> setters;
    for (const auto& r : reticles) {
        const auto& code = image.Function(r.first);
        for (size_t n = 1; n < code.size(); ++n) if (code[n].Call()) {
            // Walk back to the receiver's load, mov ecx,[R+crosshair], and
            // from it to R's load from the HUD singleton.
            const Instruction* receiver = EcxSource(code, n);
            if (!receiver || receiver->Op() != 0x8B || receiver->Disp() != static_cast<int32_t>(l.hudCrosshair) ||
                receiver->Index() != -1 || receiver->Base() < 0) continue;
            const int reg = receiver->Base();
            bool fromHud = false;
            for (size_t k = IndexOf(code, receiver->address); k-- > 0 && n - k <= 14;) {
                const auto& i = code[k];
                if (i.Call()) break;
                if (!Writes(i, reg)) continue;
                fromHud = (i.Op() == 0xA1 || i.Op() == 0x8B) && i.Absolute() == p.hudMainMenu;
                break;
            }
            if (fromHud && FloatTileSetter(image, code[n].Target())) setters.push_back(code[n].Target());
        }
    }
    p.tileSetFloatValue = Unique(setters, "reticle float trait setter ABI");
    std::vector<uint32_t> visible;
    for (uint32_t text : image.Strings("visible")) for (uint32_t reference : image.CodeReferences(text)) {
        if (image.Read<uint8_t>(reference - 1) != 0x68) continue;
        for (uint32_t entry : image.Enclosing(reference - 1, 0x4000)) {
            const auto& registration = image.Function(entry);
            for (size_t n = 1; n + 1 < registration.size(); ++n)
                if (registration[n].address == reference - 1 && registration[n-1].Op() == 0x68 && registration[n+1].Call())
                    visible.push_back(registration[n-1].decoded.imm.imm32);
        }
    }
    l.tileVisible = Unique(visible, "named visible trait registration");

    // Fallout 3 (no bTrueIronSights setting): the HUD writes the crosshair's
    // visible trait from its shown flags, mov r,[H+F]; mov ecx,[H+crosshair];
    // and r,bit; ... push visible; call setter, and earlier in the same
    // function ANDs the flags with its mask, mov r,[H+M]; and [H+F],r.
    if (!image.Strings("bTrueIronSights:GamePlay").empty()) return;
    std::vector<std::pair<uint32_t, uint32_t>> shown;
    std::vector<uint32_t> masks;
    for (uint32_t site : image.CallSites(static_cast<uint32_t>(p.tileSetFloatValue)))
        for (uint32_t entry : image.Enclosing(site, 0x1000)) {
            const auto& code = image.Function(entry);
            const size_t at = IndexOf(code, site);
            bool pushesVisible = false;
            int flagReg = -1, hud = -1;
            uint32_t bit = 0;
            int32_t flags = 0;
            for (size_t k = at; k-- > 0 && at - k <= 10;) {
                const auto& i = code[k];
                if (i.Call()) break;
                if (i.Op() == 0x68 && i.decoded.imm.imm32 == l.tileVisible) pushesVisible = true;
                if (i.Op() == 0x83 && i.decoded.modrm_mod == 3 && i.decoded.modrm_reg == 4 && flagReg < 0) {
                    flagReg = i.decoded.modrm_rm;
                    bit = i.decoded.imm.imm8;
                }
                if (i.Load(1, i.Base(), static_cast<int32_t>(l.hudCrosshair)) && i.Base() >= 0) hud = i.Base();
                if (flagReg >= 0 && hud >= 0 && i.Op() == 0x8B && i.decoded.modrm_mod != 3 && i.decoded.modrm_reg == flagReg &&
                    i.Base() == hud && i.Index() == -1 && i.Disp() > 0) {
                    flags = i.Disp();
                    break;
                }
            }
            if (!pushesVisible || !flags || !bit || (bit & (bit - 1))) continue;
            shown.emplace_back(static_cast<uint32_t>(flags), bit);
            for (size_t n = 1; n < code.size(); ++n) {
                const auto& i = code[n];
                if (i.Op() != 0x21 || i.decoded.modrm_mod == 3 || i.Index() != -1 || i.Disp() != flags) continue;
                const auto& load = code[n-1];
                if (load.Op() == 0x8B && load.decoded.modrm_mod != 3 && load.decoded.modrm_reg == i.decoded.modrm_reg &&
                    load.Base() == i.Base() && load.Index() == -1 && load.Disp() > 0)
                    masks.push_back(static_cast<uint32_t>(load.Disp()));
            }
        }
    const auto crosshair = Unique(shown, "HUD crosshair shown flag");
    l.hudShownFlags = crosshair.first;
    l.hudCrosshairFlag = crosshair.second;
    l.hudFlagMask = Unique(masks, "HUD shown flags mask");
}

}  // namespace uht::gamebryo::discovery
