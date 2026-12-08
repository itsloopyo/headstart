// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>

namespace uht::ctg::found {
namespace {

using cameraunlock::memory::pe::Image;
using cameraunlock::memory::pe::Pattern;

std::string Hex(std::uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "0x%X", v);
    return b;
}

// Every `lea r64, [rip + target]` in .text, by where the instruction starts.
std::vector<std::uint32_t> LeasOf(const Image& image, std::uint32_t target) {
    std::vector<std::uint32_t> out;
    const cameraunlock::memory::pe::Section& t = image.Text();
    const std::uint8_t* p = image.At(t.rva);
    for (std::uint32_t i = 0; i + 7 <= t.size; ++i) {
        if ((p[i] != 0x48 && p[i] != 0x4C) || p[i + 1] != 0x8D || (p[i + 2] & 0xC7) != 0x05) continue;
        if (cameraunlock::memory::pe::Rel32(image, t.rva + i + 3) == target) out.push_back(t.rva + i);
    }
    return out;
}

// The NUL-terminated string `s` in .rdata, starting after a NUL.
std::optional<std::uint32_t> StringAt(const Image& image, const char* s) {
    const cameraunlock::memory::pe::Section& r = image.Rdata();
    const std::uint8_t* p = image.At(r.rva);
    const std::size_t n = std::strlen(s) + 1;
    for (std::uint32_t i = 1; i + n <= r.size; ++i)
        if (p[i - 1] == 0 && p[i] == static_cast<std::uint8_t>(s[0]) && std::memcmp(p + i, s, n) == 0) return r.rva + i;
    return std::nullopt;
}

// Where `pattern` first occurs in the `span` bytes from `from`, or nothing.
std::optional<std::uint32_t> In(const Image& image, std::uint32_t from, std::uint32_t span, const char* pattern) {
    return cameraunlock::memory::pe::Find(image, from, span, Pattern(pattern));
}

// The function the UI scripts call by `name`. The game registers its script
// functions in tables it builds on the stack, the name's address stored and
// the function's in the next slot:
//   lea rax, [name]; mov [rbp + n], rax; lea rax, [function]
std::uint32_t ScriptFunction(const Image& image, const char* name) {
    const std::optional<std::uint32_t> s = StringAt(image, name);
    if (!s) throw std::runtime_error(std::string("the script function name '") + name + "' is not in the game");
    std::set<std::uint32_t> found;
    for (const std::uint32_t at : LeasOf(image, *s)) {
        const std::uint8_t* p = image.At(at);
        if (p[0] != 0x48 || p[2] != 0x05) continue;
        // mov [rbp + disp8], rax or mov [rbp + disp32], rax
        std::uint32_t next = at + 7;
        const std::uint8_t* m = image.At(next);
        if (m[0] != 0x48 || m[1] != 0x89) continue;
        if (m[2] == 0x45) next += 4;
        else if (m[2] == 0x85) next += 7;
        else continue;
        const std::uint8_t* l = image.At(next);
        if (l[0] != 0x48 || l[1] != 0x8D || l[2] != 0x05) continue;
        found.insert(cameraunlock::memory::pe::Rel32(image, next + 3));
    }
    if (found.size() != 1)
        throw std::runtime_error(std::string("the script function '") + name + "' is registered " + std::to_string(found.size()) +
                                 " ways, not one");
    return *found.begin();
}

}  // namespace

