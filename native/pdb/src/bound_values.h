// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "path.h"
#include "symbols.h"

// Values a profile's paths name, read and written in this process by the hooks.
// A write goes through the path's address as it stands, so a caller reads the
// path first and writes only what read.
namespace uht::pdb {

// Three floats or doubles: an array of them, or a struct's x, y and z.
struct Triple {
    Bound base;
    ThreeFloats layout;
};

// Each binds `path` with `params` the hooked function's parameters, and throws
// naming the path unless its leaf is what the function says.
Triple BindTriple(const Symbols& s, const Path& path, const std::vector<Type>& params);
Bound BindFloat(const Symbols& s, const Path& path, const std::vector<Type>& params);
Bound BindNumber(const Symbols& s, const Path& path, const std::vector<Type>& params);

// "<path> (<type>)", for the log and the offline check.
std::string Describe(const Bound& b);

bool ReadTriple(const Triple& t, const std::uint64_t* args, double out[3]);
void WriteTriple(const Triple& t, const std::uint64_t* args, const double in[3]);
// A float or a double, as the leaf is.
void WriteFloat(const Bound& b, const std::uint64_t* args, double v);
// A float, or an integer of the leaf's size, rounded.
void WriteNumber(const Bound& b, const std::uint64_t* args, double v);

// A value put where a path names for the length of a call: into the hook's
// argument, or into the global, which Restore gives back what it held. A
// global that does not read is left alone.
struct Placed {
    const Bound* global = nullptr;
    double was = 0;
};
Placed Place(const Bound& b, std::uint64_t* args, double v);
void Restore(const Placed& p, const std::uint64_t* args);

}  // namespace uht::pdb
