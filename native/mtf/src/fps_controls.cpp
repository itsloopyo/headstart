// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "fps_controls.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "fps_find.h"
#include "fps_look.h"
#include "hook.h"
#include "insn.h"
#include "mem.h"
#include "props.h"
#include "skeleton.h"

namespace uht::mtf::fps {
namespace {

namespace log = ::cameraunlock::logging;

// How far into the play camera its sub-cameras are looked for, and how far
// into it the pointer to the one in use.
constexpr std::uint32_t kCameraSpan = 0x8000, kActiveSpan = 0x400;
// How often a play camera whose layout was not found is looked at again.
constexpr double kRetryMs = 1000.0;
// A camera nearer its target than this has no heading to keep.
constexpr double kLeastDistCm = 1.0;
// What the view published is acted on only this soon after: a load or a
// death stops the camera update while moves may go on.
constexpr double kFreshMs = 100.0;
// How many instructions of the move are read for its return.
constexpr int kMoveInsns = 4096;
// How long the body is left to the game after it turned him over a turn of ours.
constexpr double kBodyHeldMs = 250.0;

using Move0 = void(__fastcall*)(void* self, void* edx);
using Move2 = void(__fastcall*)(void* self, void* edx, std::uint32_t a, std::uint32_t b);

struct State {
    const dti::Registry* reg = nullptr;
    profile::FirstPersonControls section;
    std::uint32_t eye = 0, target = 0, up = 0, pos = 0, quat = 0;
    std::set<std::uint32_t> anglesVtables;
    std::uintptr_t subCameraDti = 0;
    // The angles' fields: the yaw and pitch, or the points it looks from and at.
    std::uint32_t yawAt = 0, pitchAt = 0, fromAt = 0, lookAt = 0;
    std::uintptr_t cameraDti = 0, followDti = 0;
    std::set<std::uint32_t> jointVtables;
    std::mutex lock;
    Drawn drawn;
    double drawnMs = 0;
    // By the play camera's vtable, once found: where the angles' sub-camera
    // is in it, and where it holds the sub-camera it is using.
    struct Layout {
        std::uint32_t anglesAt = 0, activeAt = 0;
    };
    std::unordered_map<std::uint32_t, Layout> layouts;
    // By vtable, when its layout was last looked for and not found.
    std::unordered_map<std::uint32_t, double> notFoundAt;
    bool saidNoAngles = false, saidNoActive = false, saidThreads = false;
    DWORD publishThread = 0;
    // Whether the last move put the camera at the eye, and which camera; the
    // body's last place, its facing as the last move left it, whether that was
    // our turn, and until when it is left to the game.
    bool acting = false, saidBody = false, saidPosed = false;
    std::uintptr_t actedOn = 0;
    std::uintptr_t bodyOf = 0;
    V3 bodyAt;
    std::array<float, 4> bodyQuat{};
    bool bodyTurned = false;
    double bodyMs = 0, bodyHeldUntil = 0;
};
std::atomic<bool> g_posing{false};
State* g = nullptr;
Move0 g_move0 = nullptr;
Move2 g_move2 = nullptr;

using mem::NowMs;
using mem::ReadF;
using mem::ReadU32;
using mem::ReadV3;
using mem::WriteV3;

bool ReadQuat(std::uintptr_t at, std::array<float, 4>& q) {
    return ReadF(at, q[0]) && ReadF(at + 4, q[1]) && ReadF(at + 8, q[2]) && ReadF(at + 12, q[3]);
}

bool IsSubCamera(std::uint32_t object) {
    const dti::Class* c = g->reg->OfObject(object);
    return c && g->reg->DerivesFrom(c->dti, g->subCameraDti);
}

// Where `camera` keeps its angles' sub-camera and the pointer to the
// sub-camera it uses. Only asked while the view is from the eye with nothing
// holding it, when the angles' sub-camera is the one in use. Under g->lock.
bool FindLayout(std::uintptr_t camera, const dti::Class& cls, State::Layout& l) {
    std::vector<std::uint32_t> embedded;
    for (std::uint32_t off = 4; off < kCameraSpan; off += 4) {
        std::uint32_t v = 0;
        if (!ReadU32(camera + off, v)) break;
        if (g->anglesVtables.count(v)) embedded.push_back(off);
    }
    if (embedded.size() != 1) {
        if (embedded.size() > 1 && !g->saidNoActive) {
            g->saidNoActive = true;
            log::Line("controls: the %s holds %zu %ss in its first 0x%X bytes, not one, so the view and the camera stay the game's; looked "
                      "at again each second (said once)",
                      cls.name.c_str(), embedded.size(), g->section.angles.c_str(), kCameraSpan);
        }
        return false;
    }
    l.anglesAt = embedded.front();
    // The camera keeps the sub-camera it is using and the one before, two
    // pointers in a row to its own, the first the one in use (BH6.exe tests
    // uCameraCtrl +0x1B0 against its sub-cameras at 0x5FD846 and on, with
    // +0x1B4 beside it; re5dx9.exe tests +0x1B0 against its callback camera at
    // 0x837FD8; read 2026-11-09). With the angles' sub-camera in use, the first
    // points to it; the one before may too, so a pointer after another to it
    // is not taken. Taken only when that leaves exactly one.
    const auto at = [&](std::uint32_t off) {
        std::uint32_t v = 0;
        return ReadU32(camera + off, v) ? v : 0u;
    };
    const std::uint32_t angles = static_cast<std::uint32_t>(camera + l.anglesAt);
    std::vector<std::uint32_t> found;
    for (std::uint32_t off = 4; off + 4 < kActiveSpan; off += 4) {
        const std::uint32_t next = at(off + 4);
        if (at(off) == angles && at(off - 4) != angles && next > camera && next < camera + kCameraSpan && IsSubCamera(next))
            found.push_back(off);
    }
    if (found.size() != 1) {
        if (!g->saidNoActive) {
            g->saidNoActive = true;
            log::Line("controls: the %s's %s is at +0x%X, and %zu places in its first 0x%X bytes point to it beside another sub-camera, "
                      "not one, so the view and the camera stay the game's; looked at again each second (said once)",
                      cls.name.c_str(), g->section.angles.c_str(), l.anglesAt, found.size(), kActiveSpan);
        }
        return false;
    }
    l.activeAt = found.front();
    return true;
}

// The angles' sub-camera inside `camera` while the camera is using it; 0
// otherwise, and while its layout is not yet known and `discover` is false.
// Under g->lock.
std::uintptr_t ActiveAngles(std::uintptr_t camera, bool discover) {
    std::uint32_t vt = 0;
    if (!ReadU32(camera, vt)) return 0;
    auto it = g->layouts.find(vt);
    if (it == g->layouts.end()) {
        if (!discover) return 0;
        const dti::Class* c = g->reg->OfVtable(vt);
        if (!c || !g->reg->DerivesFrom(c->dti, g->cameraDti)) return 0;
        const double now = NowMs();
        if (const auto tried = g->notFoundAt.find(vt); tried != g->notFoundAt.end() && now - tried->second < kRetryMs) return 0;
        State::Layout l;
        if (!FindLayout(camera, *c, l)) {
            if (!l.anglesAt && !g->saidNoAngles) {
                g->saidNoAngles = true;
                log::Line("controls: the %s holds no %s, so the view and the camera stay the game's; looked at again each second (said once)",
                          c->name.c_str(), g->section.angles.c_str());
            }
            g->notFoundAt[vt] = now;
            return 0;
        }
        log::Line("controls: the %s's %s is at +0x%X, and the sub-camera it uses is pointed to from +0x%X", c->name.c_str(),
                  g->section.angles.c_str(), l.anglesAt, l.activeAt);
        it = g->layouts.emplace(vt, l).first;
    }
    std::uint32_t active = 0;
    const State::Layout& l = it->second;
    if (!ReadU32(camera + l.activeAt, active) || active != camera + l.anglesAt) return 0;
    return camera + l.anglesAt;
}

// The game's yaw (radians) and the view's pitch (degrees) from the angles.
bool Angles(std::uintptr_t angles, double& yaw, double& pitch) {
    if (g->fromAt) {
        V3 from, at;
        return ReadV3(angles + g->fromAt, from) && ReadV3(angles + g->lookAt, at) && Toward(from, at, yaw, pitch);
    }
    float y = 0, p = 0;
    if (!ReadF(angles + g->yawAt, y) || !ReadF(angles + g->pitchAt, p)) return false;
    yaw = y;
    pitch = PitchDeg(p, g->section.pitchDeg);
    return true;
}

// Turns the standing player toward the view. Left alone while he moves, and
// in any frame the game has turned him since the last move left him, as it
// does walking, aiming and in its own actions.
void TurnBody(std::uintptr_t player, double viewYaw) {
    V3 at;
    std::array<float, 4> q{};
    const double now = NowMs();
    if (!ReadV3(player + g->pos, at) || !ReadQuat(player + g->quat, q)) {
        g->bodyOf = 0;
        return;
    }
    const bool had = g->bodyOf == player, turned = g->bodyTurned;
    const V3 was = g->bodyAt;
    const std::array<float, 4> left = g->bodyQuat;
    const double seconds = (now - g->bodyMs) / 1000.0;
    g->bodyOf = player;
    g->bodyAt = at;
    g->bodyQuat = q;
    g->bodyTurned = false;
    g->bodyMs = now;
    if (!had || !(seconds > 0)) return;
    if (q != left) {
        if (turned) g->bodyHeldUntil = now + kBodyHeldMs;
        return;
    }
    if (now < g->bodyHeldUntil) return;
    if (Length(at - was) / seconds > kStandingCmPerSecond) return;
    const double facing = FacingOf(q);
    const double toward = TurnToward(facing, viewYaw, seconds);
    if (std::fabs(toward - facing) < 1e-4) return;
    const std::array<float, 4> out = Turned(q, toward - facing);
    if (!cameraunlock::memory::SafeWriteBytes(player + g->quat, out.data(), sizeof out)) return;
    g->bodyQuat = out;
    g->bodyTurned = true;
    if (!g->saidBody) {
        g->saidBody = true;
        log::Line("controls: the body stood facing %.1f and the view looks %.1f, so it was turned toward the view", facing * 180 / kPi,
                  viewYaw * 180 / kPi);
    }
}

// Whether what the view published last frame is still the player and its
// skeleton: the move runs before this frame's camera update, so either may
// have been freed since (a death, a load).
bool StillThePlayer(const Drawn& d) {
    std::uint32_t jointVt = 0;
    const dti::Class* c = g->reg->OfObject(d.player);
    return c && g->reg->DerivesFrom(c->dti, g->followDti) && ReadU32(d.joints, jointVt) && g->jointVtables.count(jointVt);
}

void AfterMove(std::uintptr_t camera) {
    std::lock_guard<std::mutex> lock(g->lock);
    const Drawn d = g->drawn;
    if (d.camera && d.camera != camera) return;
    if (d.camera && g_posing.load()) {
        if (!g->saidPosed) {
            g->saidPosed = true;
            log::Line("controls: the play camera moved while the camera update had the head pose on it, so that move read the posed "
                      "camera (said once)");
        }
    }
    if (d.camera && !g->saidThreads) {
        g->saidThreads = true;
        log::Line("controls: the play camera moves on thread %lu, and the view publishes on thread %lu", GetCurrentThreadId(),
                  g->publishThread);
    }
    std::uintptr_t angles = 0;
    double yaw = 0, pitch = 0;
    V3 joint, eye, target;
    bool act = d.camera && NowMs() - g->drawnMs < kFreshMs && StillThePlayer(d) && (angles = ActiveAngles(camera, true)) &&
               Angles(angles, yaw, pitch) && ReadV3(d.eyeMatrix + skeleton::kTranslationAt, joint) && ReadV3(camera + g->eye, eye) &&
               ReadV3(camera + g->target, target) && Length(target - eye) > kLeastDistCm;
    if (act) {
        const Vec3 at = EyeAt(joint, ViewRotation(yaw, pitch).yaw, d.offsetM);
        const Placed p = Place(FromSharedPoint(at), yaw, pitch, Length(target - eye));
        act = WriteV3(camera + g->eye, p.eye) && WriteV3(camera + g->target, p.target) && WriteV3(camera + g->up, p.up);
    }
    if (act && g->section.turnBody) TurnBody(d.player, yaw);
    else g->bodyOf = 0;
    g->actedOn = act ? camera : 0;
    if (act != g->acting) {
        g->acting = act;
        log::Line(act ? "controls: the play camera was put at the eye after its move, looking along its %s's angles"
                      : "controls: the play camera is left the game's (not drawn from the eye, or its %s not in use)",
                  g->section.angles.c_str());
    }
}

void __fastcall MoveDetour0(void* self, void* edx) {
    g_move0(self, edx);
    AfterMove(reinterpret_cast<std::uintptr_t>(self));
}

void __fastcall MoveDetour2(void* self, void* edx, std::uint32_t a, std::uint32_t b) {
    g_move2(self, edx, a, b);
    AfterMove(reinterpret_cast<std::uintptr_t>(self));
}

std::uint32_t Field(const image::Image& img, const dti::Registry& reg, const dti::Class& cls, const std::string& name, props::Type type,
                    const char* what) {
    const auto f = props::Find(img, reg, cls, name);
    if (!f || !f->offset) throw std::runtime_error("[first_person.controls]: " + cls.name + " registers no field " + name);
    if (f->type != type) throw std::runtime_error("[first_person.controls]: " + cls.name + "." + name + " is not " + what);
    return f->offset;
}

// The bytes of arguments the move pops, from its first return read in a line
// from its start; nothing when a jump or padding comes first.
std::optional<std::uint32_t> Pops(const image::Image& img, std::uintptr_t fn) {
    std::uintptr_t at = fn;
    for (int i = 0; i < kMoveInsns && img.InCode(at); ++i) {
        const insn::Insn in = insn::Decode(at);
        constexpr unsigned kJmp = 0xE9, kJmpShort = 0xEB, kInt3 = 0xCC;
        if (in.error || in.op == kJmp || in.op == kJmpShort || in.op == kInt3) return std::nullopt;
        if (in.Ret()) return in.op == 0xC2 ? in.imm : 0u;
        at = in.Next();
    }
    return std::nullopt;
}

}  // namespace

void Install(const image::Image& img, const dti::Registry& reg, const profile::FirstPersonControls& section, std::uint32_t eye,
             std::uint32_t target, std::uint32_t up, std::uintptr_t followDti, const std::set<std::uint32_t>& jointVtables, std::uint32_t pos,
             std::uint32_t quat) {
    const dti::Class* camera = reg.Named(section.camera);
    const dti::Class* angles = reg.Named(section.angles);
    const dti::Class* base = reg.Named("uCameraBase");
    if (!camera) throw std::runtime_error("[first_person.controls] camera: the game has no class " + section.camera);
    if (!angles) throw std::runtime_error("[first_person.controls] angles: the game has no class " + section.angles);
    if (!base) throw std::runtime_error("[first_person.controls] needs uCameraBase in the registry");
    if (!reg.DerivesFrom(angles->dti, base->dti)) throw std::runtime_error("[first_person.controls] angles: " + angles->name + " is not a camera");
    constexpr props::Type kFloat = props::Type::F32, kVector = props::Type::Vector3;
    std::uint32_t yawAt = 0, pitchAt = 0, fromAt = 0, lookAt = 0;
    if (section.lookFrom.empty()) {
        yawAt = Field(img, reg, *angles, section.yaw, kFloat, "a float");
        pitchAt = Field(img, reg, *angles, section.pitch, kFloat, "a float");
    } else {
        fromAt = Field(img, reg, *angles, section.lookFrom, kVector, "a vector");
        lookAt = Field(img, reg, *angles, section.lookAt, kVector, "a vector");
    }
    std::string why;
    const std::optional<Move> move = FindMove(img, reg, *camera, eye, why);
    if (!move) {
        log::Line("controls: off, so first person turns and walks the way the unmodded game does (no strafe): no move of the play camera was found (%s)",
                  why.c_str());
        return;
    }
    g = new State();
    g->reg = &reg;
    g->section = section;
    g->eye = eye, g->target = target, g->up = up, g->pos = pos, g->quat = quat;
    g->subCameraDti = base->dti;
    g->cameraDti = camera->dti;
    g->followDti = followDti;
    g->jointVtables = jointVtables;
    g->yawAt = yawAt, g->pitchAt = pitchAt, g->fromAt = fromAt, g->lookAt = lookAt;
    for (std::uintptr_t vt : angles->vtables) g->anglesVtables.insert(static_cast<std::uint32_t>(vt));
    if (g->anglesVtables.empty()) throw std::runtime_error("[first_person.controls] angles: " + angles->name + " has no vtable");
    const std::string where = "slot " + std::to_string(move->slot) + " (" + img.Name(move->function) +
                              (move->storer == move->function ? ", which stores the eye itself)" : ", which calls " + img.Name(move->storer) + " to store the eye)");
    // The detour pops what the profile says the move takes; a move that pops
    // other than that would leave the game's stack wrong.
    const std::optional<std::uint32_t> pops = Pops(img, move->function);
    const std::uint32_t argBytes = 4u * static_cast<std::uint32_t>(section.moveArgs);
    if (pops && *pops != argBytes)
        throw std::runtime_error("[first_person.controls] move_args: " + camera->name + "'s move at " + where + " returns popping " +
                                 std::to_string(*pops) + " bytes, not " + std::to_string(argBytes));
    void* detour = section.moveArgs == 0 ? reinterpret_cast<void*>(&MoveDetour0) : reinterpret_cast<void*>(&MoveDetour2);
    void** original = section.moveArgs == 0 ? reinterpret_cast<void**>(&g_move0) : reinterpret_cast<void**>(&g_move2);
    Hook(img, move->function, detour, original, camera->name + "'s move");
    const std::string popsSaid = pops ? "it returns popping " + std::to_string(*pops) + " bytes"
                                      : "its return was not reached in a line from its start, so its arguments were not checked";
    if (section.lookFrom.empty())
        log::Line("controls: hooked %s's move at %s (%s), to put the camera at the eye along %s.%s (yaw, radians) and %s (pitch, %.0f "
                  "degrees a unit)%s",
                  camera->name.c_str(), where.c_str(), popsSaid.c_str(), angles->name.c_str(), section.yaw.c_str(), section.pitch.c_str(),
                  section.pitchDeg, section.turnBody ? ", turning the standing body to it" : "");
    else
        log::Line("controls: hooked %s's move at %s (%s), to put the camera at the eye along %s.%s to %s%s", camera->name.c_str(),
                  where.c_str(), popsSaid.c_str(), angles->name.c_str(), section.lookFrom.c_str(), section.lookAt.c_str(),
                  section.turnBody ? ", turning the standing body to it" : "");
}

void Posing(bool on) { g_posing.store(on); }

void Publish(const Drawn& drawn) {
    if (!g) return;
    std::lock_guard<std::mutex> lock(g->lock);
    g->drawn = drawn;
    g->drawnMs = NowMs();
    g->publishThread = GetCurrentThreadId();
}

bool View(std::uintptr_t camera, Rot& rotation) {
    if (!g) return false;
    std::lock_guard<std::mutex> lock(g->lock);
    // While the view is from the eye, only as the last move put the camera:
    // a view turned where the camera was not would part the aim from it.
    if (g->drawn.camera && g->actedOn != camera) return false;
    const std::uintptr_t angles = ActiveAngles(camera, false);
    double yaw = 0, pitch = 0;
    if (!angles || !Angles(angles, yaw, pitch)) return false;
    rotation = ViewRotation(yaw, pitch);
    return true;
}

}  // namespace uht::mtf::fps
