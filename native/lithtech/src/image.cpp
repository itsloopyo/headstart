// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "image.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <stdexcept>

#include "profile_shared.h"

namespace uht::lithtech {
namespace {

// Reads a section a chunk at a time, so one unreadable page costs only its chunk.
constexpr std::size_t kChunk = 0x10000;

template <class Visit>
void EachChunk(const Section& s, Visit visit) {
    std::vector<std::uint8_t> buffer;
    for (std::uintptr_t at = s.begin; at < s.end; at += kChunk) {
        const std::size_t size = static_cast<std::size_t>(std::min<std::uintptr_t>(kChunk, s.end - at));
        buffer.resize(size);
        if (!Read(at, buffer.data(), size)) continue;
        visit(at, buffer);
    }
}

struct ParsedShape {
    struct Capture {
        std::string name;
        std::size_t at, size;
    };
    std::vector<int> bytes;  // -1 for any byte
    std::vector<Capture> captures;
};

int HexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    throw std::logic_error(std::string("a code shape byte is two upper-case hex digits, not '") + c + "'");
}

ParsedShape ParseShape(std::string_view shape) {
    ParsedShape out;
    for (std::size_t i = 0; i < shape.size();) {
        if (shape[i] == ' ') {
            ++i;
            continue;
        }
        const std::size_t end = std::min(shape.find(' ', i), shape.size());
        const std::string_view token = shape.substr(i, end - i);
        i = end;
        if (token == "??") {
            out.bytes.push_back(-1);
        } else if (token.size() > 2 && token.front() == '{' && token.back() == '}') {
            const std::string_view inner = token.substr(1, token.size() - 2);
            const std::size_t colon = inner.find(':');
            if (colon != std::string_view::npos && inner.substr(colon + 1) != "4")
                throw std::logic_error("a code shape reads one byte, {name}, or four, {name:4}: " + std::string(token));
            const std::size_t size = colon == std::string_view::npos ? 1 : 4;
            const std::string name(inner.substr(0, colon));
            for (const ParsedShape::Capture& c : out.captures)
                if (c.name == name && c.size != size) throw std::logic_error("a code shape reads " + name + " at two sizes");
            out.captures.push_back({name, out.bytes.size(), size});
            out.bytes.insert(out.bytes.end(), size, -1);
        } else {
            if (token.size() != 2) throw std::logic_error("a code shape token is two hex digits: " + std::string(token));
            out.bytes.push_back(HexDigit(token[0]) * 16 + HexDigit(token[1]));
        }
    }
    return out;
}

}  // namespace

bool Module::InReadOnly(std::uintptr_t at) const {
    for (const Section& s : sections)
        if (at >= s.begin && at < s.end) return !s.writable;
    return false;
}

bool Module::InCode(std::uintptr_t at) const {
    for (const Section& s : sections)
        if (at >= s.begin && at < s.end) return s.executable;
    return false;
}

bool Module::InWritable(std::uintptr_t at) const {
    for (const Section& s : sections)
        if (at >= s.begin && at < s.end) return s.writable;
    return false;
}

bool Read(std::uintptr_t at, void* out, std::size_t size) {
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(at), out, size, &got) && got == size;
}

