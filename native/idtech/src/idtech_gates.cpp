// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "idtech_gates.h"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "id_path.h"
#include "idtech_cvar.h"
#include "idtech_modules.h"
#include "idtech_types.h"
#include "live_objects.h"
#include <cameraunlock/memory/process_memory.h>

namespace uht::idtech::gates {
namespace {

namespace log = ::cameraunlock::logging;
using idt::Mat3;
using idt::Vec3;
using Gate = uht::profile::BasicGate<profile::Path>;

const cameraunlock::memory::ProcessMemory g_mem;

std::vector<profile::MenuEye> g_menuEyes;
// The profile's [[gate]]s that read a cvar; those that read an object are
// bound in g_objectGates.
std::vector<Gate> g_cvarGates;
double g_cmPerUnit = 2.54;

// Within this of a profile menu eye, looking within about 2.5 degrees of
// its forward, the view is that menu's own camera.
constexpr double kMenuEyeUnits = 1.0;
constexpr double kMenuForwardCos = 0.999;

std::string MenuEyeHeldBy(const Vec3& eye, const Mat3& axis) {
    for (const profile::MenuEye& m : g_menuEyes) {
        const double dx = eye.x - m.eye[0], dy = eye.y - m.eye[1], dz = eye.z - m.eye[2];
        const double facing = axis.m[0] * m.forward[0] + axis.m[1] * m.forward[1] + axis.m[2] * m.forward[2];
        if (dx * dx + dy * dy + dz * dz <= kMenuEyeUnits * kMenuEyeUnits && facing >= kMenuForwardCos)
            return "a menu's own camera (the profile's menu_eyes)";
    }
    return "";
}

// The console variables the profile's [[gate]]s read, found by a thread of
// their own in the game's modules, since a module that declares one (BRINK's
// gamex86.dll) may load after the backend and is scanned whole.
struct CVarSlot {
    std::string name;
    std::atomic<std::uintptr_t> object{0};
    std::atomic<std::uintptr_t> nameAt{0};
};
std::vector<std::unique_ptr<CVarSlot>> g_cvars;

const CVarSlot& SlotOf(const std::string& name) {
    for (const auto& s : g_cvars)
        if (s->name == name) return *s;
    throw std::logic_error("cvar " + name + " was never given a slot");
}

// Finds each cvar, and finds it again once the module that held it is gone.
// A slot left empty holds its gates' pose off. A pass that fails (the module
// list changing under EnumProcessModules, two objects naming one cvar) is
// logged once and tried again on the next. A module whose headers do not read
// (a resource-only DLL) is tried as many passes as any other, then passed over;
// why a cvar was not found in one is logged, and given again if no module
// declares it.
//
// A static idCVar found in a module that never registers it would stay found
// and read nothing, holding its gates off for good; no id Tech 4 module
// declares a cvar it does not register.
DWORD WINAPI ResolveCVars(LPVOID) {
    std::map<std::wstring, std::string> skipped;
    std::map<std::string, std::string> why;
    std::map<std::pair<HMODULE, std::wstring>, int> scans;
    std::set<std::string> unseen;
    std::string lastError;
    for (;;) {
        try {
            bool missing = false;
            for (auto& s : g_cvars) {
                const std::uintptr_t object = s->object.load(std::memory_order_acquire);
                if (object && cvar::Holds(g_mem, {object, s->nameAt.load(std::memory_order_relaxed)})) continue;
                if (object) {
                    log::Line("gates: cvar %s no longer reads; it is looked for again", s->name.c_str());
                    s->object.store(0, std::memory_order_release);
                    // Its module is gone, and one loaded in its place may sit at the same handle.
                    scans.clear();
                }
                missing = true;
            }
            if (missing) {
                bool allRead = true;
                for (const auto& [listed, file] : GameModules()) {
                    int& n = scans[{listed, file}];
                    if (n >= kScansPerModule) continue;
                    ++n;
                    allRead = false;
                    std::optional<cameraunlock::memory::LoadedModule> loaded;
                    {
                        // Held loaded only while LoadedModule reads its headers
                        // directly; one already gone, or another loaded where it
                        // was, is passed over. The scan after reads through g_mem,
                        // which survives the module going.
                        HMODULE module = nullptr;
                        if (!GetModuleHandleExW(0, file.c_str(), &module)) continue;
                        const std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(&FreeLibrary)> pin(module, &FreeLibrary);
                        if (module != listed) {
                            // Another module of that name, from another folder, or
                            // one loaded where the listed one was: the next pass lists it again.
                            if (skipped[file] != "another module") log::Line("gates: %s by name is not the module listed from the game's folder", uht::profile::Narrow(file).c_str());
                            skipped[file] = "another module";
                            continue;
                        }
                        // A resource-only DLL beside the game (BRINK's gdf.dll) has no
                        // code or data to declare a cvar in.
                        try {
                            loaded.emplace(reinterpret_cast<std::uintptr_t>(module));
                        } catch (const std::runtime_error& e) {
                            if (skipped[file] != e.what()) log::Line("gates: %s does not read as a module: %s", uht::profile::Narrow(file).c_str(), e.what());
                            skipped[file] = e.what();
                            continue;
                        }
                    }
                    for (auto& s : g_cvars) {
                        if (s->object.load(std::memory_order_acquire)) continue;
                        std::optional<cvar::Found> f;
                        try {
                            f = cvar::Find(g_mem, loaded->Map(), s->name);
                        } catch (const std::runtime_error& e) {
                            const std::string reason = std::string(e.what()) + " in " + uht::profile::Narrow(file);
                            if (why[s->name] != reason) log::Line("gates: %s", reason.c_str());
                            why[s->name] = reason;
                            continue;
                        }
                        if (!f) continue;
                        s->nameAt.store(f->name, std::memory_order_relaxed);
                        s->object.store(f->object, std::memory_order_release);
                        unseen.erase(s->name);
                        why.erase(s->name);
                        const std::optional<std::int32_t> v = cvar::Integer(g_mem, *f);
                        log::Line("gates: cvar %s is the static idCVar at %s+0x%llx, reading %s", s->name.c_str(), uht::profile::Narrow(file).c_str(),
                                  static_cast<unsigned long long>(f->object - reinterpret_cast<std::uintptr_t>(listed)),
                                  v ? std::to_string(*v).c_str() : "nothing");
                    }
                }
                if (allRead)
                    for (const auto& s : g_cvars)
                        if (!s->object.load(std::memory_order_acquire) && unseen.insert(s->name).second) {
                            const auto w = why.find(s->name);
                            if (w != why.end())
                                log::Line("gates: cvar %s was not read (%s), so its gates hold the pose off", s->name.c_str(), w->second.c_str());
                            else
                                log::Line("gates: no module in the game's folder declares cvar %s, so its gates hold the pose off", s->name.c_str());
                        }
            }
            lastError.clear();
        } catch (const std::exception& e) {
            if (lastError != e.what()) log::Line("gates: finding the cvars failed, tried again in %lu ms: %s", kModuleRetryMs, e.what());
            lastError = e.what();
        }
        Sleep(kModuleRetryMs);
    }
}

// Why a [[gate]] holds the pose off this frame; empty when none does.
std::string CVarHeldBy() {
    return cvar::HeldBy(g_cvarGates, [](const std::string& name) -> std::optional<std::int32_t> {
        const CVarSlot& s = SlotOf(name);
        const std::uintptr_t object = s.object.load(std::memory_order_acquire);
        if (!object) return std::nullopt;
        return cvar::Integer(g_mem, {object, s.nameAt.load(std::memory_order_relaxed)});
    });
}

// The [[gate]]s that read a field of a live object (id Tech 6): each path
// bound against the engine's type tables, its root the live object of its
// class, found by the heap sweep (live_objects.h).
struct BoundObjectGate {
    Gate gate;
    idt::BoundPath path;  // a view_near gate's ends at an idVec3
    std::vector<idt::BoundPath> unless;
    std::vector<idt::BoundPath> unlessAny;
};
// The root that is no live object but the engine's frame parameters, found
// in the image (idtech_discovery.h FrameParms).
constexpr char kFrameParms[] = "gameFrameParms_t";
// Each root's object, or 0 while there is none: a live object the sweep
// finds, or the frame parameters.
std::map<std::string, std::function<std::uintptr_t()>> g_roots;
std::vector<std::unique_ptr<idt::LiveObject>> g_live;
std::vector<BoundObjectGate> g_objectGates;
// [ads] aiming, bound against the type tables: the sights are up while any
// reads truthy, and not while its object is not found.
std::vector<idt::BoundPath> g_aiming;
// [reticle] aim_point, bound against the type tables.
std::optional<idt::BoundPath> g_aimPoint;
std::string g_aimText;

std::optional<double> ReadObject(const idt::BoundPath& b) {
    const std::uintptr_t root = g_roots.at(b.path.root)();
    if (!root) return std::nullopt;
    return idt::Read(g_mem, b, root);
}

bool Truthy(const idt::BoundPath& b) {
    const std::optional<double> v = ReadObject(b);
    return v && *v != 0;
}

// The idVec3 a path ends at; nothing while its object is not found or the
// point does not read.
std::optional<Vec3> ReadPoint(const idt::BoundPath& b) {
    const std::uintptr_t root = g_roots.at(b.path.root)();
    if (!root) return std::nullopt;
    const std::optional<std::uintptr_t> at = idt::Address(g_mem, b, root);
    Vec3 p;
    if (!at || !g_mem.Read(*at, &p, sizeof p) || !idt::Finite(p)) return std::nullopt;
    return p;
}

// How far, in game units, the eye is from the idVec3 a view_near path ends at.
std::optional<double> DistanceTo(const idt::BoundPath& b, const Vec3& eye) {
    const std::optional<Vec3> p = ReadPoint(b);
    if (!p) return std::nullopt;
    const double dx = eye.x - p->x, dy = eye.y - p->y, dz = eye.z - p->z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// What a gate's path reads: a number, or a view_near gate's distance from the
// eye in game units.
std::optional<double> GateValue(const BoundObjectGate& b, const Vec3& eye) {
    return b.gate.kind == Gate::Kind::ViewNear ? DistanceTo(b.path, eye) : ReadObject(b.path);
}

#ifdef UHT_DEV_INPUT
// Dev builds: each object gate path's value as it changes, so a rig can see
// what a candidate reads in a cutscene, on death or in a menu. Every gate is
// read each frame, whichever blocks first, and each has its own budget.
void NoteGateValues(const Vec3& eye) {
    constexpr int kPerGate = 80;
    struct Seen {
        std::string last;
        int logged = 0;
    };
    static std::vector<Seen> seen(g_objectGates.size());
    for (std::size_t i = 0; i < g_objectGates.size(); ++i) {
        const BoundObjectGate& b = g_objectGates[i];
        const bool toPoint = b.gate.kind == Gate::Kind::ViewNear;
        const std::optional<double> v = GateValue(b, eye);
        char buf[48];
        // A distance to the nearest 10 units, so walking does not use up the lines.
        if (v && toPoint) std::snprintf(buf, sizeof(buf), "%.0f units from the eye", std::round(*v / 10) * 10);
        else if (v) std::snprintf(buf, sizeof(buf), "%g", *v);
        else std::snprintf(buf, sizeof(buf), "does not read");
        Seen& s = seen[i];
        if (s.logged > kPerGate || s.last == buf) continue;
        s.last = buf;
        const std::string& path = g_objectGates[i].gate.path.text;
        if (++s.logged > kPerGate) log::Line("gates: %s changed %d times, no longer logged", path.c_str(), kPerGate);
        else log::Line("gates: %s %s", path.c_str(), buf);
    }
}
#endif

// Why an object [[gate]] holds the pose off this frame; empty when none does.
std::string ObjectHeldBy(const Vec3& eye) {
#ifdef UHT_DEV_INPUT
    NoteGateValues(eye);
#endif
    for (const BoundObjectGate& b : g_objectGates) {
        const Gate& gate = b.gate;
        const std::optional<double> v = GateValue(b, eye);
        bool block = false;
        if (!v) {
            block = gate.unreadable == Gate::Unreadable::Block;
        } else {
            switch (gate.kind) {
                case Gate::Kind::WhileTrue: block = *v != 0; break;
                case Gate::Kind::WhileFalse: block = *v == 0; break;
                case Gate::Kind::WhileEquals: block = *v == gate.value; break;
                case Gate::Kind::UnlessEquals: block = *v != gate.value; break;
                case Gate::Kind::WhileAbove: block = *v > gate.value; break;
                case Gate::Kind::WhileBelow: block = *v < gate.value; break;
                case Gate::Kind::ViewNear: block = *v > gate.maxCm / g_cmPerUnit; break;
                case Gate::Kind::Class: break;  // refused at load
            }
        }
        if (!block || (v && ::uht::profile::CutsceneLifted(gate))) continue;
        bool aside = !b.unless.empty();
        for (const idt::BoundPath& u : b.unless) aside = aside && Truthy(u);
        for (const idt::BoundPath& u : b.unlessAny) aside = aside || Truthy(u);
        if (aside) continue;
        return v ? gate.reason : gate.reason + " (" + gate.path.text + " does not read)";
    }
    return {};
}

#if defined(_WIN64)
std::atomic<std::uintptr_t> g_frameParms{0};
// What ResolveFrameParms looks for, set before it starts.
const cameraunlock::memory::ModuleMap* g_frameMap = nullptr;
FrameParms g_frameFound;

void PublishFrameParms(std::uintptr_t common) {
    const std::uintptr_t block = common + g_frameFound.at;
    g_frameParms.store(block, std::memory_order_release);
    log::Line("gates: %s is idCommonLocal +0x%x, at image +0x%llx", kFrameParms, static_cast<unsigned>(g_frameFound.at),
              static_cast<unsigned long long>(block - g_frameMap->base));
}

// The static idCommonLocal holds its vtable once the game's static
// constructors have run, which a very early injection can come before, so it
// is looked for until found; its gates read nothing until then.
DWORD WINAPI ResolveFrameParms(LPVOID) {
    for (;;) {
        const std::vector<std::uintptr_t> statics = StaticsHolding(g_mem, *g_frameMap, g_frameFound.vtable);
        if (statics.size() == 1) {
            PublishFrameParms(statics.front());
            return 0;
        }
        if (statics.size() > 1) {
            log::Line("gates: %zu places in the image's writable data hold idCommonLocal's vtable, so %s is not known and its gates let the pose through",
                      statics.size(), kFrameParms);
            return 0;
        }
        Sleep(kModuleRetryMs);
    }
}
#endif

// The frame parameters' block: a member of a static object, so once found it
// stays where it is. Where the code that hands it out is not found, its gates
// read nothing and let the pose through, which the log says: head tracking
// goes on without them.
std::function<std::uintptr_t()> FrameParmsRoot(const cameraunlock::memory::ModuleMap& map) {
#if defined(_WIN64)
    g_frameMap = &map;
    g_frameFound = FindFrameParms(g_mem, map);
    if (!g_frameFound.at) {
        log::Line("gates: %s was not found, so its gates let the pose through: %s", kFrameParms, g_frameFound.why.c_str());
    } else if (g_frameFound.common) {
        PublishFrameParms(g_frameFound.common);
    } else {
        log::Line("gates: %s not found yet, looked for again every %lu ms: %s", kFrameParms, kModuleRetryMs, g_frameFound.why.c_str());
        if (HANDLE t = CreateThread(nullptr, 0, ResolveFrameParms, nullptr, 0, nullptr)) CloseHandle(t);
        else throw std::runtime_error(std::string("could not start the thread that finds ") + kFrameParms + ": " + std::to_string(GetLastError()));
    }
    return [] { return g_frameParms.load(std::memory_order_acquire); };
#else
    (void)map;
    throw std::runtime_error(std::string("the profile reads <") + kFrameParms + ">, which the id Tech backend finds only in 64-bit games");
#endif
}

// Whether the field a path ends at is a bool: the type of its last field,
// found by walking the path's classes through the type tables.
bool EndsAtBool(const idt::TypeInfo& types, const uht::idt::Path& path) {
    std::string cls = path.root;
    for (std::size_t i = 0; i < path.fields.size(); ++i) {
        const idt::Field* f = types.FindField(cls, path.fields[i]);
        if (!f) return false;
        if (i + 1 == path.fields.size()) return f->type == "bool" && f->declarator.empty();
        cls = f->type;
    }
    return false;
}

// Binds the object gates and the [ads] aiming paths against the type tables
// of the game's module and starts the sweep for each class a path is rooted
// at, or finds the frame parameters for a path rooted at them. Throws, naming
// the path, when a field is not in the tables or a class has no vtable.
//
// A class with few embedded members has a weak shape, and the engine leaves
// stale copies of its objects behind (a DOOM idGameTimeManagerLocal copy read
// 32 where its paused bool sits). So an object is taken, and kept, only while
// every bool the gates and aiming paths read from it holds 0 or 1.
void InstallObjects(const cameraunlock::memory::ModuleMap& map, std::vector<Gate> gates, const std::vector<profile::Path>& aiming,
                    const std::optional<profile::Path>& aimPoint) {
    const idt::TypeInfo* const types = Types(map);
    if (!types) throw std::runtime_error("the profile reads object fields, and the game's type tables were not found: " + TypesWhy());
    std::map<std::string, std::vector<idt::BoundPath>> bools;
    const auto bind = [&map, &bools, types](const profile::Path& p) {
        idt::BoundPath b = idt::Bind(*p.object, *types);
        idt::FindVtables(b, g_mem, map);
        auto& checked = bools[p.object->root];
        // A one-bit bool reads only 0 or 1, so it tells no stale copy apart.
        if (EndsAtBool(*types, *p.object) && b.leaf != idt::BoundPath::Leaf::Bit) checked.push_back(b);
        return b;
    };
    const auto bindPoint = [&map, types](const profile::Path& p) {
        idt::BoundPath b = idt::BindObject(*p.object, *types, "idVec3");
        idt::FindVtables(b, g_mem, map);
        return b;
    };
    for (Gate& gate : gates) {
        const bool toPoint = gate.kind == Gate::Kind::ViewNear;
        BoundObjectGate b{gate, toPoint ? bindPoint(gate.path) : bind(gate.path), {}, {}};
        for (const profile::Path& u : gate.unless) b.unless.push_back(bind(u));
        for (const profile::Path& u : gate.unlessAny) b.unlessAny.push_back(bind(u));
        if (toPoint) {
            log::Line("gates: %s holds the pose off once the eye is over %.0f cm from it: %s", gate.path.text.c_str(), gate.maxCm,
                      gate.reason.c_str());
            // Its root is swept for with no bool to check unless another gate reads one.
            bools[gate.path.object->root];
        } else {
            log::Line("gates: %s holds the pose off: %s", gate.path.text.c_str(), gate.reason.c_str());
        }
        g_objectGates.push_back(std::move(b));
    }
    for (const profile::Path& a : aiming) {
        g_aiming.push_back(bind(a));
        log::Line("ads: the sights are up while %s reads true", a.text.c_str());
    }
    if (aimPoint) {
        g_aimPoint = bindPoint(*aimPoint);
        g_aimText = aimPoint->text;
        bools[aimPoint->object->root];
    }
    for (auto& [cls, paths] : bools) {
        if (cls == kFrameParms) {
            g_roots[cls] = FrameParmsRoot(map);
            continue;
        }
        idt::Shape shape = idt::ShapeOf(g_mem, map, *types, cls);
        log::Line("objects: %s is known by its vtable, %zu embedded members and %zu bools that must read 0 or 1", cls.c_str(),
                  shape.members.size(), paths.size());
        // Taken only when every bool reads 0 or 1; kept while none reads
        // anything else, a pointer on the way that is null for a moment (a
        // load) not counting against it.
        const auto checked = std::make_shared<const std::vector<idt::BoundPath>>(std::move(paths));
        const auto boolsHold = [checked](bool unreadableHolds) -> idt::LiveObject::Test {
            return [checked, unreadableHolds](std::uintptr_t object) {
                for (const idt::BoundPath& b : *checked) {
                    const std::optional<double> v = idt::Read(g_mem, b, object);
                    if (!v ? !unreadableHolds : (*v != 0 && *v != 1)) return false;
                }
                return true;
            };
        };
        idt::LiveObject* const live =
            g_live.emplace_back(std::make_unique<idt::LiveObject>(g_mem, std::move(shape), boolsHold(false), boolsHold(true))).get();
        g_roots[cls] = [live] { return live->Get(); };
    }
    if (!g_live.empty()) idt::StartSweeper();
}

// Whether the aim point read last frame, and how often that has changed.
std::atomic<bool> g_aimReads{false};
std::atomic<int> g_aimFlips{0};

}  // namespace

void Install(const Discovery& d, const cameraunlock::memory::ModuleMap& map, const profile::Profile& p, double cmPerUnit) {
    g_menuEyes = p.menuEyes;
    g_cmPerUnit = cmPerUnit;
    std::vector<Gate> objectGates;
    for (const Gate& gate : p.gates) (gate.path.object ? objectGates : g_cvarGates).push_back(gate);
    const std::vector<profile::Path> aiming = p.ads ? p.ads->aiming : std::vector<profile::Path>{};
    if (!objectGates.empty() || !aiming.empty() || p.reticleAimPoint) {
        if (d.generation == Generation::Tech4)
            throw std::runtime_error("the profile reads object fields (an object [[gate]], [ads] aiming or [reticle] aim_point), which id Tech 4 keeps no type tables for");
        InstallObjects(map, std::move(objectGates), aiming, p.reticleAimPoint);
    }
    if (g_cvarGates.empty()) return;
    if (d.generation != Generation::Tech4 || sizeof(void*) != 4)
        throw std::runtime_error("the profile's [[gate]]s read cvars, which the id Tech backend reads only in 32-bit id Tech 4");
    const auto slot = [](const profile::Path& path) {
        for (const auto& s : g_cvars)
            if (s->name == path.cvar) return;
        g_cvars.push_back(std::make_unique<CVarSlot>());
        g_cvars.back()->name = path.cvar;
    };
    for (const Gate& gate : g_cvarGates) {
        slot(gate.path);
        for (const profile::Path& u : gate.unless) slot(u);
        for (const profile::Path& u : gate.unlessAny) slot(u);
        log::Line("gates: %s holds the pose off: %s", gate.path.text.c_str(), gate.reason.c_str());
    }
    if (HANDLE t = CreateThread(nullptr, 0, ResolveCVars, nullptr, 0, nullptr)) CloseHandle(t);
    else throw std::runtime_error("could not start the thread that finds the gates' cvars: " + std::to_string(GetLastError()));
}

std::string HeldBy(const Vec3& eye, const Mat3& axis) {
    std::string held = MenuEyeHeldBy(eye, axis);
    if (held.empty()) held = CVarHeldBy();
    return held.empty() ? ObjectHeldBy(eye) : held;
}

bool ReadsAiming() { return !g_aiming.empty(); }

bool Aiming() { return std::any_of(g_aiming.begin(), g_aiming.end(), Truthy); }

float AimDepth(const Vec3& eye, const Mat3& axis) {
    constexpr float kFar = std::numeric_limits<float>::infinity();
    if (!g_aimPoint) return kFar;
    float depth = kFar;
    if (const std::optional<Vec3> p = ReadPoint(*g_aimPoint)) {
        const float* f = axis.Row(0);
        depth = (p->x - eye.x) * f[0] + (p->y - eye.y) * f[1] + (p->z - eye.z) * f[2];
    }
    const bool reads = depth > 0 && std::isfinite(depth);
    constexpr int kFlips = 40;
    if (g_aimReads.exchange(reads) != reads) {
        const int flips = g_aimFlips.fetch_add(1) + 1;
        if (flips < kFlips)
            log::Line(reads ? "hud: the aim point %s reads" : "hud: the aim point %s does not read ahead of the eye", g_aimText.c_str());
        else if (flips == kFlips)
            log::Line("hud: the aim point %s changed between read and not %d times, no longer logged", g_aimText.c_str(), kFlips);
    }
    return reads ? depth : kFar;
}

const std::string& AimText() { return g_aimText; }

}  // namespace uht::idtech::gates
