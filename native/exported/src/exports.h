// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// The names a game's modules export, which is all this backend binds by. An
// engine that exports its C++ classes (Techland's Chrome, GSC's X-Ray) names
// its cameras, levels and settings in the export table of the executable or
// its engine DLL, decorated by MSVC. The decoration says what each one is (a
// variable, a member function, what it returns and takes), so a profile that
// calls the wrong thing is refused at load instead of crashing the game.
namespace uht::exported {

// The width of a pointer in the game's code: the backend is built for the
// game's architecture, so its own.
constexpr std::size_t kPointerSize = sizeof(void*);

// What a value is, as far as a call or a read cares.
enum class Kind { Void, Bool, Int, UInt, Float, Double, Pointer, Value, Other };

struct Type {
    Kind kind = Kind::Other;
    int size = 0;      // bytes, 0 for a class by value
    std::string text;  // as undecorated, for messages
};

// A number an integer register carries.
inline bool IsInteger(Kind k) { return k == Kind::Bool || k == Kind::Int || k == Kind::UInt; }
// What travels in an integer register: a number or a pointer.
inline bool IsWord(Kind k) { return IsInteger(k) || k == Kind::Pointer; }
inline bool IsFloat(Kind k) { return k == Kind::Float || k == Kind::Double; }

// The types of the calls the backend shapes itself, where no export's
// signature gives them.
namespace types {
inline const Type kThis{Kind::Pointer, kPointerSize, "this"};
inline const Type kPtr{Kind::Pointer, kPointerSize, "ptr"};
inline const Type kU32{Kind::UInt, 4, "u32"};
inline const Type kI32{Kind::Int, 4, "i32"};
inline const Type kF32{Kind::Float, 4, "f32"};
inline const Type kBool{Kind::Bool, 1, "bool"};
inline const Type kVoid{Kind::Void, 0, "void"};
}  // namespace types

// A function's signature or a variable's type, from its undecorated name.
struct Signature {
    bool data = false;         // a variable, not a function
    bool member = false;       // a non-static member function: `this` comes first
    Type type;                 // a function's return, a variable's type
    std::vector<Type> params;  // after `this`
};

struct Symbol {
    std::string module;     // the file it is exported from
    std::string decorated;  // as the export table names it
    std::string undecorated;
    std::uintptr_t address = 0;
    Signature sig;
};

// The full undecorated text of a decorated name, and what it says. Throws when
// dbghelp cannot undecorate it or the text is not a variable or a function.
std::string Undecorate(const std::string& decorated);
Signature ParseSignature(const std::string& decorated, const std::string& undecorated);

// `A::B::f` as MSVC begins its decorated name, `?f@B@A@@`; a constructor `A::A`
// as `??0A@@`. Empty for a name this cannot write (an operator, a template).
std::string DecoratedPrefix(const std::string& qualified);

class Exports {
public:
    // Indexes the export table of the image mapped at `base` (laid out at its
    // section addresses: loaded, or mapped from its file).
    void Add(const std::string& module, const cameraunlock::memory::Memory& mem, std::uintptr_t base);

    // `name` is a decorated name, an undecorated C name, or a qualified C++ name
    // ("ILevel::IsLoading", "g_pGameLevel", "CRenderDevice::CRenderDevice"); a
    // qualified name must name exactly one export across every module. Throws
    // with the candidates when it names none or several.
    Symbol Find(const std::string& name) const;
    // Every export `name` names, none or several: a class's constructors.
    std::vector<Symbol> FindAll(const std::string& name) const;

    // The module an address lies in, and its base; empty when none.
    struct ModuleInfo {
        std::string name;
        std::uintptr_t base = 0, end = 0;
        std::uint32_t timestamp = 0;  // the PE header's TimeDateStamp
    };
    const std::vector<ModuleInfo>& Modules() const { return modules_; }
    const ModuleInfo* ModuleOf(std::uintptr_t at) const;

private:
    struct Entry {
        std::size_t module;
        std::uintptr_t address;
    };
    std::vector<ModuleInfo> modules_;
    std::multimap<std::string, Entry> byName_;  // decorated
};

}  // namespace uht::exported
