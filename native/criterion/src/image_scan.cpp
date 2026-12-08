// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "image_scan.h"

#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace uht::criterion::scan {
namespace {

// How far a function is looked for around an address, and how long one may be.
constexpr std::size_t kStartReach = 0x2000;
constexpr std::size_t kLongestFunction = 0x4000;

int Digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool Prologue(const Run& r, std::size_t n) {
    return n + 3 <= r.size && r.bytes[n] == 0x55 && r.bytes[n + 1] == 0x8B && r.bytes[n + 2] == 0xEC;
}

// A ret at k (C3, or C2 nn 00) followed by int3 padding or the next
// function's push ebp; mov ebp, esp. Sets `next` to the byte after the ret.
bool RetAt(const Run& r, std::size_t k, std::uint8_t& pops, std::size_t& next) {
    if (r.bytes[k] == 0xC3 && k + 1 < r.size) {
        pops = 0;
        next = k + 1;
    } else if (r.bytes[k] == 0xC2 && k + 3 < r.size && r.bytes[k + 2] == 0x00) {
        pops = r.bytes[k + 1];
        next = k + 3;
    } else {
        return false;
    }
    return r.bytes[next] == 0xCC || Prologue(r, next);
}

// The first ret from `start` on, within kLongestFunction bytes; false when there is none.
bool EndFrom(const Run& r, std::size_t start, Function& f) {
    for (std::size_t k = start; k < r.size && k < start + kLongestFunction; ++k) {
        std::size_t next = 0;
        if (RetAt(r, k, f.pops, next)) {
            f.end = k;
            return true;
        }
    }
    return false;
}

// The rest of FramedAround and PaddedAround once the start is found.
Function EndedFrom(const Run& r, Function f, std::size_t at, const std::string& what) {
    if (!EndFrom(r, f.start, f) || f.end < at)
        throw std::runtime_error(what + " at " + Hex(r.base + at) + " lies in no function found from " + Hex(r.base + f.start));
    return f;
}

}  // namespace

std::string Hex(std::uintptr_t v) {
    char text[24];
    std::snprintf(text, sizeof text, "0x%llX", static_cast<unsigned long long>(v));
    return text;
}

bool MatchesAt(const Run& run, std::size_t at, const Pattern& pattern) {
    for (std::size_t k = 0; k < pattern.size(); ++k)
        if (pattern[k] >= 0 && run.bytes[at + k] != static_cast<std::uint8_t>(pattern[k])) return false;
    return true;
}

const Run* RunOf(const std::vector<Run>& runs, std::uintptr_t address, std::size_t length) {
    for (const Run& r : runs)
        if (address >= r.base && address - r.base + length <= r.size) return &r;
    return nullptr;
}

std::uint32_t U32(const Run& run, std::size_t at) {
    std::uint32_t v;
    std::memcpy(&v, run.bytes + at, 4);
    return v;
}

ImageLayout Layout(const std::uint8_t* headers, std::size_t size) {
    const auto u16 = [&](std::size_t at) {
        if (at > size || size - at < 2) throw std::runtime_error("the image's headers end before byte " + Hex(at) + " + 2");
        return static_cast<std::uint32_t>(headers[at] | headers[at + 1] << 8);
    };
    const auto u32 = [&](std::size_t at) {
        if (at > size || size - at < 4) throw std::runtime_error("the image's headers end before byte " + Hex(at) + " + 4");
        std::uint32_t v;
        std::memcpy(&v, headers + at, 4);
        return v;
    };
    if (u16(0) != 0x5A4D) throw std::runtime_error("the image does not start with MZ");
    const std::size_t pe = u32(0x3C);
    if (u32(pe) != 0x00004550) throw std::runtime_error("the image has no PE signature at " + Hex(pe));
    const std::size_t optional = pe + 24;
    if (u16(optional) != 0x10B) throw std::runtime_error("the image is not PE32 (optional header magic " + Hex(u16(optional)) + ")");
    ImageLayout layout{u32(optional + 28), {}};
    const std::size_t table = optional + u16(pe + 20);
    for (std::uint32_t i = 0, n = u16(pe + 6); i < n; ++i) {
        const std::size_t s = table + i * 40;
        const std::uint32_t virtualSize = u32(s + 8), rawSize = u32(s + 16);
        // A section the linker gave no virtual size is as long as its file data.
        layout.sections.push_back({u32(s + 12), virtualSize ? virtualSize : rawSize, u32(s + 20), rawSize, (u32(s + 36) & 0xA0000000u) == 0x80000000u});
    }
    return layout;
}

