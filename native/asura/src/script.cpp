// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "script.h"

#include <cstring>
#include <map>
#include <optional>
#include <stdexcept>
#include <utility>

namespace uht::asura::script {
namespace {

using code::Insn;

// Where `name` lies in the image as a whole UTF-16 string, its NUL included,
// on a two-byte boundary after a NUL character or on a four-byte one.
std::vector<Va> Names(const Image& image, const std::wstring& name) {
    std::vector<std::uint8_t> bytes((name.size() + 1) * 2, 0);
    for (std::size_t i = 0; i < name.size(); ++i) {
        bytes[i * 2] = static_cast<std::uint8_t>(name[i] & 0xFF);
        bytes[i * 2 + 1] = static_cast<std::uint8_t>(name[i] >> 8);
    }
    std::vector<Va> out;
    for (Va at : image.FindAll(bytes.data(), bytes.size())) {
        if (at % 2) continue;
        if (at % 4 == 0 || (image.InImage(at - 2, 2) && image.Read<std::uint16_t>(at - 2) == 0)) out.push_back(at);
    }
    return out;
}

#ifndef _WIN64

// push imm32 is 68 and four bytes, so the registered value's push sits five
// bytes before the name's, and the call follows the name's.
std::vector<Registered> RegistrationsOf(const Image& image, Va name) {
    std::vector<Registered> out;
    std::uint8_t push[5] = {0x68};
    const auto imm = static_cast<std::uint32_t>(name);
    std::memcpy(push + 1, &imm, sizeof(imm));
    for (Va at : image.FindAll(push, sizeof(push))) {
        if (!image.InCode(at) || !image.InCode(at - 5)) continue;
        const std::optional<Insn> before = code::TryDecode(image, at - 5);
        const std::optional<Insn> after = code::TryDecode(image, at + 5);
        if (!before || !after || before->opcode != 0x68 || before->next != at || !after->CallRel()) continue;
        const Va value = static_cast<Va>(before->imm);
        if (image.InWritable(value, 1)) out.push_back({value, false});
        else if (image.InCode(value)) out.push_back({value, true});
    }
    return out;
}

#else

constexpr int kRcx = 1, kRdx = 2, kRsp = 4, kRbp = 5, kR8 = 8;

// What a run of straight-line registration code has put where: each register
// and frame slot last loaded with an image address by a lea, and the frame
// slot r8 points at.
struct Track {
    std::map<int, Va> reg;
    std::map<std::pair<int, std::int32_t>, Va> slot;
    std::optional<std::pair<int, std::int32_t>> r8Slot;
    bool rcxName = false;
    bool rdxName = false;

