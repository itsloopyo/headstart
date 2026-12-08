// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery.h"

#include <algorithm>
#include <cstdio>
#include <initializer_list>
#include <set>

#include "code_reading.h"

namespace uht::hpl3 {
namespace {

std::string Hex(std::uintptr_t v) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "0x%llx", static_cast<unsigned long long>(v));
    return buf;
}

// " 0x709 0x70a": each value with a space before it.
std::string HexList(const std::vector<std::uint32_t>& values) {
    std::string s;
    for (const std::uint32_t v : values) s += " " + Hex(v);
    return s;
}

// Discover's steps, in the order it takes them. A required step returns why it
// failed, empty when it found all it needs. An optional one finds its set whole
// or zeroes it, and says why in the Discovery's ...Missing.
class Steps {
public:
    Steps(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code, const Registry& registry,
          std::vector<std::string>& notes)
        : mem_(mem), module_(module), code_(code), registry_(registry), notes_(notes) {}

    std::string Camera();
    std::string ViewCameras();
    std::string Calls();
    std::string RenderViewport();
    void Hud();
    void Gui();
    void Lights();
    void Body();

    const Discovery& Found() const { return d_; }

private:
    // One function of a set that is found whole or not at all; its declaration
    // must hold `declHas`, since the calls and detours depend on its types.
    struct Wanted {
        const char* owner;
        const char* name;
        const char* declHas;
        std::uintptr_t* into;
    };

    // The registered function, or 0 with why_ set.
    std::uintptr_t Find(const char* owner, const char* name) {
        const Registration* r = registry_.Find(owner, name, why_);
        return r ? r->function : 0;
    }
    // The registered function when its declaration holds `declHas`; 0 with why_ set otherwise.
    std::uintptr_t Declared(const char* owner, const char* name, const char* declHas) {
        const Registration* r = registry_.Find(owner, name, why_);
        if (r && r->function && r->decl.find(declHas) != std::string::npos) return r->function;
        if (r) why_ = std::string(owner) + "::" + name + " is registered as '" + r->decl + "'";
        return 0;
    }
    // Every one of `set` into its field, or, with every field zeroed, why not.
    std::string AllOf(std::initializer_list<Wanted> set);
    std::string FindLights();
    std::string FindBody();
    void Note(const std::string& what, std::uintptr_t fn) { notes_.push_back(what + " at RVA " + Hex(fn - module_.base)); }

    const cameraunlock::memory::Memory& mem_;
    const cameraunlock::memory::ModuleMap& module_;
    const cameraunlock::memory::CodeMap& code_;
    const Registry& registry_;
    std::vector<std::string>& notes_;
    Discovery d_;
    std::string why_;
};

std::string Steps::Camera() {
    CameraLayout& camera = d_.camera;
    struct Field {
        const char* name;
        std::optional<std::uint32_t> (*read)(const cameraunlock::memory::Memory&, std::uintptr_t);
        std::uint32_t* into;
    };
    const Field fields[] = {
        {"GetPosition", AddressGetterOffset, &camera.position},
        {"GetPitch", FloatGetterOffset, &camera.pitch},
        {"GetYaw", FloatGetterOffset, &camera.yaw},
        {"GetRoll", FloatGetterOffset, &camera.roll},
        {"GetFOV", FloatGetterOffset, &camera.fov},
        {"GetAspect", FloatGetterOffset, &camera.aspect},
        {"GetRotationMatrix", AddressGetterOffset, &camera.rotationMatrix},
    };
    std::string layout;
    for (const Field& f : fields) {
        const std::uintptr_t fn = Find("cCamera", f.name);
        if (!fn) return why_;
        const auto off = f.read(mem_, fn);
        if (!off) return std::string("cCamera::") + f.name + " at RVA " + Hex(fn - module_.base) + " is not a plain accessor";
        *f.into = *off;
        layout += std::string(layout.empty() ? "" : ", ") + f.name + " +" + Hex(*off);
    }
    {
        const std::uintptr_t fn = Find("cCamera", "GetRotateMode");
        if (!fn) return why_;
        const auto off = IntGetterOffset(mem_, Forwarded(mem_, module_, fn));
        if (!off) return "cCamera::GetRotateMode at RVA " + Hex(fn - module_.base) + " is not a plain accessor";
        const auto matrix = registry_.Api().EnumValue("eCameraRotateMode", "eCameraRotateMode_Matrix");
        if (!matrix) return "the game's script API listing has no eCameraRotateMode_Matrix";
        camera.rotateMode = *off;
        camera.rotateModeMatrix = static_cast<std::int32_t>(*matrix);
        layout += ", GetRotateMode +" + Hex(*off) + " (matrix " + std::to_string(*matrix) + ")";
    }
    // The angle and position setters raise the view, rotation and frustum
    // bytes between them; the matrix setter its own set.
    for (const char* setter : {"SetRoll", "SetPosition"}) {
        const std::uintptr_t fn = Find("cCamera", setter);
        if (!fn) return why_;
        for (const std::uint32_t b : RaisedBytes(mem_, fn))
            if (std::find(camera.poseDirty.begin(), camera.poseDirty.end(), b) == camera.poseDirty.end())
                camera.poseDirty.push_back(b);
    }
    {
        const std::uintptr_t fn = Find("cCamera", "SetRotationMatrix");
        if (!fn) return why_;
        camera.matrixDirty = RaisedBytes(mem_, fn);
    }
    if (camera.poseDirty.empty() || camera.matrixDirty.empty())
        return "cCamera's setters raise no rebuild bytes the backend recognises";
    // GameFov only: a build without the setter still tracks.
    if (const Registration* r = registry_.Find("cCamera", "SetFOV", why_); !r) {
        notes_.push_back("cCamera::SetFOV is not registered (" + why_ + "), so GameFov is not drawn");
    } else {
        camera.fovDirty = RaisedBytes(mem_, r->function);
        notes_.push_back(camera.fovDirty.empty()
                             ? std::string("cCamera::SetFOV raises no rebuild byte the backend recognises, so GameFov is not drawn")
                             : "cCamera::SetFOV raises" + HexList(camera.fovDirty) + " (GameFov)");
    }
    std::sort(camera.poseDirty.begin(), camera.poseDirty.end());
    notes_.push_back("cCamera: " + layout + "; rebuild bytes" + HexList(camera.poseDirty) + " (pose)," +
                     HexList(camera.matrixDirty) + " (matrix)");
    return {};
}