RenderCamera FindRenderCamera(const Image& image) {
    RenderCamera c;
    const cameraunlock::memory::pe::Rtti rtti(image);
    const std::vector<cameraunlock::memory::pe::Rtti::Vtable> vt = rtti.Vtables(".?AVrl_camera@@");
    if (vt.size() != 1) throw std::runtime_error("the game has " + std::to_string(vt.size()) + " rl_camera vtables, not one");
    c.vtable = vt.front().rva;

    // The maker: a function that puts the vtable in and sets the FOV at +0x250
    // to 45 degrees; each of its callers that keeps the camera in a global
    // stores rax there straight after the call.
    std::set<std::uint32_t> makers;
    for (const std::uint32_t at : LeasOf(image, c.vtable)) {
        const auto [fn, end] = image.FunctionAt(at);
        if (fn && In(image, fn, end - fn, "C7 ?? 50 02 00 00 00 00 34 42")) makers.insert(fn);
    }
    for (const std::uint32_t fn : makers) {
        std::vector<std::uint32_t> kept;
        for (const std::uint32_t call : cameraunlock::memory::pe::CallsTo(image, fn)) {
            const std::uint8_t* p = image.At(call + 5);
            if (p[0] == 0x48 && p[1] == 0x89 && p[2] == 0x05) kept.push_back(cameraunlock::memory::pe::Rel32(image, call + 8));
        }
        if (kept.empty()) continue;
        if (kept.size() > 32) throw std::runtime_error(std::to_string(kept.size()) + " globals keep an rl_camera, where the view marks each in 32 bits");
        if (c.make) throw std::runtime_error("the rl_camera makers at " + Hex(c.make) + " and " + Hex(fn) + " both keep cameras in globals, where the backend knows one");
        c.make = fn;
        c.globals = kept;
    }
    if (!c.make) throw std::runtime_error("no global keeps an rl_camera the game makes");

    // The sync: called with a kept camera in rcx (mov rcx, [global]; call sync).
    std::set<std::uint32_t> syncs;
    const cameraunlock::memory::pe::Section& t = image.Text();
    for (const std::uint32_t at : cameraunlock::memory::pe::FindAll(image, t.rva, t.size, Pattern("48 8B 0D ?? ?? ?? ?? E8"))) {
        const std::uint32_t g = cameraunlock::memory::pe::Rel32(image, at + 3);
        if (std::find(c.globals.begin(), c.globals.end(), g) == c.globals.end()) continue;
        syncs.insert(cameraunlock::memory::pe::Rel32(image, at + 8));
    }
    if (syncs.size() != 1)
        throw std::runtime_error(std::to_string(syncs.size()) + " functions are called with a kept rl_camera, where the backend knows one sync");
    c.sync = *syncs.begin();

    // The copy: the sync's first call with the camera in rdx (mov rdx, rbx; call copy).
    const std::optional<std::uint32_t> call = In(image, c.sync, 0x60, "48 8B D3 E8");
    if (!call) throw std::runtime_error("the rl_camera sync at " + Hex(c.sync) + " hands the camera to no copy");
    c.copy = cameraunlock::memory::pe::Rel32(image, *call + 4);

    // The copy's shape: the game's camera block in rcx first, the position to
    // [rdx + 0x40], the rows to [rbx + 0x10], [rbx + 0x20] and [rbx + 0x30],
    // and the FOV read from the override and the block's own.
    const std::optional<std::uint32_t> block = In(image, c.copy, 0x20, "48 8D 0D");
    if (!block) throw std::runtime_error("the camera copy at " + Hex(c.copy) + " takes no camera block");
    c.block = cameraunlock::memory::pe::Rel32(image, *block + 3);
    const char* writes[] = {"0F 11 ?? 40 84 C9", "0F 11 4B 10", "0F 11 43 20", "0F 11 4B 30"};
    for (const char* w : writes)
        if (!In(image, c.copy, 0x1B0, w))
            throw std::runtime_error(std::string("the camera copy at ") + Hex(c.copy) + " does not write the render camera as the backend knows it (" + w + ")");
    const std::optional<std::uint32_t> fov = In(image, c.copy, 0x1B0, "F3 0F 10 0D ?? ?? ?? ?? F3 0F 10 05 ?? ?? ?? ?? F3 0F 5D 05");
    if (!fov) throw std::runtime_error("the camera copy at " + Hex(c.copy) + " reads no FOV");
    c.fovOverride = cameraunlock::memory::pe::Rel32(image, *fov + 4);
    c.fov = cameraunlock::memory::pe::Rel32(image, *fov + 12);
    c.fovClamp = cameraunlock::memory::pe::Rel32(image, *fov + 20);
    // movaps xmm1, [rows]; movaps xmm0, xmm1: the first row read for its finite test.
    const std::optional<std::uint32_t> rows = In(image, c.copy, 0x1B0, "0F 28 0D ?? ?? ?? ?? 0F 28 C1");
    if (!rows) throw std::runtime_error("the camera copy at " + Hex(c.copy) + " reads no orientation rows");
    c.rows = cameraunlock::memory::pe::Rel32(image, *rows + 3);
    // or dword [rbx + dirty], bits: after the rows are written.
    const std::optional<std::uint32_t> dirty = In(image, c.copy, 0x1B0, "83 8B ?? ?? 00 00 ??");
    if (!dirty) throw std::runtime_error("the camera copy at " + Hex(c.copy) + " marks nothing to be built again");
    std::memcpy(&c.dirty, image.At(*dirty + 2), sizeof c.dirty);
    c.dirtyBits = *image.At(*dirty + 6);
    return c;
}

