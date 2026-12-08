// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ue3_first_person.h"

#include <cmath>
#include <cstring>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "first_person_flight.h"

namespace uht::ue3fp {
namespace {

namespace log = ::cameraunlock::logging;

template <class T>
void Put(std::uint8_t* params, std::int32_t at, const T& v) {
    std::memcpy(params + at, &v, sizeof(T));
}

constexpr std::int32_t kIndexNone = -1;
constexpr std::int32_t kNotAsked = 0x7fffffff;
// GetBoneLocation's Space: 0 the world.
constexpr std::int32_t kWorldSpace = 0;

}  // namespace

Eye::Eye(const ue3::Reflection& refl, ue3carry::Invoke invoke, std::string bone, std::array<double, 3> offsetM)
    : refl_(refl), invoke_(std::move(invoke)), bone_(std::move(bone)), offsetM_(offsetM) {}

std::string Eye::LayoutOf(std::uintptr_t cls, Layout& out) {
    if (const auto it = layouts_.find(cls); it != layouts_.end()) {
        out = it->second;
        return {};
    }
    Layout l;
    const std::string mesh = refl_.Name(cls);
    std::string why;
    l.getBoneLocation = refl_.FindCallable(cls, "GetBoneLocation", why);
    if (!l.getBoneLocation) return why + ", to place the eye from";
    l.match = refl_.FindCallable(cls, "MatchRefBone", why);
    if (!l.match) return why + ", to say whether it has the bone";
    l.hideBone = refl_.FindCallable(cls, "HideBoneByName", why);
    if (!l.hideBone) return why + ", to hide the head";
    l.unhideBone = refl_.FindCallable(cls, "UnHideBoneByName", why);
    if (!l.unhideBone) return why + ", to show the head again";
    const auto locBone = refl_.FindProperty(l.getBoneLocation, "BoneName");
    const auto locSpace = refl_.FindProperty(l.getBoneLocation, "Space");
    const auto locReturn = refl_.FindProperty(l.getBoneLocation, "ReturnValue");
    if (!locBone || locBone->type != "NameProperty" || !locReturn || locReturn->type != "StructProperty" ||
        refl_.Name(refl_.Extra(*locReturn)) != "Vector")
        return "GetBoneLocation takes no BoneName or returns no Vector";
    if (locSpace && locSpace->type != "IntProperty") return "GetBoneLocation's Space is a " + locSpace->type + ", not an int";
    const auto matchBone = refl_.FindProperty(l.match, "BoneName");
    const auto matchReturn = refl_.FindProperty(l.match, "ReturnValue");
    if (!matchBone || !matchReturn || matchReturn->type != "IntProperty") return "MatchRefBone takes no BoneName or returns no int";
    const auto hideBone = refl_.FindProperty(l.hideBone, "BoneName");
    const auto unhideBone = refl_.FindProperty(l.unhideBone, "BoneName");
    if (!hideBone || !unhideBone) return "HideBoneByName or UnHideBoneByName takes no BoneName";
    l.locSize = refl_.PropertiesSize(l.getBoneLocation);
    l.locBone = locBone->offset;
    l.locSpace = locSpace ? locSpace->offset : -1;
    l.locReturn = locReturn->offset;
    l.matchSize = refl_.PropertiesSize(l.match);
    l.matchBone = matchBone->offset;
    l.matchReturn = matchReturn->offset;
    l.hideSize = refl_.PropertiesSize(l.hideBone);
    l.hideBoneAt = hideBone->offset;
    l.unhideSize = refl_.PropertiesSize(l.unhideBone);
    l.unhideBoneAt = unhideBone->offset;
    // PBO_None leaves the bone's physics body as it is. A build whose
    // HideBoneByName takes no PhysBodyOption has nothing to say.
    if (const auto option = refl_.FindProperty(l.hideBone, "PhysBodyOption")) {
        std::string enumWhy;
        const std::optional<std::uint8_t> none = refl_.EnumValue(*option, "PBO_None", enumWhy);
        if (none) {
            l.physBodyAt = option->offset;
            l.physBodyNone = *none;
        } else {
            l.hideWhy = "HideBoneByName's PhysBodyOption: " + enumWhy;
        }
    }
    if (l.locBone + 8 > l.locSize || l.locSpace + 4 > l.locSize || l.locReturn + 12 > l.locSize ||
        l.matchBone + 8 > l.matchSize || l.matchReturn + 4 > l.matchSize || l.hideBoneAt + 8 > l.hideSize ||
        l.unhideBoneAt + 8 > l.unhideSize || l.physBodyAt + 1 > l.hideSize)
        return "GetBoneLocation's, MatchRefBone's or the bone hiders' parameters run past their size";
    layouts_.emplace(cls, l);
    out = l;
    return {};
}

std::string Eye::Place(std::uintptr_t mesh, double yaw, cu::FVector& eye) {
    if (boneName_ == -2) boneName_ = refl_.FindName(bone_);
    if (boneName_ < 0) return "no name " + bone_ + " is in this build";
    if (const std::uintptr_t parent = ue3carry::BonesFrom(refl_, mesh))
        return refl_.Name(mesh) + " takes its bones from " + refl_.Name(parent) + ", so its own are not asked";
    Layout l;
    if (std::string why = LayoutOf(refl_.Class(mesh), l); !why.empty()) return why;
    // Asked each frame: the mesh may be given another skeleton, and
    // GetBoneLocation answers a bone it does not have with the mesh's origin.
    std::vector<std::uint8_t> match(static_cast<std::size_t>(l.matchSize) + 16, 0);
    Put(match.data(), l.matchBone, std::array<std::int32_t, 2>{boneName_, 0});
    Put(match.data(), l.matchReturn, kNotAsked);
    invoke_(mesh, l.match, match.data());
    std::int32_t index = kNotAsked;
    std::memcpy(&index, match.data() + l.matchReturn, sizeof(index));
    if (index == kNotAsked) return "MatchRefBone(" + bone_ + ") on " + refl_.Name(mesh) + " did not run";
    if (index == kIndexNone) return refl_.Name(mesh) + "'s skeleton has no bone " + bone_;
    std::vector<std::uint8_t> params(static_cast<std::size_t>(l.locSize) + 16, 0);
    Put(params.data(), l.locBone, std::array<std::int32_t, 2>{boneName_, 0});
    if (l.locSpace >= 0) Put(params.data(), l.locSpace, kWorldSpace);
    const float unset = std::nanf("");
    Put(params.data(), l.locReturn, std::array<float, 3>{unset, unset, unset});
    invoke_(mesh, l.getBoneLocation, params.data());
    std::array<float, 3> at{};
    std::memcpy(at.data(), params.data() + l.locReturn, sizeof(at));
    if (!std::isfinite(at[0]) || !std::isfinite(at[1]) || !std::isfinite(at[2]))
        return "GetBoneLocation(" + bone_ + ") on " + refl_.Name(mesh) + " gave no location";
    eye = first_person::EyeAt({at[0], at[1], at[2]}, yaw, offsetM_);
    return {};
}

void Eye::CallHide(std::uintptr_t mesh, const Layout& l, bool hide) {
    std::vector<std::uint8_t> params(static_cast<std::size_t>(hide ? l.hideSize : l.unhideSize) + 16, 0);
    Put(params.data(), hide ? l.hideBoneAt : l.unhideBoneAt, std::array<std::int32_t, 2>{boneName_, 0});
    if (hide && l.physBodyAt >= 0) Put(params.data(), l.physBodyAt, l.physBodyNone);
    invoke_(mesh, hide ? l.hideBone : l.unhideBone, params.data());
}

void Eye::Hide(std::uintptr_t mesh, bool hide) {
    const cameraunlock::memory::Memory& m = refl_.Mem();
    const std::int32_t at = refl_.Offsets().objectIndex;
    // A mesh at the hidden one's address with another object index is a new
    // one made where it was freed (a load, a respawn).
    if (hidden_ && (!hide || mesh != hidden_ || m.Or0<std::int32_t>(mesh + at) != hiddenIndex_)) {
        // Shown again only while it is still the object that was hidden.
        // A mesh given a parent since (a costume swap) is not called: the
        // engine asserts on bone calls to it (Arkham City), and its bones are
        // its parent's now.
        if (m.Or0<std::int32_t>(hidden_ + at) == hiddenIndex_ && refl_.Object(hiddenIndex_) == hidden_) {
            Layout l;
            if (const std::uintptr_t parent = ue3carry::BonesFrom(refl_, hidden_))
                log::Line("first person: %s takes its bones from %s now, so its hidden bone is left to it",
                          refl_.Name(hidden_).c_str(), refl_.Name(parent).c_str());
            else if (LayoutOf(refl_.Class(hidden_), l).empty())
                CallHide(hidden_, l, false);
        }
        hidden_ = 0;
        hiddenIndex_ = -1;
    }
    if (!hide || !mesh || mesh == hidden_ || boneName_ < 0 || ue3carry::BonesFrom(refl_, mesh)) return;
    Layout l;
    if (!LayoutOf(refl_.Class(mesh), l).empty()) return;
    if (!l.hideWhy.empty()) {
        if (!hideRefused_) log::Line("first person: the head is not hidden: %s", l.hideWhy.c_str());
        hideRefused_ = true;
        return;
    }
    CallHide(mesh, l, true);
    hidden_ = mesh;
    hiddenIndex_ = m.Or0<std::int32_t>(mesh + at);
}

std::string Eye::ComponentLayoutOf(std::uintptr_t cls, ComponentLayout& out) {
    if (const auto it = componentLayouts_.find(cls); it != componentLayouts_.end()) {
        out = it->second;
        return {};
    }
    ComponentLayout l;
    std::string why;
    l.setHidden = refl_.FindCallable(cls, "SetHidden", why);
    if (!l.setHidden) return why + ", to hide it";
    const auto param = refl_.FindProperty(l.setHidden, "NewHidden");
    const auto hidden = refl_.FindProperty(cls, "HiddenGame");
    const auto castHidden = refl_.FindProperty(cls, "bCastHiddenShadow");
    if (!param || param->type != "BoolProperty") return "SetHidden takes no bool NewHidden";
    if (!hidden || hidden->type != "BoolProperty" || !castHidden || castHidden->type != "BoolProperty")
        return refl_.Name(cls) + " has no bool HiddenGame or bCastHiddenShadow";
    const auto newMask = refl_.BoolMask(*param);
    const auto hiddenMask = refl_.BoolMask(*hidden);
    const auto castMask = refl_.BoolMask(*castHidden);
    if (!newMask || !hiddenMask || !castMask) return "the bit of NewHidden, HiddenGame or bCastHiddenShadow does not read";
    l.size = refl_.PropertiesSize(l.setHidden);
    l.newAt = param->offset;
    if (l.newAt + 4 > l.size) return "SetHidden's parameter runs past its size";
    l.newMask = *newMask;
    l.hiddenAt = hidden->offset;
    l.hiddenMask = *hiddenMask;
    l.castHiddenAt = castHidden->offset;
    l.castHiddenMask = *castMask;
    componentLayouts_.emplace(cls, l);
    out = l;
    return {};
}

void Eye::ShowComponent(const HiddenComponent& h) {
    const std::int32_t at = refl_.Offsets().objectIndex;
    if (refl_.Mem().Or0<std::int32_t>(h.object + at) != h.index || refl_.Object(h.index) != h.object) return;
    ComponentLayout l;
    if (!ComponentLayoutOf(refl_.Class(h.object), l).empty()) return;
    auto* flags = reinterpret_cast<std::uint32_t*>(h.object + static_cast<std::uintptr_t>(l.castHiddenAt));
    *flags = h.castHidden ? (*flags | l.castHiddenMask) : (*flags & ~l.castHiddenMask);
    std::vector<std::uint8_t> params(static_cast<std::size_t>(l.size) + 16, 0);
    Put(params.data(), l.newAt, h.hidden ? l.newMask : 0u);
    invoke_(h.object, l.setHidden, params.data());
}

std::string Eye::HideComponents(const std::vector<std::uintptr_t>& components) {
    const auto wanted = [&](std::uintptr_t o) {
        for (const std::uintptr_t c : components)
            if (c == o) return true;
        return false;
    };
    const std::int32_t at = refl_.Offsets().objectIndex;
    // One whose address now holds another object (freed by a load, a new one
    // made there) is let go untouched, and the new one is hidden afresh.
    std::erase_if(hiddenComponents_, [&](const HiddenComponent& h) {
        if (wanted(h.object) && refl_.Mem().Or0<std::int32_t>(h.object + at) == h.index) return false;
        ShowComponent(h);
        return true;
    });
    std::string failed;
    for (const std::uintptr_t c : components) {
        HiddenComponent* held = nullptr;
        for (HiddenComponent& h : hiddenComponents_)
            if (h.object == c) held = &h;
        ComponentLayout l;
        if (std::string why = ComponentLayoutOf(refl_.Class(c), l); !why.empty()) {
            failed = refl_.Name(c) + ": " + why;
            continue;
        }
        if (held) {
            // Shown again by the game (the end of a scene, a gadget's camera):
            // hidden again, and shown when the eye leaves, as the game last had it.
            const std::uint32_t now = refl_.Mem().Or0<std::uint32_t>(c + static_cast<std::uintptr_t>(l.hiddenAt));
            if ((now & l.hiddenMask) != 0) continue;
            held->hidden = false;
            auto* flags = reinterpret_cast<std::uint32_t*>(c + static_cast<std::uintptr_t>(l.castHiddenAt));
            *flags |= l.castHiddenMask;
            std::vector<std::uint8_t> params(static_cast<std::size_t>(l.size) + 16, 0);
            Put(params.data(), l.newAt, l.newMask);
            invoke_(c, l.setHidden, params.data());
            continue;
        }
        const std::uint32_t own = refl_.Mem().Or0<std::uint32_t>(c + static_cast<std::uintptr_t>(l.hiddenAt));
        auto* flags = reinterpret_cast<std::uint32_t*>(c + static_cast<std::uintptr_t>(l.castHiddenAt));
        HiddenComponent h{c, refl_.Mem().Or0<std::int32_t>(c + at), (own & l.hiddenMask) != 0,
                          (*flags & l.castHiddenMask) != 0};
        // Set before SetHidden, whose reattach builds the render state both
        // flags are read into.
        *flags |= l.castHiddenMask;
        std::vector<std::uint8_t> params(static_cast<std::size_t>(l.size) + 16, 0);
        Put(params.data(), l.newAt, l.newMask);
        invoke_(c, l.setHidden, params.data());
        hiddenComponents_.push_back(h);
    }
    return failed;
}

}  // namespace uht::ue3fp
