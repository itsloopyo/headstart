// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <bit>
#include <cstring>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "code_match.h"
#include "discover_steps.h"

namespace uht::nd::found {
namespace {

bool IsJmp(const Insn& i) { return (i.opcode == 0xEB || i.opcode == 0xE9) && i.relative; }
// mov r64, r64 in either encoding.
bool IsMovRegReg(const Insn& i, int dst, int src) {
    if (!i.rex_w || !i.has_modrm || i.mod != 3) return false;
    return (i.opcode == 0x8B && i.reg == dst && i.rm == src) || (i.opcode == 0x89 && i.rm == dst && i.reg == src);
}

constexpr char kPrepareJob[] = "void __cdecl PrepareRenderFrameJob(class FrameParams *)";

struct CopySite {
    std::uint32_t call, target;
    std::int64_t field;
};

// In the job, each call whose result is stored, a few instructions on, into a
// field of the frame's parameters: `call; mov rcx, rax; ...; mov [r + field], rcx`.
std::vector<CopySite> CopySites(const std::vector<Insn>& code) {
    std::vector<CopySite> out;
    for (std::size_t k = 0; k + 2 < code.size(); ++k) {
        if (!IsCall(code[k]) || !IsMovRegReg(code[k + 1], kRcx, kRax)) continue;
        for (std::size_t j = k + 2; j < code.size() && j <= k + 6; ++j) {
            if (IsCall(code[j])) break;
            if (IsStoreQword(code[j], kRcx) && code[j].disp >= kFrameFieldAtLeast) {
                out.push_back({code[k].rva, code[k].target, code[j].disp});
                break;
            }
        }
    }
    return out;
}

// The matrix update's opening, from the load of the frame's camera on: the camera pointer is loaded and tested for
// null, its position (or a global default when it is null) is copied to the object's origin, and then the position and
// the three axis rows are read from the object.
bool ReadOpening(const Image& image, std::uint32_t at, Found& f, int& camera) {
    const auto load = image.Decode(at);
    if (!load || load->opcode != 0x8B || !load->rex_w || !load->HasMemory() || load->index != Insn::kNone || load->base == Insn::kRip ||
        load->base == Insn::kNone || load->disp != f.frameCamera)
        return false;
    const int cam = load->reg;
    const std::vector<Insn> next = image.DecodeRange(at + load->len, at + load->len + 160);
    if (next.size() < 12) return false;
    if (!IsTestSelf(next[0], cam) || !IsJe(next[1]) || !IsVecLoad(next[2], 0) || !next[2].IsMem(cam) || !IsJmp(next[3])) return false;
    // With no frame camera the update falls to the global position, and both ways meet at the store.
    if (next[1].target != next[4].rva || next[3].target != next[5].rva) return false;
    const auto position = static_cast<std::uint32_t>(next[2].disp);
    if (!IsVecLoad(next[4], 0) || !next[4].IsRipRelative() || !IsVecStore(next[5], 0) || next[5].base == Insn::kRip ||
        next[5].index != Insn::kNone)
        return false;
    // The fallback is the global camera's own position.
    const std::uint32_t global = next[4].RipTarget();
    const int obj = next[5].base;
    const auto origin = static_cast<std::uint32_t>(next[5].disp);
    std::set<std::uint32_t> rows;
    for (std::size_t k = 6; k < next.size() && k < 14; ++k)
        if (next[k].vex && next[k].map == 1 && next[k].opcode2 == 0x10 && next[k].IsMem(obj)) rows.insert(static_cast<std::uint32_t>(next[k].disp));
    if (!rows.count(position) || !rows.count(position - 0x10) || !rows.count(position - 0x20) || !rows.count(position - 0x30)) return false;
    f.globalPosition = global;
    f.layout.origin = origin;
    f.layout.position = position;
    f.layout.dir = position - 0x10;
    f.layout.up = position - 0x20;
    f.layout.left = position - 0x30;
    camera = obj;
    return true;
}

// The instruction before `k` that last names `reg`, if it only sets it: `lea reg, [base + disp]` or `mov reg, r64`.
std::optional<std::size_t> LastSet(const std::vector<Insn>& code, std::size_t k, int reg) {
    while (k-- > 0) {
        const Insn& i = code[k];
        if (!i.has_modrm) continue;
        const bool names = i.reg == reg || (i.mod == 3 && i.rm == reg) || (i.mod != 3 && (i.base == reg || i.index == reg));
        if (!names) continue;
        if (IsLea(i, reg) && i.index == Insn::kNone) return k;
        if (i.rex_w && i.mod == 3 && ((i.opcode == 0x8B && i.reg == reg) || (i.opcode == 0x89 && i.rm == reg))) return k;
        return std::nullopt;
    }
    return std::nullopt;
}

// The projection is built into the camera by the update's first call, handed [camera + projection] in rdx,
// straight from a lea or through the register a lea set.
std::optional<std::uint32_t> Projection(const std::vector<Insn>& code, int camera, std::uint32_t origin) {
    std::size_t call = 0;
    while (call < code.size() && !IsCall(code[call])) ++call;
    if (call == code.size()) return std::nullopt;
    auto set = LastSet(code, call, kRdx);
    if (set && code[*set].opcode == 0x89) set = LastSet(code, *set, code[*set].reg);
    else if (set && code[*set].opcode == 0x8B) set = LastSet(code, *set, code[*set].rm);
    if (!set || code[*set].opcode != 0x8D || !code[*set].IsMem(camera)) return std::nullopt;
    const std::int64_t q = code[*set].disp;
    if (q <= 0 || q >= origin || q % 16 != 0) return std::nullopt;
    return static_cast<std::uint32_t>(q);
}

// The copy is straight-line moves ending in a ret; every field it touches, through the source or the destination,
// ends by the farthest displacement it names plus that operand's width. A VEX operand is 32 bytes with VEX.L set and
// 16 without; anything else this reads is at most 16. EVEX (62) does not decode here and stops the walk.
std::uint32_t CameraBytes(const Image& image, std::uint32_t copy) {
    std::int64_t end = -1;
    for (std::uint32_t at = copy;;) {
        const auto i = image.Decode(at);
        if (!i) throw std::runtime_error("the render camera's copy at " + Hex(copy) + " does not decode up to its ret");
        if (i->opcode == 0xC3 && !i->vex && i->map == 0) break;
        if (i->relative || at - copy > 0x2000) throw std::runtime_error("the render camera's copy at " + Hex(copy) + " is not straight-line moves");
        if (i->HasMemory() && i->base != Insn::kRip) {
            const std::uint8_t* b = image.Base() + at;
            std::size_t p = 0;
            while (p < i->len && (b[p] == 0x66 || b[p] == 0xF2 || b[p] == 0xF3 || (b[p] & 0xF0) == 0x40)) ++p;
            const bool wide = i->vex && ((b[p] == 0xC5 && (b[p + 1] & 4)) || (b[p] == 0xC4 && (b[p + 2] & 4)));
            end = std::max<std::int64_t>(end, i->disp + (wide ? 32 : 16));
        }
        at += i->len;
    }
    if (end < 0) throw std::runtime_error("the render camera's copy at " + Hex(copy) + " touches no fields");
    return static_cast<std::uint32_t>(end);
}

constexpr char kSwaySwitch[] = "Disable Reticle Sway";

bool IsScalarRip(const Insn& i, std::uint8_t op) { return i.vex && i.map == 1 && i.rep == 0xF3 && i.opcode2 == op && i.IsRipRelative(); }

float FloatAt(const Image& image, std::uint32_t rva) {
    if (!image.Has(rva, 4)) throw std::runtime_error("a constant at " + Hex(rva) + " is outside the image");
    float v;
    std::memcpy(&v, image.Base() + rva, 4);
    return v;
}

// A reader of the sway switch that is a whole function on its own: it starts where the switch is read, after
// padding or a ret, and runs straight to a ret with two additions of a constant (the middle of the screen,
// across then down) and two multiplications by one constant (the canvas's scale), with no call and no division.
bool ReadCanvas(const Image& image, std::uint32_t entry, Reticle& out) {
    if (entry == 0 || (image.Base()[entry - 1] != 0xCC && image.Base()[entry - 1] != 0xC3)) return false;
    std::vector<float> adds, muls;
    for (std::uint32_t at = entry; at - entry < 0x200;) {
        const auto i = image.Decode(at);
        if (!i || IsCall(*i)) return false;
        if (i->opcode == 0xC3 && !i->vex && i->map == 0) {
            if (adds.size() != 2 || muls.size() != 2 || muls[0] != muls[1] || muls[0] <= 0 || adds[0] <= 0 || adds[1] <= 0) return false;
            out.canvas = entry;
            out.centreX = adds[0];
            out.centreY = adds[1];
            out.scale = muls[0];
            return true;
        }
        if (i->vex && i->map == 1 && (i->opcode2 == 0x5E || i->opcode2 == 0x2A)) return false;
        if (IsScalarRip(*i, 0x58)) adds.push_back(FloatAt(image, i->RipTarget()));
        else if (IsScalarRip(*i, 0x59)) muls.push_back(FloatAt(image, i->RipTarget()));
        at += i->len;
    }
    return false;
}

// The other whole-function reader of the sway switch that adds the same middle of the screen, across then down, and
// divides where the canvas's multiplies: the reticle's place taken onto the screen, in pixels.
bool ReadScreenPlace(const Image& image, std::uint32_t entry, const Reticle& canvas) {
    if (entry == 0 || entry == canvas.canvas || (image.Base()[entry - 1] != 0xCC && image.Base()[entry - 1] != 0xC3)) return false;
    std::vector<float> adds;
    bool divides = false;
    for (std::uint32_t at = entry; at - entry < 0x200;) {
        const auto i = image.Decode(at);
        if (!i || IsCall(*i)) return false;
        if (i->opcode == 0xC3 && !i->vex && i->map == 0)
            return divides && adds.size() == 2 && adds[0] == canvas.centreX && adds[1] == canvas.centreY;
        if (i->vex && i->map == 1 && i->rep == 0xF3 && i->opcode2 == 0x5E) divides = true;
        if (IsScalarRip(*i, 0x58)) adds.push_back(FloatAt(image, i->RipTarget()));
        at += i->len;
    }
    return false;
}

// sub rsp, imm32 among a function's first instructions: the stack it reserves, 0 for none.
std::uint32_t StackReserved(const Image& image, std::uint32_t function) {
    std::uint32_t at = function;
    for (int n = 0; n < 8; ++n) {
        const auto i = image.Decode(at);
        if (!i) return 0;
        if (i->opcode == 0x81 && i->rex_w && i->has_modrm && i->mod == 3 && i->rm == kRsp && i->reg == 5 && i->has_imm && i->imm > 0)
            return static_cast<std::uint32_t>(i->imm);
        at += i->len;
    }
    return 0;
}

// Where the shot's ray keeps its origin and its direction in what it fills. It unprojects through its copy of the camera with
// (camera, origin out, direction out, x, y): lea rdx, [rsp + origin]; lea r8, [rsp + direction]; ...; call. It then
// gathers each three floats with broadcasts and unpacks and stores them through the out pointer it kept from rdx at
// its start; the store built from the origin's floats alone is the origin's field, the one from the direction's alone
// the direction's.
std::optional<std::pair<std::uint32_t, std::uint32_t>> ShotFields(const Image& image, std::uint32_t function) {
    const auto part = image.PartOf(function);
    if (!part) return std::nullopt;
    const std::vector<Insn> code = image.DecodeRange(part->first, part->second);
    int out = -1;
    for (std::size_t k = 0; k < code.size() && k < 12 && out < 0; ++k) {
        const Insn& i = code[k];
        if (i.opcode == 0x8B && i.rex_w && i.mod == 3 && i.rm == kRdx && IsNonVolatile(i.reg)) out = i.reg;
        if (i.opcode == 0x89 && i.rex_w && i.mod == 3 && i.reg == kRdx && IsNonVolatile(i.rm)) out = i.rm;
    }
    if (out < 0) return std::nullopt;
    std::optional<std::pair<std::uint32_t, std::uint32_t>> found;
    for (std::size_t k = 0; k < code.size(); ++k) {
        if (!IsCall(code[k])) continue;
        std::int64_t origin = -1, direction = -1;
        for (std::size_t j = k > 6 ? k - 6 : 0; j < k; ++j) {
            if (IsLea(code[j], kRdx) && code[j].IsMem(kRsp)) origin = code[j].disp;
            if (IsLea(code[j], kR8) && code[j].IsMem(kRsp)) direction = code[j].disp;
        }
        if (origin < 0 || direction < 0) continue;
        // Which of the two each xmm register's floats came from: bit 1 the origin's, bit 2 the direction's, both for
        // anything this does not follow.
        int from[16] = {};
        std::vector<std::pair<std::int64_t, int>> stores;
        for (std::size_t j = k + 1; j < code.size() && !IsCall(code[j]); ++j) {
            const Insn& i = code[j];
            if (!i.vex || !i.has_modrm) continue;
            if (i.map == 2 && i.opcode2 == 0x18 && i.IsMem(kRsp)) {
                from[i.reg] = (i.disp >= origin && i.disp < origin + 12 ? 1 : 0) | (i.disp >= direction && i.disp < direction + 12 ? 2 : 0);
            } else if (IsVecStore(i, i.reg) && i.IsMem(out)) {
                stores.push_back({i.disp, from[i.reg]});
            } else if (i.HasMemory()) {
                if (!IsVecStore(i, i.reg)) from[i.reg] = 3;
            } else if (i.map == 1 && (i.opcode2 == 0x14 || i.opcode2 == 0x15 || i.opcode2 == 0xC6)) {
                from[i.reg] = from[i.vvvv & 15] | from[i.rm & 15];
            } else if ((i.map == 1 && i.opcode2 == 0x28) || (i.map == 3 && i.opcode2 == 0x04)) {
                from[i.reg] = from[i.rm & 15];
            } else {
                from[i.reg & 15] = 3;
            }
        }
        std::vector<std::int64_t> origins, directions;
        for (const auto& [disp, bits] : stores) {
            if (bits == 1) origins.push_back(disp);
            if (bits == 2) directions.push_back(disp);
        }
        if (origins.size() != 1 || directions.size() != 1 || origins[0] < 0 || directions[0] < 0) continue;
        if (found) return std::nullopt;
        found = std::pair{static_cast<std::uint32_t>(origins[0]), static_cast<std::uint32_t>(directions[0])};
    }
    return found;
}
}  // namespace

void FindCopy(const Image& image, Found& f) {
    const auto strings = image.FindData(kPrepareJob, sizeof(kPrepareJob));
    if (strings.empty()) throw std::runtime_error(std::string("the string \"") + kPrepareJob + "\" is not in the exe");
    std::set<std::pair<std::uint32_t, std::uint32_t>> jobs;
    for (const std::uint32_t s : strings)
        for (const std::uint32_t r : image.RipRefs(s))
            if (const auto part = image.PartOf(r)) jobs.insert(*part);
    std::vector<Found> matches;
    for (const auto& [begin, end] : jobs) {
        const std::vector<CopySite> sites = CopySites(image.DecodeRange(begin, end));
        // Screen 1's copy goes through the same function into the next field.
        for (const CopySite& first : sites) {
            if (std::none_of(sites.begin(), sites.end(),
                             [&](const CopySite& s) { return s.target == first.target && s.field == first.field + 8; }))
                continue;
            const auto job = image.FunctionOf(begin);
            if (!job) continue;
            Found m;
            m.prepareJob = *job;
            m.copyCall = first.call;
            m.copy = first.target;
            m.frameCamera = static_cast<std::uint32_t>(first.field);
            matches.push_back(m);
        }
    }
    if (matches.size() != 1)
        throw std::runtime_error(std::to_string(matches.size()) + " copies into the frame for screens 0 and 1 in the " +
                                 std::to_string(jobs.size()) + " pieces of code naming PrepareRenderFrameJob; one was expected");
    f.prepareJob = matches[0].prepareJob;
    f.copyCall = matches[0].copyCall;
    f.copy = matches[0].copy;
    f.frameCamera = matches[0].frameCamera;
    // The copy reads its source through rdx and writes its destination through rcx, from the first byte.
    const auto a = image.Decode(f.copy);
    const auto b = a ? image.Decode(f.copy + a->len) : std::nullopt;
    if (!a || !b || !IsVecLoad(*a, a->reg) || !a->IsMem(kRdx) || a->disp != 0 || !IsVecStore(*b, a->reg) || !b->IsMem(kRcx) || b->disp != 0)
        throw std::runtime_error("the call at " + Hex(f.copyCall) + " that fills the frame's render camera does not start by copying [rdx] to [rcx]");
}

void FindUpdate(const Image& image, Found& f) {
    std::set<std::uint32_t> functions;
    for (const std::uint32_t hit : image.FindDword(f.frameCamera)) {
        for (std::uint32_t back = 3; back <= 4 && back <= hit; ++back) {
            Found trial = f;
            const std::uint32_t at = hit - back;
            int camera = 0;
            if (!ReadOpening(image, at, trial, camera)) continue;
            const auto fn = image.FunctionOf(at);
            const auto part = image.PartOf(at);
            if (!fn || !part) continue;
            // The update takes the origin as its second argument, and falls back on the frame's camera only without one.
            bool takesOrigin = false;
            for (const Insn& i : image.DecodeRange(part->first, at))
                if (IsTestSelf(i, kRdx)) takesOrigin = true;
            if (!takesOrigin) continue;
            const auto projection = Projection(image.DecodeRange(at, part->second), camera, trial.layout.origin);
            if (!projection) continue;
            trial.updateMatrices = *fn;
            trial.layout.projection = *projection;
            if (!functions.insert(*fn).second) {
                const Layout& a = f.layout;
                const Layout& b = trial.layout;
                if (f.updateMatrices == *fn && (f.globalPosition != trial.globalPosition || a.origin != b.origin || a.position != b.position ||
                                                a.projection != b.projection))
                    throw std::runtime_error("the render camera's matrix update (+" + Hex(*fn) + ") reads the frame's camera twice, with two layouts");
                continue;
            }
            f = trial;
        }
    }
    if (functions.size() != 1)
        throw std::runtime_error(std::to_string(functions.size()) + " functions read the frame's render camera (+" + Hex(f.frameCamera) +
                                 ") the way the render camera's matrix update does; one was expected");
}

// The job reads last frame's render camera through a getter and copies its rows, a vector at a time, into a field
// of the frame's parameters it loads from the frame's slot, with the field well into the frame's parameters, and goes on to copy the camera's position and direction.
// Every call to that getter in the job's code is where the job reads last frame's camera.
void FindPreviousCamera(const Image& image, Found& f) {
    f.cameraBytes = CameraBytes(image, f.copy);
    const auto part = image.PartOf(f.copyCall);
    if (!part) throw std::runtime_error("the call to the render camera's copy at " + Hex(f.copyCall) + " is in no function the exe lists");
    const std::vector<Insn> code = image.DecodeRange(part->first, part->second);
    std::set<std::uint32_t> getters;
    for (std::size_t k = 0; k + 4 < code.size(); ++k) {
        const Insn& call = code[k];
        if (!IsCall(call) || !code[k + 1].rex_w || code[k + 1].opcode != 0x8B || code[k + 1].mod != 3 || code[k + 1].rm != kRax) continue;
        const int kept = code[k + 1].reg;
        const Insn& slot = code[k + 2];
        if (slot.opcode != 0x8B || !slot.rex_w || !slot.HasMemory() || slot.base == Insn::kRip || slot.reg == kRax || slot.reg == kept) continue;
        const Insn& load = code[k + 3];
        const Insn& store = code[k + 4];
        if (!IsVecLoad(load, load.reg) || !load.IsMem(kRax) || !IsVecStore(store, load.reg) || !store.IsMem(slot.reg) ||
            store.disp < kFrameFieldAtLeast)
            continue;
        bool position = false, dir = false;
        for (std::size_t j = k + 5; j < code.size() && j < k + 80 && !IsCall(code[j]); ++j) {
            if (IsVecLoad(code[j], code[j].reg) && code[j].IsMem(kept)) {
                position |= code[j].disp == f.layout.position;
                dir |= code[j].disp == f.layout.dir;
            }
        }
        if (position && dir) getters.insert(call.target);
    }
    if (getters.size() != 1)
        throw std::runtime_error(std::to_string(getters.size()) + " getters of a render camera the job copies, position and direction among it, "
                                 "into the frame's parameters; one, last frame's camera, was expected");
    f.previousCamera = *getters.begin();
    for (const Insn& i : code)
        if (IsCall(i) && i.target == f.previousCamera) f.previousCameraReturns.push_back(i.rva + i.len);
}

void FindReticle(const Image& image, Found& f) {
    const auto strings = image.FindData(kSwaySwitch, sizeof(kSwaySwitch));
    if (strings.size() != 1)
        throw std::runtime_error(std::to_string(strings.size()) + " strings \"" + std::string(kSwaySwitch) + "\"; one was expected");
    // The debug menu binds the switch beside its name: lea r8, [switch]; lea rdx, [name]. RipRefs may give the
    // name's lea read from past its REX prefix, a byte after where it starts.
    std::set<std::uint32_t> switches;
    for (const std::uint32_t r : image.RipRefs(strings[0])) {
        for (const std::uint32_t start : {r, r - 1}) {
            if (start < 7) continue;
            const auto i = image.Decode(start - 7);
            if (i && IsLea(*i, kR8) && i->IsRipRelative() && i->len == 7) switches.insert(i->RipTarget());
        }
    }
    if (switches.size() != 1)
        throw std::runtime_error(std::to_string(switches.size()) + " switches bound beside \"" + std::string(kSwaySwitch) + "\"; one was expected");
    std::vector<Reticle> canvases;
    for (const std::uint32_t reader : image.RipRefs(*switches.begin())) {
        Reticle r;
        if (ReadCanvas(image, reader, r)) canvases.push_back(r);
    }
    if (canvases.size() != 1)
        throw std::runtime_error(std::to_string(canvases.size()) + " readers of the reticle sway switch that scale the reticle's place onto a "
                                 "canvas; one was expected");
    f.reticle = canvases[0];
    f.reticle.swaySwitch = *switches.begin();
    for (const std::uint32_t call : image.CallsTo(f.reticle.canvas)) {
        const auto function = image.FunctionOf(call);
        if (function && image.PointedAt(*function)) f.reticle.hudReturns.push_back(call + 5);
    }
    if (f.reticle.hudReturns.empty())
        throw std::runtime_error("no function in a table of virtual functions calls " + Hex(f.reticle.canvas) + ", where the HUD draws the reticle");
}

// The ray through the reticle (Reticle::shotRay): of the callers of the sway switch's reader that takes the place
// onto the screen, the one function that reserves room on its stack for a copy of the render camera and stores the
// origin and direction its unprojection gives.
void FindShotRay(const Image& image, Found& f) {
    std::set<std::uint32_t> places;
    for (const std::uint32_t reader : image.RipRefs(f.reticle.swaySwitch))
        if (ReadScreenPlace(image, reader, f.reticle)) places.insert(reader);
    if (places.size() != 1)
        throw std::runtime_error(std::to_string(places.size()) + " readers of the reticle sway switch that take the reticle's place onto the "
                                 "screen; one was expected");
    std::map<std::uint32_t, std::pair<std::uint32_t, std::uint32_t>> rays;
    for (const std::uint32_t call : image.CallsTo(*places.begin())) {
        const auto function = image.FunctionOf(call);
        if (!function || StackReserved(image, *function) < f.cameraBytes) continue;
        if (const auto fields = ShotFields(image, *function)) rays[*function] = *fields;
    }
    if (rays.size() != 1)
        throw std::runtime_error(std::to_string(rays.size()) + " callers of the reticle's place on the screen (" + Hex(*places.begin()) +
                                 ") that copy the render camera onto their stack and store a ray's origin; one was expected");
    f.reticle.shotRay = rays.begin()->first;
    f.reticle.shotOrigin = rays.begin()->second.first;
    f.reticle.shotDirection = rays.begin()->second.second;
}

// Reticle::place and the layer flag. After each HUD reticle's place returns, the first call whose rcx was loaded,
// since the call before it, from a register other than rip or rsp plus a displacement: the widget's layout handed
// its place. In 1.6.10721.0105 the conversions onto the layout's units come first, their rcx loaded
// from rip. Every reticle has to call one function with one displacement. The layer flag is the byte and bit the
// first callees of Gui2::Widget::GetClipPrimitives test on rax, the widget its parent search returned.
void FindReticleLayer(const Image& image, Found& f) {
    constexpr std::uint32_t kPlaceWithin = 0x100;
    std::set<std::uint32_t> places;
    std::set<std::int64_t> layouts;
    std::vector<std::uint32_t> returns;
    for (const std::uint32_t back : f.reticle.hudReturns) {
        const auto code = image.DecodeRange(back, back + kPlaceWithin);
        bool found = false;
        for (std::size_t k = 0; k < code.size() && !found; ++k) {
            if (!IsCall(code[k])) continue;
            for (std::size_t j = 1; j <= k && !IsCall(code[k - j]); ++j) {
                const Insn& load = code[k - j];
                if (IsLea(load, kRcx) && load.base != Insn::kRip && load.base != kRsp && load.index == Insn::kNone && load.disp > 0) {
                    places.insert(code[k].target);
                    layouts.insert(load.disp);
                    returns.push_back(code[k].rva + code[k].len);
                    found = true;
                }
                // Any other general-purpose instruction naming rcx may be what set it; in SSE and VEX forms the field names an xmm.
                const bool general = !load.vex && (load.map == 0 || (load.map == 1 && ((load.opcode2 & 0xF0) == 0x40 || (load.opcode2 & 0xF6) == 0xB6)));
                if (general && load.has_modrm && (load.reg == kRcx || (load.mod == 3 && load.rm == kRcx))) break;
            }
        }
        if (!found)
            throw std::runtime_error("no call within " + Hex(kPlaceWithin) + " bytes after the reticle's place returns to " + Hex(back) +
                                     " is handed a widget's field");
    }
    if (places.size() != 1 || layouts.size() != 1)
        throw std::runtime_error("the HUD's reticles hand their place to " + std::to_string(places.size()) + " functions at " +
                                 std::to_string(layouts.size()) + " fields of their widget; one of each was expected");

    constexpr char kClipPrimitives[] = "Gui2::Widget::GetClipPrimitives";
    constexpr std::uint32_t kClipWithin = 0x400, kSearchWithin = 0x60;
    const auto strings = image.FindData(kClipPrimitives, sizeof(kClipPrimitives));
    if (strings.size() != 1)
        throw std::runtime_error(std::to_string(strings.size()) + " strings \"" + std::string(kClipPrimitives) + "\"; one was expected");
    std::set<std::uint32_t> clips;
    for (const std::uint32_t r : image.RipRefs(strings[0]))
        if (const auto function = image.FunctionOf(r)) clips.insert(*function);
    if (clips.size() != 1)
        throw std::runtime_error(std::to_string(clips.size()) + " functions name \"" + std::string(kClipPrimitives) + "\"; one was expected");
    std::set<std::pair<std::int64_t, std::int64_t>> flags;
    for (const Insn& call : image.DecodeRange(*clips.begin(), *clips.begin() + kClipWithin)) {
        if (!IsCall(call)) continue;
        bool searched = false;
        for (const Insn& i : image.DecodeRange(call.target, call.target + kSearchWithin)) {
            if (IsCall(i)) searched = true;
            // test byte ptr [rax + disp], imm8, after the search's call to the parent
            if (searched && i.opcode == 0xF6 && i.reg == 0 && i.IsMem(kRax) && i.has_imm && i.disp > 0) {
                flags.insert({i.disp, i.imm & 0xFF});
                break;
            }
            if (i.opcode == 0xC3) break;
        }
    }
    if (flags.size() != 1 || std::popcount(static_cast<std::uint8_t>(flags.begin()->second)) != 1)
        throw std::runtime_error(std::to_string(flags.size()) + " widget flags tested on a parent by the first callees of " +
                                 std::string(kClipPrimitives) + " (" + Hex(*clips.begin()) + "); one bit of one was expected");
    f.reticle.place = *places.begin();
    f.reticle.placeReturns = returns;
    f.reticle.layoutAt = static_cast<std::uint32_t>(*layouts.begin());
    f.reticle.layerFlag = static_cast<std::uint32_t>(flags.begin()->first);
    f.reticle.layerBit = static_cast<std::uint8_t>(flags.begin()->second);
}

}  // namespace uht::nd::found
