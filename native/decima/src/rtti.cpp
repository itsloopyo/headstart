// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "rtti.h"

#include <cstring>
#include <set>
#include <stdexcept>
#include <utility>

namespace uht::decima::rtti {
namespace {

constexpr std::uint8_t kPrimitiveKind = 0, kPointerKind = 1, kContainerKind = 2, kClassKind = 4;
constexpr std::uint32_t kKind = 0x04, kBaseCount = 0x06, kMemberCount = 0x07, kSize = 0x14, kConstructor = 0x20, kName = 0x40,
                        kBases = 0x60, kMembers = 0x68, kRecordSpan = 0x70;
constexpr std::uint32_t kPrimitiveName = 0x10, kHeld = 0x08, kHeldKind = 0x10, kPointerSize = 0x08, kArrayCount = 0x38, kArrayItem = 0x40;
constexpr std::uint32_t kBaseEntry = 0x10, kMemberEntry = 0x38, kMemberOffset = 0x08, kMemberName = 0x10;
// Deeper than any class's chain of bases; a loop in a garbled table stops here.
constexpr int kMaxDepth = 32;

bool Within(const cameraunlock::memory::pe::Section& s, std::uint32_t rva, std::uint32_t len) { return s.Contains(rva, len); }

// The NUL-terminated string at `rva` in .rdata, or nothing.
std::optional<std::string> StringAt(const cameraunlock::memory::pe::Image& image, std::uint32_t rva) {
    const cameraunlock::memory::pe::Section& rd = image.Rdata();
    if (!Within(rd, rva, 1)) return std::nullopt;
    const std::uint32_t room = rd.rva + rd.size - rva;
    const char* p = reinterpret_cast<const char*>(image.At(rva));
    const std::size_t n = strnlen(p, room < 256 ? room : 256);
    if (n == 0 || n == 256 || n == room) return std::nullopt;
    return std::string(p, n);
}

std::optional<std::uint32_t> PointerAt(const cameraunlock::memory::pe::Image& image, std::uint32_t rva) { return image.RvaOf(image.U64(rva)); }

// Whether a class record sits at `rva`: its kind, and its tables in .data.
bool LooksLikeClass(const cameraunlock::memory::pe::Image& image, std::uint32_t rva) {
    const cameraunlock::memory::pe::Section& data = image.Data();
    if (!Within(data, rva, kRecordSpan) || *image.At(rva + kKind) != kClassKind) return false;
    for (const std::uint32_t table : {kBases, kMembers}) {
        const std::uint64_t p = image.U64(rva + table);
        if (p == 0) continue;
        const std::optional<std::uint32_t> t = image.RvaOf(p);
        if (!t || !Within(data, *t, 8)) return false;
    }
    return true;
}

}  // namespace

Types::Types(const cameraunlock::memory::pe::Image& image, const std::vector<std::string>& names) : image_(image) {
    const std::map<std::uint32_t, std::string> strings = FindStrings(image, names);
    if (strings.empty()) return;
    // The class records in .data that name them.
    const cameraunlock::memory::pe::Section& data = image.Data();
    for (std::uint32_t at = (data.rva + 7) & ~7u; at + 8 <= data.rva + data.size; at += 8) {
        const std::optional<std::uint32_t> target = image.RvaOf(image.U64(at));
        if (!target) continue;
        const auto s = strings.find(*target);
        if (s == strings.end() || at < kName) continue;
        const std::uint32_t record = at - kName;
        if (!LooksLikeClass(image, record)) continue;
        if (classes_.count(s->second))
            throw std::runtime_error("two class records are named " + s->second + ", so which one is the class is not known");
        classes_[s->second] = Class{record, s->second, image.U32(record + kSize)};
    }
}

std::optional<Class> Types::Find(const std::string& name) const {
    const auto it = classes_.find(name);
    if (it == classes_.end()) return std::nullopt;
    return it->second;
}

Class Types::Require(const std::string& name) const {
    if (std::optional<Class> c = Find(name)) return *c;
    throw std::runtime_error("the game has no class record named " + name);
}

std::optional<Member> Types::FindMember(std::uint32_t type, const std::string& member, int depth) const {
    if (depth > kMaxDepth || !LooksLikeClass(image_, type)) return std::nullopt;
    const cameraunlock::memory::pe::Section& data = image_.Data();
    if (const std::optional<std::uint32_t> table = PointerAt(image_, type + kMembers)) {
        const unsigned count = *image_.At(type + kMemberCount);
        if (!Within(data, *table, count * kMemberEntry)) return std::nullopt;
        for (unsigned i = 0; i < count; ++i) {
            const std::uint32_t e = *table + i * kMemberEntry;
            const std::optional<std::uint32_t> memberType = PointerAt(image_, e);
            if (!memberType) continue;  // a category heading
            const std::optional<std::uint32_t> name = PointerAt(image_, e + kMemberName);
            if (!name) continue;
            if (StringAt(image_, *name) == member) {
                std::uint16_t offset;
                std::memcpy(&offset, image_.At(e + kMemberOffset), 2);
                return Member{offset, *memberType};
            }
        }
    }
    if (const std::optional<std::uint32_t> bases = PointerAt(image_, type + kBases)) {
        const unsigned count = *image_.At(type + kBaseCount);
        if (!Within(data, *bases, count * kBaseEntry)) return std::nullopt;
        for (unsigned i = 0; i < count; ++i) {
            const std::uint32_t e = *bases + i * kBaseEntry;
            const std::optional<std::uint32_t> base = PointerAt(image_, e);
            if (!base) continue;
            if (std::optional<Member> at = FindMember(*base, member, depth + 1)) {
                at->offset += image_.U32(e + 8);
                return at;
            }
        }
    }
    return std::nullopt;
}

std::uint32_t Types::MemberOffset(const Class& type, const std::string& member) const {
    if (const std::optional<Member> at = FindMember(type.rva, member, 0)) return at->offset;
    throw std::runtime_error("the class record " + type.name + " has no member " + member);
}

Member Types::MemberOf(std::uint32_t type, const std::string& member) const {
    if (const std::optional<Member> at = FindMember(type, member, 0)) return *at;
    throw std::runtime_error("the class record " + NameAt(type) + " has no member " + member);
}

std::string Types::TypeName(std::uint32_t rva) const {
    if (LooksLikeClass(image_, rva)) return NameAt(rva);
    if (!Within(image_.Data(), rva, kHeldKind + 8) || *image_.At(rva + kKind) != kPrimitiveKind) return {};
    const std::optional<std::uint32_t> name = PointerAt(image_, rva + kPrimitiveName);
    if (!name) return {};
    return StringAt(image_, *name).value_or(std::string{});
}

ArrayLayout Types::ArrayOfPointers(std::uint32_t type) const {
    const cameraunlock::memory::pe::Section& data = image_.Data();
    const auto holder = [&](std::uint32_t rva, std::uint8_t kind, const char* kindName, const char* what) {
        if (!Within(data, rva, kHeldKind + 8) || *image_.At(rva + kKind) != kind) throw std::runtime_error(std::string(what) + " is not a " + kindName + " record");
        const std::optional<std::uint32_t> held = PointerAt(image_, rva + kHeld);
        const std::optional<std::uint32_t> record = PointerAt(image_, rva + kHeldKind);
        const std::optional<std::uint32_t> name = record ? PointerAt(image_, *record) : std::nullopt;
        if (!held || !record || !Within(data, *record, kHeldKind) || !name || StringAt(image_, *name) != kindName)
            throw std::runtime_error(std::string(what) + " does not name its kind " + kindName);
        return std::pair{*held, *record};
    };
    const auto [item, array] = holder(type, kContainerKind, "Array", "the member's type");
    if (!Within(data, array, kArrayItem + 8)) throw std::runtime_error("the Array's kind record runs past the image's data");
    const std::uint32_t pointer = holder(item, kPointerKind, "cptr", "the Array's item type").second;
    if (image_.U32(pointer + kPointerSize) != sizeof(std::uintptr_t)) throw std::runtime_error("the Array's items are not pointer-sized");
    const auto code = [&](std::uint32_t slot, const char* what) {
        const std::optional<std::uint32_t> f = PointerAt(image_, array + slot);
        if (!f || !image_.Text().Contains(*f, 0x20)) throw std::runtime_error(std::string("the Array's ") + what + " is not in the code");
        return image_.At(*f);
    };
    ArrayLayout out;
    // The count: `mov eax, [rdx]; ret` or `mov eax, [rdx + disp8]; ret`.
    const std::uint8_t* count = code(kArrayCount, "item count");
    if (count[0] == 0x8B && count[1] == 0x02 && count[2] == 0xC3) {
        out.count = 0;
    } else if (count[0] == 0x8B && count[1] == 0x42 && count[3] == 0xC3 && count[2] < 0x80) {
        out.count = count[2];
    } else {
        throw std::runtime_error("the Array's item count is not a read of one int of the array");
    }
    // The item: the one 64-bit load from the array, `mov reg, [rdx + disp8]`, in its opening.
    const std::uint8_t* get = code(kArrayItem, "item accessor");
    std::vector<std::uint32_t> loads;
    for (int i = 0; i + 4 <= 0x20; ++i)
        if ((get[i] == 0x48 || get[i] == 0x4C) && get[i + 1] == 0x8B && (get[i + 2] & 0xC7) == 0x42 && get[i + 3] < 0x80) loads.push_back(get[i + 3]);
    if (loads.size() != 1) throw std::runtime_error("the Array's item accessor loads " + std::to_string(loads.size()) + " pointers from the array, not one");
    out.items = loads[0];
    if (out.items == out.count) throw std::runtime_error("the Array's item count and items are read at the same offset");
    return out;
}

bool Types::DerivesFrom(std::uint32_t type, std::uint32_t base) const {
    std::set<std::uint32_t> seen;
    std::vector<std::uint32_t> todo{type};
    while (!todo.empty()) {
        const std::uint32_t t = todo.back();
        todo.pop_back();
        if (t == base) return true;
        if (!seen.insert(t).second || seen.size() > 256 || !LooksLikeClass(image_, t)) continue;
        const std::optional<std::uint32_t> bases = PointerAt(image_, t + kBases);
        if (!bases) continue;
        const unsigned count = *image_.At(t + kBaseCount);
        if (!Within(image_.Data(), *bases, count * kBaseEntry)) continue;
        for (unsigned i = 0; i < count; ++i)
            if (const std::optional<std::uint32_t> b = PointerAt(image_, *bases + i * kBaseEntry)) todo.push_back(*b);
    }
    return false;
}

std::uint32_t Types::Constructor(const Class& type) const {
    const std::optional<std::uint32_t> ctor = PointerAt(image_, type.rva + kConstructor);
    if (!ctor || !image_.Text().Contains(*ctor)) throw std::runtime_error("the class record " + type.name + " has no constructor in the code");
    return *ctor;
}

std::string Types::NameAt(std::uint32_t rva) const {
    if (!LooksLikeClass(image_, rva)) return {};
    const std::optional<std::uint32_t> name = PointerAt(image_, rva + kName);
    if (!name) return {};
    return StringAt(image_, *name).value_or(std::string{});
}

std::map<std::uint32_t, std::string> FindStrings(const cameraunlock::memory::pe::Image& image, const std::vector<std::string>& names) {
    const cameraunlock::memory::pe::Section& rd = image.Rdata();
    const std::uint8_t* p = image.At(rd.rva);
    std::map<std::uint32_t, std::string> out;
    for (const std::string& name : names) {
        const std::size_t n = name.size() + 1;
        for (std::uint32_t i = 1; i + n <= rd.size; ++i)
            if (p[i] == static_cast<std::uint8_t>(name[0]) && p[i - 1] == 0 && std::memcmp(p + i, name.c_str(), n) == 0) out[rd.rva + i] = name;
    }
    return out;
}

std::optional<std::uint32_t> RecordOfGetter(const std::uint8_t* code, std::uint32_t codeRva) {
    if (code[0] != 0x48 || code[1] != 0x8D || code[2] != 0x05 || code[7] != 0xC3) return std::nullopt;
    std::int32_t rel;
    std::memcpy(&rel, code + 3, 4);
    return static_cast<std::uint32_t>(static_cast<std::int64_t>(codeRva) + 7 + rel);
}

}  // namespace uht::decima::rtti
