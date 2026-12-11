// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dev_console.h"

#include <Windows.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <optional>
#include <stdexcept>
#include <unordered_set>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "frame.h"
#include "head_turn.h"
#include "player_view.h"
#include "reticle.h"
#include "session.h"
#include "swf_root.h"

namespace uht::ue2::dev_console {
namespace {

namespace log = cameraunlock::logging;

constexpr std::uint64_t kLookEveryMs = 1000;
constexpr int kMostObjects = 400, kMostHolders = 200;

std::wstring g_file;

bool ContainsNoCase(const std::string& text, const std::string& part) {
    std::string a = text, b = part;
    for (char& c : a) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (char& c : b) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return a.find(b) != std::string::npos;
}

void Get(const std::string& paths) {
    for (std::size_t at = 0; at < paths.size();) {
        std::size_t end = paths.find(' ', at);
        if (end == std::string::npos) end = paths.size();
        const std::string text = paths.substr(at, end - at);
        at = end + 1;
        if (text.empty()) continue;
        std::string why;
        try {
            const std::optional<Value> v = session::Read(ParsePath(text, true), why);
            log::Line("dev: %s = %s", text.c_str(), v ? v->ToString().c_str() : ("unreadable: " + why).c_str());
        } catch (const std::exception& e) {
            log::Line("dev: %s: %s", text.c_str(), e.what());
        }
    }
}

void Holders(const std::string& part) {
    const Reflection& r = session::Refl();
    const Layout& l = r.Offsets();
    if (part.size() < 3) {
        log::Line("dev: #holders needs at least 3 letters of a class name, or it matches nearly every object");
        return;
    }
    std::unordered_set<std::uintptr_t> targets;
    for (std::int32_t i = 0, n = r.ObjectCount(); i < n; ++i)
        if (const std::uintptr_t o = r.Object(i); o && ContainsNoCase(r.ClassName(o), part)) targets.insert(o);
    log::Line("dev: %zu objects of a class holding %s", targets.size(), part.c_str());
    int shown = 0;
    for (std::int32_t i = 0, n = r.ObjectCount(); i < n && shown < kMostHolders && !targets.empty(); ++i) {
        const std::uintptr_t o = r.Object(i);
        if (!o || r.ClassName(o) == "Class") continue;
        for (std::uintptr_t type = r.Class(o); type; type = r.Super(type)) {
            for (std::uintptr_t f = Ptr(type + l.children); f; f = Ptr(f + l.next)) {
                if (r.ClassName(f) != "ObjectProperty") continue;
                const std::uintptr_t held = Ptr(o + Or0<std::int32_t>(f + l.offset));
                if (!held || !targets.count(held)) continue;
                log::Line("dev: %s (%s).%s holds %s", r.PathName(o).c_str(), r.ClassName(o).c_str(), r.Name(f).c_str(), r.PathName(held).c_str());
                ++shown;
            }
        }
    }
    log::Line("dev: #holders %s: %d shown", part.c_str(), shown);
}

void Objects(const std::string& part) {
    const Reflection& r = session::Refl();
    int shown = 0;
    for (std::int32_t i = 0, n = r.ObjectCount(); i < n && shown < kMostObjects; ++i) {
        const std::uintptr_t o = r.Object(i);
        if (!o || !ContainsNoCase(r.ClassName(o), part)) continue;
        log::Line("dev: %s %s at 0x%08x", r.ClassName(o).c_str(), r.PathName(o).c_str(), static_cast<unsigned>(o));
        ++shown;
    }
    log::Line("dev: #objects %s: %d shown", part.c_str(), shown);
}

// Functions with their parameters.
void Classes(const std::string& part) {
    const Reflection& r = session::Refl();
    const Layout& l = r.Offsets();
    int shown = 0;
    for (std::int32_t i = 0, n = r.ObjectCount(); i < n && shown < kMostObjects; ++i) {
        const std::uintptr_t o = r.Object(i);
        if (!o || r.ClassName(o) != "Class" || !ContainsNoCase(r.Name(o), part)) continue;
        ++shown;
        log::Line("dev: class %s extends %s", r.PathName(o).c_str(), r.Name(r.Super(o)).c_str());
        for (std::uintptr_t f = Ptr(o + l.children); f; f = Ptr(f + l.next)) {
            const std::string type = r.ClassName(f);
            if (type == "Function") {
                std::string params;
                for (const auto& [name, p] : r.Parameters(f)) params += (params.empty() ? "" : ", ") + p.type + " " + name + "@" + std::to_string(p.offset);
                log::Line("dev:   function %s(%s)", r.Name(f).c_str(), params.c_str());
            } else {
                log::Line("dev:   %s %s +0x%x", type.c_str(), r.Name(f).c_str(), Or0<std::int32_t>(f + l.offset));
            }
        }
    }
    log::Line("dev: #class %s: %d shown", part.c_str(), shown);
}

void Swf(const std::string& part) {
    const Reflection& r = session::Refl();
    const std::uintptr_t setVariable = reticle::DevSwfSetVariable();
    const std::size_t a = part.find(' '), b = a == std::string::npos ? a : part.find(' ', a + 1);
    if (b == std::string::npos || !setVariable) {
        log::Line("dev: #swf <movie> <path> <value>, and set_variable must be found");
        return;
    }
    const std::uintptr_t movie = r.FindObject("FlashMovie", part.substr(0, a));
    const auto mi = movie ? r.FindProperty(r.Class(movie), "movie_interface") : std::nullopt;
    const std::uintptr_t root = mi ? SwfRoot(Ptr(movie + mi->offset), setVariable) : 0;
    if (!root) {
        log::Line("dev: no root sprite for %s", part.substr(0, a).c_str());
        return;
    }
    SetSwfVariable(setVariable, root, part.substr(a + 1, b - a - 1).c_str(), part.substr(b + 1).c_str());
    log::Line("dev: set %s", part.c_str());
}

void HeadTurn(const std::string& part) {
    int p = 0, y = 0, ro = 0;
    const bool given = std::sscanf(part.c_str(), "%d %d %d", &p, &y, &ro) == 3;
    head_turn::DevTurn(given ? std::optional<FRotator>(FRotator{p, y, ro}) : std::nullopt);
    log::Line("dev: head turn %s", given ? part.c_str() : "from the pose");
}

void HeadSpace(const std::string& part) {
    const int space = std::atoi(part.c_str());
    head_turn::DevSpace(space);
    log::Line("dev: head space now %d", space);
}

void Command(const std::string& line) {
    const std::size_t space = line.find(' ');
    const std::string verb = line.substr(0, space), part = space == std::string::npos ? "" : line.substr(space + 1);
    if (verb == "#get") Get(part);
    else if (verb == "#holders") Holders(part);
    else if (verb == "#objects") Objects(part);
    else if (verb == "#class") Classes(part);
    else if (verb == "#swf") Swf(part);
    else if (verb == "#headturn") HeadTurn(part);
    else if (verb == "#headspace") HeadSpace(part);
    else if (verb == "#weaponturn") {
        player_view::DevWeaponTurn(part == "1");
        log::Line("dev: weapon turn %s", part == "1" ? "on" : "off");
    } else if (verb == "#node") {
        player_view::DevDumpNode(g_file + L"." + std::wstring(part.begin(), part.end()) + L".node");
    } else if (verb == "#worn") {
        player_view::DevWorn(part == "1");
        log::Line("dev: worn %s", part == "1" ? "on" : "off");
    }
    else log::Line("dev: unknown %s", verb.c_str());
}

std::string ReadFile(FILE* f) {
    std::string text;
    char buf[512];
    for (std::size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) text.append(buf, n);
    return text;
}

std::vector<std::wstring> Lines(const std::string& text) {
    std::vector<std::wstring> lines;
    for (std::size_t at = 0; at < text.size();) {
        std::size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.empty()) lines.emplace_back(line.begin(), line.end());
        at = end + 1;
    }
    return lines;
}

}  // namespace

