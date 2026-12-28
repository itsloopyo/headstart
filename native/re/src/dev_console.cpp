// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dev_console.h"

#include <Windows.h>
#include <DbgHelp.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <utility>
#include <vector>

#include <cameraunlock/diagnostics/crash_handler.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>
#include <cameraunlock/re_engine/app_entries.h>
#include <cameraunlock/re_engine/exe.h>

#include "camera.h"
#include "hud.h"
#include "pinned.h"
#include "re_frame.h"
#include "rt/rt.h"

namespace uht::re::dev {
namespace {

namespace log = cameraunlock::logging;

std::wstring g_dir;

using rt::Narrow;

std::string ReadFile(const std::wstring& path) {
    std::string text;
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return text;
    char buf[512];
    for (std::size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) text.append(buf, n);
    std::fclose(f);
    return text;
}

std::vector<std::string> Lines(const std::string& text) {
    std::vector<std::string> lines;
    for (std::size_t at = 0; at < text.size();) {
        std::size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.empty() && line[0] != '#') lines.push_back(line);
        at = end + 1;
    }
    return lines;
}

// The log cuts a long line, so a listing goes in a line each.
void LogLines(const std::string& text) {
    for (const std::string& line : Lines(text)) log::Line("dev: %s", line.c_str());
}

std::vector<std::string> Words(const std::string& text) {
    std::vector<std::string> words;
    std::size_t at = 0;
    while (at < text.size()) {
        while (at < text.size() && text[at] == ' ') ++at;
        std::size_t end = text.find(' ', at);
        if (end == std::string::npos) end = text.size();
        if (end > at) words.push_back(text.substr(at, end - at));
        at = end;
    }
    return words;
}

std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// What a step answered.
struct Value {
    enum class Kind { Object, Integer, Float, Fault } kind = Kind::Fault;
    std::uintptr_t bits = 0;
    double real = 0;
    std::string typeName;
    // Set for a root "%app.X": no object, only app.X's static methods.
    const rt::Type* statics = nullptr;
};

using Call0 = std::uintptr_t (*)(void*, void*);
using CallI = std::uintptr_t (*)(void*, void*, std::int64_t);
using CallF = std::uintptr_t (*)(void*, void*, float);
using Call0F = float (*)(void*, void*);
using Call0D = double (*)(void*, void*);
using Static0 = std::uintptr_t (*)(void*);
using StaticI = std::uintptr_t (*)(void*, std::int64_t);
using StaticF = std::uintptr_t (*)(void*, float);
using Static0F = float (*)(void*);
using Static0D = double (*)(void*);

// A static takes no object: its argument comes straight after the context.
void StaticCall(void* fn, void* ctx, char argKind, std::int64_t i, float f, char ret, std::uintptr_t& out, double& real) {
    if (ret == 'f') {
        real = reinterpret_cast<Static0F>(fn)(ctx);
    } else if (ret == 'd') {
        real = reinterpret_cast<Static0D>(fn)(ctx);
    } else if (argKind == 0) {
        out = reinterpret_cast<Static0>(fn)(ctx);
    } else if (argKind == 'f') {
        out = reinterpret_cast<StaticF>(fn)(ctx, f);
    } else {
        out = reinterpret_cast<StaticI>(fn)(ctx, i);
    }
}

void Call(void* fn, void* ctx, void* self, char argKind, std::int64_t i, float f, char ret, std::uintptr_t& out, double& real) {
    if (ret == 'f') {
        real = argKind == 0 ? reinterpret_cast<Call0F>(fn)(ctx, self) : 0;
    } else if (ret == 'd') {
        real = argKind == 0 ? reinterpret_cast<Call0D>(fn)(ctx, self) : 0;
    } else if (argKind == 0) {
        out = reinterpret_cast<Call0>(fn)(ctx, self);
    } else if (argKind == 'f') {
        out = reinterpret_cast<CallF>(fn)(ctx, self, f);
    } else {
        out = reinterpret_cast<CallI>(fn)(ctx, self, i);
    }
}

bool SafeRead(const void* at, std::size_t size, std::uintptr_t& out) {
    out = 0;
    return cameraunlock::memory::SafeCopy(&out, reinterpret_cast<std::uintptr_t>(at), size);
}

std::string TypeNameOf(void* object) {
    std::uintptr_t word = 0;
    if (!object || !SafeRead(object, sizeof(void*), word) || !word) return "?";
    if (!SafeRead(reinterpret_cast<void*>(word), sizeof(void*), word) || !word) return "?";
    const rt::Tdb& tdb = rt::Tdb::Get();
    const std::uintptr_t first = reinterpret_cast<std::uintptr_t>(&tdb.TypeAt(0));
    const std::uintptr_t last = reinterpret_cast<std::uintptr_t>(&tdb.TypeAt(tdb.NumTypes() - 1));
    if (word < first || word > last || (word - first) % (reinterpret_cast<std::uintptr_t>(&tdb.TypeAt(1)) - first) != 0) return "?";
    return tdb.FullName(*reinterpret_cast<const rt::Type*>(word));
}

std::string Show(const Value& v) {
    char buf[96];
    switch (v.kind) {
        case Value::Kind::Fault: return "(faulted)";
        case Value::Kind::Float: std::snprintf(buf, sizeof(buf), "%g", v.real); return buf;
        case Value::Kind::Integer:
            std::snprintf(buf, sizeof(buf), "%lld (0x%llx)", static_cast<long long>(v.bits), static_cast<unsigned long long>(v.bits));
            return buf;
        case Value::Kind::Object:
            if (!v.bits) return "null";
            std::snprintf(buf, sizeof(buf), "%p ", reinterpret_cast<void*>(v.bits));
            return buf + TypeNameOf(reinterpret_cast<void*>(v.bits));
    }
    return "?";
}

// The low `size` bytes, sign extended: an unsigned type shows its top half as negative.
std::uintptr_t Extend(std::uintptr_t bits, std::uint32_t size) {
    switch (size) {
        case 1: return static_cast<std::uintptr_t>(static_cast<std::int64_t>(static_cast<std::int8_t>(bits)));
        case 2: return static_cast<std::uintptr_t>(static_cast<std::int64_t>(static_cast<std::int16_t>(bits)));
        case 4: return static_cast<std::uintptr_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(bits)));
        default: return bits;
    }
}

