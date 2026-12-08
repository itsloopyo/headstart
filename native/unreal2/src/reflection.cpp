// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "reflection.h"

#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <cstring>

#include <cameraunlock/memory/safe_memory.h>

namespace uht::ue2 {
namespace {

constexpr int kMaxChain = 4096;
constexpr int kMaxSuper = 64;
constexpr int kMaxOuter = 32;

std::string Lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

}  // namespace

bool ReadBytes(std::uintptr_t at, void* out, std::size_t size) {
    return at >= 0x10000 && cameraunlock::memory::SafeCopy(out, at, size);
}

std::string Wide(std::uintptr_t at, std::size_t max) {
    std::string out;
    for (std::size_t i = 0; i < max; ++i) {
        std::uint16_t c = 0;
        if (!ReadBytes(at + i * 2, &c, 2)) return {};
        if (c == 0) return out;
        if (c < 0x20 || c > 0x7e) return {};
        out.push_back(static_cast<char>(c));
    }
    return {};
}

std::string Narrow(std::uintptr_t at, std::size_t max) {
    std::string out;
    for (std::size_t i = 0; i < max; ++i) {
        char c = 0;
        if (!ReadBytes(at + i, &c, 1)) return {};
        if (c == 0) return out;
        if (c < 0x20 || c > 0x7e) return {};
        out.push_back(c);
    }
    return {};
}

std::string Reflection::NameOf(std::int32_t index) const {
    if (index < 0 || index >= NameCount()) return {};
    if (const auto it = nameText_.find(index); it != nameText_.end()) return it->second;
    const std::uintptr_t entry = Ptr(Ptr(l_.names) + 4 * static_cast<std::uintptr_t>(index));
    if (!entry) return {};
    std::string text = l_.wideNames ? Wide(entry + l_.nameText) : Narrow(entry + l_.nameText);
    nameText_.emplace(index, text);
    return text;
}

void Reflection::IndexNames() const {
    const std::int32_t count = NameCount();
    for (; namesIndexed_ < count; ++namesIndexed_) {
        const std::string text = NameOf(namesIndexed_);
        if (!text.empty()) nameIds_.emplace(Lower(text), namesIndexed_);
    }
}

std::int32_t Reflection::FindName(const std::string& name) const {
    const std::string key = Lower(name);
    if (const auto it = nameIds_.find(key); it != nameIds_.end()) return it->second;
    IndexNames();
    const auto it = nameIds_.find(key);
    return it == nameIds_.end() ? -1 : it->second;
}

std::string Reflection::Name(std::uintptr_t obj) const {
    std::string name = NameOf(Or0<std::int32_t>(obj + l_.name));
    if (l_.nameSize == 8)
        if (const std::int32_t number = Or0<std::int32_t>(obj + l_.name + 4); number > 0) name += "_" + std::to_string(number - 1);
    return name;
}

std::string Reflection::PathName(std::uintptr_t obj) const {
    std::string out = Name(obj);
    std::uintptr_t o = Outer(obj);
    for (int depth = 0; o && depth < kMaxOuter; ++depth, o = Outer(o)) out = Name(o) + "." + out;
    return out;
}

bool Reflection::IsA(std::uintptr_t obj, const std::string& className) const {
    std::uintptr_t c = Class(obj);
    for (int depth = 0; c && depth < kMaxSuper; ++depth, c = Super(c))
        if (_stricmp(Name(c).c_str(), className.c_str()) == 0) return true;
    return false;
}

std::uintptr_t Reflection::Object(std::int32_t index) const {
    if (index < 0 || index >= ObjectCount()) return 0;
    return Ptr(Ptr(l_.objects) + 4 * static_cast<std::uintptr_t>(index));
}

std::uintptr_t Reflection::FindObject(const std::string& className, const std::string& name) const {
    const std::int32_t id = FindName(name);
    if (id < 0) return 0;
    const std::int32_t count = ObjectCount();
    for (std::int32_t i = 0; i < count; ++i) {
        const std::uintptr_t o = Object(i);
        if (o && Or0<std::int32_t>(o + l_.name) == id && _stricmp(ClassName(o).c_str(), className.c_str()) == 0) return o;
    }
    return 0;
}

const std::vector<std::pair<std::string, Property>>& Reflection::Fields(std::uintptr_t type) const {
    if (const auto it = fields_.find(type); it != fields_.end()) return it->second;
    std::vector<std::pair<std::string, Property>> out;
    std::uintptr_t f = Ptr(type + l_.children);
    for (int n = 0; f && n < kMaxChain; ++n, f = Ptr(f + l_.next)) {
        Property p;
        p.at = f;
        p.type = ClassName(f);
        if (p.type.size() < 8 || p.type.compare(p.type.size() - 8, 8, "Property") != 0) {
            out.emplace_back(Name(f), p);  // a function, const, enum or state: kept by name, no layout
            continue;
        }
        p.offset = Or0<std::int32_t>(f + l_.offset);
        p.elementSize = Or0<std::int32_t>(f + l_.elementSize);
        p.arrayDim = Or0<std::int32_t>(f + l_.arrayDim);
        p.flags = Or0<std::uint32_t>(f + l_.flags);
        out.emplace_back(Name(f), p);
    }
    return fields_.emplace(type, std::move(out)).first->second;
}

std::optional<Property> Reflection::FindProperty(std::uintptr_t type, const std::string& name) const {
    std::unordered_map<std::string, std::optional<Property>>& known = properties_[type];
    if (const auto it = known.find(name); it != known.end()) return it->second;
    const auto search = [&]() -> std::optional<Property> {
        int depth = 0;
        for (std::uintptr_t t = type; t && depth < kMaxSuper; ++depth, t = Super(t))
            for (const auto& [n, p] : Fields(t))
                if (_stricmp(n.c_str(), name.c_str()) == 0 && p.type.size() > 8 && p.type.ends_with("Property")) return p;
        return std::nullopt;
    };
    return known.emplace(name, search()).first->second;
}

std::uintptr_t Reflection::FindFunction(std::uintptr_t cls, const std::string& name) const {
    for (int depth = 0; cls && depth < kMaxSuper; ++depth, cls = Super(cls))
        for (const auto& [n, p] : Fields(cls))
            if (_stricmp(n.c_str(), name.c_str()) == 0 && p.type == "Function") return p.at;
    return 0;
}

const std::vector<std::pair<std::string, Property>>& Reflection::Parameters(std::uintptr_t function) const {
    if (const auto it = parameters_.find(function); it != parameters_.end()) return it->second;
    std::vector<std::pair<std::string, Property>> out;
    for (const auto& [n, p] : Fields(function))
        if (p.flags & (CPF_Parm | CPF_ReturnParm)) out.emplace_back(n, p);
    return parameters_.emplace(function, std::move(out)).first->second;
}

std::int32_t Reflection::ParmsSize(std::uintptr_t function) const {
    std::int32_t size = 0;
    for (const auto& [n, p] : Parameters(function)) size = std::max(size, p.offset + p.elementSize * std::max(1, p.arrayDim));
    return size;
}

}  // namespace uht::ue2
