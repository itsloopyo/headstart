// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <string>

// [first_person] hold: a field of the pawn kept at the profile's value while
// the view is at the eye. The game may write the field itself between our
// writes; a value that differs from the one we left is the game's, and it is
// the value the field gets back when the hold ends. A write of the game's that
// equals ours cannot be told from ours, so what goes back is the game's last
// write that could be seen.
namespace uht::first_person {

struct HeldField {
    bool held = false;
    double game = 0;   // the game's own value, the last write of its that could be seen
    double wrote = 0;  // what the field read back after our last write
};

// A frame of the hold, before the write: `now` is what the field reads.
inline void Hold(HeldField& f, double now) {
    if (!f.held || now != f.wrote) f.game = now;
    f.held = true;
}

// The hold ends: the value to write back, or nothing when the field already
// holds a newer write of the game's own (or was never held).
inline std::optional<double> LetGo(HeldField& f, double now) {
    const bool back = f.held && now == f.wrote;
    const double game = f.game;
    f = HeldField{};
    if (!back) return std::nullopt;
    return game;
}

// What a held field is in memory: a bool's bit, an integer or a real, and its width in bytes.
struct HeldType {
    enum class Kind { Bool, Signed, Unsigned, Real } kind = Kind::Bool;
    int width = 1;
};

// The reflected property type a hold can write, or nothing.
inline std::optional<HeldType> HeldTypeOf(const std::string& type) {
    using K = HeldType::Kind;
    struct Row {
        const char* name;
        HeldType held;
    };
    static const Row kRows[] = {
        {"BoolProperty", {K::Bool, 1}},       {"ByteProperty", {K::Unsigned, 1}},  {"Int8Property", {K::Signed, 1}},
        {"Int16Property", {K::Signed, 2}},    {"UInt16Property", {K::Unsigned, 2}}, {"IntProperty", {K::Signed, 4}},
        {"UInt32Property", {K::Unsigned, 4}}, {"Int64Property", {K::Signed, 8}},    {"UInt64Property", {K::Unsigned, 8}},
        {"FloatProperty", {K::Real, 4}},      {"DoubleProperty", {K::Real, 8}},
    };
    for (const Row& r : kRows)
        if (type == r.name) return r.held;
    return std::nullopt;
}

// Whether the field holds `value` exactly; `why` says why not.
inline bool Fits(const HeldType& t, double value, std::string& why) {
    using K = HeldType::Kind;
    if (t.kind == K::Real) {
        if (t.width == 8 || std::fabs(value) <= std::numeric_limits<float>::max()) return true;
        why = "a float cannot hold " + std::to_string(value);
        return false;
    }
    if (t.kind == K::Bool) {
        if (value == 0 || value == 1) return true;
        why = "a bool takes 0 or 1";
        return false;
    }
    const int bits = t.width * 8;
    const double lo = t.kind == K::Signed ? -std::ldexp(1.0, bits - 1) : 0.0;
    const double above = std::ldexp(1.0, t.kind == K::Signed ? bits - 1 : bits);
    if (value == std::floor(value) && value >= lo && value < above) return true;
    why = std::string("a ") + (t.kind == K::Signed ? "signed" : "unsigned") + " integer of " + std::to_string(t.width) +
          " bytes cannot hold " + std::to_string(value);
    return false;
}

// The field at `p` (a bool's byte, with its `mask`).
inline double ReadHeld(const std::uint8_t* p, const HeldType& t, std::uint8_t mask) {
    using K = HeldType::Kind;
    if (t.kind == K::Bool) return (*p & mask) ? 1.0 : 0.0;
    if (t.kind == K::Real) {
        if (t.width == 4) {
            float f;
            std::memcpy(&f, p, 4);
            return f;
        }
        double d;
        std::memcpy(&d, p, 8);
        return d;
    }
    std::uint64_t u = 0;
    std::memcpy(&u, p, static_cast<std::size_t>(t.width));
    if (t.kind == K::Unsigned) return static_cast<double>(u);
    const int shift = 64 - t.width * 8;
    return static_cast<double>(static_cast<std::int64_t>(u << shift) >> shift);
}

// `value`, which Fits the field, into the field at `p`.
inline void WriteHeld(std::uint8_t* p, const HeldType& t, std::uint8_t mask, double value) {
    using K = HeldType::Kind;
    if (t.kind == K::Bool) {
        *p = value != 0 ? static_cast<std::uint8_t>(*p | mask) : static_cast<std::uint8_t>(*p & ~mask);
        return;
    }
    if (t.kind == K::Real) {
        if (t.width == 4) {
            const float f = static_cast<float>(value);
            std::memcpy(p, &f, 4);
        } else {
            std::memcpy(p, &value, 8);
        }
        return;
    }
    const std::uint64_t u = t.kind == K::Signed ? static_cast<std::uint64_t>(static_cast<std::int64_t>(value))
                                                : static_cast<std::uint64_t>(value);
    std::memcpy(p, &u, static_cast<std::size_t>(t.width));
}

}  // namespace uht::first_person
