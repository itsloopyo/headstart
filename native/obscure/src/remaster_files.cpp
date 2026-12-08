// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "remaster_files.h"

#include <mutex>
#include <set>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include <Windows.h>

#include "discover.h"

namespace uht::obscure::remaster::files {
namespace {

namespace log = ::cameraunlock::logging;

// The game's file open, __thiscall (path, mode, then six more).
using OpenFn = int(__fastcall*)(void* self, void* edx, const char* path, int mode, int a3, int a4, void* a5, void* a6, int a7,
                                int a8);

OpenFn g_open = nullptr;
std::string g_folder;
std::mutex g_mutex;
std::set<std::string> g_logged;
std::set<std::string> g_paths;
int g_read = 0;

int __fastcall Open(void* self, void* edx, const char* path, int mode, int a3, int a4, void* a5, void* a6, int a7, int a8) {
#ifdef UHT_DEV_INPUT
    // Dev builds name each file read once, so art can be matched to its path.
    if (mode == g_read && path) {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_logged.insert(std::string("dev:") + path).second) log::Line("remaster: the game reads %s", path);
    }
#endif
    if (mode == g_read && path) {
        if (const auto rel = UnderFolder(path)) {
            const std::string over = g_folder + "\\" + *rel;
            const DWORD attributes = GetFileAttributesA(over.c_str());
            if (attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
                const char* kept;
                {
                    std::lock_guard<std::mutex> lock(g_mutex);
                    if (g_logged.insert(*rel).second) log::Line("remaster: %s read from %s", path, over.c_str());
                    // The game may keep the name it was given, so it outlives the call.
                    kept = g_paths.insert(over).first->c_str();
                }
                return g_open(self, edx, kept, mode, a3, a4, a5, a6, a7, a8);
            }
        }
    }
    return g_open(self, edx, path, mode, a3, a4, a5, a6, a7, a8);
}

}  // namespace

void Install(const std::string& folder) {
    g_folder = folder;
    const found::Files& f = *found::Get().files.value;
    g_read = f.readMode;
    cameraunlock::hooks::InstallHookOrThrow(f.open, reinterpret_cast<void*>(&Open), &g_open, "the game's file open");
    log::Line("remaster: files in %s take the place of the packs' own", g_folder.c_str());
}

}  // namespace uht::obscure::remaster::files
