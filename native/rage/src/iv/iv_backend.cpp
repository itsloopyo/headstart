// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "aim_hold.h"
#include "backend_setup.h"
#include "config.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif
#include "feature_log.h"
#include "hotkeys.h"
#include "image_scan.h"
#include "iv_body.h"
#include "iv_discovery.h"
#include "iv_first_person.h"
#include "iv_game.h"
#include "iv_head.h"
#ifdef UHT_DEV_INPUT
#include "iv_dev.h"
#endif
#include "iv_lean.h"
#include "iv_natives.h"
#include "iv_profile.h"
#include "iv_reticle.h"
#include "iv_view.h"
#include "native_gates.h"
#include "online_guard.h"
#include "trackers.h"

namespace uht::rage {
namespace {

namespace log = cameraunlock::logging;

constexpr auto kRetryEvery = std::chrono::seconds(2);
// GTA IV 1.2.0.59 registers 3031 natives through one function and Max Payne 3 1.0.0.x
// 3773; far fewer is not the table.
constexpr std::size_t kMinNatives = 1000;

// The table once every native the profile names is in it: a scan made while
// the game is still registering finds part of it, so a missing name means ask again.
iv::NativeTable FindTable(const setup::Image& image, const std::map<std::string, std::uint32_t>& wanted) {
    std::string why, lastWhy;
    std::size_t lastCount = 0;
    for (int attempt = 1;; ++attempt) {
        const auto t0 = std::chrono::steady_clock::now();
        auto table = iv::FindNatives(image.base, image.size, kMinNatives, why);
        if (table) {
            for (const auto& [name, hash] : wanted)
                if (!table->handlers.count(hash)) {
                    // The same count on two scans: registration is over and this build has no such native.
                    if (table->handlers.size() == lastCount)
                        throw std::runtime_error("native " + name + " is not registered in this build (" +
                                                 std::to_string(lastCount) + " natives, the same on two scans)");
                    lastCount = table->handlers.size();
                    why = std::to_string(lastCount) + " natives registered so far, " + name + " not among them";
                    table.reset();
                    break;
                }
        }
        if (table) {
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0);
            log::Line("natives: %zu registered through RVA 0x%x, %s, found in %lld ms (attempt %d)", table->handlers.size(),
                      static_cast<unsigned>(table->registrar - image.base),
                      table->registration == iv::Registration::Cell ? "each handler in a cell" : "each handler pushed",
                      static_cast<long long>(ms.count()), attempt);
            return std::move(*table);
        }
        if (why != lastWhy) log::Line("natives: %s; asking again", (lastWhy = why).c_str());
        std::this_thread::sleep_for(kRetryEvery);
    }
}

// Discovery over one copy of the image's readable pages (the rest left zero).
// A part several features need is searched for once, and a failed search
// gives the same reason each time it is asked for.
class Found {
public:
    explicit Found(const setup::Image& image) : base(image.base), image_(image.size) {
        ForEachReadable(image.base, image.size, [&](const std::uint8_t* p, std::size_t n) {
            std::memcpy(image_.data() + (reinterpret_cast<std::uintptr_t>(p) - image.base), p, n);
        });
    }

    const std::uint8_t* data() const { return image_.data(); }
    std::size_t size() const { return image_.size(); }
    const std::uintptr_t base;

    std::optional<std::uintptr_t> PlayerPed(std::string& why) { return Get(playerPed_, why, &iv::FindPlayerPed); }
    std::optional<iv::Test> LineTest(std::string& why) { return Get(lineTest_, why, &FindTest); }
    std::optional<iv::CameraTree> Tree(std::string& why) { return Get(cameraTree_, why, &iv::FindCameraTree); }

private:
    template <class T>
    struct Once {
        bool searched = false;
        std::optional<T> value;
        std::string why;
    };
    template <class T>
    std::optional<T> Get(Once<T>& once, std::string& why,
                         std::optional<T> (*find)(const std::uint8_t*, std::size_t, std::uintptr_t, std::string&)) {
        if (!once.searched) {
            once.value = find(data(), size(), base, once.why);
            once.searched = true;
        }
        if (!once.value) why = once.why;
        return once.value;
    }

