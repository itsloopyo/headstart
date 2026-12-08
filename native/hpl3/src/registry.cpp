// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "registry.h"

#include <algorithm>

namespace uht::hpl3 {

const Registration* Registry::Find(const std::string& owner, const std::string& name, std::string& why) const {
    const std::vector<std::string>* listing = api_.Of(owner);
    if (!listing) {
        why = "the game's script API listing lists no " + owner;
        return nullptr;
    }
    const auto listed = std::find(listing->begin(), listing->end(), name);
    if (listed == listing->end()) {
        why = "the game's script API listing lists no " + owner + "::" + name;
        return nullptr;
    }
    const auto want = static_cast<std::size_t>(listed - listing->begin());
    const auto& all = scan_.all;
    constexpr std::size_t kWindow = 8;
    int best = -1;
    std::vector<const Registration*> tied;
    for (std::size_t k = 0; k < all.size(); ++k) {
        if (all[k].name != name) continue;
        int score = 0;
        for (std::size_t j = 1; j <= kWindow; ++j) {
            if (k >= j && want >= j && all[k - j].name == (*listing)[want - j]) ++score;
            if (k + j < all.size() && want + j < listing->size() && all[k + j].name == (*listing)[want + j]) ++score;
        }
        if (score > best) {
            best = score;
            tied.clear();
        }
        if (score == best) tied.push_back(&all[k]);
    }
    const Registration* found = tied.empty() ? nullptr : tied.front();
    // The listing's neighbours must be there, and no other registration of the
    // name may fit them as well.
    const int needed = static_cast<int>(std::min<std::size_t>(6, listing->size() - 1));
    if (!found || best < needed) {
        why = owner + "::" + name + " is not registered where the game's script API listing lists it (best run " +
              std::to_string(best) + " of " + std::to_string(2 * kWindow) + ")";
        return nullptr;
    }
    // Classes that share a base register its methods with the same neighbours;
    // a tie is only a question when the registrations name different functions.
    for (const Registration* r : tied) {
        if (r->function != found->function) {
            why = owner + "::" + name + " fits two registrations of different functions equally well";
            return nullptr;
        }
    }
    if (!found->function) {
        why = owner + "::" + name + " is registered, but its statement loads no single function";
        return nullptr;
    }
    return found;
}

}  // namespace uht::hpl3
