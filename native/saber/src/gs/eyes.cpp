// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "eyes.h"

#include <Windows.h>
#include <d3d12.h>
#include <intrin.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_marker_overlay.h"
#include "combine/eyes_math.h"
#include "eye_pictures.h"
#include "feature_log.h"
#include "hook.h"
#include "stereo/stereo_d3d12.h"
#include "stereo/stereo_presenter.h"
#include "vr/headset.h"

namespace uht::saber::gs::eyes {
namespace {

namespace log = cameraunlock::logging;
namespace hooks = cameraunlock::hooks;

constexpr DWORD kLookMs = 250;
constexpr int kLeft = 0, kRight = 1;
// What sits on the screen in 3D is this far off, in metres.
constexpr double kScreenAway = 5;
constexpr std::uint64_t kPlayers = 1u << 4;
constexpr unsigned kListed = 8;  // the first view, in the game's list
constexpr int kMostViews = 64;
constexpr std::size_t kListRoom = 0x40000;

using BuildFn = void(__fastcall*)(std::uint8_t* scene, std::uint8_t* list);
using MakeViewFn = int(__fastcall*)(std::uint8_t* list, void* camera, std::uint64_t flags, int slot, float, float, const void*, const void*, std::uint16_t, std::uint16_t,
                                    std::uint16_t, std::uint8_t, std::uint32_t);
using DrawViewFn = void(__fastcall*)(void* scene, std::uint64_t options, int index);
using ToScreenFn = void(__fastcall*)(std::uint8_t* picture, void* view, bool);
using StepLightFn = void(__fastcall*)(void* light, void* context, void* view, float seconds);
using SimulatesFn = bool(__fastcall*)();
using SmoothingFn = int(__fastcall*)(const void* settings);

// Goes with a frame from the thread that builds it to the one that draws it, in the place of the last view that a list has
// room for.
struct Tag {
    static constexpr std::uint64_t kMark = 0x5359455F54534548;
    std::uint64_t mark = 0;
    int slot = 0;
    bool inside = false;
    int width = 0, height = 0;  // of an eye, or 0 for the game's own
};

struct Eye {
    basis::Basis at{};
    std::optional<combine::eyes::Lens> lens;
};

// Set while the first of a list of views is worked out for the right eye, which leaves the small pictures out.
std::uint8_t g_noSmallPictures = 0;

class Eyes {
public:
    Eyes(const DiscoveryResult& camera, const EyesCode& code, std::uintptr_t base, const std::wstring& settingsFile)
        : camera_(camera), code_(code), base_(base), presenter_(settingsFile, {false, false}, &view::PresentOurOwn), presenter12_(presenter_), pictures_(code, base) {
        cameras_[kLeft].resize(camera.camera_size), cameras_[kRight].resize(camera.camera_size);
        keptRight_.resize(code.hasKept - code.kept + 1);
        list_.resize(kListed + code.viewSize * kMostViews + kListRoom);
    }

    void Look();
    void Build(std::uint8_t* scene, std::uint8_t* list);
    int MakeView(const void* from, std::uint8_t* list, void* camera, std::uint64_t flags, int slot, float a, float b, const void* c, const void* d, std::uint16_t e,
                 std::uint16_t f, std::uint16_t g, std::uint8_t h, std::uint32_t i);
    void DrawView(void* scene, std::uint64_t options, int index);
    void ToScreen(std::uint8_t* picture, void* view, bool last);
    bool Present(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark);
    void Refuse(const std::string& why);
    std::optional<basis::Basis> HeadFrom(const basis::Basis& clean);
    int Smoothing(const void* from, const void* settings) const;
    // Whether this thread draws the right eye.
    bool DrawingRight() const { return drawing_ == kRight && GetCurrentThreadId() == drawingOn_; }

