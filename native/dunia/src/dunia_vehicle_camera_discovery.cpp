// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dunia_vehicle_camera_discovery.h"

#include <algorithm>
#include <cstdio>

#include "dunia_code_x64.h"
#include "dunia_type_discovery.h"

namespace uht::dunia::vehicle {
namespace {

using cameraunlock::memory::Memory;

constexpr std::array<const char*, 4> kPlayed = {"CCameraThirdVehicleComponent", "CCameraPassengerComponent", "CCameraHelicopterComponent",
                                                "CCameraMortarComponent"};
constexpr std::size_t kMaxSlots = 64;

std::uintptr_t Slot(const Memory& mem, std::uintptr_t vtable, std::size_t slot) {
    std::uintptr_t fn = 0;
    return mem.Read(vtable + slot * sizeof(fn), &fn, sizeof(fn)) ? code::Follow(mem, fn) : 0;
}

// The byte a function writes `value` to, `mov byte [rcx + d8], value`, before it
// calls anything.
std::optional<std::uint32_t> ByteSet(const Memory& mem, std::uintptr_t fn, std::uint8_t value) {
    constexpr unsigned kRcx = 1;
    for (const code::Instruction& i : code::Decode(mem, fn, 0x40)) {
        if (code::Call(i)) return std::nullopt;
        if (i.hs.opcode == 0xC6 && i.hs.modrm_mod == 1 && code::Rm(i.hs) == kRcx && i.hs.imm.imm8 == value) return i.hs.disp.disp8;
    }
    return std::nullopt;
}

}  // namespace

Result Discover(const Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t pawnUpdate) {
    // The pawn's and the base first, then kPlayed's.
    std::vector<std::string> names = {"CCameraPawnComponent", "CCameraComponent"};
    names.insert(names.end(), kPlayed.begin(), kPlayed.end());
    const std::vector<types::Vtables> tables = types::VtablesOf(mem, module, names);
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (tables[i].at.empty()) return {std::nullopt, tables[i].why};
        if (i != 1 && tables[i].at.size() != 1)
            return {std::nullopt, std::to_string(tables[i].at.size()) + " vtables hold the type getter of " + names[i] + ", not one"};
    }
    const std::uintptr_t pawn = tables[0].at.front();
    // Far Cry 6 has a second vtable with this type, of a class that changes
    // none of the slots read here.
    const std::vector<std::uintptr_t>& bases = tables[1].at;
    const std::uintptr_t base = bases.front();
    std::size_t slot = 0;
    while (slot < kMaxSlots && Slot(mem, pawn, slot) != pawnUpdate) ++slot;
    if (slot == kMaxSlots) return {std::nullopt, "CCameraPawnComponent's vtable does not hold the camera update"};
    for (const std::uintptr_t other : bases)
        for (const std::size_t s : {slot, slot + 3, slot + 4})
            if (Slot(mem, other, s) != Slot(mem, base, s)) return {std::nullopt, "the vtables of CCameraComponent do not agree on the camera update"};
    Cameras out;
    for (std::size_t i = 0; i < kPlayed.size(); ++i) out.vtables[i] = tables[i + 2].at.front();
    out.update = Slot(mem, base, slot);
    if (!module.InCode(out.update) || Slot(mem, out.vtables[0], slot) != out.update)
        return {std::nullopt, std::string(kPlayed[0]) + " does not run CCameraComponent's update"};
    const auto set = ByteSet(mem, Slot(mem, base, slot + 3), 1), cleared = ByteSet(mem, Slot(mem, base, slot + 4), 0);
    if (!set || set != cleared) return {std::nullopt, "no byte is set and cleared as a camera comes into use and goes out of it"};
    out.active = *set;
    out.pawn = pawn;
    return {out, {}};
}

Kind KindOf(const Cameras& c, std::uintptr_t vtable, std::uint8_t active) {
    if (!active) return Kind::Idle;
    if (vtable == c.pawn) return Kind::Pawn;
    return std::find(c.vtables.begin(), c.vtables.end(), vtable) != c.vtables.end() ? Kind::Vehicle : Kind::Other;
}

std::vector<std::string> Describe(const Cameras& c, std::uintptr_t base) {
    std::string line;
    char b[96];
    std::snprintf(b, sizeof(b), "vehicle: the cameras' own update is at RVA 0x%llx, in use byte +0x%x", static_cast<unsigned long long>(c.update - base), c.active);
    line = b;
    for (std::size_t i = 0; i < kPlayed.size(); ++i) {
        std::snprintf(b, sizeof(b), ", %s's vtable at 0x%llx", kPlayed[i], static_cast<unsigned long long>(c.vtables[i] - base));
        line += b;
    }
    return {line};
}

}  // namespace uht::dunia::vehicle