std::string Steps::ViewCameras() {
    const auto camera = [&](const char* owner, std::uint32_t& into) -> std::string {
        const std::uintptr_t fn = Find(owner, "GetCamera");
        if (!fn) return why_;
        const auto off = PointerGetterOffset(mem_, fn);
        if (!off) return std::string(owner) + "::GetCamera is not a plain accessor";
        into = *off;
        return {};
    };
    if (std::string failed = camera("cViewport", d_.viewportCamera); !failed.empty()) return failed;
    if (std::string failed = camera("cLuxPlayer", d_.playerCamera); !failed.empty()) return failed;
    notes_.push_back("cViewport::GetCamera +" + Hex(d_.viewportCamera) + ", cLuxPlayer::GetCamera +" +
                     Hex(d_.playerCamera));
    return {};
}

std::string Steps::Calls() {
    struct Call {
        const char* owner;
        const char* name;
        std::uintptr_t* into;
    };
    const Call calls[] = {
        {"cLux", "GetPlayer", &d_.getPlayer},
        {"cLuxPlayer", "IsActive", &d_.playerIsActive},
        {"cLux", "GetGamePaused", &d_.getGamePaused},
        {"cLux", "GetViewport", &d_.getViewport},
        {"cLux", "GetCurrentMap", &d_.getCurrentMap},
        {"cLux", "GetClosestBody", &d_.closestBody},
    };
    for (const Call& c : calls) {
        *c.into = Find(c.owner, c.name);
        if (!*c.into) return why_;
        Note(std::string(c.owner) + "::" + c.name, *c.into);
    }
    return {};
}

std::string Steps::RenderViewport() {
    // cScene::RenderViewport opens by asking the viewport's camera for its
    // extended frustum, and is the only function that calls that directly.
    const std::uintptr_t extFrustum = Find("cCamera", "GetExtendedFrustum");
    if (!extFrustum) return why_;
    std::set<std::uintptr_t> callers;
    for (const std::uintptr_t site : CallersOf(mem_, module_, extFrustum))
        if (const std::uintptr_t root = code_.RootOf(site)) callers.insert(root);
    if (callers.size() != 1)
        return "cCamera::GetExtendedFrustum has " + std::to_string(callers.size()) +
               " direct callers; the render hook needs exactly one";
    d_.renderViewport = *callers.begin();
    // It must take the camera out of its viewport argument at the offset
    // cViewport::GetCamera reads, into rcx for the call (the Bunker) or into a
    // register it keeps (SOMA's r13).
    bool readsViewportCamera = false;
    for (const code::Insn& i : code::Head(mem_, d_.renderViewport, 40)) {
        const hde64s& h = i.h;
        if (h.opcode == 0x8B && h.rex_w && (h.flags & F_MODRM) && h.modrm_mod != 0 && h.modrm_mod != 3 &&
            h.modrm_rm != 4 && code::Displacement(h) == d_.viewportCamera)
            readsViewportCamera = true;
        if (h.opcode == 0xE8) break;
    }
    if (!readsViewportCamera)
        return "the caller of cCamera::GetExtendedFrustum at RVA " + Hex(d_.renderViewport - module_.base) +
               " does not read the viewport's camera before calling it";
    Note("cScene::RenderViewport", d_.renderViewport);
    return {};
}

