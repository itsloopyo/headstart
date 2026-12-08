// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "game_rules.h"

#include <cstring>
#include <map>

#include "cameraunlock/logging/file_log.h"
#include "code_bytes.h"

namespace uht::bedrock::discovery {
namespace {

constexpr unsigned kRax = 0;
constexpr unsigned kRsp = 4;

// Instructions the decoder follows after the call. Anything it does not know
// ends the decode, so a site it cannot read is skipped rather than guessed.
enum class Op {
    Unknown,
    Neutral,  // touches no general register the decode tracks
    Clobber,  // writes Dest with something the decode does not follow
    MovReg,
    Load,  // mov Dest, [Base + Disp]
    Sub,
    ShiftRight,
    Imul,
    CmpImm,
    Jcc,
    CmpByte,    // cmp byte [Base + Disp], Imm
    MovzxByte,  // movzx Dest, byte [Base + Disp]
    Call,       // call qword ptr [rip + disp32]
};

struct Insn {
    Op Kind = Op::Unknown;
    std::size_t Length = 0;
    unsigned Dest = 0;
    unsigned Source = 0;
    unsigned Base = 0;
    bool Wide = false;
    std::int32_t Disp = 0;
    std::uint32_t Imm = 0;
    unsigned Cond = 0;
};

struct ModRm {
    unsigned Mod = 0;
    unsigned Reg = 0;
    unsigned Rm = 0;
    // [Rm + Disp] with no SIB and not rip-relative.
    bool Simple = false;
    std::int32_t Disp = 0;
    std::size_t Length = 0;  // ModRM through the end of the operand
};

bool ReadModRm(const unsigned char* p, std::size_t available, unsigned char rex, ModRm& out) {
    if (available < 1) return false;
    const unsigned char m = p[0];
    out.Mod = m >> 6;
    out.Reg = ((m >> 3) & 7) | ((rex & 4) ? 8u : 0u);
    out.Rm = (m & 7) | ((rex & 1) ? 8u : 0u);
    std::size_t length = 1;
    const bool sib = out.Mod != 3 && (m & 7) == 4;
    bool baseless = false;
    if (sib) {
        if (available < 2) return false;
        baseless = out.Mod == 0 && (p[1] & 7) == 5;
        length = 2;
    }
    const bool ripRelative = out.Mod == 0 && (m & 7) == 5;
    std::size_t displacement = 0;
    if (out.Mod == 1) displacement = 1;
    if (out.Mod == 2 || ripRelative || baseless) displacement = 4;
    if (available < length + displacement) return false;
    if (displacement == 1) out.Disp = static_cast<std::int8_t>(p[length]);
    if (displacement == 4) std::memcpy(&out.Disp, p + length, sizeof(out.Disp));
    out.Length = length + displacement;
    out.Simple = out.Mod != 3 && !sib && !ripRelative;
    return true;
}

Insn Decode(const unsigned char* p, std::size_t available) {
    Insn out;
    std::size_t i = 0;
    // Operand-size and segment prefixes appear only on the padding nops.
    while (i < available && (p[i] == 0x66 || p[i] == 0x2E)) ++i;
    const bool prefixed = i != 0;
    unsigned char rex = 0;
    if (i < available && p[i] >= 0x40 && p[i] <= 0x4F) rex = p[i++];
    if (i >= available) return out;
    out.Wide = (rex & 8) != 0;
    const unsigned char op = p[i++];
    ModRm m;
    const auto modrm = [&]() { return ReadModRm(p + i, available - i, rex, m); };

    if (op == 0x0F) {
        if (i >= available) return out;
        const unsigned char op2 = p[i++];
        if (op2 == 0x1F && modrm()) {
            out.Kind = Op::Neutral;
            out.Length = i + m.Length;
        } else if (prefixed) {
            return out;
        } else if (op2 >= 0x80 && op2 <= 0x8F && available >= i + 4) {
            out.Kind = Op::Jcc;
            out.Cond = op2 & 0xF;
            out.Length = i + 4;
        } else if ((op2 == 0x57 || op2 == 0x28) && modrm() && m.Mod == 3) {
            out.Kind = Op::Neutral;
            out.Length = i + m.Length;
        } else if (op2 >= 0x40 && op2 <= 0x4F && modrm() && m.Mod == 3) {
            out.Kind = Op::Clobber;
            out.Dest = m.Reg;
            out.Length = i + m.Length;
        } else if (op2 == 0xB6 && modrm() && m.Simple) {
            out.Kind = Op::MovzxByte;
            out.Dest = m.Reg;
            out.Base = m.Rm;
            out.Disp = m.Disp;
            out.Length = i + m.Length;
        }
        return out;
    }
    if (prefixed) return out;
    if (op == 0x90 && rex == 0) {
        out.Kind = Op::Neutral;
        out.Length = i;
        return out;
    }
    if (op >= 0x70 && op <= 0x7F && rex == 0 && available >= i + 1) {
        out.Kind = Op::Jcc;
        out.Cond = op & 0xF;
        out.Length = i + 1;
        return out;
    }
    if (op == 0xFF && rex == 0 && available >= i + 5 && p[i] == 0x15) {
        out.Kind = Op::Call;
        out.Length = i + 5;
        return out;
    }
    if (!modrm()) return out;
    out.Length = i + m.Length;
    switch (op) {
        case 0x89:
        case 0x8B:
            if (m.Mod == 3) {
                out.Kind = Op::MovReg;
                out.Dest = op == 0x89 ? m.Rm : m.Reg;
                out.Source = op == 0x89 ? m.Reg : m.Rm;
            } else if (op == 0x8B && m.Simple) {
                out.Kind = Op::Load;
                out.Dest = m.Reg;
                out.Base = m.Rm;
                out.Disp = m.Disp;
            } else if (op == 0x8B) {
                out.Kind = Op::Clobber;
                out.Dest = m.Reg;
            } else {
                out.Kind = Op::Neutral;
            }
            return out;
        case 0x8D:
            out.Kind = m.Mod == 3 ? Op::Unknown : Op::Clobber;
            out.Dest = m.Reg;
            return out;
        case 0x85:
            out.Kind = m.Mod == 3 ? Op::Neutral : Op::Unknown;
            return out;
        case 0x31:
        case 0x33:
            if (m.Mod == 3) {
                out.Kind = Op::Clobber;
                out.Dest = op == 0x31 ? m.Rm : m.Reg;
            }
            return out;
        case 0x29:
        case 0x2B:
            if (m.Mod == 3) {
                out.Kind = Op::Sub;
                out.Dest = op == 0x29 ? m.Rm : m.Reg;
                out.Source = op == 0x29 ? m.Reg : m.Rm;
            }
            return out;
        case 0xC1:
            if (m.Mod != 3 || available < out.Length + 1) return out;
            out.Dest = m.Rm;
            out.Imm = p[out.Length];
            out.Length += 1;
            out.Kind = ((m.Reg & 7) == 5 || (m.Reg & 7) == 7) ? Op::ShiftRight : Op::Clobber;
            return out;
        case 0x69:
            if (m.Mod != 3 || available < out.Length + 4) return out;
            out.Kind = Op::Imul;
            out.Dest = m.Reg;
            out.Source = m.Rm;
            std::memcpy(&out.Imm, p + out.Length, sizeof(out.Imm));
            out.Length += 4;
            return out;
        case 0x81:
        case 0x83: {
            const std::size_t immediate = op == 0x81 ? 4 : 1;
            if (m.Mod != 3 || available < out.Length + immediate) return out;
            if (op == 0x81) {
                std::memcpy(&out.Imm, p + out.Length, sizeof(out.Imm));
            } else {
                out.Imm = static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int8_t>(p[out.Length])));
            }
            out.Length += immediate;
            out.Dest = m.Rm;
            out.Kind = (m.Reg & 7) == 7 ? Op::CmpImm : Op::Clobber;
            return out;
        }
        case 0x80:
            if (!m.Simple || (m.Reg & 7) != 7 || available < out.Length + 1) return out;
            out.Kind = Op::CmpByte;
            out.Base = m.Rm;
            out.Disp = m.Disp;
            out.Imm = p[out.Length];
            out.Length += 1;
            return out;
        default:
            return out;
    }
}