Value FromBits(std::uintptr_t bits, const rt::Type* type) {
    const rt::Tdb& tdb = rt::Tdb::Get();
    Value v;
    v.typeName = type ? tdb.FullName(*type) : "?";
    if (const std::uint32_t size = type ? tdb.IntegerSize(*type) : 0) {
        v.kind = Value::Kind::Integer;
        v.bits = Extend(bits, size);
        return v;
    }
    v.kind = Value::Kind::Object;
    v.bits = bits;
    return v;
}

const rt::Type& KnownType(const std::string& name) {
    const rt::Type* t = rt::Tdb::Get().FindType(name);
    if (!t) throw std::runtime_error("the type database has no " + name);
    return *t;
}

Value FieldStep(void* self, const rt::Type& type, const std::string& step) {
    const rt::Tdb& tdb = rt::Tdb::Get();
    const rt::Field f = tdb.FindField(type, step);
    if (f.offset < 0) throw std::runtime_error(tdb.FullName(type) + " has no field " + step);
    Value v;
    v.typeName = f.typeName;
    std::uintptr_t bits = 0;
    const bool isFloat = f.typeName == "System.Single";
    const std::size_t size = f.integerSize ? f.integerSize : (isFloat ? 4 : sizeof(void*));
    if (!SafeRead(rt::FieldAddress(self, f.offset), size, bits)) return v;
    if (isFloat) {
        float x = 0;
        std::memcpy(&x, &bits, 4);
        v.kind = Value::Kind::Float;
        v.real = x;
        return v;
    }
    if (f.integerSize) {
        v.kind = Value::Kind::Integer;
        v.bits = Extend(bits, f.integerSize);
        return v;
    }
    // A struct is held in place, not by reference: its bytes are no pointer.
    const rt::Type* ft = nullptr;
    try {
        ft = tdb.FindType(f.typeName);
    } catch (const std::exception&) {
    }
    if (!ft || tdb.ObjectType(*ft) == rt::kObjectTypeValue)
        throw std::runtime_error(tdb.FullName(type) + "." + step + " is a " + f.typeName + ", which the console does not read (only objects, integers and floats)");
    v.kind = Value::Kind::Object;
    v.bits = bits;
    return v;
}

// `step` is a call, its opening bracket at `open`.
Value CallStep(void* ctx, const Value& from, void* self, const rt::Type& type, const std::string& step, std::size_t open) {
    const rt::Tdb& tdb = rt::Tdb::Get();
    const std::string name = step.substr(0, open);
    std::string arg = step.substr(open + 1);
    if (arg.empty() || arg.back() != ')') throw std::runtime_error("'" + step + "' has no closing bracket");
    arg.pop_back();
    char argKind = 0;
    std::int64_t i = 0;
    float f = 0;
    if (!arg.empty()) {
        if (arg.size() < 3 || arg[1] != ':') throw std::runtime_error("an argument is written i:5, f:0.5 or b:1, not " + arg);
        argKind = arg[0];
        if (argKind == 'f') f = std::strtof(arg.c_str() + 2, nullptr);
        else if (argKind == 'i' || argKind == 'b') i = std::strtoll(arg.c_str() + 2, nullptr, 0);
        else throw std::runtime_error("an argument is written i:5, f:0.5 or b:1, not " + arg);
    }
    const rt::Method m = tdb.FindMethod(type, name, argKind ? 1 : 0);
    if (!m.fn) throw std::runtime_error(tdb.FullName(type) + " has no " + name + " taking " + (argKind ? "1" : "0") + " with code");
    if (from.statics && !m.isStatic) throw std::runtime_error(tdb.FullName(type) + "." + name + " is not static, so %" + from.typeName + " cannot call it");
    const std::string ret = m.returnType ? tdb.FullName(*m.returnType) : "?";
    const char retKind = ret == "System.Single" ? 'f' : ret == "System.Double" ? 'd' : 'i';
    if (retKind != 'i' && argKind) throw std::runtime_error("a call with an argument that answers a float is not done");
    // A struct comes back through a pointer the call would have to pass first.
    if (retKind == 'i' && ret != "System.Void" && (!m.returnType || (tdb.ObjectType(*m.returnType) == rt::kObjectTypeValue && !tdb.IntegerSize(*m.returnType))))
        throw std::runtime_error(tdb.FullName(type) + "." + name + " answers " + ret + ", which the console does not call for (only objects, integers and floats)");
    std::uintptr_t out = 0;
    double real = 0;
    if (m.isStatic)
        StaticCall(m.fn, ctx, argKind, i, f, retKind, out, real);
    else
        Call(m.fn, ctx, self, argKind, i, f, retKind, out, real);
    if (retKind != 'i') {
        Value v;
        v.kind = Value::Kind::Float;
        v.real = real;
        v.typeName = ret;
        return v;
    }
    if (ret == "System.Void") {
        Value v;
        v.kind = Value::Kind::Integer;
        v.typeName = ret;
        return v;
    }
    return FromBits(out, m.returnType);
}

