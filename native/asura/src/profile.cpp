// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <stdexcept>

namespace uht::asura::profile {
namespace {

using uht::profile::Reader;

std::wstring Wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }

bool ScriptName(const std::string& s) {
    if (s.empty() || s.front() == '.' || s.back() == '.') return false;
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.')) return false;
    return true;
}

const uht::profile::PathRules<Path> kRules{
    &ParsePath,
    [](const std::string& text) -> Path {
        throw std::invalid_argument("the Asura backend reads no class gate, so nothing can name " + text);
    },
};

}  // namespace

Path ParsePath(const std::string& text) {
    const std::size_t colon = text.find(':');
    if (colon == std::string::npos)
        throw std::invalid_argument("'" + text + "' is not var.u8:, var.i32:, var.f32: or fn: and a script name");
    const std::string head = text.substr(0, colon), name = text.substr(colon + 1);
    if (!ScriptName(name)) throw std::invalid_argument("'" + name + "' in '" + text + "' is not a script name");
    Path p;
    p.name = Wide(name);
    p.text = text;
    if (head == "fn") p.kind = Path::Kind::Fn;
    else if (head == "var.u8") p.type = Path::Type::U8;
    else if (head == "var.i32") p.type = Path::Type::I32;
    else if (head == "var.f32") p.type = Path::Type::F32;
    else throw std::invalid_argument("'" + head + "' in '" + text + "' is not var.u8, var.i32, var.f32 or fn");
    return p;
}

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::ReadShared(r, "asura", kRules, p);
    if (p.exes.empty()) r.Fail("[game] needs exe, the game this profile is for");
    if (!p.follows.empty()) r.Fail("the Asura backend has no [[follow]]");
    if (p.zoom.base) r.Fail("the Asura backend reads no [zoom] base; the reference is the FOV drawn at longest");
    for (const auto& g : p.gates) {
        if (g.unreadable == uht::profile::BasicGate<Path>::Unreadable::PassIfMissing)
            r.Fail("unreadable = \"pass_if_missing\" has no meaning here: every Asura name is resolved at load, so a value that does not read is never a missing name; use block or pass");
        using Kind = uht::profile::BasicGate<Path>::Kind;
        if (g.kind == Kind::Class || g.kind == Kind::ViewNear) r.Fail("the Asura backend takes no class or view_near gate");
    }
    if (const toml::table* t = r.Section("reticle")) {
        Reticle ret;
        uht::profile::ReadReticle(r, *t, ret);
        if (const auto hide = r.String(*t, "hide")) {
            try {
                ret.hide = ParsePath(*hide);
            } catch (const std::invalid_argument& e) {
                r.Fail(e.what());
            }
            if (ret.hide->kind != Path::Kind::Var) r.Fail("[reticle] hide names a variable the backend writes, not a script function");
        }
        p.reticle = ret;
    }
    if (const toml::table* t = r.Section("motion_blur")) {
        const auto enabled = r.String(*t, "enabled");
        if (!enabled) r.Fail("[motion_blur] needs enabled, the variable that turns the game's motion blur on");
        try {
            p.motionBlur = ParsePath(*enabled);
        } catch (const std::invalid_argument& e) {
            r.Fail(e.what());
        }
        if (p.motionBlur->kind != Path::Kind::Var) r.Fail("[motion_blur] enabled names a variable the backend writes, not a script function");
    }
    if (const toml::table* t = r.Section("absent")) {
        p.headAbsent = r.String(*t, "head").value_or(std::string{});
        p.lightAbsent = r.String(*t, "light-follow").value_or(std::string{});
        p.firstPersonAbsent = r.String(*t, "first-person").value_or(std::string{});
    }
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    const auto p = uht::profile::Find<Profile>(dir, exeName, &Parse);
    if (!p)
        throw std::runtime_error("no profile in " + uht::profile::Narrow(dir) + " names " + uht::profile::Narrow(exeName) +
                                 "; the Asura backend needs one for the game's gates");
    return *p;
}

}  // namespace uht::asura::profile