Gates FindGates(const Image& image) {
    Gates g;
    // The value each function hands the script: mov dword [rcx + 8], 1 (the
    // value's type), then the test it stores.
    g.pausedFn = ScriptFunction(image, "gml_is_game_paused");
    const auto paused = In(image, g.pausedFn, 0x100, "C7 41 08 01 00 00 00 39 05 ?? ?? ?? ?? 0F 9F C0");
    if (!paused) throw std::runtime_error("gml_is_game_paused at " + Hex(g.pausedFn) + " does not read a pause count");
    g.paused = cameraunlock::memory::pe::Rel32(image, *paused + 9);

    g.photoFn = ScriptFunction(image, "cell_photo_mode_is_active");
    const auto photo = In(image, g.photoFn, 0x100, "C7 41 08 01 00 00 00 38 05 ?? ?? ?? ?? 0F 95 C0");
    if (!photo) throw std::runtime_error("cell_photo_mode_is_active at " + Hex(g.photoFn) + " does not read a flag");
    g.photo = cameraunlock::memory::pe::Rel32(image, *photo + 9);

    g.cinematicFn = ScriptFunction(image, "cinematic_is_playing");
    const auto cinematic = In(image, g.cinematicFn, 0x100, "48 8B 05 ?? ?? ?? ?? 48 85 C0 74 ?? 48 8B 40 08 80 38 00");
    if (!cinematic) throw std::runtime_error("cinematic_is_playing at " + Hex(g.cinematicFn) + " does not read the cinematic player");
    g.cinematic = cameraunlock::memory::pe::Rel32(image, *cinematic + 3);
    return g;
}

