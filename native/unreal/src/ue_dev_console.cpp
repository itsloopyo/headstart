// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ue_dev_console.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <format>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_names.h>
#include <cameraunlock/unreal/ue_object_sweep.h>
#include <cameraunlock/unreal/ue_objects.h>
#include "body_copy_flag.h"
#include "ue_engine.h"
#include "ue_path.h"

namespace uht::dev_console {
namespace {

namespace log = ::cameraunlock::logging;

const ue::Discovery* g_d = nullptr;
const cu::Reflection* g_refl = nullptr;
view::Scene* g_scene = nullptr;
std::wstring g_dir, g_watchFile, g_consoleFile;
std::uintptr_t g_controller = 0, g_pawn = 0;

const cu::Objects& O() { return g_d->objects; }
const cameraunlock::memory::Memory& M() { return *g_d->objects.mem; }

bool IEq(const std::string& a, const std::string& b) { return _stricmp(a.c_str(), b.c_str()) == 0; }
bool IHas(const std::string& hay, const std::string& needle) {
    if (needle.empty()) return true;
    std::string h = hay, n = needle;
    for (char& c : h) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    for (char& c : n) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return h.find(n) != std::string::npos;
}

// A class default object, an archetype, or a template loaded off disk.
bool IsTemplate(std::uintptr_t obj) {
    const cu::Objects& o = g_refl->Objs();
    return o.IsTemplate(obj) || (o.Flags(obj) & cu::kWasLoaded) != 0;
}

// A class and its supers, at most 64: a pointer that is not a class can make a
// cycle, and a walk that never ends hangs the game thread.
std::vector<std::uintptr_t> Chain(std::uintptr_t cls) {
    std::vector<std::uintptr_t> chain;
    for (std::uintptr_t c = cls; c && chain.size() < 64; c = g_refl->Super(c)) chain.push_back(c);
    return chain;
}

bool ClassIs(std::uintptr_t cls, const std::string& name) {
    for (std::uintptr_t c : Chain(cls))
        if (cu::NameMatches(name, O().Name(c))) return true;
    return false;
}

std::vector<std::uintptr_t> Instances(const std::string& cls, std::size_t max) {
    std::vector<std::uintptr_t> out;
    O().ForEach([&](std::uintptr_t obj) {
        if (IsTemplate(obj) || !ClassIs(O().Class(obj), cls)) return false;
        out.push_back(obj);
        return out.size() >= max;
    });
    return out;
}

std::vector<std::uintptr_t> Targets(const std::string& spec) {
    if (spec == "pawn") return {g_pawn};
    if (spec == "controller") return {g_controller};
    if (spec.rfind("0x", 0) == 0) return {static_cast<std::uintptr_t>(std::stoull(spec, nullptr, 16))};
    if (spec.rfind("first:", 0) == 0) return Instances(spec.substr(6), 1);
    if (spec.rfind("all:", 0) == 0) return Instances(spec.substr(4), 64);
    if (spec.rfind("cdo:", 0) == 0) {
        const std::string want = "Default__" + spec.substr(4);
        std::uintptr_t found = 0;
        O().ForEach([&](std::uintptr_t obj) {
            if (!IEq(O().Name(obj), want)) return false;
            found = obj;
            return true;
        });
        return {found};
    }
    throw std::invalid_argument("'" + spec + "' is not a target");
}

std::uintptr_t One(const std::string& spec) {
    const auto t = Targets(spec);
    if (t.empty() || !t[0]) throw std::invalid_argument("no object for '" + spec + "'");
    return t[0];
}

std::string Describe(std::uintptr_t obj) {
    if (!obj) return "null";
    char head[64];
    std::snprintf(head, sizeof(head), "0x%llx ", static_cast<unsigned long long>(obj));
    return head + O().ClassName(obj) + " " + O().PathName(obj);
}

// A field's value at `base`, printed; empty for a type not printed.
std::string Value(std::uintptr_t base, const cu::Field& f) {
    const std::uintptr_t at = base + static_cast<std::uintptr_t>(f.offset);
    char buf[160];
    if (f.type == "FloatProperty") std::snprintf(buf, sizeof(buf), "%.3f", M().Or0<float>(at));
    else if (f.type == "DoubleProperty") std::snprintf(buf, sizeof(buf), "%.3f", M().Or0<double>(at));
    else if (f.type == "IntProperty") std::snprintf(buf, sizeof(buf), "%d", M().Or0<std::int32_t>(at));
    else if (f.type == "Int64Property") std::snprintf(buf, sizeof(buf), "%lld", M().Or0<long long>(at));
    else if (f.type == "ByteProperty" || f.type == "EnumProperty")
        std::snprintf(buf, sizeof(buf), "%u", f.size == 1 ? M().Or0<std::uint8_t>(at) : M().Or0<std::uint32_t>(at));
    else if (f.type == "BoolProperty") {
        std::int32_t byte = 0;
        std::uint8_t mask = 0;
        if (!g_refl->BoolBit(f, byte, mask)) return "?";
        return (M().Or0<std::uint8_t>(base + static_cast<std::uintptr_t>(byte)) & mask) ? "true" : "false";
    } else if (f.type == "ObjectProperty" || f.type == "ClassProperty") return Describe(M().Ptr(at));
    else if (f.type == "StrProperty") {
        const std::uintptr_t data = M().Ptr(at);
        const std::int32_t n = M().Or0<std::int32_t>(at + 8);
        std::string s;
        for (std::int32_t i = 0; data && i < n && i < 120; ++i) {
            const wchar_t c = M().Or0<wchar_t>(data + static_cast<std::uintptr_t>(i) * 2);
            if (!c) break;
            s += c < 128 ? static_cast<char>(c) : '?';
        }
        return "\"" + s + "\"";
    } else if (f.type == "ArrayProperty") {
        std::snprintf(buf, sizeof(buf), "[%d at 0x%llx]", M().Or0<std::int32_t>(at + 8),
                      static_cast<unsigned long long>(M().Ptr(at)));
    } else if (f.type == "StructProperty") {
        const std::string st = O().Name(g_refl->PropertyStruct(f));
        std::string s = st + "(";
        const std::size_t real = g_refl->Layout().realSize;
        const std::int32_t n = f.size / static_cast<std::int32_t>(real);
        for (std::int32_t i = 0; i < n && i < 8; ++i) {
            const double v = real == 8 ? M().Or0<double>(at + i * 8) : M().Or0<float>(at + i * 4);
            std::snprintf(buf, sizeof(buf), "%s%.2f", i ? "," : "", v);
            s += buf;
        }
        return s + (n > 8 ? ",...)" : ")");
    } else return "";
    return buf;
}

// The UFunction `name` declared by `cls` or a class it derives from.
std::uintptr_t FindFunction(std::uintptr_t cls, const std::string& name) {
    const std::vector<std::uintptr_t> chain = Chain(cls);
    std::uintptr_t found = 0;
    std::size_t rank = chain.size();
    O().ForEach([&](std::uintptr_t obj) {
        const std::uintptr_t outer = O().Outer(obj);
        std::size_t at = chain.size();
        for (std::size_t i = 0; i < chain.size() && i < rank; ++i)
            if (chain[i] == outer) at = i;
        if (at >= rank || O().ClassName(obj) != "Function" || !IEq(O().Name(obj), name)) return false;
        found = obj, rank = at;
        return rank == 0;
    });
    return found;
}

void SetParam(std::vector<std::uint8_t>& frame, const cu::Field& f, const std::string& text,
              std::vector<std::wstring>& strings) {
    std::uint8_t* at = frame.data() + f.offset;
    if (f.type == "FloatProperty") { const float v = std::stof(text); std::memcpy(at, &v, 4); }
    else if (f.type == "DoubleProperty") { const double v = std::stod(text); std::memcpy(at, &v, 8); }
    else if (f.type == "IntProperty") { const std::int32_t v = std::stoi(text); std::memcpy(at, &v, 4); }
    else if (f.type == "Int64Property") { const long long v = std::stoll(text); std::memcpy(at, &v, 8); }
    else if (f.type == "ByteProperty" || f.type == "EnumProperty") {
        const std::uint32_t v = static_cast<std::uint32_t>(std::stoul(text));
        std::memcpy(at, &v, f.size < 4 ? static_cast<std::size_t>(f.size) : 4);
    } else if (f.type == "BoolProperty") {
        std::int32_t byte = 0;
        std::uint8_t mask = 0;
        if (!g_refl->BoolBit(f, byte, mask)) throw std::invalid_argument(f.name + ": its bit does not read");
        if (text == "1" || IEq(text, "true")) frame[static_cast<std::size_t>(byte)] |= mask;
        else frame[static_cast<std::size_t>(byte)] &= static_cast<std::uint8_t>(~mask);
    } else if (f.type == "ObjectProperty" || f.type == "ClassProperty") {
        const std::uintptr_t v = text == "null" ? 0 : One(text);
        std::memcpy(at, &v, sizeof(v));
    } else if (f.type == "StrProperty") {
        strings.emplace_back(text.begin(), text.end());
        const wchar_t* data = strings.back().c_str();
        const std::int32_t n = static_cast<std::int32_t>(strings.back().size() + 1);
        std::memcpy(at, &data, sizeof(data));
        std::memcpy(at + 8, &n, 4);
        std::memcpy(at + 12, &n, 4);
    } else if (f.type == "StructProperty") {
        const std::size_t real = g_refl->Layout().realSize;
        std::stringstream ss(text);
        std::string part;
        std::size_t i = 0;
        while (std::getline(ss, part, ',')) {
            if ((i + 1) * real > static_cast<std::size_t>(f.size)) throw std::invalid_argument(f.name + ": too many reals");
            if (real == 8) { const double v = std::stod(part); std::memcpy(at + i * 8, &v, 8); }
            else { const float v = std::stof(part); std::memcpy(at + i * 4, &v, 4); }
            ++i;
        }
    } else throw std::invalid_argument(f.name + " is a " + f.type + ", which the console cannot set");
}

void Call(std::uintptr_t object, const std::string& fnName, const std::vector<std::string>& args) {
    const std::uintptr_t fn = FindFunction(O().Class(object), fnName);
    if (!fn) throw std::invalid_argument(O().ClassName(object) + " has no function " + fnName);
    const std::int32_t size = g_refl->StructSize(fn);
    std::vector<std::uint8_t> frame(static_cast<std::size_t>(size > 0 ? size : 0) + 16, 0);
    const std::vector<cu::Field> params = g_refl->Properties(fn);
    std::vector<std::wstring> strings;
    for (const std::string& a : args) {
        const std::size_t eq = a.find('=');
        if (eq == std::string::npos) throw std::invalid_argument("'" + a + "' is not Param=value");
        const std::string key = a.substr(0, eq);
        bool set = false;
        for (const cu::Field& f : params)
            if (IEq(f.name, key)) SetParam(frame, f, a.substr(eq + 1), strings), set = true;
        if (!set) throw std::invalid_argument(fnName + " has no parameter " + key);
    }
    using ProcessEvent = void(__fastcall*)(std::uintptr_t, std::uintptr_t, void*);
    reinterpret_cast<ProcessEvent>(g_d->processEvent)(object, fn, frame.data());
    std::string out;
    const auto base = reinterpret_cast<std::uintptr_t>(frame.data());
    for (const cu::Field& f : params) out += " " + f.name + "=" + Value(base, f);
    log::Line("dev console: called %s on %s:%s", fnName.c_str(), Describe(object).c_str(), out.c_str());
}

void Props(std::uintptr_t object, const std::string& filter) {
    log::Line("dev console: %s", Describe(object).c_str());
    for (std::uintptr_t c : Chain(O().Class(object)))
        for (const cu::Field& f : g_refl->Properties(c))
            if (IHas(f.name, filter))
                log::Line("  %s.%s %s +0x%x = %s", O().Name(c).c_str(), f.name.c_str(), f.type.c_str(), f.offset,
                          Value(object, f).c_str());
}

void Set(std::uintptr_t object, const std::string& name, const std::string& text) {
    for (std::uintptr_t c : Chain(O().Class(object)))
        for (const cu::Field& f : g_refl->Properties(c)) {
            if (!IEq(f.name, name)) continue;
            const auto at = object + static_cast<std::uintptr_t>(f.offset);
            if (f.type == "FloatProperty") {
                *reinterpret_cast<float*>(at) = std::stof(text);
            } else if (f.type == "BoolProperty") {
                first_person::Flag bit;
                if (!g_refl->BoolBit(f, bit.byte, bit.mask)) throw std::invalid_argument(name + ": its bit does not read");
                bit.Set(object, text == "1" || IEq(text, "true"));
            } else if ((f.type == "ByteProperty" || f.type == "EnumProperty") && f.size == 1) {
                *reinterpret_cast<std::uint8_t*>(at) = static_cast<std::uint8_t>(std::stoul(text));
            } else {
                throw std::invalid_argument(name + " is a " + f.type + ", which set does not write");
            }
            log::Line("dev console: %s.%s is %s", Describe(object).c_str(), f.name.c_str(), Value(object, f).c_str());
            return;
        }
    throw std::invalid_argument(O().ClassName(object) + " has no " + name);
}

void Funcs(std::uintptr_t object, const std::string& filter) {
    const std::vector<std::uintptr_t> chain = Chain(O().Class(object));
    O().ForEach([&](std::uintptr_t obj) {
        // The outer first: a pointer compare, where a class name is a string built off the name pool.
        const std::uintptr_t outer = O().Outer(obj);
        bool mine = false;
        for (std::uintptr_t c : chain) mine = mine || c == outer;
        if (!mine || O().ClassName(obj) != "Function") return false;
        const std::string name = O().Name(obj);
        if (!IHas(name, filter)) return false;
        std::string ps;
        for (const cu::Field& f : g_refl->Properties(obj)) ps += " " + f.name + ":" + f.type;
        log::Line("  %s:%s(%s)", O().Name(outer).c_str(), name.c_str(), ps.c_str());
        return false;
    });
}

std::optional<cu::Field> FieldOf(std::uintptr_t obj, const std::string& name) {
    return g_refl->Find(O().Class(obj), name);
}

void Tree(std::uintptr_t widget, int depth) {
    if (!widget || depth > 24) return;
    std::string line(static_cast<std::size_t>(depth) * 2, ' ');
    line += Describe(widget);
    for (const char* name : {"Visibility", "RenderTransform", "RenderOpacity", "bIsVariable"})
        if (const auto f = FieldOf(widget, name)) line += std::string(" ") + name + "=" + Value(widget, *f);
    if (const auto slot = FieldOf(widget, "Slot")) {
        const std::uintptr_t s = M().Ptr(widget + static_cast<std::uintptr_t>(slot->offset));
        if (s) {
            line += " slot " + O().ClassName(s);
            if (const auto ld = FieldOf(s, "LayoutData")) line += " LayoutData=" + Value(s, *ld);
            if (const auto pd = FieldOf(s, "Padding")) line += " Padding=" + Value(s, *pd);
        }
    }
    log::Line("dev console: %s", line.c_str());
    if (const auto wt = FieldOf(widget, "WidgetTree")) {
        const std::uintptr_t tree = M().Ptr(widget + static_cast<std::uintptr_t>(wt->offset));
        if (tree)
            if (const auto root = FieldOf(tree, "RootWidget"))
                Tree(M().Ptr(tree + static_cast<std::uintptr_t>(root->offset)), depth + 1);
    }
    if (const auto slots = FieldOf(widget, "Slots")) {
        const std::uintptr_t data = M().Ptr(widget + static_cast<std::uintptr_t>(slots->offset));
        const std::int32_t n = M().Or0<std::int32_t>(widget + static_cast<std::uintptr_t>(slots->offset) + 8);
        for (std::int32_t i = 0; data && i < n && i < 64; ++i) {
            const std::uintptr_t s = M().Ptr(data + static_cast<std::uintptr_t>(i) * 8);
            if (!s) continue;
            if (const auto c = FieldOf(s, "Content")) Tree(M().Ptr(s + static_cast<std::uintptr_t>(c->offset)), depth + 1);
        }
    }
}

std::vector<std::string> Words(const std::string& line) {
    std::vector<std::string> w;
    std::stringstream ss(line);
    for (std::string s; ss >> s;) w.push_back(s);
    return w;
}

// Runs `line` and returns true when its verb is exec, call, props, funcs,
// tree or set (a bad line throws); false for any other verb.
bool Run(const std::string& line, std::uintptr_t controller, std::uintptr_t pawn) {
    const std::vector<std::string> w = Words(line);
    if (w.empty()) return false;
    const std::string& verb = w[0];
    if (verb != "exec" && verb != "call" && verb != "props" && verb != "funcs" && verb != "tree" && verb != "set") return false;
    g_controller = controller, g_pawn = pawn;
    log::Line("dev console: > %s", line.c_str());
    if (verb == "exec") {
        const std::uintptr_t kismet = One("cdo:KismetSystemLibrary");
        // Run lines arrive trimmed of nothing but trailing space, so the
        // command is what follows the verb's own word.
        const std::size_t at = line.find(verb) + verb.size();
        const std::size_t from = line.find_first_not_of(" 	", at);
        if (from == std::string::npos) throw std::invalid_argument("exec needs a command");
        const std::string rest = line.substr(from);
        std::string wc = "WorldContextObject=0x", sp = "SpecificPlayer=0x";
        char hex[32];
        std::snprintf(hex, sizeof(hex), "%llx", static_cast<unsigned long long>(g_controller));
        Call(kismet, "ExecuteConsoleCommand", {wc + hex, "Command=" + rest, sp + hex});
    } else if (verb == "call" && w.size() >= 3) {
        const std::vector<std::string> args(w.begin() + 3, w.end());
        for (std::uintptr_t t : Targets(w[1]))
            if (t) Call(t, w[2], args);
    } else if (verb == "props" && w.size() >= 2) {
        for (std::uintptr_t t : Targets(w[1]))
            if (t) Props(t, w.size() > 2 ? w[2] : "");
    } else if (verb == "funcs" && w.size() >= 2) {
        Funcs(One(w[1]), w.size() > 2 ? w[2] : "");
    } else if (verb == "set" && w.size() == 4) {
        for (std::uintptr_t t : Targets(w[1]))
            if (t) Set(t, w[2], w[3]);
    } else if (verb == "tree" && w.size() >= 2) {
        for (std::uintptr_t t : Targets(w[1])) Tree(t, 0);
    } else {
        throw std::invalid_argument(verb + ": too few words");
    }
    return true;
}

std::string FileText(const std::wstring& file) {
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    std::string text(64 * 1024, '\0');
    DWORD got = 0;
    ReadFile(h, text.data(), static_cast<DWORD>(text.size()), &got, nullptr);
    CloseHandle(h);
    text.resize(got);
    return text;
}

std::vector<std::string> Lines(const std::string& text) {
    std::vector<std::string> lines;
    std::size_t at = 0;
    while (at < text.size()) {
        std::size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.empty() && line[0] != '#') lines.push_back(line);
        at = end + 1;
    }
    return lines;
}

std::string Brief(std::uintptr_t o) {
    if (!o) return "null";
    char buf[32];
    std::snprintf(buf, sizeof buf, " @%llx", static_cast<unsigned long long>(o));
    return g_d->objects.Name(o) + " (" + g_d->objects.ClassName(o) + ")" + buf;
}

std::string NameAt(std::int32_t index) {
    return index > 0 ? cu::NameString(*g_d->objects.mem, g_d->objects.names, static_cast<std::uint32_t>(index))
                     : std::string("None");
}

// One property's value: `field` is its FField, `container` what holds it.
std::string ShownValue(const cu::Field& field, std::uintptr_t container) {
    const auto& mem = *g_d->objects.mem;
    const std::uintptr_t a = container + static_cast<std::uintptr_t>(field.offset);
    const std::string& type = field.type;
    char buf[160];
    if (type == "BoolProperty") {
        std::int32_t byte = 0;
        std::uint8_t mask = 0;
        if (!g_refl->BoolBit(field, byte, mask)) return "bool ?";
        return (mem.Or0<std::uint8_t>(container + static_cast<std::uintptr_t>(byte)) & mask) ? "true" : "false";
    }
    if (type == "FloatProperty") return std::snprintf(buf, sizeof buf, "%g", mem.Or0<float>(a)), buf;
    if (type == "DoubleProperty") return std::snprintf(buf, sizeof buf, "%g", mem.Or0<double>(a)), buf;
    if (type == "Int8Property") return std::to_string(mem.Or0<std::int8_t>(a));
    if (type == "Int16Property") return std::to_string(mem.Or0<std::int16_t>(a));
    if (type == "IntProperty") return std::to_string(mem.Or0<std::int32_t>(a));
    if (type == "Int64Property") return std::to_string(mem.Or0<std::int64_t>(a));
    if (type == "ByteProperty" || type == "EnumProperty" || type == "UInt16Property" || type == "UInt32Property" ||
        type == "UInt64Property") {
        // An enum is as wide as its underlying integer.
        switch (field.size) {
            case 1: return std::to_string(mem.Or0<std::uint8_t>(a));
            case 2: return std::to_string(mem.Or0<std::uint16_t>(a));
            case 4: return std::to_string(mem.Or0<std::uint32_t>(a));
            case 8: return std::to_string(mem.Or0<std::uint64_t>(a));
            default: return "size " + std::to_string(field.size) + "?";
        }
    }
    if (type == "ObjectProperty" || type == "ObjectPtrProperty" || type == "ClassProperty" || type == "ClassPtrProperty")
        return Brief(mem.Ptr(a));
    if (type == "WeakObjectProperty") {
        const std::int32_t index = mem.Or0<std::int32_t>(a);
        return "weak " + Brief(index > 0 ? cu::ObjectAt(mem, g_d->objects.array, index) : 0);
    }
    if (type == "NameProperty") return cu::FNameToString(mem, g_d->objects.names, a);
    if (type == "StructProperty") {
        const std::string s = g_d->objects.Name(g_refl->PropertyStruct(field));
        const bool d = g_d->layout.realSize == 8;
        const auto r = [&](int i) { return d ? mem.Or0<double>(a + 8 * i) : double(mem.Or0<float>(a + 4 * i)); };
        if (s == "Vector" || s == "Rotator")
            return std::snprintf(buf, sizeof buf, "%s (%.2f %.2f %.2f)", s.c_str(), r(0), r(1), r(2)), buf;
        if (s == "Vector2D") return std::snprintf(buf, sizeof buf, "Vector2D (%.2f %.2f)", r(0), r(1)), buf;
        return "struct " + s;
    }
    return {};
}

void Show(std::uintptr_t type, std::uintptr_t base, const std::string& prefix, int depth) {
    const auto& mem = *g_d->objects.mem;
    int supers = 0;
    for (std::uintptr_t s = type; s && supers < 64; s = g_refl->Super(s), ++supers) {
        const std::string owner = g_d->objects.Name(s);
        for (const cu::Field& f : g_refl->Properties(s)) {
            if (f.type == "ArrayProperty") {
                const std::uintptr_t a = base + static_cast<std::uintptr_t>(f.offset);
                const std::uintptr_t data = mem.Ptr(a);
                const std::int32_t count = mem.Or0<std::int32_t>(a + 8);
                cu::Field inner;
                inner.addr = ue::ArrayInner(*g_refl, f);
                inner.type = inner.addr ? g_refl->FieldType(inner.addr) : std::string{};
                inner.size = inner.addr ? mem.Or0<std::int32_t>(inner.addr + g_d->layout.elementSize) : 0;
                log::Line("show: %s%s = array of %d %s [%s, +0x%x]", prefix.c_str(), f.name.c_str(), count,
                          inner.type.c_str(), owner.c_str(), f.offset);
                if (!data || inner.size <= 0 || count <= 0 || depth > 1) continue;
                for (std::int32_t i = 0; i < count && i < 24; ++i) {
                    const std::uintptr_t e = data + static_cast<std::uintptr_t>(i) * static_cast<std::uintptr_t>(inner.size);
                    if (inner.type == "StructProperty") {
                        Show(g_refl->PropertyStruct(inner), e, prefix + f.name + "[" + std::to_string(i) + "].", depth + 1);
                    } else if (const std::string v = ShownValue(inner, e); !v.empty()) {
                        log::Line("show: %s%s[%d] = %s", prefix.c_str(), f.name.c_str(), i, v.c_str());
                    }
                }
                continue;
            }
            // What a camera's picture is finished with lies this deep in it.
            if (constexpr std::array kInto{"CameraCacheEntry", "TViewTarget", "MinimalViewInfo", "PostProcessSettings", "WeightedBlendables"};
                f.type == "StructProperty" && std::ranges::count(kInto, g_d->objects.Name(g_refl->PropertyStruct(f)))) {
                Show(g_refl->PropertyStruct(f), base + static_cast<std::uintptr_t>(f.offset), prefix + f.name + ".", depth);
                continue;
            }
            const std::string v = ShownValue(f, base);
            log::Line("show: %s%s = %s [%s %s, +0x%x]", prefix.c_str(), f.name.c_str(), v.empty() ? "?" : v.c_str(),
                      owner.c_str(), f.type.c_str(), f.offset);
        }
    }
}

std::string PathValue(const std::optional<ue::Value>& v, const std::string& why) {
    if (!v) return "unreadable: " + why;
    switch (v->kind) {
        case ue::Value::Kind::Bool: return v->i ? "true" : "false";
        case ue::Value::Kind::Int: return std::to_string(v->i);
        case ue::Value::Kind::Real: return std::to_string(v->real);
        case ue::Value::Kind::Object: return Brief(v->object);
    }
    return "?";
}

// Where `spec` (an address, or the first object named so) is held: inside
// live objects, then anywhere in the process's committed memory, the main
// module's part as RVAs.
void RefsTo(const std::string& spec) {
    if (spec.empty()) throw std::invalid_argument("refs needs a name or an address");
    std::uintptr_t value = 0;
    if (spec.rfind("0x", 0) == 0) {
        value = static_cast<std::uintptr_t>(std::stoull(spec, nullptr, 16));
    } else {
        O().ForEach([&](std::uintptr_t o) {
            if (!cu::NameMatches(spec, O().Name(o))) return false;
            value = o;
            return true;
        });
    }
    if (!value) throw std::invalid_argument("refs: nothing named " + spec);
    log::Line("refs: %s", Brief(value).c_str());
    int inObjects = 0;
    std::vector<std::uint8_t> buf;
    O().ForEach([&](std::uintptr_t o) {
        const std::int32_t size = g_refl->StructSize(O().Class(o));
        if (size <= 0 || size > (1 << 20)) return false;
        buf.resize(static_cast<std::size_t>(size));
        if (!M().Read(o, buf.data(), buf.size())) return false;
        for (std::size_t at = 0; at + 8 <= buf.size(); at += 8) {
            std::uintptr_t v;
            std::memcpy(&v, buf.data() + at, 8);
            if (v != value) continue;
            log::Line("refs: held by %s +0x%llx", Brief(o).c_str(), static_cast<unsigned long long>(at));
            if (++inObjects >= 40) return true;
        }
        return false;
    });
    // The copies read so far would answer the memory scan with themselves.
    std::vector<std::uint8_t>().swap(buf);
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    const std::uintptr_t end = base + nt->OptionalHeader.SizeOfImage;
    std::vector<std::uint8_t> chunk(1 << 20);
    const auto own = reinterpret_cast<std::uintptr_t>(chunk.data());
    ULONG_PTR stackLow = 0, stackHigh = 0;
    GetCurrentThreadStackLimits(&stackLow, &stackHigh);
    int inMemory = 0;
    MEMORY_BASIC_INFORMATION mbi;
    for (std::uintptr_t at = 0x10000; inMemory < 60 && VirtualQuery(reinterpret_cast<void*>(at), &mbi, sizeof mbi);
         at = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize) {
        const DWORD readable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                               PAGE_EXECUTE_WRITECOPY;
        if (mbi.State != MEM_COMMIT || !(mbi.Protect & readable) || (mbi.Protect & PAGE_GUARD)) continue;
        const auto region = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
        for (std::size_t off = 0; off < mbi.RegionSize && inMemory < 60; off += chunk.size()) {
            const std::size_t n = std::min(chunk.size(), mbi.RegionSize - off);
            SIZE_T got = 0;
            if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(region + off), chunk.data(), n, &got)) continue;
            for (std::size_t i = 0; i + 8 <= got; i += 8) {
                std::uintptr_t v;
                std::memcpy(&v, chunk.data() + i, 8);
                const std::uintptr_t where = region + off + i;
                if (v != value || (where >= own && where < own + chunk.size()) || (where >= stackLow && where < stackHigh))
                    continue;
                if (where >= base && where < end)
                    log::Line("refs: at module RVA 0x%llx", static_cast<unsigned long long>(where - base));
                else
                    log::Line("refs: at 0x%llx", static_cast<unsigned long long>(where));
                if (++inMemory >= 60) break;
            }
        }
    }
    log::Line("refs: %d in objects, %d in memory", inObjects, inMemory);
}

