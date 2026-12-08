// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "telemetry.h"

#include <Windows.h>

#include <cameraunlock/logging/file_log.h>

namespace uht::kunos::telemetry {
namespace {

namespace log = ::cameraunlock::logging;

constexpr char kPage[] = "Local\\acevo_pmf_graphics";
constexpr ULONGLONG kRetryMs = 1000;

struct PageHeader {
    int packetId;
    int status;
};

const volatile PageHeader* g_header = nullptr;
ULONGLONG g_nextTry = 0;

void TryMap() {
    const ULONGLONG now = GetTickCount64();
    if (now < g_nextTry) return;
    g_nextTry = now + kRetryMs;
    HANDLE mapping = OpenFileMappingA(FILE_MAP_READ, FALSE, kPage);
    if (mapping == nullptr) return;
    void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, sizeof(PageHeader));
    const DWORD error = GetLastError();
    // The view keeps the section alive, and it is read for the rest of the process.
    CloseHandle(mapping);
    if (view == nullptr) {
        static bool said = false;
        if (!said) {
            said = true;
            log::Line("telemetry: %s opened but did not map (error %lu); trying again each second", kPage, error);
        }
        return;
    }
    g_header = static_cast<const volatile PageHeader*>(view);
    log::Line("telemetry: %s mapped; the pose follows the session state", kPage);
}

}  // namespace

Status FromRaw(int raw) {
    switch (raw) {
        case 0: return Status::Off;
        case 1: return Status::Replay;
        case 2: return Status::Live;
        case 3: return Status::Paused;
        default: return Status::Other;
    }
}

const char* Name(Status s) {
    switch (s) {
        case Status::NoPage: return "no telemetry page yet";
        case Status::Off: return "no session";
        case Status::Replay: return "replay";
        case Status::Live: return "live";
        case Status::Paused: return "paused";
        case Status::Other: break;
    }
    return "a session status this backend does not know";
}

std::string HeldBy(Status s) {
    switch (s) {
        case Status::NoPage:
        case Status::Replay:
        case Status::Live: return {};
        case Status::Off: return "no session is running";
        case Status::Paused: return "the session is paused";
        case Status::Other: break;
    }
    return "the session status is one this backend does not know";
}

Status Read() {
    if (g_header == nullptr) {
        TryMap();
        if (g_header == nullptr) return Status::NoPage;
    }
    return FromRaw(g_header->status);
}

}  // namespace uht::kunos::telemetry
