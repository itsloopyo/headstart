// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "combine/mirror/truck_mirrors.h"

#include <windows.h>
#define CINTERFACE
#include <d3d9.h>
#undef CINTERFACE

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "feature_log.h"
#include "game_memory.h"

namespace uht::saber::combine::mirror {
namespace {

namespace log = ::cameraunlock::logging;

// D3DX's own frame (d3dx9anim.h, x64). The engine's mesh file nodes are
// D3DXFRAMEs, the root of which it hands to D3DXFrameFind.
constexpr unsigned kFrameName = 0x00;
constexpr unsigned kFrameMesh = 0x48;
constexpr unsigned kFrameSibling = 0x50;
constexpr unsigned kFrameChild = 0x58;
// The engine's mesh, which a frame's pMeshContainer points at: its name, then its
// ID3DXMesh at +0x10. It is not a D3DXMESHCONTAINER: in MudRunner the dword at
// +0x08, where that has MeshData.Type, holds no D3DXMESHDATATYPE.
constexpr unsigned kContainerName = 0x00;
constexpr unsigned kContainerMesh = 0x10;
// The engine's: the player record holds its truck at +0x10, the truck its model
// at +0x10, and a bone record starts with its frame. The truck and the model
// are checked by their RTTI, and each bone's frame by its name; the rest of the
// layout is found in the code (combine::TruckLayout).
constexpr unsigned kPlayerTruck = 0x10;
constexpr unsigned kTruckModel = 0x10;
constexpr unsigned kBoneFrame = 0x00;
// More than any truck has, so a size read from a moved layout is refused.
constexpr std::uintptr_t kMostBones = 4096;
constexpr std::uint32_t kMostPaletteSlots = 256;
constexpr std::size_t kLongestName = 256;
// Deeper than any truck's frame tree, and shallow enough for the render thread's stack.
constexpr int kDeepestFrame = 128;

const char* const kMirrorBones[] = {"BoneMirrorLeft_cdt", "BoneMirrorRight_cdt"};
// Smaller than any truck's mirror glass, bigger than its reflectors and lamps.
constexpr float kMinGlassArea = 0.01f;
// The truck's model space has +x forward.
constexpr Vec3 kModelRear = {-1.0f, 0.0f, 0.0f};

// The ID3DXBaseMesh methods used here, in vtable order.
struct XMesh;
struct XMeshVtbl {
    void* QueryInterface;
    void* AddRef;
    void* Release;
    void* DrawSubset;
    DWORD(STDMETHODCALLTYPE* GetNumFaces)(XMesh*);
    DWORD(STDMETHODCALLTYPE* GetNumVertices)(XMesh*);
    void* GetFVF;
    HRESULT(STDMETHODCALLTYPE* GetDeclaration)(XMesh*, D3DVERTEXELEMENT9*);
    DWORD(STDMETHODCALLTYPE* GetNumBytesPerVertex)(XMesh*);
    DWORD(STDMETHODCALLTYPE* GetOptions)(XMesh*);
    void* GetDevice;
    void* CloneMeshFVF;
    void* CloneMesh;
    void* GetVertexBuffer;
    void* GetIndexBuffer;
    HRESULT(STDMETHODCALLTYPE* LockVertexBuffer)(XMesh*, DWORD, void**);
    HRESULT(STDMETHODCALLTYPE* UnlockVertexBuffer)(XMesh*);
    HRESULT(STDMETHODCALLTYPE* LockIndexBuffer)(XMesh*, DWORD, void**);
    HRESULT(STDMETHODCALLTYPE* UnlockIndexBuffer)(XMesh*);
};
struct XMesh {
    const XMeshVtbl* lpVtbl;
};
constexpr DWORD kMesh32Bit = 0x001;
constexpr int kSlotTexcoord = 5;
constexpr int kWeightTexcoord = 4;
constexpr int kInfluences = 4;
constexpr int kMaxDeclElements = 65;

// A read of the game's memory the walk depends on failed, so the layout is not
// the one discovery found: the mirrors are refused, and nothing else.
class Refused : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

std::string Hex(std::uintptr_t a) {
    char text[24];
    std::snprintf(text, sizeof text, "0x%llx", static_cast<unsigned long long>(a));
    return text;
}

template <typename T>
T Read(std::uintptr_t a, const char* what) {
    T v;
    if (!ReadGameValue(a, v)) throw Refused(std::string(what) + " does not read at " + Hex(a));
    return v;
}

// A NUL-terminated name, read up to a page's end at a time so a moved layout cannot fault.
std::string ReadName(std::uintptr_t p, const char* what) {
    std::string out;
    if (p == 0) return out;
    char chunk[kLongestName];
    while (out.size() < kLongestName) {
        const std::uintptr_t at = p + out.size();
        const std::size_t n = (std::min)(kLongestName - out.size(), static_cast<std::size_t>(0x1000 - (at & 0xfff)));
        SIZE_T copied = 0;
        if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(at), chunk, n, &copied) || copied != n)
            throw Refused(std::string(what) + " does not read at " + Hex(at));
        if (const void* nul = std::memchr(chunk, 0, n)) return out.append(chunk, static_cast<const char*>(nul) - chunk);
        out.append(chunk, n);
    }
    throw Refused(std::string(what) + " at " + Hex(p) + " runs past " + std::to_string(kLongestName) + " bytes");
}

