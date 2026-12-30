// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "aim_hold.h"
#include "config.h"
#include "creation_aim.h"
#include "creation_code.h"
#include "creation_discovery.h"
#include "creation_eyes.h"
#include "creation_features.h"
#include "creation_follow.h"
#include "creation_head.h"
#include "creation_lean.h"
#include "creation_menus.h"
#include "creation_player.h"
#include "creation_profile.h"
#include "creation_rig.h"
#include "creation_reticle.h"
#include "creation_ship.h"
#include "creation_ship_lock.h"
#include "creation_ship_reticle.h"
#include "creation_view.h"
#include "creation_first_person.h"
#include "creation_weapon.h"
#include "feature_log.h"
#ifdef UHT_DEV_INPUT
#include <cameraunlock/hooks/hook_manager.h>

#include "dev_input.h"
#endif
#include "hotkeys.h"
#include "paths.h"
#include "stereo/stereo_settings.h"
#include <cameraunlock/memory/process_memory.h>
#include "trackers.h"

namespace uht::creation {
namespace {

namespace log = cameraunlock::logging;

// Injected at the main menu, the player camera may not have a scene graph
// until a save loads, and the camera root may sit at rest until the player
// looks around; both are asked again for as long as the game runs.
constexpr auto kRetryEvery = std::chrono::seconds(2);

// A reason discovery stops at is logged when it changes, and again every this
// many attempts.
constexpr int kRepeatWhyEvery = 15;

std::unique_ptr<cameraunlock::memory::LoadedModule> g_module;
const cameraunlock::memory::ProcessMemory g_mem;
std::unique_ptr<uht::view::Trackers> g_trackers;

// What the frame timer's floor is lowered to: a frame is counted as at least
// one millisecond, so the game keeps real time up to 1000 fps.
constexpr std::uint8_t kTimerFloorMs = 1;

// Lowers the floor, an imm32 in the timer update's code that reads
// `expectMs` (under 256, as FindTimerFloor takes it), by its low byte alone:
// the other three are zero before and after, so the game's thread can only
// ever fetch the old floor or the new one. Empty when written, else why it
// was left alone.
std::string LowerTimerFloor(std::uintptr_t at, std::uint32_t expectMs) {
    if (*reinterpret_cast<const std::uint32_t*>(at) != expectMs) return "the floor no longer holds what the code read held";
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(at), 1, PAGE_EXECUTE_READWRITE, &old))
        return "the code could not be made writable (error " + std::to_string(GetLastError()) + ")";
    *reinterpret_cast<volatile std::uint8_t*>(at) = kTimerFloorMs;
    DWORD unused = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(at), 1, old, &unused))
        throw std::runtime_error("the timer's floor was lowered, but its code's protection could not be put back (error " +
                                 std::to_string(GetLastError()) + ")");
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(at), 1);
    return "";
}

bool IsLightFollow(const uht::profile::BasicFollow<profile::Path>& f) { return f.component.root == "spot_light"; }

// Asks discovery for the player camera until it is found, logging each new
// reason it stops at. Throws when asking again cannot help.
Discovery DiscoverCamera(const cameraunlock::memory::ModuleMap& map, const NodeShape& nodes, const CameraShape& camera, std::optional<Orientation> axes) {
    std::string lastWhy;
    for (int attempt = 1;; ++attempt) {
        const auto t0 = std::chrono::steady_clock::now();
        Result result = Discover(g_mem, map, nodes, camera, axes);
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        if (result.found) {
            log::Line("discovery: complete in %lld ms (attempt %d)", static_cast<long long>(ms), attempt);
            return *result.found;
        }
        if (result.why != lastWhy || attempt % kRepeatWhyEvery == 0) {
            lastWhy = result.why;
            log::Line("discovery: stopped at %s after %lld ms (attempt %d): %s%s", StageName(result.stage), static_cast<long long>(ms),
                      attempt, result.why.c_str(), result.retry ? "; asking again" : "");
            if (!result.matrices.empty()) log::Line("discovery: %s", result.matrices.c_str());
        }
        if (!result.retry) throw std::runtime_error(std::string("discovery failed at ") + StageName(result.stage));
        std::this_thread::sleep_for(kRetryEvery);
    }
}

// How this build's nodes keep their children and transforms, read off
// NiNode's and NiAVObject's code; discovery reaches the camera through them,
// so nothing goes in without them.
NodeShape ReadNodes(const code::Image& img, const code::Analysis& an) {
    std::string why;
    code::Fail fail(why);
    code::ChildList children;
    if (!code::FindChildList(img, an, "NiNode", "NiAVObject", children, fail))
        throw std::runtime_error("how a node keeps its children was not found: " + why);
    code::TransformShape transform;
    if (!code::FindTransform(img, an, "NiAVObject", transform, fail))
        throw std::runtime_error("how a node keeps its transforms was not found: " + why);
    // Only [head] and [[follow]] read names, and refuse to start without one.
    std::uint64_t name = 0, nameText = 0;
    if (!code::FindNodeName(img, an, "NiAVObject", name, fail)) {
        log::Line("code: where a node keeps its name was not found, so nothing walks the skeleton by bone name: %s", why.c_str());
    } else if (!code::FindNameText(img, an, "NiObjectNET", name, nameText, fail)) {
        log::Line("code: where a node's name keeps its characters was not found, so nothing walks the skeleton by bone name: %s",
                  why.c_str());
        name = 0;
    }
    char nameSeen[96] = "no name the backend can read";
    if (name)
        std::snprintf(nameSeen, sizeof(nameSeen), "its name at +0x%llX, whose characters sit +0x%llX from the pointer it holds",
                      static_cast<unsigned long long>(name), static_cast<unsigned long long>(nameText));
    const Storage storage = transform.padded ? Storage::Padded : Storage::Packed;
    // Both multiplies keep the translation in the three floats before the
    // scale, and the transforms are copied whole through 0x40-byte buffers.
    if (transform.scaleAt != TranslateAt(storage) + 12)
        throw std::runtime_error("a transform with rows of " + std::to_string(RowStride(storage)) + " bytes and its scale at +" +
                                 std::to_string(transform.scaleAt) + " is not one the backend reads");
    log::Line("code: NiNode keeps its children at +0x%llX, a u16 count at +0x%llX, %llu bytes a child; a transform holds rows of %zu "
              "bytes, its scale at +0x%llX, 0x%llX bytes in all; NiAVObject keeps its parent at +0x%llX, its local at +0x%llX and "
              "its world at +0x%llX, and %s",
              static_cast<unsigned long long>(children.childrenAt), static_cast<unsigned long long>(children.countAt),
              static_cast<unsigned long long>(children.stride), RowStride(storage), static_cast<unsigned long long>(transform.scaleAt),
              static_cast<unsigned long long>(transform.size), static_cast<unsigned long long>(transform.parentAt),
              static_cast<unsigned long long>(transform.localAt), static_cast<unsigned long long>(transform.worldAt), nameSeen);
    return {children.childrenAt, children.countAt, children.stride, storage, transform.scaleAt, transform.size,
            transform.parentAt,     transform.localAt,    transform.worldAt, name, nameText};
}

// How this build lays out its player camera, read off TESCamera's and
// PlayerCamera's code; discovery reaches the camera's node and hooks its
// update through it.
CameraShape ReadCamera(const code::Image& img, const code::Analysis& an) {
    std::string why;
    code::Fail fail(why);
    std::uint64_t root = 0;
    if (!code::FindCameraRoot(img, an, "TESCamera", root, fail)) throw std::runtime_error("the camera's root node was not found: " + why);
    int update = -1;
    if (!code::FindCameraUpdate(img, "TESCamera", "PlayerCamera", update, fail))
        throw std::runtime_error("the camera's update slot was not found: " + why);
    log::Line("code: TESCamera keeps its root node at +0x%llX, and PlayerCamera keeps TESCamera's update in slot %d",
              static_cast<unsigned long long>(root), update);
    return {root, update};
}

