// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ascent_rig.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include <Windows.h>

#include <cameraunlock/ads/ads_fade.h>
#include <cameraunlock/logging/file_log.h>

#include "gun_hold.h"
#include "steering_view.h"
#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_objects.h>

namespace uht::ascent::rig {

namespace head_bones = ::cameraunlock::camera::head_bones;
namespace {

namespace log = ::cameraunlock::logging;
using ::cameraunlock::camera::head_bones::Xf;

// The Ascent is Unreal Engine 4: its vectors and rotators are floats.
using steering::Rot3f;
using steering::Vec3f;

// How far the character reaches to use things in first person, in cm (the
// game's pickup sphere is 88 cm round the hips), and how much more the angle
// from its facing, which is the view's, counts.
constexpr float kReachCm = 220.0f;
constexpr float kFacingWeight = 3.0f;
// How much wider the body's bounds are, so leaned and turned hands do not take
// the body out of the picture.
constexpr float kBoundsScale = 2.0f;
// ESlateVisibility's Collapsed, read off the enum.
std::uint8_t g_collapsed = 0;

// The other hand cupped under a gun held in the right, relative to the gun's
// bone: where the game's aim pose puts it on the starting pistol. The game's
// hip pose holds that hand over the top of the gun, so until a gun's own aim
// grip has been seen this is the grip.
const Xf kDefaultLeftGrip{{-0.4267, -0.5624, -0.5223, 0.4783}, {7.91, 7.49, -10.31}};
// The other hand takes its grip on a gun from the game's own aim pose, which
// holds the gun with both hands, when it is this close to the gun's bone there.
constexpr double kGripReachCm = 45.0;
// How long the hands take to go onto the held gun and back, in seconds: a
// roll, a grenade or a weapon swap hands them back to the game's animation.
constexpr double kHoldBlendSeconds = 0.15;
// A request not renewed for this long is the view no longer drawn from the eye.
constexpr std::uint64_t kStaleMs = 250;
// A mesh not posed for this long is gone or not a player's now.
constexpr std::uint64_t kHandStaleMs = 10000;
// The longest the hands' blend takes one pose to have lasted.
constexpr double kLongestPoseSeconds = 0.1;
// How many guns' aim grips are remembered, the oldest forgotten first.
constexpr std::size_t kGrips = 8;

// The animation blueprint's flags for a move that has the hands busy.
const char* const kBusyFlags[] = {
    "IsRolling", "isDashing", "isThrowingGrenade", "ChargingGrenadeAnim", "IsChangingWeapon",
    "isPickingUpWeapon", "Interacting", "IsHacking", "IsDead", "IsDowned",
};

constexpr int kPlayers = 4;

const ue::Discovery* g_d = nullptr;
const cu::Reflection* g_refl = nullptr;
skeleton::Animator* g_animator = nullptr;
std::uint8_t g_parentBoneSpace = 0;  // ERelativeTransformSpace's RTS_ParentBoneSpace

struct Fields {
    std::int32_t mesh = 0;                                          // Character
    std::int32_t interaction = 0, sphere = 0, evaluator = 0;        // the character's interaction component
    std::int32_t sphereRadius = 0, angleScore = 0, boundsScale = 0, visibility = 0;
    std::int32_t root = 0;                                          // the gun
    std::int32_t attachParent = 0, attachSocket = 0, relativeLocation = 0, relativeRotation = 0;
};
Fields g_f;
cu::ScriptFunction g_setVisibility, g_setSphereRadius, g_setBoundsScale, g_componentLocation, g_componentRotation, g_aimingHigh;
cu::ScriptFunction g_firePointLocation, g_firePointRotation;

// The input handler's aim twist arc: how far, standing, the game lets the body
// stay off the aim. It turns the body by a copy of the property, taken when
// the handler is set up and whenever OnBlockTagsChanged runs (RVA 0x11efcb0),
// so a write to the property is followed by a call of that.
struct TwistArc {
    std::int32_t handler = 0, arc = 0;
    std::int32_t abilities = 0;  // GASComponent, which the refresh reads without asking whether it is set yet
    std::uintptr_t refresh = 0;  // 0 where the build lacks any of it
};
TwistArc g_twist;

template <class T>
T Read(std::uintptr_t at) {
    return *reinterpret_cast<const T*>(at);
}
template <class T>
void Write(std::uintptr_t at, const T& value) {
    *reinterpret_cast<T*>(at) = value;
}
std::int32_t IndexOf(std::uintptr_t object) { return Read<std::int32_t>(object + cu::kUObjectIndex); }
// Whether `object` is still the engine's object at `index`, asked of the
// object array so a destroyed object's memory is never read.
bool Live(std::uintptr_t object, std::int32_t index) {
    return object && cu::ObjectAt(*g_d->objects.mem, g_d->objects.array, index) == object;
}

// What Dress changed on one player's character, and what the game had.
struct Dressed {
    std::uintptr_t pawn = 0;
    std::int32_t pawnIndex = -1;
    std::uintptr_t tag = 0;
    std::uint8_t tagVisibility = 0;
    std::uintptr_t sphere = 0, evaluator = 0;
    std::int32_t sphereIndex = -1, evaluatorIndex = -1;
    float radius = 0, angleScore = 0;
    std::uintptr_t mesh = 0;
    std::int32_t meshIndex = -1;
    float bounds = 1;
    std::uintptr_t handler = 0;
    std::int32_t handlerIndex = -1;
    float twistArc = 0;
    cameraunlock::ads::AdsFade sights;
};
std::array<Dressed, kPlayers> g_dressed{};

void SetVisibility(std::uintptr_t widget, std::uint8_t visibility) {
    cu::ScriptFunction::Frame f(g_setVisibility);
    f.Set("InVisibility", visibility);
    f.Call(widget);
}

void SetRadius(std::uintptr_t sphere, float radius) {
    cu::ScriptFunction::Frame f(g_setSphereRadius);
    f.Set("InSphereRadius", radius);
    f.Set("bUpdateOverlaps", static_cast<std::uint8_t>(1));
    f.Call(sphere);
}

void SetBounds(std::uintptr_t mesh, float scale) {
    cu::ScriptFunction::Frame f(g_setBoundsScale);
    f.Set("NewBoundsScale", scale);
    f.Call(mesh);
}

void RestoreReach(int player, Dressed& d) {
    if (d.sphere && Live(d.sphere, d.sphereIndex)) {
        SetRadius(d.sphere, d.radius);
        log::Line("rig: player %d reaches %.0f cm again, the game's", player + 1, d.radius);
    }
    d.sphere = 0;
}

void RestoreFacing(int player, Dressed& d) {
    if (d.evaluator && Live(d.evaluator, d.evaluatorIndex)) {
        Write(d.evaluator + g_f.angleScore, d.angleScore);
        log::Line("rig: player %d's angle score is the game's %.2f again", player + 1, d.angleScore);
    }
    d.evaluator = 0;
}

void RestoreBounds(int player, Dressed& d) {
    if (d.mesh && Live(d.mesh, d.meshIndex)) {
        SetBounds(d.mesh, d.bounds);
        log::Line("rig: player %d's body bounds scale is the game's %.2f again", player + 1, d.bounds);
    }
    d.mesh = 0;
}

void SetTwistArc(std::uintptr_t handler, float degrees) {
    using ProcessEvent = void(__fastcall*)(std::uintptr_t, std::uintptr_t, void*);
    Write(handler + g_twist.arc, degrees);
    // It takes no parameters, so there is no block to pass.
    reinterpret_cast<ProcessEvent>(g_d->processEvent)(handler, g_twist.refresh, nullptr);
}

void RestoreTwistArc(int player, Dressed& d) {
    if (d.handler && Live(d.handler, d.handlerIndex) && Read<std::uintptr_t>(d.handler + g_twist.abilities)) {
        SetTwistArc(d.handler, d.twistArc);
        log::Line("rig: player %d's body stands up to %.0f degrees off the aim again, the game's", player + 1, d.twistArc);
    }
    d.handler = 0;
}

// The character blueprint's name tag widget, looked up on the pawn's class.
std::uintptr_t NameTag(std::uintptr_t pawn) {
    static std::uintptr_t s_class = 0;
    static std::int32_t s_offset = -1;
    const std::uintptr_t cls = g_d->objects.Class(pawn);
    if (cls != s_class) {
        s_class = cls;
        const auto f = g_refl->Find(cls, "NameTag");
        s_offset = f && f->type == "ObjectProperty" ? f->offset : -1;
        if (s_offset < 0) log::Line("rig: %s has no NameTag widget, so no name tag is hidden", g_d->objects.Name(cls).c_str());
    }
    return s_offset < 0 ? 0 : Read<std::uintptr_t>(pawn + static_cast<std::uintptr_t>(s_offset));
}

// The gun's hold: one request per player, read by the animation pass.
struct Request {
    std::uintptr_t mesh = 0;
    std::int32_t meshIndex = -1;
    std::uintptr_t gun = 0;
    std::int32_t gunIndex = -1;
    cu::FVector eye{};
    cu::FRotator aim{};
    cu::FVector aimPoint{};
    double sightsUp = 0;
    std::uint64_t ms = 0;
};

// How the gun hangs from the character: the socket its root is attached to,
// the root's pose relative to that socket, and the fire point's pose relative
// to the root, along whose X axis the shot leaves.
struct GunGeometry {
    std::uintptr_t attachParent = 0;
    std::vector<std::uint8_t> socket;
    Xf rootInSocket;
    Xf fireInRoot;
};

Xf PoseFrom(const cu::ScriptFunction& location, const cu::ScriptFunction& rotation, std::uintptr_t object) {
    cu::ScriptFunction::Frame at(location);
    at.Call(object);
    cu::ScriptFunction::Frame facing(rotation);
    facing.Call(object);
    const Vec3f t = at.Get<Vec3f>("ReturnValue");
    const Rot3f r = facing.Get<Rot3f>("ReturnValue");
    return {cu::QuatFromEulerDeg(r.Pitch, r.Yaw, r.Roll), {t.X, t.Y, t.Z}};
}

bool ReadGun(std::uintptr_t gun, std::size_t nameSize, GunGeometry& out) {
    const std::uintptr_t root = Read<std::uintptr_t>(gun + g_f.root);
    if (!root) return false;
    out.attachParent = Read<std::uintptr_t>(root + g_f.attachParent);
    const auto* socket = reinterpret_cast<const std::uint8_t*>(root + g_f.attachSocket);
    out.socket.assign(socket, socket + nameSize);
    const Vec3f t = Read<Vec3f>(root + g_f.relativeLocation);
    const Rot3f r = Read<Rot3f>(root + g_f.relativeRotation);
    out.rootInSocket = {cu::QuatFromEulerDeg(r.Pitch, r.Yaw, r.Roll), {t.X, t.Y, t.Z}};
    // The fire point is fixed on the gun, so where it is from the root is the
    // same whichever frame both were last placed on.
    out.fireInRoot = head_bones::Compose(head_bones::Inverse(PoseFrom(g_componentLocation, g_componentRotation, root)),
                                   PoseFrom(g_firePointLocation, g_firePointRotation, gun));
    return true;
}

class Holder : public skeleton::Job {
public:
    void Want(int player, const Request& request) {
        AcquireSRWLockExclusive(&lock_);
        requests_[static_cast<std::size_t>(player)] = request;
        ReleaseSRWLockExclusive(&lock_);
    }