// The multiplicative inverse of an odd 32-bit number. MSVC divides a vector's
// byte span by its element size as a shift by the size's power of two, then a
// multiply by the inverse of its odd part, which is exact because the span is a
// whole number of elements.
std::uint32_t Inverse(std::uint32_t odd) {
    std::uint32_t x = odd;
    for (int i = 0; i < 5; ++i) x *= 2 - odd * x;
    return x;
}

// The condition codes a rule count is checked against the rule's index with:
// jl/jb skip when count < N (the rule read is N - 1), jle/jbe when count <= N.
bool RuleIndexFromBound(unsigned cond, std::uint32_t bound, std::uint32_t& index) {
    if (cond == 0xC || cond == 0x2) {
        if (bound == 0) return false;
        index = bound - 1;
        return true;
    }
    if (cond == 0xE || cond == 0x6) {
        index = bound;
        return true;
    }
    return false;
}

constexpr int kMaxSiteInstructions = 24;
constexpr int kMaxSetupInstructions = 4;
constexpr std::uint32_t kMaxSlot = 0x4000;
// A GameRule is a few hundred bytes; an index past this into a vector of them
// is not a rule read.
constexpr std::uint32_t kMaxStride = 0x1000;
constexpr std::uint32_t kMaxRuleIndex = 0x400;
constexpr std::uint32_t kMaxStrideShift = 12;
// How far past the step to the next rule the loop body's first look at the
// rule's name may be.
constexpr std::size_t kLoopTop = 0x40;

