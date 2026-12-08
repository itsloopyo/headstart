// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// Unreal Engine 3 reflection, 64-bit and 32-bit, with no offset taken from a table. A UE3
// build keeps its names in one flat array whose first sixteen are the
// hard-coded property type names, or in pools (kNamePools), keeps its native
// classes as static objects in the image or allocated and listed in its object
// array, and declares UObject's own Outer, Name and Class as script
// properties of Core.Object. Calibration measures each layout offset and then
// checks it against those declarations, so a build that packs its fields to 4
// bytes (Thief, Mass Effect) is read as readily as one that does not.
// The name and class anchors follow dishonored-headtracking
// src/runtime_discovery.cpp:186-356, which does the same at fixed x86 offsets.
namespace uht::ue3 {

// A build that keeps its names in pools of packed entries rather than an
// array of pointers to them (Mass Effect Legendary Edition, all three games):
// kNamePools pointers to the pools, then each pool's size in bytes as an
// int32. A name's index is its entry's byte offset in its pool, the pool's
// number in the top kNamePoolShift bits. An entry is a 4-byte hash and flags,
// an 8-byte hash chain link and the text with its NUL, ASCII or, with
// kNamePoolWide in the first word, UTF-16 (FName's ToString tests that bit
// before it reads the text as wide, and the allocator sizes an entry 12 plus
// one or two bytes a character with the NUL: MassEffect1.exe, RVA 0xd6280 and
// 0xddcce). The next entry follows at once. Pool 0 is baked into the image,
// sorted, with None first.
inline constexpr int kNamePools = 8;
inline constexpr int kNamePoolShift = 29;
inline constexpr std::int32_t kNamePoolText = 0xC;
inline constexpr std::uint32_t kNamePoolWide = 0x40000000;

struct Layout {
    std::uintptr_t names = 0;  // TArray<FNameEntry*>, or with namePools the pool table
    bool namePools = false;
    std::int32_t nameIndex = 0;  // FNameEntry: its index << 1, bit 0 set for a UTF-16 name
    std::int32_t nameText = 0;
    std::uintptr_t objects = 0;  // TArray<UObject*>
    std::int32_t objectIndex = 0, outer = 0, name = 0, cls = 0;  // UObject
    std::int32_t next = 0;                                       // UField
    std::int32_t super = 0, children = 0, propertiesSize = 0;    // UStruct
    std::int32_t arrayDim = 0, elementSize = 0, offset = 0;      // UProperty
    // PropertiesSize, ElementSize and Offset are 16 bits wide, each sharing a
    // word with another field (Rocksteady's Arkham City build).
    bool shortSizes = false;
    // UStruct::PropertiesSize alone is 16 bits wide, sharing its word with
    // another field, while ElementSize and Offset are 32 (Aliens: Colonial
    // Marines). Never set with shortSizes, which already covers it.
    bool shortPropertiesSize = false;
    // The first field past UProperty: UObjectProperty::PropertyClass,
    // UStructProperty::Struct, UArrayProperty::Inner, UBoolProperty::BitMask.
    std::int32_t propertyExtra = 0;
};

struct Calibration {
    std::optional<Layout> layout;
    std::string why;
    // The engine has not loaded what calibration reads yet (a game still on
    // its splash screen); worth asking again.
    bool retry = false;
};

Calibration Calibrate(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module);

struct Property {
    std::uintptr_t at = 0;  // the UProperty
    std::string type;       // its class name: "BoolProperty", "ObjectProperty", ...
    std::int32_t offset = 0;
    std::int32_t elementSize = 0;
    std::int32_t arrayDim = 1;
};

// Reads through a calibrated layout. Lookups are cached, so after Install it is
// for the game thread only.
class Reflection {
public:
    Reflection(const cameraunlock::memory::Memory& mem, const Layout& layout) : mem_(mem), l_(layout) {}

    const cameraunlock::memory::Memory& Mem() const { return mem_; }
    const Layout& Offsets() const { return l_; }

    std::string NameOf(std::int32_t index) const;
    // The index of `name`, compared as the engine does, without regard to
    // case; -1 when the build has no such name.
    std::int32_t FindName(const std::string& name) const;

