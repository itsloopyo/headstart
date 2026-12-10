// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "symbols.h"

#include <Windows.h>

#include <DbgHelp.h>
#include <oaidl.h>

#include <atomic>
#include <optional>
#include <stdexcept>
#include <utility>

#include "profile_shared.h"
#include "wine_host.h"

namespace uht::pdb {
namespace {

// SymTagEnum and BasicType from cvconst.h, which ships with DIA rather than the
// Windows SDK.
enum Tag : DWORD {
    kFunction = 5,
    kData = 7,
    kUdt = 11,
    kEnum = 12,
    kFunctionType = 13,
    kPointerType = 14,
    kArrayType = 15,
    kBaseType = 16,
    kTypedef = 17,
    kBaseClass = 18,
    kFunctionArgType = 20,
};
enum BaseType : DWORD {
    btVoid = 1,
    btChar = 2,
    btWChar = 3,
    btInt = 6,
    btUInt = 7,
    btFloat = 8,
    btBool = 10,
    btLong = 13,
    btULong = 14,
    btChar16 = 30,
    btChar32 = 31,
    btChar8 = 32,
};

using ::uht::profile::Narrow;

std::wstring Widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string Win32(const char* what) { return std::string(what) + " (win32 " + std::to_string(GetLastError()) + ")"; }

// DbgHelp keys its state on the handle it is given and the game may run its own
// session (Red Eclipse links DbgHelp for its crash reports), so each Symbols takes a
// value of its own that is never a real process handle. Every module is loaded
// from its file, so the handle is never read through.
std::atomic<std::uintptr_t> g_nextSession{0x55485450};  // 'UHTP'

// A game under Proton reads its PDB through Wine's dbghelp, which answers less than Windows'.
bool UnderWine() {
    static const bool wine = wine_host::HostSystem().has_value();
    return wine;
}

// What Wine's dbghelp leaves out of a PDB's types, said where it makes a lookup fail.
constexpr const char* kWineMembers =
    " (under Wine, whose dbghelp lists no base classes and leaves some structs without their members)";
constexpr const char* kWineEnums = " (under Wine, whose dbghelp leaves out enums with no name)";

}  // namespace

std::wstring SearchPath(const std::wstring& exeDir, const std::vector<std::string>& relativeDirs) {
    std::wstring out = exeDir;
    for (const std::string& rel : relativeDirs) out += L";" + exeDir + L"\\" + Widen(rel);
    return out;
}

Symbols::Symbols(const std::wstring& modulePath, std::uintptr_t base, std::uint64_t size, const std::wstring& searchPath)
    : session_(reinterpret_cast<void*>(g_nextSession.fetch_add(1))), gameOptions_(SymGetOptions()), base_(base) {
    // Local directories only: no symbol server, so nothing is fetched over the
    // network, and a PDB that does not match the build is never taken.
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_NO_PROMPTS | SYMOPT_EXACT_SYMBOLS | SYMOPT_FAIL_CRITICAL_ERRORS);
    if (!SymInitializeW(session_, searchPath.c_str(), FALSE)) {
        const std::string why = Win32("SymInitialize failed");
        SymSetOptions(gameOptions_);
        throw std::runtime_error(why);
    }
    if (!SymLoadModuleExW(session_, nullptr, modulePath.c_str(), nullptr, base, static_cast<DWORD>(size), nullptr, 0)) {
        const std::string why = Win32("SymLoadModuleEx failed");
        SymCleanup(session_);
        SymSetOptions(gameOptions_);
        throw std::runtime_error(why);
    }
    IMAGEHLP_MODULEW64 info{};
    info.SizeOfStruct = sizeof(info);
    if (!SymGetModuleInfoW64(session_, base, &info) || info.SymType != SymPdb || info.PdbUnmatched) {
        SymCleanup(session_);
        SymSetOptions(gameOptions_);
        throw std::runtime_error("no PDB matching " + Narrow(modulePath) + " in " + Narrow(searchPath));
    }
    pdbPath_ = info.LoadedPdbName;
}

Symbols::~Symbols() {
    SymCleanup(session_);
    SymSetOptions(gameOptions_);
}

bool Symbols::Info(std::uint32_t index, int what, void* out) const {
    return SymGetTypeInfo(session_, base_, index, static_cast<IMAGEHLP_SYMBOL_TYPE_INFO>(what), out) != FALSE;
}

std::uint32_t Symbols::Tag(std::uint32_t index) const {
    DWORD tag = 0;
    if (!Info(index, TI_GET_SYMTAG, &tag)) throw std::runtime_error(Win32("type tag unreadable"));
    return tag;
}

