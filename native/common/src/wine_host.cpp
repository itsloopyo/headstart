// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "wine_host.h"

#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace uht::wine_host {

namespace {

// FILETIME ticks from 1601 to the Unix epoch.
constexpr unsigned long long kUnixEpochTicks = 116444736000000000ULL;
// Linux reports start times in clock ticks of USER_HZ, which is 100 on every architecture
// Wine runs games on.
constexpr unsigned long long kUserHz = 100;

template <typename F>
F Export(HMODULE module, const char* name) {
    return module ? reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(module, name))) : nullptr;
}

std::wstring Variable(const wchar_t* name) {
    const DWORD size = GetEnvironmentVariableW(name, nullptr, 0);
    if (size == 0) return {};
    std::wstring value(size, L'\0');
    const DWORD length = GetEnvironmentVariableW(name, value.data(), size);
    if (length >= size) return {};
    value.resize(length);
    return value;
}

bool IsUnixAbsolute(const std::wstring& p) { return !p.empty() && p[0] == L'/'; }

// A Unix path as Wine shows it here, through the drive that maps it, or empty.
std::wstring DosPath(const std::wstring& unix_path) {
    using GetDosFileName = WCHAR*(__cdecl*)(const char*);
    const auto convert = Export<GetDosFileName>(GetModuleHandleW(L"kernel32.dll"), "wine_get_dos_file_name");
    if (!convert) return {};
    // Wine decodes the Unix environment as UTF-8, so this is the inverse.
    const int n = WideCharToMultiByte(CP_UTF8, 0, unix_path.data(), static_cast<int>(unix_path.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string bytes(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, unix_path.data(), static_cast<int>(unix_path.size()), bytes.data(), n, nullptr, nullptr);
    WCHAR* dos = convert(bytes.c_str());
    if (!dos) return {};
    std::wstring out(dos);
    HeapFree(GetProcessHeap(), 0, dos);
    // \\?\unix\... is a path no drive maps.
    const bool drive = out.size() >= 3 && out[1] == L':' && out[2] == L'\\';
    return drive ? out : std::wstring();
}

// The host's XDG folder: the WINE_HOST_ spelling of `xdg` Wine gives a Windows program when the
// Unix one is set and absolute, else ~/`fallback`.
std::wstring HostFolder(const wchar_t* xdg, const wchar_t* fallback) {
    std::wstring unix_path = Variable((std::wstring(L"WINE_HOST_") + xdg).c_str());
    if (!IsUnixAbsolute(unix_path)) {
        const std::wstring home = Variable(L"WINE_HOST_HOME");
        if (!IsUnixAbsolute(home)) return {};
        unix_path = home;
        while (unix_path.size() > 1 && unix_path.back() == L'/') unix_path.pop_back();
        unix_path += fallback;
    }
    while (unix_path.size() > 1 && unix_path.back() == L'/') unix_path.pop_back();
    return DosPath(unix_path);
}

// A whole file of the Unix side's /proc, through the drive that maps /.
std::string ReadProc(const std::wstring& root, const wchar_t* path) {
    std::ifstream in(root + path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read /proc through Wine");
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// The drive that maps / (Z: in a default prefix), as "Z:".
std::wstring RootDrive() {
    std::wstring root = DosPath(L"/");
    if (root.empty()) throw std::runtime_error("no drive maps the Unix root in this Wine prefix");
    while (!root.empty() && root.back() == L'\\') root.pop_back();
    return root;
}

// The fields of /proc/<pid>/stat after the command name, which may hold spaces and brackets.
std::vector<std::string> StatFields(const std::string& stat) {
    const std::size_t close = stat.rfind(')');
    if (close == std::string::npos) throw std::runtime_error("process stat has no command name");
    std::istringstream rest(stat.substr(close + 1));
    std::vector<std::string> fields;
    for (std::string f; rest >> f;) fields.push_back(f);
    return fields;
}

}  // namespace

std::optional<std::string> HostSystem() {
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!Export<const char*(__cdecl*)()>(ntdll, "wine_get_version")) return std::nullopt;
    using GetHostVersion = void(__cdecl*)(const char**, const char**);
    const auto host = Export<GetHostVersion>(ntdll, "wine_get_host_version");
    if (!host) return std::string();
    const char* sysname = nullptr;
    const char* release = nullptr;
    host(&sysname, &release);
    return std::string(sysname ? sysname : "");
}

std::string DataDirLine(const std::string& bytes) {
    if (bytes.empty() || bytes[0] != '/' || HostSystem() != std::optional<std::string>("Linux")) return bytes;
    std::string line = bytes;
    std::string end;
    if (line.size() >= 2 && line.compare(line.size() - 2, 2, "\r\n") == 0) {
        end = "\r\n";
        line.resize(line.size() - 2);
    } else if (!line.empty() && line.back() == '\n') {
        end = "\n";
        line.pop_back();
    }
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, line.data(), static_cast<int>(line.size()), nullptr, 0);
    if (n <= 0) return bytes;
    std::wstring wide(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, line.data(), static_cast<int>(line.size()), wide.data(), n);
    const std::wstring dos = DosPath(wide);
    // A folder no drive maps stays a Unix path, which the reader refuses as relative.
    if (dos.empty()) return bytes;
    const int m = WideCharToMultiByte(CP_UTF8, 0, dos.data(), static_cast<int>(dos.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(m), '\0');
    WideCharToMultiByte(CP_UTF8, 0, dos.data(), static_cast<int>(dos.size()), out.data(), m, nullptr, nullptr);
    return out + end;
}

std::optional<HostFolders> Folders() {
    if (HostSystem() != std::optional<std::string>("Linux")) return std::nullopt;
    HostFolders f{HostFolder(L"XDG_CONFIG_HOME", L"/.config"), HostFolder(L"XDG_DATA_HOME", L"/.local/share")};
    if (f.roaming.empty() || f.local.empty()) return std::nullopt;
    return f;
}

std::optional<unsigned long> FilePid() {
    if (HostSystem() != std::optional<std::string>("Linux")) return GetCurrentProcessId();
    // Wine opens /proc/self through wineserver, so it names the server. Proton 11 exposes
    // the game's Unix pid through ProcessWineUnixPid (Wine's winternl.h).
    constexpr ULONG processWineUnixPid = 1101;
    using Query = LONG(NTAPI*)(HANDLE, ULONG, void*, ULONG, ULONG*);
    const auto query = Export<Query>(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess");
    int pid = 0;
    const LONG status = query(GetCurrentProcess(), processWineUnixPid, &pid, sizeof(pid), nullptr);
    constexpr LONG invalidInfoClass = static_cast<LONG>(0xc0000003), notImplemented = static_cast<LONG>(0xc0000002);
    if (status == invalidInfoClass || status == notImplemented) return std::nullopt;
    if (status != 0 || pid <= 0)
        throw std::runtime_error("ProcessWineUnixPid returned status " + std::to_string(status) + ", pid " + std::to_string(pid));
    return static_cast<unsigned long>(pid);
}

unsigned long long Started(unsigned long pid) {
    if (HostSystem() == std::optional<std::string>("Linux")) {
        const std::wstring root = RootDrive();
        const std::wstring path = L"\\proc\\" + std::to_wstring(pid) + L"\\stat";
        const std::vector<std::string> fields = StatFields(ReadProc(root, path.c_str()));
        if (fields.size() < 20) throw std::runtime_error("process stat is cut short");
        const unsigned long long start_ticks = std::stoull(fields[19]);
        const std::string stat = ReadProc(root, L"\\proc\\stat");
        const std::size_t at = stat.find("\nbtime ");
        if (at == std::string::npos) throw std::runtime_error("/proc/stat has no btime");
        const unsigned long long boot = std::stoull(stat.substr(at + 7));
        return kUnixEpochTicks + boot * 10000000ULL + start_ticks * (10000000ULL / kUserHz);
    }
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
        throw std::runtime_error("GetProcessTimes failed (error " + std::to_string(GetLastError()) + ")");
    return (static_cast<unsigned long long>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
}

}  // namespace uht::wine_host