void Command(const std::string& line, const view::Roots& r) {
    const std::size_t space = line.find(' ');
    const std::string verb = line.substr(0, space);
    const std::string rest = space == std::string::npos ? std::string{} : line.substr(space + 1);
    // exec, call, props, funcs, tree and set: ue_dev_console.h.
    if (Run(line, r.controller, r.pawn)) return;
    if (verb == "find") {
        int shown = 0;
        g_d->objects.ForEach([&](std::uintptr_t o) {
            if (g_d->objects.Name(o).rfind("Default__", 0) == 0 || !g_scene->ClassMatches(o, {rest})) return false;
            log::Line("find: %s in %s", Brief(o).c_str(), Brief(g_d->objects.Outer(o)).c_str());
            return ++shown >= 40;
        });
        log::Line("find: %s: %d shown", rest.c_str(), shown);
        return;
    }
    if (verb == "named") {
        int shown = 0;
        g_d->objects.ForEach([&](std::uintptr_t o) {
            if (!cu::NameMatches(rest, g_d->objects.Name(o))) return false;
            log::Line("named: %s in %s", Brief(o).c_str(), Brief(g_d->objects.Outer(o)).c_str());
            return ++shown >= 60;
        });
        log::Line("named: %s: %d shown", rest.c_str(), shown);
        return;
    }
    if (verb == "in") {
        int shown = 0;
        g_d->objects.ForEach([&](std::uintptr_t o) {
            if (!cu::NameMatches(rest, g_d->objects.Name(g_d->objects.Outer(o)))) return false;
            log::Line("in: %s", Brief(o).c_str());
            return ++shown >= 400;
        });
        log::Line("in: %s: %d shown", rest.c_str(), shown);
        return;
    }
    if (verb == "refs") {
        RefsTo(rest);
        return;
    }
    std::uintptr_t object = 0;
    if (verb == "showat") {
        object = static_cast<std::uintptr_t>(std::stoull(rest, nullptr, 16));
        if (!g_d->objects.Class(object)) throw std::invalid_argument("no object at " + rest);
    } else if (verb == "show" || verb == "bones") {
        // A bare root is no path to ParsePath, which wants something in it.
        if (rest.rfind("0x", 0) == 0) {
            object = static_cast<std::uintptr_t>(std::stoull(rest, nullptr, 16));
            if (!g_d->objects.Class(object)) throw std::invalid_argument("no object at " + rest);
        } else if (rest == "controller" || rest == "pawn" || rest == "camera_manager" || rest == "view_target") {
            object = rest == "controller" ? r.controller : rest == "pawn" ? r.pawn
                   : rest == "camera_manager" ? r.manager : r.viewTarget;
        } else {
            const ue::Path path = ue::ParsePath(rest);
            std::string why;
            const auto v = g_scene->Read(path, r, why);
            if (!v || v->kind != ue::Value::Kind::Object || !v->object)
                throw std::invalid_argument(path.text + " is no object (" + PathValue(v, why) + ")");
            object = v->object;
        }
        if (!object) throw std::invalid_argument(rest + " is null");
        // GetBoneName on anything else would run a native function on the wrong class.
        if (verb == "bones" && !g_scene->ClassMatches(object, {"SkinnedMeshComponent"}))
            throw std::invalid_argument(rest + " is " + Brief(object) + ", not a SkinnedMeshComponent");
    } else {
        throw std::invalid_argument("not a command: find, named, in, refs, show, showat, bones, exec, call, props, funcs, tree or set");
    }
    if (verb == "bones") {
        const cu::ScriptFunction getName(*g_refl, g_d->processEvent, "/Script/Engine.SkinnedMeshComponent:GetBoneName");
        const cu::ScriptFunction getParent(*g_refl, g_d->processEvent, "/Script/Engine.SkinnedMeshComponent:GetParentBone");
        const cu::ScriptFunction getPlace(*g_refl, g_d->processEvent, "/Script/Engine.SceneComponent:GetSocketLocation");
        std::string names;
        int n = 0;
        for (std::int32_t i = 0; i < 400; ++i) {
            cu::ScriptFunction::Frame f(getName);
            f.Set("BoneIndex", i);
            f.Call(object);
            const std::uint8_t* name = f.Bytes("ReturnValue");
            std::int32_t index = 0;
            std::memcpy(&index, name, sizeof(index));
            if (index <= 0) break;
            cu::ScriptFunction::Frame p(getParent);
            p.SetBytes("BoneName", name, static_cast<std::size_t>(getName.Param("ReturnValue").size));
            p.Call(object);
            std::int32_t parent = 0;
            std::memcpy(&parent, p.Bytes("ReturnValue"), sizeof(parent));
            cu::ScriptFunction::Frame at(getPlace);
            at.SetBytes("InSocketName", name, static_cast<std::size_t>(getName.Param("ReturnValue").size));
            at.Call(object);
            double place[3] = {};
            const bool reals = getPlace.Param("ReturnValue").size == sizeof(place);
            for (std::size_t k = 0; k < 3; ++k)
                place[k] = reals ? reinterpret_cast<const double*>(at.Bytes("ReturnValue"))[k] : reinterpret_cast<const float*>(at.Bytes("ReturnValue"))[k];
            names += (names.empty() ? "" : ", ") + std::to_string(i) + " " + NameAt(index) + " < " + NameAt(parent) +
                     std::format(" {:.0f},{:.0f},{:.0f}", place[0], place[1], place[2]);
            // A log line holds 2,047 characters, about 35 bones.
            if (++n % 25 == 0) {
                log::Line("bones: %s: %s", Brief(object).c_str(), names.c_str());
                names.clear();
            }
        }
        log::Line("bones: %s: %s", Brief(object).c_str(), names.c_str());
        log::Line("bones: %s has %d", Brief(object).c_str(), n);
        return;
    }
    log::Line("show: %s is %s, outer %s", rest.c_str(), Brief(object).c_str(),
              Brief(g_d->objects.Outer(object)).c_str());
    Show(g_d->objects.Class(object), object, "", 0);
}

}  // namespace

