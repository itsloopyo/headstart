// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <cmath>
#include <cctype>
#include <stdexcept>

namespace uht::respawn::profile {
namespace {

using uht::profile::Reader;

bool PlainName(const std::string& s) {
    if (s.empty() || (s[0] >= '0' && s[0] <= '9')) return false;
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) return false;
    return true;
}

const uht::profile::PathRules<std::string> kRules{
    [](const std::string& text) -> std::string {
        constexpr const char kPlayer[] = "player.";
        const std::string name = text.compare(0, sizeof(kPlayer) - 1, kPlayer) == 0 ? text.substr(sizeof(kPlayer) - 1) : std::string{};
        if (!PlainName(name))
            throw std::invalid_argument("'" + text + "' is not player.<networked variable>, the only path the Respawn backend reads");
        return name;
    },
    [](const std::string& text) -> std::string {
        throw std::invalid_argument("the Respawn backend reads no class gate, so nothing can name " + text);
    },
};

std::vector<std::string> Prefixes(Reader& r, const toml::table& t, const char* key) {
    std::vector<std::string> out = r.Strings(t, key);
    for (const std::string& p : out) {
        if (p.empty()) r.Fail(std::string("[session] ") + key + " holds an empty prefix, which would match every level");
        for (char c : p)
            if (std::tolower(static_cast<unsigned char>(c)) != c)
                r.Fail(std::string("[session] ") + key + " prefix '" + p + "' is not lower case, and level names are compared lower case");
    }
    return out;
}

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::ReadShared(r, "respawn", kRules, p);
    if (p.exes.empty()) r.Fail("[game] needs exe, the game this profile is for");
    if (!p.gates.empty()) r.Fail("the Respawn backend takes no [[gate]]: [session] gates the levels");
    if (!p.follows.empty()) r.Fail("the Respawn backend has no [[follow]]");
    if (p.ads && p.ads->aiming.size() != 1) r.Fail("[ads] aiming names one player variable for the Respawn backend");
    if (p.zoom.base) r.Fail("the Respawn backend reads no [zoom] base; the reference is the FOV drawn at longest");

    const toml::table* session = r.Section("session");
    if (!session) r.Fail("has no [session]; a Respawn profile names the levels that track there");
    p.session.tracked = Prefixes(r, *session, "tracked");
    if (p.session.tracked.empty()) r.Fail("[session] tracked names no level prefix, so nothing would track");
    p.session.multiplayer = Prefixes(r, *session, "multiplayer");
    p.session.warmupMs = r.Number(*session, "warmup_ms").value_or(0.0);
    if (p.session.warmupMs < 0) r.Fail("[session] warmup_ms must not be below 0");
    p.refuseModules = r.Strings(*session, "refuse_modules");

    if (const toml::table* t = r.Section("ads")) {
        p.forwardStopM = r.Number(*t, "forward_stop_m").value_or(0.0);
        if (p.forwardStopM < 0 || p.forwardStopM > 0.5) r.Fail("[ads] forward_stop_m must be from 0 to 0.5");
    }
    if (const toml::table* t = r.Section("reticle")) uht::profile::ReadReticle(r, *t, p.reticle);
    if (const toml::table* t = r.Section("vr")) {
        uht::profile::ReadGlass(r, kRules, *t, p.vr);
        p.vr.eyeUpM = r.Number(*t, "eye_up_m").value_or(0.0);
        if (!std::isfinite(p.vr.eyeUpM) || p.vr.eyeUpM < 0 || p.vr.eyeUpM > 0.3) r.Fail("[vr] eye_up_m must be metres from 0 to 0.3");
        if (!p.vr.glass.empty() && (!p.ads || p.vr.glass != p.ads->aiming)) r.Fail("[vr] glass names what [ads] aiming does for the Respawn backend");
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
                                 "; the backend needs one to know which levels track");
    return *p;
}

}  // namespace uht::respawn::profile