    std::string Name(std::uintptr_t obj) const;
    std::uintptr_t Class(std::uintptr_t obj) const { return mem_.Ptr(obj + l_.cls); }
    std::uintptr_t Outer(std::uintptr_t obj) const { return mem_.Ptr(obj + l_.outer); }
    std::uintptr_t Super(std::uintptr_t type) const { return mem_.Ptr(type + l_.super); }
    std::string ClassName(std::uintptr_t obj) const { return Name(Class(obj)); }
    // Whether any class in `obj`'s chain is named `className`.
    bool IsA(std::uintptr_t obj, std::string_view className) const;

    std::int32_t ObjectCount() const { return mem_.Or0<std::int32_t>(l_.objects + sizeof(std::uintptr_t)); }
    std::uintptr_t Object(std::int32_t index) const;

    // A property of `type` or of any struct it extends.
    std::optional<Property> FindProperty(std::uintptr_t type, const std::string& name) const;
    // A UFunction of `cls` or of any class it extends; 0 when there is none.
    std::uintptr_t FindFunction(std::uintptr_t cls, const std::string& name) const;
    // The module whose code a function to be called must run in; until it is
    // given, FindCallable finds nothing.
    void UseCode(const cameraunlock::memory::ModuleMap& code) { code_ = &code; }
    // A function of `cls` that can be called through ProcessEvent: one that
    // carries a pointer into the module's code past what every UStruct has
    // (UFunction::Func: the native's exec, or ProcessInternal for a script
    // function). A build that cooked a native out keeps its UFunction with no
    // code, and calling it jumps to 0 (Arkham City's GetBoneName). 0 with
    // `why` otherwise.
    std::uintptr_t FindCallable(std::uintptr_t cls, const std::string& name, std::string& why) const;
    // The code a function FindCallable gave runs (its native's exec), or 0 with `why`.
    std::uintptr_t CodeOf(std::uintptr_t function, std::string& why) const;
    // A function's parameter block size.
    std::int32_t PropertiesSize(std::uintptr_t type) const {
        return l_.shortPropertiesSize ? mem_.Or0<std::uint16_t>(type + l_.propertiesSize) : Size(type + l_.propertiesSize);
    }
    // An ElementSize or Offset, at the width the build keeps them.
    std::int32_t Size(std::uintptr_t at) const {
        return l_.shortSizes ? mem_.Or0<std::uint16_t>(at) : mem_.Or0<std::int32_t>(at);
    }
    // What an object, class, struct or array property refers to.
    std::uintptr_t Extra(const Property& p) const { return mem_.Ptr(p.at + l_.propertyExtra); }
    // A bool property's mask, which must be a single bit.
    std::optional<std::uint32_t> BoolMask(const Property& p) const;
    // The value of `entry` in the enum a byte property is declared with
    // (the property's enum object): its place among the UEnum's names, matched
    // without regard to case. nullopt with `why` otherwise.
    std::optional<std::uint8_t> EnumValue(const Property& p, std::string_view entry, std::string& why) const;

private:
    void IndexNames() const;

    // The C++ sizes of Core's classes `base` and `derived` (0 for one not found).
    void CoreSizes(std::string_view base, std::string_view derived, std::int32_t& from, std::int32_t& to) const;
    // Where a UFunction's own fields lie: past UStruct, within UFunction.
    bool FunctionFields(std::int32_t& from, std::int32_t& to) const;
    bool FuncOffset(std::int32_t& at, std::string& why) const;
    // Whether `obj`'s name is `want`, without regard to case, read in place
    // where it can be: IsA asks this of every class up a chain each frame.
    bool NameIs(std::uintptr_t obj, std::string_view want) const;

    const cameraunlock::memory::Memory& mem_;
    Layout l_;
    const cameraunlock::memory::ModuleMap* code_ = nullptr;
    mutable std::int32_t functionFrom_ = -1, functionTo_ = -1;
    mutable std::int32_t enumFrom_ = -1, enumTo_ = -1;
    // Where a UFunction keeps its code (Func): -1 not looked for yet, -2 not found.
    mutable std::int32_t funcAt_ = -1;
    mutable std::string funcWhy_;
    mutable std::unordered_map<std::string, std::int32_t> nameIds_;  // lower case
    mutable std::int32_t namesIndexed_ = 0;
    // With name pools, the pool and offset IndexNames has read up to.
    mutable std::int32_t poolIndexed_ = 0, poolOffsetIndexed_ = 0;
    mutable std::unordered_map<std::int32_t, std::string> nameText_;
    // By type: its object index and its properties.
    mutable std::unordered_map<std::uintptr_t, std::pair<std::int32_t, std::vector<std::pair<std::string, Property>>>> props_;
};

}  // namespace uht::ue3
