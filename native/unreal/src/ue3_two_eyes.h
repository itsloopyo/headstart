// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// Where an Unreal Engine 3 has what it takes to draw a frame from two eyes. Reads through Memory only.
namespace uht::ue3 {

// Every pointer of the engine's lies on a multiple of this in what holds it: a 64-bit build may pack its fields to 4 bytes
// (Blue Estate).
inline constexpr std::size_t kPacked = 4;

// The offset of the field a member function of nothing but `return field;` answers, for a 32-bit field.
std::optional<std::int32_t> FieldAnswered(const cameraunlock::memory::Memory& mem, std::uintptr_t function);

// The same for one of nothing but `return &field;`.
std::optional<std::int32_t> FieldPointedTo(const cameraunlock::memory::Memory& mem, std::uintptr_t function);

// The FRenderTarget in an engine object: where in the object it lies, and which places of its vtable answer its width and
// its height.
struct RenderTargetPart {
    std::size_t at = 0;
    std::size_t widthSlot = 0;  // the height's is the next one
};
// By the two that answer `width` and `height`, which no other object of the engine's has next to each other.
std::optional<RenderTargetPart> FindRenderTargetPart(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t object,
                                                     std::size_t span, int width, int height);
struct Extent {
    int width = 0, height = 0;
    bool operator==(const Extent&) const = default;
};
// What the FRenderTarget `target` itself answers.
std::optional<Extent> ExtentOf(const cameraunlock::memory::Memory& mem, std::uintptr_t target, std::size_t widthSlot);

// Whether the FRenderTarget has a gamma of 1 whatever it is made with, where the screen has the player's own.
bool HasPlainGamma(const cameraunlock::memory::Memory& mem, std::uintptr_t target, std::size_t widthSlot);

// An FRenderTarget's functions with some of ours among them, for one that the engine has made otherwise than it was asked
// to. It has to outlive the target it is given to.
class Answers {
public:
    // `size` for its size, and `gamma` for its gamma where that is not null. `asked` runs each time its width is asked for,
    // where that is not null. Throws std::runtime_error if its functions cannot be read.
    Answers(const cameraunlock::memory::Memory& mem, std::uintptr_t target, std::size_t widthSlot, Extent size, const float* gamma, void (*asked)());
    Answers(const Answers&) = delete;
    Answers& operator=(const Answers&) = delete;
    // What the target's first pointer is to be.
    std::uintptr_t Table() const { return reinterpret_cast<std::uintptr_t>(functions_.data() + 1); }

private:
    static int __fastcall Width(const void* target);
    static int __fastcall Height(const void* target);
    static float __fastcall Gamma(const void* target);
    static const Answers& Of(const void* target);

    // What lies before the table, which says what class it is of, and the functions.
    std::array<std::uintptr_t, 17> functions_{};
    const Extent size_;
    const float* const gamma_;
    void (*const asked_)();
};

// The engine works a view out for the size its own pictures have, and makes those anew only as it draws a frame of another
// size. The frame that asks for them, and the one after it that the game's thread is ahead by, look things up in the wrong
// places: Dishonored's first one for a headset had the scene small in a corner of one eye and nothing in the other.
class Resizing {
public:
    // For each picture that comes, which is this large. Whether it is one of those.
    bool Is(Extent picture) {
        if (last_ != picture) last_ = picture, left_ = kFrames;
        return left_ && left_--;
    }

private:
    static constexpr int kFrames = 2;
    std::optional<Extent> last_;
    int left_ = 0;
};

// The frames that are worked out and not drawn yet, oldest first, each with the slot it was planned in and the size of an
// eye's picture. No more than the renderer can be behind are kept, so one that never came is dropped once it is that far.
class Coming {
public:
    struct Frame {
        int slot = 0;
        Extent eye;
        int beside = 0;  // how much wider than both eyes the picture is
    };
    explicit Coming(std::size_t behind) : behind_(behind) {}

