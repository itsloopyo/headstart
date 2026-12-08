// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "anticheat_guard.h"

#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <winternl.h>

#include <cstddef>
#include <cstring>

#include <algorithm>
#include <atomic>
#include <memory>
#include <stdexcept>
#include <thread>

#include <cameraunlock/logging/file_log.h>

#include "pose_applier.h"

namespace uht::anticheat {
namespace {

namespace log = ::cameraunlock::logging;

bool StartsWith(const std::string& s, const char* prefix) {
    const std::size_t n = std::char_traits<char>::length(prefix);
    return s.size() >= n && _strnicmp(s.c_str(), prefix, n) == 0;
}

bool EndsWith(const std::string& s, const char* suffix) {
    const std::size_t n = std::char_traits<char>::length(suffix);
    return s.size() >= n && _stricmp(s.c_str() + s.size() - n, suffix) == 0;
}

bool Same(const std::string& a, const char* b) { return _stricmp(a.c_str(), b) == 0; }

std::string Narrow(const wchar_t* w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string out(static_cast<std::size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out.data(), n, nullptr, nullptr);
    return out;
}

std::string FileName(const std::string& path) {
    const std::size_t cut = path.find_last_of("\\/");
    return cut == std::string::npos ? path : path.substr(cut + 1);
}

[[noreturn]] void Fail(const std::string& what) {
    throw std::runtime_error(what + " failed (Windows error " + std::to_string(GetLastError()) + ")");
}

struct Closer {
    void operator()(HANDLE h) const { CloseHandle(h); }
};
using Handle = std::unique_ptr<void, Closer>;

struct ServiceCloser {
    void operator()(SC_HANDLE h) const { CloseServiceHandle(h); }
};
using ServiceHandle = std::unique_ptr<std::remove_pointer_t<SC_HANDLE>, ServiceCloser>;

ULONGLONG Created(HANDLE process, const char* what) {
    FILETIME creation{}, exit{}, kernel{}, user{};
    if (!GetProcessTimes(process, &creation, &exit, &kernel, &user)) Fail(std::string("GetProcessTimes(") + what + ")");
    return (static_cast<ULONGLONG>(creation.dwHighDateTime) << 32) | creation.dwLowDateTime;
}

std::vector<std::string> Modules() {
    const HANDLE self = GetCurrentProcess();
    std::vector<HMODULE> mods(256);
    for (;;) {
        DWORD needed = 0;
        if (!K32EnumProcessModulesEx(self, mods.data(), static_cast<DWORD>(mods.size() * sizeof(HMODULE)), &needed, LIST_MODULES_ALL))
            Fail("EnumProcessModulesEx");
        if (needed <= mods.size() * sizeof(HMODULE)) {
            mods.resize(needed / sizeof(HMODULE));
            break;
        }
        mods.resize(needed / sizeof(HMODULE) + 16);
    }
    std::vector<std::string> out;
    for (HMODULE m : mods) {
        wchar_t name[MAX_PATH];
        // A module unloaded since the list was taken has no name; it is gone.
        if (K32GetModuleBaseNameW(self, m, name, MAX_PATH)) out.push_back(Narrow(name));
    }
    // The game's own executable is always loaded: a list without it was not read.
    if (out.empty() || mods.empty() || mods.front() != GetModuleHandleW(nullptr)) throw std::runtime_error("the module list did not read whole");
    return out;
}

Handle ProcessSnapshot() {
    Handle snap(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (snap.get() == INVALID_HANDLE_VALUE) {
        snap.release();
        Fail("CreateToolhelp32Snapshot(processes)");
    }
    return snap;
}

std::vector<std::string> Processes() {
    const Handle snap = ProcessSnapshot();
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    std::vector<std::string> out;
    if (!Process32FirstW(snap.get(), &entry)) Fail("Process32FirstW");
    do out.push_back(Narrow(entry.szExeFile));
    while (Process32NextW(snap.get(), &entry));
    // A walk cut short by anything but the list's end would leave a process unchecked.
    if (GetLastError() != ERROR_NO_MORE_FILES) Fail("Process32NextW");
    return out;
}

// Not through EnumDeviceDrivers: since Windows 11 24H2 it hands a process without the debug
// privilege a zero for every driver's address, and GetDeviceDriverBaseName names
// ntoskrnl.exe for a zero, so that list names no driver. The system's module list still
// carries every name.
std::vector<std::string> Drivers() {
    constexpr ULONG kSystemModuleInformation = 11;
    constexpr NTSTATUS kInfoLengthMismatch = static_cast<NTSTATUS>(0xC0000004L);
    // Pointer-sized elements, so the list is aligned for the pointers it holds.
    std::vector<void*> list;
    for (;;) {
        ULONG bytes = 0;
        const ULONG size = static_cast<ULONG>(list.size() * sizeof(void*));
        const NTSTATUS status =
            NtQuerySystemInformation(static_cast<SYSTEM_INFORMATION_CLASS>(kSystemModuleInformation), list.data(), size, &bytes);
        if (status == kInfoLengthMismatch) {
            // Room for the drivers loaded between this call and the next, and always more
            // than before, so a size that comes back no larger cannot spin this.
            list.resize((std::max)(static_cast<std::size_t>(bytes / sizeof(void*)), list.size() * 2) + 1024);
            continue;
        }
        if (status < 0) throw std::runtime_error("NtQuerySystemInformation(modules) failed with status " + std::to_string(status));
        const auto* read = reinterpret_cast<const unsigned char*>(list.data());
        return DriverNames(std::vector<unsigned char>(read, read + (bytes < size ? bytes : size)));
    }
}

}  // namespace

std::vector<std::string> DriverNames(const std::vector<unsigned char>& list) {
    // RTL_PROCESS_MODULE_INFORMATION and RTL_PROCESS_MODULES.
    struct Module {
        HANDLE section;
        PVOID mapped;
        PVOID base;
        ULONG size;
        ULONG flags;
        USHORT loadOrder;
        USHORT initOrder;
        USHORT loadCount;
        USHORT nameOffset;
        UCHAR path[256];
    };
    struct Modules {
        ULONG count;
        Module modules[1];
    };
    const auto unread = [](const char* why) { return std::runtime_error(std::string("the driver list did not read: ") + why); };
    ULONG count = 0;
    if (list.size() < sizeof(count)) throw unread("it is cut short");
    std::memcpy(&count, list.data(), sizeof(count));
    // Windows always has drivers loaded.
    if (count == 0) throw unread("it names no driver");
    std::vector<std::string> out;
    for (std::size_t n = 0; n < count; ++n) {
        const std::size_t at = offsetof(Modules, modules) + n * sizeof(Module);
        if (at + sizeof(Module) > list.size()) throw unread("it is cut short");
        Module m;
        std::memcpy(&m, list.data() + at, sizeof(m));
        const std::size_t length = strnlen(reinterpret_cast<const char*>(m.path), sizeof(m.path));
        if (m.nameOffset >= length) throw unread("a driver in it has no name");
        out.emplace_back(reinterpret_cast<const char*>(m.path) + m.nameOffset, length - m.nameOffset);
    }
    return out;
}

namespace {

DWORD ParentProcessId() {
    const DWORD self = GetCurrentProcessId();
    const Handle snap = ProcessSnapshot();
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL ok = Process32FirstW(snap.get(), &entry); ok; ok = Process32NextW(snap.get(), &entry))
        if (entry.th32ProcessID == self) return entry.th32ParentProcessID;
    if (GetLastError() != ERROR_NO_MORE_FILES) Fail("Process32NextW");
    throw std::runtime_error("this process is not in the process list");
}

std::string Parent() {
    const DWORD parent = ParentProcessId();
    const Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, parent));
    if (!process) {
        if (GetLastError() == ERROR_INVALID_PARAMETER) return {};  // it has exited
        Fail("OpenProcess(parent " + std::to_string(parent) + ")");
    }
    // A process id passes to a later process once its owner exits.
    if (Created(process.get(), "parent") > Created(GetCurrentProcess(), "this process")) return {};
    std::wstring path(32768, L'\0');
    DWORD len = static_cast<DWORD>(path.size());
    if (!QueryFullProcessImageNameW(process.get(), 0, path.data(), &len)) Fail("QueryFullProcessImageNameW(parent)");
    path.resize(len);
    return FileName(Narrow(path.c_str()));
}

