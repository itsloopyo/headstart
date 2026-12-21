// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "hooks.h"

#include <Windows.h>

#include <TlHelp32.h>
#include <intrin.h>

#include <algorithm>
#include <array>
#include <bit>
#include <climits>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/hooks/vtable_slot.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

namespace uht::exported::hooks {
namespace {

namespace cuhooks = ::cameraunlock::hooks;
namespace log = ::cameraunlock::logging;

using Caller = std::uint64_t (*)(void* function, const std::uint64_t* args);

struct Slot {
    void* original = nullptr;
    Caller call = nullptr;
    Handler handler = nullptr;
};
std::array<Slot, kSlots> g_slots;
thread_local std::uintptr_t t_returnsTo = 0;

#if defined(_WIN64)

// A detour takes the first four arguments where the hooked function is
// handed them, each in an integer register (rcx, rdx, r8, r9) or as a double
// in xmm0 to xmm3, and the four stack slots after them; a float return comes
// back in xmm0. A double carries a float's bits unchanged and the stack slots
// are passed on as they came, so one detour per pattern of float registers
// stands in for any function of up to eight arguments of eight bytes or less.
template <unsigned Floats, int I>
using RegArg = std::conditional_t<((Floats >> I) & 1u) != 0, double, std::uint64_t>;
template <bool FloatReturn>
using Ret = std::conditional_t<FloatReturn, double, std::uint64_t>;
template <unsigned F, bool R>
using Sig = Ret<R> (*)(RegArg<F, 0>, RegArg<F, 1>, RegArg<F, 2>, RegArg<F, 3>, std::uint64_t, std::uint64_t, std::uint64_t,
                       std::uint64_t);

template <class T>
std::uint64_t Bits(T v) {
    if constexpr (std::is_same_v<T, double>) return std::bit_cast<std::uint64_t>(v);
    else return v;
}
template <class T>
T FromBits(std::uint64_t b) {
    if constexpr (std::is_same_v<T, double>) return std::bit_cast<double>(b);
    else return b;
}

template <unsigned F, bool R>
std::uint64_t CallAs(void* function, const std::uint64_t* a) {
    return Bits(reinterpret_cast<Sig<F, R>>(function)(FromBits<RegArg<F, 0>>(a[0]), FromBits<RegArg<F, 1>>(a[1]),
                                                       FromBits<RegArg<F, 2>>(a[2]), FromBits<RegArg<F, 3>>(a[3]), a[4], a[5],
                                                       a[6], a[7]));
}

// The same with kCallArgs arguments, for a call the backend makes: the four
// further stack slots are passed too, which a callee taking fewer never reads.
template <unsigned F, bool R>
using WideSig = Ret<R> (*)(RegArg<F, 0>, RegArg<F, 1>, RegArg<F, 2>, RegArg<F, 3>, std::uint64_t, std::uint64_t, std::uint64_t,
                           std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t);
template <unsigned F, bool R>
std::uint64_t CallWide(void* function, const std::uint64_t* a) {
    return Bits(reinterpret_cast<WideSig<F, R>>(function)(FromBits<RegArg<F, 0>>(a[0]), FromBits<RegArg<F, 1>>(a[1]),
                                                           FromBits<RegArg<F, 2>>(a[2]), FromBits<RegArg<F, 3>>(a[3]), a[4], a[5],
                                                           a[6], a[7], a[8], a[9], a[10], a[11]));
}

template <int N, unsigned F, bool R>
Ret<R> Stand(RegArg<F, 0> a, RegArg<F, 1> b, RegArg<F, 2> c, RegArg<F, 3> d, std::uint64_t e, std::uint64_t f, std::uint64_t g,
             std::uint64_t h) {
    t_returnsTo = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    std::uint64_t args[kArgs] = {Bits(a), Bits(b), Bits(c), Bits(d), e, f, g, h};
    return FromBits<Ret<R>>(g_slots[N].handler(N, args));
}

// A stand-in for a function of up to kCallArgs arguments. One that takes
// fewer leaves the further slots as whatever its caller's frame holds there,
// which the original never reads.
template <int N, unsigned F, bool R>
Ret<R> WideStand(RegArg<F, 0> a, RegArg<F, 1> b, RegArg<F, 2> c, RegArg<F, 3> d, std::uint64_t e, std::uint64_t f, std::uint64_t g,
                 std::uint64_t h, std::uint64_t i, std::uint64_t j, std::uint64_t k, std::uint64_t l) {
    std::uint64_t args[kCallArgs] = {Bits(a), Bits(b), Bits(c), Bits(d), e, f, g, h, i, j, k, l};
    return FromBits<Ret<R>>(g_slots[N].handler(N, args));
}

// Indexed by the float register pattern times two, plus one for a float return.
constexpr std::size_t kShapes = 32;
template <int N, std::size_t... K>
std::array<void*, kShapes> StandRow(std::index_sequence<K...>) {
    return {reinterpret_cast<void*>(&Stand<N, static_cast<unsigned>(K / 2), K % 2 == 1>)...};
}
template <int N, std::size_t... K>
std::array<void*, kShapes> WideStandRow(std::index_sequence<K...>) {
    return {reinterpret_cast<void*>(&WideStand<N, static_cast<unsigned>(K / 2), K % 2 == 1>)...};
}
template <std::size_t... K>
std::array<Caller, kShapes> Callers(std::index_sequence<K...>) {
    return {&CallAs<static_cast<unsigned>(K / 2), K % 2 == 1>...};
}
template <std::size_t... K>
std::array<Caller, kShapes> WideCallers(std::index_sequence<K...>) {
    return {&CallWide<static_cast<unsigned>(K / 2), K % 2 == 1>...};
}
template <std::size_t... N>
std::array<std::array<void*, kShapes>, kSlots> StandTable(std::index_sequence<N...>) {
    return {StandRow<static_cast<int>(N)>(std::make_index_sequence<kShapes>{})...};
}
template <std::size_t... N>
std::array<std::array<void*, kShapes>, kSlots> WideStandTable(std::index_sequence<N...>) {
    return {WideStandRow<static_cast<int>(N)>(std::make_index_sequence<kShapes>{})...};
}
const auto kStands = StandTable(std::make_index_sequence<kSlots>{});
const auto kWideStands = WideStandTable(std::make_index_sequence<kSlots>{});
const auto kCallers = Callers(std::make_index_sequence<kShapes>{});
const auto kWideCallers = WideCallers(std::make_index_sequence<kShapes>{});

#else

// A 32-bit function takes its arguments on the stack as dwords, a member
// function `this` in ecx as well (__thiscall), and the callee takes the stack
// arguments off as it returns, except for __cdecl. A float comes back in st0.
// So a stand-in has the exact number of stack dwords, the convention and the
// kind of return of the function it stands in for: a __thiscall one is
// declared __fastcall with an unused edx, which puts `this` in ecx and leaves
// the callee to clean the stack the same way. The handler sees `this` (if
// any) and then each stack dword, a float's bits in the low 32.
// A 64-bit integer comes back in edx:eax; anything narrower in eax alone,
// with edx holding whatever the callee left there, so it is read as a dword.
constexpr int kReturns = 4;  // a 64-bit integer (edx:eax), a float, a double, a dword (eax)

template <std::size_t>
using Dword = std::uint32_t;
template <int R>
using Ret = std::conditional_t<R == 1, float, std::conditional_t<R == 2, double, std::conditional_t<R == 3, std::uint32_t, std::uint64_t>>>;

template <int R>
std::uint64_t Bits(Ret<R> v) {
    if constexpr (R == 1) return std::bit_cast<std::uint32_t>(v);
    else if constexpr (R == 2) return std::bit_cast<std::uint64_t>(v);
    else return v;
}
template <int R>
Ret<R> FromBits(std::uint64_t b) {
    if constexpr (R == 1) return std::bit_cast<float>(static_cast<std::uint32_t>(b));
    else if constexpr (R == 2) return std::bit_cast<double>(b);
    else if constexpr (R == 3) return static_cast<std::uint32_t>(b);
    else return b;
}

constexpr std::size_t ShapeIndex(std::size_t dwords, int ret, bool thiscall) {
    return (dwords * kReturns + static_cast<std::size_t>(ret)) * 2 + (thiscall ? 1 : 0);
}
constexpr std::size_t kStandShapes = ShapeIndex(kArgs + 1, 0, false);
constexpr std::size_t kCallShapes = ShapeIndex(kCallArgs + 1, 0, false);

template <int N, int R, std::size_t... I>
Ret<R> __fastcall ThisStand(std::uint32_t ecx, std::uint32_t, Dword<I>... d) {
    t_returnsTo = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    std::uint64_t args[kArgs] = {ecx, d...};
    return FromBits<R>(g_slots[N].handler(N, args));
}
template <int N, int R, std::size_t... I>
Ret<R> __cdecl CdeclStand(Dword<I>... d) {
    t_returnsTo = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    std::uint64_t args[kArgs] = {static_cast<std::uint64_t>(d)...};
    return FromBits<R>(g_slots[N].handler(N, args));
}
template <int R, std::size_t... I>
std::uint64_t ThisCall(void* function, const std::uint64_t* a) {
    using Fn = Ret<R>(__fastcall*)(std::uint32_t, std::uint32_t, Dword<I>...);
    return Bits<R>(reinterpret_cast<Fn>(function)(static_cast<std::uint32_t>(a[0]), 0, static_cast<std::uint32_t>(a[1 + I])...));
}
template <int R, std::size_t... I>
std::uint64_t CdeclCall(void* function, const std::uint64_t* a) {
    using Fn = Ret<R>(__cdecl*)(Dword<I>...);
    return Bits<R>(reinterpret_cast<Fn>(function)(static_cast<std::uint32_t>(a[I])...));
}

template <int N, int R, bool This, std::size_t... I>
void* StandOf(std::index_sequence<I...>) {
    if constexpr (This) return reinterpret_cast<void*>(&ThisStand<N, R, I...>);
    else return reinterpret_cast<void*>(&CdeclStand<N, R, I...>);
}
template <int R, bool This, std::size_t... I>
Caller CallerOf(std::index_sequence<I...>) {
    if constexpr (This) return &ThisCall<R, I...>;
    else return &CdeclCall<R, I...>;
}
// Shape K's dwords, return and convention as ShapeIndex lays them out; null
// where `this` and the dwords are more arguments than `most`.
template <std::size_t K>
constexpr std::size_t kDwordsOf = K / (2 * kReturns);
template <std::size_t K>
constexpr int kReturnOf = static_cast<int>((K / 2) % kReturns);
template <std::size_t K>
constexpr bool kThisOf = K % 2 == 1;
template <int N, std::size_t K>
void* StandAt() {
    if constexpr (kDwordsOf<K> + (kThisOf<K> ? 1 : 0) > static_cast<std::size_t>(kArgs)) return nullptr;
    else return StandOf<N, kReturnOf<K>, kThisOf<K>>(std::make_index_sequence<kDwordsOf<K>>{});
}
template <std::size_t K>
Caller CallerAt() {
    if constexpr (kDwordsOf<K> + (kThisOf<K> ? 1 : 0) > static_cast<std::size_t>(kCallArgs)) return nullptr;
    else return CallerOf<kReturnOf<K>, kThisOf<K>>(std::make_index_sequence<kDwordsOf<K>>{});
}
template <int N, std::size_t... K>
std::array<void*, kStandShapes> StandRow(std::index_sequence<K...>) {
    return {StandAt<N, K>()...};
}
template <std::size_t... K>
std::array<Caller, kCallShapes> Callers(std::index_sequence<K...>) {
    return {CallerAt<K>()...};
}
template <std::size_t... N>
std::array<std::array<void*, kStandShapes>, kSlots> StandTable(std::index_sequence<N...>) {
    return {StandRow<static_cast<int>(N)>(std::make_index_sequence<kStandShapes>{})...};
}
const auto kStands = StandTable(std::make_index_sequence<kSlots>{});
const auto kCallers = Callers(std::make_index_sequence<kCallShapes>{});

#endif

#if defined(_WIN64)
// Executable memory within reach of a rel32 from `origin`.
std::uint8_t* AllocateNear(std::uintptr_t origin) {
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    const std::uintptr_t gran = si.dwAllocationGranularity;
    constexpr std::uintptr_t kReach = 0x7FF00000;
    const std::uintptr_t lowest = origin > kReach ? origin - kReach : gran;
    const std::uintptr_t highest = origin + kReach;
    for (int direction = 0; direction < 2; ++direction) {
        std::uintptr_t at = origin & ~(gran - 1);
        while (direction == 0 ? at > lowest : at < highest) {
            MEMORY_BASIC_INFORMATION mbi{};
            if (!VirtualQuery(reinterpret_cast<void*>(at), &mbi, sizeof(mbi))) break;
            if (mbi.State == MEM_FREE) {
                const std::uintptr_t start = (reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + gran - 1) & ~(gran - 1);
                if (start + gran <= reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize)
                    if (void* p = VirtualAlloc(reinterpret_cast<void*>(start), gran, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE))
                        return static_cast<std::uint8_t*>(p);
            }
            at = direction == 0 ? reinterpret_cast<std::uintptr_t>(mbi.AllocationBase ? mbi.AllocationBase : mbi.BaseAddress) - gran
                                : reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        }
    }
    throw std::runtime_error("no free memory within 2 GB of the call sites for a jump to the hook");
}

std::uint8_t* g_thunks = nullptr;
#endif

// A rel32 wraps around a 32-bit address space, so on x86 every target is in reach.
bool InReach(std::uintptr_t from, std::uintptr_t to) {
    if constexpr (kPointerSize == 4) {
        return true;
    } else {
        const auto d = static_cast<std::int64_t>(to) - static_cast<std::int64_t>(from);
        return d >= INT32_MIN && d <= INT32_MAX;
    }
}

// Every other thread of the game, stopped for as long as this lives. Nothing
// that takes a lock a stopped thread may hold (the heap's, the log's) runs
// while it does.
class OthersStopped {
public:
    OthersStopped() {
        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snapshot == INVALID_HANDLE_VALUE)
            throw std::runtime_error("the game's threads could not be listed (error " + std::to_string(GetLastError()) + ")");
        THREADENTRY32 entry{sizeof(entry)};
        for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry))
            if (entry.th32OwnerProcessID == GetCurrentProcessId() && entry.th32ThreadID != GetCurrentThreadId())
                ids_.push_back(entry.th32ThreadID);
        CloseHandle(snapshot);
        stopped_.reserve(ids_.size());
        DWORD error = 0;
        for (const DWORD id : ids_) {
            // A thread that exited after the snapshot cannot be opened, or is
            // already gone when it is suspended; it runs nothing.
            const HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_LIMITED_INFORMATION, FALSE, id);
            if (!thread) continue;
            if (SuspendThread(thread) != static_cast<DWORD>(-1)) {
                stopped_.push_back(thread);
                continue;
            }
            const DWORD suspendError = GetLastError();
            DWORD code = 0;
            const bool gone = GetExitCodeThread(thread, &code) && code != STILL_ACTIVE;
            CloseHandle(thread);
            if (gone) continue;
            error = suspendError;
            break;
        }
        if (error) {
            Resume();
            throw std::runtime_error("a thread of the game could not be stopped (error " + std::to_string(error) + ")");
        }
        // SuspendThread returns before a thread on another core has stopped; reading its
        // context waits until it has.
        for (const HANDLE thread : stopped_) {
            CONTEXT context{};
            context.ContextFlags = CONTEXT_CONTROL;
            GetThreadContext(thread, &context);
        }
    }
    ~OthersStopped() { Resume(); }
    OthersStopped(const OthersStopped&) = delete;
    OthersStopped& operator=(const OthersStopped&) = delete;

