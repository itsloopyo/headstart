// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "decal_pass.h"

#include <array>
#include <chrono>
#include <cstring>
#include <format>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "stereo_detour.h"

namespace uht::eyes {

namespace {

namespace log = ::cameraunlock::logging;

constexpr const char* kName = "the renderer's decal pass";
// How far before the call the question is, and its arguments are.
constexpr std::size_t kAsked = 0x80, kArguments = 16;
constexpr std::size_t kCallSize = 5;

DecalsOfBoth* g_decals = nullptr;

template <class T>
T At(std::span<const std::uint8_t> code, std::size_t at) {
    T v;
    std::memcpy(&v, code.data() + at, sizeof v);
    return v;
}

// The register the call at `at` has its second argument from, with 0 as its fourth, or -1.
int ViewOfTheCall(std::span<const std::uint8_t> code, std::size_t at) {
    int view = -1;
    bool first = false;
    for (std::size_t i = at - kArguments; i + 3 <= at; ++i) {
        if (code[i] == 0x45 && code[i + 1] == 0x33 && code[i + 2] == 0xc9) first = true;  // xor r9d, r9d
        if (first && (code[i] & 0xfe) == 0x48 && code[i + 1] == 0x8b && (code[i + 2] & 0xf8) == 0xd0)  // mov rdx, view
            view = (code[i + 2] & 7) | (code[i] & 1 ? 8 : 0);
    }
    return view;
}

}  // namespace

std::optional<std::size_t> StereoPassAskedBefore(std::span<const std::uint8_t> code, std::size_t at) {
    if (at < kAsked || at + kCallSize > code.size() || code[at] != 0xe8) return std::nullopt;
    const int view = ViewOfTheCall(code, at);
    constexpr int kTakesAnIndex = 4;  // rsp and r12, whose compare has one more byte
    if (view < 0 || (view & 7) == kTakesAnIndex) return std::nullopt;
    std::optional<std::size_t> found;
    constexpr std::size_t kCompare = 7;  // 83 /7 | the place, 32 bits | 1
    for (std::size_t i = at - kAsked; i + kCompare + 2 <= at; ++i) {
        const bool high = i > 0 && code[i - 1] == 0x41;
        if (code[i] != 0x83 || code[i + 1] != (0xb8 | (view & 7)) || high != (view >= 8) || code[i + 6] != 1) continue;
        const std::uint8_t* const next = &code[i + kCompare];
        if (next[0] != 0x77 && !(next[0] == 0x0f && next[1] == 0x87)) continue;  // ja
        if (found) return std::nullopt;
        found = At<std::uint32_t>(code, i + 2);
    }
    constexpr std::size_t kMostOfAView = 0x4000;
    return found && *found < kMostOfAView && *found % 4 == 0 ? found : std::nullopt;
}

std::set<DecalPass> DecalPasses(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code,
                                const cameraunlock::memory::ModuleMap& module) {
    constexpr std::string_view kTexture("\0\0D\0B\0u\0f\0f\0e\0r\0A\0\0\0", 20);
    std::set<std::uintptr_t> names;
    for (const std::uintptr_t at : cameraunlock::memory::FindBytes(mem, module.readonly, kTexture)) names.insert(at + 2);
    const auto namesIt = [&](std::uintptr_t function) {
        for (const cameraunlock::memory::Range& part : code.Parts(function)) {
            std::vector<std::uint8_t> bytes(part.end - part.begin);
            if (!mem.Read(part.begin, bytes.data(), bytes.size())) continue;
            constexpr std::size_t kLea = 7;
            for (std::size_t i = 0; i + kLea <= bytes.size(); ++i)
                if ((bytes[i] & 0xfb) == 0x48 && bytes[i + 1] == 0x8d && (bytes[i + 2] & 0xc7) == 0x05 &&
                    names.contains(part.begin + i + kLea + At<std::int32_t>(bytes, i + 3)))
                    return true;
        }
        return false;
    };
    std::set<DecalPass> found;
    if (names.empty()) return found;
    // xor r9d, r9d, with the call at most kArguments past it.
    for (const std::uintptr_t at : cameraunlock::memory::FindBytes(mem, module.code, std::string_view("\x45\x33\xc9", 3))) {
        std::array<std::uint8_t, kAsked + kArguments + kCallSize> round;
        const std::uintptr_t from = at - kAsked;
        if (!module.InCode(from) || !mem.Read(from, round.data(), round.size())) continue;
        for (std::size_t call = kAsked + 3; call < kAsked + kArguments; ++call) {
            const auto asked = StereoPassAskedBefore(round, call);
            if (!asked) continue;
            const std::uintptr_t function = from + call + kCallSize + At<std::int32_t>(round, call + 1);
            if (module.InCode(function) && code.RootOf(function) == function && namesIt(function)) found.insert({function, *asked});
        }
    }
    return found;
}

DecalsOfBoth::DecalsOfBoth(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::LoadedModule& code) : mem_(mem), code_(code) {
    if (g_decals) throw std::logic_error("a second DecalsOfBoth");
    g_decals = this;
}

void DecalsOfBoth::Find() {
    const auto from = std::chrono::steady_clock::now();
    const std::set<DecalPass> found = DecalPasses(mem_, code_, code_.Map());
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - from).count();
    if (found.size() != 1)
        throw std::runtime_error(std::format("{} functions look like its decal pass, where one is expected (a look of {} ms)", found.size(), took));
    pass_ = *found.begin();
    engines_ = reinterpret_cast<PassFn>(DetourInPlace(pass_.function, reinterpret_cast<void*>(&PassDetour), 0, kName));
    if (const std::string why = SwitchInPlace(pass_.function, true, kName); !why.empty()) throw std::runtime_error(why);
    log::Line("stereo: the decal pass is at RVA 0x%llx, a view's stereo pass at +0x%zx (a look of %lld ms)",
              static_cast<unsigned long long>(pass_.function - code_.Map().base), pass_.stereoPassAt, static_cast<long long>(took));
}

void DecalsOfBoth::Hold() {
    if (std::exchange(tried_, true)) return;
    try {
        Find();
    } catch (const std::exception& e) {
        log::Line("stereo: decals are left to the engine, which can draw those it gathers before the world in the right eye alone: %s", e.what());
    }
}

std::uintptr_t __fastcall DecalsOfBoth::PassDetour(std::uintptr_t graph, std::uintptr_t view, std::uintptr_t a, std::uintptr_t stage) {
    DecalsOfBoth& d = *g_decals;
    std::uintptr_t result = 0;
    const bool beside = d.second_.Around(view, static_cast<int>(stage), d.pass_.stereoPassAt, [&] { result = d.engines_(graph, view, a, stage); });
    if (beside && !std::exchange(d.said_, true)) log::Line("stereo: the right eye's decals are drawn beside the left one's");
    return result;
}

}  // namespace uht::eyes
