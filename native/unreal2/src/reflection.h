// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// Unreal Engine 1 and 2 objects as this process holds them, read through a
// layout measured on the running game (calibrate.h), never assumed.
namespace uht::ue2 {

// Reads of this process's memory that answer false for a bad pointer instead
// of faulting. The tests read the objects they build through the same calls.
bool ReadBytes(std::uintptr_t at, void* out, std::size_t size);

template <class T>
T Or0(std::uintptr_t at) {
    T v{};
    return ReadBytes(at, &v, sizeof(T)) ? v : T{};
}

inline std::uintptr_t Ptr(std::uintptr_t at) { return Or0<std::uintptr_t>(at); }

// An incrementally linked module calls and exports through jump thunks.
inline std::uintptr_t Body(std::uintptr_t at) {
    while (*reinterpret_cast<const std::uint8_t*>(at) == 0xE9) at += 5 + *reinterpret_cast<const std::int32_t*>(at + 1);
    return at;
}

// A NUL-terminated UTF-16 or ASCII string of printable ASCII, at most `max`
// characters; empty when it does not read or holds anything else.
std::string Wide(std::uintptr_t at, std::size_t max = 256);
std::string Narrow(std::uintptr_t at, std::size_t max = 256);

struct Layout {
    std::uintptr_t names = 0;    // TArray<FNameEntry*>
    std::int32_t nameText = 0;   // FNameEntry: where the text starts
    bool wideNames = true;       // TCHAR is UTF-16 in these games' Windows builds
    std::uintptr_t objects = 0;  // TArray<UObject*>
    std::int32_t outer = 0, name = 0, cls = 0;                   // UObject
    // An FName is its index alone (4 bytes), or its index and a number (8),
    // which makes "Name_N-1" of a name.
    std::int32_t nameSize = 4;
    std::int32_t next = 0;                                       // UField
    std::int32_t super = 0, children = 0;                        // UStruct
    std::int32_t arrayDim = 0, elementSize = 0, flags = 0, offset = 0;  // UProperty
    // The first field past UProperty: UObjectProperty::PropertyClass,
    // UStructProperty::Struct, UBoolProperty::BitMask, UByteProperty::Enum.
    std::int32_t propertyExtra = 0;
};

// UProperty::PropertyFlags bits that are the same in Unreal Engine 1 and 2.
constexpr std::uint32_t CPF_Parm = 0x80, CPF_OutParm = 0x100, CPF_ReturnParm = 0x400;

struct Property {
    std::uintptr_t at = 0;  // the UProperty
    std::string type;       // its class name: "BoolProperty", "StructProperty", ...
    std::int32_t offset = 0;
    std::int32_t elementSize = 0;
    std::int32_t arrayDim = 1;
    std::uint32_t flags = 0;
};

// How far past a function's parameters its block for ProcessEvent runs.
constexpr std::size_t kParmsSlack = 16;

// `block` zeroed for ProcessEvent to fill, for a function whose parameters
// take `size` bytes; a block kept between calls is not allocated again.
inline void ZeroParms(std::vector<std::uint8_t>& block, std::int32_t size) { block.assign(static_cast<std::size_t>(size) + kParmsSlack, 0); }

inline std::vector<std::uint8_t> ParmsBlock(std::int32_t size) {
    std::vector<std::uint8_t> block;
    ZeroParms(block, size);
    return block;
}

class Reflection {
public:
    explicit Reflection(const Layout& layout) : l_(layout) {}

    const Layout& Offsets() const { return l_; }

    std::int32_t NameCount() const { return Or0<std::int32_t>(l_.names + 4); }
    std::string NameOf(std::int32_t index) const;
    // The index of `name`, compared as the engine does, without regard to
    // case; -1 when the game has no such name.
    std::int32_t FindName(const std::string& name) const;

    std::string Name(std::uintptr_t obj) const;
    std::uintptr_t Class(std::uintptr_t obj) const { return Ptr(obj + l_.cls); }
    std::uintptr_t Outer(std::uintptr_t obj) const { return Ptr(obj + l_.outer); }
    std::uintptr_t Super(std::uintptr_t type) const { return Ptr(type + l_.super); }
    std::string ClassName(std::uintptr_t obj) const { return Name(Class(obj)); }
    // "Package.Outer.Name", as the engine prints a path name.
    std::string PathName(std::uintptr_t obj) const;
    // Whether any class in `obj`'s chain is named `className`, without regard to case.
    bool IsA(std::uintptr_t obj, const std::string& className) const;

    std::int32_t ObjectCount() const { return Or0<std::int32_t>(l_.objects + 4); }
    std::uintptr_t Object(std::int32_t index) const;
    // The first live object named `name` whose class is named `className`; 0 when none is.
    std::uintptr_t FindObject(const std::string& className, const std::string& name) const;

    // A property of `type` or of any struct it extends, looked up once until Forget.
    std::optional<Property> FindProperty(std::uintptr_t type, const std::string& name) const;
    // A function of `cls` or of any class it extends; 0 when there is none.
    std::uintptr_t FindFunction(std::uintptr_t cls, const std::string& name) const;
    // A function's parameters and its return value, in declaration order; kept until Forget.
    const std::vector<std::pair<std::string, Property>>& Parameters(std::uintptr_t function) const;
    // The size of the parameter block ProcessEvent fills for `function`.
    std::int32_t ParmsSize(std::uintptr_t function) const;
    // The bit of its dword a bool property is kept in.
    std::uint32_t BoolMask(const Property& p) const { return Or0<std::uint32_t>(p.at + l_.propertyExtra); }

    // Forgets every class and function it has read; after a level change,
    // when a class can be freed and its memory given to another.
    void Forget() const {
        fields_.clear();
        properties_.clear();
        parameters_.clear();
    }

private:
    const std::vector<std::pair<std::string, Property>>& Fields(std::uintptr_t type) const;
    void IndexNames() const;

    Layout l_;
    mutable std::unordered_map<std::string, std::int32_t> nameIds_;  // lower case
    mutable std::int32_t namesIndexed_ = 0;
    mutable std::unordered_map<std::int32_t, std::string> nameText_;
    mutable std::unordered_map<std::uintptr_t, std::vector<std::pair<std::string, Property>>> fields_;
    // By type, then by the name as asked for: a profile path's step reads one each frame.
    mutable std::unordered_map<std::uintptr_t, std::unordered_map<std::string, std::optional<Property>>> properties_;
    mutable std::unordered_map<std::uintptr_t, std::vector<std::pair<std::string, Property>>> parameters_;
};

}  // namespace uht::ue2
