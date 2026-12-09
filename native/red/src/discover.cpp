// SPDX-License-Identifier: LicenseRef-Headstart AND MIT
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include "hde64.h"

#include <cstring>
#include <optional>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace uht::red::discover {
namespace {

using image::Insn;

// Hashes from RED4ext.SDK's Detail/AddressHashes.hpp (MIT, Copyright (c) 2020 -
// present Octavian Dima), which names them; the address file has no symbol for
// these.
constexpr std::uint32_t kRttiGet = 0x4A610F64;     // CRTTISystem_Get
constexpr std::uint32_t kStackVtbl = 0x349A0EE1;   // CStack_vtbl
constexpr std::uint32_t kGameEngine = 0x97F209D6;  // CGameEngine

// Hashes of the functions cyberpunk-2077-headtracking pinned by address on game
// 2.5 (native/src/builds/gog_offsets.cpp, kGogProfile_20261019), each the
// entry the address file has at that address, which no other entry shares.
constexpr std::uint32_t kPublishParams = 3855685302;      // the one function CameraPublishFn calls to build its params
constexpr std::uint32_t kFire = 420161782;                // the function holding FireNormaliseCall
constexpr std::uint32_t kPhysicalRay = 3254468302;        // PhysicalRayExecute
// Where a property's value lies in an instance, (property, instance) -> pointer.
constexpr std::uint32_t kValuePtr = 1606225716;
// CProperty::Flags::inValueHolder (RED4ext.SDK Scripting/CProperty.hpp).
constexpr unsigned kPropertyInHolderBit = 0x15;

std::uint32_t Need(const addresses::File& file, std::uint32_t hash, const char* what) {
    std::string why;
    if (const auto rva = file.Rva(hash, &why)) return *rva;
    throw std::runtime_error(std::string("no ") + what + " in the address file: " + why);
}

std::uint32_t Need(const addresses::File& file, const char* symbol) {
    std::string why;
    if (const auto rva = file.Rva(symbol, &why)) return *rva;
    throw std::runtime_error("no " + std::string(symbol) + " in the address file: " + why);
}

Part Function(const image::Image& image, const addresses::File& file, std::uint32_t hash, const char* what) {
    Part p;
    std::string why;
    const auto rva = file.Rva(hash, &why);
    if (!rva) {
        p.why = std::string("no ") + what + ": " + why;
        return p;
    }
    // A leaf function has no unwind entry; any other starts one.
    const auto [begin, end] = image.FunctionAt(*rva);
    if (!image.InText(*rva) || (end != 0 && begin != *rva)) {
        p.why = std::string("the address file puts ") + what + " where no function starts";
        return p;
    }
    p.rva = *rva;
    return p;
}

// Whether `in` reads memory at [one of `regs` + disp].
bool Reads(const Insn& in, const std::set<int>& regs, std::int32_t disp) {
    return in.modrm && in.mod != 3 && in.disp == disp && in.index < 0 && regs.count(in.base);
}

// `mov r64, r64` copies the register into another: the copy holds what the
// original did.
void FollowCopy(const Insn& in, std::set<int>& regs) {
    if (!in.modrm || in.mod != 3 || !in.wide) return;
    if (in.op == 0x8B && regs.count(in.rm)) regs.insert(in.reg);
    else if (in.op == 0x89 && regs.count(in.reg)) regs.insert(in.rm);
}

// The NUL-terminated name at `rva`, inside one of the image's sections.
std::string NameAt(const image::Image& image, std::uint32_t rva) {
    for (const image::Section& s : image.Sections()) {
        if (rva < s.rva || rva >= s.rva + s.size) continue;
        const auto* p = reinterpret_cast<const char*>(image.At(rva));
        return std::string(p, strnlen(p, s.rva + s.size - rva));
    }
    throw std::runtime_error("the kind switch names a kind with a string outside the image");
}

// `load` reads [a register + N] into a register that one of the next four
// instructions tests against itself before anything writes it: N, or nothing.
std::optional<std::uint32_t> TestedLoad(const image::Image& image, const Insn& load, const std::set<int>& from) {
    if (load.op != 0x8B || !load.wide || !Reads(load, from, load.disp) || load.disp <= 0 || load.index >= 0) return std::nullopt;
    std::uint32_t at = load.Next();
    for (int i = 0; i < 4; ++i) {
        const Insn in = image::Decode(image, at);
        if (in.error || in.CallRel() || (in.modrm && in.reg == load.reg && (in.op == 0x8B || in.op == 0x8D || in.op == 0x33))) break;
        if (in.op == 0x85 && in.mod == 3 && in.reg == load.reg && in.rm == load.reg) return static_cast<std::uint32_t>(load.disp);
        at = in.Next();
    }
    return std::nullopt;
}

// Where the function at `fn`, handed a stack in rdx, first reads the stack's
// context: a load of [stack + N] tested for null, made in the function itself
// or by the first thing a function it hands the stack to (in rcx) does.
std::optional<std::uint32_t> StackContextIn(const image::Image& image, std::uint32_t fn) {
    std::set<int> stack{2};
    for (const Insn& in : image::FunctionBody(image, fn)) {
        if (const auto n = TestedLoad(image, in, stack)) return n;
        if (in.CallRel() || (in.op == 0xFF && in.modrm && in.reg == 2)) {
            if (in.CallRel() && stack.count(1) && image.InText(in.target)) {
                const Insn first = image::Decode(image, in.target);
                if (!first.error)
                    if (const auto n = TestedLoad(image, first, {1})) return n;
            }
            for (const int volatileReg : {0, 1, 2, 8, 9, 10, 11}) stack.erase(volatileReg);
            continue;
        }
        if (in.modrm && in.mod == 3 && in.wide && (in.op == 0x8B || in.op == 0x89)) {
            const int to = in.op == 0x8B ? in.reg : in.rm, from = in.op == 0x8B ? in.rm : in.reg;
            if (stack.count(from)) stack.insert(to);
            else stack.erase(to);
        } else if (in.modrm && (in.op == 0x8B || in.op == 0x8D || in.op == 0x33)) {
            stack.erase(in.reg);
        }
    }
    return std::nullopt;
}

TypeKinds Kinds(const image::Image& image, const addresses::File& file) {
    const std::uint32_t fn = Need(file, "rtti::IType::GetERTTITypeString");
    if (image.FunctionAt(fn).first != fn) throw std::runtime_error("the address file puts rtti::IType::GetERTTITypeString where no function starts");
    // From the function on to the end of the code, so a jump table placed
    // after the function reads too.
    const image::Section& text = image.Text();
    const kind_switch::KindSwitch k = kind_switch::Read(image.At(fn), text.rva + text.size - fn, fn);
    TypeKinds out;
    out.slot = k.slot;
    const struct {
        const char* name;
        std::uint8_t* into;
    } wanted[] = {{"RT_Fundamental", &out.fundamental},
                  {"RT_Class", &out.cls},
                  {"RT_Enum", &out.enm},
                  {"RT_Handle", &out.handle},
                  {"RT_WeakHandle", &out.weakHandle}};
    for (const auto& w : wanted) {
        int found = 0;
        for (const auto& [kind, name] : k.names)
            if (NameAt(image, name) == w.name) *w.into = kind, ++found;
        if (found != 1)
            throw std::runtime_error(std::string("rtti::IType::GetERTTITypeString names ") + w.name + " for " + std::to_string(found) +
                                     " kinds, where it named one");
    }
    return out;
}

}  // namespace