private:
    void Resume() {
        for (const HANDLE thread : stopped_) {
            ResumeThread(thread);
            CloseHandle(thread);
        }
        stopped_.clear();
    }

    // Freed after the threads run again: freeing takes the heap's lock.
    std::vector<DWORD> ids_;
    std::vector<HANDLE> stopped_;
};

// Moves a rel32 in place: in one locked write when its four bytes share an
// aligned eight-byte word, which they do at five of every eight addresses.
// Across two words no single write is whole to a thread fetching the call, so
// every other thread is stopped for it.
void WriteRel32(std::uintptr_t at, std::int32_t rel) {
    const std::uintptr_t word = at & ~std::uintptr_t{7};
    if (at + 4 <= word + 8) {
        auto* p = reinterpret_cast<volatile LONG64*>(word);
        for (;;) {
            const LONG64 was = *p;
            LONG64 now = was;
            std::memcpy(reinterpret_cast<std::uint8_t*>(&now) + (at - word), &rel, 4);
            if (InterlockedCompareExchange64(p, now, was) == was) break;
        }
        return;
    }
    const OthersStopped stopped;
    std::memcpy(reinterpret_cast<void*>(at), &rel, 4);
}

}  // namespace

void Reserve(int first, int count) {
    if (first + count > kSlots) throw std::runtime_error("the profile hooks more than " + std::to_string(kSlots) + " functions");
}

