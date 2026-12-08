// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "props.h"

#include <algorithm>
#include <array>
#include <set>
#include <stdexcept>
#include <utility>

#include "insn.h"

namespace uht::mtf::props {
namespace {

using insn::Insn;

constexpr std::size_t kMaxInsns = 20000;

#ifdef _WIN64
constexpr int kVolatile[] = {insn::kEax, insn::kEcx, insn::kEdx, insn::kR8, insn::kR9, insn::kR10, insn::kR11};
bool IsFrame(int base) { return base == insn::kEsp || base == insn::kEbp; }
#else
constexpr int kVolatile[] = {insn::kEax, insn::kEcx, insn::kEdx};
bool IsFrame(int base) { return base == insn::kEsp; }
#endif
// A stack slot, counted from esp as it was at the last call; one off rbp is
// kept apart from those off rsp.
std::int32_t Slot(const Insn& in, std::int32_t pushed) {
    return in.base == insn::kEbp ? in.disp + 0x1000000 : in.disp - pushed;
}

// What one call of a createProperty was handed on the stack, by the slot each
// went to counted from esp as it was at the call before: names, immediates
// and fields' addresses off `this`.
struct Call {
    std::map<std::int32_t, std::string> names;
    std::map<std::int32_t, std::uint32_t> imms;
    std::map<std::int32_t, std::uint32_t> fields;
};

std::vector<Call> Collect(const image::Image& img, std::uintptr_t fn, Moved moved) {
    std::vector<Call> calls;
    if (!img.InCode(fn)) return calls;
    // Which registers hold `this`, and which hold this + offset.
    std::array<bool, 16> isThis{};
    isThis[insn::kEcx] = true;
    std::array<std::optional<std::uint32_t>, 16> fieldIn{};
    // 64-bit: which registers hold a name, loaded by a lea of [rip + string].
    std::array<std::string, 16> nameIn{};
    // What has been stored to the stack since the last call. A field's
    // address may be stored before its name, with a push between.
    Call call;
    std::map<std::int32_t, std::string>& names = call.names;
    std::map<std::int32_t, std::uint32_t>& types = call.imms;
    std::map<std::int32_t, std::uint32_t>& fields = call.fields;
    std::int32_t pushed = 0;
    const auto settle = [&] {
        if (!names.empty()) calls.push_back(call);
        names.clear();
        types.clear();
        fields.clear();
        pushed = 0;
    };
    std::uintptr_t at = fn;
    for (std::size_t n = 0; n < kMaxInsns && img.InCode(at) && img.InCode(at + 15); ++n) {
        const Insn in = insn::Decode(at);
        if (in.error || in.Ret() || in.op == 0xCC) break;
        at = in.Next();
        // A createProperty that only jumps on to its parent's.
        if (n == 0 && in.op == 0xE9) {
            at = in.target;
            continue;
        }
        // mov r, r2 (8B /r mod 3, or 89 /r mod 3)
        if ((in.op == 0x8B || in.op == 0x89) && in.modrm && in.mod == 3) {
            const int to = in.op == 0x8B ? in.reg : in.rm;
            const int from = in.op == 0x8B ? in.rm : in.reg;
            isThis[to] = isThis[from];
            fieldIn[to] = fieldIn[from];
            nameIn[to] = nameIn[from];
            continue;
        }
#ifdef _WIN64
        // lea r, [rip + string]: a name on its way to the entry
        if (in.op == 0x8D && in.ripTarget) {
            const std::string s = img.InData(in.ripTarget) ? img.CString(in.ripTarget) : std::string();
            isThis[in.reg] = false;
            fieldIn[in.reg] = std::nullopt;
            nameIn[in.reg] = s.size() >= 2 && s[0] == 'm' ? s : std::string();
            continue;
        }
#endif
        // lea r, [this + disp], or [r2 + disp] where r2 holds a field's address
        if (in.op == 0x8D && in.Memory() && in.base >= 0 && in.index < 0) {
            const std::optional<std::uint32_t> from =
                isThis[in.base] ? std::optional<std::uint32_t>(0) : moved == Moved::Read ? fieldIn[in.base] : std::nullopt;
            isThis[in.reg] = false;
            fieldIn[in.reg] = from ? std::optional<std::uint32_t>(*from + static_cast<std::uint32_t>(in.disp)) : std::nullopt;
            nameIn[in.reg].clear();
            continue;
        }
        // add r, imm and sub r, imm (83 /0, 81 /0, 83 /5, 81 /5) on this or a
        // field's address.
        if (moved == Moved::Read && (in.op == 0x83 || in.op == 0x81) && in.mod == 3 && (in.reg == 0 || in.reg == 5) &&
            in.rm != insn::kEsp) {
            const std::optional<std::uint32_t> from = isThis[in.rm] ? std::optional<std::uint32_t>(0) : fieldIn[in.rm];
            isThis[in.rm] = false;
            fieldIn[in.rm] = from ? std::optional<std::uint32_t>(in.reg == 0 ? *from + in.imm : *from - in.imm) : std::nullopt;
            continue;
        }
        // push r, push imm: the stack's slots move down a pointer
        if ((in.op >= 0x50 && in.op <= 0x57) || in.op == 0x68 || in.op == 0x6A) {
            pushed += sizeof(void*);
            continue;
        }
        if (in.op >= 0x58 && in.op <= 0x5F) {
            pushed -= sizeof(void*);
            isThis[in.reg] = false;
            fieldIn[in.reg] = std::nullopt;
            nameIn[in.reg].clear();
            continue;
        }
        // mov [esp + d], imm: a name, or a type after one
        if (in.op == 0xC7 && in.Memory() && IsFrame(in.base) && in.index < 0 && in.hasImm) {
            const std::int32_t slot = Slot(in, pushed);
#ifdef _WIN64
            const std::string s;
#else
            const std::string s = img.InData(in.imm) ? img.CString(in.imm) : std::string();
#endif
            fields.erase(slot);
            if (s.size() >= 2 && s[0] == 'm') names[slot] = s;
            else types[slot] = in.imm;
            continue;
        }
        // mov dword ptr [esp + d], r: the field's address, when r holds one
        if (in.op == 0x89 && in.Memory() && IsFrame(in.base) && in.index < 0) {
            const std::int32_t slot = Slot(in, pushed);
            if (!nameIn[in.reg].empty()) {
                names[slot] = nameIn[in.reg];
                fields.erase(slot);
                continue;
            }
            std::optional<std::uint32_t> off = fieldIn[in.reg];
            if (!off && isThis[in.reg]) off = 0;
            if (off) fields[slot] = *off;
            else fields.erase(slot);
            continue;
        }
        // Anything else that writes a register forgets what it held.
        if (in.modrm && in.mod == 3 && (in.op == 0x33 || in.op == 0x2B || in.op == 0x03 || in.op == 0x0B || in.op == 0x23)) {
            isThis[in.reg] = false;
            fieldIn[in.reg] = std::nullopt;
            nameIn[in.reg].clear();
        } else if (in.op >= 0xB8 && in.op <= 0xBF) {
            isThis[in.reg] = false;
            fieldIn[in.reg] = std::nullopt;
            nameIn[in.reg].clear();
        } else if (in.op == 0x8B && in.modrm) {
            isThis[in.reg] = false;
            fieldIn[in.reg] = std::nullopt;
            nameIn[in.reg].clear();
        } else if (in.op == 0xE8) {
            // A call takes what was stored for it, and may pop what was pushed
            // for it: the slots count afresh from esp after it. It leaves the
            // volatile registers to the callee.
            settle();
            for (int r : kVolatile) {
                isThis[r] = false;
                fieldIn[r] = std::nullopt;
                nameIn[r].clear();
            }
        }
    }
    settle();
    return calls;
}

}  // namespace

std::string TypeName(const dti::PropertySchema& schema, std::uint32_t code) {
    const std::uint32_t at = code & kTypeCode;
    return at < schema.types.size() ? schema.types[at] : std::string();
}

namespace {

Type TypeOf(const dti::PropertySchema& schema, std::uint32_t code) {
    static const std::map<std::string, Type> kNamed{
        {"class", Type::Class}, {"classref", Type::ClassRef}, {"bool", Type::Bool},  {"u8", Type::U8},   {"u16", Type::U16},
        {"u32", Type::U32},     {"u64", Type::U64},           {"s8", Type::S8},      {"s16", Type::S16}, {"s32", Type::S32},
        {"s64", Type::S64},     {"f32", Type::F32},           {"f64", Type::F64},    {"rect", Type::Rect}, {"vector3", Type::Vector3}};
    // A name may come twice (MonsterHunterWorld.exe has "bool" at 3 and 75), so a type is its name's first place only.
    const std::string name = TypeName(schema, code);
    const auto it = kNamed.find(name);
    if (it == kNamed.end() || static_cast<std::uint32_t>(std::find(schema.types.begin(), schema.types.end(), name) - schema.types.begin()) != (code & kTypeCode))
        return Type::Other;
    return it->second;
}

std::map<std::string, Field> Pair(const std::vector<Call>& calls, const dti::PropertySchema& schema) {
    std::map<std::string, Field> out;
    for (const Call& c : calls)
        for (const auto& [slot, name] : c.names) {
            const auto field = c.fields.find(slot + schema.fieldAfter);
            if (field == c.fields.end() || out.count(name)) continue;
            const auto type = c.imms.find(slot + schema.typeAfter);
            const std::uint32_t code = type == c.imms.end() ? 0u : type->second;
            out[name] = Field{field->second, TypeOf(schema, code), code};
        }
    return out;
}

// The one distance after a name, from `from` up to `to` a dword at a time,
// that `holds` takes for the most names in `calls`.
template <class F>
std::int32_t Distance(const std::vector<Call>& calls, std::int32_t from, std::int32_t to, const char* what, F&& holds) {
    int best = 0;
    std::vector<std::int32_t> at;
    for (std::int32_t d = from; d < to; d += 4) {
        int n = 0;
        for (const Call& c : calls)
            for (const auto& [slot, name] : c.names) n += holds(c, slot + d) ? 1 : 0;
        if (n > best) {
            best = n;
            at.clear();
        }
        if (n == best && n) at.push_back(d);
    }
    if (best < kMinEntries) throw std::runtime_error(std::string("uCamera's createProperty stores ") + what + " after too few of its names");
    if (at.size() != 1) throw std::runtime_error(std::string("uCamera's createProperty stores ") + what + " at more than one distance from its names");
    return at.front();
}

}  // namespace

std::vector<std::string> FindTypeNames(const image::Image& img) {
    std::vector<image::Range> data = img.ReadOnly();
    data.insert(data.end(), img.Writable().begin(), img.Writable().end());
    std::vector<int> undefined{0};
    for (const char* c = "undefined"; *c; ++c) undefined.push_back(static_cast<unsigned char>(*c));
    undefined.push_back(0);
    std::set<std::uintptr_t> strings;
    for (const image::Range& r : data)
        for (std::uintptr_t hit : image::Find(r, undefined)) strings.insert(hit + 1);
    std::optional<std::uintptr_t> table;
    for (const image::Range& r : data)
        for (std::uintptr_t t = (r.begin + dti::kP - 1) & ~(dti::kP - 1); t + 3 * dti::kP <= r.end; t += dti::kP) {
            std::uintptr_t first = 0, a = 0, b = 0;
            if (!img.Ptr(t, first) || !strings.count(first)) continue;
            if (!img.Ptr(t + dti::kP, a) || !img.Ptr(t + 2 * dti::kP, b) || img.CString(a) != "class" || img.CString(b) != "classref") continue;
            if (table && *table != t) throw std::runtime_error("two tables of type names, at " + img.Name(*table) + " and " + img.Name(t));
            table = t;
        }
    if (!table) throw std::runtime_error("no table of type names (\"undefined\", \"class\", \"classref\", ...) in the game's data");
    std::vector<std::string> names;
    for (std::size_t i = 0; i < kMaxTypes; ++i) {
        std::uintptr_t p = 0;
        if (!img.Ptr(*table + i * dti::kP, p)) break;
        std::string name = img.CString(p);
        if (name.empty()) break;
        names.push_back(std::move(name));
    }
    return names;
}

dti::PropertySchema Learn(const image::Image& img, const dti::Registry& reg) {
    dti::PropertySchema schema;
    schema.types = FindTypeNames(img);
    const dti::Class* camera = reg.Named("uCamera");
    if (!camera || camera->vtables.empty()) throw std::runtime_error("the registry has no uCamera with a vtable to read createProperty off");
    std::optional<int> slot;
    std::vector<Call> calls;
    for (std::uintptr_t vt : camera->vtables)
        for (int s = 0; s < kPropertySlots; ++s) {
            std::uintptr_t fn = 0;
            if (!img.Ptr(dti::Slot(vt, s), fn) || !img.InCode(fn)) break;
            std::vector<Call> c = Collect(img, fn, Moved::Unread);
            bool registers = false;
            for (const Call& one : c)
                for (const auto& [at, name] : one.names) registers = registers || name == "mTargetPos";
            if (!registers) continue;
            if (slot && *slot != s)
                throw std::runtime_error("uCamera's slots " + std::to_string(*slot) + " and " + std::to_string(s) + " both register mTargetPos");
            slot = s;
            calls = std::move(c);
        }
    if (!slot) throw std::runtime_error("no slot of uCamera's vtable registers mTargetPos");
    schema.slot = *slot;
    schema.fieldAfter = Distance(calls, static_cast<std::int32_t>(dti::kP), kMaxEntry + 4, "fields' addresses off this", [](const Call& c, std::int32_t at) {
        const auto it = c.fields.find(at);
        return it != c.fields.end() && it->second != 0;
    });
    schema.typeAfter = Distance(calls, 4, schema.fieldAfter, "named types", [&](const Call& c, std::int32_t at) {
        const auto it = c.imms.find(at);
        return it != c.imms.end() && (it->second & kTypeCode) != 0 && (it->second & kTypeCode) < schema.types.size();
    });
    const auto fields = Pair(calls, schema);
    const auto pos = fields.find("mCameraPos");
    if (pos == fields.end() || pos->second.type != Type::Vector3)
        throw std::runtime_error("uCamera's mCameraPos does not read as a vector3 with its type " + std::to_string(schema.typeAfter) +
                                 " and its field " + std::to_string(schema.fieldAfter) + " bytes after its name");
    return schema;
}

std::map<std::string, Field> Read(const image::Image& img, std::uintptr_t fn, const dti::PropertySchema& schema, Moved moved) {
    return Pair(Collect(img, fn, moved), schema);
}

std::optional<Field> Find(const image::Image& img, const dti::Registry& reg, const dti::Class& cls, const std::string& name, Moved moved) {
    const dti::PropertySchema& schema = reg.Properties();
    for (const dti::Class* c = &cls; c; c = c->parent && c->parent != c->dti ? reg.At(c->parent) : nullptr) {
        for (std::uintptr_t vt : c->vtables) {
            std::uintptr_t fn = 0;
            if (!img.Ptr(dti::Slot(vt, schema.slot), fn)) continue;
            const auto fields = Read(img, fn, schema, moved);
            if (const auto it = fields.find(name); it != fields.end()) return it->second;
        }
    }
    return std::nullopt;
}

}  // namespace uht::mtf::props
