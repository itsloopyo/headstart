// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "id_path.h"

#include <stdexcept>

#include "image_scan.h"

namespace uht::idt {
namespace {

bool Identifier(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s)
        if (!(c == '_' || c == ':' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) return false;
    return true;
}

}  // namespace

Path ParsePath(const std::string& text) {
    Path p;
    p.text = text;
    std::size_t at = 0;
    if (!text.empty() && text.front() == '<') {
        const std::size_t close = text.find('>');
        if (close == std::string::npos) throw std::invalid_argument("path '" + text + "' opens a <Class> it never closes");
        p.root = text.substr(1, close - 1);
        p.classRoot = true;
        at = close + 1;
    } else {
        at = text.find('.');
        p.root = text.substr(0, at);
        if (p.root != "game" && p.root != "client")
            throw std::invalid_argument("path '" + text + "' starts from '" + p.root + "', which is not game, client or <Class>");
    }
    if (!Identifier(p.root)) throw std::invalid_argument("path '" + text + "' has no root");
    while (at != std::string::npos && at < text.size()) {
        if (text[at] != '.') throw std::invalid_argument("path '" + text + "' needs a '.' before each field");
        const std::size_t next = text.find('.', at + 1);
        std::string field = text.substr(at + 1, next == std::string::npos ? std::string::npos : next - at - 1);
        const bool held = field.size() > 2 && field.front() == '<' && field.back() == '>';
        if (!Identifier(held ? field.substr(1, field.size() - 2) : field))
            throw std::invalid_argument("path '" + text + "' has an empty or malformed field");
        p.fields.push_back(std::move(field));
        at = next;
    }
    if (p.fields.empty()) throw std::invalid_argument("path '" + text + "' names no field");
    return p;
}

std::string RootClass(const Path& path) {
    if (path.classRoot) return path.root;
    return path.root == "game" ? "idGameLocal" : "idClientGame";
}

namespace {

BoundPath BindAny(const Path& path, const TypeInfo& types, const std::string* object) {
    BoundPath b;
    b.path = path;
    std::string cls = RootClass(path);
    if (!types.Class(cls)) throw std::runtime_error("path '" + path.text + "': the type tables have no class " + cls);
    for (std::size_t i = 0; i < path.fields.size(); ++i) {
        if (path.fields[i].front() == '<') {
            const std::string held = path.fields[i].substr(1, path.fields[i].size() - 2);
            if (i + 1 == path.fields.size())
                throw std::runtime_error("path '" + path.text + "' ends at <" + held + ">; it has to name a field of it");
            const ClassInfo* owner = types.Class(cls);
            if (!owner || owner->size == 0xFFFFFFFF || owner->size % 8 != 0)
                throw std::runtime_error("path '" + path.text + "': " + cls + " has no size to look for a <" + held + "> in");
            if (!types.Class(held)) throw std::runtime_error("path '" + path.text + "': the type tables have no class " + held);
            BoundPath::Step step;
            step.deref = true;
            step.held = held;
            step.span = static_cast<std::int32_t>(owner->size);
            step.slot = std::make_shared<std::atomic<std::int32_t>>(-1);
            b.steps.push_back(std::move(step));
            cls = held;
            continue;
        }
        const ClassInfo* in = nullptr;
        const Field* f = types.FindField(cls, path.fields[i], &in);
        if (!f) throw std::runtime_error("path '" + path.text + "': " + cls + " has no field " + path.fields[i]);
        const bool leaf = i + 1 == path.fields.size();
        if (!leaf) {
            if (f->declarator == "*") b.steps.push_back({f->offset, true});
            else if (f->declarator.empty() && types.Class(f->type)) b.steps.push_back({f->offset, false});
            else
                throw std::runtime_error("path '" + path.text + "': " + cls + "." + f->name + " is a " + f->type + f->declarator +
                                         ", which a path cannot go through");
            cls = f->type;
            continue;
        }
        b.leafOffset = f->offset;
        b.leafSize = f->size;
        if (object) {
            if (f->type != *object || (f->declarator != "*" && !f->declarator.empty()))
                throw std::runtime_error("path '" + path.text + "': " + f->name + " is a " + f->type + f->declarator + ", not a " +
                                         *object + " or a pointer to one");
            b.leaf = f->declarator == "*" ? BoundPath::Leaf::Pointer : BoundPath::Leaf::Object;
            b.leafType = f->type;
        } else if (f->declarator == "*") {
            b.leaf = BoundPath::Leaf::Pointer;
            b.leafSize = 8;
        } else if (!f->declarator.empty()) {
            throw std::runtime_error("path '" + path.text + "': " + f->name + " is an array (" + f->declarator + ")");
        } else if (f->type == "bool" && f->size == -1) {
            const std::optional<Bit> bit = BitfieldBool(*in, f->name);
            if (!bit)
                throw std::runtime_error("path '" + path.text + "': " + in->name + "." + f->name +
                                         " is a bitfield bool whose place the type tables do not give");
            b.leaf = BoundPath::Leaf::Bit;
            b.leafOffset = bit->byte;
            b.leafSize = 1;
            b.leafMask = bit->mask;
        } else if (f->type == "float") {
            b.leaf = BoundPath::Leaf::Float;
        } else if (f->type == "double") {
            b.leaf = BoundPath::Leaf::Double;
        } else if (f->size == 1 || f->size == 2 || f->size == 4 || f->size == 8) {
            b.leaf = BoundPath::Leaf::Int;
        } else {
            throw std::runtime_error("path '" + path.text + "': " + f->name + " is a " + f->type + " of " +
                                     std::to_string(f->size) + " bytes, not a number");
        }
    }
    return b;
}

// The value of type T at `at` as a double; nothing when it does not read.
template <class T>
std::optional<double> ReadAs(const cameraunlock::memory::Memory& mem, std::uintptr_t at) {
    T v{};
    if (!mem.Get(at, v)) return std::nullopt;
    return static_cast<double>(v);
}

// The object the leaf field is in.
std::optional<std::uintptr_t> Walk(const cameraunlock::memory::Memory& mem, const BoundPath& path, std::uintptr_t root) {
    std::uintptr_t at = root;
    if (!at) return std::nullopt;
    for (const BoundPath::Step& s : path.steps) {
        at += static_cast<std::uintptr_t>(static_cast<std::intptr_t>(s.offset));
        if (!s.held.empty()) {
            if (!s.vtable) throw std::logic_error("path '" + path.path.text + "': <" + s.held + "> has no vtable; FindVtables was not run");
            const auto holds = [&](std::int32_t slot, std::uintptr_t& object) {
                return mem.Get(at + static_cast<std::uintptr_t>(slot), object) && object && mem.Ptr(object) == s.vtable;
            };
            std::uintptr_t object = 0;
            std::int32_t slot = s.slot->load(std::memory_order_relaxed);
            if (slot < 0 || !holds(slot, object)) {
                for (slot = 0; slot < s.span && !holds(slot, object); slot += 8) {
                }
                if (slot >= s.span) return std::nullopt;
                s.slot->store(slot, std::memory_order_relaxed);
            }
            at = object;
            continue;
        }
        if (s.deref) {
            std::uintptr_t next = 0;
            if (!mem.Get(at, next) || !next) return std::nullopt;
            at = next;
        }
    }
    return at;
}

}  // namespace

BoundPath Bind(const Path& path, const TypeInfo& types) { return BindAny(path, types, nullptr); }

void FindVtables(BoundPath& path, const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map) {
    for (BoundPath::Step& s : path.steps) {
        if (s.held.empty()) continue;
        s.vtable = VtableOf(mem, map, s.held);
        if (!s.vtable) throw std::runtime_error("path '" + path.path.text + "': " + s.held + " has no RTTI vtable to know it by");
    }
}

BoundPath BindObject(const Path& path, const TypeInfo& types, const std::string& type) { return BindAny(path, types, &type); }

std::optional<std::uintptr_t> Address(const cameraunlock::memory::Memory& mem, const BoundPath& path, std::uintptr_t root) {
    if (path.leaf != BoundPath::Leaf::Object && path.leaf != BoundPath::Leaf::Pointer)
        throw std::logic_error("path '" + path.path.text + "' was not bound as an object path");
    const std::optional<std::uintptr_t> object = Walk(mem, path, root);
    if (!object) return std::nullopt;
    const std::uintptr_t at = *object + static_cast<std::uintptr_t>(static_cast<std::intptr_t>(path.leafOffset));
    if (path.leaf == BoundPath::Leaf::Object) return at;
    std::uintptr_t to = 0;
    if (!mem.Get(at, to) || !to) return std::nullopt;
    return to;
}

std::optional<double> Read(const cameraunlock::memory::Memory& mem, const BoundPath& path, std::uintptr_t root) {
    const std::optional<std::uintptr_t> object = Walk(mem, path, root);
    if (!object) return std::nullopt;
    const std::uintptr_t at = *object + static_cast<std::uintptr_t>(static_cast<std::intptr_t>(path.leafOffset));
    switch (path.leaf) {
        case BoundPath::Leaf::Float: return ReadAs<float>(mem, at);
        case BoundPath::Leaf::Double: return ReadAs<double>(mem, at);
        case BoundPath::Leaf::Pointer: {
            std::uintptr_t v = 0;
            if (!mem.Get(at, v)) return std::nullopt;
            return v ? 1.0 : 0.0;
        }
        case BoundPath::Leaf::Bit: {
            std::uint8_t v = 0;
            if (!mem.Get(at, v)) return std::nullopt;
            return v & path.leafMask ? 1.0 : 0.0;
        }
        case BoundPath::Leaf::Int:
            break;
        case BoundPath::Leaf::Object:
            throw std::logic_error("path '" + path.path.text + "' ends at an object, not a number");
    }
    switch (path.leafSize) {
        case 1: return ReadAs<std::int8_t>(mem, at);
        case 2: return ReadAs<std::int16_t>(mem, at);
        case 4: return ReadAs<std::int32_t>(mem, at);
        default: return ReadAs<std::int64_t>(mem, at);
    }
}

}  // namespace uht::idt