HudCamera FindHudCamera(const Image& image, const RenderCamera& camera) {
    HudCamera h;
    if (camera.rows != camera.block + HudCamera::kRow0)
        throw std::runtime_error("the camera block's rows at " + Hex(camera.rows) + " are not at the block " + Hex(camera.block) + " + 0x210");
    // The copy reads the block's position as three ints from its +0x200 and
    // scales them by one double: movsxd rcx, [block + 0x200 + 4k] and movsd xmm1, [scale].
    for (std::uint32_t k = 0; k < 3; ++k) {
        bool read = false;
        for (std::uint32_t at = camera.copy; at < camera.copy + 0x80; ++at) {
            const std::uint8_t* p = image.At(at);
            if (p[0] == 0x48 && p[1] == 0x63 && p[2] == 0x0D && cameraunlock::memory::pe::Rel32(image, at + 3) == camera.block + HudCamera::kPosition + 4 * k) read = true;
        }
        if (!read) throw std::runtime_error("the camera copy at " + Hex(camera.copy) + " does not read the block's position int " + std::to_string(k));
    }
    const std::optional<std::uint32_t> scale = In(image, camera.copy, 0x80, "F2 0F 10 0D");
    if (!scale) throw std::runtime_error("the camera copy at " + Hex(camera.copy) + " reads no position scale");
    std::memcpy(&h.scale, image.At(cameraunlock::memory::pe::Rel32(image, *scale + 4)), sizeof h.scale);
    if (!(h.scale > 0 && h.scale < 1)) throw std::runtime_error("the camera copy's position scale reads " + std::to_string(h.scale));
    // The HUD's fill hands the block to its copy as the first thing it does:
    // after its prologue it loads the block's address into rdx, keeps its
    // argument in rbx and calls the copy.
    std::vector<std::uint32_t> fills;
    for (const std::uint32_t at : LeasOf(image, camera.block)) {
        const std::uint8_t* p = image.At(at - 6);
        const std::uint8_t* q = image.At(at + 7);
        if (p[0] == 0x40 && p[1] == 0x53 && p[2] == 0x48 && p[3] == 0x83 && p[4] == 0xEC && image.At(at)[0] == 0x48 && image.At(at)[2] == 0x15 &&
            q[0] == 0x48 && q[1] == 0x8B && q[2] == 0xD9 && q[3] == 0xE8)
            fills.push_back(at - 6);
    }
    if (fills.size() != 1)
        throw std::runtime_error(std::to_string(fills.size()) + " functions fill a camera from the block as the HUD's does, where the backend knows one");
    h.fill = fills[0];
    // The camera it fills, as the copy it calls writes it: the position at
    // +0x200 (movsd xmm0, [rbx + 0x200]; movsd [rdi + 0x200], xmm0) and the
    // first row at +0x210 (movups [rdi + 0x210], xmm0).
    const std::uint32_t copyCall = h.fill + 6 + 7 + 3;
    const std::uint32_t copy = cameraunlock::memory::pe::Rel32(image, copyCall + 1);
    if (!In(image, copy, 0x80, "F2 0F 10 83 00 02 00 00 F2 0F 11 87 00 02 00 00") || !In(image, copy, 0x80, "0F 11 87 10 02 00 00"))
        throw std::runtime_error("the HUD's camera fill at " + Hex(h.fill) + " does not copy the position to +0x200 and the rows from +0x210 as the backend knows");
    return h;
}

Player DiscoverPlayer(const Image& image) {
    Player p;
    const std::uint32_t local = ScriptFunction(image, "gml_get_local_player");
    // The function loads the record global, tests it for null and checks a field of the record it points to.
    const auto record = In(image, local, 0x100, "48 8B 05 ?? ?? ?? ?? 48 85 C0 74 ?? 83 38 08 74 ?? F6 40 18 01");
    if (!record) throw std::runtime_error("gml_get_local_player at " + Hex(local) + " does not read the local user record");
    p.record = cameraunlock::memory::pe::Rel32(image, *record + 3);
    const cameraunlock::memory::pe::Section& t = image.Text();
    std::vector<std::uint32_t> players;
    for (const std::uint32_t at : cameraunlock::memory::pe::FindAll(image, t.rva, t.size,
                                                 Pattern("48 83 EC 28 E8 ?? ?? ?? ?? 8B 08 3B 0D ?? ?? ?? ?? 0F 84 ?? ?? ?? ?? 48 8B 05"))) {
        // The callee: mov r8d, ecx; cmp ecx, 8; ... mov rax, [record] at +12.
        const std::uint32_t handle = cameraunlock::memory::pe::Rel32(image, at + 5);
        if (handle < t.rva || handle + 19 > t.rva + t.size) continue;
        const std::uint8_t* h = image.At(handle);
        if (h[0] == 0x44 && h[1] == 0x8B && h[2] == 0xC1 && h[3] == 0x83 && h[4] == 0xF9 && h[5] == 0x08 && h[12] == 0x48 && h[13] == 0x8B &&
            h[14] == 0x05 && cameraunlock::memory::pe::Rel32(image, handle + 15) == p.record)
            players.push_back(at);
    }
    if (players.size() != 1) throw std::runtime_error(std::to_string(players.size()) + " functions look up a player's entry from the local user record, not one");
    p.player = players[0];
    const std::vector<std::uint32_t> bones = cameraunlock::memory::pe::FindAll(
        image, t.rva, t.size,
        Pattern("48 89 5C 24 08 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 48 83 EC 60 4C 8B F9 49 8B E9 49 8B C8 49 8B F8 4C 8B F2 E8"));
    if (bones.size() != 1) throw std::runtime_error(std::to_string(bones.size()) + " functions read a bone's world position as the game's does, not one");
    p.bone = bones[0];
    // The name the game's own calls hand it: lea r9, [name] before the call, naming "head".
    std::set<std::uint32_t> heads;
    for (const std::uint32_t call : cameraunlock::memory::pe::CallsTo(image, p.bone)) {
        for (std::uint32_t at = call - 0x40; at + 7 <= call; ++at) {
            const std::uint8_t* q = image.At(at);
            if (q[0] != 0x4C || q[1] != 0x8D || q[2] != 0x0D) continue;
            const std::uint32_t name = cameraunlock::memory::pe::Rel32(image, at + 3);
            const cameraunlock::memory::pe::Section& r = image.Rdata();
            if (name >= r.rva && name + 5 <= r.rva + r.size && std::memcmp(image.At(name), "head", 5) == 0) heads.insert(name);
        }
    }
    if (heads.size() != 1) throw std::runtime_error("the game's calls for a bone's world position name 'head' at " + std::to_string(heads.size()) + " places, not one");
    p.headName = *heads.begin();
    return p;
}

