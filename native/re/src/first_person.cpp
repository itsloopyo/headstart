// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "first_person.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <stdexcept>
#include <utility>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/re_engine/app_entries.h>

#include "clock.h"
#include "look.h"
#include "rt/rt.h"

namespace uht::re {
namespace {

namespace log = cameraunlock::logging;

// How deep under the player root a mesh to hide is looked for.
constexpr int kHideDepth = 4;

// How long the body's turn takes to come back on once the game has given the
// body back.
constexpr double kBodyEaseSeconds = 0.2;

// How often the scene's mirrors are looked for while the head is hidden, in
// frames.
constexpr int kMirrorScanFrames = 60;

using rt::Wide;

FirstPerson* g_firstPerson = nullptr;

// A hide name ending in * matches every name it starts.
bool Matches(const std::wstring& name, const std::string& wanted) {
    if (!wanted.empty() && wanted.back() == '*') return name.rfind(Wide(wanted.substr(0, wanted.size() - 1)), 0) == 0;
    return name == Wide(wanted);
}

using VecGetter = void* (*)(void* out, void* ctx, void* self);

// The joint and the root are read each frame; a skeleton freed under us (a
// scene change) no longer reads as a via.Joint and a via.Transform, so the view
// stays the game's that frame.
bool ReadPositions(VecGetter joint, VecGetter transform, void* ctx, void* jointObject, const rt::Type* jointType, void* root,
                   const rt::Type* rootType, float* jointAt, float* rootAt) {
    if (!rt::Scene::Is(jointObject, jointType) || !rt::Scene::IsA(root, rootType)) return false;
    joint(jointAt, ctx, jointObject);
    transform(rootAt, ctx, root);
    return true;
}

}  // namespace

FirstPerson::FirstPerson(Player& player, const profile::FirstPerson& section)
    : player_(&player), section_(section), on_(section.startOn) {
    getJoints_ = reinterpret_cast<Getter>(rt::MethodCode("via.Transform", "get_Joints", 0));
    jointName_ = reinterpret_cast<Getter>(rt::MethodCode("via.Joint", "get_Name", 0, "System.String"));
    jointPosition_ = reinterpret_cast<VecGetter>(rt::MethodCode("via.Joint", "get_Position", 0, "via.vec3"));
    transformPosition_ = reinterpret_cast<VecGetter>(rt::MethodCode("via.Transform", "get_Position", 0, "via.vec3"));
    child_ = reinterpret_cast<Getter>(rt::MethodCode("via.Transform", "get_Child", 0));
    next_ = reinterpret_cast<Getter>(rt::MethodCode("via.Transform", "get_Next", 0));
    gameObject_ = reinterpret_cast<Getter>(rt::MethodCode("via.Component", "get_GameObject", 0));
    objectName_ = reinterpret_cast<Getter>(rt::MethodCode("via.GameObject", "get_Name", 0, "System.String"));
    getNear_ = reinterpret_cast<FloatGetter>(rt::MethodCode("via.Camera", "get_NearClipPlane", 0, "System.Single"));
    getFov_ = reinterpret_cast<FloatGetter>(rt::MethodCode("via.Camera", "get_FOV", 0, "System.Single"));
    const rt::Tdb& tdb = rt::Tdb::Get();
    jointType_ = tdb.FindType("via.Joint");
    transformType_ = &rt::TypeNamed("first person", "via.Transform");
    setNear_ = reinterpret_cast<FloatSetter>(rt::MethodCodeTaking("first person", "via.Camera", "set_NearClipPlane", "System.Single"));
    setFov_ = reinterpret_cast<FloatSetter>(rt::MethodCodeTaking("first person", "via.Camera", "set_FOV", "System.Single"));
    tdb.RequireFloats(*tdb.FindType("via.vec3"), {"x", "y", "z"}, sizeof(float) * 4);
    if (!section_.hide.empty() || !section_.hideComponent.empty()) {
        gameObjectType_ = tdb.FindType("via.GameObject");
        getComponent_ = reinterpret_cast<Find>(rt::MethodCodeTaking("first person", "via.GameObject", "getComponent", "System.Type"));
        meshType_ = tdb.FindType("via.render.Mesh");
        if (!meshType_) throw std::runtime_error("first person: the type database has no via.render.Mesh");
        drawDefault_ = reinterpret_cast<BoolGetter>(rt::MethodCode("via.render.Mesh", "get_DrawDefault", 0, "System.Boolean"));
        setDrawDefault_ =
            reinterpret_cast<BoolSetter>(rt::MethodCodeTaking("first person", "via.render.Mesh", "set_DrawDefault", "System.Boolean"));
        FindMirrorRoute();
    }
    if (!section_.hideComponent.empty()) {
        hideType_ = &rt::TypeNamed("first person", section_.hideComponent);
        for (const std::vector<std::string>& fields : section_.hideFields) hideChains_.emplace_back(*hideType_, fields, "first person", player.Scene());
        fieldMeshes_.assign(hideChains_.size(), nullptr);
    }
    std::string hide;
    for (const std::string& name : section_.hide) hide += (hide.empty() ? "" : ", ") + name;
    for (const FieldChain& chain : hideChains_) hide += (hide.empty() ? "" : ", ") + chain.Path();
    log::Line("first person: the eye sits %.2f m right, %.2f m up and %.2f m ahead of the player's %s joint, near clip %.3f m%s%s, %s at start",
              section_.eyeOffsetM[0], section_.eyeOffsetM[1], section_.eyeOffsetM[2], section_.bone.c_str(), section_.nearClipM,
              hide.empty() ? "" : ", not drawing ", hide.c_str(), section_.startOn ? "on" : "off");
}

// Each scene layer culls a mesh whose RenderOutputID shares no bit with the
// layer's own. The eye's layer takes its bits from the camera's
// via.render.RenderOutput every frame; a via.render.Mirror's layer takes them
// from it once, when the engine makes the layer for a drawable mirror (its
// GameObject's get_Draw and its get_Visible), and again after
// set_LightWeightMode changes the mode, which marks the mirror to be made
// again. The layer is kept while the mirror stops and starts drawing. Read in
// re3.exe and seen in its bathroom mirror; RE2, RE4 and Rise's type databases
// have the same members, and re4.exe the same set_LightWeightMode.
void FirstPerson::FindMirrorRoute() {
    try {
        const rt::Tdb& tdb = rt::Tdb::Get();
        renderOutputType_ = tdb.FindType("via.render.RenderOutput");
        const rt::Type* outputIds = tdb.FindType("via.render.RenderOutputID");
        if (!renderOutputType_ || !outputIds) throw std::runtime_error("the type database has no via.render.RenderOutput or RenderOutputID");
        const std::int64_t bit = tdb.EnumConstant(*outputIds, "Quinary");
        if (bit <= 0 || (bit & (bit - 1)) != 0) throw std::runtime_error("via.render.RenderOutputID.Quinary is " + std::to_string(bit) + ", not one bit");
        meshOutputs_ = reinterpret_cast<U32Getter>(rt::MethodCode("via.render.Mesh", "get_RenderOutputID", 0, "System.UInt32"));
        setMeshOutputs_ =
            reinterpret_cast<U32Setter>(rt::MethodCodeTaking("first person", "via.render.Mesh", "set_RenderOutputID", "System.UInt32"));
        outputOutputs_ =
            reinterpret_cast<U32Getter>(rt::MethodCode("via.render.RenderOutput", "get_RenderOutputID", 0, "via.render.RenderOutputID"));
        setOutputOutputs_ = reinterpret_cast<U32Setter>(
            rt::MethodCodeTaking("first person", "via.render.RenderOutput", "set_RenderOutputID", "via.render.RenderOutputID"));
        mirrorType_ = &rt::TypeNamed("first person", "via.render.Mirror");
        mirrorVisible_ = reinterpret_cast<BoolGetter>(rt::MethodCode("via.render.Mirror", "get_Visible", 0, "System.Boolean"));
        lightWeight_ = reinterpret_cast<BoolGetter>(rt::MethodCode("via.render.Mirror", "get_LightWeightMode", 0, "System.Boolean"));
        setLightWeight_ =
            reinterpret_cast<BoolSetter>(rt::MethodCodeTaking("first person", "via.render.Mirror", "set_LightWeightMode", "System.Boolean"));
        objectDraws_ = reinterpret_cast<BoolGetter>(rt::MethodCode("via.GameObject", "get_Draw", 0, "System.Boolean"));
        mirrorBit_ = static_cast<std::uint32_t>(bit);
        log::Line("first person: the head meshes are drawn only to render output %u, which the eye's render output leaves out, so mirrors and "
                  "shadows still draw them",
                  mirrorBit_);
    } catch (const std::exception& e) {
        mirrorBit_ = 0;
        log::Line("first person: the head meshes are undrawn everywhere, mirrors too, as %s", e.what());
    }
}

void* FirstPerson::RenderOutputOf(void* ctx, void* camera) {
    void* object = gameObject_(ctx, camera);
    return object ? getComponent_(ctx, object, player_->Scene().RuntimeType(ctx, *renderOutputType_)) : nullptr;
}

void* FirstPerson::JointNamed(void* ctx, void* root, const std::string& name) {
    const std::wstring wanted = Wide(name);
    for (void* joint : player_->Scene().Elements(ctx, getJoints_(ctx, root)))
        if (joint && player_->Scene().Text(jointName_(ctx, joint)) == wanted) return joint;
    return nullptr;
}

void FirstPerson::FindMeshes(void* ctx, void* root) {
    meshes_.clear();
    if (section_.hide.empty()) return;
    void* meshType = player_->Scene().RuntimeType(ctx, *meshType_);
    std::vector<std::string> found;
    // Every mesh under the player by its GameObject's name and depth, said
    // when a hide name finds nothing, so the log names what to hide instead.
    std::string drawn;
    const std::function<void(void*, int)> walk = [&](void* t, int depth) {
        for (void* c = child_(ctx, t); c; c = next_(ctx, c)) {
            void* object = gameObject_(ctx, c);
            void* mesh = object ? getComponent_(ctx, object, meshType) : nullptr;
            if (mesh) {
                const std::wstring name = player_->Scene().Text(objectName_(ctx, object));
                std::string ascii;
                for (const wchar_t ch : name) ascii += ch >= 0x20 && ch <= 0x7e ? static_cast<char>(ch) : '?';
                drawn += (drawn.empty() ? "" : ", ") + ascii + " (" + std::to_string(depth) + ")";
                for (const std::string& wanted : section_.hide) {
                    if (!Matches(name, wanted)) continue;
                    meshes_.push_back(mesh);
                    found.push_back(wanted);
                }
            }
            if (depth + 1 < kHideDepth) walk(c, depth + 1);
        }
    };
    walk(root, 0);
    std::sort(found.begin(), found.end());
    found.erase(std::unique(found.begin(), found.end()), found.end());
    if (!saidMeshes_ || found.size() < section_.hide.size()) {
        saidMeshes_ = true;
        std::string missing;
        for (const std::string& wanted : section_.hide)
            if (std::find(found.begin(), found.end(), wanted) == found.end()) missing += (missing.empty() ? "" : ", ") + wanted;
        std::string names;
        for (const std::string& f : found) names += (names.empty() ? "" : ", ") + f;
        if (missing.empty())
            log::Line("first person: found the %zu head meshes it does not draw, by %s", meshes_.size(), names.c_str());
        else {
            log::Line("first person: the player has no mesh under %s, so that stays drawn from the eye", missing.c_str());
            if (drawn.empty()) log::Line("first person: no GameObject within %d levels of the player has a mesh", kHideDepth);
            // A log line holds 2047 bytes, so a long list goes over several.
            constexpr std::size_t kChunk = 1500;
            for (std::size_t at = 0; at < drawn.size();) {
                std::size_t end = drawn.size();
                if (end - at > kChunk) {
                    end = drawn.rfind(", ", at + kChunk);
                    if (end == std::string::npos || end <= at) end = at + kChunk;
                }
                log::Line("first person: meshes within %d levels of the player, by GameObject and level: %s", kHideDepth,
                          drawn.substr(at, end - at).c_str());
                at = end;
                if (drawn.compare(at, 2, ", ") == 0) at += 2;
            }
        }
    }
}

void* FirstPerson::Track(void* ctx) {
    void* root = player_->Root(ctx);
    if (!root) return nullptr;
    // A joint freed with its skeleton (the player's body swapped) no longer
    // reads as a via.Joint; it is looked for again.
    if (root != root_ || (joint_ && !rt::Scene::Is(joint_, jointType_))) {
        Show(ctx);
        root_ = root;
        joint_ = JointNamed(ctx, root, section_.bone);
        FindMeshes(ctx, root);
        if (!joint_ && !saidNoJoint_) {
            saidNoJoint_ = true;
            log::Line("first person: the player's skeleton has no joint named %s, so the view stays the game's", section_.bone.c_str());
        }
    }
    return root;
}

bool FirstPerson::GameEye(void* ctx, double yawDeg, float out[3]) {
    void* root = Track(ctx);
    if (!root || !joint_) return false;
    alignas(16) float joint[4] = {}, root4[4] = {};
    if (!ReadPositions(jointPosition_, transformPosition_, ctx, joint_, jointType_, root, transformType_, joint, root4)) {
        root_ = nullptr;
        return false;
    }
    if (!std::isfinite(joint[0]) || !std::isfinite(joint[1]) || !std::isfinite(joint[2])) return false;
    // The offset in the shared frame, in centimetres, then across to the
    // engine's metres: (x, y, z) shared is (y, z, -x) / 100 (re_frame.h).
    const double yaw = yawDeg * kDegToRad;
    const double right = section_.eyeOffsetM[0] * 100, up = section_.eyeOffsetM[1] * 100, ahead = section_.eyeOffsetM[2] * 100;
    const double x = std::cos(yaw) * ahead - std::sin(yaw) * right, y = std::sin(yaw) * ahead + std::cos(yaw) * right;
    out[0] = static_cast<float>(joint[0] + y / 100.0);
    out[1] = static_cast<float>(joint[1] + up / 100.0);
    out[2] = static_cast<float>(joint[2] - x / 100.0);
    return true;
}

bool FirstPerson::Eye(void* ctx, void* camera, const Vec3& cameraAt, const Rot& game, Vec3& eye) {
    void* root = Track(ctx);
    if (!root || !joint_) return false;
    // The eye is the player root where the renderer draws it (its world
    // matrix, the same place the camera's is read from) plus the joint's
    // offset from the root. The offset is taken between the joint's and the
    // root's get_Position, so whatever origin those share cancels out:
    // Resident Evil 4 draws its world matrices about an origin of its own,
    // not the one get_Position answers in.
    const Mat4* rootWorld = static_cast<const Mat4*>(player_->Scene().WorldMatrix(ctx, root));
    if (!rootWorld) return false;
    const Vec3 rootAt = ToNeutral(*rootWorld).location;
    alignas(16) float joint[4] = {}, root4[4] = {};
    if (!ReadPositions(jointPosition_, transformPosition_, ctx, joint_, jointType_, root, transformType_, joint, root4)) {
        root_ = nullptr;
        return false;
    }
    const double offset[3] = {double(joint[0]) - root4[0], double(joint[1]) - root4[1], double(joint[2]) - root4[2]};
    if (!std::isfinite(offset[0]) || !std::isfinite(offset[1]) || !std::isfinite(offset[2])) return false;
    if (!saidPlaces_) {
        saidPlaces_ = true;
        alignas(16) float camera4[4] = {};
        transformPosition_(camera4, ctx, camera);
        log::Line("first person: root drawn at %.1f %.1f %.1f cm (shared frame), root get_Position %.3f %.3f %.3f m, joint %.3f %.3f %.3f m, "
                  "camera get_Position %.3f %.3f %.3f m, camera drawn at %.1f %.1f %.1f cm",
                  rootAt.x, rootAt.y, rootAt.z, root4[0], root4[1], root4[2], joint[0], joint[1], joint[2], camera4[0], camera4[1],
                  camera4[2], cameraAt.x, cameraAt.y, cameraAt.z);
    }
    // Engine metres to the shared frame's centimetres: (-z, x, y) * 100 (re_frame.h).
    const double yaw = game.yaw * kDegToRad;
    const double right = section_.eyeOffsetM[0] * 100, up = section_.eyeOffsetM[1] * 100, ahead = section_.eyeOffsetM[2] * 100;
    eye = {rootAt.x - offset[2] * 100.0 + std::cos(yaw) * ahead - std::sin(yaw) * right,
           rootAt.y + offset[0] * 100.0 + std::sin(yaw) * ahead + std::cos(yaw) * right, rootAt.z + offset[1] * 100.0 + up};
    return true;
}

void FirstPerson::FieldMeshes(void* ctx, std::vector<void*>& out) {
    if (hideChains_.empty()) return;
    void* object = player_->Object(ctx);
    if (!object) return;
    // Taken from the player's GameObject each frame: a load can free the
    // component and put a new one where it was.
    void* component = getComponent_(ctx, object, player_->Scene().RuntimeType(ctx, *hideType_));
    if (!component) {
        if (!saidNoHideComponent_)
            log::Line("first person: the player's GameObject has no %s, so the head meshes it holds stay drawn from the eye",
                      rt::Tdb::Get().FullName(*hideType_).c_str());
        saidNoHideComponent_ = true;
        return;
    }
    void* meshType = player_->Scene().RuntimeType(ctx, *meshType_);
    for (std::size_t i = 0; i < hideChains_.size(); ++i) {
        FieldChain& chain = hideChains_[i];
        chain.Prepare(ctx);
        void* held = nullptr;
        const rt::Type* stray = nullptr;
        int strayStep = -1;
        if (!chain.Follow(ctx, component, held, stray, strayStep)) held = nullptr;
        void* mesh = nullptr;
        if (rt::Scene::Is(held, meshType_))
            mesh = held;
        else if (rt::Scene::Is(held, gameObjectType_))
            mesh = getComponent_(ctx, held, meshType);
        if (mesh != fieldMeshes_[i] && fieldLogsLeft_ > 0) {
            --fieldLogsLeft_;
            if (mesh)
                log::Line("first person: not drawing the mesh %p that %s holds", mesh, chain.Path().c_str());
            else if (stray)
                log::Line("first person: %s is a %s, which has no %s, so it holds no mesh", chain.At(strayStep).c_str(),
                          rt::Tdb::Get().FullName(*stray).c_str(), chain.Name(strayStep).c_str());
            else
                log::Line("first person: %s holds %s, so there is no mesh to undraw", chain.Path().c_str(),
                          held ? "neither a via.render.Mesh nor a GameObject" : "nothing");
        }
        fieldMeshes_[i] = mesh;
        if (mesh) out.push_back(mesh);
    }
}

void FirstPerson::HideHead(void* ctx, void* camera, bool hidden) {
    if (!hidden) {
        Show(ctx);
        return;
    }
    wanted_.clear();
    for (void* mesh : meshes_)
        if (rt::Scene::Is(mesh, meshType_)) wanted_.push_back(mesh);
    FieldMeshes(ctx, wanted_);
    if (wanted_.empty() && hidden_.empty() && undrawn_.empty() && !masked_.output) return;
    const auto isMesh = [this](void* mesh) { return rt::Scene::Is(mesh, meshType_); };
    const auto isOutput = [this](void* output) { return rt::Scene::Is(output, renderOutputType_); };
    const auto setOutputs = [this, ctx](void* mesh, std::uint32_t outputs) { setMeshOutputs_(ctx, mesh, outputs); };
    const auto draw = [this, ctx](void* mesh, std::uint32_t on) { setDrawDefault_(ctx, mesh, on != 0); };
    const auto readOutputs = [this, ctx](void* o) { return outputOutputs_(ctx, o); };
    const auto writeOutputs = [this, ctx](void* o, std::uint32_t outputs) { setOutputOutputs_(ctx, o, outputs); };
    void* output = mirrorBit_ ? RenderOutputOf(ctx, camera) : nullptr;
    if (mirrorBit_ && !output && !saidNoRenderOutput_) {
        saidNoRenderOutput_ = true;
        log::Line("first person: the camera's GameObject has no via.render.RenderOutput, so the head meshes are undrawn everywhere, mirrors too");
    }
    if (output) {
        const std::uint32_t now = outputOutputs_(ctx, output);
        const std::uint32_t game = output == masked_.output && now == masked_.set ? masked_.was : now;
        if (!(game & mirrorBit_)) {
            if (!saidNoMirrorBit_) {
                saidNoMirrorBit_ = true;
                log::Line("first person: the eye's render output draws to outputs 0x%x, without %u, so the head meshes are undrawn everywhere, "
                          "mirrors too",
                          game, mirrorBit_);
            }
            output = nullptr;
        }
    }
    if (output) {
        ShowHidden(undrawn_, isMesh, draw);
        if (wanted_.empty()) {
            ShowHidden(hidden_, isMesh, setOutputs);
            Unmask(masked_, isOutput, readOutputs, writeOutputs);
            StopRebuild(rebuild_);
            return;
        }
        if (output != rebuildOutput_) {
            ForgetRebuilt(rebuild_);
            rebuildOutput_ = output;
        }
        const RebuildFrame frame = RebuildFor(ctx);
        KeepHidden(
            hidden_, wanted_, frame.blank ? 0 : mirrorBit_, isMesh, [this, ctx](void* mesh) { return meshOutputs_(ctx, mesh); }, setOutputs);
        KeepMasked(masked_, output, mirrorBit_, frame.open, isOutput, readOutputs, writeOutputs);
        return;
    }
    ShowHidden(hidden_, isMesh, setOutputs);
    Unmask(masked_, isOutput, readOutputs, writeOutputs);
    StopRebuild(rebuild_);
    rebuildOutput_ = nullptr;
    KeepHidden(undrawn_, wanted_, 0, isMesh, [this, ctx](void* mesh) { return drawDefault_(ctx, mesh) ? 1u : 0u; }, draw);
}

RebuildFrame FirstPerson::RebuildFor(void* ctx) {
    std::vector<void*> found;
    const bool scan = --scanIn_ <= 0;
    if (scan) {
        scanIn_ = kMirrorScanFrames;
        found = player_->Scene().Components(ctx, *mirrorType_);
    }
    const auto isMirror = [this](void* mirror) { return rt::Scene::Is(mirror, mirrorType_); };
    int remade = 0;
    const RebuildFrame frame = RebuildMirrors(
        rebuild_, scan ? &found : nullptr,
        [this, ctx, &isMirror](void* mirror) {
            if (!isMirror(mirror)) return false;
            void* object = player_->Scene().GameObjectOf(ctx, mirror);
            return object && objectDraws_(ctx, object) && mirrorVisible_(ctx, mirror);
        },
        [this, ctx, &isMirror](void* mirror) { return isMirror(mirror) && lightWeight_(ctx, mirror); },
        [this, ctx, &isMirror, &remade](void* mirror) {
            if (!isMirror(mirror)) return;
            const bool mode = lightWeight_(ctx, mirror);
            setLightWeight_(ctx, mirror, !mode);
            setLightWeight_(ctx, mirror, mode);
            ++remade;
        });
    if (remade && remakeLogsLeft_ > 0) {
        --remakeLogsLeft_;
        log::Line("first person: asked %d mirror(s) to make their layers again while the eye's render output draws to all the game's outputs, "
                  "so they draw the head",
                  remade);
    }
    return frame;
}

void FirstPerson::Show(void* ctx) {
    const auto isMesh = [this](void* mesh) { return rt::Scene::Is(mesh, meshType_); };
    ShowHidden(undrawn_, isMesh, [this, ctx](void* mesh, std::uint32_t on) { setDrawDefault_(ctx, mesh, on != 0); });
    if (!mirrorBit_) return;
    ShowHidden(hidden_, isMesh, [this, ctx](void* mesh, std::uint32_t outputs) { setMeshOutputs_(ctx, mesh, outputs); });
    StopRebuild(rebuild_);
    scanIn_ = 0;
    rebuildOutput_ = nullptr;
    Unmask(
        masked_, [this](void* output) { return rt::Scene::Is(output, renderOutputType_); },
        [this, ctx](void* output) { return outputOutputs_(ctx, output); },
        [this, ctx](void* output, std::uint32_t outputs) { setOutputOutputs_(ctx, output, outputs); });
}

void FirstPerson::SetLens(void* ctx, void* camera, double fovDeg) {
    RestoreLens(ctx);
    lensCamera_ = camera;
    gameNear_ = getNear_(ctx, camera);
    setNear_(ctx, camera, static_cast<float>(section_.nearClipM));
    fovSet_ = fovDeg > 0;
    if (fovSet_) {
        gameFov_ = getFov_(ctx, camera);
        setFov_(ctx, camera, static_cast<float>(fovDeg));
    }
}

void FirstPerson::RestoreLens(void* ctx) {
    if (!lensCamera_) return;
    setNear_(ctx, lensCamera_, gameNear_);
    if (fovSet_) setFov_(ctx, lensCamera_, gameFov_);
    lensCamera_ = nullptr;
    fovSet_ = false;
}

FirstPerson::~FirstPerson() {
    if (g_firstPerson != this) return;
    RestoreBody();
    g_firstPerson = nullptr;
}

void FirstPerson::PrepareBody() {
    if (!section_.turnBodyUnless.empty())
        bodyUnless_.emplace(section_.turnBodyUnless, player_->Scene(), "[[first_person.turn_body_unless]]");
    if (!section_.turnBody.empty()) {
        const rt::Tdb& tdb = rt::Tdb::Get();
        transformRotation_ = reinterpret_cast<QuatGetter>(rt::MethodCode("via.Transform", "get_Rotation", 0, "via.Quaternion"));
        jointRotation_ = reinterpret_cast<QuatGetter>(rt::MethodCode("via.Joint", "get_Rotation", 0, "via.Quaternion"));
        jointLocal_ = reinterpret_cast<QuatGetter>(rt::MethodCode("via.Joint", "get_LocalRotation", 0, "via.Quaternion"));
        jointParent_ = reinterpret_cast<Getter>(rt::MethodCode("via.Joint", "get_Parent", 0));
        setJointLocal_ = reinterpret_cast<QuatSetter>(rt::MethodCodeTaking("first person", "via.Joint", "set_LocalRotation", "via.Quaternion"));
        tdb.RequireFloats(*tdb.FindType("via.Quaternion"), {"x", "y", "z", "w"}, sizeof(EngineQuat));
        rt::AppEntries::Get().Hook({{section_.turnBodyAfter, nullptr, &AfterAnimation}, {"EndRendering", nullptr, &AfterRendering}});
        g_firstPerson = this;
        log::Line("first person: the player's %s joint is turned after %s so the body is drawn facing the view; the game still moves and "
                  "animates it its own way",
                  section_.turnBody.c_str(), section_.turnBodyAfter.c_str());
    }
    bodyOff_ = false;
}

bool FirstPerson::GameHasBody(void* ctx) {
    if (bodyOff_) return true;
    if (!bodyUnless_) return false;
    std::string why;
    const Gate::Answer answer = bodyUnless_->Ask(ctx, why);
    if (answer == Gate::Answer::Clear) return false;
    if (std::find(saidBodyReasons_.begin(), saidBodyReasons_.end(), why) == saidBodyReasons_.end()) {
        saidBodyReasons_.push_back(why);
        log::Line(answer == Gate::Answer::Holds ? "first person: %s, so the body is left as the game has it (said once)"
                                                : "first person: a turn_body_unless check could not be read (%s), so the body is left as the "
                                                  "game has it while it cannot (said once)",
                  why.c_str());
    }
    return true;
}

void FirstPerson::AfterAnimation() {
    if (!g_firstPerson) return;
    // EndRendering did not come since the last turn.
    g_firstPerson->RestoreBody();
    g_firstPerson->TurnBody();
}


void FirstPerson::AfterRendering() {
    if (g_firstPerson) g_firstPerson->RestoreBody();
}

void FirstPerson::TurnBody() {
    const double now = NowMs();
    const double seconds = bodyMs_ > 0 ? std::clamp((now - bodyMs_) / 1000.0, 0.0, 0.1) : 0.0;
    bodyMs_ = now;
    const std::optional<bool> controlsSay = std::exchange(controlsSay_, std::nullopt);
    const std::optional<double> lastTurn = std::exchange(bodyTurn_, std::nullopt);
    if (bodyShare_ <= 0) return;
    void* ctx = rt::Tdb::Get().ThreadContext();
    bodyEase_ = look::EaseShare(bodyEase_, controlsSay ? *controlsSay : !GameHasBody(ctx), seconds, kBodyEaseSeconds);
    if (bodyEase_ <= 0) return;
    void* root = player_->Root(ctx);
    if (!root) return;
    if (root != bodyRoot_ || (bodyJoint_ && !rt::Scene::Is(bodyJoint_, jointType_))) {
        bodyRoot_ = root;
        bodyJoint_ = JointNamed(ctx, root, section_.turnBody);
        if (!bodyJoint_ && !saidNoBodyJoint_) {
            saidNoBodyJoint_ = true;
            log::Line("first person: the player's skeleton has no joint named %s, so the body is not turned to the view", section_.turnBody.c_str());
        }
    }
    if (!bodyJoint_) return;
    EngineQuat body{}, parent{}, local{};
    transformRotation_(&body, ctx, root);
    // The top joint's parent is the transform itself.
    void* parentJoint = jointParent_(ctx, bodyJoint_);
    if (parentJoint)
        jointRotation_(&parent, ctx, parentJoint);
    else
        parent = body;
    jointLocal_(&local, ctx, bodyJoint_);
    const Quat bodyQ = FromEngine(body), parentQ = FromEngine(parent), localQ = FromEngine(local);
    const double facing = FacingYaw(bodyQ);
    const double share = bodyShare_ * bodyEase_;
    const double whole = std::remainder(viewYaw_ - facing, 360.0);
    bodyTurn_ = lastTurn && share < 1 ? look::ContinueTurn(whole, *lastTurn) : whole;
    const double turnDeg = *bodyTurn_ * share;
    // About the joint, as the head is turned: P^-1 T P L.
    const Quat turn = EngineTurn(::cameraunlock::unreal::QuatFromEulerDeg(0, turnDeg, 0));
    using ::cameraunlock::unreal::QuatInv;
    using ::cameraunlock::unreal::QuatMul;
    const Quat turned = QuatMul(QuatMul(QuatMul(QuatInv(parentQ), turn), parentQ), localQ);
    turnedJoint_ = bodyJoint_;
    turnedLocal_ = localQ;
    const EngineQuat out = ToEngine(turned);
    setJointLocal_(ctx, bodyJoint_, &out);
    if (!saidBodyTurn_) {
        saidBodyTurn_ = true;
        log::Line("first person: the body faces %.1f and the view %.1f, so %s is turned %.1f (said the first time)", facing, viewYaw_,
                  section_.turnBody.c_str(), turnDeg);
    }
}

void FirstPerson::RestoreBody() {
    if (!turnedJoint_) return;
    if (rt::Scene::Is(turnedJoint_, jointType_)) {
        const EngineQuat back = ToEngine(turnedLocal_);
        setJointLocal_(rt::Tdb::Get().ThreadContext(), turnedJoint_, &back);
    }
    turnedJoint_ = nullptr;
}

}  // namespace uht::re
