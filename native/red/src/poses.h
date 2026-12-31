// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "red_path.h"

namespace uht::red::game {

// The profile's [vr] eye_raise_unless: the poses in which the player does not stand. Many are values of one field, and each
// field is read once.
class Poses {
public:
    // `valueOf` gives an enum member's value and throws when the game has none of that name.
    template <class ValueOf>
    Poses(const std::vector<path::Path>& unless, ValueOf&& valueOf) {
        for (path::Path p : unless) {
            const auto member = std::exchange(p.equals, std::nullopt);
            auto field = std::ranges::find_if(fields_, [&](const Field& f) { return f.path.root == p.root && f.path.a == p.a && f.path.b == p.b; });
            if (field == fields_.end()) field = fields_.insert(field, {std::move(p), {}, false});
            if (member) field->values.push_back(static_cast<double>(valueOf(member->first, member->second)));
            else field->any = true;
        }
    }

    // `read` gives a field's value, or nothing while it cannot be read, which is not standing.
    template <class Read>
    bool Stands(bool mounted, Read&& read) const {
        if (mounted) return false;
        return std::ranges::all_of(fields_, [&](const Field& f) {
            const auto v = read(f.path);
            return v && !(f.any && *v != 0) && std::ranges::find(f.values, *v) == f.values.end();
        });
    }

private:
    struct Field {
        path::Path path;
        std::vector<double> values;
        bool any = false;
    };
    std::vector<Field> fields_;
};

}  // namespace uht::red::game
