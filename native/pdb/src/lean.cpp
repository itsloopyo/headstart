// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean.h"

#include <bit>
#include <stdexcept>

#include <cameraunlock/memory/process_memory.h>

namespace uht::pdb::lean {
namespace {

namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;
using Arg = profile::Trace::Arg;

const cameraunlock::memory::ProcessMemory g_mem;

constexpr std::uint64_t kMaxVector = 64;
constexpr std::uint64_t kMaxResult = 1024;

double Number(std::uint64_t bits, bool isDouble) {
    return isDouble ? std::bit_cast<double>(bits) : std::bit_cast<float>(static_cast<std::uint32_t>(bits));
}

// What a vector argument points at: a struct or array of three floats, or the
// first of three in a row (a C array such as Quake's vec3_t, which decays to a
// float pointer).
ThreeFloats VectorAt(const Symbols& s, const Type& pointee, std::uint64_t& size, const std::string& where) {
    if (pointee.kind == Kind::Float) {
        ThreeFloats out;
        for (int i = 0; i < 3; ++i) out.offset[i] = static_cast<std::uint64_t>(i) * pointee.size;
        out.doubles = pointee.size == 8;
        size = 3 * pointee.size;
        return out;
    }
    if (pointee.size > kMaxVector) throw std::runtime_error(where + " points at " + std::to_string(pointee.size) + " bytes, not a vector");
    size = pointee.size;
    return LayOutThree(s, pointee, where);
}

}  // namespace

Trace::Trace(const Symbols& s, const profile::Trace& spec, double radiusCm, Convention convention, double cmPerUnit)
    : args_(spec.args), literals_(spec.literals), convention_(convention), cmPerUnit_(cmPerUnit) {
    const std::string& name = spec.function;
    const Symbol fn = s.Find(name);
    if (!fn.function) throw std::runtime_error("[collision] trace " + name + " is not a function");
    target_ = detour::HookableAt(s, fn, name);
    const std::vector<Type>& params = target_.params;
    if (params.size() != args_.size())
        throw std::runtime_error("[collision] trace " + name + " takes " + std::to_string(params.size()) + " arguments, given " +
                                 std::to_string(args_.size()));
    if (!spec.FillsResult()) {
        const Type returns = s.Target(fn.type);
        if (returns.kind != Kind::Float)
            throw std::runtime_error("[collision] trace " + name + " returns " + returns.name + ", not the distance it went");
        returnsDouble_ = returns.size == 8;
    }
    for (std::size_t i = 0; i < params.size(); ++i) {
        const Type& p = params[i];
        const std::string where = "[collision] trace " + name + " argument " + std::to_string(i + 1);
        switch (args_[i]) {
            case Arg::From:
            case Arg::Direction:
            case Arg::To:
            case Arg::Zero: {
                if (p.kind != Kind::Pointer) throw std::runtime_error(where + " is a " + p.name + ", not a vector by pointer or reference");
                Vector v;
                v.layout = VectorAt(s, s.Target(p), v.size, where);
                if (args_[i] == Arg::From) from_ = v;
                else if (args_[i] == Arg::Direction) direction_ = v;
                else if (args_[i] == Arg::To) to_ = v;
                break;
            }
            case Arg::Result: {
                if (p.kind != Kind::Pointer) throw std::runtime_error(where + " is a " + p.name + ", not a result by pointer");
                const std::uint64_t size = s.Target(p).size;
                if (size == 0 || size > kMaxResult)
                    throw std::runtime_error(where + " points at " + std::to_string(size) + " bytes, not a result up to " +
                                             std::to_string(kMaxResult));
                break;
            }
            case Arg::Distance:
                if (p.kind != Kind::Float) throw std::runtime_error(where + " is a " + p.name + ", not the float distance");
                distanceDouble_ = p.size == 8;
                break;
            case Arg::Literal:
                if (p.kind == Kind::Float) throw std::runtime_error(where + " is a float; an integer cannot be passed for it");
                if (!spec.literalNames[i].empty()) {
                    literals_[i] = 0;
                    for (const std::string& n : spec.literalNames[i]) literals_[i] |= static_cast<std::uint64_t>(s.Constant(n));
                }
                break;
        }
    }
    description_ = "lean trace " + name + ", " + std::to_string(params.size()) + " arguments";
    for (std::size_t i = 0; i < params.size(); ++i) {
        if (spec.literalNames[i].empty()) continue;
        std::string joined;
        for (const std::string& n : spec.literalNames[i]) joined += (joined.empty() ? "" : " | ") + n;
        description_ += ", " + joined + " = " + std::to_string(literals_[i]);
    }
    if (spec.fraction) {
        fraction_ = spec.fraction->Bind(s, params);
        if (fraction_->Leaf().kind != Kind::Float)
            throw std::runtime_error("[collision] fraction " + spec.fraction->Text() + " is a " + fraction_->Leaf().name + ", not a float");
        description_ += ", fraction " + spec.fraction->Text();
    }
    if (spec.normal) {
        normal_ = spec.normal->Bind(s, params);
        normalLayout_ = LayOutThree(s, normal_->Leaf(), "[collision] normal " + spec.normal->Text());
        description_ += ", normal " + spec.normal->Text();
    }
    sweep_.cast = &Trace::CastThunk;
    sweep_.cast_context = this;
    sweep_.settings.radius = static_cast<float>(radiusCm);
}

cam::LineHit Trace::Cast(const math::Vec3& start, const math::Vec3& direction, float lengthCm) const {
    const GameView from = FromUnreal(convention_, {start.x, start.y, start.z}, {}, cmPerUnit_);
    const GameView along = FromUnreal(convention_, {direction.x, direction.y, direction.z}, {}, 1.0);
    alignas(16) unsigned char fromBuffer[kMaxVector] = {}, directionBuffer[kMaxVector] = {}, toBuffer[kMaxVector] = {},
        zeroBuffer[kMaxVector] = {}, resultBuffer[kMaxResult] = {};
    StoreThree(fromBuffer, from_.layout, from.pos);
    StoreThree(directionBuffer, direction_.layout, along.pos);
    // The game answers "nothing hit" with the distance it was handed, so a
    // float distance is compared as the float it was passed as.
    const double length = distanceDouble_ ? lengthCm / cmPerUnit_ : static_cast<float>(lengthCm / cmPerUnit_);
    const double end[3] = {from.pos[0] + along.pos[0] * length, from.pos[1] + along.pos[1] * length,
                           from.pos[2] + along.pos[2] * length};
    StoreThree(toBuffer, to_.layout, end);
    std::uint64_t args[detour::kArgs] = {};
    for (std::size_t i = 0; i < args_.size(); ++i) {
        switch (args_[i]) {
            case Arg::From: args[i] = reinterpret_cast<std::uint64_t>(fromBuffer); break;
            case Arg::Direction: args[i] = reinterpret_cast<std::uint64_t>(directionBuffer); break;
            case Arg::To: args[i] = reinterpret_cast<std::uint64_t>(toBuffer); break;
            case Arg::Zero: args[i] = reinterpret_cast<std::uint64_t>(zeroBuffer); break;
            case Arg::Result: args[i] = reinterpret_cast<std::uint64_t>(resultBuffer); break;
            case Arg::Distance:
                args[i] = distanceDouble_ ? std::bit_cast<std::uint64_t>(length)
                                          : std::bit_cast<std::uint32_t>(static_cast<float>(length));
                break;
            case Arg::Literal: args[i] = literals_[i]; break;
        }
    }
    const std::uint64_t returned = detour::Call(target_, args);
    double went = 0;
    if (fraction_) {
        const auto f = fraction_->Number(g_mem, args);
        if (!f) throw std::runtime_error("[collision] fraction " + fraction_->Text() + " does not read after the trace");
        went = *f < 1 ? *f * length : length;
    } else {
        went = Number(returned, returnsDouble_);
    }
    cam::LineHit hit;
    hit.queried = true;
    hit.hit = went < length;
    if (!hit.hit) return hit;
    hit.distance = static_cast<float>((went > 0 ? went : 0) * cmPerUnit_);
    // A normal behind a null or unreadable pointer stays zero, and the sweep
    // measures the surface's angle with casts beside this one instead.
    const std::optional<std::uintptr_t> address = normal_ ? normal_->Address(g_mem, args) : std::nullopt;
    GameView n;
    if (address && LoadThree(g_mem, *address, normalLayout_, n.pos)) {
        Vec3 normal;
        Rot unused;
        ToUnreal(convention_, n, 1.0, normal, unused);
        hit.normal = math::Vec3(static_cast<float>(normal.x), static_cast<float>(normal.y), static_cast<float>(normal.z));
    }
    return hit;
}

cam::LineHit Trace::CastThunk(void* self, const math::Vec3& start, const math::Vec3& direction, float length) {
    return static_cast<const Trace*>(self)->Cast(start, direction, length);
}

}  // namespace uht::pdb::lean
