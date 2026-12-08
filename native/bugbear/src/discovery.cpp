// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery.h"

#include <cstdio>
#include <string>
#include <utility>

namespace uht::bugbear {
namespace {

template <class... Args>
std::string Format(const char* format, Args... args) {
    std::string out(static_cast<std::size_t>(std::snprintf(nullptr, 0, format, args...)), '\0');
    std::snprintf(out.data(), out.size() + 1, format, args...);
    return out;
}

std::string Describe(const DriverRig& d) {
    std::string out = Format("update 0x%X, skin builds", d.driverUpdate);
    for (std::uint32_t b : d.skinBuilds) out += Format(" 0x%X", b);
    return out + Format(", rig +0x%X, node +0x%X matrix +0x%X, bones +0x%X stride 0x%X model +0x%X count +0x%X, neck +0x%X, head +0x%X", d.rig,
                        d.node, d.nodeMatrix, d.bones, d.boneStride, d.boneModel, d.boneCount, d.neck, d.head);
}

std::string Describe(const profile::Pipeline& p) {
    return Format("update 0x%X, view matrix 0x%X, view manager 0x%X, render camera +0x%X%s, transform +0x%X, controller +0x%X",
                  p.viewManagerUpdate, p.updateViewMatrix, p.viewManager, p.renderCamera, p.renderCameraIsPointer ? " (pointer)" : "",
                  p.transform, p.activeController);
}

std::string Describe(const profile::Chain& c) {
    std::string out = c.machine != 0 ? Format("machine of 0x%X +0x%X", c.machine, c.root) : Format("0x%X", c.root);
    for (std::uint32_t h : c.hops) out += Format(" -> +0x%X", h);
    out += c.width == profile::Chain::Width::U8 ? " u8" : " u32";
    if (!c.truthy.empty()) {
        out += ", truthy at";
        for (std::uint32_t t : c.truthy) out += Format(c.machine != 0 ? " 0x%08X" : " %u", t);
    }
    return out;
}

}  // namespace

Resolution Resolve(const Image& img, const profile::Profile& prof) {
    Resolution r;
    Fail fail(r.why);
    const Analysis an(img);

    Resolved out;
    std::vector<std::uint32_t> controllers;
    std::vector<std::string> classes = prof.gameplayCameras;
    classes.insert(classes.end(), prof.menuCameras.begin(), prof.menuCameras.end());
    for (const std::string& cls : classes) {
        std::uint32_t vt = 0;
        if (!FindVtable(img, MangledClass(cls), vt, fail)) return r;
        out.vtables[cls] = vt;
        controllers.push_back(vt);
    }
    if (!DiscoverPipeline(img, an, controllers, prof.heldCameras, out.pipeline, fail)) return r;
    out.notes.push_back("pipeline: " + Describe(out.pipeline));

    for (const std::string& name : profile::ValuesRead(prof)) {
        std::string why;
        Fail recipeFail(why);
        profile::Chain found;
        if (RunRecipe(img, an, prof.recipes.at(name), found, recipeFail)) {
            out.values[name] = found;
            out.notes.push_back("value " + name + ": " + Describe(found));
            continue;
        }
        if (profile::OnlyPassingGatesRead(prof, name)) {
            out.notes.push_back("value " + name + ": " + why + "; its gate (unreadable = \"pass\") stands aside on this build");
            continue;
        }
        fail("value %s: %s", name.c_str(), why.c_str());
        return r;
    }
    if (prof.head) {
        // The head is the driver's, not the view's: a build whose rig is not
        // found still tracks.
        std::string headWhy;
        Fail headFail(headWhy);
        DriverRig rig;
        if (DiscoverDriverRig(img, an, *prof.head, rig, headFail)) {
            out.notes.push_back("head: " + Describe(rig));
            out.driverRig = rig;
        } else {
            out.notes.push_back("head: " + headWhy + "; the driver's head does not turn on this build");
        }
    }
    r.found = std::move(out);
    return r;
}

}  // namespace uht::bugbear
