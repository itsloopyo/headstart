// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dev_calls.h"

#include <Windows.h>

#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <vector>

#include <cameraunlock/logging/file_log.h>

namespace uht::unity {
namespace {

namespace log = ::cameraunlock::logging;

const int g_anchor = 0;

// The calls file sits beside this DLL.
std::wstring CallsFile() {
    wchar_t self[MAX_PATH];
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&g_anchor), &module);
    GetModuleFileNameW(module, self, MAX_PATH);
    const std::wstring path = self;
    return path.substr(0, path.find_last_of(L'\\')) + L"\\UniversalHeadTracking.calls.txt";
}

}  // namespace

DevCalls::DevCalls(Runtime& rt, const Runtime::Roots& roots) : rt_(rt), roots_(roots), file_(CallsFile()) {}

void DevCalls::Run() {
    std::ifstream in(file_);
    if (!in) return;
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        if (line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }
    in.close();
    DeleteFileW(file_.c_str());
    for (const std::string& text : lines) {
        if (text[0] == '?') Members(text.substr(1));
        else if (text[0] == '!') StaticCall(text.substr(1));
        else Evaluate(text);
    }
}

void DevCalls::Evaluate(const std::string& text) {
    try {
        const MemberPath path = MemberPath::Parse(text);
        const PathValue v = rt_.Evaluate(path, roots_);
        rt_.Forget(path);
        std::string answer = !v.Ok() ? v.detail : v.value.Null() ? "null" : rt_.FullName(v.value.klass);
        if (v.Ok() && !v.value.Null()) {
            const std::string e = rt_.EnumName(v.value), t = rt_.Text(v.value);
            if (!e.empty()) answer += " " + e;
            else if (!t.empty()) answer += " \"" + t + "\"";
            else if (rt_.Api().class_is_valuetype(v.value.klass)) {
                try { answer += " " + std::to_string(rt_.Number(v.value)); } catch (const std::exception&) { answer += " (no number)"; }
            }
        }
        log::Line("dev: %s -> %s", text.c_str(), answer.c_str());
    } catch (const std::exception& e) {
        log::Line("dev: %s -> %s", text.c_str(), e.what());
    }
}

// For driving a game's own helper (pressing a button through its Input System where the
// rig's input does not reach). A value-type argument is refused: invoke wants it unboxed.
void DevCalls::StaticCall(const std::string& text) {
    const std::size_t space = text.find(' ');
    const std::string callee = text.substr(0, space);
    const std::size_t dot = callee.find_last_of('.');
    if (space == std::string::npos || dot == std::string::npos) {
        log::Line("dev: !%s -> expected !Type.Method <path>", text.c_str());
        return;
    }
    il::Class* c = rt_.Find(callee.substr(0, dot));
    const il::Method* m = c ? rt_.MethodOf(c, callee.substr(dot + 1), 1, true) : nullptr;
    if (!m) {
        log::Line("dev: !%s -> no static %s of one parameter", text.c_str(), callee.c_str());
        return;
    }
    try {
        const MemberPath path = MemberPath::Parse(text.substr(space + 1));
        const PathValue arg = rt_.Evaluate(path, roots_);
        rt_.Forget(path);
        if (!arg.Ok()) {
            log::Line("dev: !%s -> %s", text.c_str(), arg.detail.c_str());
            return;
        }
        if (rt_.Api().class_is_valuetype(arg.value.klass)) {
            log::Line("dev: !%s -> the argument is a %s, a value type; only objects are passed", text.c_str(),
                      rt_.FullName(arg.value.klass).c_str());
            return;
        }
        void* args[1] = {arg.value.object};
        const PathValue r = rt_.Invoke(m, Value{}, args, callee);
        if (r.Ok()) log::Line("dev: !%s -> %s", text.c_str(), rt_.FullName(r.value.klass).c_str());
        else if (r.detail.find(" threw ") != std::string::npos) log::Line("dev: !%s -> %s", text.c_str(), r.detail.c_str());
        else log::Line("dev: !%s -> returned no object", text.c_str());
    } catch (const std::exception& e) {
        log::Line("dev: !%s -> %s", text.c_str(), e.what());
    }
}

// For finding paths from inside the running game.
void DevCalls::Members(const std::string& name) {
    il::Class* c = rt_.Find(name);
    if (!c) {
        log::Line("dev: ?%s -> no such type", name.c_str());
        return;
    }
    const il::Api& api = rt_.Api();
    for (il::Class* t = c; t; t = api.class_get_parent(t)) {
        const std::string owner = rt_.FullName(t);
        if (owner == "System.Object" || owner == "UnityEngine.Object" || owner == "UnityEngine.Component" ||
            owner == "UnityEngine.Behaviour" || owner == "UnityEngine.MonoBehaviour")
            break;
        std::string fields, methods;
        void* iter = nullptr;
        while (il::Field* f = api.class_get_fields(t, &iter)) {
            const bool isStatic = (api.field_get_flags(f) & il::kFieldStatic) != 0;
            fields += std::string(isStatic ? " static " : " ") + rt_.FullName(api.class_from_type(api.field_get_type(f))) + " " +
                      api.field_get_name(f) + ";";
        }
        iter = nullptr;
        while (const il::Method* m = api.class_get_methods(t, &iter)) {
            std::uint32_t impl = 0;
            const bool isStatic = (api.method_get_flags(m, &impl) & il::kMethodStatic) != 0;
            methods += std::string(isStatic ? " static " : " ") + api.method_get_name(m) + "/" +
                       std::to_string(api.method_get_param_count(m)) + ";";
        }
        log::Line("dev: ?%s fields:%s", owner.c_str(), fields.c_str());
        log::Line("dev: ?%s methods:%s", owner.c_str(), methods.c_str());
    }
}

}  // namespace uht::unity
