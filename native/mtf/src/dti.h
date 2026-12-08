// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "image.h"

// MT Framework's own class registry. Every engine and game class has a static
// MtDTI in the exe's data, made at start-up (MtDTI::MtDTI(name, parent, size,
// ...)), and each class's vtable answers it from getDTI, a `mov eax, dti; ret`.
// The backend finds every class by name through it, so nothing is pinned to a
// build: the tree is found from one class's name, walked from its root, and
// each class's vtable is the one whose getDTI slot returns its DTI.
//
// MtDTI's layout is read from its constructor, MtDTI::MtDTI(name, parent,
// size, ...), a thiscall on the DTI (x64: rcx the DTI, rdx the name, r8 the
// parent, r9 the size), reached from the static initializer that hands it the
// anchor's name (`push "uCamera"; mov ecx, <dti>; call <ctor>`, or the lea
// forms in 64-bit code). The constructor stores the name and the parent
// arguments at their places, puts the DTI on its parent's children (the
// parent's first child, or the last child's next sibling) and masks the size
// into a dword, in 64-bit code shifted down first. Read on the running games
// 2026-11-25:
//   re5dx9.exe 0x6D04F0: name +4, next +8, child +0xC, parent +0x10, size
//     +0x1C low 24 bits (the high byte a flag)
//   BH6.exe 0xE67920: name +4, next +8, child +0xC, parent +0x10, size +0x18
//     low 23 bits
//   MonsterHunterWorld.exe+216ED60: name +8, next +0x10, child +0x18, parent
//     +0x20, size +0x30 low 23 bits of the size shifted down by 2
// The layout is taken only when the anchor's DTI holds the name, parent and
// size its initializer handed the constructor and is among its parent's
// children. The 64-bit getDTI is `lea rax, [rip+dti]; ret`.
namespace uht::mtf::dti {

inline constexpr std::uintptr_t kP = sizeof(void*);
struct Layout {
    std::uint32_t name = 0, next = 0, child = 0, parent = 0, size = 0;
    // The size's bits in its dword, and how far the constructor shifted it down.
    std::uint32_t sizeMask = 0;
    int sizeShift = 0;
    std::uint32_t SizeOf(std::uint32_t word) const { return (word & sizeMask) << sizeShift; }
};

// The layout, from the constructor the static initializer of the class named
// `anchor` calls, and that class's DTI in `anchorDti`. Throws when no
// initializer hands a constructor that name with a layout its DTI bears out,
// or two do.
Layout FindLayout(const image::Image& img, const char* anchor, std::uintptr_t& anchorDti);

inline constexpr int kMaxVtableSlots = 32;

// The address of vtable slot `slot`.
inline constexpr std::uintptr_t Slot(std::uintptr_t vtable, int slot) { return vtable + kP * static_cast<std::uintptr_t>(slot); }

// How the classes register their named fields, as props::Learn reads it:
// createProperty's vtable slot, where its entry keeps the type and the field's
// address after the name, and the engine's type names by code.
struct PropertySchema {
    int slot = 0;
    std::int32_t typeAfter = 0, fieldAfter = 0;
    std::vector<std::string> types;
};

struct Class {
    std::uintptr_t dti = 0;
    std::string name;
    std::uintptr_t parent = 0;
    std::uint32_t size = 0;
    // Every vtable whose getDTI returns this class's DTI.
    std::vector<std::uintptr_t> vtables;
};

class Registry {
public:
    // Reads the tree from `anchor`'s DTI (a class every MT Framework game has,
    // "uCamera"), laid out as FindLayout reads it. Throws when the layout or
    // the anchor's DTI is not found.
    static Registry Read(const image::Image& img, const char* anchor = "uCamera");
    // The registry keeps the image to learn its properties from.
    static Registry Read(const image::Image&& img, const char* anchor = "uCamera") = delete;

    const Class* Named(const std::string& name) const;
    const Class* At(std::uintptr_t dti) const;
    // `dti` is `base` or below it in the tree.
    bool DerivesFrom(std::uintptr_t dti, std::uintptr_t base) const;
    // The class a vtable belongs to, or null.
    const Class* OfVtable(std::uintptr_t vtable) const;
    // The class of the object at `object` by its vtable; null when it cannot
    // be read or its vtable is no class's.
    const Class* OfObject(std::uintptr_t object) const;
    // Every vtable of `cls` and the classes under it.
    std::set<std::uintptr_t> VtablesUnder(const Class& cls) const;
    std::size_t Count() const { return classes_.size(); }
    const dti::Layout& Layout() const { return layout_; }
    // getDTI's slot in every MtObject's vtable: where the anchor's getDTI sits
    // in the anchor's vtable, which starts at the nearest address at or before
    // it that the code stores into an object (re5dx9.exe 0x4d3f91 `mov [eax],
    // 10B1B70h`; BH6.exe 0x152c3c0 and MonsterHunterWorld.exe 0x142f96eb0, each
    // also stored by a function in its own slots; slot 4 in all three, read
    // 2026-11-25). An address inside a vtable may be stored too, so Read throws
    // when the nearest is stored back by none of its functions (or one they
    // call) and a further start, whose entries up to it are code holding no
    // other class's getDTI, is (across every class's getDTI in re5dx9.exe,
    // BH6.exe and MonsterHunterWorld.exe that case came up 23 times, and the
    // further start gave slot 4, the slot over 90% of all the entries give in
    // each game, only once). It also throws when no code stores a start within
    // kMaxVtableSlots entries of the anchor's getDTI, or the anchor's vtables
    // disagree.
    int GetDtiSlot() const { return getDtiSlot_; }
    // Read by props::Learn the first time it is asked for, unguarded: the
    // backend asks for it at install, before it starts any thread that reads
    // fields. Throws as Learn does.
    const PropertySchema& Properties() const;
    const std::unordered_map<std::uintptr_t, Class>& All() const { return classes_; }

private:
    dti::Layout layout_;
    int getDtiSlot_ = 0;
    const image::Image* img_ = nullptr;
    mutable std::optional<PropertySchema> properties_;
    std::unordered_map<std::uintptr_t, Class> classes_;
    std::unordered_map<std::string, std::uintptr_t> byName_;
    std::unordered_map<std::uintptr_t, std::uintptr_t> byVtable_;
};

// The slot of a system's per-frame update in its vtable, read off the camera
// system `cameraSystem` (sCamera), whose update sets each camera's aspect from
// the viewport's width and height: the one slot among the first kSystemSlots,
// up to the first that is not code, whose function divides one float by
// another (divss) and stores the quotient straight into a field off a
// register other than esp or ebp, the aspect, within kUpdateInsns read in a
// line and before any ret (the updates jump within themselves) (re5dx9.exe sCamera slot 6 exe+3fda0, `movss [edi+20h], xmm0`;
// BH6.exe exe+afea60, [edi+48h]; MonsterHunterWorld.exe exe+228eb60,
// [rsi+140h]; read 2026-11-25, the only such store in sCamera's first 16 slots
// in all three). Throws when no slot does, or two slots or two vtables give
// different answers.
inline constexpr int kSystemSlots = 16, kUpdateInsns = 256;
struct SystemUpdate {
    int slot = 0;
    // Where the update stores the camera's aspect.
    std::uint32_t aspect = 0;
};
SystemUpdate FindSystemUpdate(const image::Image& img, const Class& cameraSystem);

}  // namespace uht::mtf::dti