Strafe DiscoverStrafe(const Image& image) {
    Strafe s;
    const std::optional<std::uint32_t> name = StringAt(image, "component_game_avatar::update_weapon_ready");
    if (!name) throw std::runtime_error("the name 'component_game_avatar::update_weapon_ready' is not in the game");
    std::set<std::uint32_t> fns;
    for (const std::uint32_t at : LeasOf(image, *name))
        if (const auto [fn, end] = image.FunctionAt(at); fn) fns.insert(fn);
    if (fns.size() != 1) throw std::runtime_error(std::to_string(fns.size()) + " functions name themselves update_weapon_ready, not one");
    s.weaponReady = *fns.begin();
    const cameraunlock::memory::pe::Section& t = image.Text();
    // The lookup builds a query on its stack for component type 0x86, calls the search and returns null when it fails.
    const std::vector<std::uint32_t> avatars = cameraunlock::memory::pe::FindAll(
        image, t.rva, t.size,
        Pattern("48 83 EC 38 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? C7 44 24 50 86 00 00 00 ?? ?? ?? ?? ?? E8 ?? ?? ?? ?? 85 C0 75 ?? 33 C0"));
    if (avatars.size() != 1) throw std::runtime_error(std::to_string(avatars.size()) + " functions look up an object's avatar component, not one");
    s.avatarOf = avatars[0];
    return s;
}