std::vector<std::uint32_t> Symbols::Children(std::uint32_t index) const {
    DWORD count = 0;
    if (!Info(index, TI_GET_CHILDRENCOUNT, &count) || count == 0) return {};
    std::vector<ULONG> storage(sizeof(TI_FINDCHILDREN_PARAMS) / sizeof(ULONG) + count);
    auto* params = reinterpret_cast<TI_FINDCHILDREN_PARAMS*>(storage.data());
    params->Count = count;
    if (!Info(index, TI_FINDCHILDREN, params)) throw std::runtime_error(Win32("type children unreadable"));
    return {params->ChildId, params->ChildId + count};
}

Type Symbols::Describe(std::uint32_t index) const {
    DWORD tag = Tag(index);
    while (tag == kTypedef) {
        DWORD next = 0;
        if (!Info(index, TI_GET_TYPEID, &next)) throw std::runtime_error(Win32("typedef target unreadable"));
        index = next;
        tag = Tag(index);
    }
    Type t;
    t.index = index;
    ULONG64 length = 0;
    Info(index, TI_GET_LENGTH, &length);
    t.size = length;
    WCHAR* name = nullptr;
    if (Info(index, TI_GET_SYMNAME, &name) && name) {
        t.name = Narrow(name);
        LocalFree(name);
    }
    switch (tag) {
        case kBaseType: {
            DWORD bt = 0;
            Info(index, TI_GET_BASETYPE, &bt);
            switch (bt) {
                case btVoid: t.kind = Kind::Void, t.name = "void"; break;
                case btBool: t.kind = Kind::Bool, t.name = "bool"; break;
                case btFloat: t.kind = Kind::Float, t.name = t.size == 8 ? "double" : "float"; break;
                case btUInt: case btULong: case btChar8: case btChar16: case btChar32: case btWChar:
                    t.kind = Kind::UInt, t.name = "uint" + std::to_string(t.size * 8); break;
                case btInt: case btLong: case btChar:
                    t.kind = Kind::Int, t.name = "int" + std::to_string(t.size * 8); break;
                default: t.kind = Kind::Other, t.name = "base type " + std::to_string(bt); break;
            }
            break;
        }
        case kEnum: t.kind = Kind::Int; break;
        case kPointerType: t.kind = Kind::Pointer, t.name = "pointer"; break;
        case kArrayType: t.kind = Kind::Array, t.name = "array"; break;
        case kUdt: t.kind = Kind::Struct; break;
        case kFunctionType: t.kind = Kind::Function, t.name = "function"; break;
        default: t.kind = Kind::Other, t.name = "symtag " + std::to_string(tag); break;
    }
    return t;
}

namespace {

std::string Trim(const std::string& s) {
    const std::size_t first = s.find_first_not_of(" \t");
    if (first == std::string::npos) return {};
    return s.substr(first, s.find_last_not_of(" \t") + 1 - first);
}

// "unsigned  int *" as "unsigned int*": runs of spaces as one, and none before * or &.
std::string Squeeze(const std::string& s) {
    std::string out;
    for (const char c : Trim(s)) {
        if (c == ' ' || c == '\t') {
            if (!out.empty() && out.back() != ' ') out += ' ';
            continue;
        }
        if ((c == '*' || c == '&') && !out.empty() && out.back() == ' ') out.pop_back();
        out += c;
    }
    return out;
}

// "game::renderavatar(int)" as the name and the argument types; no list for a
// name without one.
std::pair<std::string, std::optional<std::vector<std::string>>> SplitSignature(const std::string& name) {
    const std::size_t open = name.find('(');
    if (open == std::string::npos) return {name, std::nullopt};
    if (name.back() != ')' || name.find('(', open + 1) != std::string::npos || name.find(')') != name.size() - 1)
        throw std::runtime_error(name + ": an argument list is the types in one pair of brackets at the end, as in f(int, float)");
    std::vector<std::string> types;
    const std::string inside = Trim(name.substr(open + 1, name.size() - open - 2));
    for (std::size_t at = 0; !inside.empty();) {
        const std::size_t comma = inside.find(',', at);
        const std::string type = Squeeze(inside.substr(at, comma == std::string::npos ? std::string::npos : comma - at));
        if (type.empty()) throw std::runtime_error(name + ": an argument type is missing");
        types.push_back(type);
        if (comma == std::string::npos) break;
        at = comma + 1;
    }
    const std::string base = Trim(name.substr(0, open));
    if (base.empty()) throw std::runtime_error(name + ": the argument list follows a function's name");
    return {base, std::move(types)};
}

std::string Joined(const std::vector<std::string>& types) {
    std::string out;
    for (const std::string& t : types) out += (out.empty() ? "" : ", ") + t;
    return "(" + out + ")";
}

}  // namespace

