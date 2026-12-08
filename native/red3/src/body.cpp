// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "body.h"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#ifdef UHT_DEV_INPUT
#include <cstdio>
#endif
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "body_logic.h"
#include "game.h"
#include "script_code.h"

namespace uht::red3::body {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;
using game::NativeFn;
using script::Arg;

// The adjustor's name for the backend's request.
constexpr const char* kRequest = "HeadTrackingFaceView";

struct State {
    found::Body f;
    found::Player player;
    profile::FaceView faceView;
    std::uint8_t copyFour = 0;
    script::CopyFourCodes copiesFour{};
    // The names, made in the camera calculation the first time there is a player.
    bool named = false;
    std::vector<std::uint32_t> states;
    std::uint32_t request = 0;
    std::uint32_t ticket = 0;
    // When the game's own movement adjustment was last seen, by GetTickCount64.
    std::uint64_t othersAt = 0;
    bool saidHeld = false, saidUnread = false;
    // Set once Install has everything in place; Frame does nothing before.
    std::atomic<bool> ready{false};
    // Read and written by the natives' detours, which the scripts call.
    std::atomic<std::uint32_t> walkAhead{0};
    // The heading the locomotion script last asked the player's moving agent
    // to move along, and the one the held body is turned to, which the agent
    // is left with in its place, 0 to 360 as SetGameplayMoveDirection keeps it.
    std::atomic<float> askedHeading{0}, heldHeading{0};
    std::atomic<bool> viewHeld{false}, bodyHeld{false};
    // The camera whose auto-rotation a held view turned off, and what the
    // script had asked for, put back when the view lets go. A change of
    // player is taken as a load, which frees the camera; the vtable is
    // checked again before the write as well.
    std::atomic<std::uintptr_t> autoRotationCamera{0}, autoRotationVtable{0}, autoRotationPlayer{0};
    std::atomic<std::uint8_t> autoRotationAsked{0};
    std::atomic<std::uintptr_t> playerNow{0};
    // When the scripts' locomotion last set the walk_ahead variable.
    std::atomic<std::uint64_t> locomotionAt{0};
    NativeFn desiredHeading = nullptr, desiredPitch = nullptr, allowAutoRotation = nullptr, behaviorVariable = nullptr, moveDirection = nullptr;
    // Which side of the view the body is turned to on a walk back (BodyHeading).
    int behindSide = 0;
#ifdef UHT_DEV_INPUT
    unsigned others = 0;
#endif
};

State* g = nullptr;

NativeFn Fn(const found::Native& n) { return reinterpret_cast<NativeFn>(game::At(n.rva)); }

void Adjust(const found::Native& n, std::uintptr_t adjustor, std::initializer_list<Arg> args, void* result = nullptr) {
    game::CallWith(Fn(n), adjustor + n.adjust, g->copyFour, args, result);
}

void MakeNames() {
    if (g->named) return;
    for (const std::string& s : g->faceView.states) g->states.push_back(game::Name(g->player, s.c_str()));
    g->request = game::Name(g->player, kRequest);
    g->walkAhead.store(game::Name(g->player, g->faceView.walkAhead.c_str()));
    g->named = true;
}

std::uintptr_t Agent(std::uintptr_t player) { return game::Read<std::uintptr_t>(player + g->f.movingAgent).value_or(0); }

// How many of the adjustor's requests are the backend's and how many are not.
// Nothing when the array does not read.
std::optional<Requests> ReadRequests(std::uintptr_t adjustor) {
    const std::optional<std::uintptr_t> first = game::Read<std::uintptr_t>(adjustor + g->f.requests);
    const std::optional<std::uint32_t> count = game::Read<std::uint32_t>(adjustor + g->f.requestCount);
    if (!first || !count || *count > 4096 || (*count && !*first)) return std::nullopt;
    Requests r;
    for (std::uint32_t i = 0; i < *count; ++i) {
        const std::optional<std::uint32_t> name = game::Read<std::uint32_t>(*first + std::uintptr_t{i} * g->f.requestSize + g->f.requestName);
        if (!name) return std::nullopt;
        ++(*name == g->request ? r.ours : r.others);
    }
    return r;
}

#ifdef UHT_DEV_INPUT
// Whether the scripts' natives and the camera calculation run on one thread,
// logged once each for the rig.
void SayThread(std::atomic<bool>& said, const char* what) {
    if (!said.exchange(true)) log::Line("probe: %s runs on thread %lu", what, GetCurrentThreadId());
}
std::atomic<bool> g_saidNative{false}, g_saidFrame{false};
#endif

void __fastcall DesiredHeading(void* context, void* frame, void* result) {
#ifdef UHT_DEV_INPUT
    SayThread(g_saidNative, "a script's SetDesiredHeading");
#endif
    if (g->viewHeld.load()) game::SkipParameters(g->f.script, frame, 2);
    else g->desiredHeading(context, frame, result);
}

void __fastcall DesiredPitch(void* context, void* frame, void* result) {
    if (g->viewHeld.load()) game::SkipParameters(g->f.script, frame, 2);
    else g->desiredPitch(context, frame, result);
}

void __fastcall AllowAutoRotation(void* context, void* frame, void* result) {
    g->allowAutoRotation(context, frame, result);
    if (!g->viewHeld.load()) {
        g->autoRotationCamera.store(0);
        return;
    }
    const std::uintptr_t camera = reinterpret_cast<std::uintptr_t>(context) - g->f.setAllowAutoRotation.adjust;
    auto* allow = reinterpret_cast<std::uint8_t*>(camera + g->f.allowAutoRotation);
    g->autoRotationAsked.store(*allow);
    g->autoRotationVtable.store(*reinterpret_cast<const std::uintptr_t*>(camera));
    g->autoRotationPlayer.store(g->playerNow.load());
    g->autoRotationCamera.store(camera);
    *allow = 0;
}

// The locomotion script asks the player's moving agent to move along the way
// the keys push, and the behaviour graph turns him to it against the held
// body, slowing the run. While the body is held the agent is left the body's
// heading, and Frame lays the move along the asked one through the movement
// adjustor.
void __fastcall MoveDirection(void* context, void* frame, void* result) {
    g->moveDirection(context, frame, result);
    const std::uintptr_t player = g->playerNow.load();
    const std::uintptr_t agent = reinterpret_cast<std::uintptr_t>(context) - g->f.setMoveDirection.adjust;
    if (!player || agent != Agent(player)) return;
    auto* const direction = reinterpret_cast<float*>(agent + g->f.moveDirection);
    g->askedHeading.store(*direction);
    if (g->bodyHeld.load()) *direction = g->heldHeading.load();
}

// The locomotion script hands the behaviour graph the angle between the
// player's heading and the way the keys push, every time it runs: that is how
// the backend knows the script is what moves him. With the body held on the
// view the angle is the sidestep's or the walk back's own, which the graph is
// handed as a turn to make, so straight after the script's call the variable
// is set to none.
void __fastcall BehaviorVariable(void* context, void* frame, void* result) {
    const std::uintptr_t player = g->playerNow.load();
    const std::uint32_t walkAhead = g->walkAhead.load();
    const bool walk = walkAhead && player && reinterpret_cast<std::uintptr_t>(context) == player + g->f.setBehaviorVariable.adjust &&
                      script::IsConstant(game::FrameCode(frame), g->copiesFour, walkAhead);
    g->behaviorVariable(context, frame, result);
    if (!walk) return;
    g->locomotionAt.store(GetTickCount64());
    if (!g->bodyHeld.load()) return;
    std::uint8_t set = 0;
    game::CallWith(g->behaviorVariable, reinterpret_cast<std::uintptr_t>(context), g->copyFour, {Arg::Bits(walkAhead), Arg::Float(0), Arg::LeftOut()},
                   &set);
}

// The targets this file's hooks went in on, so a failed install takes them off again.
std::vector<void*> g_hooked;

void Hook(const found::Native& n, void* detour, NativeFn* original, const char* what) {
    cameraunlock::hooks::InitializeHooksOrThrow();
    void* const target = reinterpret_cast<void*>(game::At(n.rva));
    cameraunlock::hooks::CreateHookOrThrow(target, detour, reinterpret_cast<void**>(original), what);
    g_hooked.push_back(target);
    cameraunlock::hooks::EnableHookOrThrow(target, what);
}

}  // namespace

