// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "online_guard.h"

#include <Windows.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <thread>

#include <cameraunlock/logging/file_log.h>

namespace uht::rage::online {
namespace {

namespace log = cameraunlock::logging;

constexpr auto kPollEvery = std::chrono::milliseconds(250);

std::atomic<bool> g_tripped{false};

struct WatchArgs {
    Guard guard;
    Trip trip;
};

DWORD WINAPI WatchThread(LPVOID param) {
    const std::unique_ptr<WatchArgs> args(static_cast<WatchArgs*>(param));
    std::string why;
    while ((why = args->guard.Online()).empty()) std::this_thread::sleep_for(kPollEvery);
    g_tripped = true;
#ifdef UHT_DEV_INPUT
    log::Line("online: %s reads true; this dev build ends the game so a test game never plays online", why.c_str());
    TerminateProcess(GetCurrentProcess(), 0xDEAD);
#else
    args->trip(why);
#endif
    return 0;
}

}  // namespace

std::string Guard::Online() const {
    for (const auto& [name, handler] : natives)
        if ((read(handler) & 0xFF) != 0) return name;
    return {};
}

bool Tripped() { return g_tripped; }

void Watch(Guard guard, Trip trip) {
    auto args = std::make_unique<WatchArgs>(WatchArgs{std::move(guard), trip});
    HANDLE thread = CreateThread(nullptr, 0, WatchThread, args.get(), 0, nullptr);
    if (!thread) throw std::runtime_error("the online guard's thread did not start");
    args.release();
    CloseHandle(thread);
}

}  // namespace uht::rage::online