struct SiteState {
    bool Rules[16] = {};
    int Begin = -1;
    int End = -1;
    std::uint32_t RulesAt = 0;
    bool Subtracted = false;
    bool Shifted = false;
    std::uint32_t Shift = 0;
    std::uint32_t Stride = 0;
    int Count = -1;
    std::uint32_t Bound = 0;
    bool Bounded = false;
    bool Indexed = false;
    std::uint32_t Index = 0;
    bool Tagged = false;
    std::int32_t TagDisp = 0;
    std::uint32_t Tag = 0;
};

void Forget(SiteState& s, unsigned reg) {
    s.Rules[reg] = false;
    if (s.Begin == static_cast<int>(reg)) s.Begin = -2;
    if (s.End == static_cast<int>(reg) && s.Stride == 0) s.End = -2;
    if (s.Count == static_cast<int>(reg) && !s.Bounded) s.Count = -2;
}

std::vector<std::uint32_t> FindSlotCalls(const ModuleImage& image, std::vector<std::uint32_t>& slots) {
    std::vector<std::uint32_t> sites;
    const unsigned char* const text = image.Base + image.TextRva;
    for (std::uint32_t i = 0; i + 7 <= image.TextSize; ++i) {
        // mov rax, [reg + disp32]: REX.W 8B, ModRM mod=10 reg=rax.
        if ((text[i] != 0x48 && text[i] != 0x49) || text[i + 1] != 0x8B || (text[i + 2] & 0xF8) != 0x80 ||
            (text[i + 2] & 7) == 4) {
            continue;
        }
        std::uint32_t slot;
        std::memcpy(&slot, text + i + 3, sizeof(slot));
        if (slot == 0 || slot >= kMaxSlot || slot % 8 != 0) continue;
        std::uint32_t at = i + 7;
        bool called = false;
        for (int n = 0; n <= kMaxSetupInstructions && at < image.TextSize; ++n) {
            const Insn insn = Decode(text + at, image.TextSize - at);
            if (insn.Kind == Op::Call) {
                at += static_cast<std::uint32_t>(insn.Length);
                called = true;
                break;
            }
            const bool setup = insn.Kind == Op::MovReg || insn.Kind == Op::Clobber || insn.Kind == Op::Load;
            if (!setup || insn.Dest == kRax) break;
            at += static_cast<std::uint32_t>(insn.Length);
        }
        if (!called) continue;
        sites.push_back(image.TextRva + at);
        slots.push_back(slot);
    }
    return sites;
}

}  // namespace

