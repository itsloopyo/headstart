// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

namespace uht::re {

// Something that can flip all through play. It is followed for as long as the game runs, and said a few times only.
class SaidFlag {
public:
    explicit SaidFlag(int times) : left_(times) {}
    // Whether the change is to be said.
    bool Set(bool now) {
        if (now == now_) return false;
        now_ = now;
        return left_ > 0 && left_--;
    }
    bool On() const { return now_; }
    bool SaidLast() const { return left_ == 0; }

private:
    bool now_ = false;
    int left_;
};

}  // namespace uht::re
