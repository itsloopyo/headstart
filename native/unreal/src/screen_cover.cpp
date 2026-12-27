// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "screen_cover.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

#include <cameraunlock/logging/file_log.h>

namespace uht::reticle {
namespace {

namespace log = ::cameraunlock::logging;

}  // namespace

ScreenCover::ScreenCover(const ue::Discovery& discovery, const cu::Reflection& refl, std::vector<std::string> names, std::string within)
    : d_(discovery), refl_(refl), names_(std::move(names)), within_(std::move(within)) {
    const auto function = [&](const char* path) { return cu::ScriptFunction(refl, discovery.processEvent, path); };
    const auto object = [&](const char* path) {
        const std::uintptr_t o = discovery.objects.FindPath(path);
        if (!o) throw std::runtime_error(std::string(path) + " is not loaded");
        return o;
    };
    spawn_ = function("/Script/Engine.GameplayStatics:SpawnObject");
    spawn_.Param("ObjectClass", sizeof(std::uintptr_t));
    spawn_.Param("Outer", sizeof(std::uintptr_t));
    spawn_.Param("ReturnValue", sizeof(std::uintptr_t));
    addChild_ = function("/Script/UMG.PanelWidget:AddChild");
    addChild_.Param("Content", sizeof(std::uintptr_t));
    addChild_.Param("ReturnValue", sizeof(std::uintptr_t));
    setAnchors_ = function("/Script/UMG.CanvasPanelSlot:SetAnchors");
    real_ = discovery.layout.realSize;
    setAnchors_.Param("InAnchors", 4 * real_);
    setOffsets_ = function("/Script/UMG.CanvasPanelSlot:SetOffsets");
    setOffsets_.Param("InOffset", 4 * sizeof(float));
    setColour_ = function("/Script/UMG.Image:SetColorAndOpacity");
    setColour_.Param("InColorAndOpacity", 4 * sizeof(float));
    setVisibility_ = function("/Script/UMG.Widget:SetVisibility");
    setVisibility_.Param("InVisibility", 1);
    statics_ = object("/Script/Engine.Default__GameplayStatics");
    canvas_ = object("/Script/UMG.CanvasPanel");
    image_ = object("/Script/UMG.Image");
    visible_ = cu::EnumByte(discovery.objects, "/Script/UMG.ESlateVisibility", "HitTestInvisible");
    collapsed_ = cu::EnumByte(discovery.objects, "/Script/UMG.ESlateVisibility", "Collapsed");
}

bool ScreenCover::Wanted(std::uintptr_t object) const {
    const cu::Objects& o = d_.objects;
    const std::uintptr_t cls = o.Class(object);
    if (!cls || !refl_.IsA(cls, canvas_)) return false;
    const std::string name = o.Name(object);
    if (std::ranges::none_of(names_, [&](const std::string& n) { return cu::NameMatches(n, name); })) return false;
    // The widget tree a blueprint is made from was read off the disk. What is put in it would be in every HUD made after.
    if (o.IsTemplate(object) || (o.Flags(object) & cu::kWasLoaded)) return false;
    if (within_.empty()) return true;
    for (std::uintptr_t at = o.Outer(object); at; at = o.Outer(at))
        if (cu::ClassMatches(o, refl_, o.Class(at), {within_})) return true;
    return false;
}

void ScreenCover::Show(std::uintptr_t image, bool shown) {
    cu::ScriptFunction::Frame f(setVisibility_);
    f.Set("InVisibility", shown ? visible_ : collapsed_);
    f.Call(image);
}

ScreenCover::One ScreenCover::OneOf(std::uintptr_t object) const { return {object, d_.objects.mem->Or0<std::int32_t>(object + cu::kUObjectIndex)}; }

bool ScreenCover::Live(const One& one) const { return cu::Live(d_.objects, one.object, one.index); }

std::uintptr_t ScreenCover::AddSide(std::uintptr_t panel, const Side& side) {
    cu::ScriptFunction::Frame spawn(spawn_);
    spawn.Set("ObjectClass", image_);
    spawn.Set("Outer", d_.objects.Outer(panel));
    spawn.Call(statics_);
    const auto image = spawn.Get<std::uintptr_t>("ReturnValue");
    if (!image) return 0;
    cu::ScriptFunction::Frame colour(setColour_);
    colour.Set("InColorAndOpacity", std::array<float, 4>{0, 0, 0, 1});
    colour.Call(image);
    Show(image, shown_);
    cu::ScriptFunction::Frame add(addChild_);
    add.Set("Content", image);
    add.Call(panel);
    const auto slot = add.Get<std::uintptr_t>("ReturnValue");
    if (!slot) return 0;
    cu::ScriptFunction::Frame anchors(setAnchors_);
    if (real_ == 8) anchors.Set("InAnchors", side.anchors);
    else anchors.Set("InAnchors", std::array<float, 4>{static_cast<float>(side.anchors[0]), static_cast<float>(side.anchors[1]),
                                                       static_cast<float>(side.anchors[2]), static_cast<float>(side.anchors[3])});
    anchors.Call(slot);
    cu::ScriptFunction::Frame offsets(setOffsets_);
    offsets.Set("InOffset", side.offsets);
    offsets.Call(slot);
    return image;
}

void ScreenCover::Cover(std::uintptr_t panel) {
    Covered c{OneOf(panel), {}};
    for (const Side& side : kCoverSides) {
        const std::uintptr_t image = AddSide(panel, side);
        if (!image) {
            if (!std::exchange(saidNot_, true)) log::Line("reticle: the engine puts nothing beside %s, so the scene shows there with the head turned", d_.objects.PathName(panel).c_str());
            break;
        }
        c.sides.push_back(OneOf(image));
#ifdef UHT_DEV_INPUT
        log::Line("reticle: a black side is 0x%llx", static_cast<unsigned long long>(image));
#endif
    }
    if (c.sides.size() == kCoverSides.size() && !std::exchange(said_, true))
        log::Line("reticle: black is laid beside %s, for when it is moved with the aim", d_.objects.PathName(panel).c_str());
    covered_.push_back(std::move(c));
}

void ScreenCover::Frame(bool shown) {
    const cu::Objects& o = d_.objects;
    std::erase_if(covered_, [&](const Covered& c) { return !StaysCovered(c, [&](const One& one) { return Live(one); }); });
    if (std::exchange(shown_, shown) != shown)
        for (const Covered& c : covered_)
            for (const One& side : c.sides) Show(side.object, shown);
    // Script that a call below runs could make objects while the array is read.
    std::vector<std::uintptr_t> found;
    pace_.Step(cu::ObjectCount(*o.mem, o.array), cu::SweepNowUs, [&](std::int32_t from, std::int32_t to) {
        std::array<std::uintptr_t, cu::kSweepBlock> block;
        cu::ObjectsAt(*o.mem, o.array, from, to, block.data());
        for (std::int32_t i = 0; i < to - from; ++i)
            if (const std::uintptr_t object = block[static_cast<std::size_t>(i)]; object && Wanted(object)) found.push_back(object);
    });
    for (const std::uintptr_t panel : found)
        if (Live(OneOf(panel)) && std::ranges::none_of(covered_, [&](const Covered& c) { return c.panel.object == panel; })) Cover(panel);
}

}  // namespace uht::reticle