// One step from `from`: a field or a call. Throws on a step the type does not have.
Value Step(void* ctx, const Value& from, const std::string& step) {
    if (from.kind == Value::Kind::Fault) throw std::runtime_error("the step before '" + step + "' faulted");
    if (from.kind != Value::Kind::Object || (!from.bits && !from.statics))
        throw std::runtime_error("'" + step + "' from a value that is not an object");
    void* self = reinterpret_cast<void*>(from.bits);
    std::uintptr_t word = reinterpret_cast<std::uintptr_t>(from.statics);
    if (!from.statics) {
        if (!SafeRead(self, sizeof(void*), word) || !word || !SafeRead(reinterpret_cast<void*>(word), sizeof(void*), word))
            throw std::runtime_error("the object before '" + step + "' faulted");
        if (TypeNameOf(self) == "?") throw std::runtime_error("the object before '" + step + "' has no type the database knows");
    }
    const rt::Type& type = *reinterpret_cast<const rt::Type*>(word);
    const std::size_t open = step.find('(');
    if (open != std::string::npos) return CallStep(ctx, from, self, type, step, open);
    if (from.statics) throw std::runtime_error("%" + from.typeName + " takes static methods only, not the field " + step);
    return FieldStep(self, type, step);
}

Value Root(void* ctx, rt::Scene& scene, const std::string& word) {
    const rt::Tdb& tdb = rt::Tdb::Get();
    const bool component = word[0] == '@';
    const bool statics = word[0] == '%';
    const std::string name = component || statics ? word.substr(1) : word;
    const rt::Type* t = &KnownType(name);
    Value v;
    v.kind = Value::Kind::Object;
    v.typeName = name;
    if (statics) {
        v.statics = t;
        return v;
    }
    if (component) {
        v.bits = reinterpret_cast<std::uintptr_t>(scene.FirstComponent(ctx, *t));
        return v;
    }
    const rt::Method instance = tdb.FindMethod(*t, "get_Instance", 0);
    if (!instance.fn || !instance.isStatic) throw std::runtime_error(name + " has no static get_Instance");
    v.bits = reinterpret_cast<Static0>(instance.fn)(ctx);
    return v;
}

// The path's value; `trace` gets every step's.
Value Walk(void* ctx, rt::Scene& scene, const std::string& path, std::string* trace) {
    const std::vector<std::string> words = Words(path);
    if (words.empty()) throw std::runtime_error("an empty path");
    Value v = Root(ctx, scene, words[0]);
    if (trace) *trace += "\n  " + words[0] + " = " + Show(v);
    for (std::size_t k = 1; k < words.size(); ++k) {
        if (v.kind == Value::Kind::Object && !v.bits && !v.statics) break;
        v = Step(ctx, v, words[k]);
        if (trace) *trace += "\n  " + words[k] + " = " + Show(v) + " [" + v.typeName + "]";
        if (v.kind == Value::Kind::Fault) break;
    }
    return v;
}

void Members(const std::string& name) {
    const rt::Tdb& tdb = rt::Tdb::Get();
    for (const rt::Type* at = &KnownType(name); at; at = tdb.Parent(*at)) {
        std::string text = tdb.FullName(*at) + ":";
        for (const rt::Method& m : tdb.Methods(*at))
            text += std::string("\n  ") + (m.isStatic ? "static " : "") + m.name + "/" + std::to_string(m.numParams) +
                    (m.firstParam ? " (" + tdb.FullName(*m.firstParam) + ")" : "") + " -> " +
                    (m.returnType ? tdb.FullName(*m.returnType) : "?");
        for (const auto& [fname, f] : tdb.Fields(*at))
            text += "\n  ." + fname + " +" + std::to_string(f.offset) + " " + f.typeName;
        LogLines(text);
        if (tdb.FullName(*at) == "System.Object" || tdb.FullName(*at) == "via.Component") break;
    }
}

void Types(const std::string& text) {
    const rt::Tdb& tdb = rt::Tdb::Get();
    const std::string want = Lower(text);
    std::string out;
    int n = 0;
    for (std::uint32_t i = 0; i < tdb.NumTypes() && n < 400; ++i) {
        const std::string name = tdb.FullName(tdb.TypeAt(i));
        if (Lower(name).find(want) == std::string::npos) continue;
        out += "\n  " + name;
        ++n;
    }
    LogLines("types holding " + text + " (" + std::to_string(n) + "):" + out);
}

void Grep(const std::string& text) {
    const rt::Tdb& tdb = rt::Tdb::Get();
    const std::string want = Lower(text);
    constexpr int kMost = 600;
    std::string out;
    int n = 0;
    for (std::uint32_t i = 0; i < tdb.NumTypes() && n < kMost; ++i) {
        const rt::Type& t = tdb.TypeAt(i);
        const std::string name = tdb.FullName(t);
        if (name.rfind("app.", 0) != 0 && name.rfind("via.", 0) != 0) continue;
        for (const rt::Method& m : tdb.Methods(t)) {
            if (n >= kMost || Lower(m.name).find(want) == std::string::npos) continue;
            out += "\n  " + name + " " + m.name + "/" + std::to_string(m.numParams) + " -> " + (m.returnType ? tdb.FullName(*m.returnType) : "?");
            ++n;
        }
        for (const auto& [fname, f] : tdb.Fields(t)) {
            if (n >= kMost || Lower(fname).find(want) == std::string::npos) continue;
            out += "\n  " + name + " ." + fname + " " + f.typeName;
            ++n;
        }
    }
    LogLines("members holding " + text + " in app./via. types (" + std::to_string(n) + "):" + out);
}

