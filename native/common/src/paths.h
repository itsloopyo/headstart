// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#ifdef _WIN32
#include <Windows.h>
#else
#include <cstddef>
#endif

#include <string>

// Where a game's settings file and log are, the rule headstart-core's game_files.rs follows too:
// a UniversalHeadTracking.data-dir file beside the backend DLL names the folder both go in,
// under the names a rig builds beside its copy. Without one, settings go in
// %APPDATA%\com.cameraunlock.desktop\games\<exe stem>.ini and logs in
// %LOCALAPPDATA%\com.cameraunlock.desktop\logs\<exe stem>.log, and under Wine on Linux the
// host's $XDG_CONFIG_HOME and $XDG_DATA_HOME in their place (wine_host.h). A backend in a game's
// own Linux version uses those two as well, with / between folders. The fixture in
// crates/headstart-core/tests/fixtures/game-paths holds both languages to the same reading.
namespace uht::paths {

// The backend's own library: its handle on Windows. On Linux it is always nullptr, and the library
// this code is linked into is meant.
#ifdef _WIN32
using Module = HMODULE;
#else
using Module = std::nullptr_t;
#endif

// Headstart's bundle id, the name of its app data folders.
inline constexpr wchar_t kBundleId[] = L"com.cameraunlock.desktop";
inline constexpr wchar_t kDataDirFile[] = L"UniversalHeadTracking.data-dir";

// The two known folders the central files go under.
struct Known {
    std::wstring roaming;  // %APPDATA%, or on Linux the config folder
    std::wstring local;    // %LOCALAPPDATA%, or on Linux the data folder
};

// The folders Windows gives this user (SHGetKnownFolderPath), or under Wine on Linux the host's
// folders Headstart uses there. Throws std::runtime_error.
Known FromOs();

// Why a data-dir file is refused.
enum class Refused { kNone, kRelative, kEmpty, kLines, kBom, kNotUtf8, kControl };

// The word the fixture names it by ("relative", "empty", "lines", "bom", "utf8", "control").
const char* RefusedWord(Refused why);

// Reads a data-dir file's bytes: UTF-8 with no byte order mark, one line holding an absolute
// folder path with no control character (Unicode Cc: U+0000-U+001F, U+007F-U+009F), and at
// most one line break after it. Trailing \ or / are dropped unless the folder is a drive
// root (C:\), or / on Linux. Sets `folder` when read.
Refused ReadDataDir(const std::string& bytes, std::wstring& folder);

// Where a game's files are and why.
struct Place {
    bool dataDir = false;
    std::wstring file;    // the data-dir file, when dataDir
    std::wstring folder;  // the folder it names, when dataDir
    Known known;          // when not dataDir

    std::wstring Settings(const std::wstring& exeStem) const;
    // `pidSuffix` is empty, or "." and a process id for a copy of the game whose first
    // copy holds the shared log.
    std::wstring Log(const std::wstring& exeStem, const std::wstring& pidSuffix) const;
    // The order Headstart leaves for the backend it injects into process `pid`.
    std::wstring Order(unsigned long pid) const;
    // For the backend's first log line: the folder and why it is used.
    std::string Describe() const;
    // Makes the folders the settings file and the log go in, as headstart-core's make_folders
    // does, since a backend can start before Headstart has made them. Throws std::runtime_error
    // naming the folder and the OS error when one cannot be made.
    void MakeFolders() const;
};

// For a backend DLL in the folder `dir`: the folder its data-dir file names, or `known`.
// Throws std::runtime_error naming the data-dir file and why it is refused.
Place ForFolder(const std::wstring& dir, const Known& known);

// ForFolder for the folder the backend DLL at `dll` is in.
Place ForDll(const std::wstring& dll, const Known& known);

// For the DLL `self` in this process, with the known folders Windows gives, its folders made.
Place ForModule(Module self);

// An exe's file name without its last extension: "Game.v1.2.exe" is "Game.v1.2".
std::wstring StemOf(const std::wstring& exeName);

// The file stem of this process's exe.
std::wstring ExeStem();

// Opens this process's log where the rule puts it for the DLL `self`, and logs the folder
// and why as its first line. A refused data-dir file is logged as FATAL in the central log
// instead, and the call returns false: the backend must not run then. A log file that does
// not open is named in the debugger output, and the call returns false too.
bool OpenGameLog(Module self);

// Opens this process's log in the central folder and logs `what` there as FATAL, for a
// backend that opens its own log and was refused its place by ForModule. Where that log
// cannot be opened, `what` and why go to the debugger output instead. Never throws.
void OpenCentralLogFatal(const char* what);

// Writes "UniversalHeadTracking FATAL: <what>" to the debugger output, or on Linux to standard
// error, the one place left when no log opens.
void DebugFatal(const std::string& what);

// `w` as UTF-8, for messages.
std::string Utf8(const std::wstring& w);

}  // namespace uht::paths