bool Install(const found::Body& body, const found::Player& player, const profile::FaceView& faceView) {
    const std::optional<script::CopyFourCodes> copiesFour = game::CopyFourCodes(body.script);
    if (!copiesFour) return false;
    std::uint8_t copyFour = 0;
    std::string codes;
    for (unsigned code = 0; code < 256; ++code)
        if ((*copiesFour)[code]) {
            if (codes.empty()) copyFour = static_cast<std::uint8_t>(code);
            codes += (codes.empty() ? "" : " ") + std::to_string(code);
        }
    State* const state = new State();
    state->f = body;
    state->player = player;
    state->faceView = faceView;
    state->copyFour = copyFour;
    state->copiesFour = *copiesFour;
    // Until `ready` every detour hands straight on to the game's native.
    g = state;
    try {
        Hook(body.setDesiredHeading, reinterpret_cast<void*>(&DesiredHeading), &g->desiredHeading, "the camera's SetDesiredHeading");
        Hook(body.setDesiredPitch, reinterpret_cast<void*>(&DesiredPitch), &g->desiredPitch, "the camera's SetDesiredPitch");
        Hook(body.setAllowAutoRotation, reinterpret_cast<void*>(&AllowAutoRotation), &g->allowAutoRotation, "the camera's SetAllowAutoRotation");
        Hook(body.setBehaviorVariable, reinterpret_cast<void*>(&BehaviorVariable), &g->behaviorVariable, "the entity's SetBehaviorVariable");
        Hook(body.setMoveDirection, reinterpret_cast<void*>(&MoveDirection), &g->moveDirection, "the moving agent's SetGameplayMoveDirection");
    } catch (...) {
        // The state stays and `ready` stays false: a call already inside a detour hands straight on.
        for (void* target : g_hooked)
            if (const auto s = hooks::HookManager::Instance().DisableHook(target); s != hooks::HookStatus::Ok)
                log::Line("body: a hook made before the failure stays in, handing straight on to the game: %s", hooks::HookStatusToString(s));
        g_hooked.clear();
        throw;
    }
    g->ready.store(true);
    log::Line("body: first person holds the body and the view; the script handler that copies four bytes is under codes %s", codes.c_str());
    return true;
}