    void Add(const Frame& frame) { frames_.push_back(frame); }
    // The plan of a picture that came, whose eyes are this large, and nothing where there was none. The pictures for the
    // screen and for a headset pass each other by where one takes over from the other.
    std::optional<Frame> Came(Extent eye);
    // A frame came to the screen without a picture. The one that is given up for it, if any.
    std::optional<Frame> Missed();

private:
    const std::size_t behind_;
    std::deque<Frame> frames_;
    std::optional<Frame> last_;
};

// Where in the first `span` bytes at `object` a pointer to `value` lies.
std::optional<std::size_t> FindPointer(const cameraunlock::memory::Memory& mem, std::uintptr_t object, std::size_t span, std::uintptr_t value);

// Where the resource of the engine's pictures leads to their Direct3D surface. What it points to can lie beside a stranger's
// object that leads there as well, but not for the next picture (Aliens: Colonial Marines), so every place that led to the
// first one is kept.
class SurfacePlaces {
public:
    struct Place {
        std::size_t outer = 0;                // in the resource
        std::optional<std::ptrdiff_t> inner;  // from what that points to
        bool operator==(const Place&) const = default;
    };
    // The surface, as `is` knows it, that the first `span` bytes at `resource` lead to, or 0.
    std::uintptr_t Find(const cameraunlock::memory::Memory& mem, std::uintptr_t resource, std::size_t span, const std::function<bool(std::uintptr_t)>& is);
    // What the place the last one was found at leads to now.
    std::uintptr_t Held(const cameraunlock::memory::Memory& mem, std::uintptr_t resource) const { return used_ ? At(mem, resource, *used_) : 0; }
    const std::optional<Place>& Used() const { return used_; }

private:
    static std::uintptr_t At(const cameraunlock::memory::Memory& mem, std::uintptr_t resource, const Place& place);

    std::vector<Place> places_;
    std::optional<Place> used_;
};

// The function a UClass runs the C++ constructor of its objects with, on memory that is there already: of the pointers in
// the class from `from` to `to`, the one into code that names `vtable`, by itself or in what it calls. 0 with `why`.
std::uintptr_t FindClassConstructor(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t cls, std::size_t from,
                                    std::size_t to, std::uintptr_t vtable, std::string& why);

// The function a 32-bit game hands a frame to its renderer with, which takes the canvas and the frame: the one the frame
// goes to like that after its views were worked out by the call that returns to `viewsReturn`, which takes it and `further`
// parameters more. 0 with `why`.
std::uintptr_t FindFrameDraw(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t viewsReturn, int further,
                             std::string& why);

// The engine's list of the views of a frame, in its FSceneViewFamily.
struct Views {
    std::uintptr_t* of;
    std::int32_t count, room;
};

// For an engine that has drawn a frame's views, and next paints its whole screen black where their areas do not come to that
// of the box around them: has the `others` take no room beside the one that is `counted`. Each is where a view says its x, y,
// width and height.
void CountAlone(const float* counted, const std::vector<float*>& others);

// A frame with both eyes' views in its list, until the engine hands it to its renderer.
struct Turns {
    std::uintptr_t family = 0;
    std::int32_t before = 0;                // how many views the list has before the eyes'
    std::array<std::uintptr_t, 2> eyes{};
    bool apart = false;                     // drawn one after the other, each as the only view, and not as they are
    // For CountAlone once they are drawn, where the views say where they are.
    const float* counted = nullptr;
    std::vector<float*> others;
};
// Has `draw` draw the frame with that list. False, with nothing drawn, where the list has the eyes' views somewhere else.
bool DrawInTurns(const Turns& turns, Views& views, const std::function<void()>& draw);

// In an object's 64-bit ObjectFlags: the garbage collector leaves it alone though nothing refers to it.
inline constexpr std::uint64_t kRootSet = 0x4000;

}  // namespace uht::ue3