// The engine's truck meshes carry each vertex's skin palette slots as four
// bytes in TEXCOORD5 and their weights as four normalised bytes in TEXCOORD4,
// the heaviest first. A mirror's glass is not rigid on the mirror bone: on the
// ZIL-130 each glass vertex is 0.70 the mirror bone and 0.30 another.
struct SkinReader {
    const D3DVERTEXELEMENT9* position = nullptr;
    const D3DVERTEXELEMENT9* slots = nullptr;
    const D3DVERTEXELEMENT9* weights = nullptr;

    int Slot(const std::uint8_t* v) const { return v[slots->Offset]; }
    int SlotAt(const std::uint8_t* v, int k) const { return v[slots->Offset + k]; }
    float WeightAt(const std::uint8_t* v, int k) const { return v[weights->Offset + k] / 255.0f; }

    bool Bind(const D3DVERTEXELEMENT9* decl) {
        for (int i = 0; i < kMaxDeclElements && decl[i].Stream != 0xFF; ++i) {
            const D3DVERTEXELEMENT9& e = decl[i];
            if (e.Stream != 0) continue;
            if (e.Usage == D3DDECLUSAGE_POSITION && e.UsageIndex == 0) position = &e;
            if (e.Usage == D3DDECLUSAGE_TEXCOORD && e.UsageIndex == kSlotTexcoord) slots = &e;
            if (e.Usage == D3DDECLUSAGE_TEXCOORD && e.UsageIndex == kWeightTexcoord) weights = &e;
        }
        return position != nullptr && position->Type == D3DDECLTYPE_FLOAT3 && slots != nullptr
               && slots->Type == D3DDECLTYPE_UBYTE4 && weights != nullptr
               && weights->Type == D3DDECLTYPE_UBYTE4N;
    }
};

