// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <vector>

// The code a script native reads its parameters from. A native takes each
// parameter by running the handler of the next code byte; the backend passes
// constants the way compiled script does. Read in witcher3.exe: the natives
// themselves, and the handlers the game registers under codes 0 (a lone ret)
// and 8 (a name constant).
namespace uht::red3::script {

// The code that leaves a parameter at the native's default: its handler does
// nothing, which is what a script that leaves an optional parameter out runs.
constexpr std::uint8_t kLeftOut = 0;

// One parameter: four bytes (a float, a name or a movement adjustment
// ticket), or left out.
struct Arg {
    bool given = false;
    std::uint32_t bits = 0;

    static Arg Bits(std::uint32_t v) { return {true, v}; }
    static Arg Float(float v) {
        Arg a{true, 0};
        std::memcpy(&a.bits, &v, sizeof v);
        return a;
    }
    static Arg LeftOut() { return {}; }
};

// For each parameter given, `copyFour` (the code byte of the handler that
// copies the next four bytes to the parameter) and its bytes; for one left
// out, kLeftOut; then the one byte every native steps over after its last
// parameter.
inline std::vector<std::uint8_t> ParameterCode(std::uint8_t copyFour, std::initializer_list<Arg> args) {
    std::vector<std::uint8_t> code;
    for (const Arg& a : args) {
        if (!a.given) {
            code.push_back(kLeftOut);
            continue;
        }
        code.push_back(copyFour);
        for (int i = 0; i < 4; ++i) code.push_back(static_cast<std::uint8_t>(a.bits >> (8 * i)));
    }
    code.push_back(0);
    return code;
}

// Which code bytes run the handler that copies four bytes. The game keeps
// that one handler under several codes when constants of other types compile
// to the same copy, so compiled script may pass a name under any of them.
using CopyFourCodes = std::array<bool, 256>;

// Whether the parameter at `code` is the constant `bits` passed under one of
// `copiesFour`: how compiled script hands a native a name it spells out.
inline bool IsConstant(const std::uint8_t* code, const CopyFourCodes& copiesFour, std::uint32_t bits) {
    std::uint32_t at = 0;
    std::memcpy(&at, code + 1, sizeof at);
    return copiesFour[code[0]] && at == bits;
}

// A heading in degrees as scripts hand them on, within (-180, 180].
inline float Heading(double degrees) {
    const double turned = std::remainder(degrees, 360.0);
    return static_cast<float>(turned == -180.0 ? 180.0 : turned);
}

}  // namespace uht::red3::script
