// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <span>
#include <vector>

// What 3D (stereo_view.h) decides without reading the engine, apart from it so that tests reach it.
namespace uht::eyes {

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

}  // namespace uht::eyes
