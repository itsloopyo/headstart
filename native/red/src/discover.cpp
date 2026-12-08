// SPDX-License-Identifier: LicenseRef-Headstart AND MIT
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <algorithm>
#include <cstring>
#include <optional>
#include <set>
#include <stdexcept>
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
constexpr std::uint32_t kPublish = 2524451014;            // CameraPublishFn
constexpr std::uint32_t kPublishParams = 3855685302;      // the one function CameraPublishFn calls to build its params
constexpr std::uint32_t kNormalize = 396823836;           // NormaliseFn
constexpr std::uint32_t kFire = 420161782;                // the function holding FireNormaliseCall
constexpr std::uint32_t kPhysicalRay = 3254468302;        // PhysicalRayExecute
// Where a property's value lies in an instance, (property, instance) -> pointer.
constexpr std::uint32_t kValuePtr = 1606225716;
// Drops a weak reference held as {instance, count block}, freeing the block at
// the last (RED4ext.SDK Detail/AddressHashes.hpp Handle_DecWeakRef).
constexpr std::uint32_t kDecWeakRef = 0x333B1404;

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

// The one direct call to `callee` in the function at `fn`.
Part OnlyCallTo(const image::Image& image, const Part& fn, const Part& callee, const char* what) {
    Part p;
    if (!fn || !callee) {
        p.why = std::string("no ") + what + ": " + (fn ? callee.why : fn.why);
        return p;
    }
    std::vector<std::uint32_t> sites;
    for (const Insn& in : image::FunctionBody(image, fn.rva))
        if (in.CallRel() && in.target == callee.rva) sites.push_back(in.at);
    if (sites.size() != 1) {
        p.why = std::string("no ") + what + ": the function makes " + std::to_string(sites.size()) +
                " calls to the normalise, where it had one";
        return p;
    }
    p.rva = sites.front();
    return p;
}

// Throws `error` unless every piece of code in `shape` lies in the first
// `span` bytes of the function at `rva`.
void CheckShape(const image::Image& image, std::uint32_t rva, std::size_t span, const std::vector<std::vector<std::uint8_t>>& shape,
                const char* error) {
    const std::uint8_t* body = image.At(rva);
    for (const auto& piece : shape)
        if (std::search(body, body + span, piece.begin(), piece.end()) == body + span) throw std::runtime_error(error);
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

// CBaseStack's context: the native and the script call both ask the stack for
// it through one function, which answers [stack + N] when that is set
// (mov rax, [rcx + N]; ...; test rax, rax).
std::uint32_t StackContext(const image::Image& image, std::uint32_t native, std::uint32_t scripted) {
    const auto callees = [&](std::uint32_t fn) {
        std::set<std::uint32_t> out;
        for (const Insn& in : image::FunctionBody(image, fn))
            if (in.CallRel()) out.insert(in.target);
        return out;
    };
    const std::set<std::uint32_t> a = callees(native), b = callees(scripted);
    std::set<std::uint32_t> found;
    for (const std::uint32_t t : a) {
        if (!b.count(t) || !image.InText(t)) continue;
        const Insn load = image::Decode(image, t);
        if (load.error || load.op != 0x8B || !load.modrm || load.mod != 1 || load.reg != 0 || load.rm != 1 || load.disp <= 0) continue;
        bool tested = false;
        std::uint32_t at = load.Next();
        for (int i = 0; i < 2 && !tested; ++i) {
            const Insn in = image::Decode(image, at);
            if (in.error) break;
            tested = in.op == 0x85 && in.mod == 3 && in.reg == 0 && in.rm == 0;
            at = in.Next();
        }
        if (tested) found.insert(static_cast<std::uint32_t>(load.disp));
    }
    if (found.size() != 1)
        throw std::runtime_error("the native and the script call share " + std::to_string(found.size()) +
                                 " getters of a stack's context, where they shared one");
    return *found.begin();
}

TypeKinds Kinds(const image::Image& image, const addresses::File& file) {
    const std::uint32_t fn = Need(file, "rtti::IType::GetERTTITypeString");
    const auto [begin, end] = image.FunctionAt(fn);
    if (begin != fn) throw std::runtime_error("the address file puts rtti::IType::GetERTTITypeString where no function starts");
    const kind_switch::KindSwitch k = kind_switch::Read(image.At(fn), end - begin, fn);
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

Found Discover(const image::Image& image, const addresses::File& file) {
    Found f;
    f.getRtti = Need(file, kRttiGet, "CRTTISystem::Get");
    f.stackVtbl = Need(file, kStackVtbl, "CStack vtable");
    f.gameEngine = Need(file, kGameEngine, "CGameEngine global");
    f.executeScripted = Need(file, "rtti::Function::InternalCall");
    f.executeNative = Need(file, "rtti::Function::CallNative");
    f.findProperty = Need(file, "rtti::ClassType::FindProperty");
    f.valuePtr = Need(file, kValuePtr, "property value pointer");
    // It reads the property's flags, sends a value-holder property to the
    // instance's script values (+0x38), and adds the property's offset.
    CheckShape(image, f.valuePtr, 0x80,
               {{0x8B, 0x41, 0x28}, {0x48, 0x0F, 0xBA, 0xE0, 0x15}, {0x8B, 0x45, 0x20}, {0x48, 0x83, 0x7A, 0x38, 0x00}},
               "the property value pointer the address file names no longer reads a property's value holder");
    f.decWeakRef = Need(file, kDecWeakRef, "weak reference release");
    // It reads the count block from +8 and takes one off the weak count at +4.
    CheckShape(image, f.decWeakRef, 0x30, {{0x48, 0x8B, 0x49, 0x08}, {0xF0, 0x0F, 0xC1, 0x41, 0x04}},
               "the weak reference release the address file names no longer takes one off a weak count");
    f.tick = Need(file, "red::GameAppRunningState::OnTick");
    f.kinds = Kinds(image, file);
    f.stackContext = StackContext(image, f.executeNative, f.executeScripted);

    f.publish = Need(file, kPublish, "camera publish");
    f.publishParams = Need(file, kPublishParams, "camera publish's params builder");
    bool called = false;
    for (const Insn& in : image::FunctionBody(image, f.publish))
        if (in.CallRel() && in.target == f.publishParams) called = true;
    if (!called) throw std::runtime_error("the camera publish no longer calls the params builder the address file names");
    // The builder hands its own pose to the pose builder as `lea r8, [this + N]`
    // (this kept in rbx); the transform getter converts the same N's fixed-point
    // position with cvtsi2ss. Both must agree.
    std::vector<std::uint32_t> leas, builders;
    const std::vector<Insn> params = image::FunctionBody(image, f.publishParams);
    for (std::size_t i = 0; i < params.size(); ++i) {
        const Insn& in = params[i];
        if (!in.Lea() || in.reg != 8 || in.rm != 3 || in.disp <= 0) continue;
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

    f.normalize = Function(image, file, kNormalize, "vector normalise");
    f.fireDirection = OnlyCallTo(image, Function(image, file, kFire, "weapon fire routine"), f.normalize, "fire direction");
    f.hitscanDirection =
        OnlyCallTo(image, Function(image, file, kPhysicalRay, "physical ray execute"), f.normalize, "hitscan direction");
    return f;
}

}  // namespace uht::red::discover