MultiMesh DiscoverMultiMesh(const Image& image) {
    const cameraunlock::memory::pe::Rtti rtti(image);
    const std::vector<cameraunlock::memory::pe::Rtti::Vtable> vt = rtti.Vtables(".?AVrl_multi_mesh_instance@@");
    if (vt.size() != 1) throw std::runtime_error("the game has " + std::to_string(vt.size()) + " rl_multi_mesh_instance vtables, not one");
    const Pattern head("48 89 5C 24 08 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 4C 8B 99 ?? ?? ?? ?? ?? ?? 48 63 81 ?? ?? "
                       "?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 49 8B BB ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 48 8B 81 ?? ?? ?? ?? 4C 8B 48 ?? 4F 8B 0C D1 8B 8F");
    std::vector<std::uint32_t> submits;
    for (unsigned slot = 0; slot < 64; ++slot) {
        const std::optional<std::uint32_t> fn = rtti.Slot(vt.front().rva, slot);
        if (!fn) break;
        if (head.At(image.At(*fn)) && std::find(submits.begin(), submits.end(), *fn) == submits.end()) submits.push_back(*fn);
    }
    if (submits.size() != 1)
        throw std::runtime_error(std::to_string(submits.size()) + " of rl_multi_mesh_instance's functions hand it to the views by mask, not one");
    MultiMesh m;
    m.submit = submits[0];
    const std::uint32_t at = m.submit;
    m.scene = image.U32(at + 31);
    m.maskIndex = image.U32(at + 40);
    m.renderer = image.U32(at + 56);
    m.maskOwner = image.U32(at + 71);
    m.maskArray = *image.At(at + 78);
    m.secondBit = image.U32(at + 85);
    const auto [fn, end] = image.FunctionAt(at);
    if (!fn) throw std::runtime_error("the multi-mesh submit at " + Hex(at) + " has no unwind entry");
    // The next mov ecx, [rdi + disp32] (no REX prefix before it) reads the camera's first bit.
    for (std::uint32_t p = at + 89; !m.mainBit && p + 6 <= end; ++p) {
        const std::uint8_t* b = image.At(p);
        if (b[0] == 0x8B && b[1] == 0x8F && (b[-1] & 0xF0) != 0x40) m.mainBit = image.U32(p + 2);
    }
    if (m.mainBit + 4 != m.secondBit)
        throw std::runtime_error("the multi-mesh submit at " + Hex(at) + " reads its view bits at +" + Hex(m.secondBit) + " and +" + Hex(m.mainBit) +
                                 ", not side by side");
    // movups xmm0, [rbx + disp8] (no REX prefix before it), and the scene's origin taken off it within the next 16
    // bytes (subps xmm0, xmm2).
    for (std::uint32_t p = at; !m.position && p + 20 < end; ++p)
        if (In(image, p, 4, "0F 10 43 ??") == p && (image.At(p)[-1] & 0xF0) != 0x40 && In(image, p + 4, 16, "0F 5C C2"))
            m.position = *image.At(p + 3);
    if (!m.position) throw std::runtime_error("the multi-mesh submit at " + Hex(at) + " reads no position the scene's origin is taken off");
    // The submit picks a mesh from the instance's table of meshes by level of detail, then reads the mesh's data
    // pointer off it (an 8-bit offset).
    const std::optional<std::uint32_t> lods = In(image, at, end - at, "48 8B 83 ?? ?? ?? ?? 48 8B CD 48 8B 14 E8");
    if (!lods) throw std::runtime_error("the multi-mesh submit at " + Hex(at) + " picks no mesh by its level of detail");
    m.lods = image.U32(*lods + 3);
    const std::optional<std::uint32_t> data = In(image, *lods, end - *lods, "48 8B 42 ??");
    if (!data) throw std::runtime_error("the multi-mesh submit at " + Hex(at) + " reads no mesh data off the mesh it picks");
    m.meshData = *image.At(*data + 3);
    return m;
}