std::string Symbols::Spell(const Type& t) const {
    switch (t.kind) {
        case Kind::Int:
        case Kind::UInt: {
            if (Tag(t.index) == kEnum) return t.name;
            const std::string sign = t.kind == Kind::UInt ? "unsigned " : "";
            switch (t.size) {
                case 1: return sign + "char";
                case 2: return sign + "short";
                case 4: return sign + "int";
                case 8: return sign + "long long";
                default: return t.name;
            }
        }
        case Kind::Pointer: {
            BOOL reference = FALSE;
            if (!Info(t.index, TI_GET_IS_REFERENCE, &reference)) {
                if (UnderWine())
                    throw std::runtime_error("under Wine, dbghelp does not say whether a pointer is a reference, so a function "
                                             "cannot be picked by an argument list with a pointer in it");
                throw std::runtime_error(Win32("whether a pointer type is a reference is unreadable"));
            }
            return Spell(Target(t)) + (reference ? "&" : "*");
        }
        default: return t.name;
    }
}

Symbol Symbols::Find(const std::string& name) const {
    const auto [base, wanted] = SplitSignature(name);
    struct Hits {
        std::vector<SYMBOL_INFOW> all;
    } hits;
    const auto collect = [](PSYMBOL_INFOW info, ULONG, PVOID ctx) -> BOOL {
        auto* h = static_cast<Hits*>(ctx);
        // The same address listed twice is one thing (a public record beside
        // the global's own); one with a type wins.
        for (SYMBOL_INFOW& seen : h->all) {
            if (seen.Address != info->Address) continue;
            if (!seen.TypeIndex && info->TypeIndex) seen = *info;
            return TRUE;
        }
        h->all.push_back(*info);
        return TRUE;
    };
    if (!SymEnumSymbolsW(session_, base_, Widen(base).c_str(), collect, &hits))
        throw std::runtime_error(Win32(("looking up " + base + " failed").c_str()));
    if (hits.all.empty()) throw std::runtime_error("the PDB has no symbol " + base);
    // Wine's dbghelp gives a member function no this pointer, so its arguments would read one
    // short. A function named in a class is refused there, static or not.
    if (UnderWine()) {
        bool function = false;
        for (const SYMBOL_INFOW& hit : hits.all) function = function || hit.Tag == kFunction;
        if (function && base.find_first_of("*?") != std::string::npos)
            throw std::runtime_error(base + " names functions by a pattern, and under Wine, dbghelp does not say whether one "
                                     "takes a this pointer, so their arguments cannot be read");
        if (function && InClass(base))
            throw std::runtime_error(base + " is a member of a class, and under Wine, dbghelp does not say whether it takes a "
                                     "this pointer, so its arguments cannot be read");
    }
    if (wanted) {
        std::vector<SYMBOL_INFOW> matching;
        std::string seen;
        for (const SYMBOL_INFOW& hit : hits.all) {
            if (hit.Tag != kFunction || !hit.TypeIndex) continue;
            const Type fn = Describe(hit.TypeIndex);
            std::vector<Type> params = Params(fn);
            DWORD self = 0;
            if (Info(fn.index, TI_GET_OBJECTPOINTERTYPE, &self)) params.erase(params.begin());
            std::vector<std::string> spelled;
            for (std::size_t i = 0; i < params.size(); ++i) {
                // Wine cannot spell a pointer (Spell refuses), but no pointer is the plain type asked for.
                const bool askedPointer = i < wanted->size() && ((*wanted)[i].back() == '*' || (*wanted)[i].back() == '&');
                spelled.push_back(UnderWine() && params[i].kind == Kind::Pointer && !askedPointer ? "a pointer" : Spell(params[i]));
            }
            seen += (seen.empty() ? "" : ", ") + base + Joined(spelled);
            if (spelled == *wanted) matching.push_back(hit);
        }
        if (matching.empty())
            throw std::runtime_error("the PDB has no function " + base + Joined(*wanted) +
                                     (seen.empty() ? "" : "; it has " + seen));
        hits.all = std::move(matching);
    }
    if (hits.all.size() > 1)
        throw std::runtime_error("the PDB has " + std::to_string(hits.all.size()) + " symbols named " + name +
                                 (wanted ? "" : "; name the one meant by its namespace or class, or a function by its argument types"));
    const SYMBOL_INFOW& s = hits.all.front();
    Symbol out;
    out.address = static_cast<std::uintptr_t>(s.Address);
    out.function = s.Tag == kFunction;
    if (!s.TypeIndex) throw std::runtime_error(name + " is in the PDB's public table only, with no type");
    out.type = Describe(s.TypeIndex);
    return out;
}