RuleRead DecodeRuleRead(const unsigned char* code, std::size_t available) {
    RuleRead out;
    SiteState s;
    s.Rules[kRax] = true;
    std::size_t at = 0;
    for (int n = 0; n < kMaxSiteInstructions && at < available; ++n) {
        const Insn insn = Decode(code + at, available - at);
        if (insn.Kind == Op::Unknown || insn.Kind == Op::Call) return out;
        at += insn.Length;
        switch (insn.Kind) {
            case Op::Neutral:
                break;
            case Op::Jcc:
                if (s.Bounded && !s.Indexed) {
                    if (!RuleIndexFromBound(insn.Cond, s.Bound, s.Index)) return out;
                    s.Indexed = true;
                }
                break;
            case Op::Clobber:
                Forget(s, insn.Dest);
                break;
            case Op::MovReg:
                if (insn.Wide && s.Rules[insn.Source] && insn.Source != insn.Dest) {
                    Forget(s, insn.Dest);
                    s.Rules[insn.Dest] = true;
                } else {
                    Forget(s, insn.Dest);
                }
                break;
            case Op::Load:
                if (insn.Wide && s.Rules[insn.Base] && insn.Disp >= 0) {
                    const auto disp = static_cast<std::uint32_t>(insn.Disp);
                    if (s.Begin == -1) {
                        Forget(s, insn.Dest);
                        s.Begin = static_cast<int>(insn.Dest);
                        s.RulesAt = disp;
                        break;
                    }
                    if (s.End == -1 && s.Begin >= 0 && disp == s.RulesAt + 8) {
                        Forget(s, insn.Dest);
                        s.End = static_cast<int>(insn.Dest);
                        break;
                    }
                }
                Forget(s, insn.Dest);
                break;
            case Op::Sub:
                if (s.End >= 0 && s.Begin >= 0 && insn.Wide && insn.Dest == static_cast<unsigned>(s.End) &&
                    insn.Source == static_cast<unsigned>(s.Begin) && !s.Subtracted) {
                    s.Subtracted = true;
                } else {
                    Forget(s, insn.Dest);
                }
                break;
            case Op::ShiftRight:
                if (s.Subtracted && !s.Shifted && insn.Wide && insn.Dest == static_cast<unsigned>(s.End) &&
                    insn.Imm >= 1 && insn.Imm <= kMaxStrideShift) {
                    s.Shifted = true;
                    s.Shift = insn.Imm;
                } else {
                    Forget(s, insn.Dest);
                }
                break;
            case Op::Imul:
                if (s.Shifted && s.Stride == 0 && insn.Dest == static_cast<unsigned>(s.End) &&
                    insn.Source == insn.Dest && (insn.Imm & 1) != 0) {
                    const std::uint64_t stride = static_cast<std::uint64_t>(Inverse(insn.Imm)) << s.Shift;
                    if (stride > kMaxStride) return out;
                    s.Stride = static_cast<std::uint32_t>(stride);
                    s.Count = s.End;
                } else {
                    Forget(s, insn.Dest);
                }
                break;
            case Op::CmpImm:
                if (s.Stride != 0 && !s.Bounded && insn.Dest == static_cast<unsigned>(s.Count)) {
                    if (insn.Imm > kMaxRuleIndex) return out;
                    s.Bound = insn.Imm;
                    s.Bounded = true;
                }
                break;
            case Op::CmpByte:
                if (s.Indexed && !s.Tagged && s.Begin >= 0 && insn.Base == static_cast<unsigned>(s.Begin)) {
                    s.Tagged = true;
                    s.TagDisp = insn.Disp;
                    s.Tag = insn.Imm;
                }
                break;
            case Op::MovzxByte:
                if (s.Tagged && s.Begin >= 0 && insn.Base == static_cast<unsigned>(s.Begin)) {
                    const std::int64_t first = static_cast<std::int64_t>(s.Index) * s.Stride;
                    const std::int64_t type = s.TagDisp - first;
                    const std::int64_t value = insn.Disp - first;
                    if (type < 0 || type >= s.Stride || value < 0 || value >= s.Stride) return out;
                    out.Read = true;
                    out.Vector = s.RulesAt;
                    out.Stride = s.Stride;
                    out.TypeAt = static_cast<std::uint32_t>(type);
                    out.BoolType = s.Tag;
                    out.ValueAt = static_cast<std::uint32_t>(value);
                    return out;
                }
                Forget(s, insn.Dest);
                break;
            case Op::Unknown:
            case Op::Call:
                return out;
        }
        if (s.Begin == -2 || s.End == -2 || s.Count == -2) return out;
    }
    return out;
}