Reticle DiscoverReticle(const Image& image, const RenderCamera& camera) {
    Reticle r;
    const std::optional<std::uint32_t> name = StringAt(image, "eyetracking_set_reticle_offset");
    if (!name) throw std::runtime_error("the HUD script function name 'eyetracking_set_reticle_offset' is not in the game");
    // The sender loads the script's state, then the name: sub rsp, 48h; mov rdx, [state]; lea rcx, [name].
    std::set<std::uint32_t> sends;
    for (const std::uint32_t at : LeasOf(image, *name))
        if (In(image, at - 11, 11, "48 83 EC 48 48 8B 15") == at - 11) sends.insert(at - 11);
    if (sends.size() != 1) throw std::runtime_error(std::to_string(sends.size()) + " functions hand eyetracking_set_reticle_offset its offset, not one");
    r.send = *sends.begin();

    // The caller that projects a point through the camera block and scales it to the canvas, calling the sender
    // straight after with the two floats it made.
    const Pattern canvas(
        "4C 8D 05 ?? ?? ?? ?? 48 8D 54 24 20 48 8D 4D 50 E8 ?? ?? ?? ?? 66 0F 6E 05 ?? ?? ?? ?? 0F 5B C0 66 0F 6E 15 ?? ?? ?? ?? 0F 5B D2 "
        "F3 0F 10 0D ?? ?? ?? ?? F3 0F 10 1D ?? ?? ?? ?? 0F 2F D3 73 05 0F 2F D1 77 0A 0F 2F C3 73 0D 0F 2F C1 76 08 0F 57 C9 0F 28 C6 EB 57 "
        "F3 0F 10 35 ?? ?? ?? ?? F3 0F 10 0D ?? ?? ?? ?? F3 0F 5E C2 0F 2F 05 ?? ?? ?? ?? 73 09 0F 28 CE F3 0F 5E C8 EB 10 0F 2F 05 ?? ?? ?? ?? "
        "76 07 0F 28 F0 F3 0F 59 F1 F3 0F 59 F7 F3 0F 59 75 50 F3 0F 59 0D ?? ?? ?? ?? F3 0F 59 4D 54 0F 28 C6 EB 06 0F 57 C9 0F 57 C0 E8");
    std::optional<std::uint32_t> at;
    for (const std::uint32_t call : cameraunlock::memory::pe::CallsTo(image, r.send)) {
        const std::optional<std::uint32_t> p = In(image, call - 174, 175, "4C 8D 05");
        if (p != call - 174 || !canvas.At(image.At(*p)) || cameraunlock::memory::pe::Rel32(image, *p + 3) != camera.block) continue;
        if (at) throw std::runtime_error("two of the sender's callers place the reticle on a point through the camera block, where the backend knows one");
        at = *p;
    }
    if (!at) throw std::runtime_error("none of the callers of the sender at " + Hex(r.send) + " places the reticle on a point through the camera block");
    r.compute = image.RootOf(*at);
    if (!r.compute) throw std::runtime_error("the reticle's placement at " + Hex(*at) + " has no unwind entry");
    r.screenWidth = cameraunlock::memory::pe::Rel32(image, *at + 25);
    r.screenHeight = cameraunlock::memory::pe::Rel32(image, *at + 36);
    const auto f32 = [&](std::uint32_t operand) {
        float v;
        std::memcpy(&v, image.At(cameraunlock::memory::pe::Rel32(image, *at + operand)), sizeof v);
        return v;
    };
    r.canvasWidth = f32(91);
    r.canvasHeight = f32(99);
    r.narrowBelow = f32(110);
    r.wideAbove = f32(128);
    r.yScale = f32(154);
    const float base = r.canvasWidth / r.canvasHeight;
    if (!(r.canvasWidth > 0 && r.canvasHeight > 0 && r.narrowBelow < base && base < r.wideAbove && r.yScale < 0))
        throw std::runtime_error("the reticle's canvas at " + Hex(*at) + " reads " + std::to_string(r.canvasWidth) + "x" + std::to_string(r.canvasHeight) +
                                 ", narrower below " + std::to_string(r.narrowBelow) + ", wider above " + std::to_string(r.wideAbove) + ", y by " +
                                 std::to_string(r.yScale) + ", which is not a canvas the backend knows");

    // The game state's per-frame function: of the placement's callers, the one the game hands on by its address
    // (lea rax, [frame], stored in the state's table); the other is only called.
    std::set<std::uint32_t> frames;
    for (const std::uint32_t call : cameraunlock::memory::pe::CallsTo(image, r.compute)) {
        const std::uint32_t fn = image.RootOf(call);
        if (fn && !LeasOf(image, fn).empty()) frames.insert(fn);
    }
    if (frames.size() != 1)
        throw std::runtime_error(std::to_string(frames.size()) + " functions handed on by address call the reticle's placement at " + Hex(r.compute) +
                                 ", where the backend knows one");
    r.frame = *frames.begin();
    return r;
}

Found Discover(const Image& image) {
    Found f;
    f.camera = FindRenderCamera(image);
    f.gates = FindGates(image);
    f.hud = FindHudCamera(image, f.camera);
    return f;
}

}  // namespace uht::ctg::found
