// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#ifndef UHT_DEV_INPUT
#error "view_dev.h is for the dev build only"
#endif

#include <Windows.h>

#include <string>

// What the dev build adds to the view for the rig: a census of the camera
// shaped uploads, and the knobs file it switches the backend with.
namespace uht::criterion::view_dev {

// Counts one four-register block uploaded to `reg` in `frame`, a projection
// or a packed transform, and names each kind once per register in the log, so
// the rig sees what a scene sends.
void NoteUpload(const float* p, unsigned reg, unsigned frame);

// The rig's knobs (UniversalHeadTracking.dev.txt beside the backend), lines of
// `name value`, read again when the file changes.
class Knobs {
public:
    Knobs();
    void ReadIfChanged();

private:
    std::wstring path_;
    FILETIME time_{};
};

}  // namespace uht::criterion::view_dev
