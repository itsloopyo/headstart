// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ue_engine.h"

#if defined(_WIN64)
#include "hde/hde64.h"
#endif

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <set>
#include <stdexcept>
#include <vector>

namespace uht::ue {
namespace {

constexpr std::size_t kVtableSlot = 8;
// The vtable byte offsets a call of GetPlayerViewPoint is looked for at.
constexpr std::uint32_t kLowestViewSlot = 0x80, kHighestViewSlot = 0x2000;

bool MayBeViewSlot(std::uint32_t disp) {
    return disp % kVtableSlot == 0 && disp >= kLowestViewSlot && disp <= kHighestViewSlot;
}

int ModRmReg(std::uint8_t modrm) { return (modrm >> 3) & 7; }

// The start of the function `fn` is in, or `fn` itself where the unwind table
// has no entry for it.
std::uintptr_t StartOf(const cameraunlock::memory::CodeMap& code, std::uintptr_t fn) {
    const std::uintptr_t root = code.RootOf(fn);
    return root ? root : fn;
}

bool InAny(const std::vector<cameraunlock::memory::Range>& ranges, std::uintptr_t at) {
    for (const cameraunlock::memory::Range& r : ranges)
        if (r.Contains(at)) return true;
    return false;
}

std::vector<std::uint8_t> Bytes(const cameraunlock::memory::Memory& mem, cameraunlock::memory::Range r) {
    std::vector<std::uint8_t> out(r.end - r.begin);
    if (out.empty() || !mem.Read(r.begin, out.data(), out.size())) out.clear();
    return out;
}

std::uint32_t U32(const std::vector<std::uint8_t>& b, std::size_t at) {
    std::uint32_t v = 0;
    std::memcpy(&v, b.data() + at, 4);
    return v;
}

// The address a RIP-relative disp32 at b[at] names, `begin` being b[0]'s
// address. The displacement is relative to the end of the instruction, which
// for the loads, stores and compares read here is the end of the displacement
// itself.
std::uintptr_t RipTarget(const std::vector<std::uint8_t>& b, std::size_t at, std::uintptr_t begin) {
    std::int32_t d = 0;
    std::memcpy(&d, b.data() + at, 4);
    return begin + at + 4 + static_cast<std::intptr_t>(d);
}

// A memory operand [reg + disp] after an opcode byte at `op`: the ModRM byte,
// an optional SIB, then an 8- or 32-bit displacement. Returns the displacement
// and where the operand ends, or false for any other addressing form.
bool RegDisp(const std::vector<std::uint8_t>& b, std::size_t op, std::uint32_t& disp, std::size_t& end) {
    if (op + 2 >= b.size()) return false;
    const std::uint8_t modrm = b[op + 1];
    const int mod = modrm >> 6, rm = modrm & 7;
    std::size_t at = op + 2 + (rm == 4 ? 1 : 0);
    if (mod == 2 && at + 4 <= b.size()) {
        disp = U32(b, at);
        end = at + 4;
        return true;
    }
    if (mod == 1 && at + 1 <= b.size()) {
        disp = b[at];
        end = at + 1;
        return true;
    }
    return false;
}

std::vector<std::uint8_t> FunctionBytes(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t fn) {
    std::vector<std::uint8_t> all;
    for (const cameraunlock::memory::Range& part : code.Parts(StartOf(code, fn))) {
        const auto bytes = Bytes(mem, part);
        all.insert(all.end(), bytes.begin(), bytes.end());
    }
    return all;
}

template <class Fn>
void ForEachInstanceOf(const cu::Reflection& refl, std::uintptr_t cls, Fn&& fn) {
    refl.Objs().ForEach([&](std::uintptr_t obj) {
        if (refl.IsA(refl.Objs().Class(obj), cls)) fn(obj);
        return false;
    });
}

// The address a `lea r64, [rip + disp32]` at b[i] loads (REX.W(+R) 8D, ModRM
// mod=00 rm=101), or 0 when there is none there. `begin` is b[0]'s address.
std::uintptr_t LeaTarget(const std::vector<std::uint8_t>& b, std::size_t i, std::uintptr_t begin) {
    if (i + 7 > b.size() || (b[i] != 0x48 && b[i] != 0x4C) || b[i + 1] != 0x8D || (b[i + 2] & 0xC7) != 0x05) return 0;
    return RipTarget(b, i + 3, begin);
}

// Every RIP-relative LEA that loads `text` (as UTF-16, the way UE stores
// TEXT() literals).
std::vector<std::uintptr_t> LoadsOfWide(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const char* text) {
    std::vector<std::uint8_t> needle;
    for (const char* c = text; *c; ++c) {
        needle.push_back(static_cast<std::uint8_t>(*c));
        needle.push_back(0);
    }
    std::set<std::uintptr_t> strings;
    for (const cameraunlock::memory::Range& r : module.readonly) {
        const auto bytes = Bytes(mem, r);
        for (auto it = bytes.begin(); (it = std::search(it, bytes.end(), needle.begin(), needle.end())) != bytes.end(); ++it)
            strings.insert(r.begin + (it - bytes.begin()));
    }
    std::vector<std::uintptr_t> loads;
    if (strings.empty()) return loads;
    for (const cameraunlock::memory::Range& r : module.code) {
        const auto b = Bytes(mem, r);
        for (std::size_t i = 0; i + 7 <= b.size(); ++i)
            if (const std::uintptr_t target = LeaTarget(b, i, r.begin); target && strings.count(target))
                loads.push_back(r.begin + i);
    }
    return loads;
}

// Every function that loads `text` with a RIP-relative LEA.
std::set<std::uintptr_t> FunctionsLoadingWide(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                              const char* text) {
    std::set<std::uintptr_t> functions;
    for (const std::uintptr_t at : LoadsOfWide(mem, module, text))
        if (const std::uintptr_t root = code.RootOf(at)) functions.insert(root);
    return functions;
}

// The globals a function stores a float to: movss [rip + disp32], xmm.
std::set<std::uintptr_t> FloatStores(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t fn) {
    std::set<std::uintptr_t> out;
    for (const cameraunlock::memory::Range& part : code.Parts(fn)) {
        const auto b = Bytes(mem, part);
        for (std::size_t i = 0; i + 8 <= b.size(); ++i) {
            if (b[i] != 0xF3) continue;
            const std::size_t op = (b[i + 1] & 0xF0) == 0x40 ? i + 2 : i + 1;
            if (op + 6 >= b.size() || b[op] != 0x0F || b[op + 1] != 0x11 || (b[op + 2] & 0xC7) != 0x05) continue;
            out.insert(RipTarget(b, op + 3, part.begin));
        }
    }
    return out;
}

// APlayerController::GetPlayerViewPoint formats these two diagnostics when the
// view it produced is not a number; no other function does.
std::uintptr_t ViewPointByDiagnostics(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                      std::string& why) {
    const auto loc = FunctionsLoadingWide(mem, code, module, "APlayerController::GetPlayerViewPoint: out_Location");
    const auto rot = FunctionsLoadingWide(mem, code, module, "APlayerController::GetPlayerViewPoint: out_Rotation");
    std::vector<std::uintptr_t> both;
    for (std::uintptr_t f : loc)
        if (rot.count(f)) both.push_back(f);
    if (both.size() != 1) {
        why = "the GetPlayerViewPoint diagnostics are loaded by " + std::to_string(both.size()) +
              " functions together (" + std::to_string(loc.size()) + " and " + std::to_string(rot.size()) + " apart)";
        return 0;
    }
    return both[0];
}

// The slot most view calls go through. ULocalPlayer::GetViewPoint makes one
// each; a tie names nothing.
std::size_t ViewPointByViewCalls(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const std::vector<ViewCall>& calls,
                                 std::uintptr_t playerVt, std::string& why) {
    std::map<std::uint32_t, int> votes;
    for (const ViewCall& c : calls)
        if (module.InCode(mem.Ptr(playerVt + c.slot))) ++votes[c.slot];
    std::uint32_t best = 0;
    int bestVotes = 0, tied = 0;
    for (const auto& [slot, n] : votes) {
        if (n > bestVotes) best = slot, bestVotes = n, tied = 0;
        else if (n == bestVotes) ++tied;
    }
    if (!bestVotes) why += "; no function hands a LocalPlayer's PlayerController a view's Location and Rotation";
    else if (tied) why += "; functions hand PlayerController a view through " + std::to_string(tied + 1) + " virtual slots equally";
    return bestVotes && !tied ? best : 0;
}

// The slot the native thunk of the reflected GetPlayerViewPoint calls through.
// Virtual calls and tail jumps through a register: FF /2 and FF /4 with a
// displacement. The thunk's last one is the call to the virtual itself.
std::size_t ViewPointByThunk(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module, std::uintptr_t thunk,
                             std::uintptr_t controllerVt, std::uintptr_t playerVt, std::string& why) {
    const auto bytes = FunctionBytes(mem, code, thunk);
    std::size_t overridden = 0, any = 0;
    for (std::size_t i = 0; i + 2 < bytes.size(); ++i) {
        const int reg = ModRmReg(bytes[i + 1]);
        std::uint32_t disp = 0;
        std::size_t end = 0;
        if (bytes[i] != 0xFF || (reg != 2 && reg != 4) || !RegDisp(bytes, i, disp, end)) continue;
        if (!MayBeViewSlot(disp)) continue;
        if (!module.InCode(mem.Ptr(playerVt + disp))) continue;
        any = disp;
        // APlayerController overrides AController::GetPlayerViewPoint.
        if (mem.Ptr(playerVt + disp) != mem.Ptr(controllerVt + disp)) overridden = disp;
    }
    const std::size_t slot = overridden ? overridden : any;
    if (!slot) why = "GetPlayerViewPoint's thunk makes no virtual call into the PlayerController vtable";
    return slot;
}

}  // namespace

std::vector<std::uintptr_t> VtableEntries(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t vt,
                                          std::size_t max) {
    std::vector<std::uintptr_t> out;
    if (!module.InModule(vt)) return out;
    for (std::size_t i = 0; i < max; ++i) {
        const std::uintptr_t fn = mem.Ptr(vt + i * kVtableSlot);
        if (!module.InCode(fn)) break;
        out.push_back(fn);
    }
    return out;
}

std::size_t FindGetPlayerViewPointSlot(const cu::Reflection& refl, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                       const std::vector<ViewCall>& viewCalls, std::string& why, bool& notLoaded) {
    const cu::Objects& o = refl.Objs();
    const cameraunlock::memory::Memory& mem = *o.mem;
    const std::vector<std::string> paths = {"/Script/Engine.Default__Controller",
                                            "/Script/Engine.Default__PlayerController",
                                            "/Script/Engine.Controller:GetPlayerViewPoint"};
    const auto found = o.FindPaths(paths);
    if (!found[0] || !found[1]) {
        why = "the Controller or PlayerController class default is not in the object array";
        notLoaded = true;
        return 0;
    }
    const std::uintptr_t controllerVt = mem.Ptr(found[0]);
    const std::uintptr_t playerVt = mem.Ptr(found[1]);

    // Most builds do not reflect GetPlayerViewPoint. Then the function is found
    // by its diagnostics and the slot is where the PlayerController vtable holds
    // it; builds older than the diagnostics are read off the render call.
    if (!found[2]) {
        const std::uintptr_t fn = ViewPointByDiagnostics(mem, code, module, why);
        if (!fn)
            return ViewPointByViewCalls(mem, module, viewCalls, playerVt, why);
        const auto entries = VtableEntries(mem, module, playerVt);
        for (std::size_t i = 0; i < entries.size(); ++i)
            if (entries[i] == fn || code.RootOf(entries[i]) == fn) return i * kVtableSlot;
        why = "APlayerController::GetPlayerViewPoint (found by its diagnostics) is not in the PlayerController vtable";
        return 0;
    }
    const std::uintptr_t thunk = refl.NativeFunc(found[2]);
    if (!module.InCode(thunk)) {
        why = "GetPlayerViewPoint's native thunk does not point into code";
        return 0;
    }
    return ViewPointByThunk(mem, code, module, thunk, controllerVt, playerVt, why);
}

std::unordered_set<std::uintptr_t> GetPlayerViewPointTargets(const cu::Reflection& refl, const cameraunlock::memory::ModuleMap& module,
                                                             std::size_t slot) {
    std::unordered_set<std::uintptr_t> out;
    const cameraunlock::memory::Memory& mem = *refl.Objs().mem;
    const std::uintptr_t pc = refl.Objs().FindPath("/Script/Engine.PlayerController");
    if (!pc) return out;
    ForEachInstanceOf(refl, pc, [&](std::uintptr_t obj) {
        const std::uintptr_t fn = mem.Ptr(mem.Ptr(obj) + slot);
        if (module.InCode(fn)) out.insert(fn);
    });
    return out;
}

std::unordered_set<std::uintptr_t> GetPlayerViewPointDefaults(const cu::Reflection& refl, const cameraunlock::memory::ModuleMap& module,
                                                              std::uintptr_t playerController, std::size_t slot) {
    std::unordered_set<std::uintptr_t> out;
    const cu::Objects& o = refl.Objs();
    const cameraunlock::memory::Memory& mem = *o.mem;
    o.ForEach([&](std::uintptr_t obj) {
        if (!o.IsClassDefault(obj)) return false;
        if (!refl.IsA(o.Class(obj), playerController)) return false;
        const std::uintptr_t fn = mem.Ptr(mem.Ptr(obj) + slot);
        if (module.InCode(fn)) out.insert(fn);
        return false;
    });
    return out;
}

std::unordered_set<std::uintptr_t> GetPlayerViewPointEntries(const cu::Reflection& refl, std::uintptr_t playerController,
                                                             std::size_t slot, std::uintptr_t target) {
    std::unordered_set<std::uintptr_t> out;
    const cameraunlock::memory::Memory& mem = *refl.Objs().mem;
    ForEachInstanceOf(refl, playerController, [&](std::uintptr_t obj) {
        const std::uintptr_t entry = mem.Ptr(obj) + slot;
        if (mem.Ptr(entry) == target) out.insert(entry);
    });
    return out;
}

std::unordered_set<std::uintptr_t> ObjectVtableEntries(const cu::Reflection& refl, const cameraunlock::memory::ModuleMap& module,
                                                       std::uintptr_t target) {
    std::unordered_set<std::uintptr_t> out;
    const cu::Objects& o = refl.Objs();
    const cameraunlock::memory::Memory& mem = *o.mem;
    const std::uintptr_t object = o.FindPath("/Script/CoreUObject.Default__Object");
    if (!object) throw std::runtime_error("UObject's class default object is not loaded");
    const std::vector<std::uintptr_t> own = VtableEntries(mem, module, mem.Ptr(object));
    const auto at = std::find(own.begin(), own.end(), target);
    if (at == own.end()) throw std::runtime_error("UObject's own vtable does not hold the function to detour");
    const std::size_t slot = static_cast<std::size_t>(at - own.begin()) * kVtableSlot;
    // Every object's vtable derives from UObject's, so each is at least that long.
    std::unordered_set<std::uintptr_t> vtables;
    o.ForEach([&](std::uintptr_t obj) {
        const std::uintptr_t vt = mem.Ptr(obj);
        if (module.InModule(vt)) vtables.insert(vt);
        return false;
    });
    for (const std::uintptr_t vt : vtables)
        if (mem.Ptr(vt + slot) == target) out.insert(vt + slot);
    return out;
}

std::vector<std::uintptr_t> LiveInstancesOf(const cu::Reflection& refl, std::uintptr_t cls) {
    std::vector<std::uintptr_t> out;
    ForEachInstanceOf(refl, cls, [&](std::uintptr_t obj) {
        if (!refl.Objs().IsClassDefault(obj)) out.push_back(obj);
    });
    return out;
}

std::optional<BaseVirtual> FindBaseVirtual(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                           const std::vector<std::uintptr_t>& objects, std::uintptr_t function, std::size_t span) {
    // A second base's vtable pointer follows the first base's fields: UObject's
    // are 0x28 bytes in UE4 and UE5.
    constexpr std::size_t kBaseSpan = 0x100;
    std::optional<BaseVirtual> found;
    for (const std::uintptr_t obj : objects) {
        for (std::size_t offset = 8; offset < kBaseSpan && !found; offset += 8) {
            const std::vector<std::uintptr_t> fns = VtableEntries(mem, module, mem.Ptr(obj + offset));
            for (std::size_t i = 0; i < std::min(fns.size(), span / kVtableSlot); ++i) {
                if (StartOf(code, fns[i]) != function) continue;
                found = BaseVirtual{fns[i], offset, i * kVtableSlot, {}};
                break;
            }
        }
    }
    if (!found) return found;
    for (const std::uintptr_t obj : objects) {
        const std::uintptr_t entry = mem.Ptr(obj + found->offset) + found->slot;
        if (module.InModule(entry) && mem.Ptr(entry) == found->target) found->entries.insert(entry);
    }
    return found;
}

std::optional<BaseVirtual> OverrideOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module,
                                      const std::vector<std::uintptr_t>& objects, const BaseVirtual& base) {
    BaseVirtual found{0, base.offset, base.slot, {}};
    for (const std::uintptr_t obj : objects) {
        const std::uintptr_t entry = mem.Ptr(obj + base.offset) + base.slot;
        const std::uintptr_t function = module.InModule(entry) ? mem.Ptr(entry) : 0;
        if (!module.InCode(function)) continue;
        if (!found.target) found.target = function;
        if (function == found.target) found.entries.insert(entry);
    }
    return found.target ? std::optional(std::move(found)) : std::nullopt;
}