// Where the function at `fn` normalises a vector inline, the way the game's
// Vector4 normalise does once the compiler has inlined it:
//     movaps d, v; dpps t, v; sqrtss len, t; ucomiss len, 0; je join;
//     ...; divps d, len; join:
// with d the vector itself or a copy of it. The direction is in d at join on
// both paths. Exactly one in the function, nothing else jumps into the bytes a
// hook at join moves, and MinHook's own decoder can move them.
Found::Direction Normalised(const image::Image& image, const Part& fn, const char* what) {
    Found::Direction d;
    if (!fn) {
        d.why = std::string("no ") + what + ": " + fn.why;
        return d;
    }
    std::vector<Insn> body;
    for (const auto& [begin, end] : image.Chunks(fn.rva))
        for (std::uint32_t at = begin; at < end;) {
            const Insn in = image::Decode(image, at);
            if (in.error) {
                d.why = std::string(what) + " has code at +" + std::to_string(at) + " the backend cannot decode";
                return d;
            }
            body.push_back(in);
            at = in.Next();
        }
    const auto reg3 = [](const Insn& in, unsigned op) { return in.op == op && !in.rep && in.mod == 3; };
    std::vector<std::pair<std::uint32_t, int>> found;
    for (std::size_t i = 0; i < body.size(); ++i) {
        const Insn& root = body[i];
        if (root.op != 0x0F51 || root.rep != 0xF3 || root.mod != 3) continue;
        // dpps t, v with t what the square root is taken of
        int v = -1;
        std::size_t dot = i;
        for (std::size_t k = i; k-- > 0 && k + 3 >= i;)
            if (body[k].op == 0x0F3A40 && body[k].opsize && body[k].mod == 3 && body[k].reg == root.rm) {
                v = body[k].rm, dot = k;
                break;
            }
        if (v < 0) continue;
        std::size_t j = i + 1;
        while (j < body.size() && j <= i + 2 && !(reg3(body[j], 0x0F2E) && !body[j].opsize && body[j].reg == root.reg)) ++j;
        if (j + 1 >= body.size() || j > i + 2 || (body[j + 1].op != 0x74 && body[j + 1].op != 0x0F84)) continue;
        const std::uint32_t join = body[j + 1].target;
        for (std::size_t k = j + 2; k < body.size() && k <= j + 10 && body[k].at < join; ++k) {
            const Insn& div = body[k];
            if (!reg3(div, 0x0F5E) || div.opsize || div.rm != root.reg || div.Next() != join) continue;
            bool same = div.reg == v;
            for (std::size_t c = dot; !same && c-- > 0 && c + 6 >= dot;)
                same = reg3(body[c], 0x0F28) && !body[c].opsize && body[c].reg == div.reg && body[c].rm == v;
            if (same) found.emplace_back(join, div.reg);
        }
    }
    if (found.size() != 1) {
        d.why = std::string(what) + " normalises " + std::to_string(found.size()) + " directions inline, where it normalised one";
        return d;
    }
    const auto [join, xmm] = found.front();
    std::uint32_t moved = join;
    while (moved < join + 5) {
        hde64s hs{};
        const unsigned len = hde64_disasm(image.At(moved), &hs);
        if ((hs.flags & F_ERROR) || len == 0) {
            d.why = std::string(what) + " has code after its normalise that a hook cannot move";
            return d;
        }
        moved += len;
    }
    for (const Insn& in : body)
        if (((in.op >= 0x70 && in.op <= 0x7F) || (in.op >= 0x0F80 && in.op <= 0x0F8F) || in.op == 0xEB || in.op == 0xE9) && in.target > join &&
            in.target < moved) {
            d.why = std::string(what) + " jumps into the code after its normalise, where the hook goes";
            return d;
        }
    d.rva = join;
    d.xmm = xmm;
    return d;
}