namespace {

// A REX.W mov or lea of a register from [base + disp] at `at`, or nothing.
struct Operand {
    unsigned Reg = 0;
    unsigned Base = 0;
    std::int32_t Disp = 0;
    std::size_t End = 0;
};

std::optional<Operand> RegisterMemory(const unsigned char* code, std::size_t size, std::size_t at, unsigned char op) {
    if (at + 3 > size || (code[at] & 0xF8) != 0x48 || code[at + 1] != op) return std::nullopt;
    ModRm m;
    if (!ReadModRm(code + at + 2, size - at - 2, code[at], m) || !m.Simple) return std::nullopt;
    return Operand{m.Reg, m.Rm, m.Disp, at + 2 + m.Length};
}

// The store of a register to memory at `at` (REX.W 89), its ModRM read; the
// raw bytes of its memory operand, displacement excepted, are `form`.
struct Store {
    ModRm M;
    unsigned char Form[3] = {};
    std::size_t End = 0;
};

std::optional<Store> RegisterStore(const unsigned char* code, std::size_t size, std::size_t at) {
    if (at + 3 > size || (code[at] & 0xF8) != 0x48 || code[at + 1] != 0x89) return std::nullopt;
    Store out;
    if (!ReadModRm(code + at + 2, size - at - 2, code[at], out.M) || out.M.Mod == 3 ||
        (out.M.Mod == 0 && (code[at + 2] & 7) == 5)) {
        return std::nullopt;
    }
    out.Form[0] = static_cast<unsigned char>(code[at] & 0xFB);
    out.Form[1] = static_cast<unsigned char>(code[at + 2] & 0xC7);
    out.Form[2] = (code[at + 2] & 7) == 4 ? code[at + 3] : 0;
    out.End = at + 2 + out.M.Length;
    return out;
}

// The read of the name whose capacity compare starts at `at`, the step
// register being `step`, or nothing when the code there is not one.
std::optional<RuleName> DecodeNameRead(const unsigned char* function, std::size_t size, std::size_t at, unsigned step,
                                       std::uint32_t stride) {
    // cmp qword [step + capacity], imm8: REX.W 83 /7.
    const unsigned char* const q = function + at;
    if (at + 3 > size || (q[0] & 0xF8) != 0x48 || q[1] != 0x83) return std::nullopt;
    ModRm m;
    if (!ReadModRm(q + 2, size - at - 2, q[0], m) || !m.Simple || (m.Reg & 7) != 7 || m.Rm != step || m.Disp < 0 ||
        at + 2 + m.Length >= size) {
        return std::nullopt;
    }
    const auto capacity = static_cast<std::uint32_t>(m.Disp);
    const unsigned char inlineBelow = q[2 + m.Length];
    std::size_t p = at + 2 + m.Length + 1;
    if (inlineBelow == 0 || inlineBelow >= 0x80 || capacity + 8 > stride) return std::nullopt;

    std::size_t inlineAt;
    if (p + 2 <= size && function[p] == 0x72) {
        inlineAt = p + 2 + static_cast<std::int8_t>(function[p + 1]);
        p += 2;
    } else if (p + 6 <= size && function[p] == 0x0F && function[p + 1] == 0x82) {
        std::int32_t rel;
        std::memcpy(&rel, function + p + 2, sizeof(rel));
        p += 6;
        inlineAt = p + rel;
    } else {
        return std::nullopt;
    }
    const auto pointer = RegisterMemory(function, size, p, 0x8B);
    if (!pointer || pointer->Base != step || pointer->Disp < 0 || inlineAt >= size) return std::nullopt;
    const auto text = RegisterMemory(function, size, inlineAt, 0x8D);
    if (!text || text->Base != step || text->Reg == step || text->Reg != pointer->Reg ||
        text->Disp != pointer->Disp || static_cast<std::uint32_t>(text->Disp) >= capacity) {
        return std::nullopt;
    }
    RuleName name;
    name.At = static_cast<std::uint32_t>(text->Disp);
    name.CapacityAt = capacity - name.At;
    name.InlineBelow = inlineBelow;

    const auto length = RegisterMemory(function, size, text->End, 0x8B);
    if (!length || length->Base != step || length->Reg == text->Reg || length->Disp <= text->Disp ||
        static_cast<std::uint32_t>(length->Disp) == capacity ||
        static_cast<std::uint32_t>(length->Disp) + 8 > stride) {
        return name;
    }
    const auto first = RegisterStore(function, size, length->End);
    const auto second = first ? RegisterStore(function, size, first->End) : std::nullopt;
    if (second && first->M.Reg == text->Reg && second->M.Reg == length->Reg &&
        std::memcmp(first->Form, second->Form, sizeof(first->Form)) == 0 && second->M.Disp == first->M.Disp + 8) {
        name.SizeAt = static_cast<std::uint32_t>(length->Disp) - name.At;
    }
    return name;
}

}  // namespace

