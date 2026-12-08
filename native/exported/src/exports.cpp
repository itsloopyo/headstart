// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "exports.h"

#include <Windows.h>
#include <dbghelp.h>

#include <cctype>
#include <cstring>
#include <mutex>
#include <stdexcept>

namespace uht::exported {
namespace {

std::string Trim(std::string s) {
    while (!s.empty() && s.front() == ' ') s.erase(s.begin());
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

std::string Erase(std::string s, const std::string& what) {
    for (std::size_t at; (at = s.find(what)) != std::string::npos;) s.erase(at, what.size());
    return s;
}

bool StartsWith(const std::string& s, const std::string& with) { return s.compare(0, with.size(), with) == 0; }

// `text` with const and volatile taken out, as whole words.
std::string Unqualified(const std::string& text) {
    std::string out;
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t end = text.find(' ', at);
        const std::string word = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
        if (!word.empty() && word != "const" && word != "volatile") out += (out.empty() ? "" : " ") + word;
        if (end == std::string::npos) break;
        at = end + 1;
    }
    return out;
}

Type Classify(const std::string& raw) {
    Type t;
    t.text = Trim(raw);
    const std::string s = Unqualified(t.text);
    if (!s.empty() && (s.back() == '*' || s.back() == '&')) return {Kind::Pointer, kPointerSize, t.text};
    struct Base {
        const char* name;
        Kind kind;
        int size;
    };
    static const Base kBases[] = {
        {"bool", Kind::Bool, 1},          {"char", Kind::Int, 1},        {"signed char", Kind::Int, 1},
        {"unsigned char", Kind::UInt, 1}, {"short", Kind::Int, 2},       {"unsigned short", Kind::UInt, 2},
        {"wchar_t", Kind::UInt, 2},       {"int", Kind::Int, 4},         {"long", Kind::Int, 4},
        {"unsigned int", Kind::UInt, 4},  {"unsigned long", Kind::UInt, 4}, {"__int64", Kind::Int, 8},
        {"unsigned __int64", Kind::UInt, 8}, {"float", Kind::Float, 4},  {"double", Kind::Double, 8},
        {"void", Kind::Void, 0},
    };
    for (const Base& b : kBases)
        if (s == b.name) return {b.kind, b.size, t.text};
    if (StartsWith(s, "enum ")) return {Kind::Int, 4, t.text};
    if (StartsWith(s, "class ") || StartsWith(s, "struct ") || StartsWith(s, "union ")) return {Kind::Value, 0, t.text};
    return {Kind::Other, 0, t.text};
}

// The parameters between the parentheses, split at commas outside templates.
std::vector<Type> Params(const std::string& inside) {
    std::vector<Type> out;
    if (Trim(inside) == "void" || Trim(inside).empty()) return out;
    int depth = 0;
    std::string current;
    for (const char c : inside) {
        if (c == '<' || c == '(') ++depth;
        if (c == '>' || c == ')') --depth;
        if (c == ',' && depth == 0) {
            out.push_back(Classify(current));
            current.clear();
            continue;
        }
        current += c;
    }
    out.push_back(Classify(current));
    return out;
}

}  // namespace

std::string Undecorate(const std::string& decorated) {
    // dbghelp is not thread safe.
    static std::mutex lock;
    std::lock_guard guard(lock);
    char out[4096];
    const DWORD n = UnDecorateSymbolName(decorated.c_str(), out, sizeof(out), UNDNAME_COMPLETE);
    if (n == 0 || std::string(out, n) == decorated)
        throw std::runtime_error("'" + decorated + "' does not undecorate");
    return std::string(out, n);
}

Signature ParseSignature(const std::string& decorated, const std::string& undecorated) {
    const std::string text = Erase(undecorated, " __ptr64");
    Signature sig;
    // x64 has one convention, which undecorates as __cdecl. A 32-bit member
    // function is __thiscall (`this` in ecx, the callee takes its arguments
    // off the stack) and any other function is called here as __cdecl.
    std::size_t call = text.find("__cdecl ");
    std::size_t callLength = 8;
    if constexpr (kPointerSize == 4) {
        if (call == std::string::npos) {
            call = text.find("__thiscall ");
            callLength = 11;
        }
        for (const char* other : {"__stdcall ", "__fastcall ", "__vectorcall "})
            if (text.find(other) != std::string::npos)
                throw std::runtime_error("'" + undecorated + "' is " + std::string(other, std::strlen(other) - 1) +
                                         ", which this neither hooks nor calls; only __cdecl and __thiscall are");
    }
    if (call == std::string::npos) {
        // A variable: its type, then its qualified name.
        if (text.find('(') != std::string::npos)
            throw std::runtime_error("'" + decorated + "' undecorates as '" + undecorated + "', which this cannot read");
        const std::size_t space = text.find_last_of(' ');
        if (space == std::string::npos) throw std::runtime_error("'" + undecorated + "' names no type");
        sig.data = true;
        sig.type = Classify(text.substr(0, space));
        return sig;
    }
    std::string head = text.substr(0, call);
    for (const char* access : {"public: ", "protected: ", "private: "}) {
        if (StartsWith(head, access)) {
            head.erase(0, std::char_traits<char>::length(access));
            sig.member = true;
        }
    }
    if (StartsWith(head, "static ")) {
        head.erase(0, 7);
        sig.member = false;
    }
    if (StartsWith(head, "virtual ")) head.erase(0, 8);
    if constexpr (kPointerSize == 4)
        if (sig.member != (callLength == 11))
            throw std::runtime_error("'" + undecorated + "' is a " + (sig.member ? "member function that is not __thiscall" : "__thiscall function that is not a member") +
                                     ", which this neither hooks nor calls");
    sig.type = Trim(head).empty() ? Type{Kind::Void, 0, ""} : Classify(head);
    const std::string rest = text.substr(call + callLength);
    const std::size_t open = rest.find('(');
    if (open == std::string::npos) throw std::runtime_error("'" + undecorated + "' has no parameter list");
    int depth = 0;
    std::size_t close = std::string::npos;
    for (std::size_t i = open; i < rest.size(); ++i) {
        if (rest[i] == '(') ++depth;
        if (rest[i] == ')' && --depth == 0) {
            close = i;
            break;
        }
    }
    if (close == std::string::npos) throw std::runtime_error("'" + undecorated + "' has an unclosed parameter list");
    sig.params = Params(rest.substr(open + 1, close - open - 1));
    return sig;
}

std::string DecoratedPrefix(const std::string& qualified) {
    std::vector<std::string> parts;
    for (std::size_t at = 0;;) {
        const std::size_t sep = qualified.find("::", at);
        parts.push_back(qualified.substr(at, sep == std::string::npos ? std::string::npos : sep - at));
        if (sep == std::string::npos) break;
        at = sep + 2;
    }
    for (const std::string& p : parts) {
        if (p.empty()) return {};
        for (const char c : p)
            if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) return {};
    }
    std::string out = "?";
    std::size_t first = parts.size() - 1;
    if (parts.size() >= 2 && parts[parts.size() - 1] == parts[parts.size() - 2]) {
        // A constructor names its class.
        out = "??0";
        first = parts.size() - 2;
    } else {
        out += parts.back() + "@";
        first = parts.size() - 2;
        if (parts.size() == 1) return out + "@";
    }
    for (std::size_t i = first + 1; i-- > 0;) out += parts[i] + "@";
    return out + "@";
}

