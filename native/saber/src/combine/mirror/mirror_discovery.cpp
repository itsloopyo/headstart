// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "combine/mirror/mirror_discovery.h"

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <set>
#include <vector>

namespace uht::saber::combine::mirror {
namespace {

using x64::Rejected;
using x64::Require;

struct Range {
    std::uint32_t begin = 0;
    std::uint32_t size = 0;

    std::uint32_t End() const { return begin + size; }
    bool Contains(std::uint64_t at, std::size_t length = 1) const {
        return at >= begin && length <= size && at - begin <= size - length;
    }
};

constexpr std::uint32_t kExecutable = 0x20000000;
constexpr std::uint32_t kReadable = 0x40000000;

class Image {
public:
    explicit Image(ImageView view) : view_(view) {
        Require(view.size >= 0x200 && Read<std::uint16_t>(0) == 0x5a4d, "missing DOS header");
        const auto nt = Read<std::uint32_t>(0x3c);
        Require(Read<std::uint32_t>(nt) == 0x4550 && Read<std::uint16_t>(nt + 4) == 0x8664
                    && Read<std::uint16_t>(nt + 24) == 0x20b,
                "expected an x64 PE image");
        Require(Read<std::uint32_t>(nt + 24 + 56) == view.size, "PE image size disagrees with the module");
        const auto count = Read<std::uint16_t>(nt + 6);
        const auto optional_size = Read<std::uint16_t>(nt + 20);
        Require(optional_size >= 160 && count > 0 && count <= 96, "invalid PE section table");
        const std::uint64_t table = static_cast<std::uint64_t>(nt) + 24 + optional_size;
        for (unsigned i = 0; i < count; ++i) {
            const auto header = table + i * 40;
            Range r{Read<std::uint32_t>(header + 12), Read<std::uint32_t>(header + 8)};
            Bounds(r.begin, r.size);
            const auto flags = Read<std::uint32_t>(header + 36);
            if (flags & kExecutable) {
                Require(text_.size == 0, "more than one executable section");
                text_ = r;
            } else if (flags & kReadable) {
                data_.push_back(r);
            }
        }
        Require(text_.size != 0, "no executable section");

        const auto exception_rva = Read<std::uint32_t>(nt + 24 + 112 + 3 * 8);
        const auto exception_size = Read<std::uint32_t>(nt + 24 + 112 + 3 * 8 + 4);
        Require(exception_size != 0 && exception_size % 12 == 0, "invalid PE exception directory");
        Bounds(exception_rva, exception_size);
        for (std::uint32_t i = 0; i < exception_size; i += 12) {
            const auto begin = Read<std::uint32_t>(exception_rva + i);
            const auto end = Read<std::uint32_t>(exception_rva + i + 4);
            Require(end > begin && text_.Contains(begin, end - begin), "function extent outside the code");
            Require(functions_.empty() || functions_.back().begin < begin, "unsorted PE exception directory");
            functions_.push_back({begin, end - begin});
            unwind_.push_back(Read<std::uint32_t>(exception_rva + i + 8));
        }
    }

    template <class T>
    T Read(std::uint64_t at) const {
        Bounds(at, sizeof(T));
        T value;
        std::memcpy(&value, view_.data + at, sizeof(T));
        return value;
    }

    std::uint8_t Byte(std::uint32_t at) const { return Read<std::uint8_t>(at); }

    // The target of a rel32 whose displacement is at `at` and whose instruction
    // ends at `end`, or 0 when it falls outside the image.
    std::uint32_t Target(std::uint32_t at, std::uint32_t end) const {
        const std::int64_t t = static_cast<std::int64_t>(end) + Read<std::int32_t>(at);
        return t > 0 && static_cast<std::uint64_t>(t) < view_.size ? static_cast<std::uint32_t>(t) : 0;
    }

    bool IsFunctionStart(std::uint32_t at) const {
        auto it = std::lower_bound(functions_.begin(), functions_.end(), at,
                                   [](Range r, std::uint32_t a) { return r.begin < a; });
        return it != functions_.end() && it->begin == at && FunctionRoot(at) == at;
    }

