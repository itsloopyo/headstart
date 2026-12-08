// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "dti.h"
#include "image.h"

// A class's named fields, read from its own createProperty, which registers
// each one with the engine's property list: its name, its type, the object
// and the field's address in the object. The reader follows the code, not a
// table: the name is a string the function stores into the entry it builds on
// the stack, the type an immediate stored after it and the field's address
// `this` plus an offset in a register stored after that, at the distances
// Learn reads off uCamera's createProperty.
//
// In the 32-bit games the entry is the name, the type 4 bytes after it, the
// object, and the field 0xC after the name (BH6.exe's uCamera::createProperty,
// read 2026-11-05: mCameraPos, type 0x14, a vector, at this + 0x50).
//
// The 64-bit entry has a qword between the name and the type, and the name is
// loaded first: the type 0x10 and the field 0x20 after the name
// (MonsterHunterWorld.exe+23b0f10, read 2026-11-11: mCameraPos at this + 0x150).
namespace uht::mtf::props {

// The engine's property types the backend reads, by their names in its table
// of type names.
enum class Type { Other, Class, ClassRef, Bool, U8, U16, U32, U64, S8, S16, S32, S64, F32, F64, Rect, Vector3 };

struct Field {
    std::uint32_t offset = 0;
    // The type its code names, flags aside.
    Type type = Type::Other;
    // The type as the entry's type slot holds it.
    std::uint32_t code = 0;
};

// A type's low 12 bits are its code in the table of type names
// (MonsterHunterWorld.exe 0x14218EDC5 `and ecx, 0FFFh` before the lookup);
// the bits above are flags (uCoord.mPos is 0x4000014).
inline constexpr std::uint32_t kTypeCode = 0xFFF;

// The engine's type names by their code, from its table of them: a run of
// pointers to strings that starts "undefined", "class", "classref", read up to
// the first pointer to no string (re5dx9.exe 0x11AD780, BH6.exe 0x17A6AE0,
// MonsterHunterWorld.exe 0x143FDEF10, read 2026-11-25; in all three the codes
// 1 to 0xD are class, classref, bool, u8, u16, u32, u64, s8, s16, s32, s64,
// f32 and f64, rect is 0x12 and vector3 0x14). The run may go on past the
// engine's own end (re5dx9.exe's into other strings) and a name may come twice
// (MonsterHunterWorld.exe has "bool" at 3 and 75), so a type is taken at its
// name's first place only. Throws when no such run is found, or two are.
inline constexpr std::size_t kMaxTypes = 0x400;
std::vector<std::string> FindTypeNames(const image::Image& img);

// The createProperty slot and the entry's layout, read off uCamera's vtable:
// the slot among its first kPropertySlots, up to the first that is not code,
// whose function registers mTargetPos; the field's address the one distance
// after a name, up to kMaxEntry, that holds a non-zero offset off `this` for
// the most names; the type the one distance short of that holding a code the
// type table names for the most. At least kMinEntries names must agree, and
// mCameraPos must come out a vector3. Read 2026-11-25: slot 3 in all three
// games; the type 4 and the field 0xC after the name in re5dx9.exe and BH6.exe,
// 0x10 and 0x20 in MonsterHunterWorld.exe.
inline constexpr int kPropertySlots = 8, kMinEntries = 3;
inline constexpr std::int32_t kMaxEntry = 0x40;
dti::PropertySchema Learn(const image::Image& img, const dti::Registry& reg);

// Whether a field registered off `this` moved by `add` or `sub` (Resident
// Evil 6's uCoord.mpParent: `add ebx, 40h` on `this`, BH6.exe 0xFA7E68), or
// by a `lea` from a register already moved so (its mParentNo, +0x44), is read
// at its offset. Off, such a field reads as +0x0, as one read through an
// accessor does: Resident Evil 6's uCamera.mAspect is registered the same way
// (+0x48, BH6.exe 0x10980A0) and holds 1.0 while the frame is drawn at the
// window's 16:9 (seen 2026-11-09), so the view takes the window's aspect for it.
enum class Moved { Unread, Read };

// The name the type table gives a field's type `code`, empty when it gives none.
std::string TypeName(const dti::PropertySchema& schema, std::uint32_t code);

// The fields one createProperty registers itself (its parent's call aside).
std::map<std::string, Field> Read(const image::Image& img, std::uintptr_t createProperty, const dti::PropertySchema& schema,
                                  Moved moved = Moved::Unread);

// `name` in `cls` or the classes above it, by their createProperty; nothing
// when none registers it.
std::optional<Field> Find(const image::Image& img, const dti::Registry& reg, const dti::Class& cls, const std::string& name,
                          Moved moved = Moved::Unread);

}  // namespace uht::mtf::props
