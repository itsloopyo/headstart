// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "order.h"

#include <Windows.h>

#include <cstdint>
#include <stdexcept>

#include <toml.hpp>

namespace uht::java::order {
namespace {

std::wstring Wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) throw std::runtime_error("'" + s + "' is not UTF-8");
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

}  // namespace

Order Parse(const std::string& text, const std::string& source) {
    const auto fail = [&](const std::string& what) -> std::runtime_error { return std::runtime_error(source + ": " + what); };
    toml::table doc;
    try {
        doc = toml::parse(text, source);
    } catch (const toml::parse_error& e) {
        throw fail(std::string("does not parse: ") + std::string(e.description()));
    }
    const auto string = [&](const toml::table& t, const char* key, const std::string& where) {
        const auto v = t[key].value<std::string>();
        if (!v || !t[key].is_string() || v->empty()) throw fail(where + key + " must be a string");
        return *v;
    };
    Order o;
    for (const auto& [key, node] : doc) {
        const std::string k(key.str());
        if (k != "id" && k != "version" && k != "process_started" && k != "package" && k != "java_agent")
            throw fail("holds a key it does not know, " + k);
    }
    o.id = string(doc, "id", "");
    o.version = string(doc, "version", "");
    const auto started = doc["process_started"].value<std::int64_t>();
    if (!doc["process_started"].is_integer() || !started || *started <= 0) throw fail("process_started must be a positive integer");
    o.processStarted = static_cast<unsigned long long>(*started);
    o.package = Wide(string(doc, "package", ""));
    const toml::table* agent = doc["java_agent"].as_table();
    if (!agent) throw fail("names no [java_agent], the only kind of package the Java backend loads");
    for (const auto& [key, node] : *agent) {
        const std::string k(key.str());
        if (k != "jar" && k != "properties") throw fail("holds a key it does not know, java_agent." + k);
    }
    const std::string jar = string(*agent, "jar", "java_agent.");
    // Agent_OnAttach takes "<jar>=<options>", so a jar path with '=' would be cut short.
    if (jar.find('=') != std::string::npos) throw fail("java_agent.jar " + jar + " holds '=', which Agent_OnAttach reads as the end of the path");
    o.jar = Wide(jar);
    if (const toml::node* props = agent->get("properties")) {
        const toml::table* t = props->as_table();
        if (!t) throw fail("java_agent.properties must be a table");
        for (const auto& [key, node] : *t) {
            const auto v = node.value<std::string>();
            if (!node.is_string()) throw fail("java_agent.properties." + std::string(key.str()) + " must be a string");
            o.properties.emplace_back(Wide(std::string(key.str())), Wide(*v));
        }
    }
    return o;
}

}  // namespace uht::java::order
