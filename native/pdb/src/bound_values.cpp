// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "bound_values.h"

#include <cmath>
#include <cstring>
#include <stdexcept>

#include <cameraunlock/memory/process_memory.h>

namespace uht::pdb {
namespace {

const cameraunlock::memory::ProcessMemory g_mem;

}  // namespace

Triple BindTriple(const Symbols& s, const Path& path, const std::vector<Type>& params) {
    Triple t{path.Bind(s, params), {}};
    t.layout = LayOutThree(s, t.base.Leaf(), "path \"" + path.Text() + "\"");
    return t;
}

Bound BindFloat(const Symbols& s, const Path& path, const std::vector<Type>& params) {
    Bound b = path.Bind(s, params);
    if (b.Leaf().kind != Kind::Float) throw std::runtime_error("path \"" + path.Text() + "\" is a " + b.Leaf().name + ", not a float");
    if (b.IsValue()) throw std::runtime_error("path \"" + path.Text() + "\" is an argument or a call's return, which has no address to write to");
    return b;
}

Bound BindNumber(const Symbols& s, const Path& path, const std::vector<Type>& params) {
    Bound b = path.Bind(s, params);
    b.RequireNumber();
    return b;
}

std::string Describe(const Bound& b) { return b.Text() + " (" + b.Leaf().name + ")"; }

bool ReadTriple(const Triple& t, const std::uint64_t* args, double out[3]) {
    const auto at = t.base.Address(g_mem, args);
    return at && LoadThree(g_mem, *at, t.layout, out);
}

void WriteTriple(const Triple& t, const std::uint64_t* args, const double in[3]) {
    StoreThree(reinterpret_cast<void*>(*t.base.Address(g_mem, args)), t.layout, in);
}

void WriteFloat(const Bound& b, const std::uint64_t* args, double v) {
    const std::uintptr_t at = *b.Address(g_mem, args);
    if (b.Leaf().size == 8) *reinterpret_cast<double*>(at) = v;
    else *reinterpret_cast<float*>(at) = static_cast<float>(v);
}

void WriteNumber(const Bound& b, const std::uint64_t* args, double v) {
    if (b.Leaf().kind == Kind::Float) return WriteFloat(b, args, v);
    const std::int64_t n = std::llround(v);
    std::memcpy(reinterpret_cast<void*>(*b.Address(g_mem, args)), &n, static_cast<std::size_t>(b.Leaf().size));
}

Placed Place(const Bound& b, std::uint64_t* args, double v) {
    if (b.IsBareArg()) {
        b.SetArg(args, v);
        return {};
    }
    const auto was = b.Number(g_mem, args);
    if (!was) return {};
    WriteNumber(b, args, v);
    return {&b, *was};
}

void Restore(const Placed& p, const std::uint64_t* args) {
    if (p.global) WriteNumber(*p.global, args, p.was);
}

}  // namespace uht::pdb
