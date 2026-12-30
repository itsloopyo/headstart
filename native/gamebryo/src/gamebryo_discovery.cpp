// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "gamebryo_discovery.h"

#include "discovery_steps.h"

namespace uht::gamebryo {

using namespace discovery;

bool Discover(const uint8_t* mappedImage, size_t size, uint32_t imageBase, const Request& request,
              Bindings& output, std::string& diagnostic) {
    output = {};
    diagnostic.clear();
    try {
        Image image(mappedImage, size, imageBase);
        Bindings result;
        result.addr.timeDateStamp = image.fingerprint[0];
        result.addr.sizeOfImage = image.fingerprint[1];
        result.addr.checkSum = image.fingerprint[2];
        DiscoverCommands(image, result, request);
        DiscoverMenus(image, result, request);
        DiscoverCamera(image, result);
        DiscoverRenderPasses(image, result);
        DiscoverConsole(image, result);
        DiscoverReticle(image, result);
        DiscoverRig(image, result);
        DiscoverShownBody(image, result);
        if (request.head) DiscoverThirdPersonRoot(image, result);
        DiscoverGameplay(image, result);
        DiscoverAimPick(image, result);
        DiscoverCollisionFilter(image, result);
        DiscoverRayQuery(image, result);
        ValidateCallContracts(image, result);
        // 3D and VR alone need it, and head tracking goes on without.
        try {
            DiscoverFrame(image, result);
        } catch (const std::runtime_error& error) {
            result.noRenderFrame = error.what();
        }
        try {
            DiscoverSeenRooms(image, result);
        } catch (const std::runtime_error& error) {
            result.noSeenRooms = error.what();
        }
        output = std::move(result);
        return true;
    } catch (const std::runtime_error& error) {
        diagnostic = error.what();
        return false;
    }
}

}  // namespace uht::gamebryo
