// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

// What 3D (stereo_view.h) decides without reading the engine, apart from it so that tests reach it.
namespace uht::eyes {

// 3D is on and is not drawn, for something that may pass. None of it ends 3D. One that lasts gets a line in the
// log, and another when 3D is back, at most once a minute. Times are in milliseconds, here and below.
class Waiting {
public:
    // One more frame that could have been drawn in 3D and was not. Whether its reason is to be told.
    bool Frame(std::uint64_t now) { return ++frames_ > kFrames && Tell(now); }
    // The same for a reason that has been waited out already.
    bool Tell(std::uint64_t now) {
        if (told_ || now < tellAgain_) return false;
        tellAgain_ = now + kApartMs;
        return told_ = true;
    }
    // A frame was drawn in 3D. Whether that is to be told.
    bool Over() {
        frames_ = 0;
        return std::exchange(told_, false);
    }

private:
    static constexpr int kFrames = 120;
    static constexpr std::uint64_t kApartMs = 60000;
    int frames_ = 0;
    bool told_ = false;
    std::uint64_t tellAgain_ = 0;
};

// The engine's functions that were taken for CalcSceneView, each with a detour of its own. A worker thread may still
// be on its way through a detour whose entry was put back, so where a detour goes on to never changes.
template <std::size_t N>
class Originals {
public:
    // Game thread: the detour for `original`, or nothing when all are used up.
    std::optional<std::size_t> DetourFor(std::uintptr_t original) {
        for (std::size_t i = 0; i < N; ++i) {
            const std::uintptr_t has = of_[i].load(std::memory_order_relaxed);
            if (!has) of_[i].store(original, std::memory_order_release);
            if (!has || has == original) return i;
        }
        return std::nullopt;
    }
    // Any thread.
    std::uintptr_t Of(std::size_t detour) const { return of_[detour].load(std::memory_order_acquire); }

private:
    std::array<std::atomic<std::uintptr_t>, N> of_{};
};

// What 3D has the engine make: a second LocalPlayer, and the picture of the eyes, whose outer that player is. The
// engine points at neither, so both live by one empty field of its own that is given the picture.
class KeptObjects {
public:
    // The player as it was made. Alive() says whether it can be gone since.
    std::uintptr_t Player() const { return player_; }
    bool Alive();
    void Made(std::uintptr_t player) { player_ = player; }
    // Whether to ask the engine for a picture, which has refused one a moment ago otherwise.
    bool Asks(std::uint64_t now) const { return now >= asksAt_; }
    // It made none.
    void Refused(std::uint64_t now);
    bool HasField() const { return field_ != 0; }
    void Field(std::uintptr_t at) { field_ = at; }
    void Keep(std::uintptr_t picture);
    bool Any() const { return picture_ != 0; }
    // The field is emptied, but for what the game has put there itself.
    void LetGo();

private:
    static constexpr std::uint64_t kAgainMs = 1000;
    bool Holds() const { return picture_ && *reinterpret_cast<const std::uintptr_t*>(field_) == picture_; }
    std::uintptr_t player_ = 0, field_ = 0, picture_ = 0;
    std::uint64_t asksAt_ = 0;
};

// When to walk the call stack for one of the engine's functions, which is too much to do in every view
// call of a game where it is not to be seen for now.
class Looks {
public:
    // Whether this call looks. After the first kEach only some do, and those only while it `goesOn`.
    bool Next(bool goesOn) {
        if (Late() && !goesOn) return false;
        ++calls_;
        return !Late() || calls_ % kOneIn == 0;
    }
    // The first kEach found nothing.
    bool Late() const { return calls_ > kEach; }
    void Again() { calls_ = 0; }
    // As though they had.
    void Stop() { calls_ = kEach + 1; }

private:
    static constexpr unsigned kEach = 600;
    // A prime, so that it is not the same one of a frame's calls each time.
    static constexpr unsigned kOneIn = 61;
    unsigned calls_ = 0;
};

// The size of the game's picture, once it is one to make a render target for: a window being dragged has
// another in every frame.
class SettledSize {
public:
    // Whether it has been this one for long enough. `now` is in milliseconds.
    bool Is(int width, int height, std::uint64_t now) {
        if (width != width_ || height != height_) {
            width_ = width, height_ = height;
            since_ = now;
        }
        return now - since_ >= kMs;
    }

private:
    static constexpr std::uint64_t kMs = 300;
    int width_ = 0, height_ = 0;
    std::uint64_t since_ = 0;
};

// The engine's settings, as its console has them.
class EngineSettings {
public:
    // 0 as well where the engine has none of that name.
    virtual std::int32_t Get(const wchar_t* name) = 0;
    virtual void Set(const wchar_t* name, std::int32_t value) = 0;
    // Takes back that the console set it, and closed it to the game's own menus. Newer engines show what those
    // have set meanwhile, and older ones do not know this and do nothing.
    virtual void Unset(const wchar_t* name) = 0;
    // Has the engine finish the frames it was handed, before which nothing may be changed. False while it cannot.
    virtual bool Finish() = 0;

protected:
    ~EngineSettings() = default;
};

// An engine setting that does not go with two views a frame, and what it is held at while 3D is on.
struct HeldSetting {
    const wchar_t* name;
    std::int32_t value;
};

class HeldSettings {
public:
    HeldSettings(EngineSettings& engine, std::span<const HeldSetting> settings) : engine_(engine), settings_(settings) {}

    // Called again and again while 3D is on: the game may set one back.
    void Hold();
    // Whether all are given back. False while the engine cannot be asked, and then it is to be called again.
    bool GiveBack();

private:
    struct Held {
        const HeldSetting* setting;
        std::int32_t was;  // what the game has it at
        bool byConsole;    // where its own menus do not reach it
        int times;
    };
    EngineSettings& engine_;
    const std::span<const HeldSetting> settings_;
    std::vector<Held> held_;
};

// Puts each of `entries`, vtable entries that were pointed at `ours`, back to `original`, and answers those that
// still point at `ours`: until there are none, a call may come through them. One that holds something else by now
// is another program's and is left alone. `say` is told what could not be written.
std::vector<std::uintptr_t> PutEntriesBack(const std::vector<std::uintptr_t>& entries, std::uintptr_t ours, std::uintptr_t original, const std::string& what,
                                           const std::function<void(const std::string&)>& say);

}  // namespace uht::eyes
