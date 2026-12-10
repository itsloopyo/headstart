// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "field_chain.h"

#include <Windows.h>

#include <stdexcept>

#include <cameraunlock/memory/safe_memory.h>

namespace uht::re {
namespace {

bool ReadObjectField(void* object, int offset, void*& out) {
    __try {
        out = CU_SEH_LOAD(static_cast<void**>(RT_SEH_FIELD(object, offset)));
        return true;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}

}  // namespace

FieldChain::FieldChain(const rt::Type& from, const std::vector<std::string>& steps, const std::string& where, rt::Scene& scene)
    : scene_(&scene) {
    const rt::Tdb& tdb = rt::Tdb::Get();
    if (steps.empty()) throw std::logic_error(where + ": a field chain needs a step");
    const rt::Type* gameObject = tdb.FindType("via.GameObject");
    if (!gameObject) throw std::runtime_error(where + ": the type database has no via.GameObject");
    const rt::Type* holder = &from;
    std::string path = tdb.FullName(from);
    for (const std::string& name : steps) {
        if (name.size() > 1 && name[0] == '@') {
            const std::string typeName = name.substr(1);
            if (holder != gameObject) throw std::runtime_error(where + ": " + path + " holds a " + tdb.FullName(*holder) + ", not the via.GameObject " + name + " is taken from");
            const rt::Type* component = &rt::TypeNamed(where, typeName);
            if (!getComponent_)
                getComponent_ = reinterpret_cast<Find>(rt::MethodCodeTaking(where, "via.GameObject", "getComponent", "System.Type"));
            steps_.push_back({holder, -1, component, nullptr, name, path});
            path += ".@" + tdb.FullName(*component);
            holder = component;
            continue;
        }
        // A struct is held in place, so its bytes are no object to read a field from.
        if (tdb.ObjectType(*holder) == rt::kObjectTypeValue)
            throw std::runtime_error(where + ": " + path + " holds the struct " + tdb.FullName(*holder) + ", not an object with fields");
        const rt::Field field = tdb.FindField(*holder, name);
        if (field.offset < 0) throw std::runtime_error(where + ": " + tdb.FullName(*holder) + " has no field " + name);
        steps_.push_back({holder, field.offset, nullptr, nullptr, name, path});
        path += "." + name;
        try {
            holder = tdb.FindType(field.typeName);
        } catch (const std::exception& e) {
            throw std::runtime_error(where + ": " + path + " holds " + field.typeName + ": " + e.what());
        }
        // The last field may hold a type the database cannot name; only a step
        // after it needs one.
        if (!holder && &name != &steps.back())
            throw std::runtime_error(where + ": the type database has no " + field.typeName + ", which " + path + " holds");
    }
    path_ = path;
}

void FieldChain::Prepare(void* ctx) {
    for (Step& s : steps_)
        if (s.component) s.runtimeType = scene_->RuntimeType(ctx, *s.component);
}

bool FieldChain::Follow(void* ctx, void* object, void*& out, const rt::Type*& stray, int& strayStep) const {
    out = nullptr;
    stray = nullptr;
    strayStep = -1;
    const rt::Tdb& tdb = rt::Tdb::Get();
    void* at = object;
    for (std::size_t i = 0; i < steps_.size() && at; ++i) {
        const Step& s = steps_[i];
        if (!rt::Scene::Live(at)) return false;
        // The game can put an object of another type in a field between; it
        // holds nothing the next step reads.
        if (!tdb.Derives(rt::TypeOf(at), *s.from)) {
            stray = rt::TypeOf(at);
            strayStep = static_cast<int>(i);
            return true;
        }
        if (s.component)
            at = getComponent_(ctx, at, s.runtimeType);
        else if (!ReadObjectField(at, s.offset, at))
            return false;
    }
    out = at;
    return true;
}

}  // namespace uht::re
