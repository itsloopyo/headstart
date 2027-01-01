// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <array>
#include <WinSock2.h>
#include <WS2tcpip.h>
#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <span>
#include <string>
#include <vector>

#include "check.h"
#include "code.h"
#include "engine_frame.h"
#include "eyes_math.h"
#include "exports.h"
#include "frame.h"
#include "game.h"
#include "lean.h"
#include "path.h"
#include <cameraunlock/memory/process_memory.h>
#include "profile.h"
#include "reticle.h"
#include "reticle_slots.h"
#include "screen_beam.h"
#include "view_hook.h"
#include "game_fov.h"
#include "weapon.h"
#include "../../common/tests/profile_dirs.h"

// This test program exports a class and a variable the way an engine does, so
// the export index, the signatures, the code readers and the paths run against
// real MSVC output.
class __declspec(dllexport) TestCamera {
public:
    __declspec(noinline) TestCamera();
    bool Ready() const;
    float Fov() const;
    int Mode(int add) const;
    int Sum7(int a, int b, int c, int d, int e, int f, int g) const;
    int Sum8(int a, int b, int c, int d, int e, int f, int g, int h) const;
    TestCamera* Self();
    __declspec(noinline) void Look(const float* back, const float* up, const float* position);

    char pad_[0x40];
    float fov_;
    int mode_;
    bool ready_;
};

TestCamera::TestCamera() : pad_{}, fov_(75.0f), mode_(3), ready_(true) {
    // Kept out of line so the static instance below is built by a call.
    std::memset(pad_, 0x11, sizeof(pad_));
}
bool TestCamera::Ready() const { return ready_; }
float TestCamera::Fov() const { return fov_; }
int TestCamera::Mode(int add) const { return mode_ + add; }
int TestCamera::Sum7(int a, int b, int c, int d, int e, int f, int g) const { return mode_ + a + b + c + d + e + f + g; }
int TestCamera::Sum8(int a, int b, int c, int d, int e, int f, int g, int h) const { return mode_ + a + b + c + d + e + f + g + h; }
TestCamera* TestCamera::Self() { return this; }
void TestCamera::Look(const float* back, const float* up, const float* position) {
    fov_ = back[0] + up[0] + position[0];
}

// A camera drawn through its own function, for the view hook run whole: it keeps the eye it was handed.
class __declspec(dllexport) TestView {
public:
    __declspec(noinline) void Draw(const float* back, const float* up, const float* position);
    __declspec(noinline) float Fov() const;
    __declspec(noinline) void SetFov(float deg);
    __declspec(noinline) const float* World() const;  // its axes and position, as rows
    __declspec(noinline) const float* Projection() const;

    volatile float rad_ = 1;
    float eye_[3] = {};
    float apart_[173] = {};  // so the linker does not fold World and Projection with other getters
    float world_[12] = {};
    float projection_ = 1;
};
void TestView::Draw(const float* back, const float* up, const float* position) {
    const float right[3] = {up[1] * back[2] - up[2] * back[1], up[2] * back[0] - up[0] * back[2], up[0] * back[1] - up[1] * back[0]};
    for (int i = 0; i < 3; ++i) {
        eye_[i] = position[i];
        const float row[4] = {right[i], up[i], back[i], position[i]};
        std::copy(row, row + 4, world_ + 4 * i);
    }
}
const float* TestView::World() const { return world_; }
const float* TestView::Projection() const { return &projection_; }
// Kept in radians, as Chrome keeps it, so the getter rounds what was set.
constexpr float kTestDeg = 57.29578f;
float TestView::Fov() const { return rad_ * kTestDeg; }
void TestView::SetFov(float deg) { rad_ = deg / kTestDeg; }
__declspec(dllexport) int g_testInMenu = 0;
__declspec(dllexport) int g_testCoop = 0;
// The ways a game uses the getter: to project onto the picture, to ease the camera from where it is
// (Chrome's car camera, which ends in a jump to the setter), and to hand the FOV to another camera
// (Chrome's interface one).
__declspec(noinline) float ProjectedFov(const TestView& view) { return view.Fov(); }
__declspec(noinline) void EaseFov(TestView& view, float step) { view.SetFov(view.Fov() + step); }
// Fits a gun to its own FOV, and reads where the camera is for anything else.
__declspec(noinline) std::array<float, 12> GunCamera(const TestView& view) {
    std::array<float, 12> out;
    const float scale = *view.Projection();
    std::copy_n(view.World(), 12, out.begin());
    for (float& f : out) f *= scale;
    return out;
}
__declspec(noinline) std::array<float, 12> WorldCamera(const TestView& view) {
    std::array<float, 12> out;
    std::copy_n(view.World(), 12, out.begin());
    return out;
}
__declspec(noinline) void CopyFov(TestView& to, const TestView& from) { to.SetFov(from.Fov()); }

// A handle that holds the camera in its second pointer, the way Chrome's
// IGame holds the game object it forwards to.
class __declspec(dllexport) TestHandle {
public:
    int Mode(int add) const;

    void* engine_;
    TestCamera* camera_;
};
int TestHandle::Mode(int add) const { return camera_->Mode(add); }

class __declspec(dllexport) TestHud {
public:
    __declspec(noinline) void Draw();
    __declspec(noinline) void Point(float x, float y, float z, unsigned colour, float u, float v);
    float Distance() const;
    __declspec(noinline) int Print(char* out, std::size_t size);

    float distance_ = 25.0f;
    float lastX_ = 0;
};
void TestHud::Draw() { Point(640, 360, 0, 0xFFFFFFFF, 0, 0); }
void TestHud::Point(float x, float y, float z, unsigned colour, float u, float v) { lastX_ = x + y + z + static_cast<float>(colour) + u + v; }
float TestHud::Distance() const { return distance_; }
// Not a leaf: what it does after the print keeps a frame, so its code has an unwind entry.
int TestHud::Print(char* out, std::size_t size) {
    const int n = std::snprintf(out, size, "uht test %4.2f m", distance_);
    lastX_ = static_cast<float>(n);
    return n;
}

// What holds a TestHud and draws it, as X-Ray's CHUDTarget holds its crosshair.
class __declspec(dllexport) TestTarget {
public:
    __declspec(noinline) void Render();
    float range_ = 12.5f;
    TestHud hud_;
};
void TestTarget::Render() {
    hud_.Draw();
    range_ += 1;
}

// A light set through its vtable, as X-Ray's renderer sets its lights.
class __declspec(dllexport) TestLight {
public:
    virtual ~TestLight() = default;
    virtual void SetRotation(const float* direction, const float* right);
    virtual void SetPosition(const float* position);
    float place_[3] = {1, 2, 3};
};
void TestLight::SetRotation(const float* direction, const float* right) { place_[0] = direction[0] + right[0]; }
void TestLight::SetPosition(const float* position) { place_[2] = position[2] * 2; }

// Places a light twice through its vtable.
__declspec(dllexport) __declspec(noinline) void TestPlace(TestLight* light, const float* position) {
    light->SetPosition(position);
    light->SetPosition(position + 3);
}

// A level's name, as Chrome's ILevel::GetLevelName gives it.
const char* g_testLevelName = "levels/Menu_Lvl_New";
__declspec(dllexport) __declspec(noinline) const char* TestLevelName() { return g_testLevelName; }

// A device with the screen size in a second base, as X-Ray's CRenderDevice
// holds CRenderDeviceData.
class __declspec(dllexport) TestBase {
public:
    virtual ~TestBase() = default;
    virtual int Kind() const { return 1; }
    int base_ = 0;
};
struct __declspec(dllexport) TestScreen {
    unsigned Width() const;
    unsigned width_ = 640;
    unsigned height_ = 360;
};
unsigned TestScreen::Width() const { return width_; }
class __declspec(dllexport) TestDevice : public TestBase, public TestScreen {
public:
    __declspec(noinline) TestDevice();
    int Kind() const override;
};
TestDevice::TestDevice() { base_ = 2; }
int TestDevice::Kind() const { return 2 + base_; }

// A light whose second base has virtual functions too, so its objects hold
// two vtables.
class __declspec(dllexport) TestTwoFaced : public TestLight, public TestBase {
public:
    void SetPosition(const float* position) override;
};
void TestTwoFaced::SetPosition(const float* position) { place_[1] = position[1] * 3; }

// Classes overriding a virtual function of the base they hold second. When
// the first base declares it too, as X-Ray's CHudItemObject overrides
// CObject::UpdateCL, the second base's vtable holds a thunk that moves `this`
// back to the class; when only the second does, the override takes the
// second base's `this` and sits in its vtable itself.
class __declspec(dllexport) TestFirst {
public:
    virtual ~TestFirst() = default;
    virtual int Kind() const { return first_; }
    int first_ = 4;
};
class __declspec(dllexport) TestKindly : public TestFirst, public TestBase {
public:
    // clang-cl would otherwise inline the body into the thunk, leaving no
    // jump for the backend to follow.
    __declspec(noinline) int Kind() const override;
};
int TestKindly::Kind() const { return 7 + base_ * 3 + first_; }
class __declspec(dllexport) TestPlain {
public:
    virtual ~TestPlain() = default;
    int plain_ = 5;
};
class __declspec(dllexport) TestKindlier : public TestPlain, public TestBase {
public:
    int Kind() const override;
};
int TestKindlier::Kind() const { return 11 + base_ * 5 + plain_; }

// A camera that copies its place into a second camera of its own, as X-Ray's
// CActorCameraManager copies its camera into the weapon's.
class __declspec(dllexport) TestRig {
public:
    float EyeX() const;
    __declspec(noinline) void Update();
    float eye_[3] = {1, 2, 3};
    float other_ = 0;
    float hud_[3] = {};
};
float TestRig::EyeX() const { return eye_[0]; }
void TestRig::Update() {
    std::memcpy(hud_, eye_, sizeof(eye_));
    other_ = static_cast<float>(std::strlen(TestLevelName()));
}

// A ray pick as X-Ray's rain makes one: it reads nothing of its object and
// shortens the range it is handed to the hit, here on the floor at y = 0.
class __declspec(dllexport) TestRain {
public:
    __declspec(noinline) int RayPick(const float* start, const float* direction, float& range, int target);
};
int TestRain::RayPick(const float* start, const float* direction, float& range, int target) {
    if (target != 3 || !(direction[1] < 0)) return 0;
    const float hit = start[1] / -direction[1];
    if (hit > range) return 0;
    range = hit;
    return 1;
}

// A UI element as Chrome's: two per-frame virtual functions the UI calls on
// it, which a subclass inherits, and the exported member functions it is
// moved with. Its local space is the window's pixels halved, so a move reads
// back.
struct __declspec(dllexport) TestVec {
    float x, y, z;
};
class __declspec(dllexport) TestElement {
public:
    virtual ~TestElement() = default;
    virtual void PostUpdate();
    virtual void PostHierarchy();
    __declspec(noinline) TestVec GetPos() const;
    __declspec(noinline) TestVec GetCorner() const;
    __declspec(noinline) void SetPos(const TestVec& to);
    __declspec(noinline) TestElement* GetParent();
    __declspec(noinline) void ToLocal(float x, float y, float& lx, float& ly);
    __declspec(noinline) void SetVisible(bool on);
    __declspec(noinline) bool IsVisible() const;
    __declspec(noinline) TestVec GetScreenPos() const;
    __declspec(noinline) TestVec GetSize() const;
    __declspec(noinline) int GetChildrenCount();
    __declspec(noinline) TestElement* GetChild(int at);
    TestVec pos_{4, 5, 6};
    TestElement* children_[2] = {};
    int childCount_ = 0;
    TestElement* parent_ = nullptr;
    int updates_ = 0;
    bool visible_ = true;
};
void TestElement::PostUpdate() { updates_ += 1; }
void TestElement::PostHierarchy() { updates_ += 2; }
TestVec TestElement::GetPos() const { return pos_; }
// Anchored at its bottom right: a larger place moves the corner up and left.
TestVec TestElement::GetCorner() const { return {-pos_.x, -pos_.y, pos_.z}; }
void TestElement::SetPos(const TestVec& to) { pos_ = to; }
TestElement* TestElement::GetParent() { return parent_; }
void TestElement::ToLocal(float x, float y, float& lx, float& ly) {
    lx = x / 2;
    ly = y / 2;
}
void TestElement::SetVisible(bool on) { visible_ = on; }
bool TestElement::IsVisible() const { return visible_; }
// On a UI screen of 1920 x 1080 units, where a unit of place moves it 2 to
// the left and 3 down.
TestVec TestElement::GetScreenPos() const { return {100 - 2 * pos_.x, 50 + 3 * pos_.y, 0}; }
TestVec TestElement::GetSize() const { return parent_ ? TestVec{10, 10, 0} : TestVec{1920, 1080, 0}; }
int TestElement::GetChildrenCount() { return childCount_; }
TestElement* TestElement::GetChild(int at) { return children_[at]; }
class __declspec(dllexport) TestElementChild : public TestElement {
public:
    int extra_ = 0;
};
TestElementChild g_testElementChild;

// A GUI as Chrome's: a manager that finds a display list by a name it takes
// as a ttl::string_base<char> and an element in it by a C string path; the
// element's layout holds its offsets, and its parent maps a screen pixel to
// its own units at 3/4 scale about (960, 540), as a 2560 x 1440 screen maps
// onto a 1920 x 1080 canvas.
namespace ttl {
template <class C>
class string_base {
public:
    const C* chars_;
};
}  // namespace ttl
struct __declspec(dllexport) TestVec2 {
    float x, y;
};
class __declspec(dllexport) TestLayout {
public:
    __declspec(noinline) void SetLeft(float v);
    __declspec(noinline) void SetTop(float v);
    __declspec(noinline) float GetLeft() const;
    __declspec(noinline) float GetTop() const;
    float left_ = 0, top_ = 0;
};
void TestLayout::SetLeft(float v) { left_ = v; }
void TestLayout::SetTop(float v) { top_ = v; }
float TestLayout::GetLeft() const { return left_; }
float TestLayout::GetTop() const { return top_; }
class __declspec(dllexport) TestGuiElement {
public:
    __declspec(noinline) TestLayout* GetLayout();
    __declspec(noinline) TestGuiElement* GetParent();
    __declspec(noinline) bool MapScreenToLocal(const TestVec2& screen, TestVec& local);
    TestLayout layout_;
    TestGuiElement* parent_ = nullptr;
};
TestLayout* TestGuiElement::GetLayout() { return &layout_; }
TestGuiElement* TestGuiElement::GetParent() { return parent_; }
bool TestGuiElement::MapScreenToLocal(const TestVec2& screen, TestVec& local) {
    local = {(screen.x - 1280) * 0.75f + 960, (screen.y - 720) * 0.75f + 540, 0};
    return true;
}
class __declspec(dllexport) TestGuiManager {
public:
    __declspec(noinline) TestGuiElement* Find(const ttl::string_base<char>& list, const char* path);
    __declspec(noinline) int Count(const char* path);
    TestGuiElement layer_, crosshair_;
    bool up_ = true;
};
TestGuiElement* TestGuiManager::Find(const ttl::string_base<char>& list, const char* path) {
    return up_ && std::strcmp(list.chars_, "hud") == 0 && std::strcmp(path, "hud/crosshair") == 0 ? &crosshair_ : nullptr;
}
int TestGuiManager::Count(const char* path) { return static_cast<int>(std::strlen(path)); }
__declspec(dllexport) TestGuiManager g_testGui;
__declspec(dllexport) int g_testScreenWidth = 2560;
__declspec(dllexport) int g_testScreenHeight = 1440;

// A line cast as Dying Light 2's IGSObject::Raytrace makes one: a member call
// of twelve arguments that fills a hit record, moves the end point it is
// handed back to the hit (here on the floor at y = 0) and takes an empty
// span of objects by value.
struct TestSpan {
    const void* data;
    std::uint64_t count;
};
class __declspec(dllexport) TestWorld {
public:
    __declspec(noinline) unsigned char Trace(unsigned char type, void* record, const TestVec& from, TestVec& to, unsigned short a,
                                             bool b, void* ignore, unsigned flags, unsigned short c, long long mask, TestSpan span);
    int traces_ = 0;
    bool contact_ = false;  // the start is on a wall: the end comes back a hair behind it
};
unsigned char TestWorld::Trace(unsigned char type, void* record, const TestVec& from, TestVec& to, unsigned short a, bool b,
                               void* ignore, unsigned flags, unsigned short c, long long mask, TestSpan span) {
    ++traces_;
    const unsigned char* bytes = static_cast<const unsigned char*>(record);
    for (int i = 0; i < 0x40; ++i)
        if (bytes[i] != 0) return 0;
    if (type != 7 || a != 0 || b || ignore || flags != 0 || c != 0 || mask != 0x100 || span.data || span.count) return 0;
    if (contact_) {
        to = {from.x, from.y + 1e-5f, from.z};
        return 1;
    }
    if (!(from.y > 0) || !(to.y < 0)) return 0;
    const float t = from.y / (from.y - to.y);
    to = {from.x + (to.x - from.x) * t, 0, from.z + (to.z - from.z) * t};
    *static_cast<float*>(record) = 1;
    return 1;
}
TestWorld g_testWorld;

// A line cast as Dying Light's IGSObject::Raytrace makes one: eleven
// arguments, the object and the mode and filters only the game's own calls
// give. It hits the floor at y = 0 only with the ones the game's aim trace
// passes.
class __declspec(dllexport) TestRaycaster {
public:
    __declspec(noinline) unsigned char Raytrace(const void* cache, unsigned char mode, void* record, const TestVec& from, TestVec& to,
                                                unsigned short f, void* ignore, unsigned g, unsigned h, int i);
    int traces_ = 0;
};
int g_testPlayer = 0;
unsigned char TestRaycaster::Raytrace(const void* cache, unsigned char mode, void* record, const TestVec& from, TestVec& to,
                                      unsigned short f, void* ignore, unsigned g, unsigned h, int i) {
    ++traces_;
    if (cache || !record || mode != 0x37 || f != 3 || ignore != &g_testPlayer || g != 0 || h != 9 || i != 4044024) return 0;
    if (!(from.y > 0) || !(to.y < 0)) return 0;
    const float t = from.y / (from.y - to.y);
    to = {from.x + (to.x - from.x) * t, 0, from.z + (to.z - from.z) * t};
    return 1;
}
TestRaycaster g_testRaycaster;
__declspec(dllexport) float g_testNearClip = 0.2f;

// A vertex stream and a crosshair that writes its screen vertices into it, as
// X-Ray's CHUDCrosshair::OnRender does through RCache.Vertex.
class __declspec(dllexport) TestStream {
public:
    __declspec(noinline) void* Lock(unsigned count, unsigned stride, unsigned* offset);
    __declspec(noinline) void Unlock(unsigned count, unsigned stride);
    float buffer_[64] = {};
    unsigned uploaded_ = 0;
};
void* TestStream::Lock(unsigned count, unsigned stride, unsigned* offset) {
    *offset = 0;
    return count * stride <= sizeof(buffer_) ? buffer_ : nullptr;
}
void TestStream::Unlock(unsigned count, unsigned stride) { uploaded_ += count * stride; }
class __declspec(dllexport) TestCross {
public:
    __declspec(noinline) void Render();
    __declspec(noinline) void Finish();
    TestStream* stream_ = nullptr;
    int finished_ = 0;
};
void TestCross::Render() {
    unsigned offset = 0;
    auto* v = static_cast<float*>(stream_->Lock(2, 12, &offset));
    if (v) {
        v[0] = 640, v[1] = 360, v[3] = 650, v[4] = 360;
    }
    stream_->Unlock(2, 12);
    // Not a tail call: work after it keeps Finish a call.
    Finish();
    finished_ *= 3;
}
void TestCross::Finish() { finished_ += 1; }
// Another drawer on the same stream, which the crosshair's mode leaves alone.
extern "C" __declspec(dllexport) __declspec(noinline) void TestOtherDraw(TestStream* stream) {
    unsigned offset = 0;
    if (auto* v = static_cast<float*>(stream->Lock(1, 12, &offset))) v[0] = 1;
    stream->Unlock(1, 12);
    stream->uploaded_ += 1;
}

// tests/import_thunk.cpp: the address of an import reached through a linker thunk.
void* ThunkedImport();

__declspec(dllexport) int g_testCount = 7;
__declspec(dllexport) TestCamera* g_testCameraPtr = nullptr;
TestCamera g_testCamera;
TestDevice g_testDevice;
TestTwoFaced g_testTwoFaced;
TestKindly g_testKindly;
TestKindlier g_testKindlier;

