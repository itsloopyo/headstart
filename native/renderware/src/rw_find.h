// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

// Finds what a profile reads in the game's own code. A [[find]] is the shape
// of a few instructions written as bytes, with holes where the instructions
// name something: a global, a call's target, a field offset, a stride. What a
// shape captures there is a name that later shapes and the profile's values
// use, so a build whose data or code moved still reads the same.
//
// A shape is tokens separated by spaces:
//   8B         the byte 0x8B
//   ??         any byte
//   4? ?4      a byte whose high (or low) four bits are 4
//   <n:abs>    four bytes holding an address inside the image, captured as n
//   <n:rel>    four bytes of a call's or jump's displacement: its target, which
//              must lie in the image's code, is captured as n
//   <n:u8>     one byte, captured as a number
//   <n:u32>    four bytes, captured as a number
//   <n:here>   no bytes: the address the shape has reached is captured as n
//   {n} {n:k}  the bytes a capture of kind k (abs when not given) of what n
//              already holds would read: n comes from an earlier shape or
//              earlier in this one
//   ..N        0 to N bytes of anything; every length that lets the rest
//              match is a reading of its own
// A shape may be searched only in the `span` bytes from where an earlier
// shape's capture `in` points (a function's start).
//
// Shapes run in order. A shape can match in several places: each match whose
// captures differ is a candidate, and later shapes keep only the candidates
// they also match with. A name is found when every candidate left agrees on
// it. A shape that matches nowhere leaves the candidates as they were, and
// its names are not found, except that a shape searched in a function checks
// the shape that captured the function: when it matches nowhere, that
// shape's names are not found either. A shape that needs a name that was not
// found is not searched. Nothing is guessed: a name the candidates disagree
// on is not found.
namespace uht::rw::find {

// A capture or value name: letters, digits and _.
bool ValidName(const std::string& s);

struct Token {
    enum class Kind { Byte, Any, Capture, Equal, Skip };
    enum class As { Abs, Rel, U8, U32, Here };
    Kind kind = Kind::Byte;
    std::uint8_t value = 0, mask = 0xFF;  // Byte
    std::string name;                     // Capture, Equal
    As as = As::Abs;                      // Capture, Equal
    std::uint32_t most = 0;               // Skip
};

struct Shape {
    std::string code;
    std::string in;
    std::uint32_t span = 0;
    std::vector<Token> tokens;
};

// Throws std::invalid_argument naming the token it cannot read.
Shape Compile(const std::string& code, const std::string& in = {}, std::uint32_t span = 0);

// The names a shape captures, and the names it needs from earlier shapes.
std::vector<std::string> Captures(const Shape& shape);
std::vector<std::string> Needs(const Shape& shape);

// The image as the code searched sees it: its span in the game's address
// space, its bytes as this process can read them, and its readable code.
struct Image {
    std::uint32_t base = 0, size = 0;
    const std::uint8_t* bytes = nullptr;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> code;  // [start, end)
};

using Names = std::map<std::string, std::uint32_t>;

// Each place the shape matches with the names in `known` (and, for `in`,
// from where it points), and what it captures there.
struct Match {
    std::uint32_t at = 0;
    Names captured;
};
std::vector<Match> Search(const Shape& shape, const Image& image, const Names& known);

// Runs the shapes in order and returns the names found. `log` hears one line
// per shape: where it matched, or why it found nothing.
using Log = std::function<void(const std::string&)>;
Names Resolve(const std::vector<Shape>& shapes, const Image& image, const Log& log);

}  // namespace uht::rw::find
