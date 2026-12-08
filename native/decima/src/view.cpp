// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <vector>
#include <stdexcept>
#include <string>
#include <string_view>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "decima_math.h"
#include "game.h"
#include "held.h"
#include "swoop.h"

namespace uht::decima::view {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;

using UpdateFn = void(__fastcall*)(void* rep, void* frame);
// It returns nothing the game uses, but callers tail-jump into it, so whatever it leaves in rax is passed on.
using BarFn = std::uintptr_t(__fastcall*)(void* mode, std::uint32_t id, float seconds);

// More components than any entity carries; a count past it is not a live array.
constexpr std::uint32_t kMaxComponents = 512;
constexpr int kKept = 8;

struct Kept {
    Transform clean, posed;
    std::uint32_t frame;
    std::uint64_t used;
};

struct State {
    Setup setup;
    std::unique_ptr<rtti::Types> types;
    std::unique_ptr<uht::view::PoseApplier> applier;
    UpdateFn original = nullptr;
    BarFn barOriginal = nullptr;
    // The sync every camera's copy shares in its vtable's slot 2: how a copy is told to be a camera's.
    std::uintptr_t sync = 0;
    std::uintptr_t localPlayer = 0, isAiming = 0;
    // Whether an update is posing: the applier and the caches below are used by one thread at a time.
    std::atomic<bool> busy{false};
    std::atomic<bool> dead{false};
    bool loggedFirst = false;
    // Said from any thread that updates a camera's copy.
    SRWLOCK sayLock = SRWLOCK_INIT;
    std::string lastSaid;
    // Whether a class record derives from Humanoid, as asked.
    std::map<std::uint32_t, bool> humanoid;
    // The drawn camera's component classes and the components, refilled each frame.
    std::vector<std::uint32_t> components;
    std::vector<std::uintptr_t> componentAt;
    // First person: whether the player has switched it on (FirstPersonKey, any thread); the camera interface whose
    // subjective camera flag the backend set and has to clear again, 0 for none (read by Die and without the lock);
    // whether the flag last could not be written, whether the view was last seen at the player's eye, and the reason
    // first person last gave way, as logged ("" while it has not).
    std::atomic<bool> firstPerson{false};
    std::atomic<std::uintptr_t> owned{0};
    bool unwritable = false, atEye = false;
    std::string gaveWay;
    // The offset of the pointer to the DSCameraMode in a DSThirdPersonPlayerCameraComponent (0 until found), and the
    // component last looked in without finding it.
    std::uint32_t modeField = 0;
    std::uintptr_t modeProbed = 0;
    // The copies holding a pose: each one's address (read by any update without
    // the lock, written under it), the clean transform the pose was made from,
    // the pose and the copy's frame number when posed. A copy whose transform
    // still holds its pose has not been written by the game since, so its clean
    // view is the one kept, never the posed one. A copy is put back only from its
    // own update, when it is alive; one that is never updated again is dropped
    // when its slot is needed.
    std::atomic<std::uintptr_t> keptAt[kKept];
    Kept kept[kKept];
};

State* g = nullptr;

void Say(std::string_view why) {
    AcquireSRWLockExclusive(&g->sayLock);
    const bool fresh = g->lastSaid != why;
    if (fresh) g->lastSaid = why;
    ReleaseSRWLockExclusive(&g->sayLock);
    if (fresh) log::Line("view: %.*s", static_cast<int>(why.size()), why.data());
}

// The camera interface, 0 while the game has none.
std::uintptr_t Interface() { return game::Read<std::uintptr_t>(game::At(g->setup.found.subjective.interface)).value_or(0); }

// Clears the subjective camera flag the backend set, if it set one on the interface the game still has. One the game
// set itself is left alone.
void LetGo() {
    const std::uintptr_t at = g->owned.exchange(0);
    if (at && at == Interface()) game::SetBits(at + g->setup.found.subjective.flags, g->setup.found.subjective.mask, false);
}

// Stops posing for good: nothing may unwind through the game's frames.
void Die(const char* what) {
    g->dead.store(true);
    LetGo();
    log::Line("FATAL: view: %s; the view is drawn as the game makes it from here on", what);
}

// The class record an object's vtable names in its first slot, 0 when it names none.
std::uint32_t ClassOf(std::uintptr_t object) {
    const std::uintptr_t vtable = game::Read<std::uintptr_t>(object).value_or(0);
    const std::uintptr_t getter = game::Read<std::uintptr_t>(vtable).value_or(0);
    std::uint8_t code[8];
    const std::uintptr_t base = game::At(0);
    if (getter <= base || getter - base >= g->setup.image->SizeOfImage() || !cameraunlock::memory::SafeCopy(code, getter, sizeof code)) return 0;
    return rtti::RecordOfGetter(code, static_cast<std::uint32_t>(getter - base)).value_or(0);
}

// The class records of an entity's components, in order, into `out`, and the components into `at`; 0 for a class
// whose vtable names none.
void Components(std::uintptr_t entity, std::vector<std::uint32_t>& out, std::vector<std::uintptr_t>& at) {
    out.clear();
    at.clear();
    const std::uintptr_t array = entity + g->setup.found.entityComponents;
    const rtti::ArrayLayout& layout = g->setup.found.componentArray;
    const std::uint32_t count = game::Read<std::uint32_t>(array + layout.count).value_or(0);
    const std::uintptr_t items = game::Read<std::uintptr_t>(array + layout.items).value_or(0);
    if (count > kMaxComponents || !items) return;
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uintptr_t c = game::Read<std::uintptr_t>(items + i * sizeof(std::uintptr_t)).value_or(0);
        if (c) {
            out.push_back(ClassOf(c));
            at.push_back(c);
        }
    }
}