void LogDiscovery(const Discovery& d, std::uintptr_t base) {
    log::Line("discovery: rotation stored with the camera's axes as %s%s", d.orientation == Orientation::AxesInColumns ? "columns" : "rows",
              d.fromProfile ? ", as the profile's [scene] says (the camera root sat at rest)" : "");
    char held[64] = "a static in the image";
    if (d.playerCameraSlot)
        std::snprintf(held, sizeof(held), "held by the global at RVA 0x%llx", static_cast<unsigned long long>(d.playerCameraSlot - base));
    log::Line("discovery: PlayerCamera vtable RVA 0x%llx, NiCamera vtable RVA 0x%llx, camera at 0x%llx, %s",
              static_cast<unsigned long long>(d.playerCameraVtable - base), static_cast<unsigned long long>(d.niCameraVtable - base),
              static_cast<unsigned long long>(d.playerCamera), held);

    const Layout& L = d.layout;
    const std::uintptr_t root = g_mem.Ptr(d.playerCamera + L.cameraRoot);
    const std::uintptr_t camera = g_mem.Ptr(g_mem.Ptr(root + L.children));
    const auto name = [&L](std::uintptr_t node) {
        if (!L.nodeName) return std::string("(name not found)");
        const std::uintptr_t entry = g_mem.Ptr(node + L.nodeName);
        const std::string text = cameraunlock::memory::PlausiblePtr(entry) ? g_mem.Ascii(entry + L.nameText, 128) : std::string();
        return text.empty() ? std::string("(unreadable)") : "'" + text + "'";
    };
    log::Line("discovery: camera root %s, NiCamera %s, whose parent %s the root", name(root).c_str(), name(camera).c_str(),
              g_mem.Ptr(camera + L.parent) == root ? "is" : "is NOT");
}

// What the profile asked to find in the game's code, as RVAs and offsets (0 or
// empty for a part not found), and why each feature whose part was not found
// is off.
// Where the crosshair goes on the drawn view, and what field of view zoom
// keeps the head's response to, are worked out from the camera's frustum.
constexpr const char* kNoFrustum = "the NiCamera's frustum or its planes, which place it on the drawn view, were not found";

struct Code {
    std::uint32_t pick = 0, activate = 0, projection = 0, skyCamera = 0, shipConvert = 0, shipAim = 0, valueRelease = 0;
    code::ShipPilot shipPilot;
    code::TargetPicker targetPicker;
    code::LockAngle lockAngle;
    std::size_t shipCameraSpan = 0;
    code::Fire fire;
    code::Scope scope;
    code::DisplayFields displayFields;
    std::uint64_t clipAt = 0, playerLight = 0, lightObject = 0, firstPersonRoot = 0, worldBound = 0;
    code::FlatBones flatBones;
    code::SpotLight spotLight;
    code::GunState gunState;
    code::Loaded3D loaded3D;
    code::SightsChain sightsChain;
    code::MovieLoad displayMovie, reticleMovie;
    code::MovieVariables movieVariables;
    int reticleMessage = -1;
    code::ScaleformSlots clipSlots;
    code::EventSink hitSink;
    code::CellPick cellPick;
    code::TimerFloor timerFloor;
    std::uint64_t frustum = 0, worldToCam = 0, cameraState = 0;
    code::FrustumPlanes planes;
    code::MenuStack menuStack;
    code::ComponentUpdate componentUpdate;
    bool hitMarkerUpdates = false;
    code::WeaponPass weaponPass;
    code::LaserBeam laserBeam;
    code::FirstPersonPass firstPersonPass;
    std::string firstPersonWhy;
    std::string crosshairWhy, lightWhy, adsWhy, leanWhy, rigWhy, frameRateWhy, valueReleaseWhy, headWhy;
    std::string pickWhy, activateWhy, fireWhy;
};