namespace {

using namespace uht;
using namespace uht::exported;
using test::Near;
using test::Throws;
namespace xp = uht::exported::profile;

// Calls a path's function as the backend does, by its signature's shape.
std::optional<std::uint64_t> CallAsBackend(const Callee& c, std::span<const std::uint64_t> a) {
    std::uint64_t args[hooks::kArgs] = {};
    std::copy(a.begin(), a.end(), args);
    return hooks::CallFor(c.address, c.params, hooks::ShapeOf(c.params, c.returns, c.name), args);
}

// Bytes standing in for a function, at a fixed address.
class Bytes final : public cameraunlock::memory::Memory {
public:
    explicit Bytes(std::vector<std::uint8_t> b) : bytes_(std::move(b)) {}
    static constexpr std::uintptr_t kAt = 0x10000;
    bool Read(std::uintptr_t addr, void* out, std::size_t size) const override {
        if (addr < kAt || addr + size > kAt + bytes_.size()) return false;
        std::memcpy(out, bytes_.data() + (addr - kAt), size);
        return true;
    }

private:
    std::vector<std::uint8_t> bytes_;
};

// Hand-written code at Bytes::kAt.
struct Asm {
    std::vector<std::uint8_t> b;
    Asm& operator()(std::initializer_list<std::uint8_t> bytes) {
        b.insert(b.end(), bytes);
        return *this;
    }
    // `head`, then the 32-bit displacement that names `target` from the end
    // of the instruction, then `imm` bytes of immediate.
    Asm& To(std::initializer_list<std::uint8_t> head, std::uintptr_t target, std::size_t imm = 0) {
        b.insert(b.end(), head);
        const auto rel = static_cast<std::int32_t>(static_cast<std::int64_t>(target) -
                                                   static_cast<std::int64_t>(Bytes::kAt + b.size() + 4 + imm));
        for (int k = 0; k < 4; ++k) b.push_back(static_cast<std::uint8_t>(static_cast<std::uint32_t>(rel) >> (8 * k)));
        b.insert(b.end(), imm, 0);
        return *this;
    }
    // `head`, then `target` as an absolute 32-bit address (x86), then `imm`
    // bytes of immediate.
    Asm& At(std::initializer_list<std::uint8_t> head, std::uint32_t target, std::size_t imm = 0) {
        b.insert(b.end(), head);
        for (int k = 0; k < 4; ++k) b.push_back(static_cast<std::uint8_t>(target >> (8 * k)));
        b.insert(b.end(), imm, 0);
        return *this;
    }
};

// The unwind entries of one function at Bytes::kAt, `size` bytes long.
class OnePart final : public cameraunlock::memory::CodeMap {
public:
    explicit OnePart(std::size_t size) : part_{Bytes::kAt, Bytes::kAt + size} {}
    cameraunlock::memory::Range PartAt(std::uintptr_t at) const override { return at >= part_.begin && at < part_.end ? part_ : cameraunlock::memory::Range{}; }
    std::uintptr_t RootOf(std::uintptr_t at) const override { return at >= part_.begin && at < part_.end ? part_.begin : 0; }
    std::vector<cameraunlock::memory::Range> Parts(std::uintptr_t root) const override {
        return root == part_.begin ? std::vector<cameraunlock::memory::Range>{part_} : std::vector<cameraunlock::memory::Range>{};
    }

private:
    cameraunlock::memory::Range part_;
};

struct HandCode {
    Bytes mem;
    OnePart map;
    explicit HandCode(const Asm& a) : mem(a.b), map(a.b.size()) {}
};

bool ThrowsUndiscovered(const std::function<void()>& f) {
    try {
        f();
    } catch (const Undiscovered&) {
        return true;
    } catch (const std::exception&) {
    }
    return false;
}

void Decoration() {
    CHECK(DecoratedPrefix("ILevel::IsLoading") == "?IsLoading@ILevel@@");
    CHECK(DecoratedPrefix("g_pGameLevel") == "?g_pGameLevel@@");
    CHECK(DecoratedPrefix("CRenderDevice::CRenderDevice") == "??0CRenderDevice@@");
    CHECK(DecoratedPrefix("A::B::f") == "?f@B@A@@");
    CHECK(DecoratedPrefix("operator+").empty());

    // The same declarations as each build's compiler decorates them.
    const auto sig = [](const char* x64, const char* x86) {
        const char* d = kPointerSize == 8 ? x64 : x86;
        return ParseSignature(d, Undecorate(d));
    };
    Signature s = sig("?IsLoading@ILevel@@QEBA_NXZ", "?IsLoading@ILevel@@QBE_NXZ");
    CHECK(!s.data && s.member && s.type.kind == Kind::Bool && s.params.empty());
    s = sig("?ApplyDevice@CCameraManager@@QEAAXM@Z", "?ApplyDevice@CCameraManager@@QAEXM@Z");
    CHECK(s.member && s.type.kind == Kind::Void && s.params.size() == 1 && s.params[0].kind == Kind::Float);
    s = sig("?FromForwardUpPos@IBaseCamera@@UEAAXAEBVvec3@@00@Z", "?FromForwardUpPos@IBaseCamera@@UAEXABVvec3@@00@Z");
    CHECK(s.member && s.params.size() == 3 && s.params[2].kind == Kind::Pointer);
    s = sig("?g_pGameLevel@@3PEAVIGame_Level@@EA", "?g_pGameLevel@@3PAVIGame_Level@@A");
    CHECK(s.data && s.type.kind == Kind::Pointer);
    s = sig("?psHUD_Flags@@3U?$_flags@I@@A", "?psHUD_Flags@@3U?$_flags@I@@A");
    CHECK(s.data && s.type.kind == Kind::Value);
    s = sig("?g_bLoadRendering@@3HA", "?g_bLoadRendering@@3HA");
    CHECK(s.data && s.type.kind == Kind::Int && s.type.size == 4);
    s = sig("?Direction@CCameraManager@@QEBA?AU?$_vector3@M@@XZ", "?Direction@CCameraManager@@QBE?AU?$_vector3@M@@XZ");
    CHECK(s.member && s.type.kind == Kind::Value);
    s = sig("?ResetPP@CCameraManager@@SAXXZ", "?ResetPP@CCameraManager@@SAXXZ");
    CHECK(!s.member && !s.data && s.params.empty());
    s = sig("?GetCamEffector@CCameraManager@@QEAAPEAVCEffectorCam@@W4ECamEffectorType@@@Z", "?GetCamEffector@CCameraManager@@QAEPAVCEffectorCam@@W4ECamEffectorType@@@Z");
    CHECK(s.member && s.type.kind == Kind::Pointer && s.params.size() == 1 && s.params[0].kind == Kind::Int);
    s = sig("?Cameras@IGame_Level@@QEAAAEAVCCameraManager@@XZ", "?Cameras@IGame_Level@@QAEAAVCCameraManager@@XZ");
    CHECK(s.member && s.type.kind == Kind::Pointer);
    s = sig("??0CRenderDevice@@QEAA@XZ", "??0CRenderDevice@@QAE@XZ");
    CHECK(s.member && s.type.kind == Kind::Void);
    // x86 passes `this` in ecx only to __thiscall; a member of another convention is refused.
    if constexpr (kPointerSize == 4) {
        CHECK(Throws([] { ParseSignature("?f@A@@QAAXXZ", Undecorate("?f@A@@QAAXXZ")); }));
        CHECK(Throws([] { ParseSignature("?f@@YGXH@Z", Undecorate("?f@@YGXH@Z")); }));
    }
}

void Paths() {
    Path p = ParsePath("g_pGameLevel.IGame_Level::CurrentViewEntity()");
    CHECK(p.root == Path::Root::Symbol && p.name == "g_pGameLevel" && p.steps.size() == 1 &&
          p.steps[0].op == Step::Op::Call && p.steps[0].name == "IGame_Level::CurrentViewEntity");
    p = ParsePath("arg0[CCameraManager::Direction]");
    CHECK(p.root == Path::Root::Arg && p.arg == 0 && p.steps.size() == 1 && p.steps[0].op == Step::Op::Member);
    p = ParsePath("instance(CRenderDevice)+0x60");
    CHECK(p.root == Path::Root::Instance && p.name == "CRenderDevice" && p.steps[0].op == Step::Op::Add &&
          p.steps[0].offset == 0x60);
    p = ParsePath("psHUD_Flags:u32&0x20");
    CHECK(p.read == ReadAs::U32 && p.mask && *p.mask == 0x20 && p.steps.empty());
    p = ParsePath("arg0.CCameraManager::GetCamEffector(0)");
    CHECK(p.steps.size() == 1 && p.steps[0].args.size() == 1 && p.steps[0].args[0].value == 0 && !p.steps[0].args[0].text);
    p = ParsePath("g_pGameLevel->0x98+0x10:f32");
    CHECK(p.steps.size() == 2 && p.steps[0].op == Step::Op::Deref && p.steps[0].offset == 0x98 && p.read == ReadAs::F32);
    p = ParsePath("view.zoomed");
    CHECK(p.root == Path::Root::View && p.name == "zoomed");
    p = ParsePath("Foo::Bar(1, -2)");
    CHECK(p.root == Path::Root::Call && p.args.size() == 2 && p.args[1].value == -2);
    // Text in double quotes, which may hold what a path otherwise reads as its own.
    p = ParsePath("wrap(g.A::B(\"x (y). z\", 3)).C::D(\"hud/crosshair\")");
    CHECK(p.root == Path::Root::Wrap && p.inner && p.inner->steps.size() == 1 && p.inner->steps[0].args.size() == 2 &&
          p.inner->steps[0].args[0].text == "x (y). z" && p.inner->steps[0].args[1].value == 3 && p.steps.size() == 1 &&
          p.steps[0].args[0].text == "hud/crosshair");
    CHECK(Throws([] { ParsePath("A::B(\"open)"); }));
    p = ParsePath("global(ILevel::IsLoading)->0x8");
    CHECK(p.root == Path::Root::Global && p.name == "ILevel::IsLoading");
    p = ParsePath("arg0.?GetFOV@IBaseCamera@@QEAAMXZ()");
    CHECK(p.steps.size() == 1 && p.steps[0].name == "?GetFOV@IBaseCamera@@QEAAMXZ");
    p = ParsePath("wrap(global(ILevel::IsLoading):ptr).IGame::GetActiveLevel().ILevel::IsLoading()");
    CHECK(p.root == Path::Root::Wrap && p.inner && p.inner->root == Path::Root::Global && p.inner->read == ReadAs::Ptr &&
          p.steps.size() == 2);
    p = ParsePath("arg0-0x18:f32");
    CHECK(p.steps.size() == 1 && p.steps[0].op == Step::Op::Add && p.steps[0].offset == -0x18 && p.read == ReadAs::F32);
    p = ParsePath("arg0->0x8-0x4");
    CHECK(p.steps.size() == 2 && p.steps[0].op == Step::Op::Deref && p.steps[1].op == Step::Op::Add && p.steps[1].offset == -4);
    p = ParsePath("copy(arg0[CCameraManager::Position])");
    CHECK(p.root == Path::Root::Copy && p.inner && p.inner->root == Path::Root::Arg && p.inner->steps.size() == 1 &&
          p.inner->steps[0].op == Step::Op::Member && p.steps.empty());
    p = ParsePath("arg0-[CHUDTarget::crosshair]+[CHUDTarget::distance]:f32");
    CHECK(p.steps.size() == 2 && p.steps[0].op == Step::Op::Add && p.steps[0].back && p.steps[0].name == "CHUDTarget::crosshair" &&
          p.steps[1].op == Step::Op::Add && !p.steps[1].back && p.steps[1].name == "CHUDTarget::distance" && p.read == ReadAs::F32);
    CHECK(Throws([] { ParsePath("arg0+[a"); }));
    CHECK(Throws([] { ParsePath("copy(arg0"); }));
    CHECK(Throws([] { ParsePath("wrap(global(f)"); }));
    CHECK(Throws([] { ParsePath(""); }));
    CHECK(Throws([] { ParsePath("view.nothing"); }));
    CHECK(Throws([] { ParsePath("a.b"); }));          // a call needs ()
    CHECK(Throws([] { ParsePath("a:q32"); }));         // no such type
    CHECK(Throws([] { ParsePath("a[b"); }));
    CHECK(Throws([] { ParsePath("a:u8 trailing"); }));
    p = ParsePath("wrap(global(ILevel::IsLoading):ptr).IGame::GetActiveLevel().ILevel::GetLevelName()~menu");
    CHECK(p.steps.size() == 2 && p.steps[1].name == "ILevel::GetLevelName" && p.contains == "menu" && p.read == ReadAs::None);
    p = ParsePath("a->0x8:ptr~front_end2");
    CHECK(p.read == ReadAs::Ptr && p.contains == "front_end2");
    CHECK(Throws([] { ParsePath("a()~"); }));         // no word
    CHECK(Throws([] { ParsePath("a()~menu&0x1"); }));  // 1 or 0 is not masked
    CHECK(Throws([] { ParsePath("a()~me nu"); }));
}

void Decoding() {
#if defined(_WIN64)
    CHECK((code::MemberChain(Bytes({0xC5, 0xFA, 0x10, 0x41, 0x38,  // vmovss xmm0, [rcx+38h]
                                    0xC3}),                        // ret
                              Bytes::kAt) == std::vector<std::int64_t>{0x38}));
    CHECK((code::MemberChain(Bytes({0x48, 0x8B, 0x41, 0x38,                          // mov rax, [rcx+38h]
                                    0xF3, 0x0F, 0x10, 0x80, 0x4C, 0x03, 0x00, 0x00,  // movss xmm0, [rax+34Ch]
                                    0xF3, 0x0F, 0x59, 0x05, 0x00, 0x00, 0x00, 0x00,  // mulss xmm0, [rip+x]
                                    0xC3}),                                          // ret
                              Bytes::kAt) == std::vector<std::int64_t>{0x38, 0x34C}));
    // A vector returned through a hidden pointer.
    CHECK((code::MemberChain(Bytes({0x48, 0x8B, 0xC2,              // mov rax, rdx
                                    0xF2, 0x0F, 0x10, 0x41, 0x08,  // movsd xmm0, [rcx+8]
                                    0xF2, 0x0F, 0x11, 0x02,        // movsd [rdx], xmm0
                                    0xC3}),                        // ret
                              Bytes::kAt) == std::vector<std::int64_t>{8}));
    // A vector getter that reads z first, then x and y as one load: the
    // member starts at the lowest offset read.
    CHECK((code::MemberChain(Bytes({0x8B, 0x41, 0x10,              // mov eax, [rcx+10h]
                                    0xC5, 0xFB, 0x10, 0x41, 0x08,  // vmovsd xmm0, [rcx+8]
                                    0xC3}),                        // ret
                              Bytes::kAt) == std::vector<std::int64_t>{8}));
    // The global is 0x100 past the instruction's end.
    CHECK(code::FirstGlobal(Bytes({0x48, 0x8B, 0x05, 0x00, 0x01, 0x00, 0x00,  // mov rax, [rip+0x100]
                                   0xC3}),                                    // ret
                            Bytes::kAt) == Bytes::kAt + 7 + 0x100);
    // vmovaps [rax-18h], xmm6 decodes as one 5-byte instruction.
    const code::Insn vex = code::Decode(Bytes({0xC5, 0xF8, 0x29, 0x70, 0xE8,  // vmovaps [rax-18h], xmm6
                                               0xC3}),                        // ret
                                        Bytes::kAt);
    CHECK(!vex.error && vex.len == 5 && vex.base == 0 && vex.disp == -0x18);
    // A getter that reads nothing through this.
    CHECK(Throws([] {
        code::MemberChain(Bytes({0x33, 0xC0,  // xor eax, eax
                                 0xC3}),      // ret
                          Bytes::kAt);
    }));
#else
    // x86: `this` in ecx, globals by absolute address, floats through x87 or SSE.
    CHECK((code::MemberChain(Bytes({0xF3, 0x0F, 0x10, 0x41, 0x38,  // movss xmm0, [ecx+38h]
                                    0xC3}),                        // ret
                              Bytes::kAt) == std::vector<std::int64_t>{0x38}));
    CHECK((code::MemberChain(Bytes({0x8B, 0x41, 0x38,                    // mov eax, [ecx+38h]
                                    0xD9, 0x80, 0x4C, 0x03, 0x00, 0x00,  // fld dword [eax+34Ch]
                                    0xD8, 0x0D, 0x00, 0x00, 0x03, 0x00,  // fmul dword [x]
                                    0xC3}),                              // ret
                              Bytes::kAt) == std::vector<std::int64_t>{0x38, 0x34C}));
    // A vector returned through a hidden pointer.
    CHECK((code::MemberChain(Bytes({0x8B, 0x44, 0x24, 0x04,        // mov eax, [esp+4]
                                    0xF2, 0x0F, 0x10, 0x41, 0x08,  // movsd xmm0, [ecx+8]
                                    0xF2, 0x0F, 0x11, 0x00,        // movsd [eax], xmm0
                                    0xC2, 0x04, 0x00}),            // ret 4
                              Bytes::kAt) == std::vector<std::int64_t>{8}));
    // The member starts at the lowest offset read. (A dword load is
    // pointer-sized on x86, so mov eax, [ecx+10h] would read as a pointer
    // gone through.)
    CHECK((code::MemberChain(Bytes({0xF3, 0x0F, 0x10, 0x49, 0x10,  // movss xmm1, [ecx+10h]
                                    0xF2, 0x0F, 0x10, 0x41, 0x08,  // movsd xmm0, [ecx+8]
                                    0xC3}),                        // ret
                              Bytes::kAt) == std::vector<std::int64_t>{8}));
    CHECK(code::FirstGlobal(Bytes({0xA1, 0x00, 0x01, 0x02, 0x00,  // mov eax, [20100h] (the moffs form)
                                   0xC3}),                        // ret
                            Bytes::kAt) == 0x20100);
    CHECK(code::FirstGlobal(Bytes({0x8B, 0x0D, 0x00, 0x02, 0x02, 0x00,  // mov ecx, [20200h]
                                   0xC3}),                              // ret
                            Bytes::kAt) == 0x20200);
    // The moffs form reads as mov eax, [disp32].
    const code::Insn moffs = code::Decode(Bytes({0xA3, 0x00, 0x01, 0x02, 0x00}), Bytes::kAt);
    CHECK(!moffs.error && moffs.len == 5 && moffs.opcode == 0x89 && moffs.Memory() && moffs.reg == 0 && moffs.ripRelative &&
          moffs.ripTarget == 0x20100 && !moffs.hasImm);
    // vmovaps [eax-18h], xmm6 is VEX; lds eax, [esi] is not.
    const code::Insn vex = code::Decode(Bytes({0xC5, 0xF8, 0x29, 0x70, 0xE8,  // vmovaps [eax-18h], xmm6
                                               0xC3}),                        // ret
                                        Bytes::kAt);
    CHECK(!vex.error && vex.vex && vex.len == 5 && vex.base == 0 && vex.disp == -0x18);
    const code::Insn lds = code::Decode(Bytes({0xC5, 0x06,  // lds eax, [esi]
                                               0xC3}),      // ret
                                        Bytes::kAt);
    CHECK(!lds.error && !lds.vex && lds.len == 2);
    // A getter that reads nothing through this.
    CHECK(Throws([] {
        code::MemberChain(Bytes({0x33, 0xC0,  // xor eax, eax
                                 0xC3}),      // ret
                          Bytes::kAt);
    }));
#endif
}

// Hand-written functions for the readers that find what a module does not
// export: the calls on member objects, the floats printed, the vtable slots
// called, the floats copied.
void Shapes() {
#if defined(_WIN64)
    // MayWrite: mov rbx, rcx writes rbx alone; a call the volatile registers;
    // pop rbx rbx; a vector load and a compare none.
    const auto insn = [](std::initializer_list<std::uint8_t> b) { return code::Decode(Bytes(b), Bytes::kAt); };
    const code::Insn movRbx = insn({0x48, 0x8B, 0xD9});
    CHECK(code::MayWrite(movRbx, 3) && !code::MayWrite(movRbx, 1));
    const code::Insn call = insn({0xE8, 0, 0, 0, 0});
    CHECK(code::MayWrite(call, 1) && code::MayWrite(call, 0) && !code::MayWrite(call, 3) && !code::MayWrite(call, 7));
    CHECK(code::MayWrite(insn({0x5B}), 3) && !code::MayWrite(insn({0x53}), 3));
    CHECK(!code::MayWrite(insn({0xC5, 0xFA, 0x10, 0x41, 0x08}), 0) && !code::MayWrite(insn({0x39, 0x41, 0x08}), 0));
    CHECK(code::MayWrite(insn({0xBA, 1, 0, 0, 0}), 2) && !code::MayWrite(insn({0xBA, 1, 0, 0, 0}), 1));
    // An opcode the table does not know writes everything.
    CHECK(code::MayWrite(insn({0xD7}), 3));
    const code::Insn vmovq = insn({0xC4, 0xC1, 0xF9, 0x7E, 0xD0});  // vmovq r8, xmm2
    CHECK(!vmovq.error && vmovq.len == 5 && vmovq.pp == 1 && code::MayWrite(vmovq, 8) && !code::MayWrite(vmovq, 1));

    constexpr std::uintptr_t kF = 0x20000, kG = 0x21000, kH = 0x22000;
    const Asm prologue = Asm{}({0x53})                    // push rbx
                              ({0x48, 0x83, 0xEC, 0x20})  // sub rsp, 20h
                              ({0x48, 0x8B, 0xD9});       // mov rbx, rcx
    const std::initializer_list<std::uint8_t> epilogue = {
        0x48, 0x83, 0xC4, 0x20,  // add rsp, 20h
        0x5B,                    // pop rbx
        0xC3,                    // ret
    };

    {
        Asm a = prologue;
        a({0x48, 0x8D, 0x4B, 0x30})  // lea rcx, [rbx+30h]
            .To({0xE8}, kF);         // call F
        a({0x48, 0x8D, 0x4B, 0x40})  // lea rcx, [rbx+40h]
         ({0xBA, 1, 0, 0, 0})        // mov edx, 1
            .To({0xE8}, kG);         // call G
        a({0x48, 0x8D, 0x4B, 0x50})  // lea rcx, [rbx+50h]
         ({0x48, 0x8B, 0xC8})        // mov rcx, rax
            .To({0xE8}, kH);         // call H
        a({0x48, 0x8D, 0x4A, 0x60})  // lea rcx, [rdx+60h]
            .To({0xE8}, kH);         // call H
        a(epilogue);
        const HandCode f(a);
        const std::vector<code::MemberCall> calls = code::MemberCalls(f.mem, f.map, Bytes::kAt);
        CHECK(calls.size() == 2 && calls[0].offset == 0x30 && calls[0].target == kF && calls[1].offset == 0x40 &&
              calls[1].target == kG);
    }
    {
        // add rcx, 70h while rcx is still `this`; after a call it is not.
        const auto adding = [&](bool afterCall) {
            Asm a = Asm{}({0x53})                      // push rbx
                         ({0x48, 0x83, 0xEC, 0x20});   // sub rsp, 20h
            if (afterCall) a.To({0xE8}, kG);           // call G
            a({0x48, 0x83, 0xC1, 0x70})                // add rcx, 70h
                .To({0xE8}, kF);                       // call F
            a(epilogue);
            return a;
        };
        const HandCode f(adding(false));
        const std::vector<code::MemberCall> calls = code::MemberCalls(f.mem, f.map, Bytes::kAt);
        CHECK(calls.size() == 1 && calls[0].offset == 0x70 && calls[0].target == kF);
        const HandCode g(adding(true));
        CHECK(code::MemberCalls(g.mem, g.map, Bytes::kAt).empty());
    }
    {
        // rbx is written again, so it does not hold this.
        Asm a = prologue;
        a({0x48, 0x8B, 0x1A});                                           // mov rbx, [rdx]
        a({0x48, 0x8D, 0x4B, 0x30})                                      // lea rcx, [rbx+30h]
            .To({0xE8}, kF);                                             // call F
        a(epilogue);
        const HandCode f(a);
        CHECK(code::MemberCalls(f.mem, f.map, Bytes::kAt).empty());
    }
    {
        // A stack argument loaded into rbx mid-function is no restore, though
        // it reads like one, so rbx does not hold this at the label after it.
        Asm a = prologue;
        a({0x48, 0x8B, 0x5C, 0x24, 0x50});                               // mov rbx, [rsp+50h]
        a({0xEB, 0x00});                                                 // jmp to the next instruction
        a({0x48, 0x8D, 0x4B, 0x30})                                      // lea rcx, [rbx+30h]
            .To({0xE8}, kF);                                             // call F
        a(epilogue);
        const HandCode f(a);
        CHECK(code::MemberCalls(f.mem, f.map, Bytes::kAt).empty());
    }
    {
        // Two ways out, each restoring rbx right before its ret, one through
        // r11: past the first, rbx is this again at the label.
        Asm a = Asm{}({0x48, 0x89, 0x5C, 0x24, 0x08})  // mov [rsp+8], rbx
                     ({0x48, 0x83, 0xEC, 0x20})        // sub rsp, 20h
                     ({0x48, 0x8B, 0xD9});             // mov rbx, rcx
        a({0x85, 0xD2})                                // test edx, edx
         ({0x74, 0x13});                               // je L
        a({0x48, 0x8D, 0x4B, 0x30})                    // lea rcx, [rbx+30h]
            .To({0xE8}, kF);                           // call F
        a({0x48, 0x8B, 0x5C, 0x24, 0x30})              // mov rbx, [rsp+30h]
         ({0x48, 0x83, 0xC4, 0x20})                    // add rsp, 20h
         ({0xC3});                                     // ret
        a({0x48, 0x8D, 0x4B, 0x40})                    // L: lea rcx, [rbx+40h]
            .To({0xE8}, kG);                           // call G
        a({0x4C, 0x8D, 0x5C, 0x24, 0x20})              // lea r11, [rsp+20h]
         ({0x49, 0x8B, 0x5B, 0x10})                    // mov rbx, [r11+10h]
         ({0x49, 0x8B, 0xE3})                          // mov rsp, r11
         ({0xC3});                                     // ret
        const HandCode f(a);
        const std::vector<code::MemberCall> calls = code::MemberCalls(f.mem, f.map, Bytes::kAt);
        CHECK(calls.size() == 2 && calls[0].offset == 0x30 && calls[0].target == kF && calls[1].offset == 0x40 &&
              calls[1].target == kG);
    }

    {
        // A tail call on a member object is counted.
        Asm a = prologue;
        a.To({0xE8}, kG);                                                // call G (on this itself)
        a({0x85, 0xC0})                                                  // test eax, eax
         ({0x74, 0x00});                                                 // je to the next instruction
        a({0x48, 0x8D, 0x8B, 0x30, 0x02, 0x00, 0x00});                   // lea rcx, [rbx+230h]
        a({0x48, 0x83, 0xC4, 0x20})                                      // add rsp, 20h
         ({0x5B})                                                        // pop rbx
            .To({0xE9}, kF);                                             // jmp F
        const HandCode f(a);
        const std::vector<code::MemberCall> calls = code::MemberCalls(f.mem, f.map, Bytes::kAt);
        CHECK(calls.size() == 1 && calls[0].offset == 0x230 && calls[0].target == kF);
    }
    {
        // A jump to code of its own with this + offset in rcx is no call.
        Asm a = prologue;
        a({0x48, 0x8D, 0x4B, 0x30})                                      // lea rcx, [rbx+30h]
         ({0xEB, 0x00});                                                 // jmp to the next instruction
        a.To({0xE8}, kG);                                                // call G
        a(epilogue);
        const HandCode f(a);
        const std::vector<code::MemberCall> calls = code::MemberCalls(f.mem, f.map, Bytes::kAt);
        CHECK(calls.empty());
    }
    {
        // Adjustor thunks: this moved back by the base's place, then a jump.
        const auto thunk = [&](std::initializer_list<std::uint8_t> adjust) {
            Asm a;
            a(adjust).To({0xE9}, kF);
            return Bytes(a.b);
        };
        CHECK(code::AdjustorTarget(thunk({0x48, 0x81, 0xE9, 0x30, 0x01, 0x00, 0x00}), Bytes::kAt, 0x130) == kF);  // sub rcx, 130h
        CHECK(code::AdjustorTarget(thunk({0x48, 0x83, 0xE9, 0x18}), Bytes::kAt, 0x18) == kF);                    // sub rcx, 18h
        CHECK(code::AdjustorTarget(thunk({0x48, 0x83, 0xC1, 0xE8}), Bytes::kAt, 0x18) == kF);                    // add rcx, -18h
        CHECK(code::AdjustorTarget(thunk({0x48, 0x8D, 0x49, 0xE8}), Bytes::kAt, 0x18) == kF);                    // lea rcx, [rcx-18h]
        CHECK(!code::AdjustorTarget(thunk({0x48, 0x83, 0xE9, 0x18}), Bytes::kAt, 0x20));                         // another base
        CHECK(!code::AdjustorTarget(thunk({0x48, 0x83, 0xEA, 0x18}), Bytes::kAt, 0x18));                         // sub rdx, 18h
        // No jump.
        CHECK(!code::AdjustorTarget(Bytes({0x48, 0x83, 0xE9, 0x18,  // sub rcx, 18h
                                           0xC3}),                  // ret
                                    Bytes::kAt, 0x18));
    }

    constexpr std::uintptr_t kText = 0x30000;
    const auto printing = [&](bool twice, bool branch) {
        Asm a = prologue;
        a({0xC5, 0xFA, 0x10, 0x4B, 0x10});                // vmovss xmm1, [rbx+10h], before the string
        a.To({0x48, 0x8D, 0x15}, kText);                   // lea rdx, [rip+text]
        if (twice) a.To({0x48, 0x8D, 0x15}, kText);
        if (branch) a({0x74, 0x00});                       // je to the next instruction
        a({0x8B, 0x43, 0x20});                             // mov eax, [rbx+20h], no float
        a({0x44, 0x0F, 0xB6, 0x4B, 0x20});                 // movzx r9d, byte [rbx+20h], no float
        a({0xC5, 0xFA, 0x11, 0x43, 0x24});                 // vmovss [rbx+24h], xmm0, a store
        a({0xC5, 0xFA, 0x10, 0x53, 0x18});                 // vmovss xmm2, [rbx+18h]
        a({0xC5, 0xEA, 0x5A, 0xD2});                       // vcvtss2sd xmm2, xmm2, xmm2
        a({0xC4, 0xC1, 0xF9, 0x7E, 0xD0});                 // vmovq r8, xmm2
        a.To({0xE8}, kF);
        a({0xC5, 0xFA, 0x10, 0x5B, 0x1C});                 // vmovss xmm3, [rbx+1Ch], after the call
        a(epilogue);
        return a;
    };
    {
        const HandCode f(printing(false, false));
        CHECK((code::ReadsAfter(f.mem, f.map, code::PointerWords::Any(), Bytes::kAt, {kText}) == std::vector<std::int64_t>{0x18}));
        CHECK(Throws([&] { code::ReadsAfter(f.mem, f.map, code::PointerWords::Any(), Bytes::kAt, {kText + 1}); }));
    }
    {
        const HandCode f(printing(true, false));
        CHECK(Throws([&] { code::ReadsAfter(f.mem, f.map, code::PointerWords::Any(), Bytes::kAt, {kText}); }));
    }
    {
        const HandCode f(printing(false, true));
        CHECK(Throws([&] { code::ReadsAfter(f.mem, f.map, code::PointerWords::Any(), Bytes::kAt, {kText}); }));
    }

    constexpr std::uintptr_t kUi = 0x40000;
    const auto calling = [&](std::uint8_t second) {
        Asm a = prologue;
        for (const std::uint8_t slot : {std::uint8_t{0x38}, second}) {
            a.To({0x48, 0x8B, 0x0D}, kUi);                  // mov rcx, [rip+ui]
            a({0x48, 0x8B, 0x01});                          // mov rax, [rcx]
            a({0xFF, 0x50, slot});                          // call [rax+slot]
        }
        a({0x48, 0x8B, 0x43, 0x08});                        // mov rax, [rbx+8], a member, no vtable
        a({0xFF, 0x50, 0x40});                              // call [rax+40h]
        a(epilogue);
        return a;
    };
    {
        const HandCode f(calling(0x38));
        CHECK((code::IndirectSlots(f.mem, f.map, Bytes::kAt) == std::vector<std::int64_t>{0x38}));
    }
    {
        const HandCode f(calling(0x48));
        CHECK((code::IndirectSlots(f.mem, f.map, Bytes::kAt) == std::vector<std::int64_t>{0x38, 0x48}));
    }
    {
        Asm a = prologue;
        a({0xFF, 0xE0});                                    // jmp rax
        a(epilogue);
        const HandCode f(a);
        CHECK(Throws([&] { code::IndirectSlots(f.mem, f.map, Bytes::kAt); }));
    }

    constexpr std::uintptr_t kEye = 0x50000;
    const auto copying = [&](bool overwritten, bool scaled) {
        Asm a = prologue;
        a({0xC5, 0xFB, 0x10, 0x43, 0x08});                  // vmovsd xmm0, [rbx+8]: this+8 and this+0Ch
        a.To({0xC5, 0xFB, 0x11, 0x05}, kEye);               // vmovsd [rip+eye], xmm0
        a({0xC5, 0xFA, 0x10, 0x4B, 0x10});                  // vmovss xmm1, [rbx+10h]
        if (scaled) a({0xC5, 0xF2, 0x59, 0xC9});            // vmulss xmm1, xmm1, xmm1
        a.To({0xC5, 0xFA, 0x11, 0x0D}, kEye + 8);           // vmovss [rip+eye+8], xmm1
        if (overwritten) a.To({0xC7, 0x05}, kEye + 4, 4);   // mov dword [rip+eye+4], 0
        a.To({0xE8}, kF);
        a(epilogue);
        return a;
    };
    {
        const HandCode f(copying(false, false));
        CHECK((code::CopyTargets(f.mem, f.map, Bytes::kAt, 8) == std::vector<std::uintptr_t>{kEye}));
        CHECK(code::CopyTargets(f.mem, f.map, Bytes::kAt, 0xC).empty());
    }
    {
        const HandCode f(copying(true, false));
        CHECK(code::CopyTargets(f.mem, f.map, Bytes::kAt, 8).empty());
    }
    {
        const HandCode f(copying(false, true));
        CHECK(code::CopyTargets(f.mem, f.map, Bytes::kAt, 8).empty());
    }

    // A copy into the object itself, the last float through a general register.
    const auto copyingHere = [&](bool overwritten, bool wide, bool cleared = false) {
        Asm a = prologue;
        if (wide) {
            a({0x48, 0x8B, 0x43, 0x08});                    // mov rax, [rbx+8]
            a({0x48, 0x89, 0x83, 0xE0, 0x00, 0x00, 0x00});  // mov [rbx+0E0h], rax
        } else {
            a({0xC5, 0xFB, 0x10, 0x43, 0x08});              // vmovsd xmm0, [rbx+8]
            a({0xC5, 0xFB, 0x11, 0x83, 0xE0, 0x00, 0x00, 0x00});  // vmovsd [rbx+0E0h], xmm0
        }
        a({0x8B, 0x43, 0x10});                              // mov eax, [rbx+10h]
        if (cleared) a({0x31, 0xC0});                       // xor eax, eax
        a({0x89, 0x83, 0xE8, 0x00, 0x00, 0x00});            // mov [rbx+0E8h], eax
        if (overwritten) a({0xC7, 0x83, 0xE4, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00});  // mov dword [rbx+0E4h], 0
        a.To({0xE8}, kF);
        a(epilogue);
        return a;
    };
    {
        const HandCode f(copyingHere(false, false));
        CHECK((code::MemberCopies(f.mem, f.map, Bytes::kAt, 8) == std::vector<std::int64_t>{0xE0}));
        CHECK(code::MemberCopies(f.mem, f.map, Bytes::kAt, 0xC).empty());
        CHECK(code::CopyTargets(f.mem, f.map, Bytes::kAt, 8).empty());
    }
    {
        const HandCode f(copyingHere(false, true));
        CHECK((code::MemberCopies(f.mem, f.map, Bytes::kAt, 8) == std::vector<std::int64_t>{0xE0}));
    }
    {
        const HandCode f(copyingHere(true, false));
        CHECK(code::MemberCopies(f.mem, f.map, Bytes::kAt, 8).empty());
    }
    {
        const HandCode f(copyingHere(false, false, true));
        CHECK(code::MemberCopies(f.mem, f.map, Bytes::kAt, 8).empty());
    }
    // A global copy made through a general register, float by float.
    {
        Asm a = prologue;
        for (const std::uint8_t k : {std::uint8_t{0}, std::uint8_t{4}, std::uint8_t{8}}) {
            a({0x8B, 0x43, static_cast<std::uint8_t>(0x08 + k)});  // mov eax, [rbx+8+k]
            a.To({0x89, 0x05}, kEye + k);                         // mov [rip+eye+k], eax
        }
        a.To({0xE8}, kF);
        a(epilogue);
        const HandCode f(a);
        CHECK((code::CopyTargets(f.mem, f.map, Bytes::kAt, 8) == std::vector<std::uintptr_t>{kEye}));
    }
#else
    // The same readers on x86 code: `this` in ecx, kept in esi; globals and
    // strings by absolute address.
    const auto insn = [](std::initializer_list<std::uint8_t> b) { return code::Decode(Bytes(b), Bytes::kAt); };
    const code::Insn movEbx = insn({0x8B, 0xD9});  // mov ebx, ecx
    CHECK(code::MayWrite(movEbx, 3) && !code::MayWrite(movEbx, 1));
    const code::Insn call = insn({0xE8, 0, 0, 0, 0});
    CHECK(code::MayWrite(call, 1) && code::MayWrite(call, 0) && !code::MayWrite(call, 3) && !code::MayWrite(call, 7));
    CHECK(code::MayWrite(insn({0x5B}), 3) && !code::MayWrite(insn({0x53}), 3));
    CHECK(!code::MayWrite(insn({0xF3, 0x0F, 0x10, 0x41, 0x08}), 0) && !code::MayWrite(insn({0x39, 0x41, 0x08}), 0));
    CHECK(code::MayWrite(insn({0xBA, 1, 0, 0, 0}), 2) && !code::MayWrite(insn({0xBA, 1, 0, 0, 0}), 1));
    CHECK(code::MayWrite(insn({0xD7}), 3));
    // x87 loads and stores write no general register; fnstsw ax writes eax.
    CHECK(!code::MayWrite(insn({0xD9, 0x5C, 0x24, 0x0C}), 7) && !code::MayWrite(insn({0xD9, 0x87, 0x08, 0x13, 0, 0}), 0));
    CHECK(code::MayWrite(insn({0xDF, 0xE0}), 0) && !code::MayWrite(insn({0xDF, 0xE0}), 7));

    constexpr std::uintptr_t kF = 0x20000, kG = 0x21000, kH = 0x22000;
    const Asm prologue = Asm{}({0x56})        // push esi
                              ({0x8B, 0xF1});  // mov esi, ecx
    const std::initializer_list<std::uint8_t> epilogue = {
        0x5E,  // pop esi
        0xC3,  // ret
    };

    {
        Asm a = prologue;
        a({0x8D, 0x4E, 0x30})  // lea ecx, [esi+30h]
            .To({0xE8}, kF);   // call F
        a({0x8D, 0x4E, 0x40})  // lea ecx, [esi+40h]
         ({0xBA, 1, 0, 0, 0})  // mov edx, 1
            .To({0xE8}, kG);   // call G
        a({0x8D, 0x4E, 0x50})  // lea ecx, [esi+50h]
         ({0x8B, 0xC8})        // mov ecx, eax
            .To({0xE8}, kH);   // call H
        a({0x8D, 0x4A, 0x60})  // lea ecx, [edx+60h]
            .To({0xE8}, kH);   // call H
        a(epilogue);
        const HandCode f(a);
        const std::vector<code::MemberCall> calls = code::MemberCalls(f.mem, f.map, Bytes::kAt);
        CHECK(calls.size() == 2 && calls[0].offset == 0x30 && calls[0].target == kF && calls[1].offset == 0x40 &&
              calls[1].target == kG);
    }
    {
        // add ecx, 70h while ecx is still `this`; after a call it is not.
        const auto adding = [&](bool afterCall) {
            Asm a = Asm{}({0x56});                      // push esi
            if (afterCall) a.To({0xE8}, kG);  // call G
            a({0x83, 0xC1, 0x70})             // add ecx, 70h
                .To({0xE8}, kF);              // call F
            a(epilogue);
            return a;
        };
        const HandCode f(adding(false));
        const std::vector<code::MemberCall> calls = code::MemberCalls(f.mem, f.map, Bytes::kAt);
        CHECK(calls.size() == 1 && calls[0].offset == 0x70 && calls[0].target == kF);
        const HandCode g(adding(true));
        CHECK(code::MemberCalls(g.mem, g.map, Bytes::kAt).empty());
    }
    {
        // A tail call on a member object is counted.
        Asm a = prologue;
        a.To({0xE8}, kG);                                // call G
        a({0x85, 0xC0})                                  // test eax, eax
         ({0x74, 0x00});                                 // je to the next instruction
        a({0x8D, 0x8E, 0x30, 0x02, 0x00, 0x00});         // lea ecx, [esi+230h]
        a({0x5E})                                        // pop esi
            .To({0xE9}, kF);                             // jmp F
        const HandCode f(a);
        const std::vector<code::MemberCall> calls = code::MemberCalls(f.mem, f.map, Bytes::kAt);
        CHECK(calls.size() == 1 && calls[0].offset == 0x230 && calls[0].target == kF);
    }
    {
        // A jump to code of its own with this + offset in ecx is no call.
        Asm a = prologue;
        a({0x8D, 0x4E, 0x30})                            // lea ecx, [esi+30h]
         ({0xEB, 0x00});                                 // jmp to the next instruction
        a.To({0xE8}, kG);                                // call G
        a(epilogue);
        const HandCode f(a);
        CHECK(code::MemberCalls(f.mem, f.map, Bytes::kAt).empty());
    }
    {
        const auto thunk = [&](std::initializer_list<std::uint8_t> adjust) {
            Asm a;
            a(adjust).To({0xE9}, kF);
            return Bytes(a.b);
        };
        CHECK(code::AdjustorTarget(thunk({0x81, 0xE9, 0x30, 0x01, 0x00, 0x00}), Bytes::kAt, 0x130) == kF);  // sub ecx, 130h
        CHECK(code::AdjustorTarget(thunk({0x83, 0xE9, 0x18}), Bytes::kAt, 0x18) == kF);                    // sub ecx, 18h
        CHECK(code::AdjustorTarget(thunk({0x83, 0xC1, 0xE8}), Bytes::kAt, 0x18) == kF);                    // add ecx, -18h
        CHECK(code::AdjustorTarget(thunk({0x8D, 0x49, 0xE8}), Bytes::kAt, 0x18) == kF);                    // lea ecx, [ecx-18h]
        CHECK(!code::AdjustorTarget(thunk({0x83, 0xE9, 0x18}), Bytes::kAt, 0x20));                         // another base
        CHECK(!code::AdjustorTarget(thunk({0x83, 0xEA, 0x18}), Bytes::kAt, 0x18));                         // sub edx, 18h
        // No jump.
        CHECK(!code::AdjustorTarget(Bytes({0x83, 0xE9, 0x18,  // sub ecx, 18h
                                           0xC3}),            // ret
                                    Bytes::kAt, 0x18));
    }

    constexpr std::uint32_t kText = 0x30000;
    const auto printing = [&](bool twice, bool branch) {
        Asm a = prologue;
        a({0xF3, 0x0F, 0x10, 0x4E, 0x10});         // movss xmm1, [esi+10h], before the string
        a.At({0x68}, kText);                       // push offset text
        if (twice) a.At({0x68}, kText);
        if (branch) a({0x74, 0x00});               // je to the next instruction
        a({0x8B, 0x46, 0x20});                     // mov eax, [esi+20h], no float
        a({0x0F, 0xB6, 0x46, 0x20});               // movzx eax, byte [esi+20h], no float
        a({0xF3, 0x0F, 0x11, 0x46, 0x24});         // movss [esi+24h], xmm0, a store
        a({0xF3, 0x0F, 0x10, 0x56, 0x18});         // movss xmm2, [esi+18h]
        a({0xF3, 0x0F, 0x5A, 0xD2});               // cvtss2sd xmm2, xmm2
        a({0x83, 0xEC, 0x08});                     // sub esp, 8
        a({0xF2, 0x0F, 0x11, 0x14, 0x24});         // movsd [esp], xmm2
        a.To({0xE8}, kF);
        a({0xF3, 0x0F, 0x10, 0x5E, 0x1C});         // movss xmm3, [esi+1Ch], after the call
        a(epilogue);
        return a;
    };
    {
        const HandCode f(printing(false, false));
        CHECK((code::ReadsAfter(f.mem, f.map, code::PointerWords::Any(), Bytes::kAt, {kText}) == std::vector<std::int64_t>{0x18}));
        CHECK(Throws([&] { code::ReadsAfter(f.mem, f.map, code::PointerWords::Any(), Bytes::kAt, {kText + 1}); }));
    }
    {
        const HandCode f(printing(true, false));
        CHECK(Throws([&] { code::ReadsAfter(f.mem, f.map, code::PointerWords::Any(), Bytes::kAt, {kText}); }));
    }
    {
        const HandCode f(printing(false, true));
        CHECK(Throws([&] { code::ReadsAfter(f.mem, f.map, code::PointerWords::Any(), Bytes::kAt, {kText}); }));
    }

    constexpr std::uint32_t kUi = 0x40000;
    const auto calling = [&](std::uint8_t second) {
        Asm a = prologue;
        for (const std::uint8_t slot : {std::uint8_t{0x38}, second}) {
            a.At({0x8B, 0x0D}, kUi);                    // mov ecx, [ui]
            a({0x8B, 0x01});                            // mov eax, [ecx]
            a({0xFF, 0x50, slot});                      // call [eax+slot]
        }
        a({0x8B, 0x46, 0x08});                          // mov eax, [esi+8], a member, no vtable
        a({0xFF, 0x50, 0x40});                          // call [eax+40h]
        a(epilogue);
        return a;
    };
    {
        const HandCode f(calling(0x38));
        CHECK((code::IndirectSlots(f.mem, f.map, Bytes::kAt) == std::vector<std::int64_t>{0x38}));
    }
    {
        const HandCode f(calling(0x48));
        CHECK((code::IndirectSlots(f.mem, f.map, Bytes::kAt) == std::vector<std::int64_t>{0x38, 0x48}));
    }
    {
        Asm a = prologue;
        a({0xFF, 0xE0});                                // jmp eax
        a(epilogue);
        const HandCode f(a);
        CHECK(Throws([&] { code::IndirectSlots(f.mem, f.map, Bytes::kAt); }));
    }

    constexpr std::uint32_t kEye = 0x50000;
    const auto copying = [&](bool overwritten, bool scaled) {
        Asm a = prologue;
        a({0xF2, 0x0F, 0x10, 0x46, 0x08});              // movsd xmm0, [esi+8]: this+8 and this+0Ch
        a.At({0xF2, 0x0F, 0x11, 0x05}, kEye);           // movsd [eye], xmm0
        a({0xF3, 0x0F, 0x10, 0x4E, 0x10});              // movss xmm1, [esi+10h]
        if (scaled) a({0xF3, 0x0F, 0x59, 0xC9});        // mulss xmm1, xmm1
        a.At({0xF3, 0x0F, 0x11, 0x0D}, kEye + 8);       // movss [eye+8], xmm1
        if (overwritten) a.At({0xC7, 0x05}, kEye + 4, 4);  // mov dword [eye+4], 0
        a.To({0xE8}, kF);
        a(epilogue);
        return a;
    };
    {
        const HandCode f(copying(false, false));
        CHECK((code::CopyTargets(f.mem, f.map, Bytes::kAt, 8) == std::vector<std::uintptr_t>{kEye}));
        CHECK(code::CopyTargets(f.mem, f.map, Bytes::kAt, 0xC).empty());
    }
    {
        const HandCode f(copying(true, false));
        CHECK(code::CopyTargets(f.mem, f.map, Bytes::kAt, 8).empty());
    }
    {
        const HandCode f(copying(false, true));
        CHECK(code::CopyTargets(f.mem, f.map, Bytes::kAt, 8).empty());
    }

    const auto copyingHere = [&](bool overwritten, bool cleared) {
        Asm a = prologue;
        a({0xF2, 0x0F, 0x10, 0x46, 0x08});                          // movsd xmm0, [esi+8]
        a({0xF2, 0x0F, 0x11, 0x86, 0xE0, 0x00, 0x00, 0x00});        // movsd [esi+0E0h], xmm0
        a({0x8B, 0x46, 0x10});                                      // mov eax, [esi+10h]
        if (cleared) a({0x31, 0xC0});                               // xor eax, eax
        a({0x89, 0x86, 0xE8, 0x00, 0x00, 0x00});                    // mov [esi+0E8h], eax
        if (overwritten) a({0xC7, 0x86, 0xE4, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00});  // mov dword [esi+0E4h], 0
        a.To({0xE8}, kF);
        a(epilogue);
        return a;
    };
    {
        const HandCode f(copyingHere(false, false));
        CHECK((code::MemberCopies(f.mem, f.map, Bytes::kAt, 8) == std::vector<std::int64_t>{0xE0}));
        CHECK(code::MemberCopies(f.mem, f.map, Bytes::kAt, 0xC).empty());
        CHECK(code::CopyTargets(f.mem, f.map, Bytes::kAt, 8).empty());
    }
    {
        const HandCode f(copyingHere(true, false));
        CHECK(code::MemberCopies(f.mem, f.map, Bytes::kAt, 8).empty());
    }
    {
        const HandCode f(copyingHere(false, true));
        CHECK(code::MemberCopies(f.mem, f.map, Bytes::kAt, 8).empty());
    }
    // A global copy through eax, float by float, stored with the moffs form.
    {
        Asm a = prologue;
        for (const std::uint8_t k : {std::uint8_t{0}, std::uint8_t{4}, std::uint8_t{8}}) {
            a({0x8B, 0x46, static_cast<std::uint8_t>(0x08 + k)});  // mov eax, [esi+8+k]
            a.At({0xA3}, kEye + k);                                // mov [eye+k], eax
        }
        a.To({0xE8}, kF);
        a(epilogue);
        const HandCode f(a);
        CHECK((code::CopyTargets(f.mem, f.map, Bytes::kAt, 8) == std::vector<std::uintptr_t>{kEye}));
    }
    // A pointer comes back in eax alone, whatever the callee left in edx; a
    // 64-bit integer takes both.
    {
        const std::uint8_t dirty[] = {
            0xBA, 0xEF, 0xBE, 0xAD, 0xDE,  // mov edx, 0xDEADBEEF
            0xB8, 0x34, 0x12, 0x00, 0x00,  // mov eax, 0x1234
            0xC3,                          // ret
        };
        auto* page = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        std::memcpy(page, dirty, sizeof dirty);
        const auto at = reinterpret_cast<std::uintptr_t>(page);
        const auto pointer = hooks::Call(at, hooks::ShapeOf({}, Type{Kind::Pointer, 4, "ptr"}, "dirty edx"), nullptr, 0);
        const auto wide = hooks::Call(at, hooks::ShapeOf({}, Type{Kind::UInt, 8, "u64"}, "edx:eax"), nullptr, 0);
        CHECK(pointer == 0x1234);
        CHECK(wide == 0xDEADBEEF00001234ull);
        VirtualFree(page, 0, MEM_RELEASE);
    }
#endif
}

// [weapon]'s turn: the drawn view yawed 30 degrees right of the clean aim, the
// weapon drawn at half the tangent.
void WeaponTurn() {
    const double s = std::sin(3.14159265358979323846 / 6), c = std::cos(3.14159265358979323846 / 6);
    const weapon::V3 right{1, 0, 0}, up{0, 1, 0}, look{0, 0, 1}, aim{-s, 0, c};
    const auto turn = weapon::AimTurn(aim, right, up, look, 0.5);
    CHECK(turn.has_value());
    const weapon::V3 to = turn->Apply(aim);
    CHECK(Near(-to[0] / to[2], 0.5 * s / c, 1e-9) && Near(to[1], 0, 1e-12));
    // Through half the tangent that lands where the world draws the aim.
    CHECK(Near((to[0] / to[2]) / 0.5, aim[0] / aim[2], 1e-9));
    const weapon::V3 kept = turn->Apply(up);
    CHECK(Near(kept[0], 0, 1e-12) && Near(kept[1], 1, 1e-12) && Near(kept[2], 0, 1e-12));
    // The same view: nothing to turn.
    const weapon::V3 still = weapon::AimTurn(look, right, up, look, 0.5)->Apply(right);
    CHECK(Near(still[0], 1, 1e-12) && Near(still[1], 0, 1e-12) && Near(still[2], 0, 1e-12));
    CHECK(!weapon::AimTurn({0, 0, -1}, right, up, look, 0.5));
    CHECK(!weapon::AimTurn(aim, right, up, look, 1.2));
    CHECK(!weapon::AimTurn(aim, right, up, look, 0));
}

void Frames() {
    // Dying Light: Y up, right-handed; the camera "forward" it is handed points back.
    frame::Map chrome;
    chrome.axes = {xp::Axis{2, 1}, xp::Axis{0, -1}, xp::Axis{1, 1}};
    frame::Basis b{{1, 2, 3}, {0, 0, 1}, {0, 1, 0}};
    Vec3 loc;
    Rot rot;
    frame::ToView(chrome, b, loc, rot);
    CHECK(Near(loc.x, 300) && Near(loc.y, -100) && Near(loc.z, 200));
    CHECK(Near(rot.pitch, 0) && Near(rot.yaw, 0) && Near(rot.roll, 0));
    // Yaw right 90: forward goes to the right, which here is game -x.
    frame::Basis out;
    double right[3];
    frame::FromView(chrome, loc, {0, 90, 0}, out, right);
    CHECK(Near(out.forward[0], -1) && Near(out.forward[2], 0, 1e-9));
    CHECK(Near(out.position[0], 1) && Near(out.position[1], 2) && Near(out.position[2], 3));
    // Round trip a pitched, rolled view.
    frame::FromView(chrome, loc, {20, -35, 10}, out, right);
    frame::ToView(chrome, out, loc, rot);
    CHECK(Near(rot.pitch, 20, 1e-6) && Near(rot.yaw, -35, 1e-6) && Near(rot.roll, 10, 1e-6));

    // X-Ray: left-handed, Y up, Z forward, metres; r = n x d is the game's own right.
    frame::Map xray;
    xray.axes = {xp::Axis{2, 1}, xp::Axis{0, 1}, xp::Axis{1, 1}};
    frame::FromView(xray, {0, 0, 0}, {10, 30, -5}, out, right);
    const auto r = frame::SharedRight(xray, out);
    const auto rs = frame::ToShared(xray, right);
    CHECK(Near(r.X, rs.X) && Near(r.Y, rs.Y) && Near(r.Z, rs.Z));
    // Pitch up raises forward along game +y.
    frame::FromView(xray, {0, 0, 0}, {30, 0, 0}, out, right);
    CHECK(Near(out.forward[1], 0.5) && Near(out.forward[2], std::sqrt(0.75)));

    // Game units to centimetres and back: X-Ray's metres are 100 cm each.
    xray.unitsPerMetre = 1;
    const double metres[3] = {1, 2, 3};
    const auto cm = frame::ToSharedCm(xray, metres);
    CHECK(Near(cm.X, 300) && Near(cm.Y, 100) && Near(cm.Z, 200));
    double back[3];
    frame::FromSharedCm(xray, cm, back);
    CHECK(Near(back[0], 1) && Near(back[1], 2) && Near(back[2], 3));
    // A view yawed 90 looks along the shared right.
    const auto look = frame::LookOf({0, 90, 0});
    CHECK(Near(look.X, 0, 1e-9) && Near(look.Y, 1) && Near(look.Z, 0, 1e-9));
}

// The test program's own exports, bound and read as a game's would be.
void Binding() {
    const cameraunlock::memory::ProcessMemory mem;
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const code::ModuleCode module(base);
    Exports exports;
    exports.Add("exported_tests.exe", mem, base);

    const Symbol ready = exports.Find("TestCamera::Ready");
    CHECK(ready.sig.member && ready.sig.type.kind == Kind::Bool);
    CHECK(Throws([&] { exports.Find("TestCamera::Nothing"); }));
    CHECK(exports.Find("g_testCount").sig.type.kind == Kind::Int);

    Binder b;
    b.exports = &exports;
    b.mem = &mem;
    b.find = [&](const std::string& name) { return exports.Find(name); };
    b.member = [](const std::string& name) -> std::int64_t {
        if (name == "Fov") return 0x40;
        throw Undiscovered("no " + name);
    };
    b.constructors = [&](const std::string& klass) { return std::vector<Symbol>{exports.Find(klass + "::" + klass)}; };
    b.instances = [&](const std::vector<Symbol>& ctors) {
        std::vector<std::uintptr_t> out;
        for (const Symbol& c : ctors)
            for (const std::uintptr_t a : code::ConstructedGlobals(mem, module.Map(), module, c.address)) out.push_back(a);
        return out;
    };
    Runtime rt;
    rt.mem = &mem;
    rt.call = &CallAsBackend;

    const BoundPath instance(ParsePath("instance(TestCamera)"), b);
    CHECK(instance.Address(rt) == reinterpret_cast<std::uintptr_t>(&g_testCamera));
    CHECK(BoundPath(ParsePath("instance(TestCamera)[TestCamera::Fov]:f32"), b).Number(rt) == 75.0);
    CHECK(BoundPath(ParsePath("instance(TestCamera).TestCamera::Ready()"), b).Number(rt) == 1.0);
    CHECK(BoundPath(ParsePath("instance(TestCamera).TestCamera::Mode(4)"), b).Number(rt) == 7.0);
    CHECK(BoundPath(ParsePath("instance(TestCamera).TestCamera::Self().TestCamera::Mode(0)"), b).Number(rt) == 3.0);
    CHECK(BoundPath(ParsePath("g_testCount"), b).Number(rt) == 7.0);
    CHECK(BoundPath(ParsePath("g_testCount&0x3"), b).Number(rt) == 3.0);
    // ~word: the string the pointer gives holds the word, in any case.
    CHECK(BoundPath(ParsePath("TestLevelName()~menu"), b).Number(rt) == 1.0);
    CHECK(BoundPath(ParsePath("TestLevelName()~LVL_new"), b).Number(rt) == 1.0);
    CHECK(BoundPath(ParsePath("TestLevelName()~frontend"), b).Number(rt) == 0.0);
    CHECK(BoundPath(ParsePath("TestLevelName()~menu"), b).Result() == Kind::Bool);
    // A null name reads as nothing, so the gate's unreadable rule decides.
    g_testLevelName = nullptr;
    CHECK(!BoundPath(ParsePath("TestLevelName()~menu"), b).Number(rt).has_value());
    // A string with no end within the limit reads as nothing.
    static char unended[2048];
    std::memset(unended, 'm', sizeof(unended));
    g_testLevelName = unended;
    CHECK(!BoundPath(ParsePath("TestLevelName()~menu"), b).Number(rt).has_value());
    // A name that ends right before an unreadable page still reads.
    {
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        auto* pages = static_cast<char*>(VirtualAlloc(nullptr, 2 * si.dwPageSize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        DWORD old = 0;
        CHECK(pages && VirtualProtect(pages + si.dwPageSize, si.dwPageSize, PAGE_NOACCESS, &old));
        if (!pages) return;
        char* name = pages + si.dwPageSize - 9;
        std::memcpy(name, "map_menu", 9);
        g_testLevelName = name;
        CHECK(BoundPath(ParsePath("TestLevelName()~MENU"), b).Number(rt) == 1.0);
        name[8] = 'x';  // now it runs into the unreadable page
        CHECK(!BoundPath(ParsePath("TestLevelName()~menu"), b).Number(rt).has_value());
        VirtualFree(pages, 0, MEM_RELEASE);
    }
    g_testLevelName = "levels/Menu_Lvl_New";
    // Only a pointer is looked in.
    CHECK(Throws([&] { BoundPath(ParsePath("g_testCount~menu"), b); }));
    // An address is not a string pointer: the field's own bytes are not looked in.
    CHECK(Throws([&] { BoundPath(ParsePath("instance(TestCamera)+0x8~menu"), b); }));
    // A null pointer on the way reads as nothing.
    CHECK(!BoundPath(ParsePath("g_testCameraPtr.TestCamera::Ready()"), b).Number(rt).has_value());
    g_testCameraPtr = &g_testCamera;
    CHECK(BoundPath(ParsePath("g_testCameraPtr.TestCamera::Ready()"), b).Number(rt) == 1.0);
    // wrap() puts the object where the call after it reads it: the handle's
    // second pointer here, as in Chrome's IGame.
    const std::string wrapped = "wrap(g_testCameraPtr).TestHandle::Mode(1)";
    CHECK(BoundPath(ParsePath(wrapped), b).Number(rt) == 4.0);
    CHECK([&] {
        for (const std::string& line : BoundPath(ParsePath(wrapped), b).Describe())
            if (line.find(std::string("handle+") + (kPointerSize == 8 ? "0x8" : "0x4")) != std::string::npos) return true;
        return false;
    }());
    if constexpr (kPointerSize == 8) {
        struct Getter {
            std::uint8_t code[16] = {0x48, 0x8B, 0x05, 9, 0, 0, 0, 0x48, 0x8B, 0x80, 8, 0, 0, 0, 0xC3};
            TestHandle* global = nullptr;
        } getter;
        Binder global = b;
        global.find = [&](const std::string& name) {
            Symbol symbol = b.find(name);
            if (name == "TestCamera::Self") symbol.address = reinterpret_cast<std::uintptr_t>(getter.code);
            return symbol;
        };
        const auto path = ParsePath("wrap(g_testCameraPtr).TestCamera::Self().TestCamera::Ready()");
        const BoundPath camera(path, global);
        CHECK(!camera.Number(rt));
        TestHandle handle{nullptr, nullptr};
        getter.global = &handle;
        CHECK(!camera.Number(rt));
        handle.camera_ = &g_testCamera;
        CHECK(camera.Number(rt) == 1.0);
        getter.code[14] = 0x90;
        CHECK(Throws([&] { BoundPath(path, global); }));
    }
    g_testCameraPtr = nullptr;
    CHECK(!BoundPath(ParsePath(wrapped), b).Number(rt).has_value());
    CHECK(Throws([&] { BoundPath(ParsePath("wrap(g_testCount)"), b); }));
    // The call after wrap() must read a pointer slot near the handle's start:
    // TestCamera::Mode reads mode_, past the pad.
    CHECK(Throws([&] { BoundPath(ParsePath("wrap(g_testCameraPtr).TestCamera::Mode(1)"), b); }));
    CHECK(Throws([&] { BoundPath(ParsePath("wrap(g_testCameraPtr)->0x8.TestCamera::Mode(1)"), b); }));
    // Refused at bind: an argument count, a call on a number, a function read as a variable.
    CHECK(Throws([&] { BoundPath(ParsePath("instance(TestCamera).TestCamera::Mode()"), b); }));
    // Eight arguments with `this` is as many as a path passes.
    CHECK(!Throws([&] { BoundPath(ParsePath("instance(TestCamera).TestCamera::Sum7(1, 2, 3, 4, 5, 6, 7)"), b); }));
    CHECK([&] {
        try {
            BoundPath(ParsePath("instance(TestCamera).TestCamera::Sum8(1, 2, 3, 4, 5, 6, 7, 8)"), b);
        } catch (const std::exception& e) {
            return std::string(e.what()).find("a path passes at most 8") != std::string::npos;
        }
        return false;
    }());
    CHECK(Throws([&] { BoundPath(ParsePath("g_testCount.TestCamera::Ready()"), b); }));
    CHECK(Throws([&] { BoundPath(ParsePath("TestCamera::Ready"), b); }));
    CHECK(Throws([&] { BoundPath(ParsePath("arg0"), b); }));
    // The constructor is reached from the static initializer: lea rcx, [rip+g]
    // in a leaf function on x64, mov ecx, g on x86.
    const auto sites = code::CallSites(mem, module.Map(), module, exports.Find("TestCamera::TestCamera").address);
    const auto camera = reinterpret_cast<std::uintptr_t>(&g_testCamera);
    CHECK(sites.size() == 1 && sites[0].hasPrevious &&
          (kPointerSize == 8 ? sites[0].previous.ripTarget == camera : sites[0].previous.hasImm && sites[0].previous.imm == camera));
    // A function's extent (on x86, the code reachable from its entry) and the
    // function its last byte is in.
    const std::uintptr_t update = exports.Find("TestRig::Update").address;
    const std::vector<cameraunlock::memory::Range> parts = module.Parts(update);
    CHECK(!parts.empty() && parts.front().begin == update && module.RootOf(parts.back().end - 1) == update &&
          module.PartAt(update).begin == update);
    // +[Member] and -[Member] by the offset the binder finds; one it does not
    // find turns off what reads the path.
    CHECK(BoundPath(ParsePath("instance(TestCamera)+[Fov]:f32"), b).Number(rt) == 75.0);
    CHECK(BoundPath(ParsePath("instance(TestCamera)+[Fov]+[Fov]-[Fov]:f32"), b).Number(rt) == 75.0);
    CHECK(ThrowsUndiscovered([&] { BoundPath(ParsePath("instance(TestCamera)+[Range]:f32"), b); }));
    // TestCamera::Ready reads no global.
    CHECK(ThrowsUndiscovered([&] { BoundPath(ParsePath("global(TestCamera::Ready)"), b); }));
    // A build in which no static TestCamera is constructed.
    Binder none = b;
    none.instances = [](const std::vector<Symbol>&) { return std::vector<std::uintptr_t>{}; };
    CHECK(ThrowsUndiscovered([&] { BoundPath(ParsePath("instance(TestCamera)"), none); }));
    b.hookParams = {Type{Kind::Pointer, kPointerSize, "this"}};
    CHECK(BoundPath(ParsePath("arg0[TestCamera::Fov]"), b).EndsAtAddress());
    // copy(): where the hook copies the floats at this + the member the inner path reaches.
    CHECK(Throws([&] { BoundPath(ParsePath("copy(arg0[TestCamera::Fov])"), b); }));
    std::int64_t asked = -1;
    b.copied = [&](std::int64_t member) {
        asked = member;
        return reinterpret_cast<std::uintptr_t>(&g_testCount);
    };
    const BoundPath copied(ParsePath("copy(arg0[TestCamera::Fov]+0x4)"), b);
    CHECK(asked == 0x44 && copied.EndsAtAddress() && copied.Address(rt) == reinterpret_cast<std::uintptr_t>(&g_testCount));
    CHECK(Throws([&] { BoundPath(ParsePath("copy(arg1)"), b); }));
    CHECK(Throws([&] { BoundPath(ParsePath("copy(arg0.TestCamera::Self())"), b); }));
    b.copied = [](std::int64_t) -> std::uintptr_t { throw Undiscovered("copied twice"); };
    CHECK(ThrowsUndiscovered([&] { BoundPath(ParsePath("copy(arg0[TestCamera::Fov])"), b); }));
}

// The test program's own RTTI, read as a game's is.
// A copy of an RTTI complete object locator, inside this image so its
// offsets from the image base still reach the classes it names.
std::uint32_t g_testLocator[6];

#if !defined(_WIN64)
// Constant data no relocation covers, which a test reads as other values.
extern "C" __declspec(dllexport) const std::uintptr_t g_testStray[8] = {1, 2, 3, 4, 5, 6, 7, 8};

// Memory with some pointer-sized words read as other values: the constant
// data of a module loaded where words that are no pointer equal addresses in it.
class Overlay final : public cameraunlock::memory::Memory {
public:
    Overlay(const cameraunlock::memory::Memory& under, std::vector<std::pair<std::uintptr_t, std::uintptr_t>> words)
        : under_(under), words_(std::move(words)) {}
    bool Read(std::uintptr_t addr, void* out, std::size_t size) const override {
        if (!under_.Read(addr, out, size)) return false;
        for (const auto& [at, value] : words_)
            for (std::size_t k = 0; k < kPointerSize; ++k)
                if (at + k >= addr && at + k < addr + size)
                    static_cast<std::uint8_t*>(out)[at + k - addr] = static_cast<std::uint8_t>(value >> (8 * k));
        return true;
    }

private:
    const cameraunlock::memory::Memory& under_;
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> words_;
};
#endif

void Rtti() {
    const cameraunlock::memory::ProcessMemory mem;
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const code::ModuleCode module(base);
    Exports exports;
    exports.Add("exported_tests.exe", mem, base);
    TestLight lamp;
    CHECK(code::ClassVtable(mem, module.Map(), "TestLight") == mem.Ptr(reinterpret_cast<std::uintptr_t>(&lamp)));
    const std::vector<std::uintptr_t> entries =
        code::VtableEntries(mem, module.Map(), code::ClassVtable(mem, module.Map(), "TestLight"));
    CHECK(entries.size() >= 3 && entries[1] == exports.Find("TestLight::SetRotation").address &&
          entries[2] == exports.Find("TestLight::SetPosition").address);
    const TestDevice& device = g_testDevice;
    CHECK(code::BaseOffset(mem, module.Map(), "TestDevice", "TestScreen") ==
          reinterpret_cast<const char*>(static_cast<const TestScreen*>(&device)) - reinterpret_cast<const char*>(&device));
    CHECK(code::BaseOffset(mem, module.Map(), "TestDevice", "TestBase") == 0);
    CHECK(Throws([&] { code::BaseOffset(mem, module.Map(), "TestDevice", "TestLight"); }));
    CHECK(Throws([&] { code::ClassVtable(mem, module.Map(), "TestNothing"); }));
    CHECK(code::VtableCount(mem, module.Map(), "TestLight") == 1 && code::VtableCount(mem, module.Map(), "TestDevice") == 1 &&
          code::VtableCount(mem, module.Map(), "TestTwoFaced") == 2);
    // Built here, so the literal TestHud::Print loads stays the only one.
    CHECK(code::Strings(mem, module.Map(), std::string("uht test %4.2f") + " m").size() == 1);
    CHECK(code::ChainHasAny({"CWeaponMagazined", "CWeapon"}, {"CWeapon"}));
    CHECK(!code::ChainHasAny({"CWeaponMagazined", "CWeapon"}, {"CTorch"}));
    CHECK(!code::ChainHasAny({}, {"CWeapon"}) && !code::ChainHasAny({"CWeapon"}, {}));

    // ClassChains gives what ClassChain does, once per vtable, and reads again
    // when the vtable's locator is not the one it read.
    const std::vector<std::string> deviceChain = code::ClassChain(mem, reinterpret_cast<std::uintptr_t>(&device));
    const std::vector<std::string> lampChain = code::ClassChain(mem, reinterpret_cast<std::uintptr_t>(&lamp));
    CHECK(!deviceChain.empty() && deviceChain.front() == "TestDevice" && code::ChainHasAny(deviceChain, {"TestScreen"}));
    CHECK(!lampChain.empty() && lampChain.front() == "TestLight");
    code::ClassChains chains;
    const std::vector<std::string>& first = chains.Of(mem, reinterpret_cast<std::uintptr_t>(&device));
    CHECK(first == deviceChain && &chains.Of(mem, reinterpret_cast<std::uintptr_t>(&device)) == &first);
    std::uintptr_t table[2] = {mem.Ptr(mem.Ptr(reinterpret_cast<std::uintptr_t>(&device)) - kPointerSize), 0};
    const std::uintptr_t fake = reinterpret_cast<std::uintptr_t>(&table[1]);
    const std::uintptr_t object = reinterpret_cast<std::uintptr_t>(&fake);
    CHECK(chains.Of(mem, object) == deviceChain);
    table[0] = mem.Ptr(mem.Ptr(reinterpret_cast<std::uintptr_t>(&lamp)) - kPointerSize);
    CHECK(chains.Of(mem, object) == lampChain);
    // A hit is not read again: with the locator kept and the class it names
    // changed, the chain read first comes back.
    const std::uintptr_t deviceLocator = mem.Ptr(mem.Ptr(reinterpret_cast<std::uintptr_t>(&device)) - kPointerSize);
    const std::uintptr_t lampLocator = mem.Ptr(mem.Ptr(reinterpret_cast<std::uintptr_t>(&lamp)) - kPointerSize);
    std::memcpy(g_testLocator, reinterpret_cast<const void*>(deviceLocator), sizeof(g_testLocator));
    g_testLocator[5] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(g_testLocator) - base);
    table[0] = reinterpret_cast<std::uintptr_t>(g_testLocator);
    code::ClassChains fresh;
    CHECK(fresh.Of(mem, object) == deviceChain);
    g_testLocator[4] = reinterpret_cast<const std::uint32_t*>(lampLocator)[4];
    CHECK(code::ClassChain(mem, object) == lampChain && fresh.Of(mem, object) == deviceChain);
    table[0] = 0;
    CHECK(chains.Of(mem, object).empty() && code::ClassChain(mem, object).empty());
    const std::uintptr_t none = 0;
    CHECK(chains.Of(mem, reinterpret_cast<std::uintptr_t>(&none)).empty());
}

// A whole profile bound against this program's exports, as the backend binds
// a game's: the hook, its paths, a gate, and a pin from another build.
void Binding2() {
    Game game;
    game.Add("exported_tests.exe", reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const cameraunlock::memory::ProcessMemory mem;
    const std::string head = R"T(schema = 1
[game]
name = "T"
exe = "exported_tests.exe"
[[symbol]]
name = "Trace"
uses_string = "uht: a string no function loads"
member = true
returns = "bool"
params = ["ptr", "ptr", "ptr"]
[view]
hook = "TestCamera::Look"
axes = ["z", "-x", "y"]
backward = "arg1"
up = "arg2"
position = "arg3"
fov = "arg0[TestCamera::Fov]:f32"
fov_axis = "vertical"
camera = "g_testCameraPtr"
[[gate]]
kind = "while_false"
path = "arg0.TestCamera::Ready()"
reason = "not ready"
)T";
    const Bound b = Bind(xp::Parse(head + "[collision]\ncall = \"Trace\"\nargs = [\"null\", \"from\", \"range\"]\n", "binding"),
                         game, mem);
    CHECK(b.view.hook.undecorated.find("TestCamera::Look") != std::string::npos);
    CHECK(b.view.params.size() == 4 && b.view.params[0].kind == Kind::Pointer);
    CHECK(b.gates.size() == 1 && !b.collision);
    bool noted = false;
    for (const std::string& n : b.notes)
        noted = noted || n.find("collision off: [[symbol]] Trace: no string \"uht: a string no function loads\"") == 0;
    CHECK(noted);
    // Read inside the hook as the backend would.
    const float back[3] = {1, 0, 0}, up[3] = {0, 1, 0}, pos[3] = {0, 0, 2};
    const std::uint64_t args[4] = {reinterpret_cast<std::uint64_t>(&g_testCamera), reinterpret_cast<std::uint64_t>(back),
                                   reinterpret_cast<std::uint64_t>(up), reinterpret_cast<std::uint64_t>(pos)};
    Runtime rt;
    rt.mem = &mem;
    rt.hookArgs = args;
    rt.hookArgCount = 4;
    rt.call = &CallAsBackend;
    CHECK(b.view.fov->Number(rt) == 75.0);
    CHECK(b.gates[0].path.Number(rt) == 1.0);
    CHECK(b.view.position.Address(rt) == reinterpret_cast<std::uintptr_t>(pos));
    // position_of must return a vector; Fov returns a float.
    CHECK(Throws([&] {
        Bind(xp::Parse(head + "[collision]\nenabled = false\n[[follow]]\ncomponent = \"arg0\"\nhook = \"TestCamera::Look\"\n"
                              "direction = \"arg1\"\nposition_of = \"TestCamera::Fov\"\n",
                       "follow"),
             game, mem);
    }));
    // A collision call handed the wrong count of arguments.
    CHECK(Throws([&] {
        Bind(xp::Parse(head + "[collision]\ncall = \"TestCamera::Mode\"\nargs = [\"from\"]\n", "collision"), game, mem);
    }));
    // tracked_during binds functions as any other; with one a [[symbol]] this build does not have, all are left out, the copy kept.
    const std::string copy = "[collision]\nenabled = false\n[[copy]]\nposition = \"arg3\"\nforward = \"arg1\"\nup = \"arg2\"\n";
    const Bound sky = Bind(xp::Parse(head + copy + "tracked_during = [\"TestCamera::Fov\", \"Trace\"]\n", "tracked_during"), game, mem);
    CHECK(sky.view.copies.size() == 1 && sky.view.copies[0].trackedDuring.empty());
    const Bound clouds = Bind(xp::Parse(head + copy + "tracked_during = [\"TestCamera::Fov\"]\n", "one"), game, mem);
    CHECK(clouds.view.copies.size() == 1 && clouds.view.copies[0].trackedDuring.size() == 1 &&
          clouds.view.copies[0].trackedDuring[0].undecorated.find("TestCamera::Fov") != std::string::npos);
    bool skyNoted = false;
    for (const std::string& n : sky.notes) skyNoted = skyNoted || n.find("tracked_during off, every function of it: [[symbol]] Trace") == 0;
    CHECK(skyNoted);
    CHECK(Throws([&] { Bind(xp::Parse(head + copy + "tracked_during = [\"NoSuchFunction\"]\n", "unknown"), game, mem); }));
    CHECK(Throws([&] { xp::Parse(head + copy + "tracked_during = \"TestCamera::Fov\"\n", "not a list"); }));
    // A copy whose place this build does not show leaves nothing bound, as an undiscovered [view] does.
    CHECK(ThrowsUndiscovered([&] {
        Bind(xp::Parse(head + "[collision]\nenabled = false\n[[copy]]\nposition = \"copy(arg0[TestCamera::Fov])\"\nforward = \"arg1\"\n"
                              "up = \"arg2\"\n",
                       "copy undiscovered"),
             game, mem);
    }));
}

// The crosshair's move: an aim straight ahead, seen from a head turned 30 degrees right.
void Reticle() {
    const auto v = reticle::Project({100, 0, 0}, {0, 0, 0}, {0, 30, 0}, 90, true, 1600, 900);
    CHECK(v && Near(v->x, -800 * std::tan(3.14159265358979323846 / 6) * 900 / 1600, 1e-6) && Near(v->y, 0, 1e-9));
    const auto h = reticle::Project({100, 0, 0}, {0, 0, 0}, {0, 30, 0}, 90, false, 1600, 900);
    CHECK(h && Near(h->x, -800 * std::tan(3.14159265358979323846 / 6), 1e-6));
    // Head pitched up: the aim drops down the screen.
    const auto up = reticle::Project({100, 0, 0}, {0, 0, 0}, {10, 0, 0}, 90, true, 1600, 900);
    CHECK(up && up->y > 0 && Near(up->x, 0, 1e-9));
    CHECK(!reticle::Project({-100, 0, 0}, {0, 0, 0}, {0, 0, 0}, 90, true, 1600, 900));

    Game game;
    game.Add("exported_tests.exe", reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const cameraunlock::memory::ProcessMemory mem;
    const std::string head = R"T(schema = 1
[game]
name = "T"
exe = "exported_tests.exe"
[view]
hook = "TestCamera::Look"
axes = ["z", "-x", "y"]
backward = "arg1"
up = "arg2"
position = "arg3"
fov = "arg0[TestCamera::Fov]:f32"
fov_axis = "vertical"
[collision]
enabled = false
)T";
    const std::string ret = R"T([reticle]
hook = "TestHud::Draw"
point = "TestHud::Point"
y = "arg2"
width = "g_testCount"
height = "g_testCount"
)T";
    const std::string x1 = "x = \"arg1\"\n";
    const Bound b = Bind(xp::Parse(head + ret + x1 + "distance = \"arg0[TestHud::Distance]:f32\"\n", "reticle"), game, mem);
    CHECK(b.reticle && b.reticle->distance && b.reticle->spec.x == 1 && b.reticle->spec.y == 2 && b.reticle->pointParams.size() == 7);
    TestHud hud;
    const std::uint64_t args[1] = {reinterpret_cast<std::uint64_t>(&hud)};
    Runtime rt;
    rt.mem = &mem;
    rt.hookArgs = args;
    rt.hookArgCount = 1;
    CHECK(b.reticle->distance->Number(rt) == 25.0);
    CHECK(b.reticle->width.Number(rt) == 7.0);
    // The colour is no coordinate.
    CHECK(Throws([&] { Bind(xp::Parse(head + ret + "x = \"arg4\"\n", "colour"), game, mem); }));
    // A crosshair draw that returns something cannot be skipped.
    CHECK(Throws([&] {
        std::string fov = ret;
        fov.replace(fov.find("TestHud::Draw"), 13, "TestHud::Distance");
        Bind(xp::Parse(head + fov + x1, "returns"), game, mem);
    }));
    // [view] fov is what it projects with.
    std::string noFov = head;
    noFov.erase(noFov.find("fov = "), noFov.find("[collision]") - noFov.find("fov = "));
    CHECK(Throws([&] { xp::Parse(noFov + ret + x1, "no fov"); }));
    // A light's setter reached through its vtable, its place read from the object.
    const std::string light = R"T([[follow]]
component = "arg0"
hook = "TestLight::SetRotation"
patch = "pointers"
direction = "arg1"
also = ["arg2"]
)T" + std::string("position_at = \"arg0+") + (kPointerSize == 8 ? "0x8" : "0x4") + "\"\n";
    const Bound lit = Bind(xp::Parse(head + light, "light"), game, mem);
    // In TestLight's vtable and in TestTwoFaced's, which inherits it.
    CHECK(lit.follows.size() == 1 && lit.follows[0].route.kind == xp::Patch::Pointers && lit.follows[0].route.pointers.size() == 2 &&
          lit.follows[0].positionAt && lit.follows[0].spec.also == std::vector<int>{2});
    TestLight lamp;
    const std::uint64_t lampArgs[1] = {reinterpret_cast<std::uint64_t>(&lamp)};
    Runtime lampRt;
    lampRt.mem = &mem;
    lampRt.hookArgs = lampArgs;
    lampRt.hookArgCount = 1;
    CHECK(lit.follows[0].positionAt->Address(lampRt) == reinterpret_cast<std::uintptr_t>(lamp.place_));
    CHECK(mem.Ptr(lit.follows[0].route.pointers[0]) == lit.follows[0].hook.address);
    // No vtable holds TestHud::Draw.
    CHECK(Throws([&] {
        std::string none = light;
        none.replace(none.find("TestLight::SetRotation"), 22, "TestHud::Draw");
        Bind(xp::Parse(head + none, "no pointer"), game, mem);
    }));
    CHECK(Throws([&] {
        std::string twice = light;
        twice.replace(twice.find("[\"arg2\"]"), 8, "[\"arg1\"]");
        xp::Parse(head + twice, "also twice");
    }));
    std::string noAxis = head;
    noAxis.erase(noAxis.find("fov_axis"), std::strlen("fov_axis = \"vertical\"\n"));
    CHECK(Throws([&] { xp::Parse(noAxis, "no fov_axis"); }));
    std::string sideways = head;
    sideways.replace(sideways.find("\"vertical\""), 10, "\"sideways\"");
    CHECK(Throws([&] { xp::Parse(sideways, "fov_axis sideways"); }));
    CHECK(xp::Parse(head, "vertical").view.verticalFov);
}

