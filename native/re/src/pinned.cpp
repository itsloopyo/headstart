// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "pinned.h"

#include <Windows.h>
#include <intrin.h>

#include <MinHook.h>
#include <hde/hde64.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <utility>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>
#include <cameraunlock/re_engine/exe.h>
#include <cameraunlock/re_engine/tdb.h>

#include "gate.h"
#include "rt/rt.h"
#ifdef UHT_DEV_INPUT
#include "dev_console.h"
#endif

namespace uht::re::pinned {
namespace {

namespace log = cameraunlock::logging;

// Eight integer arguments in and out, so the pointers a hooked method takes go
// through as they came, the last four from the stack where the caller put them.
// Install takes only methods with no float argument or float return, which
// would ride in a vector register the work here can change.
constexpr int kArgs = 8;
using Fn = std::uint64_t (*)(std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t,
                             std::uint64_t);

struct Slot {
    Fn original = nullptr;
    std::string name;
    // Where the VM context sits: after the buffer a value wider than 8 bytes is
    // returned in, else first. The point follows it, after `self` for an
    // instance method.
    int context = 0;
    int point = 0;
    // Set once a call has the calling thread's context where `context` says.
    std::atomic<bool> checked{false};
    std::atomic<bool> saidMismatch{false};
#ifdef UHT_DEV_INPUT
    // movedOn: the moved ones placed from a camera that had moved since the pose was set.
    std::atomic<std::uint64_t> calls{0}, moved{0}, movedOn{0};
    static constexpr unsigned kCallers = 16;
    std::atomic<std::uintptr_t> callers[kCallers] = {};
#endif
};

constexpr int kSlots = 8;
Slot g_slots[kSlots];
int g_used = 0;

struct Pose {
    bool on = false;
    Mat4 repin{};
    Mat4 clean{};
    Mat4 drawn{};
    // The game camera's world matrix where it lives, read again at each
    // projection so the pose is laid on the camera the HUD projects from;
    // null to project from `clean`.
    std::uintptr_t camera = 0;
    // `clean` is the camera ProjectFrom names, read again at each projection in place of `camera`.
    bool sourced = false;
};
SRWLOCK g_lock = SRWLOCK_INIT;
Pose g_pose;
std::atomic<bool> g_enabled{true};
std::atomic<bool> g_saidMoved{false};

// The camera the hooked methods project from, when the profile names one (ProjectFrom).
struct Source {
    std::optional<Gate> chain;
    int matrix = -1;
    std::string path;
};
Source g_source;
std::atomic<bool> g_saidUnsourced{false};
// The type the getter chain answers, whose `matrix` field Source reads.
const rt::Type* g_sourceType = nullptr;

bool ReadMatrix(void* object, int offset, Mat4& out) {
    __try {
        std::memcpy(&out, rt::FieldAddress(object, offset), sizeof out);
        return true;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}

bool ReadSource(void* ctx, Mat4& out) {
    void* object = g_source.chain->Object(ctx);
    return object && ReadMatrix(object, g_source.matrix, out);
}

// The camera in `object` when it is of the type the getter chain answers.
bool ReadSourceOf(void* object, Mat4& out) {
    __try {
        if (rt::TypeOf(object) != g_sourceType) return false;
        std::memcpy(&out, rt::FieldAddress(object, g_source.matrix), sizeof out);
        return true;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}

// Whether the call's arguments are laid out as the type database says: the
// calling thread's VM context where the slot expects it. Asked until a call
// answers yes, so one call from a thread without a context does not decide it.
bool LaidOut(Slot& s, const std::uint64_t a[kArgs]) {
    if (s.checked.load(std::memory_order_acquire)) return true;
    const auto ctx = reinterpret_cast<std::uint64_t>(rt::Tdb::Get().ThreadContext());
    if (ctx && a[s.context] == ctx) {
        s.checked.store(true, std::memory_order_release);
        return true;
    }
    if (!s.saidMismatch.load(std::memory_order_relaxed) && !s.saidMismatch.exchange(true))
        log::Line("markers: %s was called without the VM context as argument %d, so that call's point is left as it is", s.name.c_str(),
                  s.context);
    return false;
}

#ifdef UHT_DEV_INPUT
void Count(Slot& s, void* caller) {
    const std::uint64_t n = s.calls.fetch_add(1, std::memory_order_relaxed);
    const auto at = reinterpret_cast<std::uintptr_t>(caller);
    for (const auto& c : s.callers)
        if (c.load(std::memory_order_relaxed) == at) return;
    s.callers[n % Slot::kCallers].store(at, std::memory_order_relaxed);
}
#endif

// Hands the method the point moved by the pose last Set, in `moved`.
void Move(Slot& s, std::uint64_t a[kArgs], float moved[4]) {
    if (!g_enabled.load(std::memory_order_relaxed)) return;
    Pose pose;
    AcquireSRWLockShared(&g_lock);
    pose = g_pose;
    ReleaseSRWLockShared(&g_lock);
    if (!pose.on || !LaidOut(s, a)) return;
    float p[4];
    std::memcpy(p, reinterpret_cast<const void*>(a[s.point]), sizeof p);
    Mat4 camera;
    // The camera as the HUD projects from it now. One that does not read, or is
    // more than a frame's move from the pose's, keeps the pose's own camera.
    const bool read = pose.sourced ? ReadSource(reinterpret_cast<void*>(a[s.context]), camera)
                                   : pose.camera && rt::SafeRead(pose.camera, &camera, sizeof camera);
    const bool movedOn = read && !SameCamera(camera, pose.clean) && WithinAFrame(pose.clean, camera);
    MovePoint(movedOn ? RepinAt(camera, pose.clean, pose.drawn) : pose.repin, p, moved);
    moved[3] = p[3];
    a[s.point] = reinterpret_cast<std::uint64_t>(moved);
#ifdef UHT_DEV_INPUT
    s.moved.fetch_add(1, std::memory_order_relaxed);
    if (movedOn) s.movedOn.fetch_add(1, std::memory_order_relaxed);
#endif
    // Loaded first: an exchange on every call would write the flag's cache line from each thread that places a marker.
    if (!g_saidMoved.load(std::memory_order_relaxed) && !g_saidMoved.exchange(true))
        log::Line("markers: %s placed a marker through the drawn view", s.name.c_str());
}

template <int S>
std::uint64_t Detour(std::uint64_t a0, std::uint64_t a1, std::uint64_t a2, std::uint64_t a3, std::uint64_t a4, std::uint64_t a5,
                     std::uint64_t a6, std::uint64_t a7) {
    Slot& s = g_slots[S];
#ifdef UHT_DEV_INPUT
    Count(s, _ReturnAddress());
#endif
    std::uint64_t a[kArgs] = {a0, a1, a2, a3, a4, a5, a6, a7};
    alignas(16) float moved[4];
    Move(s, a, moved);
    return s.original(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
}

constexpr Fn kDetour[kSlots] = {&Detour<0>, &Detour<1>, &Detour<2>, &Detour<3>, &Detour<4>, &Detour<5>, &Detour<6>, &Detour<7>};

struct Target {
    void* fn;
    std::string name;
    int context, point;
};

// The view matrix compiled scripts read from the camera. A HUD script that
// projects a point by the camera's view and projection matrices itself calls no
// method a point could be moved in, so the code behind via.Camera.get_ViewMatrix
// hands its callers in the named types a view matrix that projects each point
// where the drawn view shows it.
namespace views {

using Getter = std::uint64_t (*)(std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t);
Getter g_original = nullptr;

// [start, end) of the code of each method of the named types, sorted.
std::vector<std::pair<std::uintptr_t, std::uintptr_t>> g_code;
// Hooked is a getter of the camera ProjectFrom names, answering its view-projection matrix, in place of via.Camera's view matrix.
bool g_ofSource = false;
std::atomic<bool> g_saidReturn{false}, g_saidCamera{false}, g_saidOther{false}, g_saidHanded{false};
#ifdef UHT_DEV_INPUT
std::atomic<std::uint64_t> g_calls{0}, g_ours{0}, g_handed{0};
#endif

// A method's code runs to the next method the type database lists, or this
// far at most: compiled script methods sit together, and the last one before
// a stretch of engine code would otherwise take all of it.
constexpr std::uintptr_t kLongestMethod = 0x8000;
bool Ours(std::uintptr_t at) {
    const auto after = std::upper_bound(g_code.begin(), g_code.end(), at,
                                        [](std::uintptr_t a, const std::pair<std::uintptr_t, std::uintptr_t>& c) { return a < c.first; });
    return after != g_code.begin() && at < (after - 1)->second;
}

std::uint64_t Detour(std::uint64_t a0, std::uint64_t a1, std::uint64_t a2, std::uint64_t a3, std::uint64_t a4, std::uint64_t a5) {
    const std::uint64_t result = g_original(a0, a1, a2, a3, a4, a5);
#ifdef UHT_DEV_INPUT
    g_calls.fetch_add(1, std::memory_order_relaxed);
#endif
    if (!g_enabled.load(std::memory_order_relaxed) || !Ours(reinterpret_cast<std::uintptr_t>(_ReturnAddress()))) return result;
#ifdef UHT_DEV_INPUT
    g_ours.fetch_add(1, std::memory_order_relaxed);
#endif
    Pose pose;
    AcquireSRWLockShared(&g_lock);
    pose = g_pose;
    ReleaseSRWLockShared(&g_lock);
    if (!pose.on) return result;
    // A matrix returned by value comes back through the buffer the caller passed,
    // first or after the object, and the function returns its address.
    if (result != a0 && (g_ofSource || result != a1)) {
        if (!g_saidReturn.load(std::memory_order_relaxed) && !g_saidReturn.exchange(true))
            log::Line("markers: the %s returned %p, none of the buffers it was handed, so the HUD keeps the game's view",
                      g_ofSource ? "view-projection getter" : "view matrix getter", reinterpret_cast<void*>(result));
        return result;
    }
    if (g_ofSource) {
        // A managed getter: the buffer, the VM context, then the object it is called on. Code
        // folded with other getters is reached by their callers too, so both are checked.
        Mat4 now;
        if (a1 != reinterpret_cast<std::uint64_t>(rt::Tdb::Get().ThreadContext()) || !ReadSourceOf(reinterpret_cast<void*>(a2), now)) {
            if (!g_saidCamera.load(std::memory_order_relaxed) && !g_saidCamera.exchange(true))
                log::Line("markers: a view-projection read for the HUD was not called on a %s with the VM context, or did not read, so "
                          "that one is left as it is",
                          rt::Tdb::Get().FullName(*g_sourceType).c_str());
            return result;
        }
        // Another camera than the one the pose was set on, or one cut away since: left as the game made it.
        if (!SameCamera(now, pose.clean) && !WithinAFrame(pose.clean, now)) {
            if (!g_saidOther.load(std::memory_order_relaxed) && !g_saidOther.exchange(true))
                log::Line("markers: a view-projection read for the HUD is of a camera more than a frame from the one the pose was set on, so "
                          "that one is left as it is");
            return result;
        }
        auto* viewProj = reinterpret_cast<Mat4*>(result);
        *viewProj = RepinViewProj(*viewProj, now, pose.clean, pose.drawn);
#ifdef UHT_DEV_INPUT
        g_handed.fetch_add(1, std::memory_order_relaxed);
#endif
        if (!g_saidHanded.load(std::memory_order_relaxed) && !g_saidHanded.exchange(true))
            log::Line("markers: a HUD method was handed its camera's view-projection with the head pose on it");
        return result;
    }
    auto* view = reinterpret_cast<Mat4*>(result);
    if (!ViewOf(pose.clean, *view, kFrameTurn, kFrameMove)) {
        if (!g_saidCamera.load(std::memory_order_relaxed) && !g_saidCamera.exchange(true))
            log::Line("markers: a view matrix read for the HUD is not the game camera's, so that one is left as it is");
        return result;
    }
    *view = RepinView(*view, pose.clean, pose.drawn);
#ifdef UHT_DEV_INPUT
    g_handed.fetch_add(1, std::memory_order_relaxed);
#endif
    if (!g_saidHanded.load(std::memory_order_relaxed) && !g_saidHanded.exchange(true)) log::Line("markers: a HUD method was handed the drawn view's view matrix");
    return result;
}

// The code a method's type database entry runs: the target of the first call
// or jump in its first instructions, which is what compiled scripts call
// themselves. In Rise via.Camera.get_ViewMatrix's entry calls exe+418e7c0,
// which the snow.gui methods called 63850 times in one run in the village.
std::uintptr_t Behind(void* entry, const char* what) {
    constexpr std::size_t kLook = 0x40;
    // hde64 reads up to fifteen bytes whatever the instruction's length.
    std::uint8_t code[kLook + 15] = {};
    const auto at = reinterpret_cast<std::uintptr_t>(entry);
    if (!rt::SafeRead(at, code, sizeof code)) throw std::runtime_error(std::string("markers: the code of ") + what + " does not read");
    for (std::size_t i = 0; i < kLook;) {
        hde64s hs;
        const unsigned len = hde64_disasm(&code[i], &hs);
        if (hs.flags & F_ERROR) break;
        if (hs.opcode == 0xE8 || hs.opcode == 0xE9) {
            const std::uintptr_t target = at + i + len + static_cast<std::int32_t>(hs.imm.imm32);
            if (rt::Game().Contains(target)) return target;
        }
        if (hs.opcode == 0xC3 || hs.opcode == 0xE9) break;
        i += len;
    }
    throw std::runtime_error(std::string("markers: ") + what + " calls no code in the game within its first instructions");
}

}  // namespace views

}  // namespace

void Install(const std::vector<std::string>& through) {
    const rt::Tdb& tdb = rt::Tdb::Get();
    const rt::Type* vec3 = tdb.FindType("via.vec3");
    if (!vec3) throw std::runtime_error("markers: the type database has no via.vec3");
    // Every method is found before any is hooked, so a refusal hooks none.
    std::vector<Target> targets;
    for (const std::string& full : through) {
        const std::size_t dot = full.rfind('.');
        const std::string typeName = full.substr(0, dot), method = full.substr(dot + 1);
        const rt::Type* type = tdb.FindType(typeName);
        if (!type) throw std::runtime_error("markers: the type database has no " + typeName);
        int found = 0;
        for (const rt::Method& m : tdb.Methods(*type)) {
            if (method != m.name || m.firstParam != vec3) continue;
            std::string signature;
            bool floats = false;
            for (const rt::Type* p : tdb.ParamTypes(m)) {
                if (!p) throw std::runtime_error("markers: a parameter of " + full + " has a type the type database does not list");
                const std::string name = tdb.FullName(*p);
                signature += (signature.empty() ? "" : ", ") + name;
                floats = floats || name == "System.Single" || name == "System.Double";
            }
            const std::string named = full + "(" + signature + ")";
            // A float argument rides in a vector register, which the hook does not pass on.
            if (floats) {
                log::Line("markers: %s takes a float, so that overload is left alone", named.c_str());
                continue;
            }
            if (!m.fn || !m.returnType) throw std::runtime_error("markers: " + named + " has no code or no return type");
            const std::string returns = tdb.FullName(*m.returnType);
            if (returns == "System.Single" || returns == "System.Double")
                throw std::runtime_error("markers: " + named + " returns " + returns + ", which the hook cannot pass back");
            const bool buffer = tdb.ObjectType(*m.returnType) == rt::kObjectTypeValue && tdb.ValueSize(*m.returnType) > 8;
            const int context = buffer ? 1 : 0;
            const int point = context + (m.isStatic ? 1 : 2);
            if (point + m.numParams > kArgs)
                throw std::runtime_error("markers: " + named + " takes more arguments than the hook passes on");
            ++found;
            if (std::any_of(targets.begin(), targets.end(), [&m](const Target& t) { return t.fn == m.fn; })) continue;
            targets.push_back({m.fn, named, context, point});
        }
        if (!found) throw std::runtime_error("markers: " + typeName + " has no " + method + " taking a via.vec3 first and no float");
    }
    if (g_used + targets.size() > kSlots)
        throw std::runtime_error("markers: " + std::to_string(g_used + targets.size()) + " methods to hook, more than " + std::to_string(kSlots));
    const int first = g_used;
    // Takes off the hooks this call put on before `t`, whose own is not on.
    const auto refuse = [&](const Target& t) {
        for (int i = first; i < g_used; ++i) {
            MH_DisableHook(targets[i - first].fn);
            MH_RemoveHook(targets[i - first].fn);
        }
        g_used = first;
        throw std::runtime_error("markers: " + t.name + " could not be hooked");
    };
    for (const Target& t : targets) {
        Slot& s = g_slots[g_used];
        s.name = t.name;
        s.context = t.context;
        s.point = t.point;
        if (MH_CreateHook(t.fn, reinterpret_cast<void*>(kDetour[g_used]), reinterpret_cast<void**>(&s.original)) != MH_OK) refuse(t);
        if (MH_EnableHook(t.fn) != MH_OK) {
            MH_RemoveHook(t.fn);
            refuse(t);
        }
        ++g_used;
        log::Line("markers: %s is handed each point as the drawn view sees it", t.name.c_str());
    }
}

void InstallViews(const std::vector<std::string>& types, const std::string& getter) {
    if (views::g_original) throw std::runtime_error("markers: the view matrix getter is hooked already");
    const rt::Tdb& tdb = rt::Tdb::Get();
    std::uintptr_t target = 0;
    std::string hooked;
    if (getter.empty()) {
        const rt::Type* camera = tdb.FindType("via.Camera");
        if (!camera) throw std::runtime_error("markers: the type database has no via.Camera");
        const rt::Method getView = tdb.FindMethod(*camera, "get_ViewMatrix", 0);
        if (!getView.fn || !getView.returnType || tdb.FullName(*getView.returnType) != "via.mat4")
            throw std::runtime_error("markers: via.Camera has no get_ViewMatrix answering a via.mat4 with code");
        target = views::Behind(getView.fn, "via.Camera.get_ViewMatrix");
        hooked = "the code behind via.Camera.get_ViewMatrix";
    } else {
        if (!g_sourceType) throw std::runtime_error("[markers] drawn_view_getter reads the camera [markers.camera] names, and it names none");
        const std::size_t dot = getter.rfind('.');
        const std::string typeName = getter.substr(0, dot), method = getter.substr(dot + 1);
        const rt::Type* type = tdb.FindType(typeName);
        if (type != g_sourceType)
            throw std::runtime_error("[markers] drawn_view_getter " + getter + " is not of " + tdb.FullName(*g_sourceType) +
                                     ", the type [markers.camera] answers");
        const rt::Method m = tdb.FindMethod(*type, method, 0);
        if (!m.fn || m.isStatic || !m.returnType || tdb.FullName(*m.returnType) != "via.mat4")
            throw std::runtime_error("[markers] drawn_view_getter " + getter + " is no instance method answering a via.mat4 with code");
        target = reinterpret_cast<std::uintptr_t>(m.fn);
        hooked = getter;
    }
    std::vector<std::uintptr_t> starts;
    std::vector<std::uintptr_t> ours;
    // A start another type's method shares too is a stub, not the named type's
    // own code, and what follows it is not the HUD's.
    std::vector<std::uintptr_t> others;
    std::vector<int> found(types.size(), 0);
    for (std::uint32_t i = 0; i < tdb.NumTypes(); ++i) {
        const rt::Type& t = tdb.TypeAt(i);
        const std::vector<rt::Method> methods = tdb.Methods(t);
        if (methods.empty()) continue;
        const std::string name = tdb.FullName(t);
        int named = -1;
        for (std::size_t k = 0; k < types.size() && named < 0; ++k)
            if (name == types[k] ||
                (name.size() > types[k].size() && name.compare(0, types[k].size(), types[k]) == 0 && name[types[k].size()] == '.'))
                named = static_cast<int>(k);
        for (const rt::Method& m : methods) {
            if (!m.fn) continue;
            const auto at = reinterpret_cast<std::uintptr_t>(m.fn);
            starts.push_back(at);
            if (named < 0) {
                others.push_back(at);
                continue;
            }
            ours.push_back(at);
            ++found[named];
        }
    }
    for (std::size_t k = 0; k < types.size(); ++k)
        if (!found[k]) throw std::runtime_error("markers: no method with code in " + types[k] + " or a type inside it");
    std::sort(starts.begin(), starts.end());
    std::sort(others.begin(), others.end());
    std::sort(ours.begin(), ours.end());
    ours.erase(std::unique(ours.begin(), ours.end()), ours.end());
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> code;
    std::size_t shared = 0, bytes = 0;
    for (const std::uintptr_t at : ours) {
        if (std::binary_search(others.begin(), others.end(), at)) {
            ++shared;
            continue;
        }
        const auto next = std::upper_bound(starts.begin(), starts.end(), at);
        code.emplace_back(at, next == starts.end() ? at + views::kLongestMethod : std::min(*next, at + views::kLongestMethod));
        bytes += code.back().second - at;
    }
    if (code.empty()) throw std::runtime_error("markers: every method of the types named shares its code with a type outside them");
    views::g_code = std::move(code);
    views::g_ofSource = !getter.empty();
    void* fn = reinterpret_cast<void*>(target);
    const auto refuse = [&hooked] {
        views::g_original = nullptr;
        views::g_code.clear();
        views::g_ofSource = false;
        throw std::runtime_error("markers: " + hooked + " could not be hooked");
    };
    if (MH_CreateHook(fn, reinterpret_cast<void*>(&views::Detour), reinterpret_cast<void**>(&views::g_original)) != MH_OK) refuse();
    if (MH_EnableHook(fn) != MH_OK) {
        MH_RemoveHook(fn);
        refuse();
    }
    std::string names;
    for (const std::string& t : types) names += (names.empty() ? "" : ", ") + t;
    log::Line("markers: %s, exe+%llx, hands the %zu methods of %s (%zu KB of code; %zu shared with other types left out) the view as it is "
              "drawn",
              hooked.c_str(), static_cast<unsigned long long>(target - rt::Game().base), views::g_code.size(), names.c_str(), bytes / 1024, shared);
}

void ProjectFrom(const profile::GateCheck& camera, const std::string& matrix, rt::Scene& scene) {
    const rt::Tdb& tdb = rt::Tdb::Get();
    if (g_source.chain) throw std::runtime_error("markers: the camera the markers project from is named already");
    const rt::Type* singleton = tdb.FindType(camera.singleton);
    if (!singleton) throw std::runtime_error("[markers.camera] names " + camera.singleton + ", which the game does not have");
    const rt::Method instance = tdb.FindMethod(*singleton, "get_Instance", 0);
    if (!instance.fn || !instance.isStatic)
        throw std::runtime_error("[markers.camera] " + camera.singleton +
                                 " has no static get_Instance, and a singleton looked for in the scene cannot be shared by the threads that project");
    Gate chain(std::vector<profile::GateCheck>{camera}, scene, "[markers.camera]");
    const rt::Type* answer = chain.Answers();
    if (!answer) throw std::runtime_error("[markers.camera] the type database does not give the type its getter chain answers");
    const rt::Field field = tdb.FindField(*answer, matrix);
    if (field.offset < 0) throw std::runtime_error("[markers.camera] " + tdb.FullName(*answer) + " has no field " + matrix);
    if (field.typeName != "via.mat4")
        throw std::runtime_error("[markers.camera] " + tdb.FullName(*answer) + "." + matrix + " is a " + field.typeName + ", not a via.mat4");
    g_source.chain.emplace(std::move(chain));
    g_sourceType = answer;
    g_source.matrix = field.offset;
    g_source.path = tdb.FullName(*answer) + "." + matrix;
    log::Line("markers: placed from the camera in %s, with the drawn view kept where it is from that camera", g_source.path.c_str());
}

void Set(const Mat4& clean, const Mat4& drawn, const Mat4* camera) {
    Mat4 source;
    const bool sourced = g_source.chain.has_value();
    if (sourced && !ReadSource(rt::Tdb::Get().ThreadContext(), source)) {
        if (!g_saidUnsourced.load(std::memory_order_relaxed) && !g_saidUnsourced.exchange(true))
            log::Line("markers: %s could not be read when the pose was set, so on each frame it does not read the markers are left where "
                      "the game puts them (said the first time)",
                      g_source.path.c_str());
        Clear();
        return;
    }
    const Mat4& from = sourced ? source : clean;
    const Mat4 repin = Repin(from, drawn);
    AcquireSRWLockExclusive(&g_lock);
    g_pose.on = true;
    g_pose.repin = repin;
    g_pose.clean = from;
    g_pose.drawn = drawn;
    g_pose.camera = reinterpret_cast<std::uintptr_t>(camera);
    g_pose.sourced = sourced;
    ReleaseSRWLockExclusive(&g_lock);
}

void Clear() {
    AcquireSRWLockExclusive(&g_lock);
    g_pose.on = false;
    ReleaseSRWLockExclusive(&g_lock);
}

#ifdef UHT_DEV_INPUT
void Report() {
    if (views::g_original)
        log::Line("markers: the view matrix getter was called %llu times, %llu by the HUD's methods, %llu handed the drawn view",
                  static_cast<unsigned long long>(views::g_calls.load()), static_cast<unsigned long long>(views::g_ours.load()),
                  static_cast<unsigned long long>(views::g_handed.load()));
    if (g_used == 0) log::Line("markers: no method is hooked");
    for (int i = 0; i < g_used; ++i) {
        Slot& s = g_slots[i];
        std::string callers;
        for (const auto& c : s.callers)
            if (const std::uintptr_t at = c.load()) callers += "\n    " + dev::CodeName(at);
        log::Line("markers: %s called %llu times, %llu moved (%llu from a camera that moved on since the pose), context checked %d; callers:%s",
                  s.name.c_str(), static_cast<unsigned long long>(s.calls.load()), static_cast<unsigned long long>(s.moved.load()),
                  static_cast<unsigned long long>(s.movedOn.load()), s.checked.load() ? 1 : 0, callers.c_str());
    }
}

void Enable(bool on) {
    g_enabled = on;
    log::Line("markers: moving points %s", on ? "on" : "off");
}
#endif

}  // namespace uht::re::pinned