std::string Steps::AllOf(std::initializer_list<Wanted> set) {
    std::string missing;
    for (const Wanted& w : set) {
        const Registration* r = registry_.Find(w.owner, w.name, why_);
        if (!r || !r->function) {
            missing = r ? std::string(w.owner) + "::" + w.name + " has no native function paired" : why_;
        } else if (r->decl.find(w.declHas) == std::string::npos) {
            missing = std::string(w.owner) + "::" + w.name + " is registered as '" + r->decl + "'";
        } else {
            *w.into = r->function;
            continue;
        }
        for (const Wanted& z : set) *z.into = 0;
        break;
    }
    return missing;
}

void Steps::Hud() {
    d_.hudMissing = AllOf({
        {"cImGui", "DrawGfx", "DrawGfx(const cImGuiGfx", &d_.drawGfx},
        {"cImGuiGfx", "GetFile", "const tString& GetFile(", &d_.gfxFile},
        {"cLux", "GetHudVirtualSize", "const cVector2f& GetHudVirtualSize(", &d_.hudVirtualSize},
    });
    if (!d_.hudMissing.empty()) {
        notes_.push_back("no crosshair hook: " + d_.hudMissing);
        return;
    }
    Note("cImGui::DrawGfx", d_.drawGfx);
    Note("cImGuiGfx::GetFile", d_.gfxFile);
    Note("cLux::GetHudVirtualSize", d_.hudVirtualSize);
}

void Steps::Gui() {
    d_.guiMissing = AllOf({
        {"cGuiSet", "DrawGfx", "DrawGfx(cGuiGfxElement@ apGfx, const cVector3f &in avPos)", &d_.guiDrawGfx},
        {"cGuiGfxElement", "GetImageSize", "const cVector2f& GetImageSize(", &d_.guiImageSize},
        {"cLux", "GetGameHudSet", "cGuiSet@ GetGameHudSet(", &d_.gameHudSet},
        {"cLux", "GetHudVirtualCenterSize", "const cVector2f& GetHudVirtualCenterSize(", &d_.hudCenterSize},
    });
    if (!d_.guiMissing.empty()) {
        notes_.push_back("no GUI crosshair hook: " + d_.guiMissing);
        return;
    }
    Note("cGuiSet::DrawGfx", d_.guiDrawGfx);
    Note("cGuiGfxElement::GetImageSize", d_.guiImageSize);
    Note("cLux::GetGameHudSet", d_.gameHudSet);
    Note("cLux::GetHudVirtualCenterSize", d_.hudCenterSize);
}

std::string Steps::FindLights() {
    const std::uintptr_t getWorld = Declared("cLuxMap", "GetWorld", "cWorld@ GetWorld(");
    if (!getWorld) return why_;
    const auto world = PointerGetterOffset(mem_, getWorld);
    if (!world) return "cLuxMap::GetWorld is not a plain accessor";
    const std::uintptr_t iterator = Declared("cWorld", "GetLightIterator", "cLightListIterator@ GetLightIterator(");
    if (!iterator) return why_;
    const auto list = MemberAddressTaken(mem_, iterator);
    if (!list) return "cWorld::GetLightIterator takes no member list's address";
    const std::uintptr_t local = Declared("iLight", "GetLocalMatrix", "cMatrixf& GetLocalMatrix(");
    const std::uintptr_t worldMatrix = Declared("iLight", "GetWorldMatrix", "cMatrixf& GetWorldMatrix(");
    if (!local || !worldMatrix) return why_;
    const auto localOff = AddressGetterOffset(mem_, local);
    const auto worldOff = AddressGetterOffset(mem_, worldMatrix);
    if (!localOff || !worldOff) return "iLight's matrix getters are not plain accessors";
    d_.lightName = Declared("iLight", "GetName", "const tString& GetName(");
    d_.lightSetMatrix = Declared("iLight", "SetMatrix", "void SetMatrix(const cMatrixf");
    d_.lightSetWorldMatrix = Declared("iLight", "SetWorldMatrix", "void SetWorldMatrix(const cMatrixf");
    if (!d_.lightName || !d_.lightSetMatrix || !d_.lightSetWorldMatrix) return why_;
    d_.mapWorld = *world;
    d_.worldLights = *list;
    d_.lightLocalMatrix = *localOff;
    d_.lightWorldMatrix = *worldOff;
    return {};
}

