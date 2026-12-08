// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The player's camera update in the 32-bit Dunia builds
// (dunia_pawn_camera_discovery.h): from the class name, to its type getter, to
// the vtable that holds the getter, to the one function in that vtable or its
// second interface's that updates the camera from its pawn.

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <set>
#include <tuple>

#include "dunia_code_x86.h"
#include "dunia_pawn_camera_discovery.h"

namespace uht::dunia::pawn {
namespace {

using code::CallTarget;
using code::DecodeAt;
using code::EntriesOf;
using code::Follow;
using code::Hex;
using code::Ptr32;
using code::RetOf;
using code::Scan;
using code::ThunksTo;
using code::WholeStrings;

constexpr char kName[] = "CCameraPawnComponent";
// The type getters from their start through their ret, and where in each the
// name is pushed: Blood Dragon's (FC3.dll), Far Cry 2's (Dunia.dll) and Far
// Cry 3's own (FC3.dll).
constexpr std::size_t kGetterSize = 44;
constexpr std::size_t kNamePush = 28;
constexpr std::size_t kGetterSize2 = 36;
constexpr std::size_t kNamePush2 = 15;
constexpr std::size_t kGetterSize3 = 49;
constexpr std::size_t kNamePush3 = 25;
// How many slots of a vtable are read.
constexpr int kMaxSlots = 64;
// How far into the destructor the store of the second interface's vtable may lie.
constexpr int kMaxDestructor = 16;
// How far the update and the pawn getter are read for their ret.
constexpr std::size_t kMaxUpdate = 0x1000;
constexpr std::size_t kMaxGetter = 0x100;
// How many instructions from the update's start the pawn getter's call and
// its test may lie.
constexpr int kMaxPrologue = 24;
// How far the update's calls are read for the sights test.
constexpr std::size_t kMaxCallee = 0x400;

constexpr unsigned kEax = 0, kEcx = 1, kEsp = 4, kEbp = 5;

// Far Cry 2's: cmp dword [info], 0; jne done; call parent's getter; push eax;
// push name; mov ecx, info; call register; done: mov eax, info; ret
std::optional<std::uintptr_t> TypeNameOf2(const cameraunlock::memory::Memory& mem, std::uintptr_t getter) {
    std::array<std::uint8_t, kGetterSize2> b{};
    if (!mem.Read(getter, b.data(), b.size())) return std::nullopt;
    std::uint32_t info = 0, info2 = 0, info3 = 0, name = 0;
    std::memcpy(&info, b.data() + 2, 4);
    std::memcpy(&name, b.data() + 16, 4);
    std::memcpy(&info2, b.data() + 21, 4);
    std::memcpy(&info3, b.data() + 31, 4);
    const bool shape = b[0] == 0x83 && b[1] == 0x3D && b[6] == 0x00 &&  // cmp dword [info], 0
                       b[7] == 0x75 && 9 + b[8] == 30 &&                 // jne done
                       b[9] == 0xE8 &&                                   // call parent's getter
                       b[14] == 0x50 &&                                  // push eax
                       b[15] == 0x68 &&                                  // push name
                       b[20] == 0xB9 && info2 == info &&                 // mov ecx, info
                       b[25] == 0xE8 &&                                  // call register
                       b[30] == 0xB8 && info3 == info &&                 // done: mov eax, info
                       b[35] == 0xC3;                                    // ret
    if (!shape) return std::nullopt;
    return name;
}

// Far Cry 3's own: mov eax, 1; test byte [guard], al; jne done; or dword
// [guard], eax; push edi; call parent's getter; push name; mov ecx, eax;
// mov edi, info; call register; pop edi; done: mov eax, info; ret
std::optional<std::uintptr_t> TypeNameOf3(const cameraunlock::memory::Memory& mem, std::uintptr_t getter) {
    std::array<std::uint8_t, kGetterSize3> b{};
    if (!mem.Read(getter, b.data(), b.size())) return std::nullopt;
    std::uint32_t one = 0, guard = 0, guard2 = 0, name = 0, info = 0, info2 = 0;
    std::memcpy(&one, b.data() + 1, 4);
    std::memcpy(&guard, b.data() + 7, 4);
    std::memcpy(&guard2, b.data() + 15, 4);
    std::memcpy(&name, b.data() + 26, 4);
    std::memcpy(&info, b.data() + 33, 4);
    std::memcpy(&info2, b.data() + 44, 4);
    const bool shape = b[0] == 0xB8 && one == 1 &&                    // mov eax, 1
                       b[5] == 0x84 && b[6] == 0x05 &&                // test byte [guard], al
                       b[11] == 0x75 && 13 + b[12] == 43 &&           // jne done
                       b[13] == 0x09 && b[14] == 0x05 && guard2 == guard &&  // or dword [guard], eax
                       b[19] == 0x57 &&                               // push edi
                       b[20] == 0xE8 &&                               // call parent's getter
                       b[25] == 0x68 &&                               // push name
                       b[30] == 0x8B && b[31] == 0xC8 &&              // mov ecx, eax
                       b[32] == 0xBF &&                               // mov edi, info
                       b[37] == 0xE8 &&                               // call register
                       b[42] == 0x5F &&                               // pop edi
                       b[43] == 0xB8 && info2 == info &&              // done: mov eax, info
                       b[48] == 0xC3;                                 // ret
    if (!shape) return std::nullopt;
    return name;
}

}  // namespace

std::optional<std::uintptr_t> TypeNameOf(const cameraunlock::memory::Memory& mem, std::uintptr_t getter) {
    if (const auto name = TypeNameOf2(mem, getter)) return name;
    if (const auto name = TypeNameOf3(mem, getter)) return name;
    std::array<std::uint8_t, kGetterSize> b{};
    if (!mem.Read(getter, b.data(), b.size())) return std::nullopt;
    std::uint32_t guard = 0, guard2 = 0, name = 0;
    std::memcpy(&guard, b.data() + 2, 4);
    std::memcpy(&guard2, b.data() + 17, 4);
    std::memcpy(&name, b.data() + 29, 4);
    const bool shape = b[0] == 0xF6 && b[1] == 0x05 && b[6] == 0x01 &&    // test byte [guard], 1
                       b[7] == 0x56 &&                                     // push esi
                       b[8] == 0xBE &&                                     // mov esi, info
                       b[13] == 0x75 &&                                    // jne done
                       b[15] == 0x83 && b[16] == 0x0D && b[21] == 0x01 &&  // or dword [guard], 1
                       guard2 == guard &&                                  //
                       b[22] == 0xE8 &&                                    // call parent's getter
                       b[27] == 0x50 &&                                    // push eax
                       b[28] == 0x68 &&                                    // push name
                       b[33] == 0x8B && b[34] == 0xCE &&                   // mov ecx, esi
                       b[35] == 0xE8 &&                                    // call register
                       b[40] == 0x8B && b[41] == 0xC6 &&                   // done: mov eax, esi
                       b[42] == 0x5E && b[43] == 0xC3 &&                   // pop esi; ret
                       15 + b[14] == 40;                                   // jne lands on done
    if (!shape) return std::nullopt;
    return name;
}

std::optional<PawnCall> PawnCallOf(const cameraunlock::memory::Memory& mem, std::uintptr_t update) {
    std::optional<unsigned> self;
    std::optional<unsigned> leaTo;  // the register `lea r, [self - 4]` puts the component in
    bool ecxSet = false;
    std::uint32_t adjust = 0;
    std::optional<std::uintptr_t> getter;
    // Far Cry 3's own FC3.dll hands the getter the component in eax.
    bool eaxSelf = false;
    std::optional<unsigned> pawn;
    bool tested = false;
    hde32s hs{};
    std::uintptr_t at = update;
    for (int n = 0; n < kMaxPrologue && DecodeAt(mem, at, hs); ++n, at += hs.len) {
        const bool movReg = (hs.flags & F_MODRM) && hs.modrm_mod == 3 && !hs.p_66 && (hs.opcode == 0x8B || hs.opcode == 0x89);
        const unsigned to = hs.opcode == 0x8B ? hs.modrm_reg : hs.modrm_rm;
        const unsigned from = hs.opcode == 0x8B ? hs.modrm_rm : hs.modrm_reg;
        if (!self) {
            if (movReg && from == kEcx && to != kEcx && to != kEsp && to != kEbp && to != kEax) self = to;
            else if (hs.opcode == 0xE8 || hs.opcode == 0xC2 || hs.opcode == 0xC3) return std::nullopt;
            continue;
        }
        if (!getter) {
            // Far Cry 2's: `this` is the component's second interface, 4 bytes
            // in; the component is made from it and put in ecx for the call.
            if (!leaTo && !ecxSet && hs.opcode == 0x8D && hs.modrm_mod == 1 && hs.modrm_rm == *self && *self != kEsp &&
                static_cast<std::int8_t>(hs.disp.disp8) == -4 && hs.modrm_reg != kEsp && hs.modrm_reg != kEbp && hs.modrm_reg != kEax &&
                hs.modrm_reg != kEcx && hs.modrm_reg != *self) {
                leaTo = hs.modrm_reg;
                continue;
            }
            if (leaTo && !ecxSet) {
                if (!(movReg && from == *leaTo && to == kEcx)) return std::nullopt;
                ecxSet = true;
                adjust = 4;
                continue;
            }
            // Before the call to the getter: saves of registers, stores of the
            // component and, in Far Cry 3's own FC3.dll, the component put in
            // eax; ecx is left the component otherwise.
            if (!leaTo && hs.opcode >= 0x50 && hs.opcode <= 0x57) continue;
            if (!leaTo && hs.opcode == 0x89 && hs.modrm_mod != 3 && hs.modrm_reg == *self) continue;
            if (!leaTo && movReg && from == *self && to == kEax) {
                eaxSelf = true;
                continue;
            }
            if (hs.opcode != 0xE8) return std::nullopt;
            getter = Follow(mem, static_cast<std::uintptr_t>(static_cast<std::intptr_t>(at + 5) + static_cast<std::int32_t>(hs.imm.imm32)));
            continue;
        }
        if (!pawn) {
            if (!(movReg && from == kEax && to != kEax && to != kEsp && to != kEbp && to != *self && (!leaTo || to != *leaTo)))
                return std::nullopt;
            pawn = to;
            continue;
        }
        // Only a store of the pawn may come before or after its test.
        if (hs.opcode == 0x89 && hs.modrm_mod != 3 && hs.modrm_reg == *pawn) continue;
        if (!tested) {
            if (hs.opcode == 0x85 && hs.modrm_mod == 3 && hs.modrm_reg == *pawn && hs.modrm_rm == *pawn) {
                tested = true;
                continue;
            }
            return std::nullopt;
        }
        // je out
        if (hs.opcode == 0x74 || (hs.opcode == 0x0F && hs.opcode2 == 0x84)) return PawnCall{*getter, adjust, eaxSelf};
        return std::nullopt;
    }
    return std::nullopt;
}

namespace {

// `mov dword [m], imm32`: how a vtable is put into an object, by a
// constructor and the destructor (Blood Dragon FC3.dll 0x4307b7 and 0x430a06,
// `mov [edi], 0x1154dd40` and `mov [esi], ...`, CCameraPawnComponent's) or
// into an event built on the stack (`mov [ebp - 0x70], vtable`).
std::optional<std::uint32_t> VtableStore(const hde32s& hs) {
    if (hs.opcode != 0xC7 || hs.modrm_mod == 3 || hs.modrm_reg != 0) return std::nullopt;
    return hs.imm.imm32;
}

// The destructor among the vtable's functions: the one that stores the vtable
// back into its object, within its first instructions (slot 0 in every build
// read).
std::optional<std::uintptr_t> DestructorOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t vtable) {
    for (int k = 0; k < kMaxSlots; ++k) {
        const std::uintptr_t fn = Ptr32(mem, vtable + 4u * k);
        if (!module.InCode(fn)) return std::nullopt;
        hde32s hs{};
        std::uintptr_t at = Follow(mem, fn);
        for (int n = 0; n < kMaxDestructor && DecodeAt(mem, at, hs); ++n, at += hs.len) {
            if (VtableStore(hs) == vtable) return Follow(mem, fn);
            if (hs.opcode == 0xC2 || hs.opcode == 0xC3 || hs.opcode == 0xE8) break;
        }
    }
    return std::nullopt;
}

// The vtable the entry at `slot` belongs to: the nearest start at or before
// it, in the constant data, that the code stores into memory. A store of an
// address inside a vtable would make that a start too, so a further stored
// start whose entries run on as code up to `slot` and that a function in its
// own slots, the destructor, stores back is taken over it. None when the code
// stores none.
std::optional<std::uintptr_t> VtableOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t slot) {
    std::set<std::uintptr_t> stored;
    const bool read = Scan(mem, module.code, 16, [&](std::uintptr_t at, const std::uint8_t* b, std::size_t n, std::size_t limit) {
        for (std::size_t i = 0; i < limit && i + 6 <= n; ++i) {
            if (b[i] != 0xC7 || (b[i + 1] & 0x38) != 0 || (b[i + 1] & 0xC0) == 0xC0) continue;
            hde32s hs{};
            if (!DecodeAt(mem, at + i, hs)) continue;
            const std::optional<std::uint32_t> v = VtableStore(hs);
            if (!v || *v > slot || slot - *v >= 4u * kMaxSlots || (*v & 3) != (slot & 3)) continue;
            if (std::any_of(module.readonly.begin(), module.readonly.end(), [&](const cameraunlock::memory::Range& r) { return r.Contains(*v); })) stored.insert(*v);
        }
    });
    if (!read) return std::nullopt;
    if (stored.empty()) return std::nullopt;
    const std::uintptr_t nearest = *stored.rbegin();
    if (DestructorOf(mem, module, nearest)) return nearest;
    for (auto v = std::next(stored.rbegin()); v != stored.rend(); ++v) {
        bool code = true;
        for (std::uintptr_t e = *v; code && e < nearest; e += 4) code = module.InCode(Ptr32(mem, e));
        if (!code) break;
        if (DestructorOf(mem, module, *v)) return *v;
    }
    return nearest;
}

