// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "gate.h"

#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>
#include <cameraunlock/re_engine/scene.h>
#include <cameraunlock/re_engine/tdb.h>

#include "rt/rt.h"

namespace uht::re {
namespace {

namespace log = cameraunlock::logging;

// A component not found is looked for this often, not on every frame. One found
// is looked for again every rt::kSearchEveryFrames anyway, as Player does, so
// one left behind by a scene change that still reads as its type is not read
// for long.
constexpr int kSearchMissingFrames = 30;

bool IsReference(const rt::Tdb& tdb, const rt::Type& t) {
    const std::uint32_t objectType = tdb.ObjectType(t);
    return objectType == rt::kObjectTypeObject || objectType == rt::kObjectTypeArray || objectType == rt::kObjectTypeString ||
           objectType == rt::kObjectTypeDelegate;
}

// Whether holds_when can read what a getter chain answers. The answer comes
// back in a register only for a bool, an integer, an enum or an object; a
// struct would be written through a pointer the call does not pass.
bool Reads(const rt::Tdb& tdb, profile::GateCheck::HoldsWhen holdsWhen, const rt::Type* answer) {
    using HoldsWhen = profile::GateCheck::HoldsWhen;
    if (!answer) return false;
    switch (holdsWhen) {
        case HoldsWhen::True: return tdb.FullName(*answer) == "System.Boolean";
        case HoldsWhen::Null:
        case HoldsWhen::NotNull: return IsReference(tdb, *answer);
        case HoldsWhen::ZeroOrMore: return tdb.IntegerSize(*answer) >= 4;
        case HoldsWhen::NotZero: return false;
        case HoldsWhen::OtherThan:
            return tdb.IntegerSize(*answer) > 0 && tdb.Parent(*answer) && tdb.FullName(*tdb.Parent(*answer)) == "System.Enum";
    }
    return false;
}

// Whether the value a check read means the frame is not gameplay.
bool Holds(profile::GateCheck::HoldsWhen holdsWhen, std::uintptr_t value, const std::vector<std::int64_t>& constants,
           std::uint32_t constantSize) {
    using HoldsWhen = profile::GateCheck::HoldsWhen;
    switch (holdsWhen) {
        case HoldsWhen::True: return (value & 0xFF) != 0;
        case HoldsWhen::Null: return value == 0;
        case HoldsWhen::NotNull: return value != 0;
        case HoldsWhen::ZeroOrMore: return static_cast<std::int32_t>(value) >= 0;
        case HoldsWhen::NotZero: return value != 0;
        case HoldsWhen::OtherThan: {
            // Only the enum's own bytes come back meaningful in the register.
            const std::uint64_t mask = constantSize >= 8 ? ~0ull : (1ull << (constantSize * 8)) - 1;
            return std::none_of(constants.begin(), constants.end(),
                                [&](std::int64_t k) { return (value & mask) == (static_cast<std::uint64_t>(k) & mask); });
        }
    }
    return false;
}

using Static = std::uintptr_t (*)(void* ctx);
using Getter = std::uintptr_t (*)(void* ctx, void* self);
using FloatStatic = float (*)(void* ctx);

// A getter is asked only of an object that reads as the type it is declared
// on (`on`), or as a live one where that is an interface; a manager torn down
// by a scene change reads as false.
bool Callable(void* self, const rt::Type* on) { return on ? rt::Scene::IsA(self, on) : rt::Scene::Live(self); }

bool CallGetter(void* fn, void* ctx, void* self, const rt::Type* on, std::uintptr_t& out) {
    if (!Callable(self, on)) return false;
    out = reinterpret_cast<Getter>(fn)(ctx, self);
    return true;
}

// A getter taking one enum, asked with each of `args` in turn: 1 once it
// answers true for one, 0 when it does for none.
bool CallAsked(void* fn, void* ctx, void* self, const rt::Type* on, const std::int64_t* args, std::size_t count, std::uintptr_t& out) {
    using Asked = std::uintptr_t (*)(void* ctx, void* self, std::uintptr_t arg);
    if (!Callable(self, on)) return false;
    out = 0;
    for (std::size_t i = 0; i < count && !out; ++i)
        out = (reinterpret_cast<Asked>(fn)(ctx, self, static_cast<std::uintptr_t>(args[i])) & 0xFF) != 0;
    return true;
}

// A field of an object torn down under us does not read.
bool ReadField(void* self, int offset, std::uint32_t size, std::uintptr_t& out) {
    __try {
        out = 0;
        CU_SEH_MEMCPY(&out, RT_SEH_FIELD(self, offset), size);
        return true;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}

}  // namespace

Gate::Gate(const std::vector<profile::GateCheck>& checks, rt::Scene& scene, const std::string& section)
    : scene_(&scene), section_(section) {
    const rt::Tdb& tdb = rt::Tdb::Get();
    globalSpeed_ = rt::StaticMethodCode("via.Application", "get_GlobalSpeed", 0, "System.Single");
    const rt::Type* component = tdb.FindType("via.Component");
    if (!component) throw std::runtime_error("the type database has no via.Component");
    for (const profile::GateCheck& spec : checks) checks_.push_back(Resolve(spec, *component));
    components_.assign(checks_.size(), Found{});
}

Gate::Check Gate::Resolve(const profile::GateCheck& spec, const rt::Type& component) const {
    const rt::Tdb& tdb = rt::Tdb::Get();
    const rt::Type* t = tdb.FindType(spec.singleton);
    if (!t) throw std::runtime_error(section_ + " names " + spec.singleton + ", which the game does not have");
    // With arg, the chain's last getter is the one taking the enum.
    const bool askedHere = !spec.args.empty() && spec.then.empty();
    const rt::Method getter = spec.method.empty() ? rt::Method{}
                              : askedHere         ? tdb.FindMethodTaking(*t, spec.method, spec.argEnum)
                                                  : tdb.FindMethod(*t, spec.method, 0);
    if (!spec.method.empty() && !getter.fn)
        throw std::runtime_error(section_ + " " + spec.singleton + " has no " + spec.method + (askedHere ? " taking a " + spec.argEnum : "") +
                                 " with code");
    if (askedHere && getter.isStatic)
        throw std::runtime_error(section_ + " " + spec.singleton + "." + spec.method + " is static, and arg asks a getter called on an object");
    // The object read: none for a static getter (a static class such as
    // Village's app.PauseProxy), else the singleton's static get_Instance,
    // else the component of that type in the scene.
    const rt::Method instance = tdb.FindMethod(*t, "get_Instance", 0);
    From from = From::GetInstance;
    std::string found = "get_Instance";
    if (getter.fn && getter.isStatic) {
        from = From::None;
        found = "a static getter";
    } else if (!instance.fn || !instance.isStatic) {
        if (!tdb.Derives(t, component))
            throw std::runtime_error(section_ + " " + spec.singleton +
                                     " has no static get_Instance and is no component, so it is not a singleton" +
                                     (spec.method.empty() ? "" : ", and its " + spec.method + " is not static"));
        from = From::Component;
        found = "the scene's component of its type";
    }
    Check check{spec, instance.fn, spec.field.empty() ? getter.fn : nullptr, from, t};
    if (!spec.field.empty()) {
        const rt::Field field = tdb.FindField(*t, spec.field);
        if (field.offset < 0) throw std::runtime_error(section_ + " " + spec.singleton + " has no field " + spec.field);
        if (!field.integerSize)
            throw std::runtime_error(section_ + " " + spec.singleton + "." + spec.field + " is a " + field.typeName +
                                     ", not a bool, an integer or an enum");
        check.fieldOffset = field.offset;
        check.fieldSize = field.integerSize;
        log::Line("%s: %s.%s (%s), found by %s, reads %s while it is not zero", section_.c_str(), spec.singleton.c_str(),
                  spec.field.c_str(), field.typeName.c_str(), found.c_str(), spec.reason.c_str());
        return check;
    }
    std::string chain = spec.singleton + "." + spec.method;
    const rt::Type* answer = ResolveThen(spec, getter, check, chain);
    check.answer = answer;
    const std::string answers = answer ? tdb.FullName(*answer) : "a type the database does not give";
    if (!Reads(tdb, spec.holdsWhen, answer))
        throw std::runtime_error(section_ + " " + chain + " answers " + answers + ", which its holds_when does not read (\"true\" a System.Boolean, "
                                 "\"null\" and \"not_null\" an object, \"zero_or_more\" an integer or an enum of 4 bytes or more, "
                                 "\"other_than\" an enum)");
    if (!spec.args.empty()) {
        // The getter was found by this parameter type, so the type is there.
        const rt::Type& asked = *tdb.FindType(spec.argEnum);
        for (const std::string& name : spec.args) {
            check.args.push_back(tdb.EnumConstant(asked, name));
            log::Line("%s: %s.%s is %lld in the type database", section_.c_str(), spec.argEnum.c_str(), name.c_str(),
                      static_cast<long long>(check.args.back()));
        }
    }
    if (spec.holdsWhen == profile::GateCheck::HoldsWhen::OtherThan) {
        check.constantSize = tdb.IntegerSize(*answer);
        for (const std::string& name : spec.values) {
            check.constants.push_back(tdb.EnumConstant(*answer, name));
            log::Line("%s: %s.%s is %lld in the type database", section_.c_str(), answers.c_str(), name.c_str(),
                      static_cast<long long>(check.constants.back()));
        }
    }
    log::Line("%s: %s, found by %s, reads %s", section_.c_str(), chain.c_str(), found.c_str(), spec.reason.c_str());
    return check;
}

const rt::Type* Gate::ResolveThen(const profile::GateCheck& spec, const rt::Method& getter, Check& check, std::string& chain) const {
    const rt::Tdb& tdb = rt::Tdb::Get();
    rt::Method at = getter;
    for (const std::string& step : spec.then) {
        // Each getter is called on the object the one before answered, so
        // that answer has to be a managed object, not a value.
        if (!at.returnType || (tdb.ObjectType(*at.returnType) != rt::kObjectTypeObject && !tdb.IsInterface(*at.returnType)))
            throw std::runtime_error(section_ + " " + chain + " answers " + (at.returnType ? tdb.FullName(*at.returnType) : "a type the database does not give") +
                                     ", not an object, so " + step + " cannot be called on it");
        // "app.Sub.get_X" calls get_X as app.Sub declares it, on an answer
        // that is an app.Sub: the answer's declared type is a base of it,
        // or an interface app.Sub may implement (Village's get_playerstatus
        // answers an app.IPlayerStatus, whose methods have no code). Which
        // it is, is read off the answer on every frame.
        const rt::Type* as = nullptr;
        std::string name = step;
        if (const std::size_t dot = step.rfind('.'); dot != std::string::npos) {
            const std::string typeName = step.substr(0, dot);
            as = tdb.FindType(typeName);
            if (!as) throw std::runtime_error(section_ + " then names " + typeName + ", which the game does not have");
            if (!tdb.Derives(as, *at.returnType) && !tdb.IsInterface(*at.returnType))
                throw std::runtime_error(section_ + " then names " + typeName + ", which is no " + tdb.FullName(*at.returnType) + ", what " +
                                         chain + " answers");
            // Through an interface the type database cannot say app.Sub
            // implements it, but app.Sub has to be a class an answer can be.
            if (tdb.IsInterface(*at.returnType) && (tdb.ObjectType(*as) != rt::kObjectTypeObject || tdb.IsInterface(*as)))
                throw std::runtime_error(section_ + " then names " + typeName + ", which is not a class, so " + chain +
                                         " (an interface) never answers one");
            name = step.substr(dot + 1);
        }
        const rt::Type& callee = as ? *as : *at.returnType;
        const std::string on = tdb.FullName(callee);
        const bool asked = !spec.args.empty() && &step == &spec.then.back();
        at = asked ? tdb.FindMethodTaking(as ? *as : *at.returnType, name, spec.argEnum) : tdb.FindMethod(as ? *as : *at.returnType, name, 0);
        if (!at.fn)
            throw std::runtime_error(section_ + " " + on + " has no " + name + (asked ? " taking a " + spec.argEnum : " taking nothing") + " with code");
        if (at.isStatic) throw std::runtime_error(section_ + " " + on + "." + step + " is static, so it cannot be called on what " + chain + " answers");
        check.then.push_back(at.fn);
        check.thenAs.push_back(as);
        check.thenOn.push_back(tdb.IsInterface(callee) ? nullptr : &callee);
        chain += "." + step;
    }
    return at.returnType;
}

void* Gate::Self(const Check& c, void* ctx, std::string& why) const {
    std::uintptr_t self = 0;
    switch (c.from) {
        case From::None: return nullptr;
        case From::GetInstance:
            self = reinterpret_cast<Static>(c.instance)(ctx);
            if (!self) why = c.spec.singleton + " has no instance";
            return reinterpret_cast<void*>(self);
        case From::Component: {
            Found& found = components_[static_cast<std::size_t>(&c - checks_.data())];
            ++found.frames;
            const bool stale = found.component && !rt::Scene::IsA(found.component, c.type);
            const bool due = found.frames >= (found.component ? rt::kSearchEveryFrames : kSearchMissingFrames);
            if (stale || due) {
                found.frames = 0;
                try {
                    found.component = scene_->FirstComponent(ctx, *c.type);
                } catch (const std::exception& e) {
                    // The search reads the scene through the game's own calls;
                    // a throw there is this frame unread, not the hook's end.
                    found.component = nullptr;
                    why = "looking for " + c.spec.singleton + " threw: " + e.what();
                    return nullptr;
                }
            }
            if (!found.component) why = "the scene has no " + c.spec.singleton;
            return found.component;
        }
    }
    return nullptr;
}

std::string Gate::HeldBy(void* ctx) {
    if (reinterpret_cast<FloatStatic>(globalSpeed_)(ctx) <= 0.001f) return "time stopped";
    std::string why;
    // A check that cannot be read holds the pose as well.
    return Ask(ctx, why) == Answer::Clear ? std::string() : why;
}

Gate::Answer Gate::Run(const Check& c, void* ctx, std::uintptr_t& value, std::string& why) const {
    value = 0;
    void* const self = Self(c, ctx, why);
    if (!self && c.from != From::None) return Answer::Unread;
    if (c.getter) {
        // The chain's last getter is the one asked with the check's args.
        const auto call = [&](void* fn, void* self, const rt::Type* on, bool last) {
            return last && !c.args.empty() ? CallAsked(fn, ctx, self, on, c.args.data(), c.args.size(), value)
                                           : CallGetter(fn, ctx, self, on, value);
        };
        if (c.from == From::None) value = reinterpret_cast<Static>(c.getter)(ctx);
        if (c.from != From::None && !call(c.getter, self, c.type, c.then.empty())) {
            why = c.spec.singleton + " does not read as a " + c.spec.singleton + ", so " + c.spec.method + " is not asked";
            return Answer::Unread;
        }
        for (std::size_t i = 0; i < c.then.size(); ++i) {
            // A null on the way (no player yet) is not this check's to hold.
            // Nor is an answer of another type than the step names.
            if (!value || (c.thenAs[i] && !rt::Scene::IsA(reinterpret_cast<void*>(value), c.thenAs[i]))) {
                value = 0;
                return Answer::Holds;
            }
            if (!call(c.then[i], reinterpret_cast<void*>(value), c.thenOn[i], i + 1 == c.then.size())) {
                why = c.spec.singleton + "." + c.spec.method + ": the object " + c.spec.then[i] + " is asked of does not read as its type";
                return Answer::Unread;
            }
        }
    } else if (!ReadField(self, c.fieldOffset, c.fieldSize, value)) {
        why = c.spec.singleton + "." + c.spec.field + " does not read";
        return Answer::Unread;
    }
    return Answer::Clear;
}

void* Gate::Object(void* ctx) const {
    if (checks_.empty()) return nullptr;
    std::uintptr_t value = 0;
    std::string why;
    return Run(checks_.front(), ctx, value, why) == Answer::Clear ? reinterpret_cast<void*>(value) : nullptr;
}

void* Gate::Instance(void* ctx) const {
    if (checks_.empty()) return nullptr;
    // A component singleton is the one Object found this frame.
    if (checks_.front().from == From::Component) return components_.front().component;
    std::string why;
    return Self(checks_.front(), ctx, why);
}

Gate::Answer Gate::Ask(void* ctx, std::string& why) const {
    why.clear();
    for (const Check& c : checks_) {
        std::uintptr_t value = 0;
        const Answer ran = Run(c, ctx, value, why);
        if (ran == Answer::Unread) return Answer::Unread;
        // A step not reached is not this check's to hold.
        if (ran == Answer::Holds) continue;
        if (Holds(c.spec.holdsWhen, value, c.constants, c.constantSize) && !::uht::profile::CutsceneLifted(c.spec)) {
            why = c.spec.reason;
            return Answer::Holds;
        }
    }
    return Answer::Clear;
}

}  // namespace uht::re