std::unordered_set<std::uintptr_t> LocalPlayerFunctions(const cu::Reflection& refl, const cameraunlock::memory::CodeMap& code,
                                                        const cameraunlock::memory::ModuleMap& module) {
    const std::uintptr_t lp = refl.Objs().FindPath("/Script/Engine.LocalPlayer");
    if (!lp) return {};
    return ClassFunctions(refl, code, module, lp);
}

std::unordered_set<std::uintptr_t> ClassFunctions(const cu::Reflection& refl, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                                  std::uintptr_t lp, bool ownOnly) {
    std::unordered_set<std::uintptr_t> out;
    const cameraunlock::memory::Memory& mem = *refl.Objs().mem;
    const std::uintptr_t super = ownOnly ? refl.Super(lp) : 0;
    // With no RTTI nothing marks where a vtable ends, and the one laid out next
    // is often an Actor's (AActor::CalcCamera passes a view's Location and
    // Rotation to GetActorEyesViewPoint, which would outvote the render call).
    // Any live object's vtable start bounds the one before it.
    std::set<std::uintptr_t> vtables, starts, superVtables;
    refl.Objs().ForEach([&](std::uintptr_t obj) {
        const std::uintptr_t vt = mem.Ptr(obj);
        if (module.InModule(vt)) starts.insert(vt);
        const std::uintptr_t cls = refl.Objs().Class(obj);
        if (refl.IsA(cls, lp)) vtables.insert(vt);
        else if (super && cls == super) superVtables.insert(vt);
        return false;
    });
    const auto functions = [&](std::uintptr_t vt, std::unordered_set<std::uintptr_t>& into) {
        const auto next = starts.upper_bound(vt);
        const std::size_t max = next == starts.end() ? kMaxVtable : std::min(kMaxVtable, (*next - vt) / kVtableSlot);
        for (std::uintptr_t fn : VtableEntries(mem, module, vt, max)) into.insert(StartOf(code, fn));
    };
    // With no super's vtable to tell them apart, the inherited functions would
    // pass for the class's own: none are given.
    if (ownOnly && superVtables.empty()) return {};
    for (std::uintptr_t vt : vtables) functions(vt, out);
    // What the class inherits without overriding runs for every object of the
    // super (UObject::ProcessEvent, CallFunction), so it does not say the
    // class is the caller.
    std::unordered_set<std::uintptr_t> inherited;
    for (std::uintptr_t vt : superVtables) functions(vt, inherited);
    for (std::uintptr_t fn : inherited) out.erase(fn);
    return out;
}

