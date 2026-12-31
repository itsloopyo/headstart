// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_sites.h"

#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace uht::red::stereo_sites {
namespace {

int Digit(char c) { return c >= '0' && c <= '9' ? c - '0' : c - 'A' + 10; }

// What the four bytes at `at`, the last of an instruction but for `after` more, point to.
std::uint32_t Relative(const image::Image& image, std::uint32_t at, std::uint32_t after = 0) {
    std::int32_t d;
    std::memcpy(&d, image.At(at), sizeof d);
    return at + 4 + after + static_cast<std::uint32_t>(d);
}

std::uint32_t Place(const image::Image& image) {
    return Relative(image, Only(image, "8D 54 24 20 F3 44 0F 2C C0 41 2B C0 4C 8D 47 10 89 44 24 28 E8 ? ? ? ?", "what places the left eye") + 21);
}

}  // namespace

std::uint32_t Only(const image::Image& image, std::string_view shape, const char* what) {
    std::vector<int> bytes;
    for (std::size_t i = 0; i < shape.size(); ++i) {
        if (shape[i] == ' ') continue;
        if (shape[i] == '?') bytes.push_back(-1);
        else bytes.push_back(Digit(shape[i]) * 16 + Digit(shape[i + 1])), ++i;
    }
    const image::Section& text = image.Text();
    std::optional<std::uint32_t> found;
    const std::uint8_t* from = image.At(text.rva);
    const std::uint8_t* const end = from + text.size;
    while (static_cast<std::size_t>(end - from) >= bytes.size()) {
        from = static_cast<const std::uint8_t*>(std::memchr(from, bytes[0], static_cast<std::size_t>(end - from) - bytes.size() + 1));
        if (!from) break;
        std::size_t i = 1;
        while (i < bytes.size() && (bytes[i] < 0 || from[i] == bytes[i])) ++i;
        if (i == bytes.size()) {
            if (found) throw std::runtime_error(std::string("more than one place looks like ") + what);
            found = text.rva + static_cast<std::uint32_t>(from - image.At(text.rva));
        }
        ++from;
    }
    if (!found) throw std::runtime_error(std::string("nothing in the game looks like ") + what);
    return *found;
}

Foliage FindFoliage(const image::Image& image) {
    Foliage f;
    f.place = Place(image);
    f.told = Only(image, "FF 90 E8 02 00 00 80 BB F3 01 00 00 00 75 ? 48 8D 54 24 20 48 8B CB E8", "where the foliage asks for a camera") + 6;
    return f;
}

std::uint32_t FindCullPair(const image::Image& image) {
    return Only(image, "40 53 48 83 EC 60 F3 0F 10 41 20 48 8B D9 F3 0F 59 05 ? ? ? ? 0F 29 74 24 50 F3 0F 10 B1 C4 03 00 00", "what makes one camera of both eyes");
}

std::uint32_t FindStillMoved(const image::Image& image) {
    // The last of the matrix stored, after the two sides of the lens.
    return Only(image, "F3 41 0F 10 86 C8 03 00 00 0F C6 EB DD F3 0F 11 45 24 F3 0F 11 4D 28 0F 29 55 E0 0F 29 65 F0 0F 29 6D 10 48 85 F6", "what works out how far still things moved") + 35;
}

std::uint32_t FindShaded(const image::Image& image) {
    const char* what = "what darkens corners and creases";
    // The frame's lens is put at rsp + 0x30, and a frame with one eye goes on from there. One with two sets the number at rbp + 0x14
    // and puts the left eye's lens at rbp - 0x10 and the right's at rbp.
    const std::uint32_t frames = Only(image,
                                      "F3 0F 11 4C 24 34 0F 28 CE F3 0F 11 44 24 30 F3 0F 10 83 28 03 00 00 F3 0F 5E CA F3 0F 5E C2 F3 0F 59 8B 18 03 00 00 "
                                      "F3 0F 11 44 24 38 F3 0F 11 4C 24 3C 0F 85",
                                      what);
    const std::uint32_t two = Only(image, "C7 45 14 01 00 00 00 74 07 48 8B 93 D0 03 00 00", what);
    const std::uint32_t left = Only(image, "F3 0F 11 4D F4 0F 28 CE F3 0F 11 45 F0", what);
    const std::uint32_t right = Only(image, "F3 0F 11 45 00 F3 0F 10 85 C8 04 00 00 F3 0F 11 4D 04", what);
    const std::uint32_t told = Only(image, "F6 05 ? ? ? ? 01 75 15 49 8B 0E 48 8B 01 FF 50 20 41 B0 12 83 B8 A4 0F 00 00 04 75 03 41 B0 11 48 8D 95 A0 00 00 00 49 8B CE E8", what);
    if (Relative(image, frames + 53) != told || !(frames < two && two < left && left < right && right < told))
        throw std::runtime_error(std::string(what) + " is not made as it was");
    return told;
}