// The property value pointer, (property in rcx, instance in rdx): it reads the
// property's flags (+0x28) and tests the value-holder bit, sends a value-holder
// property to the instance's script values (+0x38), and adds the property's
// offset (+0x20). Read by what the instructions do, since the compiler is free
// to test the bit with bt, with shr and test, or with a mask.
void CheckValuePtr(const image::Image& image, std::uint32_t rva) {
    const std::vector<Insn> body = image::FunctionBody(image, rva);
    if (body.empty()) throw std::runtime_error("the address file puts the property value pointer where no function starts");
    std::set<int> property{1}, instance{2};
    bool flags = false, bit = false, holder = false, offset = false;
    const std::uint64_t mask = 1ull << kPropertyInHolderBit;
    for (const Insn& in : body) {
        FollowCopy(in, property);
        FollowCopy(in, instance);
        flags |= Reads(in, property, 0x28);
        // test byte [property + 2Ah], 20h reads the flags and tests the bit at once
        if (in.op == 0xF6 && in.reg == 0 && Reads(in, property, 0x28 + kPropertyInHolderBit / 8) &&
            in.imm == (1u << (kPropertyInHolderBit % 8)))
            flags = bit = true;
        bit |= (in.op == 0x0FBA && in.reg == 4 && in.imm == kPropertyInHolderBit) ||
               (in.op == 0xC1 && in.mod == 3 && in.reg == 5 && in.imm == kPropertyInHolderBit) ||
               (((in.op == 0xF7 && in.reg == 0) || in.op == 0xA9 || (in.op == 0x81 && in.reg == 4) || in.op == 0x25) && in.imm == mask);
        holder |= in.wide && Reads(in, instance, 0x38);
        offset |= !in.wide && (in.op == 0x8B || in.op == 0x03) && Reads(in, property, 0x20);
    }
    const char* missing = !flags    ? "reads no property's flags"
                          : !bit    ? "tests no value-holder bit"
                          : !holder ? "reads no instance's script values"
                          : !offset ? "adds no property's offset"
                                    : nullptr;
    if (missing) throw std::runtime_error(std::string("the property value pointer the address file names ") + missing);
}