void Steps::Lights() {
    d_.lightsMissing = FindLights();
    if (!d_.lightsMissing.empty()) {
        d_.mapWorld = d_.worldLights = d_.lightLocalMatrix = d_.lightWorldMatrix = 0;
        d_.lightName = d_.lightSetMatrix = d_.lightSetWorldMatrix = 0;
        notes_.push_back("no light follow: " + d_.lightsMissing);
        return;
    }
    Note("iLight::GetName", d_.lightName);
    Note("iLight::SetMatrix", d_.lightSetMatrix);
    Note("iLight::SetWorldMatrix", d_.lightSetWorldMatrix);
    notes_.push_back("lights: cLuxMap::GetWorld +" + Hex(d_.mapWorld) + ", cWorld's light list +" + Hex(d_.worldLights) +
                     ", iLight local matrix +" + Hex(d_.lightLocalMatrix) + ", world +" + Hex(d_.lightWorldMatrix));
}

std::string Steps::FindBody() {
    const std::uintptr_t byName = Declared("cLuxMap", "GetEntityByName", "GetEntityByName(const tString");
    if (!byName) return why_;
    const auto member = ObjectLastTarget(mem_, byName, 4);
    if (!member) return "cLuxMap::GetEntityByName is not the wrapper that hands its map on last";
    const auto any = registry_.Api().EnumValue("eLuxEntityType", "eLuxEntityType_LastEnum");
    if (!any) return "the game's script API listing has no eLuxEntityType_LastEnum";
    d_.meshEntity = Declared("iLuxEntity", "GetMeshEntity", "cMeshEntity@ GetMeshEntity(");
    d_.boneFromName = Declared("cMeshEntity", "GetBoneStateFromName", "cBoneState@ GetBoneStateFromName(const tString");
    d_.resetGraphics = Declared("cMeshEntity", "ResetGraphicsUpdated", "void ResetGraphicsUpdated(");
    if (!d_.meshEntity || !d_.boneFromName || !d_.resetGraphics) return why_;
    const std::uintptr_t local = Declared("cBoneState", "GetLocalMatrix", "cMatrixf& GetLocalMatrix(");
    const std::uintptr_t world = Declared("cBoneState", "GetWorldMatrix", "cMatrixf& GetWorldMatrix(");
    const std::uintptr_t parent = Declared("cBoneState", "GetParent", "cNode3D@ GetParent(");
    d_.boneSetMatrix = Declared("cBoneState", "SetMatrix", "bool abSetChildrenUpdated");
    if (!local || !world || !parent || !d_.boneSetMatrix) return why_;
    const auto localOff = AddressGetterOffset(mem_, local);
    const auto worldOff = AddressGetterOffset(mem_, world);
    const auto parentOff = PointerGetterOffset(mem_, parent);
    if (!localOff || !worldOff) return "cBoneState's matrix getters are not plain accessors";
    if (!parentOff) return "cBoneState::GetParent is not a plain accessor";
    d_.entityByName = *member;
    d_.entityTypeAny = static_cast<std::int32_t>(*any);
    d_.boneLocalMatrix = *localOff;
    d_.boneWorldMatrix = *worldOff;
    d_.boneParent = *parentOff;
    return {};
}

void Steps::Body() {
    d_.bodyMissing = FindBody();
    if (!d_.bodyMissing.empty()) {
        d_.entityByName = d_.meshEntity = d_.boneFromName = d_.resetGraphics = d_.boneSetMatrix = 0;
        d_.entityTypeAny = 0;
        d_.boneLocalMatrix = d_.boneWorldMatrix = d_.boneParent = 0;
        notes_.push_back("no body turn: " + d_.bodyMissing);
        return;
    }
    Note("cLuxMap::GetEntityByName's member function", d_.entityByName);
    Note("iLuxEntity::GetMeshEntity", d_.meshEntity);
    Note("cMeshEntity::GetBoneStateFromName", d_.boneFromName);
    Note("cBoneState::SetMatrix", d_.boneSetMatrix);
    notes_.push_back("body: eLuxEntityType_LastEnum " + std::to_string(d_.entityTypeAny) + ", cBoneState local matrix +" +
                     Hex(d_.boneLocalMatrix) + ", world +" + Hex(d_.boneWorldMatrix) + ", parent +" + Hex(d_.boneParent));
}

}  // namespace

Result Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code, const Registry& registry) {
    Result result;
    Steps steps(mem, module, code, registry, result.notes);
    for (const auto required : {&Steps::Camera, &Steps::ViewCameras, &Steps::Calls, &Steps::RenderViewport}) {
        result.why = (steps.*required)();
        if (!result.why.empty()) return result;
    }
    steps.Hud();
    steps.Gui();
    steps.Lights();
    steps.Body();
    result.found = steps.Found();
    return result;
}

}  // namespace uht::hpl3
