// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// The engine's own type information. An id Tech 5 build carries a table of
// classTypeInfo records, one per class or struct, each naming the class, its
// superclass, its size and a list of its fields with their types, byte
// offsets and sizes. Everything this backend knows
// about a class layout is read from it, so no offset is pinned to a build.
//
// Layouts, measured in Wolfenstein: The New Order's Steam and Game Pass images
// (as wolfenstein-the-new-order-headtracking measured them) and
// a live Dishonored 2 (Void) image:
//   record, in writable data, 0x38 bytes in one array (Wolfenstein) or 0x40
//   bytes in many filled by static initialisers (Void):
//     +0x00 const char* name   +0x08 const char* superclass ("" for none)
//     +0x10 size (0xFFFFFFFF for an opaque type)   +0x20 always 0
//     +0x28 the field table, or null
//   id Tech 6 (DOOM 2016's DOOMx64.exe, w-idtech2 2026-11-04) moves the
//   table up one slot: +0x18 always 0, +0x20 the field table, +0x28 0.
//   Wolfenstein II (NewColossus_x64vk.exe) has the id Tech 5 layout with a
//   pointer at +0x18, its records in constant data, not writable, and its
//   field entries 0x50 apart.
//   Indiana Jones and the Great Circle (TheGreatCircle.exe) has id Tech 6's
//   layout with a pointer at +0x28, its records in constant data, its field
//   entries 0x48 apart.
//   DOOM: The Dark Ages (DOOMTheDarkAges.exe) has 0x40-byte records in
//   writable data: the size at +0x18, a zero at +0x20, the table at +0x28, a
//   pointer at +0x30, its field entries 0x58 apart.
//   Wolfenstein's strings are the module's literals; Void's are heap copies.
//   field, 0x48 bytes (0x50 in Wolfenstein II, 0x58 in DOOM: The Dark Ages),
//   the table ending at a null type:
//     +0x00 const char* type   +0x08 const char* declarator ("*", "**", "[4]")
//     +0x10 const char* name   +0x18 int32 offset   +0x1C int32 size
namespace uht::idt {

struct Field {
    std::string type;
    std::string declarator;
    std::string name;
    std::int32_t offset = 0;
    std::int32_t size = 0;

    // How many pointers the declarator adds: "*" is one.
    int Pointers() const;
};

struct ClassInfo {
    std::string name;
    std::string super;
    std::uint64_t size = 0;
    std::vector<Field> fields;
};

class TypeInfo {
public:
    static constexpr std::size_t kFieldSize = 0x48;
    static constexpr std::size_t kFieldSizeWide = 0x50;  // Wolfenstein II
    static constexpr std::size_t kFieldSizeWider = 0x58;  // DOOM: The Dark Ages

    // Reads every record in the module's writable data, or in its constant
    // data when the writable data holds none naming one of `seeds`, the first
    // seed first in each layout. Every id Tech 5 and 6 build has a
    // renderView_t record; Indiana Jones and the Great Circle has none (it is
    // only ever a field's type there), so a reader of that game names another
    // class it has. Nothing when no seed record is found or none's field
    // table measures, and `why` says which.
    static std::optional<TypeInfo> Find(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::string& why,
                                        const std::vector<std::string>& seeds = {"renderView_t"});

    // Tables of these classes and no seed, as a test builds them.
    static TypeInfo Of(std::vector<ClassInfo> classes);

    const ClassInfo* Class(const std::string& name) const;

    // `name` declared in `cls` or a superclass; `in` is told the class it is in.
    const Field* FindField(const std::string& cls, const std::string& name, const ClassInfo** in = nullptr) const;

    // Whether `cls` is `base` or derives from it.
    bool DerivesFrom(const std::string& cls, const std::string& base) const;

    // Hands `fn` the class `cls` and then each superclass in turn until it
    // returns true, which this then returns. A chain longer than the table is
    // a cycle and ends there.
    template <class Fn>
    bool AnyInChain(const ClassInfo* cls, Fn&& fn) const {
        std::size_t depth = 0;
        for (const ClassInfo* c = cls; c && depth <= classes_.size(); c = Class(c->super), ++depth) {
            if (fn(*c)) return true;
            if (c->super.empty()) break;
        }
        return false;
    }

    template <class Fn>
    void ForEach(Fn&& fn) const {
        for (const auto& [name, c] : classes_) fn(c);
    }

    std::size_t Count() const { return classes_.size(); }
    // The record naming the seed.
    std::uintptr_t Seed() const { return seed_; }

private:
    std::unordered_map<std::string, ClassInfo> classes_;
    std::uintptr_t seed_ = 0;
};

// A one-bit bool bitfield of a class in the type tables: the byte it sits in
// and its bit there. The tables give a bitfield offset 0 and its width
// negated as its size; a run of bools packs from the end of the field before
// it, a byte at a time, the first bool in the lowest bit
// (DOOMx64vk.exe idRenderModelParms: viewOriented is the sixteenth bool after
// modelDepthHack, the top bit of +0x89, which the model matrix builder tests
// with cmp byte ptr [parms + 0x89], 0x80). Nothing when `name` is not a bool
// in a run of one-bit bools.
struct Bit {
    std::int32_t byte = 0;
    std::uint8_t mask = 0;
};
std::optional<Bit> BitfieldBool(const ClassInfo& cls, const std::string& name);

// Where an idList keeps its storage pointer and its count (its fields named
// list and num in the type tables), read off every idList and idListBase
// record in the tables, which have to agree (each has list +0 and num +8 in
// Wolfenstein: The New Order, Wolfenstein II, DOOM Eternal, Indiana Jones and
// the Great Circle and DOOM: The Dark Ages). Nothing when no record gives
// both or two disagree, and `why` says so.
struct ListLayout {
    std::int32_t data = 0;
    std::int32_t num = 0;
};
std::optional<ListLayout> ListLayoutOf(const TypeInfo& types, std::string& why);

}  // namespace uht::idt
