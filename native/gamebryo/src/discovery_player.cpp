// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery_steps.h"

namespace uht::gamebryo::discovery {

namespace {

uint32_t VectorCopyMember(Image& image, uint32_t target) {
    const auto& code = image.Function(target);
    if (code.size() > 24 || !ReceiverSpill(code)) return 0;
    std::set<int32_t> source, destination;
    std::vector<uint32_t> members;
    bool argument = false, cleanup = false;
    for (const auto& i : code) {
        argument |= i.Load(0, 5, 8);
        cleanup |= i.Op() == 0xC2 && i.decoded.imm.imm16 == 4;
        if (i.Op() == 0x83 && i.decoded.modrm == 0xC1) members.push_back(i.decoded.imm.imm8);
        if (i.Op() == 0x81 && i.decoded.modrm == 0xC1) members.push_back(i.decoded.imm.imm32);
        if (i.Op() == 0x8B && i.Base() == 0 && i.Index() == -1) source.insert(i.Disp());
        if (i.Op() == 0x89 && i.Base() == 1 && i.Index() == -1) destination.insert(i.Disp());
    }
    if (!argument || !cleanup || members.size() != 1 || source != std::set<int32_t>{0,4,8} || destination != source) return 0;
    return members.front();
}

// The bytes of `this` that `function` reads (cmp, test, mov, movzx or movsx of
// a byte), and those it reads through a byte getter called on `this`, in
// address order.
std::vector<uint32_t> ThisBytes(Image& image, uint32_t function) {
    std::vector<uint32_t> bytes;
    const Code& code = image.Function(function);
    const ThisTrack self = TrackThis(code);
    for (size_t n = 0; n < code.size(); ++n) {
        const auto& i = code[n];
        if (i.Call()) {
            if (!self.Reg(n, 1)) continue;
            try { bytes.push_back(FieldGetter(image, i.Target(), true)); } catch (const std::runtime_error&) {}
            continue;
        }
        const bool byteRead = (i.Op() == 0x80 && i.decoded.modrm_reg == 7) || i.Op() == 0x38 || i.Op() == 0x3A ||
            (i.Op() == 0xF6 && i.decoded.modrm_reg == 0) || i.Op() == 0x84 || i.Op() == 0x8A ||
            (i.Op() == 0x0F && (i.decoded.opcode2 == 0xB6 || i.decoded.opcode2 == 0xBE));
        if (byteRead && i.decoded.modrm_mod != 3 && self.Based(n, i) && i.Disp() > 0) bytes.push_back(static_cast<uint32_t>(i.Disp()));
    }
    return bytes;
}

// PlayerCharacter's methods in slots that differ from Actor's: its own
// overrides, Character's, and the slots past Actor's table.
std::vector<uint32_t> PlayerOverrides(Image& image, const Bindings& bindings) {
    const auto player = Methods(image, bindings.playerVtables.front());
    const auto actor = Methods(image, ClassVtable(image, "Actor"));
    std::vector<uint32_t> overrides;
    for (size_t slot = 0; slot < player.size(); ++slot)
        if (slot >= actor.size() || player[slot] != actor[slot]) overrides.push_back(player[slot]);
    return overrides;
}

}  // namespace

void DiscoverRig(Image& image, Bindings& bindings) {
    bindings.nodeVtables = DerivedVtables(image, "NiNode");
    const auto actorMethods = Methods(image, ClassVtable(image, "Actor"));
    // An Actor virtual copies the player's position into the first-person
    // root's local translate and then calls the first-person update on the
    // player: mov ecx,[player]; call T. New Vegas copies through a vector
    // member copy (call V; mov ecx,[player]; call T), Fallout 3 inline
    // (movq [ecx+M],xmm0; mov eax,[r+P+8]; mov [ecx+M+8],eax; mov ecx,[player]; call T).
    // The methods are decoded from the vtable, since some of Fallout 3's
    // start straight after a ret with no padding before them.
    std::vector<std::array<uint32_t, 3>> updates;
    const uint32_t player = static_cast<uint32_t>(bindings.addr.playerBase);
    for (uint32_t method : std::set<uint32_t>(actorMethods.begin(), actorMethods.end())) {
        const Code* code = nullptr;
        try { code = &image.Function(method); } catch (const std::runtime_error&) { continue; }
        const Code& c = *code;
        for (size_t n = 4; n < c.size(); ++n) {
            if (!c[n].Call() || c[n-1].Op() != 0x8B || c[n-1].decoded.modrm_reg != 1 || c[n-1].Absolute() != player) continue;
            if (c[n-2].Call() && c[n-3].Op() == 0x8B && c[n-3].Base() == 5 && c[n-4].Op() == 0x50 && n >= 5 && c[n-5].Call() &&
                image.Exec(c[n-2].Target())) {
                const uint32_t member = VectorCopyMember(image, c[n-2].Target());
                if (member) updates.push_back({c[n].Target(), member, c[n].End()});
            }
            const auto& pair = c[n-4];
            const auto& load = c[n-3];
            const auto& store = c[n-2];
            if (pair.Op() == 0x0F && pair.decoded.opcode2 == 0xD6 && pair.decoded.p_66 && pair.Base() == 1 &&
                pair.Index() == -1 && pair.Disp() > 0 && load.Op() == 0x8B && load.decoded.modrm_reg == 0 &&
                load.Base() >= 0 && load.Index() == -1 && store.Op() == 0x89 && store.decoded.modrm_reg == 0 &&
                store.Base() == 1 && store.Disp() == pair.Disp() + 8)
                updates.push_back({c[n].Target(), static_cast<uint32_t>(pair.Disp()), c[n].End()});
        }
    }
    const auto update = Unique(updates, "actor virtual update first-person translation boundary");
    bindings.addr.updateFirstPerson = update[0];
    bindings.layout.nodeLocalPosition = update[1];
    bindings.rigTranslationCaller = update[2];
    // The first-person root. New Vegas reaches it through a smart-pointer
    // getter on the spilled receiver (mov ecx,[ebp-s]; add ecx,root; call get;
    // mov ecx,eax; call). Fallout 3 holds a plain pointer and writes the
    // root's local rotation, which sits just before its translate:
    // mov ecx,[this+root]; then stores to [ecx+translate-0x24].
    const auto& code = image.Function(update[0]);
    std::vector<uint32_t> roots;
    if (const int32_t spill = ReceiverSpill(code)) {
        for (size_t n = 2; n + 2 < code.size(); ++n) if (code[n].Call() &&
            code[n-1].Op() == 0x81 && code[n-1].decoded.modrm == 0xC1 && code[n-2].Load(1, 5, spill) &&
            code[n+1].MovReg(1, 0) && code[n+2].Call() && FieldGetter(image, code[n].Target(), false) == 0)
            roots.push_back(code[n-1].decoded.imm.imm32);
    }
    const ThisTrack self = TrackThis(code);
    const int32_t rotation = static_cast<int32_t>(bindings.layout.nodeLocalPosition) - 0x24;
    for (size_t n = 0; n < code.size(); ++n) {
        const auto& i = code[n];
        if (!(i.Op() == 0x8B && i.decoded.modrm_reg == 1 && i.Base() != 1 && self.Based(n, i) && i.Disp() > 0)) continue;
        for (size_t k = n + 1; k < code.size() && k <= n + 8; ++k) {
            const auto& s = code[k];
            if (Writes(s, 1) || s.Call()) break;
            if (s.Base() == 1 && s.Index() == -1 && s.Disp() == rotation && s.decoded.modrm_mod != 3 &&
                (s.Op() == 0x89 || (s.Op() == 0x0F && (s.decoded.opcode2 == 0x11 || s.decoded.opcode2 == 0x29)))) {
                roots.push_back(static_cast<uint32_t>(i.Disp()));
                break;
            }
        }
    }
    bindings.layout.playerFirstPersonRoot = Unique(roots, "first-person scene node update receiver");
}

// Both games keep two bools side by side on the player. The first is the
// camera's point of view, the one IsPC1stPerson tests (Fallout 3 +0x5A8, New
// Vegas +0x64A). The next one says which body is shown: it is written only
// where the first-person root is culled or shown (Fallout 3 0x8C59C0 stores
// !shown inline beside setting the root's culled flag; New Vegas 0x951A10
// does the same through calls), and the fire path (Fallout 3 0x770B72, New
// Vegas's getter 0x524D10) and the override that picks the first-person
// animation data read it. The camera byte is also set to 1 for a moment while
// the player's 3D is rebuilt (Fallout 3 0x7DD634), which a read on the render
// thread can catch. The shown body is the byte that a PlayerCharacter
// override tests first, of the three after the camera's (the next one in both
// games): the override picking
// the animation data. Others test the two after it (Fallout 3 +0x5AA and
// +0x5AB, New Vegas +0x64C and +0x64D), but never first.
void DiscoverShownBody(Image& image, Bindings& bindings) {
    const uint32_t view = bindings.layout.playerThirdPerson;
    std::vector<uint32_t> bodies;
    for (uint32_t method : PlayerOverrides(image, bindings)) {
        std::vector<uint32_t> bytes;
        try { bytes = ThisBytes(image, method); } catch (const std::runtime_error&) { continue; }
        if (!bytes.empty() && bytes.front() > view && bytes.front() < view + 4) bodies.push_back(bytes.front());
    }
    bindings.layout.playerThirdPersonBody = Unique(bodies, "player override's shown-body byte beside the point-of-view byte");
}

std::pair<uint32_t, uint32_t> NodeChildren(Image& image, uint32_t nodeVtable, uint32_t parent) {
    // NiNode's children: a method of NiNode's loads the array off its own
    // object (mov a,[this+X]), reads its 16-bit count a little past it
    // (movzx w,word [this+W]), and takes an element (mov c,[a+i*4]) whose
    // parent it then reads or writes ([c+parent]). Fallout 3 and New Vegas
    // Steam: array +0xA0, count +0xA6.
    std::vector<std::pair<uint32_t, uint32_t>> children;
    const auto nodeMethods = Methods(image, nodeVtable);
    for (uint32_t method : std::set<uint32_t>(nodeMethods.begin(), nodeMethods.end())) {
        const Code* code = nullptr;
        try { code = &image.Function(method); } catch (const std::runtime_error&) { continue; }
        const ThisTrack self = TrackThis(*code);
        std::map<int, uint32_t> arrays;  // register -> the member it was loaded from
        std::set<uint32_t> parented, counts;
        for (size_t n = 0; n < code->size(); ++n) {
            const auto& i = (*code)[n];
            const bool memory = (i.decoded.flags & F_MODRM) && i.decoded.modrm_mod != 3;
            if (memory && i.Op() == 0x8B && i.Index() == -1 && i.Disp() > 0 && self.Based(n, i)) {
                arrays[i.decoded.modrm_reg] = static_cast<uint32_t>(i.Disp());
                continue;
            }
            if (memory && i.Op() == 0x0F && i.decoded.opcode2 == 0xB7 && i.Index() == -1 && i.Disp() > 0 && self.Based(n, i))
                counts.insert(static_cast<uint32_t>(i.Disp()));
            if (memory && i.Op() == 0x8B && i.Index() >= 0 && i.decoded.sib_scale == 2 && i.Disp() == 0 && arrays.count(i.Base())) {
                const int element = i.decoded.modrm_reg;
                for (size_t k = n + 1; k < code->size() && k <= n + 12; ++k) {
                    const auto& use = (*code)[k];
                    if ((use.decoded.flags & F_MODRM) && use.decoded.modrm_mod != 3 && use.Base() == element && use.Index() == -1 &&
                        static_cast<uint32_t>(use.Disp()) == parent) {
                        parented.insert(arrays[i.Base()]);
                        break;
                    }
                    if (Writes(use, element)) break;
                }
            }
            for (auto it = arrays.begin(); it != arrays.end();) it = Writes(i, it->first) ? arrays.erase(it) : std::next(it);
        }
        for (uint32_t array : parented)
            for (uint32_t count : counts)
                if (count > array && count - array <= 8) children.emplace_back(array, count);
    }
    return Unique(children, "NiNode's children array and count");
}

// The player's third-person 3D is what its Get3D override returns when the
// first-person root is not the answer. The override tests the point-of-view
// byte and reads the first-person root, and its other path loads a member of
// the player and takes the node at a small offset in it: Fallout 3 inline
// (mov eax,[esi+0x5C]; mov eax,[eax+0x14]), New Vegas in the TESObjectREFR
// Get3D it calls on the player (mov ecx,[eax+0x64]; add ecx,0x14; then the
// smart pointer's get).
void DiscoverThirdPersonRoot(Image& image, Bindings& bindings) {
    const uint32_t view = bindings.layout.playerThirdPerson;
    const uint32_t root = bindings.layout.playerFirstPersonRoot;
    std::vector<std::pair<uint32_t, uint32_t>> nodes;
    for (uint32_t method : PlayerOverrides(image, bindings)) {
        const Code* code = nullptr;
        try {
            const auto bytes = ThisBytes(image, method);
            if (std::find(bytes.begin(), bytes.end(), view) == bytes.end()) continue;
            code = &image.Function(method);
        } catch (const std::runtime_error&) { continue; }
        const ThisTrack self = TrackThis(*code);
        bool readsRoot = false;
        std::vector<uint32_t> scanned{method};
        for (size_t n = 0; n < code->size(); ++n) {
            const auto& i = (*code)[n];
            if (i.Op() == 0x8B && i.decoded.modrm_mod != 3 && self.Based(n, i) && static_cast<uint32_t>(i.Disp()) == root) readsRoot = true;
            if ((i.Op() == 0x81 || i.Op() == 0x83) && i.decoded.modrm_mod == 3 && i.decoded.modrm_reg == 0 &&
                self.Reg(n, i.decoded.modrm_rm) &&
                (i.Op() == 0x81 ? i.decoded.imm.imm32 : static_cast<uint32_t>(static_cast<int8_t>(i.decoded.imm.imm8))) == root)
                readsRoot = true;
            if (i.Call() && self.Reg(n, 1)) scanned.push_back(i.Target());
        }
        // Get3D is a getter: no arguments and a few instructions. Larger
        // overrides (Fallout 3 slots 27 and 33) also test the view and read
        // the root on their way to other work.
        const bool getter = code->size() <= 40 && std::all_of(code->begin(), code->end(), [](const Instruction& i) { return i.Op() != 0xC2; });
        if (!readsRoot || !getter) continue;
        for (uint32_t function : scanned) {
            const Code* body = nullptr;
            try { body = &image.Function(function); } catch (const std::runtime_error&) { continue; }
            const ThisTrack track = TrackThis(*body);
            for (size_t n = 0; n < body->size(); ++n) {
                const auto& load = (*body)[n];
                const auto member = static_cast<uint32_t>(load.Disp());
                if (!(load.Op() == 0x8B && load.decoded.modrm_mod != 3 && track.Based(n, load) && load.Disp() > 0 && member != root))
                    continue;
                const int held = load.decoded.modrm_reg;
                for (size_t k = n + 1; k < body->size() && k <= n + 3; ++k) {
                    const auto& use = (*body)[k];
                    // The node is the answer: Fallout 3 loads it into eax, New
                    // Vegas hands its address to the smart pointer's get in
                    // ecx. A load at offset 0 would be a vtable.
                    uint32_t offset = UINT32_MAX;
                    if (use.Op() == 0x8B && use.decoded.modrm_mod != 3 && use.decoded.modrm_reg == 0 && use.Base() == held &&
                        use.Index() == -1 && use.Disp() > 0)
                        offset = static_cast<uint32_t>(use.Disp());
                    if (use.Op() == 0x83 && use.decoded.modrm_mod == 3 && use.decoded.modrm_reg == 0 && use.decoded.modrm_rm == held &&
                        held == 1 && static_cast<int8_t>(use.decoded.imm.imm8) > 0 && k + 1 < body->size() && (*body)[k + 1].Call()) {
                        try {
                            if (FieldGetter(image, (*body)[k + 1].Target(), false) == 0) offset = use.decoded.imm.imm8;
                        } catch (const std::runtime_error&) {}
                    }
                    if (offset < 0x40) {
                        nodes.emplace_back(member, offset);
                        break;
                    }
                    if (Writes(use, held) || use.Call() || Unconditional(use)) break;
                }
            }
        }
    }
    const auto node = Unique(nodes, "player Get3D override's third-person node member");
    bindings.layout.playerRenderState = node.first;
    bindings.layout.renderStateNode = node.second;

    const auto childArray = NodeChildren(image, ClassVtable(image, "NiNode"), bindings.layout.nodeParent);
    bindings.layout.nodeChildren = childArray.first;
    bindings.layout.nodeChildCount = childArray.second;
    bindings.layout.objectName = ObjectName(image);
}

void DiscoverGameplay(Image& image, Bindings& bindings) {
    auto& l = bindings.layout;
    // GetInSameCell reads both references' parent cell. New Vegas calls one
    // getter twice; Fallout 3 inlined it, loading the same member of each
    // reference into the two registers it then compares.
    const uint32_t sameCell = Command(image, "GetInSameCell", true);
    const auto cellCalls = image.Calls(sameCell);
    std::vector<uint32_t> cellGetters;
    for (uint32_t target : cellCalls)
        if (std::count(cellCalls.begin(), cellCalls.end(), target) == 2 && image.Function(target).size() < 15)
            cellGetters.push_back(target);
    std::vector<uint32_t> inlinedCells;
    const auto& cellCode = image.Function(sameCell);
    for (size_t n = 0; n < cellCode.size(); ++n) {
        const auto& c = cellCode[n];
        if (!((c.Op() == 0x39 || c.Op() == 0x3B) && c.decoded.modrm_mod == 3 && c.decoded.modrm_reg != c.decoded.modrm_rm))
            continue;
        std::map<int, std::set<int32_t>> loaded;
        for (size_t k = n; k-- > 0 && n - k <= 12;) {
            const auto& i = cellCode[k];
            if (i.Call()) break;
            if (i.Op() == 0x8B && i.Base() >= 0 && i.Base() != 4 && i.Base() != 5 && i.Index() == -1 &&
                i.Disp() > 0 && i.Disp() < 0x1000)
                loaded[i.decoded.modrm_reg].insert(i.Disp());
        }
        for (int32_t offset : loaded[c.decoded.modrm_reg])
            if (loaded[c.decoded.modrm_rm].count(offset)) inlinedCells.push_back(static_cast<uint32_t>(offset));
    }
    Require(cellGetters.empty() != inlinedCells.empty(), "same-cell reference field in exactly one shape");
    l.playerCell = !cellGetters.empty() ?
        FieldGetter(image, Unique(cellGetters, "same-cell reference getter"), false) :
        Unique(inlinedCells, "inlined same-cell reference field, compared");
    // Whether the player is aiming: a byte getter on HighProcess the player's
    // process answers. New Vegas's HUD asks it before it hides the crosshair
    // for iron sights, in the function that reads both crosshair settings.
    // Fallout 3 has no iron-sights setting; its first-person update asks the
    // same question, the one call there to a process query whose slot is a
    // byte getter.
    bindings.processVtable = ClassVtable(image, "HighProcess");
    const auto processMethods = Methods(image, bindings.processVtable);
    std::vector<std::pair<uint32_t, uint32_t>> ads;
    const bool ironSights = !image.Strings("bTrueIronSights:GamePlay").empty();
    if (ironSights) {
        const uint32_t crosshairSetting = Setting(image, "bDisableDynamicCrosshair:GamePlay");
        const uint32_t ironSetting = Setting(image, "bTrueIronSights:GamePlay");
        for (uint32_t reference : image.CodeReferences(crosshairSetting)) {
            if (image.Read<uint8_t>(reference - 1) != 0xB9) continue;
            for (uint32_t entry : image.Enclosing(reference - 1, 0x1000)) {
                const auto& code = image.Function(entry);
                if (!std::any_of(code.begin(), code.end(), [ironSetting](const Instruction& i) {
                    return i.Op() == 0xB9 && i.decoded.imm.imm32 == ironSetting;
                })) continue;
                for (size_t n = 1; n < code.size(); ++n) if (code[n].Call() && code[n-1].Op() == 0x8B &&
                    code[n-1].decoded.modrm_reg == 1 && code[n-1].Absolute() == bindings.addr.playerBase) {
                    const auto query = ProcessQuery(image, code[n].Target());
                    if (!query.first || query.second >= processMethods.size()) continue;
                    ads.emplace_back(query.first, FieldGetter(image, processMethods[query.second], true));
                }
            }
        }
    } else {
        const auto firstPersonCalls = image.Calls(static_cast<uint32_t>(bindings.addr.updateFirstPerson));
        for (uint32_t target : std::set<uint32_t>(firstPersonCalls.begin(), firstPersonCalls.end())) {
            const auto query = ProcessQuery(image, target);
            if (!query.first || query.second >= processMethods.size()) continue;
            // Other queries' slots return words or pointers; only a slot that
            // reads one byte off its receiver is asked, and it must then hold
            // the getter's whole shape.
            const auto& method = image.Function(processMethods[query.second]);
            const auto byteLoads = std::count_if(method.begin(), method.end(), [](const Instruction& i) {
                return i.Op() == 0x8A && i.decoded.modrm_reg == 0 && i.Base() >= 0 && i.Index() == -1 && i.Disp() >= 0;
            });
            const bool calls = std::any_of(method.begin(), method.end(), [](const Instruction& i) { return i.Call(); });
            if (byteLoads != 1 || calls || method.size() > 40) continue;
            ads.emplace_back(query.first, FieldGetter(image, processMethods[query.second], true));
        }
    }
    const auto aiming = Unique(ads, ironSights ? "named iron-sights HUD process query" :
                                                "first-person update's aiming process query");
    l.playerProcess = aiming.first;
    l.processAds = aiming.second;

    const uint32_t layerTable = LayerTable(image);

    l.layerCamera = NamedLayer(image, layerTable, "CAMERAPICK");
    l.layerAim = NamedLayer(image, layerTable, "PROJECTILE");
}

}  // namespace uht::gamebryo::discovery