namespace {

// mov rax, rdx, in either encoding: the struct comes back through the
// pointer the caller passed.
constexpr std::array<std::array<std::uint8_t, 3>, 2> kReturnsOut{{{0x48, 0x8B, 0xC2}, {0x48, 0x89, 0xD0}}};
constexpr std::size_t kMaxGetter = 64;

template <class Pattern>
bool Holds(const std::vector<std::uint8_t>& b, const Pattern& pattern) {
    return std::search(b.begin(), b.end(), pattern.begin(), pattern.end()) != b.end();
}

// The bytes of the vtable function `fn` where it is a whole function no
// longer than a getter; none for any other.
std::vector<std::uint8_t> GetterBytes(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t fn) {
    const std::uintptr_t root = code.RootOf(fn);
    if (root && root != fn) return {};
    const cameraunlock::memory::Range part = code.PartAt(fn);
    if (part.end > part.begin) {
        if (part.end - part.begin > kMaxGetter) return {};
        return Bytes(mem, part);
    }
#if defined(_WIN64)
    // A leaf function has no unwind entry: its instructions up to its
    // first ret, decoded so a C3 inside an operand is not taken for it.
    // One that ends any other way (a tail jump) is not a getter.
    std::array<std::uint8_t, kMaxGetter + 16> raw{};
    if (!mem.Read(fn, raw.data(), kMaxGetter)) return {};
    std::size_t at = 0;
    bool ended = false;
    while (at < kMaxGetter && !ended) {
        hde64s h{};
        const unsigned len = hde64_disasm(raw.data() + at, &h);
        if (!len || (h.flags & F_ERROR)) break;
        ended = h.opcode == 0xC3;
        at += len;
    }
    if (!ended || at > kMaxGetter) return {};
    return std::vector<std::uint8_t>(raw.begin(), raw.begin() + static_cast<std::ptrdiff_t>(at));
#else
    // 32-bit builds have no x64 decoder, and no x64 vtable to read.
    return {};
#endif
}

}  // namespace