    // The primary entry of the function `at` is in, following chained unwind
    // records from a function's cold or split parts.
    std::uint32_t FunctionRoot(std::uint32_t at) const {
        auto it = std::upper_bound(functions_.begin(), functions_.end(), at,
                                   [](std::uint32_t a, Range r) { return a < r.begin; });
        Require(it != functions_.begin() && (--it)->Contains(at), "code with no unwind record");
        std::uint32_t root = it->begin;
        std::uint32_t unwind = unwind_[static_cast<std::size_t>(it - functions_.begin())];
        for (unsigned depth = 0; depth < 32; ++depth) {
            const auto flags = Read<std::uint8_t>(unwind);
            Require((flags & 7) == 1 || (flags & 7) == 2, "unsupported unwind-info version");
            if (!(flags & 0x20)) return root;
            const auto codes = Read<std::uint8_t>(unwind + 2);
            const auto chain = unwind + 4 + ((static_cast<unsigned>(codes) + 1) & ~1u) * 2;
            root = Read<std::uint32_t>(chain);
            unwind = Read<std::uint32_t>(chain + 8);
            Require(text_.Contains(root), "chained function entry is outside the code");
        }
        throw Rejected("cyclic or excessive unwind chain");
    }

    // The primary entry's record and every chained record after it.
    Range WholeFunction(std::uint32_t root) const {
        auto it = std::lower_bound(functions_.begin(), functions_.end(), root,
                                   [](Range r, std::uint32_t a) { return r.begin < a; });
        Require(it != functions_.end() && it->begin == root, "missing primary function entry");
        std::uint32_t end = root;
        for (; it != functions_.end() && FunctionRoot(it->begin) == root; ++it) end = it->End();
        return {root, end - root};
    }

    // The unique NUL-terminated copy of `text` outside the code.
    std::uint32_t UniqueString(const char* text, const char* reason) const {
        const std::size_t n = std::strlen(text) + 1;
        std::vector<std::uint32_t> hits;
        for (const Range& r : data_) {
            const std::uint8_t* begin = view_.data + r.begin;
            const std::uint8_t* end = begin + r.size;
            for (const std::uint8_t* p = begin; (p = std::search(p, end, text, text + n)) != end; ++p) {
                if (p == begin || p[-1] == 0) hits.push_back(static_cast<std::uint32_t>(p - view_.data));
            }
        }
        Require(hits.size() == 1, reason);
        return hits[0];
    }

    // The unique eight-byte-aligned import slot outside the code that holds
    // `address`.
    std::uint32_t UniqueSlot(std::uintptr_t address, const char* reason) const {
        std::vector<std::uint32_t> hits;
        for (const Range& r : data_) {
            for (std::uint32_t at = (r.begin + 7) & ~7u; r.Contains(at, 8); at += 8) {
                if (Read<std::uint64_t>(at) == address) hits.push_back(at);
            }
        }
        Require(address != 0 && hits.size() == 1, reason);
        return hits[0];
    }

    // RIP-relative LEA of a 64-bit register: REX.W 8D modrm(mod 00, rm 101).
    std::vector<std::uint32_t> LeaSites(Range in, std::uint32_t target) const {
        std::vector<std::uint32_t> hits;
        for (std::uint32_t at = in.begin; in.Contains(at, 7); ++at) {
            const std::uint8_t rex = Byte(at);
            if ((rex != 0x48 && rex != 0x4C) || Byte(at + 1) != 0x8D || (Byte(at + 2) & 0xC7) != 0x05) continue;
            if (Target(at + 3, at + 7) == target) hits.push_back(at);
        }
        return hits;
    }

    // E8 rel32 calls in `in` landing on the start of a function, as call sites.
    std::vector<std::uint32_t> DirectCalls(Range in, std::uint32_t target = 0) const {
        std::vector<std::uint32_t> hits;
        for (std::uint32_t at = in.begin; in.Contains(at, 5); ++at) {
            if (Byte(at) != 0xE8) continue;
            const std::uint32_t t = Target(at + 1, at + 5);
            if (t == 0 || !text_.Contains(t) || (target != 0 && t != target)) continue;
            if (target == 0 && !IsFunctionStart(t)) continue;
            hits.push_back(at);
        }
        return hits;
    }

    std::uint32_t CallTarget(std::uint32_t site) const { return Target(site + 1, site + 5); }

