// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

// Two eyes turned on and off, a step at a time. The engine builds a frame on one thread and draws it on another, so what
// an eye needs has to be there before the first frame that is drawn from it, and has to stay until the last one is out.
namespace uht::cry::eyes {

class Switch {
public:
    enum class Step {
        Off,       // nothing of ours is in the frame. What was made for the eyes stays, for the next time
        Starting,  // what the eyes need is made, and the frame is still the game's own
        On,        // the frame has both eyes
        Stopping,  // the frame is the game's own again, and what the eyes needed is kept
    };
    // Taken to be more than the engine and the graphics card have on their way at once. Not measured in a game yet.
    static constexpr int kFrames = 8;

    // Once a frame, on the thread that builds it.
    Step Tick(bool wanted) {
        switch (step_) {
            case Step::Off:
                if (wanted) Enter(Step::Starting);
                break;
            case Step::Starting:
                if (!wanted) Enter(Step::Stopping);
                else if (++frames_ >= kFrames) Enter(Step::On);
                break;
            case Step::On:
                if (!wanted) Enter(Step::Stopping);
                break;
            case Step::Stopping:
                // Wanted again meanwhile: it is let go all the same, so that it is always made from nothing.
                if (++frames_ >= kFrames) Enter(Step::Off);
                break;
        }
        return step_;
    }
    Step Now() const { return step_; }

private:
    void Enter(Step step) {
        step_ = step;
        frames_ = 0;
    }

    Step step_ = Step::Off;
    int frames_ = 0;
};

}  // namespace uht::cry::eyes