std::uintptr_t FindStructGetter(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module, std::uintptr_t vtable,
                                const std::vector<std::int32_t>& offsets, std::string& why) {
    std::set<std::uintptr_t> found;
    const auto entries = VtableEntries(mem, module, vtable);
    if (entries.empty()) {
        why = "the class default object's vtable holds no code";
        return 0;
    }
    for (std::uintptr_t fn : entries) {
        const std::vector<std::uint8_t> b = GetterBytes(mem, code, fn);
        bool returnsOut = false;
        for (const auto& pattern : kReturnsOut) returnsOut = returnsOut || Holds(b, pattern);
        if (!returnsOut) continue;
        bool all = true;
        for (std::int32_t off : offsets) {
            std::array<std::uint8_t, 4> le{};
            std::memcpy(le.data(), &off, 4);
            all = all && Holds(b, le);
        }
        if (all) found.insert(fn);
    }
    if (found.size() == 1) return *found.begin();
    why = found.empty() ? "no function of " + std::to_string(entries.size()) +
                              " in the vtable reads every named field and hands it back through its out pointer"
                        : std::to_string(found.size()) + " functions in the vtable read every named field and hand it "
                                                         "back; which one the HUD asks is not known";
    return 0;
}

namespace {

// How far ahead of a virtual call its arguments' loads are looked for.
constexpr std::size_t kViewCallWindow = 40;

// Whether the bytes ahead of the call at b[i] load a view call's arguments:
// the PlayerController at `pc` into RCX, and the address of the Rotation at
// `rot` into R8.
bool LoadsViewArguments(const std::vector<std::uint8_t>& b, std::size_t i, std::uint32_t pc, std::uint8_t rot) {
    bool lea = false, load = false;
    for (std::size_t j = i > kViewCallWindow ? i - kViewCallWindow : 0; j + 4 <= i; ++j) {
        const std::uint8_t modrm = b[j + 2];
        const int mod = modrm >> 6;
        // lea r8, [reg + Rotation]: REX.WR(B) 8D, ModRM mod=01 reg=000, no SIB.
        if ((b[j] == 0x4C || b[j] == 0x4D) && b[j + 1] == 0x8D && (modrm & 0xF8) == 0x40 && (modrm & 7) != 4 &&
            b[j + 3] == rot)
            lea = true;
        // mov rcx, [reg + PlayerController]: REX.W(B) 8B, ModRM reg=001, no SIB.
        if ((b[j] == 0x48 || b[j] == 0x49) && b[j + 1] == 0x8B && ModRmReg(modrm) == 1 && (modrm & 7) != 4 &&
            ((mod == 1 && pc < 0x80 && b[j + 3] == pc) || (mod == 2 && j + 7 <= i && U32(b, j + 3) == pc)))
            load = true;
    }
    return lea && load;
}

}  // namespace

