// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <algorithm>
#include <array>
#include <compare>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>

namespace uht::dark::found {
namespace {

using code::Insn;

constexpr std::uint32_t kOneF = 0x3F800000;  // 1.0f
// How many 4-byte slots past a name a record of the game's tables is read for
// the function it holds.
constexpr int kMaxRecordSlots = 16;
// The cell lookup must be the call the code makes after "no cell yet" (a cell
// of -1) far more often than any other: at least this many sites, and this
// many times the next.
constexpr int kMinCellSites = 10;
constexpr int kCellLead = 3;
// The player mode: at least this many "is the player dead" checks through one holder.
constexpr int kMinModeChecks = 8;

std::string Hex(std::uintptr_t v) {
    char b[16];
    std::snprintf(b, sizeof(b), "%08X", static_cast<unsigned>(v));
    return b;
}

[[noreturn]] void Fail(const std::string& what) { throw std::runtime_error(what); }

// The address an instruction reads or writes with no register in it: a
// [disp32] operand, or the moffs of A0-A3 (which the decoder gives as an immediate).
std::optional<std::uintptr_t> Abs(const Insn& in) {
    if (in.IsAbsolute()) return static_cast<std::uintptr_t>(static_cast<std::uint32_t>(in.disp));
    if (in.opcode >= 0xA0 && in.opcode <= 0xA3 && in.has_imm) return static_cast<std::uint32_t>(in.imm);
    return std::nullopt;
}

bool Names(const std::vector<Insn>& body, std::uintptr_t at) {
    return std::any_of(body.begin(), body.end(), [&](const Insn& in) {
        const auto a = Abs(in);
        return a && *a == at;
    });
}

// mov [abs], eax (89 /r or A3).
bool StoresEax(const Insn& in) { return (in.opcode == 0x89 && in.IsAbsolute() && in.reg == code::kEax) || in.opcode == 0xA3; }

// mov r32, [abs]: the register loaded, or -1.
int LoadedReg(const Insn& in) {
    if (in.opcode == 0x8B && in.IsAbsolute()) return in.reg;
    if (in.opcode == 0xA1) return code::kEax;
    return -1;
}

// The instructions from `start` to its first return, at most `limit` of them.
std::vector<Insn> ToReturn(std::uintptr_t start, std::size_t limit) {
    std::vector<Insn> out;
    for (std::uintptr_t at = start; out.size() < limit;) {
        const std::optional<Insn> in = code::Decode(at);
        if (!in) break;
        out.push_back(*in);
        if (code::Ret(*in)) break;
        at = code::Next(*in);
    }
    return out;
}

bool Text(const code::Code& c, std::uintptr_t a) { return c.image().text.Holds(a); }

bool InData(const code::Code& c, std::uintptr_t a) { return c.image().rdata.Holds(a) || c.image().data.Holds(a); }

// Whether `in` may change register `r`: any instruction that writes it, and a
// call, which may change EAX, ECX and EDX. A byte form's register 4..7 is
// ah..bh, which changes 0..3. An instruction it does not know counts as
// writing every register (the table follows native/exported/src/code.cpp).
bool MayWrite(const Insn& in, int r) {
    if (code::Call(in) || code::IndirectCall(in)) return r == code::kEax || r == code::kEcx || r == code::kEdx;
    if (code::Jump(in) || code::ConditionalJump(in) || code::IndirectJump(in) || code::Ret(in)) return false;
    const auto names = [&](int x, bool byteForm) { return x == r || (byteForm && x >= 4 && x - 4 == r); };
    const int ext = in.reg;
    if (in.map == 1) {
        const unsigned op = in.opcode2;
        const bool rm = in.has_modrm && in.mod == 3 && names(in.rm, op >= 0x90 && op <= 0x9F);
        const bool reg = in.has_modrm && names(in.reg, false);
        if (op >= 0x40 && op <= 0x4F) return reg;
        if (op >= 0x90 && op <= 0x9F) return rm;
        if (op >= 0xC8 && op <= 0xCF) return static_cast<int>(op & 7) == r;
        switch (op) {
            case 0x1F: case 0xA3:
                return false;
            case 0xAF: case 0xB6: case 0xB7: case 0xBC: case 0xBD: case 0xBE: case 0xBF: case 0x2C: case 0x2D:
            case 0x50: case 0xD7: case 0xC5:
                return in.has_modrm && in.reg == r;
            case 0xA4: case 0xA5: case 0xAB: case 0xAC: case 0xAD: case 0xB3: case 0xBB:
                return in.has_modrm && in.mod == 3 && in.rm == r;
            case 0xBA: return ext >= 5 && in.has_modrm && in.mod == 3 && in.rm == r;
            case 0xB0: case 0xB1: return rm || r == code::kEax;
            case 0xC0: case 0xC1: return rm || reg;
            case 0x7E: return in.has_modrm && in.mod == 3 && in.rm == r;
            case 0x31: return r == code::kEax || r == code::kEdx;
            case 0xA2: return r <= code::kEbx;
            default:
                // The SSE and MMX forms that write only vector registers.
                return !(op >= 0x10 && op <= 0x17) && !(op >= 0x28 && op <= 0x2B) && !(op >= 0x2E && op <= 0x2F) &&
                       !(op >= 0x51 && op <= 0x7F) && !(op >= 0xC2 && op <= 0xC6) && !(op >= 0xD0 && op <= 0xFF);
        }
    }
    const unsigned op = in.opcode;
    const bool byteForm = (op & 1) == 0 && (op <= 0x3F || op == 0x84 || op == 0x86 || op == 0x88 || op == 0x8A || op == 0xC0 ||
                                            op == 0xC6 || op == 0xD0 || op == 0xD2 || op == 0xF6 || op == 0xFE || op == 0x80);
    const bool rm = in.has_modrm && in.mod == 3 && names(in.rm, byteForm);
    const bool reg = in.has_modrm && names(in.reg, byteForm);
    if (op >= 0x50 && op <= 0x57) return false;
    if (op >= 0x40 && op <= 0x5F) return (op & 7) == static_cast<unsigned>(r);
    if (op >= 0xB0 && op <= 0xB7) return names(static_cast<int>(op & 7), true);
    if (op >= 0xB8 && op <= 0xBF) return static_cast<int>(op - 0xB8) == r;
    if (op >= 0x91 && op <= 0x97) return r == code::kEax || r == static_cast<int>(op - 0x90);
    if (op >= 0xD8 && op <= 0xDF) return op == 0xDF && in.mod == 3 && ext == 4 && r == code::kEax;  // fnstsw ax
    switch (op) {
        case 0x00: case 0x01: case 0x08: case 0x09: case 0x10: case 0x11: case 0x18: case 0x19:
        case 0x20: case 0x21: case 0x28: case 0x29: case 0x30: case 0x31: case 0x88: case 0x89:
        case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3: case 0xC6: case 0xC7: case 0x8F:
            return rm;
        case 0x02: case 0x03: case 0x0A: case 0x0B: case 0x12: case 0x13: case 0x1A: case 0x1B:
        case 0x22: case 0x23: case 0x2A: case 0x2B: case 0x32: case 0x33: case 0x69: case 0x6B:
        case 0x8A: case 0x8B: case 0x8D:
            return reg;
        case 0x86: case 0x87: return reg || rm;
        case 0x38: case 0x39: case 0x3A: case 0x3B: case 0x3C: case 0x3D: case 0x84: case 0x85: case 0xA8: case 0xA9:
        case 0x68: case 0x6A: case 0x90: case 0xA2: case 0xA3: case 0xF5: case 0xF8: case 0xF9: case 0xFC: case 0xFD:
            return false;
        case 0x04: case 0x05: case 0x0C: case 0x0D: case 0x14: case 0x15: case 0x1C: case 0x1D:
        case 0x24: case 0x25: case 0x2C: case 0x2D: case 0x34: case 0x35: case 0xA0: case 0xA1: case 0x98:
            return r == code::kEax;
        case 0x99: return r == code::kEdx;
        case 0x80: case 0x81: case 0x83: return ext != 7 && rm;
        case 0xF6: case 0xF7:
            if (ext <= 1) return false;
            if (ext <= 3) return rm;
            return r == code::kEax || r == code::kEdx;
        case 0xFE: case 0xFF:
            if (ext <= 1) return rm;
            return ext != 6;
        case 0xA4: case 0xA5: case 0xA6: case 0xA7: case 0xAA: case 0xAB: case 0xAC: case 0xAD: case 0xAE: case 0xAF:
            return r == code::kEsi || r == code::kEdi || r == code::kEcx || r == code::kEax;
        case 0xC8: case 0xC9: return r == code::kEbp || r == code::kEsp;
        default:
            return true;
    }
}

// A memory operand through one register and a displacement: [r + disp].
bool Through(const Insn& in) { return in.HasMemory() && in.base >= 0 && in.base != code::kEsp && in.index < 0; }

// The function a record in the image's data holds past its name: the one
// slot from `from` on that points into the code, before the first that points
// at the image's data, which ends the record. 0 when no slot or more than one
// does, or no slot points at the data.
std::uintptr_t FunctionPast(const code::Code& c, std::uintptr_t from) {
    std::uintptr_t function = 0;
    int functions = 0;
    for (int i = 0; i < kMaxRecordSlots; ++i) {
        const std::uintptr_t p = code::U32(from + 4 * static_cast<std::uintptr_t>(i));
        if (InData(c, p)) return functions == 1 ? function : 0;
        if (!Text(c, p)) continue;
        function = p;
        ++functions;
    }
    return 0;
}

std::uintptr_t OneString(const code::Code& c, const char* text) {
    const auto at = c.Strings(text);
    if (at.size() != 1) Fail(std::string("\"") + text + "\" is in the image " + std::to_string(at.size()) + " times, not once");
    return at[0];
}

// The camera's constructor: the one function that reads "user_camera_offset".
std::uintptr_t CameraConstructor(const code::Code& c) {
    const auto refs = c.Naming(static_cast<std::uint32_t>(OneString(c, "user_camera_offset")));
    if (refs.size() != 1) Fail("\"user_camera_offset\" is named by " + std::to_string(refs.size()) + " instructions, not one");
    const std::uintptr_t f = c.FunctionOf(refs[0]);
    if (!f) Fail("the code that reads \"user_camera_offset\" at " + Hex(refs[0]) + " is in no function a call reaches");
    return f;
}

// The camera's layout, from what its constructor writes into the camera it
// makes. The camera is the register the constructor stores a 1.0 through, the
// zoom (mov dword [R + zoom], 1.0, or fld1 then fstp dword [R + zoom]). Then:
//     the eye: three dwords copied from +0, +4 and +8 of one pointer to
//         [R + eye], +4 and +8;
//     the angles: a dword and a word copied from +0 and +4 of another pointer
//         to [R + angles] and +4;
//     the mode and the object: a compare of [R + mode] with k, a number or
//         a register the code zeroed (the attached mode), and when equal a
//         load of [R + object] pushed to a call, which turns the camera with
//         the object it rides;
//     and a store of the object at [R + object].
// The copies may go through a register lea'd off R. Each must be found once,
// and no two fields may overlap.
CameraLayout FindCameraLayout(const code::Code& c, std::uintptr_t constructor) {
    const auto body = c.Body(constructor, 200);
    const std::string where = " in the camera's constructor at " + Hex(constructor);
    std::map<std::pair<int, std::int32_t>, std::size_t> ones;  // (register, offset) of each 1.0 stored, and where first
    bool oneOnTop = false;  // the x87's top is a 1.0 from fld1 not used yet
    for (std::size_t i = 0; i < body.size(); ++i) {
        const Insn& in = body[i];
        if (in.opcode == 0xD9 && in.mod == 3 && in.reg == 5 && in.rm == 0) {
            oneOnTop = true;
            continue;
        }
        if (in.opcode >= 0xD8 && in.opcode <= 0xDF) {
            if (Through(in) && in.opcode == 0xD9 && in.reg == 3 && oneOnTop) ones.emplace(std::pair{in.base, static_cast<std::int32_t>(in.disp)}, i);
            oneOnTop = false;
            continue;
        }
        if (Through(in) && in.opcode == 0xC7 && !in.opsize16 && in.has_imm && static_cast<std::uint32_t>(in.imm) == kOneF)
            ones.emplace(std::pair{in.base, static_cast<std::int32_t>(in.disp)}, i);
    }
    if (ones.size() != 1) Fail(std::to_string(ones.size()) + " 1.0s are stored through a register" + where + ", not one zoom");
    const int camera = ones.begin()->first.first;
    CameraLayout layout;
    layout.zoom = ones.begin()->first.second;
    // The camera is the value the register holds at that store: the writes to
    // it before the store, counted, name it, and the next write ends it.
    int cameraGen = 0;
    for (std::size_t i = 0; i < ones.begin()->second; ++i)
        if (MayWrite(body[i], camera)) ++cameraGen;

    // A value read through a pointer: the register read through, which of
    // its values that was (each write to a register makes a new one), and where.
    struct Source {
        int reg = -1, gen = 0;
        std::int32_t at = 0;
        bool word = false;
    };
    struct Copy {
        std::int32_t to;
        Source from;
    };
    struct ModeCheck {
        std::int32_t mode, object, attached;
        auto operator<=>(const ModeCheck&) const = default;
    };
    std::vector<Copy> copies;
    std::vector<ModeCheck> checks;
    std::vector<std::int32_t> stores;
    std::map<int, std::int32_t> held;  // registers pointing into the camera, and where
    std::map<int, Source> loaded;                    // registers holding a value read through a pointer
    std::array<int, 8> gen{};
    std::array<bool, 8> zero{};
    for (std::size_t i = 0; i < body.size(); ++i) {
        const Insn& in = body[i];
        const bool cameraLive = gen[static_cast<std::size_t>(camera)] == cameraGen;
        if (cameraLive) held[camera] = 0;
        else held.erase(camera);
        if (Through(in) && held.count(in.base)) {
            const std::int32_t at = held[in.base] + static_cast<std::int32_t>(in.disp);
            if ((in.opcode == 0x89 || in.opcode == 0xC7) && !in.opsize16) stores.push_back(at);
            if (in.opcode == 0x89 && loaded.count(in.reg)) copies.push_back({at, loaded[in.reg]});
            const bool cmpImm = (in.opcode == 0x83 || in.opcode == 0x81) && in.reg == 7 && in.has_imm && !in.opsize16;
            const bool cmpZero = in.opcode == 0x39 && !in.opsize16 && zero[static_cast<std::size_t>(in.reg)];
            if (cameraLive && in.base == camera && (cmpImm || cmpZero) && i + 4 < body.size()) {
                const Insn& jne = body[i + 1];
                const Insn& read = body[i + 2];
                const Insn& push = body[i + 3];
                if ((jne.opcode == 0x75 || (jne.map == 1 && jne.opcode2 == 0x85)) && read.opcode == 0x8B && !read.opsize16 && Through(read) &&
                    read.base == camera && push.opcode == 0x50u + static_cast<unsigned>(read.reg) && code::Call(body[i + 4]))
                    checks.push_back({static_cast<std::int32_t>(in.disp), static_cast<std::int32_t>(read.disp),
                                      cmpImm ? static_cast<std::int32_t>(in.imm) : 0});
            }
        }
        std::optional<Source> load;
        const bool movzxWord = in.map == 1 && in.opcode2 == 0xB7;
        if ((in.opcode == 0x8B || movzxWord) && Through(in) && !held.count(in.base))
            load = Source{in.base, gen[static_cast<std::size_t>(in.base)], static_cast<std::int32_t>(in.disp), in.opsize16 || movzxWord};
        const bool zeroes =
            (in.opcode == 0x33 || in.opcode == 0x31 || in.opcode == 0x2B || in.opcode == 0x29) && in.mod == 3 && in.reg == in.rm;
        const bool lea = in.opcode == 0x8D && Through(in) && held.count(in.base) && in.reg != camera;
        const std::int32_t leaAt = lea ? held[in.base] + static_cast<std::int32_t>(in.disp) : 0;
        for (int r = 0; r < 8; ++r) {
            if (!MayWrite(in, r)) continue;
            ++gen[static_cast<std::size_t>(r)];
            loaded.erase(r);
            zero[static_cast<std::size_t>(r)] = false;
            held.erase(r);
        }
        if (load) loaded[in.reg] = *load;
        if (zeroes) zero[static_cast<std::size_t>(in.reg)] = true;
        if (lea) held[in.reg] = leaAt;
    }
    const auto copied = [&](const Source& from, std::int32_t at, bool word, std::int32_t to) {
        return std::any_of(copies.begin(), copies.end(), [&](const Copy& x) {
            return x.from.reg == from.reg && x.from.gen == from.gen && x.from.at == at && x.from.word == word && x.to == to;
        });
    };
    std::vector<std::int32_t> eyes, angles;
    for (const Copy& x : copies) {
        if (x.from.at != 0 || x.from.word) continue;
        if (copied(x.from, 4, false, x.to + 4) && copied(x.from, 8, false, x.to + 8)) eyes.push_back(x.to);
        if (copied(x.from, 4, true, x.to + 4)) angles.push_back(x.to);
    }
    std::sort(checks.begin(), checks.end());
    checks.erase(std::unique(checks.begin(), checks.end()), checks.end());
    if (eyes.size() != 1) Fail(std::to_string(eyes.size()) + " eyes are copied into the camera" + where + ", not one");
    if (angles.size() != 1) Fail(std::to_string(angles.size()) + " sets of angles are copied into the camera" + where + ", not one");
    if (checks.size() != 1)
        Fail(std::to_string(checks.size()) + " checks of the camera's mode before a read of its object are found" + where + ", not one");
    layout.eye = eyes[0];
    layout.angles = angles[0];
    layout.mode = checks[0].mode;
    layout.object = checks[0].object;
    layout.attached = checks[0].attached;
    if (std::find(stores.begin(), stores.end(), layout.object) == stores.end())
        Fail("the camera's object at +" + Hex(static_cast<std::uintptr_t>(layout.object)) + " is not stored" + where);
    struct Field {
        std::int32_t at, size;
        const char* what;
    };
    const Field fields[] = {{layout.mode, 4, "mode"}, {layout.zoom, 4, "zoom"}, {layout.eye, 12, "eye"}, {layout.angles, 6, "angles"},
                            {layout.object, 4, "object"}};
    for (const Field& a : fields) {
        if (a.at < 0) Fail(std::string("the camera's ") + a.what + where + " is before the camera");
        for (const Field& b : fields)
            if (&a < &b && a.at < b.at + b.size && b.at < a.at + a.size)
                Fail(std::string("the camera's ") + a.what + " and " + b.what + where + " overlap");
    }
    return layout;
}

// The global the constructor's one caller stores the new camera in.
std::uintptr_t PlayerCameraGlobal(const code::Code& c, std::uintptr_t constructor) {
    const auto calls = c.CallsTo(constructor);
    if (calls.size() != 1) Fail("the camera's constructor has " + std::to_string(calls.size()) + " callers, not the player camera's one");
    std::uintptr_t at = calls[0] + 5;
    for (int i = 0; i < 3; ++i) {
        const std::optional<Insn> in = code::Decode(at);
        if (!in) break;
        if (StoresEax(*in)) return *Abs(*in);
        at = code::Next(*in);
    }
    Fail("the player camera's constructor call at " + Hex(calls[0]) + " is not followed by a store of the camera");
}

// The function the render client's message handler calls that reads the
// player's camera, from the client's factory, which names the handler. 0 when
// the factory names no handler or the handler calls not one such function.
std::uintptr_t CameraReaderOf(const code::Code& c, std::uintptr_t factory, std::uintptr_t playerCamera) {
    std::uintptr_t handler = 0;
    for (const Insn& in : ToReturn(factory, 40)) {
        if (code::Call(in) || code::Jump(in) || code::ConditionalJump(in)) continue;
        // An immediate of 8 or 16 bits names nothing in the code however it is
        // widened: the code lies between 0x10000 and 0xFFFF8000.
        if (in.has_imm && Text(c, static_cast<std::uint32_t>(in.imm))) {
            handler = static_cast<std::uint32_t>(in.imm);
            break;
        }
    }
    if (!handler) return 0;
    std::vector<std::uintptr_t> readers;
    for (const Insn& in : c.Body(handler, 600)) {
        if (!code::Call(in) || !Text(c, in.target)) continue;
        if (std::find(readers.begin(), readers.end(), in.target) != readers.end()) continue;
        if (Names(c.Body(in.target, 80), playerCamera)) readers.push_back(in.target);
    }
    return readers.size() == 1 ? readers[0] : 0;
}

// The render client's per-frame world render. The loop client's descriptor
// holds its name ("Render Client") inline and, in the slots after it, its
// factory among numbers (its priority and the messages it takes, one of which
// looks like an address in the code in System Shock 2). The slot whose
// function names a message handler that calls one function reading the
// player's camera is the factory, and that function is the world render.
std::uintptr_t RenderFrame(const code::Code& c, std::uintptr_t playerCamera) {
    const char* const kName = "Render Client";
    const std::uintptr_t name = OneString(c, kName);
    const std::uintptr_t pastName = (name + std::strlen(kName) + 1 + 3) & ~std::uintptr_t{3};
    std::vector<std::uintptr_t> renders;
    for (int i = 0; i < kMaxRecordSlots; ++i) {
        const std::uintptr_t slot = code::U32(pastName + 4 * static_cast<std::uintptr_t>(i));
        if (!Text(c, slot) || !c.Starts(slot)) continue;
        const std::uintptr_t render = CameraReaderOf(c, slot, playerCamera);
        if (render && std::find(renders.begin(), renders.end(), render) == renders.end()) renders.push_back(render);
    }
    if (renders.size() != 1)
        Fail("the render client's descriptor at " + Hex(name) + " leads to " + std::to_string(renders.size()) +
             " functions its message handler calls that read the player's camera, not one");
    return renders[0];
}

// The float the render multiplies the zoom by: the last absolute float the
// x87 reads before the zoom is pushed as a double for the scene's draw.
std::uintptr_t ZoomScale(const code::Code& c, std::uintptr_t renderFrame) {
    std::uintptr_t last = 0;
    for (const Insn& in : c.Body(renderFrame, 400)) {
        const bool fstpQwordEsp = in.opcode == 0xDD && in.reg == 3 && in.HasMemory() && in.base == code::kEsp && in.index < 0 && in.disp == 0;
        if (fstpQwordEsp) return last;
        const bool fldOrFmul = (in.opcode == 0xD9 && in.reg == 0) || (in.opcode == 0xD8 && in.reg == 1);
        if (fldOrFmul && in.IsAbsolute()) last = *Abs(in);
    }
    return 0;
}

// "The location has no cell yet": cmp word ptr [r + d], -1, whose d this
// gives; cmp ax, 0FFFFh and cmp ax, -1, for which it gives -1. Nothing for
// anything else.
std::optional<std::int32_t> NoCellYet(const std::uint8_t* p) {
    if (p[0] != 0x66) return std::nullopt;
    if (p[1] == 0x83 && p[2] >= 0x78 && p[2] <= 0x7F && p[2] != 0x7C && p[4] == 0xFF) return static_cast<std::int8_t>(p[3]);
    if (p[1] == 0x3D && p[2] == 0xFF && p[3] == 0xFF) return -1;
    if (p[1] == 0x83 && p[2] == 0xF8 && p[3] == 0xFF) return -1;
    return std::nullopt;
}

// Where a function called with the location reads its point: three floats at
// +p, +4 and +8 through one value of a register that holds an argument (one
// it loads off the stack, or one it never writes before). Every such p.
std::vector<std::int32_t> PointsRead(const code::Code& c, std::uintptr_t function) {
    std::array<bool, 8> argument;
    argument.fill(true);
    argument[code::kEsp] = argument[code::kEbp] = false;
    std::array<int, 8> gen{};
    std::map<std::pair<int, int>, std::vector<std::int32_t>> reads;  // by register and its value
    for (const Insn& in : c.Body(function, 200)) {
        const bool floatRead = (in.opcode == 0xD8 || (in.opcode == 0xD9 && in.reg == 0)) && Through(in);
        if (floatRead && argument[static_cast<std::size_t>(in.base)])
            reads[{in.base, gen[static_cast<std::size_t>(in.base)]}].push_back(static_cast<std::int32_t>(in.disp));
        const bool loadsArgument = in.opcode == 0x8B && in.HasMemory() && in.base == code::kEsp && in.index < 0;
        for (int r = 0; r < 8; ++r)
            if (MayWrite(in, r)) {
                argument[static_cast<std::size_t>(r)] = loadsArgument && in.reg == r;
                ++gen[static_cast<std::size_t>(r)];
            }
    }
    std::vector<std::int32_t> out;
    for (const auto& [reg, at] : reads)
        for (const std::int32_t p : at)
            if (std::count(at.begin(), at.end(), p + 4) && std::count(at.begin(), at.end(), p + 8) &&
                std::find(out.begin(), out.end(), p) == out.end())
                out.push_back(p);
    return out;
}

// The location's layout, from the lookup's own code: the cell to try first is
// the one 16-bit field it reads through the location, the cell the other
// 16-bit field it writes there (with what it found, or -1), and the point the
// three floats the functions it calls read through the location they are
// handed. The location is EAX on entry, or what the lookup loads off its
// stack, and the registers it is moved into. Which registers hold it is
// carried along the code: a forward branch hands them to its target, where
// they must agree with every other way in, the code after a ret or jmp holds
// only what the branches to it hand it, and a backward branch's target holds
// none.
std::string ReadLocation(const code::Code& c, CellLookup& cell) {
    const auto body = c.Body(cell.function, 200);
    const std::string at = "the cell lookup at " + Hex(cell.function);
    std::vector<std::int32_t> reads, writes, points;
    using Holders = std::array<bool, 8>;
    Holders location{};
    location[code::kEax] = cell.inEax;
    std::vector<std::uintptr_t> backTargets;
    for (const Insn& in : body)
        if ((code::ConditionalJump(in) || code::Jump(in)) && in.target <= in.rva) backTargets.push_back(in.target);
    std::map<std::uintptr_t, std::vector<Holders>> ways;
    bool fallsIn = true;
    for (const Insn& in : body) {
        if (const auto it = ways.find(in.rva); it != ways.end()) {
            std::size_t w = 0;
            if (!fallsIn) location = it->second[w++];
            for (; w < it->second.size(); ++w)
                for (std::size_t r = 0; r < 8; ++r) location[r] = location[r] && it->second[w][r];
        } else if (!fallsIn) {
            location = {};
        }
        if (std::find(backTargets.begin(), backTargets.end(), in.rva) != backTargets.end()) location = {};
        if (Through(in) && location[static_cast<std::size_t>(in.base)]) {
            const auto disp = static_cast<std::int32_t>(in.disp);
            if (disp < 0 || disp + 4 > kLocationBytes)
                return at + " reads its location at +" + Hex(static_cast<std::uintptr_t>(disp)) + ", past the " +
                       std::to_string(kLocationBytes) + " bytes the backend hands it";
            const bool movxWord = in.map == 1 && (in.opcode2 == 0xB7 || in.opcode2 == 0xBF);
            const bool wordRead = (in.opcode == 0x8B && in.opsize16) || movxWord || ((in.opcode == 0x39 || in.opcode == 0x3B) && in.opsize16) ||
                                  ((in.opcode == 0x83 || in.opcode == 0x81) && in.reg == 7 && in.opsize16);
            const bool wordWrite = (in.opcode == 0x89 || in.opcode == 0xC7) && in.opsize16;
            if (wordRead && std::find(reads.begin(), reads.end(), disp) == reads.end()) reads.push_back(disp);
            if (wordWrite && std::find(writes.begin(), writes.end(), disp) == writes.end()) writes.push_back(disp);
        }
        const bool loadsArgument =
            !cell.inEax && in.opcode == 0x8B && !in.opsize16 && in.HasMemory() && in.base == code::kEsp && in.index < 0;
        const bool copies = (in.opcode == 0x8B || in.opcode == 0x89) && !in.opsize16 && in.has_modrm && in.mod == 3 &&
                            location[static_cast<std::size_t>(in.opcode == 0x8B ? in.rm : in.reg)];
        const int to = in.opcode == 0x89 ? in.rm : in.reg;
        for (int r = 0; r < 8; ++r)
            if (MayWrite(in, r)) location[static_cast<std::size_t>(r)] = false;
        if (loadsArgument || copies) location[static_cast<std::size_t>(to)] = true;
        if ((code::ConditionalJump(in) || code::Jump(in)) && in.target > in.rva) ways[in.target].push_back(location);
        fallsIn = !code::Jump(in) && !code::Ret(in) && !code::IndirectJump(in);
    }
    for (const Insn& in : body) {
        if (!code::Call(in) || !Text(c, in.target)) continue;
        for (const std::int32_t p : PointsRead(c, in.target))
            if (std::find(points.begin(), points.end(), p) == points.end()) points.push_back(p);
    }
    if (reads.size() != 1) return at + " reads " + std::to_string(reads.size()) + " 16-bit fields of the location, not one cell to try first";
    std::erase(writes, reads[0]);
    if (writes.size() != 1) return at + " writes " + std::to_string(writes.size()) + " 16-bit fields of the location besides the cell to try first, not one cell";
    if (points.size() != 1) return "the functions " + at + " calls read " + std::to_string(points.size()) + " points through the location, not one";
    cell.hint = reads[0];
    cell.cell = writes[0];
    cell.point = points[0];
    const bool outside = cell.point < 0 || cell.cell < 0 || cell.hint < 0 || cell.point + 12 > kLocationBytes ||
                         cell.cell + 2 > kLocationBytes || cell.hint + 2 > kLocationBytes;
    const bool overlap = (cell.cell < cell.point + 12 && cell.point < cell.cell + 2) || (cell.hint < cell.point + 12 && cell.point < cell.hint + 2) ||
                         std::abs(cell.cell - cell.hint) < 2;
    if (outside || overlap)
        return at + " reads a location with its point at +" + Hex(static_cast<std::uintptr_t>(cell.point)) + ", its cell at +" +
               Hex(static_cast<std::uintptr_t>(cell.cell)) + " and the cell to try first at +" + Hex(static_cast<std::uintptr_t>(cell.hint)) +
               (outside ? ", not all within the location the backend hands it" : ", which overlap");
    return {};
}

Part<CellLookup> FindCell(const code::Code& c) {
    Part<CellLookup> out;
    std::map<std::uintptr_t, int> sites;
    std::map<std::uintptr_t, std::vector<std::int32_t>> compared;  // the fields each lookup's callers compare with -1
    const auto& t = c.image().text;
    for (std::uintptr_t at = t.begin; at + 5 <= t.end; ++at) {
        const auto field = NoCellYet(static_cast<const std::uint8_t*>(code::Bytes(at)));
        if (!field || !c.Starts(at)) continue;
        std::uintptr_t next = at;
        for (int i = 0; i < 8; ++i) {
            const std::optional<Insn> in = code::Decode(next);
            if (!in) break;
            if (code::Call(*in) && Text(c, in->target)) {
                ++sites[in->target];
                if (*field >= 0) compared[in->target].push_back(*field);
                break;
            }
            next = code::Next(*in);
        }
    }
    std::vector<std::pair<int, std::uintptr_t>> ranked;
    for (const auto& [f, n] : sites) ranked.push_back({n, f});
    std::sort(ranked.rbegin(), ranked.rend());
    if (ranked.empty() || ranked[0].first < kMinCellSites) {
        out.why = "no function is called after a location's \"no cell yet\" check often enough to be the cell lookup";
        return out;
    }
    if (ranked.size() > 1 && ranked[0].first < kCellLead * ranked[1].first) {
        out.why = "two functions are called after a location's \"no cell yet\" check about as often (" + Hex(ranked[0].second) + ", " +
                  Hex(ranked[1].second) + ")";
        return out;
    }
    CellLookup cell;
    cell.function = ranked[0].second;
    // The location comes in EAX when the function copies EAX before writing it;
    // on the stack when it loads EAX first.
    for (const Insn& in : ToReturn(cell.function, 12)) {
        const bool readsEax =
            in.has_modrm && in.mod == 3 && ((in.opcode == 0x8B && in.rm == code::kEax) || (in.opcode == 0x89 && in.reg == code::kEax));
        const bool writesEax = (in.opcode == 0x8B && in.reg == code::kEax) || in.opcode == 0xA1 || in.opcode == 0xB8 ||
                               ((in.opcode == 0x33 || in.opcode == 0x31) && in.mod == 3 && in.reg == code::kEax && in.rm == code::kEax);
        if (readsEax) {
            cell.inEax = true;
            break;
        }
        if (writesEax) break;
    }
    if (std::string why = ReadLocation(c, cell); !why.empty()) {
        out.why = why;
        return out;
    }
    for (const std::int32_t field : compared[cell.function]) {
        if (field == cell.cell || field == cell.hint) continue;
        out.why = "a caller of the cell lookup at " + Hex(cell.function) + " checks the location's +" + Hex(static_cast<std::uintptr_t>(field)) +
                  " for no cell, which is neither the cell nor the cell to try first the lookup reads";
        return out;
    }
    out.value = cell;
    return out;
}

// A player-mode getter: mov ecx, [holder], then (through a jmp or not)
// mov eax, [ecx+offset]; ret.
std::optional<std::pair<std::uintptr_t, std::int32_t>> Getter(const code::Code& c, std::uintptr_t at) {
    const std::optional<Insn> load = code::Decode(at);
    if (!load || load->opcode != 0x8B || load->reg != code::kEcx || !load->IsAbsolute()) return std::nullopt;
    std::uintptr_t next = code::Next(*load);
    const std::optional<Insn> hop = code::Decode(next);
    if (!hop) return std::nullopt;
    if (code::Jump(*hop)) next = hop->target;
    if (!Text(c, next)) return std::nullopt;
    const std::optional<Insn> read = code::Decode(next);
    if (!read || read->opcode != 0x8B || read->reg != code::kEax || !read->HasMemory() || read->base != code::kEcx || read->index >= 0)
        return std::nullopt;
    const std::optional<Insn> ret = code::Decode(code::Next(*read));
    if (!ret || !code::Ret(*ret)) return std::nullopt;
    return std::pair{*Abs(*load), static_cast<std::int32_t>(read->disp)};
}

// The modes a setter singles out once it has stored a new one, by the field
// they are kept in: the setter stores its argument and then, before any write
// to the object's register, compares the field with one number, and calls a
// function on the object, handed in ECX or pushed, only when it is that
// number. The player's mode setter goes on to the death's handling this way.
std::vector<std::pair<std::int32_t, std::int32_t>> SingledOutModes(const code::Code& c) {
    std::vector<std::pair<std::int32_t, std::int32_t>> out;
    c.Sweep(8, [&](std::span<const Insn> w) {
        const Insn& cmp = w.back();
        if (!(cmp.opcode == 0x83 && cmp.reg == 7 && !cmp.opsize16 && Through(cmp) && cmp.has_imm)) return;
        bool stored = false;
        for (std::size_t i = w.size() - 1; i-- > 0;) {
            if (MayWrite(w[i], cmp.base)) return;
            const Insn& s = w[i];
            if (s.opcode == 0x89 && !s.opsize16 && Through(s) && s.base == cmp.base && s.disp == cmp.disp) {
                stored = true;
                break;
            }
        }
        if (!stored) return;
        const std::optional<Insn> jne = code::Decode(code::Next(cmp));
        if (!jne || !(jne->opcode == 0x75 || (jne->map == 1 && jne->opcode2 == 0x85))) return;
        const std::optional<Insn> hand = code::Decode(code::Next(*jne));
        if (!hand) return;
        const bool toEcx = hand->has_modrm && hand->mod == 3 &&
                           ((hand->opcode == 0x8B && hand->reg == code::kEcx && hand->rm == cmp.base) ||
                            (hand->opcode == 0x89 && hand->rm == code::kEcx && hand->reg == cmp.base));
        if (!(toEcx || hand->opcode == 0x50u + static_cast<unsigned>(cmp.base))) return;
        const std::optional<Insn> call = code::Decode(code::Next(*hand));
        if (!call || !code::Call(*call)) return;
        const std::pair<std::int32_t, std::int32_t> mode{static_cast<std::int32_t>(cmp.disp), static_cast<std::int32_t>(cmp.imm)};
        if (std::find(out.begin(), out.end(), mode) == out.end()) out.push_back(mode);
    });
    return out;
}

// The game checks the player's mode against the dead one either through a
// holder it loads (mov r, [holder]; cmp dword ptr [r+offset], dead) or through
// the getter (call getter; cmp eax, dead). Of the modes a setter singles out,
// the holder, field and number checked most is the player's mode and its dead.
Part<PlayerMode> FindMode(const code::Code& c) {
    Part<PlayerMode> out;
    const auto singled = SingledOutModes(c);
    const auto isSingled = [&](std::int32_t offset, std::uint32_t imm) {
        return std::find(singled.begin(), singled.end(), std::pair{offset, static_cast<std::int32_t>(imm)}) != singled.end();
    };
    std::map<std::tuple<std::uintptr_t, std::int32_t, std::int32_t>, int> checks;
    std::map<std::uintptr_t, std::optional<std::pair<std::uintptr_t, std::int32_t>>> getters;
    c.Sweep(4, [&](std::span<const Insn> w) {
        const Insn& cmp = w.back();
        if (!(cmp.opcode == 0x83 && cmp.reg == 7 && cmp.has_imm && !cmp.opsize16)) return;
        const auto dead = static_cast<std::int32_t>(cmp.imm);
        const auto disp = static_cast<std::int32_t>(cmp.disp);
        if (Through(cmp)) {
            if (!isSingled(disp, static_cast<std::uint32_t>(cmp.imm))) return;
            for (std::size_t i = w.size() - 1; i-- > 0;) {
                if (LoadedReg(w[i]) == cmp.base) {
                    ++checks[{*Abs(w[i]), disp, dead}];
                    return;
                }
            }
            return;
        }
        if (!(cmp.has_modrm && cmp.mod == 3 && cmp.rm == code::kEax)) return;
        for (std::size_t i = w.size() - 1; i-- > 0;) {
            if (!code::Call(w[i])) continue;
            const std::uintptr_t target = w[i].target;
            if (!Text(c, target)) return;
            auto it = getters.find(target);
            if (it == getters.end()) it = getters.emplace(target, Getter(c, target)).first;
            if (it->second && isSingled(it->second->second, static_cast<std::uint32_t>(cmp.imm))) ++checks[{it->second->first, it->second->second, dead}];
            return;
        }
    });
    std::tuple<std::uintptr_t, std::int32_t, std::int32_t> best{};
    int most = 0, second = 0;
    for (const auto& [k, n] : checks) {
        if (n > most) {
            second = most;
            most = n;
            best = k;
        } else if (n > second) {
            second = n;
        }
    }
    if (most < kMinModeChecks || most == second) {
        out.why = "of the " + std::to_string(singled.size()) +
                  " modes a setter singles out once it stores a new one, the game's code does not check one object's often enough to be the "
                  "player's dead mode";
        return out;
    }
    out.value = PlayerMode{std::get<0>(best), std::get<1>(best), std::get<2>(best)};
    return out;
}

// The pointers to `target` in the image's data.
std::vector<std::uintptr_t> DataPointersTo(const code::Code& c, std::uintptr_t target) {
    std::vector<std::uintptr_t> out;
    for (const code::Range& r : {c.image().rdata, c.image().data})
        for (std::uintptr_t at = r.begin; at + 4 <= r.end; at += 4)
            if (code::U32(at) == target) out.push_back(at);
    return out;
}

Part<CursorMode> FindCursor(const code::Code& c, bool& hasCommand) {
    Part<CursorMode> out;
    const auto names = c.Strings("toggle_mouse");
    hasCommand = !names.empty();
    if (!hasCommand) {
        out.why = "the game has no \"toggle_mouse\" command, so no interface cursor to tell from mouse look";
        return out;
    }
    for (const std::uintptr_t name : names) {
        for (const std::uintptr_t entry : DataPointersTo(c, name)) {
            const std::uintptr_t handler = FunctionPast(c, entry + 4);
            if (!handler) continue;
            for (const Insn& in : ToReturn(handler, 30)) {
                if (in.opcode == 0x80 && in.reg == 7 && in.IsAbsolute() && in.has_imm && in.imm == 0) {
                    out.value = CursorMode{*Abs(in)};
                    return out;
                }
            }
        }
    }
    out.why = "the \"toggle_mouse\" command's handler tests no flag byte";
    return out;
}

// The absolute stores (mov [abs], r32 or r16) of a body, by the address stored to.
std::vector<std::uintptr_t> AbsoluteStores(const std::vector<Insn>& body) {
    std::vector<std::uintptr_t> out;
    for (const Insn& in : body)
        if ((in.opcode == 0x89 && in.IsAbsolute()) || in.opcode == 0xA3) out.push_back(*Abs(in));
    return out;
}

// The overlay that draws System Shock 2's crosshair. Its setup is the one
// function that names "crosshai"; the overlay's table holds the setup and,
// the slot before it, the draw.
Part<Crosshair> FindCrosshair(const code::Code& c) {
    Part<Crosshair> out;
    const auto names = c.Strings("crosshai");
    if (names.size() != 1) {
        out.why = names.empty() ? "the game loads no \"crosshai\" bitmap, so it has no crosshair of its own"
                                : "\"crosshai\" is in the image more than once";
        out.lacks = names.empty();
        return out;
    }
    const auto refs = c.Naming(static_cast<std::uint32_t>(names[0]));
    if (refs.size() != 1) {
        out.why = "\"crosshai\" is named by " + std::to_string(refs.size()) + " instructions, not one";
        return out;
    }
    // The setup is only ever reached through the overlay's table: the nearest
    // start before the name that a data pointer goes to and whose body reaches it.
    std::uintptr_t setup = 0, slot = 0;
    for (const code::Range& r : {c.image().rdata, c.image().data}) {
        for (std::uintptr_t at = r.begin; at + 4 <= r.end; at += 4) {
            const std::uintptr_t f = code::U32(at);
            if (f > refs[0] || refs[0] - f > 0x40 || f < setup) continue;
            const auto body = c.Body(f, 40);
            if (std::none_of(body.begin(), body.end(), [&](const Insn& in) { return in.rva == refs[0]; })) continue;
            setup = f;
            slot = at;
        }
    }
    if (!setup) {
        out.why = "no overlay table holds the function that loads \"crosshai\"";
        return out;
    }
    const auto stores = AbsoluteStores(c.Body(setup, 80));
    Crosshair x;
    x.draw = code::U32(slot - 4);
    if (stores.empty() || !Text(c, x.draw)) {
        out.why = "the crosshair's overlay at " + Hex(slot) + " holds no draw beside its setup";
        return out;
    }
    x.bitmap = stores[0];
    for (std::size_t i = 1; i + 1 < stores.size(); ++i)
        if (stores[i + 1] == stores[i] + 2) x.centre = stores[i];
    const auto draw = c.Body(x.draw, 20);
    if (!x.centre || !Names(draw, x.bitmap) || !Names(draw, x.centre)) {
        out.why = "the crosshair's draw at " + Hex(x.draw) + " does not draw the bitmap its setup loads round the centre it keeps";
        return out;
    }
    out.value = x;
    return out;
}

// The global a property handle is kept in: the first store of EAX after the
// first call that follows the property's name (the call makes the property).
std::optional<std::uintptr_t> PropertyHandle(const code::Code& c, const char* name) {
    const auto names = c.Strings(name);
    if (names.size() != 1) return std::nullopt;
    const auto refs = c.Naming(static_cast<std::uint32_t>(names[0]));
    if (refs.size() != 1) return std::nullopt;
    bool called = false;
    std::uintptr_t at = refs[0];
    for (int i = 0; i < 16; ++i) {
        const std::optional<Insn> in = code::Decode(at);
        if (!in || code::Ret(*in)) break;
        if (code::Call(*in)) called = true;
        else if (called && StoresEax(*in)) return *Abs(*in);
        at = code::Next(*in);
    }
    return std::nullopt;
}

Part<PickCentre> FindPick(const code::Code& c) {
    Part<PickCentre> out;
    const auto bias = PropertyHandle(c, "PickBias"), dist = PropertyHandle(c, "PickDist");
    if (!bias || !dist) {
        out.why = "the \"PickBias\" and \"PickDist\" properties' handles were not found";
        return out;
    }
    std::vector<PickCentre> found;
    for (const std::uintptr_t site : c.Naming(static_cast<std::uint32_t>(*bias))) {
        // Naming gives only starts that decode.
        const Insn named = code::Decode(site).value();
        if (LoadedReg(named) < 0) continue;
        std::vector<std::uintptr_t> loads;
        std::uintptr_t at = code::Next(named);
        for (int i = 0; i < 30 && loads.size() < 2; ++i) {
            const std::optional<Insn> in = code::Decode(at);
            if (!in || code::Ret(*in)) break;
            if (LoadedReg(*in) >= 0 && *Abs(*in) != *bias && *Abs(*in) != *dist) loads.push_back(*Abs(*in));
            at = code::Next(*in);
        }
        if (loads.size() == 2 && (loads[0] - loads[1] == 4 || loads[1] - loads[0] == 4)) found.push_back({loads[1], loads[0]});
    }
    if (found.size() != 1) {
        out.why = std::to_string(found.size()) + " readers of the \"PickBias\" property go on to read a screen point, not one";
        return out;
    }
    out.value = found[0];
    return out;
}

Found* g_found = nullptr;

}  // namespace

Found Discover(const code::Code& c) {
    Found f;
    const std::uintptr_t constructor = CameraConstructor(c);
    f.core.camera = FindCameraLayout(c, constructor);
    f.core.playerCamera = PlayerCameraGlobal(c, constructor);
    f.core.renderFrame = RenderFrame(c, f.core.playerCamera);
    // The render reads the player's object from the global before the camera's.
    const auto render = c.Body(f.core.renderFrame, 80);
    f.core.playerObject = f.core.playerCamera - 4;
    if (!Names(render, f.core.playerObject))
        Fail("the world render at " + Hex(f.core.renderFrame) + " does not read the player's object beside the camera at " +
             Hex(f.core.playerCamera));
    f.core.zoomScale = ZoomScale(c, f.core.renderFrame);
    f.cell = FindCell(c);
    f.mode = FindMode(c);
    f.cursor = FindCursor(c, f.hasCursorCommand);
    f.crosshair = FindCrosshair(c);
    f.pick = FindPick(c);
    return f;
}

const Found& Get() { return *g_found; }

void Install(Found found) { g_found = new Found(std::move(found)); }

}  // namespace uht::dark::found