    std::vector<std::uint8_t> image_;
    // GTA IV's line test, else Max Payne 3's probe.
    static std::optional<iv::Test> FindTest(const std::uint8_t* image, std::size_t size, std::uintptr_t base, std::string& why) {
        std::string ivWhy, probeWhy;
        if (const auto fn = iv::FindLineTest(image, size, base, ivWhy)) {
            const auto result = iv::FindLineTestHits(image, size, base, *fn, why);
            if (!result) return std::nullopt;
            return iv::Test{*fn, *result, std::nullopt};
        }
        if (auto probe = iv::FindProbe(image, size, base, probeWhy)) {
            const auto position = iv::FindProbeHitPosition(image, size, base, *probe, why);
            if (!position) return std::nullopt;
            probe->hit.position = *position;
            return iv::Test{probe->core, {}, *probe};
        }
        why = ivWhy + ", and " + probeWhy;
        return std::nullopt;
    }

    Once<std::uintptr_t> playerPed_;
    Once<iv::Test> lineTest_;
    Once<iv::CameraTree> cameraTree_;
};

using Handler = std::function<std::uintptr_t(const std::string&)>;

// What the hooks read for the game's life.
struct Running {
    std::optional<NativeGates> gates;
    online::Guard guard;
    std::unique_ptr<iv::first_person::Switch> firstPerson;
    iv::CameraTree sightsTree;
    std::vector<std::uint32_t> sightsTypes;
    iv::AimBlend aimBlend;
    std::uintptr_t aimCamActive = 0;
    NativeReader read = nullptr;
    bool sightsUp = false;
};
Running g_run;
std::unique_ptr<uht::view::Trackers> g_trackers;

// Trips the online guard. Disabled, not removed: a render thread may still be
// inside the detour or its trampoline, so both stay mapped and the backend
// stays loaded.
void DisableHooks(const std::string& why) {
    log::Line("online: %s reads true; taking every hook out", why.c_str());
    if (const auto s = cameraunlock::hooks::HookManager::Instance().DisableAllHooks(); s != cameraunlock::hooks::HookStatus::Ok) {
        log::Line("online: the hooks could not be taken out (%s); ending the game rather than run online",
                  cameraunlock::hooks::HookStatusToString(s));
        TerminateProcess(GetCurrentProcess(), 0xDEAD);
    }
    log::Line("online: hooks taken out, the game's code is as it shipped; the backend does nothing more");
}

// Why the pose is kept off a frame: the game is in a multiplayer session, or
// empty. The guard's own watch runs four times a second; the pose is never
// put on a frame drawn in a session it has not seen yet.
std::string InSession() {
    if (online::Tripped()) return "a multiplayer session";
    if (const std::string why = g_run.guard.Online(); !why.empty()) return "a multiplayer session (" + why + " reads true)";
    return {};
}

uht::view::LeanQuery LeanCollision(const iv::profile::Profile& p, Found& found, const Handler& handler) {
    if (!p.collision.enabled) {
        feature::Off("lean-collision", "the profile turns lean collision off");
        return {};
    }
    std::string why;
    const auto lineTest = found.LineTest(why);
    const auto playerPed = lineTest ? found.PlayerPed(why) : std::nullopt;
    const auto inVehicle =
        playerPed ? iv::FindInVehicle(found.data(), found.size(), found.base, handler(p.collision.inVehicle), why) : std::nullopt;
    if (!inVehicle) {
        feature::Off("lean-collision", "a lean can go through walls: " + why);
        return {};
    }
    if (lineTest->probe && (p.collision.lineFlags & lineTest->probe->ragdollFlags)) {
        char buf[200];
        std::snprintf(buf, sizeof(buf),
                      "[collision] line_flags 0x%x has the probe's ragdoll bit 0x%x: the probe would then hit the "
                      "player's ragdoll, which the backend does not skip",
                      p.collision.lineFlags, lineTest->probe->ragdollFlags);
        throw std::runtime_error(buf);
    }
    log::Line("lean: the world %s at RVA 0x%x (flags 0x%x) from the clean eye, skipping the player's ped "
              "on foot and its vehicle (ped +0x%x) while its byte +0x%x has 0x%x set",
              lineTest->probe ? "probe" : "line test", static_cast<unsigned>(lineTest->fn - found.base), p.collision.lineFlags, inVehicle->vehicle, inVehicle->flags,
              inVehicle->mask);
    feature::On("lean-collision");
    return iv::lean::Query({*lineTest, *playerPed, *inVehicle, p.collision.lineFlags, p.collision.radiusCm});
}

// First person drawn from the head, with the Perspective hook it needs, or
// nothing on the view when the profile has none or a part is not found.
void FirstPerson(const iv::profile::Profile& p, Found& found, const Handler& handler, NativeReader read,
                 std::uintptr_t perspective, iv::view::Extras& extras) {
    if (!p.firstPerson) {
        feature::Off("first-person", "the profile has no [first_person]");
        return;
    }
    const iv::profile::FirstPerson& fp = *p.firstPerson;
    // A profile with yield_while, which has no draw_under, reads no camera tree.
    const bool byNatives = fp.drawUnder.empty();
    std::string why;
    const auto bones = iv::FindBoneMatrix(found.data(), found.size(), found.base, handler(fp.bonePosition), why);
    const auto tree = !bones ? std::nullopt : byNatives ? std::optional<iv::CameraTree>(iv::CameraTree{}) : found.Tree(why);
    const auto links = !tree ? std::nullopt
                       : byNatives
                           ? std::optional<iv::CameraLinks>(iv::CameraLinks{})
                           : iv::FindCameraLinks(found.data(), found.size(), found.base, tree->find, why);
    const auto playerPed = links ? found.PlayerPed(why) : std::nullopt;
    if (!playerPed) {
        feature::Off("first-person", "the view stays on the game's camera: " + why);
        return;
    }
    iv::first_person::Game game{*playerPed, *bones, tree->root, tree->find, *links};
    std::string hands;
    if (byNatives) {
        game.read = read;
        for (const std::string& name : fp.yieldWhile) {
            game.yieldWhile.emplace_back(name, handler(name));
            hands += (hands.empty() ? "" : ", ") + name;
        }
        hands = hands.empty() ? "the game's camera takes the view only while a gate holds"
                              : "the game's camera takes the view while " + hands + " reads true";
    } else {
        char buf[224];
        std::snprintf(buf, sizeof(buf),
                      "camera tree at 0x%x searched by RVA 0x%x, the drawn camera followed through children +0x%x, "
                      "siblings +0x%x and +0x%x, flags +0x%x, type at vtable +0x%x",
                      static_cast<unsigned>(tree->root), static_cast<unsigned>(tree->find - found.base), links->firstChild,
                      links->nextSibling, links->previousSibling, links->flags, links->typeSlot);
        hands = buf;
    }
    log::Line("first person: bone matrices through RVA 0x%x (head bone 0x%x), %s, the render viewport's perspective setter at RVA "
              "0x%x, the player's ped through RVA 0x%x; %s at start",
              static_cast<unsigned>(*bones - found.base), fp.headBone, hands.c_str(),
              static_cast<unsigned>(perspective - found.base), static_cast<unsigned>(*playerPed - found.base),
              fp.startOn ? "on" : "off");
    if (extras.lean.query) game.trace = &iv::lean::Trace;
    else log::Line("first person: lean collision is off, so the eye is not kept out of walls");
    std::string carryWhy = extras.lean.query ? "" : "lean collision, which finds the vehicle he is in, is off";
    const auto matrix = extras.lean.query ? iv::FindEntityMatrix(found.data(), found.size(), found.base, *bones, carryWhy)
                                          : std::nullopt;
    if (matrix) {
        game.carrier = &iv::lean::Carrier;
        game.entityMatrix = *matrix;
        log::Line("first person: the head bone, read as the player's skeleton was last built, is moved by as much as "
                  "his vehicle or ped (matrix at +0x%x) has moved since the last frame",
                  *matrix);
    } else {
        log::Line("first person: the eye is placed from the head bone as the player's skeleton was last built, not "
                  "moved with what he rides: %s",
                  carryWhy.c_str());
    }
    g_run.firstPerson = std::make_unique<iv::first_person::Switch>(fp, game);
    extras.firstPerson = g_run.firstPerson.get();
    extras.perspective = perspective;
    feature::On("first-person");
    if (fp.strafeTask.empty()) {
        log::Line("first person: the profile names no strafe_task, so the player's body turns as the game turns it");
        return;
    }
    const auto taskVtable = iv::FindVtable(found.data(), found.size(), found.base, fp.strafeTask, why);
    const auto task = taskVtable ? iv::FindMoveTask(found.data(), found.size(), found.base, *taskVtable, why) : std::nullopt;
    if (!task) {
        log::Line("first person: the player's body turns as the game turns it: %s", why.c_str());
        return;
    }
    log::Line("first person: %s's update at RVA 0x%x strafes while its byte +0x%x is set (asked for at +0x%x, the stick's "
              "ratio at +0x%x); the blender (ped +0x%x, ratios at +0x%x and +0x%x, strafing bit 0x%x of +0x%x) is told "
              "through RVA 0x%x, the ped turns to its +0x%x and its matrix is at +0x%x",
              fp.strafeTask.c_str(), static_cast<unsigned>(task->update - found.base), task->strafes, task->asked, task->ratio,
              task->blender, task->aside, task->ahead, task->strafing, task->flags,
              static_cast<unsigned>(task->setStrafing - found.base), task->desiredHeading, task->matrix);
    std::optional<iv::FollowCamera> camera;
    if (fp.followCamera.empty()) {
        log::Line("first person: the profile names no follow_camera, so the game's camera turns as the game turns it");
    } else {
        const auto cameraVtable = iv::FindVtable(found.data(), found.size(), found.base, fp.followCamera, why);
        camera = cameraVtable ? iv::FindFollowCamera(found.data(), found.size(), found.base, *cameraVtable, why) : std::nullopt;
        if (camera)
            log::Line("first person: %s's update at RVA 0x%x takes its direction from where it stood, its +0x%x",
                      fp.followCamera.c_str(), static_cast<unsigned>(camera->update - found.base), camera->position);
        else
            log::Line("first person: the game's camera turns as the game turns it: %s", why.c_str());
    }
    iv::body::Install(*task, camera, *playerPed, [] { return g_run.firstPerson->BodyHeading(); });
    extras.frame = &iv::body::Frame;
}

// Whether the sights are up, read from the camera tree or the aim camera's
// blend, or empty.
std::function<bool()> Aiming(const iv::profile::Profile& p, Found& found, const Handler& handler, NativeReader read) {
    if (!p.adsAimBlend.empty()) {
        std::string why;
        const std::uintptr_t active = handler(p.adsAimBlend);
        const auto blend = iv::FindAimBlend(found.data(), found.size(), found.base, active, why);
        if (!blend) {
            feature::Off("ads", "the sights are not read: " + why);
            return {};
        }
        g_run.aimBlend = *blend;
        g_run.aimCamActive = active;
        g_run.read = read;
        log::Line("ads: sights are up while %s reads true and the active camera (camera manager at RVA 0x%x, +0x%x) is "
                  "the aim camera (vtable RVA 0x%x) and has blended past half way to its aimed framing (+0x%x); the aim "
                  "mode says what that does",
                  p.adsAimBlend.c_str(), static_cast<unsigned>(blend->manager - found.base), blend->camera,
                  static_cast<unsigned>(blend->vtable - found.base), blend->blend);
        feature::On("ads");
        return [] {
            // The native first, then the class: the blend is a field of the aim camera only.
            const std::uint8_t* camera =
                g_run.read(g_run.aimCamActive)
                    ? *reinterpret_cast<const std::uint8_t* const*>(g_run.aimBlend.manager + g_run.aimBlend.camera)
                    : nullptr;
            const bool up = camera && *reinterpret_cast<const std::uintptr_t*>(camera) == g_run.aimBlend.vtable &&
                            *reinterpret_cast<const float*>(camera + g_run.aimBlend.blend) > 0.5f;
            if (up != g_run.sightsUp) {
                g_run.sightsUp = up;
                log::Line("ads: the sights are %s", up ? "up" : "down");
            }
            return up;
        };
    }
    if (p.adsCameraTypes.empty()) {
        feature::Off("ads", uht::profile::AdsOff(p, "no profile says which of the game's cameras are its sights"));
        return {};
    }
    std::string why;
    const auto tree = found.Tree(why);
    if (!tree) {
        feature::Off("ads", "the sights are not read: " + why);
        return {};
    }
    g_run.sightsTree = *tree;
    g_run.sightsTypes = p.adsCameraTypes;
    std::string types;
    for (std::uint32_t t : g_run.sightsTypes) types += (types.empty() ? "" : ", ") + std::to_string(t);
    log::Line("ads: sights are up while camera type %s is in the camera tree (searched by RVA 0x%x); the aim mode says "
              "what that does",
              types.c_str(), static_cast<unsigned>(g_run.sightsTree.find - found.base));
    feature::On("ads");
    return [] {
        void* root = iv::CameraRoot(g_run.sightsTree.root);
        if (!root) return false;
        for (std::uint32_t type : g_run.sightsTypes)
            if (iv::HasCamera(g_run.sightsTree.find, root, type)) return true;
        return false;
    };
}

void HeadLook(Found& found) {
    std::string why, pedWhy;
    const auto look = iv::FindHeadLook(found.data(), found.size(), found.base, why);
    if (!look) {
        // Max Payne 3's head look is the ped's own.
        const auto pedLook = iv::FindPedLook(found.data(), found.size(), found.base, pedWhy);
        const auto playerPed = pedLook ? found.PlayerPed(pedWhy) : std::nullopt;
        if (!playerPed) {
            feature::Off("head", "the player's head moves only as the game animates it: " + why + ", and " + pedWhy);
            return;
        }
        log::Line("head: the ped head look at RVA 0x%x asks the ped's IK manager (+0x%x) through RVA 0x%x",
                  static_cast<unsigned>(pedLook->function - found.base), pedLook->ik,
                  static_cast<unsigned>(pedLook->look - found.base));
        iv::head::InstallPed(*pedLook, *playerPed);
        feature::On("head");
        return;
    }
    const auto playerPed = found.PlayerPed(why);
    if (!playerPed) {
        feature::Off("head", "the player's head moves only as the game animates it: " + why);
        return;
    }
    log::Line("head: the follow camera's head look at RVA 0x%x asks the ped's IK manager (+0x%x) through RVA 0x%x "
              "and ends it through RVA 0x%x",
              static_cast<unsigned>(look->function - found.base), look->ik, static_cast<unsigned>(look->look - found.base),
              static_cast<unsigned>(look->abort - found.base));
    iv::head::Install(*look, *playerPed);
    feature::On("head");
}

void Reticle(const iv::profile::Profile& p, Found& found, [[maybe_unused]] const std::wstring& dir) {
    if (!p.reticle) {
        feature::Off("crosshair", "the profile has no [reticle], so the crosshair stays where the game draws it");
        return;
    }
    std::string why, layoutWhy;
    const auto point = iv::FindReticlePoint(found.data(), found.size(), found.base, why);
    if (!point) {
        // Max Payne 3's crosshair is a UI element the layout centres.
        const auto vtable = iv::FindVtable(found.data(), found.size(), found.base, "UICrosshair", layoutWhy);
        const auto layout =
            vtable ? iv::FindCrosshairLayout(found.data(), found.size(), found.base, *vtable, layoutWhy) : std::nullopt;
        const auto lineTest = layout ? found.LineTest(layoutWhy) : std::nullopt;
        const auto playerPed = lineTest ? found.PlayerPed(layoutWhy) : std::nullopt;
        if (!playerPed) {
            hold::Missing("crosshair", why + ", and " + layoutWhy);
            return;
        }
        log::Line("reticle: the UI layout at RVA 0x%x places the UICrosshair (vtable RVA 0x%x) at its +0x%x and +0x%x; "
                  "line test at RVA 0x%x, player ped at RVA 0x%x",
                  static_cast<unsigned>(layout->layout - found.base), static_cast<unsigned>(*vtable - found.base),
                  layout->across, layout->down, static_cast<unsigned>(lineTest->fn - found.base),
                  static_cast<unsigned>(*playerPed - found.base));
        iv::reticle::InstallLayout({layout->layout, *vtable, layout->across, layout->down, *lineTest, *playerPed},
                                   p.reticle->distanceCm / 100.0, p.reticle->lineFlags);
        feature::On("crosshair");
        return;
    }
    const auto lineTest = found.LineTest(why);
    const auto playerPed = lineTest ? found.PlayerPed(why) : std::nullopt;
    if (!playerPed) {
        hold::Missing("crosshair", why);
        return;
    }
    log::Line("reticle: point getter at RVA 0x%x (the aim camera's +0x%x), called only from RVA 0x%x, line test at "
              "RVA 0x%x, player ped at RVA 0x%x",
              static_cast<unsigned>(point->function - found.base), point->pointOffset,
              static_cast<unsigned>(point->hud - found.base), static_cast<unsigned>(lineTest->fn - found.base),
              static_cast<unsigned>(*playerPed - found.base));
    iv::reticle::Install({point->function, *lineTest, *playerPed}, p.reticle->distanceCm / 100.0, p.reticle->lineFlags);
    feature::On("crosshair");
#ifdef UHT_DEV_INPUT
    iv::dev::StartGiveWeapon(dir, found.data(), found.size(), found.base, point->hud, *playerPed);
#endif
}

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    static const iv::profile::Profile gameProfile = iv::profile::Load(dir + L"\\profiles", setup::ExeName());
    const iv::profile::Profile& p = gameProfile;
    log::Line("profile: %s (%s)", p.name.c_str(), p.source.c_str());