    bool Wants(std::uintptr_t mesh) override { return Current(mesh).mesh != 0; }

    void Pose(const skeleton::Skeleton& s, std::uintptr_t anim, const Xf& meshToWorld, std::vector<Xf>& pose,
              std::vector<bool>& moved) override {
        Request want = Current(s.mesh);
        if (!want.mesh || want.meshIndex != s.meshIndex) return;
        // The gun may have been destroyed since the request was made.
        if (want.gun && !Live(want.gun, want.gunIndex)) want.gun = 0;
        Hand& h = HandFor(s);
        if (!h.ok) return;
        const std::uint64_t now = GetTickCount64();
        const double dt = std::min(static_cast<double>(now - h.posedMs) / 1000.0, kLongestPoseSeconds);
        h.posedMs = now;
        const bool hold = want.gun != 0 && !Busy(h, anim);
        h.weight = std::clamp(h.weight + (hold ? 1 : -1) * dt / kHoldBlendSeconds, 0.0, 1.0);
        if (!want.gun || h.weight <= 0.0) {
            if (!want.gun) h.weight = 0;
            return;
        }
        // Kept between poses so the socket's bytes are not allocated every frame.
        thread_local GunGeometry gun;
        if (!ReadGun(want.gun, g_animator->NameSize(), gun) || gun.attachParent != s.mesh) return;
        if (gun.socket != h.socket) FindGunBone(h, s, gun.socket);
        if (h.gunBone < 0) return;
        const Xf socketInBone = g_animator->Socket(s.mesh, gun.socket, g_parentBoneSpace);
        const Xf rootWorld = gun::HeldGun(want.eye, want.aim, want.aimPoint, gun.fireInRoot, want.sightsUp);
        const Xf boneWanted = head_bones::Compose(head_bones::Inverse(meshToWorld),
                                            head_bones::Compose(rootWorld, head_bones::Inverse(head_bones::Compose(socketInBone, gun.rootInSocket))));
        const Xf boneNow = pose[static_cast<std::size_t>(h.gunBone)];
        const gun::Arm& holding = h.inRight ? h.right : h.left;
        const gun::Arm& other = h.inRight ? h.left : h.right;
        // The hand that holds the gun as the animation holds it, relative to
        // the gun's bone; the other hand as the game's aim pose holds it, since
        // the game's hip poses take it off the gun.
        const Xf holdingOnGun = head_bones::Compose(head_bones::Inverse(boneNow), pose[static_cast<std::size_t>(holding.hand)]);
        const Xf otherOnGun = head_bones::Compose(head_bones::Inverse(boneNow), pose[static_cast<std::size_t>(other.hand)]);
        const Grip* grip = LearnGrip(want, otherOnGun);
        const Xf& otherGrip = grip ? grip->onGun : h.inRight ? kDefaultLeftGrip : otherOnGun;
        const Xf holdingAt = pose[static_cast<std::size_t>(holding.hand)];
        const Xf otherAt = pose[static_cast<std::size_t>(other.hand)];
        const bool held =
            gun::Reach(pose, s.parent, holding, gun::Blend(holdingAt, head_bones::Compose(boneWanted, holdingOnGun), h.weight), moved);
        const bool both =
            gun::Reach(pose, s.parent, other, gun::Blend(otherAt, head_bones::Compose(boneWanted, otherGrip), h.weight), moved);
        if (held && both && !h.held) {
            h.held = true;
            log::Line("rig: the character holds its gun ahead of the eye, both hands on it");
        } else if (!(held && both) && !h.short_) {
            h.short_ = true;
            log::Line("rig: an arm of %s has no length or no direction to bend in, so it is left as the game posed it",
                      g_d->objects.Name(s.mesh).c_str());
        }
    }

private:
    struct Hand {
        std::uintptr_t mesh = 0;
        std::int32_t meshIndex = -1;
        bool ok = false;
        gun::Arm right, left;
        std::vector<std::uint8_t> socket;
        int gunBone = -1;
        bool inRight = true;
        std::uintptr_t animClass = 0;
        std::vector<std::pair<std::int32_t, std::uint8_t>> busy;  // byte offset and mask of each busy flag
        double weight = 0;
        std::uint64_t posedMs = 0;
        bool held = false, short_ = false;
    };
    struct Grip {
        std::uintptr_t gun = 0;
        std::int32_t gunIndex = -1;
        Xf onGun;
    };