std::vector<ViewCall> FindViewCalls(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                    std::int32_t playerController, std::int32_t rotation) {
    std::vector<ViewCall> out;
    constexpr std::size_t kChunk = 0x100000;
    const auto pc = static_cast<std::uint32_t>(playerController);
    const auto rot = static_cast<std::uint8_t>(rotation);
    for (const cameraunlock::memory::Range& r : module.code) {
        for (std::uintptr_t at = r.begin; at < r.end; at += kChunk) {
            const std::uintptr_t from = at - std::min<std::uintptr_t>(kViewCallWindow, at - r.begin);
            const auto b = Bytes(mem, {from, std::min<std::uintptr_t>(r.end, at + kChunk + 8)});
            const std::size_t stop = std::min(b.size(), static_cast<std::size_t>(at - from) + kChunk);
            for (std::size_t i = static_cast<std::size_t>(at - from); i < stop; ++i) {
                std::uint32_t disp = 0;
                std::size_t end = 0;
                if (b[i] != 0xFF || !RegDisp(b, i, disp, end) || ModRmReg(b[i + 1]) != 2) continue;
                if (!MayBeViewSlot(disp)) continue;
                if (!LoadsViewArguments(b, i, pc, rot)) continue;
                if (const std::uintptr_t fn = code.RootOf(from + i)) out.push_back({fn, disp});
            }
        }
    }
    return out;
}

std::optional<ViewInfoLayout> FindViewInfoLayout(const cu::Reflection& refl) {
    const std::uintptr_t info = refl.Objs().FindPath("/Script/Engine.MinimalViewInfo");
    if (!info) return std::nullopt;
    const auto location = refl.Find(info, "Location");
    const auto rotation = refl.Find(info, "Rotation");
    const auto fov = refl.Find(info, "FOV");
    if (!location || !rotation || !fov) return std::nullopt;
    return ViewInfoLayout{location->offset, rotation->offset, fov->offset};
}

namespace {

// The writable float global stored by the handler bound nearest ahead of the
// load of a console command's name at `name`; 0 when no short function that
// stores one float global is bound there, or what it stores is not writable.
std::uintptr_t FloatBoundBefore(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module, std::uintptr_t name) {
    constexpr std::size_t kBefore = 0x100, kMaxHandler = 0x400;
    cameraunlock::memory::Range window{name, name};
    for (const cameraunlock::memory::Range& r : module.code)
        if (r.Contains(name)) window.begin = name - r.begin < kBefore ? r.begin : name - kBefore;
    const auto b = Bytes(mem, window);
    for (std::size_t i = b.size(); i-- > 0;) {
        const std::uintptr_t handler = LeaTarget(b, i, window.begin);
        if (!handler || !module.InCode(handler) || code.RootOf(handler) != handler) continue;
        const cameraunlock::memory::Range body = code.PartAt(handler);
        if (body.end - body.begin > kMaxHandler) continue;
        const auto stores = FloatStores(mem, code, handler);
        if (stores.size() != 1) continue;
        const std::uintptr_t stored = *stores.begin();
        return InAny(module.writable, stored) ? stored : 0;
    }
    return 0;
}

}  // namespace

