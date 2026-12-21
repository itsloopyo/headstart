// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery.h"

#include <map>
#include <string>
#include <vector>

namespace uht::four_a {
namespace {

using shape::Hex;

// A step whose failure leaves only what needs it off, with the reason in the notes.
struct Optional {
    std::string why;
    Fail fail{why};
};

// The Redux games' camera: the eye is required, the projection and the hud are not.
bool ResolveRenderCamera(const Image& img, const Analysis& an, Resolved& r, Fail& fail) {
    r.notes.push_back("discovery: the render camera's update at " + Hex(r.pipeline.viewBuilder) + " reads its position, forward and up at +" +
                      Hex(r.pipeline.cameraPosition) + ", +" + Hex(r.pipeline.cameraForward) + " and +" + Hex(r.pipeline.cameraUp) +
                      " and builds the frustum through " + Hex(r.pipeline.frustumBuild) + " and " + Hex(r.pipeline.frustumFinish));
    if (!FindEyeGetters(img, an, r.pipeline, r.eye, r.rows, fail)) return false;
    r.notes.push_back("discovery: the player's eye is copied off the camera block by " + Hex(r.eye.eye) + ", and with its right by " +
                      Hex(r.eye.frame) + "; the block keeps the position at +" + Hex(r.rows.position) + ", the forward at +" +
                      Hex(r.rows.forward) + ", the up at +" + Hex(r.rows.up) + " and the right at +" + Hex(r.rows.right));
    // The block keeps its view at +0x40 and its projection at +0x80, ahead
    // of the view-projection at +0xC0, as Metro Exodus's does (VP = V * P
    // in a gameplay snapshot of the 2026 Redux build). The view hook checks
    // it on the first frame it sees and reads no FOV if it does not hold.
    if (img.Data().Contains(r.pipeline.cameraBlock + kBlockProjection, 0x80)) r.projectionM11 = kBlockProjection + kM11FromM00;
    else r.notes.push_back("discovery: no projection, so the FOV goes unread: the block's +0x80 to +0x100 is past its section");
    Optional crosshairStep;
    if (!FindCrosshair(img, an, r.crosshair, crosshairStep.fail))
        r.notes.push_back("discovery: no crosshair, so it stays in the middle of the screen: " + crosshairStep.why);
    else
        r.notes.push_back("discovery: the crosshair's draw hands its " + std::to_string(r.crosshair.returns.size()) + " ticks to " +
                          Hex(r.crosshair.elementDraw) + " (returning to" + shape::HexList(r.crosshair.returns) +
                          "), and the viewport is set by " + Hex(r.crosshair.setViewport) + " on " + Hex(r.crosshair.context) +
                          ", which keeps it at +" + Hex(r.crosshair.viewport));
    Optional pickStep;
    if (!FindPickCamera(img, an, r.pipeline, r.rows, r.pick, pickStep.fail))
        r.notes.push_back("discovery: no use pick, so what the use key takes follows the head: " + pickStep.why);
    else
        r.notes.push_back("discovery: what the use key takes is picked off the camera block by " + Hex(r.pick.camera));
    if (!r.crosshair.returns.empty()) {
        Optional promptStep;
        if (!FindUsePrompt(img, an, r.crosshair, r.prompt, promptStep.fail))
            r.notes.push_back("discovery: no use prompt, so it stays in the middle of the screen: " + promptStep.why);
        else
            r.notes.push_back("discovery: the use prompt is drawn by " + Hex(r.prompt.draw));
    }
    Optional lookStep;
    if (!FindLookRay(img, an, r.pipeline.cameraBlock, r.rows, r.look, lookStep.fail))
        r.notes.push_back("discovery: no look ray, so a lean carries the crosshair and the gun off a near target: " + lookStep.why);
    else
        r.notes.push_back("discovery: the look ray is cast by " + Hex(r.look.look) + ", which keeps the point it met at +" + Hex(r.look.point) +
                          " of the player" +
                          (r.look.holder ? ", and starts at times from the hud manager's position, [[" + Hex(r.look.holder) + "] + " + Hex(r.look.object) +
                                               "] + " + Hex(r.look.origin)
                                         : ""));
    Optional hudStep;
    HudPlacement hud;
    HudFov hudFov;
    if (!FindHudPlacement(img, an, r.pipeline.cameraBlock, r.rows, hud, hudStep.fail)) {
        r.notes.push_back("discovery: no hud placement, so the hands and weapon stay on the drawn view: " + hudStep.why);
        return true;
    }
    if (!FindHudFov(img, an, hudFov, hudStep.fail)) {
        r.notes.push_back("discovery: no hud FOV, so the hands and weapon stay on the drawn view: " + hudStep.why);
        return true;
    }
    r.hud = hud;
    r.hudFov = hudFov;
    r.notes.push_back("discovery: the hud manager at " + Hex(hud.manager) + " places the hands and weapon through " + Hex(hud.place) +
                      " (returning to " + Hex(hud.placeReturn) + "); their FOV is the view's times " + Hex(hudFov.camera) + ", " +
                      Hex(hudFov.scale) + " and " + Hex(hudFov.item));
    Optional swayStep;
    if (!FindHudSway(an, r.pipeline.cameraBlock, r.rows, hud.manager, r.hudSway, swayStep.fail))
        r.notes.push_back("discovery: no hud sway, so a head turn or lean still swings the hands and weapon: " + swayStep.why);
    else
        r.notes.push_back("discovery: the hud manager sways the hands and weapon off its last forward at +" + Hex(r.hudSway.forward) +
                          " and last position at +" + Hex(r.hudSway.position) + ", and lags their aim at +" + Hex(r.hudSway.lag));
    return true;
}

void ResolveBuilderProjection(const Image& img, const Analysis& an, Resolved& r) {
    Optional step;
    std::uint32_t m11 = 0;
    if (!DiscoverProjectionM11(img, an, r.pipeline.viewBuilder, m11, step.fail))
        r.notes.push_back("discovery: no projection, so the FOV goes unread: " + step.why);
    else if (!img.Data().Contains(r.pipeline.cameraBlock + m11, 4))
        r.notes.push_back("discovery: no projection, so the FOV goes unread: its m11 at +" + Hex(m11) + " is past the camera block's section");
    else
        r.projectionM11 = m11;
}

// Metro Exodus's first-person items, and the player's reference their parent field holds.
void ResolveHudSync(const Image& img, const Analysis& an, Resolved& r) {
    const std::string off = "discovery: no first-person items, so a lean still shows the sides of the gun: ";
    Optional step;
    PlayerWalk walk;
    HudSync sync;
    if (!FindHudSync(img, an, sync, step.fail) || !WalkTorchAccessor(img, an, walk, step.fail)) {
        r.notes.push_back(off + step.why);
        return;
    }
    if (walk.playerAt != -sync.adjust) {
        r.notes.push_back(off + "the player's reference points " + std::to_string(-walk.playerAt) + " bytes into it, an item's parent's " +
                          std::to_string(sync.adjust));
        return;
    }
    sync.player.root = walk.root;
    sync.player.hops = {walk.holderList, walk.holder, 0};
    sync.player.width = values::Width::U64;
    r.hudSync = sync;
    r.notes.push_back("discovery: attached items are placed by " + Hex(sync.place) + "; an item's entity is read at +" +
                      Hex(static_cast<std::uint32_t>(sync.owner)) + " and its parent at +" + Hex(static_cast<std::uint32_t>(sync.parent)) +
                      " of that, and the player's own ride the lean");
}

void ResolveRowWriter(const Image& img, const Analysis& an, Resolved& r) {
    const std::vector<std::uint32_t> writers = DiscoverRowWriters(img, an);
    if (writers.size() == 1) {
        r.rowWriter = writers[0];
        r.notes.push_back("discovery: the transform row writer is at " + Hex(r.rowWriter));
    } else if (writers.size() > 1) {
        r.notes.push_back("discovery: " + std::to_string(writers.size()) + " functions have the transform row writer's shape, so none is hooked:" +
                          shape::HexList(writers));
    }
}

void ResolveValues(const Image& img, const Analysis& an, const profile::Profile& prof, Resolved& r) {
    const std::vector<std::string> read = profile::ValuesRead(prof);
    if (read.empty()) return;
    std::map<std::string, values::Chain> found;
    std::map<std::string, std::string> missing;
    DiscoverValues(img, an, found, missing);
    for (const std::string& name : read) {
        const auto v = found.find(name);
        if (v == found.end()) {
            r.notes.push_back("profile: " + name + " reads nothing on this build: " + missing.at(name));
            continue;
        }
        r.values[name] = v->second;
        r.notes.push_back("discovery: " + name + " " + Describe(v->second));
    }
}

}  // namespace

Resolution Resolve(const Image& img, const profile::Profile& prof) {
    Resolution res;
    Fail fail(res.why);
    const Analysis an(img);
    Resolved r;
    if (!DiscoverPipeline(img, an, r.pipeline, fail)) return res;
    if (r.pipeline.kind == BuilderKind::RenderCamera) {
        // Without the eye the shot would follow the head, so nothing is hooked.
        if (!ResolveRenderCamera(img, an, r, fail)) {
            res.why = "the player's eye, without which the shot would follow the head: " + res.why;
            return res;
        }
    } else {
        ResolveBuilderProjection(img, an, r);
    }
    if (r.projectionM11) r.notes.push_back("discovery: the projection's m11 is at +" + Hex(r.projectionM11) + " of the camera block");
    if (r.pipeline.kind == BuilderKind::Block) ResolveHudSync(img, an, r);
    ResolveRowWriter(img, an, r);
    ResolveValues(img, an, prof, r);
    res.found = std::move(r);
    return res;
}

}  // namespace uht::four_a