    BuildFn build = nullptr;
    MakeViewFn makeView = nullptr;
    DrawViewFn drawView = nullptr;
    ToScreenFn toScreen = nullptr;
    StepLightFn stepLight = nullptr;
    SimulatesFn simulates = nullptr;
    SmoothingFn smoothing = nullptr;

private:
    template <class T>
    T* At(unsigned rva) const { return reinterpret_cast<T*>(base_ + rva); }
    std::uint8_t* Global(unsigned rva) const { return *At<std::uint8_t*>(rva); }
    std::array<unsigned, 8> Hooked() const {
        return {code_.buildFrame, code_.makeView, code_.drawView, code_.toScreen, code_.stepLight, code_.simulates, code_.smoothing, code_.smallPictures};
    }

    void PutIn();
    void TakeOut();
    void Make();
    void LeaveSmallPicturesOut();
    bool Plan(void* camera);
    void Second(std::uint8_t* scene, std::uint8_t* list);
    void* CameraOf(int eye, const void* game);
    std::uint8_t* TagIn(std::uint8_t* list, unsigned views) const { return list + views + code_.viewSize * (kMostViews - 1); }
    int Row(std::uint8_t* pictures, int eye, const Tag& tag);
    const DiscoveryResult camera_;
    const EyesCode code_;
    const std::uintptr_t base_;
    stereo::PresenterD3D11 presenter_;
    stereo::PresenterD3D12 presenter12_;
    headset::Headset headset_;
    std::atomic<bool> refused_{false}, in_{false};
    bool made_ = false;

    std::mutex viewLock_;
    std::optional<vr::View> view_;  // the last that both eyes were drawn from, while they are

    // The thread that builds the frames.
    std::array<std::vector<std::uint8_t>, 2> cameras_;
    std::vector<std::uint8_t> list_;       // a list for the right eye alone
    std::vector<std::uint8_t> keptRight_;  // what the scene keeps of the last frame's, for the right eye
    std::optional<Tag> next_;
    std::array<Eye, 2> eyesOf_{};
    int right_ = -1;  // the right eye's view in the list being built
    bool second_ = false;
    bool insideBefore_ = false;