// The triangles of `mesh` whose heaviest palette slot is `slot`, in that
// bone's frame, and for each of their vertices how the engine skins it.
bool BoneTriangles(XMesh* mesh, int slot, std::uint32_t slot_count, const std::uint16_t* palette,
                   const Mat4* inverse_binds, std::vector<Triangle>& out, std::vector<SkinnedVertex>& skinned) {
    const Mat4& inverse_bind = inverse_binds[slot];
    D3DVERTEXELEMENT9 decl[kMaxDeclElements];
    HRESULT hr = mesh->lpVtbl->GetDeclaration(mesh, decl);
    if (FAILED(hr)) {
        log::Line("mirrors: GetDeclaration failed (0x%08lx)", static_cast<unsigned long>(hr));
        return false;
    }
    SkinReader skin;
    if (!skin.Bind(decl)) {
        log::Line("mirrors: the truck mesh's vertices are not laid out as expected "
                  "(float3 position, ubyte4 TEXCOORD%d skin slots, ubyte4n TEXCOORD%d skin "
                  "weights); %lu bytes each:",
                  kSlotTexcoord, kWeightTexcoord, mesh->lpVtbl->GetNumBytesPerVertex(mesh));
        for (int i = 0; i < kMaxDeclElements && decl[i].Stream != 0xFF; ++i) {
            log::Line("mirrors:   stream %u offset %u type %u usage %u index %u", decl[i].Stream,
                      decl[i].Offset, decl[i].Type, decl[i].Usage, decl[i].UsageIndex);
        }
        return false;
    }
    const DWORD stride = mesh->lpVtbl->GetNumBytesPerVertex(mesh);
    const DWORD faces = mesh->lpVtbl->GetNumFaces(mesh);
    const DWORD vertex_count = mesh->lpVtbl->GetNumVertices(mesh);
    const bool wide = (mesh->lpVtbl->GetOptions(mesh) & kMesh32Bit) != 0;

    void* vb = nullptr;
    hr = mesh->lpVtbl->LockVertexBuffer(mesh, D3DLOCK_READONLY, &vb);
    if (FAILED(hr)) {
        log::Line("mirrors: the truck mesh's vertex buffer would not lock (0x%08lx)",
                  static_cast<unsigned long>(hr));
        return false;
    }
    void* ib = nullptr;
    hr = mesh->lpVtbl->LockIndexBuffer(mesh, D3DLOCK_READONLY, &ib);
    if (FAILED(hr)) {
        mesh->lpVtbl->UnlockVertexBuffer(mesh);
        log::Line("mirrors: the truck mesh's index buffer would not lock (0x%08lx)",
                  static_cast<unsigned long>(hr));
        return false;
    }

    const auto* verts = static_cast<const std::uint8_t*>(vb);
    auto index = [&](DWORD i) -> DWORD {
        return wide ? static_cast<const std::uint32_t*>(ib)[i] : static_cast<const std::uint16_t*>(ib)[i];
    };
    auto position = [&](DWORD vi) {
        Vec3 p;
        std::memcpy(&p, verts + vi * stride + skin.position->Offset, sizeof p);
        return p;
    };
    auto local = [&](DWORD vi) { return TransformPoint(position(vi), inverse_bind); };
    bool palette_ok = true;
    auto skin_of = [&](DWORD vi) {
        const std::uint8_t* v = verts + vi * stride;
        SkinnedVertex s{};
        for (int k = 0; k < kInfluences; ++k) {
            const float w = skin.WeightAt(v, k);
            if (w <= 0.0f) continue;
            const int at = skin.SlotAt(v, k);
            if (static_cast<std::uint32_t>(at) >= slot_count) {
                palette_ok = false;
                continue;
            }
            s.bone[s.count] = palette[at];
            s.weight[s.count] = w;
            s.local[s.count] = TransformPoint(position(vi), inverse_binds[at]);
            ++s.count;
        }
        return s;
    };
    for (DWORD f = 0; f < faces; ++f) {
        const DWORD i0 = index(3 * f), i1 = index(3 * f + 1), i2 = index(3 * f + 2);
        if (i0 >= vertex_count || i1 >= vertex_count || i2 >= vertex_count) continue;
        if (skin.Slot(verts + i0 * stride) != slot || skin.Slot(verts + i1 * stride) != slot
            || skin.Slot(verts + i2 * stride) != slot) {
            continue;
        }
        out.push_back({local(i0), local(i1), local(i2)});
        skinned.push_back(skin_of(i0));
        skinned.push_back(skin_of(i1));
        skinned.push_back(skin_of(i2));
    }
    mesh->lpVtbl->UnlockIndexBuffer(mesh);
    mesh->lpVtbl->UnlockVertexBuffer(mesh);
    if (!palette_ok) {
        log::Line("mirrors: a truck mesh vertex names a skin palette slot past the palette's %u", slot_count);
        return false;
    }
    return true;
}

TruckLayout g_layout{};
std::uintptr_t g_module = 0;
std::uintptr_t g_module_end = 0;
std::uintptr_t g_d3dx = 0;
bool g_refused = false;
// The truck and model last checked by their RTTI.
std::uintptr_t g_checked_truck = 0;
std::uintptr_t g_checked_model = 0;

