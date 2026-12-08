// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <set>

#include "discover_match.h"

namespace uht::obscure::found {

using namespace code;
using namespace match;

Body FindBody(const Code& code) {
    Body b;
    // CPlayerHuman::SetDirection keeps the facing level: it stores the
    // direction's three floats, zeroes the third, normalises, then moves the
    // skeleton to the position plus the facing.
    {
        const auto entries = code.Entries(Vtable(code, "CPlayerHuman"));
        std::vector<std::uintptr_t> found;
        for (std::size_t e = 0; e < entries.size(); ++e) {
            const auto f = code.Body(entries[e], 120);
            std::vector<std::uintptr_t> stores;
            std::size_t i = 0;
            for (; i < f.size() && stores.size() < 4; ++i)
                if (Fstp(f[i]) && On(f[i], kEsi)) stores.push_back(Disp(f[i]));
            if (stores.size() != 4 || stores[1] != stores[0] + 4 || stores[2] != stores[0] + 8 || stores[3] != stores[2]) continue;
            const std::uintptr_t facing = stores[0];
            std::uintptr_t position = 0, skeleton = 0;
            for (; i + 2 < f.size(); ++i) {
                if (!Fld(f[i]) || !On(f[i], kEsi)) continue;
                const Insn& mid = f[i + 1];
                const Insn& add = Fadd(f[i + 1]) ? f[i + 1] : f[i + 2];
                if (!Fadd(add) || !At(add, kEsi, facing)) continue;
                position = Disp(f[i]);
                if (Load(mid) == kEcx && On(mid, kEsi)) skeleton = Disp(mid);
                break;
            }
            if (!position || !skeleton) continue;
            found.push_back(e);
            b.facing = facing;
            b.position = position;
            b.characterSkeleton = skeleton;
            b.setDirection = e * 4;
        }
        if (found.size() != 1) Fail(std::to_string(found.size()) + " CPlayerHuman members that set a level facing");
    }

    // The skeleton's bones: its lookups by name walk the bone array with the
    // bone size as the stride, reading each bone's name; its parent walk reads
    // a bone's parent index and, when it has one, that bone's matrix; its bone
    // update multiplies the inverse bind by the matrix into the skin matrix,
    // then reads the matrix's origin row (its fourth).
    std::vector<std::uintptr_t> bones, names, sizes, counts, parents, matrices, skins, origins, inverse;
    code.Sweep(24, [&](const std::vector<Insn>& w) {
        const std::size_t n = w.size();
        const Insn& last = w[n - 1];
        // add rS, size; cmp r, [esi + count]; jb  (by name)
        if (n >= 3 && Jcc(last) && (last.opcode == 0x72 || (last.map == 1 && last.opcode2 == 0x82)) && w[n - 2].opcode == 0x3B && On(w[n - 2], kEsi) &&
            w[n - 3].opcode == 0x81 && w[n - 3].reg == 0 && w[n - 3].mod == 3) {
            const int stride = w[n - 3].rm;
            for (std::size_t i = 0; i + 1 < n - 3; ++i) {
                const Insn& arr = w[i];
                const Insn& name = w[i + 1];
                const bool through = name.scale == 1 && ((name.base == arr.reg && name.index == stride) || (name.index == arr.reg && name.base == stride));
                if (Load(arr) >= 0 && On(arr, kEsi) && Load(name) >= 0 && name.HasMemory() && through && i + 2 < n && PushReg(w[i + 2], name.reg)) {
                    bones.push_back(Disp(arr));
                    names.push_back(Disp(name));
                    sizes.push_back(Imm32(w[n - 3]));
                    counts.push_back(Disp(w[n - 2]));
                }
            }
        }
        // mov rP, [r + parent]; test rP, rP; js; mov rB, [r2 + bones]; imul rP, rP, size; lea r, [rP + rB + matrix]
        if (n >= 6 && last.opcode == 0x8D && last.HasMemory() && last.index >= 0 && w[n - 2].opcode == 0x69 && w[n - 3].opcode == 0x8B &&
            (w[n - 4].opcode == 0x78 || (w[n - 4].map == 1 && w[n - 4].opcode2 == 0x88)) && w[n - 5].opcode == 0x85 && Load(w[n - 6]) >= 0 && w[n - 6].HasMemory()) {
            const int p = w[n - 6].reg;
            if (w[n - 2].reg == p && w[n - 2].rm == p) {
                parents.push_back(Disp(w[n - 6]));
                matrices.push_back(Disp(last));
                sizes.push_back(Imm32(w[n - 2]));
                bones.push_back(Disp(w[n - 3]));
            }
        }
        // lea r, [rB + matrix]; push r; lea r, [rB + inverse]; push r; lea ecx, [rB + skin]; call; fld [rB + origin]
        if (n >= 7 && Fld(last) && Call(w[n - 2]) && w[n - 3].opcode == 0x8D && w[n - 3].reg == kEcx && w[n - 4].opcode >= 0x50 &&
            w[n - 4].opcode <= 0x57 && w[n - 5].opcode == 0x8D && w[n - 6].opcode >= 0x50 && w[n - 6].opcode <= 0x57 && w[n - 7].opcode == 0x8D) {
            const int r = w[n - 3].base;
            if (r >= 0 && On(w[n - 3], r) && On(w[n - 5], r) && On(w[n - 7], r) && On(last, r) &&
                Disp(last) == Disp(w[n - 7]) + 12 * sizeof(float)) {
                matrices.push_back(Disp(w[n - 7]));
                inverse.push_back(Disp(w[n - 5]));
                skins.push_back(Disp(w[n - 3]));
                origins.push_back(Disp(last));
            }
        }
    });
    if (names.empty()) Fail("no walk of a skeleton's bones by name");
    if (parents.empty()) Fail("no walk up a bone's parent");
    if (skins.empty()) Fail("no bone update into a skin matrix");
    b.bones = Agreed(bones, "the skeleton's bone array");
    b.boneSize = Agreed(sizes, "the bone size");
    b.boneName = Agreed(names, "the bone name");
    b.boneCount = Agreed(counts, "the skeleton's bone count");
    b.boneParent = Agreed(parents, "the bone parent");
    b.boneMatrix = Agreed(matrices, "the bone matrix");
    b.boneSkin = Agreed(skins, "the bone skin matrix");
    b.boneOrigin = Agreed(origins, "the bone matrix's origin");

    // CZoeSkeleton's world update composes its world matrix, then clears its dirty flag.
    {
        std::vector<std::uintptr_t> worlds;
        for (const std::uintptr_t f : Distinct(code.Entries(Vtable(code, "CZoeSkeleton")))) {
            const auto body = code.Body(f, 40);
            for (std::size_t i = 0; i + 2 < body.size(); ++i)
                if (body[i].opcode == 0x8D && body[i].reg == kEcx && On(body[i], kEsi) && Call(body[i + 1]) && StoreImm(body[i + 2]) &&
                    On(body[i + 2], kEsi) && Imm32(body[i + 2]) == 0 && i >= 8)
                    worlds.push_back(Disp(body[i]));
        }
        b.skeletonWorld = Agreed(worlds, "the skeleton's world matrix");
    }

    // The DX9 skin mesh's own Skin reads each bone's skin matrix through its
    // skeleton; its deleting destructor calls the destructor.
    {
        const auto dx9 = code.Entries(Vtable(code, "CZoeGeometrySkinMeshDX9"));
        const auto base = code.Entries(Vtable(code, "CZoeGeometrySkinMesh"));
        std::vector<std::uintptr_t> skin, skeleton, destroy;
        for (std::size_t e = 0; e < dx9.size(); ++e) {
            const auto f = code.Body(dx9[e], 1200);
            for (std::size_t i = 0; i + 1 < f.size(); ++i)
                if (Call(f[i]) && f[i + 1].opcode == 0xF6 && At(f[i + 1], kEsp, 8) && f[i + 1].imm_raw == 1) destroy.push_back(f[i].target);
            if (e < base.size() && dx9[e] == base[e]) continue;
            for (std::size_t i = 1; i + 3 < f.size(); ++i) {
                if (f[i].opcode != 0x69 || Imm32(f[i]) != b.boneSize) continue;
                const Insn& mesh = f[i - 1];
                const Insn& arr = f[i + 1];
                if (Load(mesh) >= 0 && mesh.HasMemory() && mesh.index < 0 && Load(arr) >= 0 && At(arr, mesh.reg, b.bones)) {
                    bool readsSkin = false;
                    for (std::size_t j = i + 2; j < f.size() && j <= i + 4; ++j)
                        if (Fld(f[j]) && Disp(f[j]) == b.boneSkin) readsSkin = true;
                    if (readsSkin) {
                        skin.push_back(dx9[e]);
                        skeleton.push_back(Disp(mesh));
                    }
                }
            }
        }
        b.skin = Agreed(skin, "the DX9 skin mesh's Skin");
        b.meshSkeleton = Agreed(skeleton, "the skin mesh's skeleton");
        b.meshDestroy = Agreed(destroy, "the DX9 skin mesh's destructor");
    }
    return b;
}

Items FindItems(const Code& code) {
    Items it;
    for (const char* name : {"CItGun", "CItGunType2", "CItGunType3", "CItGunLaser", "CItFriedmanGun"}) it.guns.push_back(Vtable(code, name));
    for (const char* name : {"CItFlashLight", "CItFlashLightType2", "CItFlashLightType3"}) it.flashlights.push_back(Vtable(code, name));
    const auto weapon = code.Entries(Vtable(code, "CItWeapon"));
    std::size_t slots = weapon.size();
    for (const std::uintptr_t g : it.guns) slots = (std::min)(slots, code.Entries(g).size());
    // Slots every gun shares and overrides from CItWeapon.
    std::set<std::uintptr_t> gunOwn;
    for (std::size_t i = 0; i < slots; ++i) {
        const std::uintptr_t f = U32(it.guns[0] + 4 * i);
        bool shared = true;
        for (const std::uintptr_t g : it.guns) shared = shared && U32(g + 4 * i) == f;
        if (shared && f != weapon[i]) gunOwn.insert(4 * i);
    }
    // The fire: a gun's own member that asks its own vtable for the muzzle (a
    // slot it keeps from CItWeapon), then for the direction (a slot of its own).
    std::vector<std::uintptr_t> fires;
    for (const std::uintptr_t slot : gunOwn) {
        const auto f = code.Body(U32(it.guns[0] + slot), 3000);
        std::vector<std::uintptr_t> asked;
        for (std::size_t i = 1; i < f.size() && asked.size() < 2; ++i)
            if (Load(f[i]) >= 0 && f[i].HasMemory() && f[i].index < 0 && Load(f[i - 1]) == f[i].base && At(f[i - 1], kEsi, 0))
                asked.push_back(Disp(f[i]));
        if (asked.size() != 2 || gunOwn.count(asked[0]) || !gunOwn.count(asked[1])) continue;
        if (asked[0] / 4 >= slots) continue;
        fires.push_back(slot);
        it.muzzle = asked[0];
        it.direction = asked[1];
    }
    it.fire = Agreed(fires, "the guns' fire slot");
    for (const std::uintptr_t g : it.flashlights)
        if (U32(g + it.direction) != weapon[it.direction / 4])
            Fail("the flashlight vtable " + Hex(g) + " does not keep CItWeapon's direction");

    // The fire shoots at the holder's locked monster, else its locked object:
    // cmp [rH + monster], r; je; mov rH, [rH + monster] ... cmp [rH + object], r; je; mov rH, [rH + object].
    const auto f = code.Body(U32(it.guns[0] + it.fire), 3000);
    std::vector<std::uintptr_t> owners, monsters, objects;
    for (std::size_t i = 0; i + 2 < f.size(); ++i) {
        if (!(f[i].opcode == 0x39 && f[i].HasMemory() && f[i].index < 0 && Je(f[i + 1]) && Load(f[i + 2]) == f[i].base &&
              At(f[i + 2], f[i].base, Disp(f[i]))))
            continue;
        const int holder = f[i].base;
        const std::uintptr_t other = f[i + 1].target;
        std::size_t j = 0;
        for (; j < f.size() && f[j].rva != other; ++j) {}
        if (j + 2 >= f.size() || !(f[j].opcode == 0x39 && f[j].HasMemory() && f[j].base == holder && f[j].index < 0 && Je(f[j + 1]) &&
                                   Load(f[j + 2]) == holder && At(f[j + 2], holder, Disp(f[j]))))
            continue;
        // The holder register's last write before the test.
        for (std::size_t k = i; k-- > 0 && i - k <= 40;) {
            const Insn& x = f[k];
            const bool writes = ((x.opcode == 0x8B || x.opcode == 0x8D) && x.reg == holder) || x.opcode == 0xB8u + holder ||
                                (x.opcode == 0x89 && x.mod == 3 && x.rm == holder) || Call(x);
            if (!writes) continue;
            if (Load(x) == holder && At(x, kEsi, Disp(x))) owners.push_back(Disp(x));
            break;
        }
        monsters.push_back(Disp(f[i]));
        objects.push_back(Disp(f[j]));
    }
    if (monsters.empty()) Fail("the guns' fire does not test a locked monster, then a locked object");
    it.owner = Agreed(owners, "the weapon's holder");
    it.lockedMonster = Agreed(monsters, "the locked monster");
    it.lockedObject = Agreed(objects, "the locked object");
    return it;
}

Aim FindAim(const Code& code, const Core& core) {
    // The real player's update calls the character's aim entry while the aim
    // button is down: it raises an aim flag and asks for the aim state,
    // mov dword [esi + flag], 1; ...; push state; mov ecx, esi; call next.
    // When the button is up, the update drops a raised flag's character back
    // to idle: cmp [ecx + flag], r; je; mov dword [ecx + state], idle.
    const auto update = code.Body(core.playerUpdate, 4000);
    std::vector<std::uintptr_t> flags, states;
    std::vector<std::uintptr_t> aiming;
    for (const Insn& call : update) {
        if (!Call(call)) continue;
        const auto f = code.Body(call.target, 40);
        for (std::size_t i = 0; i < f.size(); ++i) {
            if (!(StoreImm(f[i]) && On(f[i], kEsi) && Imm32(f[i]) == 1)) continue;
            for (std::size_t j = i + 1; j + 2 < f.size() && j <= i + 6; ++j)
                if ((f[j].opcode == 0x6A || f[j].opcode == 0x68) && f[j].has_imm && MovRegReg(f[j + 1], kEcx, kEsi) && Call(f[j + 2])) {
                    flags.push_back(Disp(f[i]));
                    aiming.push_back(Imm32(f[j]));
                    break;
                }
            break;
        }
    }
    const std::uintptr_t flag = Agreed(flags, "the character's aim flag");
    for (std::size_t i = 0; i + 2 < update.size(); ++i)
        if (update[i].opcode == 0x39 && At(update[i], update[i].base, flag) && update[i].base >= 0 && Je(update[i + 1]) &&
            StoreImm(update[i + 2]) && On(update[i + 2], update[i].base))
            states.push_back(Disp(update[i + 2]));
    Aim a;
    a.aiming = static_cast<std::uint32_t>(Agreed(aiming, "the aim state"));
    a.state = Agreed(states, "the character's next state");
    return a;
}

}  // namespace uht::obscure::found
