// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <array>
#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <thread>
#include <vector>

#include "check.h"
#include "layer_turns.h"

namespace {

using uht::re::LayerTurns;
using namespace std::chrono_literals;

std::atomic<int> g_late{0}, g_working{0}, g_waiting{0};
void Late(int working, int waiting) {
    ++g_late;
    g_working = working;
    g_waiting = waiting;
}

// Resident Evil 7, runs x9 and x11: two layers of one camera drawn at once let go of each other's buffers.
void TestNeverTwoOwners() {
    LayerTurns turns(&Late);
    std::array<std::atomic<int>, 3> working{};
    std::atomic<int> beside{0};
    std::vector<std::thread> threads;
    for (int n = 0; n < 9; ++n)
        threads.emplace_back([&, owner = n % 3] {
            for (int i = 0; i < 400; ++i) {
                const LayerTurns::Turn turn(turns, owner);
                ++working[static_cast<std::size_t>(owner)];
                for (int other = 0; other < 3; ++other)
                    if (other != owner && working[static_cast<std::size_t>(other)]) ++beside;
                std::this_thread::yield();
                --working[static_cast<std::size_t>(owner)];
            }
        });
    for (std::thread& t : threads) t.join();
    CHECK(beside == 0);
}

void TestOneOwnerTogether() {
    LayerTurns turns(&Late);
    std::atomic<int> in{0};
    std::atomic<bool> met{false};
    const auto work = [&] {
        const LayerTurns::Turn turn(turns, 1);
        ++in;
        for (int i = 0; i < 2000 && !met; ++i) {
            if (in == 2) met = true;
            std::this_thread::sleep_for(1ms);
        }
    };
    std::thread a(work), b(work);
    a.join(), b.join();
    CHECK(met);
}

void TestWorkWithinWork() {
    LayerTurns turns(&Late);
    {
        const LayerTurns::Turn left(turns, 1);
        const LayerTurns::Turn right(turns, 2);
        const LayerTurns::Turn again(turns, 1);
    }
    // Given back whole: another owner's turn comes at once.
    std::thread([&] { const LayerTurns::Turn right(turns, 2); }).join();
    CHECK(true);
}

// Joined by a thread of its own, so that a deadlock fails here and does not hold the suite up.
template <class Work>
bool Ends(const Work& work) {
    auto done = std::make_shared<std::promise<void>>();
    std::future<void> end = done->get_future();
    std::thread([work, done] { work(); done->set_value(); }).detach();
    return end.wait_for(10s) == std::future_status::ready;
}

// Each of two threads takes on the other owner's work within its own.
void TestCrossed() {
    auto turns = std::make_shared<LayerTurns>(&Late);
    CHECK(Ends([turns] {
        const auto work = [&](int own, int other) {
            for (int i = 0; i < 2000; ++i) {
                const LayerTurns::Turn turn(*turns, own);
                const LayerTurns::Turn within(*turns, other);
            }
        };
        std::thread a(work, 1, 2), b(work, 2, 1);
        a.join(), b.join();
    }));
}

// Work that waits for more of its own owner's on another thread gets it, though another owner has asked in between.
void TestHelpersGoFirst() {
    auto turns = std::make_shared<LayerTurns>(&Late);
    CHECK(Ends([turns] {
        std::thread other;
        {
            const LayerTurns::Turn turn(*turns, 1);
            other = std::thread([&] { const LayerTurns::Turn waits(*turns, 2); });
            std::this_thread::sleep_for(20ms);
            std::thread([&] { const LayerTurns::Turn helps(*turns, 1); }).join();
        }
        other.join();
    }));
}

// A hang has to be readable in the log of a player's game, and the wait that ends is not cut short.
void TestLongWaitIsSaid() {
    g_late = 0;
    LayerTurns turns(&Late, 30ms);
    std::atomic<bool> through{false}, early{false};
    std::vector<std::thread> waits;
    {
        const LayerTurns::Turn turn(turns, 1);
        for (int i = 0; i < 2; ++i)
            waits.emplace_back([&] {
                const LayerTurns::Turn late(turns, 2);
                through = true;
            });
        std::this_thread::sleep_for(200ms);
        early = through.load();
    }
    for (std::thread& t : waits) t.join();
    CHECK(!early && through);
    CHECK(g_late == 1 && g_working == 1 && g_waiting == 2);
}

}  // namespace

void RunLayerTurnsTests() {
    TestNeverTwoOwners();
    TestOneOwnerTogether();
    TestWorkWithinWork();
    TestCrossed();
    TestHelpersGoFirst();
    CHECK(g_late == 0);
    TestLongWaitIsSaid();
}