// Whether `object`'s class is `type` or derives from it, by the MSVC RTTI its
// vtable is headed by: the complete object locator, its hierarchy, its bases.
bool IsA(std::uintptr_t object, unsigned type) {
    const auto vtable = Read<std::uintptr_t>(object, "an object's vtable");
    const auto locator = Read<std::uintptr_t>(vtable - 8, "a vtable's object locator");
    if (locator < g_module || locator + 24 > g_module_end) return false;
    if (Read<std::uint32_t>(locator, "an object locator") != 1
        || g_module + Read<std::uint32_t>(locator + 20, "an object locator") != locator) {
        return false;
    }
    const std::uintptr_t hierarchy = g_module + Read<std::uint32_t>(locator + 16, "an object locator");
    const auto count = Read<std::uint32_t>(hierarchy + 8, "a class hierarchy");
    const std::uintptr_t bases = g_module + Read<std::uint32_t>(hierarchy + 12, "a class hierarchy");
    if (count > 64) return false;
    for (std::uint32_t k = 0; k < count; ++k) {
        const std::uintptr_t base = g_module + Read<std::uint32_t>(bases + 4 * k, "a class's bases");
        if (Read<std::uint32_t>(base, "a base class descriptor") == type) return true;
    }
    return false;
}

// Bone `index` of the model whose bone records start at `bones`.
std::uintptr_t BoneAt(std::uintptr_t bones, int index) {
    return bones + static_cast<std::uintptr_t>(index) * g_layout.boneStride;
}

// Read in place: the bone records are checked readable each frame.
Mat4 WorldAt(std::uintptr_t bone) {
    Mat4 m;
    std::memcpy(&m, reinterpret_cast<const void*>(bone + g_layout.boneWorld), sizeof m);
    return m;
}
std::uintptr_t FrameAt(std::uintptr_t bone) {
    std::uintptr_t frame;
    std::memcpy(&frame, reinterpret_cast<const void*>(bone + kBoneFrame), sizeof frame);
    return frame;
}

std::string FrameName(std::uintptr_t frame) {
    return ReadName(Read<std::uintptr_t>(frame + kFrameName, "a frame's name"), "a frame's name");
}

void CountFrame(std::size_t& frames, int depth) {
    if (++frames > kMostBones) throw Refused("the truck's frame tree has more than " + std::to_string(kMostBones) + " frames");
    if (depth > kDeepestFrame) throw Refused("the truck's frame tree is deeper than " + std::to_string(kDeepestFrame) + " frames");
}

// The mesh containers in the frame tree from `frame`, but the collision ones
// ("cdt...").
void CollectMeshes(std::uintptr_t frame, std::vector<std::uintptr_t>& out, std::size_t& frames, int depth) {
    for (; frame != 0; frame = Read<std::uintptr_t>(frame + kFrameSibling, "a frame's sibling")) {
        CountFrame(frames, depth);
        const auto mesh = Read<std::uintptr_t>(frame + kFrameMesh, "a frame's mesh container");
        if (mesh != 0
            && ReadName(Read<std::uintptr_t>(mesh + kContainerName, "a mesh container's name"), "a mesh container's name")
                       .rfind("cdt", 0) != 0) {
            out.push_back(mesh);
        }
        CollectMeshes(Read<std::uintptr_t>(frame + kFrameChild, "a frame's first child"), out, frames, depth + 1);
    }
}

// The ID3DXMesh of the engine's mesh `mesh`, or null for none. Its vtable must
// be in d3dx9_43.dll before any method of it is called.
XMesh* D3dxMesh(std::uintptr_t mesh) {
    const auto d3dx = Read<std::uintptr_t>(mesh + kContainerMesh, "a mesh container's mesh");
    if (d3dx == 0) return nullptr;
    const auto vtable = Read<std::uintptr_t>(d3dx, "a mesh's vtable");
    MEMORY_BASIC_INFORMATION region{};
    if (VirtualQuery(reinterpret_cast<const void*>(vtable), &region, sizeof region) == 0
        || reinterpret_cast<std::uintptr_t>(region.AllocationBase) != g_d3dx) {
        throw Refused("a mesh container's mesh at " + Hex(d3dx) + " is not a d3dx9_43.dll mesh");
    }
    return reinterpret_cast<XMesh*>(d3dx);
}

