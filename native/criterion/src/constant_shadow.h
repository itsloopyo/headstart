// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <vector>

// One shader stage's float constants as the backend knows them: what the game
// set (raw, the value a camera constant is posed from), what the device was
// sent for it (sent: the game's upload after the backend posed it on the way,
// the value a block is put back to), and the four-register blocks the backend
// has since put a posed camera constant into (held).
namespace uht::criterion {

class ConstantShadow {
public:
    explicit ConstantShadow(unsigned registers) : raw_(registers * 4u, 0.0f), sent_(registers * 4u, 0.0f), known_(registers, false) {}

    unsigned Registers() const { return static_cast<unsigned>(known_.size()); }

    // The game set `count` registers from `reg`: `raw` as it gave them, `sent`
    // as they went to the device. A held block they cover is the game's again;
    // one they cover only in part still holds posed registers, so it stays
    // held, due to be posed again or put back as sent at the next draw.
    void Record(unsigned reg, const float* raw, const float* sent, unsigned count) {
        if (reg >= Registers()) return;
        const unsigned n = (std::min)(count, Registers() - reg);
        std::memcpy(raw_.data() + reg * 4u, raw, n * 4u * sizeof(float));
        std::memcpy(sent_.data() + reg * 4u, sent, n * 4u * sizeof(float));
        for (unsigned i = 0; i < n; ++i) known_[reg + i] = true;
        for (Held& h : held_)
            if (h.reg < reg + n && reg < h.reg + 4) h.frame = kStale;
        held_.erase(std::remove_if(held_.begin(), held_.end(), [&](const Held& h) { return reg <= h.reg && h.reg + 4 <= reg + n; }),
                    held_.end());
    }

    // The device was reset: nothing it holds is known any more.
    void Forget() {
        std::fill(known_.begin(), known_.end(), false);
        held_.clear();
    }

    // Whether the game has set all four registers of the block at `reg`.
    bool Known(unsigned reg) const {
        if (reg + 4u > Registers()) return false;
        for (unsigned i = 0; i < 4; ++i)
            if (!known_[reg + i]) return false;
        return true;
    }

    const float* Raw(unsigned reg) const { return raw_.data() + reg * 4u; }

    // Before a draw whose shader takes camera constants at the blocks `takes`:
    // every block held for an earlier shader that this one does not take is
    // put back as sent; each block it takes holds this frame's posed value
    // (`pose(reg, out)` true), or the sent one where the pose says false.
    // `upload(reg, four registers)` sends a block to the device.
    template <class Pose, class Upload>
    void BeforeDraw(const std::vector<unsigned>& takes, unsigned frame, Pose&& pose, Upload&& upload) {
        for (std::size_t i = 0; i < held_.size();) {
            if (std::find(takes.begin(), takes.end(), held_[i].reg) != takes.end()) {
                ++i;
                continue;
            }
            upload(held_[i].reg, sent_.data() + held_[i].reg * 4u);
            held_.erase(held_.begin() + static_cast<std::ptrdiff_t>(i));
        }
        for (const unsigned reg : takes) {
            auto held = std::find_if(held_.begin(), held_.end(), [&](const Held& h) { return h.reg == reg; });
            if (held != held_.end() && held->frame == frame) continue;
            float posed[16];
            if (Known(reg) && pose(reg, posed)) {
                upload(reg, posed);
                if (held != held_.end()) held->frame = frame;
                else held_.push_back({reg, frame});
            } else if (held != held_.end()) {
                upload(reg, sent_.data() + reg * 4u);
                held_.erase(held);
            }
        }
    }

    std::size_t HeldCount() const { return held_.size(); }

private:
    static constexpr unsigned kStale = ~0u;
    struct Held {
        unsigned reg;
        unsigned frame;
    };
    std::vector<float> raw_, sent_;
    std::vector<bool> known_;
    std::vector<Held> held_;
};

}  // namespace uht::criterion
