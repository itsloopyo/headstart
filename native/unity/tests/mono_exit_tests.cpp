// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Closing a game must not wait on the host's threads. For each Unity game folder named in
// UNITY_MONO_GAMES (separated by ';'), a child process loads that game's own Mono runtime,
// starts the managed host's settings watcher (EditWatch) and then asks the runtime to stop
// every other managed thread, as the legacy runtime does when the game closes
// (mono_thread_suspend_all_other_threads). Gone Home sat in that call without end
// (2026-11-25) while the watcher was blocked in a P/Invoke'd wait. The child is given
// kCloseMs to come back.
//
// A second child checks the other end: a backend that is waiting before the game's runtime is loaded attaches to
// it and makes a string there. It attached from the thread that had waited, and the legacy runtime took The Forest
// down for it.

#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "check.h"
#include "mono_api.h"

namespace {

namespace fs = std::filesystem;

constexpr DWORD kCloseMs = 20000;
constexpr int kStopped = 0;
constexpr int kNotStarted = 2;
constexpr int kNotWaiting = 3;
constexpr DWORD kSettleMs = 5000;
constexpr int kWaitSleepJoin = 32;

std::string Narrow(const fs::path& p) {
    const std::wstring w = p.wstring();
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

template <typename F>
F Export(HMODULE module, const char* name) {
    FARPROC p = GetProcAddress(module, name);
    if (!p) throw std::runtime_error(std::string("the game's Mono runtime exports no ") + name);
    return reinterpret_cast<F>(p);
}

fs::path ManagedFolder(const fs::path& game) {
    for (const fs::directory_entry& e : fs::directory_iterator(game)) {
        const fs::path managed = e.path() / L"Managed";
        if (e.is_directory() && fs::is_regular_file(managed / L"mscorlib.dll")) return managed;
    }
    throw std::runtime_error("no <game>_Data\\Managed\\mscorlib.dll in " + Narrow(game));
}

fs::path WatchedFolder(DWORD child) { return fs::temp_directory_path() / (L"uht_unity_mono_exit_" + std::to_wstring(child) + L" \u6E38\u620F \u0438\u0433\u0440\u0430 \u30B2\u30FC\u30E0 \uAC8C\uC784 \u0E40\u0E01\u0E21 \u0131\u011F\u0130"); }

struct Runtime {
    const uht::mono::Api* api;
    fs::path managed;
    bool isLegacy;
};

// The game's runtime, loaded and told where its class libraries are, not started.
Runtime Load(const fs::path& game) {
    const fs::path legacy = game / L"Mono" / L"EmbedRuntime" / L"mono.dll";
    const fs::path bleeding = game / L"MonoBleedingEdge" / L"EmbedRuntime" / L"mono-2.0-bdwgc.dll";
    const bool isLegacy = fs::is_regular_file(legacy);
    const fs::path runtime = isLegacy ? legacy : bleeding;
    if (!fs::is_regular_file(runtime)) throw std::runtime_error("no Mono runtime in " + Narrow(game));
    SetDllDirectoryW(runtime.parent_path().c_str());
    if (!LoadLibraryW(runtime.c_str())) throw std::runtime_error("could not load " + Narrow(runtime));
    const uht::mono::Api* api = uht::mono::Find();
    if (!api) throw std::runtime_error(Narrow(runtime) + " loaded but exports no mono_get_root_domain");

    const fs::path managed = ManagedFolder(game);
    const fs::path etc = isLegacy ? game / L"Mono" / L"etc" : game / L"MonoBleedingEdge" / L"etc";
    Export<void (*)(const char*, const char*)>(api->module, "mono_set_dirs")(Narrow(managed).c_str(), Narrow(etc).c_str());
    Export<void (*)(const char*)>(api->module, "mono_set_assemblies_path")(Narrow(managed).c_str());
    return {api, managed, isLegacy};
}

uht::mono::MonoDomain* Start(const Runtime& runtime) {
    auto init = Export<uht::mono::MonoDomain* (*)(const char*, const char*)>(runtime.api->module, "mono_jit_init_version");
    uht::mono::MonoDomain* domain = init("uht_unity_mono_exit_tests", runtime.isLegacy ? "v2.0.50727" : "v4.0.30319");
    if (!domain) throw std::runtime_error("mono_jit_init_version failed");
    return domain;
}

int StartGame(const fs::path& game) {
    bool attached = false;
    std::thread backend([&] {
        uht::mono::WhenUp([&](const uht::mono::Api& api, uht::mono::MonoDomain* domain) {
            api.thread_attach(domain);
            attached = api.string_new(domain, "attached") != nullptr;
        });
    });
    Sleep(200);
    Start(Load(game));
    backend.join();
    std::printf("%s: %s\n", Narrow(game).c_str(), attached ? "a backend loaded before the runtime attached to it" : "no string could be made");
    std::fflush(stdout);
    TerminateProcess(GetCurrentProcess(), attached ? kStopped : kNotStarted);
    return kStopped;
}

// The child: the game's runtime, the host's watcher on a folder of its own, then the runtime's
// stop of every other thread. Coming back from that stop is the pass; the parent times it.
int CloseGame(const fs::path& game, const fs::path& hostRoot) {
    const Runtime runtime = Load(game);
    const uht::mono::Api* api = runtime.api;
    const bool isLegacy = runtime.isLegacy;
    uht::mono::MonoDomain* domain = Start(runtime);

    const fs::path folder = WatchedFolder(GetCurrentProcessId());
    fs::create_directories(folder);
    // Run from a folder no ANSI code page spells, as a player's Headstart may be.
    fs::copy(hostRoot / (isLegacy ? L"net35" : L"net472"), folder / L"host", fs::copy_options::recursive);
    const fs::path host = folder / L"host" / L"UniversalHeadTracking.Unity.dll";
    uht::mono::MonoAssembly* assembly = api->domain_assembly_open(domain, Narrow(host).c_str());
    if (!assembly) throw std::runtime_error("Mono could not load " + Narrow(host));
    uht::mono::MonoClass* watch = api->class_from_name(api->assembly_get_image(assembly), "UniversalHeadTracking.Unity", "EditWatch");
    if (!watch) throw std::runtime_error("UniversalHeadTracking.Unity.EditWatch is not in " + Narrow(host));
    uht::mono::MonoMethod* start = api->class_get_method_from_name(watch, "Start", 1);
    if (!start) throw std::runtime_error("EditWatch.Start(string) is not in " + Narrow(host));

    void* args[1] = {api->string_new(domain, Narrow(folder / L"Game.ini").c_str())};
    uht::mono::MonoObject* exception = nullptr;
    api->runtime_invoke(start, nullptr, args, &exception);
    if (exception) throw std::runtime_error("EditWatch.Start threw: " + uht::mono::Describe(*api, exception));

    // The watcher sees an edit under this runtime: a file written in its folder raises the flag.
    std::FILE* edit = _wfopen((folder / L"edit.txt").c_str(), L"w");
    if (!edit) throw std::runtime_error("could not write a file in " + Narrow(folder));
    std::fclose(edit);
    uht::mono::MonoMethod* takeEdit = api->class_get_method_from_name(watch, "TakeEdit", 0);
    if (!takeEdit) throw std::runtime_error("EditWatch.TakeEdit() is not in " + Narrow(host));
    auto unbox = Export<void* (*)(uht::mono::MonoObject*)>(api->module, "mono_object_unbox");
    const auto flagged = [&] {
        uht::mono::MonoObject* thrown = nullptr;
        uht::mono::MonoObject* taken = api->runtime_invoke(takeEdit, nullptr, nullptr, &thrown);
        if (thrown) throw std::runtime_error("EditWatch.TakeEdit threw: " + uht::mono::Describe(*api, thrown));
        return *static_cast<std::uint8_t*>(unbox(taken)) != 0;
    };
    const ULONGLONG until = GetTickCount64() + kSettleMs;
    while (!flagged()) {
        if (GetTickCount64() > until) throw std::runtime_error("the watcher raised no flag for a file written in its folder");
        Sleep(10);
    }

    // And it is back in its wait, which the runtime must be able to stop: a managed wait shows
    // as WaitSleepJoin, a P/Invoke'd one does not.
    auto vtable = Export<void* (*)(uht::mono::MonoDomain*, uht::mono::MonoClass*)>(api->module, "mono_class_vtable");
    auto staticValue = Export<void (*)(void*, uht::mono::MonoClassField*, void*)>(api->module, "mono_field_static_get_value");
    uht::mono::MonoClassField* threadField = api->class_get_field_from_name(watch, "_thread");
    if (!threadField) throw std::runtime_error("EditWatch has no _thread field");
    uht::mono::MonoObject* thread = nullptr;
    staticValue(vtable(domain, watch), threadField, &thread);
    if (!thread) throw std::runtime_error("EditWatch._thread is null after Start");
    uht::mono::MonoClass* threadClass = api->class_from_name(api->get_corlib(), "System.Threading", "Thread");
    uht::mono::MonoMethod* state = api->class_get_method_from_name(threadClass, "get_ThreadState", 0);
    if (!state) throw std::runtime_error("System.Threading.Thread has no ThreadState getter");
    const auto waiting = [&] {
        uht::mono::MonoObject* thrown = nullptr;
        uht::mono::MonoObject* boxed = api->runtime_invoke(state, thread, nullptr, &thrown);
        if (thrown) throw std::runtime_error("Thread.ThreadState threw: " + uht::mono::Describe(*api, thrown));
        return (*static_cast<int*>(unbox(boxed)) & kWaitSleepJoin) != 0;
    };
    while (!waiting()) {
        if (GetTickCount64() > until) {
            std::printf("%s: the watcher's thread never waited where the runtime can stop it\n", Narrow(game).c_str());
            return kNotWaiting;
        }
        Sleep(10);
    }

    std::printf("%s: stopping every other managed thread, as the game does when it closes\n", Narrow(game).c_str());
    std::fflush(stdout);
    Export<void (*)()>(api->module, "mono_runtime_set_shutting_down")();
    Export<void (*)()>(api->module, "mono_threads_set_shutting_down")();
    Export<void (*)()>(api->module, "mono_thread_suspend_all_other_threads")();
    std::printf("%s: every other managed thread stopped\n", Narrow(game).c_str());
    std::fflush(stdout);
    // The runtime now holds the watcher stopped for good, so nothing is torn down: the
    // process ends here, as the game's does.
    TerminateProcess(GetCurrentProcess(), kStopped);
    return kStopped;
}

void CheckStarts(const std::wstring& self, const std::wstring& game) {
    std::wstring command = L"\"" + self + L"\" --start \"" + game + L"\"";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(self.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
        throw std::runtime_error("could not start the child for " + Narrow(game) + ": Windows error " + std::to_string(GetLastError()));
    CloseHandle(pi.hThread);
    DWORD code = STILL_ACTIVE;
    if (WaitForSingleObject(pi.hProcess, kCloseMs) == WAIT_TIMEOUT) TerminateProcess(pi.hProcess, 1);
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CHECK(code == kStopped);
}

void CheckCloses(const std::wstring& self, const std::wstring& game) {
    std::wstring command = L"\"" + self + L"\" --close \"" + game + L"\"";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(self.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
        throw std::runtime_error("could not start the child for " + Narrow(game) + ": Windows error " + std::to_string(GetLastError()));
    CloseHandle(pi.hThread);
    const DWORD waited = WaitForSingleObject(pi.hProcess, kCloseMs);
    DWORD code = STILL_ACTIVE;
    if (waited == WAIT_TIMEOUT) {
        std::printf("FAIL %s: the runtime still waited on a thread after %lu ms; the game would hang on close\n",
                    Narrow(game).c_str(), kCloseMs);
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, INFINITE);
    } else {
        GetExitCodeProcess(pi.hProcess, &code);
        if (code != kStopped) std::printf("FAIL %s: the child ended with %lu\n", Narrow(game).c_str(), code);
    }
    CloseHandle(pi.hProcess);
    fs::remove_all(WatchedFolder(pi.dwProcessId));
    CHECK(waited == WAIT_OBJECT_0 && code == kStopped);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc == 3) {
        try {
            return std::wstring(argv[1]) == L"--start" ? StartGame(argv[2]) : CloseGame(argv[2], UHT_UNITY_HOST_DIR);
        } catch (const std::exception& e) {
            std::printf("child: %s\n", e.what());
            return kNotStarted;
        }
    }
    const wchar_t* games = _wgetenv(L"UNITY_MONO_GAMES");
    if (!games || !*games) {
        std::printf("No game folder named in UNITY_MONO_GAMES: starting and closing a game's Mono runtime were not tried.\n");
        return uht::test::Tally();
    }
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring list = games;
    for (std::size_t from = 0; from <= list.size();) {
        const std::size_t to = std::min(list.find(L';', from), list.size());
        const std::wstring game = list.substr(from, to - from);
        if (!game.empty()) uht::test::Run("CheckStarts", [&] { CheckStarts(self, game); });
        if (!game.empty()) uht::test::Run("CheckCloses", [&] { CheckCloses(self, game); });
        from = to + 1;
    }
    return uht::test::Tally();
}