    // FF 15 rel32 calls through import slot `slot`.
    std::vector<std::uint32_t> ImportCalls(Range in, std::uint32_t slot) const {
        std::vector<std::uint32_t> hits;
        for (std::uint32_t at = in.begin; in.Contains(at, 6); ++at) {
            if (Byte(at) == 0xFF && Byte(at + 1) == 0x15 && Target(at + 2, at + 6) == slot) hits.push_back(at);
        }
        return hits;
    }

    bool Matches(std::uint32_t at, std::initializer_list<int> bytes) const {
        if (at + bytes.size() > view_.size) return false;
        std::uint32_t i = at;
        for (int b : bytes) {
            if (b >= 0 && Byte(i) != b) return false;
            ++i;
        }
        return true;
    }

    bool Has(Range in, std::initializer_list<int> bytes) const {
        for (std::uint32_t at = in.begin; in.Contains(at, bytes.size()); ++at) {
            if (Matches(at, bytes)) return true;
        }
        return false;
    }

    // A 32-bit displacement `disp` after a ModRM byte of mod 10 (register plus
    // disp32), somewhere in `in`.
    bool ReadsField(Range in, std::uint32_t disp) const {
        for (std::uint32_t at = in.begin + 1; in.Contains(at, 4); ++at) {
            if ((Byte(at - 1) & 0xC0) == 0x80 && Read<std::uint32_t>(at) == disp) return true;
        }
        return false;
    }

    Range text() const { return text_; }

    bool IsData(std::uint32_t at, std::size_t length) const {
        for (const Range& r : data_) {
            if (r.Contains(at, length)) return true;
        }
        return false;
    }

private:
    void Bounds(std::uint64_t at, std::size_t length) const {
        Require(at <= view_.size && length <= view_.size - at, "read extends beyond the image");
    }

