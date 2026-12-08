// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <unordered_set>

#include <cameraunlock/logging/file_log.h>

namespace uht::unity {

// Log lines said once each: what a frame finds wrong every frame (an unreadable
// path, a missing bone) is worth one line, not one a frame. The key tells one
// finding from another; the line is what the log gets.
class OnceLog {
public:
    void Line(const std::string& key, const std::string& line) {
        if (said_.insert(key).second) ::cameraunlock::logging::Line("%s", line.c_str());
    }
    bool Said(const std::string& key) const { return said_.count(key) != 0; }

private:
    std::unordered_set<std::string> said_;
};

}  // namespace uht::unity