std::uintptr_t FindNearClippingPlane(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module, std::string& why) {
    // r.SetNearClipPlane is registered with its handler bound into a delegate
    // just ahead of the command's name. The handler stores one float global,
    // GNearClippingPlane; the registering code may also bind other commands.
    const auto names = LoadsOfWide(mem, module, "r.SetNearClipPlane");
    if (names.empty()) {
        why = "no code loads the name r.SetNearClipPlane";
        return 0;
    }
    std::set<std::uintptr_t> found;
    for (const std::uintptr_t name : names)
        if (const std::uintptr_t plane = FloatBoundBefore(mem, code, module, name)) found.insert(plane);
    if (found.size() != 1) {
        why = found.empty() ? "no function bound next to r.SetNearClipPlane stores a float global"
                            : std::to_string(found.size()) + " different globals are stored next to r.SetNearClipPlane";
        return 0;
    }
    return *found.begin();
}

#if defined(_WIN64)
namespace {

// Registers 0-15 by number: rcx is 1; rbx, rbp, rsi, rdi and r12-r15
// survive a call.
constexpr std::uint32_t kRcx = 1u << 1;
constexpr std::uint32_t kCalleeSaved = (1u << 3) | (1u << 5) | (1u << 6) | (1u << 7) | (0xFu << 12);

// Instructions whose ModRM reg is written: loads, lea, the arithmetic forms
// into a register, movsxd, and the two-byte movzx/movsx/imul/cmov and
// cvttss2si/cvtss2si.
bool WritesModRmReg(const hde64s& h) {
    static constexpr std::uint8_t kIntoReg[] = {0x02, 0x03, 0x0A, 0x0B, 0x12, 0x13, 0x1A, 0x1B, 0x22, 0x23,
                                                0x2A, 0x2B, 0x32, 0x33, 0x63, 0x69, 0x6B, 0x8A, 0x8B, 0x8D};
    if (h.opcode == 0x0F)
        return h.opcode2 == 0xAF || h.opcode2 == 0xB6 || h.opcode2 == 0xB7 || h.opcode2 == 0xBE || h.opcode2 == 0xBF ||
               h.opcode2 == 0x2C || h.opcode2 == 0x2D || (h.opcode2 >= 0x40 && h.opcode2 <= 0x4F);
    return std::find(std::begin(kIntoReg), std::end(kIntoReg), h.opcode) != std::end(kIntoReg);
}

// Instructions whose ModRM r/m is written when it is a register; of the
// two-byte ones, movd/movq r, xmm and setcc.
bool WritesModRmRegister(const hde64s& h) {
    static constexpr std::uint8_t kIntoRm[] = {0x00, 0x01, 0x08, 0x09, 0x10, 0x11, 0x18, 0x19, 0x20, 0x21,
                                               0x28, 0x29, 0x30, 0x31, 0x80, 0x81, 0x83, 0x88, 0x8F, 0xC0,
                                               0xC1, 0xC6, 0xC7, 0xD0, 0xD1, 0xD2, 0xD3, 0xF6, 0xF7, 0xFE};
    if (h.opcode == 0x0F) return h.opcode2 == 0x7E || (h.opcode2 >= 0x90 && h.opcode2 <= 0x9F);
    return std::find(std::begin(kIntoRm), std::end(kIntoRm), h.opcode) != std::end(kIntoRm);
}

}  // namespace
#endif

std::set<std::uintptr_t> ThisCalls(const std::vector<std::uint8_t>& bytes, std::uintptr_t begin) {
    std::set<std::uintptr_t> out;
#if defined(_WIN64)
    std::uint32_t held = kRcx;
    const std::size_t n = bytes.size();
    std::vector<std::uint8_t> padded(bytes);
    padded.resize(n + 16, 0xCC);  // the decoder reads up to 15 bytes past an instruction's start
    for (std::size_t at = 0; at < n;) {
        hde64s h{};
        const unsigned len = hde64_disasm(padded.data() + at, &h);
        if (!len || (h.flags & F_ERROR) || at + len > n) break;
        const unsigned reg = h.modrm_reg | (h.rex_r << 3), rm = h.modrm_rm | (h.rex_b << 3);
        const bool regDirect = (h.flags & F_MODRM) && h.modrm_mod == 3;
        const auto clear = [&](unsigned r) { held &= ~(1u << r); };
        if (h.opcode == 0xE8 || h.opcode == 0xE9) {
            const std::uintptr_t to = begin + at + len + static_cast<std::intptr_t>(static_cast<std::int32_t>(h.imm.imm32));
            const bool inside = to >= begin && to < begin + n;
            if ((held & kRcx) && (h.opcode == 0xE8 || !inside)) out.insert(to);
            if (h.opcode == 0xE8) held &= kCalleeSaved;
            // A jump leaves the registers as they are: a thunk's argument reads
            // branch round each other (FFrame Code or not) and join again, with
            // the object kept in the same register on both sides.
        } else if (h.opcode == 0x87 && regDirect) {
            clear(reg), clear(rm);
        } else if (h.opcode >= 0x91 && h.opcode <= 0x97) {
            clear(0), clear((h.opcode & 7) | (h.rex_b << 3));
        } else if (h.opcode == 0xFF && (h.modrm_reg == 2 || h.modrm_reg == 3)) {
            held &= kCalleeSaved;
        } else if (h.opcode == 0xFF && regDirect && h.modrm_reg <= 1) {
            clear(rm);  // inc, dec
        } else if ((h.opcode == 0x8B || h.opcode == 0x89) && regDirect) {
            const unsigned dst = h.opcode == 0x8B ? reg : rm, src = h.opcode == 0x8B ? rm : reg;
            // Only a whole 64-bit copy carries a pointer.
            if (h.rex_w && (held & (1u << src))) held |= 1u << dst;
            else clear(dst);
        } else if (h.opcode >= 0xB8 && h.opcode <= 0xBF) {
            clear((h.opcode & 7) | (h.rex_b << 3));
        } else if (h.opcode >= 0x58 && h.opcode <= 0x5F) {
            clear((h.opcode & 7) | (h.rex_b << 3));
        } else if (h.flags & F_MODRM) {
            if (WritesModRmReg(h)) clear(reg);
            if (regDirect && WritesModRmRegister(h)) clear(rm);
        }
        at += len;
    }
#else
    (void)bytes;
    (void)begin;
#endif
    return out;
}

