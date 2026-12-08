// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_dev.h"

#include <Windows.h>

#include <cstdio>
#include <cstring>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "lean.h"

namespace uht::cathode::view::dev {
namespace {

namespace log = ::cameraunlock::logging;

std::uintptr_t U32(std::uintptr_t at) { return *reinterpret_cast<const std::uint32_t*>(at); }
float F32(std::uintptr_t at) { return *reinterpret_cast<const float*>(at); }

constexpr unsigned long long kProbeCheckMs = 250;

}  // namespace

void Watch(std::uintptr_t manager, std::uintptr_t entity, double fovDeg) {
    static std::string last;
    char b[400];
    int n = std::snprintf(b, sizeof b, "watch: zoom %.3f m21c %d m1ec %p e148 %p e48 %.2f e4c %.3f e50 %.3f fov %.2f bytes", F32(manager + 0x210),
                          static_cast<int>(U32(manager + 0x21c)), reinterpret_cast<void*>(U32(manager + 0x1ec)),
                          reinterpret_cast<void*>(U32(entity + 0x148)), F32(entity + 0x48), F32(entity + 0x4c), F32(entity + 0x50), fovDeg);
    for (std::uintptr_t o = 0x14c; o < 0x160 && n > 0 && n < static_cast<int>(sizeof b) - 4; ++o)
        n += std::snprintf(b + n, sizeof b - n, " %02x", *reinterpret_cast<const unsigned char*>(entity + o));
    if (last == b) return;
    last = b;
    log::Line("%s", b);
}

void LogIfAsked(std::uintptr_t manager) {
    static std::wstring path;
    static unsigned long long checkedAt = 0;
    const unsigned long long now = GetTickCount64();
    if (now - checkedAt < kProbeCheckMs) return;
    checkedAt = now;
    if (path.empty()) {
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&LogIfAsked), &self);
        wchar_t buf[MAX_PATH];
        const DWORD n = GetModuleFileNameW(self, buf, MAX_PATH);
        path.assign(buf, n);
        path = path.substr(0, path.find_last_of(L"\\/")) + L"\\CathodeProbe.txt";
    }
    FILE* f = _wfopen(path.c_str(), L"r");
    if (!f) return;
    char tag[64] = {};
    if (!std::fgets(tag, sizeof tag, f)) tag[0] = 0;
    std::fclose(f);
    DeleteFileW(path.c_str());
    tag[std::strcspn(tag, "\r\n")] = 0;
    const struct {
        const char* name;
        std::uintptr_t at;
    } blocks[] = {{"mgr", manager}, {"cam1dc", U32(manager + 0x1dc)}, {"cam1e4", U32(manager + 0x1e4)}};
    for (const auto& blk : blocks) {
        if (!blk.at) continue;
        unsigned char bytes[0x400];
        if (!cameraunlock::memory::SafeCopy(bytes, blk.at, sizeof bytes)) {
            log::Line("block %s %s: unreadable", tag, blk.name);
            continue;
        }
        for (std::size_t row = 0; row < sizeof bytes; row += 32) {
            char line[200];
            int n = std::snprintf(line, sizeof line, "block %s %s +%03zx:", tag, blk.name, row);
            for (std::size_t i = 0; i < 32; i += 4)
                n += std::snprintf(line + n, sizeof line - n, " %08x", *reinterpret_cast<const unsigned*>(bytes + row + i));
            log::Line("%s", line);
        }
    }
}

void ProbeLayers(const found::Raycast& raycast, const V3& from, const V3& to) {
    std::string hits = "probe:";
    for (std::uint32_t layer = 0; layer < 32; ++layer) {
        const lean::Ray r = lean::Cast(raycast, from, to, layer);
        if (r.distance) hits += " " + std::to_string(layer) + "=" + std::to_string(*r.distance).substr(0, 6);
    }
    log::Line("%s", hits.c_str());
}

}  // namespace uht::cathode::view::dev