// What frees a reference count block once its last weak reference is gone.
// The game drops a weak reference inline, everywhere it holds one:
//     lock xadd [block + 4], eax(-1); cmp eax, 1; jne past; ... call free
// so the function those calls share is the free. The address file has no
// name for it, and from the build linked at 6B0DCF48 none for an out-of-line
// release either.
std::uint32_t RefCountFree(const image::Image& image) {
    const image::Section& text = image.Text();
    const std::uint8_t* code = image.At(text.rva);
    std::unordered_map<std::uint32_t, unsigned> votes;
    unsigned sites = 0;
    for (std::uint32_t i = 0; i + 8 < text.size; ++i) {
        if (code[i] != 0xF0) continue;
        const Insn xadd = image::Decode(image, text.rva + i);
        if (xadd.error || !xadd.lock || xadd.op != 0x0FC1 || xadd.mod == 3 || xadd.ripRelative || xadd.disp != 4 || xadd.wide) continue;
        const Insn cmp = image::Decode(image, xadd.Next());
        if (cmp.error || cmp.op != 0x83 || cmp.mod != 3 || cmp.reg != 7 || cmp.rm != xadd.reg || cmp.imm != 1) continue;
        const Insn jne = image::Decode(image, cmp.Next());
        if (jne.error || (jne.op != 0x75 && jne.op != 0x0F85)) continue;
        ++sites;
        std::uint32_t at = jne.Next();
        for (int n = 0; n < 4; ++n) {
            const Insn in = image::Decode(image, at);
            if (in.error) break;
            if (in.CallRel()) {
                ++votes[in.target];
                break;
            }
            at = in.Next();
        }
    }
    std::uint32_t best = 0;
    unsigned top = 0, second = 0;
    for (const auto& [target, n] : votes) {
        if (n > top) second = top, top = n, best = target;
        else if (n > second) second = n;
    }
    if (top < 100 || top < 10 * second)
        throw std::runtime_error("the game's " + std::to_string(sites) + " weak reference releases do not share one free: the most call " +
                                 std::to_string(top) + " times, the next " + std::to_string(second));
    if (!image.InText(best) || image.FunctionAt(best).first != best)
        throw std::runtime_error("the weak reference releases call a free that is no function");
    return best;
}

// CBaseStack's context: the native and the script call both read it first,
// as [stack + N] when that is set.
std::uint32_t StackContext(const image::Image& image, std::uint32_t native, std::uint32_t scripted) {
    const auto a = StackContextIn(image, native), b = StackContextIn(image, scripted);
    if (!a || !b) throw std::runtime_error(std::string("the ") + (a ? "script" : "native") + " call reads no stack's context");
    if (*a != *b)
        throw std::runtime_error("the native call reads a stack's context at +" + std::to_string(*a) + " and the script call at +" +
                                 std::to_string(*b));
    return *a;
}

// Where the camera publish returns to from its params builder: the one direct
// call to the builder that hands it the caller's own this (rcx at its entry, or
// a register it was copied to) in rcx. The builder is also a virtual method
// that other code calls on cameras, so the head pose goes on for this call
// alone.
std::uint32_t PublishReturn(const image::Image& image, std::uint32_t params) {
    std::set<std::uint32_t> callers, sites;
    for (const std::uint32_t site : image::CallsTo(image, params)) {
        const std::uint32_t fn = image.FunctionStart(site);
        if (!fn) continue;
        // The registers this is copied to anywhere in the function before the
        // call: the chunks are not in the order they run, so every other chunk
        // counts whole and the call's own up to the call.
        const std::uint32_t chunk = image.FunctionAt(site).first;
        std::set<int> self{1};
        for (const auto& [begin, end] : image.Chunks(fn))
            for (std::uint32_t at = begin; at < end && (begin != chunk || at < site);) {
                const Insn in = image::Decode(image, at);
                if (in.error) break;
                FollowCopy(in, self);
                at = in.Next();
            }
        // A real call is an instruction of its chunk, not bytes inside one,
        // and the last write to rcx before it copies this.
        bool thisInRcx = chunk == fn;
        std::uint32_t at = chunk;
        while (at < site) {
            const Insn in = image::Decode(image, at);
            if (in.error) break;
            if (in.modrm && in.mod == 3 && in.wide && in.op == 0x8B && in.reg == 1) thisInRcx = self.count(in.rm) > 0;
            else if (in.modrm && in.reg == 1 && in.op != 0x89 && in.op != 0x88 && in.op != 0x85 && in.op != 0x3B && in.op != 0x39)
                thisInRcx = false;
            at = in.Next();
        }
        if (at == site && thisInRcx) callers.insert(fn), sites.insert(site);
    }
    if (callers.size() != 1)
        throw std::runtime_error(std::to_string(callers.size()) + " functions call the camera publish's params builder with their own this, where one did");
    if (sites.size() != 1)
        throw std::runtime_error("the camera publish calls its params builder " + std::to_string(sites.size()) + " times, where it did once");
    return *sites.begin() + 5;
}

