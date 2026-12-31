// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "two_eyes.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <utility>

#include <cameraunlock/logging/file_log.h>

#include "stereo/stereo_turns_d3d9.h"
#include "vr/standing.h"

namespace uht::source {
namespace {

namespace log = cameraunlock::logging;
namespace cu = ::cameraunlock::unreal;

// A script's own picture can have any shape, and one is no reason to give up on the player's.
constexpr int kMostMisshapen = 60;

cu::FVector ToUnreal(const Vec3& v) { return {v.x, v.y, v.z}; }

std::array<int, 2> SizeOf(const std::uint8_t* setup, const ViewFields& f) {
    std::array<int, 2> size;
    std::memcpy(&size[0], setup + f.width, 4);
    std::memcpy(&size[1], setup + f.height, 4);
    return size;
}

// The fields a frame drawn twice changes, given back after.
struct Kept {
    Kept(std::uint8_t* at, const EyeFields& eye, const ViewFields& view)
        : setup(at), size(std::max<std::size_t>(SpanOf(eye), view.fov + ViewFields::kThroughAngles)) {
        std::memcpy(bytes.data(), setup, size);
    }
    ~Kept() { std::memcpy(setup, bytes.data(), size); }
    Kept(const Kept&) = delete;
    Kept& operator=(const Kept&) = delete;
    std::array<std::uint8_t, TwoEyes::kMostSpan> bytes;
    std::uint8_t* const setup;
    const std::size_t size;
};

// The game's own scope is not drawn meanwhile. A null `flag` is none that is up. A frame the engine jumps out of leaves the
// flag at 0, since its weapon may be gone by the next one: the scope is then the game's again when it is next raised.
struct ScopeDown {
    explicit ScopeDown(std::uint8_t* flag) : at(flag), was(flag ? *flag : std::uint8_t{0}) {
        if (at) *at = 0;
    }
    ~ScopeDown() {
        if (at) *at = was;
    }
    ScopeDown(const ScopeDown&) = delete;
    ScopeDown& operator=(const ScopeDown&) = delete;
    std::uint8_t* const at;
    const std::uint8_t was;
};

}  // namespace

TwoEyes::Drawing::Drawing(TwoEyes& eyes) : eyes_(eyes) {
    // The stack grows down, so what a frame still being drawn calls is below it.
    if (eyes_.outermost_ && this >= eyes_.outermost_) eyes_.Abandon();
    slot_ = eyes_.game_.Slot();
    eye_ = std::exchange(eyes_.eye_, std::nullopt);
    if (const PlayerView* const view = eyes_.game_.ViewOf(slot_)) view_ = *view;
    outer_ = !eyes_.outermost_;
    if (outer_) {
        eyes_.TakeBack();
        eyes_.outermost_ = this;
        eyes_.thread_.store(GetCurrentThreadId());
    }
}

TwoEyes::Drawing::~Drawing() {
    if (outer_) {
        eyes_.thread_.store(0);
        eyes_.outermost_ = nullptr;
        eyes_.eye_.reset();
        return;
    }
    eyes_.eye_ = eye_;
    if (!eyes_.twice_) return;
    PlayerView* const view = eyes_.game_.ViewOf(slot_);
    if (view && eyes_.game_.Fields()) *view = view_;
}

// The engine takes nothing off its stack of views but what is popped, so one it jumped away from would stay for good. The
// ones it pushes itself come and go above that.
void TwoEyes::TakeBack() {
    if (!pushed_ || pushed_->stack.top() != pushed_->at) return;
    pushed_->stack.pop();
    pushed_.reset();
}

void TwoEyes::Abandon() {
    TakeBack();
    if (!outermost_) return;
    if (twice_ && !std::exchange(saidAbandoned_, true)) log::Line("view: the engine left a frame before it was drawn; the next one starts afresh");
    thread_.store(0);
    outermost_ = nullptr;
    eye_.reset();
    twice_ = false;
}

void TwoEyes::DrawFrame(std::uint8_t* setup, int whatToDraw, const Draw& draw) {
    const Drawing now(*this);
    const bool both = now.Outer() && Shown() && OnePlayerFrame(setup, whatToDraw);
    if (!both || !Shown()->HeadsetUp() || !DrawInside(setup, whatToDraw, draw)) {
        if (now.Outer() && (whatToDraw & kDrawHud)) body_.reset(), aimDepth_ = {};
        SavedView saved;
        const bool posed = game_.Pose(setup, saved);
        const std::uint32_t from = posed ? game_.Fields()->fov : 0;
        if (!posed || !both || Shown()->HeadsetUp() || !DrawDeep(setup, whatToDraw, draw)) draw(setup, whatToDraw);
        if (posed) std::memcpy(setup + from, saved.data(), saved.size());
    }
    // A view drawn spends its carry: a later view's pass with no CalcViewModelView before it is turned.
    if (PlayerView* const view = game_.ViewOf(game_.Slot())) view->carried = false;
}

// One player's view fills the screen, and it is theirs that is being drawn, not a picture in it.
bool TwoEyes::OnePlayerFrame(const std::uint8_t* setup, int whatToDraw) {
    if (!(whatToDraw & kDrawHud) || game_.Slot() != 0) return false;
    if (!Shown()->FrameBegins() || !game_.Alone() || !game_.Fields()) return false;
    const std::array<int, 2> size = SizeOf(setup, *game_.Fields());
    return Shown()->Ready(size[0], size[1]) && Fits(setup, size[0], size[1]);
}

// Whether 3D and VR find the fields where the view that is drawn has them.
bool TwoEyes::Fits(const std::uint8_t* setup, int width, int height) {
    if (fits_) return *fits_;
    const EyeFields& at = Shown()->Fields();
    const ViewFields& fields = *game_.Fields();
    if (SpanOf(at) > kMostSpan || !Readable(setup, SpanOf(at)) || at.fov != fields.fov || at.zNear != fields.ZNear()) {
        fits_ = false;
        Shown()->Refuse("the engine reads its field of view at " + Hex(at.fov) + " of a view and the frames have it at " + Hex(fields.fov));
        return false;
    }
    if (IsShape(setup, at, width, height)) {
        fits_ = true;
        return true;
    }
    if (++misshapen_ < kMostMisshapen) return false;
    fits_ = false;
    Shown()->Refuse("a view of " + std::to_string(width) + " x " + std::to_string(height) + " does not have its shape at " + Hex(at.aspect));
    return false;
}

// Draws the frame for the eyes of a player inside the game; false where it is to be drawn flat.
bool TwoEyes::DrawInside(std::uint8_t* setup, int whatToDraw, const Draw& draw) {
    const vr::View* const lenses = Shown()->Lenses();
    PlayerView* const player = lenses ? game_.ViewOf(0) : nullptr;
    if (!player || !game_.Plays()) return false;

    const EyeFields& at = Shown()->Fields();
    const ViewFields& fields = *game_.Fields();
    const Kept kept(setup, at, fields);
    twice_ = true;
    const SourceView clean = ReadView(setup, fields);
    const std::array<int, 2> size = SizeOf(setup, fields);
    const Vec3 from = ToNeutral(clean.origin);
    const Rot facing = ToNeutral(clean.angles);
    const cu::FRotator faces{facing.pitch, facing.yaw, facing.roll};
    const cu::FQuat4d base = headset::Base(faces, vr::AimLimitsOf(*lenses), body_);
    body_ = base;
    const cu::FVector off = headset::FromClean(
        ToUnreal(from), headset::Rise(*lenses, base, scale_.cmPerMetre), headset::Lean(*lenses, base, scale_.cmPerMetre),
        [&](const cu::FVector& at, const cu::FVector& rise) { return game_.Rise({at.X, at.Y, at.Z}, rise, clean.zNear); },
        [&](const cu::FVector& at, const cu::FVector& lean) { return game_.Lean({at.X, at.Y, at.Z}, lean, clean.zNear); });
    const headset::Place head = headset::Head(*lenses, base, ToUnreal(from), off);
    const std::array<headset::Place, 2> eyes{headset::EyeOf(*lenses, 0, head, scale_.cmPerMetre), headset::EyeOf(*lenses, 1, head, scale_.cmPerMetre)};
    const cu::FRotator turned = cu::QuatToRotator(head.turn);
    game_.Stands(headset::HeadOff(turned, faces));

    const Symmetric all = Around(*lenses);
    const float fov = all.Fov(), aspect = all.Aspect();
    FrameViews frame = game_.NewFrame();
    frame.cleanOrigin = clean.origin, frame.cleanAngles = clean.angles;
    frame.posedOrigin = ToSource(Vec3{head.at.X, head.at.Y, head.at.Z});
    frame.posedAngles = ToSource(Rot{turned.Pitch, turned.Yaw, turned.Roll});
    frame.fov = fov, frame.fovViewmodel = fov, frame.width = size[0], frame.height = size[1];
    frame.inside = true;
    player->last = frame;
    const double reach = vr::kFarAimMetres * scale_.cmPerMetre / kInchToCm;
    const Vec3 way = ToNeutral(Forward(clean.angles));
    const cu::FVector ahead{way.x / kInchToCm, way.y / kInchToCm, way.z / kInchToCm};
    const double along = game_.AimedAt(frame, reach) * kInchToCm;
    auto marks = headset::AimMarks(eyes, ToUnreal(from), ahead, scale_.cmPerMetre, along, aimDepth_, game_.NowMs());
    // On a screen at the engine's 90 degrees across 4:3 it is this large. The headset's world stays level while the game
    // rolls its camera back upright after a portal in the floor, so the reticle does too.
    headset::LayReticle(marks, eyes, cu::QuatFromEulerDeg(faces.Pitch, faces.Yaw, 0), scale_.cmPerMetre,
                        static_cast<float>(0.75 * stereo::TurnsD3D9::kReticlePart));
    const double times = game_.Magnifies(clean, size[0], size[1]);
    std::optional<std::array<vr::Glass, 2>> glass;
    if (Shown()->KeepsGlass(times > 1)) {
        const double depth = glassDepth_.Update(static_cast<float>(along / scale_.cmPerMetre), game_.NowMs()) * scale_.cmPerMetre;
        const cu::FVector aimed{from.x + ahead.X * depth, from.y + ahead.Y * depth, from.z + ahead.Z * depth};
        glass = headset::GlassAt(eyes, head.at, aimed, cu::QuatFromEulerDeg(faces.Pitch, faces.Yaw, faces.Roll), scale_.cmPerMetre);
        if (!(*glass)[0].shown) glass.reset();
        else for (vr::Glass& one : *glass) one.cross = scale_.glassCross;
    }
    // Asked after Magnifies, which reads the flag too. The held weapon is in front of the eye while its scope is up.
    // Without the glass nothing would be in their place, so the game's own scope and weapon stay.
    std::uint8_t* const own = game_.OwnScope();
    const ScopeDown down(glass ? own : nullptr);
    if (down.at) whatToDraw &= ~kDrawWeapon;
    else if (own && times > 1 && !std::exchange(saidOwnScope_, true)) log::Line("vr: the scope's glass is not drawn, so the game's own scope stays in the headset and magnifies nothing");
    const int slot = Shown()->BeginInside(size[0], size[1], marks, glass);
    if (glass) {
        // From the clean eye along the clean aim: nothing of the head goes into it. The engine culls by the shape as well.
        Put(setup, fields.fov, vr::GlassFovDeg(times));
        Put(setup, at.aspect, 1.0f);
        PutWhole(setup, at);
        Shown()->GlassDraws();
        draw(setup, (whatToDraw & ~(kDrawWeapon | kDrawHud)) | kNoMonitors);
        Shown()->GlassDrawn();
    }
    Put(setup, fields.fov, fov);
    Put(setup, fields.FovViewmodel(), fov);
    const auto eye = [&](std::size_t i) {
        const cu::FRotator r = cu::QuatToRotator(eyes[i].turn);
        const Vec3 origin = ToSource(Vec3{eyes[i].at.X, eyes[i].at.Y, eyes[i].at.Z});
        const Rot angles = ToSource(Rot{r.Pitch, r.Yaw, r.Roll});
        const Part part = PartOf(lenses->eyes[i].fov, all);
        WriteView(setup, fields, origin, angles);
        PutPart(setup, at, part, aspect);
        eye_ = EyeDrawn{true, origin, angles, origin, part, fov, aspect};
    };
    eye(0);
    Shown()->LeftDraws();
    draw(setup, whatToDraw & ~kDrawHud);
    Shown()->LeftDrawn();
    eye(1);
    const vr::Edges left = headset::EdgesOf(lenses->eyes[0].fov);
    Shown()->RightDraws(slot, true, (left.right - left.left) / (left.up - left.down));
    draw(setup, whatToDraw | kNoMonitors);
    Shown()->RightDrawn();
    twice_ = false;
    return true;
}

// Draws the frame once for each eye in 3D, with the pose in `setup` already.
bool TwoEyes::DrawDeep(std::uint8_t* setup, int whatToDraw, const Draw& draw) {
    const PlayerView* const player = game_.ViewOf(0);
    const std::optional<stereo::Plan> plan = player && player->last ? Shown()->BeginDeep() : std::nullopt;
    if (!plan) return false;
    twice_ = true;
    // The view model's own steps may write it while the left eye is drawn.
    const FrameViews f = *player->last;
    const double scaleX = 1 / std::tan(f.fov * 3.14159265358979323846 / 360);
    stereo::Depth depth = plan->depth;
    // As the crosshair's own trace goes.
    const double along = game_.AimedAt(f, scale_.reticleCm / kInchToCm);
    const Vec3 way = Forward(f.cleanAngles), shot{f.cleanOrigin.x + way.x * along, f.cleanOrigin.y + way.y * along, f.cleanOrigin.z + way.z * along};
    double x = 0, y = 0;
    if (Project(shot, f.posedOrigin, f.posedAngles, f.fov, f.width, f.height, x, y)) {
        const Vec3 ahead = Forward(f.posedAngles);
        const double distance = (shot.x - f.posedOrigin.x) * ahead.x + (shot.y - f.posedOrigin.y) * ahead.y + (shot.z - f.posedOrigin.z) * ahead.z;
        if (distance > 1) depth = Shown()->AimAt(plan->slot, static_cast<float>(x / f.width), static_cast<float>(y / f.height), distance);
    }
    const double apart = stereo::Separation(depth, scaleX);
    const Vec3 right = RightOf(f.posedAngles);
    const auto aside = [&](double by) { return Vec3{f.posedOrigin.x + right.x * by, f.posedOrigin.y + right.y * by, f.posedOrigin.z + right.z * by}; };
    draw(setup, whatToDraw & ~kDrawHud);
    Shown()->LeftDrawn();
    const Vec3 there = aside(apart);
    WriteView(setup, *game_.Fields(), there, f.posedAngles);
    EyeDrawn eye;
    eye.origin = there, eye.angles = f.posedAngles;
    eye.weapon = HasOwnWeaponFov(f) ? aside(WeaponSeparation(apart, f.fov, f.fovViewmodel)) : there;
    eye_ = eye;
    Shown()->RightDraws(plan->slot, false, 0);
    draw(setup, whatToDraw | kNoMonitors);
    Shown()->RightDrawn();
    twice_ = false;
    return true;
}

bool TwoEyes::ForLens() const { return thread_.load() == GetCurrentThreadId() && twice_ && eye_ && eye_->inside; }

void TwoEyes::ListWorld(const ViewStack& stack, const std::function<void()>& build) {
    if (thread_.load() != GetCurrentThreadId() || !eye_ || !eye_->inside || stack.size > kMostView) return build();
    const std::uint8_t* const top = stack.top();
    if (!Readable(top, stack.size) || !IsCut(top, Shown()->Fields())) return build();
    alignas(16) std::array<std::uint8_t, kMostView> whole;
    std::memcpy(whole.data(), top, stack.size);
    PutWhole(whole.data(), Shown()->Fields());
    stack.push(whole.data());
    pushed_ = Pushed{stack, stack.top()};
    build();
    pushed_.reset();
    stack.pop();
}

PushedForLens::PushedForLens(const TwoEyes& eyes, std::uint8_t* view) {
    const std::optional<EyeDrawn>& eye = eyes.eye_;
    if (!eye || !eye->inside || !view) return;
    const EyeFields& at = eyes.Shown()->Fields();
    size_ = SpanOf(at);
    if (!Readable(view, size_) || !IsCut(view, at)) return;
    view_ = view;
    std::memcpy(bytes_.data(), view, size_);
    const SourceView v = ReadView(view, *eyes.game_.Fields());
    if (const auto part = PartOfPushed({v.origin, v.angles}, v.fov, {eye->origin, eye->angles}, eye->fov, eye->part)) PutPart(view, at, *part, eye->aspect);
    else PutWhole(view, at);
}

PushedForLens::~PushedForLens() {
    if (view_) std::memcpy(view_, bytes_.data(), size_);
}

}  // namespace uht::source
