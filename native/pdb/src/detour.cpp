// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "detour.h"

#include <array>
#include <bit>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include <cameraunlock/hooks/hook_manager.h>

namespace uht::pdb::detour {
namespace {


// A detour takes the first four arguments where the hooked function is
// handed them, each in an integer register (rcx, rdx, r8, r9) or as a double
// in xmm0 to xmm3, and the four stack slots after them; a float return comes
// back in xmm0. A double carries a float's bits unchanged and the stack slots
// are passed on as they came, so one detour per pattern of float registers
// stands in for any function of up to eight arguments of eight bytes or less.
// Arguments are held as their bits: a float's in the low 32.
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

struct Slot {
    void* original = nullptr;
    std::uint64_t (*call)(void* original, const std::uint64_t* args) = nullptr;
    Handler handler = nullptr;
};
std::array<Slot, kSlots> g_slots;

template <unsigned F, bool R>
std::uint64_t CallAs(void* original, const std::uint64_t* a) {
    return Bits(reinterpret_cast<Sig<F, R>>(original)(FromBits<RegArg<F, 0>>(a[0]), FromBits<RegArg<F, 1>>(a[1]),
                                                       FromBits<RegArg<F, 2>>(a[2]), FromBits<RegArg<F, 3>>(a[3]), a[4], a[5],
                                                       a[6], a[7]));
}

template <int N, unsigned F, bool R>
Ret<R> Detour(RegArg<F, 0> a0, RegArg<F, 1> a1, RegArg<F, 2> a2, RegArg<F, 3> a3, std::uint64_t a4, std::uint64_t a5,
              std::uint64_t a6, std::uint64_t a7) {
    std::uint64_t args[kArgs] = {Bits(a0), Bits(a1), Bits(a2), Bits(a3), a4, a5, a6, a7};
    return FromBits<Ret<R>>(g_slots[N].handler(N, args));
}

// Indexed by the float register pattern times two, plus one for a float return.
constexpr std::size_t kShapes = 32;
template <int N, std::size_t... K>
std::array<void*, kShapes> DetourRow(std::index_sequence<K...>) {
    return {reinterpret_cast<void*>(&Detour<N, static_cast<unsigned>(K / 2), K % 2 == 1>)...};
}
template <std::size_t... K>
std::array<std::uint64_t (*)(void*, const std::uint64_t*), kShapes> Callers(std::index_sequence<K...>) {
    return {&CallAs<static_cast<unsigned>(K / 2), K % 2 == 1>...};
}
template <std::size_t... N>
std::array<std::array<void*, kShapes>, kSlots> DetourTable(std::index_sequence<N...>) {
    return {DetourRow<static_cast<int>(N)>(std::make_index_sequence<kShapes>{})...};
}
const auto kDetours = DetourTable(std::make_index_sequence<kSlots>{});
const auto kCallers = Callers(std::make_index_sequence<kShapes>{});

}  // namespace

Target Hookable(const Symbols& s, const Type& signature, const std::string& name) {
    Target out;
    out.params = s.Params(signature);
    if (out.params.size() > kArgs)
        throw std::runtime_error(name + " takes " + std::to_string(out.params.size()) + " arguments; a hook takes at most " +
                                 std::to_string(kArgs));
    unsigned floats = 0;
    for (std::size_t i = 0; i < out.params.size(); ++i) {
        const Type& p = out.params[i];
        if (!IsNumber(p)) throw std::runtime_error(name + " takes a " + p.name + "; a hook passes on numbers and pointers only");
        if (p.kind == Kind::Float && i < 4) floats |= 1u << i;
    }
    const Type returns = s.Target(signature);
    if (returns.kind != Kind::Void && !IsNumber(returns))
        throw std::runtime_error(name + " returns " + returns.name + "; a hook passes on numbers and pointers only");
    out.shape = floats * 2 + (returns.kind == Kind::Float ? 1 : 0);
    return out;
}

Target HookableAt(const Symbols& s, const Symbol& function, const std::string& name) {
    Target out = Hookable(s, function.type, name);
    out.address = function.address;
    return out;
}

void Install(int slot, const Target& target, Handler handler, const std::string& name) {
    cameraunlock::hooks::InitializeHooksOrThrow();
    g_slots[slot].handler = handler;
    g_slots[slot].call = kCallers[target.shape];
    void* at = reinterpret_cast<void*>(target.address);
    cameraunlock::hooks::CreateHookOrThrow(at, kDetours[slot][target.shape], &g_slots[slot].original, name.c_str());
    cameraunlock::hooks::EnableHookOrThrow(at, name.c_str());
}

std::uint64_t CallOriginal(int slot, const std::uint64_t* args) { return g_slots[slot].call(g_slots[slot].original, args); }

std::uint64_t Call(const Target& target, const std::uint64_t* args) {
    return kCallers[target.shape](reinterpret_cast<void*>(target.address), args);
}

}  // namespace uht::pdb::detour
