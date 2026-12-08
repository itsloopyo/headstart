// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "classes.h"
#include "discover.h"

// The character the player moves, and the state it is in. Each character
// the player can move has a PlayerMove_G, which holds the character's
// CreaturesStatesMachine_G, which holds its current state as an object of a
// CS_Class_* class (CS_Class_RUN, CS_Class_DEAD). The ones the player is not
// moving sit in CS_Class_INACTIVE.
//
// The game keeps no global that leads to them, so a thread of the backend's
// finds the PlayerMove_G objects by their vtable in the game's heap, and the
// fields that lead on by the classes of what they point to. It looks when the
// view asks: after a load, and while none is found.
namespace uht::asobo::player {

// The undecorated state names the pose is held in.
inline const std::string kInactive = "CS_Class_INACTIVE", kCutsceneWait = "CS_Class_WAITRTC";
inline const std::vector<std::string> kDeath = {"CS_Class_PLAYERDEATH", "CS_Class_DEAD", "CS_Class_DEATHBYEXPLOSION", "CS_Class_DEATHBYRATS",
                                                "CS_Class_WAITREBIRTH"};

// What the states of the characters found say: the state of the one the
// player moves, kInactive when every one is inactive, or "" with `why` when
// that is not known. A view of one of `states` or of kInactive.
std::string_view Moved(const std::vector<std::string_view>& states, std::string& why);

// Why the pose is held for the player's character in `state`, or "". A state of ""
// (no character read, for the reason `unread`) holds it too.
std::string HeldFor(std::string_view state, const std::string& unread);

class Player {
public:
    // Checks each held state is a class of the game's, and starts the thread
    // that looks for the characters. The backend keeps the Player for the
    // life of the game, so the thread never ends.
    // `nodeVtable`: Node_Z's vtable, to also find the moved character's
    // Node_Z for Node(); 0 not to.
    Player(const cameraunlock::memory::pe::Image& image, const cameraunlock::memory::pe::Rtti& rtti, std::uint32_t nodeVtable);

    // The state of the character the player moves (Moved), with `why` when
    // it is "". Good for the life of the Player. Called on the drawing thread only.
    std::string_view State(std::string& why);
    // The Node_Z the character the player moves is drawn through, as of the
    // last State() that named a state other than kInactive; 0 otherwise, and
    // always 0 for a Player made without a `nodeVtable`.
    // Called on the drawing thread only.
    std::uintptr_t Node() const { return drawNode_; }
    // Has the thread drop what it found and look again, `why` saying why
    // until it finds them: after a load, which lets the characters go and
    // makes new ones, or when one of them has gone.
    void SearchAgain(const std::string& why);

private:
    struct Move {
        std::uintptr_t move = 0, machine = 0;
    };
    void Run();
    void Search();
    bool Live(const Move& m) const;
    // Good for the life of `names`.
    std::string_view StateOf(std::uintptr_t machine, classes::Names& names) const;

    std::uint32_t moveVtable_ = 0, machineVtable_ = 0, nodeVtable_ = 0;
    // Where each was found: the machine's place in a PlayerMove_G and the
    // current state's in the machine. The game's layout, the same for each.
    std::atomic<std::uint32_t> machineInMove_{0}, stateInMachine_{0};
    // The character's Node_Z in a PlayerMove_G, by the same vote.
    std::atomic<std::uint32_t> nodeInMove_{0};

    mutable std::mutex lock_;
    std::vector<Move> moves_;
    std::string missing_ = "the player's characters are not looked for yet";
    bool searchAsked_ = false;
    // The search thread has stopped for good, and missing_ says why.
    bool stopped_ = false;
    // Counts SearchAgain calls, so a scan that began before one is not kept.
    std::uint64_t searchGeneration_ = 0;
    // How many characters the last search found, on the search's thread: it logs when that changes.
    std::size_t lastFound_ = static_cast<std::size_t>(-1);
    // On the drawing thread: the state last read with every character in one,
    // and the characters and their states, kept to be refilled each frame.
    std::string_view lastMoved_;
    std::uintptr_t drawNode_ = 0;
    std::vector<Move> drawMoves_;
    std::vector<std::string_view> drawStates_;
    classes::Names drawNames_, searchNames_;
    std::thread thread_;
};

}  // namespace uht::asobo::player