// What the profile asks to find in the game's code is found before any detour
// goes in, so the code read is the game's own. A part that is not found is left
// to the game with the reason logged. The view depends on none of them but the
// camera's state where the layout leaves it to the code: without it the gates
// cannot be read, so the head pose is held.
Code FindCode(const profile::Profile& p, const Discovery& d, const code::Image& img, const code::Analysis& an, bool timerAsked) {
    Code c;
    std::string why;
    code::Fail fail(why);
    // Runs one finder, logging why it found nothing.
    const auto found = [&](const char* what, const auto& step) {
        why.clear();
        if (step()) return true;
        log::Line("code: %s not found: %s", what, why.c_str());
        return false;
    };
    const bool collisionOn = p.collision && p.collision->shared.enabled;

    if (found("the camera's state", [&] { return code::FindCameraState(img, an, "TESCamera", c.cameraState, fail); }))
        log::Line("code: TESCamera keeps its state at +0x%llX", static_cast<unsigned long long>(c.cameraState));
    else
        c.cameraState = 0;
    if (found("the NiCamera's frustum", [&] { return code::FindFrustum(img, an, "NiCamera", c.frustum, fail); }))
        log::Line("code: NiCamera keeps its frustum at +0x%llX", static_cast<unsigned long long>(c.frustum));
    else
        c.frustum = 0;
    // The view reads the frustum's right and top, and a lean its near plane;
    // a frustum whose planes are not known is not used.
    if (c.frustum) {
        if (found("the NiCamera's frustum planes", [&] { return code::FindFrustumPlanes(img, an, "NiCamera", c.frustum, c.planes, fail); }))
            log::Line("code: NiCamera keeps its near plane at +0x%llX, right at +0x%llX and top at +0x%llX",
                      static_cast<unsigned long long>(c.planes.nearAt), static_cast<unsigned long long>(c.planes.rightAt),
                      static_cast<unsigned long long>(c.planes.topAt));
        else
            c.frustum = 0;
    }
    // Only the projectile launch reads the camera's world to camera matrix.
    if (p.fire && c.frustum) {
        if (found("the NiCamera's world to camera matrix",
                  [&] { return code::FindWorldToCam(img, an, "NiCamera", c.frustum, c.worldToCam, fail); }))
            log::Line("code: NiCamera keeps its world to camera matrix at +0x%llX", static_cast<unsigned long long>(c.worldToCam));
        else
            c.worldToCam = 0;
    }
    if (!p.menus.empty() && !found("the menu stack virtuals", [&] { return code::FindMenuStack(img, an, "IMenu", c.menuStack, fail); }))
        c.menuStack = {};

    if (!p.pickReads.empty() && !found("the crosshair pick", [&] { return code::SettingReader(img, an, p.pickReads, c.pick, fail); })) {
        c.pick = 0;
        c.pickWhy = "the crosshair pick was not found: " + why;
    }
    if (!p.activateReads.empty() &&
        !found("the activation caster", [&] { return code::SettingReader(img, an, p.activateReads, c.activate, fail); })) {
        c.activate = 0;
        c.activateWhy = "the activation caster was not found: " + why;
    }
    if (!p.projectionReads.empty() &&
        !found("the auto-aim projection", [&] { return code::FindAimProjection(img, an, p.projectionReads, c.projection, fail); }))
        c.projection = 0;
    // The sky camera takes the view only where the projection gives the
    // clean camera back after it.
    if (p.skyCamera && !c.projection)
        log::Line("code: the sky camera is left to the game: the auto-aim projection that gives the clean camera back after it "
                  "was not found");
    if (p.skyCamera && c.projection && !found("the sky camera", [&] {
            return code::FindSkyCamera(img, an, p.skyCamera->skyClass, p.skyCamera->cameraClass, c.skyCamera, fail);
        }))
        c.skyCamera = 0;
    // The ship's shots are aimed from the clean camera only where the
    // projection gives it back after the frame: without it the player's
    // NiCamera keeps the head's view and so does everything aimed from it.
    if (p.shipAim && !c.projection)
        log::Line("code: the ship's shots are left to the game: the auto-aim projection that gives the clean camera back "
                  "was not found");
    if (p.shipAim && c.projection &&
        !(found("the ship camera's conversion", [&] { return code::FindCameraConvert(img, an, p.shipAim->cameraClass, c.shipConvert, fail); }) &&
          found("the ship's free-aim ray", [&] { return code::SettingReader(img, an, p.shipAim->aimReads, c.shipAim, fail); }) &&
          found("what the ship's free-aim ray reads of its camera",
                [&] { return code::CameraReadSpan(an, c.shipAim, 2 /* rdx */, c.shipCameraSpan, fail); }) &&
          found("the ship's pilot", [&] { return code::FindShipPilot(img, an, p.shipAim->pilotText, c.shipPilot, fail); }))) {
        c.shipConvert = 0;
        c.shipAim = 0;
    }
    // Lock-on matches its cameras against the shots' conversions, so it
    // goes in only with them.
    const std::int64_t forwardAt = static_cast<std::int64_t>(d.layout.world);
    const std::int64_t eyeAt = forwardAt + static_cast<std::int64_t>(TranslateAt(d.layout.storage));
    if (p.shipLock && c.shipAim &&
        !(found("the ship's target picker",
                [&] { return code::FindTargetPicker(img, an, p.shipLock->targetingText, forwardAt, eyeAt, c.targetPicker, fail); }) &&
          found("the ship's lock angle", [&] {
              return code::FindLockAngle(img, an, p.shipAim->cameraClass, c.shipPilot.pilot, forwardAt, eyeAt, c.lockAngle, fail);
          }))) {
        c.targetPicker = {};
        c.lockAngle = {};
    }
    // The clips are of one Scaleform (the reader checks), so one release serves them all.
    const profile::ShipReticle* clipCfg = p.shipReticle && c.shipAim ? &*p.shipReticle
                                          : p.hudReticle             ? &*p.hudReticle
                                          : p.scopeReticle           ? &*p.scopeReticle
                                                                     : nullptr;
    if (clipCfg && !c.frustum) {
        c.valueReleaseWhy = kNoFrustum;
    } else if (clipCfg) {
        code::MenuStack stack;
        code::MenuFrame frame;
        code::RootVariables vars;
        int rect = -1;
        const bool all =
            found("the menu stack virtuals", [&] { return code::FindMenuStack(img, an, "IMenu", stack, fail); }) &&
            found("the menus' per-frame update and the movie's capture",
                  [&] { return code::FindMenuFrame(img, an, stack, clipCfg->movieClass, frame, fail); }) &&
            found("the movie's visible frame", [&] { return code::FindVisibleRect(img, an, clipCfg->movieClass, rect, fail); }) &&
            found("the movie root's variables", [&] { return code::FindRootVariables(img, an, clipCfg->rootClass, vars, fail); }) &&
            found("the Scaleform value release",
                  [&] { return code::FindValueRelease(img, an, clipCfg->rootClass, vars.getSlot, c.valueRelease, fail); });
        if (all) {
            c.clipSlots = {frame.update, frame.capture, rect, vars.getSlot, vars.setSlot, vars.typeAt, vars.numberAt};
            log::Line("code: the menus update in IMenu slot %d; %s captures in slot %d and reads its visible frame in slot %d; %s gets "
                      "and sets variables in slots %d and %d",
                      frame.update, clipCfg->movieClass.c_str(), frame.capture, rect, clipCfg->rootClass.c_str(), vars.getSlot, vars.setSlot);
        } else {
            c.valueReleaseWhy = "the Scaleform code the clips are moved through was not found: " + why;
            c.valueRelease = 0;
        }
    }
    if (p.fire && !found("the projectile launch", [&] { return code::FindFire(img, an, p.fire->autoAimReads, c.fire, fail); })) {
        c.fire = {};
        c.fireWhy = "the projectile launch was not found: " + why;
    }
    if (p.reticleDisplay && !c.frustum) {
        c.crosshairWhy = kNoFrustum;
    } else if (p.reticleDisplay) {
        const profile::ReticleDisplay& display = *p.reticleDisplay;
        const bool all =
            found("the crosshair's DisplayInfo scope",
                  [&] {
                      return code::FindScope(img, an, display.className, c.scope, fail) &&
                             code::FindDisplayFields(an, c.scope, c.displayFields, fail) &&
                             (reticle::ScopeFits(c.scope, c.displayFields) ||
                              fail("scope: its members at +0x%llX, +0x%llX and +0x%llX do not fit the 0x%zX-byte scope",
                                   static_cast<unsigned long long>(c.scope.currentAt), static_cast<unsigned long long>(c.scope.pendingAt),
                                   static_cast<unsigned long long>(c.scope.flagsAt), reticle::kScopeBytes));
                  }) &&
            found("the crosshair's clip", [&] { return code::FindMember(img, an, display.className, display.clipClass, c.clipAt, fail); }) &&
            found("the HUD movie's load", [&] { return code::FindMovieLoad(img, an, display.movie, c.displayMovie, fail); }) &&
            found("the crosshair's per-frame virtual",
                  [&] { return code::FindComponentUpdate(img, an, display.className, c.scope, c.componentUpdate, fail); });
        if (!all) {
            c.crosshairWhy = "discovery did not find how " + display.className + " moves its clip: " + why;
            c.scope = {};
        }
    }
    if (p.hitMarker && c.scope.init &&
        !found("the hit event's sink", [&] { return code::FindEventSink(img, an, p.hitMarker->sink, p.hitMarker->event, c.hitSink, fail); }))
        c.hitSink = {};
    c.hitMarkerUpdates = p.hitMarker && c.hitSink.process && found("the hit marker's per-frame virtual", [&] {
                             return code::UpdatesLike(img, an, p.hitMarker->className, c.componentUpdate, fail);
                         });
    if (p.reticle && !c.frustum) {
        c.crosshairWhy = kNoFrustum;
    } else if (p.reticle &&
        !(found("the HUD movie's load", [&] { return code::FindMovieLoad(img, an, p.reticle->movie, c.reticleMovie, fail); }) &&
          found("the movie's variables", [&] { return code::FindMovieVariables(img, an, c.reticleMovie.movieAt, c.movieVariables, fail); }) &&
          found("the menu's message handler",
                [&] { return code::FindMenuMessage(img, an, "IMenu", c.reticleMovie.movieAt, c.reticleMessage, fail); }))) {
        c.crosshairWhy =
            "discovery did not find how " + p.reticle->menu + " reaches its movie or which virtual it handles its messages in: " + why;
        c.reticleMovie = {};
    }
    if (std::any_of(p.follows.begin(), p.follows.end(), IsLightFollow) &&
        !found("the player's light", [&] { return code::FindPlayerLight(img, an, p.lightReads, c.playerLight, fail); })) {
        c.lightWhy = "discovery did not find the member holding the player's light: " + why;
        c.playerLight = 0;
    }
    if (c.playerLight) {
        if (found("the light's NiLight", [&] { return code::FindLightObject(img, an, "BSLight", c.lightObject, fail); })) {
            log::Line("code: BSLight keeps its NiLight at +0x%llX", static_cast<unsigned long long>(c.lightObject));
        } else {
            c.lightWhy = "discovery did not find where BSLight keeps its NiLight: " + why;
            c.playerLight = 0;
        }
    }
    if (c.playerLight) {
        if (found("how a light says it is a spot", [&] { return code::FindSpotLight(img, an, p.lightReads, c.spotLight, fail); })) {
            log::Line("code: BSLight keeps its light type at +0x%llX, %u for a spot, and a spot's cone at +0x%llX",
                      static_cast<unsigned long long>(c.spotLight.typeAt), c.spotLight.spotType,
                      static_cast<unsigned long long>(c.spotLight.coneAt));
        } else {
            c.lightWhy = "discovery did not find how BSLight says it is a spot: " + why;
            c.playerLight = 0;
        }
    }
    if (p.head && !p.head->className.empty()) {
        if (found("the player's loaded 3D",
                  [&] { return code::FindLoaded3D(img, an, p.head->className, p.head->baseClass, c.loaded3D, fail); }))
            log::Line("code: %s keeps its loaded data at +0x%llX and the reference's 3D in it at +0x%llX", p.head->baseClass.c_str(),
                      static_cast<unsigned long long>(c.loaded3D.loadedAt), static_cast<unsigned long long>(c.loaded3D.data3DAt));
        else
            c.headWhy = "discovery did not find where " + p.head->baseClass + " keeps its 3D: " + why;
    }
    if (p.gunState && !found("the gun state", [&] { return code::FindGunState(img, an, p.gunState->readBy, c.gunState, fail); })) {
        c.adsWhy = "discovery did not find the Actor member holding the gun state: " + why;
        c.gunState = {};
    }
    if (p.ironSights && !found("the iron sights flag", [&] { return code::FindSightsChain(img, an, p.ironSights->readBy, c.sightsChain, fail); })) {
        c.adsWhy = "discovery did not find the iron sights flag: " + why;
        c.sightsChain = {};
    }
    if (collisionOn && !found("the world pick", [&] { return code::FindCellPick(img, an, p.collision->placeText, c.cellPick, fail); })) {
        c.leanWhy = "discovery did not find the game's world pick: " + why;
        c.cellPick = {};
    }
    // The eye is kept beyond the near plane when a lean is kept out of walls.
    if (c.cellPick.pick && !c.frustum) {
        c.leanWhy = "the NiCamera's frustum and its near plane, which the eye is kept beyond, were not found";
        c.cellPick = {};
    }
    if (timerAsked && !found("the frame timer", [&] { return code::FindTimerFloor(img, an, p.timerClamp, c.timerFloor, fail); })) {
        c.frameRateWhy = "discovery did not find the game's frame timer, so above its floor the game runs fast: " + why;
        c.timerFloor = {};
    }
    if (p.weaponPass &&
        !found("the weapon pass", [&] { return code::FindWeaponPass(img, an, p.weaponPass->sceneClass, p.weaponPass->cameraClass, c.weaponPass, fail); }))
        c.weaponPass = {};
    // A [game] weapon naming the backend is Fallout 4's first-person pass.
    if (p.weapon.rfind("backend:", 0) == 0) {
        if (!c.frustum) c.firstPersonWhy = "the NiCamera's frustum, which the arms' FOV is read from, was not found";
        else if (!found("the first-person pass", [&] {
                     return code::FindFirstPersonPass(img, an, c.frustum, d.layout.world, c.firstPersonPass, fail);
                 }))
            c.firstPersonWhy = "the first-person pass was not found: " + why;
    }
    if (p.laserSight && c.weaponPass.build &&
        !found("the laser beam", [&] {
            const auto translate = static_cast<std::int64_t>(TranslateAt(d.layout.storage));
            return code::FindLaserBeam(img, an, p.laserSight->cameraClass, static_cast<std::int64_t>(d.layout.world) + translate,
                                       static_cast<std::int64_t>(d.layout.local) + translate, c.laserBeam, fail);
        }))
        c.laserBeam = {};
    if (p.firstPersonRig && c.gunState.at && !found("the first-person skeleton root", [&] {
            return code::FindFirstPersonRoot(img, an, p.firstPersonRig->className, p.firstPersonRig->baseClass, c.firstPersonRoot, fail);
        })) {
        c.rigWhy = "discovery did not find the member holding the first-person skeleton: " + why;
        c.firstPersonRoot = 0;
    }
    // The skeleton's nodes carry the lean in their world bounds and its
    // flattened bone trees in their tables too.
    if (c.firstPersonRoot) {
        const bool both = found("the flat bone table", [&] { return code::FindFlatBones(img, an, "BSFlattenedBoneTree", c.flatBones, fail); }) &&
                          found("the node's world bound", [&] { return code::FindWorldBound(img, an, "NiNode", c.worldBound, fail); });
        if (both) {
            log::Line("code: BSFlattenedBoneTree counts its bones at +0x%llX and keeps them at +0x%llX, 0x%llX bytes each with the world at "
                      "+0x%llX; NiNode keeps its world bound at +0x%llX",
                      static_cast<unsigned long long>(c.flatBones.countAt), static_cast<unsigned long long>(c.flatBones.tableAt),
                      static_cast<unsigned long long>(c.flatBones.stride), static_cast<unsigned long long>(c.flatBones.worldAt),
                      static_cast<unsigned long long>(c.worldBound));
        } else {
            c.rigWhy = "discovery did not find how the first-person skeleton's nodes keep their bounds and bones: " + why;
            c.firstPersonRoot = 0;
        }
    }
    return c;
}

