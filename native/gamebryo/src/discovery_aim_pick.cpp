// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery_steps.h"

namespace uht::gamebryo::discovery {

namespace {

// The functions that name a game setting: by its value (Fallout 3's aim pick,
// movss xmm,[setting+value]) or by the setting in ecx for its getter (New Vegas's,
// mov ecx,setting). Any such reference counts, a store or the setting's own
// initialiser as well as a read.
std::set<uint32_t> SettingReaders(Image& image, const char* name, uint32_t value) {
    const uint32_t setting = Setting(image, name);
    const auto names = [setting, value](const Instruction& i) {
        return i.Absolute() == setting + value || (i.Op() == 0xB9 && i.decoded.imm.imm32 == setting);
    };
    std::set<uint32_t> found;
    for (uint32_t named : {setting, setting + value})
        for (uint32_t reference : image.CodeReferences(named))
            for (uint32_t back = 1; back <= 6 && back < reference; ++back) {
                Instruction at{0};
                try {
                    at = image.Decode(reference - back);
                } catch (const std::runtime_error&) {
                    continue;
                }
                if (!names(at)) continue;
                for (uint32_t entry : image.Enclosing(reference - back)) found.insert(entry);
            }
    return found;
}

}  // namespace

std::vector<uint32_t> SceneCameraLoads(Image& image, uint32_t function, uint32_t sceneGraph, uint32_t camera) {
    const auto& code = image.Function(function);
    std::set<uint32_t> targets;
    size_t unbroken = 1;
    for (; unbroken < code.size(); ++unbroken) {
        uint32_t at = code[unbroken - 1].End();
        while (at < code[unbroken].address) {
            const Instruction pad = image.Decode(at);
            if (pad.Op() != 0x90 && !(pad.Op() == 0x0F && pad.decoded.opcode2 == 0x1F)) break;
            at = pad.End();
        }
        if (at != code[unbroken].address) break;
    }
    for (const auto& i : code) {
        Require(!(i.Op() == 0xFF && i.decoded.modrm_reg == 4), "aim pick: an indirect jump");
        if ((i.Op() >= 0x70 && i.Op() <= 0x7F) || i.Op() == 0xE9 || i.Op() == 0xEB ||
            (i.Op() == 0x0F && i.decoded.opcode2 >= 0x80 && i.decoded.opcode2 <= 0x8F))
            targets.insert(i.Target());
    }
    // SSE float moves and arithmetic name xmm registers in modrm; only their
    // memory operand can name a general register.
    const auto xmm = [](const Instruction& i) {
        const auto op2 = i.decoded.opcode2;
        return i.Op() == 0x0F && ((op2 >= 0x10 && op2 <= 0x17) || op2 == 0x28 || op2 == 0x29 || op2 == 0x2E ||
                                  op2 == 0x2F || (op2 >= 0x51 && op2 <= 0x5F) || op2 == 0xC2 || op2 == 0xC6);
    };
    // Shifts by cl read ecx and cmpxchg8b reads and writes four registers,
    // none of them named in modrm.
    const auto touches = [&](const Instruction& i, int reg) {
        if (!(i.decoded.flags & F_MODRM) || i.Call() || (i.Op() == 0xFF && i.decoded.modrm_reg >= 2)) return true;
        if (i.Op() == 0x0F && i.decoded.opcode2 == 0xC7) return true;
        if (reg == 1 && (i.Op() == 0xD2 || i.Op() == 0xD3 ||
                         (i.Op() == 0x0F && (i.decoded.opcode2 == 0xA5 || i.decoded.opcode2 == 0xAD))))
            return true;
        if (xmm(i)) return i.Base() == reg || i.Index() == reg;
        const auto named = [reg](int r) { return r == reg || (reg < 4 && r == reg + 4); };
        return Writes(i, reg) || i.Base() == reg || i.Index() == reg || named(i.decoded.modrm_reg) ||
               (i.decoded.modrm_mod == 3 && named(i.decoded.modrm_rm));
    };
    std::vector<uint32_t> operands;
    for (size_t n = 0; n < code.size(); ++n) {
        const Instruction& load = code[n];
        if (load.Absolute() != sceneGraph) continue;
        const bool moffs = load.Op() == 0xA1;
        Require((moffs || load.Op() == 0x8B) && !load.decoded.p_66, "aim pick: a SceneGraph global access that is not a load");
        const int reg = moffs ? 0 : load.decoded.modrm_reg;
        size_t k = n + 1;
        while (k < code.size() && !touches(code[k], reg)) ++k;
        Require(k < code.size() && code[k].Load(reg, reg, static_cast<int32_t>(camera)),
                "aim pick: a loaded SceneGraph is used for more than its camera");
        Require(k < unbroken, "aim pick: a SceneGraph load outside the code that runs on from the entry");
        for (size_t m = n + 1; m <= k; ++m)
            Require(!targets.count(code[m].address), "aim pick: a branch lands between a SceneGraph load and its camera");
        operands.push_back(load.End() - 4);
    }
    return operands;
}

// The player's aim pick, the one function that names both auto-aim settings.
// Fallout3.exe 0x8CAAD0 casts along the scene camera's world rotation column 0
// (+0x68) out to fAutoAimMaxDistance, keeps the point and the reference hit,
// and picks the actor nearest the screen centre within
// fAutoAimScreenPercentage; the player's shots steer toward that point
// (0x8AFCB0, called from the projectile's initialisation). New Vegas Steam
// 0x964260, Game Pass 0x963700.
void DiscoverAimPick(Image& image, Bindings& bindings) {
    const std::set<uint32_t> distance = SettingReaders(image, "fAutoAimMaxDistance", bindings.layout.settingValue);
    const std::set<uint32_t> screen = SettingReaders(image, "fAutoAimScreenPercentage", bindings.layout.settingValue);
    std::vector<uint32_t> both;
    std::set_intersection(distance.begin(), distance.end(), screen.begin(), screen.end(), std::back_inserter(both));
    bindings.addr.aimPick = Unique(both, "aim pick reading both auto-aim settings");
    for (uint32_t operand : SceneCameraLoads(image, static_cast<uint32_t>(bindings.addr.aimPick),
                                             static_cast<uint32_t>(bindings.addr.sceneGraphBase), bindings.layout.sceneCamera))
        bindings.addr.aimPickSceneLoads.push_back(operand);
}

}  // namespace uht::gamebryo::discovery
