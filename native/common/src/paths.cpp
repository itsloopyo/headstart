// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "paths.h"

#ifdef _WIN32
#include "wine_host.h"

#include <ShlObj.h>
#else
#include <cstdlib>
#endif

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string_view>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>
#include <cameraunlock/os/win32.h>

namespace uht::paths {

namespace {

namespace log = cameraunlock::logging;

#ifdef _WIN32
constexpr wchar_t kSlash[] = L"\\";
constexpr wchar_t kSlashes[] = L"\\/";

std::wstring KnownFolder(REFKNOWNFOLDERID id, const char* name) {
    PWSTR path = nullptr;
    const HRESULT hr = SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &path);
    if (FAILED(hr)) {
        CoTaskMemFree(path);
        char code[9];
        std::snprintf(code, sizeof code, "%08lX", static_cast<unsigned long>(hr));
        throw std::runtime_error(std::string("Windows gave no ") + name + " folder (SHGetKnownFolderPath 0x" + code + ")");
    }
    std::wstring out(path);
    CoTaskMemFree(path);
    return out;
}

std::wstring DllPath(Module self) { return cameraunlock::os::ModuleFilePath(self); }
std::wstring ExePath() { return cameraunlock::os::ModuleFilePath(nullptr); }
#else
constexpr wchar_t kSlash[] = L"/";
constexpr wchar_t kSlashes[] = L"/";

// $`variable`, or ~/`fallback` where it is unset or not absolute, as the dirs crate reads them.
std::wstring XdgFolder(const char* variable, const char* fallback) {
    std::string folder;
    if (const char* set = std::getenv(variable); set && *set == '/') {
        folder = set;
    } else {
        const char* home = std::getenv("HOME");
        if (!home || *home != '/') throw std::runtime_error(std::string("neither ") + variable + " nor HOME names a folder");
        folder = std::string(home) + "/" + fallback;
    }
    while (folder.size() > 1 && folder.back() == '/') folder.pop_back();
    return cameraunlock::os::WideFromUtf8(folder);
}

std::wstring DllPath(Module) { return cameraunlock::os::SelfModulePath(); }
std::wstring ExePath() { return cameraunlock::os::HostExePath(); }
#endif

std::string Narrow(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

bool Widen(const std::string& s, std::wstring& out) {
    if (s.empty()) {
        out.clear();
        return true;
    }
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return false;
    out.assign(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), out.data(), n);
    return true;
}

// A drive path (C:\x) or a UNC path (\\server\share), or on Linux a path from /.
bool IsAbsolute(const std::wstring& p) {
#ifdef _WIN32
    const bool drive = p.size() >= 3 && ((p[0] >= L'A' && p[0] <= L'Z') || (p[0] >= L'a' && p[0] <= L'z')) && p[1] == L':' &&
                       (p[2] == L'\\' || p[2] == L'/');
    return drive || p.rfind(L"\\\\", 0) == 0;
#else
    return p[0] == L'/';
#endif
}

std::wstring Under(const std::wstring& known, const wchar_t* name) { return known + kSlash + kBundleId + kSlash + name; }
std::wstring Games(const Known& k) { return Under(k.roaming, L"games"); }
std::wstring Logs(const Known& k) { return Under(k.local, L"logs"); }
std::wstring Orders(const Known& k) { return Under(k.local, L"orders"); }

const char* Why(Refused why) {
    switch (why) {
        case Refused::kRelative: return "it names a relative path; it must name an absolute folder";
        case Refused::kEmpty: return "it is empty; it must hold one line naming an absolute folder";
        case Refused::kLines: return "it has more than one line; it must hold one line naming an absolute folder";
        case Refused::kBom: return "it starts with a byte order mark; it must be UTF-8 without one";
        case Refused::kNotUtf8: return "it is not UTF-8 text";
        case Refused::kControl: return "its folder holds a control character (a NUL, a tab or the like)";
        case Refused::kNone: break;
    }
    return "it is read";
}

// Unicode Cc, which Rust's char::is_control names too.
bool HasControl(const std::wstring& s) {
    for (const wchar_t c : s)
        if (c < 0x20 || (c >= 0x7F && c <= 0x9F)) return true;
    return false;
}

}  // namespace

Known FromOs() {
#ifdef _WIN32
    // Headstart on Linux runs natively and keeps the games' files in the host's folders, not
    // in each game's Wine prefix.
    if (const auto host = wine_host::Folders()) return Known{host->roaming, host->local};
    return Known{KnownFolder(FOLDERID_RoamingAppData, "roaming app data"), KnownFolder(FOLDERID_LocalAppData, "local app data")};
#else
    return Known{XdgFolder("XDG_CONFIG_HOME", ".config"), XdgFolder("XDG_DATA_HOME", ".local/share")};
#endif
}

const char* RefusedWord(Refused why) {
    switch (why) {
        case Refused::kRelative: return "relative";
        case Refused::kEmpty: return "empty";
        case Refused::kLines: return "lines";
        case Refused::kBom: return "bom";
        case Refused::kNotUtf8: return "utf8";
        case Refused::kControl: return "control";
        case Refused::kNone: break;
    }
    return "";
}

Refused ReadDataDir(const std::string& bytes, std::wstring& folder) {
    if (bytes.rfind("\xEF\xBB\xBF", 0) == 0) return Refused::kBom;
    std::string line = bytes;
    if (line.size() >= 2 && line.compare(line.size() - 2, 2, "\r\n") == 0)
        line.resize(line.size() - 2);
    else if (!line.empty() && line.back() == '\n')
        line.pop_back();
    if (line.find_first_of("\r\n") != std::string::npos) return Refused::kLines;
    if (line.empty()) return Refused::kEmpty;
    std::wstring wide;
    if (!Widen(line, wide)) return Refused::kNotUtf8;
    if (HasControl(wide)) return Refused::kControl;
    if (!IsAbsolute(wide)) return Refused::kRelative;
#ifdef _WIN32
    constexpr std::size_t kRoot = 3;
#else
    constexpr std::size_t kRoot = 1;
#endif
    while (wide.size() > kRoot && std::wstring_view(kSlashes).find(wide.back()) != std::wstring_view::npos) wide.pop_back();
    folder = wide;
    return Refused::kNone;
}

