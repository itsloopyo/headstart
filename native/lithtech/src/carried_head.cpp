// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "carried_parts.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/camera/head_bones.h>
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "frame.h"

namespace uht::lithtech::carried {

namespace head_bones = ::cameraunlock::camera::head_bones;
namespace {

namespace log = ::cameraunlock::logging;

// One node control the backend added: the body it is on and the turn it puts on
// its node. The engine hands this back as the control's user data.
struct Control {
    Control(lt::Object model, std::uint32_t node, const lt::Rotation* turn) : model(model), node(node), turn(turn) {}
    // Read by the node control on whichever thread the engine runs it.
    std::atomic<lt::Object> model;
    std::uint32_t node;
    const lt::Rotation* turn;
};

// F.E.A.R. 2: ILTModel::GetSocket, (HOBJECT, const char*, HMODELSOCKET&).
using GetSocketFn = std::int32_t(__fastcall*)(void* self, void* edx, lt::Object model, const char* name, std::uint32_t* socket);
GetSocketFn g_getSocket = nullptr;
// F.E.A.R. 2: ILTModel::GetSocketTransform, (HOBJECT, HMODELSOCKET, LTTransform&, bool world).
using GetSocketTransformFn = std::int32_t(__fastcall*)(void* self, void* edx, lt::Object model, std::uint32_t socket, lt::Transform* out,
                                                       std::int32_t world);
GetSocketTransformFn g_getSocketTransform = nullptr;
// Set while the game reads the body's eye socket for its own camera, which
// must see the head as the game posed it.
thread_local bool t_cleanRead = false;

struct State {
    const Engine* engine = nullptr;
    bool fear2 = false;
    std::optional<Head> head;
    lt::Object body = nullptr;
    std::uint32_t socket = 0, neck = 0, headNode = 0;
    ULONGLONG checkedAt = 0, searchedAt = 0;
    bool missingLogged = false;
    // The body is looked for again each second, so a refused control is logged once until one is taken.
    bool refusedLogged = false;
    // F.E.A.R.: set for the draw only; the node control does nothing outside it.
    bool active = false;
    lt::Rotation neckTurn{0, 0, 0, 1}, headTurn{0, 0, 0, 1};
    // F.E.A.R. 2 evaluates the nodes outside the scene draw, so the turn stays
    // on the body between draws (the last draw's, while `holding`), but for the
    // game's own reads of the eye socket. The controls may run on any thread:
    // the turns are read under turnLock.
    std::atomic<bool> holding{false};
    std::atomic<lt::Object> turnedBody{nullptr};
    std::atomic<std::uint32_t> eyeSocket{0};
    std::mutex turnLock;
    std::atomic<bool> controlBroken{false};
    // Never shrinks: the engine keeps a pointer into it for each control added.
    std::deque<Control> controls;
    // F.E.A.R. 2: the last model other than the body the game asked for the
    // head's eye socket by name, which is how its camera finds the player's
    // body each frame, and when it last asked the body itself.
    std::atomic<lt::Object> asked{nullptr};
    std::atomic<ULONGLONG> bodyAskedAt{0};
    lt::Object lastAsked = nullptr;
    ULONGLONG askedAt = 0;
    // When the body was last looked for. A gap in the looking (a level load
    // draws no posed frame) can hide a new level's body behind the old one's
    // handle.
    ULONGLONG lookedAt = 0;
    // F.E.A.R. 2: the thread that last rendered the scene. The head is turned
    // only from it, which the game code renders on right after the world's
    // SceneView (lt.h, renderer_slot::RenderScene).
    std::atomic<DWORD> sceneThread{0};
    std::atomic<bool> otherThreadLogged{false};
#ifdef UHT_DEV_INPUT
    // Where and when the engine runs the controls, for the rig's log.
    std::atomic<unsigned> calls{0}, cleanCalls{0}, turnedCalls{0}, eyeReads{0};
    std::atomic<DWORD> controlThread{0};
    DWORD drawThread = 0;
    ULONGLONG devLoggedAt = 0;
    unsigned devLogs = 0;
#endif
};
State g;

// How far from the eye a body's eye socket may sit and still be the player's
// own: the game adds a small offset to it (CameraAttachedOffset).
constexpr double kSocketFromEyeCm = 40.0;
constexpr double kBodySearchCm = 150.0;
constexpr ULONGLONG kCheckMs = 1000;
// F.E.A.R. 2's camera asks for the eye socket every frame it follows the body.
constexpr ULONGLONG kAskedMs = 250;
// Longer than this without a posed frame, the world may have been left and the
// body freed (in F.E.A.R., CPlayerBodyMgr::OnExitWorld removes it).
constexpr ULONGLONG kPosedGapMs = 250;

bool IsUnit(const lt::Rotation& q) {
    const double n = static_cast<double>(q.x) * q.x + static_cast<double>(q.y) * q.y + static_cast<double>(q.z) * q.z +
                     static_cast<double>(q.w) * q.w;
    return std::isfinite(n) && std::abs(n - 1.0) < 0.01;
}

void __cdecl NodeControl(const lt::NodeControlData& data, void* user) {
    const auto* control = static_cast<const Control*>(user);
    lt::Rotation turn;
    if (g.fear2) {
#ifdef UHT_DEV_INPUT
        ++g.calls;
        g.controlThread.store(GetCurrentThreadId(), std::memory_order_relaxed);
        if (t_cleanRead) ++g.cleanCalls;
#endif
        if (!g.holding.load() || t_cleanRead || control->model.load() != g.turnedBody.load() || g.controlBroken.load()) return;
        // The callback's data is F.E.A.R.'s layout, assumed for F.E.A.R. 2; a
        // node or model rotation that is not a unit quaternion says it is not.
        // Its pointers are read before that can be told.
        if (!IsUnit(data.model->rot) || !IsUnit(data.node->rot)) {
            if (!g.controlBroken.exchange(true))
                log::Line("head: the engine handed the node control a rotation that is not a unit quaternion (model %.3f %.3f %.3f %.3f, "
                          "node %.3f %.3f %.3f %.3f); the head is left alone",
                          data.model->rot.x, data.model->rot.y, data.model->rot.z, data.model->rot.w, data.node->rot.x, data.node->rot.y,
                          data.node->rot.z, data.node->rot.w);
            return;
        }
#ifdef UHT_DEV_INPUT
        ++g.turnedCalls;
#endif
        std::lock_guard<std::mutex> lock(g.turnLock);
        turn = *control->turn;
    } else {
        if (!g.active || control->model.load() != g.body) return;
        turn = *control->turn;
    }
    // The node is in the model's object space: a world turn T is M^-1 T M there,
    // applied about the node's own joint, so its position stays.
    const lt::Rotation m = data.model->rot;
    data.node->rot = Normalized(Mul(Mul(Mul(Inverse(m), turn), m), data.node->rot));
}

// F.E.A.R. 2: the game's own reads of the body's eye socket see the head as it
// posed it. The nodes are dirtied before (so they are evaluated without the
// turn) and after (so the next evaluation has it again).
std::int32_t __fastcall GetSocketTransformDetour(void* self, void* edx, lt::Object model, std::uint32_t socket, lt::Transform* out,
                                                  std::int32_t world) {
    if (t_cleanRead || !g.holding.load() || model != g.turnedBody.load() || socket != g.eyeSocket.load())
        return g_getSocketTransform(self, edx, model, socket, out, world);
#ifdef UHT_DEV_INPUT
    ++g.eyeReads;
#endif
    t_cleanRead = true;
    g.engine->DirtyNodes(model);
    const std::int32_t result = g_getSocketTransform(self, edx, model, socket, out, world);
    g.engine->DirtyNodes(model);
    t_cleanRead = false;
    return result;
}

// F.E.A.R. 2: the head's turn comes off the body.
void LetGo() {
    if (!g.holding.exchange(false)) return;
    // Only a body the game asked for lately is surely still loaded.
    const lt::Object body = g.turnedBody.load();
    if (body && body == g.body && GetTickCount64() - g.bodyAskedAt.load() <= kAskedMs) g.engine->DirtyNodes(body);
}

bool SocketNearEye(lt::Object model, std::uint32_t socket, const lt::Vector& eye) {
    lt::Transform t{};
    return g.engine->SocketTransform(model, socket, t) && Distance(t.pos, eye) <= kSocketFromEyeCm;
}

// Takes off the controls added to `obj` before, which a body taken a second
// time would otherwise have twice, turning its head twice as far. `obj` is
// live, but its handle may be one an unloaded level's model had, which has none
// of them: F.E.A.R. 2's refusal to remove a control it does not hold is not an
// error then. F.E.A.R.'s iltmodel.h refuses only a handle that is not a model,
// which TakeBody has just ruled out, so a refusal there is logged.
void RemoveControls(lt::Object obj) {
    for (Control& c : g.controls) {
        if (c.model.load() != obj) continue;
        if (!g.engine->RemoveNodeControl(obj, c.node, &NodeControl, &c) && !g.fear2)
            log::Line("head: the engine refused to remove the control on node %u of the body model 0x%p", c.node, obj);
        c.model.store(nullptr);
    }
}

// Whether `obj` is the player's body: its eye socket sits at the eye and it has
// the neck and head nodes. Takes it, with a control on each of those nodes.
bool TakeBody(lt::Object obj, const lt::Vector& eye, ULONGLONG now) {
    const Head& h = *g.head;
    std::uint32_t socket = 0, neck = 0, head = 0;
    if (!g.engine->Socket(obj, h.socket.c_str(), socket) || !SocketNearEye(obj, socket, eye)) return false;
    if (!g.engine->Node(obj, h.neck.c_str(), neck) || !g.engine->Node(obj, h.head.c_str(), head)) {
        if (!g.missingLogged) {
            std::string names;
            for (const std::string& n : g.engine->NodeNames(obj)) names += (names.empty() ? "" : ", ") + n;
            log::Line("head: the body model 0x%p has the %s socket but no %s or %s node; its nodes are %s", obj, h.socket.c_str(),
                      h.neck.c_str(), h.head.c_str(), names.c_str());
        }
        g.missingLogged = true;
        return false;
    }
    RemoveControls(obj);
    Control& neckControl = g.controls.emplace_back(obj, neck, &g.neckTurn);
    Control& headControl = g.controls.emplace_back(obj, head, &g.headTurn);
    if (!g.engine->AddNodeControl(obj, neck, &NodeControl, &neckControl) ||
        !g.engine->AddNodeControl(obj, head, &NodeControl, &headControl)) {
        if (!g.refusedLogged) log::Line("head: the engine refused a node control on the body model 0x%p", obj);
        g.refusedLogged = true;
        RemoveControls(obj);
        return false;
    }
    g.body = obj, g.socket = socket, g.neck = neck, g.headNode = head;
    g.bodyAskedAt.store(now);
    g.checkedAt = now;
    g.missingLogged = g.refusedLogged = false;
    log::Line("head: the body model 0x%p carries the eye on its %s socket; turning nodes %s (%u) and %s (%u)", obj, h.socket.c_str(),
              h.neck.c_str(), neck, h.head.c_str(), head);
    return true;
}

// The player's body: the model whose eye socket sits at the eye. F.E.A.R. 2's
// client names no object query, so there it is the model the game last asked
// for that socket.
void FindBody(const lt::Vector& eye) {
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG unposed = now - g.lookedAt;
    g.lookedAt = now;
    const bool gap = unposed > kPosedGapMs;
    if (g.engine->Generation() == lt::Generation::Fear2) {
        if (const lt::Object asked = g.asked.exchange(nullptr, std::memory_order_relaxed)) g.lastAsked = asked, g.askedAt = now;
        // A body the game stopped asking for may be a model a level unload
        // freed, so nothing is called on it.
        if (g.body && now - g.bodyAskedAt.load() > kAskedMs) {
            log::Line("head: the game no longer asks the body model 0x%p for its %s socket; looking again", g.body, g.head->socket.c_str());
            g.body = nullptr;
        } else if (g.body && gap) {
            // The game asked this handle this frame, so it is live, but it may
            // be a new level's model with none of the controls.
            const lt::Object body = g.body;
            g.body = nullptr;
            log::Line("head: no posed frame for %llu ms; taking the body model 0x%p again", unposed, body);
            TakeBody(body, eye, now);
        }
    } else if (g.body && gap) {
        // The handle may be freed, or a new level's body with none of the
        // controls, so nothing is called on it: the next box search finds the
        // live body.
        log::Line("head: no posed frame for %llu ms; looking for the body model again", unposed);
        g.body = nullptr;
    }
    if (g.body && now - g.checkedAt < kCheckMs) return;
    if (g.body) {
        g.checkedAt = now;
        if (SocketNearEye(g.body, g.socket, eye)) return;
        log::Line("head: the body model 0x%p no longer carries the eye; looking again", g.body);
        g.body = nullptr;
    }
    if (now - g.searchedAt < kCheckMs) return;
    g.searchedAt = now;
    if (g.engine->Generation() == lt::Generation::Fear2) {
        if (g.lastAsked && now - g.askedAt <= kAskedMs) TakeBody(g.lastAsked, eye, now);
        return;
    }
    const float r = static_cast<float>(kBodySearchCm);
    for (const lt::Object obj : g.engine->ObjectsInBox(eye, {r, r, r})) {
        std::uint32_t type = 0;
        if (!g.engine->ObjectType(obj, type) || type != lt::kObjectModel) continue;
        if (TakeBody(obj, eye, now)) return;
    }
}

std::int32_t __fastcall GetSocketDetour(void* self, void* edx, lt::Object model, const char* name, std::uint32_t* socket) {
    const std::int32_t result = g_getSocket(self, edx, model, name, socket);
    if (result == lt::kOk && model && name && std::strcmp(name, g.head->socket.c_str()) == 0)
        model == g.turnedBody.load() ? g.bodyAskedAt.store(GetTickCount64()) : g.asked.store(model, std::memory_order_relaxed);
    return result;
}

void TurnHead(const lt::RigidTransform& clean, const pose::HeadPose& pose) {
    FindBody(clean.pos);
    if (g.fear2 && g.turnedBody.load() != g.body) {
        // The body let go may be a model a level unload freed: nothing is called on it.
        g.holding.store(false);
        g.turnedBody.store(g.body);
        g.eyeSocket.store(g.socket);
    }
    if (!g.body) return;
    lt::RigidTransform body{};
    if (!g.engine->GetTransform(g.body, body)) return;
    const double facing = ToShared(body.rot).yaw;
    const cu::FQuat4d turn = head_bones::WorldTurn(facing, pose.yaw, pose.pitch, pose.roll, 1.0);
    const cu::FQuat4d neck = cu::QuatScaleTurn(turn, g.head->neckShare);
    {
        std::lock_guard<std::mutex> lock(g.turnLock);
        g.neckTurn = FromSharedQuat(neck);
        g.headTurn = FromSharedQuat(cu::QuatNormalized(cu::QuatMul(turn, cu::QuatInv(neck))));
    }
    if (g.fear2) g.holding.store(true);
    else g.active = true;
    g.engine->DirtyNodes(g.body);
#ifdef UHT_DEV_INPUT
    const ULONGLONG now = GetTickCount64();
    g.drawThread = GetCurrentThreadId();
    if (g.fear2 && g.devLogs < 15 && now - g.devLoggedAt >= 2000) {
        g.devLoggedAt = now;
        ++g.devLogs;
        log::Line("head(dev): draw thread %lu, controls ran %u times (%u in the game's eye reads, %u turned), last on thread %lu; eye "
                  "reads kept clean %u; head yaw %.1f pitch %.1f",
                  g.drawThread, g.calls.exchange(0), g.cleanCalls.exchange(0), g.turnedCalls.exchange(0), g.controlThread.load(),
                  g.eyeReads.exchange(0), pose.yaw, pose.pitch);
    }
#endif
}

}  // namespace

void InstallHead(const Engine& engine, const Profile& profile) {
    g.engine = &engine;
    g.head = profile.head;
    g.fear2 = engine.Generation() == lt::Generation::Fear2;
    if (g.head && engine.Generation() == lt::Generation::Fear2) {
        if (!engine.HasModel()) throw std::logic_error("[head] in F.E.A.R. 2 needs the ILTModel discovery checked");
        void* const target = engine.GetSocketAddress();
        cameraunlock::hooks::InstallHookOrThrow(target, reinterpret_cast<void*>(&GetSocketDetour), reinterpret_cast<void**>(&g_getSocket), "ILTModel::GetSocket");
        log::Line("head: detoured ILTModel::GetSocket at 0x%p; the body is the model the game asks for its %s socket", target,
                  g.head->socket.c_str());
        void* const read = engine.GetSocketTransformAddress();
        cameraunlock::hooks::InstallHookOrThrow(read, reinterpret_cast<void*>(&GetSocketTransformDetour), reinterpret_cast<void**>(&g_getSocketTransform),
                                                "ILTModel::GetSocketTransform");
        log::Line("head: detoured ILTModel::GetSocketTransform at 0x%p to read the body's %s socket with the head's turn held off", read,
                  g.head->socket.c_str());
    }
    if (g.head)
        log::Line("head: the body whose %s socket is at the eye turns its %s and %s nodes with the head (neck share %.2f)",
                  g.head->socket.c_str(), g.head->neck.c_str(), g.head->head.c_str(), g.head->neckShare);
    else
        log::Line("head: the profile names no [head]; the character's own head is not turned");
}

void ApplyHead(const lt::RigidTransform& clean, const std::optional<pose::HeadPose>& head) {
    if (g.head && g.fear2) {
        const DWORD thread = GetCurrentThreadId(), scene = g.sceneThread.load();
        if (thread != scene) {
            if (scene && !g.otherThreadLogged.exchange(true))
                log::Line("head: thread %lu draws a posed scene the game renders on thread %lu; the head is turned from that one only",
                          thread, scene);
            return;
        }
    }
    if (g.head && head && (head->yaw != 0 || head->pitch != 0 || head->roll != 0)) TurnHead(clean, *head);
    else if (g.head && g.fear2) LetGo();
}

void NoteSceneThread() { g.sceneThread.store(GetCurrentThreadId()); }

void RestoreHead() {
    if (g.active) {
        g.active = false;
        g.engine->DirtyNodes(g.body);
    }
}

void StandDownHead() {
    if (g.head && g.fear2) LetGo();
}

}  // namespace uht::lithtech::carried