Module MapModule(HMODULE handle) {
    Module m;
    m.base = reinterpret_cast<std::uintptr_t>(handle);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(handle);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(m.base + dos->e_lfanew);
    m.end = m.base + nt->OptionalHeader.SizeOfImage;
    wchar_t path[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameW(handle, path, MAX_PATH);
    m.name = uht::profile::Narrow(std::wstring(path, n));
    if (const std::size_t cut = m.name.find_last_of("\\/"); cut != std::string::npos) m.name.erase(0, cut + 1);
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        if (section->Characteristics & IMAGE_SCN_MEM_DISCARDABLE) continue;
        const std::uintptr_t begin = m.base + section->VirtualAddress;
        const std::uintptr_t size = std::max<std::uintptr_t>(section->Misc.VirtualSize, section->SizeOfRawData);
        m.sections.push_back({begin, begin + size, (section->Characteristics & IMAGE_SCN_MEM_WRITE) != 0,
                              (section->Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0});
    }
    return m;
}

std::vector<std::uintptr_t> FindBytes(const Module& m, const std::string& pattern) {
    // Compared as unsigned bytes: a char above 0x7F is negative and would never
    // equal the byte read.
    const std::vector<std::uint8_t> bytes(pattern.begin(), pattern.end());
    const std::boyer_moore_horspool_searcher searcher(bytes.begin(), bytes.end());
    std::vector<std::uintptr_t> out;
    for (const Section& s : m.sections) {
        // A match may straddle two chunks: each chunk is read with the pattern's
        // length less one of the next chunk's bytes after it.
        std::vector<std::uint8_t> buffer;
        for (std::uintptr_t at = s.begin; at < s.end; at += kChunk) {
            const std::size_t size =
                static_cast<std::size_t>(std::min<std::uintptr_t>(kChunk + bytes.size() - 1, s.end - at));
            if (size < bytes.size()) break;
            buffer.resize(size);
            if (!Read(at, buffer.data(), size)) continue;
            const auto* first = buffer.data();
            const auto* last = buffer.data() + size;
            for (auto* hit = std::search(first, last, searcher); hit != last; hit = std::search(hit + 1, last, searcher)) {
                const std::uintptr_t found = at + static_cast<std::uintptr_t>(hit - first);
                if (found < at + kChunk) out.push_back(found);
            }
        }
    }
    return out;
}

std::size_t ShapeSize(std::string_view shape) { return ParseShape(shape).bytes.size(); }

std::vector<ShapeMatch> FindShape(const Module& m, std::string_view shape, std::uintptr_t from, std::uintptr_t to) {
    const ParsedShape parsed = ParseShape(shape);
    const std::vector<int>& bytes = parsed.bytes;
    const std::vector<ParsedShape::Capture>& captures = parsed.captures;
    // The longest run of literal bytes finds the candidates.
    std::size_t runAt = 0, runSize = 0;
    for (std::size_t i = 0; i < bytes.size();) {
        if (bytes[i] < 0) {
            ++i;
            continue;
        }
        std::size_t j = i;
        while (j < bytes.size() && bytes[j] >= 0) ++j;
        if (j - i > runSize) runAt = i, runSize = j - i;
        i = j;
    }
    if (runSize == 0) throw std::logic_error("a code shape needs a literal byte");
    std::string run;
    for (std::size_t i = runAt; i < runAt + runSize; ++i) run += static_cast<char>(bytes[i]);
    std::vector<ShapeMatch> out;
    std::vector<std::uint8_t> code(bytes.size());
    for (const std::uintptr_t hit : FindBytes(m, run)) {
        const std::uintptr_t at = hit - runAt;
        if (at < from || at >= to || !m.InReadOnly(at) || !Read(at, code.data(), code.size())) continue;
        bool same = true;
        for (std::size_t i = 0; i < bytes.size() && same; ++i) same = bytes[i] < 0 || bytes[i] == code[i];
        if (!same) continue;
        ShapeMatch match{at};
        for (const ParsedShape::Capture& c : captures) {
            std::uint32_t v = 0;
            std::memcpy(&v, code.data() + c.at, c.size);
            const auto [it, added] = match.values.emplace(c.name, v);
            if (!added && it->second != v) same = false;
        }
        if (same) out.push_back(std::move(match));
    }
    return out;
}

std::vector<std::uintptr_t> FindWords(const Module& m, std::uint32_t value, bool writableOnly) {
    std::vector<std::uintptr_t> out;
    for (const Section& s : m.sections) {
        if (writableOnly && !s.writable) continue;
        EachChunk(s, [&](std::uintptr_t at, const std::vector<std::uint8_t>& bytes) {
            const std::uintptr_t skew = (4 - (at & 3)) & 3;
            for (std::size_t i = skew; i + 4 <= bytes.size(); i += 4) {
                std::uint32_t word;
                std::memcpy(&word, bytes.data() + i, 4);
                if (word == value) out.push_back(at + i);
            }
        });
    }
    return out;
}

std::vector<Holder> FindHolders(const Module& m, const std::string& name) {
    std::vector<Holder> out;
    for (const std::uintptr_t text : FindBytes(m, name + std::string(1, '\0'))) {
        // The name a holder points at is a literal of the same module.
        if (!m.InReadOnly(text)) continue;
        for (const std::uintptr_t ref : FindWords(m, static_cast<std::uint32_t>(text), true)) {
            const std::uintptr_t at = ref - 4;
            const auto vtable = Read<std::uint32_t>(at);
            const auto word = Read<std::uint32_t>(at + 8);
            if (!vtable || !word || !m.InReadOnly(*vtable)) continue;
            Holder h{at};
            if (m.InWritable(*word)) {
                h.var = *word;
            } else {
                const auto var = Read<std::uint32_t>(at + 12);
                if (!var || !m.InWritable(*var)) continue;
                h.version = static_cast<std::int32_t>(*word);
                h.var = *var;
            }
            const auto impl = Read<std::uint32_t>(h.var);
            if (!impl) continue;
            h.impl = *impl;
            out.push_back(h);
        }
    }
    return out;
}

std::uintptr_t FindVtable(const Module& m, const std::string& rttiName) {
    // The terminator is part of the match, so a longer name with this prefix is not it.
    const std::vector<std::uintptr_t> names = FindBytes(m, rttiName + std::string(1, '\0'));
    if (names.size() != 1) return 0;
    // TypeDescriptor { const void* vtable; void* spare; char name[]; }.
    const std::uintptr_t descriptor = names[0] - 8;
    std::uintptr_t locator = 0;
    for (const std::uintptr_t ref : FindWords(m, static_cast<std::uint32_t>(descriptor), false)) {
        // CompleteObjectLocator { signature 0, offset, cd offset, descriptor, hierarchy };
        // offset 0 is the class's primary vtable.
        const auto signature = Read<std::uint32_t>(ref - 12);
        const auto offset = Read<std::uint32_t>(ref - 8);
        if (!signature || !offset || *signature != 0 || *offset != 0) continue;
        if (locator) return 0;
        locator = ref - 12;
    }
    if (!locator) return 0;
    const std::vector<std::uintptr_t> slots = FindWords(m, static_cast<std::uint32_t>(locator), false);
    std::uintptr_t vtable = 0;
    for (const std::uintptr_t s : slots) {
        if (!m.InReadOnly(s)) continue;
        if (vtable) return 0;
        vtable = s + 4;
    }
    return vtable;
}

Reach FindObject(const Module& m, std::uintptr_t vtable) {
    Reach found;
    const auto note = [&](std::uintptr_t slot, std::uintptr_t object) {
        if (found.object && found.object != object) return false;
        if (!found.object || (found.slot && !slot)) found = {slot, object};
        return true;
    };
    for (const Section& s : m.sections) {
        if (!s.writable) continue;
        bool ambiguous = false;
        EachChunk(s, [&](std::uintptr_t at, const std::vector<std::uint8_t>& bytes) {
            const std::uintptr_t skew = (4 - (at & 3)) & 3;
            for (std::size_t i = skew; i + 4 <= bytes.size() && !ambiguous; i += 4) {
                std::uint32_t word;
                std::memcpy(&word, bytes.data() + i, 4);
                if (word == vtable) {
                    // A static object of the class lives in the data itself.
                    ambiguous = !note(0, at + i);
                    continue;
                }
                if (word < 0x10000 || (word & 3) != 0) continue;
                const auto head = Read<std::uint32_t>(word);
                if (head && *head == vtable) ambiguous = !note(at + i, word);
            }
        });
        if (ambiguous) return {};
    }
    return found;
}

}  // namespace uht::lithtech
