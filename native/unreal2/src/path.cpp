// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "path.h"

#include <cctype>
#include <cstdio>
#include <stdexcept>

namespace uht::ue2 {
namespace {

bool Identifier(const std::string& s) {
    if (s.empty() || std::isdigit(static_cast<unsigned char>(s[0]))) return false;
    for (const char c : s)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') return false;
    return true;
}

Path::Segment ParseSegment(const std::string& text, const std::string& part) {
    const auto bad = [&](const std::string& what) {
        return std::invalid_argument("path '" + text + "': '" + part + "' " + what);
    };
    Path::Segment seg;
    if (part.front() == '{') {
        if (part.back() != '}') throw bad("opens a {a|b} list it does not close");
        std::size_t at = 1;
        while (at < part.size() - 1) {
            const std::size_t bar = part.find('|', at);
            const std::size_t end = bar == std::string::npos ? part.size() - 1 : bar;
            const std::string name = part.substr(at, end - at);
            if (!Identifier(name)) throw bad("has '" + name + "' in its list, which is not a name");
            seg.names.push_back(name);
            at = end + 1;
        }
        if (seg.names.size() < 2) throw bad("lists fewer than two names");
        return seg;
    }
    if (const std::size_t open = part.find('('); open != std::string::npos) {
        if (part.back() != ')') throw bad("opens a call it does not close");
        seg.call = true;
        seg.names.push_back(part.substr(0, open));
        seg.out = part.substr(open + 1, part.size() - open - 2);
        if (!Identifier(seg.names[0])) throw bad("does not call a function by name");
        if (!seg.out.empty() && !Identifier(seg.out)) throw bad("reads an out parameter that is not a name");
        return seg;
    }
    if (!Identifier(part)) throw bad("is not a property name");
    seg.names.push_back(part);
    return seg;
}

}  // namespace

Path ParsePath(const std::string& text, bool alone) {
    Path p;
    p.text = text;
    std::vector<std::string> parts;
    int depth = 0;
    std::string part;
    for (const char c : text) {
        if (c == '(' || c == '{') ++depth;
        if (c == ')' || c == '}') --depth;
        if (c == '.' && depth == 0) {
            parts.push_back(part);
            part.clear();
            continue;
        }
        part.push_back(c);
    }
    parts.push_back(part);
    for (const std::string& s : parts)
        if (s.empty()) throw std::invalid_argument("path '" + text + "' has an empty name in it");
    p.root = parts[0];
    bool known = false;
    for (const char* r : kRoots) known = known || p.root == r;
    if (!known) {
        std::string roots;
        for (const char* r : kRoots) roots += (roots.empty() ? "" : ", ") + std::string(r);
        throw std::invalid_argument("path '" + text + "' starts from '" + p.root + "', which is not one of " + roots);
    }
    for (std::size_t i = 1; i < parts.size(); ++i) p.segments.push_back(ParseSegment(text, parts[i]));
    if (!alone && p.segments.empty()) throw std::invalid_argument("path '" + text + "' names nothing past its root");
    return p;
}

bool Value::Truthy() const {
    switch (kind) {
        case Kind::Bool:
        case Kind::Int: return i != 0;
        case Kind::Real: return real != 0;
        case Kind::Object: return object != 0;
        case Kind::Name: return !name.empty() && name != "None";
    }
    return false;
}

double Value::Number() const {
    switch (kind) {
        case Kind::Real: return real;
        case Kind::Object: return object ? 1.0 : 0.0;
        case Kind::Name: return Truthy() ? 1.0 : 0.0;
        default: return static_cast<double>(i);
    }
}

std::string Value::ToString() const {
    char buf[64];
    switch (kind) {
        case Kind::Bool: return i ? "true" : "false";
        case Kind::Int: return std::to_string(i);
        case Kind::Real: std::snprintf(buf, sizeof(buf), "%g", real); return buf;
        case Kind::Object: std::snprintf(buf, sizeof(buf), "object 0x%llx", static_cast<unsigned long long>(object)); return buf;
        case Kind::Name: return "'" + name + "'";
    }
    return {};
}

}  // namespace uht::ue2
