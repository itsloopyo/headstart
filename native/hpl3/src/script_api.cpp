// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "script_api.h"

#include <cctype>
#include <sstream>
#include <stdexcept>

#include "text.h"

namespace uht::hpl3 {
namespace {

bool IdentChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

}  // namespace

std::string FunctionName(const std::string& decl) {
    const std::size_t open = decl.find('(');
    if (open == std::string::npos) return {};
    std::size_t end = open;
    while (end > 0 && std::isspace(static_cast<unsigned char>(decl[end - 1]))) --end;
    std::size_t begin = end;
    while (begin > 0 && IdentChar(decl[begin - 1])) --begin;
    return decl.substr(begin, end - begin);
}

ScriptApi ParseScriptApi(const std::string& text) {
    ScriptApi api;
    std::istringstream in(text);
    std::string line;
    std::string owner;       // the class being read, empty at top level
    bool inClass = false;
    bool inComment = false;
    bool skipBlock = false;  // an enum or a template body: nothing registered by name
    std::string enumName;    // the enum being read, empty outside one
    long long next = 0;      // the number the enum's next unnumbered value takes
    bool counted = true;     // false after a value given as an expression, until a plain number
    while (std::getline(in, line)) {
        const std::string t = Trim(line);
        if (inComment) {
            if (t.find("*/") != std::string::npos) inComment = false;
            continue;
        }
        if (t.rfind("/*", 0) == 0) {
            if (t.find("*/") == std::string::npos) inComment = true;
            continue;
        }
        if (t.empty() || t.rfind("//", 0) == 0) continue;
        const bool topLevel = !line.empty() && !std::isspace(static_cast<unsigned char>(line[0]));
        if (topLevel) {
            if (t.rfind("class ", 0) == 0 || t.rfind("interface ", 0) == 0) {
                std::string name = Trim(t.substr(t.find(' ') + 1));
                if (const std::size_t cut = name.find_first_of(" :{"); cut != std::string::npos) name.resize(cut);
                owner = name;
                inClass = true;
                skipBlock = false;
            } else if (t.rfind("enum ", 0) == 0 || t.rfind("template", 0) == 0) {
                skipBlock = true;
                inClass = false;
                enumName.clear();
                if (t.rfind("enum ", 0) == 0) {
                    enumName = Trim(t.substr(5));
                    if (const std::size_t cut = enumName.find_first_of(" {"); cut != std::string::npos) enumName.resize(cut);
                    api.enums[enumName];
                    next = 0;
                    counted = true;
                }
            } else if (t.rfind("};", 0) == 0 || t == "}") {
                inClass = false;
                skipBlock = false;
                owner.clear();
                enumName.clear();
            }
            continue;
        }
        if (!enumName.empty() && t != "{") {
            // "eName," or "eName = 3,", a comment after them dropped. A line
            // that is not values (two on one line, anything else) leaves the
            // count unknown until a plain number comes again, rather than
            // shifting every value after it.
            std::string v = t;
            if (const std::size_t c = v.find("//"); c != std::string::npos) v = Trim(v.substr(0, c));
            if (v.empty()) continue;
            if (v.back() == ',') v.pop_back();
            std::string number;
            if (const std::size_t eq = v.find('='); eq != std::string::npos) {
                number = Trim(v.substr(eq + 1));
                v = Trim(v.substr(0, eq));
            }
            bool ident = !v.empty();
            for (const char c : v) ident = ident && IdentChar(c);
            if (!ident) {
                counted = false;
                continue;
            }
            if (!number.empty()) {
                try {
                    std::size_t used = 0;
                    const long long n = std::stoll(number, &used, 0);
                    if (used != number.size()) throw std::invalid_argument(number);
                    next = n;
                    counted = true;
                } catch (const std::exception&) {
                    // An expression: neither it nor the unnumbered values after
                    // it can be told without evaluating it.
                    counted = false;
                    continue;
                }
            }
            if (!counted) continue;
            api.enums[enumName].emplace_back(v, next++);
            continue;
        }
        if (skipBlock || t == "{" || t.find('(') == std::string::npos) continue;
        std::string name = FunctionName(t);
        if (name.empty()) continue;
        std::string who = owner;
        if (!inClass) {
            const std::size_t us = name.find('_');
            if (us == std::string::npos || us == 0) continue;
            who = name.substr(0, us);
            name = name.substr(us + 1);
        }
        api.owners[who].push_back(name);
    }
    return api;
}

}  // namespace uht::hpl3