// Writes every type with its parent, fields and methods as the running game
// holds them, to a file beside the DLL.
void WriteTypes(const std::string& name) {
    if (name.empty() || name.find_first_of("\\/:") != std::string::npos) throw std::runtime_error("write takes a bare file name");
    const rt::Tdb& tdb = rt::Tdb::Get();
    const std::wstring path = g_dir + L"\\" + std::wstring(name.begin(), name.end());
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) throw std::runtime_error("could not write " + name);
    for (std::uint32_t i = 0; i < tdb.NumTypes(); ++i) {
        const rt::Type& t = tdb.TypeAt(i);
        const rt::Type* parent = tdb.Parent(t);
        std::fprintf(f, "TYPE %s : %s\n", tdb.FullName(t).c_str(), parent ? tdb.FullName(*parent).c_str() : "-");
        for (const auto& [fname, field] : tdb.Fields(t)) std::fprintf(f, "  .%s +%d %s\n", fname.c_str(), field.offset, field.typeName.c_str());
        for (const rt::Method& m : tdb.Methods(t))
            std::fprintf(f, "  %s%s/%u (%s) -> %s\n", m.isStatic ? "static " : "", m.name, static_cast<unsigned>(m.numParams),
                         m.firstParam ? tdb.FullName(*m.firstParam).c_str() : "", m.returnType ? tdb.FullName(*m.returnType).c_str() : "?");
    }
    std::fclose(f);
    log::Line("dev: wrote %u types to %s", tdb.NumTypes(), name.c_str());
}

struct Code {
    std::uintptr_t at;
    std::string name;
};

const std::vector<Code>& CodeIndex() {
    static std::vector<Code> index;
    if (!index.empty()) return index;
    const rt::Tdb& tdb = rt::Tdb::Get();
    for (std::uint32_t i = 0; i < tdb.NumTypes(); ++i) {
        const rt::Type& t = tdb.TypeAt(i);
        for (const rt::Method& m : tdb.Methods(t))
            if (m.fn) index.push_back({reinterpret_cast<std::uintptr_t>(m.fn), tdb.FullName(t) + "." + m.name + "/" + std::to_string(m.numParams)});
    }
    std::sort(index.begin(), index.end(), [](const Code& a, const Code& b) { return a.at < b.at; });
    return index;
}

std::string Hex(std::uintptr_t v) {
    char buf[24];
    std::snprintf(buf, sizeof buf, "%llx", static_cast<unsigned long long>(v));
    return buf;
}

// The bytes that look like calls (E8), jumps (E9) and calls through a pointer
// (FF 15) in the first bytes of the code at `start`, up to C3 CC. A byte match,
// not a decode of the instructions: an immediate can read as one.
void Calls(std::uintptr_t start, const std::string& what) {
    constexpr std::size_t kMost = 0x1000;
    std::vector<std::uint8_t> code(kMost + 8);
    std::size_t n = 0;
    while (n < kMost && rt::SafeRead(start + n, &code[n], 1)) ++n;
    std::string out;
    for (std::size_t i = 0; i + 5 <= n; ++i) {
        std::uintptr_t target = 0;
        const char* kind = nullptr;
        if (code[i] == 0xE8 || code[i] == 0xE9) {
            std::int32_t rel;
            std::memcpy(&rel, &code[i + 1], 4);
            target = start + i + 5 + rel;
            kind = code[i] == 0xE8 ? "call" : "jmp";
        } else if (code[i] == 0xFF && code[i + 1] == 0x15 && i + 6 <= n) {
            std::int32_t rel;
            std::memcpy(&rel, &code[i + 2], 4);
            const auto slot = rt::Read<std::uintptr_t>(start + i + 6 + rel);
            target = slot ? *slot : 0;
            kind = "call*";
        }
        if (kind && rt::Game().Contains(target)) out += "\n  +" + Hex(i) + " " + kind + " " + CodeName(target);
        if (code[i] == 0xC3 && i + 1 < n && code[i + 1] == 0xCC) break;
    }
    LogLines("calls in " + what + " at " + CodeName(start) + ":" + out);
}

using Getter = void* (*)(void*, void*);
using VecGetter = void* (*)(void* out, void* ctx, void* self);

// The object `path` walks to; `asked` is what the error calls it.
void* ObjectAt(void* ctx, rt::Scene& scene, const std::string& path, const std::string& asked) {
    const Value v = Walk(ctx, scene, path, nullptr);
    if (v.kind != Value::Kind::Object || !v.bits) throw std::runtime_error(asked + " is no object");
    return reinterpret_cast<void*>(v.bits);
}

void* TransformAt(void* ctx, rt::Scene& scene, const std::string& path) {
    void* transform = scene.TransformOf(ctx, ObjectAt(ctx, scene, path, path));
    if (!transform) throw std::runtime_error(path + " has no transform");
    return transform;
}

void CallsOf(const std::string& rest) {
    if (rest.rfind("exe+", 0) == 0) return Calls(rt::Game().base + std::stoull(rest.substr(4), nullptr, 16), rest);
    const std::vector<std::string> w = Words(rest);
    if (w.size() != 3) throw std::runtime_error("calls takes <type> <method> <params>, or exe+<hex>");
    const rt::Type& t = KnownType(w[0]);
    int found = 0;
    for (const rt::Method& m : rt::Tdb::Get().Methods(t)) {
        if (w[1] != m.name || m.numParams != std::stoi(w[2]) || !m.fn) continue;
        Calls(reinterpret_cast<std::uintptr_t>(m.fn), rest);
        ++found;
    }
    if (!found) throw std::runtime_error(w[0] + " has no " + w[1] + "/" + w[2] + " with code");
}

void Stages() {
    std::string out;
    int i = 0;
    for (const std::string& name : rt::AppEntries::Get().StageNames()) out += "\n  " + std::to_string(i++) + " " + name;
    LogLines("stages:" + out);
}

// enum <type>: each constant and its value from the type database.
void Enum(const std::string& rest) {
    const rt::Tdb& tdb = rt::Tdb::Get();
    const rt::Type& t = KnownType(rest);
    std::string out;
    for (const auto& [name, field] : tdb.Fields(t))
        if (field.offset < 0) out += "\n  " + name + " = " + std::to_string(tdb.EnumConstant(t, name));
    LogLines("enum " + rest + ":" + out);
}

void Get(void* ctx, rt::Scene& scene, const std::string& rest) {
    std::string trace;
    Walk(ctx, scene, rest, &trace);
    LogLines("get " + rest + trace);
}