// The glass skinned onto bone `bone` of the model whose frame tree starts at
// `root`, in the bone's frame, and how the engine skins each of its vertices,
// three to a triangle.
bool FindBoneGlass(std::uintptr_t root, int bone, Glass& out, std::vector<SkinnedVertex>& skin) {
    std::vector<std::uintptr_t> meshes;
    std::size_t frames = 0;
    CollectMeshes(root, meshes, frames, 0);
    std::vector<Triangle> triangles;
    std::vector<SkinnedVertex> skinned;
    Vec3 rear = {0, 0, 0};
    for (std::uintptr_t mesh : meshes) {
        const auto count = Read<std::uint32_t>(mesh + g_layout.meshPaletteSize, "a mesh's palette size");
        const auto palette_at = Read<std::uintptr_t>(mesh + g_layout.meshPalette, "a mesh's palette");
        const auto inverse_at = Read<std::uintptr_t>(mesh + g_layout.meshInverseBinds, "a mesh's inverse binds");
        XMesh* d3dx = D3dxMesh(mesh);
        if (count == 0 || d3dx == nullptr || palette_at == 0 || inverse_at == 0) continue;
        if (count > kMostPaletteSlots || !cameraunlock::memory::RangeReadable(palette_at, count * sizeof(std::uint16_t))
            || !cameraunlock::memory::RangeReadable(inverse_at, count * sizeof(Mat4))) {
            throw Refused("a mesh's palette of " + std::to_string(count) + " slots does not read at " + Hex(palette_at)
                          + " and " + Hex(inverse_at));
        }
        const auto* palette = reinterpret_cast<const std::uint16_t*>(palette_at);
        const auto* inverse_bind = reinterpret_cast<const Mat4*>(inverse_at);
        for (std::uint32_t slot = 0; slot < count; ++slot) {
            if (palette[slot] != bone) continue;
            if (!BoneTriangles(d3dx, static_cast<int>(slot), count, palette, inverse_bind, triangles, skinned)) {
                return false;
            }
            rear = RotateDirection(kModelRear, inverse_bind[slot]);
        }
    }
    if (triangles.empty() || !FindGlass(triangles, rear, kMinGlassArea, out)) return false;
    skin.clear();
    for (size_t t : out.sources) {
        for (int v = 0; v < 3; ++v) skin.push_back(skinned[3 * t + v]);
    }
    return true;
}

// The frame whose children include `target`, searching the sibling list that
// starts at `frame`, whose parent is `parent`. 0 when `target` is not in it.
std::uintptr_t ParentFrame(std::uintptr_t frame, std::uintptr_t parent, std::uintptr_t target, std::size_t& frames, int depth) {
    for (; frame != 0; frame = Read<std::uintptr_t>(frame + kFrameSibling, "a frame's sibling")) {
        CountFrame(frames, depth);
        if (frame == target) return parent;
        const std::uintptr_t found =
            ParentFrame(Read<std::uintptr_t>(frame + kFrameChild, "a frame's first child"), frame, target, frames, depth + 1);
        if (found != 0) return found;
    }
    return 0;
}

struct CachedGlass {
    bool found;
    Glass glass;
    std::vector<SkinnedVertex> skin;
    // The index of the bone the mirror bone hangs from.
    int mount;
};
// What the mirrors need of one mesh file: its mirror bones, each with its glass.
// Keyed by the model's root frame, which belongs to the loaded mesh file and is
// shared by every truck built from it.
struct TruckModel {
    int bones;
    std::vector<std::pair<int, CachedGlass>> mirrors;
};
std::map<std::uintptr_t, TruckModel> g_models;