std::array<Asked, 2> FrameGeneration(const image::Image& image) {
    // Each shape starts with a compare, and the short jump `jump` bytes on is taken when it is not to run.
    const auto asked = [&](std::string_view shape, std::uint32_t jump, const char* what) {
        const std::uint32_t at = Only(image, shape, what);
        return Asked{at, at + jump + 2 + *image.At(at + jump + 1)};
    };
    return {asked("44 38 B3 0C 04 00 00 74 ? 44 38 B3 F2 01 00 00 74 ? 0F B6 83 0E 04 00 00", 7, "where NVIDIA's frame generation is told what to do"),
            asked("80 B8 61 0F 00 00 00 75 ? 40 B6 01 EB 03 40 32 F6", 7, "where Intel's frame generation is told what to do")};
}

Sites Find(const image::Image& image) {
    Sites s;
    // cmp [overridden], 0; movzx ecx, [the player's]; movzx eax, [stereo]; cmovne ecx, eax; test cl, cl; je; then the
    // holder of that software's object at renderer + 0x4680, and the object at + 0x10 of it.
    const std::uint32_t asks = Only(image,
                                    "80 3D ? ? ? ? 00 0F B6 0D ? ? ? ? 0F B6 05 ? ? ? ? 0F 45 C8 84 C9 74 25 49 8B 8C 24 80 46 00 00 48 85 C9 74 18 48 8B "
                                    "49 10 48 85 C9 74 0F 48 8B 01 FF 50 ? 84 C0 74 05 40 B5 01",
                                    "where the frame asks for a 3D screen");
    s.overridden = Relative(image, asks + 2, 1);
    s.stereo = Relative(image, asks + 17);
    s.asksScreen = asks + 28;
    s.screenYes = asks + 60;

    s.asksEyes = Only(image, "48 8B 05 ? ? ? ? 48 8D 54 24 50 45 33 C0 48 8B 98 80 46 00 00 48 8B 4B 10 48 8B 01 FF 50 ? 48 8B 4B 10 48 8D 54 24 50",
                      "where the frame asks for the eyes");
    s.renderer = Relative(image, s.asksEyes + 3);
    s.eyesTold = Only(image, "48 8B 0D ? ? ? ? F3 0F 10 B5 10 09 00 00 F3 44 0F 10 8D 14 09 00 00 48 8B 01 FF 90", "where the eyes are known");
    if (s.eyesTold <= s.asksEyes || s.eyesTold - s.asksEyes > 0x200)
        throw std::runtime_error("the frame does not go on with the eyes after it asks for them");

    s.keepsFrame = Relative(image, Only(image, "4D 85 FF 0F 84 ? ? ? ? 80 3D ? ? ? ? 00 0F 85 ? ? ? ? F6 42 30 01", "where the frame is handed to the 3D screen") + 11, 1);
    s.viewBits = Only(image, "4C 89 4C 24 20 48 89 4C 24 08 56 57 41 54 41 57 48 83 EC 78 0F 57 C0 49 8B F0 0F 11 02 49 8B 80 C0 25 00 00",
                      "what a view is drawn with");

    s.frames = FrameGeneration(image);
    // Which one the output is to have is a byte at + 0xCD of it, compared with the one it has.
    Only(image, "0F B6 83 CD 00 00 00 0F B6 8B 36 01 00 00 3A C1", "where the output is given its frame generation");

    s.eyePair = Only(image, "48 8B C4 48 89 58 08 48 89 68 10 48 89 70 18 57 48 81 EC A0 00 00 00 0F 29 70 E8 48 8B F2 F3 0F 10 35 ? ? ? ? 48 8B F9 0F 29 78 D8",
                     "what makes a camera's eyes");
    s.update = Relative(image, Only(image, "C6 80 98 03 00 00 01 E8 ? ? ? ?", "what makes the left eye") + 8);
    s.place = Place(image);

    s.hudAsks = Only(image, "48 C1 E8 22 41 84 C7 0F 84 ? ? ? ? 89 8D 80 00 00 00 44 8B C1 8B FE C7 44 24 20 03 00 00 00 D1 EF", "where the HUD is drawn for each eye");
    s.hudOnce = Relative(image, s.hudAsks + 9);
    s.hudDone = Only(image, "48 8B 15 ? ? ? ? 48 8D 8D 80 01 00 00 48 8B 92 A0 00 00 00 E8", "where the HUD is drawn");
    if (s.hudDone <= s.hudOnce || s.hudDone - s.hudOnce > 0x400) throw std::runtime_error("the HUD is not drawn right after it is asked for whom");
    // How the same step clears the HUD's picture: a table of textures 0xB0 long, its view at + 0x2F218 or + 0x2F1F0, and
    // the command list at + 0x30 of the thread's drawing state.
    s.textures = Relative(image,
                          Only(image,
                               "8D 47 FF 48 69 C8 B0 00 00 00 48 8B 05 ? ? ? ? 48 8B 94 01 18 F2 02 00 48 85 D2 74 0D 48 8B 12 48 85 D2 74 05 48 8B 12 EB "
                               "08 48 8B 94 01 F0 F1 02 00 48 8B 4E 30 4C 8D 45 20",
                               "where the HUD's picture is cleared") +
                              13);
    // The texture itself, at + 0x2F1D8 of the same.
    Only(image, "48 83 BE D8 F1 02 00 00 74 ? F6 86 2E F2 02 00 40 75", "where a texture changes its state");

    s.heldLens = Only(image, "48 89 5C 24 08 48 89 7C 24 10 55 48 8D 6C 24 A9 48 81 EC E0 00 00 00 F3 0F 10 11 48 8B DA 0F 2E 52 20 48 8B F9 0F 85",
                      "what gives a camera the lens for what is held");
    // Both the same but for which of the scene's own they call.
    s.onScreen = Only(image, "40 53 48 83 EC 40 F3 41 0F 10 50 08 48 8B DA F2 41 0F 10 18 48 8D 54 24 30 48 8B 49 08 4C 8D 44 24 20 F3 0F 10 0D ? ? ? ? 0F 14 D1 0F 16 DA 48 8B 01 0F 29 5C 24 20 FF 90 D0 02 00 00", "where the interface asks for a place on its picture");
    s.onScreenOfEye = Only(image, "40 53 48 83 EC 40 F3 41 0F 10 50 08 48 8B DA F2 41 0F 10 18 48 8D 54 24 30 48 8B 49 08 4C 8D 44 24 20 F3 0F 10 0D ? ? ? ? 0F 14 D1 0F 16 DA 48 8B 01 0F 29 5C 24 20 FF 90 C8 02 00 00", "where the interface asks for a place in one eye");

    s.outputSize = Only(image, "40 53 41 57 48 81 EC 98 00 00 00 8B 41 38 48 8B D9 FF C8 3D FE FF FF 7F 0F 87", "what applies the picture's size");
    Only(image, "44 8B 43 18 44 8B 8B 8C 00 00 00 4C 89 6C 24 70 45 3B C1", "where the picture's size is compared");
    s.windowAsks = Only(image, "44 8B 9F 8C 00 00 00 44 8B 97 90 00 00 00 46 8D 34 02 41 8D 34 09 3C 02", "where the window's size is asked");
    s.windowTold = s.windowAsks + 14;
    return s;
}

}  // namespace uht::red::stereo_sites
