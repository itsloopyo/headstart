// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "image_scan.h"

namespace uht::bedrock::discovery {

// GameRules as the game's own code reads it. Every game rule read the game
// inlines after a virtual call is
//
//   call  <getter>
//   mov   begin, [result + Vector]         ; std::vector<GameRule>
//   mov   end,   [result + Vector + 8]
//   sub   end, begin
//   shr   end, 3
//   imul  end, end, <inverse of Stride/8>  ; the rule count
//   cmp   end, <id + 1>
//   jl    <missing>
//   cmp   byte [begin + id*Stride + TypeAt], BoolType
//   jne   <bad variant access>
//   movzx eax, byte [begin + id*Stride + ValueAt]
//
// and the rule name is the std::string the game's name lookups compare,
// stepping through the same vector by Stride.
//
// Where a std::string keeps its length and capacity, from its start, and the
// capacity below which its text is inline at its start rather than behind a
// pointer there.
struct StringLayout {
    std::uint32_t SizeAt = 0;
    std::uint32_t CapacityAt = 0;
    std::uint32_t InlineBelow = 0;

    bool operator==(const StringLayout&) const = default;
};

struct RuleLayout {
    std::uint32_t Vector = 0;
    std::uint32_t Stride = 0;
    std::uint32_t TypeAt = 0;
    std::uint32_t BoolType = 0;
    std::uint32_t ValueAt = 0;
    std::uint32_t NameAt = 0;
    StringLayout Name;

    bool operator==(const RuleLayout&) const = default;
};

// One virtual slot whose callers read game rules through what it returns, and
// the layout every such read agrees on. The slot is an offset into whichever
// vtable the call went through; the session gate keeps the ones that are the
// level's own getters.
struct RulesGetter {
    std::uint32_t Slot = 0;
    RuleLayout Layout;
};

// One inline bool rule read, decoded from the instructions that follow the
// call returning the rules. `Read` is false when the code is not that shape.
struct RuleRead {
    bool Read = false;
    std::uint32_t Vector = 0;
    std::uint32_t Stride = 0;
    std::uint32_t TypeAt = 0;
    std::uint32_t BoolType = 0;
    std::uint32_t ValueAt = 0;
};
RuleRead DecodeRuleRead(const unsigned char* code, std::size_t available);

// The rule name as one function that walks the rule vector at `vector` by
// `stride` reads it at the top of the loop body, just past the step of the
// register loaded with the vector's begin: the std::string's text taken from
// where its capacity says it is. The capacity is compared with the inline
// limit; above it the text is loaded as a pointer from the name's field, below
// it the field's own address is taken. Where both paths join, the length is
// loaded and the text and length are stored side by side as a string view.
// Size is set only where the view follows. Conflicting when two such reads
// in the function disagree.
enum class NameRead { None, Read, Conflicting };
struct RuleName {
    std::uint32_t At = 0;
    std::uint32_t CapacityAt = 0;
    std::uint32_t InlineBelow = 0;
    std::optional<std::uint32_t> SizeAt;
};
NameRead DecodeRuleNameLoop(const unsigned char* function, std::size_t size, std::uint32_t vector,
                            std::uint32_t stride, RuleName& name);

// Every slot with at least one inline bool rule read behind it, each with the
// one layout its reads agree on. A slot whose reads disagree, or whose rule
// name is not found or not agreed, is left out and logged.
std::vector<RulesGetter> ResolveGameRules(const ModuleImage& image);

}  // namespace uht::bedrock::discovery
