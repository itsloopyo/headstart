// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dti.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <stdexcept>

#include "insn.h"
#include "mem.h"
#include "props.h"

namespace uht::mtf::dti {
namespace {

constexpr std::size_t kMaxClasses = 200000;
// How far before the name's use the initializer may start, how much of it is
// read, and how much of the constructor.
constexpr std::uintptr_t kInitializerSpan = 0x40;
constexpr int kInitializerInsns = 24, kConstructorInsns = 200;
// How many siblings are walked to find the anchor under its parent.
constexpr int kMaxSiblings = 100000;

// What a register holds while the constructor is read.
enum class Holds { Nothing, This, Name, Parent, Size, Sibling };

// The stores MtDTI::MtDTI makes, read off its code (see dti.h). Throws naming
// what it does not store.
Layout ReadConstructor(const image::Image& img, std::uintptr_t ctor) {
    std::array<Holds, 16> reg{};
    reg[insn::kEcx] = Holds::This;
#ifdef _WIN64
    reg[insn::kEdx] = Holds::Name;
    reg[insn::kR8] = Holds::Parent;
    reg[insn::kR9] = Holds::Size;
    constexpr int kVolatile[] = {insn::kEax, insn::kEcx, insn::kEdx, insn::kR8, insn::kR9, insn::kR10, insn::kR11};
#else
    constexpr int kVolatile[] = {insn::kEax, insn::kEcx, insn::kEdx};
#endif
    [[maybe_unused]] std::int32_t pushed = 0;
    const auto argAt = [&](const insn::Insn& in) {
#ifdef _WIN64
        static_cast<void>(in);
        return Holds::Nothing;
#else
        // The thiscall's stack arguments: the name, the parent and the size at
        // esp + 4, 8 and 0xC on entry.
        if (in.base != insn::kEsp || in.index >= 0) return Holds::Nothing;
        const std::int32_t at = in.disp - pushed;
        return at == 4 ? Holds::Name : at == 8 ? Holds::Parent : at == 0xC ? Holds::Size : Holds::Nothing;
#endif
    };
    std::optional<std::uint32_t> name, next, child, parent, size, mask;
    int shift = 0;
    // What a load gives: an argument, the parent stored back, and the parent's
    // first child or a sibling's next, which are siblings.
    const auto loaded = [&](const insn::Insn& in) {
        if (const Holds a = argAt(in); a != Holds::Nothing) return a;
        if (in.index >= 0 || in.base < 0) return Holds::Nothing;
        if (reg[in.base] == Holds::This && parent && static_cast<std::uint32_t>(in.disp) == *parent) return Holds::Parent;
        if (reg[in.base] == Holds::Parent || reg[in.base] == Holds::Sibling) return Holds::Sibling;
        return Holds::Nothing;
    };
    std::uintptr_t at = ctor;
    for (int n = 0; n < kConstructorInsns && img.InCode(at) && img.InCode(at + 15); ++n) {
        const insn::Insn in = insn::Decode(at);
        if (in.error || in.Ret() || in.op == 0xCC) break;
        at = in.Next();
        const std::uint32_t disp = static_cast<std::uint32_t>(in.disp);
        if ((in.op >= 0x50 && in.op <= 0x57) || in.op == 0x68 || in.op == 0x6A || (in.op == 0xFF && in.modrm && in.reg == 6)) {
            pushed += static_cast<std::int32_t>(kP);
            continue;
        }
        if (in.op >= 0x58 && in.op <= 0x5F) {
            pushed -= static_cast<std::int32_t>(kP);
            reg[in.reg] = Holds::Nothing;
            continue;
        }
        // add esp, imm and sub esp, imm
        if ((in.op == 0x83 || in.op == 0x81) && in.mod == 3 && in.rm == insn::kEsp && (in.reg == 0 || in.reg == 5)) {
            pushed += in.reg == 0 ? -static_cast<std::int32_t>(in.imm) : static_cast<std::int32_t>(in.imm);
            continue;
        }
        if (in.op == 0xE8 || (in.op == 0xFF && in.modrm && in.reg == 2)) {
            for (int r : kVolatile) reg[r] = Holds::Nothing;
            continue;
        }
        // A conditional move puts a default in place of a null parent.
        if (in.op >= 0x0F40 && in.op <= 0x0F4F) {
            if (reg[in.reg] != Holds::Parent) reg[in.reg] = Holds::Nothing;
            continue;
        }
        if ((in.op == 0x8B || in.op == 0x89) && in.mod == 3) {
            reg[in.op == 0x8B ? in.reg : in.rm] = reg[in.op == 0x8B ? in.rm : in.reg];
            continue;
        }
        if (in.op == 0x8B && in.Memory()) {
            reg[in.reg] = loaded(in);
            continue;
        }
        // xor r, [the size argument]: the size merged into the dword it shares with flags.
        if (in.op == 0x33 && in.Memory()) {
            reg[in.reg] = argAt(in) == Holds::Size ? Holds::Size : Holds::Nothing;
            continue;
        }
        // or and xor of two registers keep the size where either held it.
        if ((in.op == 0x0B || in.op == 0x09 || in.op == 0x33 || in.op == 0x31) && in.mod == 3) {
            const bool toReg = in.op == 0x0B || in.op == 0x33;
            const int to = toReg ? in.reg : in.rm, from = toReg ? in.rm : in.reg;
            const bool cleared = (in.op == 0x33 || in.op == 0x31) && to == from;
            reg[to] = !cleared && (reg[to] == Holds::Size || reg[from] == Holds::Size) ? Holds::Size : Holds::Nothing;
            continue;
        }
        // and r, imm32 on the size: the bits it keeps.
        if (((in.op == 0x81 && in.mod == 3 && in.reg == 4) || in.op == 0x25) && in.hasImm) {
            const int r = in.op == 0x25 ? insn::kEax : in.rm;
            if (reg[r] == Holds::Size) {
                if (!mask) mask = in.imm;
            } else {
                reg[r] = Holds::Nothing;
            }
            continue;
        }
        // shr r, imm8 on the size: how far it is shifted down.
        if (in.op == 0xC1 && in.mod == 3 && in.reg == 5 && reg[in.rm] == Holds::Size) {
            shift = static_cast<int>(in.imm);
            continue;
        }
        // mov [r + d], r2, and the or or xor that merges the size into its dword.
        if ((in.op == 0x89 || in.op == 0x09 || in.op == 0x31) && in.Memory() && in.base >= 0 && in.index < 0) {
            const Holds base = reg[in.base], value = reg[in.reg];
            if (base == Holds::This && value == Holds::Size && !size) size = disp;
            if (in.op != 0x89) continue;
            if (base == Holds::This && value == Holds::Name && !name) name = disp;
            if (base == Holds::This && value == Holds::Parent && !parent) parent = disp;
            if (base == Holds::Parent && value == Holds::This && !child) child = disp;
            if (base == Holds::Sibling && value == Holds::This && !next) next = disp;
            continue;
        }
        std::set<int> kept;
        for (int r = 0; r < 16; ++r) kept.insert(r);
        insn::Follow(in, kept);
        for (int r = 0; r < 16; ++r)
            if (!kept.count(r)) reg[r] = Holds::Nothing;
    }
    const auto need = [&](const std::optional<std::uint32_t>& v, const char* what) {
        if (!v) throw std::runtime_error("the DTI constructor at " + img.Name(ctor) + " stores no " + what);
        return *v;
    };
    Layout l;
    l.name = need(name, "name");
    l.parent = need(parent, "parent");
    l.child = need(child, "first child into the parent");
    l.next = need(next, "next sibling into the last child");
    l.size = need(size, "size");
    l.sizeMask = need(mask, "mask on the size");
    l.sizeShift = shift;
    const std::set<std::uint32_t> pointers{l.name, l.next, l.child, l.parent};
    bool apart = l.size % 4 == 0;
    for (std::uint32_t p : pointers) apart = apart && p % kP == 0 && p > 0 && (l.size + 4 <= p || l.size >= p + kP);
    if (pointers.size() != 4 || !apart || l.sizeMask == 0 || (l.sizeMask & (l.sizeMask + 1)) != 0 || shift > 3)
        throw std::runtime_error("the DTI constructor at " + img.Name(ctor) + " stores its fields in no layout a DTI can have");
    return l;
}

// What the static initializer that uses a class's name at `use` hands the
// constructor, read from `start` up to its first call, with the DTI in ecx
// (rcx), and the name, parent and size pushed in that order from the last
// (64-bit: in rdx, r8 and r9). The name is the one handed at `use`, so a read
// from a start inside another instruction, out of step with `use`, is none.
struct Initializer {
    std::uintptr_t ctor = 0, dti = 0, name = 0, parent = 0;
    std::uint32_t size = 0;
};
std::optional<Initializer> ReadInitializerFrom(const image::Image& img, std::uintptr_t start, std::uintptr_t use) {
    Initializer i;
#ifndef _WIN64
    std::vector<std::uint32_t> pushes;
#endif
    std::uintptr_t namedAt = 0;
    std::uintptr_t at = start;
    for (int n = 0; n < kInitializerInsns && img.InCode(at) && img.InCode(at + 15); ++n) {
        const insn::Insn in = insn::Decode(at);
        if (in.error || in.Ret() || in.op == 0xCC) return std::nullopt;
        at = in.Next();
#ifdef _WIN64
        if (in.op == 0x8D && in.ripTarget) {
            if (in.reg == insn::kEcx) i.dti = in.ripTarget;
            if (in.reg == insn::kEdx) {
                i.name = in.ripTarget;
                namedAt = in.at;
            }
            if (in.reg == insn::kR8) i.parent = in.ripTarget;
        }
        if (in.op == 0xB8 + (insn::kR9 & 7) && in.reg == insn::kR9 && in.hasImm) i.size = in.imm;
        if (in.op == 0x33 && in.mod == 3 && in.reg == insn::kR8 && in.rm == insn::kR8) i.parent = 0;
#else
        const std::size_t pushed = pushes.size();
        if (in.op == 0x68 && in.hasImm) pushes.push_back(in.imm);
        else if (in.op == 0x6A && in.hasImm) pushes.push_back(in.imm);
        else if (in.op >= 0x50 && in.op <= 0x57) pushes.push_back(0);
        if (pushes.size() > pushed) namedAt = in.at;
        if (in.op == 0xB9 && in.hasImm) i.dti = in.imm;
#endif
        if (in.op != 0xE8) continue;
        if (namedAt != use) return std::nullopt;
        i.ctor = in.target;
#ifndef _WIN64
        if (pushes.size() < 3) return std::nullopt;
        i.name = pushes[pushes.size() - 1];
        i.parent = pushes[pushes.size() - 2];
        i.size = pushes[pushes.size() - 3];
#endif
        if (!i.dti || !img.InWritable(i.dti) || !img.InCode(i.ctor)) return std::nullopt;
        return i;
    }
    return std::nullopt;
}

// The initializer starts after an int3 within kInitializerSpan before `use`.
// A 0xCC byte inside a pushed number or address, or a displacement, is no
// padding, so each start after one is tried, nearest first.
std::optional<Initializer> ReadInitializer(const image::Image& img, std::uintptr_t use) {
    for (std::uintptr_t start = use; start + kInitializerSpan > use; --start) {
        std::uint32_t pad = 0;
        if (!img.U32(start - 1, pad)) return std::nullopt;
        if ((pad & 0xFF) != 0xCC) continue;
        if (const std::optional<Initializer> i = ReadInitializerFrom(img, start, use)) return i;
    }
    return std::nullopt;
}

// Whether `dti` is among the children of its parent: the parent's first
// child, or a next sibling along from it.
bool UnderItsParent(const image::Image& img, const Layout& l, std::uintptr_t dti, std::uintptr_t parent) {
    std::uintptr_t c = 0;
    if (!img.Ptr(parent + l.child, c)) return false;
    for (int n = 0; n < kMaxSiblings && c; ++n) {
        if (c == dti) return true;
        if (!img.Ptr(c + l.next, c)) return false;
    }
    return false;
}

}  // namespace

Layout FindLayout(const image::Image& img, const char* anchor, std::uintptr_t& anchorDti) {
    std::vector<int> bytes{0};
    for (const char* c = anchor; *c; ++c) bytes.push_back(static_cast<unsigned char>(*c));
    bytes.push_back(0);
    std::vector<image::Range> data = img.ReadOnly();
    data.insert(data.end(), img.Writable().begin(), img.Writable().end());
    std::optional<Layout> found;
    std::uintptr_t foundCtor = 0;
    std::set<std::string> why;
    for (const image::Range& r : data)
        for (std::uintptr_t hit : image::Find(r, bytes)) {
            const std::uintptr_t str = hit + 1;
            std::vector<std::uintptr_t> uses;
            for (const image::Range& c : img.Code()) {
#ifdef _WIN64
                // lea rdx, [rip + name]: the constructor's name argument.
                for (std::uintptr_t p : image::Find(c, {0x48, 0x8D, 0x15})) {
                    std::uint32_t rel = 0;
                    if (img.U32(p + 3, rel) && p + 7 + static_cast<std::intptr_t>(static_cast<std::int32_t>(rel)) == str) uses.push_back(p);
                }
#else
                std::vector<int> push{0x68};  // push name
                for (int i = 0; i < 4; ++i) push.push_back(static_cast<int>((str >> (8 * i)) & 0xFF));
                for (std::uintptr_t p : image::Find(c, push)) uses.push_back(p);
#endif
            }
            for (std::uintptr_t use : uses) {
                const std::optional<Initializer> init = ReadInitializer(img, use);
                if (!init || init->name != str) continue;
                Layout l;
                try {
                    l = ReadConstructor(img, init->ctor);
                } catch (const std::runtime_error& e) {
                    why.insert(e.what());
                    continue;
                }
                // The DTI must hold what its initializer handed the constructor, and be among its parent's children.
                std::uintptr_t name = 0, parent = 0;
                std::uint32_t size = 0;
                if (!img.Ptr(init->dti + l.name, name) || name != str || !img.Ptr(init->dti + l.parent, parent) || !init->parent ||
                    parent != init->parent || !img.U32(init->dti + l.size, size) || l.SizeOf(size) != init->size ||
                    !UnderItsParent(img, l, init->dti, parent)) {
                    why.insert("the DTI at " + img.Name(init->dti) + " does not hold what " + img.Name(init->ctor) + " was handed as it reads it");
                    continue;
                }
                if (found && (foundCtor != init->ctor || anchorDti != init->dti))
                    throw std::runtime_error(std::string("two initializers hand ") + anchor + " to a DTI constructor: " + img.Name(foundCtor) + " and " +
                                             img.Name(init->ctor));
                found = l;
                foundCtor = init->ctor;
                anchorDti = init->dti;
            }
        }
    if (!found) {
        std::string reasons;
        for (const std::string& w : why) reasons += (reasons.empty() ? " (" : "; ") + w;
        throw std::runtime_error(std::string("the class registry was not found: no static initializer hands ") + anchor +
                                 " to a DTI constructor that reads as one" + (reasons.empty() ? std::string() : reasons + ")"));
    }
    return *found;
}

namespace {

// How far a function, and each it calls, is read for the store of its own
// vtable, and in the 64-bit build how soon after the lea the store comes.
constexpr int kStoreInsns = 96;
[[maybe_unused]] constexpr int kLeaToStore = 4;

bool Decodable(const image::Image& img, std::uintptr_t at) { return img.InCode(at) && img.InCode(at + 15); }

// The address in [lo, hi] `in` puts into memory as a vtable: `mov dword [m],
// imm32`, or in the 64-bit build `lea r, [rip + vtable]` and a 64-bit store of
// r, or of a register it was copied to, within the next kLeaToStore
// instructions and before any call. 0 when it stores none.
std::uintptr_t VtableStored(const image::Image& img, const insn::Insn& in, std::uintptr_t lo, std::uintptr_t hi) {
#ifdef _WIN64
    if (in.error || in.op != 0x8D || !in.Memory() || in.ripTarget < lo || in.ripTarget > hi) return 0;
    std::set<int> holding{in.reg};
    std::uintptr_t at = in.Next();
    for (int n = 0; n < kLeaToStore && Decodable(img, at); ++n) {
        const insn::Insn next = insn::Decode(at);
        if (next.error || next.op == 0xE8 || (next.op == 0xFF && next.reg == 2)) return 0;
        if (next.op == 0x89 && next.wide && next.Memory() && holding.count(next.reg)) return in.ripTarget;
        insn::Follow(next, holding);
        if (holding.empty()) return 0;
        at = next.Next();
    }
    return 0;
#else
    (void)img;
    return !in.error && in.op == 0xC7 && in.Memory() && in.reg == 0 && in.hasImm && in.imm >= lo && in.imm <= hi ? in.imm : 0;
#endif
}

// Every address in [lo, hi] the code stores into memory as a vtable.
std::set<std::uintptr_t> StoredVtables(const image::Image& img, std::uintptr_t lo, std::uintptr_t hi) {
    std::set<std::uintptr_t> out;
    for (const image::Range& r : img.Code())
#ifdef _WIN64
        for (int rex : {0x48, 0x49, 0x4C, 0x4D})
            for (std::uintptr_t p : image::Find(r, {rex, 0x8D})) {
#else
        for (std::uintptr_t p : image::Find(r, {0xC7})) {
#endif
                if (!Decodable(img, p)) continue;
                if (const std::uintptr_t v = VtableStored(img, insn::Decode(p), lo, hi)) out.insert(v);
            }
    return out;
}

// `fn`, or with `depth` left a function it calls, stores `vtable` into memory
// before its ret.
bool StoresBack(const image::Image& img, std::uintptr_t fn, std::uintptr_t vtable, int depth) {
    std::uintptr_t at = fn;
    for (int n = 0; n < kStoreInsns && Decodable(img, at); ++n) {
        const insn::Insn in = insn::Decode(at);
        if (in.error || in.Ret() || in.op == 0xCC) return false;
        if (VtableStored(img, in, vtable, vtable)) return true;
        if (in.op == 0xE8 && depth > 0 && img.InCode(in.target) && StoresBack(img, in.target, vtable, depth - 1)) return true;
        at = in.op == 0xE9 ? in.target : in.Next();
    }
    return false;
}

// A function in the vtable at `vt`, up to its first entry that is not code or
// is another of the `stored` starts, stores it back.
bool Owned(const image::Image& img, const std::set<std::uintptr_t>& stored, std::uintptr_t vt) {
    for (int k = 0; k < kMaxVtableSlots; ++k) {
        std::uintptr_t fn = 0;
        if ((k && stored.count(Slot(vt, k))) || !img.Ptr(Slot(vt, k), fn) || !img.InCode(fn)) return false;
        if (StoresBack(img, fn, vt, 1)) return true;
    }
    return false;
}

// The start of the vtable holding `entry`, among the stored addresses (see
// Registry::GetDtiSlot); none when no stored address is near enough before it.
// Throws when the nearest is not stored back and a further one is.
std::optional<std::uintptr_t> VtableStart(const image::Image& img, const std::set<std::uintptr_t>& stored,
                                          const std::unordered_map<std::uintptr_t, std::uintptr_t>& getDti, std::uintptr_t entry) {
    std::vector<std::uintptr_t> starts;
    for (auto it = stored.upper_bound(entry); it != stored.begin();) {
        const std::uintptr_t s = *--it;
        if (entry - s >= kMaxVtableSlots * kP) break;
        if ((entry - s) % kP == 0) starts.push_back(s);
    }
    if (starts.empty()) return std::nullopt;
    const std::uintptr_t nearest = starts.front();
    if (Owned(img, stored, nearest)) return nearest;
    std::uintptr_t checked = nearest;
    for (std::size_t i = 1; i < starts.size(); ++i) {
        const std::uintptr_t s = starts[i];
        bool own = true;
        for (std::uintptr_t e = s; own && e < checked; e += kP) {
            std::uintptr_t fn = 0;
            own = img.Ptr(e, fn) && img.InCode(fn) && !getDti.count(fn);
        }
        if (!own) break;
        if (Owned(img, stored, s))
            throw std::runtime_error("the vtable holding " + img.Name(entry) + " starts at " + img.Name(nearest) + ", which no function in it stores, or at " +
                                     img.Name(s) + ", which one does");
        checked = s;
    }
    return nearest;
}

}  // namespace

Registry Registry::Read(const image::Image& img, const char* anchor) {
    std::uintptr_t start = 0;
    const dti::Layout l = FindLayout(img, anchor, start);
    // Up to the root, then the whole tree under it.
    std::uintptr_t root = start;
    for (int i = 0; i < 256; ++i) {
        std::uintptr_t parent = 0;
        if (!img.Ptr(root + l.parent, parent) || !parent || parent == root || !img.InWritable(parent)) break;
        root = parent;
    }
    Registry reg;
    reg.layout_ = l;
    reg.img_ = &img;
    std::vector<std::uintptr_t> stack{root};
    while (!stack.empty() && reg.classes_.size() < kMaxClasses) {
        const std::uintptr_t d = stack.back();
        stack.pop_back();
        if (!img.InWritable(d) || reg.classes_.count(d)) continue;
        std::uintptr_t name = 0, next = 0, child = 0, parent = 0;
        std::uint32_t size = 0;
        if (!img.Ptr(d + l.name, name) || !img.Ptr(d + l.next, next) || !img.Ptr(d + l.child, child) || !img.Ptr(d + l.parent, parent) ||
            !img.U32(d + l.size, size))
            continue;
        Class c;
        c.dti = d;
        c.name = img.CString(name);
        c.parent = parent;
        c.size = l.SizeOf(size);
        if (!c.name.empty()) reg.byName_.emplace(c.name, d);
        reg.classes_.emplace(d, std::move(c));
        if (next) stack.push_back(next);
        if (child) stack.push_back(child);
    }
    if (!reg.byName_.count(anchor)) throw std::runtime_error(std::string("the class registry's walk from its root missed ") + anchor);
    std::unordered_map<std::uintptr_t, std::uintptr_t> getDti;  // function -> DTI
    for (const image::Range& r : img.Code())
#ifdef _WIN64
        // lea rax, [rip + <dti>]; ret.
        for (std::uintptr_t p : image::Find(r, {0x48, 0x8D, 0x05, -1, -1, -1, -1, 0xC3})) {
            std::uint32_t rel = 0;
            if (!img.U32(p + 3, rel)) continue;
            const std::uintptr_t d = p + 7 + static_cast<std::intptr_t>(static_cast<std::int32_t>(rel));
            if (reg.classes_.count(d)) getDti.emplace(p, d);
        }
#else
        // mov eax, <dti>; ret.
        for (std::uintptr_t p : image::Find(r, {0xB8, -1, -1, -1, -1, 0xC3})) {
            std::uint32_t d = 0;
            if (img.U32(p + 1, d) && reg.classes_.count(d)) getDti.emplace(p, d);
        }
#endif
    std::vector<image::Range> data = img.ReadOnly();
    data.insert(data.end(), img.Writable().begin(), img.Writable().end());
    std::vector<std::uintptr_t> entries;
    for (const auto& [fn, d] : getDti)
        if (d == start)
            for (const image::Range& r : data)
                for (std::uintptr_t e : image::FindPtr(r, fn)) entries.push_back(e);
    if (entries.empty()) throw std::runtime_error(std::string("no vtable holds a function that returns ") + anchor + "'s DTI");
    const auto [lowest, highest] = std::minmax_element(entries.begin(), entries.end());
    const std::set<std::uintptr_t> stored = StoredVtables(img, *lowest - (kMaxVtableSlots - 1) * kP, *highest);
    std::optional<int> getDtiSlot;
    for (std::uintptr_t e : entries) {
        const std::optional<std::uintptr_t> vt = VtableStart(img, stored, getDti, e);
        if (!vt)
            throw std::runtime_error(std::string("no code stores a vtable into an object within ") + std::to_string(kMaxVtableSlots) +
                                     " entries before " + anchor + "'s getDTI at " + img.Name(e));
        const int slot = static_cast<int>((e - *vt) / kP);
        if (getDtiSlot && *getDtiSlot != slot)
            throw std::runtime_error(std::string(anchor) + "'s vtables hold its getDTI at slots " + std::to_string(*getDtiSlot) + " and " +
                                     std::to_string(slot));
        getDtiSlot = slot;
    }
    reg.getDtiSlot_ = *getDtiSlot;
    // A vtable is a run of code pointers whose getDTI slot is one of those.
    for (const image::Range& r : data) {
        for (std::uintptr_t p = (r.begin + kP - 1) & ~(kP - 1); p + kP <= r.end; p += kP) {
            std::uintptr_t v = 0;
            if (!img.Ptr(p, v) || !img.InCode(v)) continue;
            const auto it = getDti.find(v);
            if (it == getDti.end()) continue;
            const std::uintptr_t vt = p - kP * reg.getDtiSlot_;
            if (vt < r.begin) continue;
            bool code = true;
            for (int i = 0; i < reg.getDtiSlot_ && code; ++i) {
                std::uintptr_t f = 0;
                code = img.Ptr(Slot(vt, i), f) && img.InCode(f);
            }
            if (!code) continue;
            reg.classes_[it->second].vtables.push_back(vt);
            reg.byVtable_.emplace(vt, it->second);
        }
    }
    return reg;
}

const PropertySchema& Registry::Properties() const {
    if (!properties_) properties_ = props::Learn(*img_, *this);
    return *properties_;
}

const Class* Registry::Named(const std::string& name) const {
    const auto it = byName_.find(name);
    return it == byName_.end() ? nullptr : &classes_.at(it->second);
}

const Class* Registry::At(std::uintptr_t dti) const {
    const auto it = classes_.find(dti);
    return it == classes_.end() ? nullptr : &it->second;
}

bool Registry::DerivesFrom(std::uintptr_t dti, std::uintptr_t base) const {
    for (int i = 0; i < 256 && dti; ++i) {
        if (dti == base) return true;
        const Class* c = At(dti);
        if (!c || c->parent == dti) return false;
        dti = c->parent;
    }
    return false;
}

const Class* Registry::OfVtable(std::uintptr_t vtable) const {
    const auto it = byVtable_.find(vtable);
    return it == byVtable_.end() ? nullptr : At(it->second);
}

const Class* Registry::OfObject(std::uintptr_t object) const {
    std::uintptr_t vt = 0;
    return object && mem::ReadPtr(object, vt) ? OfVtable(vt) : nullptr;
}

std::set<std::uintptr_t> Registry::VtablesUnder(const Class& cls) const {
    std::set<std::uintptr_t> out;
    for (const auto& [dti, c] : classes_)
        if (DerivesFrom(dti, cls.dti))
            for (std::uintptr_t vt : c.vtables) out.insert(vt);
    return out;
}

namespace {

// Where `fn` stores a divss quotient straight into a field off a register.
std::optional<std::uint32_t> StoresAQuotient(const image::Image& img, std::uintptr_t fn) {
    constexpr unsigned kDivss = 0x0F5E, kMovssStore = 0x0F11;
    constexpr std::uint8_t kF3 = 0xF3;
    int quotient = -1;
    std::uintptr_t at = fn;
    for (int i = 0; i < kUpdateInsns && img.InCode(at) && img.InCode(at + 15); ++i) {
        const insn::Insn in = insn::Decode(at);
        if (in.error || in.Ret() || in.op == 0xCC) return std::nullopt;
        at = in.Next();
        if (in.op == kMovssStore && in.rep == kF3 && quotient == in.reg && in.Memory() && in.base >= 0 && in.base != insn::kEsp &&
            in.base != insn::kEbp && in.index < 0 && in.disp > 0)
            return static_cast<std::uint32_t>(in.disp);
        quotient = in.op == kDivss && in.rep == kF3 ? in.reg : -1;
    }
    return std::nullopt;
}

}  // namespace

SystemUpdate FindSystemUpdate(const image::Image& img, const Class& cameraSystem) {
    if (cameraSystem.vtables.empty()) throw std::runtime_error(cameraSystem.name + " has no vtable to find the system update in");
    std::optional<SystemUpdate> found;
    for (std::uintptr_t vt : cameraSystem.vtables)
        for (int s = 0; s < kSystemSlots; ++s) {
            // The vtable ends at the first slot that is not code.
            std::uintptr_t fn = 0;
            if (!img.Ptr(Slot(vt, s), fn) || !img.InCode(fn)) break;
            const std::optional<std::uint32_t> aspect = StoresAQuotient(img, fn);
            if (!aspect) continue;
            if (found && (found->slot != s || found->aspect != *aspect))
                throw std::runtime_error(cameraSystem.name + "'s vtables store a quotient into a field at slots " + std::to_string(found->slot) +
                                         " and " + std::to_string(s) + ", so which sets the camera's aspect is not known");
            found = SystemUpdate{s, *aspect};
        }
    if (!found)
        throw std::runtime_error("no slot of " + cameraSystem.name + "'s vtable stores a quotient into a field, as its update sets the camera's aspect");
    return *found;
}

}  // namespace uht::mtf::dti