NameRead DecodeRuleNameLoop(const unsigned char* function, std::size_t size, std::uint32_t vector,
                            std::uint32_t stride, RuleName& name) {
    bool found = false;
    for (std::size_t i = 0; i + 7 <= size; ++i) {
        // add reg, imm32: REX.W 81 /0 with a register operand.
        const unsigned char* const p = function + i;
        if ((p[0] & 0xFA) != 0x48 || p[1] != 0x81 || (p[2] & 0xF8) != 0xC0) continue;
        std::uint32_t imm;
        std::memcpy(&imm, p + 3, sizeof(imm));
        if (imm != stride) continue;
        const unsigned step = (p[2] & 7) | ((p[0] & 1) ? 8u : 0u);
        if (step == kRsp) continue;

        bool loadsBegin = false;
        for (std::size_t j = 0; j + 4 <= i && !loadsBegin; ++j) {
            const unsigned char* const q = function + j;
            if ((q[0] & 0xF8) != 0x48 || q[1] != 0x8B) continue;
            ModRm m;
            if (!ReadModRm(q + 2, i - j - 2, q[0], m) || !m.Simple || m.Reg != step) continue;
            loadsBegin = m.Disp == static_cast<std::int32_t>(vector);
        }
        if (!loadsBegin) continue;

        const std::size_t top = i + 7;
        for (std::size_t j = top; j + 5 <= size && j < top + kLoopTop; ++j) {
            const auto read = DecodeNameRead(function, size, j, step, stride);
            if (!read) continue;
            if (!found) {
                found = true;
                name = *read;
                continue;
            }
            if (read->At != name.At || read->CapacityAt != name.CapacityAt ||
                read->InlineBelow != name.InlineBelow ||
                (read->SizeAt && name.SizeAt && *read->SizeAt != *name.SizeAt)) {
                return NameRead::Conflicting;
            }
            if (!name.SizeAt) name.SizeAt = read->SizeAt;
        }
    }
    return found ? NameRead::Read : NameRead::None;
}

namespace {

struct SlotReads {
    RuleLayout Layout;
    bool Agreed = true;
    unsigned Reads = 0;
};

}  // namespace

