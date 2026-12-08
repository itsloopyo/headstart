// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "red_path.h"

#include <cctype>
#include <stdexcept>
#include <vector>

namespace uht::red::path {
namespace {

bool Identifier(const std::string& s) {
    if (s.empty() || !(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) return false;
    for (const char c : s)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) return false;
    return true;
}

std::string Trim(const std::string& s) {
    const std::size_t b = s.find_first_not_of(' ');
    if (b == std::string::npos) return {};
    return s.substr(b, s.find_last_not_of(' ') - b + 1);
}

std::vector<std::string> Split(const std::string& s) {
    std::vector<std::string> out;
    std::size_t start = 0;
    for (;;) {
        const std::size_t dot = s.find('.', start);
        out.push_back(s.substr(start, dot - start));
        if (dot == std::string::npos) return out;
        start = dot + 1;
    }
}

}  // namespace

Path Parse(const std::string& text) {
    Path p;
    p.text = text;
    std::string body = text;
    if (const std::size_t eq = text.find("=="); eq != std::string::npos) {
        body = Trim(text.substr(0, eq));
        const std::vector<std::string> e = Split(Trim(text.substr(eq + 2)));
        if (e.size() != 2 || !Identifier(e[0]) || !Identifier(e[1]))
            throw std::invalid_argument("'" + text + "' compares with something that is not <Enum>.<Member>");
        p.equals = std::make_pair(e[0], e[1]);
    }
    std::vector<std::string> parts = Split(body);
    const std::string& root = parts.front();
    const bool call = root == "system" || root == "player";
    if (call) {
        std::string& last = parts.back();
        if (last.size() < 3 || last.compare(last.size() - 2, 2, "()") != 0)
            throw std::invalid_argument("'" + text + "' names a function, which ends in ()");
        last.resize(last.size() - 2);
    }
    for (std::size_t i = 1; i < parts.size(); ++i)
        if (!Identifier(parts[i])) throw std::invalid_argument("'" + text + "' has '" + parts[i] + "', which is not a name");
    if (root == "bb" || root == "player_bb") {
        if (parts.size() != 3) throw std::invalid_argument("'" + text + "' is not " + root + ".<Definition>.<Field>");
        p.root = root == "bb" ? Path::Root::Blackboard : Path::Root::PlayerBlackboard;
        p.a = parts[1];
        p.b = parts[2];
    } else if (root == "system") {
        if (parts.size() != 3) throw std::invalid_argument("'" + text + "' is not system.<Class>.<Function>()");
        p.root = Path::Root::System;
        p.a = parts[1];
        p.b = parts[2];
    } else if (root == "player") {
        if (parts.size() != 2) throw std::invalid_argument("'" + text + "' is not player.<Function>()");
        p.root = Path::Root::Player;
        p.b = parts[1];
    } else {
        throw std::invalid_argument("'" + text + "' starts with '" + root + "', which is not bb, player_bb, system or player");
    }
    return p;
}

}  // namespace uht::red::path