// The second interface's vtable the destructor stores at `this + 4`:
// `mov dword [reg + 4], imm32`. Nothing when it stores none.
std::optional<std::uintptr_t> SecondVtable(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t destructor) {
    hde32s hs{};
    std::uintptr_t at = destructor;
    for (int n = 0; n < kMaxDestructor && DecodeAt(mem, at, hs); ++n, at += hs.len) {
        if (hs.opcode == 0xC7 && hs.modrm_mod == 1 && hs.modrm_reg == 0 && hs.modrm_rm != kEsp && hs.disp.disp8 == 4 &&
            std::any_of(module.readonly.begin(), module.readonly.end(), [&](const cameraunlock::memory::Range& r) { return r.Contains(hs.imm.imm32); }) && module.InCode(Ptr32(mem, hs.imm.imm32)))
            return hs.imm.imm32;
        if (hs.opcode == 0xC2 || hs.opcode == 0xC3 || hs.opcode == 0xE8) return std::nullopt;
    }
    return std::nullopt;
}

}  // namespace

ClassResultX86 FindClassX86(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const std::string& className) {
    // 1. The name, a whole string in the constant data: the name and its NUL,
    //    after a NUL or at a 4-byte boundary, where the compiler starts a
    //    literal (Dunia.dll keeps CFCXMainHudUI just after a pointer).
    const auto found = WholeStrings(mem, module.readonly, className);
    if (!found) return {std::nullopt, "the module's constant data cannot be read"};
    const std::vector<std::uintptr_t>& names = *found;
    if (names.size() != 1)
        return {std::nullopt, "the class name " + className + " is in the module's constant data " + std::to_string(names.size()) + " times, not once"};

    // 2. Its type getter: the one function that pushes it with either shape.
    std::array<std::uint8_t, 5> push{0x68};
    const auto nameAt = static_cast<std::uint32_t>(names.front());
    std::memcpy(push.data() + 1, &nameAt, 4);
    std::set<std::uintptr_t> getters;
    std::size_t pushes = 0;
    const bool codeRead = Scan(mem, module.code, push.size(), [&](std::uintptr_t at, const std::uint8_t* b, std::size_t n, std::size_t limit) {
        for (std::size_t i = 0; i < limit && i + push.size() <= n; ++i) {
            if (b[i] != 0x68 || std::memcmp(b + i, push.data(), push.size()) != 0) continue;
            ++pushes;
            for (const std::size_t back : {kNamePush, kNamePush2, kNamePush3}) {
                if (at + i < back) continue;
                const std::uintptr_t start = at + i - back;
                if (TypeNameOf(mem, start) == names.front()) getters.insert(start);
            }
        }
    });
    if (!codeRead) return {std::nullopt, "the module's code cannot be read"};
    if (getters.size() != 1)
        return {std::nullopt, std::to_string(pushes) + " pushes of " + className + " in the code, " + std::to_string(getters.size()) +
                                  " of them in a type getter, not one"};
    ClassX86 c;
    c.getter = *getters.begin();

    // 3. The vtable holding the getter: the nearest start before its entry
    //    that the code stores into an object.
    const auto getterThunks = ThunksTo(mem, module, c.getter);
    if (!getterThunks) return {std::nullopt, "the module's code cannot be read"};
    const auto getterSlots = EntriesOf(mem, module, *getterThunks);
    if (!getterSlots) return {std::nullopt, "the module's constant data cannot be read"};
    if (getterSlots->size() != 1)
        return {std::nullopt, className + "'s type getter is in " + std::to_string(getterSlots->size()) + " vtable entries, not one"};
    const std::optional<std::uintptr_t> vtable = VtableOf(mem, module, getterSlots->front());
    if (!vtable)
        return {std::nullopt, "no code stores a vtable into an object at or before " + className + "'s type getter's entry " +
                                  Hex(getterSlots->front() - module.base)};
    c.vtable = *vtable;
    c.getterSlot = static_cast<std::uint32_t>((getterSlots->front() - c.vtable) / 4);
    if (!module.InCode(Ptr32(mem, c.vtable)))
        return {std::nullopt, className + "'s vtable at " + Hex(c.vtable - module.base) + " does not start with code"};
    return {c, {}};
}

