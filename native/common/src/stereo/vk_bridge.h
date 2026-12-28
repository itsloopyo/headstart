// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d11.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>

#include "vk_min.h"

namespace uht::stereo {

// An image of the game's: 2D, one sample, 8 bits a colour in the order RGBA, in the GENERAL layout before and after. Its
// first row is the bottom one. A picture of Direct3D's has the top one first, so each is turned over on the way.
struct VkPicture {
    vk::Object image = 0;
    int width = 0, height = 0;
    std::uint32_t format = 0;
};

// The game's window, for a frame whose own pictures are for a headset: `part` of the left eye (left, top, right, bottom)
// is drawn all over it, counted from the top.
struct VkWindow {
    VkPicture to;
    int part[4]{};
};

// The game's device, and the family of the queue its pictures are drawn on.
struct VkGame {
    vk::Handle instance = nullptr, card = nullptr, device = nullptr;
    std::uint32_t family = 0;
    // vkGetInstanceProcAddr of the loader the game uses.
    vk::Proc(APIENTRY* find)(vk::Handle, const char*) = nullptr;
};

// What the game handed over is no picture that can be read. The next one may be.
struct NoVkPicture : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Takes the pictures of a Vulkan game to a Direct3D 11 device of our own on the same graphics card, and one back. The
// textures and the two fences are Direct3D's, opened by the game's device. Nothing here is given to the game's queue:
// each step answers a command buffer that the caller has the game submit, with the semaphores it goes with.
//
// No call waits. A frame whose pictures would have to be waited for is left out. The game's queue waits for Direct3D in
// one place, for the picture that comes back, and is let go kMostMs after it has come there
// itself, whatever Direct3D does. One thread's.
class BridgeVk {
public:
    static constexpr int kMostMs = 250;

    // What the game is to submit after all it has drawn into the pictures.
    struct Work {
        vk::Handle commands = nullptr;
        // 0 for none.
        vk::Object waits = 0;
        std::uint64_t waitsFor = 0;
        vk::Object signals = 0;
        std::uint64_t signalsWith = 0;
    };

    // Throws std::runtime_error saying, for a player, what the driver or the game's device lacks.
    explicit BridgeVk(const VkGame& game);
    // Lets go of what the card has finished with. Where it does not come to that in time, it is left to the process.
    ~BridgeVk();
    BridgeVk(const BridgeVk&) = delete;
    BridgeVk& operator=(const BridgeVk&) = delete;

    bool On(vk::Handle device) const;
    ID3D11Device* Device() const;
    ID3D11DeviceContext* Context() const;

    // Both eyes, of one size, side by side in one picture, and the screen. Without `eyes` only the screen. Nothing while
    // all the pictures are still in use. `window` and `glass`, what is seen in the glass a player looks through, are only
    // for a frame with eyes. Throws NoVkPicture, and std::runtime_error for what is wrong for good.
    std::optional<Work> Take(const VkPicture* eyes, const VkPicture& screen, const VkWindow* window = nullptr, const VkPicture* glass = nullptr);
    // The work Take answered has been submitted: what Direct3D is told to do from here on comes after it. The pictures
    // are its own until Done.
    void Taken();
    ID3D11Texture2D* Eyes() const;
    ID3D11Texture2D* Screen() const;
    // Null in a frame without it.
    ID3D11Texture2D* Glass() const;
    // What Direct3D draws for Back, of the screen's size.
    ID3D11Texture2D* Packed();
    // Direct3D has been told all it is to do with them.
    void Done();
    // After Done: Packed goes into `to`, of its size.
    Work Back(const VkPicture& to);
    // Throws once the game's queue had to be let go without the picture.
    void Check() const;

private:
    struct Parts;
    std::unique_ptr<Parts> parts_;
};

}  // namespace uht::stereo
