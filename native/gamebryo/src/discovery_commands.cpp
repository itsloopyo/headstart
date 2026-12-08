// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <tuple>

#include "discovery_steps.h"

namespace uht::gamebryo::discovery {

void DiscoverCommands(Image& image, Bindings& bindings, const Request& request) {
    auto& profile = bindings.addr;
    auto& layout = bindings.layout;
    // The player is the one global IsPC1stPerson's test loads (New Vegas into
    // ecx for its POV getter, Fallout 3 into eax for the inlined byte test).
    const uint32_t firstPerson = Command(image, "IsPC1stPerson", true);
    profile.playerBase = GlobalLoad(image, firstPerson, -1);
    profile.gameMain = GlobalLoad(image, Command(image, "QuitGame"), -1);
    // Inlined (Fallout 3): cmp byte [player+offset],0 straight after the
    // player's load. Otherwise (New Vegas) the POV getter called on it.
    const auto& code = image.Function(firstPerson);
    std::vector<uint32_t> fields;
    for (size_t n = 1; n < code.size(); ++n) {
        const auto& load = code[n-1];
        const auto& test = code[n];
        if (load.Op() == 0x8B || load.Op() == 0xA1) {
            const int reg = load.Op() == 0xA1 ? 0 : load.decoded.modrm_reg;
            if (load.Absolute() == profile.playerBase && test.Op() == 0x80 && test.decoded.modrm_reg == 7 &&
                test.Base() == reg && test.Index() == -1 && test.Disp() > 0 && test.decoded.imm.imm8 == 0)
                fields.push_back(static_cast<uint32_t>(test.Disp()));
        }
    }
    Require(image.Calls(firstPerson).empty() != fields.empty(), "POV query in exactly one shape");
    if (fields.empty()) {
        Require(GlobalLoad(image, firstPerson, 1) == profile.playerBase, "POV command player ownership mismatch");
        // New Vegas's GetPlayerName reads the same player. (Fallout 3's opens
        // the name-entry menu instead; there the combat, line-of-sight and
        // collision recipes each need a call on this global to match.)
        Require(GlobalLoad(image, Command(image, "GetPlayerName"), 0) == profile.playerBase,
                "player name command reads another global than the POV command's player");
        layout.playerThirdPerson = FieldGetter(image, Unique(image.Calls(firstPerson), "POV query"), true);
    } else {
        layout.playerThirdPerson = Unique(fields, "inlined POV byte test");
    }
    const auto& combat = image.Function(Command(image, "IsInCombat", true));
    std::vector<uint32_t> combatGetters;
    for (size_t i = 1; i < combat.size(); ++i) if (combat[i].Call()) {
        const Instruction* receiver = EcxSource(combat, i);
        if (receiver && receiver->Op() == 0x8B && receiver->Absolute() == profile.playerBase)
            combatGetters.push_back(combat[i].Target());
    }
    layout.playerCombat = FieldGetter(image, Unique(combatGetters, "player combat query"), true);

    // SceneGraph::SetCameraFOV, called on the scene graph: New Vegas fetches
    // the receiver through a smart-pointer getter (call; mov ecx,eax; call),
    // Fallout 3 loads the pointer straight from the global. Both shapes are
    // looked for and only one call may match either.
    const auto& fov = image.Function(Command(image, "SetCameraFOV"));
    std::vector<std::pair<uint32_t, uint32_t>> setters;  // scene graph global, setter
    for (size_t i = 2; i < fov.size(); ++i)
        if (fov[i].Call() && fov[i-1].MovReg(1, 0) && fov[i-2].Call()) {
            const uint32_t getter = fov[i-2].Target();
            std::vector<uint32_t> sceneGlobals;
            for (const auto& g : image.Function(getter))
                if (g.Op() == 0xB9 && image.Data(g.decoded.imm.imm32)) sceneGlobals.push_back(g.decoded.imm.imm32);
            const auto inner = image.Calls(getter);
            if (sceneGlobals.size() != 1 || inner.size() != 1 || FieldGetter(image, inner.front(), false) != 0) continue;
            setters.emplace_back(sceneGlobals.front(), fov[i].Target());
        }
    for (size_t i = 1; i < fov.size(); ++i) if (fov[i].Call()) {
        const Instruction* receiver = EcxSource(fov, i);
        if (receiver && receiver->Op() == 0x8B && image.Data(receiver->Absolute()) &&
            ReturnsPopping(image, fov[i].Target(), 16))
            setters.emplace_back(receiver->Absolute(), fov[i].Target());
    }
    const auto fovPair = Unique(setters, "FOV command scene receiver");
    profile.sceneGraphBase = fovPair.first;
    profile.setCameraFov = fovPair.second;

    bindings.layout.settingValue = SettingValue(image);
    if (!request.fovSetting.empty()) profile.fovSetting = Setting(image, request.fovSetting.c_str()) + bindings.layout.settingValue;

    // The world's ray cast. New Vegas calls it through a wrapper that pushes
    // its bool as true (thiscall world, ray, bool; ret 8); Fallout 3 inlined
    // the wrapper and folded the bool away (thiscall world, ray; ret 4), its
    // body a short check that tail-jumps into the cast.
    const auto& los = image.Function(Command(image, "GetLOS", true));
    struct Trace { uint32_t world, cast; bool flag; };
    std::vector<Trace> traces;
    for (size_t i = 2; i < los.size(); ++i) if (los[i].Call() && los[i-1].Op() == 0x8B &&
        los[i-1].decoded.modrm_reg == 1 && image.Data(los[i-1].Absolute()) && los[i-2].Op() >= 0x50 && los[i-2].Op() <= 0x57) {
        const auto& wrapper = image.Function(los[i].Target());
        const auto inner = image.Calls(los[i].Target());
        if (wrapper.size() < 18 && inner.size() == 1 && ReturnsPopping(image, inner.front(), 8))
            traces.push_back({los[i-1].Absolute(), inner.front(), true});
    }
    for (size_t i = 1; i < los.size(); ++i) if (los[i].Call()) {
        const Instruction* receiver = EcxSource(los, i);
        if (!receiver || receiver->Op() != 0x8B || !image.Data(receiver->Absolute()) ||
            receiver->Absolute() == profile.playerBase) continue;
        const uint32_t target = los[i].Target();
        const auto& body = image.Function(target);
        if (body.size() > 24 || !ReturnsPopping(image, target, 4)) continue;
        const bool tail = std::any_of(body.begin(), body.end(), [&](const Instruction& j) {
            return j.Op() == 0xE9 && std::none_of(body.begin(), body.end(), [&](const Instruction& k) {
                return k.address == j.Target(); });
        });
        if (tail) traces.push_back({receiver->Absolute(), target, false});
    }
    std::sort(traces.begin(), traces.end(), [](const Trace& a, const Trace& b) {
        return std::tie(a.world, a.cast, a.flag) < std::tie(b.world, b.cast, b.flag); });
    traces.erase(std::unique(traces.begin(), traces.end(), [](const Trace& a, const Trace& b) {
        return a.world == b.world && a.cast == b.cast && a.flag == b.flag; }), traces.end());
    Require(traces.size() == 1, "GetLOS world trace receiver: expected one candidate, found " + std::to_string(traces.size()));
    profile.tesWorld = traces.front().world;
    profile.castRay = traces.front().cast;
    profile.castRayTakesFlag = traces.front().flag;
}

void ValidateCallContracts(Image& image, Bindings& bindings) {
    const auto& p = bindings.addr;
    for (const auto& contract : std::array<std::pair<uint32_t,uint32_t>,8>{{
        {static_cast<uint32_t>(p.calcCullingPlanes),8}, {static_cast<uint32_t>(p.tileSetFloatValue),12},
        {static_cast<uint32_t>(p.castRay),p.castRayTakesFlag ? 8u : 4u}, {static_cast<uint32_t>(p.setupSkyGeometry),4},
        {static_cast<uint32_t>(p.setCameraFov),16}, {static_cast<uint32_t>(p.updateCameraProjection),0},
        {static_cast<uint32_t>(p.updateFirstPerson),0}, {static_cast<uint32_t>(p.aimPick),0}}}) {
        bool found = false;
        for (const auto& i : image.Function(contract.first)) if (i.Ret()) {
            found = true;
            Require((i.Op() == 0xC2 ? i.decoded.imm.imm16 : 0u) == contract.second,
                    "native function argument cleanup mismatch");
        }
        Require(found, "native function return ABI not established");
    }
}

}  // namespace uht::gamebryo::discovery