// Lowers the frame timer's floor where it was found above kTimerFloorMs;
// where it cannot be, the timer is dropped and frameRateWhy says why.
void UnlockFrameRate(Code& c, std::uintptr_t base) {
    code::TimerFloor& t = c.timerFloor;
    if (!t.floorAt) return;
    if (t.floorMs <= kTimerFloorMs) {
        log::Line("frame-rate: the game's timer (at RVA 0x%X, updated by RVA 0x%X) already counts frames down to %u ms, so it is left "
                  "alone",
                  t.timer, t.update, t.floorMs);
        return;
    }
    const std::string why = LowerTimerFloor(base + t.floorAt, t.floorMs);
    if (why.empty()) {
        log::Line("frame-rate: the game's timer (at RVA 0x%X, updated by RVA 0x%X) counted a frame shorter than %u ms as %u ms, "
                  "so above %u fps the game ran fast; it now counts frames down to %u ms",
                  t.timer, t.update, t.floorMs, t.floorMs, 1000 / t.floorMs, static_cast<unsigned>(kTimerFloorMs));
        return;
    }
    char at[16];
    std::snprintf(at, sizeof(at), "0x%X", t.floorAt);
    c.frameRateWhy = std::string("the timer's floor at RVA ") + at + " is left as the game has it, so above it the game runs fast: " + why;
    t = {};
}

// The [ads] aiming test the code gave: Fallout 4's gun state, else
// Starfield's iron sights chain, else none.
sights::Test AimingTest(const Code& c, std::uintptr_t base, const cameraunlock::memory::ModuleMap& map) {
    sights::Test sights;
    if (c.gunState.at) {
        const code::GunState& g = c.gunState;
        sights.gunStateAt = g.at;
        sights.gunStateShift = g.shift;
        sights.gunStateMask = g.mask;
        player::Find(g_mem, map);
        log::Line("ads: the gun state is the field 0x%X at bit %d of the dword at Actor +0x%llX, sights up at 6 and 8", g.mask, g.shift,
                  static_cast<unsigned long long>(g.at));
    } else if (c.sightsChain.global) {
        const code::SightsChain& s = c.sightsChain;
        sights.global = base + s.global;
        sights.first = s.first;
        sights.second = s.second;
        sights.flag = s.flag;
        log::Line("ads: the sights are up while the dword at +0x%llX of +0x%llX of +0x%llX of the global at RVA 0x%X is set",
                  static_cast<unsigned long long>(s.flag), static_cast<unsigned long long>(s.second),
                  static_cast<unsigned long long>(s.first), s.global);
    }
    return sights;
}

