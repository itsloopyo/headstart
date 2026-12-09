// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <cctype>
#include <sstream>
#include <stdexcept>

namespace uht::java::profile {
namespace {

using uht::profile::Reader;

bool Identifier(const std::string& s) {
    if (s.empty() || !(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_' || s[0] == '$')) return false;
    for (char c : s)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$')) return false;
    return true;
}

const uht::profile::PathRules<std::string> kRules{
    [](const std::string& text) { return ParsePath(text); },
    [](const std::string& text) -> std::string {
        throw std::invalid_argument("class gates are not read by the java backend yet: " + text);
    },
};

std::string Scalar(Reader& r, const toml::node& n, const std::string& where) {
    if (const auto s = n.value<std::string>(); s && n.is_string()) return *s;
    if (n.is_boolean()) return *n.value<bool>() ? "true" : "false";
    if (n.is_integer()) return std::to_string(*n.value<std::int64_t>());
    if (n.is_floating_point()) {
        std::ostringstream os;
        os << *n.value<double>();
        return os.str();
    }
    r.Fail(where + " must be a string, number or boolean");
}

// The shared keys this backend does not drive, refused rather than ignored.
void RefuseUndriven(Reader& r, const Profile& p) {
    for (const Gate& g : p.gates)
        if (g.kind == Gate::Kind::Class || g.kind == Gate::Kind::ViewNear)
            r.Fail("class and view_near gates are not read by the java backend yet");
    if (!p.follows.empty()) r.Fail("[[follow]] is not driven by the java backend yet");
    if (p.ads) r.Fail("[ads] is not driven by the java backend yet");
    if (p.zoom.base) r.Fail("[zoom] base is not read by the java backend yet");
    if (!p.product.empty() || !p.files.empty())
        r.Fail("[game] product and files describe the executable, which for a Java game is the JVM; [java] main picks the game");
}

void ReadJava(Reader& r, Profile& p) {
    const toml::table* java = r.Section("java");
    if (!java) r.Fail("a java profile needs [java] main");
    p.mains = r.Strings(*java, "main", true);
    if (p.mains.empty()) r.Fail("[java] main must name the game's main class");
    p.probe = r.String(*java, "probe").value_or(std::string{});
    if (p.probe.empty()) r.Fail("[java] probe must name a class the game loads");
    const toml::node* roots = r.Node(*java, "roots");
    if (!roots) return;
    const toml::table* t = roots->as_table();
    if (!t) r.Fail("[java] roots must be a table of name = \"class.member\"");
    for (const auto& [key, node] : *t) {
        const auto spec = node.value<std::string>();
        if (!node.is_string() || spec->empty()) r.Fail("[java] roots." + std::string(key.str()) + " must be a string");
        if (!Identifier(std::string(key.str()))) r.Fail("[java] roots." + std::string(key.str()) + " is not a name");
        p.roots.emplace_back(std::string(key.str()), *spec);
    }
}

void ReadHead(Reader& r, const toml::table& t, Head& head) {
    head.enabled = r.Bool(t, "enabled").value_or(head.enabled);
    head.multiplier = r.Number(t, "multiplier").value_or(head.multiplier);
    head.yawLimitDeg = r.Number(t, "yaw_limit_deg").value_or(head.yawLimitDeg);
    head.upLimitDeg = r.Number(t, "up_limit_deg").value_or(head.upLimitDeg);
    head.downLimitDeg = r.Number(t, "down_limit_deg").value_or(head.downLimitDeg);
    if (!(head.multiplier > 0)) r.Fail("[head] multiplier must be above 0");
    if (!(head.yawLimitDeg >= 0 && head.upLimitDeg >= 0 && head.downLimitDeg >= 0)) r.Fail("[head] limits must be 0 or more");
}

// The one [[module]]: its name, and every other key as text, lists joined with commas.
void ReadModule(Reader& r, Profile& p) {
    const std::vector<const toml::table*> modules = r.List("module");
    if (modules.size() != 1) r.Fail("a java profile names exactly one [[module]], the code that drives its camera");
    const toml::table& m = *modules[0];
    p.module = r.String(m, "name").value_or(std::string{});
    if (p.module.empty()) r.Fail("[[module]] needs a name");
    for (const auto& [key, node] : m) {
        const std::string name(key.str());
        if (name == "name") continue;
        r.Node(m, name.c_str());
        const std::string where = "[[module]] " + name;
        std::string value;
        if (const toml::array* list = node.as_array()) {
            for (const toml::node& item : *list) {
                const std::string one = Scalar(r, item, where);
                if (one.find(',') != std::string::npos) r.Fail(where + " lists names, and '" + one + "' has a comma");
                value += (value.empty() ? "" : ",") + one;
            }
        } else {
            value = Scalar(r, node, where);
        }
        p.moduleKeys.emplace_back(name, value);
    }
}

}  // namespace

std::string ParsePath(const std::string& text) {
    if (const std::size_t bar = text.find(" | "); bar != std::string::npos) {
        ParsePath(text.substr(0, bar));
        ParsePath(text.substr(bar + 3));
        return text;
    }
    std::size_t start = 0;
    int parts = 0;
    for (;;) {
        const std::size_t dot = text.find('.', start);
        std::string part = text.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
        if (part.size() > 2 && part.compare(part.size() - 2, 2, "()") == 0) part.resize(part.size() - 2);
        if (!Identifier(part)) throw std::invalid_argument("path '" + text + "' has a step that is not a name: '" + part + "'");
        ++parts;
        if (dot == std::string::npos) break;
        start = dot + 1;
    }
    if (parts < 2) throw std::invalid_argument("path '" + text + "' names a root and nothing read from it");
    return text;
}

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::ReadShared(r, "java", kRules, p);
    RefuseUndriven(r, p);
    ReadJava(r, p);
    if (const toml::table* t = r.Section("collision")) uht::profile::ReadCollision(r, *t, p.collision);
    if (const toml::table* t = r.Section("reticle")) uht::profile::ReadReticle(r, *t, p.reticle);
    if (const toml::table* t = r.Section("head")) ReadHead(r, *t, p.head);
    ReadModule(r, p);
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::string& mainClass) {
    std::string names;
    for (const std::wstring& file : uht::profile::detail::ProfileFiles(dir)) {
        Profile p = Parse(uht::profile::detail::ReadFile(file), uht::profile::Narrow(file));
        for (const std::string& main : p.mains) {
            if (main == mainClass) {
                uht::profile::RefuseAntiCheat(p.anticheat, p.source);
                return p;
            }
            names += (names.empty() ? "" : ", ") + main;
        }
    }
    throw std::runtime_error("no profile in " + uht::profile::Narrow(dir) + " is for the main class " + mainClass +
                             (names.empty() ? std::string(" (there are no profiles)") : " (they name " + names + ")"));
}

}  // namespace uht::java::profile
