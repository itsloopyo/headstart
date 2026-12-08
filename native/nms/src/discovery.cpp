// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery.h"

#include <map>

#include "discovery_parts.h"

namespace uht::nms {

Resolution Resolve(const Image& img) {
    using namespace discover;
    Resolution out;
    if (!img.Is64()) {
        out.why = "image: not an x64 image";
        return out;
    }
    if (img.Exceptions().size == 0 || img.Exceptions().size % 12) {
        out.why = "image: bad exception directory";
        return out;
    }
    Resolved r;
    std::map<int, Cameras> live;
    if (!FindLiveAccessors(img, live, out.why)) return out;
    std::uint32_t helper = 0;
    if (!FindProjectionHelper(img, live, r, helper, out.why)) return out;
    const std::vector<Chunk> chunks = Chunks(img);
    ConfirmFovField(img, chunks, r);
    int liveSlot = -1;
    if (!FindManager(img, chunks, helper, live, liveSlot, r, out.why)) return out;
    if (!FindCommits(img, chunks, r, out.why)) return out;
    FindMenuPage(img, r);
    FindPlayers(img, r);
    FindShip(img, r);
    FindStates(img, r);
    FindStateSlot(img, chunks, r);
    FindRenderSize(img, chunks, helper, r);
    FindCrosshair(img, chunks, r);
    FindTorch(img, chunks, r);
    FindWalking(img, chunks, r);
    FindCullView(img, chunks, r);
    r.notes.insert(r.notes.begin(), Format("discovery: live camera slot %d, cameras at manager +0x%X / +0x%X (selector +0x%X)", liveSlot,
                                           r.cameras.first, r.cameras.second, r.cameras.selector));
    out.found = std::move(r);
    return out;
}

}  // namespace uht::nms
