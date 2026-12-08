// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "player.h"

#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <exception>
#include <map>
#include <set>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/heap_search.h>

#include "game.h"

namespace uht::asobo::player {
namespace {

namespace log = ::cameraunlock::logging;
using classes::Plain;
using classes::Plausible;
using classes::PrimaryVtable;

// How far into a PlayerMove_G its machine is looked for, and into the
// machine its state; how often the thread looks whether a search is asked for.
constexpr std::uint32_t kMoveSpan = 0x800, kMachineSpan = 0x100;
constexpr auto kTick = std::chrono::milliseconds(250);
// A search reads all of the game's heap, so one follows another no sooner than this.
constexpr std::uint64_t kSearchAgainMs = 5000;
constexpr std::string_view kStatePrefix = ".?AVCS_Class_";

// The offset most of `votes` name, 0 for none.
std::uint32_t Most(const std::map<std::uint32_t, int>& votes) {
    const auto best = std::max_element(votes.begin(), votes.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    return best == votes.end() ? 0 : best->first;
}

}  // namespace

Player::Player(const cameraunlock::memory::pe::Image& image, const cameraunlock::memory::pe::Rtti& rtti, std::uint32_t nodeVtable)
    : moveVtable_(PrimaryVtable(rtti, ".?AVPlayerMove_G@@")),
      machineVtable_(PrimaryVtable(rtti, ".?AVCreaturesStatesMachine_G@@")),
      nodeVtable_(nodeVtable),
      drawNames_(image, rtti),
      searchNames_(image, rtti) {
    std::vector<std::string> held = kDeath;
    held.push_back(kInactive);
    held.push_back(kCutsceneWait);
    for (const std::string& name : held)
        if (rtti.Vtables(".?AV" + name + "@@").empty()) throw std::runtime_error("the game has no " + name + " class for the pose to be held in");
    thread_ = std::thread([this] { Run(); });
}

std::string_view Player::StateOf(std::uintptr_t machine, classes::Names& names) const {
    if (game::Read<std::uintptr_t>(machine).value_or(0) != game::At(machineVtable_)) return {};
    const std::string& state = names.Of(game::Read<std::uintptr_t>(machine + stateInMachine_).value_or(0));
    return state.starts_with(kStatePrefix) ? Plain(state) : std::string_view();
}

bool Player::Live(const Move& m) const {
    return game::Read<std::uintptr_t>(m.move).value_or(0) == game::At(moveVtable_) &&
           game::Read<std::uintptr_t>(m.move + machineInMove_).value_or(0) == m.machine;
}

void Player::Search() {
    const auto started = GetTickCount64();
    std::uint64_t generation;
    {
        std::lock_guard<std::mutex> hold(lock_);
        generation = searchGeneration_;
    }
    const std::uintptr_t machineVt = game::At(machineVtable_);
    std::vector<std::uintptr_t> hits;
    const cameraunlock::memory::HeapSearch search =
        cameraunlock::memory::FindInPrivateMemory(game::At(moveVtable_), [&](std::uintptr_t at) { hits.push_back(at); });
    if (!search.pagesRead)
        throw std::runtime_error("the heap search read no pages (QueryWorkingSetEx failed on " + std::to_string(search.unread) +
                                 " runs of pages, last error " + std::to_string(search.lastError) + ")");
    if (search.unread)
        log::Line("player: QueryWorkingSetEx failed on %zu runs of pages (last error %lu), which were not looked in", search.unread, search.lastError);
    const double read = search.pagesRead * 4096.0;

    // The machine's place in a move, the character's node's, and the state's
    // in a machine, by what most hits agree on.
    const std::uintptr_t nodeVt = nodeVtable_ ? game::At(nodeVtable_) : 0;
    std::map<std::uint32_t, int> machineVotes, nodeVotes, stateVotes;
    for (const std::uintptr_t move : hits) {
        bool machine = false, node = !nodeVt;
        for (std::uint32_t at = 8; at < kMoveSpan && !(machine && node); at += 8) {
            const std::uintptr_t p = game::Read<std::uintptr_t>(move + at).value_or(0);
            const std::uintptr_t vt = Plausible(p) ? game::Read<std::uintptr_t>(p).value_or(0) : 0;
            if (!machine && vt == machineVt) {
                ++machineVotes[at];
                machine = true;
            } else if (!node && vt == nodeVt) {
                ++nodeVotes[at];
                node = true;
            }
        }
    }
    const std::uint32_t machineAt = Most(machineVotes), nodeAt = Most(nodeVotes);
    std::set<std::uintptr_t> machines;
    for (const std::uintptr_t move : hits) {
        const std::uintptr_t machine = machineAt ? game::Read<std::uintptr_t>(move + machineAt).value_or(0) : 0;
        if (!Plausible(machine) || game::Read<std::uintptr_t>(machine).value_or(0) != machineVt || !machines.insert(machine).second) continue;
        for (std::uint32_t at = 8; at < kMachineSpan; at += 8)
            if (searchNames_.Of(game::Read<std::uintptr_t>(machine + at).value_or(0)).starts_with(kStatePrefix)) {
                ++stateVotes[at];
                break;
            }
    }
    const std::uint32_t stateAt = Most(stateVotes);
    const bool moved = machineAt != machineInMove_ || stateAt != stateInMachine_ || nodeAt != nodeInMove_;
    machineInMove_ = machineAt;
    stateInMachine_ = stateAt;
    nodeInMove_ = nodeAt;

    std::vector<Move> found;
    std::set<std::uintptr_t> taken;
    for (const std::uintptr_t move : hits) {
        const Move m{move, machineAt ? game::Read<std::uintptr_t>(move + machineAt).value_or(0) : 0};
        if (stateAt && Live(m) && taken.insert(m.machine).second && !StateOf(m.machine, searchNames_).empty()) found.push_back(m);
    }
    if (moved && machineAt && stateAt)
        log::Line("player: a PlayerMove_G holds its state machine at +0x%X, and the machine its state at +0x%X", machineAt, stateAt);
    if (moved && nodeVt) {
        if (nodeAt) log::Line("player: a PlayerMove_G holds its character's Node_Z at +0x%X", nodeAt);
        else log::Line("player: no PlayerMove_G holds a Node_Z, so first person has no character to put the eye in");
    }
    {
        std::lock_guard<std::mutex> hold(lock_);
        // A load or a character gone while this ran: what it found may be freed, and the search asked for then stands.
        if (generation != searchGeneration_) return;
        moves_ = found;
        // Asked for while this ran, from frames that saw nothing found yet.
        searchAsked_ = false;
        if (found.empty())
            missing_ = hits.empty() ? (search.unread ? "no PlayerMove_G is in the parts of the game's heap that could be looked in"
                                                     : "no PlayerMove_G is in the game's heap")
                                    : "no PlayerMove_G in the game's heap leads to a state machine in a state";
    }
    if (moved || found.size() != lastFound_)
        log::Line("player: %zu characters the player can move found (%zu places hold PlayerMove_G's vtable) in %.0f MB of the game's heap, in %llu ms",
                  found.size(), hits.size(), read / 1048576.0, GetTickCount64() - started);
    lastFound_ = found.size();
}

void Player::Run() {
    try {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        std::uint64_t searched = 0;
        bool first = true;
        for (;;) {
            bool due;
            {
                std::lock_guard<std::mutex> hold(lock_);
                due = searchAsked_ && (first || GetTickCount64() - searched >= kSearchAgainMs);
                if (due) searchAsked_ = false;
            }
            if (due) {
                first = false;
                searched = GetTickCount64();
                Search();
            }
            std::this_thread::sleep_for(kTick);
        }
    } catch (const std::exception& e) {
        log::Line("FATAL: player: the search for the player's character stopped, so the pose is held for the rest of the session: %s",
                  e.what());
        std::lock_guard<std::mutex> hold(lock_);
        moves_.clear();
        stopped_ = true;
        missing_ = std::string("the search for the player's character stopped (") + e.what() + "), so the pose is held for the rest of the session";
    }
}

void Player::SearchAgain(const std::string& why) {
    std::lock_guard<std::mutex> hold(lock_);
    moves_.clear();
    if (!stopped_) missing_ = why;
    searchAsked_ = true;
    ++searchGeneration_;
}

std::string_view Player::State(std::string& why) {
    {
        std::lock_guard<std::mutex> hold(lock_);
        if (moves_.empty()) {
            searchAsked_ = true;
            why = missing_;
            drawNode_ = 0;
            return {};
        }
        drawMoves_ = moves_;
    }
    drawStates_.clear();
    bool gone = false;
    for (const Move& m : drawMoves_) {
        const bool live = Live(m);
        gone = gone || !live;
        drawStates_.push_back(live ? StateOf(m.machine, drawNames_) : std::string_view());
    }
    if (gone) {
        SearchAgain("a character the player could move has gone, and they are looked for again");
        lastMoved_ = {};
        drawNode_ = 0;
        return Moved(drawStates_, why);
    }
    // A machine between states reads none for a frame: the state before it and its node stand.
    if (std::find(drawStates_.begin(), drawStates_.end(), std::string_view()) != drawStates_.end() && !lastMoved_.empty()) return lastMoved_;
    lastMoved_ = Moved(drawStates_, why);
    drawNode_ = 0;
    if (!lastMoved_.empty() && lastMoved_ != kInactive)
        for (std::size_t i = 0; i < drawStates_.size(); ++i)
            if (drawStates_[i] == lastMoved_ && nodeInMove_) drawNode_ = game::Read<std::uintptr_t>(drawMoves_[i].move + nodeInMove_).value_or(0);
    return lastMoved_;
}

}  // namespace uht::asobo::player