std::size_t ShapeOf(const std::vector<Type>& params, const Type& returns, const std::string& name, std::size_t most) {
    if (most > kCallArgs) throw std::logic_error("ShapeOf: no call takes more than " + std::to_string(kCallArgs) + " arguments");
    if (params.size() > most)
        throw std::runtime_error(name + " takes " + std::to_string(params.size()) + " arguments; at most " + std::to_string(most) +
                                 " are passed here");
    if (returns.kind != Kind::Void && !IsWord(returns.kind) && !IsFloat(returns.kind))
        throw std::runtime_error(name + " returns " + returns.text + "; only numbers and pointers are passed on");
#if defined(_WIN64)
    unsigned floats = 0;
    for (std::size_t i = 0; i < params.size(); ++i) {
        const Type& p = params[i];
        if (!IsWord(p.kind) && !IsFloat(p.kind))
            throw std::runtime_error(name + " takes a " + p.text + "; only numbers and pointers are passed on");
        if (IsFloat(p.kind) && i < 4) floats |= 1u << i;
    }
    return floats * 2 + (IsFloat(returns.kind) ? 1 : 0);
#else
    // Each argument one stack dword, so the handler's arguments line up with
    // the parameters: an 8-byte one (a double, an __int64) would take two.
    for (const Type& p : params) {
        if (!IsWord(p.kind) && !IsFloat(p.kind))
            throw std::runtime_error(name + " takes a " + p.text + "; only numbers and pointers are passed on");
        if (p.size > 4) throw std::runtime_error(name + " takes a " + p.text + ", which is two stack dwords; only one-dword arguments are passed on");
    }
    // A member function is __thiscall: `this` (CallParams puts it first) is in ecx.
    const bool thiscall = IsMember(params);
    const int ret = returns.kind == Kind::Float ? 1 : returns.kind == Kind::Double ? 2 : returns.size == 8 ? 0 : 3;
    return ShapeIndex(params.size() - (thiscall ? 1 : 0), ret, thiscall);
#endif
}