// [[symbol]] and [[member]] rows found in this program's code and RTTI, each
// checked against the export or the layout the compiler gave.
void Recipes() {
    Game game;
    game.Add("exported_tests.exe", reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const cameraunlock::memory::ProcessMemory mem;
    const Exports& names = game.Names();
    const std::string head = R"T(schema = 1
[game]
name = "T"
exe = "exported_tests.exe"
[[symbol]]
name = "Drawn"
member_call_in = "TestTarget::Render"
member = true
returns = "void"
params = ["ptr"]
[[symbol]]
name = "Placed"
class = "TestLight"
after = "TestLight::SetRotation"
member = true
returns = "void"
params = ["ptr", "ptr"]
[[symbol]]
name = "PlacedAgain"
class = "TestLight"
slot_called_by = "TestPlace"
member = true
returns = "void"
params = ["ptr", "f32", "f32"]
[[symbol]]
name = "Printer"
uses_string = "uht test %4.2f m"
member = true
returns = "i32"
params = ["ptr", "ptr", ")T" + std::string(kPointerSize == 8 ? "u64" : "u32") + R"T("]
[[member]]
name = "TestTarget::hud"
in = "TestTarget::Render"
passed_to = "TestHud::Draw"
[[member]]
name = "TestDevice::TestScreen"
in = "TestDevice"
base = "TestScreen"
[view]
hook = "TestCamera::Look"
axes = ["z", "-x", "y"]
backward = "arg1"
up = "arg2"
position = "arg3"
fov = "arg0[TestCamera::Fov]:f32"
fov_axis = "vertical"
[[follow]]
component = "arg0"
hook = "Placed"
patch = "pointers"
direction = "arg1"
position_at = "arg0+0x8"
[collision]
call = "Printer"
args = ["null", "range", "8"]
[reticle]
hook = "Drawn"
point = "PlacedAgain"
x = "arg1"
y = "arg2"
distance = "arg0-[TestTarget::hud]:f32"
width = "instance(TestDevice)+[TestDevice::TestScreen][TestScreen::Width]:u32"
height = "instance(TestDevice)+[TestDevice::TestScreen]+0x4:u32"
)T";
    const Bound b = Bind(xp::Parse(head, "recipes"), game, mem);
    CHECK(b.follows.size() == 1 && b.follows[0].hook.address == names.Find("TestLight::SetPosition").address);
    CHECK(b.collision && b.collision->call.address == names.Find("TestHud::Print").address);
    CHECK(b.reticle && b.reticle->hook.address == names.Find("TestHud::Draw").address &&
          b.reticle->point.address == names.Find("TestLight::SetPosition").address);
    TestTarget target;
    const std::uint64_t hudArgs[1] = {reinterpret_cast<std::uint64_t>(&target.hud_)};
    Runtime rt;
    rt.mem = &mem;
    rt.hookArgs = hudArgs;
    rt.hookArgCount = 1;
    CHECK(b.reticle->distance->Number(rt) == 12.5);
    CHECK(b.reticle->width.Number(rt) == 640.0 && b.reticle->height.Number(rt) == 360.0);
    bool noted = false;
    for (const std::string& n : b.notes) noted = noted || n.rfind("[[symbol]] Printer = exported_tests.exe+", 0) == 0;
    CHECK(noted);

    // Found more than once, or not at all: what needs it is off, the rest binds.
    std::string twice = head;
    twice.replace(twice.find("after = \"TestLight::SetRotation\""), 32, "after = \"TestLight::SetPosition\"");
    const Bound past = Bind(xp::Parse(twice, "past the end"), game, mem);
    CHECK(past.follows.empty() && past.reticle && past.collision);
    noted = false;
    for (const std::string& n : past.notes) noted = noted || n.rfind("follow off: [[symbol]] Placed: ", 0) == 0;
    CHECK(noted);
    std::string missing = head;
    missing.replace(missing.find("base = \"TestScreen\""), 19, "base = \"TestLight\"");
    const Bound noBase = Bind(xp::Parse(missing, "no base"), game, mem);
    CHECK(!noBase.reticle && noBase.collision && noBase.follows.size() == 1);
    noted = false;
    for (const std::string& n : noBase.notes) noted = noted || n.rfind("reticle off: path 'instance(TestDevice)+[TestDevice::TestScreen]", 0) == 0;
    CHECK(noted);
    // A class that holds the one `after` names at offset 0: the slot after it is its own override.
    std::string derived = head;
    derived.replace(derived.find("class = \"TestLight\"\nafter"), 19, "class = \"TestTwoFaced\"");
    const Bound turned = Bind(xp::Parse(derived, "derived"), game, mem);
    CHECK(turned.follows.size() == 1 && turned.follows[0].hook.address == names.Find("TestTwoFaced::SetPosition").address);
    // overrides: the slot itself, not the one after.
    std::string overriding = derived;
    overriding.replace(overriding.find("after = \"TestLight::SetRotation\""), 32, "overrides = \"TestLight::SetPosition\"");
    const Bound over = Bind(xp::Parse(overriding, "overrides"), game, mem);
    CHECK(over.follows.size() == 1 && over.follows[0].hook.address == names.Find("TestTwoFaced::SetPosition").address);
#if !defined(_WIN64)
    // Constant data that equals the vtable's locator and the function a follow
    // patches only because of where the module loaded: no second vtable, and
    // nothing more to patch.
    {
        const cameraunlock::memory::ModuleMap& map = game.Module("").Map();
        const auto stray = reinterpret_cast<std::uintptr_t>(g_testStray);
        bool constant = false;
        for (const cameraunlock::memory::Range& r : map.readonly) constant = constant || r.Contains(stray, sizeof g_testStray);
        CHECK(constant && !code::PointerWords(mem, map).At(stray));
        const std::uintptr_t setPosition = names.Find("TestTwoFaced::SetPosition").address;
        const std::uintptr_t vtable = code::ClassVtable(mem, map, "TestTwoFaced");
        CHECK(code::PointerWords(mem, map).At(vtable - kPointerSize) && code::PointerWords(mem, map).At(vtable + 2 * kPointerSize) &&
              mem.Ptr(vtable + 2 * kPointerSize) == setPosition);
        const Overlay planted(mem, {{stray, mem.Ptr(vtable - kPointerSize)}, {stray + kPointerSize, setPosition}});
        CHECK(code::ClassVtable(planted, map, "TestTwoFaced") == vtable);
        const Bound strayed = Bind(xp::Parse(derived, "stray words"), game, planted);
        CHECK(strayed.follows.size() == 1 && strayed.follows[0].hook.address == setPosition &&
              strayed.follows[0].route.pointers.size() == 1 && strayed.follows[0].route.pointers[0] == vtable + 2 * kPointerSize);
        // A locator names its type by address: a copy of TestTwoFaced's in
        // words no relocation covers is no third vtable.
        const std::uintptr_t locator = mem.Ptr(vtable - kPointerSize);
        std::vector<std::pair<std::uintptr_t, std::uintptr_t>> copy;
        for (std::uintptr_t k = 0; k < 5; ++k) copy.push_back({stray + 4 * k, k == 1 ? 0x40 : mem.Or0<std::uint32_t>(locator + 4 * k)});
        CHECK(code::VtableCount(Overlay(mem, copy), map, "TestTwoFaced") == 2);
    }
#endif
    // copy_of: where TestRig::Update copies the floats EyeX reads, as an offset from them.
    const std::string rigged = head + R"T([[member]]
name = "TestRig::hud"
in = "TestRig::Update"
copy_of = "TestRig::EyeX"
[weapon]
classes = ["TestRig"]
position = "arg0+[TestRig::hud][TestRig::EyeX]"
forward = "arg0+[TestRig::hud][TestRig::EyeX]+0x4"
up = "arg0+[TestRig::hud][TestRig::EyeX]+0x8"
fov_scale = "arg0[TestRig::EyeX]:f32"
)T";
    const Bound rig = Bind(xp::Parse(rigged, "copy_of"), game, mem);
    CHECK(rig.weapon.has_value());
    TestRig testRig;
    const std::uint64_t rigArgs[4] = {reinterpret_cast<std::uint64_t>(&testRig), 0, 0, 0};
    Runtime rigRt;
    rigRt.mem = &mem;
    rigRt.hookArgs = rigArgs;
    rigRt.hookArgCount = 4;
    CHECK(rig.weapon && rig.weapon->position.Address(rigRt) == reinterpret_cast<std::uintptr_t>(testRig.hud_) &&
          rig.weapon->fovScale.Number(rigRt) == 1.0);
    std::string unrigged = rigged;
    const std::string eyeX = "copy_of = \"TestRig::EyeX\"";
    unrigged.replace(unrigged.find(eyeX), eyeX.size(), "copy_of = \"TestCamera::Fov\"");
    const Bound noRig = Bind(xp::Parse(unrigged, "copy_of nothing"), game, mem);
    bool rigNoted = false;
    for (const std::string& n : noRig.notes)
        rigNoted = rigNoted || (n.rfind("weapon off: ", 0) == 0 && n.find("TestRig::hud: 0 offsets") != std::string::npos);
    CHECK(!noRig.weapon && rigNoted);
    // Counted in a vtable the class does not share: refused.
    const auto offNoted = [](const Bound& bound, const std::string& start, const std::string& part) {
        for (const std::string& n : bound.notes)
            if (n.rfind(start, 0) == 0 && n.find(part) != std::string::npos) return true;
        return false;
    };
    std::string secondBase = derived;
    secondBase.replace(secondBase.find("after = \"TestLight::SetRotation\""), 32, "after = \"TestBase::Kind\"");
    const Bound second = Bind(xp::Parse(secondBase, "second base"), game, mem);
    CHECK(second.follows.empty() && offNoted(second, "follow off: [[symbol]] Placed: ", "TestTwoFaced holds TestBase at +0x"));
    // overrides of a base held further on: through the thunk in that base's
    // vtable, and [weapon] posed by the function found, its paths in its hook.
    const std::string kindly = head + R"T([[symbol]]