void InstallWeaponPass(const Discovery& d, const Code& c, std::uintptr_t base, bool weaponAsked, bool laserAsked) {
    if (!c.weaponPass.build) {
        if (weaponAsked) uht::hold::Missing("weapon-view", "the weapon pass was not found");
        return;
    }
    try {
        weapon::Install(d.layout, d.orientation,
                        {base + c.weaponPass.build, base + c.weaponPass.submit, c.weaponPass.eyeAt, c.weaponPass.viewAt, c.weaponPass.extent});
        log::Line("weapon: the render pass builder at RVA 0x%X draws the held weapon on the clean aim, matched to the frame the "
                  "NiCamera's submission (slot %d, RVA 0x%X) composed; it reads the camera's eye at +0x%llX and its view at +0x%llX, "
                  "0x%llX bytes in all",
                  c.weaponPass.build, c.weaponPass.submitSlot, c.weaponPass.submit, static_cast<unsigned long long>(c.weaponPass.eyeAt),
                  static_cast<unsigned long long>(c.weaponPass.viewAt), static_cast<unsigned long long>(c.weaponPass.extent));
        const code::LaserBeam& beam = c.laserBeam;
        if (beam.update) {
            try {
                weapon::InstallBeam({base + beam.update, beam.firstPersonAt, beam.nodeUpdateSlot, base + beam.updateFlags, beam.flagsAt,
                                     beam.beamAt, beam.moduleAt});
                log::Line("laser: the beam update at RVA 0x%X starts a laser sight's beam at the weapon as its pass draws it (beam "
                          "node at +0x%llX of its entry, laser module at +0x%llX)",
                          beam.update, static_cast<unsigned long long>(beam.beamAt), static_cast<unsigned long long>(beam.moduleAt));
            } catch (const std::exception& e) {
                log::Line("laser: a laser sight's beam starts where the game puts it, off the weapon under a lean: %s", e.what());
            }
        } else if (laserAsked) {
            log::Line("laser: a laser sight's beam starts where the game puts it, off the weapon under a lean: the beam update was not found");
        }
    } catch (const std::exception& e) {
        uht::hold::Missing("weapon-view", std::string("the weapon pass could not be hooked: ") + e.what());
    }
}

// How far off what sits on the screen in 3D is.
constexpr double kScreenMetres = 3;

void InstallEyes(HMODULE self, const Discovery& d, const code::Image& img, const code::Analysis& an, std::uintptr_t base) {
    std::string why;
    code::Fail fail(why);
    eyes::Found f;
    if (!d.layout.frustum) {
        feature::Off("stereo", "the NiCamera's frustum was not found");
        return;
    }
    const std::uint64_t translateAt = d.layout.world + TranslateAt(d.layout.storage);
    code::FirstPersonPass arms;
    std::string noArms;
    code::Fail armsFail(noArms);
    const bool two = code::FindFirstPersonPass(img, an, d.layout.frustum, d.layout.world, arms, armsFail);
    if (!(two ? code::FindEyePasses(img, an, arms, translateAt, f.passes, fail) : code::FindEyePasses(img, an, d.layout.frustum, translateAt, f.passes, fail)) ||
        !code::FindScreenSize(img, an, f.passes.frame, f.screen, fail) || !code::FindDrawSignals(img, an, f.passes.draw, f.signals, fail)) {
        feature::Off("stereo", why);
        return;
    }
    const code::EyePasses& e = f.passes;
    log::Line("3d: the world's view is drawn by RVA 0x%X, the arms' eye is at RVA 0x%X, a camera's frustum is set by RVA 0x%X and its world by "
              "RVA 0x%X, and the views are kept 0x%llX into RVA 0x%X, 0x%llX bytes each",
              e.draw, e.armsEye, e.setFrustum, e.update, static_cast<unsigned long long>(e.viewsAt), e.viewState, static_cast<unsigned long long>(e.viewBytes));
    if (e.finish) log::Line("3d: the picture is brought to the back buffer by RVA 0x%X", e.finish);
    if (e.begin) {
        std::string noLists, noSearch, noHud;
        code::Fail listsFail(noLists), searchFail(noSearch), hudFail(noHud);
        if (code::SightLists s; code::FindSightLists(img, an, e.begin, s, listsFail)) {
            f.sight = s;
            log::Line("3d: the lists of what is in sight are let go of by RVA 0x%X", s.release);
        } else {
            feature::Off("stereo", noLists);
            return;
        }
        std::string noTeller;
        code::Fail tellerFail(noTeller);
        if (code::FindSightTeller(img, an, *f.sight, f.sightTeller, tellerFail)) log::Line("3d: lamps are told whether they are in sight by RVA 0x%X", f.sightTeller);
        else log::Line("3d: only the left eye has the light of lamps: %s", noTeller.c_str());
        if (code::FindSearch(img, an, e.draw, d.layout.frustum, translateAt, f.search, searchFail))
            log::Line("3d: the search for what is in sight is set going by RVA 0x%X", f.search);
        else
            log::Line("3d: what only one eye sees at the edge of its picture can be missing: %s", noSearch.c_str());
        if (code::HudCalls h; code::FindHudCalls(img, an, e.finish, h, hudFail)) {
            f.hud = h;
            log::Line("3d: the HUD is drawn by what RVA 0x%X, 0x%X and 0x%X hold, on the target whose number is at RVA 0x%X", h.at[0], h.at[1], h.at[2], h.target);
        } else {
            log::Line("3d: the HUD is drawn into the eyes and not over them: %s", noHud.c_str());
        }
    }
    log::Line("3d: a frame starts in RVA 0x%X, the back buffers are resized by RVA 0x%X, and the size drawn at is at RVA 0x%X", f.screen.frame,
              f.screen.resize, f.screen.size);
    log::Line("3d: the drawing tells the game's other threads how far it is by RVA 0x%X, and is marked as over by RVA 0x%X (0 where it is not)",
              f.signals.signal, f.signals.safe);
    std::string noMovies;
    code::Fail moviesFail(noMovies);
    if (code::MovieViews m; code::FindMovieViews(img, an, m, moviesFail)) {
        f.movies = m;
        log::Line("vr: a menu's movie is shown by RVA 0x%X, its part of the picture is read by RVA 0x%X and set by RVA 0x%X, and the menus' pointer is at RVA 0x%X, or told of by RVA 0x%X and "
                  "looked along by RVA 0x%X",
                  m.shown, m.get, m.set, m.cursor, m.tells, m.ray);
        if (m.shade) log::Line("vr: the shade over the picture is the menu with the vtable at RVA 0x%X, shown by RVA 0x%X", m.shade, m.shadeShown);
        else if (e.begin) log::Line("vr: the shade over the picture in VATS has the window's shape: its menu was not found");
        std::string noCameras;
        code::Fail camerasFail(noCameras);
        if (!d.layout.nodeName) camerasFail("the name of a node was not found");
        if (!m.ray) camerasFail("what finds what the pointer is on was not found");
        if (code::MenuCameras c; e.begin && d.layout.nodeName && m.ray && code::FindMenuCameras(img, an, m.ray, c, camerasFail)) {
            f.menuCameras = c;
            log::Line("vr: menus with something solid in them are drawn by RVA 0x%X and 0x%X, with the cameras they keep at +0x%llX and +0x%llX and their name at +0x%llX", c.draws[0], c.draws[1],
                      static_cast<unsigned long long>(c.at[0]), static_cast<unsigned long long>(c.at[1]), static_cast<unsigned long long>(c.name));
        } else if (e.begin) {
            log::Line("vr: power armor's instruments and its Pip-Boy are drawn over all of the headset's picture, where the pointer does not lie on them: %s", noCameras.c_str());
        }
    } else {
        log::Line("vr: the menus and the HUD keep the window's size in a corner of the headset's picture: %s", noMovies.c_str());
    }
    std::string noLock;
    code::Fail lockFail(noLock);
    if (code::FindFrameLock(img, an, f.frameLock, lockFail)) log::Line("vr: the setting that holds the game to 60 frames a second is at RVA 0x%X", f.frameLock);
    code::Fail noHistory(f.noHistory);
    if (code::History h; e.begin ? code::FindKeptPictures(img, an, e.draw, h, noHistory) : code::FindHistory(img, an, e.view, h, noHistory)) {
        f.history = h;
        log::Line("3d: temporal anti-aliasing is drawn by RVA 0x%X (0 where that does not matter), it keeps %zu pictures, and the renderer's targets are at RVA 0x%X",
                  h.draw, h.targets.size(), h.table);
    }
    std::string noGrids, noShafts;
    code::Fail gridsFail(noGrids), shaftsFail(noShafts);
    if (std::array<std::uint32_t, 2> grids; code::FindLightGrids(img, an, grids, gridsFail)) {
        f.lightGrids = grids;
        log::Line("3d: volumetric light adds up in the grids at RVA 0x%X and 0x%X", grids[0], grids[1]);
    } else if (code::LightShafts shafts; code::FindLightShafts(img, an, shafts, shaftsFail)) {
        f.lightShafts = shafts;
        log::Line("3d: volumetric light is drawn by GFSDK_GodraysLib, whose context is at RVA 0x%X", shafts.context);
    } else {
        log::Line("3d: volumetric light, if the game has it, mixes the two eyes: %s; %s", noGrids.c_str(), noShafts.c_str());
    }
    std::string noTiles;
    code::Fail tilesFail(noTiles);
    if (code::LightTiles tiles; e.begin && code::FindLightTiles(img, an, tiles, tilesFail)) {
        f.lightTiles = tiles;
        log::Line("vr: the lights of each tile are kept in the buffers at RVA 0x%X and 0x%X, made by RVA 0x%X and let go of by RVA 0x%X", tiles.buffers[0].at,
                  tiles.buffers[1].at, tiles.make, tiles.release);
    } else if (e.begin) {
        log::Line("vr: part of the headset's picture has no light from lamps where it is larger than the window was as the game started: %s", noTiles.c_str());
    }
    if (f.history && code::SameTargets(f.screen, *f.history)) {
        log::Line("vr: the renderer has %u targets, read from 0x%llX on, and %u pictures and views of depth buffers and cube maps from 0x%llX on",
                  f.screen.targets, static_cast<unsigned long long>(f.screen.targetsAt), f.screen.kept, static_cast<unsigned long long>(f.screen.keptAt));
    } else {
        log::Line("vr: the renderer's targets were not read as the size changes%s, so what the engine loses of them then stays in memory",
                  f.screen.targets ? " in the same way twice" : "");
        f.screen.targets = f.screen.kept = 0;
    }
    eyes::Install(d.layout, d.orientation, f, base, kScreenMetres * d.layout.unitsPerMetre, stereo::SettingsFile(paths::ForModule(self)));
    feature::On("stereo");
}