    Request Current(std::uintptr_t mesh) {
        Request found;
        AcquireSRWLockShared(&lock_);
        // Read under the lock: a request written after it would be in the future, and stale by wrapping.
        const std::uint64_t now = GetTickCount64();
        for (const Request& r : requests_)
            if (r.mesh == mesh && now - r.ms <= kStaleMs) found = r;
        ReleaseSRWLockShared(&lock_);
        return found;
    }

    // The bone the gun's socket is on, and which hand that bone is in; no
    // bone when it is in neither.
    void FindGunBone(Hand& h, const skeleton::Skeleton& s, const std::vector<std::uint8_t>& socket) {
        h.socket = socket;
        const std::vector<std::uint8_t> bone = g_animator->SocketBone(s.mesh, socket);
        h.gunBone = -1;
        for (int i = 0; i < s.bones; ++i)
            if (s.fnames[static_cast<std::size_t>(i)] == bone) h.gunBone = i;
        h.inRight = h.gunBone >= 0 && s.Under(h.gunBone, h.right.hand);
        const bool inLeft = h.gunBone >= 0 && s.Under(h.gunBone, h.left.hand);
        log::Line("rig: the gun hangs from bone %d, in the %s hand", h.gunBone, h.inRight ? "right" : inLeft ? "left" : "neither");
        if (!h.inRight && !inLeft) h.gunBone = -1;
    }

