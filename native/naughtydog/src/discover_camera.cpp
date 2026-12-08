// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "code_match.h"
#include "discover_steps.h"

namespace uht::nd::found {
namespace {

// mov r, [base + disp], 64-bit or 32-bit.
bool IsLoad(const Insn& i, bool wide) {
    return i.opcode == 0x8B && i.rex_w == wide && i.HasMemory() && i.base != Insn::kRip && i.base != Insn::kNone &&
           i.index == Insn::kNone;
}

constexpr char kIsAnimated[] = "bool __cdecl CameraManager::IsAnimated(void) const";

struct LockArguments {
    std::uint32_t file = 0, line = 0, function = 0;
};

// What the engine's lock tracking is handed at a lock or unlock `call`: a file name in rdx, a line in r8d and
// a function name in r9.
std::optional<LockArguments> LockArgs(const std::vector<Insn>& code, std::size_t call) {
    const auto file = RipArg(code, call, kRdx);
    const auto function = RipArg(code, call, kR9);
    const auto line = SetterOf(code, call, kR8);
    if (!file || !function || !line || code[*line].has_modrm || !code[*line].has_imm) return std::nullopt;
    return LockArguments{*file, static_cast<std::uint32_t>(code[*line].imm), *function};
}

// CameraManager::GetPtr takes nothing: it opens by asking for engine component (0, 0) with the getter
// PostRenderCameraFinalized uses, which says the function the string found is the getter itself.
void CheckGetManager(const Image& image, const CameraStack& c, const Clock& clock) {
    const std::vector<Insn> code = image.DecodeRange(c.getManager, c.getManager + 0x20);
    std::size_t k = 0;
    while (k < code.size() && !IsCall(code[k])) ++k;
    const auto zeroed = [&](int r) {
        for (std::size_t j = 0; j < k; ++j)
            if (IsZeroing(code[j], r)) return true;
        return false;
    };
    if (k == code.size() || code[k].target != clock.getComponent || !zeroed(kRcx) || !zeroed(kRdx))
        throw std::runtime_error("CameraManager::GetPtr (+" + Hex(c.getManager) + ") does not open by asking for engine component (0, 0)");
}

}  // namespace

// CameraManager::IsAnimated: it takes the manager's lock, walks to the top camera's type, tests it against
// CameraControlAnimated's name hash with isA and gives the lock back.
void FindCameraStack(const Image& image, Found& f) {
    const std::uint32_t isAnimated = OnlyFunctionNaming(image, kIsAnimated);
    const auto part = image.PartOf(isAnimated);
    if (!part) throw std::runtime_error("CameraManager::IsAnimated has no entry in the exception directory");
    const std::vector<Insn> code = image.DecodeRange(part->first, part->second);
    const auto fail = [&](const char* what) {
        return std::runtime_error("CameraManager::IsAnimated (+" + Hex(isAnimated) + ") does not " + what);
    };
    CameraStack c;

    // The manager is copied out of rcx into a register kept across the lock's call, and rcx is not set
    // before the lock's address is taken from it.
    std::size_t k = 0;
    while (k < code.size() && !IsCall(code[k])) ++k;
    if (k == code.size()) throw fail("take a lock");
    const std::size_t lockCall = k;
    const auto lockArg = SetterOf(code, lockCall, kRcx);
    const auto lockHeld = lockArg ? CopiedFrom(code[*lockArg], kRcx) : std::nullopt;
    if (!lockHeld || !IsNonVolatile(*lockHeld)) throw fail("hand its lock over from a register kept across the call");
    std::size_t rcxKept = *lockArg;
    for (std::size_t j = 0; j < *lockArg; ++j)
        if (MayWrite(code[j], kRcx)) {
            rcxKept = j;
            break;
        }
    std::optional<int> self;
    for (std::size_t j = 0; j < rcxKept; ++j) {
        const auto to = MovDestination(code[j]);
        if (to && CopiedFrom(code[j], *to) == kRcx && IsNonVolatile(*to)) self = *to;
    }
    if (!self) throw fail("keep the manager in a register across its lock");
    const auto lockLea = SetterOf(code, *lockArg, *lockHeld);
    if (!lockLea || *lockLea >= rcxKept || !IsLea(code[*lockLea], *lockHeld) || !code[*lockLea].IsMem(kRcx) || code[*lockLea].disp <= 0)
        throw fail("take its lock from within the manager");
    // The lock is handed this function's own name, the string IsAnimated was found by.
    const auto args = LockArgs(code, lockCall);
    if (!args || !image.Has(args->function, std::strlen(kIsAnimated) + 1) ||
        std::memcmp(image.Base() + args->function, kIsAnimated, std::strlen(kIsAnimated) + 1) != 0)
        throw fail("hand its lock a file, a line and its own name");
    c.lock = code[lockCall].target;
    c.lockAt = static_cast<std::uint32_t>(code[*lockLea].disp);
    c.lockFile = args->file;
    c.lockFunction = args->function;
    c.lockLine = args->line;

    const auto next = [&](auto&& pred, const char* what) -> const Insn& {
        for (++k; k < code.size() && !IsCall(code[k]); ++k)
            if (pred(code[k])) return code[k];
        throw fail(what);
    };
    const Insn& stack = next([&](const Insn& i) { return IsLoad(i, true) && i.base == *self; }, "load its camera stack");
    const Insn& first = next([&](const Insn& i) { return IsLoad(i, true) && i.base == stack.reg; }, "load the stack's first node");
    const Insn& handle = next([&](const Insn& i) { return IsLoad(i, true) && i.base == first.reg; }, "load the top camera's handle");
    const Insn& id = next([&](const Insn& i) { return IsLoad(i, false) && i.base == first.reg; }, "load the top camera's handle id");
    const Insn& process = next([&](const Insn& i) { return IsLoad(i, true) && i.base == handle.reg; }, "load the top camera's process");
    const Insn& check = next(
        [&](const Insn& i) { return i.opcode == 0x39 && !i.rex_w && i.HasMemory() && i.base == process.reg && i.reg == id.reg; },
        "compare the process's id with the handle's");
    next([&](const Insn& i) { return i.opcode == 0x0F && i.map == 1 && i.opcode2 == 0x44 && i.rex_w && i.mod == 3 && i.reg == kRcx && i.rm == process.reg; },
         "keep the process in rcx when the ids match");
    const std::uint64_t animated = NameHash("CameraControlAnimated");
    next([&](const Insn& i) {
        return i.rex_w && !i.rex_b && i.opcode == 0xBA && i.has_imm && static_cast<std::uint64_t>(i.imm) == animated;
    }, "put CameraControlAnimated's name hash in rdx");
    const Insn& type = next([](const Insn& i) { return IsLoad(i, true) && i.reg == kRcx && i.base == kRcx; }, "load the camera's type");
    if (k + 1 >= code.size() || !IsCall(code[k + 1])) throw fail("call isA on the camera's type");
    c.isA = code[k + 1].target;
    k += 1;
    while (++k < code.size() && !IsCall(code[k])) {}
    if (k == code.size()) throw fail("give its lock back");
    const auto unlockArg = SetterOf(code, k, kRcx);
    if (!unlockArg || CopiedFrom(code[*unlockArg], kRcx) != lockHeld || code[k].target == c.lock) throw fail("give the same lock back");
    const auto unlockArgs = LockArgs(code, k);
    if (!unlockArgs || unlockArgs->file != c.lockFile || unlockArgs->line != c.lockLine || unlockArgs->function != c.lockFunction)
        throw fail("give its lock back with the file, line and function it took it with");
    c.unlock = code[k].target;

    c.stack = static_cast<std::uint32_t>(stack.disp);
    c.first = static_cast<std::uint32_t>(first.disp);
    c.handle = static_cast<std::uint32_t>(handle.disp);
    c.handleId = static_cast<std::uint32_t>(id.disp);
    c.process = static_cast<std::uint32_t>(process.disp);
    c.processId = static_cast<std::uint32_t>(check.disp);
    c.type = static_cast<std::uint32_t>(type.disp);
    c.getManager = OnlyFunctionNaming(image, "CameraManager::GetPtr");
    CheckGetManager(image, c, f.clock);
    f.cameras = c;
}

// PostRenderCameraFinalized opens with `xor edx, edx; lea ecx, [rdx + index]; call getComponent` and reads the
// component's time step: `vmovss xmm0, [rax + delta]; vucomiss xmm0, ...`.
void FindClock(const Image& image, Found& f) {
    const std::uint32_t job = OnlyFunctionNaming(image, "void __cdecl PostRenderCameraFinalized(unsigned __int64)");
    const std::vector<Insn> code = image.DecodeRange(job, job + 0x80);
    std::vector<Clock> found;
    for (std::size_t k = 2; k < code.size(); ++k) {
        if (!IsCall(code[k])) continue;
        const Insn& zero = code[k - 2];
        const Insn& lea = code[k - 1];
        if (!IsZeroing(zero, kRdx)) continue;
        if (!(lea.opcode == 0x8D && lea.reg == kRcx && lea.IsMem(kRdx))) continue;
        for (std::size_t j = k + 1; j + 1 < code.size() && j <= k + 3; ++j) {
            if (!(code[j].vex && code[j].map == 1 && code[j].opcode2 == 0x10 && code[j].IsMem(kRax))) continue;
            if (!(code[j + 1].vex && code[j + 1].map == 1 && code[j + 1].opcode2 == 0x2E)) break;
            Clock c;
            c.cameraFinalized = job;
            c.getComponent = code[k].target;
            c.index = static_cast<std::uint32_t>(lea.disp);
            c.delta = static_cast<std::uint32_t>(code[j].disp);
            found.push_back(c);
            break;
        }
    }
    if (found.size() != 1)
        throw std::runtime_error("PostRenderCameraFinalized (+" + Hex(job) + ") reads a component's time step " + std::to_string(found.size()) +
                                 " times in its opening; once was expected");
    f.clock = found.front();
}

}  // namespace uht::nd::found