std::vector<RulesGetter> ResolveGameRules(const ModuleImage& image) {
    cameraunlock::logging::Line("Recovering the game rule layout from the code that reads it...");
    std::vector<RulesGetter> out;
    std::vector<std::uint32_t> slots;
    const std::vector<std::uint32_t> sites = FindSlotCalls(image, slots);
    std::map<std::uint32_t, SlotReads> bySlot;
    for (std::size_t i = 0; i < sites.size(); ++i) {
        const std::uint32_t site = sites[i];
        const RuleRead read = DecodeRuleRead(image.Base + site, image.TextRva + image.TextSize - site);
        if (!read.Read) continue;
        const RuleLayout layout{read.Vector, read.Stride, read.TypeAt, read.BoolType, read.ValueAt, 0};
        SlotReads& entry = bySlot[slots[i]];
        if (entry.Reads == 0) {
            entry.Layout = layout;
        } else if (!(entry.Layout == layout)) {
            entry.Agreed = false;
        }
        ++entry.Reads;
    }

    // Every function that steps a register by one of the rule sizes, from one
    // pass, for the name decode below.
    std::map<std::uint32_t, std::vector<FunctionBounds>> steppers;
    for (const auto& [slot, entry] : bySlot) {
        if (entry.Agreed) steppers[entry.Layout.Stride];
    }
    const unsigned char* const text = image.Base + image.TextRva;
    // add reg, imm32: REX.W 81 /0, keyed on the opcode after the REX byte.
    ForEachByte(text, 1, image.TextSize, 6, 0x81, [&](std::size_t opcode) {
        const std::size_t i = opcode - 1;
        if ((text[i] & 0xFA) != 0x48 || (text[i + 2] & 0xF8) != 0xC0) return;
        std::uint32_t imm;
        std::memcpy(&imm, text + i + 3, sizeof(imm));
        const auto stepping = steppers.find(imm);
        FunctionBounds bounds;
        if (stepping == steppers.end() ||
            !FunctionContaining(image, image.TextRva + static_cast<std::uint32_t>(i), bounds)) {
            return;
        }
        std::vector<FunctionBounds>& functions = stepping->second;
        if (functions.empty() || functions.back().Begin != bounds.Begin) functions.push_back(bounds);
    });

    struct NamedSlot {
        std::uint32_t Slot;
        SlotReads* Entry;
        RuleName Name;
    };
    std::vector<NamedSlot> namedSlots;
    for (auto& [slot, entry] : bySlot) {
        if (!entry.Agreed) {
            cameraunlock::logging::Line("  rule reads behind vtable slot 0x%X disagree on the rule layout; not used.", slot);
            continue;
        }
        bool named = false;
        bool agreed = true;
        RuleName name;
        for (const FunctionBounds& bounds : steppers[entry.Layout.Stride]) {
            RuleName read;
            const NameRead result = DecodeRuleNameLoop(image.Base + bounds.Begin, bounds.End - bounds.Begin,
                                                       entry.Layout.Vector, entry.Layout.Stride, read);
            if (result == NameRead::None) continue;
            if (result == NameRead::Conflicting) {
                agreed = false;
            } else if (!named) {
                name = read;
            } else if (read.At != name.At || read.CapacityAt != name.CapacityAt ||
                       read.InlineBelow != name.InlineBelow ||
                       (read.SizeAt && name.SizeAt && *read.SizeAt != *name.SizeAt)) {
                agreed = false;
            } else if (!name.SizeAt) {
                name.SizeAt = read.SizeAt;
            }
            named = true;
        }
        if (!named || !agreed) {
            cameraunlock::logging::Line("  the rule name behind vtable slot 0x%X was %s; not used.", slot,
                                        named ? "read two ways" : "not found");
            continue;
        }
        entry.Layout.NameAt = name.At;
        namedSlots.push_back({slot, &entry, name});
    }

    // The name is one std::string type, so a slot whose own loops never take
    // its length shares it with the slots over rules of the same size whose
    // loops do, where they find the name at the same place.
    for (NamedSlot& named : namedSlots) {
        std::optional<std::uint32_t> size = named.Name.SizeAt;
        bool agreed = true;
        for (const NamedSlot& other : namedSlots) {
            if (!other.Name.SizeAt || other.Entry->Layout.Stride != named.Entry->Layout.Stride ||
                other.Name.At != named.Name.At || other.Name.CapacityAt != named.Name.CapacityAt ||
                other.Name.InlineBelow != named.Name.InlineBelow) {
                continue;
            }
            if (size && *size != *other.Name.SizeAt) agreed = false;
            if (!size) size = other.Name.SizeAt;
        }
        if (!size || !agreed) {
            cameraunlock::logging::Line("  the length of the rule name behind vtable slot 0x%X was %s; not used.",
                                        named.Slot, size ? "read at two offsets" : "not read anywhere");
            continue;
        }
        RuleLayout& layout = named.Entry->Layout;
        layout.Name = {*size, named.Name.CapacityAt, named.Name.InlineBelow};
        cameraunlock::logging::Line(
            "  game rules behind vtable slot 0x%X (%u reads): vector at +0x%X, 0x%X bytes a rule, type +0x%X (bool %u), "
            "value +0x%X, name +0x%X (a std::string with its length at +0x%X%s and capacity at +0x%X, the text inline "
            "below a capacity of %u).",
            named.Slot, named.Entry->Reads, layout.Vector, layout.Stride, layout.TypeAt, layout.BoolType,
            layout.ValueAt, layout.NameAt, layout.Name.SizeAt,
            named.Name.SizeAt ? "" : " as loops behind other slots read it", layout.Name.CapacityAt,
            layout.Name.InlineBelow);
        out.push_back({named.Slot, layout});
    }
    return out;
}

}  // namespace uht::bedrock::discovery