    // The grip the other hand has been seen to take on the wanted gun, taken
    // again from this pose when it is the game's aim pose; none for a gun not
    // yet seen aimed.
    const Grip* LearnGrip(const Request& want, const Xf& otherOnGun) {
        Grip* grip = GripFor(want.gun, want.gunIndex);
        if (want.sightsUp >= 1.0 && gun::Length(otherOnGun.t) <= kGripReachCm) {
            if (!grip) {
                grip = &grips_[nextGrip_];
                nextGrip_ = (nextGrip_ + 1) % grips_.size();
                log::Line("rig: the other hand holds this gun %.1f cm from its bone", gun::Length(otherOnGun.t));
            }
            *grip = {want.gun, want.gunIndex, otherOnGun};
        }
        return grip;
    }

    Hand& HandFor(const skeleton::Skeleton& s) {
        if (const auto it = hands_.find(s.mesh); it != hands_.end() && it->second.meshIndex == s.meshIndex)
            return it->second;
        const std::uint64_t now = GetTickCount64();
        for (auto it = hands_.begin(); it != hands_.end();)
            it = now - it->second.posedMs > kHandStaleMs ? hands_.erase(it) : std::next(it);
        Hand& hand = hands_[s.mesh];
        hand = Hand{};
        hand.mesh = s.mesh;
        hand.meshIndex = s.meshIndex;
        hand.posedMs = now;
        const auto arm = [&](const char* upper, const char* lower, const char* wrist, gun::Arm& out) {
            out = {s.Find(upper), s.Find(lower), s.Find(wrist)};
            return out.upper > 0 && out.lower > 0 && out.hand > 0 && s.parent[static_cast<std::size_t>(out.lower)] == out.upper &&
                   s.parent[static_cast<std::size_t>(out.hand)] == out.lower;
        };
        hand.ok = arm("upperarm_r", "lowerarm_r", "hand_r", hand.right) && arm("upperarm_l", "lowerarm_l", "hand_l", hand.left);
        if (!hand.ok) log::Line("rig: %s has no upperarm, lowerarm and hand chain on both sides; the hands are the game's",
                                 g_d->objects.Name(s.mesh).c_str());
        else
            log::Line("rig: right arm %d %d %d, left arm %d %d %d", hand.right.upper, hand.right.lower, hand.right.hand,
                      hand.left.upper, hand.left.lower, hand.left.hand);
        return hand;
    }

