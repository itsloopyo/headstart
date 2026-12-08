// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "live_objects.h"

#include <stdexcept>

#include "image_scan.h"

namespace uht::idt {
namespace {

// Enough members to tell the live object from a copy or a reused block, few
// enough that the RTTI lookups stay cheap at startup.
constexpr std::size_t kMembers = 4;

bool IsOwner(const std::string& name) {
    std::string lower;
    for (char c : name) lower.push_back(static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c));
    return lower.find("owner") != std::string::npos;
}

}  // namespace

Shape ShapeOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const TypeInfo& types, const std::string& cls) {
    const ClassInfo* info = types.Class(cls);
    if (!info) throw std::runtime_error("the type tables have no class " + cls);
    Shape s;
    s.cls = cls;
    s.size = static_cast<std::size_t>(info->size);
    s.vtable = VtableOf(mem, map, cls);
    if (!s.vtable) throw std::runtime_error(cls + " has no RTTI vtable, so its objects cannot be found");

    types.AnyInChain(info, [&](const ClassInfo& c) {
        for (const Field& f : c.fields) {
            if (s.members.size() >= kMembers) break;
            if (!f.declarator.empty()) continue;  // pointers and arrays are not embedded objects
            const ClassInfo* member = types.Class(f.type);
            if (!member || member->size != static_cast<std::uint64_t>(f.size)) continue;
            const std::uintptr_t vtable = VtableOf(mem, map, f.type);
            if (!vtable) continue;
            Shape::Member m{f.name, f.offset, vtable, {}};
            // Only owners: a member may well hold a pointer to some other
            // object of the class (a target, a last attacker).
            types.AnyInChain(member, [&](const ClassInfo& mc) {
                for (const Field& mf : mc.fields)
                    if (mf.declarator == "*" && IsOwner(mf.name) && types.DerivesFrom(cls, mf.type))
                        m.backPointers.push_back(f.offset + mf.offset);
                return false;
            });
            s.members.push_back(std::move(m));
        }
        return s.members.size() >= kMembers;
    });
    return s;
}

bool HasShape(const cameraunlock::memory::Memory& mem, const Shape& shape, std::uintptr_t object) {
    if (mem.Ptr(object) != shape.vtable) return false;
    for (const Shape::Member& m : shape.members) {
        if (mem.Ptr(object + static_cast<std::uintptr_t>(m.offset)) != m.vtable) return false;
        for (std::int32_t at : m.backPointers)
            if (mem.Ptr(object + static_cast<std::uintptr_t>(at)) != object) return false;
    }
    return true;
}

}  // namespace uht::idt
