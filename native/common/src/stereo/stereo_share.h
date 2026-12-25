// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstddef>
#include <cstdint>

// The picture HeadStart's app shows in a headset (crates/headstart-headset), handed over by name so
// that neither SteamVR nor an OpenXR runtime is ever loaded in a game. Version 1 is a picture for a
// screen in front of the player. Version 3 is written while the player stands inside the game
// (vr/vr_view.h), and says as well what the picture was drawn from; the table at the top of
// crates/headstart-headset/src/vr/share.rs has it.
namespace uht::stereo {

// What `Local\HeadStart.Stereo.<the game's process id>` holds.
struct SharedPicture {
    static constexpr std::uint32_t kMagic = 0x33545348;  // "HST3"
    static constexpr std::uint32_t kVersion = 1;
    static constexpr std::uint32_t kInsideVersion = 3;
    std::uint32_t magic;
    std::uint32_t version;
    std::uint32_t sequence;  // odd while the rest is being written
    std::uint32_t width;     // of both eyes together
    std::uint32_t height;
    std::uint32_t viewVersion;  // of vr::ViewBlock that this HeadStart reads; 0 until TellViewVersion. Not under `sequence`
    std::uint64_t handle;    // IDXGIResource::GetSharedHandle's; 0 while there is no picture
    std::uint64_t frames;    // counts up as each is shown
    std::uint64_t hudId;     // of the View the HUD was laid out by; nothing in version 1
    // Version 1 ends here.
    std::uint64_t id;      // of the View it was drawn from; 0 for a flat picture
    float fov[2][4];       // the left eye's angles to the left, right, up and down, then the right eye's
    std::uint64_t hud;     // the HUD's shared handle; 0 for none
    std::uint32_t hudWidth;
    std::uint32_t hudHeight;
};
static_assert(sizeof(SharedPicture) == 104 && offsetof(SharedPicture, viewVersion) == 20 && offsetof(SharedPicture, hudId) == 40 && offsetof(SharedPicture, id) == 48 && offsetof(SharedPicture, hud) == 88);

// What version 3 says of a picture beyond its size.
struct Inside {
    std::uint64_t id = 0, hudId = 0;
    float fov[2][4]{};
    HANDLE hud = nullptr;
    std::uint32_t hudWidth = 0, hudHeight = 0;
};

// Says in the block of `process` which version of the View this HeadStart reads, and makes the block where there is
// none yet, so that an app that writes another can tell the player to restart the game. It is said for as long as the
// handle that is answered is open. Null when Windows refuses the block.
HANDLE TellViewVersion(DWORD process, std::uint32_t version);

class PictureShare {
public:
    // Throws std::runtime_error when Windows refuses the mapping.
    PictureShare();
    ~PictureShare();
    PictureShare(const PictureShare&) = delete;
    PictureShare& operator=(const PictureShare&) = delete;

    // One frame of the picture behind `handle`, in version 1.
    void Shown(HANDLE handle, std::uint32_t width, std::uint32_t height);
    // The same in version 3, with a full fence after it.
    void Shown(HANDLE handle, std::uint32_t width, std::uint32_t height, const Inside& inside);
    // No picture from here on, and version 1.
    void None();

private:
    void Write(std::uint32_t version, std::uint64_t handle, std::uint32_t width, std::uint32_t height, std::uint64_t frames, const Inside& inside);
    HANDLE mapping_ = nullptr;
    SharedPicture* to_ = nullptr;
};

}  // namespace uht::stereo
