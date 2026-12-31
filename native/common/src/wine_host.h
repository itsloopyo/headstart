// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <optional>
#include <string>

// A backend in a game that runs under Wine or Proton on Linux. Headstart runs natively there, so
// the files it shares with the backend are in the host's folders, and it knows the game by its
// Unix process: headstart-core's process/linux.rs reads the same /proc files as this does.
namespace uht::wine_host {

// The host system Wine reports ("Linux", "Darwin"), or nullopt on Windows.
std::optional<std::string> HostSystem();

// Under Wine on Linux, the folders Headstart on Linux keeps the games' files in, as Windows paths
// in this prefix: $XDG_CONFIG_HOME or ~/.config for the roaming one, $XDG_DATA_HOME or
// ~/.local/share for the local one, as the dirs crate reads them. nullopt on Windows, on another
// host, or when Wine maps the folders to no drive letter.
struct HostFolders {
    std::wstring roaming;
    std::wstring local;
};
std::optional<HostFolders> Folders();

// Under Wine on Linux, a data-dir file's line that names a Unix folder (/x), which Headstart on
// Linux writes, as the Windows path Wine shows it by; any other line as it is.
std::string DataDirLine(const std::string& line);

// The id Headstart knows this process by: under Wine on Linux the Unix process id, which the
// order and log file names carry, else GetCurrentProcessId().
// Older Wine versions without ProcessWineUnixPid return nullopt.
std::optional<unsigned long> FilePid();

// When this process started, as FILETIME ticks (100 ns since 1601): GetProcessTimes on Windows,
// and under Wine on Linux the boot time and start time /proc gives, which headstart-core's
// process::started reads the same way. Throws std::runtime_error.
unsigned long long Started(unsigned long pid);

}  // namespace uht::wine_host