namespace {

// `mov eax, [ecx + holder]; add eax, offset; ret`: a block of the pawn's, its
// holder and offset.
std::optional<std::pair<std::uint32_t, std::uint32_t>> Accessor(const cameraunlock::memory::Memory& mem, std::uintptr_t at) {
    hde32s load{}, add{}, ret{};
    if (!DecodeAt(mem, at, load) || !DecodeAt(mem, at + load.len, add) || !DecodeAt(mem, at + load.len + add.len, ret)) return std::nullopt;
    const bool loads = load.opcode == 0x8B && load.modrm_reg == kEax && load.modrm_rm == kEcx && (load.modrm_mod == 1 || load.modrm_mod == 2);
    if (!loads || add.opcode != 0x05 || ret.opcode != 0xC3) return std::nullopt;
    const std::int32_t holder = load.modrm_mod == 1 ? static_cast<std::int8_t>(load.disp.disp8) : static_cast<std::int32_t>(load.disp.disp32);
    if (holder < 0 || static_cast<std::int32_t>(add.imm.imm32) < 0) return std::nullopt;
    return std::pair{static_cast<std::uint32_t>(holder), add.imm.imm32};
}

bool Branches(const hde32s& hs) {
    return hs.opcode == 0x74 || hs.opcode == 0x75 || (hs.opcode == 0x0F && (hs.opcode2 == 0x84 || hs.opcode2 == 0x85));
}

// `cmp byte [r + d], 0` with d at or above 0: d.
std::optional<std::uint32_t> ZeroTest(const hde32s& hs, unsigned r) {
    if (hs.opcode != 0x80 || hs.modrm_reg != 7 || hs.modrm_rm != r || r == kEsp || hs.imm.imm8 != 0) return std::nullopt;
    if (hs.modrm_mod == 1 && static_cast<std::int8_t>(hs.disp.disp8) >= 0) return static_cast<std::uint32_t>(static_cast<std::int8_t>(hs.disp.disp8));
    if (hs.modrm_mod == 2 && static_cast<std::int32_t>(hs.disp.disp32) >= 0) return hs.disp.disp32;
    return std::nullopt;
}

// Whether the code at `at` loads a vector, three floats at d, d + 4 and d + 8
// of one register (`movss xmm, [r + d]` three times running), within nine
// instructions of calls, moves, leas and pushes, after one jmp at most.
bool LoadsVector(const cameraunlock::memory::Memory& mem, std::uintptr_t at) {
    hde32s hs{};
    bool jumped = false;
    std::optional<std::pair<unsigned, std::int32_t>> first;
    int loads = 0;
    for (int i = 0; i < 9 && DecodeAt(mem, at, hs); ++i) {
        const bool movss = hs.opcode == 0x0F && hs.opcode2 == 0x10 && hs.p_rep == 0xF3 && hs.modrm_mod != 3 && hs.modrm_rm != kEsp;
        if (movss) {
            const std::int32_t d = hs.modrm_mod == 1 ? static_cast<std::int8_t>(hs.disp.disp8) : hs.modrm_mod == 2 ? static_cast<std::int32_t>(hs.disp.disp32) : 0;
            if (hs.modrm_mod == 0 && hs.modrm_rm == kEbp) return false;
            if (!first) first = std::pair{static_cast<unsigned>(hs.modrm_rm), d};
            if (first->first != hs.modrm_rm || first->second + 4 * loads != d) return false;
            if (++loads == 3) return true;
            at += hs.len;
            continue;
        }
        if (first) return false;
        if ((hs.opcode == 0xEB || hs.opcode == 0xE9) && !jumped) {
            jumped = true;
            at += hs.len + (hs.opcode == 0xEB ? static_cast<std::int8_t>(hs.imm.imm8) : static_cast<std::int32_t>(hs.imm.imm32));
            continue;
        }
        const bool passes = hs.opcode == 0xE8 || hs.opcode == 0x8B || hs.opcode == 0x89 || hs.opcode == 0x8D || (hs.opcode >= 0x50 && hs.opcode <= 0x57);
        if (!passes) return false;
        at += hs.len;
    }
    return false;
}

// Whether a conditional branch follows `at` within three instructions that
// leave the flags alone (mov, lea, push), and both its ways load a vector:
// the pick of one eye offset or the other.
bool PicksSoon(const cameraunlock::memory::Memory& mem, std::uintptr_t at) {
    hde32s hs{};
    for (int i = 0; i < 4 && DecodeAt(mem, at, hs); ++i, at += hs.len) {
        if (Branches(hs)) {
            const std::uintptr_t next = at + hs.len;
            const std::uintptr_t target = next + (hs.opcode == 0x0F ? static_cast<std::int32_t>(hs.imm.imm32) : static_cast<std::int8_t>(hs.imm.imm8));
            return LoadsVector(mem, next) && LoadsVector(mem, target);
        }
        const bool keepsFlags = hs.opcode == 0x8B || hs.opcode == 0x89 || hs.opcode == 0x8D || (hs.opcode >= 0x50 && hs.opcode <= 0x57) ||
                                (hs.opcode >= 0xB8 && hs.opcode <= 0xBF);
        if (!keepsFlags) return false;
    }
    return false;
}

struct SightsTest {
    std::uintptr_t block = 0;  // the accessor, 0 where the pick reads the holder itself
    std::uint32_t holder = 0, offset = 0, at = 0;
    std::uint8_t mask = 0;  // the bit, or 0xff for the byte tested whole against 0
    bool operator<(const SightsTest& o) const {
        return std::tie(block, holder, offset, at, mask) < std::tie(o.block, o.holder, o.offset, o.at, o.mask);
    }
};

// The sights tests in the function at `fn`, read straight on to its first ret
// or int3, on a register kept from a pawn call (`call pawn; mov r, eax`):
//   Far Cry 2, one bit: `mov ecx, r; call block; test byte [eax + d], bit;
//   je` (or jne), block an accessor
//   Blood Dragon, the byte whole: `mov ecx, r; call block; cmp byte
//   [eax + d], 0`, then a branch within three mov, lea or push (FC3.dll
//   0x43150c, in 0x4314d7)
//   Far Cry 3's own FC3.dll, the accessor inlined: `mov q, [r + holder];
//   cmp byte [q + d], 0`, then the branch (0x1410f64, in 0x1410f20)
// Bit tests go in `bits`, whole bytes in `bytes`.
void SightsIn(const cameraunlock::memory::Memory& mem, std::uintptr_t fn, std::uintptr_t pawn, std::set<SightsTest>& bits, std::set<SightsTest>& bytes) {
    std::optional<unsigned> kept;
    hde32s hs{};
    for (std::uintptr_t at = fn; at < fn + kMaxCallee && DecodeAt(mem, at, hs); at += hs.len) {
        if (hs.opcode == 0xC3 || hs.opcode == 0xC2 || hs.opcode == 0xCC) return;
        if (hs.opcode == 0xE8 && Follow(mem, CallTarget(at, hs)) == pawn) {
            hde32s keep{};
            kept.reset();
            if (DecodeAt(mem, at + hs.len, keep) && keep.opcode == 0x8B && keep.modrm_mod == 3 && keep.modrm_rm == kEax &&
                keep.modrm_reg != kEax && keep.modrm_reg != kEcx && keep.modrm_reg != kEsp)
                kept = keep.modrm_reg;
            continue;
        }
        if (!kept || hs.opcode != 0x8B || hs.p_66) continue;
        const std::uintptr_t next = at + hs.len;
        if ((hs.modrm_mod == 1 || hs.modrm_mod == 2) && hs.modrm_rm == *kept && hs.modrm_reg != kEsp && hs.modrm_reg != *kept) {
            const std::int32_t holder = hs.modrm_mod == 1 ? static_cast<std::int8_t>(hs.disp.disp8) : static_cast<std::int32_t>(hs.disp.disp32);
            hde32s cmp{};
            if (holder < 0 || !DecodeAt(mem, next, cmp)) continue;
            if (const auto d = ZeroTest(cmp, hs.modrm_reg); d && PicksSoon(mem, next + cmp.len))
                bytes.insert({0, static_cast<std::uint32_t>(holder), 0, *d, 0xff});
            continue;
        }
        if (hs.modrm_mod != 3 || hs.modrm_reg != kEcx || hs.modrm_rm != *kept) continue;
        hde32s call{}, test{}, branch{};
        if (!DecodeAt(mem, next, call) || call.opcode != 0xE8 || !DecodeAt(mem, next + call.len, test) ||
            !DecodeAt(mem, next + call.len + test.len, branch))
            continue;
        const std::uintptr_t block = Follow(mem, CallTarget(next, call));
        const auto accessor = Accessor(mem, block);
        if (!accessor) continue;
        const bool tests = test.opcode == 0xF6 && test.modrm_reg == 0 && test.modrm_rm == kEax && test.modrm_mod == 1 &&
                           static_cast<std::int8_t>(test.disp.disp8) >= 0 && test.imm.imm8 && !(test.imm.imm8 & (test.imm.imm8 - 1));
        if (tests && Branches(branch)) {
            bits.insert({block, accessor->first, accessor->second, static_cast<std::uint32_t>(test.disp.disp8), test.imm.imm8});
            continue;
        }
        if (const auto d = ZeroTest(test, kEax); d && PicksSoon(mem, next + call.len + test.len))
            bytes.insert({block, accessor->first, accessor->second, *d, 0xff});
    }
}

// The sights test in the update or a function it calls, the same everywhere
// it is made; nothing when there is none or they disagree. A bit test is
// taken over a whole byte's.
std::optional<SightsX86> SightsOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const CameraX86& c) {
    std::set<SightsTest> bits, bytes;
    SightsIn(mem, c.update, c.pawn, bits, bytes);
    hde32s hs{};
    for (std::uintptr_t at = c.update; at < c.update + kMaxUpdate && DecodeAt(mem, at, hs); at += hs.len) {
        if (hs.opcode == 0xC3 || hs.opcode == 0xC2 || hs.opcode == 0xCC) break;
        if (hs.opcode != 0xE8) continue;
        const std::uintptr_t callee = Follow(mem, CallTarget(at, hs));
        if (module.InCode(callee) && callee != c.pawn) SightsIn(mem, callee, c.pawn, bits, bytes);
    }
    const std::set<SightsTest>& found = bits.empty() ? bytes : bits;
    if (found.size() != 1) return std::nullopt;
    const SightsTest& t = *found.begin();
    return SightsX86{t.block, t.holder, t.offset, t.at, t.mask};
}

}  // namespace