std::vector<std::pair<std::string, Service>> Services() {
    const ServiceHandle scm(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    if (!scm) Fail("OpenSCManagerW");
    std::vector<std::pair<std::string, Service>> out;
    for (const auto& [name, ac] : kServices) {
        std::wstring wide(name, name + std::char_traits<char>::length(name));
        const ServiceHandle s(OpenServiceW(scm.get(), wide.c_str(), SERVICE_QUERY_STATUS));
        if (!s) {
            if (GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST) {
                out.emplace_back(name, Service::NotInstalled);
                continue;
            }
            Fail(std::string("OpenServiceW(") + name + ")");
        }
        SERVICE_STATUS status{};
        if (!QueryServiceStatus(s.get(), &status)) Fail(std::string("QueryServiceStatus(") + name + ")");
        out.emplace_back(name, status.dwCurrentState == SERVICE_STOPPED ? Service::Stopped : Service::NotStopped);
    }
    return out;
}

constexpr const char* kPlay = "Start it with Headstart's Play, which starts it without its anti-cheat";

std::atomic<bool> g_armed{false};

// How often the watch looks, how soon it looks again after a read that failed, and how many
// failed reads in a row count as anti-cheat.
constexpr DWORD kWatchEveryMs = 2000;
constexpr DWORD kWatchAgainMs = 200;
constexpr int kFailedReadsToStop = 3;

std::string CouldNotCheck(const std::exception& e) {
    return std::string("the backend could not check the game for running anti-cheat (") + e.what() + ")";
}

void Watch() {
    int failed = 0;
    for (;;) {
        Sleep(failed ? kWatchAgainMs : kWatchEveryMs);
        std::string why;
        try {
            why = Running(Read(false));
            failed = 0;
        } catch (const std::exception& e) {
            // A read can fail while the game loads a module; three in a row is a reason.
            if (++failed < kFailedReadsToStop) continue;
            why = CouldNotCheck(e);
        }
        if (!why.empty()) {
            view::StopForAntiCheat();
            log::Line("anti-cheat: %s. Head tracking is off for the rest of this run of the game; the game's own view is left as it is",
                      why.c_str());
            return;
        }
    }
}

}  // namespace

