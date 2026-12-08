// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// volition_scan <exe>: what the backend's discovery finds in a Volition game's
// executable of this build's architecture, read from the file.
#include <Windows.h>

#include <cstdio>
#include <exception>
#include <stdexcept>
#include <string>

#include "discover.h"

int main(int argc, char** argv) {
    if (argc != 2) {
        std::printf("usage: volition_scan <exe>\n");
        return 2;
    }
    try {
        const HMODULE module = LoadLibraryExA(argv[1], nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE);
        if (!module) throw std::runtime_error(std::string("could not map ") + argv[1]);
        // An image resource maps with the low bits of its handle set.
        const uht::volition::Image image(reinterpret_cast<std::uintptr_t>(module) & ~std::uintptr_t{3}, false);
        const auto rva = [&](uht::source::Va va) { return uht::source::Hex(va - image.Base()); };
        const uht::volition::Camera camera = uht::volition::FindCamera(image);
        std::printf("camera: position %s, rows %s (0x%X apart), FOV %s\n", rva(camera.position).c_str(), rva(camera.right).c_str(), camera.rowBytes,
                    rva(camera.fov).c_str());
        const uht::volition::Reticle r = uht::volition::FindReticle(image);
        std::printf("reticle: update %s..%s, offset getters %s %s, screen %s %s, y converter %s (returning to %s)\n", rva(r.update).c_str(),
                    rva(r.updateEnd).c_str(), rva(r.offsetX).c_str(), rva(r.offsetY).c_str(), rva(r.width).c_str(), rva(r.height).c_str(),
                    rva(r.convertY).c_str(), rva(r.convertYReturn).c_str());
        const uht::volition::Scene scene = uht::volition::FindScene(image, camera);
        if (scene.viewCopy) std::printf("view copy %s, called by", rva(scene.viewCopy).c_str());
        else std::printf("view setups");
        for (uht::source::Va s : scene.setups) std::printf(" %s", rva(s).c_str());
        std::printf("\n");
        const uht::volition::Play play = uht::volition::FindPlay(image, r);
        std::printf("play: cutscene state %s, playing %s, exiting %s, local player %s, dead check %s\n", rva(play.cutsceneState).c_str(),
                    rva(play.cutscenePlaying).c_str(), rva(play.cutsceneExiting).c_str(), rva(play.localPlayer).c_str(),
                    rva(play.characterDead).c_str());
    } catch (const std::exception& e) {
        std::printf("discovery failed: %s\n", e.what());
        return 1;
    }
    return 0;
}