void Joints(void* ctx, rt::Scene& scene, const std::string& rest) {
    void* transform = TransformAt(ctx, scene, rest);
    static const auto joints = reinterpret_cast<Getter>(rt::MethodCode("via.Transform", "get_Joints", 0));
    static const auto name = reinterpret_cast<Getter>(rt::MethodCode("via.Joint", "get_Name", 0, "System.String"));
    static const auto position = reinterpret_cast<VecGetter>(rt::MethodCode("via.Joint", "get_Position", 0, "via.vec3"));
    std::string out;
    int n = 0;
    for (void* j : scene.Elements(ctx, joints(ctx, transform))) {
        alignas(16) float p[4] = {};
        position(p, ctx, j);
        const std::wstring w = scene.Text(name(ctx, j));
        char buf[160];
        std::snprintf(buf, sizeof(buf), "\n  %d %s (%.3f, %.3f, %.3f)", n++, Narrow(w).c_str(), p[0], p[1], p[2]);
        out += buf;
    }
    LogLines("joints of " + rest + " (" + std::to_string(n) + "):" + out);
}

void Tree(void* ctx, rt::Scene& scene, const std::string& rest) {
    void* transform = TransformAt(ctx, scene, rest);
    static const auto child = reinterpret_cast<Getter>(rt::MethodCode("via.Transform", "get_Child", 0));
    static const auto next = reinterpret_cast<Getter>(rt::MethodCode("via.Transform", "get_Next", 0));
    static const auto object = reinterpret_cast<Getter>(rt::MethodCode("via.Transform", "get_GameObject", 0));
    static const auto objectName = reinterpret_cast<Getter>(rt::MethodCode("via.GameObject", "get_Name", 0, "System.String"));
    std::string out;
    int n = 0;
    const std::function<void(void*, int)> walk = [&](void* t, int depth) {
        for (void* c = child(ctx, t); c && n < 300; c = next(ctx, c)) {
            const std::wstring w = scene.Text(objectName(ctx, object(ctx, c)));
            out += "\n  " + std::string(depth * 2, ' ') + Narrow(w);
            ++n;
            if (depth < 3) walk(c, depth + 1);
        }
    };
    walk(transform, 0);
    LogLines("children of " + rest + " (" + std::to_string(n) + "):" + out);
}

// who <path>: the object's GameObject, then each parent up to the root, with
// its parent joint and the world matrix rows the renderer reads.
void Who(void* ctx, rt::Scene& scene, const std::string& rest) {
    void* asked = ObjectAt(ctx, scene, rest, rest);
    static const auto parent = reinterpret_cast<Getter>(rt::MethodCode("via.Transform", "get_Parent", 0));
    static const auto object = reinterpret_cast<Getter>(rt::MethodCode("via.Transform", "get_GameObject", 0));
    static const auto objectName = reinterpret_cast<Getter>(rt::MethodCode("via.GameObject", "get_Name", 0, "System.String"));
    static const auto parentJoint = reinterpret_cast<Getter>(rt::MethodCode("via.Transform", "get_ParentJoint", 0, "System.String"));
    void* t = scene.TransformOf(ctx, asked);
    if (!t) throw std::runtime_error(rest + " has no transform");
    std::string out;
    for (int depth = 0; t && depth < 12; ++depth, t = parent(ctx, t)) {
        void* go = object(ctx, t);
        const Mat4* w = static_cast<const Mat4*>(scene.WorldMatrix(ctx, t));
        out += "\n  " + std::to_string(depth) + " " + (go ? Narrow(scene.Text(objectName(ctx, go))) : std::string("?")) + " joint '" +
               Narrow(scene.Text(parentJoint(ctx, t))) + "'";
        char buf[240];
        std::snprintf(buf, sizeof(buf), " go %p tr %p x(%.3f %.3f %.3f) y(%.3f %.3f %.3f) z(%.3f %.3f %.3f) at (%.2f %.2f %.2f)", go, t,
                      w ? w->m[0][0] : 0.f, w ? w->m[0][1] : 0.f, w ? w->m[0][2] : 0.f, w ? w->m[1][0] : 0.f, w ? w->m[1][1] : 0.f,
                      w ? w->m[1][2] : 0.f, w ? w->m[2][0] : 0.f, w ? w->m[2][1] : 0.f, w ? w->m[2][2] : 0.f, w ? w->m[3][0] : 0.f,
                      w ? w->m[3][1] : 0.f, w ? w->m[3][2] : 0.f);
        out += buf;
    }
    LogLines("who " + rest + " (" + TypeNameOf(asked) + "):" + out);
}

// vec3 <path> <method>: a call on the path's object that answers a via.vec3.
void Vec3Of(void* ctx, rt::Scene& scene, const std::string& rest) {
    const std::size_t cut = rest.rfind(' ');
    if (cut == std::string::npos) throw std::runtime_error("vec3 takes a path and a method");
    void* object = ObjectAt(ctx, scene, rest.substr(0, cut), rest);
    if (TypeNameOf(object) == "?") throw std::runtime_error(rest + " has no type the database knows");
    const rt::Tdb& tdb = rt::Tdb::Get();
    const rt::Type* type = rt::TypeOf(object);
    const rt::Method m = tdb.FindMethod(*type, rest.substr(cut + 1), 0);
    if (!m.fn || m.isStatic) throw std::runtime_error(tdb.FullName(*type) + " has no instance method " + rest.substr(cut + 1));
    if (!m.returnType || tdb.FullName(*m.returnType) != "via.vec3") throw std::runtime_error(rest.substr(cut + 1) + " does not answer a via.vec3");
    alignas(16) float p[4] = {};
    reinterpret_cast<void* (*)(void*, void*, void*)>(m.fn)(p, ctx, object);
    log::Line("dev: vec3 %s = (%.4f, %.4f, %.4f)", rest.c_str(), p[0], p[1], p[2]);
}