std::string StartedWithoutSkips() {
    char value[MAX_PATH];
    const DWORD n = GetEnvironmentVariableA(kStartedWithoutEnv, value, MAX_PATH);
    return n > 0 && n < MAX_PATH ? std::string(value, n) : std::string();
}

bool StartedWithout() { return GetEnvironmentVariableA(kStartedWithoutEnv, nullptr, 0) > 0; }

std::string DriverAntiCheat(const std::string& name) {
    if (StartsWith(name, "EasyAntiCheat")) return "Easy Anti-Cheat";
    if (StartsWith(name, "BEDaisy") || StartsWith(name, "BattlEye")) return "BattlEye";
    return {};
}

std::string ModuleAntiCheat(const std::string& name) {
    if (StartsWith(name, "EasyAntiCheat")) return "Easy Anti-Cheat";
    if (StartsWith(name, "BEClient") || StartsWith(name, "BattlEye")) return "BattlEye";
    return {};
}

std::string LauncherAntiCheat(const std::string& name) {
    if (Same(name, "start_protected_game.exe") || StartsWith(name, "EasyAntiCheat")) return "Easy Anti-Cheat";
    if (StartsWith(name, "BEService") || StartsWith(name, "BattlEye") || EndsWith(name, "_BE.exe")) return "BattlEye";
    return {};
}

std::string Running(const Facts& facts) {
    for (const std::string& m : facts.modules)
        if (const std::string ac = ModuleAntiCheat(m); !ac.empty())
            return ac + " is loaded in the game (" + m + "), so head tracking does not run in it";
    for (const std::string& p : facts.processes)
        if (const std::string ac = LauncherAntiCheat(p); !ac.empty())
            return ac + " is running (" + p + "), so head tracking does not run in the game";
    for (const std::string& d : facts.drivers)
        if (const std::string ac = DriverAntiCheat(d); !ac.empty())
            return ac + "'s driver " + d + " is loaded, so head tracking does not run in the game";
    for (const auto& [name, state] : facts.services) {
        if (state != Service::NotStopped) continue;
        std::string ac = "anti-cheat";
        for (const auto& [n, a] : kServices)
            if (name == n) ac = a;
        return ac + "'s service " + name + " is running, so head tracking does not run in the game";
    }
    return {};
}

std::string Problem(const Facts& facts, const std::string& skips) {
    if (std::string why = Running(facts); !why.empty()) return why;
    if (facts.parent.empty()) return std::string("nothing tells what started the game: whatever did has closed. ") + kPlay;
    if (_stricmp(facts.parent.c_str(), skips.c_str()) == 0)
        return "the game was started by " + facts.parent + ", its anti-cheat launcher. " + kPlay;
    if (const std::string ac = LauncherAntiCheat(facts.parent); !ac.empty())
        return "the game was started by " + facts.parent + ", which starts " + ac + ". " + kPlay;
    if (!Same(facts.parent, "headstart.exe") && !Same(facts.parent, "headstart-cli.exe"))
        return "the game was started by " + facts.parent + ", not by Headstart's Play. " + kPlay;
    return {};
}

Facts Read(bool withParent) {
    Facts f;
    f.modules = Modules();
    if (withParent) f.parent = Parent();
    f.processes = Processes();
    f.drivers = Drivers();
    f.services = Services();
    return f;
}

std::string Arm(const std::string& exe, const std::string& skips) {
    wchar_t self[MAX_PATH * 4];
    const DWORD n = GetModuleFileNameW(nullptr, self, static_cast<DWORD>(std::size(self)));
    if (n == 0 || n >= std::size(self)) return "the backend could not read which executable the game is";
    const std::string running = FileName(Narrow(self));
    if (_stricmp(running.c_str(), exe.c_str()) != 0)
        return "the profile's start without anti-cheat is for " + exe + ", and this game is " + running;
    if (_stricmp(StartedWithoutSkips().c_str(), skips.c_str()) != 0)
        return std::string("the game was not started by Headstart's Play (it has no ") + kStartedWithoutEnv + "=" + skips + "). " + kPlay;
    std::string why;
    try {
        why = Problem(Read(true), skips);
    } catch (const std::exception& e) {
        why = CouldNotCheck(e);
    }
    if (!why.empty()) return why;
    if (!g_armed.exchange(true)) std::thread(Watch).detach();
    log::Line("anti-cheat: none running, and Headstart started the game without its launcher (%s); checking again every 2 s",
              skips.c_str());
    return {};
}

}  // namespace uht::anticheat
