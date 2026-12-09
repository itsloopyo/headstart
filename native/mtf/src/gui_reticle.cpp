// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "gui_reticle.h"

#include <algorithm>
#include <stdexcept>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "aim_hold.h"
#include "hud_shape.h"
#include "mem.h"

namespace uht::mtf::reticle {
namespace {

namespace log = ::cameraunlock::logging;

// How many live HUD units are walked for the crosshair's.
constexpr std::size_t kMostHuds = 4096;

bool Same(const V3& a, const V3& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

}  // namespace

std::optional<Move> AimShift(const view::Frame& frame, const rendering::DrawnPicture& drawn, const rendering::HudSpace& canvas) {
    if (!frame.posed) return std::nullopt;
    const V3 aim = frame.cleanTarget - frame.cleanEye;
    if (!(Length(aim) > 0)) return std::nullopt;
    const V3 distant = frame.cleanEye + Normal(aim) * kFarCm;
    const auto ndc = ProjectNdc(distant, frame.eye, frame.target, frame.up, frame.fovY, frame.aspect);
    if (!ndc) return std::nullopt;
    return HudMove(*ndc, drawn, canvas);
}

std::string CanvasUnsettled(const std::optional<std::pair<double, double>>& canvas, double pictureShape, double screenW, double screenH) {
    if (!canvas) return "the HUD's canvas, which the crosshair is moved on, reads as no size";
    return hud::UnknownScalingUnsettled(canvas->first, canvas->second, pictureShape, screenW, screenH);
}

std::optional<std::pair<double, double>> CanvasOfRect(const std::int32_t rect[4]) {
    const double w = static_cast<double>(rect[2]) - rect[0], h = static_cast<double>(rect[3]) - rect[1];
    if (w < 16 || w > 16384 || h < 16 || h > 16384) return std::nullopt;
    return std::make_pair(w, h);
}

GuiReticle::GuiReticle(const image::Image& img, const dti::Registry& reg, const profile::Reticle& section, state::Singletons& singletons)
    : reg_(&reg), singletons_(&singletons) {
    std::vector<const dti::Class*> classes;
    for (const std::string& name : section.gui) {
        const dti::Class* c = reg.Named(name);
        if (!c) throw std::runtime_error("[reticle] gui names " + name + ", which the game has no class of");
        if (!singletons.IsUnit(*c)) throw std::runtime_error("[reticle] gui names " + name + ", which is no unit the game keeps live");
        classes.push_back(c);
        dtis_.insert(c->dti);
    }
    walk_ = classes.front();
    while (walk_ && !std::all_of(classes.begin(), classes.end(), [&](const dti::Class* c) { return reg.DerivesFrom(c->dti, walk_->dti); }))
        walk_ = walk_->parent ? reg.At(walk_->parent) : nullptr;
    if (!walk_) throw std::runtime_error("[reticle] gui's classes have no class above them all");
    const std::optional<props::Field> pos = props::Find(img, reg, *classes.front(), "mPos");
    if (!pos || pos->type != props::Type::Vector3) throw std::runtime_error("[reticle] gui: " + classes.front()->name + " registers no vector mPos");
    for (const dti::Class* c : classes) {
        const std::optional<props::Field> own = props::Find(img, reg, *c, "mPos");
        if (!own || own->offset != pos->offset) throw std::runtime_error("[reticle] gui: " + c->name + " keeps its mPos elsewhere");
    }
    posAt_ = pos->offset;
    const std::size_t dot = section.canvas.find('.');
    canvasClass_ = reg.Named(section.canvas.substr(0, dot));
    if (!canvasClass_) throw std::runtime_error("[reticle] canvas: the game has no class " + section.canvas.substr(0, dot));
    const std::optional<props::Field> rect = props::Find(img, reg, *canvasClass_, section.canvas.substr(dot + 1));
    if (!rect || rect->type != props::Type::Rect) throw std::runtime_error("[reticle] canvas: " + section.canvas + " is no rect the game registers");
    canvasAt_ = rect->offset;
    log::Line("reticle: the crosshair HUDs (%zu classes, walked from %s) are moved by uCoord.mPos at +0x%X on the canvas %s (+0x%X)",
              classes.size(), walk_->name.c_str(), posAt_, section.canvas.c_str(), canvasAt_);
}

bool GuiReticle::IsCrosshair(std::uintptr_t unit) const {
    const dti::Class* c = reg_->OfObject(unit);
    return c && std::any_of(dtis_.begin(), dtis_.end(), [&](std::uintptr_t d) { return reg_->DerivesFrom(c->dti, d); });
}

void GuiReticle::PutBack() {
    for (const auto& [unit, m] : moved_) {
        V3 now;
        // Only where the game has not written its own since.
        if (IsCrosshair(unit) && mem::ReadV3(unit + posAt_, now) && Same(now, m.written)) mem::WriteV3(unit + posAt_, m.original);
    }
    moved_.clear();
}

void GuiReticle::Move(const view::Frame& frame, double screenW, double screenH) {
    std::int32_t rect[4]{};
    const std::uintptr_t system = singletons_->Of(*canvasClass_);
    const std::optional<std::pair<double, double>> canvas =
        system && cameraunlock::memory::SafeCopy(rect, system + canvasAt_, sizeof rect) ? CanvasOfRect(rect) : std::nullopt;
    if (canvas && canvas != canvas_) {
        canvas_ = canvas;
        log::Line("reticle: the canvas is %.0f by %.0f (%d %d %d %d); the camera's aspect is %.3f", canvas->first, canvas->second, rect[0], rect[1],
                  rect[2], rect[3], frame.aspect);
    }
    // Checked on posed frames, and on every frame while it is out of place so it comes back; not on a frame drawn
    // unposed for another reason (a title or menu camera of its own shape), which would put it out and back to no purpose.
    if (!frame.posed && unsettled_.empty()) {
        PutBack();
        return;
    }
    const std::string why = CanvasUnsettled(canvas, frame.aspect, screenW, screenH);
    if (why != unsettled_) {
        unsettled_ = why;
        if (!canvas) log::Line("reticle: the canvas reads as no size (%d %d %d %d)", rect[0], rect[1], rect[2], rect[3]);
        if (why.empty()) uht::hold::Ready("crosshair");
        else uht::hold::Missing("crosshair", why);
    }
    if (!why.empty()) {
        PutBack();
        return;
    }
    const std::optional<reticle::Move> shift = AimShift(frame, rendering::FullPicture(screenW, screenH),
                                                        rendering::HudSpace{canvas->first, canvas->second, 0, 0, false, rendering::HudScaleMode::Stretch});
    if (!shift) {
        PutBack();
        return;
    }
    std::map<std::uintptr_t, Moved> live;
    for (std::uintptr_t unit : singletons_->LiveUnits(*walk_, kMostHuds)) {
        if (!IsCrosshair(unit)) continue;
        V3 now;
        if (!mem::ReadV3(unit + posAt_, now)) continue;
        // What the game left, unless it is still what was written here before.
        Moved m{now, {}};
        if (const auto it = moved_.find(unit); it != moved_.end() && Same(now, it->second.written)) m.original = it->second.original;
        m.written = m.original + V3{shift->x, shift->y, 0};
        // Kept as the float the game holds, for the comparison next frame.
        if (!mem::WriteV3(unit + posAt_, m.written) || !mem::ReadV3(unit + posAt_, m.written)) {
            mem::WriteV3(unit + posAt_, m.original);
            continue;
        }
        live[unit] = m;
    }
    // A unit the walk missed this frame keeps its record while it still holds
    // what was written, so it is neither moved twice nor left moved.
    for (const auto& [unit, m] : moved_) {
        V3 now;
        if (!live.count(unit) && IsCrosshair(unit) && mem::ReadV3(unit + posAt_, now) && Same(now, m.written)) live[unit] = m;
    }
    moved_ = std::move(live);
}

}  // namespace uht::mtf::reticle
