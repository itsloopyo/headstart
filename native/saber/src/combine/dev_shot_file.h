// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>

// Dev builds only (UHT_DEV_INPUT): what the Direct3D 9 and DXGI frame savers
// share. Each new number written to Shot.txt beside the DLL asks for the next
// presented frame, saved as Shot-<n>.bmp there.
namespace uht::saber::combine::dev {

class ShotRequests {
public:
    // Reads requests from beside the DLL.
    void Start();
    bool Asked() const;
    // Called on every Present; every tenth reads Shot.txt. The file to save the
    // frame to when it holds a new number. What it holds at the first read is
    // not a request.
    std::optional<std::wstring> Poll();

private:
    std::wstring dir_;
    long seen_ = -1;
    unsigned frames_ = 0;
};

// Saves `width` x `height` four-byte pixels, `pitch` bytes a row, as a 24-bit
// BMP. Each pixel is blue, green, red when `bgr`, else red, green, blue. Logs
// and returns false when the file cannot be written.
bool WriteBmp(const std::wstring& path, const std::uint8_t* pixels, unsigned pitch, unsigned width, unsigned height,
              bool bgr);

// Hooks a Present at `target`. Logs and returns false when it cannot.
bool HookPresent(void* target, void* detour, void** original);

}  // namespace uht::saber::combine::dev