// The class of the object a field may or may not point to, 0 for none: read only where the pointer and its vtable can
// be read without a fault. A guarded read does not make a fault safe here: the game's own crash handler sees it first and
// stops the game behind its error dialog (rig runs f10 and f12, 2026-11-26, a probe of the component's fields).
std::uint32_t ClassAt(std::uintptr_t p) {
    if (!cameraunlock::memory::RangeReadable(p, sizeof(std::uintptr_t))) return 0;
    const std::uintptr_t vtable = *reinterpret_cast<const std::uintptr_t*>(p);
    const std::uintptr_t base = game::At(0);
    if (vtable <= base || vtable - base + sizeof(std::uintptr_t) > g->setup.image->SizeOfImage()) return 0;
    return ClassOf(p);
}

// The DSCameraMode a DSThirdPersonPlayerCameraComponent points to, 0 for none. Which of its fields that is goes
// unrecorded in the game's reflection, so it is the pointer field naming that class, looked for once per component
// until found and read at the same offset after.
std::uintptr_t CameraMode(std::uintptr_t component) {
    const found::Classes& k = g->setup.found.classes;
    if (!g->modeField) {
        if (component == g->modeProbed) return 0;
        g->modeProbed = component;
        for (std::uint32_t at = 8; at + 8 <= k.thirdPersonCameraSize && !g->modeField; at += 8) {
            const std::uintptr_t p = game::Read<std::uintptr_t>(component + at).value_or(0);
            if (p && ClassAt(p) == k.cameraMode) g->modeField = at;
        }
        if (!g->modeField) {
            log::Line("photo mode: the player's DSThirdPersonPlayerCameraComponent (%p) points to no DSCameraMode, so photo mode is not "
                      "held while it is drawn", reinterpret_cast<void*>(component));
            return 0;
        }
        log::Line("photo mode: the player's DSCameraMode is at +0x%X of its DSThirdPersonPlayerCameraComponent", g->modeField);
    }
    const std::uintptr_t mode = game::Read<std::uintptr_t>(component + g->modeField).value_or(0);
    return mode && ClassAt(mode) == k.cameraMode ? mode : 0;
}

// The game's subjective camera bars photo mode while it is on and for a second after (found::Photo). While first
// person is wanted its bar goes in with 0 seconds instead, so the game drops it on its next frame and photo mode
// opens from first person. Called on the game's thread, in its own call.
std::uintptr_t __fastcall Bar(void* mode, std::uint32_t id, float seconds) {
    if (id == g->setup.found.photo.subjectiveId && seconds != 0 && g->firstPerson.load() && !g->dead.load()) {
        log::Line("first person: the subjective camera's bar on photo mode (%.1f s) is put in with 0 s", seconds);
        seconds = 0;
    }
    return g->barOriginal(mode, id, seconds);
}

bool IsHumanoid(std::uintptr_t entity) {
    const std::uint32_t cls = ClassOf(entity);
    if (!cls) return false;
    const auto it = g->humanoid.find(cls);
    if (it != g->humanoid.end()) return it->second;
    return g->humanoid[cls] = g->types->DerivesFrom(cls, g->setup.found.classes.humanoid);
}

// The game's exported `fn(arg)`, found in its image at setup. A fault in it is the game's and is left to crash it.
std::uintptr_t CallGame(std::uintptr_t fn, std::uintptr_t arg) { return reinterpret_cast<std::uintptr_t(__fastcall*)(std::uintptr_t)>(fn)(arg); }