    // The thread that draws them.
    std::atomic<int> drawing_{-1};
    std::atomic<DWORD> drawingOn_{0};
    std::atomic<bool> both_{false};  // the last frame drawn was of both eyes
    Tag tag_;
    EyePictures pictures_;
    std::mutex wholeLock_;
    std::optional<Tag> whole_;  // both eyes were drawn since the last Present
    bool saidDrawn_ = false;
    std::atomic<bool> begun_{false};
};

Eyes* g = nullptr;

void __fastcall BuildDetour(std::uint8_t* scene, std::uint8_t* list) { g->Build(scene, list); }
int __fastcall MakeViewDetour(std::uint8_t* list, void* camera, std::uint64_t flags, int slot, float a, float b, const void* c, const void* d, std::uint16_t e, std::uint16_t f,
                              std::uint16_t h, std::uint8_t i, std::uint32_t j) {
    return g->MakeView(_ReturnAddress(), list, camera, flags, slot, a, b, c, d, e, f, h, i, j);
}
void __fastcall DrawViewDetour(void* scene, std::uint64_t options, int index) { g->DrawView(scene, options, index); }
void __fastcall ToScreenDetour(std::uint8_t* picture, void* view, bool last) { g->ToScreen(picture, view, last); }
void __fastcall StepLightDetour(void* light, void* context, void* view, float seconds) {
    if (!g->DrawingRight()) g->stepLight(light, context, view, seconds);
}
bool __fastcall SimulatesDetour() { return !g->DrawingRight() && g->simulates(); }
int __fastcall SmoothingDetour(const void* settings) { return g->Smoothing(_ReturnAddress(), settings); }
bool PresentFrame(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark) { return g->Present(device, queue, screen, mark); }

DWORD WINAPI Watching(LPVOID) {
    for (;;) {
        g->Look();
        Sleep(kLookMs);
    }
}

void Eyes::Refuse(const std::string& why) {
    if (refused_.exchange(true)) return;
    feature::Off("stereo", why);
    presenter_.Fail("3D: " + why);
    headset_.CannotBe(why);
}

void Eyes::Look() {
    const bool wanted = !refused_ && presenter_.Wanted();
    if (wanted == in_) return;
    if (wanted) PutIn();
    else TakeOut();
}

void Eyes::Make() {
    hooks::CreateHookOrThrow(At<void>(code_.buildFrame), reinterpret_cast<void*>(&BuildDetour), &build, "what makes the views of a frame");
    hooks::CreateHookOrThrow(At<void>(code_.makeView), reinterpret_cast<void*>(&MakeViewDetour), &makeView, "what makes a view");
    hooks::CreateHookOrThrow(At<void>(code_.drawView), reinterpret_cast<void*>(&DrawViewDetour), &drawView, "what draws a view");
    hooks::CreateHookOrThrow(At<void>(code_.toScreen), reinterpret_cast<void*>(&ToScreenDetour), &toScreen, "what puts a view on the screen");
    hooks::CreateHookOrThrow(At<void>(code_.stepLight), reinterpret_cast<void*>(&StepLightDetour), &stepLight, "the step of the bounced light");
    hooks::CreateHookOrThrow(At<void>(code_.simulates), reinterpret_cast<void*>(&SimulatesDetour), &simulates, "the simulation on the graphics card");
    hooks::CreateHookOrThrow(At<void>(code_.smoothing), reinterpret_cast<void*>(&SmoothingDetour), &smoothing, "how edges are smoothed");
    LeaveSmallPicturesOut();
    view::ComposeD3D12Frames(&PresentFrame);
    made_ = true;
}

// Where the engine asks whether a list is to have its small pictures, it is answered no while g_noSmallPictures is set.
void Eyes::LeaveSmallPicturesOut() {
    auto* const page = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!page) throw std::runtime_error("VirtualAlloc failed, error " + std::to_string(GetLastError()));
    void* goOn = nullptr;
    hooks::CreateHookOrThrow(At<void>(code_.smallPictures), static_cast<void*>(page), &goOn, "the small pictures");
    std::uint8_t* at = page;
    const auto put = [&](std::initializer_list<std::uint8_t> bytes) { at = std::copy(bytes.begin(), bytes.end(), at); };
    const auto address = [&](const void* to) { std::memcpy(at, &to, sizeof to), at += sizeof to; };
    put({0x50, 0x48, 0xb8}), address(&g_noSmallPictures);       // push rax; mov rax, &g_noSmallPictures
    put({0x80, 0x38, 0x00, 0x58, 0x74, 0x0e});                  // cmp byte [rax], 0; pop rax; je over the next
    put({0xff, 0x25, 0, 0, 0, 0}), address(At<void>(code_.noSmallPictures));  // jmp
    put({0xff, 0x25, 0, 0, 0, 0}), address(goOn);
    DWORD was = 0;
    if (!VirtualProtect(page, 0x1000, PAGE_EXECUTE_READ, &was)) throw std::runtime_error("VirtualProtect failed, error " + std::to_string(GetLastError()));
    FlushInstructionCache(GetCurrentProcess(), page, 0x1000);
}

void Eyes::PutIn() {
    try {
        if (!made_) Make();
        for (const unsigned at : Hooked())
            if (const auto s = hooks::HookManager::Instance().EnableHook(At<void>(at)); s != hooks::HookStatus::Ok)
                throw std::runtime_error(std::string("a hook did not go in: ") + hooks::HookStatusToString(s));
    } catch (const std::exception& e) {
        return Refuse(e.what());
    }
    in_ = true;
    log::Line("3d: a second view is made for the right eye from here");
}

void Eyes::TakeOut() {
    in_ = false, both_ = false;
    // Frames that are on their way are drawn first.
    Sleep(kLookMs);
    for (const unsigned at : Hooked())
        if (const auto s = hooks::HookManager::Instance().DisableHook(At<void>(at)); s != hooks::HookStatus::Ok)
            log::Line("3d: a hook did not come out (%s); it passes everything on", hooks::HookStatusToString(s));
    log::Line("3d: the world is drawn once again");
}

// Where both eyes are to be in the frame that is being built, and whether they are to be drawn at all.
bool Eyes::Plan(void* camera) {
    const std::optional<Live> live = LiveView();
    begun_ = true;
    const bool up = headset_.Begin(presenter_.VrOn());
    if (std::exchange(insideBefore_, up) != up) std::fill(keptRight_.begin(), keptRight_.end(), std::uint8_t{0});
    const vr::View* const view = up && live ? headset_.Now() : nullptr;
    {
        const std::lock_guard<std::mutex> hold(viewLock_);
        if (view) view_ = *view;
        else view_.reset();
    }
    Tag tag;
    if (view) {
        const combine::eyes::Standing standing = combine::eyes::StandIn(live->clean, *view);
        std::array<vr::Fov, 2> fov;
        for (const int e : {kLeft, kRight}) {
            eyesOf_[e] = {standing.eyes[e], combine::eyes::LensOf(view->eyes[e].fov)};
            fov[e] = eyesOf_[e].lens->fov;
        }
        tag.slot = headset_.Draw(fov);
        headset_.HudAt(tag.slot, view->id);
        tag.inside = true;
        tag.width = view->width & ~7, tag.height = view->height & ~7;
    } else {
        if (up || !live) return false;
        const float across = Read<float>(camera, camera_.offsets.camera_horizontal_fov);
        if (!(across > 1 && across < 170)) return false;
        const double scaleX = 1 / std::tan(across * 3.14159265358979 / 360);
        const std::optional<stereo::Plan> plan = presenter_.Begin(kScreenAway);
        if (!plan) return false;
        const float apart = static_cast<float>(stereo::Separation(plan->depth, scaleX));
        basis::Basis at{};
        const auto row = [&](float(&to)[3], std::size_t offset) { std::memcpy(to, static_cast<const std::uint8_t*>(camera) + offset, sizeof to); };
        row(at.right, 0x00), row(at.up, 0x10), row(at.forward, 0x20), row(at.eye, 0x30);
        eyesOf_[kLeft] = {at, std::nullopt};
        for (int k = 0; k < 3; ++k) at.eye[k] += apart * at.right[k];
        eyesOf_[kRight] = {at, std::nullopt};
        tag.slot = plan->slot;
    }
    tag.mark = Tag::kMark;
    next_ = tag;
    return true;
}

void* Eyes::CameraOf(int eye, const void* game) {
    std::vector<std::uint8_t>& own = cameras_[eye];
    std::memcpy(own.data(), game, own.size());
    if (const auto& lens = eyesOf_[eye].lens) {
        const float vertical = lens->vertical, across = 2 * std::atan(std::tan(vertical / 2) * lens->aspect);
        constexpr float kDegrees = 57.2957795f;
        Write(own.data(), camera_.offsets.camera_horizontal_fov, across * kDegrees);
        Write(own.data(), camera_.offsets.camera_vertical_fov, vertical * kDegrees);
        Write(own.data(), camera_.camera_aspect, 1 / lens->aspect);
    }
    Place(own.data(), eyesOf_[eye].at);
    return own.data();
}

void Eyes::Build(std::uint8_t* scene, std::uint8_t* list) {
    next_.reset(), right_ = -1;
    build(scene, list);
    if (next_ && right_ == kRight) Second(scene, list);
    else std::fill(keptRight_.begin(), keptRight_.end(), std::uint8_t{0});
    const Tag tag = next_ && right_ == kRight ? *next_ : Tag{};
    Write(TagIn(list, kListed), 0, tag);
    next_.reset();
}

int Eyes::MakeView(const void* from, std::uint8_t* list, void* camera, std::uint64_t flags, int slot, float a, float b, const void* c, const void* d, std::uint16_t e,
                   std::uint16_t f, std::uint16_t h, std::uint8_t i, std::uint32_t j) {
    const auto pass = [&](void* with, std::uint64_t as) { return makeView(list, with, as, slot, a, b, c, d, e, f, h, i, j); };
    // The right eye's view is in there.
    if (second_ && list == list_.data()) return 0;
    if (from != At<void>(code_.playerViewReturn) || !in_ || refused_ || Read<int>(list, code_.listCount) != 0) return pass(camera, flags);
    try {
        if (!Plan(camera)) return pass(camera, flags);
    } catch (const std::exception& e) {
        Refuse(e.what());
        next_.reset();
        return pass(camera, flags);
    }
    const int left = pass(CameraOf(kLeft, camera), flags);
    right_ = pass(CameraOf(kRight, camera), flags & ~kPlayers);
    return left;
}

// The engine works out the rest of the first view in a list alone: what it was a frame ago, and by how little its picture is
// moved for anti-aliasing. So the right eye's is made the first of a list of its own, with what is kept of its last frame.
void Eyes::Second(std::uint8_t* scene, std::uint8_t* list) {
    std::uint8_t* const mine = list + kListed + code_.viewSize * kRight;
    std::memcpy(list_.data() + kListed, mine, code_.viewSize);
    Write(list_.data(), code_.listCount, 1);
    std::vector<std::uint8_t> keptLeft(scene + code_.kept, scene + code_.hasKept + 1);
    std::memcpy(scene + code_.kept, keptRight_.data(), keptRight_.size());
    int* const callbacks = At<int>(code_.cameraCallbacks);
    const int many = std::exchange(*callbacks, 0);
    second_ = true, g_noSmallPictures = 1;
    build(scene, list_.data());
    second_ = false, g_noSmallPictures = 0;
    *callbacks = many;
    std::memcpy(keptRight_.data(), scene + code_.kept, keptRight_.size());
    std::memcpy(scene + code_.kept, keptLeft.data(), keptLeft.size());
    std::memcpy(mine, list_.data() + kListed, code_.viewSize);
}

int Eyes::Row(std::uint8_t* pictures, int eye, const Tag& tag) {
    const auto* const own = Read<std::uint8_t*>(pictures, code_.rows);
    const int width = Read<int>(own), height = Read<int>(own, 4);
    if (tag.width && (tag.width != width || tag.height != height)) return RowFor(code_, base_, tag.width, tag.height, eye);
    return eye == kLeft ? 0 : RowFor(code_, base_, width, height, 0);
}

void Eyes::DrawView(void* scene, std::uint64_t options, int index) {
    std::uint8_t* const frame = Global(code_.frame);
    const Tag tag = Read<Tag>(TagIn(frame, code_.views));
    if (index == kLeft) both_ = tag.mark == Tag::kMark && !refused_;
    if (tag.mark != Tag::kMark || index > kRight || refused_) return drawView(scene, options, index);
    std::uint8_t* const pictures = Global(code_.pictures);
    const int was = Read<int>(pictures, code_.row);
    try {
        const int row = Row(pictures, index, tag);
        Write(pictures, code_.row, row);
    } catch (const std::exception& e) {
        Refuse(e.what());
        if (index == kLeft) drawView(scene, options, index);
        return;
    }
    tag_ = tag;
    drawingOn_ = GetCurrentThreadId(), drawing_ = index;
    float* const step = At<float>(code_.timeStep);
    const float seconds = *step;
    if (index == kRight) *step = 0;
    drawView(scene, options, index);
    if (index == kRight) *step = seconds;
    drawing_ = -1;
    Write(pictures, code_.row, was);
}

void Eyes::ToScreen(std::uint8_t* picture, void* view, bool last) {
    const int eye = GetCurrentThreadId() == drawingOn_ ? drawing_.load() : -1;
    if (eye < 0 || refused_) return toScreen(picture, view, last);
    // A picture of the headset's own size does not fit the back buffer.
    const bool own = tag_.width != 0;
    if (!own) toScreen(picture, view, last);
    try {
        std::uint8_t* const screen = pictures_.BackBuffer();
        if (!saidDrawn_ && eye == kLeft) {
            saidDrawn_ = true;
            const D3D12_RESOURCE_DESC a = pictures_.Resource(picture)->GetDesc(), b = pictures_.Resource(screen)->GetDesc();
            log::Line("3d: an eye is finished on thread %lu at %llu x %u, format %d; the back buffer is %llu x %u, format %d", GetCurrentThreadId(), a.Width, a.Height,
                      static_cast<int>(a.Format), b.Width, b.Height, static_cast<int>(b.Format));
        }
        if (!pictures_.Take(own ? picture : screen, eye)) return;
        pictures_.Wipe();
        const std::lock_guard<std::mutex> hold(wholeLock_);
        whole_ = tag_;
    } catch (const std::exception& e) {
        Refuse(e.what());
    }
}

// An upscaler keeps one history, and so does the making of frames in between, which goes with it: with two eyes the engine's
// own way takes over, whose history is in each eye's pictures. The settings and their menu, which ask with a copy or not
// straight from the global, are told what the player chose.
int Eyes::Smoothing(const void* from, const void* settings) const {
    const auto* const call = static_cast<const std::uint8_t*>(from) - 12;
    const bool drawing = call[0] == 0x48 && call[1] == 0x8b && call[2] == 0x0d && call + 7 + Read<int>(call, 3) == At<std::uint8_t>(code_.settings);
    return both_ && drawing ? 0 : smoothing(settings);
}

std::optional<basis::Basis> Eyes::HeadFrom(const basis::Basis& clean) {
    const std::lock_guard<std::mutex> hold(viewLock_);
    if (!view_) return std::nullopt;
    return combine::eyes::StandIn(clean, *view_).head;
}

bool Eyes::Present(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const view::Mark& mark) {
    const Microsoft::WRL::ComPtr<ID3D12Resource> eyes = pictures_.Presenting();
    const std::optional<Tag> whole = [&] {
        const std::lock_guard<std::mutex> hold(wholeLock_);
        return std::exchange(whole_, std::nullopt);
    }();
    const bool begun = begun_.exchange(false);
    std::optional<stereo::Pictures12> frame;
    if (whole) {
        frame.emplace();
        frame->eyes = eyes.Get();
        frame->slot = whole->slot;
    }
    // It goes down with the rest.
    if (refused_ && headset_.Up()) headset_.Look(false);
    if (headset_.Up() && headset_.KeepsTime(begun)) {
        try {
            view::PresentUnsynced(true);
            // Both hand their pictures to HeadStart by the same name.
            if (!headset_.Shows()) presenter12_.Release();
            // One that was still drawn in 3D as VR came up goes by, and the headset keeps what it has.
            if (whole && whole->inside) headset_.Show(device, queue, screen, frame, whole->slot);
            else if (!whole) headset_.Show(device, queue, screen, std::nullopt, std::nullopt);
        } catch (const std::exception& e) {
            Refuse(e.what());
        }
        return true;
    }
    if (headset_.Shows()) headset_.Down();
    view::PresentUnsynced(false);
    {
        const std::lock_guard<std::mutex> hold(viewLock_);
        view_.reset();
    }
    if (whole && whole->inside) frame.reset();
    return presenter12_.Present(device, queue, screen, mark, frame);
}

}  // namespace

std::optional<basis::Basis> HeadFrom(const basis::Basis& clean) { return g ? g->HeadFrom(clean) : std::nullopt; }

void Install(const DiscoveryResult& camera, const EyesCode& code, std::uintptr_t moduleBase, const std::wstring& settingsFile) {
    g = new Eyes(camera, code, moduleBase, settingsFile);
    const HANDLE thread = CreateThread(nullptr, 0, &Watching, nullptr, 0, nullptr);
    if (!thread) throw std::runtime_error("CreateThread failed, error " + std::to_string(GetLastError()));
    CloseHandle(thread);
}

}  // namespace uht::saber::gs::eyes
