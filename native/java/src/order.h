// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <utility>
#include <vector>

// The order Headstart leaves before injecting the backend into a game whose package it loads
// (headstart-core package::order, docs/packages.md): the package, and for a java-agent
// package its jar and system properties, every placeholder already filled in. It names when
// its process started, so an order left for an earlier process with the same id is told apart.
namespace uht::java::order {

struct Order {
    std::string id;
    std::string version;
    // The game process's creation time as a FILETIME, as GetProcessTimes gives it.
    unsigned long long processStarted = 0;
    std::wstring package;
    std::wstring jar;
    std::vector<std::pair<std::wstring, std::wstring>> properties;
};

// Throws std::runtime_error naming `source` and what is wrong: a key it does not know, a
// missing one, or an order with no [java_agent].
Order Parse(const std::string& text, const std::string& source);

}  // namespace uht::java::order