    const setup::Image image = setup::MainImage();
    const iv::NativeTable table = FindTable(image, p.natives);
    const Handler handler = [&](const std::string& name) {
        const auto it = table.handlers.find(p.natives.at(name));
        if (it == table.handlers.end()) throw std::runtime_error("native " + name + " is not registered in this build");
        return it->second;
    };
    const NativeReader read = iv::ReaderFor(table.registration);
    g_run.guard = {{}, read};
    for (const std::string& name : p.online) g_run.guard.natives.emplace_back(name, handler(name));
    if (const std::string why = g_run.guard.Online(); !why.empty()) {
        log::Line("online: %s reads true at startup; the backend does not run in a multiplayer game and unloads", why.c_str());
        FreeLibraryAndExitThread(self, 0);
    }
    g_run.gates.emplace(p.gates, handler, read);
#ifdef UHT_DEV_INPUT
    {
        std::vector<std::pair<std::string, std::uintptr_t>> watched;
        for (const std::string& name : iv::dev::WatchedNames(dir)) {
            if (!p.natives.count(name)) throw std::runtime_error("dev: CameraUnlockWatch.txt names " + name + ", not in [natives]");
            watched.emplace_back(name, handler(name));
        }
        if (!watched.empty()) iv::dev::Watch(std::move(watched), read);
    }
#endif