namespace {

// The stand-in for `shape` in `slot`. Every x64 shape has one; an x86 hook
// has one for at most kArgs arguments, `this` among them.
void* StandFor(int slot, std::size_t shape, const std::string& name) {
    void* stand = shape < kStands[slot].size() ? kStands[slot][shape] : nullptr;
    if (!stand) throw std::runtime_error(name + " takes more arguments than a hook stands in for (" + std::to_string(kArgs) + ")");
    return stand;
}

}  // namespace

void Detour(int slot, std::uintptr_t address, std::size_t shape, Handler handler, const std::string& name) {
    g_slots[slot].handler = handler;
    g_slots[slot].call = kCallers[shape];
    cuhooks::InstallHookOrThrow(address, StandFor(slot, shape, name), &g_slots[slot].original, name.c_str());
}

#if defined(_WIN64)
void DetourWide(int slot, std::uintptr_t address, std::size_t shape, Handler handler, const std::string& name) {
    g_slots[slot].handler = handler;
    g_slots[slot].call = kWideCallers[shape];
    cuhooks::InstallHookOrThrow(address, kWideStands[slot][shape], &g_slots[slot].original, name.c_str());
}
#endif

std::uintptr_t ReturnsTo() { return t_returnsTo; }

std::uintptr_t Original(int slot) { return reinterpret_cast<std::uintptr_t>(g_slots[slot].original); }