ResultX86 DiscoverX86(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) {
    ResultX86 out;
    const ClassResultX86 cls = FindClassX86(mem, module, kName);
    if (!cls.found) return {std::nullopt, cls.why};
    CameraX86 c;
    c.getter = cls.found->getter;
    c.vtable = cls.found->vtable;
    c.getterSlot = cls.found->getterSlot;

    // 4. The update: the one function in the vtable, or in the second
    //    interface's the destructor stores, that starts by asking the
    //    component for its pawn and leaving when there is none, and takes dt
    //    and a dword (ret 8).
    struct Found {
        std::uintptr_t vtable;
        std::uint32_t slot;
        std::uintptr_t update;
        PawnCall call;
    };
    std::vector<Found> found;
    std::vector<std::uintptr_t> vtables{c.vtable};
    const std::optional<std::uintptr_t> destructor = DestructorOf(mem, module, c.vtable);
    if (destructor)
        if (const auto second = SecondVtable(mem, module, *destructor)) vtables.push_back(*second);
    for (const std::uintptr_t vtable : vtables) {
        for (std::uint32_t k = 0; k < static_cast<std::uint32_t>(kMaxSlots); ++k) {
            const std::uintptr_t fn = Ptr32(mem, vtable + 4u * k);
            if (!module.InCode(fn)) break;
            const std::uintptr_t update = Follow(mem, fn);
            const auto call = PawnCallOf(mem, update);
            if (!call || !module.InCode(call->getter)) continue;
            // The adjust is what makes the component from the interface: only
            // the second interface's functions may have one.
            if ((call->adjust != 0) != (vtable != c.vtable)) continue;
            if (std::any_of(found.begin(), found.end(), [&](const Found& f) { return f.update == update; })) continue;
            found.push_back({vtable, k, update, *call});
        }
    }
    // Far Cry 2's activation (slot 31) starts the same way but takes no dt;
    // only the update ends in ret 8.
    std::vector<Found> updates;
    for (const Found& f : found)
        if (RetOf(mem, f.update, kMaxUpdate) == std::uint16_t{8}) updates.push_back(f);
    if (updates.size() != 1)
        return {std::nullopt, std::to_string(found.size()) + " functions in " + kName + "'s " + std::to_string(vtables.size()) +
                                  " vtables start by asking for its pawn and leaving when there is none, " + std::to_string(updates.size()) +
                                  " of them ending in ret 8, not one" +
                                  (destructor ? "" : " (no function in the vtable stores it back, so no second interface was looked for)")};
    const Found& f = updates.front();
    if (RetOf(mem, f.call.getter, kMaxGetter) != std::uint16_t{0})
        return {std::nullopt, "the camera's pawn getter at " + Hex(f.call.getter - module.base) + " is not thiscall with no arguments"};
    c.updateVtable = f.vtable;
    c.slot = f.slot;
    c.update = f.update;
    c.pawn = f.call.getter;
    c.pawnInEax = f.call.inEax;
    c.adjust = f.call.adjust;
    c.sights = SightsOf(mem, module, c);
    out.found = c;
    return out;
}