void InstallFirstPersonPass(const Discovery& d, const Code& c, std::uintptr_t base) {
    if (!c.firstPersonWhy.empty()) {
        uht::hold::Missing("weapon-view", c.firstPersonWhy + ", so the arms and the weapon drift against the world under a head turn while their FOV differs from it");
        return;
    }
    const code::FirstPersonPass& f = c.firstPersonPass;
    try {
        first_person::Install(d.layout, d.orientation, {base + f.setup, base + f.world, base + f.pass, base + f.sameFrustum});
        log::Line("weapon: the render setup at RVA 0x%X gives the arms' camera (global at RVA 0x%X) the world camera's (RVA 0x%X) "
                  "rotation; after it that camera is turned so the arms slide with the world at any FOV (the world's frustum is "
                  "handed over instead while the byte at RVA 0x%X is set)",
                  f.setup, f.pass, f.world, f.sameFrustum);
    } catch (const std::exception& e) {
        uht::hold::Missing("weapon-view", std::string("the first-person pass could not be hooked: ") + e.what());
    }
}

void InstallShipLock(const Discovery& d, const Code& c, std::uintptr_t base) {
    const code::TargetPicker& picker = c.targetPicker;
    const code::LockAngle& angle = c.lockAngle;
    ship_lock::Code lockCode;
    lockCode.pick = base + picker.pick;
    lockCode.global = base + picker.global;
    lockCode.member = picker.member;
    std::string scorers;
    for (const auto& s : picker.scorers) {
        lockCode.scorers.push_back({base + s.fn, s.eyeSlot, s.forwardSlot});
        char b[64];
        std::snprintf(b, sizeof(b), "%s0x%X (eye %d, forward %d)", scorers.empty() ? "" : ", ", s.fn, s.eyeSlot, s.forwardSlot);
        scorers += b;
    }
    std::string callers;
    for (const auto& caller : picker.callers) {
        lockCode.callers.push_back({base + caller.ret, base + caller.global});
        char b[64];
        std::snprintf(b, sizeof(b), "%s0x%X (kept at 0x%X)", callers.empty() ? "" : ", ", caller.ret, caller.global);
        callers += b;
    }
    for (const auto& st : picker.stores) lockCode.stores.push_back({base + st.global, st.bytes});
    lockCode.angle = base + angle.angle;
    lockCode.camera = base + angle.camera;
    lockCode.cameraReturn = base + angle.cameraReturn;
    lockCode.cameraSpan = angle.cameraSpan;
    try {
        ship_lock::Install(d.layout, d.orientation, lockCode);
        log::Line("lock-on: the target picker at RVA 0x%X (camera at +0x%llX of the global at RVA 0x%X, scorers at RVA %s, "
                  "called from RVA %s, writing %zu globals) and the lock angle at RVA 0x%X (camera from RVA 0x%X, returning to "
                  "0x%X, 0x%zX bytes of it read) aim from the clean camera",
                  picker.pick, static_cast<unsigned long long>(picker.member), picker.global, scorers.c_str(), callers.c_str(),
                  picker.stores.size(), angle.angle, angle.camera, angle.cameraReturn, angle.cameraSpan);
    } catch (const std::exception& e) {
        log::Line("lock-on: left to the game: %s", e.what());
    }
}

