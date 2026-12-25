// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "scopes.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "stereo_engine.h"
#include "waiting_list.h"

namespace uht::unity {
namespace {

namespace log = ::cameraunlock::logging;
using Word = std::uintptr_t;
using View = profile::Scope::View;

constexpr int kSlots = 32;
// A scope is looked for again this often until its type has loaded.
constexpr unsigned long long kTryAgainMs = 1000;

struct Slot {
    const profile::Scope* scope = nullptr;
    void* original = nullptr;
    std::size_t offset = 0;
    std::atomic<bool> told{false};
    // An each_eye method has thrown.
    bool threw = false;
};

// A detour is entered by the game with the scoped method's own arguments and nothing of
// ours, so what it needs is here: its slot by its template argument, the rest shared.
std::array<Slot, kSlots> g_slots;
int g_used = 0;
int g_running = 0;
ScopeTarget g_target;
Runtime* g_rt = nullptr;
const Runtime::Roots* g_roots = nullptr;

// The calls of each_eye methods that wait for the eyes: their slots, on what they were made and the MethodInfo they came with.
struct Waiting {
    int slot;
    Word self;
    Word method;
    GcHold hold;
};
WaitingList<Waiting> g_waiting;
bool g_wait = false, g_repeat = false;

// The first call that changed something is logged, once per scope.
void Tell(int slot, const char* what) {
    if (g_slots[slot].told.exchange(true)) return;
    log::Line("scope: %s.%s %s", g_slots[slot].scope->type.c_str(), g_slots[slot].scope->method.c_str(), what);
}

void Failed() {
    try {
        throw;
    } catch (const std::exception& e) {
        g_target.fail(e);
    } catch (const Il2CppExceptionWrapper& w) {
        g_target.fail(std::runtime_error("a UnityEngine call threw " + il::Describe(static_cast<il::Object*>(w.ex)) + " inside a [[scope]]"));
    } catch (...) {
        g_target.fail(std::runtime_error("a call inside a [[scope]] threw something that is neither a managed nor a C++ exception"));
    }
}

// The pose off (clean) or on (tracked) for one call, and back after it, thrown through or not.
class Run {
public:
    explicit Run(int slot) : clean_(g_slots[slot].scope->view == View::Clean) {
        ++g_running;
        try {
            if (clean_) {
                lookAgain_ = g_target.lookAside();
                cams_ = g_target.applied();
                for (il::Object* c : cams_) g_target.undo(c);
            } else if (g_target.lookIn(g_slots[slot].scope->onHud)) {
                inside_ = true;
            } else if (il::Object* c = g_target.tracked()) {
                cams_.push_back(c);
                g_target.apply(c);
            }
        } catch (...) {
            cams_.clear();
            lookAgain_ = nullptr;
            Failed();
        }
        if (inside_) Tell(slot, "ran with the camera where the head is");
        if (!cams_.empty()) Tell(slot, clean_ ? "ran with the pose taken off the camera" : "ran with the pose put on the camera");
    }
    ~Run() {
        try {
            if (inside_) g_target.lookAway();
            if (lookAgain_) lookAgain_();
            for (il::Object* c : cams_) {
                if (g_rt->Destroyed(c)) continue;
                if (clean_) g_target.apply(c);
                else g_target.undo(c);
            }
        } catch (...) {
            Failed();
        }
        --g_running;
    }
    Run(const Run&) = delete;
    Run& operator=(const Run&) = delete;

private:
    bool clean_;
    bool inside_ = false;
    std::function<void()> lookAgain_;
    std::vector<il::Object*> cams_;
};

using WordFn = Word (*)(Word, Word, Word, Word, Word, Word, Word, Word);

// Bit K of Mask set: the K-th of the first four arguments is a float or double, which
// arrives in XMM K, not in a general register. Taken and passed on as a double, its bits go
// through untouched.
template <int Mask, int K>
using Arg = std::conditional_t<((Mask >> K) & 1) != 0, double, Word>;

template <int N, int Mask>
Word WordScope(Arg<Mask, 0> a, Arg<Mask, 1> b, Arg<Mask, 2> c, Arg<Mask, 3> d, Word e, Word f, Word g, Word h) {
    Run run(N);
    using Fn = Word (*)(Arg<Mask, 0>, Arg<Mask, 1>, Arg<Mask, 2>, Arg<Mask, 3>, Word, Word, Word, Word);
    return reinterpret_cast<Fn>(g_slots[N].original)(a, b, c, d, e, f, g, h);
}

// float and double come back in XMM0; read as a double, the bits pass through untouched.
template <int N, int Mask>
double RealScope(Arg<Mask, 0> a, Arg<Mask, 1> b, Arg<Mask, 2> c, Arg<Mask, 3> d, Word e, Word f, Word g, Word h) {
    Run run(N);
    using Fn = double (*)(Arg<Mask, 0>, Arg<Mask, 1>, Arg<Mask, 2>, Arg<Mask, 3>, Word, Word, Word, Word);
    return reinterpret_cast<Fn>(g_slots[N].original)(a, b, c, d, e, f, g, h);
}

template <int N>
Word EachEyeScope(Word self, Word method, Word c, Word d, Word e, Word f, Word g, Word h) {
    // What one that waited calls does not wait for itself.
    if ((g_wait || g_repeat) && !g_waiting.Runs()) {
        g_waiting.Add({N, self, method, GcHold(g_rt->Api(), reinterpret_cast<il::Object*>(self))});
        if (g_wait) return 0;
    }
    return WordScope<N, 0>(self, method, c, d, e, f, g, h);
}

// A method returning a Vector3 is handed where to write it as its first argument.
template <int N>
Word DirectionScope(Word out, Word b, Word c, Word d, Word e, Word f, Word g, Word h) {
    const Word r = reinterpret_cast<WordFn>(g_slots[N].original)(out, b, c, d, e, f, g, h);
    try {
        Vector3 forward{};
        if (!g_target.forward(forward)) return r;
        for (const MemberPath& p : g_slots[N].scope->unless) {
            const PathValue v = g_rt->Evaluate(p, *g_roots);
            if (v.Ok() && g_rt->Truthy(v.value)) return r;
        }
        *reinterpret_cast<Vector3*>(out) = forward;
        Tell(N, "returned where the head looks");
    } catch (...) {
        Failed();
    }
    return r;
}

// The aim point in the instance's x and y for one call, and the game's own back after it.
class Point {
public:
    Point(int slot, Word self) {
        try {
            float x = 0, y = 0;
            if (!g_target.aimPoint(x, y)) return;
            at_ = reinterpret_cast<float*>(self + g_slots[slot].offset);
            saved_[0] = at_[0];
            saved_[1] = at_[1];
            at_[0] = x;
            at_[1] = y;
        } catch (...) {
            at_ = nullptr;
            Failed();
        }
        if (at_) Tell(slot, "drew the pointer where the aim lands");
    }
    ~Point() {
        if (!at_) return;
        at_[0] = saved_[0];
        at_[1] = saved_[1];
    }
    Point(const Point&) = delete;
    Point& operator=(const Point&) = delete;

private:
    float* at_ = nullptr;
    float saved_[2]{};
};

template <int N>
Word PointerScope(Word self, Word b, Word c, Word d, Word e, Word f, Word g, Word h) {
    Point point(N, self);
    return reinterpret_cast<WordFn>(g_slots[N].original)(self, b, c, d, e, f, g, h);
}

template <int... I>
constexpr std::array<void*, sizeof...(I)> DirectionScopes(std::integer_sequence<int, I...>) {
    return {reinterpret_cast<void*>(&DirectionScope<I>)...};
}

template <int... I>
constexpr std::array<void*, sizeof...(I)> PointerScopes(std::integer_sequence<int, I...>) {
    return {reinterpret_cast<void*>(&PointerScope<I>)...};
}

template <int... I>
constexpr std::array<void*, sizeof...(I)> EachEyeScopes(std::integer_sequence<int, I...>) {
    return {reinterpret_cast<void*>(&EachEyeScope<I>)...};
}

constexpr int kMasks = 16;

template <int Mask, int... I>
constexpr std::array<void*, sizeof...(I)> Masked(std::integer_sequence<int, I...>, bool real) {
    if (real) return {reinterpret_cast<void*>(&RealScope<I, Mask>)...};
    return {reinterpret_cast<void*>(&WordScope<I, Mask>)...};
}

template <int... M>
constexpr std::array<std::array<void*, kSlots>, sizeof...(M)> ByMask(std::integer_sequence<int, M...>, bool real) {
    return {Masked<M>(std::make_integer_sequence<int, kSlots>{}, real)...};
}

const std::array<std::array<void*, kSlots>, kMasks> kWord = ByMask(std::make_integer_sequence<int, kMasks>{}, false);
const std::array<std::array<void*, kSlots>, kMasks> kReal = ByMask(std::make_integer_sequence<int, kMasks>{}, true);
const std::array<void*, kSlots> kDirection = DirectionScopes(std::make_integer_sequence<int, kSlots>{});
const std::array<void*, kSlots> kPointer = PointerScopes(std::make_integer_sequence<int, kSlots>{});
const std::array<void*, kSlots> kEachEye = EachEyeScopes(std::make_integer_sequence<int, kSlots>{});

bool IsReal(int code) { return code == il::kR4 || code == il::kR8; }

}  // namespace

Scopes::Scopes(Runtime& rt, const profile::Profile& profile, const Runtime::Roots& roots, ScopeTarget target)
    : rt_(rt), roots_(roots) {
    g_target = std::move(target);
    g_rt = &rt;
    g_roots = &roots_;
    for (const profile::Scope& s : profile.scopes) pending_.push_back(&s);
    if (profile.reticle && profile.reticle->pointer) {
        const profile::Pointer& p = *profile.reticle->pointer;
        pointer_.type = p.type;
        pointer_.method = p.method;
        pointer_.view = View::AimPoint;
        pointer_.field = p.field;
        pending_.push_back(&pointer_);
    }
}

// Where x and y of the field sit from the address the method is handed as its instance.
std::size_t Scopes::PointerOffset(const profile::Scope& s, il::Class* type) const {
    const il::Api& api = rt_.Api();
    // A struct's method may be entered boxed (through an adjustor thunk) or unboxed, depending on
    // the IL2CPP version, which moves the field by the object header either way.
    if (api.class_is_valuetype(type))
        throw std::runtime_error("[reticle] pointer: " + rt_.FullName(type) + " is a struct; the pointer must live on a class");
    il::Field* field = rt_.FieldOf(type, s.field, false);
    if (!field) throw std::runtime_error("[reticle] pointer: " + rt_.FullName(type) + " has no instance field " + s.field);
    const std::string kind = rt_.FullName(api.class_from_type(api.field_get_type(field)));
    if (kind != "UnityEngine.Vector2" && kind != "UnityEngine.Vector3")
        throw std::runtime_error("[reticle] pointer: " + rt_.FullName(type) + "." + s.field + " is a " + kind +
                                 ", not the Vector2 or Vector3 of a screen position");
    return api.field_get_offset(field);
}

bool Scopes::Running() { return g_running > 0; }

void Scopes::Wait(bool wait) { g_wait = wait; }

bool Scopes::Waits() { return g_wait; }

void Scopes::Repeat(bool repeat) { g_repeat = repeat; }

bool Scopes::HasWaiting() { return !g_waiting.Empty(); }

void Scopes::RunWaiting(const std::function<void(bool centred)>& centreLens) {
    g_waiting.Run([&](const Waiting& w) {
        if (rt_.Destroyed(reinterpret_cast<il::Object*>(w.self))) return;
        const bool centred = centreLens && g_slots[w.slot].scope->fillsView;
        if (centred) centreLens(true);
        try {
            // At an eye the camera is where the eye is already.
            std::optional<Run> run;
            if (!centreLens) run.emplace(w.slot);
            reinterpret_cast<WordFn>(g_slots[w.slot].original)(w.self, w.method, 0, 0, 0, 0, 0, 0);
        } catch (const Il2CppExceptionWrapper& e) {
            if (!std::exchange(g_slots[w.slot].threw, true))
                log::Line("scope: %s.%s threw (later throws there are not logged): %s", g_slots[w.slot].scope->type.c_str(), g_slots[w.slot].scope->method.c_str(),
                          il::Describe(static_cast<il::Object*>(e.ex)).c_str());
        }
        if (centred) centreLens(false);
    });
}

void Scopes::ForgetWaiting() { g_waiting.Forget(); }

void Scopes::Update() {
    if (pending_.empty() || GetTickCount64() < nextTry_) return;
    nextTry_ = GetTickCount64() + kTryAgainMs;
    for (std::size_t i = pending_.size(); i-- > 0;) {
        const profile::Scope& s = *pending_[i];
        il::Class* type = rt_.Find(s.type);
        if (!type) {
            if (std::find(waiting_.begin(), waiting_.end(), s.type) == waiting_.end()) {
                waiting_.push_back(s.type);
                log::Line("scope: no single type %s is loaded yet; %s.%s is detoured once one is", s.type.c_str(), s.type.c_str(), s.method.c_str());
            }
            continue;
        }
        pending_.erase(pending_.begin() + static_cast<std::ptrdiff_t>(i));
        Hook(s, type);
    }
}

ScopedMethod Scopes::Describe(const il::Method* m) const {
    const il::Api& api = rt_.Api();
    ScopedMethod method;
    std::uint32_t impl = 0;
    method.isStatic = (api.method_get_flags(m, &impl) & il::kMethodStatic) != 0;
    const unsigned params = api.method_get_param_count(m);
    const il::Type* returnType = api.method_get_return_type(m);
    const int returns = api.type_get_type(returnType);
    // A ref float return is a pointer, back in RAX.
    if (IsReal(returns) && !(api.type_is_byref && api.type_is_byref(returnType))) method.returns = ScopedMethod::Return::Real;
    else if (returns == il::kValueType || returns == il::kGenericInst) method.returns = ScopedMethod::Return::Struct;
    method.returnName = rt_.FullName(api.class_from_type(returnType));
    for (unsigned p = 0; p < params; ++p) {
        const il::Type* paramType = api.method_get_param(m, p);
        method.params.push_back(!IsReal(api.type_get_type(paramType)) ? ScopedMethod::Param::Word
                                : !api.type_is_byref                  ? ScopedMethod::Param::RealUnknown
                                : api.type_is_byref(paramType)        ? ScopedMethod::Param::RealByRef
                                                                      : ScopedMethod::Param::Real);
    }
    return method;
}

void Scopes::Hook(const profile::Scope& s, il::Class* type) {
    const il::Api& api = rt_.Api();
    const std::string name = s.type + "." + s.method;
    // What waits is held as an object, which a struct's instance is not.
    if (s.eachEye && api.class_is_valuetype(type)) throw std::runtime_error("[[scope]] " + name + ": " + rt_.FullName(type) + " is a struct, which cannot run once for each eye");
    const std::size_t offset = s.view == View::AimPoint ? PointerOffset(s, type) : 0;
    int hooked = 0;
    void* iter = nullptr;
    while (const il::Method* m = api.class_get_methods(type, &iter)) {
        if (s.method != api.method_get_name(m) || !m->pointer) continue;
        const ScopeForward forward = ClassifyScope(s.view, name, Describe(m), s.eachEye);
        if (g_used == kSlots) throw std::runtime_error("[[scope]] " + name + ": more than " + std::to_string(kSlots) + " scoped methods");
        const int n = g_used++;
        void* detour = s.view == View::HeadDirection ? kDirection[n]
                       : s.view == View::AimPoint    ? kPointer[n]
                       : s.eachEye                   ? kEachEye[n]
                       : forward.realReturn          ? kReal[forward.realArgs][n]
                                                     : kWord[forward.realArgs][n];
        g_slots[n].scope = &s;
        g_slots[n].offset = offset;
        cameraunlock::hooks::InstallHookOrThrow(m->pointer, detour, &g_slots[n].original, ("[[scope]] " + name).c_str());
        ++hooked;
    }
    if (hooked == 0) throw std::runtime_error("[[scope]] " + name + ": " + rt_.FullName(type) + " declares no such method with compiled code");
    const char* what = s.view == View::Clean      ? "runs with the clean camera"
                       : s.view == View::Tracked  ? "runs with the tracked camera"
                       : s.view == View::AimPoint ? "draws the pointer from where the aim lands"
                                                  : "returns where the head looks";
    log::Line("scope: %s %s (%d overload(s))", name.c_str(), what, hooked);
}

}  // namespace uht::unity
