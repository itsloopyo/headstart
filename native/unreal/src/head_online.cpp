// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "head_online.h"

#include <cstdio>
#include <cstring>
#include <vector>

#include <cameraunlock/logging/file_log.h>

namespace uht::head_online {
namespace {

namespace log = ::cameraunlock::logging;

constexpr int kMaxSuper = 32;
// How often a running count of the calls made is logged.
constexpr double kCountEveryMs = 10000;

double Apart(const cu::FRotator& a, const cu::FRotator& b) {
    return std::max({std::fabs(a.Pitch - b.Pitch), std::fabs(a.Yaw - b.Yaw), std::fabs(a.Roll - b.Roll)});
}

}  // namespace

Carrier::Carrier(const cu::Reflection& refl, ue::PathReader& paths, ue::PathReader::Invoke invoke, const profile::Head& head)
    : refl_(refl), paths_(paths), invoke_(std::move(invoke)), object_(*head.online), intervalMs_(1000.0 / head.onlineHz) {
    function_ = object_.segments.back().names[0];
    param_ = object_.segments.back().out;
    object_.segments.pop_back();
    log::Line("head online: the turn goes to the server through %s, at most %.0f times a second", head.online->text.c_str(),
              head.onlineHz);
}

void Carrier::Log(const std::string& line) {
    if (line == logged_) return;
    logged_ = line;
    log::Line("head online: %s", line.c_str());
}

const Carrier::Resolved& Carrier::Resolve(std::uintptr_t object) {
    const cu::Objects& objects = refl_.Objs();
    const std::uintptr_t cls = objects.Class(object);
    if (cls == resolved_.cls) return resolved_;
    resolved_ = Resolved{cls};
    int depth = 0;
    for (std::uintptr_t c = cls; c && !resolved_.function && depth < kMaxSuper; c = refl_.Super(c), ++depth) {
        const std::uintptr_t fn = objects.FindPath(objects.PathName(c) + ":" + function_);
        if (fn && objects.ClassName(fn).find("Function") != std::string::npos) resolved_.function = fn;
    }
    if (!resolved_.function) {
        Log(objects.Name(cls) + " has no function " + function_ + "; nothing is sent");
        return resolved_;
    }
    if (!netRead_) {
        netRead_ = true;
        netFlags_ = cu::FindNetFunctionFlags(refl_, netWhy_);
    }
    if (!netFlags_) {
        Log("which function flags mark a server function is not known (" + netWhy_ + "); nothing is sent");
        return resolved_;
    }
    const std::uint32_t flags = refl_.FunctionFlags(resolved_.function);
    char hex[16];
    std::snprintf(hex, sizeof hex, "0x%08x", flags);
    if (!(flags & netFlags_->net) || (flags & netFlags_->client) || !(flags & netFlags_->server)) {
        Log(objects.PathName(resolved_.function) + " (flags " + hex + ") is not a server function, so the server would "
            "never hear it; nothing is sent");
        return resolved_;
    }
    const auto param = refl_.Find(resolved_.function, param_);
    const std::uintptr_t rotator = objects.FindPath("/Script/CoreUObject.Rotator");
    if (!param || param->type != "StructProperty" || refl_.PropertyStruct(*param) != rotator) {
        Log(objects.PathName(resolved_.function) + "'s " + param_ + " is " + (param ? "a " + param->type + ", not a Rotator" : std::string("no parameter")) +
            "; nothing is sent");
        return resolved_;
    }
    resolved_.param = *param;
    resolved_.size = refl_.StructSize(resolved_.function);
    resolved_.usable = resolved_.size >= param->offset + param->size;
    Log(objects.PathName(resolved_.function) + ", flags " + hex + " (a server function), " + param_ + " at +" +
        std::to_string(param->offset) + " of " + std::to_string(resolved_.size) + " bytes" +
        (resolved_.usable ? "" : ", which does not hold it; nothing is sent"));
    return resolved_;
}

void Carrier::Update(int player, std::uintptr_t root, const cu::FRotator& turn, double nowMs) {
    Sent& s = sent_[static_cast<std::size_t>(player)];
    if (nowMs - s.atMs < intervalMs_) return;
    if (Apart(turn, s.turn) < kSameDeg && nowMs - s.atMs < kKeepAliveMs) return;
    std::string why;
    const auto v = paths_.Read(object_, root, why);
    if (!v || v->kind != ue::Value::Kind::Object || !v->object) {
        Log("no object at " + (object_.segments.empty() ? object_.root : object_.text) + (why.empty() ? "" : ": " + why));
        return;
    }
    const Resolved& r = Resolve(v->object);
    if (!r.usable) return;
    std::vector<std::uint8_t> params(static_cast<std::size_t>(r.size), 0);
    std::uint8_t* at = params.data() + r.param.offset;
    if (r.param.size == 24) {
        const double d[3] = {turn.Pitch, turn.Yaw, turn.Roll};
        std::memcpy(at, d, sizeof d);
    } else {
        const float f[3] = {static_cast<float>(turn.Pitch), static_cast<float>(turn.Yaw), static_cast<float>(turn.Roll)};
        std::memcpy(at, f, sizeof f);
    }
    invoke_(v->object, r.function, params.data());
    s.turn = turn;
    s.atMs = nowMs;
    ++s.calls;
    if (nowMs - s.loggedMs >= kCountEveryMs) {
        s.loggedMs = nowMs;
        log::Line("head online: player %d, %llu calls so far, the last pitch %.1f yaw %.1f roll %.1f", player + 1,
                  static_cast<unsigned long long>(s.calls), turn.Pitch, turn.Yaw, turn.Roll);
    }
}

}  // namespace uht::head_online