namespace {

constexpr char kSingleName[] = "CFCXGRStateSingleInGame";

// `cmp byte [ecx + d8], 0; je`: the start of the single-player state's query
// of the state that follows it, which tests the state's flags one by one.
// Far Cry 3's own FC3.dll sets up a frame first (`push ebp; mov ebp, esp`,
// 0xee2580).
bool StartsWithFlagTest(const cameraunlock::memory::Memory& mem, std::uintptr_t fn) {
    std::array<std::uint8_t, 9> b{};
    if (!mem.Read(fn, b.data(), b.size())) return false;
    const std::size_t at = b[0] == 0x55 && b[1] == 0x8B && b[2] == 0xEC ? 3 : 0;
    return b[at] == 0x80 && b[at + 1] == 0x79 && b[at + 3] == 0x00 && b[at + 4] == 0x74;
}

}  // namespace

SingleResultX86 DiscoverSinglePlayerX86(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) {
    const ClassResultX86 cls = FindClassX86(mem, module, kSingleName);
    if (!cls.found) return {std::nullopt, cls.why};
    SingleX86 out;
    out.vtable = cls.found->vtable;
    // The vtable's functions that start with a flag test and end in ret 4 and
    // that no other vtable holds: the class's own query, run every frame the
    // state is the game's.
    std::vector<std::pair<std::uint32_t, std::uintptr_t>> candidates;
    for (std::uint32_t k = 2; k < static_cast<std::uint32_t>(kMaxSlots); ++k) {
        const std::uintptr_t fn = Ptr32(mem, out.vtable + 4u * k);
        if (!module.InCode(fn)) break;
        if (!StartsWithFlagTest(mem, fn) || RetOf(mem, fn, kMaxUpdate) != std::uint16_t{4}) continue;
        const auto thunks = ThunksTo(mem, module, fn);
        if (!thunks) return {std::nullopt, "the module's code cannot be read"};
        const auto entries = EntriesOf(mem, module, *thunks);
        if (!entries) return {std::nullopt, "the module's constant data cannot be read"};
        if (entries->size() != 1) continue;
        candidates.emplace_back(k, fn);
    }
    if (candidates.size() != 1)
        return {std::nullopt, std::to_string(candidates.size()) + " functions of " + kSingleName +
                                  "'s own start with a flag test and end in ret 4, not one"};
    out.slot = candidates.front().first;
    out.query = candidates.front().second;
    return {out, {}};
}

