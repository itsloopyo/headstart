// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <optional>
#include <set>
#include <stdexcept>

namespace uht::cathode::found {

const char* const kCameraTask = "CAMERA_UPDATE";
// The tasks gameplay reads the camera in, aim above all; the camera's head
// turn is off the cached forward and eye for each of them. The set the
// standalone mod verified (alien-isolation-headtracking
// src/AlienIsolationHeadTracking/engine_camera_hooks.cpp:401-410, its notes,
// Session 7 "Aim decoupling - SOLVED").
const char* const kGameplayTasks[] = {
    "CONTROLLER_UPDATE", "HAVOK_PROCESS_RAYCASTS", "AI_START_THINK",      "AI_END_THINK",
    "ENTITY_MANAGER",    "ENTITY_MANAGER_TICK",    "PICKUP_MANAGER_TICK", "MAIN_THREAD_CHARACTER_PROCESSING",
};
const std::size_t kGameplayTaskCount = std::size(kGameplayTasks);
// Session 9 there: the helmet is placed in ENTITY_MANAGER alone.
const char* const kCarriesHeadTask = "ENTITY_MANAGER";
// The render jobs that read the render camera's cached eye and forward, found
// with a hardware read watch on the two in The Basement: the main view's
// lights, render and shadow lists, radiosity and software depth are built
// from them.
const char* const kRenderTasks[] = {
    "RENDER_GATHER_LIGHTS_MAIN_POV", "RENDER_BEGIN_MAIN_POV",      "BUILD_MAIN_RENDER_LIST",
    "BUILD_SHADOWS_RENDER_LISTS",    "RADIOSITY_PREPARE_INDIRECT", "SOFTWARE_Z_KICK",
};
const std::size_t kRenderTaskCount = std::size(kRenderTasks);

namespace {

using code::Insn;
using code::U32;

constexpr unsigned kPush = 0x68;
constexpr unsigned kMovLoad = 0x8B;      // mov r32, r/m32
constexpr unsigned kMovEaxAbs = 0xA1;    // mov eax, [abs32]
constexpr unsigned kCmpByteReg = 0x38;   // cmp r/m8, r8
constexpr unsigned kGroup1ByteImm = 0x80;  // /7 is cmp r/m8, imm8
constexpr unsigned kCmpReg = 0x3B;       // cmp r32, r/m32
constexpr unsigned kGroup3 = 0xF7;       // /0 is test r/m32, imm32
constexpr unsigned kMovsd = 0xA5;        // movsd (rep movsd copies)
constexpr unsigned kLea = 0x8D, kMovEcxImm = 0xB9, kGroup1Imm8 = 0x83, kPushReg = 0x50, kCallIndirect = 0xFF, kPopEsi = 0x5E,
                   kMovEsiImm = 0xBE;
constexpr int kAddSlash = 0, kCallSlash = 2;
// Second bytes of 0F opcodes.
constexpr unsigned kMovss = 0x10, kMovssStore = 0x11, kMovapsStore = 0x29, kDivss = 0x5E;
constexpr int kCmpSlash = 7, kTestSlash = 0;

// How many instructions of each function are read: enough to reach what is
// looked for in AI.exe, with room for a build that moves it a little.
constexpr std::size_t kPauseOpening = 12, kPublishOpening = 80, kPublishBody = 1500, kCameraUpdateBody = 400, kDeriveBody = 200,
                      kRaycastOpening = 8, kLockedOpening = 12;
// A Scaleform movie's viewport is 13 dwords: the buffer's width and height,
// left, top, width, height, the scissor's four, scale, aspect ratio, flags.
constexpr std::uint32_t kViewportDwords = 13;
// Functions that take the UI manager's lock and read the overlay's movie: in
// AI.exe there are dozens; fewer agreeing is no pattern.
constexpr std::size_t kMinLockedReaders = 3;
// The longest task, overlay or layer name read from the image's data, with its NUL.
constexpr std::size_t kMaxNameLength = 128;
// How far past a lookup of the follow behavior its uses are read, and how much
// of a function called on it.
constexpr std::size_t kBehaviorUse = 300, kSetterBody = 200, kLookupBody = 400;
constexpr unsigned kMovStore = 0x89, kPushImm8 = 0x6A, kPopReg = 0x58, kJmp = 0xE9, kJmpShort = 0xEB;
constexpr int kPushSlash = 6;
const char* const kFollowType = "FollowBehavior";
const char* const kFollowName = "Follow";

bool PushImm(const Insn& in) { return in.opcode == kPush && in.has_imm; }

// A NUL-terminated string at `at` in the image's data, or "" when there is none.
std::string StringAt(const code::Image& image, std::uintptr_t at) {
    if (!image.rdata.Holds(at) && !image.data.Holds(at)) return {};
    const code::Range& r = image.rdata.Holds(at) ? image.rdata : image.data;
    const char* text = reinterpret_cast<const char*>(at);
    const void* end = std::memchr(text, 0, std::min<std::size_t>(r.end - at, kMaxNameLength));
    if (!end) return {};
    return std::string(text, static_cast<const char*>(end));
}

// mov r32, [base + disp]: the register loaded, or -1.
int LoadFrom(const Insn& in, int base, std::uintptr_t& disp) {
    if (in.opcode != kMovLoad || !in.HasMemory() || in.base != base || in.index >= 0) return -1;
    disp = static_cast<std::uint32_t>(in.disp);
    return in.reg;
}

// What one sweep of the code collects: every push(task) push("NAME") call,
// and every mov ecx,[global] push("text") call.
struct Sweep {
    // Task name -> the functions registered under it.
    std::map<std::string, std::set<std::uintptr_t>> tasks;
    // Text pushed with ECX from a global -> (global, function called).
    std::map<std::string, std::set<std::pair<std::uintptr_t, std::uintptr_t>>> calledWithName;
    // push "Follow"; push "FollowBehavior"; call: the functions called, the
    // (type, name) strings pushed and the calls themselves.
    std::set<std::uintptr_t> followFinds;
    std::set<std::pair<std::uintptr_t, std::uintptr_t>> followNames;
    std::vector<Insn> followLookups;
};

// push(task) push("NAME") call register, where the compiler may put the store
// of the last call's result between the second push and the call.
Sweep Collect(const code::Code& code) {
    Sweep s;
    const code::Image& image = code.image();
    code.Sweep(4, [&](const std::vector<Insn>& w) {
        if (w.size() < 3 || !code::Call(w.back())) return;
        std::size_t type = w.size() - 2;
        if (!PushImm(w[type])) --type;
        if (type > 0 && PushImm(w[type]) && PushImm(w[type - 1]) && StringAt(image, static_cast<std::uint32_t>(w[type].imm)) == kFollowType &&
            StringAt(image, static_cast<std::uint32_t>(w[type - 1].imm)) == kFollowName) {
            s.followFinds.insert(w.back().target);
            s.followNames.insert({static_cast<std::uint32_t>(w[type].imm), static_cast<std::uint32_t>(w[type - 1].imm)});
            s.followLookups.push_back(w.back());
        }
        std::size_t name = w.size() - 2;
        if (!PushImm(w[name]) && name > 0 && w[name].opcode != kPush && !code::Call(w[name])) --name;
        if (!PushImm(w[name]) || name == 0) return;
        const std::string text = StringAt(image, static_cast<std::uint32_t>(w[name].imm));
        if (text.empty()) return;
        const Insn& before = w[name - 1];
        if (PushImm(before) && image.text.Holds(static_cast<std::uint32_t>(before.imm))) s.tasks[text].insert(static_cast<std::uint32_t>(before.imm));
        if (name == w.size() - 2 && before.opcode == kMovLoad && before.reg == code::kEcx && before.IsAbsolute())
            s.calledWithName[text].insert({static_cast<std::uint32_t>(before.disp), w.back().target});
    });
    return s;
}

std::string Hex(std::uintptr_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "0x%llx", static_cast<unsigned long long>(v));
    return b;
}

Part<Tasks> FindTasks(const Sweep& s) {
    Part<Tasks> out;
    Tasks t;
    std::vector<const char*> wanted(kGameplayTasks, kGameplayTasks + kGameplayTaskCount);
    wanted.insert(wanted.end(), kRenderTasks, kRenderTasks + kRenderTaskCount);
    wanted.push_back(kCameraTask);
    for (const char* name : wanted) {
        const auto it = s.tasks.find(name);
        if (it == s.tasks.end()) {
            out.why = std::string("no frame task registered as ") + name;
            return out;
        }
        if (it->second.size() != 1) {
            out.why = std::string("the frame task ") + name + " is registered " + std::to_string(it->second.size()) + " times";
            return out;
        }
        t.byName[name] = *it->second.begin();
    }
    out.value = std::move(t);
    return out;
}

// CAMERA_UPDATE opens with mov eax,[holder]; test dword [eax+field], mask:
// it holds the clock at 0 while the game is paused.
Part<Pause> FindPause(const code::Code& code, std::uintptr_t cameraUpdate) {
    Part<Pause> out;
    const std::vector<Insn> body = code.Body(cameraUpdate, kPauseOpening);
    for (std::size_t i = 0; i + 1 < body.size(); ++i) {
        const Insn& load = body[i];
        // mov r32,[abs] (8B /r), or mov eax,[abs] in its short form (A1).
        int reg = -1;
        std::uintptr_t holder = 0;
        if (load.opcode == kMovLoad && load.IsAbsolute()) reg = load.reg, holder = static_cast<std::uint32_t>(load.disp);
        else if (load.opcode == kMovEaxAbs && load.has_imm) reg = code::kEax, holder = static_cast<std::uint32_t>(load.imm);
        if (reg < 0) continue;
        for (std::size_t j = i + 1; j < body.size() && j < i + 3; ++j) {
            const Insn& test = body[j];
            // F7 /0 with a memory operand off the loaded register.
            if (test.opcode == kGroup3 && test.reg == kTestSlash && test.HasMemory() && test.base == reg && test.has_imm) {
                // test word [m], imm16 (66 F7 /0) is its word, not widened.
                const auto mask = static_cast<std::uint32_t>(test.imm_raw);
                out.value = Pause{holder, static_cast<std::uint32_t>(test.disp), mask};
                return out;
            }
        }
    }
    out.why = "CAMERA_UPDATE does not open by testing a global's pause mask";
    return out;
}

// The publish's opening, which picks the camera:
//   mov esi, ecx
//   mov eax, [esi+primary]            ; test eax, eax; je
//   cmp byte [eax+enabled], bl        ; je   (not enabled)
//   cmp byte [eax+suppressed], bl     ; jne  (suppressed)
//   cmp byte [esi+secondaryLive], 0   ; je
//   mov eax, [esi+secondary]
// then reads the chosen camera's orientation and eye as seven floats in a row.
std::optional<Publish> ReadPublish(const code::Code& code, std::uintptr_t f) {
    const std::vector<Insn> body = code.Body(f, kPublishOpening);
    std::size_t i = 0;
    while (i < body.size() && !(body[i].opcode == kMovLoad && body[i].mod == 3 && body[i].reg == code::kEsi && body[i].rm == code::kEcx)) ++i;
    if (i >= body.size() || i > 8) return std::nullopt;
    Publish p;
    p.function = f;
    int primaryReg = -1;
    for (++i; i < body.size() && primaryReg < 0; ++i) primaryReg = LoadFrom(body[i], code::kEsi, p.primary);
    if (primaryReg < 0) return std::nullopt;
    std::vector<std::uintptr_t> flags;
    for (; i < body.size() && flags.size() < 2; ++i)
        if (body[i].opcode == kCmpByteReg && body[i].HasMemory() && body[i].base == primaryReg) flags.push_back(static_cast<std::uint32_t>(body[i].disp));
    if (flags.size() != 2) return std::nullopt;
    p.primaryEnabled = flags[0];
    p.primarySuppressed = flags[1];
    for (; i < body.size(); ++i)
        if (body[i].opcode == kGroup1ByteImm && body[i].reg == kCmpSlash && body[i].HasMemory() && body[i].base == code::kEsi && body[i].has_imm && body[i].imm == 0) break;
    if (i >= body.size()) return std::nullopt;
    p.secondaryLive = static_cast<std::uint32_t>(body[i].disp);
    int secondaryReg = -1;
    for (++i; i < body.size() && secondaryReg < 0; ++i) secondaryReg = LoadFrom(body[i], code::kEsi, p.secondary);
    if (secondaryReg < 0) return std::nullopt;
    // movss xmm, [chosen+o] for o, o+4 .. o+0x18, before the first call.
    std::map<int, std::set<std::uintptr_t>> loads;
    for (; i < body.size() && !code::Call(body[i]); ++i)
        if (body[i].map == 1 && body[i].opcode2 == kMovss && body[i].HasMemory() && body[i].base >= 0 && body[i].base != code::kEsp && body[i].index < 0)
            loads[body[i].base].insert(static_cast<std::uint32_t>(body[i].disp));
    for (const auto& [reg, disps] : loads) {
        if (disps.size() != 7) continue;
        const std::uintptr_t o = *disps.begin();
        bool run = true;
        for (std::uintptr_t k = 0; k < 7; ++k) run = run && disps.count(o + 4 * k);
        if (!run) continue;
        // Two such runs and the camera's floats are not known.
        if (p.orientation) return std::nullopt;
        p.orientation = o;
        p.position = o + 16;
    }
    if (!p.orientation) return std::nullopt;
    return p;
}

// In the rest of the publish: the two cmp chosen,[esi+x] that pick the
// player's own cameras; divss by the manager's zoom then the store of the
// field of view; and the derive, the one callee that copies the 4x4 view
// (rep movsd) and stores two vectors off ECX's object with movaps.
bool ReadPublishRest(const code::Code& code, Publish& p) {
    const std::vector<Insn> body = code.Body(p.function, kPublishBody);
    int cams = 0;
    bool divided = false;
    for (const Insn& in : body) {
        if (in.opcode == kCmpReg && in.HasMemory() && in.base == code::kEsi && in.index < 0 && cams < 2)
            p.playerCameras[cams++] = static_cast<std::uint32_t>(in.disp);
        if (in.map == 1 && in.opcode2 == kDivss && in.HasMemory() && in.base == code::kEsi) divided = true;
        if (divided && !p.fov && in.map == 1 && in.opcode2 == kMovssStore && in.IsAbsolute()) p.fov = static_cast<std::uint32_t>(in.disp);
        if (!code::Call(in) || p.derive) continue;
        const std::vector<Insn> callee = code.Body(in.target, kDeriveBody);
        bool copies = false;
        std::vector<std::uintptr_t> stores;
        for (const Insn& c : callee) {
            if (c.opcode == kMovsd) copies = true;
            if (c.map == 1 && c.opcode2 == kMovapsStore && c.HasMemory() && c.base == code::kEax && c.index < 0) stores.push_back(static_cast<std::uint32_t>(c.disp));
        }
        if (copies && stores.size() == 2) {
            p.derive = in.target;
            p.derivedEye = stores[0];
            p.derivedForward = stores[1];
        }
    }
    return cams == 2 && p.fov && p.derive;
}

Part<Publish> FindPublish(const code::Code& code, std::uintptr_t cameraUpdate) {
    Part<Publish> out;
    std::vector<Publish> found;
    for (const Insn& in : code.Body(cameraUpdate, kCameraUpdateBody))
        if (code::Call(in))
            if (auto p = ReadPublish(code, in.target)) found.push_back(*p);
    if (found.size() != 1) {
        out.why = "CAMERA_UPDATE calls " + std::to_string(found.size()) + " functions shaped as the camera publish, not one";
        return out;
    }
    if (!ReadPublishRest(code, found[0])) {
        out.why = "the camera publish at " + Hex(found[0].function) +
                  " lacks the player's cameras, the field of view's store or the derive of the cached forward";
        return out;
    }
    out.value = found[0];
    return out;
}

// The collision layers' names, from the table of pointers in .data that
// starts at "COL_EVERYTHING", when there is one such table.
Part<std::vector<std::string>> FindLayerNames(const code::Code& code) {
    Part<std::vector<std::string>> out;
    const code::Image& image = code.image();
    const std::vector<std::uintptr_t> first = code.Strings("COL_EVERYTHING");
    std::uintptr_t table = 0;
    for (const std::uintptr_t s : first)
        for (std::uintptr_t at = image.data.begin; at + 4 <= image.data.end; at += 4)
            if (U32(at) == s) {
                if (table) {
                    out.why = "more than one table names COL_EVERYTHING";
                    return out;
                }
                table = at;
            }
    if (!table) {
        out.why = "no table of collision layer names (COL_EVERYTHING)";
        return out;
    }
    std::vector<std::string> layers;
    for (std::uintptr_t at = table; at + 4 <= image.data.end; at += 4) {
        const std::string name = StringAt(image, U32(at));
        if (name.rfind("COL_", 0) != 0) break;
        layers.push_back(name);
    }
    out.value = std::move(layers);
    return out;
}

// Havok's castRay opens its "TtworldCastRay" timer; its one caller is
// CATHODE's raycast, which loads the world from a global first. The layer
// names are a table of pointers in .data starting at "COL_EVERYTHING".
Part<Raycast> FindRaycast(const code::Code& code) {
    Part<Raycast> out;
    const std::vector<std::uintptr_t> timer = code.Strings("TtworldCastRay");
    if (timer.size() != 1) {
        out.why = "Havok's TtworldCastRay timer name is there " + std::to_string(timer.size()) + " times";
        return out;
    }
    const std::vector<std::uintptr_t> naming = code.Naming(static_cast<std::uint32_t>(timer[0]));
    std::set<std::uintptr_t> castRays;
    for (const std::uintptr_t at : naming)
        if (const std::uintptr_t f = code.FunctionOf(at)) castRays.insert(f);
    if (castRays.size() != 1) {
        out.why = std::to_string(castRays.size()) + " functions open Havok's TtworldCastRay timer";
        return out;
    }
    const std::vector<std::uintptr_t> calls = code.CallsTo(*castRays.begin());
    if (calls.size() != 1) {
        out.why = "Havok's castRay has " + std::to_string(calls.size()) + " callers, not CATHODE's raycast alone";
        return out;
    }
    Raycast r;
    r.function = code.FunctionOf(calls[0]);
    for (const Insn& in : code.Body(r.function, kRaycastOpening))
        if (in.opcode == kMovLoad && in.reg == code::kEcx && in.IsAbsolute()) {
            r.world = static_cast<std::uint32_t>(in.disp);
            break;
        }
    if (!r.function || !r.world) {
        out.why = "CATHODE's raycast does not load the Havok world from a global";
        return out;
    }
    Part<std::vector<std::string>> layers = FindLayerNames(code);
    if (!layers.value) {
        out.why = std::move(layers.why);
        return out;
    }
    r.layers = std::move(*layers.value);
    out.value = std::move(r);
    return out;
}

// The overlay record's movie: the overlay's functions open by taking the UI
// manager's lock (the critical section 4 bytes into the manager, entered with
// `this` kept in ESI) and then load the movie off `this` and read its vtable
// (AI.exe 0x8081E0 and the same opening throughout the HUD). Every such
// function must name the same offset.
std::optional<std::uintptr_t> FindPlayer(const code::Code& code, std::uintptr_t manager, std::string& why) {
    std::set<std::uintptr_t> offsets;
    std::size_t readers = 0;
    for (const std::uintptr_t at : code.Naming(static_cast<std::uint32_t>(manager))) {
        const std::vector<Insn> body = code.Body(at, kLockedOpening);
        if (body.size() < 4 || body[0].opcode != kMovLoad || !body[0].IsAbsolute()) continue;
        const int r = body[0].reg;
        if (!(body[1].opcode == kGroup1Imm8 && body[1].mod == 3 && body[1].rm == r && body[1].reg == kAddSlash && body[1].imm == 4)) continue;
        if (body[2].opcode != kPushReg + static_cast<unsigned>(r)) continue;
        bool thisInEsi = false;
        std::size_t i = 3;
        for (; i < body.size() && !(body[i].opcode == kCallIndirect && body[i].reg == kCallSlash && body[i].IsAbsolute()); ++i) {
            const Insn& in = body[i];
            if (in.opcode == kMovLoad && in.mod == 3 && in.reg == code::kEsi && in.rm == code::kEcx) thisInEsi = true;
            else if (((in.opcode == kMovLoad || in.opcode == kLea) && in.reg == code::kEsi) || in.opcode == kPopEsi || in.opcode == kMovEsiImm) thisInEsi = false;
        }
        if (!thisInEsi || i + 2 >= body.size()) continue;
        const Insn& load = body[i + 1];
        const Insn& vtable = body[i + 2];
        std::uintptr_t disp = 0;
        const int movie = LoadFrom(load, code::kEsi, disp);
        if (movie < 0 || disp == 0 || vtable.opcode != kMovLoad || !vtable.HasMemory() || vtable.base != movie || vtable.index >= 0 || vtable.disp != 0) continue;
        offsets.insert(disp);
        ++readers;
    }
    if (offsets.size() != 1 || readers < kMinLockedReaders) {
        why = std::to_string(readers) + " functions take the UI manager's lock and read a movie off the overlay, at " +
              std::to_string(offsets.size()) + " offsets: where an overlay keeps its Scaleform movie is not known";
        return std::nullopt;
    }
    return *offsets.begin();
}

// The movie's viewport: the movie's viewport getter copies the 13 dwords out of
// the movie, lea esi, [ecx + viewport]; mov ecx, 13; rep movsd (AI.exe
// 0xCEF210), and nothing else in the code copies 13 dwords from ECX's object.
std::optional<std::uintptr_t> FindViewport(const code::Code& code, std::string& why) {
    std::set<std::uintptr_t> offsets;
    code.Sweep(3, [&](const std::vector<Insn>& w) {
        if (w.size() < 3 || w[2].opcode != kMovsd) return;
        const Insn& lea = w[0];
        if (!(lea.opcode == kLea && lea.HasMemory() && lea.reg == code::kEsi && lea.base == code::kEcx && lea.index < 0 && lea.disp > 0)) return;
        if (!(w[1].opcode == kMovEcxImm && w[1].has_imm && w[1].imm == kViewportDwords)) return;
        offsets.insert(static_cast<std::uint32_t>(lea.disp));
    });
    if (offsets.size() != 1) {
        why = std::to_string(offsets.size()) +
              " places copy Scaleform's 13-dword viewport out of an object, not one: where a movie keeps its viewport is not known";
        return std::nullopt;
    }
    return *offsets.begin();
}

// Every overlay the HUD finds by name is looked up as
//   mov ecx, [manager]; push "name"; call find
Part<Hud> FindHud(const code::Code& code, const Sweep& s) {
    Part<Hud> out;
    std::optional<std::set<std::pair<std::uintptr_t, std::uintptr_t>>> common;
    for (const char* name : {"pickupOverlay", "weaponstuff"}) {
        const auto it = s.calledWithName.find(name);
        if (it == s.calledWithName.end()) {
            out.why = std::string("nothing looks the ") + name + " overlay up by name";
            return out;
        }
        if (!common) {
            common = it->second;
            continue;
        }
        std::set<std::pair<std::uintptr_t, std::uintptr_t>> both;
        std::set_intersection(common->begin(), common->end(), it->second.begin(), it->second.end(), std::inserter(both, both.begin()));
        common = std::move(both);
    }
    if (common->size() != 1) {
        out.why = "the overlays are looked up " + std::to_string(common->size()) + " ways in common, not through one manager";
        return out;
    }
    Hud h{common->begin()->first, common->begin()->second};
    const std::optional<std::uintptr_t> player = FindPlayer(code, h.manager, out.why);
    if (!player) return out;
    const std::optional<std::uintptr_t> viewport = FindViewport(code, out.why);
    if (!viewport) return out;
    h.player = *player;
    h.viewport = *viewport;
    out.value = h;
    return out;
}

// The 32-bit registers `in` writes, as a mask (bit n for register n). An
// instruction not listed writes none that this reader follows: x87 and SSE
// work, stores to memory, compares and tests.
unsigned Written(const Insn& in) {
    const auto bit = [](int r) { return r >= 0 ? 1u << (r & 7) : 0u; };
    // An 8-bit register operand of 4 to 7 is AH, CH, DH or BH.
    const auto byteBit = [](int r) { return 1u << (r & 3); };
    const bool reg = in.has_modrm && in.mod == 3;
    if (in.map == 1) {
        const unsigned op2 = in.opcode2;
        switch (op2) {
            case 0xAF: case 0xB6: case 0xB7: case 0xBC: case 0xBD: case 0xBE: case 0xBF:
                return in.has_modrm ? bit(in.reg) : 0;
            default:
                break;
        }
        if (op2 >= 0xC8 && op2 <= 0xCF) return bit(static_cast<int>(op2 & 7));
        if ((op2 >= 0x40 && op2 <= 0x4F) && in.has_modrm) return bit(in.reg);
        if ((op2 >= 0x90 && op2 <= 0x9F) && reg) return byteBit(in.rm);
        if (op2 == 0x31 || op2 == 0xA2) return bit(code::kEax) | bit(code::kEbx) | bit(code::kEcx) | bit(code::kEdx);
        return 0;
    }
    const unsigned op = in.opcode;
    switch (op) {
        case 0x03: case 0x0B: case 0x13: case 0x1B: case 0x23: case 0x2B: case 0x33: case 0x69: case 0x6B: case 0x8B: case 0x8D:
            return in.has_modrm ? bit(in.reg) : 0;
        case 0x02: case 0x0A: case 0x12: case 0x1A: case 0x22: case 0x2A: case 0x32: case 0x8A:
            return in.has_modrm ? byteBit(in.reg) : 0;
        case 0x01: case 0x09: case 0x11: case 0x19: case 0x21: case 0x29: case 0x31: case 0x89: case 0x8F: case 0xC1: case 0xC7: case 0xD1:
        case 0xD3:
            return reg ? bit(in.rm) : 0;
        case 0x00: case 0x08: case 0x10: case 0x18: case 0x20: case 0x28: case 0x30: case 0x88: case 0xC0: case 0xC6: case 0xD0: case 0xD2:
        case 0xFE:
            return reg ? byteBit(in.rm) : 0;
        case 0x80:
            return reg && in.reg != kCmpSlash ? byteBit(in.rm) : 0;
        case 0x81: case 0x83:
            return reg && in.reg != kCmpSlash ? bit(in.rm) : 0;
        case 0x86: case 0x87:
            return in.has_modrm ? (op == 0x86 ? byteBit(in.reg) | (reg ? byteBit(in.rm) : 0) : bit(in.reg) | (reg ? bit(in.rm) : 0)) : 0;
        case 0xF6: case 0xF7:
            // not, neg: the operand; mul, imul, div, idiv: EAX and EDX.
            if (in.reg >= 4) return bit(code::kEax) | bit(code::kEdx);
            return (in.reg == 2 || in.reg == 3) && reg ? (op == 0xF6 ? byteBit(in.rm) : bit(in.rm)) : 0;
        case 0xFF:
            return reg && in.reg <= 1 ? bit(in.rm) : 0;
        case 0x05: case 0x0D: case 0x15: case 0x1D: case 0x25: case 0x2D: case 0x35: case 0x04: case 0x0C: case 0x14: case 0x1C: case 0x24:
        case 0x2C: case 0x34: case 0x98: case 0x9F: case 0xA0: case 0xA1:
            return bit(code::kEax);
        case 0x99:
            return bit(code::kEdx);
        case 0xA4: case 0xA5: case 0xA6: case 0xA7: case 0xAA: case 0xAB: case 0xAC: case 0xAD: case 0xAE: case 0xAF:
            // String operations move ESI and EDI, count ECX down under rep, and load or scan with EAX.
            return bit(code::kEsi) | bit(code::kEdi) | bit(code::kEcx) | bit(code::kEax);
        default:
            break;
    }
    if ((op >= 0x40 && op <= 0x4F) || (op >= 0x58 && op <= 0x5F) || (op >= 0xB8 && op <= 0xBF)) return bit(static_cast<int>(op & 7));
    if (op >= 0xB0 && op <= 0xB7) return byteBit(static_cast<int>(op & 7));
    if (op >= 0x91 && op <= 0x97) return bit(static_cast<int>(op & 7)) | bit(code::kEax);
    return 0;
}

// Follows the registers that hold one value across `in`: mov r, r from one of
// them adds r, a write takes the register out, and a call takes EAX, ECX and EDX.
void Follow(const Insn& in, std::set<int>& held) {
    if (code::Call(in) || (in.opcode == kCallIndirect && in.reg == kCallSlash)) {
        held.erase(code::kEax), held.erase(code::kEcx), held.erase(code::kEdx);
        return;
    }
    const bool copy = in.has_modrm && in.mod == 3 && !in.opsize16 &&
                      ((in.opcode == kMovLoad && held.count(in.rm)) || (in.opcode == kMovStore && held.count(in.reg)));
    const int to = in.opcode == kMovLoad ? in.reg : in.rm;
    const unsigned written = Written(in);
    for (int r = 0; r < 8; ++r)
        if (written & (1u << r)) held.erase(r);
    if (copy) held.insert(to);
}

// The functions called with ECX = the behavior a lookup at `call` returned,
// read in a line from it to the function's end or the first jmp, after which
// the registers say nothing; a jmp with ECX = the behavior to another
// function's start is a call on it.
std::set<std::uintptr_t> CalledOnBehavior(const code::Code& code, const Insn& call) {
    std::set<std::uintptr_t> out;
    std::set<int> held{code::kEax};
    const std::uintptr_t caller = code.FunctionOf(call.rva);
    for (const Insn& in : code.Body(code::Next(call), kBehaviorUse)) {
        if (code::Ret(in)) break;
        const bool tail = in.opcode == kJmp && in.target != caller && code.Starts(in.target);
        if ((code::Call(in) || tail) && held.count(code::kEcx)) out.insert(code.Through(in.target));
        if (in.opcode == kJmp || in.opcode == kJmpShort) break;
        Follow(in, held);
    }
    return out;
}

// The 32-bit fields of `this` (ECX on entry) that the thiscall at `fn` stores
// its first stack argument in, read in a line from its start. The argument
// is [esp + 4] past the pushes so far, or [ebp + 8] once `mov ebp, esp` is
// made after a push of EBP; a load is taken only while every push and pop
// since the start is counted.
std::set<std::uint32_t> StoresOfFirstArgument(const code::Code& code, std::uintptr_t fn) {
    std::set<std::uint32_t> out;
    std::set<int> self{code::kEcx}, argument;
    int pushed = 0;
    std::optional<int> frame;
    bool stackKnown = true;
    for (const Insn& in : code.Body(fn, kSetterBody)) {
        if (code::Ret(in)) break;
        if ((in.opcode >= kPushReg && in.opcode <= kPushReg + 7) || in.opcode == kPush || in.opcode == kPushImm8 || (in.opcode == kCallIndirect && in.reg == kPushSlash)) {
            ++pushed;
            continue;
        }
        if (in.opcode >= kPopReg && in.opcode <= kPopReg + 7) --pushed;
        if (stackKnown && in.opcode == kMovLoad && in.has_modrm && in.mod == 3 && in.reg == code::kEbp && in.rm == code::kEsp) {
            frame = pushed;
            continue;
        }
        // A call pops what its callee takes, and a write to ESP moves it by an amount not followed here.
        if (code::Call(in) || (Written(in) & (1u << code::kEsp))) stackKnown = false;
        const bool fromStack = stackKnown && in.base == code::kEsp && in.disp == 4 * (pushed + 1);
        const bool fromFrame = frame && in.base == code::kEbp && in.disp == 4 * (*frame + 1);
        if (in.opcode == kMovLoad && !in.opsize16 && in.HasMemory() && in.index < 0 && (fromStack || fromFrame)) {
            self.erase(in.reg);
            argument.insert(in.reg);
            continue;
        }
        if (in.opcode == kMovStore && !in.opsize16 && in.HasMemory() && in.index < 0 && self.count(in.base) && argument.count(in.reg) && in.disp > 0)
            out.insert(static_cast<std::uint32_t>(in.disp));
        Follow(in, self);
        Follow(in, argument);
    }
    return out;
}

// Whether every return of the function at `fn` pops `bytes` of arguments; a
// jmp to another function's start leaves by a return not read here, so no.
bool Pops(const code::Code& code, std::uintptr_t fn, std::uint32_t bytes) {
    bool any = false;
    for (const Insn& in : code.Body(fn, kLookupBody)) {
        if (in.opcode == kJmp && in.target != fn && code.Starts(in.target)) return false;
        if (!code::Ret(in)) continue;
        if (in.opcode != 0xC2 || in.imm_raw != bytes) return false;
        any = true;
    }
    return any;
}

Part<Modifier> FindModifier(const code::Code& code, const Sweep& s) {
    Part<Modifier> out;
    if (s.followFinds.size() != 1 || s.followNames.size() != 1) {
        out.why = std::string("the camera's follow behavior is looked up by \"") + kFollowType + "\" through " + std::to_string(s.followFinds.size()) +
                  " functions with " + std::to_string(s.followNames.size()) + " pairs of names, not one";
        return out;
    }
    const std::uintptr_t find = *s.followFinds.begin();
    // The backend calls the lookup itself, as a thiscall with the two names on the stack.
    if (!Pops(code, find, 8)) {
        out.why = "the follow behavior's lookup at " + Hex(find) + " does not return popping its two names";
        return out;
    }
    std::set<std::uintptr_t> setters;
    for (const Insn& call : s.followLookups)
        for (const std::uintptr_t f : CalledOnBehavior(code, call)) setters.insert(f);
    std::set<std::uint32_t> fields;
    for (const std::uintptr_t f : setters)
        for (const std::uint32_t d : StoresOfFirstArgument(code, f)) fields.insert(d);
    if (fields.size() != 1) {
        out.why = "the " + std::to_string(setters.size()) + " functions called on a found follow behavior store their first argument in " +
                  std::to_string(fields.size()) + " of its fields, not one: where it keeps the modifier asked of it is not known";
        return out;
    }
    out.value = Modifier{find, s.followNames.begin()->first, s.followNames.begin()->second, *fields.begin()};
    return out;
}

}  // namespace

std::uint32_t Layer(const Raycast& r, const std::string& name) {
    for (std::size_t i = 0; i < r.layers.size(); ++i)
        if (r.layers[i] == name) return static_cast<std::uint32_t>(i);
    std::string all;
    for (const std::string& l : r.layers) all += (all.empty() ? "" : ", ") + l;
    throw std::runtime_error("the game has no collision layer " + name + "; it has " + all);
}

Found Discover(const code::Code& code) {
    Found f;
    f.image = code.image();
    const Sweep s = Collect(code);
    f.tasks = FindTasks(s);
    const auto camera = s.tasks.find(kCameraTask);
    if (camera == s.tasks.end() || camera->second.size() != 1)
        throw std::runtime_error("no one frame task is registered as CAMERA_UPDATE, so there is no camera to find");
    const std::uintptr_t cameraUpdate = *camera->second.begin();
    const Part<Publish> publish = FindPublish(code, cameraUpdate);
    if (!publish.value) throw std::runtime_error(publish.why);
    f.publish = *publish.value;
    f.pause = FindPause(code, cameraUpdate);
    f.raycast = FindRaycast(code);
    f.hud = FindHud(code, s);
    f.modifier = FindModifier(code, s);
    return f;
}

}  // namespace uht::cathode::found