void Redirect(int slot, std::uintptr_t function, const std::vector<code::CallSite>& sites, std::size_t shape, Handler handler,
              const std::string& name) {
    // Isolated input and the [[follow]] detours go through MinHook as well.
    cuhooks::InitializeHooksOrThrow();
    void* const stand = StandFor(slot, shape, name);
#if defined(_WIN64)
    if (!g_thunks) g_thunks = AllocateNear(function);
    // jmp [rip+0] and the handler's address.
    std::uint8_t* thunk = g_thunks + static_cast<std::size_t>(slot) * 16;
    const auto standAt = reinterpret_cast<std::uint64_t>(stand);
    const std::uint8_t jump[6] = {0xFF, 0x25, 0, 0, 0, 0};
    std::memcpy(thunk, jump, 6);
    std::memcpy(thunk + 6, &standAt, 8);
    FlushInstructionCache(GetCurrentProcess(), thunk, 14);
    const auto to = reinterpret_cast<std::uintptr_t>(thunk);
#else
    // A rel32 reaches all of a 32-bit address space.
    const auto to = reinterpret_cast<std::uintptr_t>(stand);
#endif

    for (const code::CallSite& site : sites) {
        std::uint8_t op = 0;
        std::int32_t rel = 0;
        std::memcpy(&op, reinterpret_cast<const void*>(site.at), 1);
        std::memcpy(&rel, reinterpret_cast<const void*>(site.at + 1), 4);
        if ((op != 0xE8 && op != 0xE9) || site.at + 5 + rel != function)
            throw std::runtime_error("a call to " + name + " has changed since it was found");
        if (!InReach(site.at + 5, to)) throw std::runtime_error("the jump to the hook is out of reach of a call to " + name);
    }
    g_slots[slot].handler = handler;
    g_slots[slot].call = kCallers[shape];
    g_slots[slot].original = reinterpret_cast<void*>(function);
    for (const code::CallSite& site : sites) {
        DWORD was = 0;
        if (!VirtualProtect(reinterpret_cast<void*>(site.at), 5, PAGE_EXECUTE_READWRITE, &was))
            throw std::runtime_error("the call to " + name + " cannot be made writable (error " + std::to_string(GetLastError()) + ")");
        WriteRel32(site.at + 1, static_cast<std::int32_t>(static_cast<std::int64_t>(to) - static_cast<std::int64_t>(site.at + 5)));
        DWORD unused = 0;
        VirtualProtect(reinterpret_cast<void*>(site.at), 5, was, &unused);
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(site.at), 5);
    }
    log::Line("hooks: %zu calls to %s now go through the hook", sites.size(), name.c_str());
}