std::vector<std::string> DescribeSinglePlayerX86(const SingleX86& s, std::uintptr_t base) {
    char line[200];
    std::snprintf(line, sizeof(line), "single player: CFCXGRStateSingleInGame vtable RVA 0x%zx, its own query in slot %u at RVA 0x%zx",
                  static_cast<std::size_t>(s.vtable - base), s.slot, static_cast<std::size_t>(s.query - base));
    return {line};
}

std::vector<std::string> DescribeX86(const CameraX86& c, std::uintptr_t base) {
    char line[256];
    std::snprintf(line, sizeof(line),
                  "pawn camera: CCameraPawnComponent type getter RVA 0x%zx in slot %u of vtable RVA 0x%zx, update in slot %u of vtable RVA "
                  "0x%zx at RVA 0x%zx, pawn from RVA 0x%zx with `this` %u bytes in, handed in %s",
                  static_cast<std::size_t>(c.getter - base), c.getterSlot, static_cast<std::size_t>(c.vtable - base), c.slot,
                  static_cast<std::size_t>(c.updateVtable - base), static_cast<std::size_t>(c.update - base),
                  static_cast<std::size_t>(c.pawn - base), c.adjust, c.pawnInEax ? "eax" : "ecx");
    std::vector<std::string> out{line};
    if (c.sights && c.sights->block) {
        std::snprintf(line, sizeof(line), "pawn camera: the sights are up while mask 0x%x of byte +0x%x of 0x%zx(pawn), [pawn+0x%x]+0x%x, is set",
                      c.sights->mask, c.sights->at, static_cast<std::size_t>(c.sights->block - base), c.sights->holder, c.sights->offset);
        out.push_back(line);
    } else if (c.sights) {
        std::snprintf(line, sizeof(line), "pawn camera: the sights are up while mask 0x%x of byte +0x%x of [pawn+0x%x]+0x%x is set", c.sights->mask,
                      c.sights->at, c.sights->holder, c.sights->offset);
        out.push_back(line);
    } else {
        out.push_back("pawn camera: neither the update nor its calls test whether the sights are up");
    }
    return out;
}

}  // namespace uht::dunia::pawn