    const auto t0 = std::chrono::steady_clock::now();
    Found found(image);
    std::string why;
    const auto vtable = iv::FindVtable(found.data(), found.size(), image.base, p.viewport.viewportClass, why);
    if (!vtable) throw std::runtime_error("view: " + why);
    const auto renderViewport = iv::FindRenderViewport(found.data(), found.size(), image.base, *vtable, why);
    if (!renderViewport) throw std::runtime_error("view: " + why);
    const auto setter = iv::FindCameraSetter(found.data(), found.size(), image.base, why);
    if (!setter) throw std::runtime_error("view: " + why);
    const auto perspective = iv::FindPerspective(found.data(), found.size(), image.base, why);
    if (!perspective) throw std::runtime_error("view: " + why);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    log::Line("view: %s vtable at RVA 0x%x, its render viewport at +0x%x; render viewport camera setter at RVA 0x%x (camera at "
              "+0x%x), the render viewport's perspective setter at RVA 0x%x (lens at +0x%x, projection at +0x%x), found in %lld ms",
              p.viewport.viewportClass.c_str(), static_cast<unsigned>(*vtable - image.base), *renderViewport,
              static_cast<unsigned>(setter->function - image.base), setter->camera,
              static_cast<unsigned>(perspective->function - image.base), perspective->lens, perspective->projection,
              static_cast<long long>(ms));

