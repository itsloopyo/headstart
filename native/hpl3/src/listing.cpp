// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "listing.h"

#include <atomic>
#include <exception>
#include <fstream>
#include <functional>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>

#include "profile_shared.h"
#include "script_api.h"

namespace uht::hpl3 {
namespace {

namespace log = cameraunlock::logging;

// The engine's listing writer takes an MSVC std::wstring. It is laid out here by
// hand so that the layout does not follow this build's iterator debugging. A
// capacity of 8 or more tells the engine to read the characters through the
// pointer.
struct MsvcWString {
    const wchar_t* ptr;
    std::uintptr_t unused;
    std::size_t size;
    std::size_t capacity;
};

std::string DeleteFailed(const std::wstring& path, DWORD error) {
    return "could not delete " + profile::Narrow(path) + " (error " + std::to_string(error) + ")";
}

std::string WriteListing(const ListingWriter& w, std::uintptr_t docs, const std::wstring& path) {
    if (!DeleteFileW(path.c_str())) {
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND) throw std::runtime_error(DeleteFailed(path, error));
    }
    const MsvcWString arg{path.c_str(), 0, path.size(), path.size()};
    reinterpret_cast<void(__fastcall*)(std::uintptr_t, const MsvcWString*)>(w.writer)(docs, &arg);
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("the game wrote no script API listing to " + profile::Narrow(path));
    std::stringstream text;
    text << in.rdbuf();
    in.close();
    if (!DeleteFileW(path.c_str())) throw std::runtime_error(DeleteFailed(path, GetLastError()));
    return text.str();
}

// The process's largest visible top-level window, minimised or not: the game's.
HWND GameWindow() {
    struct Search {
        DWORD pid;
        HWND best;
        LONG area;
    } search{GetCurrentProcessId(), nullptr, -1};
    EnumWindows(
        [](HWND window, LPARAM param) -> BOOL {
            auto& s = *reinterpret_cast<Search*>(param);
            DWORD owner = 0;
            GetWindowThreadProcessId(window, &owner);
            RECT r{};
            if (owner != s.pid || !IsWindowVisible(window) || !GetWindowRect(window, &r)) return TRUE;
            const LONG area = (r.right - r.left) * (r.bottom - r.top);
            if (area > s.area) s.best = window, s.area = area;
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&search));
    return search.best;
}

// One job at a time for the game's window thread, run from its message pump.
struct WindowCall {
    enum State { Idle, Waiting, Running };
    std::atomic<int> state{Idle};
    const std::function<void()>* job = nullptr;
    std::exception_ptr error;
    HANDLE done = nullptr;
};
WindowCall g_call;

LRESULT CALLBACK OnGetMessage(int code, WPARAM wParam, LPARAM lParam) {
    int waiting = WindowCall::Waiting;
    if (code == HC_ACTION && g_call.state.compare_exchange_strong(waiting, WindowCall::Running)) {
        try {
            (*g_call.job)();
        } catch (...) {
            g_call.error = std::current_exception();
        }
        SetEvent(g_call.done);
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

// Runs `job` on the thread that owns `window`, the next time that thread takes
// a message, and waits for it. False when the thread took none by `deadline`;
// the job has not run then.
bool OnWindowThread(HWND window, HMODULE self, const std::function<void()>& job,
                    std::chrono::steady_clock::time_point deadline) {
    if (!g_call.done && !(g_call.done = CreateEventW(nullptr, TRUE, FALSE, nullptr)))
        throw std::runtime_error("could not create an event (error " + std::to_string(GetLastError()) + ")");
    const HHOOK hook = SetWindowsHookExW(WH_GETMESSAGE, &OnGetMessage, self, GetWindowThreadProcessId(window, nullptr));
    if (!hook) throw std::runtime_error("could not hook the game window's messages (error " + std::to_string(GetLastError()) + ")");
    g_call.job = &job;
    g_call.error = nullptr;
    ResetEvent(g_call.done);
    g_call.state = WindowCall::Waiting;
    // The posted message wakes a thread that is waiting for one.
    DWORD postError = 0;
    while (WaitForSingleObject(g_call.done, 0) != WAIT_OBJECT_0 && std::chrono::steady_clock::now() < deadline) {
        if (!PostMessageW(window, WM_NULL, 0, 0)) {
            postError = GetLastError();
            break;
        }
        WaitForSingleObject(g_call.done, 500);
    }
    UnhookWindowsHookEx(hook);
    int waiting = WindowCall::Waiting;
    if (g_call.state.compare_exchange_strong(waiting, WindowCall::Idle)) {
        if (postError) throw std::runtime_error("could not post to the game window (error " + std::to_string(postError) + ")");
        return false;
    }
    WaitForSingleObject(g_call.done, INFINITE);
    g_call.state = WindowCall::Idle;
    if (g_call.error) std::rethrow_exception(g_call.error);
    return true;
}

}  // namespace

LiveDiscovery DiscoverFromListing(HMODULE self, const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code,
                                  const ListingWriter& writer, const RegistrationScan& scan, std::chrono::seconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    wchar_t temp[MAX_PATH + 1];
    if (!GetTempPathW(MAX_PATH + 1, temp)) throw std::runtime_error("no temporary directory");
    const std::wstring path = std::wstring(temp) + L"uht_hps_api_" + std::to_wstring(GetCurrentProcessId()) + L".hps";
    std::optional<Registry> registry;
    std::optional<Result> result;
    std::string listing, previous, why = "the game showed no window", waitingFor;
    DWORD loggedThread = 0;
    for (;;) {
        if (const HWND window = GameWindow()) {
            const DWORD thread = GetWindowThreadProcessId(window, nullptr);
            if (thread != loggedThread) log::Line("discovery: the listing is written on the game window's thread %lu", thread);
            loggedThread = thread;
            previous = std::move(listing);
            listing.clear();
            const std::function<void()> write = [&] {
                const auto p0 = *reinterpret_cast<const std::uintptr_t*>(writer.global);
                const auto p1 = p0 ? *reinterpret_cast<const std::uintptr_t*>(p0) : 0;
                const auto docs = p1 ? *reinterpret_cast<const std::uintptr_t*>(p1 + writer.offset) : 0;
                if (docs) listing = WriteListing(writer, docs, path);
            };
            if (OnWindowThread(window, self, write, deadline)) {
                why = "the game has no script documentation object yet";
                if (!listing.empty()) {
                    // `result` was found from `previous`, and discovery reads only code.
                    if (result && result->found && listing == previous) break;
                    registry.emplace(RegistrationScan(scan), ParseScriptApi(listing));
                    result = Discover(mem, module, code, *registry);
                    why = result->found ? "the listing is still changing" : result->why;
                }
            } else {
                why = "the game window's thread took no message";
            }
        }
        if (std::chrono::steady_clock::now() > deadline) {
            if (result)
                for (const std::string& n : result->notes) log::Line("discovery: %s", n.c_str());
            log::Line("discovery: stopped after %lld s: %s", static_cast<long long>(timeout.count()), why.c_str());
            throw std::runtime_error("HPL3 discovery failed");
        }
        if (why != waitingFor) log::Line("discovery: not yet, %zu-byte listing: %s", listing.size(), why.c_str());
        waitingFor = why;
        Sleep(1000);
    }
    return {std::move(*registry), std::move(*result), listing.size()};
}

}  // namespace uht::hpl3
