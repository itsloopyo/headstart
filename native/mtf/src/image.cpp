// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "image.h"

#include <Windows.h>

#include <cstdio>
#include <cstring>
#include <stdexcept>

#include <cameraunlock/memory/safe_memory.h>

namespace uht::mtf::image {
namespace {

enum class Scan { Hit, End, Faulted };

#if defined(__clang__)
// The clang-cl build guards only the real calls a __try makes (safe_memory.h), so a guarded scan
// runs in these, reached through pointers clang cannot see through: one call a range rather than
// one a byte. MSVC guards the whole block and keeps the loops inline.
Scan ScanRaw(std::uintptr_t from, std::uintptr_t end, const int* bytes, std::size_t n, std::uintptr_t* hit) {
    for (std::uintptr_t p = from; p + n <= end; ++p) {
        const auto* c = reinterpret_cast<const std::uint8_t*>(p);
        std::size_t i = 0;
        while (i < n && (bytes[i] < 0 || c[i] == bytes[i])) ++i;
        if (i == n) {
            *hit = p;
            return Scan::Hit;
        }
    }
    return Scan::End;
}
Scan ScanPtr(std::uintptr_t from, std::uintptr_t end, std::uintptr_t value, std::uintptr_t* hit) {
    for (std::uintptr_t p = from; p + sizeof value <= end; p += sizeof value)
        if (*reinterpret_cast<const std::uintptr_t*>(p) == value) {
            *hit = p;
            return Scan::Hit;
        }
    return Scan::End;
}
Scan (*const volatile g_scanRaw)(std::uintptr_t, std::uintptr_t, const int*, std::size_t, std::uintptr_t*) = &ScanRaw;
Scan (*const volatile g_scanPtr)(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t*) = &ScanPtr;
#endif

// The first address from `from` on where `bytes` starts, in `hit`.
Scan NextRaw(std::uintptr_t from, std::uintptr_t end, const int* bytes, std::size_t n, std::uintptr_t* hit) {
    __try {
#if defined(__clang__)
        return g_scanRaw(from, end, bytes, n, hit);
#else
        for (std::uintptr_t p = from; p + n <= end; ++p) {
            const auto* c = reinterpret_cast<const std::uint8_t*>(p);
            std::size_t i = 0;
            while (i < n && (bytes[i] < 0 || c[i] == bytes[i])) ++i;
            if (i == n) {
                *hit = p;
                return Scan::Hit;
            }
        }
        return Scan::End;
#endif
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return Scan::Faulted;
    }
}

// The first pointer-aligned address from `from` on holding `value`, in `hit`.
Scan NextPtrRaw(std::uintptr_t from, std::uintptr_t end, std::uintptr_t value, std::uintptr_t* hit) {
    __try {
#if defined(__clang__)
        return g_scanPtr(from, end, value, hit);
#else
        for (std::uintptr_t p = from; p + sizeof value <= end; p += sizeof value)
            if (*reinterpret_cast<const std::uintptr_t*>(p) == value) {
                *hit = p;
                return Scan::Hit;
            }
        return Scan::End;
#endif
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return Scan::Faulted;
    }
}

[[noreturn]] void ThrowFaulted(const Range& r) {
    char b[96];
    std::snprintf(b, sizeof b, "a read faulted while the image's range %llx to %llx was searched", static_cast<unsigned long long>(r.begin),
                  static_cast<unsigned long long>(r.end));
    throw std::runtime_error(b);
}

}  // namespace

Image Image::Running() {
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const std::uintptr_t end = base + nt->OptionalHeader.SizeOfImage;
    std::vector<Range> code, readOnly, writable;
    // Region by region from just past the headers: what the pages allow now.
    for (std::uintptr_t p = base + 0x1000; p < end;) {
        MEMORY_BASIC_INFORMATION m{};
        if (!VirtualQuery(reinterpret_cast<const void*>(p), &m, sizeof m)) break;
        const std::uintptr_t regionEnd = std::min<std::uintptr_t>(reinterpret_cast<std::uintptr_t>(m.BaseAddress) + m.RegionSize, end);
        const DWORD prot = m.Protect & 0xFF;
        if (m.State == MEM_COMMIT && !(m.Protect & PAGE_GUARD) && prot != PAGE_NOACCESS) {
            const Range r{p, regionEnd};
            const bool exec = prot == PAGE_EXECUTE || prot == PAGE_EXECUTE_READ || prot == PAGE_EXECUTE_READWRITE || prot == PAGE_EXECUTE_WRITECOPY;
            const bool write = prot == PAGE_READWRITE || prot == PAGE_WRITECOPY || prot == PAGE_EXECUTE_READWRITE || prot == PAGE_EXECUTE_WRITECOPY;
            if (exec) code.push_back(r);
            if (write) writable.push_back(r);
            else if (!exec) readOnly.push_back(r);
        }
        p = regionEnd;
    }
    if (code.empty()) throw std::runtime_error("the game's image has no code pages");
    return Image(base, end, std::move(code), std::move(readOnly), std::move(writable));
}

bool Image::In(const std::vector<Range>& ranges, std::uintptr_t p) {
    for (const Range& r : ranges)
        if (r.Holds(p)) return true;
    return false;
}

bool Image::U32(std::uintptr_t p, std::uint32_t& out) const {
    if (!Holds(p) || !Holds(p + 3)) return false;
    return cameraunlock::memory::SafeCopy(&out, p, 4);
}

bool Image::Ptr(std::uintptr_t p, std::uintptr_t& out) const {
    if (!Holds(p) || !Holds(p + sizeof out - 1)) return false;
    return cameraunlock::memory::SafeCopy(&out, p, sizeof out);
}

std::string Image::CString(std::uintptr_t p) const {
    if (!Holds(p)) return {};
    char buf[128];
    for (std::size_t i = 0; i < sizeof buf; ++i) {
        if (!Holds(p + i) || !cameraunlock::memory::SafeCopy(&buf[i], p + i, 1)) return {};
        if (!buf[i]) return std::string(buf, i);
        if (buf[i] < 0x20 || buf[i] > 0x7E) return {};
    }
    return {};
}

std::string Image::Name(std::uintptr_t p) const {
    char b[32];
    if (Holds(p)) std::snprintf(b, sizeof b, "exe+%x", static_cast<unsigned>(p - base_));
    else std::snprintf(b, sizeof b, "%0*llx", static_cast<int>(2 * sizeof p), static_cast<unsigned long long>(p));
    return b;
}

std::vector<std::uintptr_t> Find(const Range& r, const std::vector<int>& bytes) {
    std::vector<std::uintptr_t> out;
    std::uintptr_t hit = 0;
    for (std::uintptr_t from = r.begin;; from = hit + 1) {
        const Scan s = NextRaw(from, r.end, bytes.data(), bytes.size(), &hit);
        if (s == Scan::Faulted) ThrowFaulted(r);
        if (s == Scan::End) return out;
        out.push_back(hit);
    }
}

std::vector<std::uintptr_t> FindPtr(const Range& r, std::uintptr_t value) {
    constexpr std::uintptr_t kAlign = sizeof(std::uintptr_t) - 1;
    std::vector<std::uintptr_t> out;
    std::uintptr_t hit = 0;
    for (std::uintptr_t from = (r.begin + kAlign) & ~kAlign;; from = hit + sizeof value) {
        const Scan s = NextPtrRaw(from, r.end, value, &hit);
        if (s == Scan::Faulted) ThrowFaulted(r);
        if (s == Scan::End) return out;
        out.push_back(hit);
    }
}

}  // namespace uht::mtf::image
