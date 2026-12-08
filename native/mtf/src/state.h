// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "dti.h"
#include "image.h"
#include "profile.h"
#include "props.h"

// The game's state as a profile names it: a class of the registry and one of
// its fields ("sMain.mPause"). The class's object is the one the image keeps a
// static pointer to (MT Framework's systems, sMain, sCamera and the rest, are
// each held in one), found by the vtables the registry gives the class and
// those under it. A unit (cUnit and the classes under it: the players, the
// HUD's screens such as uIdPause00) has no static pointer: its object is the
// live one on sUnit's move lines (below). The field is the class's own, from
// its createProperty.
namespace uht::mtf::state {

// Where in a unit the next unit on its move line is: the one offset from
// `from` to `to` (byte offsets a pointer apart, `to` excluded) whose chain from
// `first` reaches `last` through objects `isUnit` takes, at most `most` steps
// and never through a unit twice. Nothing when no
// offset does; `ambiguous` and nothing when more than one does.
struct NextOffset {
    std::uint32_t offset = 0;
    bool ambiguous = false;
};
NextOffset FindNextOffset(std::uintptr_t first, std::uintptr_t last, const std::function<bool(std::uintptr_t)>& isUnit, std::uint32_t from,
                          std::uint32_t to, int most);

class Singletons {
public:
    Singletons(const image::Image& img, const dti::Registry& reg)
        : img_(&img), reg_(&reg), unit_(reg.Named("cUnit")), system_(reg.Named("sUnit")), line_(reg.Named("sUnit::MoveLine")) {}

    // The object of `cls`, or of a class under it, the image's static pointer
    // holds now; 0 while it holds none. The pointer is looked for until it is
    // found, at most once every `retryMs`, and kept from then on.
    std::uintptr_t Of(const dti::Class& cls, unsigned retryMs = 1000);

    // Where the static pointer to `cls`'s object is, once found; 0 before
    // (and for a unit, which has none).
    std::uintptr_t SlotOf(const dti::Class& cls) const;

    // `cls` is cUnit or under it.
    bool IsUnit(const dti::Class& cls) const;

    // The live units of `cls` or a class under it on sUnit's move lines, in
    // line order, walked anew each call; at most `most`. Where in sUnit's
    // object the lines are is looked for again at most once every
    // kLinesRetryMs, and each is checked to still be a line when walked.
    std::vector<std::uintptr_t> LiveUnits(const dti::Class& cls, std::size_t most = 64);
    static constexpr unsigned long long kLinesRetryMs = 1000;

private:
    std::uintptr_t Find(const dti::Class& cls) const;
    // The first of LiveUnits, or 0 while none is alive.
    std::uintptr_t LiveUnit(const dti::Class& cls);
    // Every vtable of `cls` and the classes under it.
    const std::set<std::uintptr_t>& VtablesUnder(const dti::Class& cls);
    std::map<std::uintptr_t, std::set<std::uintptr_t>> vtablesUnder_;
    // The offsets in sUnit's object at `linesOf_` that held a move line
    // when last looked, and when that was.
    const std::vector<std::uint32_t>& LineOffsets(std::uintptr_t sys, const std::set<std::uintptr_t>& lines);
    const image::Image* img_;
    const dti::Registry* reg_;
    const dti::Class* unit_;
    const dti::Class* system_;
    const dti::Class* line_;
    std::uintptr_t linesOf_ = 0;
    unsigned long long linesAt_ = 0;
    std::vector<std::uint32_t> lineOffsets_;
    std::map<std::uintptr_t, std::uintptr_t> slots_;
    std::map<std::uintptr_t, unsigned long long> lastLook_;
    // Where a unit keeps the next unit on its move line, learnt from the
    // first line whose chain it walks from first unit to last; 0 before.
    std::atomic<std::uint32_t> unitNext_{0};
    std::atomic<bool> saidAmbiguousNext_{false};
};

// A path resolved against the registry: the class and its field, or (an
// archive path) one bit of a byte in the class's object.
struct Getter {
    std::string text;
    const dti::Class* cls = nullptr;
    props::Field field;
    // Nonzero for an archive path: the bit read, of the byte at field.offset.
    std::uint8_t bit = 0;
};

// The flag the game tests just before it names the archive `path` to load
// it: `test byte ptr [reg + disp32], bit` within kArchiveTestSpan bytes before
// the `push` of the archive's name. Resident Evil 5 marks its Versus
// archive ("Image\Archive\VersusResource") this way in sLoadMan's object, set
// only while the game's type is Versus. Throws when the image does not hold
// the name, no code names it after such a test, or the code names it with
// two different flags.
struct ArchiveFlag {
    std::uint32_t offset = 0;
    std::uint8_t bit = 0;
    std::uintptr_t testAt = 0;
};
inline constexpr std::uintptr_t kArchiveTestSpan = 0x40;
ArchiveFlag FindArchiveFlag(const image::Image& img, const std::string& path);

// The field of an object the game hands a switch whose case names `text`.
// The case pushes the string (`push <text>`, the nearest case at or before
// the push, within kCaseSpan); the switch reads one of its function's
// arguments: `mov r, [ebp+d8]; cmp r, n; ja; jmp [r*4+table]`, within
// kSwitchSpan before the push; the function starts at the nearest
// `push ebp; mov ebp, esp` before that, after padding. Each call of it pushes
// its arguments by register just before (`push r` from the last argument to
// the first, then `mov ecx, r`), and the register for the switch's argument
// is loaded from the object nearest before: `mov r, [reg+disp32]`, within
// kLoadSpan. Resident Evil 6 hands its Steam rich presence the session's
// mode this way, from sBioStorage +0x47C (BH6.exe, read 2026-11-06: 8 for
// "Single player", 9 "Co-Op", 10 to 12 Agent Hunt, 23 to 35 the online
// versus modes). Throws when the image does not hold the text, no switch
// names it, no call hands it a loaded field, or two calls hand it different
// fields.
struct SwitchedField {
    std::uint32_t offset = 0;
    std::uintptr_t function = 0, loadAt = 0;
};
inline constexpr std::uintptr_t kCaseSpan = 0x40, kSwitchSpan = 0x800, kLoadSpan = 0x80;
SwitchedField FindSwitchedField(const image::Image& img, const std::string& text);

// The start of the function the code at `inside` is in: the nearest `push
// ebp; mov ebp, esp` at most `span` bytes before it, right after padding or a
// return (CC, 90 or C3), from which the instructions decode one after another
// onto `inside` with no return among them. 0 when there is none, as for a
// function that does not start with that prologue (the nearest one before
// it is another function's).
std::uintptr_t FunctionStart(const image::Image& img, std::uintptr_t inside, std::uintptr_t span);

// Throws when the class or the field is not in the game, or the field's type
// is not one a number can be read from. `<class>.archive(<archive path>)` is
// the class's flag for that archive (FindArchiveFlag), read as 1 or 0;
// `<class>.switch(<text>)` the dword a switch naming the text reads, at the
// offset it reads it from in the object it is handed (FindSwitchedField),
// read from the class's object: that the object is the class's is the
// profile's word, which the code does not check.
Getter Resolve(const image::Image& img, const dti::Registry& reg, const profile::Path& path);

// The field as a number, from the object at `object`; nothing when it cannot be read.
std::optional<double> ReadField(std::uintptr_t object, const props::Field& field);

// The getter's value from the object at `object`: its field, or its bit as 1 or 0.
std::optional<double> Read(std::uintptr_t object, const Getter& g);

}  // namespace uht::mtf::state
