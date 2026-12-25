// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "scope_abi.h"
#include "waiting_list.h"

namespace {

using uht::unity::ClassifyScope;
using uht::unity::ScopedMethod;
using uht::unity::ScopeForward;
using View = uht::unity::profile::Scope::View;
using Param = ScopedMethod::Param;
using Return = ScopedMethod::Return;

ScopedMethod Method(bool isStatic, std::vector<Param> params, Return returns = Return::Word, std::string returnName = "System.Void") {
    ScopedMethod m;
    m.isStatic = isStatic;
    m.params = std::move(params);
    m.returns = returns;
    m.returnName = std::move(returnName);
    return m;
}

// What ClassifyScope refuses the overload with, or empty when it takes it.
std::string Refusal(View view, const ScopedMethod& m) {
    try {
        ClassifyScope(view, "Gun.Fire", m);
    } catch (const std::runtime_error& e) {
        return e.what();
    }
    return {};
}

bool Refused(View view, const ScopedMethod& m, const std::string& saying) { return Refusal(view, m).find(saying) != std::string::npos; }

void Registers() {
    // An instance method's parameters start in the second register.
    ScopeForward f = ClassifyScope(View::Clean, "Gun.Fire", Method(false, {Param::Real, Param::Word, Param::Real}));
    CHECK(f.realArgs == 0b1010 && !f.realReturn);
    // A static method's start in the first.
    f = ClassifyScope(View::Tracked, "Gun.Fire", Method(true, {Param::Real, Param::Word, Param::Real}));
    CHECK(f.realArgs == 0b0101);
    // From the fifth argument on a float is on the stack, as a word is.
    f = ClassifyScope(View::Clean, "Gun.Fire", Method(false, {Param::Word, Param::Word, Param::Word, Param::Real, Param::Real}));
    CHECK(f.realArgs == 0);
    // A ref float is a pointer.
    f = ClassifyScope(View::Clean, "Gun.Fire", Method(false, {Param::RealByRef}));
    CHECK(f.realArgs == 0);
    f = ClassifyScope(View::Clean, "Gun.Fire", Method(false, {}, Return::Real, "System.Single"));
    CHECK(f.realReturn && f.realArgs == 0);
}

void WordCount() {
    // Instance, six parameters and the MethodInfo are eight words.
    CHECK(Refusal(View::Clean, Method(false, std::vector<Param>(6, Param::Word))).empty());
    CHECK(Refused(View::Clean, Method(false, std::vector<Param>(7, Param::Word)), "takes 7 parameters, more than a scope forwards"));
    CHECK(Refusal(View::Clean, Method(true, std::vector<Param>(7, Param::Word))).empty());
    // A struct return counts a hidden pointer.
    CHECK(Refused(View::Clean, Method(false, std::vector<Param>(6, Param::Word), Return::Struct, "UnityEngine.Ray"), "more than a scope forwards"));
    CHECK(Refusal(View::Clean, Method(false, std::vector<Param>(5, Param::Word), Return::Struct, "UnityEngine.Ray")).empty());
}

void Floats() {
    CHECK(Refused(View::Clean, Method(false, {Param::RealUnknown}), "does not export il2cpp_type_is_byref"));
    // Past the registers it does not matter which it is.
    CHECK(Refusal(View::Clean, Method(false, {Param::Word, Param::Word, Param::Word, Param::RealUnknown})).empty());
    CHECK(Refused(View::Clean, Method(false, {Param::Real}, Return::Struct, "UnityEngine.Ray"), "returns a struct and takes a float or double"));
    CHECK(Refusal(View::Clean, Method(false, {Param::RealByRef}, Return::Struct, "UnityEngine.Ray")).empty());
}

void HeadDirection() {
    CHECK(Refusal(View::HeadDirection, Method(false, {Param::Word}, Return::Struct, "UnityEngine.Vector3")).empty());
    CHECK(Refused(View::HeadDirection, Method(false, {}, Return::Struct, "UnityEngine.Quaternion"),
                  "returns UnityEngine.Quaternion, and a head_direction scope needs a Vector3"));
    CHECK(Refused(View::HeadDirection, Method(false, {}), "returns System.Void, and a head_direction scope needs a Vector3"));
    CHECK(Refused(View::HeadDirection, Method(true, {Param::Real}), "which a head_direction or pointer scope cannot forward"));
}

void AimPoint() {
    CHECK(Refusal(View::AimPoint, Method(false, {Param::Word})).empty());
    CHECK(Refused(View::AimPoint, Method(true, {}), "[reticle] pointer_method Gun.Fire is static"));
    CHECK(Refused(View::AimPoint, Method(false, {}, Return::Struct, "UnityEngine.Vector2"), "must return void, a reference or an integer"));
    CHECK(Refused(View::AimPoint, Method(false, {}, Return::Real, "System.Single"), "must return void, a reference or an integer"));
    CHECK(Refused(View::AimPoint, Method(false, {Param::Real}), "which a head_direction or pointer scope cannot forward"));
}

void EachEye() {
    const auto refusal = [](const ScopedMethod& m) {
        try {
            ClassifyScope(View::Tracked, "Portals.LateUpdate", m, true);
        } catch (const std::runtime_error& e) {
            return std::string(e.what());
        }
        return std::string();
    };
    CHECK(refusal(Method(false, {})).empty());
    for (const ScopedMethod& m : {Method(true, {}), Method(false, {Param::Word}), Method(false, {}, Return::Word, "System.Int32")})
        CHECK(refusal(m) == "[[scope]] Portals.LateUpdate can run once for each eye only if it takes nothing, answers nothing and is not static");
}

void WaitsForTheEyes() {
    uht::unity::WaitingList<int> list;
    CHECK(list.Empty());
    for (const int i : {1, 2, 3}) list.Add(i);
    CHECK(!list.Empty());
    std::string ran;
    const auto note = [&](int i) { ran += std::to_string(i); };
    list.Run(note);
    list.Run(note);
    CHECK(ran == "123123");

    // The second ends VR, which forgets them all: the third is still run, and none after that.
    ran.clear();
    list.Run([&](int i) {
        note(i);
        if (i != 2) return;
        list.Run(note);
        list.Forget();
    });
    CHECK(ran == "123" && !list.Runs());
    list.Run(note);
    CHECK(ran == "123");

    // One that throws ends the run.
    list.Add(4);
    CHECK(uht::test::Throws([&] { list.Run([](int) { throw std::runtime_error("no such method"); }); }));
    CHECK(!list.Runs());
    list.Run(note);
    CHECK(ran == "1234");
    list.Forget();
    list.Run(note);
    CHECK(ran == "1234");
}

}  // namespace

void RunScopeTests() {
    WaitsForTheEyes();
    Registers();
    WordCount();
    Floats();
    HeadDirection();
    AimPoint();
    EachEye();
}