// The shots and the aim circle go in together or not at all: shots aimed
// clean under a circle left on the head's view would land off it. Lock-on goes
// in only on top of them.
void InstallShip(const Discovery& d, const cameraunlock::memory::ModuleMap& map, const Code& c, std::uintptr_t base,
                 const std::optional<profile::ShipReticle>& reticleCfg, bool shipAsked, bool lockAsked) {
    if (!(c.shipConvert && c.shipAim)) {
        if (shipAsked) uht::hold::Missing("aim", "the ship's shots and aim circle were not found (the code lines above say which part)");
        if (lockAsked) log::Line("lock-on: left to the game: the ship's shots, whose conversions it matches against, were not found");
        return;
    }
    if (!c.valueRelease) {
        uht::hold::Missing("aim", "the ship's aim circle cannot be moved: " + c.valueReleaseWhy);
        if (lockAsked) log::Line("lock-on: left to the game: the ship's shots, whose conversions it matches against, are");
        return;
    }
    const ship::Code shipCode{base + c.shipConvert, base + c.shipAim, base + c.shipPilot.pilot, base + c.shipPilot.player, c.shipCameraSpan};
    bool shotsIn = false;
    try {
        ship::Install(d.layout, d.orientation, shipCode);
        shotsIn = true;
        ship_reticle::Install(g_mem, map, *reticleCfg, c.clipSlots, base + c.valueRelease, true, false, "ship reticle");
        log::Line("ship: the ship camera's conversion at RVA 0x%X and its free-aim ray at RVA 0x%X (reading 0x%zX bytes of "
                  "its camera) aim the shots of the ship the player flies (pilot at RVA 0x%X, player at RVA 0x%X) from the "
                  "clean camera, and the aim circle follows them",
                  c.shipConvert, c.shipAim, c.shipCameraSpan, c.shipPilot.pilot, c.shipPilot.player);
    } catch (const std::exception& e) {
        if (shotsIn) ship::Uninstall(shipCode);
        shotsIn = false;
        uht::hold::Missing("aim", std::string("the ship's shots and aim circle could not be hooked: ") + e.what());
    }
    if (lockAsked && !shotsIn) {
        log::Line("lock-on: left to the game: the ship's shots, whose conversions it matches against, are");
    } else if (lockAsked && !(c.targetPicker.pick && c.lockAngle.angle)) {
        log::Line("lock-on: left to the game: the target picker or the lock angle was not found");
    } else if (c.targetPicker.pick && c.lockAngle.angle) {
        InstallShipLock(d, c, base);
    }
}

void InstallHitMarker(const cameraunlock::memory::ModuleMap& map, const Code& c, const std::optional<profile::HitMarker>& cfg) {
    if (!cfg) return;
    if (!c.scope.init) {
        log::Line("reticle: the hit marker stays where the game puts it: the crosshair it moves with is not moved");
    } else if (!c.hitSink.process) {
        log::Line("reticle: the hit marker stays where the game puts it: its event sink was not found");
    } else if (!c.hitMarkerUpdates) {
        log::Line("reticle: the hit marker stays where the game puts it: it does not update through the crosshair's per-frame virtual");
    } else {
        try {
            reticle::InstallHitMarker(g_mem, map, *cfg, c.componentUpdate.slot, c.hitSink);
        } catch (const std::exception& e) {
            log::Line("reticle: the hit marker stays where the game puts it: %s", e.what());
        }
    }
}

// Why [scope_reticle] did not go in; empty when it did or was not asked for.
std::string InstallScopeReticle(const cameraunlock::memory::ModuleMap& map, const Code& c, std::uintptr_t base,
                                const std::optional<profile::ShipReticle>& cfg) {
    if (!cfg) return {};
    if (!c.valueRelease) return c.valueReleaseWhy;
    try {
        ship_reticle::Install(g_mem, map, *cfg, c.clipSlots, base + c.valueRelease, false, true, "scope reticle");
    } catch (const std::exception& e) {
        return e.what();
    }
    return {};
}

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    exe = exe.substr(exe.find_last_of(L"\\/") + 1);
    profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe);
    uht::GameDefaults defaults = uht::profile::Defaults(gameProfile);
    if (!gameProfile.scene) throw std::runtime_error("the profile has no [scene], which gives units_per_metre");
    defaults.frameRateUnlock = !gameProfile.timerClamp.empty();
    const Config config = config::Load(dir, defaults);

    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    g_module = std::make_unique<cameraunlock::memory::LoadedModule>(base);
    const cameraunlock::memory::ModuleMap& map = g_module->Map();
    log::Line("module: base 0x%llx, size 0x%llx, %zu code, %zu read-only and %zu writable sections",
              static_cast<unsigned long long>(base), static_cast<unsigned long long>(map.end - base), map.code.size(),
              map.readonly.size(), map.writable.size());

    const auto t0 = std::chrono::steady_clock::now();
    const code::Image img(reinterpret_cast<const std::uint8_t*>(base), static_cast<std::size_t>(map.end - base), base);
    const code::Analysis an(img);
    log::Line("code: read the module's functions in %lld ms",
              static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count()));
    const NodeShape nodes = ReadNodes(img, an);
    const CameraShape cameraShape = ReadCamera(img, an);

#ifdef UHT_DEV_INPUT
    // A lab run drives the main menu into a save, so its input has to play
    // before discovery can find a camera.
    cameraunlock::hooks::InitializeHooksOrThrow();
    dev::StartIsolatedInputIfAsked(dir);
