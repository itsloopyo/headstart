// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <condition_variable>
#include <mutex>
#include <stdexcept>

// Keeps two sides of the frame out of each other's way: gameplay tasks, which
// run with the clean camera's eye and forward in the render camera's cache,
// and the render jobs that read the same cache on other threads and must see
// the drawn camera's. Any number of one side are in at once and never one of
// the other. While one side waits, no more of the side that is in go in, and
// when that side's last one leaves, every one of the waiting side goes in
// before the turn can pass back: neither side waits more than one turn.
namespace uht::cathode {

class CacheGate {
public:
    enum Side { kGameplay = 0, kRender = 1 };

    // Waits for side `s`'s turn and goes in. `first` runs, inside the gate,
    // when nobody of either side was in. A thread already in goes straight in
    // again on its own side: the game can run a task inside another.
    template <class F>
    void Enter(Side s, F first) {
        std::unique_lock<std::mutex> l(m_);
        if (depth_ > 0) {
            if (owner_ != this) throw std::logic_error("a thread went into a second cache gate");
            if (held_ != s)
                throw std::logic_error(s == kRender ? "a render job ran inside a gameplay task on the same thread"
                                                    : "a gameplay task ran inside a render job on the same thread");
            ++depth_;
            ++in_;
            return;
        }
        if (!MayEnter(s, kNoTicket)) {
            const unsigned long long ticket = ++arrived_[s];
            ++waiting_[s];
            cv_.wait(l, [&] { return MayEnter(s, ticket); });
            --waiting_[s];
            if (ticket <= admitted_[s]) --owed_[s];
        }
        side_ = s;
        owner_ = this;
        held_ = s;
        depth_ = 1;
        if (in_++ == 0) first();
    }

    // Goes out. `last` runs, inside the gate, when nobody else is in.
    template <class F>
    void Leave(F last) {
        std::lock_guard<std::mutex> l(m_);
        if (--depth_ == 0) owner_ = nullptr;
        if (--in_ > 0) return;
        // The turn is settled before `last` runs, so a throw from it leaves
        // nobody waiting on a turn that never comes.
        const Side other = Other(side_);
        if (owed_[side_] == 0 && waiting_[other] > 0) {
            side_ = other;
            admitted_[other] = arrived_[other];
            owed_[other] = waiting_[other];
        }
        cv_.notify_all();
        last();
    }

    // Runs f(whether gameplay is in) inside the gate.
    template <class F>
    void Locked(F f) {
        std::lock_guard<std::mutex> l(m_);
        f(in_ > 0 && side_ == kGameplay);
    }

    // How many wait to go in on side `s`.
    int Waiting(Side s) {
        std::lock_guard<std::mutex> l(m_);
        return waiting_[s];
    }

private:
    static constexpr unsigned long long kNoTicket = ~0ull;

    static Side Other(Side s) { return s == kGameplay ? kRender : kGameplay; }

    // With nobody in, side_ is whose turn it is. The tickets admitted at a
    // hand-over go in even while the other side waits again, and until they
    // all have, nobody else of their side goes in ahead of the other side.
    bool MayEnter(Side s, unsigned long long ticket) const {
        if (in_ == 0 && owed_[side_] == 0) return side_ == s || waiting_[Other(s)] == 0;
        return side_ == s && (waiting_[Other(s)] == 0 || ticket <= admitted_[s]);
    }

    std::mutex m_;
    std::condition_variable cv_;
    Side side_ = kGameplay;
    int in_ = 0;
    int waiting_[2] = {0, 0};
    unsigned long long arrived_[2] = {0, 0};
    unsigned long long admitted_[2] = {0, 0};
    int owed_[2] = {0, 0};
    static thread_local inline const CacheGate* owner_ = nullptr;
    static thread_local inline int depth_ = 0;
    static thread_local inline Side held_ = kGameplay;
};

}  // namespace uht::cathode
