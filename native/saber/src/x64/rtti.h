// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "image.h"
#include "object_flow.h"

// MSVC RTTI in an x64 image: type descriptors by their decorated name, the
// complete object locators that point at them, and the vtables those locators
// head. Everything is RVA-relative, as x64 RTTI is.
namespace uht::saber::x64 {

// The type descriptor whose decorated name is `name` (".?AV...@@"), or 0.
inline unsigned TypeDescriptor(const Image& image, const char* name) {
    const auto found = image.StringsIn(image.data, name);
    Require(found.size() <= 1, "a type name is in the image twice");
    return found.empty() ? 0 : found.front() - 16;
}

struct Locator {
    unsigned at = 0;      // the locator's RVA
    unsigned offset = 0;  // where the vtable's subobject sits in the complete object
};

// The complete object locators for `typeDescriptor`: signature 1, a self RVA
// that agrees with where it is.
inline std::vector<Locator> Locators(const Image& image, unsigned typeDescriptor) {
    std::vector<Locator> out;
    for (unsigned at = image.rdata.begin; image.rdata.Contains(at, 24); at += 4)
        if (image.Read<unsigned>(at) == 1 && image.Read<unsigned>(at + 12) == typeDescriptor && image.Read<unsigned>(at + 20) == at)
            out.push_back({at, image.Read<unsigned>(at + 4)});
    return out;
}

struct Vtable {
    unsigned at = 0;      // the vtable's RVA: its first method
    unsigned offset = 0;  // the subobject offset its locator gives
};

// Every vtable of the class named `name`, one per base subobject that has one.
inline std::vector<Vtable> Vtables(const Image& image, const char* name) {
    std::vector<Vtable> out;
    const unsigned td = TypeDescriptor(image, name);
    if (!td) return out;
    for (const Locator& l : Locators(image, td))
        for (unsigned slot : image.Pointers(l.at)) out.push_back({slot + 8, l.offset});
    return out;
}

// The class's bases from its locator's hierarchy, itself first: each base's
// type descriptor and its offset in the complete object.
inline std::vector<std::pair<unsigned, int>> Bases(const Image& image, const Locator& locator) {
    std::vector<std::pair<unsigned, int>> out;
    const unsigned hierarchy = image.Read<unsigned>(locator.at + 16);
    const unsigned count = image.Read<unsigned>(hierarchy + 8), array = image.Read<unsigned>(hierarchy + 12);
    Require(count <= 64, "a class hierarchy with more than 64 bases");
    for (unsigned k = 0; k < count; ++k) {
        const unsigned descriptor = image.Read<unsigned>(array + 4 * k);
        out.emplace_back(image.Read<unsigned>(descriptor), image.Read<int>(descriptor + 8));
    }
    return out;
}

// The global a function of exactly `lea rax, [rip + global]; ret` returns the
// address of, or 0: the accessor shape every combine singleton is reached by.
inline unsigned AccessorGlobal(const Image& image, unsigned function) {
    // A leaf like this has no unwind entry, so it is decoded where it stands.
    const Instruction lea = image.Decode(function);
    if (!image.text.Contains(lea.next)) return 0;
    const Instruction ret = image.Decode(lea.next);
    if (lea.h.opcode != 0x8d || !lea.h.rex_w || lea.Reg() != 0 || !lea.Rip() || ret.h.opcode != 0xc3) return 0;
    const auto global = lea.RipTarget();
    return image.data.Contains(global, 8) && global % 8 == 0 ? static_cast<unsigned>(global) : 0;
}

// The module slot a combine::SINGLETON_OBJECT<T> keeps its instance in: its
// constructor stores `this` through the accessor that returns the slot.
// `singleton` is SINGLETON_OBJECT<T>'s decorated name and `owner` is T's. Where
// T's constructor inlines the base's (SnowRunner), only T's vtable is written
// there, so constructors of both are read. Throws unless exactly one slot is found.
inline unsigned SingletonSlot(const Image& image, const std::string& singleton, const std::string& owner) {
    std::set<unsigned> slots;
    std::vector<Vtable> vtables = Vtables(image, singleton.c_str());
    for (const Vtable& v : Vtables(image, owner.c_str())) vtables.push_back(v);
    for (const Vtable& v : vtables) {
        for (unsigned root : image.Referencing(v.at)) {
            const Function& f = image.Code(root);
            if (!f.complete) continue;
            const auto flow = ObjectFlow(image, root);
            for (auto it = f.code.begin(); it != f.code.end(); ++it) {
                const Instruction& call = it->second;
                if (!call.Call() || !image.text.Contains(call.Target())) continue;
                const unsigned slot = AccessorGlobal(image, static_cast<unsigned>(call.Target()));
                const auto next = std::next(it);
                if (!slot || next == f.code.end()) continue;
                const Instruction& store = next->second;
                // mov [rax], this (or this plus the singleton base's offset, where its constructor is inlined)
                if (store.h.opcode == 0x89 && store.Width() == 8 && store.Base() == 0 && store.Disp() == 0 &&
                    flow.at(store.at)[store.Reg()].kind == Origin::Object)
                    slots.insert(slot);
            }
        }
    }
    Require(slots.size() == 1, ("no single instance slot for " + singleton).c_str());
    return *slots.begin();
}

}  // namespace uht::saber::x64
