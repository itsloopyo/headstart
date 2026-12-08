// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <chrono>
#include <cstddef>

#include "discovery.h"
#include "registrations.h"

// Discovery in the running game, from the script API listing the game writes
// for it. The engine writes this listing to hps_api.hps when its debug setting
// GenerateScriptAPI is on. Not every game ships the file, so the engine is asked
// to write it to a temporary file. Headstart's auto mode can load the backend while
// the game is still starting up. The engine opens its window and runs the game's
// start-up in one function, so on one thread, and the writer runs on that thread
// between two of the messages it takes, so never at the same time as the
// start-up's own code. That thread can take messages part way through its
// start-up, so the listing is taken until discovery finds all it needs in it and
// two listings a second apart are the same.
namespace uht::hpl3 {

struct LiveDiscovery {
    Registry registry;
    Result result;  // found
    std::size_t listingBytes = 0;
};

// Throws once `timeout` passes without a settled listing, after logging the
// last discovery's notes and what it was waiting for. `self` is the backend's
// own module, which the window hook runs from.
LiveDiscovery DiscoverFromListing(HMODULE self, const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code,
                                  const ListingWriter& writer, const RegistrationScan& scan, std::chrono::seconds timeout);

}  // namespace uht::hpl3
