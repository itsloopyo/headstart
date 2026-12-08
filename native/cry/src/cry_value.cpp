// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_value.h"

#include <array>
#include <cstdio>
#include <stdexcept>
#include <string>

namespace uht::cry::value {

std::string Text(const Chain& c) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "root 0x%X", c.root);
    std::string out = buf;
    for (const Step& s : c.steps) {
        const char* verb = s.kind == Step::Kind::Read ? "read" : s.kind == Step::Kind::VCall ? "vcall" : "call";
        std::snprintf(buf, sizeof(buf), ", %s 0x%X", verb, s.offset);
        out += buf;
        if (s.arg) out += " " + std::to_string(*s.arg);
        if (s.on) out += " on #" + std::to_string(*s.on);
        if (s.argOf) out += " with #" + std::to_string(*s.argOf);
        if (s.int32) out += " (int)";
    }
    return out;
}

namespace {

// `inCode(fn)` says whether a function may be called.
template <class InCode>
std::optional<double> Walk(const cameraunlock::memory::Memory& mem, std::uintptr_t base, const InCode& inCode, const Chain& c, bool object,
                           std::uintptr_t& at) {
    at = mem.Ptr(base + c.root);
    // What each link gave: the root's pointer, then each step's result. On
    // the stack, as this runs every frame from the Render detour; discovery
    // builds no chain whose `on` or `with` reaches past it.
    std::array<std::uintptr_t, 16> links{at};
    std::size_t made = 1;
    const auto link = [&](std::uint8_t k) {
        if (k >= made) throw std::out_of_range("value chain link #" + std::to_string(k) + " is not made yet");
        return links[k];
    };
    for (std::size_t i = 0; i < c.steps.size(); ++i) {
        const Step& s = c.steps[i];
        if (s.on) at = link(*s.on);
        if (!cameraunlock::memory::PlausiblePtr(at)) return std::nullopt;
        const bool last = i + 1 == c.steps.size() && !object;
        switch (s.kind) {
            case Step::Kind::Read:
                at = mem.Ptr(at + s.offset);
                break;
            case Step::Kind::VCall:
            case Step::Kind::Call: {
                const std::uintptr_t fn = s.kind == Step::Kind::Call ? base + s.offset : mem.Ptr(mem.Ptr(at) + s.offset);
                if (!inCode(fn)) return std::nullopt;
                std::optional<std::int64_t> arg = s.arg;
                if (s.argOf) arg = static_cast<std::int64_t>(link(*s.argOf));
                std::uintptr_t result = 0;
                if (arg) result = reinterpret_cast<std::uintptr_t(__fastcall*)(std::uintptr_t, std::int64_t)>(fn)(at, *arg);
                else result = reinterpret_cast<std::uintptr_t(__fastcall*)(std::uintptr_t)>(fn)(at);
                if (last) {
                    if (s.int32) return static_cast<double>(static_cast<std::int32_t>(result & 0xFFFFFFFFu));
                    return static_cast<double>(result & 0xFF);
                }
                at = result;
                break;
            }
        }
        if (made < links.size()) links[made++] = at;
    }
    // A chain of reads alone names a pointer: truthy when it is set.
    return at ? 1.0 : 0.0;
}

}  // namespace

std::optional<double> Read(const cameraunlock::memory::Memory& mem, std::uintptr_t base, const cameraunlock::memory::ModuleMap& code, const Chain& c) {
    std::uintptr_t at = 0;
    return Walk(mem, base, [&](std::uintptr_t fn) { return code.InCode(fn); }, c, false, at);
}

std::optional<double> Read(const cameraunlock::memory::Memory& mem, std::uintptr_t base, const std::vector<cameraunlock::memory::ModuleMap>& code, const Chain& c) {
    const auto inAny = [&](std::uintptr_t fn) {
        for (const cameraunlock::memory::ModuleMap& m : code)
            if (m.InCode(fn)) return true;
        return false;
    };
    std::uintptr_t at = 0;
    return Walk(mem, base, inAny, c, false, at);
}

std::uintptr_t Object(const cameraunlock::memory::Memory& mem, std::uintptr_t base, const cameraunlock::memory::ModuleMap& code, const Chain& c) {
    std::uintptr_t at = 0;
    if (!Walk(mem, base, [&](std::uintptr_t fn) { return code.InCode(fn); }, c, true, at) || !cameraunlock::memory::PlausiblePtr(at)) return 0;
    return at;
}

}  // namespace uht::cry::value