Member Symbols::FindMember(const Type& of, const std::string& name) const {
    if (of.kind != Kind::Struct) throw std::runtime_error("cannot take member " + name + " of " + of.name + ", which is not a struct");
    if (std::optional<Member> m = MemberIn(of, name, Widen(name))) return *m;
    throw std::runtime_error(of.name + " has no member " + name + (UnderWine() ? kWineMembers : ""));
}

bool Symbols::InClass(const std::string& qualified) const {
    // The last :: outside template arguments and before any operator's name, so neither
    // Foo::Bar<ns::T> nor Foo::operator ns::X* is split inside what follows Foo.
    const std::size_t op = qualified.find("operator");
    const std::size_t end = op == std::string::npos ? qualified.size() : op;
    std::size_t last = std::string::npos;
    int depth = 0;
    for (std::size_t i = 0; i + 1 < end; ++i) {
        if (qualified[i] == '<') ++depth;
        if (qualified[i] == '>') --depth;
        if (depth == 0 && qualified.compare(i, 2, "::") == 0) last = i;
    }
    if (last == std::string::npos) return false;
    struct Search {
        std::wstring name;
        bool found = false;
    } search{Widen(qualified.substr(0, last))};
    const auto match = [](PSYMBOL_INFOW info, ULONG, PVOID context) -> BOOL {
        auto* s = static_cast<Search*>(context);
        s->found = s->found || (info->Tag == kUdt && s->name == info->Name);
        return TRUE;
    };
    if (!SymEnumTypesW(session_, base_, match, &search)) throw std::runtime_error(Win32("the PDB's types do not list"));
    return search.found;
}

std::optional<std::uint32_t> Symbols::TypeNamed(const std::string& name) const {
    // Wine's dbghelp exports SymGetTypeFromNameW as a stub that ends the process when it is
    // called, so a game under Proton takes the ANSI SymGetTypeFromName, which Wine implements.
    if (UnderWine()) {
        std::vector<ULONG64> storage((sizeof(SYMBOL_INFO) + MAX_SYM_NAME + sizeof(ULONG64) - 1) / sizeof(ULONG64));
        auto* info = reinterpret_cast<SYMBOL_INFO*>(storage.data());
        info->SizeOfStruct = sizeof(SYMBOL_INFO);
        info->MaxNameLen = MAX_SYM_NAME;
        if (!SymGetTypeFromName(session_, base_, name.c_str(), info)) return std::nullopt;
        return info->TypeIndex;
    }
    SYMBOL_INFOW info{};
    info.SizeOfStruct = sizeof(info);
    if (!SymGetTypeFromNameW(session_, base_, Widen(name).c_str(), &info)) return std::nullopt;
    return info.TypeIndex;
}

std::optional<Member> Symbols::MemberIn(const Type& of, const std::string& name, const std::wstring& wideName) const {
    std::vector<std::uint32_t> children = Children(of.index);
    if (children.empty() && !of.name.empty()) {
        // A forward reference: the definition is a type of its own.
        if (const std::optional<std::uint32_t> definition = TypeNamed(of.name)) children = Children(Describe(*definition).index);
    }
    // The struct's own members first, then its bases', as C++ looks a name up.
    std::vector<std::uint32_t> bases;
    for (const std::uint32_t child : children) {
        const DWORD tag = Tag(child);
        if (tag == kBaseClass) bases.push_back(child);
        if (tag != kData) continue;
        WCHAR* childName = nullptr;
        if (!Info(child, TI_GET_SYMNAME, &childName) || !childName) continue;
        const bool match = wideName == childName;
        LocalFree(childName);
        if (!match) continue;
        DWORD offset = 0, type = 0;
        // A static member has no offset; it is a global of its own.
        if (!Info(child, TI_GET_OFFSET, &offset))
            throw std::runtime_error(of.name + "::" + name + " is static; name it as the global " + of.name + "::" + name);
        if (!Info(child, TI_GET_TYPEID, &type)) throw std::runtime_error(Win32((of.name + "::" + name + " has no type").c_str()));
        Member m;
        m.name = name;
        m.offset = offset;
        m.type = Describe(type);
        DWORD bit = 0;
        if (Info(child, TI_GET_BITPOSITION, &bit)) {
            ULONG64 width = 0;
            Info(child, TI_GET_LENGTH, &width);
            m.bitPosition = bit;
            m.bitWidth = static_cast<std::uint32_t>(width);
        }
        return m;
    }
    for (const std::uint32_t base : bases) {
        DWORD baseType = 0, offset = 0;
        if (!Info(base, TI_GET_TYPEID, &baseType) || !Info(base, TI_GET_OFFSET, &offset)) continue;
        if (std::optional<Member> m = MemberIn(Describe(baseType), name, wideName)) {
            m->offset += offset;
            return m;
        }
    }
    return std::nullopt;
}

