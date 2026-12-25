// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <memory>
#include <utility>
#include <vector>

namespace uht::unity {

// What waits to be run, in the order it came. It may be run more than once, and stays until it is forgotten. What is
// run may itself ask for that, and for a run: the one under way goes on to its end, and is the only one.
template <class T>
class WaitingList {
public:
    void Add(T item) { items_.push_back(std::move(item)); }
    // Nothing may be added meanwhile.
    bool Runs() const { return runs_; }
    bool Empty() const { return items_.empty(); }

    template <class F>
    void Run(F&& run) {
        if (std::exchange(runs_, true)) return;
        const auto end = [](WaitingList* list) {
            list->runs_ = false;
            if (std::exchange(list->forget_, false)) list->items_.clear();
        };
        const std::unique_ptr<WaitingList, decltype(end)> over(this, end);
        for (const T& item : items_) run(item);
    }

    void Forget() {
        if (runs_) forget_ = true;
        else items_.clear();
    }

private:
    std::vector<T> items_;
    bool runs_ = false;
    bool forget_ = false;
};

}  // namespace uht::unity
