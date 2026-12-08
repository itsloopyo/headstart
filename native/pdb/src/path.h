// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>
#include "symbols.h"

// A name a profile gives for a value in the game, bound to addresses and
// offsets once at load:
//
//   cl.refdef.vieworg          a global's member's member
//   camera1.o                  a pointer is followed where a member is taken of it
//   game::player1.state        a namespaced global
//   hud::hasinput(false, true) a function's return value (integer arguments only)
//   arg0.fov_x                 the hooked function's first argument
//   cl.frames[2].valid         an element of an array, or of what a pointer points at
//   arg0.tag[TAG_MUZZLE1]      an element whose index is an enumerator in the PDB
namespace uht::pdb {

class Path {
public:
    // Throws on text that is not a path.
    static Path Parse(const std::string& text);

    const std::string& Text() const { return text_; }
    // "argN" roots refer to a hooked function's arguments.
    bool IsArgRooted() const { return arg_ >= 0; }

    // Bound against `symbols`; `hookParams` are the hooked function's parameter
    // types, for an "argN" root. Throws with the path in the message when a
    // name does not resolve.
    class Bound Bind(const Symbols& symbols, const std::vector<Type>& hookParams = {}) const;

private:
    struct Step {
        std::string member;  // empty for an index
        std::uint64_t index = 0;
        std::string indexName;  // an enumerator, bound to the index
        std::size_t indexEnd = 0;  // where indexName ends in the text
    };
    std::string text_;
    std::string root_;
    int arg_ = -1;
    bool call_ = false;
    std::vector<std::uint64_t> args_;
    std::vector<Step> steps_;
};

class Bound {
public:
    const std::string& Text() const { return text_; }
    const Type& Leaf() const { return leaf_; }

    // The leaf's address. Nothing when a pointer on the way is null or does not
    // read, or the path is a bare argument or call, which has no address.
    std::optional<std::uintptr_t> Address(const cameraunlock::memory::Memory& mem, const std::uint64_t* args = nullptr) const;

    // The leaf as a number: a bool, an integer, an enum, a float or a pointer
    // (its address). Nothing when it does not read. Bound only to such leaves.
    std::optional<double> Number(const cameraunlock::memory::Memory& mem, const std::uint64_t* args = nullptr) const;

    // The path is an argument or a call's return itself, with no member or
    // element taken of it: a value with no address.
    bool IsValue() const { return root_ != Root::Global && hops_.empty(); }
    bool IsBareArg() const { return root_ == Root::Arg && hops_.empty(); }
    bool IsBitfield() const { return bitWidth_ != 0; }
    // Puts `v` into the float argument a bare argument path names, in the
    // hook's copy of the arguments it passes on.
    void SetArg(std::uint64_t* args, double v) const;

    // Throws unless the leaf reads as a number.
    void RequireNumber() const;

private:
    friend class Path;
    struct Hop {
        bool deref = false;  // follow the pointer held at (or, from a value root, by) the current place first
        std::uint64_t offset = 0;
    };
    enum class Root { Global, Call, Arg };

    std::string text_;
    Root root_ = Root::Global;
    std::uintptr_t address_ = 0;  // the global, or the function called
    std::vector<std::uint64_t> args_;
    Type returns_;
    int arg_ = -1;
    std::vector<Hop> hops_;
    Type leaf_;
    std::uint32_t bitPosition_ = 0, bitWidth_ = 0;

    std::uint64_t RootValue(const std::uint64_t* args) const;
};

// Where a vector's x, y and z sit in `type`: an array of three floats or
// doubles, or a struct whose members x, y and z are. Throws, naming `what`,
// for anything else.
struct ThreeFloats {
    std::uint64_t offset[3] = {};
    bool doubles = false;
};
ThreeFloats LayOutThree(const Symbols& symbols, const Type& type, const std::string& what);

// The three at `at` as `layout` places them. LoadThree is false when one does
// not read; StoreThree writes without a check.
bool LoadThree(const cameraunlock::memory::Memory& mem, std::uintptr_t at, const ThreeFloats& layout, double out[3]);
void StoreThree(void* at, const ThreeFloats& layout, const double v[3]);

// Reads a leaf of `type` at `address` as a number; bitfields by position and width.
std::optional<double> ReadNumber(const cameraunlock::memory::Memory& mem, std::uintptr_t address, const Type& type, std::uint32_t bitPosition = 0,
                                 std::uint32_t bitWidth = 0);

}  // namespace uht::pdb