namespace {

std::int64_t VariantInteger(const VARIANT& v, const std::string& what) {
    switch (v.vt) {
        case VT_I1: return v.cVal;
        case VT_I2: return v.iVal;
        case VT_I4: return v.lVal;
        case VT_INT: return v.intVal;
        case VT_I8: return v.llVal;
        case VT_UI1: return v.bVal;
        case VT_UI2: return v.uiVal;
        case VT_UI4: return v.ulVal;
        case VT_UINT: return v.uintVal;
        case VT_UI8: return static_cast<std::int64_t>(v.ullVal);
        default: throw std::runtime_error(what + "'s value is of variant type " + std::to_string(v.vt));
    }
}

}  // namespace

std::int64_t Symbols::Enumerator(const Type& of, const std::string& name) const {
    if (Tag(of.index) != kEnum) throw std::runtime_error(of.name + " is not an enum, so it has no member " + name);
    const std::wstring wide = Widen(name);
    for (const std::uint32_t child : Children(of.index)) {
        WCHAR* childName = nullptr;
        if (!Info(child, TI_GET_SYMNAME, &childName) || !childName) continue;
        const bool match = wide == childName;
        LocalFree(childName);
        if (!match) continue;
        VARIANT v{};
        if (!Info(child, TI_GET_VALUE, &v)) throw std::runtime_error(Win32((of.name + "::" + name + " has no value").c_str()));
        return VariantInteger(v, of.name + "::" + name);
    }
    throw std::runtime_error(of.name + " has no member " + name);
}

std::int64_t Symbols::Constant(const std::string& name) const {
    std::vector<std::uint32_t> enums;
    const auto collect = [](PSYMBOL_INFOW info, ULONG, PVOID context) -> BOOL {
        if (info->Tag == kEnum) static_cast<std::vector<std::uint32_t>*>(context)->push_back(info->TypeIndex);
        return TRUE;
    };
    if (!SymEnumTypesW(session_, base_, collect, &enums)) throw std::runtime_error(Win32("the PDB's types do not list"));
    const std::wstring wide = Widen(name);
    std::optional<std::int64_t> found;
    for (const std::uint32_t e : enums) {
        for (const std::uint32_t child : Children(e)) {
            WCHAR* childName = nullptr;
            if (!Info(child, TI_GET_SYMNAME, &childName) || !childName) continue;
            const bool match = wide == childName;
            LocalFree(childName);
            if (!match) continue;
            VARIANT v{};
            if (!Info(child, TI_GET_VALUE, &v)) throw std::runtime_error(Win32((name + " has no value").c_str()));
            const std::int64_t value = VariantInteger(v, name);
            // A header's enum is listed once per object file that uses it.
            if (found && *found != value)
                throw std::runtime_error("enumerator " + name + " is " + std::to_string(*found) + " in one enum and " +
                                         std::to_string(value) + " in another");
            found = value;
        }
    }
    if (!found) throw std::runtime_error("no enum in the PDB has a member " + name + (UnderWine() ? kWineEnums : ""));
    return *found;
}

Type Symbols::Target(const Type& of) const {
    DWORD target = 0;
    if (!Info(of.index, TI_GET_TYPEID, &target)) throw std::runtime_error(Win32((of.name + " has no target type").c_str()));
    return Describe(target);
}

std::uint64_t Symbols::Count(const Type& array) const {
    DWORD count = 0;
    if (!Info(array.index, TI_GET_COUNT, &count)) throw std::runtime_error(Win32("array length unreadable"));
    return count;
}

std::vector<Type> Symbols::Params(const Type& function) const {
    if (function.kind != Kind::Function) throw std::runtime_error(function.name + " is not a function");
    std::vector<Type> out;
    // A member function's this pointer comes first and is not among its
    // arguments; a static member function has none.
    DWORD self = 0;
    if (Info(function.index, TI_GET_OBJECTPOINTERTYPE, &self)) out.push_back(Describe(self));
    for (const std::uint32_t child : Children(function.index)) {
        if (Tag(child) != kFunctionArgType) continue;
        DWORD type = 0;
        if (!Info(child, TI_GET_TYPEID, &type)) throw std::runtime_error(Win32("argument type unreadable"));
        out.push_back(Describe(type));
    }
    return out;
}

}  // namespace uht::pdb