name = "Kindly"
class = "TestKindly"
overrides = "TestBase::Kind"
member = true
returns = "i32"
params = ["ptr"]
[weapon]
hook = "Kindly"
up = "arg0+0x10"
forward = "arg0+0x20"
position = "arg0+0x30"
fov_scale = "arg0:f32"
)T";
    const Bound kind = Bind(xp::Parse(kindly, "overrides through a thunk"), game, mem);
    CHECK(kind.weapon && kind.weapon->hook && kind.weapon->hook->address == names.Find("TestKindly::Kind").address &&
          kind.weapon->params.size() == 1 && kind.weapon->classes.empty());
    float matrix[16] = {0.5f};
    const std::uint64_t matrixArgs[1] = {reinterpret_cast<std::uint64_t>(matrix)};
    Runtime matrixRt;
    matrixRt.mem = &mem;
    matrixRt.hookArgs = matrixArgs;
    matrixRt.hookArgCount = 1;
    CHECK(kind.weapon && kind.weapon->position.Address(matrixRt) == reinterpret_cast<std::uintptr_t>(matrix + 12) &&
          kind.weapon->fovScale.Number(matrixRt) == 0.5);
    CHECK(offNoted(kind, "[[symbol]] Kindly = ", "through the thunk that moves this back to the TestKindly"));
    // An override that takes the base as `this`, with no thunk: refused.
    std::string kindlier = kindly;
    kindlier.replace(kindlier.find("class = \"TestKindly\""), 20, "class = \"TestKindlier\"");
    const Bound kinder = Bind(xp::Parse(kindlier, "overrides with no thunk"), game, mem);
    CHECK(!kinder.weapon && offNoted(kinder, "weapon off: [[symbol]] Kindly: ", "so it does not take a TestKindlier as this"));
    std::string inherited = kindly;
    inherited.replace(inherited.find("class = \"TestKindly\""), 20, "class = \"TestTwoFaced\"");
    const Bound inherits = Bind(xp::Parse(inherited, "inherits"), game, mem);
    CHECK(!inherits.weapon && offNoted(inherits, "weapon off: [[symbol]] Kindly: ", "does not override TestBase::Kind, it inherits it"));
    std::string unrelated = head;
    unrelated.replace(unrelated.find("class = \"TestLight\"\nafter"), 19, "class = \"TestDevice\"");
    const Bound apart = Bind(xp::Parse(unrelated, "unrelated"), game, mem);
    CHECK(apart.follows.empty() && offNoted(apart, "follow off: [[symbol]] Placed: ", "TestLight"));
    // A call through a vtable slot of a class with two vtables: which one is not known.
    std::string twoFaced = head;
    twoFaced.replace(twoFaced.find("class = \"TestLight\"\nslot_called_by"), 19, "class = \"TestTwoFaced\"");
    const Bound faces = Bind(xp::Parse(twoFaced, "two vtables"), game, mem);
    CHECK(!faces.reticle && offNoted(faces, "reticle off: [[symbol]] PlacedAgain: ", "hold 2 vtables"));
    // A module this build does not load.
    std::string elsewhere = head;
    elsewhere.replace(elsewhere.find("uses_string = \"uht test %4.2f m\""), 32, "uses_string = \"uht test %4.2f m\"\nmodule = \"nothere.dll\"");
    const Bound away = Bind(xp::Parse(elsewhere, "elsewhere"), game, mem);
    CHECK(!away.collision && offNoted(away, "collision off: [[symbol]] Printer: ", "nothere.dll is not loaded"));
    // A name found from itself is a mistake in the profile, not in the build.
    std::string loop = head;
    loop.replace(loop.find("member_call_in = \"TestTarget::Render\""), 37, "member_call_in = \"Drawn\"");
    CHECK(Throws([&] { Bind(xp::Parse(loop, "loop"), game, mem); }) && !ThrowsUndiscovered([&] { Bind(xp::Parse(loop, "loop"), game, mem); }));

    // A recipe takes one way to be found.
    const std::string minimal =
        "schema = 1\n[game]\nname = \"G\"\nexe = \"g.exe\"\n"
        "[view]\nhook = \"C::Place\"\naxes = [\"z\", \"x\", \"y\"]\nposition = \"arg3\"\nforward = \"arg1\"\nup = \"arg2\"\n"
        "[collision]\nenabled = false\n";
    CHECK(Throws([&] { xp::Parse(minimal + "[[symbol]]\nname = \"F\"\n", "no way"); }));
    CHECK(Throws([&] { xp::Parse(minimal + "[[symbol]]\nname = \"F\"\nuses_string = \"x\"\nmember_call_in = \"G\"\n", "two ways"); }));
    CHECK(Throws([&] { xp::Parse(minimal + "[[symbol]]\nname = \"F\"\nclass = \"C\"\n", "class alone"); }));
    CHECK(Throws([&] { xp::Parse(minimal + "[[symbol]]\nname = \"F\"\nclass = \"C\"\nafter = \"g\"\n", "after unqualified"); }));
    CHECK(Throws([&] { xp::Parse(minimal + "[[symbol]]\nname = \"F\"\nuses_string = \"x\"\nafter = \"C::g\"\n", "after without class"); }));
    CHECK(Throws([&] { xp::Parse(minimal + "[[member]]\nname = \"M\"\nin = \"C\"\n", "member no way"); }));
    CHECK(Throws([&] { xp::Parse(minimal + "[[member]]\nname = \"M\"\nin = \"C::f\"\ncopy_of = \"C::g\"\nprinted = \"x\"\n", "copy_of and printed"); }));
    CHECK(Throws([&] { xp::Parse(minimal + "[[symbol]]\nname = \"F\"\nclass = \"C\"\noverrides = \"g\"\n", "overrides unqualified"); }));
    CHECK(Throws([&] { xp::Parse(minimal + "[[symbol]]\nname = \"F\"\nclass = \"C\"\noverrides = \"C::g\"\nafter = \"C::g\"\n", "overrides and after"); }));
    CHECK(Throws([&] { xp::Parse(minimal + "[[symbol]]\nname = \"F\"\nclass = \"C\"\noverrides = \"C::g\"\n", "overrides its own"); }));
    // [weapon] scales [view] fov, which the minimal view has none of.
    CHECK(Throws([&] {
        xp::Parse(minimal + "[weapon]\nclasses = [\"C\"]\nposition = \"arg0\"\nforward = \"arg0\"\nup = \"arg0\"\nfov_scale = \"arg0:f32\"\n",
                  "weapon without fov");
    }));
    // [weapon] hook poses the weapon itself: classes is for the [view] hook's
    // camera, and patch says how a hook is reached.
    std::string fovView = minimal;
    fovView.replace(fovView.find("up = \"arg2\"\n"), 12, "up = \"arg2\"\nfov = \"arg0:f32\"\nfov_axis = \"vertical\"\n");
    const std::string hookedWeapon = "[weapon]\nhook = \"C::Pose\"\nposition = \"arg1\"\nforward = \"arg1\"\nup = \"arg1\"\nfov_scale = \"arg0:f32\"\n";
    const xp::Profile hookedProfile = xp::Parse(fovView + hookedWeapon + "patch = \"callers\"\n", "weapon hook");
    CHECK(hookedProfile.weapon && hookedProfile.weapon->hook == "C::Pose" && hookedProfile.weapon->patch == xp::Patch::Callers &&
          hookedProfile.weapon->classes.empty());
    CHECK(Throws([&] { xp::Parse(fovView + hookedWeapon + "classes = [\"C\"]\n", "weapon hook and classes"); }));
    CHECK(Throws([&] {
        xp::Parse(fovView + "[weapon]\nclasses = [\"C\"]\npatch = \"callers\"\nposition = \"arg0\"\nforward = \"arg0\"\nup = \"arg0\"\n"
                            "fov_scale = \"arg0:f32\"\n",
                  "weapon patch without hook");
    }));
    CHECK(Throws([&] {
        xp::Parse(fovView + "[weapon]\nposition = \"arg0\"\nforward = \"arg0\"\nup = \"arg0\"\nfov_scale = \"arg0:f32\"\n", "weapon nothing hooked");
    }));
    CHECK(Throws([&] { xp::Parse(minimal + "[[member]]\nname = \"M\"\nin = \"C::f\"\nprinted = \"x\"\nmodule = \"a.dll\"\n", "module"); }));
    CHECK(Throws([&] { xp::Parse(minimal + "[[symbol]]\nname = \"F\"\nuses_string = \"x\"\n[[symbol]]\nname = \"F\"\nuses_string = \"y\"\n", "twice"); }));
    CHECK(!Throws([&] { xp::Parse(minimal + "[[member]]\nname = \"M\"\nin = \"C\"\nbase = \"B\"\nmodule = \"a.dll\"\n", "base module"); }));
    CHECK(Throws([&] { xp::Parse(minimal + "[[symbol]]\nname = \"F\"\nmember_call_in = \"G\"\nmodule = \"a.dll\"\n", "call module"); }));
}

// A crosshair drawn into a vertex stream: the stream's calls found as the
// crosshair's first and second direct calls, only its own call sites taken.
void Vertices() {
    Game game;
    game.Add("exported_tests.exe", reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const cameraunlock::memory::ProcessMemory mem;
    const Exports& names = game.Names();
    const std::string head = R"T(schema = 1
[game]
name = "T"
exe = "exported_tests.exe"
[[symbol]]
name = "Locked"
called_in = "TestCross::Render"
call = 1
member = true
returns = "ptr"
params = ["ptr", "u32", "u32", "ptr"]
[[symbol]]
name = "Unlocked"
called_in = "TestCross::Render"
call = 2
member = true
returns = "void"
params = ["ptr", "u32", "u32"]
[view]
hook = "TestCamera::Look"
axes = ["z", "-x", "y"]
backward = "arg1"
up = "arg2"
position = "arg3"
fov = "arg0[TestCamera::Fov]:f32"
fov_axis = "vertical"
[collision]
enabled = false
)T";
    const std::string ret = R"T([reticle]
hook = "TestCross::Render"
lock = "Locked"
unlock = "Unlocked"
width = "g_testCount"
height = "g_testCount"
distance_m = 10
)T";
    const Bound b = Bind(xp::Parse(head + ret, "vertices"), game, mem);
    CHECK(b.reticle && b.reticle->lock.address == names.Find("TestStream::Lock").address &&
          b.reticle->unlock.address == names.Find("TestStream::Unlock").address);
    if (!b.reticle) return;
    const std::uintptr_t render = names.Find("TestCross::Render").address;
    CHECK(b.reticle->hook.address == render && b.reticle->lockSites.size() == 1 && b.reticle->unlockSites.size() == 1);
    for (const code::CallSite& site : b.reticle->lockSites) CHECK(site.function == render && !site.jump);
    // TestOtherDraw calls the same two, and none of its sites is taken.
    const std::uintptr_t other = names.Find("TestOtherDraw").address;
    CHECK(code::Calls(mem, game.CodeOf(other), other, b.reticle->lock.address));
    for (const code::CallSite& site : b.reticle->unlockSites) CHECK(site.function == render);
    // Counted in the order the code first calls them: the third is Finish,
    // and past the last there is none.
    const std::vector<std::uintptr_t> direct = code::DirectCalls(mem, game.CodeOf(render), render);
    CHECK(direct.size() >= 3 && direct[0] == b.reticle->lock.address && direct[1] == b.reticle->unlock.address &&
          direct[2] == names.Find("TestCross::Finish").address);
    const auto Directly = [&](std::size_t n) {
        std::string t = head;
        t.replace(t.find("call = 1"), 8, "call = " + std::to_string(n));
        return Bind(xp::Parse(t + ret, "call n"), game, mem);
    };
    // The third, Finish, is called after the unlock: not a lock, so refused.
    const Bound third = Directly(3);
    bool refused = false;
    for (const std::string& n : third.notes) refused = refused || n.find("in pairs, a lock before each unlock") != std::string::npos;
    CHECK(!third.reticle && refused);
    const Bound past = Directly(direct.size() + 1);
    bool noted = false;
    const std::string calls = "reticle off: [[symbol]] Locked: TestCross::Render calls " + std::to_string(direct.size()) + " functions directly";
    for (const std::string& n : past.notes) noted = noted || n.rfind(calls, 0) == 0;
    CHECK(!past.reticle && noted);
    // The unlock's bound: never more than the lock gave, none when the strides differ.
    CHECK(reticle::MovableVertices(10, 20, 10, 20) == 10 && reticle::MovableVertices(10, 20, 4, 20) == 4 &&
          reticle::MovableVertices(4, 20, 10, 20) == 4 && reticle::MovableVertices(10, 20, 10, 24) == 0 &&
          reticle::MovableVertices(10, 4, 10, 4) == 0);
    // A lock and an unlock the hook does not call: nothing to redirect.
    std::string elsewhere = head + ret;
    elsewhere.replace(elsewhere.find("hook = \"TestCross::Render\""), 26, "hook = \"TestCross::Finish\"");
    const Bound none = Bind(xp::Parse(elsewhere, "not called"), game, mem);
    noted = false;
    for (const std::string& n : none.notes) noted = noted || n.rfind("reticle off: [reticle] TestCross::Finish makes no direct call to Locked", 0) == 0;
    CHECK(!none.reticle && noted);

    // The reader.
    const auto With = [&](const std::string& from, const std::string& to) {
        std::string t = head + ret;
        t.replace(t.find(from), from.size(), to);
        return t;
    };
    CHECK(Throws([&] { xp::Parse(With("unlock = \"Unlocked\"\n", ""), "lock alone"); }));
    CHECK(Throws([&] { xp::Parse(With("lock = \"Locked\"\n", ""), "unlock alone"); }));
    CHECK(Throws([&] { xp::Parse(With("lock = ", "point = \"P\"\nlock = "), "point too"); }));
    CHECK(Throws([&] { xp::Parse(With("lock = ", "x = \"arg1\"\nlock = "), "x too"); }));
    CHECK(Throws([&] { xp::Parse(With("hook = \"TestCross::Render\"\n", "element = \"E\"\nhooks = [\"E::f\"]\n"), "element"); }));
    CHECK(Throws([&] { xp::Parse(With("call = 1\n", ""), "called_in alone"); }));
    CHECK(Throws([&] { xp::Parse(With("called_in = \"TestCross::Render\"\ncall = 1", "uses_string = \"x\"\ncall = 1"), "call alone"); }));
    CHECK(Throws([&] { xp::Parse(With("call = 1", "call = 0"), "call 0"); }));
    CHECK(Throws([&] { xp::Parse(With("call = 1", "call = 1\nmodule = \"a.dll\""), "module"); }));
    CHECK(Throws([&] { xp::Parse(With("call = 1", "call = 1\nuses_string = \"x\""), "two ways"); }));
}

