// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dev_input.h"

#include <stdexcept>

#include <cameraunlock/logging/file_log.h>

#define CAMERAUNLOCK_ISOLATED_INPUT_IMPLEMENTATION
#include <cameraunlock/dev/isolated_input.h>

namespace uht::dev {

void StartIsolatedInputIfAsked(const std::wstring& dir) {
    const std::wstring commandFile = dir + L"\\CameraUnlockInput.txt";
    if (GetFileAttributesW(commandFile.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    if (!cameraunlock::dev::StartIsolatedInput(commandFile,
                                               [](const char* text) { cameraunlock::logging::Line("input: %s", text); }))
        throw std::runtime_error("isolated input was asked for and could not be installed");
}

void LetGameMoveScriptedCursor() { cameraunlock::dev::LetGameMoveScriptedCursor(true); }

}  // namespace uht::dev
