// SPDX-License-Identifier: LicenseRef-Headstart AND MIT
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>

#include "kind_switch.h"

// The game's own reflection: its classes, their properties and functions, and
// calls into those functions the way the game's scripts make them. Layouts
// follow RED4ext.SDK (MIT, Copyright (c) 2020 - present Octavian Dima,
// github.com/WopsS/RED4ext.SDK) as of its patch 2.5 support; the functions it
// calls are found by name in the game's address file (discover.h).
//
// Every call here runs on the game's main thread (the frame tick backend.cpp hooks).
namespace uht::red::rtti {

// CName: FNV-1a 64 of the name, with "" and "None" as 0.
constexpr std::uint64_t Fnv1a64(std::string_view text) {
    std::uint64_t h = 0xCBF29CE484222325ull;
    for (const char c : text) {
        h ^= static_cast<std::uint8_t>(c);
        h *= 0x100000001B3ull;
    }
    return h;
}
constexpr std::uint64_t Name(std::string_view text) {
    const std::uint64_t h = Fnv1a64(text);
    return h == Fnv1a64("") || h == Fnv1a64("None") ? 0 : h;
}

struct Engine {
    void* (*getRtti)() = nullptr;           // CRTTISystem::Get
    void* stackVtbl = nullptr;              // CStack's vtable
    bool (*executeScripted)(void* function, void* stack, void* unused) = nullptr;
    bool (*executeNative)(void* function, void* stack) = nullptr;
    void** gameEngine = nullptr;            // the CGameEngine* global
    void* (*findProperty)(void* cls, std::uint64_t name) = nullptr;
    void* (*valuePtr)(void* property, void* instance) = nullptr;  // makes the script values when not yet made
    void (*decWeakRef)(void* instanceAndBlock) = nullptr;           // {instance, count block}; frees the block at the last
    TypeKinds kinds;
};
// Throws when `offset`, where the game's calls keep the object they are made
// on, is not where the calls made here put it.
void CheckStackContext(std::uint32_t offset);
// Takes the engine's entry points and reads the classes this layer needs.
// Throws when the reflection is not ready or not as expected.
void Init(const Engine& engine);
bool Ready();

// A class by its native or script name, or null.
void* Class(std::string_view name);
// The class of a scriptable object (its GetType).
void* ClassOf(const void* object);
// The same of what may not be a scriptable object: null when it plainly is not one.
void* ClassOfOrNull(const void* object);
// Whether `cls` is `base` or derives from it.
bool IsA(const void* cls, const void* base);

// A property of `cls` or a parent, by name: its type and where it lies in an
// instance. Null type when there is none.
struct Property {
    void* property = nullptr;
    void* type = nullptr;
    std::uint32_t offset = 0;
    // A script class's own property, which lies in the object's script
    // values and not in the object.
    bool inHolder = false;
};
Property FindProperty(void* cls, std::string_view name);
// Where the property's value lies in an object of its class, as the game finds it.
void* At(void* object, const Property& p);
std::uint64_t TypeName(const void* type);
std::uint32_t TypeSize(const void* type);
// The kinds of type the backend tells apart, as the game numbers them.
const TypeKinds& Kinds();
std::uint8_t TypeKind(const void* type);

// A member or static function of `cls` or a parent, by its short name, and
// with `params` parameters when that is not -1 (overloads share a short name).
void* Function(void* cls, std::string_view name, int params = -1);
// A global function by its short name.
void* GlobalFunction(std::string_view name);
// The function's return type, null for none.
void* ReturnType(const void* function);
std::uint32_t ParamCount(const void* function);
// The type of the function's parameter `i`.
void* ParamType(const void* function, std::uint32_t i);

// An enum member's value. Throws when the enum or the member is not there.
std::int64_t EnumValue(std::string_view enumName, std::string_view member);

// A strong reference the game handed out, released when this goes.
class Handle {
public:
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& o) noexcept : instance_(o.instance_), ref_(o.ref_) { o.instance_ = o.ref_ = nullptr; }
    Handle& operator=(Handle&& o) noexcept;
    ~Handle() { Release(); }

    void* get() const { return instance_; }
    explicit operator bool() const { return instance_ != nullptr; }
    // The object's count block: its identity while anything holds it.
    const void* Block() const { return ref_; }
    // The two words the game writes for a handle; for a call's result.
    void* Storage() { return &instance_; }

private:
    friend class Weak;
    Handle(void* instance, void* ref) : instance_(instance), ref_(ref) {}
    void Release();
    void* instance_ = nullptr;
    void* ref_ = nullptr;
};

// A weak reference to a scriptable object, which gives a strong one while the
// object is alive.
class Weak {
public:
    Weak() = default;
    Weak(const Weak&) = delete;
    Weak& operator=(const Weak&) = delete;
    Weak(Weak&& o) noexcept : instance_(o.instance_), ref_(o.ref_) { o.instance_ = o.ref_ = nullptr; }
    Weak& operator=(Weak&& o) noexcept;
    ~Weak() { Release(); }
    // Of a live object, through the reference it keeps to itself. Throws when
    // the object keeps none.
    static Weak Of(void* scriptable);
    // A strong reference, empty once the object has gone.
    Handle Lock() const;
    // The two words the game writes for a weak handle; for a call's result.
    void* Storage() { return &instance_; }
    // The object it was taken of, for comparison only.
    void* Of() const { return instance_; }
    // Whether it was taken of this live object, and not of one that was at
    // the same address before it.
    bool Is(void* scriptable) const;

private:
    void Release();
    void* instance_ = nullptr;
    void* ref_ = nullptr;
};

// Calls `function` on `self` (null for a static or global function) with
// arguments given as pointers to values of each parameter's type, writing the
// result to `out` (which must hold the return type; null when there is none).
// Throws when the argument count is wrong or the game reports the call failed.
void Call(void* self, void* function, void* out, std::initializer_list<void*> args);

// A call to a function returning a handle or a weak handle, as a strong
// reference (empty when the object is gone). Throws for any other result.
Handle CallForHandle(void* self, void* function, std::initializer_list<void*> args);

// One of the game instance's systems by class name, or null while there is
// no game instance or it keeps no such system.
void* System(std::string_view className);

}  // namespace uht::red::rtti
