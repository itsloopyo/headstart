// SPDX-License-Identifier: LicenseRef-Headstart AND MIT
// Copyright (c) 2026 itsloopyo

#include "rtti.h"

#include <Windows.h>
#include <psapi.h>

#include <atomic>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <unordered_map>

#include <cameraunlock/logging/file_log.h>

namespace uht::red::rtti {
namespace {

namespace log = cameraunlock::logging;

// Offsets into the game's reflection types (RED4ext.SDK RTTISystem.hpp,
// RTTITypes.hpp, Scripting/Functions.hpp, Scripting/CProperty.hpp,
// Scripting/Stack.hpp, Containers/DynArray.hpp).
constexpr std::size_t kRttiGetType = 0x00, kRttiGetClass = 0x10, kRttiGetEnum = 0x18, kRttiGetGlobalFunctions = 0x48,
                      kRttiGetClassByScriptName = 0x108;
constexpr std::size_t kTypeGetName = 0x08, kTypeGetSize = 0x10;
constexpr std::size_t kScriptableGetType = 0x08;
constexpr std::size_t kClassParent = 0x10, kClassFuncs = 0x48, kClassStaticFuncs = 0x58;
constexpr std::size_t kFunctionShortName = 0x10, kFunctionReturn = 0x18, kFunctionParams = 0x28, kFunctionFlags = 0xA8;
constexpr std::size_t kPropertyType = 0x00, kPropertyOffset = 0x20, kPropertyFlags = 0x28;
// CProperty::Flags::inValueHolder (RED4ext.SDK Scripting/CProperty.hpp).
constexpr unsigned kPropertyInHolderBit = 0x15;
constexpr std::size_t kEnumNames = 0x28, kEnumValues = 0x38;
constexpr std::size_t kEngineFramework = 0x348, kFrameworkGameInstance = 0x10, kGameInstanceGetSystem = 0x08;
// ISerializable's reference to itself: the instance, then its count block
// {strong, weak} (RED4ext.SDK ISerializable.hpp, Memory/SharedPtr.hpp).
constexpr std::size_t kSelfInstance = 0x08, kSelfRefCount = 0x10;

struct DynArray {
    void* entries = nullptr;
    std::uint32_t capacity = 0;
    std::uint32_t size = 0;
};

struct StackType {
    void* type;
    void* value;
};

struct Stack {
    void* vtbl;
    std::int64_t unk08;
    void* unk10;
    void* context18;
    void* context20;
    void* scriptableClass;
    StackType* args;
    std::uint32_t argsCount;
    StackType* result;
    std::uint8_t pad48[0x10];
};
static_assert(sizeof(Stack) == 0x58);

Engine g_engine;
void* g_rtti = nullptr;
void* g_scriptable = nullptr;
std::atomic<bool> g_ready{false};
std::unordered_map<std::uint64_t, void*> g_globals;
// What the frame tick looks up by name every frame, kept once found: the
// reflection's classes and functions live for the session. A function that is
// not found is not kept, so it is looked for again.
std::unordered_map<std::uint64_t, void*> g_systemTypes;
struct FunctionKey {
    const void* cls;
    std::uint64_t name;
    int params;
    bool operator==(const FunctionKey&) const = default;
};
struct FunctionKeyHash {
    std::size_t operator()(const FunctionKey& k) const {
        return std::hash<const void*>{}(k.cls) ^ (k.name * 0x9E3779B97F4A7C15ull) ^ static_cast<std::size_t>(k.params);
    }
};
std::unordered_map<FunctionKey, void*, FunctionKeyHash> g_functions;
std::atomic<bool> g_leakLogged{false};

template <class T>
T Field(const void* base, std::size_t offset) {
    T v;
    std::memcpy(&v, static_cast<const std::uint8_t*>(base) + offset, sizeof v);
    return v;
}

template <class Fn>
Fn Virtual(const void* object, std::size_t offset) {
    return Field<Fn>(Field<void*>(object, 0), offset);
}

const DynArray& Array(const void* base, std::size_t offset) {
    return *reinterpret_cast<const DynArray*>(static_cast<const std::uint8_t*>(base) + offset);
}

void* ByName(std::size_t slot, std::uint64_t name) {
    using Get = void* (*)(void*, std::uint64_t);
    return Virtual<Get>(g_rtti, slot)(g_rtti, name);
}

// A resident page is looked up page by page. VirtualQuery walks forward from
// the page to the end of the run of pages that share its state, which in the
// game's large heaps made each lookup of a game system cost about 0.6 ms: the
// player took 2.5 ms to read and each blackboard value 0.7 ms, against 15 us
// and 3 to 17 us this way (Cyberpunk 2077, measured in game).
bool Resident(const void* p, std::size_t n) {
    if (n == 0 || n > 0x1000) throw std::logic_error("a readable check of " + std::to_string(n) + " bytes, past the two pages it looks at");
    const auto first = reinterpret_cast<std::uintptr_t>(p) & ~std::uintptr_t{0xFFF};
    const auto last = (reinterpret_cast<std::uintptr_t>(p) + n - 1) & ~std::uintptr_t{0xFFF};
    PSAPI_WORKING_SET_EX_INFORMATION pages[2] = {};
    pages[0].VirtualAddress = reinterpret_cast<void*>(first);
    pages[1].VirtualAddress = reinterpret_cast<void*>(last);
    const DWORD count = first == last ? 1 : 2;
    if (!QueryWorkingSetEx(GetCurrentProcess(), pages, static_cast<DWORD>(count * sizeof pages[0])))
        throw std::runtime_error("QueryWorkingSetEx failed: " + std::to_string(GetLastError()));
    for (DWORD i = 0; i < count; ++i) {
        const auto& a = pages[i].VirtualAttributes;
        if (!a.Valid || (a.Win32Protection & (PAGE_NOACCESS | PAGE_GUARD))) return false;
    }
    return true;
}

bool Readable(const void* p, std::size_t n) {
    if (!p) return false;
    if (Resident(p, n)) return true;
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(p, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    const auto end = static_cast<const std::uint8_t*>(mbi.BaseAddress) + mbi.RegionSize;
    return static_cast<const std::uint8_t*>(p) + n <= end;
}

bool InGame(const void* p) {
    static const auto* base = reinterpret_cast<const std::uint8_t*>(GetModuleHandleW(nullptr));
    static const std::size_t size = [] {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        return static_cast<std::size_t>(reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew)->OptionalHeader.SizeOfImage);
    }();
    return p >= base && p < base + size;
}

void* Parent(const void* cls) { return Field<void*>(cls, kClassParent); }

void* GameInstance() {
    void* engine = *g_engine.gameEngine;
    if (!engine) return nullptr;
    void* framework = Field<void*>(engine, kEngineFramework);
    if (!framework) return nullptr;
    return Field<void*>(framework, kFrameworkGameInstance);
}

}  // namespace

void CheckStackContext(std::uint32_t offset) {
    if (offset != offsetof(Stack, context18))
        throw std::runtime_error("the game keeps a call's object " + std::to_string(offset) +
                                 " bytes into its stack, not where the calls made here put it");
}

void Init(const Engine& engine) {
    g_engine = engine;
    g_rtti = engine.getRtti();
    if (!g_rtti) throw std::runtime_error("the game's reflection is not up yet");
    g_scriptable = ByName(kRttiGetClass, Name("IScriptable"));
    if (!g_scriptable) throw std::runtime_error("the reflection has no IScriptable class");
    DynArray functions;
    using GetGlobals = void (*)(void*, DynArray*);
    Virtual<GetGlobals>(g_rtti, kRttiGetGlobalFunctions)(g_rtti, &functions);
    auto* list = static_cast<void**>(functions.entries);
    for (std::uint32_t i = 0; i < functions.size; ++i)
        g_globals.try_emplace(Field<std::uint64_t>(list[i], kFunctionShortName), list[i]);
    // The array was filled by the game's allocator; it is read for the session
    // and left.
    log::Line("rtti: the reflection is up, %u global functions", functions.size);
    g_ready.store(true, std::memory_order_release);
}

bool Ready() { return g_ready.load(std::memory_order_acquire); }

const TypeKinds& Kinds() { return g_engine.kinds; }

void* Class(std::string_view name) {
    const std::uint64_t n = Name(name);
    if (void* c = ByName(kRttiGetClass, n)) return c;
    return ByName(kRttiGetClassByScriptName, n);
}

void* ClassOf(const void* object) {
    using GetType = void* (*)(const void*);
    return Virtual<GetType>(object, kScriptableGetType)(object);
}

// The game's crash handler takes any fault first, even one caught here, so
// what may not be an object is looked at without touching anything that
// could fault: its vtable is the game's, and the slot read is readable.
void* ClassOfOrNull(const void* object) {
    if (!Readable(object, 8)) return nullptr;
    const void* vtbl = Field<const void*>(object, 0);
    if (!InGame(vtbl) || !Readable(static_cast<const std::uint8_t*>(vtbl) + kScriptableGetType, 8)) return nullptr;
    if (!InGame(Field<const void*>(vtbl, kScriptableGetType))) return nullptr;
    return ClassOf(object);
}

bool IsA(const void* cls, const void* base) {
    for (const void* c = cls; c; c = Parent(c))
        if (c == base) return true;
    return false;
}

Property FindProperty(void* cls, std::string_view name) {
    Property p;
    void* prop = g_engine.findProperty(cls, Name(name));
    if (!prop) return p;
    p.property = prop;
    p.type = Field<void*>(prop, kPropertyType);
    p.offset = Field<std::uint32_t>(prop, kPropertyOffset);
    p.inHolder = (Field<std::uint64_t>(prop, kPropertyFlags) >> kPropertyInHolderBit) & 1;
    return p;
}

void* At(void* object, const Property& p) { return g_engine.valuePtr(p.property, object); }

std::uint64_t TypeName(const void* type) {
    // A member function returning a CName returns it through a pointer it is handed.
    using GetName = std::uint64_t* (*)(const void*, std::uint64_t*);
    std::uint64_t name = 0;
    Virtual<GetName>(type, kTypeGetName)(type, &name);
    return name;
}

std::uint8_t TypeKind(const void* type) {
    using GetKind = std::uint8_t (*)(const void*);
    return Virtual<GetKind>(type, g_engine.kinds.slot)(type);
}

std::uint32_t TypeSize(const void* type) {
    using GetSize = std::uint32_t (*)(const void*);
    return Virtual<GetSize>(type, kTypeGetSize)(type);
}

void* Function(void* cls, std::string_view name, int params) {
    const FunctionKey key{cls, Name(name), params};
    if (const auto it = g_functions.find(key); it != g_functions.end()) return it->second;
    for (void* c = cls; c; c = Parent(c)) {
        for (const std::size_t list : {kClassStaticFuncs, kClassFuncs}) {
            const DynArray& a = Array(c, list);
            auto* fns = static_cast<void**>(a.entries);
            for (std::uint32_t i = 0; i < a.size; ++i)
                if (Field<std::uint64_t>(fns[i], kFunctionShortName) == key.name &&
                    (params < 0 || ParamCount(fns[i]) == static_cast<std::uint32_t>(params))) {
                    g_functions.emplace(key, fns[i]);
                    return fns[i];
                }
        }
    }
    return nullptr;
}

void* GlobalFunction(std::string_view name) {
    const auto it = g_globals.find(Name(name));
    return it == g_globals.end() ? nullptr : it->second;
}

void* ReturnType(const void* function) {
    void* prop = Field<void*>(function, kFunctionReturn);
    return prop ? Field<void*>(prop, kPropertyType) : nullptr;
}

std::uint32_t ParamCount(const void* function) { return Array(function, kFunctionParams).size; }

void* ParamType(const void* function, std::uint32_t i) {
    const DynArray& params = Array(function, kFunctionParams);
    if (i >= params.size) throw std::logic_error("a function has no parameter " + std::to_string(i));
    return Field<void*>(static_cast<void**>(params.entries)[i], kPropertyType);
}

std::int64_t EnumValue(std::string_view enumName, std::string_view member) {
    void* e = ByName(kRttiGetEnum, Name(enumName));
    if (!e) throw std::runtime_error("the reflection has no enum " + std::string(enumName));
    const DynArray& names = Array(e, kEnumNames);
    const DynArray& values = Array(e, kEnumValues);
    const std::uint64_t m = Name(member);
    for (std::uint32_t i = 0; i < names.size && i < values.size; ++i)
        if (static_cast<const std::uint64_t*>(names.entries)[i] == m) return static_cast<const std::int64_t*>(values.entries)[i];
    throw std::runtime_error("enum " + std::string(enumName) + " has no member " + std::string(member));
}

Handle& Handle::operator=(Handle&& o) noexcept {
    if (this != &o) {
        Release();
        instance_ = o.instance_;
        ref_ = o.ref_;
        o.instance_ = o.ref_ = nullptr;
    }
    return *this;
}

void Handle::Release() {
    if (ref_) {
        // The game holds its own reference to everything this layer is handed
        // (the player, its components, systems, blackboards), all of it read
        // on the main thread between frames, so ours is never the last. Were
        // it the last, the object is left alive rather than destroyed here.
        if (InterlockedDecrement(static_cast<volatile LONG*>(ref_)) == 0 && !g_leakLogged.exchange(true)) {
            log::Line("rtti: held the last reference to an object, which is left undestroyed");
        }
    }
    instance_ = ref_ = nullptr;
}

Weak Weak::Of(void* scriptable) {
    void* instance = Field<void*>(scriptable, kSelfInstance);
    void* ref = Field<void*>(scriptable, kSelfRefCount);
    if (instance != scriptable || !ref) throw std::runtime_error("an object keeps no reference to itself");
    Weak w;
    w.instance_ = instance;
    w.ref_ = ref;
    InterlockedIncrement(static_cast<volatile LONG*>(ref) + 1);
    return w;
}

bool Weak::Is(void* scriptable) const {
    return instance_ == scriptable && ref_ == Field<void*>(scriptable, kSelfRefCount);
}

Weak& Weak::operator=(Weak&& o) noexcept {
    if (this != &o) {
        Release();
        instance_ = o.instance_;
        ref_ = o.ref_;
        o.instance_ = o.ref_ = nullptr;
    }
    return *this;
}

void Weak::Release() {
    // Through the game's own release, which frees the count block when ours
    // was the last weak reference (a controller the game has let go of).
    if (ref_) {
        void* pair[2] = {instance_, ref_};
        g_engine.decWeakRef(pair);
    }
    instance_ = ref_ = nullptr;
}

Handle Weak::Lock() const {
    if (!ref_) return {};
    auto* strong = static_cast<volatile LONG*>(ref_);
    LONG uses = *strong;
    while (uses > 0) {
        const LONG was = InterlockedCompareExchange(strong, uses + 1, uses);
        if (was == uses) return Handle(instance_, ref_);
        uses = was;
    }
    return {};
}

void Call(void* self, void* function, void* out, std::initializer_list<void*> args) {
    const DynArray& params = Array(function, kFunctionParams);
    if (args.size() != params.size)
        throw std::logic_error("a call with " + std::to_string(args.size()) + " arguments to a function of " + std::to_string(params.size));
    StackType argv[8]{};
    if (args.size() > std::size(argv)) throw std::logic_error("a call with more than 8 arguments");
    auto* props = static_cast<void**>(params.entries);
    std::size_t i = 0;
    for (void* a : args) {
        argv[i].type = Field<void*>(props[i], kPropertyType);
        argv[i].value = a;
        ++i;
    }
    StackType result{};
    void* ret = ReturnType(function);
    if (ret && !out) throw std::logic_error("a call that drops a function's result");
    result.type = ret;
    result.value = out;
    Stack stack{};
    stack.vtbl = g_engine.stackVtbl;
    stack.context18 = self;
    stack.context20 = self;
    stack.scriptableClass = g_scriptable;
    stack.args = argv;
    stack.argsCount = static_cast<std::uint32_t>(args.size());
    stack.result = ret ? &result : nullptr;
    // The first bit of the function's flags marks a native one.
    const bool native = (Field<std::uint32_t>(function, kFunctionFlags) & 1u) != 0;
    const bool ok = native ? g_engine.executeNative(function, &stack) : g_engine.executeScripted(function, &stack, nullptr);
    if (!ok) throw std::runtime_error("the game refused a call");
}

Handle CallForHandle(void* self, void* function, std::initializer_list<void*> args) {
    void* ret = ReturnType(function);
    if (!ret) throw std::logic_error("a call for a handle to a function that returns nothing");
    const std::uint8_t kind = TypeKind(ret);
    if (kind == g_engine.kinds.handle) {
        Handle h;
        Call(self, function, h.Storage(), args);
        return h;
    }
    if (kind == g_engine.kinds.weakHandle) {
        Weak w;
        Call(self, function, w.Storage(), args);
        return w.Lock();
    }
    throw std::logic_error("a call for a handle to a function that returns a type of kind " + std::to_string(kind));
}

namespace {

// The class of a game system, checked to be one the first time it is named.
// Only a game system is handed to GetSystem.
void* SystemType(std::string_view className) {
    const std::uint64_t n = Name(className);
    if (const auto it = g_systemTypes.find(n); it != g_systemTypes.end()) return it->second;
    void* type = ByName(kRttiGetType, n);
    if (!type) type = Class(className);
    if (!type) throw std::runtime_error("the reflection has no class " + std::string(className));
    static void* const base = Class("gameIGameSystem");
    if (!base) throw std::runtime_error("the reflection has no gameIGameSystem");
    if (TypeKind(type) != g_engine.kinds.cls || !IsA(type, base)) throw std::runtime_error(std::string(className) + " is not a game system");
    g_systemTypes.emplace(n, type);
    return type;
}

}  // namespace

void* System(std::string_view className) {
    void* gi = GameInstance();
    if (!gi) return nullptr;
    void* type = SystemType(className);
    using GetSystem = void* (*)(void*, void*);
    void* system = Virtual<GetSystem>(gi, kGameInstanceGetSystem)(gi, type);
    if (!system) return nullptr;
    void* cls = ClassOfOrNull(system);
    // What the game hands back for a type it keeps no system of need not be one.
    if (!cls || !IsA(cls, type)) return nullptr;
    return system;
}

}  // namespace uht::red::rtti
