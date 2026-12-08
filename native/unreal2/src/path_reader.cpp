// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "path_reader.h"

#include <algorithm>
#include <cstdio>
#include <vector>

namespace uht::ue2 {
namespace {

const std::string kReturnValue = "ReturnValue";

// The path as far as its first `steps` segments, for a reason it did not read.
std::string Walked(const Path& path, std::size_t steps) {
    std::string out = path.root;
    for (std::size_t i = 0; i < steps; ++i) out += "." + path.segments[i].names[0] + (path.segments[i].call ? "()" : "");
    return out;
}

}  // namespace

std::optional<Value> PathReader::ReadProperty(const Property& p, std::uintptr_t at, std::string& why) const {
    Value v;
    const std::string& t = p.type;
    // A leaf in memory that has gone is unreadable, never 0: a gate reading 0 would stand
    // aside without its `unreadable` rule being asked.
    bool ok = true;
    const auto read = [&](std::uintptr_t a, auto zero) {
        decltype(zero) x = zero;
        if (!ReadBytes(a, &x, sizeof(x))) ok = false;
        return x;
    };
    if (t == "BoolProperty") {
        const std::uint32_t mask = refl_.BoolMask(p);
        if (!mask || (mask & (mask - 1))) {
            char hex[16];
            std::snprintf(hex, sizeof(hex), "0x%x", mask);
            why = std::string("its bool mask ") + hex + " is not one bit";
            return std::nullopt;
        }
        v.kind = Value::Kind::Bool;
        v.i = (read(at, std::uint32_t{}) & mask) != 0;
    } else if (t == "ByteProperty") {
        v.i = read(at, std::uint8_t{});
    } else if (t == "IntProperty") {
        v.i = read(at, std::int32_t{});
    } else if (t == "FloatProperty") {
        v.kind = Value::Kind::Real;
        v.real = read(at, float{});
    } else if (t == "ObjectProperty" || t == "ClassProperty") {
        v.kind = Value::Kind::Object;
        v.object = read(at, std::uintptr_t{});
    } else if (t == "NameProperty") {
        v.kind = Value::Kind::Name;
        v.name = refl_.NameOf(read(at, std::int32_t{}));
    } else if (t == "StrProperty" || t == "ArrayProperty") {
        // {Data, Num, Max}; a string's Num counts its terminator.
        const std::int32_t num = read(at + 4, std::int32_t{});
        v.i = t == "StrProperty" ? std::max(0, num - 1) : num;
    } else if (t == "StringProperty") {
        // Unreal Engine 1's fixed-length string, read as its length.
        v.i = static_cast<std::int64_t>(Narrow(at, static_cast<std::size_t>(std::max(1, p.elementSize))).size());
    } else {
        why = "it is a " + t + ", which reads as no single value";
        return std::nullopt;
    }
    if (!ok) {
        why = "its value does not read";
        return std::nullopt;
    }
    return v;
}

std::optional<Value> PathReader::Read(const Path& path, std::uintptr_t root, std::string& why, bool* missing) {
    if (missing) *missing = false;
    if (!root) {
        why = path.root + " is null";
        return std::nullopt;
    }
    Value v;
    v.kind = Value::Kind::Object;
    v.object = root;
    for (std::size_t step = 0; step < path.segments.size(); ++step) {
        const Path::Segment& seg = path.segments[step];
        if (v.kind != Value::Kind::Object || !v.object) {
            why = Walked(path, step) + (v.kind == Value::Kind::Object ? " is null" : " is no object");
            return std::nullopt;
        }
        const std::uintptr_t obj = v.object;
        const std::uintptr_t cls = refl_.Class(obj);
        if (seg.call) {
            const std::string& name = seg.names[0];
            auto [it, fresh] = functions_.try_emplace({cls, name}, 0);
            if (fresh) it->second = refl_.FindFunction(cls, name);
            const std::uintptr_t fn = it->second;
            if (!fn) {
                why = refl_.ClassName(obj) + " has no function " + name;
                if (missing) *missing = true;
                return std::nullopt;
            }
            const std::string& want = seg.out.empty() ? kReturnValue : seg.out;
            std::optional<Property> result;
            for (const auto& [n, p] : refl_.Parameters(fn))
                if (_stricmp(n.c_str(), want.c_str()) == 0) result = p;
            if (!result) {
                why = name + " has no parameter " + want;
                if (missing) *missing = true;
                return std::nullopt;
            }
            std::vector<std::uint8_t> params = ParmsBlock(refl_.ParmsSize(fn));
            invoke_(obj, fn, params.data());
            auto read = ReadProperty(*result, reinterpret_cast<std::uintptr_t>(params.data()) + result->offset, why);
            if (!read) return std::nullopt;
            v = *read;
            continue;
        }
        std::optional<Property> prop;
        for (const std::string& name : seg.names)
            if ((prop = refl_.FindProperty(cls, name))) break;
        if (!prop) {
            why = refl_.ClassName(obj) + " has no property " + (seg.names.size() == 1 ? seg.names[0] : "of " + seg.names[0] + "...");
            if (missing) *missing = true;
            return std::nullopt;
        }
        auto read = ReadProperty(*prop, obj + prop->offset, why);
        if (!read) {
            why = Walked(path, step) + "." + seg.names[0] + ": " + why;
            return std::nullopt;
        }
        v = *read;
    }
    return v;
}

}  // namespace uht::ue2