    ImageView view_;
    Range text_;
    std::vector<Range> data_;
    std::vector<Range> functions_;
    std::vector<std::uint32_t> unwind_;
};

// lea rcx, [rbp/rsp + disp] just before `call_site`: the bytes of the
// instruction, so a later call can be checked for the same first argument.
std::vector<std::uint8_t> FirstArgument(const Image& image, std::uint32_t call_site) {
    // 48 8D 4D d8 / 48 8D 8D d32 (rbp), 48 8D 4C 24 d8 / 48 8D 8C 24 d32 (rsp)
    struct Form {
        std::uint32_t length;
        std::uint8_t modrm;
        bool sib;
    };
    const Form forms[] = {{4, 0x4D, false}, {7, 0x8D, false}, {5, 0x4C, true}, {8, 0x8C, true}};
    for (const Form& f : forms) {
        if (call_site < f.length) continue;
        const std::uint32_t at = call_site - f.length;
        if (image.Byte(at) != 0x48 || image.Byte(at + 1) != 0x8D || image.Byte(at + 2) != f.modrm
            || (f.sib && image.Byte(at + 3) != 0x24)) {
            continue;
        }
        std::vector<std::uint8_t> bytes;
        for (std::uint32_t i = 0; i < f.length; ++i) bytes.push_back(image.Byte(at + i));
        return bytes;
    }
    throw Rejected("the frustum plane builder's first argument is not a frame address");
}

bool SameBytes(const Image& image, std::uint32_t at, const std::vector<std::uint8_t>& bytes) {
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (image.Byte(at + static_cast<std::uint32_t>(i)) != bytes[i]) return false;
    }
    return true;
}

MirrorAddresses Resolve(const Image& image, const D3dxImports& imports, const CameraFields& fields) {
    MirrorAddresses a{};

    // The scene render and the tonemap's target.
    const std::uint32_t blur = image.UniqueString("PrintGUIBlur", "\"PrintGUIBlur\" is missing or not unique");
    const auto blur_sites = image.LeaSites(image.text(), blur);
    Require(blur_sites.size() == 1, "\"PrintGUIBlur\" is not named by exactly one instruction");
    a.scene_render = image.FunctionRoot(blur_sites[0]);
    const Range scene = image.WholeFunction(a.scene_render);

    // SetRenderTarget is IDirect3DDevice9 method 37: call [rax+0x128], with the
    // device loaded from its slot into rcx and then its vtable into rax.
    std::set<std::uint32_t> slots;
    std::uint32_t tonemap = 0;
    std::uint32_t tonemap_slot = 0;
    std::uint32_t hud = 0;
    for (std::uint32_t at = scene.begin; at < blur_sites[0]; ++at) {
        if (!image.Matches(at, {0xFF, 0x90, 0x28, 0x01, 0x00, 0x00})) continue;
        std::uint32_t slot = 0;
        for (std::uint32_t back = 10; back <= 24 && back <= at - scene.begin; ++back) {
            const std::uint32_t load = at - back;
            if (image.Matches(load, {0x48, 0x8B, 0x0D, -1, -1, -1, -1, 0x48, 0x8B, 0x01})) {
                slot = image.Target(load + 3, load + 7);
                break;
            }
        }
        if (slot != 0) slots.insert(slot);
        if (!image.Matches(at - 2, {0x33, 0xD2})) continue;  // xor edx, edx
        if (tonemap == 0) {
            tonemap = at;
            tonemap_slot = slot;
        }
        hud = at;
    }
    Require(tonemap != 0, "the scene render calls no SetRenderTarget for target 0 before the HUD");
    Require(slots.size() == 1, "the scene render's SetRenderTarget calls do not agree on one device slot");
    // Both set the back buffer, kept in one local: mov r8, [rbp + disp8].
    Require(image.Matches(tonemap - 6, {0x4C, 0x8B, 0x45}) && image.Matches(hud - 6, {0x4C, 0x8B, 0x45})
                && image.Byte(tonemap - 3) == image.Byte(hud - 3),
            "the tonemap's SetRenderTarget does not set the same surface as the HUD's");
    Require(tonemap_slot != 0, "the tonemap's SetRenderTarget is not on the device slot");
    Require(image.IsData(tonemap_slot, 8), "the device slot is not in the image's data");
    a.device_slot = tonemap_slot;
    a.tonemap_target_return = tonemap + 6;

    const std::vector<std::uint32_t> scene_calls = image.DirectCalls(scene);

    // The window pass. The pass is the call's second argument, loaded within
    // the few instructions that set up its arguments.
    const auto asks_for_pass = [&](std::uint32_t site, std::uint8_t pass) {
        for (std::uint32_t back = 5; back <= 32 && back <= site - scene.begin; ++back) {
            if (image.Matches(site - back, {0xBA, pass, 0x00, 0x00, 0x00})) return true;  // mov edx, pass
        }
        return false;
    };
    std::vector<std::uint32_t> window_passes;
    for (std::uint32_t site : scene_calls) {
        if (!asks_for_pass(site, 0x40)) continue;
        const std::uint32_t callee = image.CallTarget(site);
        if (std::any_of(scene_calls.begin(), scene_calls.end(), [&](std::uint32_t other) {
                return image.CallTarget(other) == callee && asks_for_pass(other, 0x20);
            })) {
            window_passes.push_back(site);
        }
    }
    Require(window_passes.size() == 1, "the scene render does not draw exactly one window pass");
    a.draw_pass = image.CallTarget(window_passes[0]);
    a.window_pass_return = window_passes[0] + 5;
    Require(a.window_pass_return < a.tonemap_target_return, "the window pass is drawn after the tonemap");

    // The glow update: IDirect3DDevice9::SetFVF(XYZ | DIFFUSE | TEX1) is method
    // 89, DrawPrimitiveUP 83, and IDirect3DQuery9::Issue 6.
    const std::initializer_list<int> set_glow_format = {0xBA, 0x42, 0x01, 0x00, 0x00, 0xFF,
                                                        0x90, 0xC8, 0x02, 0x00, 0x00};
    const std::initializer_list<int> draw_up = {0xFF, 0x90, 0x98, 0x02, 0x00, 0x00};
    // mov edx, D3DISSUE_BEGIN; mov rax, [rcx]; call [rax + 0x30]
    const std::initializer_list<int> begin_query = {0xBA, 0x02, 0x00, 0x00, 0x00, 0x48,
                                                    0x8B, 0x01, 0xFF, 0x50, 0x30};
    const auto draws_in_query = [&](std::uint32_t root) {
        const Range f = image.WholeFunction(root);
        if (!image.Has(f, draw_up)) return false;
        for (std::uint32_t site : image.DirectCalls(f)) {
            if (image.Has(image.WholeFunction(image.CallTarget(site)), begin_query)) return true;
        }
        return false;
    };
    std::set<std::uint32_t> glow_updates;
    for (std::uint32_t site : scene_calls) {
        const std::uint32_t callee = image.CallTarget(site);
        const Range f = image.WholeFunction(callee);
        if (!image.Has(f, set_glow_format)) continue;
        for (std::uint32_t inner : image.DirectCalls(f)) {
            if (draws_in_query(image.CallTarget(inner))) glow_updates.insert(callee);
        }
    }
    Require(glow_updates.size() == 1, "the scene render does not call exactly one sun glow update");
    a.glow_update = *glow_updates.begin();

    // The plane builder and the test, called with the same planes.
    const std::uint32_t normalize =
        image.UniqueSlot(imports.plane_normalize, "D3DXPlaneNormalize is not imported exactly once");
    std::vector<std::uint32_t> builder_calls;
    for (std::uint32_t site : scene_calls) {
        const std::uint32_t callee = image.CallTarget(site);
        if (!image.ImportCalls(image.WholeFunction(callee), normalize).empty()) builder_calls.push_back(site);
    }
    Require(builder_calls.size() == 1, "the scene render does not call exactly one plane builder");
    a.frustum_planes = image.CallTarget(builder_calls[0]);
    const auto planes = FirstArgument(image, builder_calls[0]);
    for (std::uint32_t site : image.DirectCalls({builder_calls[0] + 5, scene.End() - builder_calls[0] - 5})) {
        if (site < planes.size() || !SameBytes(image, site - static_cast<std::uint32_t>(planes.size()), planes)) {
            continue;
        }
        if (image.CallTarget(site) == a.frustum_planes) continue;
        a.frustum_test = image.CallTarget(site);
        break;
    }
    Require(a.frustum_test != 0, "the scene render hands its planes to no frustum test");

    // The bounds function.
    const std::uint32_t inverse =
        image.UniqueSlot(imports.matrix_inverse, "D3DXMatrixInverse is not imported exactly once");
    const std::uint32_t transform =
        image.UniqueSlot(imports.vec3_transform, "D3DXVec3Transform is not imported exactly once");
    std::set<std::uint32_t> bounds;
    for (std::uint32_t site : image.ImportCalls(image.text(), inverse)) {
        const std::uint32_t root = image.FunctionRoot(site);
        const Range f = image.WholeFunction(root);
        if (f.size > 0x400 || image.ImportCalls(f, transform).empty()) continue;
        if (image.ReadsField(f, fields.fov) && image.ReadsField(f, fields.aspect)
            && image.ReadsField(f, fields.near_clip) && image.ReadsField(f, fields.far_clip)) {
            bounds.insert(root);
        }
    }
    Require(bounds.size() == 1, "no single function reads the camera's frustum fields to bound it");
    a.frustum_bounds = *bounds.begin();

    // The terrain walker: the bounds function's one caller, and the one call
    // into the test within two calls of it.
    const auto bounds_calls = image.DirectCalls(image.text(), a.frustum_bounds);
    Require(bounds_calls.size() == 1, "the frustum bounds function does not have exactly one caller");
    std::set<std::uint32_t> reached = {image.FunctionRoot(bounds_calls[0])};
    std::set<std::uint32_t> frontier = reached;
    for (int depth = 0; depth < 2; ++depth) {
        std::set<std::uint32_t> next;
        for (std::uint32_t f : frontier) {
            for (std::uint32_t site : image.DirectCalls(image.WholeFunction(f))) {
                const std::uint32_t callee = image.CallTarget(site);
                if (callee != a.scene_render && reached.insert(callee).second) next.insert(callee);
            }
        }
        frontier = std::move(next);
    }
    std::vector<std::uint32_t> terrain_tests;
    for (std::uint32_t f : reached) {
        for (std::uint32_t site : image.DirectCalls(image.WholeFunction(f), a.frustum_test)) {
            terrain_tests.push_back(site);
        }
    }
    Require(terrain_tests.size() == 1, "the terrain walker does not call the frustum test exactly once");
    a.terrain_test_return = terrain_tests[0] + 5;
    return a;
}

}  // namespace

bool DiscoverMirrorAddresses(ImageView image, const D3dxImports& imports, const CameraFields& fields,
                             MirrorAddresses& out, std::string& reason) {
    try {
        const Image parsed(image);
        out = Resolve(parsed, imports, fields);
        return true;
    } catch (const Rejected& e) {
        reason = e.what();
        return false;
    }
}

}  // namespace uht::saber::combine::mirror