// Whether the view's eye is at the character's head: within kEyeReach of the character's position across the ground.
// The game's third-person camera keeps 3 to 5 m back, the subjective camera's eye 0.05 to 0.35 m from it, further
// the further the view looks down (rig runs e4 and e4b, 2026-11-25, in the prologue).
constexpr double kEyeReach = 0.6;
bool AtEye(std::uintptr_t character, const V3& eye) {
    const std::optional<Transform> at = game::Read<Transform>(character + g->setup.found.entityTransform);
    return at && std::hypot(eye.x - at->position[0], eye.y - at->position[1]) < kEyeReach;
}

// Keeps the subjective camera's flag set, as DSCameraInterface_sExportedSetEnableForceSubjectiveCameraMode sets it,
// with the camera's way in taking as long as the swoop: set again each frame the game has it clear, a camera
// interface made anew on a load included. False when the interface is not made or does not read.
bool Hold() {
    const found::Subjective& j = g->setup.found.subjective;
    const std::uintptr_t iface = Interface();
    if (!iface) return false;
    const std::optional<std::uint8_t> flags = game::Read<std::uint8_t>(iface + j.flags);
    if (!flags) return false;
    if (*flags & j.mask) return true;
    const float seconds = static_cast<float>(uht::flight::kFlightSeconds);
    if (!cameraunlock::memory::SafeWriteBytes(iface + j.seconds, &seconds, sizeof seconds)) return false;
    const std::optional<std::uint8_t> was = game::SetBits(iface + j.flags, j.mask, true);
    if (!was) return false;
    if (!(*was & j.mask)) g->owned.store(iface);
    // Die may have let go between the store and here; the flag is not left set behind a stopped backend.
    if (g->dead.load()) LetGo();
    return true;
}

// First person this frame: the subjective camera forced while the player wants it and `held` (why the pose is held,
// "" when it is not) gives no reason, and let go otherwise. `character` is the player's, 0 for none, and `eye` where
// the game's view is this frame.
void FirstPerson(std::uintptr_t character, const std::string& held, const V3& eye = {}) {
    const bool wanted = g->firstPerson.load();
    const bool on = wanted && character && held.empty();
    const std::string why = on || !wanted ? "" : held;
    if (why != g->gaveWay) {
        if (!why.empty()) log::Line("first person shows the game's camera: %s", why.c_str());
        g->gaveWay = why;
    }
    if (!on) {
        LetGo();
    } else {
        const bool unwritable = !Hold();
        if (unwritable != g->unwritable) {
            g->unwritable = unwritable;
            log::Line(unwritable ? "first person: the game's camera interface does not read, so its subjective camera cannot be asked for"
                                 : "first person: the game's subjective camera is asked for");
        }
        if (unwritable) return;
    }
    const bool atEye = on && AtEye(character, eye);
    if (atEye != g->atEye) {
        g->atEye = atEye;
        log::Line(atEye ? "first person: the view is at the player's eye (the game's own subjective camera)" : "first person: the view is not at the player's eye");
    }
}

// The camera on top of the player's camera stack, read as Player_ExportedGetLastActivatedCamera
// reads it but without its lock: a read torn by a push or pop only fails the comparison with the
// camera being updated, for one frame.
std::uintptr_t TopCamera(std::uintptr_t player) {
    const found::Script& s = g->setup.found.script;
    const int count = game::Read<int>(player + s.stackCount).value_or(0);
    const std::uintptr_t entries = game::Read<std::uintptr_t>(player + s.stackEntries).value_or(0);
    if (count <= 0 || !entries) return 0;
    const std::uintptr_t target =
        game::Read<std::uintptr_t>(entries + (static_cast<std::uintptr_t>(count) - 1) * s.stackStride + s.stackField).value_or(0);
    return target ? target - s.stackCamera : 0;
}

int KeptSlot(std::uintptr_t rep) {
    for (int i = 0; i < kKept; ++i)
        if (g->keptAt[i].load() == rep) return i;
    return -1;
}

bool HoldsPose(std::uintptr_t rep, int slot) {
    return std::memcmp(reinterpret_cast<const void*>(rep + g->setup.found.rep.transform), &g->kept[slot].posed, sizeof(Transform)) == 0;
}

// Puts the copy back to its clean view if it still holds its pose, and forgets it.
void Unpose(std::uintptr_t rep, int slot) {
    if (HoldsPose(rep, slot)) std::memcpy(reinterpret_cast<void*>(rep + g->setup.found.rep.transform), &g->kept[slot].clean, sizeof(Transform));
    g->keptAt[slot].store(0);
}

