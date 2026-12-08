// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "state.h"

#include <Windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <optional>
#include <set>
#include <stdexcept>
#include <unordered_set>
#include <utility>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "insn.h"
#include "mem.h"

namespace uht::mtf::state {
namespace {

using mem::kPtr;
using mem::ReadPtr;
using mem::ReadU32;

// The process's readable committed regions, sorted, as they are now.
std::vector<image::Range> Readable() {
    std::vector<image::Range> out;
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    auto p = reinterpret_cast<std::uintptr_t>(si.lpMinimumApplicationAddress);
    const auto end = reinterpret_cast<std::uintptr_t>(si.lpMaximumApplicationAddress);
    MEMORY_BASIC_INFORMATION mbi;
    while (p < end && VirtualQuery(reinterpret_cast<void*>(p), &mbi, sizeof(mbi)) == sizeof(mbi)) {
        const std::uintptr_t b = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
        const std::uintptr_t e = b + mbi.RegionSize;
        constexpr DWORD kReadable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        if (mbi.State == MEM_COMMIT && (mbi.Protect & kReadable) && !(mbi.Protect & PAGE_GUARD)) {
            if (!out.empty() && out.back().end == b) out.back().end = e;
            else out.push_back({b, e});
        }
        if (e <= p) break;
        p = e;
    }
    return out;
}

bool In(const std::vector<image::Range>& sorted, std::uintptr_t p) {
    const auto it = std::upper_bound(sorted.begin(), sorted.end(), p, [](std::uintptr_t v, const image::Range& r) { return v < r.begin; });
    return it != sorted.begin() && std::prev(it)->Holds(p, kPtr);
}

using props::Type;

#ifndef _WIN64
// Every place `text` is held whole (a NUL before and after), in the image's data.
std::vector<std::uintptr_t> Strings(const image::Image& img, const std::string& text) {
    std::vector<int> pattern(text.begin(), text.end());
    pattern.push_back(0);
    std::vector<std::uintptr_t> out;
    for (const auto* ranges : {&img.ReadOnly(), &img.Writable()})
        for (const image::Range& r : *ranges)
            for (std::uintptr_t at : image::Find(r, pattern)) {
                std::uint32_t before = 0;
                if (at > r.begin && img.U32(at - 1, before) && (before & 0xFF) != 0) continue;
                out.push_back(at);
            }
    return out;
}

// `push imm32` of `value`.
std::vector<int> PushOf(std::uintptr_t value) {
    return {0x68, int(value & 0xFF), int((value >> 8) & 0xFF), int((value >> 16) & 0xFF), int(value >> 24)};
}

#endif
}  // namespace

const std::set<std::uintptr_t>& Singletons::VtablesUnder(const dti::Class& cls) {
    auto it = vtablesUnder_.find(cls.dti);
    if (it == vtablesUnder_.end()) it = vtablesUnder_.emplace(cls.dti, reg_->VtablesUnder(cls)).first;
    return it->second;
}

bool Singletons::IsUnit(const dti::Class& cls) const { return unit_ && reg_->DerivesFrom(cls.dti, unit_->dti); }

// sUnit keeps its move lines in its own object, each an sUnit::MoveLine with
// its vtable first and, a few dwords on, the line's first unit and then its
// last. RE5 (re5dx9.exe): lines 0x20 apart, named ("PL :06", "Camera :08"...),
// a unit's next at +0x08; RE6 (BH6.exe): lines 0x18 apart, unnamed, a unit's
// next at +0x18 (both read 2026-11-06). Monster Hunter: World: 64 lines 0xF8
// apart from sMhUnit+0x38, the first unit at +0x48 and the last at +0x50, a
// unit's next at +0x30, the player's uPlayer on the line at +0x9E8 (read in
// a running game, 2026-11-12). Where the next is, is learnt: the
// offset whose chain from a line's first unit ends at that line's last. Every
// step is checked by the vtables the registry gives: a dword is taken for a
// line only when it is a MoveLine vtable, for a unit only when the object it
// points at has a cUnit vtable, so a layout that is not this one finds nothing
// rather than something else.
NextOffset FindNextOffset(std::uintptr_t first, std::uintptr_t last, const std::function<bool(std::uintptr_t)>& isUnit, std::uint32_t from,
                          std::uint32_t to, int most) {
    NextOffset out;
    for (std::uint32_t next = from; next < to; next += kPtr) {
        std::uintptr_t u = first;
        bool reached = false;
        std::unordered_set<std::uintptr_t> seen;
        for (int n = 0; u && n < most && isUnit(u) && seen.insert(u).second; ++n) {
            if (u == last) {
                reached = true;
                break;
            }
            if (!ReadPtr(u + next, u)) break;
        }
        if (!reached) continue;
        if (out.offset) return {0, true};
        out.offset = next;
    }
    return out;
}

std::uintptr_t Singletons::LiveUnit(const dti::Class& cls) {
    const auto units = LiveUnits(cls, 1);
    return units.empty() ? 0 : units.front();
}

// sUnit's lines are members of its object, so where they are is kept; looked
// for again now and then in case it was read while the object was being made.
const std::vector<std::uint32_t>& Singletons::LineOffsets(std::uintptr_t sys, const std::set<std::uintptr_t>& lines) {
#ifdef _WIN64
    constexpr std::uint32_t kSystemSpan = 0x4000;
#else
    constexpr std::uint32_t kSystemSpan = 0x1000;
#endif
    const unsigned long long now = GetTickCount64();
    if (sys == linesOf_ && now - linesAt_ < kLinesRetryMs) return lineOffsets_;
    linesOf_ = sys;
    linesAt_ = now;
    lineOffsets_.clear();
    for (std::uint32_t at = 0; at < kSystemSpan; at += kPtr) {
        std::uintptr_t vt = 0;
        if (ReadPtr(sys + at, vt) && lines.count(vt)) lineOffsets_.push_back(at);
    }
    return lineOffsets_;
}

std::vector<std::uintptr_t> Singletons::LiveUnits(const dti::Class& cls, std::size_t most) {
#ifdef _WIN64
    // How far into a line its units are looked for: Monster Hunter: World's
    // first unit is at +0x48 and its last at +0x50.
    constexpr std::uintptr_t kLineSpan = 0x50 + kPtr;
#else
    constexpr std::uintptr_t kLineSpan = 6 * kPtr;
#endif
    // Where a unit's next may be, past its vtable.
    constexpr std::uint32_t kNextFrom = kPtr, kNextTo = 0x10 * kPtr;
    constexpr int kMostUnits = 8192;
    std::vector<std::uintptr_t> out;
    if (!system_ || !line_ || !unit_ || !most) return out;
    const std::uintptr_t sys = Of(*system_);
    if (!sys) return out;
    const auto& lines = VtablesUnder(*line_);
    const auto& units = VtablesUnder(*unit_);
    const auto& wanted = VtablesUnder(cls);
    const auto unitVtable = [&](std::uintptr_t object) -> std::uintptr_t {
        std::uintptr_t vt = 0;
        return object && ReadPtr(object, vt) && units.count(vt) ? vt : 0;
    };
    for (const std::uint32_t at : LineOffsets(sys, lines)) {
        std::uintptr_t vt = 0;
        if (!ReadPtr(sys + at, vt) || !lines.count(vt)) continue;
        // The line's first unit is the first unit pointer in it, its last the
        // pointer after.
        for (std::uintptr_t k = kPtr; k < kLineSpan; k += kPtr) {
            std::uintptr_t u = 0, last = 0;
            if (!ReadPtr(sys + at + k, u) || !unitVtable(u)) continue;
            if (!unitNext_.load() && ReadPtr(sys + at + k + kPtr, last) && unitVtable(last) && last != u) {
                const NextOffset found = FindNextOffset(u, last, [&](std::uintptr_t o) { return unitVtable(o) != 0; }, kNextFrom, kNextTo, kMostUnits);
                if (found.offset) {
                    unitNext_.store(found.offset);
                    ::cameraunlock::logging::Line("state: a unit keeps the next on its move line at +0x%X", found.offset);
                } else if (found.ambiguous && !saidAmbiguousNext_.exchange(true)) {
                    ::cameraunlock::logging::Line("state: more than one offset in a unit leads along its move line to the last, so "
                                                  "no unit is found until a line settles it (said once)");
                }
            }
            const std::uint32_t unitNext = unitNext_.load();
            // Until the next is known no line can be walked whole, and a part of one would read as all of it.
            if (!unitNext) break;
            for (int n = 0; u && n < kMostUnits; ++n) {
                const std::uintptr_t uvt = unitVtable(u);
                if (!uvt) break;
                if (wanted.count(uvt)) {
                    out.push_back(u);
                    if (out.size() >= most) return out;
                }
                if (!ReadPtr(u + unitNext, u)) break;
            }
            break;
        }
    }
    return out;
}

std::uintptr_t Singletons::Find(const dti::Class& cls) const {
    const std::set<std::uintptr_t> vtables = reg_->VtablesUnder(cls);
    if (vtables.empty()) return 0;
    const std::vector<image::Range> readable = Readable();
    for (const image::Range& r : img_->Writable()) {
        for (std::uintptr_t p = (r.begin + kPtr - 1) & ~(kPtr - 1); p + kPtr <= r.end; p += kPtr) {
            std::uintptr_t object = 0, vt = 0;
            if (!ReadPtr(p, object) || !object || !In(readable, object)) continue;
            // An object inside the image is a static one, not the system's.
            if (img_->Holds(object)) continue;
            if (ReadPtr(object, vt) && vtables.count(vt)) return p;
        }
    }
    return 0;
}

std::uintptr_t Singletons::Of(const dti::Class& cls, unsigned retryMs) {
    if (IsUnit(cls)) return LiveUnit(cls);
    auto it = slots_.find(cls.dti);
    if (it == slots_.end()) {
        const unsigned long long now = GetTickCount64();
        auto& last = lastLook_[cls.dti];
        if (last && now - last < retryMs) return 0;
        last = now;
        const std::uintptr_t slot = Find(cls);
        if (!slot) return 0;
        it = slots_.emplace(cls.dti, slot).first;
    }
    std::uintptr_t object = 0;
    return ReadPtr(it->second, object) ? object : 0;
}

std::uintptr_t Singletons::SlotOf(const dti::Class& cls) const {
    const auto it = slots_.find(cls.dti);
    return it == slots_.end() ? 0 : it->second;
}

#ifndef _WIN64
ArchiveFlag FindArchiveFlag(const image::Image& img, const std::string& path) {
    const std::vector<std::uintptr_t> names = Strings(img, path);
    if (names.empty()) throw std::runtime_error("the game holds no archive named '" + path + "'");
    std::optional<ArchiveFlag> found;
    for (std::uintptr_t name : names)
        for (const image::Range& r : img.Code())
            for (std::uintptr_t push : image::Find(r, PushOf(name))) {
                // The nearest test before the push: F6 /0 with a disp32 (modrm
                // 0x80..0x87 without a SIB byte), then the disp and the bit.
                for (std::uintptr_t t = push - 7; t + kArchiveTestSpan >= push && t >= r.begin; --t) {
                    std::uint32_t head = 0, disp = 0, tail = 0;
                    if (!img.U32(t, head) || !img.U32(t + 2, disp) || !img.U32(t + 6, tail)) break;
                    const std::uint8_t op = head & 0xFF, modrm = (head >> 8) & 0xFF, bit = tail & 0xFF;
                    if (op != 0xF6 || modrm < 0x80 || modrm > 0x87 || modrm == 0x84 || !bit) continue;
                    if (found && (found->offset != disp || found->bit != bit))
                        throw std::runtime_error("the code that loads '" + path + "' tests two different flags first");
                    found = ArchiveFlag{disp, bit, t};
                    break;
                }
            }
    if (!found) throw std::runtime_error("no code tests a flag just before it loads '" + path + "'");
    return *found;
}

namespace {

std::uint8_t Byte(const image::Image& img, std::uintptr_t at) {
    std::uint32_t v = 0;
    return img.U32(at, v) ? static_cast<std::uint8_t>(v & 0xFF) : 0;
}

// mov ecx, r (8B /r or 89 /r between registers).
bool IsMovEcx(const insn::Insn& in) {
    return in.modrm && in.mod == 3 && ((in.op == 0x8B && in.reg == insn::kEcx) || (in.op == 0x89 && in.rm == insn::kEcx));
}

// xor r, r or sub r, r.
bool Zeroes(const insn::Insn& in) {
    return (in.op == 0x33 || in.op == 0x31 || in.op == 0x2B || in.op == 0x29) && in.modrm && in.mod == 3 && in.reg == in.rm;
}

// Whether the instruction changes register r. Only the instructions listed
// here are known to: any other is taken to leave r alone, so a load between
// a switch's argument and its use is found by these alone.
bool Writes(const insn::Insn& in, int r) {
    if (in.op >= 0x0F40 && in.op <= 0x0F4F) return in.modrm && in.reg == r;
    switch (in.op) {
        case 0x8B: case 0x8A: case 0x8D: case 0x03: case 0x0B: case 0x13: case 0x1B: case 0x23: case 0x2B: case 0x33:
        case 0x0FB6: case 0x0FB7: case 0x0FBE: case 0x0FBF: case 0x0FAF: case 0x69: case 0x6B:
            return in.modrm && in.reg == r;
        case 0xA1: case 0xAD:
            return r == insn::kEax;
        case 0x99:
            return r == insn::kEdx;
        case 0xF7:
            // mul, imul, div, idiv write edx:eax.
            if (in.modrm && in.reg >= 4 && (r == insn::kEax || r == insn::kEdx)) return true;
            return in.modrm && in.mod == 3 && in.rm == r;
        case 0x89: case 0x88: case 0x01: case 0x09: case 0x11: case 0x19: case 0x21: case 0x29: case 0x31: case 0x87:
        case 0x81: case 0x83: case 0xC1: case 0xC7: case 0xD1: case 0xD3: case 0xFF:
            return in.modrm && in.mod == 3 && in.rm == r;
        case 0xE8:
            return r == insn::kEax || r == insn::kEcx || r == insn::kEdx;
        default:
            break;
    }
    if (in.op >= 0x40 && in.op <= 0x4F) return static_cast<int>(in.op & 7) == r;
    if (in.op >= 0x58 && in.op <= 0x5F) return static_cast<int>(in.op - 0x58) == r;
    if (in.op >= 0xB8 && in.op <= 0xBF) return static_cast<int>(in.op - 0xB8) == r;
    if (in.op >= 0x91 && in.op <= 0x97) return r == insn::kEax || static_cast<int>(in.op - 0x90) == r;
    return false;
}

}  // namespace

SwitchedField FindSwitchedField(const image::Image& img, const std::string& text) {
    const std::vector<std::uintptr_t> names = Strings(img, text);
    if (names.empty()) throw std::runtime_error("the game holds no text '" + text + "'");
    // The switches whose case pushes the text: their function and the argument read.
    std::vector<std::pair<std::uintptr_t, int>> switches;
    for (std::uintptr_t name : names)
        for (const image::Range& r : img.Code())
            for (std::uintptr_t push : image::Find(r, PushOf(name))) {
                for (std::uintptr_t h = push; h + kSwitchSpan > push && h >= r.begin; --h) {
                    std::uint32_t w0 = 0, w1 = 0, w3 = 0, table = 0;
                    if (!img.U32(h, w0) || !img.U32(h + 4, w1) || !img.U32(h + 12, w3) || !img.U32(h + 15, table))
                        continue;
                    // 8B /r [ebp+d8] (mod 01, rm 101); 83 F8+r n; 0F 87 rel32; FF 24 85+r*8 table32.
                    const std::uint8_t mov = w0 & 0xFF, load = (w0 >> 8) & 0xFF, disp = (w0 >> 16) & 0xFF;
                    if (mov != 0x8B || (load & 0xC7) != 0x45) continue;
                    const int reg = (load >> 3) & 7;
                    if ((w0 >> 24) != 0x83 || (w1 & 0xFF) != (0xF8u | reg) || ((w1 >> 16) & 0xFFFF) != 0x870F) continue;
                    if ((w3 & 0xFFFF) != 0x24FF || ((w3 >> 16) & 0xFF) != (0x85u | (reg << 3))) continue;
                    // The case the push is in: the nearest at or before it.
                    const std::uint32_t cases = ((w1 >> 8) & 0xFF) + 1;
                    std::uintptr_t nearest = 0;
                    for (std::uint32_t i = 0; i < cases; ++i) {
                        std::uint32_t e = 0;
                        if (!img.U32(table + 4 * i, e) || !img.InCode(e)) {
                            nearest = 0;
                            break;
                        }
                        if (e <= push && e > nearest) nearest = e;
                    }
                    if (!nearest || push - nearest >= kCaseSpan) continue;
                    // The argument read: [ebp+8] the first, signed so a local ([ebp-n]) is none.
                    const int fromFrame = static_cast<std::int8_t>(disp);
                    if (fromFrame < 8 || fromFrame % 4) continue;
                    if (const std::uintptr_t start = FunctionStart(img, h, kSwitchSpan)) switches.push_back({start, (fromFrame - 8) / 4});
                    break;
                }
            }
    if (switches.empty()) throw std::runtime_error("no switch in the game's code has a case naming '" + text + "'");
    std::optional<SwitchedField> found;
    for (const auto& [function, arg] : switches)
        for (const image::Range& r : img.Code())
            for (std::uintptr_t c = r.begin; c + 5 <= r.end; ++c) {
                std::uint32_t rel = 0;
                if (Byte(img, c) != 0xE8 || !img.U32(c + 1, rel) || c + 5 + static_cast<std::int32_t>(rel) != function) continue;
                // The nearest load `mov r, [reg+disp32]` before the call from which the code decodes onto it as:
                // the load, anything that leaves r alone, the argument pushes (`push r` among them in the
                // argument's place, counted from the call), maybe `mov ecx, r2`, the call.
                for (std::uintptr_t a = c - 6; a + kLoadSpan > c && a >= r.begin; --a) {
                    if (Byte(img, a) != 0x8B) continue;
                    std::vector<insn::Insn> run;
                    for (std::uintptr_t p = a; p < c && img.InCode(p) && img.InCode(p + 15);) {
                        const insn::Insn in = insn::Decode(p);
                        if (in.error || !in.len) break;
                        run.push_back(in);
                        p = in.Next();
                    }
                    if (run.empty() || run.back().Next() != c) continue;
                    const insn::Insn& load = run.front();
                    if (load.op != 0x8B || load.mod != 2 || load.base < 0 || load.base == insn::kEsp || load.index >= 0) continue;
                    std::size_t k = run.size();
                    if (k > 1 && IsMovEcx(run[k - 1])) --k;
                    std::vector<int> pushed;
                    while (k > 1 && run[k - 1].op >= 0x50 && run[k - 1].op <= 0x57) pushed.push_back(static_cast<int>(run[--k].op) - 0x50);
                    if (static_cast<int>(pushed.size()) <= arg || pushed[arg] != load.reg) continue;
                    // Zeroing it (`xor r, r`, on a branch for another player's slot in Resident Evil 6's
                    // caller) hands the switch no other field, so it does not count.
                    bool kept = true;
                    for (std::size_t i = 1; i < k && kept; ++i) kept = !Writes(run[i], load.reg) || Zeroes(run[i]);
                    if (!kept) continue;
                    const std::uint32_t disp = static_cast<std::uint32_t>(load.disp);
                    if (found && found->offset != disp)
                        throw std::runtime_error("two calls hand the switch naming '" + text + "' different fields");
                    found = SwitchedField{disp, function, a};
                    break;
                }
            }
    if (!found) throw std::runtime_error("no call hands the switch naming '" + text + "' a field it loads");
    return *found;
}

std::uintptr_t FunctionStart(const image::Image& img, std::uintptr_t inside, std::uintptr_t span) {
    for (std::uintptr_t s = inside; s + span > inside && img.InCode(s - 1); --s) {
        const std::uint8_t pad = Byte(img, s - 1);
        if (Byte(img, s) != 0x55 || Byte(img, s + 1) != 0x8B || Byte(img, s + 2) != 0xEC || (pad != 0xCC && pad != 0xC3 && pad != 0x90)) continue;
        std::uintptr_t p = s;
        while (p < inside && img.InCode(p + 15)) {
            const insn::Insn in = insn::Decode(p);
            if (in.error || !in.len || in.Ret()) break;
            p = in.Next();
        }
        return p == inside ? s : 0;
    }
    return 0;
}

#endif

Getter Resolve(const image::Image& img, const dti::Registry& reg, const profile::Path& path) {
    const std::size_t dot = path.text.find('.');
    if (dot == std::string::npos) throw std::runtime_error("'" + path.text + "' is not <class>.<field>");
    Getter g;
    g.text = path.text;
    const std::string cls = path.text.substr(0, dot), field = path.text.substr(dot + 1);
    g.cls = reg.Named(cls);
    if (!g.cls) throw std::runtime_error("'" + path.text + "': the game has no class " + cls);
    static const std::string kArchive = "archive(";
    if (field.rfind(kArchive, 0) == 0) {
        if (field.size() <= kArchive.size() + 1 || field.back() != ')')
            throw std::runtime_error("'" + path.text + "' is not <class>.archive(<archive path>)");
#ifdef _WIN64
        throw std::runtime_error("'" + path.text + "': an archive flag is found in 32-bit code only");
#else
        const ArchiveFlag flag = FindArchiveFlag(img, field.substr(kArchive.size(), field.size() - kArchive.size() - 1));
        g.field = props::Field{flag.offset, Type::U8};
        g.bit = flag.bit;
        return g;
#endif
    }
    static const std::string kSwitch = "switch(";
    if (field.rfind(kSwitch, 0) == 0) {
        if (field.size() <= kSwitch.size() + 1 || field.back() != ')') throw std::runtime_error("'" + path.text + "' is not <class>.switch(<text>)");
#ifdef _WIN64
        throw std::runtime_error("'" + path.text + "': a switched field is found in 32-bit code only");
#else
        // Gates often share a path; the search walks all the code, so once per text.
        static std::map<std::string, SwitchedField> found;
        const std::string text = field.substr(kSwitch.size(), field.size() - kSwitch.size() - 1);
        auto it = found.find(text);
        if (it == found.end()) {
            it = found.emplace(text, FindSwitchedField(img, text)).first;
            ::cameraunlock::logging::Line("state: '%s' is the dword at +0x%X of the object loaded at %s, handed to the switch at %s",
                                          path.text.c_str(), it->second.offset, img.Name(it->second.loadAt).c_str(),
                                          img.Name(it->second.function).c_str());
        }
        const SwitchedField& f = it->second;
        g.field = props::Field{f.offset, Type::U32};
        return g;
#endif
    }
    if (path.text.find('.', dot + 1) != std::string::npos) throw std::runtime_error("'" + path.text + "' is not <class>.<field>");
    const auto f = props::Find(img, reg, *g.cls, field);
    if (!f) throw std::runtime_error("'" + path.text + "': " + cls + " registers no field " + field);
    // A type with flags is read as no number.
    switch ((f->code & ~props::kTypeCode) ? Type::Other : f->type) {
        case Type::Class: case Type::ClassRef: case Type::Bool: case Type::U8: case Type::U16: case Type::U32: case Type::U64:
        case Type::S8: case Type::S16: case Type::S32: case Type::S64: case Type::F32: case Type::F64: break;
        default: throw std::runtime_error("'" + path.text + "' is of type 0x" + [&] {
            char b[16];
            std::snprintf(b, sizeof(b), "%X", f->code);
            return std::string(b);
        }() + ", not a number");
    }
    g.field = *f;
    return g;
}

std::optional<double> ReadField(std::uintptr_t object, const props::Field& field) {
    if (!object) return std::nullopt;
    std::uint8_t b[8]{};
    const std::uintptr_t at = object + field.offset;
    switch (field.type) {
        case Type::Bool: case Type::U8: case Type::S8:
            if (!cameraunlock::memory::SafeCopy(b, at, 1)) return std::nullopt;
            return field.type == Type::S8 ? static_cast<double>(static_cast<std::int8_t>(b[0])) : static_cast<double>(b[0]);
        case Type::U16: case Type::S16: {
            if (!cameraunlock::memory::SafeCopy(b, at, 2)) return std::nullopt;
            std::uint16_t v;
            std::memcpy(&v, b, 2);
            return field.type == Type::S16 ? static_cast<double>(static_cast<std::int16_t>(v)) : static_cast<double>(v);
        }
#ifdef _WIN64
        case Type::Class: case Type::ClassRef:
#endif
        case Type::F64: case Type::U64: case Type::S64: {
            if (!cameraunlock::memory::SafeCopy(b, at, 8)) return std::nullopt;
            if (field.type == Type::F64) {
                double d;
                std::memcpy(&d, b, 8);
                return d;
            }
            std::uint64_t v;
            std::memcpy(&v, b, 8);
            return field.type == Type::S64 ? static_cast<double>(static_cast<std::int64_t>(v)) : static_cast<double>(v);
        }
        default: {
            if (!cameraunlock::memory::SafeCopy(b, at, 4)) return std::nullopt;
            std::uint32_t v;
            std::memcpy(&v, b, 4);
            if (field.type == Type::F32) {
                float f;
                std::memcpy(&f, b, 4);
                return f;
            }
            return field.type == Type::S32 ? static_cast<double>(static_cast<std::int32_t>(v)) : static_cast<double>(v);
        }
    }
}

std::optional<double> Read(std::uintptr_t object, const Getter& g) {
    const auto v = ReadField(object, g.field);
    if (!v || !g.bit) return v;
    return (static_cast<std::uint32_t>(*v) & g.bit) ? 1.0 : 0.0;
}

}  // namespace uht::mtf::state
