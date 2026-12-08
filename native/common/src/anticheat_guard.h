// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <utility>
#include <vector>

// For a game whose profile names Easy Anti-Cheat or BattlEye and how it starts
// without them ([game.no_anticheat]): whether anti-cheat runs in or around the
// game. The backend runs only when Headstart started the game (its parent is
// headstart.exe or headstart-cli.exe), no anti-cheat module is loaded and no
// anti-cheat service runs; anything unreadable counts as anti-cheat. While it is
// loaded it looks again every two seconds, and on anti-cheat stops tracking for
// good (view::StopForAntiCheat). Headstart keeps the same lists
// (crates/headstart-core/src/guard.rs).
namespace uht::anticheat {

enum class Service { NotInstalled, Stopped, NotStopped };

// The services and drivers looked for, each with the anti-cheat it is.
inline constexpr std::pair<const char*, const char*> kServices[] = {
    {"EasyAntiCheat", "Easy Anti-Cheat"},        {"EasyAntiCheat_EOS", "Easy Anti-Cheat"},
    {"EasyAntiCheatSys", "Easy Anti-Cheat"},     {"EasyAntiCheat_EOSSys", "Easy Anti-Cheat"},
    {"BEService", "BattlEye"},                   {"BEDaisy", "BattlEye"},
};

struct Facts {
    std::vector<std::string> modules;  // file names of the modules loaded in the game
    std::vector<std::string> processes;  // file names of every running process
    std::vector<std::string> drivers;    // file names of every loaded kernel driver
    // The process that started the game, by its file name; empty when it has
    // closed or its id now names a process started after the game.
    std::string parent;
    std::vector<std::pair<std::string, Service>> services;  // each of kServices
};

// The environment variable Play sets on a game it starts without its
// anti-cheat, to the launcher's file name (crates/headstart-core/src/guard.rs).
inline constexpr const char* kStartedWithoutEnv = "HEADSTART_STARTED_WITHOUT_ANTICHEAT";
// Whether this game has it set, and to what.
bool StartedWithout();
std::string StartedWithoutSkips();

// The anti-cheat a module, a launcher or running process, or a driver is part of, by file name, or "".
std::string ModuleAntiCheat(const std::string& name);
std::string LauncherAntiCheat(const std::string& name);
std::string DriverAntiCheat(const std::string& name);

// What running anti-cheat rules the game out (a module, a process, a driver or a service), or "".
std::string Running(const Facts& facts);
// Why the backend may not run in the game, or "": Running, then what started it.
// `skips` is the anti-cheat launcher the profile's start does not use.
std::string Problem(const Facts& facts, const std::string& skips);

// The file names in a system module list as NtQuerySystemInformation gives it. Throws
// std::runtime_error for one that is empty, cut short or holds a driver with no name: that
// list was not read.
std::vector<std::string> DriverNames(const std::vector<unsigned char>& list);

// Reads the game this process is. The parent only when `withParent`. Throws
// std::runtime_error when something cannot be read.
Facts Read(bool withParent);

// Problem on what is read now (an unreadable fact is a reason too), and also
// that this process is `exe` (a file name) and Play started it (the
// environment variable names `skips`). On "" the watch starts: from then on
// Running is checked every two seconds and anti-cheat found stops tracking; a
// read that fails three times running counts as anti-cheat.
std::string Arm(const std::string& exe, const std::string& skips);

}  // namespace uht::anticheat
