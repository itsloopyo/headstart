// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/pe_image.h>

// Decima's own reflection: every class the engine serialises or scripts has a
// static RTTI record in .data, with its name, size, bases, members (name and
// offset) and an in-place constructor. The game keeps no MSVC RTTI for its own
// classes, so this is what names them. Layout as Death Stranding Director's
// Cut lays it out (ds.exe, read in the exe file 2026-11-17):
//
//   +0x04 u8 kind (4 for a class), +0x06 u8 base count, +0x07 u8 member count,
//   +0x14 u32 size, +0x20 constructor (void*, void* object),
//   +0x40 the name, +0x60 the bases, +0x68 the members.
//   A base is 0x10 bytes: its RTTI, then a u32 offset.
//   A member is 0x38 bytes: its type's RTTI (null for a category heading),
//   then a u16 offset at +0x08 and its name at +0x10.
//
// A member's type is a record of its own: a class as above; a primitive
// (kind 0) with its name at +0x10; or a pointer (kind 1) or a container
// (kind 2), each with the type it holds at +0x08 and the record of its kind
// at +0x10, whose +0x00 is the kind's name ("cptr", "Array") and, for a
// pointer, whose +0x08 is a u32 size. An Array's kind record lists its
// accessors: +0x38 the item count (void* type, const void* array) and +0x40
// an item (void* type, const void* array, int index).
//
// Each record is checked on the way in (kind, a name that is the one asked
// for, tables inside the image), so a layout other than this one finds
// nothing and says so rather than reading garbage.
namespace uht::decima::rtti {

struct Class {
    std::uint32_t rva = 0;
    std::string name;
    std::uint32_t size = 0;
};

struct Member {
    std::uint32_t offset = 0;
    // The RVA of the member's type record.
    std::uint32_t type = 0;
};

// Where an Array keeps its item count (an int) and the pointer to its items.
struct ArrayLayout {
    std::uint32_t count = 0, items = 0;
};

class Types {
public:
    // Finds the class records named `names` in `image`. A name the image has
    // no record of is simply not found (Find), so the caller decides. With no
    // names it reads nothing, for NameAt and DerivesFrom alone.
    Types(const cameraunlock::memory::pe::Image& image, const std::vector<std::string>& names);

    std::optional<Class> Find(const std::string& name) const;
    // Find, or throws naming the class.
    Class Require(const std::string& name) const;

    // The offset of member `member` in class `type`, its bases searched too
    // (with their offsets added); throws when neither has it.
    std::uint32_t MemberOffset(const Class& type, const std::string& member) const;
    // The member `member` of the class record at `type`, its bases searched
    // too; throws when neither has it.
    Member MemberOf(std::uint32_t type, const std::string& member) const;
    // The name of the class or primitive record at `rva`, "" when it is neither.
    std::string TypeName(std::uint32_t rva) const;
    // The layout of an Array of pointers, read from the accessors of the
    // container record at `type`; throws when it is not one or they are not
    // shaped as Death Stranding's.
    ArrayLayout ArrayOfPointers(std::uint32_t type) const;
    // Whether `type` is `base` or derives from it.
    bool DerivesFrom(std::uint32_t type, std::uint32_t base) const;
    // The in-place constructor's RVA.
    std::uint32_t Constructor(const Class& type) const;
    // The name of the class record at `rva`, "" when it is none.
    std::string NameAt(std::uint32_t rva) const;

    std::size_t Count() const { return classes_.size(); }

private:
    std::optional<Member> FindMember(std::uint32_t type, const std::string& member, int depth) const;

    const cameraunlock::memory::pe::Image& image_;
    std::map<std::string, Class> classes_;
};

// Where each of `names` sits in .rdata as a whole string (NUL before and
// after), by RVA.
std::map<std::uint32_t, std::string> FindStrings(const cameraunlock::memory::pe::Image& image, const std::vector<std::string>& names);

// The class a vtable's first slot names: slot 0 of a reflected object returns
// its class record, loading the record's address and returning it. Nothing
// when the slot has another shape.
std::optional<std::uint32_t> RecordOfGetter(const std::uint8_t* code, std::uint32_t codeRva);

}  // namespace uht::decima::rtti