// Finds the glass on bone `b` of the `count` bones at `bones`, whose model's
// frame tree starts at `root`, and the bone it hangs from, saying in the log
// what it found or why it found none.
CachedGlass LoadGlass(std::uintptr_t root, std::uintptr_t bones, int count, int b, const std::string& name) {
    CachedGlass c{};
    c.found = FindBoneGlass(root, b, c.glass, c.skin);
    if (!c.found) {
        log::Line("mirrors: %s: no glass found on this truck", name.c_str());
        return c;
    }
    log::Line("mirrors: %s: glass of %zu triangles, %.3f m2, centre (%.3f %.3f %.3f), "
              "facing (%.2f %.2f %.2f) in the bone's frame",
              name.c_str(), c.glass.triangles.size(), c.glass.area, c.glass.centre.x, c.glass.centre.y,
              c.glass.centre.z, c.glass.plane.n.x, c.glass.plane.n.y, c.glass.plane.n.z);
    for (const SkinnedVertex& s : c.skin) {
        for (int k = 0; k < s.count; ++k) {
            if (s.bone[k] >= count) {
                log::Line("mirrors: %s: its glass is skinned to bone %d of %d", name.c_str(), s.bone[k], count);
                c.found = false;
            }
        }
    }
    if (c.found) {
        const SkinnedVertex& s = c.skin.front();
        for (int k = 0; k < s.count; ++k)
            log::Line("mirrors: %s: its glass is %.2f %s", name.c_str(), s.weight[k],
                      FrameName(FrameAt(BoneAt(bones, s.bone[k]))).c_str());
    }
    std::size_t frames = 0;
    const std::uintptr_t parent = ParentFrame(root, 0, FrameAt(BoneAt(bones, b)), frames, 0);
    c.mount = -1;
    for (int p = 0; p < count && parent != 0; ++p) {
        if (FrameAt(BoneAt(bones, p)) == parent) c.mount = p;
    }
    if (c.mount < 0) {
        log::Line("mirrors: %s: the bone it hangs from was not found", name.c_str());
        c.found = false;
    } else {
        log::Line("mirrors: %s hangs from %s", name.c_str(), FrameName(parent).c_str());
    }
    return c;
}

// The mirror bones of the model whose `count` bone records start at `bones`,
// each with its glass. Every bone has a frame and some frame a name, or the
// records are not laid out as discovery found them.
TruckModel LoadModel(std::uintptr_t root, std::uintptr_t bones, int count) {
    TruckModel m{count, {}};
    bool named = false;
    for (int b = 0; b < count; ++b) {
        const std::uintptr_t frame = FrameAt(BoneAt(bones, b));
        if (frame == 0) throw Refused("bone " + std::to_string(b) + " of the truck has no frame");
        const std::string name = FrameName(frame);
        named = named || !name.empty();
        if (name != kMirrorBones[0] && name != kMirrorBones[1]) continue;
        m.mirrors.emplace_back(b, LoadGlass(root, bones, count, b, name));
    }
    if (!named) throw Refused("none of the truck's " + std::to_string(count) + " bones' frames has a name");
    return m;
}

// The glass of `bone` as the engine draws it this frame: each vertex skinned
// from the bones' world matrices, and its area-weighted centre and facing.
WorldGlass PlaceGlass(std::uintptr_t bones, std::uintptr_t bone, const CachedGlass& cached) {
    WorldGlass w;
    w.vertices.reserve(cached.skin.size());
    for (const SkinnedVertex& s : cached.skin) {
        Vec3 p = {0, 0, 0};
        for (int k = 0; k < s.count; ++k) {
            const Mat4 world = WorldAt(BoneAt(bones, s.bone[k]));
            p = Add(p, Scale(TransformPoint(s.local[k], world), s.weight[k]));
        }
        w.vertices.push_back(p);
    }
    Vec3 twice_area = {0, 0, 0};
    Vec3 weighted = {0, 0, 0};
    float total = 0.0f;
    for (size_t v = 0; v + 2 < w.vertices.size(); v += 3) {
        const Vec3 n = Cross(Sub(w.vertices[v + 1], w.vertices[v]), Sub(w.vertices[v + 2], w.vertices[v]));
        const float a = Length(n);
        twice_area = Add(twice_area, n);
        weighted = Add(weighted, Scale(Add(Add(w.vertices[v], w.vertices[v + 1]), w.vertices[v + 2]), a / 3.0f));
        total += a;
    }
    w.centre = Scale(weighted, 1.0f / total);
    w.bone = bone;
    w.mount = WorldAt(BoneAt(bones, cached.mount));
    w.plane = PlaneFromPointNormal(w.centre, Normalize(twice_area));
    return w;
}