// The lean's cast through a ray pick that reads the hit back from the range
// it shortened, made only while only_while reads nonzero.
void Collision() {
    Game game;
    game.Add("exported_tests.exe", reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const cameraunlock::memory::ProcessMemory mem;
    const std::string head = R"T(schema = 1
[game]
name = "T"
exe = "exported_tests.exe"
[view]
hook = "TestCamera::Look"
axes = ["z", "-x", "y"]
backward = "arg1"
up = "arg2"
position = "arg3"
)T";
    const std::string rain = "[collision]\ncall = \"TestRain::RayPick\"\nargs = [\"null\", \"from\", \"direction\", \"range\", \"3\"]\n";
    const Bound b = Bind(xp::Parse(head + rain + "only_while = \"g_testCameraPtr\"\n", "rain"), game, mem);
    CHECK(b.collision && b.collision->onlyWhile && b.collision->args.size() == 5 &&
          b.collision->args[3].kind == BoundArg::Kind::Range && b.collision->args[0].kind == BoundArg::Kind::Null);
    frame::Map map;
    map.axes = {xp::Axis{2, 1}, xp::Axis{0, -1}, xp::Axis{1, 1}};
    map.unitsPerMetre = 1;
    Lean lean(*b.collision, map);
    const uht::view::AimCast aim = lean.Aim();
    Runtime rt;
    rt.mem = &mem;
    // Two metres above the floor, looking down: the shared frame is forward, right, up, in centimetres.
    const cameraunlock::math::Vec3 start{0, 0, 200}, down{0, 0, -1};
    g_testCameraPtr = nullptr;
    lean.Begin(rt);
    CHECK(!aim.cast(aim.context, start, down, 1000).queried);
    g_testCameraPtr = &g_testCamera;
    lean.Begin(rt);
    const cameraunlock::camera::LineHit hit = aim.cast(aim.context, start, down, 1000);
    CHECK(hit.queried && hit.hit && Near(hit.distance, 200, 1e-3));
    const cameraunlock::camera::LineHit shortCast = aim.cast(aim.context, start, down, 100);
    CHECK(shortCast.queried && !shortCast.hit);
    g_testCameraPtr = nullptr;
    const auto refused = [&](const std::string& from, const std::string& to, const char* why) {
        std::string args = rain;
        args.replace(args.find(from), from.size(), to);
        try {
            Bind(xp::Parse(head + args, "refused"), game, mem);
        } catch (const std::exception& e) {
            return std::string(e.what()).find(why) != std::string::npos;
        }
        return false;
    };
    // The hit is the range float the call shortens or the end point it moves
    // back, so args pass exactly one of them, as a pointer.
    CHECK(refused("\"range\", \"3\"", "\"null\", \"3\"", "args must pass exactly one of `range`"));
    CHECK(refused("\"range\", \"3\"", "\"range\", \"range\"", "not a pointer to a float"));
    CHECK(refused("\"direction\"", "\"to\"", "args must pass exactly one of `range`"));
    CHECK(refused("\"3\"", "\"scratch\"", kPointerSize == 8 ? "not a pointer or a class taken by value" : "not a pointer (x86 passes"));
    CHECK(refused("\"3\"", "\"g_testCameraPtr\"", "not a pointer: a path names an object"));
    CHECK(refused("\"3\"", "\"nothing here(\"", "is not from, direction, range, to, scratch, null, game, an integer or a path"));
    // An object held in place, as a base class is: its address goes over as it is.
    std::string placedArgs = rain;
    placedArgs.replace(placedArgs.find("\"null\""), 6, "\"arg0+0x8\"");
    const Bound placed = Bind(xp::Parse(head + placedArgs, "placed"), game, mem);
    CHECK(placed.collision && placed.collision->args[0].kind == BoundArg::Kind::Path && placed.collision->args[0].path->EndsAtAddress());
    if (placed.collision) {
        std::uint64_t placedHook[4] = {0x5000, 0, 0, 0};
        Runtime placedRt;
        placedRt.mem = &mem;
        placedRt.hookArgs = placedHook;
        placedRt.hookArgCount = 4;
        const auto object = placed.collision->args[0].path->Evaluate(placedRt);
        CHECK(object && object->bits == 0x5008);
    }

#if defined(_WIN64)
    // Twelve arguments: the object from a path read in the hook, a hit record
    // and an empty span in scratch, the end point moved back to the hit.
    const std::string world = "[collision]\ncall = \"TestWorld::Trace\"\n"
                              "args = [\"arg0\", \"7\", \"scratch\", \"from\", \"to\", \"0\", \"0\", \"null\", \"0\", \"0\", "
                              "\"0x100\", \"scratch\"]\n";
    const Bound w = Bind(xp::Parse(head + world, "world"), game, mem);
    CHECK(w.collision && w.collision->args.size() == 12 && w.collision->args[0].kind == BoundArg::Kind::Path &&
          w.collision->args[2].kind == BoundArg::Kind::Scratch && w.collision->args[4].kind == BoundArg::Kind::To &&
          w.collision->args[11].kind == BoundArg::Kind::Scratch);
    Lean worldLean(*w.collision, map);
    const uht::view::AimCast worldAim = worldLean.Aim();
    std::uint64_t hookArgs[4] = {reinterpret_cast<std::uint64_t>(&g_testWorld), 0, 0, 0};
    Runtime inHook;
    inHook.mem = &mem;
    inHook.hookArgs = hookArgs;
    inHook.hookArgCount = 4;
    worldLean.Begin(inHook);
    const int before = g_testWorld.traces_;
    const cameraunlock::camera::LineHit floor = worldAim.cast(worldAim.context, start, down, 1000);
    CHECK(g_testWorld.traces_ == before + 1);
    CHECK(floor.queried && floor.hit && Near(floor.distance, 200, 1e-3));
    const cameraunlock::camera::LineHit worldShort = worldAim.cast(worldAim.context, start, down, 100);
    CHECK(worldShort.queried && !worldShort.hit);
    g_testWorld.contact_ = true;
    const cameraunlock::camera::LineHit contact = worldAim.cast(worldAim.context, start, down, 1000);
    g_testWorld.contact_ = false;
    CHECK(contact.queried && contact.hit && contact.distance == 0);
    // An object that does not read: no cast is made.
    hookArgs[0] = 0;
    worldLean.Begin(inHook);
    CHECK(!worldAim.cast(worldAim.context, start, down, 1000).queried);
    CHECK(g_testWorld.traces_ == before + 3);

    // The game's own aim trace gives the object, mode and filters: only a
    // call from the clean eye along the clean look is kept, the longest of a
    // quarter second, and a cast is made only while one is that recent.
    const std::string watchedArgs = "[collision]\ncall = \"TestRaycaster::Raytrace\"\n"
                                    "args = [\"game\", \"null\", \"game\", \"scratch\", \"from\", \"to\", \"game\", \"game\", "
                                    "\"game\", \"game\", \"game\"]\n";
    const std::string fovHead = head + "fov = \"arg0[TestCamera::Fov]:f32\"\nfov_axis = \"vertical\"\n";
    const std::string nearClip = "near_clip = \"g_testNearClip\"\n";
    CHECK([&] {
        try {
            Bind(xp::Parse(head + watchedArgs + nearClip, "no fov"), game, mem);
        } catch (const std::exception& e) {
            return std::string(e.what()).find("near_clip sizes the standoff by the view's FOV") != std::string::npos;
        }
        return false;
    }());
    // Static, as is the Lean below: the detour stays in after the test, and leads to it.
    static const Bound watched = Bind(xp::Parse(fovHead + watchedArgs + nearClip, "watched"), game, mem);
    CHECK(watched.collision && watched.collision->watched && watched.collision->fromArg == 4 && watched.collision->toArg == 5 &&
          watched.collision->nearClip && watched.collision->args[0].kind == BoundArg::Kind::Game);
    CHECK(refused("\"3\"", "\"game\"", "a `game` argument is taken from the game's own aim trace"));
    if (watched.collision) {
        // The function as the game reaches it, through the detour.
        using Raytrace = unsigned char (*)(TestRaycaster*, const void*, unsigned char, void*, const TestVec*, TestVec*, unsigned short,
                                           void*, unsigned, unsigned, int);
        const auto gameCall = reinterpret_cast<Raytrace>(watched.collision->call.address);
        static std::uint64_t clock;
        clock = 1000;
        static Lean watcher(*watched.collision, map, [] { return clock; });
        CHECK(watcher.Install(hooks::kSlots - 1) == hooks::kSlots);
        const uht::view::AimCast cast = watcher.Aim();
        const uht::view::LeanQuery leanQuery = watcher.Query();
        const Frustum frustum{90, true, 16.0 / 9.0};
        const auto trace = [&](TestVec from, TestVec to, unsigned char mode) {
            unsigned char record[0x40] = {};
            return gameCall(&g_testRaycaster, nullptr, mode, record, &from, &to, 3, &g_testPlayer, 0, 9, 4044024);
        };
        // A lean to the right, with nothing beside the eye.
        const cameraunlock::math::Vec3 right{0, 1, 0};
        const auto withheld = [&] {
            const cameraunlock::camera::LeanObstruction o = leanQuery.query(leanQuery.context, start, right, 10);
            return o.queried && o.blocked && o.distance == 0;
        };
        const auto clear = [&] {
            const cameraunlock::camera::LeanObstruction o = leanQuery.query(leanQuery.context, start, right, 10);
            return o.queried && !o.blocked;
        };
        // No aim trace yet: no cast, and no lean.
        watcher.Begin(rt, frustum);
        CHECK(!cast.cast(cast.context, start, down, 1000).queried);
        CHECK(withheld());
        // The eye two metres up, looking along +z.
        const double eye[3] = {0, 2, 0}, look[3] = {0, 0, 2};
        const std::uint64_t camera = 0x1000;
        watcher.Watch(camera, eye, look);
        // Off the look, and along it from too far away: not the aim trace.
        CHECK(trace({0, 2, 0}, {0, -3, 10}, 0x37) == 1);
        CHECK(trace({0, 2, -3}, {0, 2, 22}, 0x37) == 0);
        watcher.Begin(rt, frustum);
        CHECK(!cast.cast(cast.context, start, down, 1000).queried);
        // The game's aim trace, 25 m along the look, and a shorter one with
        // another mode, which does not take its place.
        CHECK(trace({0, 2.2f, 0.1f}, {0, 2.2f, 25.1f}, 0x37) == 0);
        CHECK(trace({0, 2, 0}, {0, 2, 2}, 0x11) == 0);
        watcher.Begin(rt, frustum);
        const int tracesBefore = g_testRaycaster.traces_;
        const cameraunlock::camera::LineHit floorHit = cast.cast(cast.context, start, down, 1000);
        CHECK(floorHit.queried && floorHit.hit && Near(floorHit.distance, 200, 1e-3));
        CHECK(g_testRaycaster.traces_ == tracesBefore + 1);
        CHECK(clear());
        // The standoff: 20 cm to the near plane at 90 degrees high and 16:9
        // reaches its corners at 20 * sqrt(1 + 1 + (16/9)^2) cm, held 1.1 times that.
        const double corner = 20 * std::sqrt(2 + (16.0 / 9.0) * (16.0 / 9.0)) * 1.1;
        CHECK(Near(watcher.StandoffCm(), corner, 1e-3));
        // A near plane 5 cm out with a narrow view stays inside radius_cm.
        g_testNearClip = 0.05f;
        watcher.Begin(rt, Frustum{10, true, 1});
        CHECK(Near(watcher.StandoffCm(), 15, 1e-6));
        g_testNearClip = 0.2f;
        // No window to size the corners by: the aim is still cast, the lean is held back.
        watcher.Begin(rt, Frustum{90, true, 0});
        CHECK(cast.cast(cast.context, start, down, 1000).hit);
        CHECK(withheld());
        // A quarter second on with no aim trace: the objects are not called through.
        clock += 251;
        watcher.Begin(rt, frustum);
        CHECK(!cast.cast(cast.context, start, down, 1000).queried);
        CHECK(withheld());
        CHECK(trace({0, 2, 0}, {0, 2, 25}, 0x37) == 0);
        watcher.Begin(rt, frustum);
        CHECK(cast.cast(cast.context, start, down, 1000).hit);
        // Another camera, as a new level brings: the last one's trace is let go.
        watcher.Watch(camera + 0x10, eye, look);
        watcher.Begin(rt, frustum);
        CHECK(!cast.cast(cast.context, start, down, 1000).queried);
    }
#else
    // x86 passes a class by value on the stack, which no call here does, and
    // the backend's callers pass one stack dword per argument, so a 64-bit
    // integer is refused too.
    CHECK(Throws([] { hooks::ShapeOf({types::kThis, Type{Kind::Int, 8, "__int64"}}, types::kPtr, "f", hooks::kCallArgs); }));
    const std::string world = "[collision]\ncall = \"TestWorld::Trace\"\n"
                              "args = [\"arg0\", \"7\", \"scratch\", \"from\", \"to\", \"0\", \"0\", \"null\", \"0\", \"0\", "
                              "\"0x100\", \"scratch\"]\n";
    CHECK([&] {
        try {
            Bind(xp::Parse(head + world, "world"), game, mem);
        } catch (const std::exception& e) {
            return std::string(e.what()).find("struct TestSpan, not a pointer (x86 passes a class by value on the stack)") != std::string::npos;
        }
        return false;
    }());
#endif
}

// An element below a crosshair as Dead Island's at 5120 x 1440: turned by `turn`
// (a unit of place along x moves it (turn[0], turn[1]) on the UI's screen,
// along y (turn[2], turn[3])), and read `drift` away from where its place puts
// it until its place is first set.
struct DriftingLeaf {
    struct Place {
        float v[4] = {};
    };
    float turn[4] = {};
    float origin[2] = {};
    float drift[2] = {};
    Place place;
    bool set = false;
    bool Set(const Place& to) {
        place = to;
        set = true;
        return true;
    }
    bool Get(Place& out) const {
        out.v[0] = origin[0] + turn[0] * place.v[0] + turn[2] * place.v[1] + (set ? 0 : drift[0]);
        out.v[1] = origin[1] + turn[1] * place.v[0] + turn[3] * place.v[1] + (set ? 0 : drift[1]);
        return true;
    }
};

// The crosshair's leaves land on the shot at 16:9, 21:9 and 32:9: a head turn
// moves them across the screen only, a nod up moves them down it only, by
// where the clean aim projects in the drawn view.
void LeavesOnTheShot() {
    // The turns of Dead Island's four ticks, each with and without a drift.
    const float turns[][4] = {{1, 0, 0, 1}, {0, -1, 1, 0}, {-1, 0, 0, -1}, {0, 1, -1, 0}};
    for (const double width : {2560.0, 3440.0, 5120.0}) {
        const double height = 1440;
        for (const auto& turn : turns) {
            for (const float driftY : {0.0f, 100.0f}) {
                DriftingLeaf leaf;
                std::copy(std::begin(turn), std::end(turn), leaf.turn);
                leaf.origin[0] = static_cast<float>(width / 2);
                leaf.origin[1] = 620;
                leaf.drift[1] = driftY;
                leaf.place.v[0] = 3;
                leaf.place.v[1] = -2;
                const DriftingLeaf::Place base = leaf.place;
                const std::optional<reticle::Nudge> n = reticle::MeasureNudge(
                    base, 16.0f, [&](const DriftingLeaf::Place& to) { return leaf.Set(to); },
                    [&](DriftingLeaf::Place& out) { return leaf.Get(out); });
                CHECK(n && Near(n->jump.y, -driftY, 1e-4) && Near(n->jump.x, 0, 1e-4));
                if (!n) continue;
                for (int i = 0; i < 4; ++i) CHECK(Near(n->m[i], turn[i], 1e-5));
                // Head turned right 12 and nodded up 8 in turn; the UI's screen
                // is the window's size.
                for (const Rot head : {Rot{0, 12, 0}, Rot{8, 0, 0}}) {
                    const std::optional<reticle::Offset> at = reticle::Project({1000, 0, 0}, {0, 0, 0}, head, 62.5, true, width, height);
                    CHECK(at.has_value());
                    if (!at) continue;
                    if (head.yaw != 0) CHECK(at->x < -50 && Near(at->y, 0, 1e-6));
                    else CHECK(at->y > 50 && Near(at->x, 0, 1e-6));
                    const std::optional<reticle::Offset> d = reticle::PlaceFor(n->m, at->x, at->y);
                    CHECK(d.has_value());
                    if (!d) continue;
                    DriftingLeaf::Place to = base;
                    to.v[0] += static_cast<float>(d->x);
                    to.v[1] += static_cast<float>(d->y);
                    leaf.Set(to);
                    DriftingLeaf::Place drawn;
                    leaf.Get(drawn);
                    CHECK(Near(drawn.v[0] - n->at.x, at->x, 1e-2) && Near(drawn.v[1] - n->at.y, at->y, 1e-2));
                    leaf.Set(base);
                }
            }
        }
    }
    // A call that fails gives nothing, and the place is set back.
    DriftingLeaf stuck;
    stuck.place.v[0] = 5;
    const DriftingLeaf::Place stuckBase = stuck.place;
    int calls = 0;
    const std::optional<reticle::Nudge> failed = reticle::MeasureNudge(
        stuckBase, 16.0f, [&](const DriftingLeaf::Place& to) { return stuck.Set(to); },
        [&](DriftingLeaf::Place& out) { return ++calls < 3 && stuck.Get(out); });
    CHECK(!failed && stuck.place.v[0] == 5 && stuck.place.v[1] == 0);
}

// An element crosshair: its hooks found in its own vtable only, an import
// thunk found by the import it jumps through, the calls that move it checked
// against their decoration and made through the hook ABI.
void Elements() {
    Game game;
    game.Add("exported_tests.exe", reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const cameraunlock::memory::ProcessMemory mem;
    const Exports& names = game.Names();

    // The thunk the linker made for the import declared without dllimport.
    const std::vector<std::uintptr_t> thunks = code::ImportThunks(mem, game.Module("").Map(), "GetCurrentProcessorNumber");
    CHECK(thunks.size() == 1 && thunks[0] == reinterpret_cast<std::uintptr_t>(ThunkedImport()));
    CHECK(Throws([&] { code::ImportThunks(mem, game.Module("").Map(), "UhtNoSuchImport"); }));

    const std::string head = R"T(schema = 1
[game]
name = "T"
exe = "exported_tests.exe"
[[symbol]]
name = "Thunk"
import_thunk = "GetCurrentProcessorNumber"
member = true
returns = "void"
params = ["ptr"]
[view]
hook = "TestCamera::Look"
axes = ["z", "-x", "y"]
backward = "arg1"
up = "arg2"
position = "arg3"
fov = "arg0[TestCamera::Fov]:f32"
fov_axis = "vertical"
[collision]
call = "TestRain::RayPick"
args = ["null", "from", "direction", "range", "3"]
)T";
    const std::string ret = R"T([reticle]
element = "TestElement"
hooks = ["TestElement::PostUpdate", "TestElement::PostHierarchy"]
get_position = "TestElement::GetPos"
get_top_left = "TestElement::GetCorner"
set_position = "TestElement::SetPos"
parent = "TestElement::GetParent"
to_local = "TestElement::ToLocal"
set_visible = "TestElement::SetVisible"
is_visible = "TestElement::IsVisible"
width = "g_testCount"
height = "g_testCount"
distance_m = 10
)T";
    const Bound b = Bind(xp::Parse(head + ret, "element"), game, mem);
    CHECK(b.reticle && b.reticle->elementHooks.size() == 2 && b.reticle->hookParams.size() == 1);
    if (!b.reticle) return;
    // In TestElement's vtable only, not in TestElementChild's, which holds them too.
    const std::uintptr_t vtable = code::ClassVtable(mem, game.Module("").Map(), "TestElement");
    for (const BoundReticle::ElementHook& h : b.reticle->elementHooks) {
        CHECK(h.slots.size() == 1 && h.slots[0] >= vtable && h.slots[0] < vtable + 0x100 && mem.Ptr(h.slots[0]) == h.fn.address);
    }
    CHECK(b.reticle->elementHooks[0].fn.address == names.Find("TestElement::PostUpdate").address);
    CHECK(b.reticle->width.Number(Runtime{&mem}) == 7.0);
    // The child's own vtable holds the inherited ones.
    std::string child = head + ret;
    child.replace(child.find("element = \"TestElement\""), 23, "element = \"TestElementChild\"");
    const Bound c = Bind(xp::Parse(child, "child"), game, mem);
    CHECK(c.reticle && c.reticle->elementHooks[0].slots.size() == 1 && c.reticle->elementHooks[0].slots[0] != b.reticle->elementHooks[0].slots[0]);

    // The calls, made as the reticle makes them: `this`, then a vec3's
    // hidden return pointer, floats by their bits in the low 32.
    TestElement ui, parent;
    ui.parent_ = &parent;
    const Type self{Kind::Pointer, kPointerSize, "this"}, ptr{Kind::Pointer, kPointerSize, "ptr"}, f32{Kind::Float, 4, "f32"}, bl{Kind::Bool, 1, "bool"},
        none{Kind::Void, 0, "void"};
    // Hooks are refused, before any is made, past the last slot.
    CHECK(!Throws([] { hooks::Reserve(hooks::kSlots - 2, 2); }));
    CHECK(Throws([] { hooks::Reserve(hooks::kSlots - 2, 3); }));
    float got[4] = {};
    std::uint64_t a[hooks::kArgs] = {reinterpret_cast<std::uint64_t>(&ui), reinterpret_cast<std::uint64_t>(got)};
    CHECK(hooks::CallOn(b.reticle->getPosition.address, hooks::ShapeOf({self, ptr}, ptr, "get"), a) && got[0] == 4 && got[1] == 5);
    CHECK(hooks::CallOn(b.reticle->getTopLeft.address, hooks::ShapeOf({self, ptr}, ptr, "corner"), a) && got[0] == -4);
    const float to[4] = {20, 30, 6, 0};
    a[1] = reinterpret_cast<std::uint64_t>(to);
    CHECK(hooks::CallOn(b.reticle->setPosition.address, hooks::ShapeOf({self, ptr}, none, "set"), a) && ui.pos_.x == 20 && ui.pos_.y == 30);
    // A larger place moved the corner up and left.
    CHECK(reticle::NudgeSign(-4, -20) == -1.0f && reticle::NudgeSign(1, 2) == 1.0f && reticle::NudgeSign(3, 3) == 0.0f);
    const auto parentOf = hooks::CallOn(b.reticle->parent.address, hooks::ShapeOf({self}, ptr, "parent"), a);
    CHECK(parentOf && *parentOf == reinterpret_cast<std::uint64_t>(&parent));
    float lx = 0, ly = 0;
    const float px = 640, py = 360;
    std::uint32_t pxBits = 0, pyBits = 0;
    std::memcpy(&pxBits, &px, 4);
    std::memcpy(&pyBits, &py, 4);
    std::uint64_t la[hooks::kArgs] = {reinterpret_cast<std::uint64_t>(&parent), pxBits, pyBits, reinterpret_cast<std::uint64_t>(&lx),
                                      reinterpret_cast<std::uint64_t>(&ly)};
    CHECK(hooks::CallOn(b.reticle->toLocal.address, hooks::ShapeOf({self, f32, f32, ptr, ptr}, none, "local"), la) && lx == 320 && ly == 180);
    a[1] = 0;
    CHECK(hooks::CallOn(b.reticle->setVisible.address, hooks::ShapeOf({self, bl}, none, "visible"), a) && !ui.visible_);
    const auto visible = hooks::CallOn(b.reticle->isVisible.address, hooks::ShapeOf({self}, bl, "is visible"), a);
    CHECK(visible && (*visible & 0xFF) == 0);
    const reticle::Offset pixel = reticle::WindowPixel({-100, 20}, 1280, 720);
    CHECK(pixel.x == 540 && pixel.y == 380);

    // Measured on the UI's screen in place of to_local and get_top_left.
    std::string screen = head + ret;
    for (const auto& [from, with] : {std::pair<std::string, std::string>{"get_top_left = \"TestElement::GetCorner\"", "screen_position = \"TestElement::GetScreenPos\""},
                                   {"to_local = \"TestElement::ToLocal\"", "size = \"TestElement::GetSize\""}})
        screen.replace(screen.find(from), from.size(), with);
    const Bound s = Bind(xp::Parse(screen, "screen"), game, mem);
    CHECK(s.reticle && !s.reticle->toLocal.address && !s.reticle->getTopLeft.address && s.reticle->screenPosition.address &&
          s.reticle->size.address);
    if (s.reticle) {
        a[1] = reinterpret_cast<std::uint64_t>(got);
        CHECK(hooks::CallOn(s.reticle->screenPosition.address, hooks::ShapeOf({self, ptr}, ptr, "screen"), a) && got[0] == 60 && got[1] == 140);
        a[0] = reinterpret_cast<std::uint64_t>(&parent);
        CHECK(hooks::CallOn(s.reticle->size.address, hooks::ShapeOf({self, ptr}, ptr, "size"), a) && got[0] == 1920 && got[1] == 1080);
        a[0] = reinterpret_cast<std::uint64_t>(&ui);
    }
    // 320 pixels right on a 1280 window is 480 of 1920 units, 240 places back
    // where a place moves it 2 to the left; 90 down on 720 is 135 of 1080, 45 places.
    CHECK(reticle::ParentUnits(320, 1280, 1920, -2) == -240 && reticle::ParentUnits(90, 720, 1080, 3) == 45);
    const auto screenFails = [&](const std::string& from, const std::string& to) {
        std::string text = screen;
        text.replace(text.find(from), from.size(), to);
        return Throws([&] { xp::Parse(text, "screen reader"); });
    };
    CHECK(!screenFails("size = ", "size = "));
    CHECK(screenFails("size = ", "to_local = \"TestElement::ToLocal\"\nsize = "));
    CHECK(screenFails("size = ", "get_top_left = \"TestElement::GetCorner\"\nsize = "));
    CHECK(screenFails("size = \"TestElement::GetSize\"\n", ""));
    CHECK(screenFails("screen_position = \"TestElement::GetScreenPos\"\n", ""));

    // The elements at the bottom of its tree, however deep.
    CHECK(!b.reticle->child.address);
    const std::string childKeys = "child_count = \"TestElement::GetChildrenCount\"\nchild = \"TestElement::GetChild\"\n";
    std::string below = screen;
    below.replace(below.find("set_visible = "), 14, childKeys + "set_visible = ");
    // Measured on the UI's screen only.
    std::string byLocal = head + ret;
    byLocal.replace(byLocal.find("set_visible = "), 14, childKeys + "set_visible = ");
    CHECK(Throws([&] { xp::Parse(byLocal, "child keys with to_local"); }));
    const Bound under = Bind(xp::Parse(below, "below"), game, mem);
    CHECK(under.reticle && under.reticle->child.address == names.Find("TestElement::GetChild").address &&
          under.reticle->childCount.address == names.Find("TestElement::GetChildrenCount").address);
    if (under.reticle) {
        TestElement top, left, right, leaf;
        top.children_[0] = &left;
        top.children_[1] = &right;
        top.childCount_ = 2;
        right.children_[0] = &leaf;
        right.childCount_ = 1;
        std::uintptr_t found[4] = {};
        CHECK(reticle::Leaves(*under.reticle, reinterpret_cast<std::uintptr_t>(&top), found, 4) == 2);
        CHECK(found[0] == reinterpret_cast<std::uintptr_t>(&left) && found[1] == reinterpret_cast<std::uintptr_t>(&leaf));
        // More than there is room for, and a missing element, are failures.
        CHECK(reticle::Leaves(*under.reticle, reinterpret_cast<std::uintptr_t>(&top), found, 1) == -1);
        right.children_[0] = nullptr;
        CHECK(reticle::Leaves(*under.reticle, reinterpret_cast<std::uintptr_t>(&top), found, 4) == -1);
        // An element with nothing below it has no leaves of its own.
        CHECK(reticle::Leaves(*under.reticle, reinterpret_cast<std::uintptr_t>(&left), found, 4) == 0);
    }
    // The change of place that moves an element across the UI's screen.
    const float straight[4] = {1, 0, 0, 1}, turned[4] = {0, 1, -1, 0}, flat[4] = {1, 0, 2, 0};
    const std::optional<reticle::Offset> same = reticle::PlaceFor(straight, 10, -4);
    CHECK(same && same->x == 10 && same->y == -4);
    // Turned a quarter: a unit along x moves it down the screen, along y left.
    const std::optional<reticle::Offset> quarter = reticle::PlaceFor(turned, 10, 0);
    CHECK(quarter && Near(quarter->x, 0, 1e-9) && Near(quarter->y, -10, 1e-9));
    CHECK(!reticle::PlaceFor(flat, 1, 1));
    LeavesOnTheShot();
    std::string badBelow = below;
    badBelow.replace(badBelow.find("\"TestElement::GetChild\""), 23, "\"TestElement::GetPos\"");
    CHECK(Throws([&] { Bind(xp::Parse(badBelow, "child shape"), game, mem); }));
    std::string noIndex = below;
    noIndex.replace(noIndex.find("\"TestElement::GetChild\""), 23, "\"TestElement::GetParent\"");
    CHECK(Throws([&] { Bind(xp::Parse(noIndex, "child without an index"), game, mem); }));
    std::string halfBelow = below;
    halfBelow.erase(halfBelow.find("child = "), std::strlen("child = \"TestElement::GetChild\"\n"));
    CHECK(Throws([&] { xp::Parse(halfBelow, "child_count alone"); }));

    // The thunk binds as a [[symbol]]; a module that is not loaded turns off
    // only what needs it.
    std::string thunked = head + ret;
    thunked.replace(thunked.find("hooks = [\"TestElement::PostUpdate\""), 34, "hooks = [\"Thunk\"");
    const Bound t = Bind(xp::Parse(thunked, "thunk hook"), game, mem);
    CHECK(!t.reticle && t.collision);
    bool noted = false;
    for (const std::string& n : t.notes)
        noted = noted || (n.rfind("reticle off: [reticle] Thunk in the vtable of TestElement: none of its ", 0) == 0);
    CHECK(noted);
    noted = false;
    for (const std::string& n : t.notes)
        noted = noted || n.rfind("[[symbol]] Thunk = exported_tests.exe+", 0) == 0;
    CHECK(noted);
    std::string away = thunked;
    away.replace(away.find("import_thunk = \"GetCurrentProcessorNumber\""), 42,
                 "import_thunk = \"GetCurrentProcessorNumber\"\nmodule = \"nothere.dll\"");
    const Bound gone = Bind(xp::Parse(away, "thunk elsewhere"), game, mem);
    CHECK(!gone.reticle && gone.collision);
    std::string unimported = thunked;
    unimported.replace(unimported.find("GetCurrentProcessorNumber"), 25, "UhtNoSuchImport");
    const Bound none2 = Bind(xp::Parse(unimported, "not imported"), game, mem);
    CHECK(!none2.reticle);
    noted = false;
    for (const std::string& n : none2.notes)
        noted = noted || (n.rfind("reticle off: [[symbol]] Thunk: ", 0) == 0 && n.find("imports no function named UhtNoSuchImport") != std::string::npos);
    CHECK(noted);

    // A class with no RTTI vtable: off, the rest binds.
    std::string noVtable = head + ret;
    noVtable.replace(noVtable.find("element = \"TestElement\""), 23, "element = \"TestHud\"");
    const Bound nv = Bind(xp::Parse(noVtable, "no vtable"), game, mem);
    CHECK(!nv.reticle && nv.collision);
    // A call whose decoration is not the one an element is moved with: a profile error.
    const auto refused = [&](const std::string& from, const std::string& to) {
        std::string text = head + ret;
        text.replace(text.find(from), from.size(), to);
        return Throws([&] { Bind(xp::Parse(text, "refused"), game, mem); });
    };
    CHECK(refused("get_position = \"TestElement::GetPos\"", "get_position = \"TestHud::Distance\""));
    CHECK(refused("to_local = \"TestElement::ToLocal\"", "to_local = \"TestElement::SetPos\""));
    CHECK(refused("is_visible = \"TestElement::IsVisible\"", "is_visible = \"TestElement::GetParent\""));
    CHECK(refused("set_visible = \"TestElement::SetVisible\"", "set_visible = \"TestElement::SetPos\""));
    CHECK(refused("parent = \"TestElement::GetParent\"", "parent = \"TestElement::GetPos\""));
    // A hook that takes something.
    CHECK(refused("\"TestElement::PostHierarchy\"]", "\"TestElement::SetPos\"]"));

    // The reader: an element takes hooks and every call, and no point keys;
    // points take none of the element's.
    const auto parseFails = [&](const std::string& text) { return Throws([&] { xp::Parse(head + text, "reader"); }); };
    CHECK(!parseFails(ret));
    CHECK(parseFails(ret + "point = \"TestHud::Point\"\n"));
    CHECK(parseFails(ret + "x = \"arg1\"\n"));
    std::string noHooks = ret;
    noHooks.erase(noHooks.find("hooks = "), noHooks.find("get_position") - noHooks.find("hooks = "));
    CHECK(parseFails(noHooks));
    for (const char* key : {"get_position", "get_top_left", "set_position", "parent", "to_local", "set_visible", "is_visible"}) {
        std::string without = ret;
        const std::size_t at = without.find(std::string(key) + " = ");
        without.erase(at, without.find('\n', at) + 1 - at);
        CHECK(parseFails(without));
    }
    const std::string points = "[reticle]\nhook = \"TestHud::Draw\"\npoint = \"TestHud::Point\"\nx = \"arg1\"\ny = \"arg2\"\n"
                               "width = \"g_testCount\"\nheight = \"g_testCount\"\n";
    CHECK(!parseFails(points));
    CHECK(parseFails(points + "hooks = [\"TestElement::PostUpdate\"]\n"));
    CHECK(parseFails(points + "to_local = \"TestElement::ToLocal\"\n"));
    CHECK(parseFails(points + "child_count = \"TestElement::GetChildrenCount\"\nchild = \"TestElement::GetChild\"\n"));
    CHECK(parseFails(points + "size = \"TestElement::GetSize\"\n"));
    std::string noX = points;
    noX.erase(noX.find("x = "), std::strlen("x = \"arg1\"\n"));
    CHECK(parseFails(noX));
    // import_thunk is one way of its own, and takes a module.
    const std::string minimal =
        "schema = 1\n[game]\nname = \"G\"\nexe = \"g.exe\"\n"
        "[view]\nhook = \"C::Place\"\naxes = [\"z\", \"x\", \"y\"]\nposition = \"arg3\"\nforward = \"arg1\"\nup = \"arg2\"\n"
        "[collision]\nenabled = false\n";
    CHECK(Throws([&] { xp::Parse(minimal + "[[symbol]]\nname = \"F\"\nimport_thunk = \"x\"\nuses_string = \"y\"\n", "two ways"); }));
    CHECK(Throws([&] { xp::Parse(minimal + "[[symbol]]\nname = \"F\"\nimport_thunk = \"x\"\nclass = \"C\"\nafter = \"C::f\"\n", "class too"); }));
    CHECK(!Throws([&] { xp::Parse(minimal + "[[symbol]]\nname = \"F\"\nimport_thunk = \"x\"\nmodule = \"a.dll\"\n", "module"); }));
}