    bool Busy(Hand& h, std::uintptr_t anim) {
        const std::uintptr_t cls = g_d->objects.Class(anim);
        if (cls != h.animClass) {
            h.animClass = cls;
            h.busy.clear();
            for (const char* name : kBusyFlags) {
                const auto f = g_refl->Find(cls, name);
                std::int32_t byte = 0;
                std::uint8_t mask = 0;
                if (f && f->type == "BoolProperty" && g_refl->BoolBit(*f, byte, mask))
                    h.busy.emplace_back(byte, mask);
                else
                    log::Line("rig: the animation blueprint has no %s flag, so the hands stay on the gun through it", name);
            }
        }
        for (const auto& [byte, mask] : h.busy)
            if (Read<std::uint8_t>(anim + static_cast<std::uintptr_t>(byte)) & mask) return true;
        return false;
    }

    Grip* GripFor(std::uintptr_t gun, std::int32_t index) {
        for (Grip& g : grips_)
            if (g.gun == gun && g.gunIndex == index) return &g;
        return nullptr;
    }

    SRWLOCK lock_ = SRWLOCK_INIT;
    std::array<Request, kPlayers> requests_{};
    std::unordered_map<std::uintptr_t, Hand> hands_;
    std::array<Grip, kGrips> grips_{};
    std::size_t nextGrip_ = 0;
};

Holder* g_holder = nullptr;

std::int32_t Offset(std::uintptr_t cls, const char* path, const char* name, const char* type) {
    if (!cls) throw std::runtime_error(std::string(path) + " is not loaded");
    const auto f = g_refl->Find(cls, name);
    if (!f) throw std::runtime_error(std::string(path) + "." + name + " is not reflected");
    if (f->type != type) throw std::runtime_error(std::string(path) + "." + name + " is a " + f->type + ", not a " + type);
    return f->offset;
}

// Every frame, so a label the game shows again is hidden again.
void HideNameTag(const Frame& frame, Dressed& d) {
    const std::uintptr_t tag = NameTag(frame.pawn);
    if (!tag) return;
    const std::uint8_t visibility = Read<std::uint8_t>(tag + g_f.visibility);
    if (visibility == g_collapsed) return;
    d.tag = tag;
    d.tagVisibility = visibility;
    SetVisibility(tag, g_collapsed);
    log::Line("rig: player %d's name tag hidden (the game had visibility %u)", frame.player + 1, visibility);
}

void WidenReach(int player, Dressed& d, std::uintptr_t sphere) {
    if (!sphere || (sphere == d.sphere && IndexOf(sphere) == d.sphereIndex)) return;
    RestoreReach(player, d);
    d.sphere = sphere;
    d.sphereIndex = IndexOf(sphere);
    d.radius = Read<float>(sphere + g_f.sphereRadius);
    SetRadius(sphere, kReachCm);
    log::Line("rig: player %d reaches %.0f cm (the game had %.0f)", player + 1, kReachCm, d.radius);
}

void WeighFacing(int player, Dressed& d, std::uintptr_t evaluator) {
    if (!evaluator || (evaluator == d.evaluator && IndexOf(evaluator) == d.evaluatorIndex)) return;
    RestoreFacing(player, d);
    d.evaluator = evaluator;
    d.evaluatorIndex = IndexOf(evaluator);
    d.angleScore = Read<float>(evaluator + g_f.angleScore);
    Write(evaluator + g_f.angleScore, d.angleScore * kFacingWeight);
    log::Line("rig: player %d's angle score %.2f (the game had %.2f)", player + 1, d.angleScore * kFacingWeight, d.angleScore);
}

void WidenBounds(int player, Dressed& d, std::uintptr_t mesh) {
    if (!mesh || (mesh == d.mesh && IndexOf(mesh) == d.meshIndex)) return;
    RestoreBounds(player, d);
    d.mesh = mesh;
    d.meshIndex = IndexOf(mesh);
    d.bounds = Read<float>(mesh + g_f.boundsScale);
    SetBounds(mesh, kBoundsScale);
    log::Line("rig: player %d's body bounds scale %.1f (the game had %.2f)", player + 1, kBoundsScale, d.bounds);
}

void FaceTheAim(int player, Dressed& d, std::uintptr_t pawn) {
    if (!g_twist.refresh) return;
    const std::uintptr_t handler = Read<std::uintptr_t>(pawn + g_twist.handler);
    if (!handler || (handler == d.handler && IndexOf(handler) == d.handlerIndex)) return;
    if (!Read<std::uintptr_t>(handler + g_twist.abilities)) return;
    RestoreTwistArc(player, d);
    d.handler = handler;
    d.handlerIndex = IndexOf(handler);
    d.twistArc = Read<float>(handler + g_twist.arc);
    SetTwistArc(handler, 0);
    log::Line("rig: player %d's body stands facing the aim (the game let it %.0f degrees off)", player + 1, d.twistArc);
}

void FindTwistArc(const cu::Objects& objects) {
    const char* paths[] = {
        "/Script/TheAscent.TheAscentPlayerCharacter",
        "/Script/TheAscent.TheAscentPlayerInputHandlerComponent",
        "/Script/TheAscent.TheAscentPlayerInputHandlerComponent:OnBlockTagsChanged",
    };
    const auto t = objects.FindPaths({paths[0], paths[1], paths[2]});
    try {
        g_twist.handler = Offset(t[0], paths[0], "PlayerInputHandlerComponent", "ObjectProperty");
        g_twist.arc = Offset(t[1], paths[1], "mDefaultAimTwistArc", "FloatProperty");
        g_twist.abilities = Offset(t[1], paths[1], "GASComponent", "ObjectProperty");
        if (!t[2]) throw std::runtime_error(std::string(paths[2]) + " is not loaded");
        if (!g_refl->Properties(t[2]).empty()) throw std::runtime_error(std::string(paths[2]) + " takes parameters");
        g_twist.refresh = t[2];
    } catch (const std::exception& e) {
        log::Line("rig: standing, the body stays off the aim as far as the game lets it: %s", e.what());
    }
}

}  // namespace

void Install(const ue::Discovery& discovery, const cu::Reflection& refl, skeleton::Animator& animator) {
    g_d = &discovery;
    g_refl = &refl;
    g_animator = &animator;
    g_parentBoneSpace = cu::EnumByte(discovery.objects, "/Script/Engine.ERelativeTransformSpace", "RTS_ParentBoneSpace");
    const std::uintptr_t pe = discovery.processEvent;
    const char* paths[] = {
        "/Script/Engine.Character",                             // 0
        "/Script/TheAscent.TheAscentPlayerCharacter",           // 1
        "/Script/TheAscent.TheAscentPlayerInteractionComponent",  // 2
        "/Script/Engine.SphereComponent",                       // 3
        "/Script/TheAscent.TAInteractionEvaluator",             // 4
        "/Script/Engine.PrimitiveComponent",                    // 5
        "/Script/UMG.Widget",                                   // 6
        "/Script/Engine.Actor",                                 // 7
        "/Script/Engine.SceneComponent",                        // 8
    };
    const auto t = discovery.objects.FindPaths(std::vector<std::string>(std::begin(paths), std::end(paths)));
    g_f.mesh = Offset(t[0], paths[0], "Mesh", "ObjectProperty");
    g_f.interaction = Offset(t[1], paths[1], "InteractionComponent", "ObjectProperty");
    g_f.sphere = Offset(t[2], paths[2], "PlayerInteractionSphere", "ObjectProperty");
    g_f.evaluator = Offset(t[2], paths[2], "Evaluator", "ObjectProperty");
    g_f.sphereRadius = Offset(t[3], paths[3], "SphereRadius", "FloatProperty");
    g_f.angleScore = Offset(t[4], paths[4], "AngleScoreModifier", "FloatProperty");
    g_f.boundsScale = Offset(t[5], paths[5], "BoundsScale", "FloatProperty");
    g_f.visibility = Offset(t[6], paths[6], "Visibility", "EnumProperty");
    g_f.root = Offset(t[7], paths[7], "RootComponent", "ObjectProperty");
    g_f.attachParent = Offset(t[8], paths[8], "AttachParent", "ObjectProperty");
    g_f.attachSocket = Offset(t[8], paths[8], "AttachSocketName", "NameProperty");
    g_f.relativeLocation = Offset(t[8], paths[8], "RelativeLocation", "StructProperty");
    g_f.relativeRotation = Offset(t[8], paths[8], "RelativeRotation", "StructProperty");
    FindTwistArc(discovery.objects);
    g_setVisibility = cu::ScriptFunction(refl, pe, "/Script/UMG.Widget:SetVisibility");
    g_setSphereRadius = cu::ScriptFunction(refl, pe, "/Script/Engine.SphereComponent:SetSphereRadius");
    g_setBoundsScale = cu::ScriptFunction(refl, pe, "/Script/Engine.PrimitiveComponent:SetBoundsScale");
    g_componentLocation = cu::ScriptFunction(refl, pe, "/Script/Engine.SceneComponent:K2_GetComponentLocation");
    g_componentRotation = cu::ScriptFunction(refl, pe, "/Script/Engine.SceneComponent:K2_GetComponentRotation");
    g_aimingHigh = cu::ScriptFunction(refl, pe, "/Script/TheAscent.TACharacter:IsAimingHigh");
    // Since the game's 2026-11-19 update the gun keeps no fire point component
    // (FirePoint is null); it works the point out itself.
    g_firePointLocation = cu::ScriptFunction(refl, pe, "/Script/TheAscent.TheAscentGunWeaponBase:GetFirePointWorldLocation");
    g_firePointRotation = cu::ScriptFunction(refl, pe, "/Script/TheAscent.TheAscentGunWeaponBase:GetFirePointWorldRotation");
    g_setVisibility.Param("InVisibility", sizeof(std::uint8_t));
    g_collapsed = cu::EnumByte(discovery.objects, "/Script/UMG.ESlateVisibility", "Collapsed");
    g_setSphereRadius.Param("InSphereRadius", sizeof(float));
    g_setSphereRadius.Param("bUpdateOverlaps", sizeof(std::uint8_t));
    g_setBoundsScale.Param("NewBoundsScale", sizeof(float));
    g_componentLocation.Param("ReturnValue", sizeof(Vec3f));
    g_componentRotation.Param("ReturnValue", sizeof(Rot3f));
    g_aimingHigh.Param("ReturnValue", sizeof(std::uint8_t));
    g_firePointLocation.Param("ReturnValue", sizeof(Vec3f));
    g_firePointRotation.Param("ReturnValue", sizeof(Rot3f));
    static Holder holder;
    g_holder = &holder;
    animator.Add(holder);
    log::Line("rig: in first person the name tag is hidden, the reach is %.0f cm with the facing %.0fx as weighty, the "
              "body's bounds %.1fx, and the gun is held ahead of the eye",
              kReachCm, kFacingWeight, kBoundsScale);
}

void Dress(const Frame& frame) {
    Dressed& d = g_dressed[static_cast<std::size_t>(frame.player)];
    if (d.pawn != frame.pawn || d.pawnIndex != IndexOf(frame.pawn)) {
        Undress(frame.player);
        d.pawn = frame.pawn;
        d.pawnIndex = IndexOf(frame.pawn);
    }
    HideNameTag(frame, d);
    const std::uintptr_t component = Read<std::uintptr_t>(frame.pawn + g_f.interaction);
    const std::uintptr_t sphere = component ? Read<std::uintptr_t>(component + g_f.sphere) : 0;
    const std::uintptr_t evaluator = component ? Read<std::uintptr_t>(component + g_f.evaluator) : 0;
    WidenReach(frame.player, d, sphere);
    WeighFacing(frame.player, d, evaluator);
    const std::uintptr_t mesh = Read<std::uintptr_t>(frame.pawn + g_f.mesh);
    WidenBounds(frame.player, d, mesh);
    FaceTheAim(frame.player, d, frame.pawn);
    cu::ScriptFunction::Frame high(g_aimingHigh);
    high.Call(frame.pawn);
    const bool aiming = (high.Get<std::uint8_t>("ReturnValue") & 1u) != 0;
    const double sightsUp = 1.0 - d.sights.Update(aiming, GetTickCount64());
    g_holder->Want(frame.player, {mesh, mesh ? IndexOf(mesh) : -1, frame.gun, frame.gun ? IndexOf(frame.gun) : -1, frame.eye,
                                  frame.aim, frame.aimPoint, sightsUp, GetTickCount64()});
}

float AimTwistArc(std::uintptr_t pawn) {
    if (!g_twist.refresh) return 0;
    const std::uintptr_t handler = Read<std::uintptr_t>(pawn + g_twist.handler);
    return handler ? Read<float>(handler + g_twist.arc) : 0;
}

void Undress(int player) {
    Dressed& d = g_dressed[static_cast<std::size_t>(player)];
    if (!d.pawn) return;
    // A character the engine replaced may be gone; what was changed on it went with it.
    if (Live(d.pawn, d.pawnIndex) && d.tag && NameTag(d.pawn) == d.tag) {
        SetVisibility(d.tag, d.tagVisibility);
        log::Line("rig: player %d's name tag is shown again", player + 1);
    }
    RestoreReach(player, d);
    RestoreFacing(player, d);
    RestoreBounds(player, d);
    RestoreTwistArc(player, d);
    g_holder->Want(player, {});
    d = Dressed{};
}

}  // namespace uht::ascent::rig