std::set<std::uintptr_t> ThisCallsOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                     std::uintptr_t thunk) {
    std::set<std::uintptr_t> found;
    if (!module.InCode(thunk)) return found;
    const cameraunlock::memory::Range first = code.PartAt(StartOf(code, thunk));
    if (first.end <= first.begin) return found;
    for (std::uintptr_t t : ThisCalls(Bytes(mem, first), first.begin))
        if (module.InCode(t) && code.RootOf(t) == t) found.insert(t);
    return found;
}

std::uintptr_t ArrayInner(const cameraunlock::unreal::Reflection& refl, cameraunlock::unreal::Field array) {
    for (int look = 0; look < 2; ++look, array.addr += sizeof(std::uintptr_t))
        if (const std::uintptr_t inner = refl.PropertyStruct(array); inner && refl.FieldType(inner).ends_with("Property")) return inner;
    return 0;
}

std::set<std::uintptr_t> DirectCalls(const std::vector<std::uint8_t>& bytes, std::uintptr_t begin) {
    std::set<std::uintptr_t> out;
#if defined(_WIN64)
    const std::size_t n = bytes.size();
    std::vector<std::uint8_t> padded(bytes);
    padded.resize(n + 16, 0xCC);  // the decoder reads up to 15 bytes past an instruction's start
    for (std::size_t at = 0; at < n;) {
        hde64s h{};
        const unsigned len = hde64_disasm(padded.data() + at, &h);
        if (!len || (h.flags & F_ERROR) || at + len > n) break;
        at += len;
        if (h.opcode == 0xE8 || h.opcode == 0xE9)
            out.insert(begin + at + static_cast<std::intptr_t>(static_cast<std::int32_t>(h.imm.imm32)));
    }
#else
    (void)bytes;
    (void)begin;
#endif
    return out;
}

std::set<std::uintptr_t> GettersOf(const std::vector<std::uint8_t>& bytes, std::uintptr_t begin, std::uint8_t offset) {
    std::set<std::uintptr_t> out;
#if defined(_WIN64)
    const std::size_t n = bytes.size();
    std::vector<std::uint8_t> padded(bytes);
    padded.resize(n + 16, 0xCC);  // the decoder reads up to 15 bytes past an instruction's start
    std::uintptr_t getter = 0;
    bool asObject = false;  // what it answered is the next call's object
    // Newer compilers read the function out of the table first and call the register (Subnautica 2, UE 5.7). `answer`
    // is whether rax still holds what the getter answered, `object` whether rcx does; `table` and `slot` are the
    // registers that hold its vtable and the function at `offset` of that, or -1.
    bool answer = false, object = false;
    int table = -1, slot = -1;
    for (std::size_t at = 0; at < n;) {
        hde64s h{};
        const unsigned len = hde64_disasm(padded.data() + at, &h);
        if (!len || (h.flags & F_ERROR) || at + len > n) break;
        const std::uint8_t* const i = padded.data() + at;
        at += len;
        if (h.opcode == 0xE8) {
            getter = begin + at + static_cast<std::intptr_t>(static_cast<std::int32_t>(h.imm.imm32));
            asObject = object = false;
            answer = true;
            table = slot = -1;
            continue;
        }
        const int reg = h.modrm_reg | h.rex_r << 3, rm = h.modrm_rm | h.rex_b << 3;
        if (h.opcode == 0xFF && h.modrm_reg == 2) {
            const bool throughRegister = object && h.modrm_mod == 3 && rm == slot;
            if (getter && ((asObject && h.modrm_mod == 1 && h.disp.disp8 == offset) || throughRegister)) out.insert(getter);
            getter = 0;
            answer = object = false;
            table = slot = -1;
            continue;
        }
        const bool intoObject = len == 3 && ((i[0] == 0x48 && i[1] == 0x8B && i[2] == 0xC8) || (i[0] == 0x48 && i[1] == 0x89 && i[2] == 0xC1));
        if (intoObject) asObject = true;  // mov rcx, rax
        const bool loads = h.opcode == 0x8B && h.rex_w;
        const bool intoTable = loads && answer && h.modrm_mod == 0 && rm == 0;
        const bool intoSlot = loads && h.modrm_mod == 1 && h.modrm_rm != 4 && rm == table && h.disp.disp8 == offset;
        const bool wasAnswer = answer;
        const auto written = [&](int r) {
            if (r == 0) answer = false;
            if (r == 1) object = false;
            if (r == table) table = -1;
            if (r == slot) slot = -1;
        };
        if ((h.flags & F_MODRM) && WritesModRmReg(h)) written(reg);
        if ((h.flags & F_MODRM) && h.modrm_mod == 3 && WritesModRmRegister(h)) written(rm);
        if ((h.opcode & 0xF8) == 0xB8 || (h.opcode & 0xF8) == 0x58) written((h.opcode & 7) | h.rex_b << 3);  // mov reg, imm; pop reg
        if (intoObject) object = wasAnswer;
        if (intoTable) table = reg;
        if (intoSlot) slot = reg;
    }
#else
    (void)bytes;
    (void)begin;
    (void)offset;
#endif
    return out;
}

