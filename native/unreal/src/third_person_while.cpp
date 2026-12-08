// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "third_person_while.h"

#include <algorithm>
#include <array>

#include <cameraunlock/logging/file_log.h>

namespace uht::first_person {

namespace log = ::cameraunlock::logging;

ThirdPersonWhile::ThirdPersonWhile(const cu::Reflection& refl, ue::PathReader& reader, const std::vector<ue::Path>& paths)
    : refl_(refl), reader_(reader) {
    for (const ue::Path& path : paths) {
        Watched w;
        w.path = &path;
        w.fromObject = path;
        w.fromObject.anyRoot = false;
        sweeps_ = sweeps_ || path.anyRoot;
        watched_.push_back(std::move(w));
        log::Line("first person: the view goes back to the game's camera while %s%s", path.text.c_str(),
                  path.anyRoot ? ", on any live one" : "");
    }
}

bool ThirdPersonWhile::Matches(Watched& w, std::uintptr_t cls) const {
    if (const auto it = w.classMatches.find(cls); it != w.classMatches.end()) return it->second;
    w.classMatches.emplace(cls, false);  // so a chain that loops, in memory torn down under the read, ends
    // By way of the class above, kept too: a pass meets every class the game has.
    const std::uintptr_t super = refl_.Super(cls);
    const bool match = cu::NameMatches(w.path->root, refl_.Objs().Name(cls)) || (super && Matches(w, super));
    w.classMatches[cls] = match;
    return match;
}

void ThirdPersonWhile::Sweep(const std::function<std::int64_t()>& now) {
    if (!sweeps_) return;
    const cu::Objects& o = refl_.Objs();
    const bool ended = pace_.Step(cu::ObjectCount(*o.mem, o.array), now, [&](std::int32_t from, std::int32_t to) {
        std::array<std::uintptr_t, cu::kSweepBlock> block;
        cu::ObjectsAt(*o.mem, o.array, from, to, block.data());
        for (std::int32_t i = from; i < to; ++i) {
            const std::uintptr_t obj = block[static_cast<std::size_t>(i - from)];
            const std::uintptr_t cls = obj ? o.Class(obj) : 0;
            if (!cls) continue;
            for (Watched& w : watched_) {
                if (!w.path->anyRoot || !Matches(w, cls) || o.IsTemplate(obj)) continue;
                const std::pair one{obj, i};
                w.found.push_back(one);
                // A new one counts from now, not from the end of the pass.
                if (std::find(w.live.begin(), w.live.end(), one) == w.live.end()) w.live.push_back(one);
            }
        }
    });
    if (!ended) return;
    for (Watched& w : watched_) {
        if (!w.path->anyRoot) continue;
        w.live.swap(w.found);
        w.found.clear();
        std::erase_if(w.ended, [&](const auto& e) {
            return std::none_of(w.live.begin(), w.live.end(), [&](const auto& l) { return l.first == e.first; });
        });
        // A level change frees Blueprint classes, and another can be made where one was.
        w.classMatches.clear();
        if (w.live.size() == w.reported) continue;
        w.reported = w.live.size();
        log::Line("first person: %zu %s live", w.reported, w.path->root.c_str());
    }
}

std::optional<bool> ThirdPersonWhile::Reads(Watched& w, const ue::Path& path, std::uintptr_t root, std::uintptr_t pawn) {
    std::string why;
    bool missing = false;
    const auto v = reader_.Read(path, root, why, &missing);
    if (!v && missing && !w.missingSaid) {
        w.missingSaid = true;
        log::Line("first person: %s does not read: %s", w.path->text.c_str(), why.c_str());
    }
    if (!v) return std::nullopt;
    return v->Truthy() && (!w.path->anyRoot || v->kind != ue::Value::Kind::Object || v->object == pawn);
}

bool ThirdPersonWhile::Holds(Watched& w, const ue::Path& path, std::uintptr_t root, std::uintptr_t pawn,
                             const EndedBy& endedBy) {
    const std::pair one{root, pawn};
    const std::optional<bool> reads = Reads(w, path, root, pawn);
    if (!reads) return false;
    if (!*reads) {
        std::erase(w.ended, one);
        return false;
    }
    if (std::find(w.ended.begin(), w.ended.end(), one) != w.ended.end()) return false;
    const std::string by = endedBy();
    if (by.empty()) return true;
    w.ended.push_back(one);
    log::Line("first person: %s counts as over until the game clears it: %s", w.path->text.c_str(), by.c_str());
    return false;
}

const ue::Path* ThirdPersonWhile::Holding(std::uintptr_t pawn, const RootOf& rootOf, const EndedBy& endedBy) {
    for (Watched& w : watched_) {
        if (!w.path->anyRoot) {
            if (Holds(w, *w.path, rootOf(*w.path), pawn, endedBy)) return w.path;
            continue;
        }
        for (const auto& [object, index] : w.live) {
            if (!cu::Live(refl_.Objs(), object, index) || !Matches(w, refl_.Objs().Class(object))) {
                // Its level went, and the one that replaces it may hold others.
                pace_.Soon();
                continue;
            }
            if (Holds(w, w.fromObject, object, pawn, endedBy)) return w.path;
        }
    }
    return nullptr;
}

}  // namespace uht::first_person