// comps <type>: every component of that type in the scene, with its
// GameObject's name and its transform's get_Position.
void Comps(void* ctx, rt::Scene& scene, const std::string& rest) {
    const rt::Tdb& tdb = rt::Tdb::Get();
    const rt::Type* type = tdb.FindType(rest);
    if (!type) type = tdb.FindTypeByShortName(rest);
    if (!type) throw std::runtime_error("the type database has no " + rest);
    static const auto objectName = reinterpret_cast<Getter>(rt::MethodCode("via.GameObject", "get_Name", 0, "System.String"));
    static const auto position = reinterpret_cast<VecGetter>(rt::MethodCode("via.Transform", "get_Position", 0, "via.vec3"));
    std::string out;
    int n = 0;
    for (void* c : scene.Components(ctx, *type)) {
        void* object = scene.GameObjectOf(ctx, c);
        void* transform = scene.TransformOf(ctx, c);
        alignas(16) float p[4] = {};
        if (transform) position(p, ctx, transform);
        char buf[240];
        std::snprintf(buf, sizeof(buf), "\n  %p %s at (%.3f, %.3f, %.3f)", c, object ? Narrow(scene.Text(objectName(ctx, object))).c_str() : "?",
                      p[0], p[1], p[2]);
        out += buf;
        if (++n >= 64) break;
    }
    LogLines("comps " + tdb.FullName(*type) + " (" + std::to_string(n) + "):" + out);
}

// The collision layers by index, from via.physics.System.getLayerName.
void Layers(void* ctx, rt::Scene& scene) {
    using Count = std::uint32_t (*)(void*);
    using Name = void* (*)(void*, std::uint32_t);
    const auto count = reinterpret_cast<Count>(rt::StaticMethodCode("via.physics.System", "get_NumLayers", 0));
    const rt::Type* physics = rt::Tdb::Get().FindType("via.physics.System");
    const rt::Method name = rt::Tdb::Get().FindMethodTaking(*physics, "getLayerName", "System.UInt32");
    if (!name.fn) throw std::runtime_error("via.physics.System has no getLayerName(System.UInt32) with code");
    const std::uint32_t n = count(ctx);
    std::string out;
    for (std::uint32_t i = 0; i < n && i < 64; ++i)
        out += "\n  " + std::to_string(i) + " " + Narrow(scene.Text(reinterpret_cast<Name>(name.fn)(ctx, i)));
    LogLines("layers (" + std::to_string(n) + "):" + out);
}

// guis: every via.gui.GUI in the scene with whether its object draws and
// how many play objects it holds. nodes <gui name>: each node of the
// GUIs of that name, with whether it is visible and its local position.
void Guis(void* ctx, rt::Scene& scene, const std::string& verb, const std::string& rest) {
    const rt::Tdb& tdb = rt::Tdb::Get();
    const rt::Type* guiType = tdb.FindType("via.gui.GUI");
    const rt::Type* playType = tdb.FindType("via.gui.PlayObject");
    if (!guiType || !playType) throw std::runtime_error("no via.gui.GUI or via.gui.PlayObject");
    using Find = void* (*)(void*, void*, void*);
    using BoolGetter = bool (*)(void*, void*);
    static const auto objectName = reinterpret_cast<Getter>(rt::MethodCode("via.GameObject", "get_Name", 0, "System.String"));
    static const auto draws = reinterpret_cast<BoolGetter>(rt::MethodCode("via.GameObject", "get_Draw", 0, "System.Boolean"));
    static const auto find = reinterpret_cast<Find>(tdb.FindMethodTaking(*guiType, "findObjects", "System.Type").fn);
    static const auto nodeName = reinterpret_cast<Getter>(rt::MethodCode("via.gui.PlayObject", "get_Name", 0, "System.String"));
    static const auto visible = reinterpret_cast<BoolGetter>(rt::MethodCode("via.gui.PlayObject", "get_Visible", 0, "System.Boolean"));
    static const auto position = reinterpret_cast<VecGetter>(rt::MethodCode("via.gui.TransformObject", "get_Position", 0));
    static const rt::Type* transformObject = tdb.FindType("via.gui.TransformObject");
    if (!find) throw std::runtime_error("via.gui.GUI has no findObjects(System.Type) with code");
    void* playRuntime = scene.RuntimeType(ctx, *playType);
    std::string out;
    int n = 0;
    for (void* gui : scene.Components(ctx, *guiType)) {
        void* object = scene.GameObjectOf(ctx, gui);
        if (!object) continue;
        const std::string name = Narrow(scene.Text(objectName(ctx, object)));
        if (verb == "nodes" && name != rest) continue;
        const std::vector<void*> nodes = scene.Elements(ctx, find(ctx, gui, playRuntime));
        char buf[200];
        std::snprintf(buf, sizeof(buf), "\n  %s %p draws %d, %zu nodes", name.c_str(), gui, draws(ctx, object) ? 1 : 0, nodes.size());
        out += buf;
        ++n;
        if (verb != "nodes") continue;
        for (std::size_t i = 0; i < nodes.size() && i < 400; ++i) {
            if (!nodes[i]) continue;
            alignas(16) float p[4] = {};
            bool placed = false;
            for (const rt::Type* t = rt::TypeOf(nodes[i]); t && !placed; t = tdb.Parent(*t)) placed = t == transformObject;
            if (placed) position(p, ctx, nodes[i]);
            std::snprintf(buf, sizeof(buf), "\n    %zu %s %s visible %d at %s(%.1f, %.1f)", i, Narrow(scene.Text(nodeName(ctx, nodes[i]))).c_str(),
                          tdb.FullName(*rt::TypeOf(nodes[i])).c_str(), visible(ctx, nodes[i]) ? 1 : 0, placed ? "" : "- ", p[0], p[1]);
            out += buf;
        }
    }
    LogLines(verb + " " + rest + " (" + std::to_string(n) + " GUIs):" + out);
}

