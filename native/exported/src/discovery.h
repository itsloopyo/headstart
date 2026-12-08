// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "game.h"

// What Bind finds in the game's code and RTTI rather than its export table:
// the profile's [[symbol]] and [[member]] rows, and what copy() and
// instance() read. Each answer that is not exactly one is Undiscovered.
namespace uht::exported {

namespace note {
// For the bind notes: a number as 0x1A2B, an address as module+0x1A2B.
std::string Hex(std::uint64_t v);
std::string Where(const Game& game, std::uintptr_t at);
std::string Places(const Game& game, const std::vector<std::uintptr_t>& at);
}  // namespace note

// Reading the code is the discovery: what `read` cannot read in this build is
// Undiscovered, named after `what` was looked for.
template <class F>
auto Analyse(const std::string& what, F&& read) -> decltype(read()) {
    try {
        return read();
    } catch (const std::runtime_error& e) {
        throw Undiscovered(what + ": " + e.what());
    }
}

// The profile's [[symbol]] and [[member]] rows, each found in the game's code
// or RTTI the first time something names it, and the exports.
class Discovery {
public:
    Discovery(const profile::Profile& p, const Game& game, const cameraunlock::memory::Memory& mem, std::vector<std::string>& notes)
        : p_(p), game_(game), mem_(mem), notes_(notes) {}

    // A [[symbol]] by its name, else an export by its name. Throws
    // Undiscovered when the [[symbol]] is not found in this build.
    Symbol Named(const std::string& name);
    // The same, refusing a variable and a C export, whose arguments are not known.
    Symbol Function(const std::string& name);
    std::int64_t Member(const std::string& name);

    // What paths bind with; `hookParams` empty outside a hook. `copier` is
    // the hooked function copy() reads, for [[copy]] only.
    Binder MakeBinder(std::vector<Type> hookParams, const Symbol* copier = nullptr);

private:
    template <class T>
    struct Found {
        std::optional<T> value;
        std::string failure;
    };
    // Where a [[symbol]] is, and how it was found, for the note.
    struct Located {
        std::uintptr_t at = 0;
        std::string how;
    };

    template <class T, class F>
    T Resolve(std::map<std::string, Found<T>>& cache, const std::string& key, F&& locate);

    const code::ModuleCode& ModuleFor(const std::string& what, const std::string& name);
    std::vector<std::uintptr_t> StringsIn(const std::string& what, const code::ModuleCode& code, const std::string& text);

    Symbol Locate(const profile::Recipe& r);
    Located LoadingString(const profile::Recipe& r, const std::string& what);
    Located CalledOnMember(const profile::Recipe& r, const std::string& what);
    Located CalledDirectly(const profile::Recipe& r, const std::string& what);
    Located ImportThunk(const profile::Recipe& r, const std::string& what);
    Located VtableSlot(const profile::Recipe& r, const std::string& what);

    std::int64_t Locate(const profile::Member& m);

    const profile::Profile& p_;
    const Game& game_;
    const cameraunlock::memory::Memory& mem_;
    std::vector<std::string>& notes_;
    std::map<std::string, Found<Symbol>> symbols_;
    std::map<std::string, Found<std::int64_t>> members_;
    std::set<std::string> resolving_;
};

}  // namespace uht::exported