#endif

    Discovery d = DiscoverCamera(map, nodes, cameraShape, gameProfile.axes);
    d.layout.unitsPerMetre = gameProfile.scene->unitsPerMetre;
    LogDiscovery(d, base);

    // gameProfile is moved into view::Install below; what the installs after it
    // need is copied out here.
    const std::optional<profile::Reticle> reticleCfg = gameProfile.reticle;
    const std::optional<profile::ReticleDisplay> displayCfg = gameProfile.reticleDisplay;
    const std::optional<profile::HitMarker> hitCfg = gameProfile.hitMarker;
    const std::vector<profile::Menu> menuCfg = gameProfile.menus;
    const auto followCfg = gameProfile.follows;
    const std::optional<profile::ShipReticle> shipReticleCfg = gameProfile.shipReticle;
    const std::optional<profile::ShipReticle> hudReticleCfg = gameProfile.hudReticle;
    const std::optional<profile::ShipReticle> scopeReticleCfg = gameProfile.scopeReticle;
    const bool shipLockAsked = gameProfile.shipLock.has_value();
    const bool shipAimAsked = gameProfile.shipAim.has_value();
    const bool weaponAsked = gameProfile.weaponPass.has_value();
    const bool laserAsked = gameProfile.laserSight.has_value();
    const bool firstPersonAsked = gameProfile.weapon.rfind("backend:", 0) == 0;
    const std::optional<profile::Head> headCfg = gameProfile.head;
    const bool zoom = gameProfile.zoom.enabled;
    const bool adsAsked = gameProfile.ads.has_value();
    const std::optional<profile::Collision> collisionCfg = gameProfile.collision;
    const std::optional<profile::FirstPersonRig> rigCfg = gameProfile.firstPersonRig;
    const bool timerNamed = !gameProfile.timerClamp.empty();
    const bool timerAsked = timerNamed && config.frame_rate_unlock;
    const std::string adsAbsent = gameProfile.adsAbsent;

    Code c = FindCode(gameProfile, d, img, an, timerAsked);
    if (reticleCfg || displayCfg || hudReticleCfg) uht::hold::Require("crosshair");
    if (firstPersonAsked) uht::hold::Require("weapon-view");
    if (!c.fireWhy.empty()) uht::hold::Missing("aim", c.fireWhy);
    if (!c.pickWhy.empty() || !c.activateWhy.empty())
        uht::hold::Missing("pick", c.pickWhy + (!c.pickWhy.empty() && !c.activateWhy.empty() ? "; " : "") + c.activateWhy);
    d.layout.frustum = c.frustum;
    d.layout.frustumNear = c.planes.nearAt;
    d.layout.frustumRight = c.planes.rightAt;
    d.layout.frustumTop = c.planes.topAt;
    d.layout.worldToCam = c.worldToCam;
    d.layout.cameraState = c.cameraState;
    if (!d.layout.cameraState && !gameProfile.gates.empty())
        log::Line("view: the head pose is held: the camera's state, which every [[gate]] reads, was not found");
    if (!d.layout.cameraState && c.firstPersonRoot) {
        c.rigWhy = "the camera's state was not found, so first person cannot be told from third";
        c.firstPersonRoot = 0;
    }
    UnlockFrameRate(c, base);
    if (c.playerLight) {
        d.layout.lightObject = c.lightObject;
        d.layout.lightType = c.spotLight.typeAt;
        d.layout.spotLightType = c.spotLight.spotType;
        d.layout.lightCone = c.spotLight.coneAt;
    }
    const bool followsIn = !followCfg.empty();
    if (followsIn) follow::Install(g_mem, map, d, c.playerLight, followCfg, config.light.multiplier);
    if (headCfg && !headCfg->className.empty() && c.headWhy.empty()) {
        d.layout.loadedData = c.loaded3D.loadedAt;
        d.layout.data3D = c.loaded3D.data3DAt;
    }
    if (headCfg && c.headWhy.empty()) head::Install(g_mem, map, d, *headCfg);
    const sights::Test sights = AimingTest(c, base, map);
    bool rigIn = false;
    if (c.firstPersonRoot) {
        d.layout.worldBound = c.worldBound;
        d.layout.flatBoneCount = c.flatBones.countAt;
        d.layout.flatBones = c.flatBones.tableAt;
        d.layout.flatBoneStride = c.flatBones.stride;
        d.layout.flatBoneWorld = c.flatBones.worldAt + TranslateAt(d.layout.storage);
        rigIn = rig::Install(g_mem, map, d.layout, c.firstPersonRoot, rigCfg->state);
    }
    if (rigCfg && c.rigWhy.empty() && !sights.Known())
        c.rigWhy = c.adsWhy.empty() ? "there is no aiming test to carry the lean while the sights are up" : "there is no aiming test: " + c.adsWhy;
    else if (c.firstPersonRoot && !rigIn) c.rigWhy = "the rig's classes or layout were not found (the rig line above says which)";
    g_trackers = std::make_unique<uht::view::Trackers>(config);
    const auto at = [base](std::uint64_t rva) { return rva ? base + rva : 0; };
    view::Install(d, map, *g_trackers, config, std::move(gameProfile), at(c.projection), at(c.skyCamera), sights, rigIn);
    InstallWeaponPass(d, c, base, weaponAsked, laserAsked);
    if (firstPersonAsked) InstallFirstPersonPass(d, c, base);
    InstallEyes(self, d, img, an, base);
    if (c.cellPick.pick) {
        if (lean::Install(d.layout, c.cellPick, map, base, *collisionCfg)) {
            view::KeepLeanOutOfWalls();
        } else {
            c.leanWhy = "the game's pick reaches further into its buffer than the backend gives it";
            c.cellPick = {};
        }
    }
    if (c.pick) {
        aim::InstallPick(base + c.pick);
        log::Line("aim: crosshair pick at RVA 0x%X", c.pick);
    }
    if (c.fire.launch) aim::InstallFire(g_mem, map, c.fire, c.worldToCam != 0);
    InstallShip(d, map, c, base, shipReticleCfg, shipAimAsked, shipLockAsked);
    if (c.activate) {
        aim::InstallActivate(base + c.activate);
        log::Line("aim: activation caster at RVA 0x%X", c.activate);
    }
    if (c.scope.init) {
        try {
            reticle::InstallDisplay(g_mem, map, *displayCfg, c.scope, c.displayFields, c.componentUpdate.slot, c.clipAt,
                                    c.displayMovie.stretched);
        } catch (const std::exception& e) {
            c.crosshairWhy = e.what();
            c.scope = {};
        }
    }
    if (c.reticleMovie.movieAt) {
        try {
            reticle::Install(g_mem, map, *reticleCfg, c.reticleMessage, c.reticleMovie.movieAt, c.movieVariables);
        } catch (const std::exception& e) {
            c.crosshairWhy = e.what();
            c.reticleMovie = {};
        }
    }
    if (!menuCfg.empty() && c.menuStack.opened >= 0) {
        try {
            menus::Install(g_mem, map, menuCfg, c.menuStack, &view::DropPose);
        } catch (const std::exception& e) {
            log::Line("menus: the [[menu]] classes are not watched, so the pose is not held while they are up, nor are the sights stock sights through a stock_sights one: %s", e.what());
        }
    } else if (!menuCfg.empty()) {
        log::Line("menus: the [[menu]] classes are not watched, so the pose is not held while they are up, nor are the sights stock sights through a stock_sights one: IMenu's stack virtuals were not found");
    }
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    hotkeys::Register(config, *g_trackers, sights.Known());
    // Last, so a hit marker that cannot be detoured leaves the rest running.
    InstallHitMarker(map, c, hitCfg);
    if (headCfg && c.headWhy.empty()) feature::On("head");
    else if (headCfg) feature::Off("head", c.headWhy);
    else feature::Off("head", "no profile names the player's head bone");
    bool hudReticleIn = false;
    std::string hudReticleWhy;
    if (hudReticleCfg && !c.valueRelease) {
        hudReticleWhy = c.valueReleaseWhy;
    } else if (hudReticleCfg) {
        try {
            ship_reticle::Install(g_mem, map, *hudReticleCfg, c.clipSlots, base + c.valueRelease, false, false, "hud reticle");
            hudReticleIn = true;
        } catch (const std::exception& e) {
            hudReticleWhy = e.what();
        }
    }
    const std::string scopeReticleWhy = InstallScopeReticle(map, c, base, scopeReticleCfg);

    features::Outcome o;
    o.crosshairIn = c.scope.init || c.reticleMovie.movieAt || hudReticleIn;
    o.hudReticleAsked = hudReticleCfg.has_value();
    o.hudReticleWhy = hudReticleWhy;
    o.crosshairAsked = reticleCfg || displayCfg;
    o.crosshairWhy = c.crosshairWhy;
    o.scopeReticleWhy = scopeReticleWhy;
    o.followsAny = !followCfg.empty();
    o.lightFollowIn = followsIn && ((std::any_of(followCfg.begin(), followCfg.end(), IsLightFollow) && c.playerLight) ||
                                    !std::all_of(followCfg.begin(), followCfg.end(), IsLightFollow));
    o.lightWhy = c.lightWhy;
    o.collisionNamed = collisionCfg.has_value();
    o.collisionEnabled = collisionCfg && collisionCfg->shared.enabled;
    o.leanIn = c.cellPick.pick != 0;
    o.leanWhy = c.leanWhy;
    o.zoom = zoom && c.frustum;
    if (zoom && !c.frustum) o.zoomWhy = kNoFrustum;
    o.adsIn = sights.Known();
    o.adsAsked = adsAsked;
    o.adsWhy = c.adsWhy;
    o.frameRateIn = c.timerFloor.floorAt != 0;
    o.frameRateUnlock = config.frame_rate_unlock;
    o.frameRateWhy = c.frameRateWhy;
    o.adsAbsent = adsAbsent;
    o.timerNamed = timerNamed;
    for (const features::Line& line : features::Lines(o)) {
        if (line.holds) {
            uht::hold::Missing(line.name, *line.off);
        } else if (line.off) {
            feature::Off(line.name, *line.off);
        } else {
            uht::hold::Installed(line.name);
        }
    }
    if (rigIn) log::Line("ads: with the sights up the lean across the aim rides the first-person skeleton");
    else if (rigCfg) log::Line("ads: the lean eases out with the sights up: %s", c.rigWhy.c_str());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::creation