// `call [name=]Type.Method args...` and `raw [name=]rva args...`: any method, or
// any code of the game's, on the game's thread. An argument is a number, $name
// (an earlier answer), t:Type (its System.Type), v:1,2,3,4 (floats, by
// address), f:1.5 (a float, third argument only) or o:n (room for n bytes,
// printed after as floats). `ctx` is the thread's context, put first by call.
std::uintptr_t GuardedCall(void* fn, const std::uintptr_t* a, bool floating, float f) {
    using Ints = std::uintptr_t (*)(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t);
    using OneFloat = std::uintptr_t (*)(std::uintptr_t, std::uintptr_t, float);
    __try {
        return floating ? reinterpret_cast<OneFloat>(fn)(a[0], a[1], f) : reinterpret_cast<Ints>(fn)(a[0], a[1], a[2], a[3], a[4], a[5]);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0xDEADDEADDEADDEAD;
    }
}

void CallAny(void* ctx, rt::Scene& scene, const std::string& verb, const std::string& rest) {
    static std::map<std::string, std::uintptr_t> names;
    std::vector<std::string> words;
    for (std::size_t at = 0; at < rest.size();) {
        const std::size_t end = std::min(rest.find(' ', at), rest.size());
        if (end > at) words.push_back(rest.substr(at, end - at));
        at = end + 1;
    }
    if (words.empty()) throw std::runtime_error("nothing to call");
    std::string keep, what = words[0];
    if (const std::size_t eq = what.find('='); eq != std::string::npos) keep = what.substr(0, eq), what = what.substr(eq + 1);
    std::uintptr_t a[8] = {};
    std::size_t n = 0;
    void* fn = nullptr;
    if (verb == "raw") {
        fn = reinterpret_cast<void*>(rt::Game().base + std::strtoull(what.c_str(), nullptr, 16));
    } else {
        const std::size_t dot = what.rfind('.');
        std::string method = what.substr(dot + 1);
        int params = -1;
        if (const std::size_t slash = method.find('/'); slash != std::string::npos) {
            params = std::atoi(method.c_str() + slash + 1);
            method.resize(slash);
        }
        fn = rt::Tdb::Get().FindMethod(KnownType(what.substr(0, dot)), method, params).fn;
        if (!fn) throw std::runtime_error("no code for " + what);
        a[n++] = reinterpret_cast<std::uintptr_t>(ctx);
    }
    alignas(16) static std::uint8_t room[8][512];
    float f = 0;
    bool floating = false;
    int out = -1, outBytes = 0;
    for (std::size_t w = 1; w < words.size() && n < 6; ++w, ++n) {
        const std::string& t = words[w];
        if (t[0] == '$') {
            a[n] = names[t.substr(1)];
        } else if (t.rfind("t:", 0) == 0) {
            a[n] = reinterpret_cast<std::uintptr_t>(scene.RuntimeType(ctx, KnownType(t.substr(2))));
        } else if (t.rfind("v:", 0) == 0) {
            float* to = reinterpret_cast<float*>(room[n]);
            for (const char* c = t.c_str() + 2; *c;) {
                char* end = nullptr;
                *to++ = std::strtof(c, &end);
                c = *end ? end + 1 : end;
            }
            a[n] = reinterpret_cast<std::uintptr_t>(room[n]);
        } else if (t.rfind("f:", 0) == 0) {
            floating = true;
            f = std::strtof(t.c_str() + 2, nullptr);
        } else if (t.rfind("o:", 0) == 0) {
            out = static_cast<int>(n);
            outBytes = std::atoi(t.c_str() + 2);
            std::memset(room[n], 0, sizeof room[n]);
            a[n] = reinterpret_cast<std::uintptr_t>(room[n]);
        } else {
            a[n] = std::strtoull(t.c_str(), nullptr, 0);
        }
    }
    // A struct comes back through a pointer passed before the context.
    if (verb == "call" && out == 1) std::swap(a[0], a[1]);
    const std::uintptr_t answer = GuardedCall(fn, a, floating, f);
    if (!keep.empty()) names[keep] = answer;
    std::string said = verb + " " + rest + " -> " + Hex(answer);
    if (out >= 0)
        for (int i = 0; i < outBytes / 4; ++i) said += (i % 4 ? " " : "\n  ") + std::to_string(reinterpret_cast<float*>(room[out])[i]);
    LogLines(said);
}

void Command(void* ctx, rt::Scene& scene, const std::string& line) {
    const std::size_t space = line.find(' ');
    const std::string verb = line.substr(0, space);
    const std::string rest = space == std::string::npos ? "" : line.substr(space + 1);
    if (verb == "firstperson") {
        // The first person hotkey, which isolated input does not reach.
        camera::ToggleFirstPerson();
        LogLines("first person toggled");
        return;
    }
    if (verb == "arm") {
        if (rest != "on" && rest != "off") throw std::runtime_error("arm takes on or off");
        camera::SetArmOff(rest == "off");
        LogLines("arm " + rest);
        return;
    }
    if (verb == "lensmap") {
        if (rest == "probe") {
            ProbeLens();
            LogLines("lensmap probe");
            return;
        }
        if (rest != "on" && rest != "off") throw std::runtime_error("lensmap takes on, off or probe");
        SetLensMapOff(rest == "off");
        LogLines("lensmap " + rest);
        return;
    }
    if (verb == "eyes") return camera::SayEyes();
    if (verb == "write") return WriteTypes(rest);
    if (verb == "pins") {
        if (rest == "on" || rest == "off") return pinned::Enable(rest == "on");
        if (rest.rfind("add ", 0) == 0) return pinned::Install({rest.substr(4)});
        return pinned::Report();
    }
    if (verb == "call" || verb == "raw") return CallAny(ctx, scene, verb, rest);
    if (verb == "calls") return CallsOf(rest);
    if (verb == "stages") return Stages();
    if (verb == "enum") return Enum(rest);
    if (verb == "types") return Types(rest);
    if (verb == "grep") return Grep(rest);
    if (verb == "members") return Members(rest);
    if (verb == "get") return Get(ctx, scene, rest);
    if (verb == "joints") return Joints(ctx, scene, rest);
    if (verb == "tree") return Tree(ctx, scene, rest);
    if (verb == "who") return Who(ctx, scene, rest);
    if (verb == "vec3") return Vec3Of(ctx, scene, rest);
    if (verb == "comps") return Comps(ctx, scene, rest);
    if (verb == "layers") return Layers(ctx, scene);
    if (verb == "guis" || verb == "nodes") return Guis(ctx, scene, verb, rest);
    throw std::runtime_error("not a command (write, enum, types, grep, members, get, joints, tree, comps, layers, guis, nodes, who, vec3)");
}

