// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstdint>

// The picture HeadStart's app puts on its screen in SteamVR (src-tauri), handed over by name so
// that SteamVR is never loaded in a game.
namespace uht::stereo {

// What `Local\HeadStart.Stereo.<the game's process id>` holds.
struct SharedPicture {
    static constexpr std::uint32_t kMagic = 0x33545348;  // "HST3"
    static constexpr std::uint32_t kVersion = 1;
    std::uint32_t magic;
    std::uint32_t version;
    std::uint32_t sequence;  // odd while the rest is being written
    std::uint32_t width;     // of both eyes together
    std::uint32_t height;
    std::uint32_t unused;
    std::uint64_t handle;    // IDXGIResource::GetSharedHandle's; 0 while there is no picture
    std::uint64_t frames;    // counts up as each is shown
    std::uint64_t unused2;
};
static_assert(sizeof(SharedPicture) == 48);

class PictureShare {
public:
    // Throws std::runtime_error when Windows refuses the mapping.
    PictureShare();
    ~PictureShare();
    PictureShare(const PictureShare&) = delete;
    PictureShare& operator=(const PictureShare&) = delete;

    // One frame of the picture behind `handle`.
    void Shown(HANDLE handle, std::uint32_t width, std::uint32_t height);
    // No picture from here on.
    void None();

private:
    void Write(std::uint64_t handle, std::uint32_t width, std::uint32_t height, std::uint64_t frames);
    HANDLE mapping_ = nullptr;
    SharedPicture* to_ = nullptr;
};

}  // namespace uht::stereo
