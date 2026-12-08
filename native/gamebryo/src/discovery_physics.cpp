// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery_steps.h"

namespace uht::gamebryo::discovery {

std::pair<uint32_t, uint32_t> ProcessQuery(Image& image, uint32_t target) {
    const auto& code = image.Function(target);
    if (code.size() > 24 || !image.Calls(target).empty()) return {};
    std::vector<uint32_t> members, slots;
    for (size_t n = 0; n < code.size(); ++n) {
        const auto& i = code[n];
        if (i.Op() == 0x8B && (i.Base() == 0 || i.Base() == 1) && i.Index() == -1 && i.decoded.modrm_reg == 1 && i.Disp() > 0)
            members.push_back(static_cast<uint32_t>(i.Disp()));
        if (i.Op() == 0x8B && (i.Base() == 0 || i.Base() == 2) && i.Index() == -1 && i.decoded.modrm_reg == 0 &&
            i.Disp() > 0 && i.Disp() % 4 == 0 && n + 1 < code.size() && code[n+1].Op() == 0xFF &&
            (code[n+1].decoded.modrm == 0xD0 || code[n+1].decoded.modrm == 0xE0))
            slots.push_back(static_cast<uint32_t>(i.Disp()) / 4);
        if (i.Op() == 0xFF && (i.decoded.modrm_reg == 2 || i.decoded.modrm_reg == 4) && i.decoded.modrm_mod != 3 &&
            (i.Base() == 0 || i.Base() == 2) && i.Index() == -1 && i.Disp() > 0 && i.Disp() % 4 == 0)
            slots.push_back(static_cast<uint32_t>(i.Disp()) / 4);
    }
    if (members.size() != 1 || slots.size() != 1) return {};
    return {members.front(), slots.front()};
}

uint32_t LayerTable(Image& image) {
    std::vector<uint32_t> layerTables;
    for (uint32_t text : image.Strings("UNIDENTIFIED")) for (uint32_t table : image.References(text)) {
        bool indexed = false;
        for (uint32_t reference : image.CodeReferences(table)) {
            // mov r,[index*4+table] (New Vegas) or push [index*4+table] (Fallout 3).
            if (reference < 3 || (image.Read<uint8_t>(reference - 3) != 0x8B && image.Read<uint8_t>(reference - 3) != 0xFF))
                continue;
            const auto i = image.Decode(reference - 3);
            if (i.Op() == 0xFF && i.decoded.modrm_reg != 6) continue;
            indexed |= i.Base() == -1 && i.Index() >= 0 && i.decoded.sib_scale == 2;
        }
        if (indexed) layerTables.push_back(table);
    }
    return Unique(layerTables, "collision filter named layer table");
}

uint32_t NamedLayer(Image& image, uint32_t table, const char* name) {
    const auto names = image.Strings(name);
    std::vector<uint32_t> layers;
    for (uint32_t n = 0; n < 128 && image.Data(table + n*4); ++n) {
        const uint32_t text = image.Read<uint32_t>(table + n*4);
        if (!text) break;
        Require(image.Data(text), "invalid collision layer name pointer");
        if (std::find(names.begin(), names.end(), text) != names.end()) layers.push_back(n);
    }
    return Unique(layers, std::string("collision layer ") + name);
}

void DiscoverCollisionFilter(Image& image, Bindings& bindings) {
    auto& l = bindings.layout;
    const auto methods = Methods(image, bindings.processVtable);
    const uint32_t los = Command(image, "GetLOS", true);
    // Fallout 3 inlines the whole chain into one ret 4 function the eval calls
    // on the player: mov ecx,[this+process]; call [vtable+S] (the controller
    // getter); mov ecx,[eax+phantom]; mov ecx,[ecx+object];
    // lea eax,[ecx+collidable]; ...; mov eax,[ecx+filter]. Its group mask is
    // applied inline in the eval: and eax,mask; or eax,LINEOFSIGHT.
    const auto& losCode = image.Function(los);
    std::vector<std::array<uint32_t, 6>> inlined;
    for (size_t n = 1; n < losCode.size(); ++n) if (losCode[n].Call()) {
        const Instruction* receiver = EcxSource(losCode, n);
        if (!receiver || receiver->Op() != 0x8B || receiver->Absolute() != bindings.addr.playerBase) continue;
        const uint32_t target = losCode[n].Target();
        if (!ReturnsPopping(image, target, 4) || !image.Calls(target).empty()) continue;
        const auto& c = image.Function(target);
        if (c.size() > 40) continue;
        std::vector<const Instruction*> steps;
        for (const auto& i : c) {
            const bool load = i.Op() == 0x8B && i.Index() == -1 && i.Base() >= 0 && i.Base() != 4 && i.Base() != 5;
            const bool vcall = i.Op() == 0xFF && i.decoded.modrm_reg == 2 && i.decoded.modrm_mod != 3 && i.Base() == 0;
            const bool lea = i.Op() == 0x8D && i.Base() == 1 && i.Index() == -1;
            if (load || vcall || lea) steps.push_back(&i);
        }
        // process, [vtable] load, slot, phantom, object, collidable, filter
        if (steps.size() < 7) continue;
        const auto& s = steps;
        if (!(s[0]->Op() == 0x8B && s[0]->decoded.modrm_reg == 1 && s[0]->Base() == 1 &&
              static_cast<uint32_t>(s[0]->Disp()) == l.playerProcess)) continue;
        if (!(s[1]->Op() == 0x8B && s[1]->decoded.modrm_reg == 0 && s[1]->Base() == 1 && s[1]->Disp() == 0)) continue;
        if (!(s[2]->Op() == 0xFF && s[2]->Disp() > 0 && s[2]->Disp() % 4 == 0)) continue;
        if (!(s[3]->Op() == 0x8B && s[3]->decoded.modrm_reg == 1 && s[3]->Base() == 0 && s[3]->Disp() > 0)) continue;
        if (!(s[4]->Op() == 0x8B && s[4]->decoded.modrm_reg == 1 && s[4]->Base() == 1 && s[4]->Disp() > 0)) continue;
        if (!(s[5]->Op() == 0x8D && s[5]->decoded.modrm_reg == 0 && s[5]->Disp() > 0)) continue;
        if (!(s[6]->Op() == 0x8B && s[6]->decoded.modrm_reg == 0 && s[6]->Base() == 1 && s[6]->Disp() > 0)) continue;
        // The filter is read off the collidable, so ecx must be rebuilt from
        // the lea's result between the two (and ecx,eax after its null test).
        const int collidableReg = s[5]->decoded.modrm_reg;
        bool rebased = false;
        for (const Instruction* k = s[5] + 1; k < s[6]; ++k)
            if (Writes(*k, 1) && (k->decoded.flags & F_MODRM) && k->decoded.modrm_mod == 3 &&
                (k->decoded.modrm_rm == collidableReg || k->decoded.modrm_reg == collidableReg))
                rebased = true;
        if (!rebased) continue;
        const uint32_t slot = static_cast<uint32_t>(s[2]->Disp()) / 4;
        if (slot >= methods.size()) continue;
        uint32_t controller = 0;
        try { controller = FieldGetter(image, methods[slot], false); } catch (const std::runtime_error&) { continue; }
        inlined.push_back({controller, static_cast<uint32_t>(s[3]->Disp()), static_cast<uint32_t>(s[4]->Disp()),
                           static_cast<uint32_t>(s[5]->Disp()), static_cast<uint32_t>(s[6]->Disp()), target});
    }
    // New Vegas: GetLOS calls a three-call filter function whose first call
    // is the player's process query for its controller.
    std::vector<std::array<uint32_t, 3>> candidates;
    for (uint32_t target : image.Calls(los)) {
        const auto calls = image.Calls(target);
        if (calls.size() != 3 || image.Function(target).size() > 40) continue;
        const auto query = ProcessQuery(image, calls[0]);
        if (query.first == l.playerProcess && query.second < methods.size())
            candidates.push_back({target, methods[query.second], calls[1]});
    }
    Require(inlined.empty() != candidates.empty(), "line-of-sight collision filter in exactly one shape");
    if (!inlined.empty()) {
        const auto chain = Unique(inlined, "inlined line-of-sight actor collision filter");
        l.processController = chain[0];
        l.controllerPhantom = chain[1];
        l.phantomObject = chain[2];
        Require(chain[3] < 0x1000 && chain[4] < 0x1000, "collision-filter containing bounds");
        l.objectFilter = chain[3] + chain[4];
        const uint32_t lineOfSight = NamedLayer(image, LayerTable(image), "LINEOFSIGHT");
        std::vector<uint32_t> masks;
        for (size_t n = 0; n + 1 < losCode.size(); ++n)
            if (losCode[n].Op() == 0x25 && losCode[n+1].Op() == 0x83 && losCode[n+1].decoded.modrm == 0xC8 &&
                losCode[n+1].decoded.imm.imm8 == lineOfSight)
                masks.push_back(losCode[n].decoded.imm.imm32);
        l.collisionGroupMask = Unique(masks, "inlined collision filter group mask");
        return;
    }
    const auto filter = Unique(candidates, "line-of-sight actor collision filter");
    l.processController = AddedReceiverMember(image, filter[1], 1);
    Require(FieldGetter(image, Unique(image.Calls(filter[1]), "process controller smart pointer"), false) == 0,
            "process controller pointer representation");
    l.controllerPhantom = AddedReceiverMember(image, filter[2], 1);
    const auto controllerCalls = image.Calls(filter[2]);
    Require(controllerCalls.size() == 4 && controllerCalls[0] == controllerCalls[1] &&
            FieldGetter(image, controllerCalls[0], false) == 0, "controller phantom smart-pointer contract");
    const auto phantomCalls = image.Calls(controllerCalls[2]);
    Require(phantomCalls.size() == 3, "phantom collision-filter query contract");
    const auto objectCalls = image.Calls(phantomCalls[0]);
    Require(objectCalls.size() == 4, "phantom collision-object query contract");
    l.phantomObject = FieldGetter(image, Unique(image.Calls(objectCalls[0]), "phantom native object getter"), false);
    const uint32_t collidable = AddedReceiverMember(image, objectCalls[2], 0);
    const uint32_t broadPhase = AddedReceiverMember(image, phantomCalls[1], 1);
    const uint32_t filterInfo = FieldGetter(image, Unique(image.Calls(phantomCalls[1]), "broad-phase filter-info getter"), false);
    Require(collidable < 0x1000 && broadPhase < 0x1000 && filterInfo < 0x1000, "collision-filter containing bounds");
    l.objectFilter = collidable + broadPhase + filterInfo;
    std::vector<std::pair<uint32_t,uint32_t>> groupBits;
    for (uint32_t target : image.Calls(Command(image, "GetLOS", true))) {
        const auto& code = image.Function(target);
        if (code.size() > 16) continue;
        for (size_t n = 0; n + 1 < code.size(); ++n)
            if (code[n].Op() == 0xC1 && code[n].decoded.modrm == 0xE8 && code[n+1].Op() == 0x25)
                groupBits.emplace_back(code[n].decoded.imm.imm8,code[n+1].decoded.imm.imm32);
    }
    const auto bits = Unique(groupBits, "collision filter group extraction");
    Require(bits.first < 32 && (static_cast<uint64_t>(bits.second) << bits.first) <= UINT32_MAX,
            "collision filter group bit width");
    l.collisionGroupMask = bits.second << bits.first;
}

Constructor ReadConstructor(Image& image, uint32_t target) {
    const auto& code = image.Function(target);
    Require(code.size() <= 60, "constructor exceeds contract bound");
    const int32_t spill = ReceiverSpill(code);
    Require(spill != 0, "constructor receiver not preserved");
    std::array<int64_t, 8> receivers;
    receivers.fill(-1);
    receivers[1] = 0;
    Constructor result;
    bool floatOne = false;
    for (const auto& i : code) {
        Require(i.Op() == 0x8B || i.Op() == 0x89 || i.Op() == 0x83 || i.Op() == 0x81 || i.Op() == 0xC7 ||
                i.Op() == 0xC6 || i.Op() == 0xD9 || i.Op() == 0xE8 || i.Op() == 0xC2 || i.Op() == 0xC3 ||
                (i.Op() >= 0x50 && i.Op() <= 0x5F) || i.Op() == 0x6A || i.Op() == 0x68 ||
                (i.Op() >= 0xB8 && i.Op() <= 0xBF), "unsupported constructor instruction");
        Require(!(i.Op() >= 0x70 && i.Op() <= 0x7F) && i.Op() != 0xE9 && i.Op() != 0xEB &&
                !(i.Op() == 0x0F && i.decoded.opcode2 >= 0x80 && i.decoded.opcode2 <= 0x8F), "conditional constructor contract");
        if (i.Call()) {
            result.calls.push_back({i.Target(), receivers[1] < 0 ? UINT32_MAX : static_cast<uint32_t>(receivers[1])});
            receivers[0] = receivers[1] = receivers[2] = -1;
        } else if (i.Op() == 0x8B) {
            const int destination = i.decoded.modrm_reg;
            if (i.decoded.modrm_mod == 3) receivers[destination] = receivers[i.decoded.modrm_rm];
            else receivers[destination] = i.Base() == 5 && i.Disp() == spill ? 0 : -1;
        } else if (i.Op() == 0x89 && i.decoded.modrm_mod == 3) {
            receivers[i.decoded.modrm_rm] = receivers[i.decoded.modrm_reg];
        } else if (i.Op() >= 0xB8 && i.Op() <= 0xBF) {
            receivers[i.Op()-0xB8] = -1;
        } else if ((i.Op() == 0x83 || i.Op() == 0x81) && i.decoded.modrm_mod == 3) {
            const int reg = i.decoded.modrm_rm;
            if (i.decoded.modrm_reg == 0 && receivers[reg] >= 0)
                receivers[reg] += i.Op() == 0x83 ? static_cast<int8_t>(i.decoded.imm.imm8) : static_cast<int32_t>(i.decoded.imm.imm32);
            else receivers[reg] = -1;
        } else if (i.Op() == 0xD9 && i.decoded.modrm == 0xE8) {
            floatOne = true;
        } else if (i.Base() >= 0 && receivers[i.Base()] >= 0 && i.Index() == -1) {
            const int64_t offset = receivers[i.Base()] + i.Disp();
            Require(offset >= 0 && offset < 4096, "constructor field outside containing bound");
            if (i.Op() == 0xC7 || i.Op() == 0xC6) {
                result.stores.push_back({static_cast<uint32_t>(offset), i.Op() == 0xC7 ? 4u : 1u,
                    i.Op() == 0xC7 ? i.decoded.imm.imm32 : i.decoded.imm.imm8});
            } else if (i.Op() == 0xD9 && i.decoded.modrm_reg == 3) {
                Require(floatOne, "unknown constructor floating default");
                result.stores.push_back({static_cast<uint32_t>(offset), 4, 0x3F800000});
                floatOne = false;
            } else if (i.Op() == 0x89 || i.Op() == 0x88) {
                Require(false, "unknown constructor member value");
            }
        }
    }
    return result;
}

uint32_t StoredDefault(const Constructor& constructor, uint32_t width, uint32_t value) {
    std::vector<uint32_t> fields;
    for (const auto& s : constructor.stores) if (s.width == width && s.value == value) fields.push_back(s.offset);
    return Unique(fields, "typed query default");
}

namespace {

// Fallout 3 builds GetLOS's ray query inline on the stack, with no
// constructors: the query is the ebp slot pushed for the world's cast
// (lea r,[ebp-Q]; push r; ...; mov ecx,[world]; call cast), and its fields are
// the eval's stores into that slot: 1.0f the fraction, the two -1 dwords the
// shape keys (the lower the hit's, the higher the root's), the filter the
// store of `or eax,layer`, start and end the two 16-byte groups of float
// stores, and its extent the last byte cleared. The world-to-physics scale
// is the float constant loaded into a register that scales the endpoints.
void DiscoverInlineRayQuery(Image& image, Bindings& bindings, const Code& los) {
    auto& l = bindings.layout;
    std::vector<int32_t> slots;
    for (size_t n = 1; n < los.size(); ++n) if (los[n].Call() && los[n].Target() == bindings.addr.castRay) {
        const Instruction* receiver = EcxSource(los, n);
        if (!receiver || receiver->Op() != 0x8B || receiver->Absolute() != bindings.addr.tesWorld) continue;
        for (size_t k = n; k-- > 0 && n - k <= 12;) {
            if (los[k].Call()) break;
            if (los[k].Op() < 0x50 || los[k].Op() > 0x57) continue;
            const int reg = los[k].Op() - 0x50;
            for (size_t m = k; m-- > 0 && k - m <= 12;) {
                const auto& i = los[m];
                if (Unconditional(i)) break;
                if (!Writes(i, reg)) continue;
                if (i.Op() == 0x8D && i.decoded.modrm_reg == reg && i.Base() == 5 && i.Index() == -1 && i.Disp() < 0)
                    slots.push_back(i.Disp());
                break;
            }
            break;
        }
    }
    const int32_t querySlot = Unique(slots, "line-of-sight stack query argument");
    Require(querySlot % 16 == 0, "ray query stack alignment");
    std::vector<uint32_t> fractions, keys, bytes, filters;
    std::set<uint32_t> floats;
    for (size_t n = 0; n < los.size(); ++n) {
        const auto& i = los[n];
        // [ebp-0x10, ebp) is the frame's exception registration (its state
        // dword at ebp-4 is set to -1), not the query.
        if (i.Base() != 5 || i.Index() != -1 || i.Disp() < querySlot || i.Disp() >= -0x10) continue;
        const uint32_t at = static_cast<uint32_t>(i.Disp() - querySlot);
        if (i.Op() == 0xC7 && i.decoded.imm.imm32 == 0x3F800000) fractions.push_back(at);
        if (i.Op() == 0xC7 && i.decoded.imm.imm32 == UINT32_MAX) keys.push_back(at);
        if (i.Op() == 0xC6 && i.decoded.imm.imm8 == 0) bytes.push_back(at);
        if (SseStore(i)) floats.insert(at);
        if (i.Op() == 0x89 && n > 0 && los[n-1].Op() == 0x83 && los[n-1].decoded.modrm_mod == 3 &&
            los[n-1].decoded.modrm_reg == 1 && los[n-1].decoded.modrm_rm == i.decoded.modrm_reg)
            filters.push_back(at);
    }
    l.rayFraction = Unique(fractions, "inline ray fraction default");
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    std::string found;
    for (uint32_t k : keys) found += " " + std::to_string(k);
    Require(keys.size() == 2, "inline ray shape key defaults: expected two, found" + found);
    l.rayShapeKey = keys[0];
    l.rayRootShapeKey = keys[1];
    l.rayFilter = Unique(filters, "inline ray collision filter store");
    Require(!bytes.empty(), "inline ray query extent");
    l.raySize = (*std::max_element(bytes.begin(), bytes.end()) + 16) & ~15u;
    Require(l.raySize <= static_cast<uint32_t>(-querySlot), "inline ray query outruns its stack slot");
    std::vector<uint32_t> vectors;
    for (uint32_t at : floats)
        if (at % 16 == 0 && floats.count(at + 4) && floats.count(at + 8) && floats.count(at + 12)) vectors.push_back(at);
    Require(vectors.size() == 2, "inline ray endpoints");
    l.rayStart = vectors[0];
    l.rayEnd = vectors[1];

    std::vector<uint32_t> scales;
    for (size_t n = 0; n < los.size(); ++n) {
        const auto& load = los[n];
        if (!(load.Op() == 0x0F && load.decoded.opcode2 == 0x10 && load.decoded.p_rep == 0xF3) || !load.Absolute() ||
            !image.Data(load.Absolute(), 4)) continue;
        const int reg = load.decoded.modrm_reg;
        for (size_t k = n + 1; k < los.size() && k <= n + 8; ++k) {
            const auto& i = los[k];
            if (i.Op() == 0x0F && i.decoded.opcode2 == 0x59 && i.decoded.p_rep == 0xF3 && i.decoded.modrm_mod == 3 &&
                i.decoded.modrm_rm == reg) {
                scales.push_back(load.Absolute());
                break;
            }
            if (i.Op() == 0x0F && (i.decoded.flags & F_MODRM) && i.decoded.modrm_reg == reg && !SseStore(i)) break;
        }
    }
    const uint32_t scale = Unique(scales, "inline world-position to physics-vector conversion");
    l.worldToHavok = image.Read<float>(scale);
    Require(l.worldToHavok > 0 && l.worldToHavok < 1, "invalid physics unit scale");
    for (const auto& range : std::array<std::pair<uint32_t,uint32_t>,6>{{
        {l.rayStart,16},{l.rayEnd,16},{l.rayFilter,4},{l.rayFraction,4},{l.rayShapeKey,4},{l.rayRootShapeKey,4}}})
        Require(range.first <= l.raySize && range.second <= l.raySize - range.first && range.first % 4 == 0,
                "ray field alignment or containing bounds");
    Require(l.raySize <= 512 && l.rayEnd >= l.rayStart + 16 && l.rayFilter >= l.rayEnd + 16 &&
            l.rayFraction >= l.rayFilter + 4 && l.rayShapeKey >= l.rayFraction + 4 && l.rayRootShapeKey >= l.rayShapeKey + 4,
            "ray field overlap");
}

}  // namespace

void DiscoverRayQuery(Image& image, Bindings& bindings) {
    auto& l = bindings.layout;
    const auto& los = image.Function(Command(image, "GetLOS", true));
    std::vector<int32_t> querySlots;
    for (size_t n = 3; n < los.size(); ++n) if (los[n].Call() && los[n-1].Absolute() == bindings.addr.tesWorld &&
        los[n-2].Op() >= 0x50 && los[n-2].Op() <= 0x57 && los[n-3].Op() == 0x8D && los[n-3].Base() == 5 &&
        los[n-3].decoded.modrm_reg == los[n-2].Op() - 0x50) querySlots.push_back(los[n-3].Disp());
    if (querySlots.empty()) {
        DiscoverInlineRayQuery(image, bindings, los);
        return;
    }
    const int32_t querySlot = Unique(querySlots, "line-of-sight stack query argument");
    std::vector<uint32_t> queryMethods;
    for (size_t n = 1; n < los.size(); ++n) if (los[n].Call() && los[n-1].Op() == 0x8D &&
        los[n-1].Base() == 5 && los[n-1].decoded.modrm_reg == 1 && los[n-1].Disp() == querySlot)
        queryMethods.push_back(los[n].Target());
    Require(querySlot < 0 && querySlot % 16 == 0, "ray query stack alignment");
    std::vector<uint32_t> constructors;
    for (uint32_t target : queryMethods) {
        const auto& code = image.Function(target);
        if (code.size() > 40 || image.Calls(target).size() != 4) continue;
        if (std::any_of(code.begin(), code.end(), [](const Instruction& i) { return i.Op() == 0xC6 && i.decoded.imm.imm8 == 0; }))
            constructors.push_back(target);
    }
    const auto ctor = ReadConstructor(image, Unique(constructors, "stack ray-query constructor"));
    Require(ctor.calls.size() == 4 && ctor.calls[0].offset == 0 && ctor.stores.size() == 4, "ray-query construction shape");
    const uint32_t lastByte = StoredDefault(ctor, 1, 0);
    l.raySize = (lastByte + 16) & ~15u;
    Require(l.raySize <= 512 && l.raySize <= static_cast<uint32_t>(-querySlot), "ray-query output buffer extent");
    const auto& defaultGetter = image.Function(ctor.calls[2].target);
    std::vector<uint32_t> defaultVectors;
    for (const auto& i : defaultGetter) if (i.Op() == 0xB8 && image.Data(i.decoded.imm.imm32, 16))
        defaultVectors.push_back(i.decoded.imm.imm32);
    Require(defaultGetter.size() <= 5, "query default-vector getter ABI");
    const uint32_t defaultVector = Unique(defaultVectors, "query default vector");
    for (uint32_t n = 0; n < 4; ++n) Require(image.Read<uint32_t>(defaultVector + n*4) == 0, "nonzero query vector default");
    const auto input = ReadConstructor(image, ctor.calls[0].target);
    Require(input.calls.size() == 3 && input.calls[0].target == input.calls[1].target && input.stores.size() == 1,
            "ray input float-vector constructor contract");
    l.rayStart = input.calls[0].offset;
    l.rayEnd = input.calls[1].offset;
    l.rayFilter = StoredDefault(input, 4, 0);
    const auto output = ReadConstructor(image, ctor.calls[1].target);
    Require(output.calls.size() == 1 && output.calls[0].offset == 0, "world ray output base contract");
    const auto shape = ReadConstructor(image, output.calls[0].target);
    Require(shape.calls.size() == 2 && shape.calls[0].offset == 0 && shape.calls[1].offset == 0, "shape ray output construction");
    const auto hit = ReadConstructor(image, shape.calls[0].target);
    Require(hit.calls.size() == 2 && hit.calls[0].target == input.calls[0].target && hit.calls[1].offset == 0,
            "ray hit normal and fraction construction");
    const auto fraction = ReadConstructor(image, hit.calls[1].target);
    Require(fraction.calls.empty() && fraction.stores.size() == 2, "ray fraction/key defaults");
    l.rayFraction = ctor.calls[1].offset + StoredDefault(fraction, 4, 0x3F800000);
    l.rayShapeKey = ctor.calls[1].offset + StoredDefault(fraction, 4, UINT32_MAX);
    const auto root = ReadConstructor(image, shape.calls[1].target);
    Require(root.calls.empty() && root.stores.size() == 2, "ray root-shape defaults");
    l.rayRootShapeKey = ctor.calls[1].offset + StoredDefault(root, 4, UINT32_MAX);
    for (const auto& range : std::array<std::pair<uint32_t,uint32_t>,6>{{
        {l.rayStart,16},{l.rayEnd,16},{l.rayFilter,4},{l.rayFraction,4},{l.rayShapeKey,4},{l.rayRootShapeKey,4}}}) {
        Require(range.first <= l.raySize && range.second <= l.raySize - range.first && range.first % 4 == 0,
                "ray field alignment or containing bounds");
    }
    Require(l.rayStart % 16 == 0 && l.rayEnd % 16 == 0 && l.rayEnd >= l.rayStart + 16 &&
            l.rayFilter >= l.rayEnd + 16 && l.rayFraction >= l.rayFilter + 4 &&
            l.rayShapeKey >= l.rayFraction + 4 && l.rayRootShapeKey >= l.rayShapeKey + 4, "ray field overlap");
    std::vector<uint32_t> conversions;
    for (uint32_t target : queryMethods) {
        const auto calls = image.Calls(target);
        if (calls.size() != 4 || image.Function(target).size() > 40) continue;
        const auto conversionCalls = image.Calls(calls[1]);
        if (conversionCalls.size() != 7 || conversionCalls[0] != conversionCalls[2] || conversionCalls[0] != conversionCalls[4] ||
            conversionCalls[1] != conversionCalls[3] || conversionCalls[1] != conversionCalls[5] || conversionCalls[1] != conversionCalls[6]) continue;
        const auto& scale = image.Function(conversionCalls[0]);
        if (scale.size() > 12) continue;
        for (const auto& i : scale) if (i.Op() == 0xD9 && i.decoded.modrm_reg == 0 && image.Data(i.Absolute()))
            conversions.push_back(i.Absolute());
    }
    const uint32_t scale = Unique(conversions, "world-position to physics-vector conversion");
    l.worldToHavok = image.Read<float>(scale);
    Require(l.worldToHavok > 0 && l.worldToHavok < 1, "invalid physics unit scale");
}

}  // namespace uht::gamebryo::discovery