    void Forget(int r) {
        reg.erase(r);
        if (r == kR8) r8Slot.reset();
        if (r == kRcx) rcxName = false;
        if (r == kRdx) rdxName = false;
    }
};

bool Frame(const Insn& i) { return (i.base == kRsp || i.base == kRbp) && i.index == Insn::kNone; }

// Reads each function that refers to the name RIP-relative from its entry, up
// to each call that takes the name in rcx or in rdx (a constructor taking its
// object in rcx, as Sniper Elite V2 Remastered registers its pause menu's
// Frontend.InGame.Pause.IsOpen), with the handler or the variable in r8.
std::vector<Registered> RegistrationsOf(const Image& image, Va name) {
    std::vector<Registered> out;
    for (Va fn : image.FunctionsReferring(name)) {
        Track t;
        Va at = fn;
        for (int n = 0; n < 8192 && image.FunctionOf(at) == fn; ++n) {
            const std::optional<Insn> i = code::TryDecode(image, at);
            if (!i) break;
            at = i->next;
            if (i->opcode == 0x8D && i->Memory()) {
                t.Forget(i->reg);
                if (const std::optional<Va> a = i->Absolute()) {
                    t.reg[i->reg] = *a;
                    if (i->reg == kRcx) t.rcxName = *a == name;
                    if (i->reg == kRdx) t.rdxName = *a == name;
                } else if (Frame(*i) && i->reg == kR8) {
                    t.r8Slot = std::make_pair(i->base, i->disp);
                }
                continue;
            }
            if (i->opcode == 0x89 && i->rexW && i->Memory() && Frame(*i)) {
                const auto key = std::make_pair(i->base, i->disp);
                if (const auto r = t.reg.find(i->reg); r != t.reg.end()) t.slot[key] = r->second;
                else t.slot.erase(key);
                continue;
            }
            if (i->CallRel()) {
                if (t.rcxName || t.rdxName) {
                    if (const auto r = t.reg.find(kR8); r != t.reg.end() && image.InCode(r->second)) {
                        out.push_back({r->second, true});
                    } else if (t.r8Slot) {
                        if (const auto s = t.slot.find(*t.r8Slot); s != t.slot.end() && image.InWritable(s->second, 1))
                            out.push_back({s->second, false});
                    }
                }
                for (int r : {0, 1, 2, 8, 9, 10, 11}) t.Forget(r);
                continue;
            }
            if (i->Ret() || i->opcode == 0xCC) break;
            // A mov or xor into a register this tracks: what it held is gone.
            if ((i->opcode == 0x8B && i->modrm) || ((i->opcode == 0x33 || i->opcode == 0x31) && i->mod == 3)) t.Forget(i->reg);
            else if (i->opcode == 0x89 && i->mod == 3) t.Forget(i->rm);
            else if (i->opcode >= 0xB8 && i->opcode <= 0xBF) t.Forget(i->reg);
        }
    }
    return out;
}

#endif

Registered One(const Image& image, const std::wstring& name, bool wantCode) {
    std::optional<Registered> found;
    for (const Registered& r : Registrations(image, name)) {
        if (r.code != wantCode) continue;
        if (found && found->value != r.value)
            throw std::runtime_error("the script name " + Narrow(name) + " is registered with two " +
                                     (wantCode ? "handlers" : "addresses") + ", " + source::Hex(found->value) + " and " +
                                     source::Hex(r.value));
        found = r;
    }
    if (!found)
        throw std::runtime_error("no registration of the script " + std::string(wantCode ? "function " : "variable ") + Narrow(name) +
                                 " was found in the game's code");
    return *found;
}

}  // namespace

std::string Narrow(const std::wstring& w) {
    std::string out;
    for (wchar_t c : w) out.push_back(c < 0x80 ? static_cast<char>(c) : '?');
    return out;
}

std::vector<Registered> Registrations(const Image& image, const std::wstring& name) {
    const std::vector<Va> names = Names(image, name);
    if (names.empty()) throw std::runtime_error("the game holds no script name " + Narrow(name));
    std::vector<Registered> out;
    for (Va n : names)
        for (const Registered& r : RegistrationsOf(image, n)) {
            bool seen = false;
            for (const Registered& o : out) seen = seen || (o.value == r.value && o.code == r.code);
            if (!seen) out.push_back(r);
        }
    return out;
}

Va Variable(const Image& image, const std::wstring& name) { return One(image, name, false).value; }
Va Function(const Image& image, const std::wstring& name) { return One(image, name, true).value; }

Va ResultSetter(const Image& image, Va handler) {
    std::optional<Insn> call;
    Va at = handler;
    for (int n = 0; n < 64; ++n) {
        const Insn i = code::Decode(image, at);
        at = i.next;
        if (i.Ret()) {
            if (!call) throw std::runtime_error("the script handler at " + source::Hex(handler) + " makes no direct call to answer through");
            // The answer call is detoured for every caller, and while a value
            // is taken it returns nothing, so the handler must not read what
            // it returns: the instruction after it (an add esp, n between)
            // sets al or eax afresh.
            Va after = call->next;
            Insn next = code::Decode(image, after);
            if (next.opcode == 0x83 && next.mod == 3 && next.rm == 4 && next.reg == 0) next = code::Decode(image, next.next);
            const bool fresh = next.opcode == 0xB0 || (next.opcode == 0xB8 && next.reg == 0) ||
                               ((next.opcode == 0x32 || next.opcode == 0x33 || next.opcode == 0x30 || next.opcode == 0x31) &&
                                next.mod == 3 && next.reg == 0 && next.rm == 0);
            if (!fresh)
                throw std::runtime_error("the script handler at " + source::Hex(handler) + " goes on at " + source::Hex(next.at) +
                                         " with what its answer call returns, which the backend does not hand back");
            return call->target;
        }
        if (i.CallRel() || (i.opcode == 0xFF && (i.reg == 2 || i.reg == 3))) {
            if (call || !i.CallRel())
                throw std::runtime_error("the script handler at " + source::Hex(handler) + " makes more than one call or an indirect one, " +
                                         source::Hex(i.at));
            call = i;
        }
    }
    throw std::runtime_error("the script handler at " + source::Hex(handler) + " does not return within 64 instructions");
}

}  // namespace uht::asura::script
