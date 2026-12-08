// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "idtech_cvar.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace uht::idtech::cvar {
namespace {

constexpr std::size_t kChunk = 0x10000;

// Calls `each(at, bytes, n)` over `r` a chunk at a time, chunks overlapping
// by `overlap` bytes so nothing that short is cut in two. Unreadable chunks
// are skipped.
template <class F>
void Scan(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::Range& r, std::size_t overlap, F&& each) {
    std::vector<std::uint8_t> buf(kChunk + overlap);
    for (std::uintptr_t at = r.begin; at < r.end; at += kChunk) {
        const std::size_t n = static_cast<std::size_t>(std::min<std::uintptr_t>(kChunk + overlap, r.end - at));
        if (mem.Read(at, buf.data(), n)) each(at, buf.data(), n);
    }
}

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }

// id Tech looks cvars up by name without regard to case.
bool SameName(const std::string& a, const std::string& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return Lower(x) == Lower(y); });
}

bool SameBytes(const std::uint8_t* at, const std::string& needle) {
    for (std::size_t k = 0; k < needle.size(); ++k)
        if (Lower(static_cast<char>(at[k])) != Lower(needle[k])) return false;
    return true;
}

}  // namespace

std::optional<Found> Find(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& name) {
    // The literal, NUL on both sides, in the module's constant data, in any case.
    std::string needle(1, '\0');
    needle += name;
    needle += '\0';
    std::vector<std::uint32_t> texts;
    for (const cameraunlock::memory::Range& r : map.readonly)
        Scan(mem, r, needle.size(), [&](std::uintptr_t at, const std::uint8_t* b, std::size_t n) {
            for (std::size_t i = 0; i + needle.size() <= n && i < kChunk; ++i)
                if (b[i] == 0 && SameBytes(b + i, needle)) {
                    const std::uint32_t text = static_cast<std::uint32_t>(at + i + 1);
                    if (std::find(texts.begin(), texts.end(), text) == texts.end()) texts.push_back(text);
                }
        });
    if (texts.empty()) return std::nullopt;

    std::vector<Found> found;
    for (const cameraunlock::memory::Range& r : map.writable)
        Scan(mem, r, 4, [&](std::uintptr_t at, const std::uint8_t* b, std::size_t n) {
            for (std::size_t i = (4 - at % 4) % 4; i + 4 <= n && i < kChunk; i += 4) {
                std::uint32_t word;
                std::memcpy(&word, b + i, 4);
                if (std::find(texts.begin(), texts.end(), word) == texts.end()) continue;
                const std::uintptr_t object = at + i - kName;
                std::uint32_t flags = 0, internal = 0, internalName = 0;
                if (!mem.Get(object + kFlags, flags) || !(flags & kStatic)) continue;
                if (!mem.Get(object + kInternal, internal) || !mem.Get(internal + kName, internalName)) continue;
                if (!SameName(mem.Ascii(internalName), name)) continue;
                if (std::none_of(found.begin(), found.end(), [&](const Found& f) { return f.object == object; }))
                    found.push_back({object, word});
            }
        });
    if (found.empty()) return std::nullopt;
    if (found.size() > 1)
        throw std::runtime_error("cvar " + name + ": " + std::to_string(found.size()) + " static idCVar objects name it, not one");
    return found.front();
}

bool Holds(const cameraunlock::memory::Memory& mem, const Found& at) {
    std::uint32_t name = 0;
    return mem.Get(at.object + kName, name) && name == at.name;
}

std::optional<std::int32_t> Integer(const cameraunlock::memory::Memory& mem, const Found& at) {
    std::uint32_t internal = 0;
    std::int32_t value = 0;
    if (!Holds(mem, at)) return std::nullopt;
    if (!mem.Get(at.object + kInternal, internal) || internal == at.object) return std::nullopt;
    if (!mem.Get(internal + kInteger, value)) return std::nullopt;
    return value;
}

std::string HeldBy(const std::vector<uht::profile::BasicGate<profile::Path>>& gates,
                   const std::function<std::optional<std::int32_t>(const std::string&)>& read) {
    using Gate = uht::profile::BasicGate<profile::Path>;
    // Every one of `paths` reads non-zero (all), or any one does; one that
    // does not read counts as zero.
    const auto truthy = [&read](const std::vector<profile::Path>& paths, bool all) {
        for (const profile::Path& p : paths) {
            const std::optional<std::int32_t> v = read(p.cvar);
            const bool t = v && *v != 0;
            if (all && !t) return false;
            if (!all && t) return true;
        }
        return all;
    };
    for (const Gate& gate : gates) {
        if (!gate.unless.empty() && truthy(gate.unless, true)) continue;
        if (!gate.unlessAny.empty() && truthy(gate.unlessAny, false)) continue;
        const std::optional<std::int32_t> v = read(gate.path.cvar);
        if (!v) {
            if (gate.unreadable == Gate::Unreadable::Block) return gate.reason + " (cvar " + gate.path.cvar + " does not read)";
            continue;
        }
        bool block = false;
        switch (gate.kind) {
            case Gate::Kind::WhileTrue: block = *v != 0; break;
            case Gate::Kind::WhileFalse: block = *v == 0; break;
            case Gate::Kind::WhileEquals: block = *v == gate.value; break;
            case Gate::Kind::UnlessEquals: block = *v != gate.value; break;
            case Gate::Kind::WhileAbove: block = *v > gate.value; break;
            case Gate::Kind::WhileBelow: block = *v < gate.value; break;
            case Gate::Kind::Class:
            case Gate::Kind::ViewNear: break;  // refused by profile::Parse
        }
        if (block && !::uht::profile::CutsceneLifted(gate)) return gate.reason + " (" + gate.path.cvar + " " + std::to_string(*v) + ")";
    }
    return {};
}

}  // namespace uht::idtech::cvar