void RunConsoleFile(void* ctx, rt::Scene& scene) {
    const std::wstring consoleFile = g_dir + L"\\UHT.RE.console.txt";
    const std::string commands = ReadFile(consoleFile);
    if (commands.empty()) return;
    if (!DeleteFileW(consoleFile.c_str())) {
        log::Line("dev: could not delete UHT.RE.console.txt, so it is not run");
        return;
    }
    for (const std::string& line : Lines(commands)) {
        try {
            Command(ctx, scene, line);
        } catch (const std::exception& e) {
            log::Line("dev: %s: %s", line.c_str(), e.what());
        }
    }
}

LPTOP_LEVEL_EXCEPTION_FILTER g_logged = nullptr;

void NameOfType(const rt::Type* type, char* out, std::size_t size) {
    std::snprintf(out, size, "%s", rt::Tdb::Get().FullName(*type).c_str());
}

bool NameOf(void* object, char* out, std::size_t size) {
    __try {
        NameOfType(RT_SEH_TYPE(object), out, size);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// What the registers of a crash point at, each with the render layers above it, and a dump beside the console.
LONG WINAPI OnCrash(EXCEPTION_POINTERS* info) {
    // Every render thread may meet the same fault at once.
    static std::atomic_flag said;
    if (said.test_and_set()) Sleep(INFINITE);
    const CONTEXT& c = *info->ContextRecord;
    const struct { const char* name; DWORD64 at; } registers[] = {
        {"rax", c.Rax}, {"rbx", c.Rbx}, {"rcx", c.Rcx}, {"rdx", c.Rdx}, {"rsi", c.Rsi}, {"rdi", c.Rdi}, {"rbp", c.Rbp}, {"r8", c.R8},
        {"r9", c.R9},   {"r12", c.R12}, {"r13", c.R13}, {"r14", c.R14}, {"r15", c.R15}};
    constexpr std::size_t kLayerAbove = 0x40;
    for (const auto& r : registers) {
        std::uintptr_t at = static_cast<std::uintptr_t>(r.at);
        char name[128];
        log::Line("dev: crash: %s = %p", r.name, reinterpret_cast<void*>(at));
        for (int up = 0; up < 8 && at && NameOf(reinterpret_cast<void*>(at), name, sizeof name); ++up) {
            log::Line("dev: crash:   %d up: %p %s", up, reinterpret_cast<void*>(at), name);
            if (!rt::SafeRead(at + kLayerAbove, &at, sizeof at)) break;
        }
    }
    camera::SayEyes();
    const HANDLE file = CreateFileW((g_dir + L"\\crash.dmp").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION why{GetCurrentThreadId(), info, FALSE};
        const BOOL wrote = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file, MiniDumpWithIndirectlyReferencedMemory, &why, nullptr, nullptr);
        log::Line("dev: crash: the dump %s", wrote ? "is written" : "was not written");
        CloseHandle(file);
    }
    return g_logged ? g_logged(info) : EXCEPTION_CONTINUE_SEARCH;
}

}  // namespace

void Start(const std::wstring& dir) {
    g_dir = dir;
    ::cameraunlock::diagnostics::InstallCrashHandler();
    g_logged = SetUnhandledExceptionFilter(&OnCrash);
}

std::string CodeName(std::uintptr_t at) {
    const std::vector<Code>& index = CodeIndex();
    const auto after = std::upper_bound(index.begin(), index.end(), at, [](std::uintptr_t a, const Code& c) { return a < c.at; });
    const std::string rva = "exe+" + Hex(at - rt::Game().base);
    if (after == index.begin()) return rva;
    const Code& c = *(after - 1);
    // Past this, the address is more likely in code the type database does not list.
    constexpr std::uintptr_t kFar = 0x2000;
    if (at - c.at > kFar) return rva;
    return c.name + "+" + Hex(at - c.at) + " (" + rva + ")";
}

void Frame(void* ctx, rt::Scene& scene) {
    static std::uint64_t lastLook = 0;
    static std::string lastWatch;
    static std::vector<std::pair<std::string, std::string>> watched;
    const std::uint64_t now = GetTickCount64();
    if (g_dir.empty()) return;
    if (now - lastLook >= 1000) {
        lastLook = now;
        const std::string text = ReadFile(g_dir + L"\\UHT.RE.watch.txt");
        if (text != lastWatch) {
            lastWatch = text;
            watched.clear();
            for (const std::string& line : Lines(text)) watched.emplace_back(line, "\x01");
            log::Line("dev: watching %zu paths", watched.size());
        }
        RunConsoleFile(ctx, scene);
    }
    // Watches are read every frame, so a state that lasts a frame is seen.
    for (auto& [path, last] : watched) {
        std::string value;
        try {
            value = Show(Walk(ctx, scene, path, nullptr));
        } catch (const std::exception& e) {
            value = std::string("(") + e.what() + ")";
        }
        if (value == last) continue;
        last = value;
        log::Line("dev: watch %s = %s", path.c_str(), value.c_str());
    }
}

}  // namespace uht::re::dev