std::wstring Place::Settings(const std::wstring& exeStem) const {
    if (dataDir) return folder + kSlash + L"UniversalHeadTracking." + exeStem + L".ini";
    return Games(known) + kSlash + exeStem + L".ini";
}

std::wstring Place::Log(const std::wstring& exeStem, const std::wstring& pidSuffix) const {
    if (dataDir) return folder + kSlash + L"UniversalHeadTracking." + exeStem + pidSuffix + L".log";
    return Logs(known) + kSlash + exeStem + pidSuffix + L".log";
}

std::wstring Place::Order(unsigned long pid) const {
    if (dataDir) return folder + kSlash + L"UniversalHeadTracking." + std::to_wstring(pid) + L".order.toml";
    return Orders(known) + kSlash + std::to_wstring(pid) + L".toml";
}

std::string Place::Describe() const {
    if (dataDir) return "files: settings and log in " + Narrow(folder) + ", which " + Narrow(file) + " names";
    return "files: settings in " + Narrow(Games(known)) + " and log in " + Narrow(Logs(known)) +
           ", HeadStart's app data folders, since no " + Narrow(kDataDirFile) + " is beside the backend";
}

void Place::MakeFolders() const {
    const std::wstring folders[] = {dataDir ? folder : Games(known), dataDir ? folder : Logs(known)};
    for (const std::wstring& f : folders) {
        std::error_code e;
        std::filesystem::create_directories(f, e);
        if (e) throw std::runtime_error("the folder " + Narrow(f) + " could not be made: " + e.message());
        const bool isFolder = std::filesystem::is_directory(f, e);
        if (e) throw std::runtime_error("the folder " + Narrow(f) + " could not be read after it was made: " + e.message());
        if (!isFolder) throw std::runtime_error("the folder " + Narrow(f) + " could not be made: a file stands in its place");
    }
}

Place ForDll(const std::wstring& dll, const Known& known) {
    const std::size_t cut = dll.find_last_of(kSlashes);
    if (cut == std::wstring::npos) throw std::runtime_error("the backend's path " + Narrow(dll) + " has no folder");
    return ForFolder(dll.substr(0, cut), known);
}

Place ForFolder(const std::wstring& dir, const Known& known) {
    const std::wstring file = dir + kSlash + kDataDirFile;
    Place place;
    place.known = known;
    std::ifstream in(std::filesystem::path(file), std::ios::binary);
    if (!in) {
        const DWORD attributes = GetFileAttributesW(file.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND) return place;
        throw std::runtime_error(Narrow(file) + " could not be read");
    }
    std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
#ifdef _WIN32
    // Headstart on Linux names a Unix folder, which Wine shows under a drive letter.
    bytes = wine_host::DataDirLine(bytes);
#endif
    std::wstring folder;
    const Refused why = ReadDataDir(bytes, folder);
    if (why != Refused::kNone) throw std::runtime_error(Narrow(file) + " is refused: " + Why(why));
    place.dataDir = true;
    place.file = file;
    place.folder = folder;
    return place;
}

Place ForModule(Module self) {
    const std::wstring dll = DllPath(self);
    if (dll.empty()) throw std::runtime_error("the backend's own path could not be read");
    Place place = ForDll(dll, FromOs());
    place.MakeFolders();
    return place;
}

std::wstring StemOf(const std::wstring& exeName) {
    std::wstring stem = exeName.substr(exeName.find_last_of(kSlashes) + 1);
    if (const std::size_t dot = stem.find_last_of(L'.'); dot != std::wstring::npos) stem.resize(dot);
    return stem;
}

std::wstring ExeStem() {
    const std::wstring exe = ExePath();
    if (exe.empty()) throw std::runtime_error("this process's exe path could not be read");
    return StemOf(exe);
}

std::string Utf8(const std::wstring& w) { return Narrow(w); }

void DebugFatal(const std::string& what) {
    const std::string line = "UniversalHeadTracking FATAL: " + what + "\n";
#ifdef _WIN32
    OutputDebugStringA(line.c_str());
#else
    std::fputs(line.c_str(), stderr);
#endif
}

bool OpenGameLog(Module self) {
    try {
        const Place place = ForModule(self);
        const std::wstring path = place.Log(ExeStem(), L"");
        log::Open(path);
        if (!log::IsOpen()) {
            DebugFatal("the log " + Narrow(path) + " could not be opened (" + place.Describe() + "); the backend does not run");
            return false;
        }
        log::Line("%s", place.Describe().c_str());
        return true;
    } catch (const std::exception& e) {
        OpenCentralLogFatal(e.what());
        return false;
    }
}

void OpenCentralLogFatal(const char* what) {
    std::wstring path;
    try {
        Place central;
        central.known = FromOs();
        central.MakeFolders();
        path = central.Log(ExeStem(), L"");
    } catch (const std::exception& e) {
        DebugFatal(std::string(what) + "; and no log: " + e.what());
        return;
    }
    log::Open(path);
    if (!log::IsOpen()) {
        DebugFatal(std::string(what) + "; and the log " + Narrow(path) + " could not be opened");
        return;
    }
    log::Line("FATAL: %s", what);
}

}  // namespace uht::paths