void Exports::Add(const std::string& module, const cameraunlock::memory::Memory& mem, std::uintptr_t base) {
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS nt{};
    if (!mem.Get(base, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE || !mem.Get(base + dos.e_lfanew, nt) ||
        nt.Signature != IMAGE_NT_SIGNATURE)
        throw std::runtime_error(module + " has no PE headers at its base");
    // IMAGE_NT_HEADERS and its magic are the ones of the architecture this is built for.
    if (nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR_MAGIC)
        throw std::runtime_error(module + (kPointerSize == 8 ? " is not a 64-bit image" : " is not a 32-bit image"));
    const std::size_t index = modules_.size();
    modules_.push_back({module, base, base + nt.OptionalHeader.SizeOfImage, nt.FileHeader.TimeDateStamp});
    const IMAGE_DATA_DIRECTORY dir = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!dir.VirtualAddress || !dir.Size) return;
    IMAGE_EXPORT_DIRECTORY ed{};
    if (!mem.Get(base + dir.VirtualAddress, ed)) throw std::runtime_error(module + "'s export directory does not read");
    std::vector<std::uint32_t> names(ed.NumberOfNames), functions(ed.NumberOfFunctions);
    std::vector<std::uint16_t> ordinals(ed.NumberOfNames);
    if (!mem.Read(base + ed.AddressOfNames, names.data(), names.size() * 4) ||
        !mem.Read(base + ed.AddressOfNameOrdinals, ordinals.data(), ordinals.size() * 2) ||
        !mem.Read(base + ed.AddressOfFunctions, functions.data(), functions.size() * 4))
        throw std::runtime_error(module + "'s export tables do not read");
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (ordinals[i] >= functions.size()) continue;
        const std::uint32_t rva = functions[ordinals[i]];
        // A forwarder points into the export directory at a "dll.name" string.
        if (rva >= dir.VirtualAddress && rva < dir.VirtualAddress + dir.Size) continue;
        const std::string name = mem.Ascii(base + names[i], 4096);
        if (name.empty()) continue;
        byName_.insert({name, {index, base + rva}});
    }
}