std::vector<WorldGlass> Mirrors(std::uintptr_t player_slot) {
    std::vector<WorldGlass> out;
    const auto player = Read<std::uintptr_t>(player_slot, "the player record");
    if (player == 0) return out;
    const auto truck = Read<std::uintptr_t>(player + kPlayerTruck, "the player's truck");
    if (truck == 0) return out;
    const auto model = Read<std::uintptr_t>(truck + kTruckModel, "the truck's model");
    if (model == 0) return out;
    if (truck != g_checked_truck || model != g_checked_model) {
        if (!IsA(truck, g_layout.truckType)) throw Refused("the player record's truck at " + Hex(truck) + " is not a combine::TRUCK");
        if (!IsA(model, g_layout.modelType)) throw Refused("the truck's model at " + Hex(model) + " is not a combine::MODEL");
        g_checked_truck = truck;
        g_checked_model = model;
    }
    const auto begin = Read<std::uintptr_t>(model + g_layout.modelBones, "the model's bones");
    const auto end = Read<std::uintptr_t>(model + g_layout.modelBones + 8, "the model's bones");
    if (begin == 0 || end <= begin) return out;
    if ((end - begin) % g_layout.boneStride != 0 || (end - begin) / g_layout.boneStride > kMostBones
        || !cameraunlock::memory::RangeWritable(begin, end - begin)) {
        throw Refused("the model's bones from " + Hex(begin) + " to " + Hex(end) + " are not whole writable records");
    }
    const int bones = static_cast<int>((end - begin) / g_layout.boneStride);
    const std::uintptr_t root = FrameAt(begin);
    auto it = g_models.find(root);
    if (it == g_models.end() || it->second.bones != bones) {
        g_models.erase(root);
        it = g_models.emplace(root, LoadModel(root, begin, bones)).first;
    }
    for (const auto& [b, glass] : it->second.mirrors) {
        if (glass.found) out.push_back(PlaceGlass(begin, BoneAt(begin, b), glass));
    }
    return out;
}

}  // namespace

void SetTruckLayout(const TruckLayout& layout, std::uintptr_t module) {
    g_layout = layout;
    g_module = module;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(module);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(module + dos->e_lfanew);
    g_module_end = module + nt->OptionalHeader.SizeOfImage;
    g_d3dx = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(L"d3dx9_43.dll"));
}

std::vector<WorldGlass> PlayerMirrors(std::uintptr_t player_slot) {
    if (g_refused) return {};
    try {
        return Mirrors(player_slot);
    } catch (const Refused& why) {
        g_refused = true;
        feature::Off("mirrors", std::string(why.what()) + ", so the truck is not laid out as discovery found it");
        return {};
    }
}

HiddenBones HideMirrorBones(const std::vector<WorldGlass>& mirrors) {
    HiddenBones hidden;
    for (const WorldGlass& m : mirrors) {
        Mat4 world = WorldAt(m.bone);
        hidden.bones.push_back(m.bone);
        hidden.worlds.push_back(world);
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 3; ++c) world.m[r][c] = 0.0f;
        }
        std::memcpy(reinterpret_cast<void*>(m.bone + g_layout.boneWorld), &world, sizeof world);
    }
    return hidden;
}

void RestoreMirrorBones(const HiddenBones& hidden) {
    for (size_t i = 0; i < hidden.bones.size(); ++i) {
        std::memcpy(reinterpret_cast<void*>(hidden.bones[i] + g_layout.boneWorld), &hidden.worlds[i], sizeof(Mat4));
    }
}

}  // namespace uht::saber::combine::mirror