void Repoint(int slot, std::uintptr_t function, const std::vector<std::uintptr_t>& pointers, std::size_t shape, Handler handler,
             const std::string& name) {
    for (const std::uintptr_t p : pointers)
        if (*reinterpret_cast<const std::uintptr_t*>(p) != function)
            throw std::runtime_error("a pointer to " + name + " has changed since it was found");
    g_slots[slot].handler = handler;
    g_slots[slot].call = kCallers[shape];
    g_slots[slot].original = reinterpret_cast<void*>(function);
    void* const stand = StandFor(slot, shape, name);
    // A failure part way puts back the pointers written so far, so a failed install leaves the game as it was.
    cuhooks::SlotSwaps written;
    try {
        for (const std::uintptr_t p : pointers) written.Swap(reinterpret_cast<void**>(p), stand, "a pointer to " + name);
    } catch (const std::exception& e) {
        try {
            written.RestoreAll();
        } catch (const std::exception& back) {
            throw std::runtime_error(std::string(e.what()) + ", and " + back.what());
        }
        throw;
    }
    log::Line("hooks: %zu pointers to %s now lead to the hook", pointers.size(), name.c_str());
}

void Hook(int slot, std::uintptr_t address, const Route& route, std::size_t shape, Handler handler, const std::string& name) {
    switch (route.kind) {
        case profile::Patch::Detour:
            Detour(slot, address, shape, handler, name);
            log::Line("hooks: %s detoured", name.c_str());
            return;
        case profile::Patch::Callers:
            Redirect(slot, address, route.sites, shape, handler, name);
            return;
        case profile::Patch::Pointers:
            Repoint(slot, address, route.pointers, shape, handler, name);
            return;
    }
}

std::uint64_t CallOriginal(int slot, const std::uint64_t* args) { return g_slots[slot].call(g_slots[slot].original, args); }

std::uint64_t Call(std::uintptr_t address, std::size_t shape, const std::uint64_t* args, std::size_t count) {
    if (count > static_cast<std::size_t>(kCallArgs))
        throw std::logic_error("hooks::Call: " + std::to_string(count) + " arguments, more than " + std::to_string(kCallArgs));
    std::uint64_t all[kCallArgs] = {};
    std::copy(args, args + count, all);
#if defined(_WIN64)
    const Caller caller = kWideCallers[shape];
#else
    // Each x86 caller passes exactly its shape's dwords, `count` or not.
    const Caller caller = shape < kCallers.size() ? kCallers[shape] : nullptr;
    if (!caller) throw std::logic_error("hooks::Call: no caller for shape " + std::to_string(shape));
#endif
    return caller(reinterpret_cast<void*>(address), all);
}

std::optional<std::uint64_t> CallOn(std::uintptr_t address, std::size_t shape, const std::uint64_t* args, std::size_t count) {
    std::uintptr_t first = 0;
    if (count == 0 || !cameraunlock::memory::SafeRead(static_cast<std::uintptr_t>(args[0]), first)) return std::nullopt;
    return Call(address, shape, args, count);
}

bool IsMember(const std::vector<Type>& params) { return !params.empty() && params.front().text == types::kThis.text; }

std::optional<std::uint64_t> CallFor(std::uintptr_t address, const std::vector<Type>& params, std::size_t shape, const std::uint64_t* args,
                                     std::size_t count) {
    if (IsMember(params) && count > 0 && args[0] != 0) return CallOn(address, shape, args, count);
    return Call(address, shape, args, count);
}

}  // namespace uht::exported::hooks