Pattern Parse(std::string_view text) {
    Pattern out;
    std::size_t i = 0;
    while (i < text.size()) {
        if (text[i] == ' ') {
            ++i;
            continue;
        }
        if (i + 1 >= text.size()) throw std::invalid_argument("'" + std::string(text) + "' ends in half a byte");
        if (text[i] == '?' && text[i + 1] == '?') out.push_back(-1);
        else {
            const int hi = Digit(text[i]), lo = Digit(text[i + 1]);
            if (hi < 0 || lo < 0) throw std::invalid_argument("'" + std::string(text) + "' is not hex bytes and ?? wildcards");
            out.push_back(hi * 16 + lo);
        }
        i += 2;
        if (i < text.size() && text[i] != ' ') throw std::invalid_argument("'" + std::string(text) + "': bytes are separated by spaces");
    }
    if (out.empty()) throw std::invalid_argument("an empty byte pattern");
    return out;
}

std::vector<std::uintptr_t> FindAll(const std::vector<Run>& runs, const Pattern& pattern) {
    std::vector<std::uintptr_t> out;
    if (pattern.empty()) return out;
    const int first = pattern[0];
    for (const Run& run : runs) {
        if (run.writable || run.size < pattern.size()) continue;
        const std::size_t last = run.size - pattern.size();
        for (std::size_t at = 0; at <= last; ++at) {
            // memchr skips to the next place the first byte matches; a pattern
            // that starts with ?? is tried at every byte.
            if (first >= 0) {
                const void* hit = std::memchr(run.bytes + at, first, last - at + 1);
                if (!hit) break;
                at = static_cast<std::size_t>(static_cast<const std::uint8_t*>(hit) - run.bytes);
            }
            if (MatchesAt(run, at, pattern)) out.push_back(run.base + at);
        }
    }
    return out;
}

Pattern AddressBytes(std::uintptr_t address) {
    Pattern out;
    for (int k = 0; k < 4; ++k) out.push_back(static_cast<int>((address >> (8 * k)) & 0xFF));
    return out;
}

std::uintptr_t StringOnce(const std::vector<Run>& runs, std::string_view text) {
    Pattern bytes;
    for (const char c : text) bytes.push_back(static_cast<std::uint8_t>(c));
    bytes.push_back(0);
    const std::vector<std::uintptr_t> found = FindAll(runs, bytes);
    if (found.size() != 1)
        throw std::runtime_error("the string \"" + std::string(text) + "\" is in the game's read-only sections " + std::to_string(found.size()) + " times, not once");
    return found[0];
}

std::uintptr_t NamedOnce(const std::vector<Run>& runs, std::string_view text) {
    const std::uintptr_t string = StringOnce(runs, text);
    const std::vector<std::uintptr_t> found = FindAll(runs, AddressBytes(string));
    if (found.size() != 1)
        throw std::runtime_error("the game's read-only sections name \"" + std::string(text) + "\" (at " + Hex(string) + ") " +
                                 std::to_string(found.size()) + " times, not once");
    return found[0];
}

Function FramedAround(const Run& r, std::size_t at, const std::string& what) {
    Function f{&r, 0, 0, 0};
    for (std::size_t back = 1; back <= kStartReach && back < at && !f.start; ++back) {
        const std::size_t s = at - back;
        if (r.bytes[s - 1] == 0xCC && Prologue(r, s)) f.start = s;
    }
    if (!f.start) throw std::runtime_error(what + " at " + Hex(r.base + at) + " has no function start within 0x2000 bytes before it");
    return EndedFrom(r, f, at, what);
}

Function PaddedAround(const Run& r, std::size_t at, const std::string& what) {
    Function f{&r, 0, 0, 0};
    for (std::size_t back = 1; back <= kStartReach && back < at && !f.start; ++back) {
        std::uint8_t pops = 0;
        std::size_t next = 0;
        if (RetAt(r, at - back, pops, next) && r.bytes[next] == 0xCC) {
            while (next < at && r.bytes[next] == 0xCC) ++next;
            f.start = next;
        }
    }
    if (!f.start) throw std::runtime_error(what + " at " + Hex(r.base + at) + " follows no function's end within 0x2000 bytes before it");
    return EndedFrom(r, f, at, what);
}

bool Holds(const Run& r, std::size_t from, std::size_t to, const Pattern& pattern) {
    for (std::size_t k = from; k + pattern.size() <= to; ++k)
        if (MatchesAt(r, k, pattern)) return true;
    return false;
}

}  // namespace uht::criterion::scan