std::string ReadText(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

// A GUI element by path: the path passes text, and the element is placed by
// its layout's offsets in its parent's units from the [view] hook's thread.
void GuiElement() {
    Game game;
    game.Add("exported_tests.exe", reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const cameraunlock::memory::ProcessMemory mem;
    g_testGui.crosshair_.parent_ = &g_testGui.layer_;
    Runtime rt;
    rt.mem = &mem;
    rt.call = &CallAsBackend;

    const std::string head = R"T(schema = 1
[game]
name = "T"
exe = "exported_tests.exe"
[view]
hook = "TestCamera::Look"
axes = ["z", "-x", "y"]
backward = "arg1"
up = "arg2"
position = "arg3"
fov = "arg0[TestCamera::Fov]:f32"
fov_axis = "vertical"
[collision]
call = "TestRain::RayPick"
args = ["null", "from", "direction", "range", "3"]
)T";
    const std::string ret = R"T([reticle]
gui = 'g_testGui.TestGuiManager::Find("hud", "hud/crosshair")'
layout = "TestGuiElement::GetLayout"
set_x = "TestLayout::SetLeft"
set_y = "TestLayout::SetTop"
get_x = "TestLayout::GetLeft"
get_y = "TestLayout::GetTop"
parent = "TestGuiElement::GetParent"
screen_to_local = "TestGuiElement::MapScreenToLocal"
width = "g_testScreenWidth"
height = "g_testScreenHeight"
)T";
    const Bound b = Bind(xp::Parse(head + ret, "gui"), game, mem);
    CHECK(b.reticle && b.reticle->gui && b.reticle->hookParams.size() == 4);
    if (!b.reticle || !b.reticle->gui) return;
    // Text goes to a char const * as itself and to a string_base by reference
    // as a word holding it.
    CHECK(b.reticle->gui->Address(rt) == reinterpret_cast<std::uintptr_t>(&g_testGui.crosshair_));
    Exports exports;
    exports.Add("exported_tests.exe", mem, reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    Binder binder;
    binder.exports = &exports;
    binder.mem = &mem;
    binder.find = [&](const std::string& name) { return exports.Find(name); };
    CHECK(BoundPath(ParsePath("g_testGui.TestGuiManager::Count(\"four\")"), binder).Number(rt) == 4.0);
    CHECK(Throws([&] { BoundPath(ParsePath("g_testCameraPtr.TestCamera::Mode(\"4\")"), binder); }));

    const auto refused = [&](const std::string& from, const std::string& to, const char* why) {
        std::string text = head + ret;
        text.replace(text.find(from), from.size(), to);
        try {
            Bind(xp::Parse(text, "refused"), game, mem);
        } catch (const std::exception& e) {
            return std::string(e.what()).find(why) != std::string::npos;
        }
        return false;
    };
    CHECK(refused("set_x = \"TestLayout::SetLeft\"", "set_x = \"TestLayout::GetLeft\"", "not the member function"));
    CHECK(refused("parent = \"TestGuiElement::GetParent\"\n", "", "gui needs parent"));
    CHECK(refused("screen_to_local = \"TestGuiElement::MapScreenToLocal\"\n", "", "gui needs screen_to_local"));
    CHECK(refused("gui = 'g_testGui.TestGuiManager::Find(\"hud\", \"hud/crosshair\")'\n", "", "is for a GUI element"));
    CHECK(refused("width = ", "hook = \"TestHud::Draw\"\nwidth = ", "are for the other ways"));

    frame::Map map;
    map.axes = {xp::Axis{2, 1}, xp::Axis{0, -1}, xp::Axis{1, 1}};
    CHECK(reticle::Install(*b.reticle, map, 3) == 3);
    TestLayout& lay = g_testGui.crosshair_.layout_;
    lay.left_ = 10;
    lay.top_ = -5;
    // The view turned 10 degrees right of the clean aim, which hits nothing:
    // the aim lands left of the middle, by the screen's half height over
    // tan 30 degrees times tan 10, in the canvas's units 3/4 of that.
    exported::view::Drawn d{{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 10, 0}, 60, true};
    reticle::PlaceGui(rt, d, true, std::nullopt);
    const double px = -720.0 / std::tan(30 * 3.14159265358979323846 / 180) * std::tan(10 * 3.14159265358979323846 / 180);
    CHECK(Near(lay.left_, 10 + 0.75 * px, 0.05) && Near(lay.top_, -5, 1e-4));
    // Pitched 10 degrees up: the aim lands below the middle by as much.
    exported::view::Drawn up{{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {10, 0, 0}, 60, true};
    reticle::PlaceGui(rt, up, true, std::nullopt);
    CHECK(Near(lay.left_, 10, 1e-4) && Near(lay.top_, -5 - 0.75 * px, 0.05));
    // A hit 2 m along the aim from an eye 30 cm to the right lands left of the middle too.
    exported::view::Drawn leaned{{0, 0, 0}, {0, 30, 0}, {0, 0, 0}, {0, 0, 0}, 60, true};
    reticle::PlaceGui(rt, leaned, true, Vec3{200, 0, 0});
    const double leanPx = -720.0 * (30.0 / 200.0) / std::tan(30 * 3.14159265358979323846 / 180);
    CHECK(Near(lay.left_, 10 + 0.75 * leanPx, 0.05));
    // Behind the tracked view: off the screen.
    exported::view::Drawn behind{{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 180, 0}, 60, true};
    reticle::PlaceGui(rt, behind, true, std::nullopt);
    CHECK(lay.left_ > 10000);
    // The clean view: back where the game put it.
    reticle::PlaceGui(rt, std::nullopt, false, std::nullopt);
    CHECK(lay.left_ == 10 && lay.top_ == -5);
    // The game places it itself: that is where the aim is added to.
    lay.top_ = 40;
    reticle::PlaceGui(rt, d, true, std::nullopt);
    CHECK(Near(lay.left_, 10 + 0.75 * px, 0.05) && lay.top_ == 40);
    // No HUD: nothing is called and nothing moves.
    g_testGui.up_ = false;
    reticle::PlaceGui(rt, std::nullopt, false, std::nullopt);
    CHECK(Near(lay.left_, 10 + 0.75 * px, 0.05));
    // The same element back: its offsets are still added to where the game put it.
    g_testGui.up_ = true;
    reticle::PlaceGui(rt, d, true, std::nullopt);
    CHECK(Near(lay.left_, 10 + 0.75 * px, 0.05) && lay.top_ == 40);
    reticle::PlaceGui(rt, std::nullopt, false, std::nullopt);
    CHECK(lay.left_ == 10 && lay.top_ == 40);
}

// A beam drawn on the screen leads the head: with the multiplier at 1 it stays
// on the drawn view's centre, at 0 it stays on the clean view's, and past
// that it turns on by the multiplier times the head's turn.
void ScreenBeam() {
    namespace sb = uht::exported::screen_beam;
    const double deg = 3.14159265358979323846 / 180.0;
    const auto at = [](const sb::Tangents& t, double right, double up) { return Near(t.right, right, 1e-9) && Near(t.up, up, 1e-9); };
    CHECK(at(sb::Lead({0, 30, 0}, {0, 30, 0}, 3), 0, 0));
    CHECK(at(sb::Lead({0, 0, 0}, {0, 10, 0}, 1), 0, 0));
    CHECK(at(sb::Lead({0, 0, 0}, {0, 10, 0}, 3), std::tan(20 * deg), 0));
    CHECK(at(sb::Lead({0, 0, 0}, {0, 10, 0}, 0), -std::tan(10 * deg), 0));
    CHECK(at(sb::Lead({0, 50, 0}, {0, 35, 0}, 1.5), -std::tan(7.5 * deg), 0));
    CHECK(at(sb::Lead({0, 0, 0}, {10, 0, 0}, 3), 0, std::tan(20 * deg)));
    CHECK(at(sb::Lead({5, 0, 0}, {-5, 0, 0}, 2), 0, -std::tan(10 * deg)));
    // At 0, with the head turned and pitched: the clean forward in the drawn
    // view's axes (forward, right, up are (cp cy, cp sy, sp), (-sy, cy, 0) and
    // (-sp cy, -sp sy, cp) for a pitch p and yaw y).
    const double p = 10 * deg, y = 20 * deg;
    CHECK(at(sb::Lead({0, 0, 0}, {10, 20, 0}, 0), -std::sin(y) / (std::cos(p) * std::cos(y)), -std::tan(p)));
    // The turn is the shortest way across yaw's wrap.
    CHECK(at(sb::Lead({0, 175, 0}, {0, -175, 0}, 2), std::tan(10 * deg), 0));
    // A beam the head would turn behind the eye is held 80 degrees off.
    CHECK(at(sb::Lead({0, 0, 0}, {0, 30, 0}, 5), std::tan(80 * deg), 0));
}

void Profiles() {
    int count = 0;
    for (const auto& entry : ShippedProfiles(UHT_PROFILES_DIR)) {
        if (entry.path().extension() != ".toml") continue;
        ++count;
        const bool parses = !Throws([&] { xp::Parse(ReadText(entry.path()), entry.path().string()); });
        if (!parses) {
            try {
                xp::Parse(ReadText(entry.path()), entry.path().string());
            } catch (const std::exception& e) {
                std::printf("%s\n", e.what());
            }
        }
        CHECK(parses);
    }
    CHECK(count > 0);

    const std::string minimal =
        "schema = 1\n[game]\nname = \"G\"\nexe = \"g.exe\"\n"
        "[view]\nhook = \"C::Place\"\naxes = [\"z\", \"x\", \"y\"]\nposition = \"arg3\"\nforward = \"arg1\"\nup = \"arg2\"\n"
        "[collision]\nenabled = false\n";
    CHECK(!Throws([&] { xp::Parse(minimal, "minimal"); }));
    CHECK(Throws([&] { xp::Parse(minimal + "[reticle]\n", "reticle"); }));
    CHECK(Throws([&] {
        std::string twice = minimal;
        twice.replace(twice.find("\"y\"]"), 4, "\"x\"]");
        xp::Parse(twice, "axes");
    }));
    CHECK(Throws([&] { xp::Parse(minimal.substr(0, minimal.find("[collision]")), "no collision"); }));
}

// Each way a profile is refused, with the message it is refused with: the
// text is what a player sees in the log, so the parser keeps it word for word.
void ProfileErrors() {
    const std::string head = "schema = 1\n[game]\nname = \"G\"\nexe = \"g.exe\"\n";
    const std::string view =
        "[view]\nhook = \"C::Place\"\naxes = [\"z\", \"x\", \"y\"]\nposition = \"arg3\"\nforward = \"arg1\"\nup = \"arg2\"\n";
    const std::string fov = "fov = \"arg4:f32\"\nfov_axis = \"vertical\"\n";
    const std::string off = "[collision]\nenabled = false\n";
    const auto with = [&](const std::string& viewExtra, const std::string& after) { return head + view + viewExtra + off + after; };
    const std::string sym = "[[symbol]]\nname = \"S\"\n";
    const std::string mem = "[[member]]\nname = \"M\"\nin = \"C::F\"\n";
    const std::string follow = "[[follow]]\ncomponent = \"arg0\"\nhook = \"L::Aim\"\ndirection = \"arg1\"\n";
    const std::string reticle = "[reticle]\nwidth = \"W:u32\"\nheight = \"H:u32\"\n";
    const std::string element =
        "element = \"Hud\"\nhooks = [\"Hud::Update\"]\nget_position = \"Hud::Pos\"\nget_top_left = \"Hud::TopLeft\"\n"
        "set_position = \"Hud::SetPos\"\nparent = \"Hud::Parent\"\nto_local = \"Hud::ToLocal\"\n"
        "set_visible = \"Hud::Show\"\nis_visible = \"Hud::Shown\"\n";
    const std::string gui = "gui = \"arg0+0x10:ptr\"\nlayout = \"E::Layout\"\nset_x = \"L::SetX\"\nset_y = \"L::SetY\"\n"
                            "get_x = \"L::X\"\nget_y = \"L::Y\"\nparent = \"E::Parent\"\nscreen_to_local = \"E::ToLocal\"\n";
    const std::string weapon = "[weapon]\nposition = \"arg1\"\nforward = \"arg1\"\nup = \"arg2\"\nfov_scale = \"S:f32\"\n";
    struct Case {
        const char* name;
        std::string text;
        const char* message;
    };
    const Case cases[] = {
        {"view_near gate", with("", "[[gate]]\nkind = \"view_near\"\npath = \"arg0\"\nreason = \"near\"\n"), "profile p.toml: the exported backend has no view_near gate (near)"},
        {"pass_if_missing gate", with("", "[[gate]]\nkind = \"while_true\"\npath = \"arg0\"\nreason = \"menu\"\nunreadable = \"pass_if_missing\"\n"),
         "profile p.toml: [[gate]] menu: unreadable = \"pass_if_missing\" has no meaning here, a path that does not read is one case to the exported backend, which cannot tell a missing name from a null link; use block or pass"},
        {"symbol without name", with("", "[[symbol]]\nuses_string = \"x\"\n"), "profile p.toml: [[symbol]] needs a name"},
        {"symbol twice", with("", sym + "uses_string = \"x\"\n" + sym + "uses_string = \"y\"\n"), "profile p.toml: two [[symbol]] rows are named S"},
        {"symbol member without this", with("", sym + "uses_string = \"x\"\nmember = true\nparams = [\"u32\"]\n"), "profile p.toml: [[symbol]] S is a member function, so its first param is the ptr `this`"},
        {"symbol bad type", with("", sym + "uses_string = \"x\"\nreturns = \"int\"\n"), "profile p.toml: 'int' is not a type (void bool i8 u8 i16 u16 i32 u32 i64 u64 f32 f64 ptr)"},
        {"symbol called_in without call", with("", sym + "called_in = \"C::F\"\n"), "profile p.toml: [[symbol]] S called_in and call go together: the call-th function called_in calls"},
        {"symbol call 0", with("", sym + "called_in = \"C::F\"\ncall = 0\n"), "profile p.toml: [[symbol]] S call counts from 1 (at most 64), not 0"},
        {"symbol two ways", with("", sym + "uses_string = \"x\"\nmember_call_in = \"C::F\"\n"), "profile p.toml: [[symbol]] S is found one way: uses_string, member_call_in, import_thunk, called_in, or class with one of after, overrides and slot_called_by"},
        {"symbol class alone", with("", sym + "class = \"K\"\n"), "profile p.toml: [[symbol]] S is found one way: uses_string, member_call_in, import_thunk, called_in, or class with one of after, overrides and slot_called_by"},
        {"symbol after unqualified", with("", sym + "class = \"K\"\nafter = \"F\"\n"), "profile p.toml: [[symbol]] S after names a virtual function as Class::function, not F"},
        {"symbol overrides unqualified", with("", sym + "class = \"K\"\noverrides = \"F\"\n"), "profile p.toml: [[symbol]] S overrides names a virtual function as Class::function, not F"},
        {"symbol overrides itself", with("", sym + "class = \"K\"\noverrides = \"K::F\"\n"), "profile p.toml: [[symbol]] S overrides names a function of K itself, not of a base it overrides"},
        {"symbol module with called_in", with("", sym + "called_in = \"C::F\"\ncall = 1\nmodule = \"a.dll\"\n"), "profile p.toml: [[symbol]] S module is for uses_string, class and import_thunk; called_in reads the module C::F is in"},
        {"symbol module with member_call_in", with("", sym + "member_call_in = \"C::F\"\nmodule = \"a.dll\"\n"), "profile p.toml: [[symbol]] S module is for uses_string, class and import_thunk; member_call_in reads the module C::F is in"},
        {"member without in", with("", "[[member]]\nname = \"M\"\nbase = \"B\"\n"), "profile p.toml: [[member]] needs name and in"},
        {"member twice", with("", mem + "base = \"B\"\n" + mem + "base = \"B\"\n"), "profile p.toml: two [[member]] rows are named M"},
        {"member two ways", with("", mem + "base = \"B\"\nprinted = \"p\"\n"), "profile p.toml: [[member]] M is found one way: passed_to, printed, base, copy_of, bit, object or variable"},
        {"member module without base", with("", mem + "printed = \"p\"\nmodule = \"a.dll\"\n"), "profile p.toml: [[member]] M module is for base and variable; passed_to, printed, copy_of and object read the module function `in` is in, bit the module the global `in` is in"},
        {"no view", head + off, "profile p.toml: a profile needs [view]: the function that places the camera and where the camera is"},
        {"view without hook", head + "[view]\naxes = [\"z\", \"x\", \"y\"]\n" + off, "profile p.toml: [view] needs hook"},
        {"view bad patch", with("patch = \"jump\"\n", ""), "profile p.toml: [view] patch must be detour, callers or pointers, not jump"},
        {"view callers_calling without callers", with("callers_calling = [\"C::G\"]\n", ""), "profile p.toml: [view] callers_calling chooses call sites, so it needs patch = \"callers\""},
        {"view two axes", head + "[view]\nhook = \"C::Place\"\naxes = [\"z\", \"x\"]\n" + off, "profile p.toml: [view] axes names the game's axes along forward, right and up: three of x, y, z, signed"},
        {"view bad axis", head + "[view]\nhook = \"C::Place\"\naxes = [\"z\", \"x\", \"w\"]\n" + off, "profile p.toml: [view] axes takes x, y or z, signed, not w"},
        {"view units 0", with("units_per_metre = 0\n", ""), "profile p.toml: [view] units_per_metre must be above 0"},
        {"view forward and backward", with("backward = \"arg1\"\n", ""), "profile p.toml: [view] needs forward or backward, one of them"},
        {"view without position", head + "[view]\nhook = \"C::Place\"\naxes = [\"z\", \"x\", \"y\"]\n" + off, "profile p.toml: [view] needs position"},
        {"view set_fov alone", with("fov = \"arg4:f32\"\nfov_axis = \"vertical\"\nset_fov = \"C::S\"\n", ""),
         "profile p.toml: [view] get_fov and set_fov draw GameFov together: give both or neither"},
        {"view weapon_matrix alone", with("weapon_matrix = \"C::M\"\n", ""),
         "profile p.toml: [view] weapon_matrix and weapon_projection find what fits the weapon to its own FOV together: give both or neither"},
        {"view fov without axis", with("fov = \"arg4:f32\"\n", ""), "profile p.toml: [view] fov_axis must be vertical or horizontal, the way fov spans the screen"},
        {"view bad path", with("camera = \"arg0+\"\n", ""), "profile p.toml: path 'arg0+': a number is missing"},
        {"follow without hook", with("", "[[follow]]\ncomponent = \"arg0\"\ndirection = \"arg1\"\n"), "profile p.toml: [[follow]] needs hook, the function that sets the light's direction"},
        {"follow component not bare", with("", "[[follow]]\ncomponent = \"arg0+8\"\nhook = \"L::Aim\"\n"), "profile p.toml: [[follow]] component must be a hook argument alone (argN), not arg0+8"},
        {"follow also not bare", with("", follow + "position_of = \"L::At\"\nalso = [\"arg2~menu\"]\n"), "profile p.toml: [[follow]] also must be a hook argument alone (argN), not arg2~menu"},
        {"follow position_hook without position", with("", follow + "position_hook = \"L::Put\"\nposition_of = \"L::At\"\n"), "profile p.toml: [[follow]] position_hook needs position, the argument it is handed"},
        {"follow without position_of", with("", follow), "profile p.toml: [[follow]] needs one of position_of, a getter of the light's place, and position_at, a path to it, to tell a carried light"},
        {"follow also repeats", with("", follow + "position_of = \"L::At\"\nalso = [\"arg1\"]\n"), "profile p.toml: [[follow]] also names the light or its direction again"},
        {"follow reach 0", with("", follow + "position_of = \"L::At\"\nreach_m = 0\n"), "profile p.toml: [[follow]] reach_m and within_deg must be above 0"},
        {"follow screen with hook", with("", "[[follow]]\ncomponent = \"arg0\"\nscreen_x = \"arg0+8\"\nscreen_y = \"arg0+12\"\nscreen_x_per = 1\nscreen_y_per = 1\nhook = \"L::Aim\"\n"), "profile p.toml: [[follow]] screen_x is a beam the game draws on the screen, which has no hook"},
        {"follow screen without y", with("", "[[follow]]\ncomponent = \"arg0\"\nscreen_x = \"arg0+8\"\nscreen_x_per = 1\nscreen_y_per = 1\n"), "profile p.toml: [[follow]] screen_x needs screen_y"},
        {"follow screen per 0", with("", "[[follow]]\ncomponent = \"arg0\"\nscreen_x = \"arg0+8\"\nscreen_y = \"arg0+12\"\nscreen_x_per = 1\n"), "profile p.toml: [[follow]] screen_x needs screen_x_per and screen_y_per, how far each moves the beam per tangent of its angle off the view's centre, signed, not 0"},
        {"follow screen per nan", with("", "[[follow]]\ncomponent = \"arg0\"\nscreen_x = \"arg0+8\"\nscreen_y = \"arg0+12\"\nscreen_x_per = nan\nscreen_y_per = 1\n"), "profile p.toml: [[follow]] screen_x needs screen_x_per and screen_y_per, how far each moves the beam per tangent of its angle off the view's centre, signed, not 0"},
        {"follow screen_y alone", with("", follow + "screen_y = \"arg0+12\"\n"), "profile p.toml: [[follow]] screen_y needs screen_x"},
        {"no collision", head + view, "profile p.toml: a profile needs [collision]: the world query that keeps a lean out of walls, or enabled = false"},
        {"collision without call", head + view + "[collision]\nradius_cm = 10\n", "profile p.toml: [collision] needs call and args, the world query, or enabled = false"},
        {"reticle without hook", with(fov, reticle), "profile p.toml: [reticle] needs hook, the crosshair's draw, and one of point, the call that places each of its points, and lock with unlock, the vertex stream it writes them into; or element, the crosshair's UI class"},
        {"reticle hooks without element", with(fov, reticle + "hook = \"H::Draw\"\npoint = \"H::Point\"\nhooks = [\"H::U\"]\n"), "profile p.toml: [reticle] hooks is for an element; points are placed while hook draws"},
        {"reticle element key on points", with(fov, reticle + "hook = \"H::Draw\"\npoint = \"H::Point\"\nset_visible = \"H::S\"\n"), "profile p.toml: [reticle] set_visible is for an element, named by element"},
        {"reticle gui key without gui", with(fov, reticle + "hook = \"H::Draw\"\npoint = \"H::Point\"\nlayout = \"H::L\"\n"), "profile p.toml: [reticle] layout is for a GUI element, named by gui"},
        {"reticle point and lock", with(fov, reticle + "hook = \"H::Draw\"\npoint = \"H::Point\"\nlock = \"S::Lock\"\n"), "profile p.toml: [reticle] needs hook, the crosshair's draw, and one of point, the call that places each of its points, and lock with unlock, the vertex stream it writes them into; or element, the crosshair's UI class"},
        {"reticle lock without unlock", with(fov, reticle + "hook = \"H::Draw\"\nlock = \"S::Lock\"\n"), "profile p.toml: [reticle] lock and unlock go together: the vertex stream's two calls the hook makes"},
        {"reticle x with vertices",
         with(fov, reticle + "hook = \"H::Draw\"\nlock = \"S::Lock\"\nunlock = \"S::Unlock\"\nx = \"arg1\"\n"), "profile p.toml: [reticle] x and y are point's arguments; locked vertices hold their pixel first"},
        {"reticle points without x", with(fov, reticle + "hook = \"H::Draw\"\npoint = \"H::Point\"\n"), "profile p.toml: [reticle] needs x and y, the arguments of point that hold the pixel"},
        {"reticle x not bare", with(fov, reticle + "hook = \"H::Draw\"\npoint = \"H::Point\"\nx = \"arg1:f32\"\ny = \"arg2\"\n"), "profile p.toml: [reticle] x must be a hook argument alone (argN), not arg1:f32"},
        {"reticle element with hook", with(fov, reticle + element + "hook = \"H::Draw\"\n"), "profile p.toml: [reticle] element moves a UI element; hook, point, lock, unlock, x and y are for a crosshair the hook draws"},
        {"reticle element without hooks", with(fov, reticle + "element = \"Hud\"\n"), "profile p.toml: [reticle] element needs hooks, the virtual functions the UI calls on it each frame"},
        {"reticle element without a call", with(fov, reticle + "element = \"Hud\"\nhooks = [\"Hud::Update\"]\n"), "profile p.toml: [reticle] element needs get_position, one of the element's exported member functions"},
        {"reticle gui with element", with(fov, reticle + gui + "element = \"Hud\"\n"), "profile p.toml: [reticle] gui places a GUI element from the [view] hook; element, hooks, hook, point, lock, unlock, x and y are for the other ways"},
        {"reticle gui with element call", with(fov, reticle + gui + "set_visible = \"E::Show\"\n"), "profile p.toml: [reticle] set_visible is for an element, named by element"},
        {"reticle gui without parent", with(fov, reticle + "gui = \"arg0:ptr\"\n"), "profile p.toml: [reticle] gui needs parent, the element's exported member function"},
        {"reticle gui without layout", with(fov, reticle + "gui = \"arg0:ptr\"\nparent = \"E::Parent\"\n"), "profile p.toml: [reticle] gui needs layout, an exported member function"},
        {"reticle without width", with(fov, "[reticle]\nhook = \"H::Draw\"\npoint = \"H::Point\"\nx = \"arg1\"\ny = \"arg2\"\n"), "profile p.toml: [reticle] needs width"},
        {"reticle without fov", with("", reticle + "hook = \"H::Draw\"\npoint = \"H::Point\"\nx = \"arg1\"\ny = \"arg2\"\n"), "profile p.toml: [reticle] needs [view] fov to project the aim"},
        {"weapon patch without hook", with(fov, weapon + "patch = \"detour\"\n"), "profile p.toml: [weapon] patch says how its hook is reached, so it needs hook"},
        {"weapon without classes", with(fov, weapon), "profile p.toml: [weapon] needs classes, the RTTI classes of the camera whose weapon camera it turns"},
        {"weapon classes with hook", with(fov, weapon + "hook = \"W::Pose\"\nclasses = [\"K\"]\n"), "profile p.toml: [weapon] classes picks the [view] hook's camera; with hook the function that poses the weapon is hooked itself"},
        {"weapon without fov_scale",
         with(fov, "[weapon]\nclasses = [\"K\"]\nposition = \"arg1\"\nforward = \"arg1\"\nup = \"arg2\"\n"), "profile p.toml: [weapon] needs fov_scale"},
        {"weapon without fov", with("", weapon + "classes = [\"K\"]\n"), "profile p.toml: [weapon] needs [view] fov, which fov_scale is a share of"},
        {"weapon right without view right", with(fov, weapon + "classes = [\"K\"]\nright = \"arg2\"\n"), "profile p.toml: [weapon] right needs [view] right, and the other way round"},
        {"unknown key", with("zoom_base = 1\n", ""), "profile p.toml: [view] has no key 'zoom_base'"},
    };
    for (const Case& c : cases) {
        std::string got = "(parsed)";
        try {
            xp::Parse(c.text, "p.toml");
        } catch (const std::exception& e) {
            got = e.what();
        }
        if (got != c.message) std::printf("PROFILE %s\n  got: %s\n", c.name, got.c_str());
        CHECK(got == c.message);
    }
}

}  // namespace

// The crosshair element table: an element called again after its entry went
// to another gets back what had been moved on it.
void ElementSlots() {
    struct State {
        float applied = 0;
        int back = 0;
    };
    using Slots = uht::exported::reticle::ElementSlots<State, 2>;
    using O = Slots::Outcome;
    const auto moved = [](const State& s) { return s.applied != 0; };
    const auto back = [](State& s) { ++s.back; };
    Slots t;
    O o;
    bool dropped = false;
    const auto find = [&](std::uintptr_t ui, std::uint64_t now) { return t.Find(ui, now, 1000, moved, back, o, dropped); };
    Slots::Entry* a = find(0xA0, 0);
    CHECK(a && o == O::Added);
    a->state.applied = 5;
    CHECK(find(0xA0, 10) == a && o == O::Seen);
    Slots::Entry* b = find(0xB0, 20);
    CHECK(b && b != a && o == O::Added);
    // Both live: a third waits.
    CHECK(!find(0xC0, 30) && o == O::Full);
    // A not called for over a second: its entry goes to C, and what A had
    // moved is parked.
    find(0xB0, 1500);
    Slots::Entry* c = find(0xC0, 1600);
    CHECK(c == a && o == O::Added && c->state.applied == 0);
    CHECK(t.parked.size() == 1 && t.parked[0].first == 0xA0);
    // A called again takes B's entry once B is retired, with its state, and
    // `back` runs on it. B had nothing moved: nothing is parked for it.
    find(0xC0, 3000);
    Slots::Entry* again = find(0xA0, 3100);
    CHECK(again == b && o == O::AddedBack && again->state.applied == 5 && again->state.back == 1);
    CHECK(t.parked.empty());
    // A retired again with a new offset: parked once, holding the newest.
    again->state.applied = 7;
    find(0xC0, 4200);
    CHECK(find(0xD0, 4300) == b && t.parked.size() == 1 && t.parked[0].second.applied == 7);
    // A free entry whose own lock is held: nothing is taken this time.
    AcquireSRWLockExclusive(&a->lock);
    CHECK(!find(0xE0, 9000) && o == O::Busy);
    ReleaseSRWLockExclusive(&a->lock);
    // Only the newest kMaxParked are kept, and Find says when one goes.
    Slots many;
    bool anyDropped = false;
    for (std::uintptr_t i = 1; i <= Slots::kMaxParked + 3; ++i) {
        Slots::Entry* e = many.Find(i, i * 2000, 1000, moved, back, o, dropped);
        CHECK(e != nullptr);
        if (e) e->state.applied = 1;
        anyDropped = anyDropped || dropped;
    }
    CHECK(anyDropped && many.parked.size() == Slots::kMaxParked);
}

alignas(64) static std::uint8_t g_jumps[128];
static int g_jumpTargetRan = 0, g_jumpHandlerRan = 0;

static void JumpTarget() { ++g_jumpTargetRan; }

static std::uint64_t JumpHandler(int slot, std::uint64_t* args) {
    ++g_jumpHandlerRan;
    return hooks::CallOriginal(slot, args);
}

// Two tail jumps to one function: one whose rel32 sits in an aligned word,
// one whose rel32 runs across a cache line.
void RedirectedCalls() {
    DWORD was = 0;
    CHECK(VirtualProtect(g_jumps, sizeof(g_jumps), PAGE_EXECUTE_READWRITE, &was) != 0);
    const auto target = reinterpret_cast<std::uintptr_t>(&JumpTarget);
    std::vector<code::CallSite> sites;
    for (const std::size_t offset : {std::size_t{7}, std::size_t{61}}) {
        std::uint8_t* site = g_jumps + offset;
        const auto at = reinterpret_cast<std::uintptr_t>(site);
        const auto rel = static_cast<std::int32_t>(static_cast<std::int64_t>(target) - static_cast<std::int64_t>(at + 5));
        site[0] = 0xE9;
        std::memcpy(site + 1, &rel, 4);
        code::CallSite s;
        s.at = at;
        s.jump = true;
        sites.push_back(s);
    }
    FlushInstructionCache(GetCurrentProcess(), g_jumps, sizeof(g_jumps));
    hooks::Redirect(hooks::kSlots - 1, target, sites, hooks::ShapeOf({}, types::kVoid, "JumpTarget"), &JumpHandler, "JumpTarget");
    for (const code::CallSite& s : sites) reinterpret_cast<void (*)()>(s.at)();
    CHECK(g_jumpHandlerRan == 2 && g_jumpTargetRan == 2);
}

bool ThrowsWith(const std::function<void()>& f, const char* needle) {
    try {
        f();
    } catch (const std::exception& e) {
        return std::string(e.what()).find(needle) != std::string::npos;
    }
    return false;
}

// The member a camera calls virtual functions on, and the float a getter's
// switch returns for one number. The offsets are this test's own.
void MembersAndSwitches() {
    const auto word = [](Asm& a, std::uintptr_t w) {
        for (std::size_t k = 0; k < sizeof w; ++k) a({static_cast<std::uint8_t>(w >> (8 * k))});
    };
#if defined(_WIN64)
    {
        Asm a = Asm{}({0x53})                          // push rbx
                     ({0x48, 0x83, 0xEC, 0x20})        // sub rsp, 20h
                     ({0x48, 0x8B, 0xD9});             // mov rbx, rcx
        a({0x48, 0x8B, 0x4B, 0x38})                    // mov rcx, [rbx+38h]
         ({0x48, 0x8B, 0x01})                          // mov rax, [rcx]
         ({0xFF, 0x50, 0x40});                         // call [rax+40h]
        a({0x48, 0x8B, 0x4B, 0x48})                    // mov rcx, [rbx+48h]
         ({0x48, 0x8B, 0x01})                          // mov rax, [rcx]
         ({0x48, 0x8B, 0x40, 0x18})                    // mov rax, [rax+18h]
         ({0xFF, 0xD0});                               // call rax
        a({0x48, 0x8B, 0x53, 0x40})                    // mov rdx, [rbx+40h]
         ({0x48, 0x8B, 0x02})                          // mov rax, [rdx]
         ({0x48, 0x8B, 0xCB})                          // mov rcx, rbx
         ({0xFF, 0x50, 0x08});                         // call [rax+8]: on this, not the member
        a({0x48, 0x83, 0xC4, 0x20})                    // add rsp, 20h
         ({0x5B})                                      // pop rbx
         ({0xC3});                                     // ret
        const HandCode f(a);
        CHECK((code::VirtualCallMembers(f.mem, f.map, Bytes::kAt) == std::vector<std::int64_t>{0x38, 0x48}));
    }
    const auto switching = [&](std::uint8_t copy, std::uint8_t bound) {
        Asm a;
        a({0x48, 0x8B, copy})                          // mov rbx, rcx (or mov rdx, rcx)
         ({0x83, 0xFA, 0x02})                          // cmp edx, 2
         ({bound, 0x1D})                               // ja default
         .At({0xFF, 0x24, 0xD5}, static_cast<std::uint32_t>(Bytes::kAt + 41));  // jmp [rdx*8+table]
        a({0xF3, 0x0F, 0x10, 0x83, 0x48, 0x0A, 0, 0})  // 15: movss xmm0, [rbx+0A48h]
         ({0xC3});                                     // ret
        a({0xF3, 0x0F, 0x10, 0x83, 0x4C, 0x0A, 0, 0})  // 24: movss xmm0, [rbx+0A4Ch]
         ({0xC3});                                     // ret
        a({0x8B, 0x43, 0x10})                          // 33: mov eax, [rbx+10h]
         ({0xC3});                                     // ret
        a({0x0F, 0x57, 0xC0})                          // 37: xorps xmm0, xmm0
         ({0xC3});                                     // ret
        for (const std::size_t at : {15, 24, 33}) word(a, Bytes::kAt + at);
        return a;
    };
    constexpr std::uint8_t kPassed = 0xD9, kNotPassed = 0xD1, kJa = 0x77, kJae = 0x73;
#else
    {
        Asm a = Asm{}({0x56})                          // push esi
                     ({0x8B, 0xF1});                   // mov esi, ecx
        a({0x8B, 0x4E, 0x38})                          // mov ecx, [esi+38h]
         ({0x8B, 0x01})                                // mov eax, [ecx]
         ({0xFF, 0x50, 0x40});                         // call [eax+40h]
        a({0x8B, 0x4E, 0x48})                          // mov ecx, [esi+48h]
         ({0x8B, 0x01})                                // mov eax, [ecx]
         ({0x8B, 0x40, 0x18})                          // mov eax, [eax+18h]
         ({0xFF, 0xD0});                               // call eax
        a({0x8B, 0x56, 0x40})                          // mov edx, [esi+40h]
         ({0x8B, 0x02})                                // mov eax, [edx]
         ({0x8B, 0xCE})                                // mov ecx, esi
         ({0xFF, 0x50, 0x08});                         // call [eax+8]: on this, not the member
        a({0x5E})                                      // pop esi
         ({0xC3});                                     // ret
        const HandCode f(a);
        CHECK((code::VirtualCallMembers(f.mem, f.map, Bytes::kAt) == std::vector<std::int64_t>{0x38, 0x48}));
    }
    const auto switching = [&](std::uint8_t index, std::uint8_t bound) {
        Asm a;
        a({0x55})                                      // push ebp
         ({0x8B, 0xEC})                                // mov ebp, esp
         ({0x57})                                      // push edi
         ({0x8B, 0xF9})                                // mov edi, ecx
         ({0x8B, index, 0x08})                         // mov eax, [ebp+8] (or [ecx+8])
         ({0x83, 0xF8, 0x02})                          // cmp eax, 2
         ({bound, 0x25})                               // ja default
         .At({0xFF, 0x24, 0x85}, static_cast<std::uint32_t>(Bytes::kAt + 58));  // jmp [eax*4+table]
        a({0xD9, 0x87, 0x48, 0x0A, 0, 0})              // 21: fld dword [edi+0A48h]
         ({0x5F})                                      // pop edi
         ({0x5D})                                      // pop ebp
         ({0xC2, 0x04, 0x00});                         // ret 4
        a({0xD9, 0x87, 0x4C, 0x0A, 0, 0})              // 32: fld dword [edi+0A4Ch]
         ({0x5F})                                      // pop edi
         ({0x5D})                                      // pop ebp
         ({0xC2, 0x04, 0x00});                         // ret 4
        a({0x8B, 0x47, 0x10})                          // 43: mov eax, [edi+10h]
         ({0x5F})                                      // pop edi
         ({0x5D})                                      // pop ebp
         ({0xC2, 0x04, 0x00});                         // ret 4
        a({0xD9, 0xEE})                                // 51: fldz
         ({0x5F})                                      // pop edi
         ({0x5D})                                      // pop ebp
         ({0xC2, 0x04, 0x00});                         // ret 4
        for (const std::size_t at : {21, 32, 43}) word(a, Bytes::kAt + at);
        return a;
    };
    constexpr std::uint8_t kPassed = 0x45, kNotPassed = 0x41, kJa = 0x77, kJae = 0x73;
#endif
    const auto caseOf = [&](const Asm& a, std::uint64_t index) {
        const HandCode f(a);
        return code::SwitchCaseFloat(f.mem, Bytes::kAt, index, [&](std::uintptr_t w) -> std::optional<std::uintptr_t> {
            if (w < Bytes::kAt || w >= Bytes::kAt + a.b.size()) return std::nullopt;
            return w;
        });
    };
    const Asm good = switching(kPassed, kJa);
    CHECK(caseOf(good, 0) == 0xA48 && caseOf(good, 1) == 0xA4C);
    CHECK(ThrowsWith([&] { caseOf(good, 2); }, "not as a float"));
    CHECK(ThrowsWith([&] { caseOf(good, 3); }, "switches over 3 cases"));
    CHECK(ThrowsWith([&] { caseOf(switching(kNotPassed, kJa), 0); }, "not the number as it was passed"));
    CHECK(ThrowsWith([&] { caseOf(switching(kPassed, kJae), 0); }, "does not come right after cmp and ja"));
}

#if defined(_WIN64)
// A function that keeps a jump table among its code: a use before the table is
// found, and one past it, where decoding stopped, is refused.
void UsesBesideATable() {
    const std::uintptr_t text = Bytes::kAt + 0x1000;
    const auto uses = [&](bool after) {
        Asm a;
        if (!after) a.To({0x48, 0x8D, 0x05}, text);    // lea rax, [text]
        a({0xC3})                                      // ret
         ({0x06, 0x06, 0x06, 0x06});                   // the table: bytes that do not decode in x64
        if (after) a.To({0x48, 0x8D, 0x05}, text);     // lea rax, [text]
        a({0xC3});                                     // ret
        const HandCode f(a);
        cameraunlock::memory::ModuleMap map;
        map.base = Bytes::kAt;
        map.end = Bytes::kAt + a.b.size();
        map.code = {{map.base, map.end}};
        return code::Uses(f.mem, map, f.map, text);
    };
    const std::vector<code::CodeUse> before = uses(false);
    CHECK(before.size() == 1 && before[0].at == Bytes::kAt && before[0].function == Bytes::kAt);
    CHECK(ThrowsWith([&] { uses(true); }, "does not decode"));

    // A part that decodes to its end, whose last byte starts four that only
    // look like a use running on past it, is no part that failed to decode.
    Asm a;
    a({0xC3, 0x00, 0x00, 0x00, 0xC3});
    const Bytes mem(a.b);
    const OnePart onlyTheRet(1);
    cameraunlock::memory::ModuleMap map;
    map.base = Bytes::kAt;
    map.end = Bytes::kAt + a.b.size();
    map.code = {{map.base, map.end}};
    bool threw = false;
    try {
        CHECK(code::Uses(mem, map, onlyTheRet, Bytes::kAt + 4 + 0xC3).empty());
    } catch (const std::exception& e) {
        threw = true;
        std::printf("Uses threw: %s\n", e.what());
    }
    CHECK(!threw);
}
#endif

// A static initializer that takes its frame down between loading the object
// and the tail jump to the constructor still names the object; one that
// overwrites `this`, or moves another register than the stack, does not.
void StaticInitializers() {
    constexpr std::uintptr_t kObject = 0x30000, kCtor = 0x31000;
    const auto constructed = [&](std::initializer_list<std::uint8_t> teardown) {
        Asm a;
#if defined(_WIN64)
        a({0x53})                         // push rbx
         ({0x41, 0x54})                   // push r12
         ({0x48, 0x83, 0xEC, 0x20})       // sub rsp, 20h
         .To({0x48, 0x8D, 0x0D}, kObject);  // lea rcx, [object]
#else
        a({0x53})                         // push ebx
         .At({0xB9}, kObject);            // mov ecx, object
#endif
        a(teardown).To({0xE9}, kCtor);    // jmp ctor
        const HandCode f(a);
        cameraunlock::memory::ModuleMap map;
        map.base = Bytes::kAt;
        map.end = Bytes::kAt + a.b.size();
        map.code = {{map.base, map.end}};
        return code::ConstructedGlobals(f.mem, map, f.map, kCtor);
    };
    const std::vector<std::uintptr_t> object{kObject};
    CHECK(constructed({}) == object);
#if defined(_WIN64)
    CHECK(constructed({0x48, 0x83, 0xC4, 0x20, 0x41, 0x5C, 0x5B}) == object);  // add rsp, 20h; pop r12; pop rbx
    CHECK(constructed({0x48, 0x81, 0xC4, 0x00, 0x01, 0x00, 0x00}) == object);  // add rsp, 100h
    CHECK(constructed({0x59}).empty());                                         // pop rcx
    CHECK(constructed({0x41, 0x59}).empty());                                   // pop r9
    CHECK(constructed({0x49, 0x83, 0xC4, 0x20}).empty());                       // add r12, 20h
    CHECK(constructed({0x48, 0x83, 0xEC, 0x20}).empty());                       // sub rsp, 20h
#else
    CHECK(constructed({0x83, 0xC4, 0x08, 0x5B}) == object);  // add esp, 8; pop ebx
    CHECK(constructed({0x59}).empty());                      // pop ecx
    CHECK(constructed({0x5A}).empty());                      // pop edx
    CHECK(constructed({0x83, 0xEC, 0x08}).empty());          // sub esp, 8
#endif
}

// A group that throws counts as one failure and the next group still runs.
void Group(const char* name, void (*f)()) {
    try {
        f();
    } catch (const std::exception& e) {
        ++uht::test::g_checks;
        ++uht::test::g_failures;
        std::printf("FAIL %s threw: %s\n", name, e.what());
    }
}

// An image whose section headers carry no write flag: the pages of a data
// section that can be written are writable, the rest stays read-only, and a
// copied image's pages (a scan tool's, read-write throughout) are not asked.
void HeadersWithoutWriteFlag() {
    constexpr std::size_t kPage = 0x1000;
    auto* image = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 5 * kPage, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    CHECK(image != nullptr);
    if (!image) return;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(image);
    dos->e_magic = IMAGE_DOS_SIGNATURE;
    dos->e_lfanew = 0x80;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(image + dos->e_lfanew);
    nt->Signature = IMAGE_NT_SIGNATURE;
    nt->FileHeader.NumberOfSections = 3;
    nt->FileHeader.SizeOfOptionalHeader = sizeof(nt->OptionalHeader);
    nt->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR_MAGIC;
    nt->OptionalHeader.SizeOfImage = 5 * kPage;
#if defined(_WIN64)
    auto* fn = reinterpret_cast<RUNTIME_FUNCTION*>(image + 4 * kPage);
    fn->BeginAddress = static_cast<DWORD>(kPage);
    fn->EndAddress = static_cast<DWORD>(kPage + 0x10);
    auto& pdata = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    pdata.VirtualAddress = static_cast<DWORD>(4 * kPage);
    pdata.Size = sizeof(RUNTIME_FUNCTION);
#endif
    // Code at page 1, data at pages 2-3, the unwind table at page 4.
    IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    const DWORD at[3] = {1, 2, 4}, pages[3] = {1, 2, 1};
    const DWORD flags[3] = {IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ, IMAGE_SCN_MEM_READ, IMAGE_SCN_MEM_READ};
    for (int i = 0; i < 3; ++i) {
        s[i].VirtualAddress = static_cast<DWORD>(at[i] * kPage);
        s[i].Misc.VirtualSize = static_cast<DWORD>(pages[i] * kPage);
        s[i].Characteristics = flags[i];
    }
    DWORD old = 0;
    CHECK(VirtualProtect(image + kPage, kPage, PAGE_EXECUTE_READ, &old));
    CHECK(VirtualProtect(image + 3 * kPage, 2 * kPage, PAGE_READONLY, &old));
    {
        // Page 2 is written to; page 3 of the same section and the unwind
        // table's page 4 are not.
        const cameraunlock::memory::LoadedModule module(base);
        const cameraunlock::memory::ModuleMap& map = module.Map();
        CHECK(map.writable.size() == 1 && map.writable[0].begin == base + 2 * kPage && map.writable[0].end == base + 3 * kPage);
        CHECK(map.readonly.size() == 1 && map.readonly[0].begin == base + 3 * kPage && map.readonly[0].end == base + 5 * kPage);
    }
    // A copy's pages are not asked.
    CHECK(Throws([&] { const cameraunlock::memory::LoadedModule module(base, cameraunlock::memory::Pages::Copied); }));
    // No page writable either: still an error.
    CHECK(VirtualProtect(image + 2 * kPage, kPage, PAGE_READONLY, &old));
    CHECK(Throws([&] { const cameraunlock::memory::LoadedModule module(base); }));
    VirtualFree(image, 0, MEM_RELEASE);
}

#if !defined(_WIN64)
// x86 function extents from a hand-made image: an SEH-style label inside a
// function, known only from a pointer in data; an instruction ending in CC
// ([ebp-34h]) before a label that is no entry; an adjustor thunk that jumps
// on into a virtual function, which its vtable slot makes a function of its
// own; a function that runs on, after a call, into the next, which only a
// lone call from a strong function names (the bytes before it are a call's,
// no function's end); and one called once, from a strong function, that
// another jumps into.
void ModuleCodeWalk() {
    constexpr std::size_t kPage = 0x1000;
    auto* image = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 4 * kPage, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    CHECK(image != nullptr);
    if (!image) return;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(image);
    dos->e_magic = IMAGE_DOS_SIGNATURE;
    dos->e_lfanew = 0x80;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(image + dos->e_lfanew);
    nt->Signature = IMAGE_NT_SIGNATURE;
    nt->FileHeader.NumberOfSections = 3;
    nt->FileHeader.SizeOfOptionalHeader = sizeof(nt->OptionalHeader);
    nt->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR_MAGIC;
    nt->OptionalHeader.SizeOfImage = 4 * kPage;
    // Code at page 1, writable data at page 2, constant data at page 3.
    IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    const DWORD flags[3] = {IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ, IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE, IMAGE_SCN_MEM_READ};
    for (int i = 0; i < 3; ++i) {
        sec[i].VirtualAddress = static_cast<DWORD>((i + 1) * kPage);
        sec[i].Misc.VirtualSize = static_cast<DWORD>(kPage);
        sec[i].Characteristics = flags[i];
    }
    std::uint8_t* code = image + kPage;
    std::memset(code, 0xCC, kPage);
    const std::uint8_t f[] = {
        0x55,        // F: push ebp
        0xEB, 0x04,  // jmp after
        0x33, 0xC0,  // X: xor eax, eax
        0xEB, 0x00,  // jmp after
        0x5D,        // after: pop ebp
        0xC3,        // ret
    };
    std::memcpy(code, f, sizeof f);
    const std::uint8_t k[] = {
        0x8B, 0x45, 0xCC,  // K: mov eax, [ebp-34h]
        0x40,              // Y: inc eax
        0xC3,              // ret
    };
    std::memcpy(code + 0x20, k, sizeof k);
    const std::uint8_t t[] = {
        0x83, 0xE9, 0x08,              // T: sub ecx, 8
        0xE9, 0x08, 0x00, 0x00, 0x00,  // jmp V
    };
    std::memcpy(code + 0x40, t, sizeof t);
    const std::uint8_t v[] = {
        0x33, 0xC0,  // V: xor eax, eax
        0xC3,        // ret
    };
    std::memcpy(code + 0x50, v, sizeof v);
    const std::uint8_t h[] = {
        0xE8, 0x0B, 0x00, 0x00, 0x00,  // H: call N
        0x33, 0xC0,                    // G: xor eax, eax
        0xC3,                          // ret
    };
    std::memcpy(code + 0x60, h, sizeof h);
    code[0x70] = 0xC3;  // N: ret
    // B is a copy of V; A calls B.
    const std::uint8_t j[] = {
        0xE9, 0x0B, 0x00, 0x00, 0x00,  // J: jmp B
    };
    std::memcpy(code + 0x80, j, sizeof j);
    std::memcpy(code + 0x90, v, sizeof v);
    const std::uint8_t aCall[] = {
        0xE8, 0xEB, 0xFF, 0xFF, 0xFF,  // A: call B
        0xC3,                          // ret
    };
    std::memcpy(code + 0xA0, aCall, sizeof aCall);
    const std::uint8_t sCall[] = {
        0xE8, 0xB0, 0xFF, 0xFF, 0xFF,  // S: call G
        0xC3,                          // ret
    };
    std::memcpy(code + 0xB0, sCall, sizeof sCall);
    auto* pointers = reinterpret_cast<std::uint32_t*>(image + 3 * kPage);
    pointers[0] = static_cast<std::uint32_t>(base + kPage + 3);     // X
    pointers[1] = static_cast<std::uint32_t>(base + kPage + 0x20);  // K
    pointers[2] = static_cast<std::uint32_t>(base + kPage + 0x23);  // Y
    pointers[3] = static_cast<std::uint32_t>(base + kPage);         // F
    pointers[4] = static_cast<std::uint32_t>(base + kPage + 0x40);  // T
    // V's vtable: a complete object locator, then the slot, then a word that
    // is no code.
    auto* locator = reinterpret_cast<std::uint32_t*>(image + 3 * kPage + 0x100);
    locator[3] = static_cast<std::uint32_t>(base + 2 * kPage);          // its type descriptor
    locator[4] = static_cast<std::uint32_t>(base + 3 * kPage + 0x200);  // its hierarchy
    std::memcpy(image + 2 * kPage + 8, ".?AVV@@", 8);
    reinterpret_cast<std::uint32_t*>(image + 3 * kPage + 0x200)[2] = 1;  // one base
    pointers[0x10] = static_cast<std::uint32_t>(base + 3 * kPage + 0x100);
    pointers[0x11] = static_cast<std::uint32_t>(base + kPage + 0x50);  // V
    pointers[0x12] = 0;
    // Another vtable, of H, J, A and S.
    pointers[0x18] = static_cast<std::uint32_t>(base + 3 * kPage + 0x100);
    pointers[0x19] = static_cast<std::uint32_t>(base + kPage + 0x60);  // H
    pointers[0x1A] = static_cast<std::uint32_t>(base + kPage + 0x80);  // J
    pointers[0x1B] = static_cast<std::uint32_t>(base + kPage + 0xA0);  // A
    pointers[0x1C] = static_cast<std::uint32_t>(base + kPage + 0xB0);  // S
    DWORD old = 0;
    CHECK(VirtualProtect(code, kPage, PAGE_EXECUTE_READ, &old));
    CHECK(VirtualProtect(image + 3 * kPage, kPage, PAGE_READONLY, &old));
    {
        const code::ModuleCode module(base);
        const std::uintptr_t fn = base + kPage;
        // The code after the handler is F's, which reaches it too; the
        // handler's own code is reached from F only through the label.
        CHECK(module.RootOf(fn + 7) == fn);
        CHECK(module.RootOf(fn + 5) == 0);
        CHECK(module.RootOf(fn + 3) == 0);
        CHECK(module.RootOf(fn + 0x23) == fn + 0x20);
        CHECK(module.RootOf(fn + 0x10) == 0);
        CHECK(module.RootOf(fn + 0x52) == fn + 0x50);
        CHECK(module.RootOf(fn + 0x43) == fn + 0x40);
        // H's code ends where it runs into G, and N is a function of its own.
        CHECK(module.RootOf(fn + 0x65) == fn + 0x65);
        CHECK(module.RootOf(fn + 0x66) == fn + 0x65);
        CHECK(module.RootOf(fn + 0x70) == fn + 0x70);
        CHECK(module.PartAt(fn + 0x60).begin == fn + 0x60 && module.PartAt(fn + 0x60).end == fn + 0x65);
        // B, called once from A, is a function of its own though J jumps into it.
        CHECK(module.RootOf(fn + 0x92) == fn + 0x90);
        CHECK(module.RootOf(fn + 0x80) == fn + 0x80 && module.PartAt(fn + 0x80).end == fn + 0x85);
    }
    // With base relocations, only the words they cover are pointers. Z is
    // named only by a data word none covers, so it starts no function. P
    // pushes the address of a string twice, once with the four bytes a
    // relocation covers: only that push uses it. W and U follow an inc, so
    // only a vtable slot makes either a function: W's vtable is named by a
    // word no relocation covers, and U's slot is one.
    CHECK(VirtualProtect(code, kPage, PAGE_READWRITE, &old));
    CHECK(VirtualProtect(image + 3 * kPage, kPage, PAGE_READWRITE, &old));
    const std::uint8_t z[] = {
        0x33, 0xC0,  // Z: xor eax, eax
        0xC3,        // ret
    };
    std::memcpy(code + 0xC0, z, sizeof z);
    const auto text = static_cast<std::uint32_t>(base + 3 * kPage + 0x300);
    std::memcpy(image + 3 * kPage + 0x300, "uht text", 9);
    const std::uint8_t pushes[] = {
        0x68, 0, 0, 0, 0,  // P: push text
        0x68, 0, 0, 0, 0,  // push text
        0x58,              // pop eax
        0x58,              // pop eax
        0xC3,              // ret
    };
    std::memcpy(code + 0xD0, pushes, sizeof pushes);
    std::memcpy(code + 0xD1, &text, 4);
    std::memcpy(code + 0xD6, &text, 4);
    pointers[0x20] = static_cast<std::uint32_t>(base + kPage + 0xC0);  // Z
    pointers[0x21] = static_cast<std::uint32_t>(base + kPage + 0xD0);  // P
    for (const std::size_t at : {0xE0, 0xF0}) {
        code[at] = 0x40;  // inc eax
        std::memcpy(code + at + 1, z, sizeof z);
    }
    pointers[0x24] = static_cast<std::uint32_t>(base + 3 * kPage + 0x100);
    pointers[0x25] = static_cast<std::uint32_t>(base + kPage + 0xE1);  // W
    pointers[0x28] = static_cast<std::uint32_t>(base + 3 * kPage + 0x100);
    pointers[0x29] = static_cast<std::uint32_t>(base + kPage + 0xF1);  // U
    std::vector<std::uint8_t> relocs;
    const auto block = [&](std::uint32_t page, std::initializer_list<std::uint16_t> offsets) {
        const auto size = static_cast<std::uint32_t>(8 + 2 * offsets.size());
        for (const std::uint32_t v : {page, size})
            for (int b = 0; b < 4; ++b) relocs.push_back(static_cast<std::uint8_t>(v >> (8 * b)));
        for (const std::uint16_t o : offsets) {
            const auto e = static_cast<std::uint16_t>(IMAGE_REL_BASED_HIGHLOW << 12 | o);
            relocs.push_back(static_cast<std::uint8_t>(e));
            relocs.push_back(static_cast<std::uint8_t>(e >> 8));
        }
    };
    block(static_cast<std::uint32_t>(kPage), {0xD1});
    block(static_cast<std::uint32_t>(3 * kPage), {0x0, 0x4, 0x8, 0xC, 0x10, 0x40, 0x44, 0x60, 0x64, 0x68, 0x6C, 0x70, 0x84, 0x94, 0xA0});
    std::memcpy(image + 3 * kPage + 0x800, relocs.data(), relocs.size());
    nt->OptionalHeader.NumberOfRvaAndSizes = IMAGE_NUMBEROF_DIRECTORY_ENTRIES;
    auto& relocDir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    relocDir.VirtualAddress = static_cast<DWORD>(3 * kPage + 0x800);
    relocDir.Size = static_cast<DWORD>(relocs.size());
    CHECK(VirtualProtect(code, kPage, PAGE_EXECUTE_READ, &old));
    CHECK(VirtualProtect(image + 3 * kPage, kPage, PAGE_READONLY, &old));
    {
        const cameraunlock::memory::ProcessMemory mem;
        const code::ModuleCode module(base);
        const std::uintptr_t fn = base + kPage;
        CHECK(module.RootOf(fn + 0xC2) == 0);
        CHECK(module.RootOf(fn + 0xDA) == fn + 0xD0);
        CHECK(module.RootOf(fn + 0xE3) == 0 && module.RootOf(fn + 0xF3) == 0);
        CHECK(module.RootOf(fn + 0x52) == fn + 0x50 && module.RootOf(fn + 0x43) == fn + 0x40);
        const std::vector<code::CodeUse> uses = code::Uses(mem, module.Map(), module, text);
        CHECK(uses.size() == 1 && uses[0].at == fn + 0xD0 && uses[0].function == fn + 0xD0);
        const code::PointerWords words(mem, module.Map());
        CHECK(words.At(fn + 0xD1) && !words.At(fn + 0xD6) && words.At(base + 3 * kPage + 0x84) && !words.At(base + 3 * kPage + 0x80));
    }
    VirtualFree(image, 0, MEM_RELEASE);
}
#endif

// Both S.T.A.L.K.E.R. games run xrEngine.exe; the fsgame file beside it picks one.
void StalkerPick() {
    const std::filesystem::path install =
        std::filesystem::temp_directory_path() / ("uht_exported_pick_" + std::to_string(GetCurrentProcessId()));
    // Emptied first: a run that died here leaves its fsgame files for the next process given its id.
    std::filesystem::remove_all(install);
    std::filesystem::create_directories(install);
    const auto facts = [&] { return uht::profile::ExeFacts{install.wstring(), ""}; };
    const std::wstring profiles = std::filesystem::path(UHT_PROFILES_DIR).wstring();
    CHECK(Throws([&] { xp::Load(profiles, L"xrEngine.exe", facts); }));
    std::ofstream(install / "fsgame_cop.ltx") << "x";
    CHECK(xp::Load(profiles, L"XRENGINE.exe", facts).name.find("Call of Prypiat") != std::string::npos);
    std::ofstream(install / "fsgame_soc.ltx") << "x";
    CHECK(Throws([&] { xp::Load(profiles, L"xrEngine.exe", facts); }));
    std::filesystem::remove_all(install);
}

#if defined(_WIN64)
// Through the import table, as Dying Light's game DLL calls its engine: two Windows functions stand in
// for the getter and the setter, their handle for the camera.
__declspec(noinline) void SameHandle(HANDLE h) {
    ResetEvent(h);
    SetEvent(h);
}
__declspec(noinline) void OtherHandle(HANDLE from, HANDLE to) {
    ResetEvent(from);
    SetEvent(to);
}

void EasingReadsThroughImports() {
    const HANDLE a = CreateEventW(nullptr, TRUE, FALSE, nullptr), b = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    SameHandle(a);
    OtherHandle(a, b);
    CloseHandle(a);
    CloseHandle(b);
    Game game;
    game.Add("exported_tests.exe", reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const cameraunlock::memory::ProcessMemory mem;
    const auto same = reinterpret_cast<std::uintptr_t>(&SameHandle);
    const code::ModuleCode& code = game.CodeOf(same);
    const auto kernel = GetModuleHandleW(L"kernel32.dll");
    const std::vector<std::uintptr_t> at = code::EasingReads(mem, code.Map(), code, reinterpret_cast<std::uintptr_t>(GetProcAddress(kernel, "ResetEvent")),
                                                             reinterpret_cast<std::uintptr_t>(GetProcAddress(kernel, "SetEvent")));
    CHECK(at.size() == 1 && code.RootOf(at.front()) == same);
}
#endif

#if defined(_WIN64)
// GameFov on the camera MenuFovIsNoZoomReference hooked: the picture is drawn at it, the sights keep
// their ratio, and only what eases the camera reads back what the game set itself.
void GameFovIsDrawnAndHidden(TestView& view, const float* back, const float* up, const float* eye) {
    const auto close = [](double a, double b) { return std::fabs(a - b) < 0.05; };
    const auto drawn = [&] { return static_cast<double>(view.rad_ * kTestDeg); };
    const auto tangent = [](double deg) { return std::tan(deg / 2 / kTestDeg); };
    uht::view::SetGameFov(70);
    view.SetFov(45);
    view.Draw(back, up, eye);
    CHECK(close(drawn(), 70));
    CHECK(close(ProjectedFov(view), 70));
    // A camera the game leaves alone is not widened again each frame.
    for (int i = 0; i < 5; ++i) view.Draw(back, up, eye);
    CHECK(close(drawn(), 70));
    // Chrome sets the FOV after it has placed the camera, so with no view hook in between.
    view.SetFov(45);
    CHECK(close(drawn(), 70));
    TestView copy;
    CopyFov(copy, view);
    CHECK(close(copy.rad_ * kTestDeg, 70));
    // Drawn through, the copy is not widened again.
    copy.Draw(back, up, eye);
    CopyFov(copy, view);
    copy.Draw(back, up, eye);
    CHECK(close(copy.rad_ * kTestDeg, 70));
    view.Draw(back, up, eye);
    // One it eases moves by the game's own step, and stays put on a step of nothing.
    for (int i = 0; i < 5; ++i) EaseFov(view, 0);
    CHECK(close(drawn(), 70));
    EaseFov(view, -15);
    view.Draw(back, up, eye);
    CHECK(close(tangent(drawn()) / tangent(70), tangent(30) / tangent(45)));
    // Off again, the camera goes back to the game's own.
    uht::view::SetGameFov(0);
    view.Draw(back, up, eye);
    CHECK(close(drawn(), 30));
    CHECK(close(ProjectedFov(view), 30));
}
#endif

// The view hook run whole, on real time and a tracker on the loopback: a main menu drawn wider
// than the game (Dying Light's) is not what [ads] view.zoomed measures the game against. Counted, it read
// as sights up from the first frame of play and took the lean away. Installs the one view hook this
// process can have, so it runs once and last.
void MenuFovIsNoZoomReference() {
    WSADATA wsa;
    CHECK(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    const SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    {
        // A port nothing holds.
        const SOCKET probe = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        CHECK(bind(probe, reinterpret_cast<const sockaddr*>(&to), sizeof(to)) == 0);
        int size = sizeof(to);
        CHECK(getsockname(probe, reinterpret_cast<sockaddr*>(&to), &size) == 0);
        closesocket(probe);
    }

    Game game;
    game.Add("exported_tests.exe", reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    const cameraunlock::memory::ProcessMemory mem;
    const xp::Profile profile = xp::Parse(R"T(schema = 1
[game]
name = "T"
exe = "exported_tests.exe"
[view]
hook = "TestView::Draw"
axes = ["z", "-x", "y"]
backward = "arg1"
up = "arg2"
position = "arg3"
fov = "arg0.TestView::Fov()"
fov_axis = "vertical"
get_fov = "TestView::Fov"
set_fov = "TestView::SetFov"
weapon_matrix = "TestView::World"
weapon_projection = "TestView::Projection"
weapon_scale = 0.4
[[gate]]
kind = "while_true"
path = "g_testInMenu"
reason = "the main menu"
[[gate]]
kind = "while_true"
path = "g_testCoop"
reason = "multiplayer"
pvp = true
[ads]
aiming = ["view.zoomed"]
[collision]
enabled = false
)T", "menu fov");
    const Bound bound = Bind(profile, game, mem);
    const auto noted = [](const Bound& b, const char* start) {
        return std::any_of(b.notes.begin(), b.notes.end(), [&](const std::string& n) { return n.rfind(start, 0) == 0; });
    };
#if defined(_WIN64)
    CHECK(bound.view.fovEases.size() == 1);
    CHECK(bound.view.weaponReads.size() == 1);
#else
    CHECK(!bound.view.setFov && !bound.view.getFov && noted(bound, "GameFov off: "));
    CHECK(!bound.view.weaponMatrix && noted(bound, "weapon matrix off: "));
#endif
    {
        // An update that drops the setter costs GameFov, not the head pose.
        xp::Profile gone = profile;
        gone.view.setFov = "TestView::Gone";
        gone.view.weaponProjection = "TestView::Gone";
        const Bound without = Bind(gone, game, mem);
        CHECK(!without.view.setFov && !without.view.getFov && !without.view.weaponMatrix);
        CHECK(noted(without, "GameFov off: "));
    }
    uht::Config config;
    config.udp_port = ntohs(to.sin_port);
    uht::view::Trackers trackers(config);
    exported::view::Install(bound, profile, trackers, config);

    TestView view;
    const float back[3] = {0, 0, -1}, up[3] = {0, 1, 0}, eye[3] = {0, 0, 0};
    double leaning[6] = {20.0, 0.0, 0.0, 0.0, 0.0, 0.0};  // x cm, yaw fourth
    // Draws at `fov` for `ms` and gives how far the last frame's eye was moved, in cm.
    const auto play = [&](float fov, bool menu, ULONGLONG ms) {
        g_testInMenu = menu;
        view.SetFov(fov);
        for (const ULONGLONG until = GetTickCount64() + ms; GetTickCount64() < until; Sleep(5)) {
            leaning[3] += leaning[3] > 25 ? -0.01 : 0.01;  // a pose that repeats exactly is taken for a lost tracker
            sendto(s, reinterpret_cast<const char*>(leaning), sizeof(leaning), 0, reinterpret_cast<const sockaddr*>(&to), sizeof(to));
            view.Draw(back, up, eye);
        }
        return 100.0 * std::hypot(view.eye_[0], view.eye_[1], view.eye_[2]);
    };
    // The easing runs in real time and gets few frames on a busy machine, so what it comes to is waited for.
    const auto comesTo = [&](float fov, bool menu, auto&& there) {
        for (const ULONGLONG until = GetTickCount64() + 20000; GetTickCount64() < until;)
            if (there(play(fov, menu, 50))) return true;
        return false;
    };
    CHECK(play(60, true, 2000) == 0);
#if defined(_WIN64)
    // Co-op holds the pose, not GameFov, and what is drawn there is play.
    g_testCoop = 1;
    uht::view::SetGameFov(70);
    CHECK(play(45, false, 50) == 0);
    CHECK(std::fabs(ProjectedFov(view) - 70) < 0.05);
    uht::view::SetGameFov(0);
    g_testCoop = 0;
#endif
    // A sprint's FOV, wider than play, drawn first.
    play(50, false, 300);
    CHECK(comesTo(45, false, [](double cm) { return cm > 15; }));
    // The sights, narrower than play, still take it.
    CHECK(comesTo(30, false, [](double cm) { return cm < 1; }));
    CHECK(comesTo(45, false, [](double cm) { return cm > 15; }));
#if defined(_WIN64)
    GameFovIsDrawnAndHidden(view, back, up, eye);
    // With the head turned and leaned the gun is fitted about the aim, and only the gun.
    leaning[3] = 25;
    CHECK(comesTo(45, false, [&](double cm) { return cm > 5 && std::fabs(std::fabs(WorldCamera(view)[2]) - std::sin(25 / kTestDeg)) < 0.005; }));
    const std::array<float, 12> gun = GunCamera(view), world = WorldCamera(view);
    // What Dying Light does with it (gamedll+0xc24432): the gun, 0.5 m ahead of the clean eye at the
    // origin, hangs on the drawn eye, is widened by the projections' ratio about the axes it was given,
    // and is drawn at 0.4 of its size. Seen from the drawn eye it lies where a gun widened about the
    // clean axes and left in place would.
    for (const double f : {1.0, 1.5, 2.0}) {
        const double at[3] = {0.1, -0.15, 0.5}, eye3[3] = {world[3], world[7], world[11]};
        const auto widen = [&](const double* from, double* out) {
            for (int i = 0; i < 3; ++i) out[i] = 0;
            for (int axis = 0; axis < 3; ++axis) {
                double along = 0;
                for (int i = 0; i < 3; ++i) along += from[i] * gun[4 * i + axis];
                for (int i = 0; i < 3; ++i) out[i] += along * (axis == 2 ? 1 : f) * gun[4 * i + axis];
            }
        };
        double root[3], hung[3], movedRoot[3], movedGun[3], seen[3], wanted[3];
        for (int i = 0; i < 3; ++i) root[i] = eye3[i] - gun[4 * i + 3], hung[i] = at[i] - eye3[i];
        widen(root, movedRoot);
        widen(hung, movedGun);
        for (int i = 0; i < 3; ++i) {
            seen[i] = gun[4 * i + 3] + movedRoot[i] + 0.4 * movedGun[i] - eye3[i];
            wanted[i] = at[i] * (i == 2 ? 1 : f) - eye3[i];
        }
        for (int i = 0; i < 3; ++i) CHECK(std::fabs(seen[i] / seen[2] - wanted[i] / wanted[2]) < 0.002);
    }
    CHECK(std::fabs(std::fabs(world[2]) - std::sin(25 / kTestDeg)) < 0.02);
    CHECK(comesTo(45, true, [](double cm) { return cm == 0; }));
    CHECK(GunCamera(view) == WorldCamera(view));
#endif
    closesocket(s);
}

#if defined(_WIN64)
// Chrome Engine 6's screenshot loop, as far as it says how to draw one moment twice, with one thing changed at a time.
void RepeatedFrames() {
    enum Change { kNone, kCountersFirst, kNoViews, kShiftsDiffer, kOneCounter, kOtherLevel, kTwoFrames, kNoShift, kShiftApart, kOtherCopy, kCopiesSwapped, kNoList };
    constexpr std::uintptr_t kFrame = 0x30000, kStateOf = 0x31000, kNext = 0x32000, kCameraOf = 0x33000, kRebuild = 0x34000, kValuesOf = 0x35000,
                             kOther = 0x36000;
    const auto read = [&](Change c) {
        Asm a;
        if (c == kCountersFirst) a({0xFF, 0x8B, 0x48, 0x02, 0x00, 0x00, 0xFF, 0x8B, 0x4C, 0x02, 0x00, 0x00});
        if (c == kShiftsDiffer) {
            a({0x48, 0x8D, 0x8B, 0xA0, 0x03, 0x09, 0x00});
            a.To({0xE8}, kStateOf);
            a({0x80, 0x78, 0x24, 0x00});
            a.To({0xE8}, kNext);
            a.To({0xE8}, kCameraOf);
            for (std::uint8_t at = 0x84; at <= 0x8C; at += 4) a({0xF3, 0x0F, 0x11, 0xB0, at, 0x01, 0x00, 0x00});
            a.To({0xE8}, kRebuild);
        }
        a({0x83, 0x3B, std::uint8_t(c == kNoViews ? 1 : 2)})        // cmp dword [rbx], 2
         ({0x74, 0x09})                                             // je over the next two
         ({0x48, 0x8B, 0x9E, 0x38, 0x08, 0x00, 0x00})               // mov rbx, [rsi + 838h]: the game's own views
         ({0xEB, 0x07})                                             // jmp
         ({0x48, 0x8B, 0x9E, 0x30, 0x08, 0x00, 0x00})               // mov rbx, [rsi + 830h]
         ({0x48, 0x8D, 0x8B, 0xA0, 0x03, 0x09, 0x00});              // lea rcx, [rbx + 903A0h]
        a.To({0xE8}, kStateOf);
        a({0x80, 0x78, 0x24, 0x00});                                // cmp byte [rax + 24h], 0
        a.To({0xE8}, kNext);
        a({0x48, 0x8B, 0xCB});                                      // mov rcx, rbx
        a.To({0xE8}, kCameraOf);
        if (c != kNoShift) a({0xF3, 0x0F, 0x11, 0xB0, 0x74, 0x01, 0x00, 0x00});                        // movss [rax + 174h], xmm6
        a({0x48, 0x8B, 0xC8})                                                                          // mov rcx, rax
         ({0xF3, 0x0F, 0x11, 0xB8, std::uint8_t(c == kShiftApart ? 0x98 : 0x78), 0x01, 0x00, 0x00})    // movss [rax + 178h], xmm7
         ({0xC7, 0x80, 0x7C, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00});                               // mov dword [rax + 17Ch], 0
        a.To({0xE8}, kRebuild);
        a.To({0xE8}, kFrame);
        if (c == kTwoFrames) a.To({0xE8}, kFrame);
        if (c != kNoList) a({0x49, 0x8B, 0x87, 0xE0, 0x00, 0x00, 0x00});     // mov rax, [r15 + E0h]
        a({0x48, 0x8B, 0x1C, 0xF0});                                        // mov rbx, [rax + rsi * 8]
        if (c != kCountersFirst) a({0xFF, 0x8B, 0x48, 0x02, 0x00, 0x00});    // dec dword [rbx + 248h]
        if (c == kOtherLevel) a({0xFF, 0x8F, 0x4C, 0x02, 0x00, 0x00});       // dec dword [rdi + 24Ch]
        else if (c != kOneCounter && c != kCountersFirst) a({0xFF, 0x8B, 0x4C, 0x02, 0x00, 0x00});  // dec dword [rbx + 24Ch]
        const std::uint8_t first = c == kCopiesSwapped ? 2 : 1;
        a({0xBA, first, 0x00, 0x00, 0x00})                                   // mov edx, 1
         ({0x48, 0x8B, 0x8B, 0xF0, 0x00, 0x00, 0x00});                       // mov rcx, [rbx + F0h]
        a.To({0xE8}, kValuesOf);
        a({0x48, 0x8B, 0x8B, 0xF0, 0x00, 0x00, 0x00})
         ({0xBA, std::uint8_t(3 - first), 0x00, 0x00, 0x00});
        a.To({0xE8}, c == kOtherCopy ? kOther : kValuesOf);
        a({0x8B, 0x48, 0x0C})                                                // mov ecx, [rax + Ch]: not the engine's
         ({0x41, 0x8B, 0x87, 0xE8, 0x00, 0x00, 0x00})                        // mov eax, [r15 + E8h]
         ({0xC3});
        const HandCode f(a);
        return ReadRepeatedFrame(f.mem, f.map, Bytes::kAt, kFrame);
    };
    const RepeatedFrame r = read(kNone);
    CHECK(r.levels == 0xE0 && r.levelCount == 0xE8);
    CHECK(r.worldDrawn == 0x248 && r.uiDrawn == 0x24C && r.shaderValues == 0xF0 && r.views == 0x830);
    CHECK(r.viewState == 0x903A0 && r.active == 0x24 && r.stateOf == kStateOf && r.nextActive == kNext);
    CHECK(r.cameraOf == kCameraOf && r.rebuildCamera == kRebuild && r.valuesOf == kValuesOf && r.screenShift == 0x174);
    CHECK(ThrowsWith([&] { read(kOneCounter); }, "two counters"));
    CHECK(ThrowsWith([&] { read(kCountersFirst); }, "two counters"));
    CHECK(ThrowsWith([&] { read(kNoViews); }, "keeps its views is not found"));
    CHECK(ThrowsWith([&] { read(kShiftsDiffer); }, "does not agree on how the camera is shifted"));
    CHECK(ThrowsWith([&] { read(kOtherLevel); }, "two counters"));
    CHECK(ThrowsWith([&] { read(kTwoFrames); }, "from 2 places"));
    CHECK(ThrowsWith([&] { read(kNoShift); }, "how the camera is shifted is not found"));
    CHECK(ThrowsWith([&] { read(kShiftApart); }, "how the camera is shifted is not found"));
    CHECK(ThrowsWith([&] { read(kOtherCopy); }, "two copies"));
    CHECK(ThrowsWith([&] { read(kCopiesSwapped); }, "over the render thread's"));
    CHECK(ThrowsWith([&] { read(kNoList); }, "list of levels"));

    const auto matrix = [](std::initializer_list<std::uint8_t> add, std::uint8_t holder) {
        Asm a;
        a({0x48, 0x8B, 0x41, holder, 0x48, 0x85, 0xC0, 0x74, 0x04})(add)({0xC3});
        const HandCode f(a);
        return MatrixOffset(f.mem, Bytes::kAt);
    };
    CHECK(matrix({0x48, 0x83, 0xC0, 0x40}, 8) == 0x40);
    CHECK(matrix({0x48, 0x05, 0xB0, 0x00, 0x00, 0x00}, 8) == 0xB0);
    CHECK(ThrowsWith([&] { matrix({0x90}, 8); }, "does not give a matrix"));
    CHECK(ThrowsWith([&] { matrix({0x48, 0x83, 0xC0, 0x40}, 0x10); }, "does not give a matrix"));
}

struct FakeValues {
    void* data;
    std::uint32_t size, room;
};
FakeValues* __fastcall ValuesOfFake(FakeValues* two, int copy) { return two + copy - 1; }

// Levels go back to where a pass found them, all or none, and a camera moved aside keeps its two matrices each other's inverse.
void HeadsetCamera() {
    vr::View v{};
    v.eyes[0].fov = {-1, .6f, .7f, -.75f};
    v.eyes[1].fov = {-.6f, 1, .75f, -.8f};
    CHECK(std::abs(VerticalDegrees(v, 2) * frame::kHalfDegToRad - .8) < 1e-6);
    CHECK(std::abs(VerticalDegrees(v, 1) * frame::kHalfDegToRad - 1) < 1e-6);
    v.head = {{.12f, .04f, 0}, {0, .258819f, 0, .9659258f}};
    v.raise = .04f;
    std::optional<frame::cu::FQuat4d> body;
    Vec3 at;
    Rot angles;
    PlaceHead(v, body, {1, 2, 3}, {0, 90, 0}, {}, at, angles);
    CHECK(std::abs(angles.yaw - 60) < 1e-4);
    CHECK(std::abs(at.x + 11) < 1e-5 && std::abs(at.y - 2) < 1e-5 && std::abs(at.z - 7) < 1e-5);
    const auto wall = [](void*, const cameraunlock::math::Vec3&, const cameraunlock::math::Vec3& dir, float) {
        return cameraunlock::camera::LeanObstruction{true, dir.x < -.9f, 8.6f};
    };
    PlaceHead(v, body, {1, 2, 3}, {0, 90, 0}, {wall, nullptr}, at, angles);
    CHECK(std::abs(at.x + 4) < 1e-5 && std::abs(at.z - 7) < 1e-5);

    const float head[12]{0, 0, 1, 4, 0, 1, 0, 5, -1, 0, 0, 6};
    for (float side : {-1.f, 1.f}) {
        float world[12], inverse[12];
        PlaceEye(head, {{side * .032f, 0, 0}, {0, side * .1f, 0, std::sqrt(.99f)}}, world, inverse);
        CHECK(std::abs(world[11] - (6 - side * .032f)) < 1e-6f);
        CHECK(std::abs(world[0] + side * .2f * std::sqrt(.99f)) < 1e-6f);
        for (int i = 0; i < 3; ++i) for (int j = 0; j < 4; ++j) {
            float product = j == 3 ? inverse[i * 4 + 3] : 0;
            for (int k = 0; k < 3; ++k) product += inverse[i * 4 + k] * world[k * 4 + j];
            CHECK(std::abs(product - (i == j ? 1.f : 0.f)) < 1e-5f);
        }
    }
}

void SecondPass() {
    int motion, a, b, mask, history, other;
    const ColourPass spatial{&motion, &a, &mask, &b};
    const ColourPass temporal{&motion, &b, &history, &a};
    CHECK(temporal.BlendsHistoryAfter(spatial));
    CHECK(!temporal.BlendsHistoryAfter({}));
    CHECK(!temporal.BlendsHistoryAfter({&other, &a, &mask, &b}));
    CHECK(!temporal.BlendsHistoryAfter({&motion, &a, &mask, &other}));
    CHECK(!temporal.BlendsHistoryAfter({&motion, &other, &mask, &b}));
    CHECK(!temporal.BlendsHistoryAfter({&motion, &a, &history, &b}));

    struct Level {
        FakeValues* values;
        std::int32_t world, ui;
    };
    float game[2][2] = {{1, 2}, {3, 4}}, render[2][2] = {{9, 9}, {9, 9}};
    FakeValues values[3][2] = {{{game[0], 8, 8}, {render[0], 8, 8}}, {{game[1], 8, 8}, {render[1], 8, 8}}, {}};
    Level level[3] = {{values[0], 70, 70}, {values[1], 70, 69}, {values[2], 70, 70}};
    struct {
        Level* list[3];
        Level** levels;
        std::uint32_t count;
    } engine{{&level[0], &level[1], &level[2]}, nullptr, 3};
    engine.levels = engine.list;
    RepeatedFrame r;
    r.levels = offsetof(decltype(engine), levels);
    r.levelCount = offsetof(decltype(engine), count);
    r.shaderValues = offsetof(Level, values);
    r.worldDrawn = offsetof(Level, world);
    r.uiDrawn = offsetof(Level, ui);
    r.valuesOf = reinterpret_cast<std::uintptr_t>(&ValuesOfFake);
    TurnBack(r, reinterpret_cast<std::uint8_t*>(&engine));
    CHECK(level[0].world == 69 && level[0].ui == 69 && level[1].world == 69 && level[1].ui == 68 && level[2].world == 69);
    CHECK(render[0][0] == 1 && render[0][1] == 2 && render[1][0] == 3 && render[1][1] == 4);
    render[0][0] = 9;
    values[1][1].size = 4;
    CHECK(ThrowsWith([&] { TurnBack(r, reinterpret_cast<std::uint8_t*>(&engine)); }, "level 1 are not alike: 8 bytes and 4"));
    values[1][1] = {};
    CHECK(ThrowsWith([&] { TurnBack(r, reinterpret_cast<std::uint8_t*>(&engine)); }, "level 1 are not alike: 8 bytes and 0"));
    CHECK(level[0].world == 69 && render[0][0] == 9);

    struct {
        float view[12], world[12];
    } camera{};
    const float c = std::cos(0.7f), s = std::sin(0.7f), at[3] = {5, 6, 7};
    const float turn[9] = {c, 0, s, 0, 1, 0, -s, 0, c};
    for (int i = 0; i < 3; ++i) {
        for (int k = 0; k < 3; ++k) camera.world[4 * i + k] = turn[3 * i + k], camera.view[4 * i + k] = turn[3 * k + i], camera.view[4 * i + 3] -= turn[3 * k + i] * at[k];
        camera.world[4 * i + 3] = at[i];
    }
    CameraMatrices m;
    m.view = offsetof(decltype(camera), view);
    m.world = offsetof(decltype(camera), world);
    MoveAside(m, reinterpret_cast<std::uint8_t*>(&camera), 0.064f);
    CHECK(std::fabs(camera.world[3] - (5 + 0.064f * c)) < 1e-5f && camera.world[7] == 6 && std::fabs(camera.world[11] - (7 - 0.064f * s)) < 1e-5f);
    for (int i = 0; i < 3; ++i) {
        float eye = camera.view[4 * i + 3];
        for (int k = 0; k < 3; ++k) eye += camera.view[4 * i + k] * camera.world[4 * k + 3];
        CHECK(std::fabs(eye) < 1e-5f);
    }
}

// The build of Dying Light the addresses were read from (Steam, 1.55.0), when DYING_LIGHT_ENGINE names its engine DLL.
void DyingLightFrame() {
    const char* path = std::getenv("DYING_LIGHT_ENGINE");
    if (!path) {
        std::printf("DYING_LIGHT_ENGINE is not set; the frame is not looked for in the game's engine\n");
        return;
    }
    const HMODULE h = LoadLibraryExA(path, nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    CHECK(h != nullptr);
    if (!h) return;
    const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(h) & ~std::uintptr_t{3};
    Game game;
    game.Add("engine_x64_rwdi.dll", base);
    const EngineFrame f = FindEngineFrame(game, cameraunlock::memory::ProcessMemory{});
    const RepeatedFrame& r = f.repeat;
    const auto at = [&](std::uintptr_t a) { return a - base; };
    if (game.Names().Modules().front().timestamp == 0x6A4A8C7D) {
        CHECK(at(f.job) == 0x2304F0 && at(f.frame) == 0x22F3E0 && at(f.loop) == 0x22F810);
        CHECK(at(r.stateOf) == 0x3E7B0 && at(r.nextActive) == 0x3E180 && at(r.cameraOf) == 0x3D780);
        CHECK(at(r.rebuildCamera) == 0x7643D0 && at(r.valuesOf) == 0x2BA320);
        CHECK(r.levels == 0xE0 && r.levelCount == 0xE8 && r.worldDrawn == 0x248 && r.uiDrawn == 0x24C && r.shaderValues == 0xF0);
        CHECK(r.views == 0x830 && r.viewState == 0x903A0 && r.active == 0x24 && r.screenShift == 0x174);
        CHECK(f.camera.view == 0x10 && f.camera.world == 0x40 && f.camera.projection == 0x70 && f.camera.combined == 0xB0);
        // What the development build reads: last frame's matrix and place, both kept by the graphics device.
        const cameraunlock::memory::ProcessMemory mem;
        // Mapped without being loaded, the image's pointers are against the base its header names.
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
        const std::uintptr_t linked = static_cast<std::uintptr_t>(nt->OptionalHeader.ImageBase);
        const auto lastFrame = [&](const char* klass) { return mem.Ptr(code::ClassVtable(mem, game.CodeOf(f.frame).Map(), klass)) - linked + base; };
        const std::uintptr_t combined = lastFrame("EvalSH_PREV_VIEWPROJ_XFORM"), place = lastFrame("EvalSH_CAMERA_POS_PREV_WS");
        CHECK(at(combined) == 0x7A42C0 && at(place) == 0x7A1970);
        CHECK(at(code::FirstGlobal(mem, combined)) == 0xA40248 && at(code::FirstGlobal(mem, place)) == 0xA40248);
        CHECK(at(game.Names().Find("ILevel::SetForceViewNoRastOcclusion").address) == 0x29CA90);
    }
    FreeLibrary(h);
}
#endif

int main() {
    Group("HeadersWithoutWriteFlag", HeadersWithoutWriteFlag);
#if !defined(_WIN64)
    Group("ModuleCodeWalk", ModuleCodeWalk);
#endif
    Group("Decoration", Decoration);
    Group("Paths", Paths);
    Group("Decoding", Decoding);
    Group("Shapes", Shapes);
    Group("MembersAndSwitches", MembersAndSwitches);
#if defined(_WIN64)
    Group("UsesBesideATable", UsesBesideATable);
#endif
    Group("StaticInitializers", StaticInitializers);
    Group("Frames", Frames);
    Group("WeaponTurn", WeaponTurn);
    Group("Binding", Binding);
    Group("Rtti", Rtti);
    Group("Binding2", Binding2);
    Group("Reticle", Reticle);
    Group("Recipes", Recipes);
    Group("Collision", Collision);
    Group("Elements", Elements);
    Group("ElementSlots", ElementSlots);
    Group("Vertices", Vertices);
    Group("GuiElement", GuiElement);
    Group("ScreenBeam", ScreenBeam);
    Group("Profiles", Profiles);
    Group("ProfileErrors", ProfileErrors);
    Group("RedirectedCalls", RedirectedCalls);
    Group("StalkerPick", StalkerPick);
#if defined(_WIN64)
    Group("EasingReadsThroughImports", EasingReadsThroughImports);
    Group("RepeatedFrames", RepeatedFrames);
    Group("HeadsetCamera", HeadsetCamera);
    Group("SecondPass", SecondPass);
    Group("DyingLightFrame", DyingLightFrame);
#endif
    Group("MenuFovIsNoZoomReference", MenuFovIsNoZoomReference);
    return uht::test::Tally();
}
