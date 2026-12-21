// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dunia_refusal.h"

#include <psapi.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>

#include <cameraunlock/hooks/planted_jump.h>
#include <cameraunlock/os/module_paths.h>

#include <cameraunlock/memory/process_memory.h>
#include "profile_shared.h"

namespace uht::duniarefusal {
namespace {

const cameraunlock::memory::ProcessMemory g_mem;

// The largest game DLL read for a head-tracking mod's mark; the CameraUnlock
// mods are a few MB, the engine DLLs hundreds.
constexpr std::uintmax_t kMarkScanLimit = 16u << 20;

std::wstring Lower(std::wstring s) {
    for (wchar_t& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

std::wstring Directory(const std::wstring& path) { return path.substr(0, path.find_last_of(L"\\/") + 1); }

// The DLL a planted hook leads into, by its path.
std::string OwnerOf(std::uintptr_t at) {
    HMODULE h = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(at), &h))
        return uht::profile::Narrow(cameraunlock::os::ModuleFilePath(h));
    char where[64];
    std::snprintf(where, sizeof(where), "code no DLL holds (at 0x%llx)", static_cast<unsigned long long>(at));
    return where;
}

[[noreturn]] void RefuseHook(const std::string& owner, const char* what, const std::string& game) {
    throw std::runtime_error("Another mod has already hooked " + game + "'s " + what + ", so HeadStart's head tracking is off and has changed nothing. " +
                             "The hook leads into " + owner + ". Remove that mod to use HeadStart here, or play with that mod alone.");
}

bool CarriesCameraUnlockMark(const std::wstring& path) {
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec) throw std::runtime_error("the size of " + uht::profile::Narrow(path) + " does not read: " + ec.message());
    if (size > kMarkScanLimit) return false;
    std::ifstream in(std::filesystem::path(path), std::ios::binary);
    if (!in) throw std::runtime_error(uht::profile::Narrow(path) + " does not open for reading");
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::string mark = "CameraUnlock";
    std::string wide;
    for (char c : mark) wide += std::string{c, '\0'};
    return bytes.find(mark) != std::string::npos || bytes.find(wide) != std::string::npos;
}

}  // namespace

std::vector<std::pair<std::wstring, HMODULE>> GameModules() {
    const std::wstring exeDir = Lower(Directory(cameraunlock::os::ModuleFilePath(nullptr)));
    std::vector<HMODULE> handles(1024);
    DWORD needed = 0;
    if (!EnumProcessModules(GetCurrentProcess(), handles.data(), static_cast<DWORD>(handles.size() * sizeof(HMODULE)), &needed))
        throw std::runtime_error("EnumProcessModules failed (" + std::to_string(GetLastError()) + ")");
    handles.resize(needed / sizeof(HMODULE));
    std::vector<std::pair<std::wstring, HMODULE>> out;
    for (HMODULE h : handles) {
        const std::wstring path = cameraunlock::os::ModuleFilePath(h);
        if (Lower(Directory(path)) == exeDir) out.emplace_back(path.substr(path.find_last_of(L"\\/") + 1), h);
    }
    return out;
}

std::optional<std::string> HookedInto(const cameraunlock::memory::ModuleMap& map, std::uintptr_t function) {
    const auto read = [](std::uintptr_t at, void* out, std::size_t n) { return g_mem.Read(at, out, n); };
    const std::optional<std::uintptr_t> to = cameraunlock::hooks::planted::PlantedHook(read, function, map.base, map.end);
    if (!to) return std::nullopt;
    return OwnerOf(*to);
}

void RefuseIfHooked(const cameraunlock::memory::ModuleMap& map, std::uintptr_t function, const char* what, const std::string& game) {
    if (const std::optional<std::string> owner = HookedInto(map, function)) RefuseHook(*owner, what, game);
}

void RefuseIfOutside(const cameraunlock::memory::ModuleMap& map, std::uintptr_t at, const char* what, const std::string& game) {
    if (at < map.base || at >= map.end) RefuseHook(OwnerOf(at), what, game);
}

void RefuseIfAModIsLoaded(HMODULE self, const std::string& game) {
    for (const auto& [name, handle] : GameModules()) {
        if (handle == self || Lower(name).rfind(L"universalheadtracking.", 0) == 0) continue;
        const std::wstring path = cameraunlock::os::ModuleFilePath(handle);
        if (!CarriesCameraUnlockMark(path)) continue;
        const bool ownName = Lower(name).find(L"headtracking") != std::wstring::npos;
        throw std::runtime_error("Another head-tracking mod is running in " + game + ", so HeadStart's head tracking is off and has changed nothing: " +
                                 uht::profile::Narrow(path) + " is one" +
                                 (ownName ? std::string(". Remove it")
                                          : std::string(", loaded under the name of one of the game's own files. Remove it (put the game's own "
                                                        "file back, or verify the game's files in its launcher)")) +
                                 " to use HeadStart here, or play with that mod alone.");
    }
}

}  // namespace uht::duniarefusal