std::uintptr_t FirstGlobal(const std::vector<std::uint8_t>& bytes, std::uintptr_t begin) {
#if defined(_WIN64)
    const std::size_t n = bytes.size();
    std::vector<std::uint8_t> padded(bytes);
    padded.resize(n + 16, 0xCC);
    for (std::size_t at = 0; at < n;) {
        hde64s h{};
        const unsigned len = hde64_disasm(padded.data() + at, &h);
        if (!len || (h.flags & F_ERROR) || at + len > n) break;
        at += len;
        if (h.opcode == 0x8B && h.rex_w && h.modrm_mod == 0 && h.modrm_rm == 5)
            return begin + at + static_cast<std::intptr_t>(static_cast<std::int32_t>(h.disp.disp32));
        const bool branches = h.opcode == 0xE8 || h.opcode == 0xE9 || h.opcode == 0xEB || h.opcode == 0xC3 || h.opcode == 0xFF ||
                              (h.opcode >= 0x70 && h.opcode < 0x80) || (h.opcode == 0x0F && h.opcode2 >= 0x80 && h.opcode2 < 0x90);
        if (branches) break;
    }
#else
    (void)bytes;
    (void)begin;
#endif
    return 0;
}

std::set<std::uintptr_t> CallsOnGlobals(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code,
                                        const cameraunlock::memory::ModuleMap& module, std::uintptr_t function, std::uint8_t offset) {
    std::set<std::uintptr_t> found;
    if (!module.InCode(function)) return found;
    for (const cameraunlock::memory::Range& part : code.Parts(StartOf(code, function)))
        for (const std::uintptr_t getter : GettersOf(Bytes(mem, part), part.begin, offset)) {
            if (!module.InCode(getter) || code.RootOf(getter) != getter) continue;
            const cameraunlock::memory::Range body = code.PartAt(getter);
            const std::uintptr_t global = FirstGlobal(Bytes(mem, body), body.begin);
            const std::uintptr_t object = global ? mem.Ptr(global) : 0;
            const std::uintptr_t vtable = object ? mem.Ptr(object) : 0;
            const std::uintptr_t target = vtable && module.InModule(vtable) ? mem.Ptr(vtable + offset) : 0;
            if (target && module.InCode(target)) found.insert(target);
        }
    return found;
}

std::set<std::uintptr_t> DirectCallsOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code,
                                       const cameraunlock::memory::ModuleMap& module, std::uintptr_t function) {
    std::set<std::uintptr_t> found;
    if (!module.InCode(function)) return found;
    const std::uintptr_t start = StartOf(code, function);
    for (const cameraunlock::memory::Range& part : code.Parts(start))
        for (const std::uintptr_t to : DirectCalls(Bytes(mem, part), part.begin))
            if (to != start && module.InCode(to) && code.RootOf(to) == to) found.insert(to);
    return found;
}

std::set<std::size_t> FieldsDeleted(const std::vector<std::uint8_t>& b) {
    // test rcx,rcx; je; mov rax,[rcx]; mov edx,1; call [rax], after mov rcx,[register+disp32]
    constexpr std::array<std::uint8_t, 4> kTest{0x48, 0x85, 0xC9, 0x74};
    constexpr std::array<std::uint8_t, 10> kDelete{0x48, 0x8B, 0x01, 0xBA, 1, 0, 0, 0, 0xFF, 0x10};
    constexpr std::size_t kLoad = 7, kJump = kTest.size() + 1, kWhole = kLoad + kJump + kDelete.size();
    std::set<std::size_t> found;
    for (std::size_t i = 0; i + kWhole <= b.size(); ++i) {
        const bool load = (b[i] == 0x48 || b[i] == 0x49) && b[i + 1] == 0x8B && (b[i + 2] & 0xF8) == 0x88 && (b[i + 2] & 7) != 4;
        if (load && std::equal(kTest.begin(), kTest.end(), b.begin() + i + kLoad) &&
            std::equal(kDelete.begin(), kDelete.end(), b.begin() + i + kLoad + kJump))
            found.insert(U32(b, i + 3));
    }
    return found;
}

std::set<std::size_t> UpscalersOfFrame(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code,
                                       const cameraunlock::memory::ModuleMap& module, std::uintptr_t draw) {
    std::set<std::size_t> found;
    for (const std::uintptr_t function : DirectCallsOf(mem, code, module, draw)) {
        const std::set<std::size_t> fields = FieldsDeleted(FunctionBytes(mem, code, function));
        if (fields.size() < 3 || fields.size() > 4 || *fields.rbegin() - *fields.begin() != (fields.size() - 1) * sizeof(std::uintptr_t)) continue;
        if (!found.empty() && found != fields) return {};
        found = fields;
    }
    return found;
}

std::uintptr_t FindThisCall(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module, std::uintptr_t thunk,
                            const std::set<std::uintptr_t>& helpers, std::string& why) {
    if (!module.InCode(thunk) || code.PartAt(StartOf(code, thunk)).end == 0) {
        why = "the native thunk is not a function in the game's code";
        return 0;
    }
    std::set<std::uintptr_t> found;
    for (std::uintptr_t t : ThisCallsOf(mem, code, module, thunk))
        if (!helpers.count(t)) found.insert(t);
    if (found.size() == 1) return *found.begin();
    why = found.empty() ? "the native thunk calls no function of the game's on its own object but the helpers the "
                          "other natives call too (its function inlined into it, or the object kept on the stack)"
                        : "the native thunk calls " + std::to_string(found.size()) +
                              " functions of the game's on its own object, not one";
    return 0;
}

}  // namespace uht::ue