void Pose(std::uintptr_t rep, std::uintptr_t camera, std::uintptr_t player) {
    const found::Found& f = g->setup.found;
    int slot = KeptSlot(rep);
    const std::uint32_t frame = *reinterpret_cast<const std::uint32_t*>(rep + f.rep.frame);
    const bool holds = slot >= 0 && HoldsPose(rep, slot);
    // The update is called again in a frame it has done; the copy already holds this frame's pose.
    if (holds && g->kept[slot].frame == frame) return;
    // The clean view is what the game last wrote into the copy, the same moment's view every other
    // copy is drawn from; the entity itself may be mid-write on the logic thread.
    Transform t;
    std::memcpy(&t, holds ? static_cast<const void*>(&g->kept[slot].clean) : reinterpret_cast<const void*>(rep + f.rep.transform), sizeof t);
    const std::optional<View> clean = ReadView(t);
    const float fov = game::Read<float>(rep + f.rep.fov).value_or(0), zoom = game::Read<float>(rep + f.rep.zoom).value_or(0);
    const double fovH = zoom > 0 ? fov / zoom : 0;
    if (!clean || !std::isfinite(fovH) || fovH < 1 || fovH > 170) {
        FirstPerson(0, "the camera's render copy does not read as a camera");
        Say("the camera's render copy does not read as a camera (its transform, FOV or zoom out of range); the pose is held off");
        g->applier->NoPose();
        if (slot >= 0) Unpose(rep, slot);
        return;
    }
    if (!g->loggedFirst) {
        g->loggedFirst = true;
        log::Line("view: first frame at (%.2f %.2f %.2f) m looking (%.3f %.3f %.3f), fov %.1f, zoom %.2f, on thread %lu", clean->eye.x,
                  clean->eye.y, clean->eye.z, clean->forward.x, clean->forward.y, clean->forward.z, fov, zoom, GetCurrentThreadId());
    }
    const std::uintptr_t c = game::Read<std::uintptr_t>(player + f.script.playerEntity).value_or(0);
    const auto heldBy = [&]() -> std::string {
        if (!c) return "the local player has no character";
        const std::optional<std::uint8_t> flags = game::Read<std::uint8_t>(c + f.script.deadFlags);
        if (!flags) return "the player's character does not read";
        const bool playerDead = ((*flags >> f.script.deadBit) & 1) != 0;
        held::Camera cam;
        // The class and component names are read only for a reason that gives them.
        if (!playerDead) {
            cam.cls = ClassOf(camera);
            if (cam.cls == f.classes.cameraEntity) {
                Components(camera, g->components, g->componentAt);
                for (std::size_t i = 0; i < g->components.size(); ++i) {
                    const std::uint32_t k = g->components[i];
                    if (k == f.classes.thirdPersonCamera || k == f.classes.engineThirdPersonCamera) cam.thirdPerson = true;
                    if (k == f.classes.thirdPersonCamera) {
                        const std::uintptr_t mode = CameraMode(g->componentAt[i]);
                        cam.photo = mode && game::Read<std::uint8_t>(mode + f.photo.open).value_or(0) != 0;
                    }
                }
                if (!cam.thirdPerson)
                    for (const std::uint32_t k : g->components)
                        cam.components += (cam.components.empty() ? "" : ", ") + (k ? g->types->NameAt(k) : std::string("?"));
            } else if (cam.cls) {
                cam.name = g->types->NameAt(cam.cls);
            }
        }
        return held::For(f.classes, cam, playerDead);
    };
    const std::string held = heldBy();
    FirstPerson(c, held, clean->eye);
    const auto aiming = [&]() { return c && IsHumanoid(c) && (CallGame(g->isAiming, c) & 0xFF) != 0; };
    Vec3 location;
    Rot rotation;
    ToShared(*clean, location, rotation);
    g->applier->Compute(1, location, rotation, uht::view::DrawnFov(fovH), [&]() { return held; }, {}, aiming);
    pose::HeadPose head;
    if (!g->applier->Last(head)) {
        if (slot >= 0) Unpose(rep, slot);
        return;
    }
    if (slot < 0) {
        slot = 0;
        for (int i = 0; i < kKept; ++i) {
            if (!g->keptAt[i].load()) {
                slot = i;
                break;
            }
            if (g->kept[i].used < g->kept[slot].used) slot = i;
        }
        g->keptAt[slot].store(rep);
    }
    Kept& k = g->kept[slot];
    k.clean = t;
    WriteView(FromShared(location, rotation), t);
    k.posed = t;
    k.frame = frame;
    k.used = GetTickCount64();
    std::memcpy(reinterpret_cast<void*>(rep + f.rep.transform), &t, sizeof t);
}

