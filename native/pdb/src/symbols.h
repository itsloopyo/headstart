// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// A module's names, read from the PDB its build shipped. Everything a profile
// names (a global, a function, a struct member) is looked up here once at load,
// so a patch that moves code and data still resolves by name.
namespace uht::pdb {

// What a type is, as far as a path cares.
enum class Kind { Void, Bool, Int, UInt, Float, Pointer, Array, Struct, Function, Other };

struct Type {
    std::uint32_t index = 0;  // the PDB's type index, with typedefs and modifiers already followed
    Kind kind = Kind::Other;
    std::uint64_t size = 0;
    std::string name;  // a struct's or a base type's name, for messages
};

// Passed in an integer register, and read as a whole number.
inline bool IsInteger(Kind k) { return k == Kind::Bool || k == Kind::Int || k == Kind::UInt || k == Kind::Pointer; }
// A number, bool or pointer: what a path reads and a hook passes on.
inline bool IsNumber(const Type& t) { return IsInteger(t.kind) || t.kind == Kind::Float; }

struct Member {
    std::string name;
    std::uint64_t offset = 0;
    Type type;
    // A bitfield's first bit and width; 0 width for an ordinary member.
    std::uint32_t bitPosition = 0, bitWidth = 0;
};

struct Symbol {
    std::uintptr_t address = 0;  // in the running module
    bool function = false;
    Type type;                    // the data's type, or the function's signature
};

// The search path Symbols takes for an executable in `exeDir`: that folder,
// then each of `relativeDirs` under it.
std::wstring SearchPath(const std::wstring& exeDir, const std::vector<std::string>& relativeDirs);

class Symbols {
public:
    // Loads the PDB that matches `modulePath`, loaded at `base`, looking in
    // `searchPath` (directories separated by ';'). Throws when there is none or
    // it does not match the build.
    Symbols(const std::wstring& modulePath, std::uintptr_t base, std::uint64_t size, const std::wstring& searchPath);
    ~Symbols();
    Symbols(const Symbols&) = delete;
    Symbols& operator=(const Symbols&) = delete;

    const std::wstring& PdbPath() const { return pdbPath_; }

    // The one symbol of this name, fully qualified ("game::recomputecamera").
    // An overloaded function is named with the types of its arguments,
    // "game::renderavatar(int)" or "game::renderavatar()", spelled as C++
    // spells them without const: whole numbers by size (char, short, int,
    // long long, each maybe unsigned), float, double, bool, an enum or struct
    // by its name, T* and T&. A member function's this is not among them.
    // Throws when there is none or more than one.
    Symbol Find(const std::string& name) const;

    // `of`'s member named `name`, searched through its base classes too.
    // Throws when the type has none.
    Member FindMember(const Type& of, const std::string& name) const;

    // A pointer's or array's element type, a function's return type.
    Type Target(const Type& of) const;
    // An array's element count.
    std::uint64_t Count(const Type& array) const;
    // The value of the member `name` of enum `of`. Throws when `of` is not an
    // enum or has no such member.
    std::int64_t Enumerator(const Type& of, const std::string& name) const;
    // The value of the enumerator `name`, whichever enum it is in, named or
    // not. Throws when no enum has it, or two give it different values.
    std::int64_t Constant(const std::string& name) const;
    // A function signature's parameter types, `this` first for a member function.
    std::vector<Type> Params(const Type& function) const;

private:
    // `t` as Find's argument lists spell it.
    std::string Spell(const Type& t) const;
    // `index` with typedefs and const/volatile followed, described.
    Type Describe(std::uint32_t index) const;
    // FindMember's search of `of` and its bases; nothing when none has `name`.
    std::optional<Member> MemberIn(const Type& of, const std::string& name, const std::wstring& wideName) const;
    // The type index of the type named `name`; nothing when the PDB has none.
    std::optional<std::uint32_t> TypeNamed(const std::string& name) const;
    // Whether what qualifies `qualified` (Class in Class::Method) is a struct or class.
    bool InClass(const std::string& qualified) const;
    std::uint32_t Tag(std::uint32_t index) const;
    bool Info(std::uint32_t index, int what, void* out) const;
    std::vector<std::uint32_t> Children(std::uint32_t index) const;

    void* session_;
    // DbgHelp's options are the process's, not the session's: the game's own, put back when this session ends.
    std::uint32_t gameOptions_;
    std::uint64_t base_;
    std::wstring pdbPath_;
};

}  // namespace uht::pdb