    setup::StartHooks();
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    iv::view::Extras extras;
    extras.lean = LeanCollision(p, found, handler);
    FirstPerson(p, found, handler, read, perspective->function, extras);
    extras.aiming = Aiming(p, found, handler, read);
    // The first-person key is offered only where first person was found.
    GameDefaults defaults = uht::profile::Defaults(p);
    defaults.firstPerson = g_run.firstPerson != nullptr;
    const Config config = config::Load(dir, defaults);
    // On once every hook is in, so a reticle hook that fails to go in leaves the view clean rather
    // than posed with the reticle off the shot.
    uht::view::SetTrackingEnabled(false);
    setup::SetYaw(config.world_space_yaw, p.worldSpaceYaw);
    g_trackers = std::make_unique<uht::view::Trackers>(config);
    iv::view::Install(setter->function, {*vtable, *renderViewport, perspective->projection}, g_trackers->Of(0),
                      [] {
#ifdef UHT_DEV_INPUT
                          iv::dev::WatchTick();
#endif
                          return g_run.gates->Held();
                      },
                      &InSession, p.zoom.enabled, extras);
    HeadLook(found);
    Reticle(p, found, dir);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    feature::Off("light-follow", p.lightAbsent.empty() ? "the x86 RAGE backend turns no carried light with the head" : p.lightAbsent);
    log::Line("online: single player; watching for a multiplayer game");
    online::Watch(g_run.guard, &DisableHooks);
#ifdef UHT_DEV_INPUT
    dev::StartIsolatedInputIfAsked(dir);
#endif
    std::function<void()> flip;
    if (g_run.firstPerson) flip = [] { g_run.firstPerson->Flip(); };
    hotkeys::Register(config, *g_trackers, static_cast<bool>(extras.aiming), std::move(flip));
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::rage