void Tick(std::uintptr_t controller) {
    static std::uint64_t lastLook = 0;
    static std::string lastWatch;
    static std::vector<std::pair<ue::Path, std::string>> watched;
    const std::uint64_t now = GetTickCount64();
    if (g_dir.empty() || now - lastLook < 100) return;
    lastLook = now;
    // The watch once a second: a path that keeps changing would write a line
    // every 100 ms.
    static std::uint64_t lastWatchLook = 0;
    const bool watchNow = now - lastWatchLook >= 1000;
    if (watchNow) lastWatchLook = now;
    const view::Roots roots = g_scene->RootsOf(controller);
    if (watchNow) {
        if (std::string watch = FileText(g_watchFile); watch != lastWatch) {
            lastWatch = std::move(watch);
            watched.clear();
            for (const std::string& line : Lines(lastWatch)) {
                try {
                    watched.emplace_back(ue::ParsePath(line), std::string("\x01"));
                } catch (const std::exception& e) {
                    log::Line("watch: %s is not a path: %s", line.c_str(), e.what());
                }
            }
            log::Line("watch: %zu paths", watched.size());
        }
        for (auto& [path, last] : watched) {
            std::string why;
            const std::string value = PathValue(g_scene->Read(path, roots, why), why);
            if (value == last) continue;
            last = value;
            log::Line("watch: %s = %s", path.text.c_str(), value.c_str());
        }
    }
    const std::string commands = FileText(g_consoleFile);
    if (commands.empty()) return;
    // Looked at ten times a second, so a file that stays undeletable is logged once.
    static bool toldUndeletable = false;
    if (!DeleteFileW(g_consoleFile.c_str())) {
        if (!toldUndeletable) log::Line("dev console: could not delete CameraUnlockConsole.txt, so it is not run");
        toldUndeletable = true;
        return;
    }
    toldUndeletable = false;
    for (const std::string& line : Lines(commands)) {
        try {
            Command(line, roots);
        } catch (const std::exception& e) {
            log::Line("dev console: %s: %s", line.c_str(), e.what());
        }
    }
}

void Start(const ue::Discovery& discovery, const cu::Reflection& refl, view::Scene& scene, const std::wstring& dir) {
    g_d = &discovery;
    g_refl = &refl;
    g_scene = &scene;
    g_watchFile = dir + L"\\CameraUnlockWatch.txt";
    g_consoleFile = dir + L"\\CameraUnlockConsole.txt";
    g_dir = dir;
}

}  // namespace uht::dev_console