// Poses the copy `r` when it is the camera on top of the player's stack, and puts back one that held a pose.
void PoseCopy(std::uintptr_t r) {
    const std::uintptr_t camera = game::Read<std::uintptr_t>(r + g->setup.found.rep.entity).value_or(0);
    if (!camera) return;
    const std::uintptr_t player = CallGame(g->localPlayer, 0);
    if (!player) Say("there is no local player (a menu or a load); the pose is held off");
    const bool top = player && TopCamera(player) == camera;
    // Every other camera's copy is drawn as the game wrote it, without waiting on the top one's. With no player, first
    // person lets the subjective camera go from here, if no other update has the lock at the moment.
    if (!top && KeptSlot(r) < 0) {
        bool idle = false;
        if (!player && g->owned.load() && g->busy.compare_exchange_strong(idle, true)) {
            FirstPerson(0, "there is no local player (a menu or a load)");
            g->busy.store(false);
        }
        return;
    }
    // The top copy waits its turn, or it would be drawn clean this frame; a copy only being put back can wait a frame.
    for (bool idle = false; !g->busy.compare_exchange_weak(idle, true); idle = false) {
        if (!top) return;
        YieldProcessor();
    }
    try {
        if (!top) {
            if (!player) {
                g->applier->NoPose();
                FirstPerson(0, "there is no local player (a menu or a load)");
            }
            if (const int slot = KeptSlot(r); slot >= 0) Unpose(r, slot);
        } else {
            Pose(r, camera, player);
        }
    } catch (const std::exception& e) {
        Die(e.what());
    } catch (...) {
        Die("a C++ exception that is not a std::exception");
    }
    g->busy.store(false);
}

// Every render copy is updated through here each frame. Slot 2 of the vtable, the sync, is shared by
// CameraEntityRep, SequenceCameraEntityRep and FlyoverCameraEntityRep among others (read in ds.exe), whose
// copies are laid out alike, so it tells a camera's copy. Whichever is the camera on top of the player's stack
// is handed to Pose, so a cutscene's or a flyover's camera reaches the hold in held.h and the pose eases out and
// back in around it; only a plain CameraEntity's is posed.
void __fastcall Update(void* rep, void* frame) {
    g->original(rep, frame);
    const std::uintptr_t r = reinterpret_cast<std::uintptr_t>(rep);
    const std::uintptr_t vtable = *reinterpret_cast<const std::uintptr_t*>(r);
    if (!g->dead.load() && *reinterpret_cast<const std::uintptr_t*>(vtable + 2 * 8) == g->sync) PoseCopy(r);
}

}  // namespace

void ToggleFirstPerson() {
    if (g->dead.load()) {
        log::Line("first person: FirstPersonKey does nothing, the view stopped after a fault (FATAL above)");
        return;
    }
    const bool on = !g->firstPerson.load();
    g->firstPerson.store(on);
    log::Line("first person: switched %s with FirstPersonKey", on ? "on" : "off");
}

void Install(uht::view::Trackers& trackers, const Config& config, const profile::Profile& profile, const Setup& setup) {
    g = new State();
    g->setup = setup;
    g->types = std::make_unique<rtti::Types>(*setup.image, std::vector<std::string>{});
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(profile.zoom.enabled);
    g->applier->SetHorizonLean(profile.position.horizon);
    g->applier->SetTurnOnAxes(true);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    const found::Script& s = setup.found.script;
    g->localPlayer = game::At(s.getLocalPlayer);
    g->isAiming = game::At(s.isAiming);
    g->sync = game::At(setup.found.rep.sync);
    // The bar's detour goes in first: on its own it changes nothing until first person is on.
    hooks::InstallHookOrThrow(game::At(setup.found.photo.bar), reinterpret_cast<void*>(&Bar), reinterpret_cast<void**>(&g->barOriginal), "the camera mode's bar on photo mode");
    log::Line("view: the camera mode's bar on photo mode (%p) hooked", reinterpret_cast<void*>(game::At(setup.found.photo.bar)));
    hooks::InstallHookOrThrow(game::At(setup.found.rep.update), reinterpret_cast<void*>(&Update), reinterpret_cast<void**>(&g->original), "the render copies' update");
    log::Line("view: the render copies' update (%p) hooked", reinterpret_cast<void*>(game::At(setup.found.rep.update)));
}

}  // namespace uht::decima::view