void From(const std::wstring& dir) { g_file = dir + L"\\CameraUnlockConsole.txt"; }

void Run(std::uintptr_t controller) {
    static std::uint64_t lastLook = 0;
    const std::uint64_t now = GetTickCount64();
    if (g_file.empty() || now - lastLook < kLookEveryMs) return;
    lastLook = now;
    FILE* f = _wfopen(g_file.c_str(), L"rb");
    if (!f) return;
    const std::string text = ReadFile(f);
    std::fclose(f);
    const Reflection& r = session::Refl();
    const std::uintptr_t function = r.FindFunction(r.Class(controller), "ConsoleCommand");
    if (!function) throw std::runtime_error("dev console: " + r.ClassName(controller) + " has no ConsoleCommand");
    std::int32_t command = -1;
    for (const auto& [name, p] : r.Parameters(function))
        if (_stricmp(name.c_str(), "Command") == 0) command = p.offset;
    if (command < 0) throw std::runtime_error("dev console: ConsoleCommand takes no Command");
    for (const char c : text)
        if (static_cast<unsigned char>(c) > 0x7f) throw std::runtime_error("dev console: CameraUnlockConsole.txt is not ASCII");
    if (!DeleteFileW(g_file.c_str())) throw std::runtime_error("dev console: could not delete CameraUnlockConsole.txt");
    for (std::wstring& line : Lines(text)) {
        if (line.rfind(L"#", 0) == 0) {
            std::string narrow;
            for (const wchar_t c : line) narrow += static_cast<char>(c);  // ASCII, checked above
            Command(narrow);
            continue;
        }
        // The FString points into `line`. The engine frees neither it nor the
        // string ConsoleCommand answers, which is left to leak: a few bytes a
        // command, in dev builds only.
        struct {
            wchar_t* data;
            std::int32_t num, max;
        } arg{line.data(), static_cast<std::int32_t>(line.size() + 1), static_cast<std::int32_t>(line.size() + 1)};
        std::vector<std::uint8_t> params = ParmsBlock(r.ParmsSize(function));
        std::memcpy(params.data() + command, &arg, sizeof(arg));
        session::Invoke(controller, function, params.data());
        log::Line("dev console: ran %ls", line.c_str());
    }
}

}  // namespace uht::ue2::dev_console