Found Discover(const image::Image& image, const addresses::File& file) {
    Found f;
    f.getRtti = Need(file, kRttiGet, "CRTTISystem::Get");
    f.stackVtbl = Need(file, kStackVtbl, "CStack vtable");
    f.gameEngine = Need(file, kGameEngine, "CGameEngine global");
    f.executeScripted = Need(file, "rtti::Function::InternalCall");
    f.executeNative = Need(file, "rtti::Function::CallNative");
    f.findProperty = Need(file, "rtti::ClassType::FindProperty");
    f.valuePtr = Need(file, kValuePtr, "property value pointer");
    CheckValuePtr(image, f.valuePtr);
    f.freeRefCount = RefCountFree(image);
    f.tick = Need(file, "red::GameAppRunningState::OnTick");
    f.kinds = Kinds(image, file);
    f.stackContext = StackContext(image, f.executeNative, f.executeScripted);

    f.publishParams = Need(file, kPublishParams, "camera publish's params builder");
    f.publishReturn = PublishReturn(image, f.publishParams);
    // The builder hands its own pose to the pose builder as `lea r8, [this + N]`,
    // with this kept in whichever register it was copied to.
    std::vector<std::uint32_t> leas, builders;
    const std::vector<Insn> params = image::FunctionBody(image, f.publishParams);
    std::set<int> self{1};
    for (std::size_t i = 0; i < params.size(); ++i) {
        const Insn& in = params[i];
        FollowCopy(in, self);
        if (!in.Lea() || in.reg != 8 || in.index >= 0 || !self.count(in.base) || in.disp <= 0) continue;
        leas.push_back(static_cast<std::uint32_t>(in.disp));
        for (std::size_t j = i + 1; j < params.size() && j <= i + 4; ++j)
            if (params[j].CallRel()) {
                builders.push_back(params[j].target);
                break;
            }
    }
    if (leas.size() != 1)
        throw std::runtime_error("the camera publish's params builder hands " + std::to_string(leas.size()) +
                                 " poses of its own to the pose builder, where it handed one");
    f.poseOffset = leas.front();
    if (builders.size() != 1) throw std::runtime_error("the camera publish's params builder makes no call right after handing its pose");
    // The pose builder keeps the pose (r8) in a register of its own and first
    // loads from it with movups the quaternion, which follows the three
    // fixed-point dwords (later loads from it are other members of the params).
    int pose = -1;
    std::optional<std::uint32_t> quat;
    for (const Insn& in : image::FunctionBody(image, builders.front())) {
        if (pose < 0) {
            if (in.op == 0x8B && in.modrm && in.mod == 3 && in.rm == 8) pose = in.reg;
            else if (in.op == 0x89 && in.modrm && in.mod == 3 && in.reg == 8) pose = in.rm;
            continue;
        }
        if (in.op == 0x0F10 && !in.rep && !in.opsize && in.modrm && in.mod != 3 && !in.ripRelative && in.rm == pose) {
            quat = static_cast<std::uint32_t>(in.disp);
            break;
        }
        if (in.modrm && (((in.op == 0x8B || in.op == 0x8D) && in.reg == pose) || (in.op == 0x89 && in.mod == 3 && in.rm == pose)))
            throw std::runtime_error("the pose builder writes over the register it keeps the camera's pose in before loading its quaternion");
    }
    if (!quat) throw std::runtime_error("the pose builder loads no quaternion out of the camera's pose");
    if (*quat < 0xC || *quat >= 0x20)
        throw std::runtime_error("the pose builder loads its first quaternion " + std::to_string(*quat) +
                                 " bytes into the camera's pose, not just past its 12-byte position");
    f.poseQuat = *quat;

    f.fireDirection = Normalised(image, Function(image, file, kFire, "weapon fire routine"), "the weapon fire routine");
    f.hitscanDirection = Normalised(image, Function(image, file, kPhysicalRay, "physical ray execute"), "the physical ray's execute");
    return f;
}

}  // namespace uht::red::discover