const Exports::ModuleInfo* Exports::ModuleOf(std::uintptr_t at) const {
    for (const ModuleInfo& m : modules_)
        if (at >= m.base && at < m.end) return &m;
    return nullptr;
}

std::vector<Symbol> Exports::FindAll(const std::string& name) const {
    std::vector<std::pair<std::string, Entry>> found;
    const auto exact = byName_.equal_range(name);
    for (auto it = exact.first; it != exact.second; ++it) found.emplace_back(it->first, it->second);
    if (found.empty() && name.find('?') == std::string::npos && name.find('@') == std::string::npos) {
        const std::string prefix = DecoratedPrefix(name);
        if (prefix.empty()) throw std::runtime_error("'" + name + "' is not a name this can look up; give the decorated name");
        for (auto it = byName_.lower_bound(prefix); it != byName_.end() && StartsWith(it->first, prefix); ++it)
            found.emplace_back(it->first, it->second);
    }
    std::vector<Symbol> out;
    for (const auto& [decorated, entry] : found) {
        Symbol s;
        s.decorated = decorated;
        s.module = modules_[entry.module].name;
        s.address = entry.address;
        if (s.decorated.front() == '?') {
            s.undecorated = Undecorate(s.decorated);
            s.sig = ParseSignature(s.decorated, s.undecorated);
        } else {
            // An undecorated C export says nothing of its type.
            s.undecorated = s.decorated;
            s.sig.type = {Kind::Other, 0, "(a C export, no type)"};
        }
        out.push_back(std::move(s));
    }
    return out;
}

Symbol Exports::Find(const std::string& name) const {
    std::vector<Symbol> found = FindAll(name);
    if (found.empty()) throw std::runtime_error("no module exports '" + name + "'");
    if (found.size() > 1) {
        std::string list;
        for (const Symbol& s : found) list += "\n  " + s.module + " " + s.decorated;
        throw std::runtime_error("'" + name + "' names " + std::to_string(found.size()) +
                                 " exports; give the decorated name of one:" + list);
    }
    return std::move(found.front());
}

}  // namespace uht::exported