void Frame(std::uintptr_t gameObject, bool eyeDrawn, double viewYaw) {
    if (!g || !g->ready.load()) return;
#ifdef UHT_DEV_INPUT
    SayThread(g_saidFrame, "the camera calculation");
#endif
    const std::uintptr_t player = game::Object(gameObject + g->player.handle);
    g->playerNow.store(player);
    bool inState = false;
    if (eyeDrawn && player) {
        MakeNames();
        std::uint32_t state = 0;
        game::Call(g->player.stateName, player, &state);
        inState = std::find(g->states.begin(), g->states.end(), state) != g->states.end();
    }
    g->viewHeld.store(inState);
    // A new player is a load, which lets the camera go with the old one.
    if (std::uintptr_t seen = g->autoRotationCamera.load(); seen && player != g->autoRotationPlayer.load())
        g->autoRotationCamera.compare_exchange_strong(seen, 0);
    if (!inState)
        if (const std::uintptr_t camera = g->autoRotationCamera.exchange(0)) {
            const std::uint8_t asked = g->autoRotationAsked.load();
            if (game::Read<std::uintptr_t>(camera) != g->autoRotationVtable.load() ||
                !cameraunlock::memory::SafeWriteBytes(camera + g->f.allowAutoRotation, &asked, sizeof asked))
                log::Line("body: the camera whose auto-rotation was held off is gone, so there was nothing to put back");
        }
    const std::uintptr_t agent = player && g->named ? Agent(player) : 0;
    const std::uintptr_t adjustor = agent ? game::Read<std::uintptr_t>(agent + g->f.adjustor).value_or(0) : 0;
    const std::optional<Requests> requests = adjustor ? ReadRequests(adjustor) : std::nullopt;
    if (!requests) {
        g->bodyHeld.store(false);
        g->behindSide = 0;
        if (inState && !g->saidUnread) {
            g->saidUnread = true;
            log::Line("body: left to the game: the player's movement adjustor does not read");
        }
        return;
    }
#ifdef UHT_DEV_INPUT
    g->others = requests->others;
#endif
    const std::uint64_t now = GetTickCount64();
    if (requests->others) g->othersAt = now;
    const bool wasHeld = g->bodyHeld.load();
    if (!Holds(inState, *requests, static_cast<double>(now - g->locomotionAt.load()), static_cast<double>(now - g->othersAt))) {
        g->bodyHeld.store(false);
        g->behindSide = 0;
        if (requests->ours) Adjust(g->f.cancelByName, adjustor, {Arg::Bits(g->request)});
        return;
    }
    // A request left from an earlier hold is not taken up again: whether a
    // cancelled one still answers its ticket has not been read.
    if (!wasHeld || !requests->ours) {
        if (requests->ours) Adjust(g->f.cancelByName, adjustor, {Arg::Bits(g->request)});
        Adjust(g->f.createRequest, adjustor, {Arg::Bits(g->request)}, &g->ticket);
        const Arg made = Arg::Bits(g->ticket);
        Adjust(g->f.continuous, adjustor, {made});
        Adjust(g->f.dontEnd, adjustor, {made});
        Adjust(g->f.replaceRotation, adjustor, {made, Arg::LeftOut()});
        Adjust(g->f.maxRotationSpeed, adjustor, {made, Arg::Float(kTurnDegreesPerSecond)});
    }
    const Arg ticket = Arg::Bits(g->ticket);
    const float facing = script::Heading(viewYaw);
    const float speed = game::Read<float>(agent + g->f.moveSpeed).value_or(0);
    const float asked = g->askedHeading.load();
    const float body = BodyHeading(speed, asked, facing, g->behindSide);
    g->heldHeading.store(body < 0 ? body + 360 : body);
    Adjust(g->f.rotateTo, adjustor, {ticket, Arg::Float(body)});
    Adjust(g->f.lockMovement, adjustor, {ticket, Arg::Float(MoveHeading(speed, asked, facing))});
    g->bodyHeld.store(true);
    if (!g->saidHeld) {
        g->saidHeld = true;
        log::Line("body: held on the view for the first time");
    }
}

#ifdef UHT_DEV_INPUT
std::string Describe() {
    if (!g) return "no body hold";
    const std::uintptr_t player = g->playerNow.load();
    const std::uintptr_t agent = player ? Agent(player) : 0;
    char text[160];
    std::snprintf(text, sizeof text, "view %s, body %s, %u other requests, asked speed %.2f along %.1f", g->viewHeld.load() ? "held" : "free",
                  g->bodyHeld.load() ? "held" : "free", g->others, agent ? game::Read<float>(agent + g->f.moveSpeed).value_or(-1) : -1.f,
                  g->askedHeading.load());
    return text;
}
#endif

}  // namespace uht::red3::body
