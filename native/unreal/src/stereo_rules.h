// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <deque>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "stereo/waiting.h"

// What 3D (stereo_view.h) decides without reading the engine, apart from it so that tests reach it.
namespace uht::eyes {

// What became of the scene in one of the game's frames.
enum class Scene {
    None,   // there was none: a menu, or a level that loads
    Right,  // its view was worked out for the viewport it is drawn into, and has a perspective
    Wrong,  // there was one, and not so
};

// What came through the function that was taken for CalcSceneView in one of the engine's Draws.
class FrameViews {
public:
    // `whole` is whether it was taken before that began. In the middle of it, it has missed the calls before, as the
    // one for the first player of two.
    explicit FrameViews(bool whole = false) : whole_(whole) {}
    // A view was asked for: whether on the thread that is in Draw, of the player 3D is drawn for, and for the viewport
    // that is drawn into. Answers whether it is the frame's own. A worker thread's is not, and touches nothing here.
    bool Asked(bool drawing, bool player, bool viewport) {
        if (!drawing) return false;
        ours_ |= player && viewport;
        another_ |= !player && viewport;
        elsewhere_ |= player && !viewport;
        return player && viewport;
    }
    // The player's view for the viewport was worked out, with a perspective or without.
    void WorkedOut(bool perspective) { (perspective ? right_ : flat_) = true; }

    bool Whole() const { return whole_; }
    bool Elsewhere() const { return elsewhere_; }
    // The game draws another player in place of that one.
    bool Replaced() const { return whole_ && another_ && !ours_; }
    Scene Result() const { return right_ ? Scene::Right : flat_ || elsewhere_ ? Scene::Wrong : Scene::None; }

private:
    bool whole_, ours_ = false, another_ = false, elsewhere_ = false, right_ = false, flat_ = false;
};

// Whether the game's frames are drawn in 3D: once a flat frame has shown that the view of its scene comes through
// the function that was taken for CalcSceneView, and until the scene has come out wrong in a run of frames in 3D.
class Trust {
public:
    // LookAgain is LetGo for a function that no right scene came through.
    enum class Step { Flat, Stereo, LetGo, LookAgain };

    // What to do with the next frame. `taken` is whether there is such a function, and `gone` that its player is not
    // the game's any more. LetGo and LookAgain come again until nothing is taken.
    Step Next(bool wanted, bool taken, bool gone, std::uint64_t now);
    // A function was taken, of which nothing is known yet.
    void Taken(std::uint64_t now);
    bool Draws() const { return draws_; }
    // The scene of a frame that went by flat while !Draws().
    void Flat(Scene scene, std::uint64_t now);
    // The scene of a frame in 3D. Whether that was the last one for now.
    bool Stereo(Scene scene, std::uint64_t now);

private:
    // Frames in 3D with a wrong scene, in a row but for those with none: at first, and once that has happened.
    static constexpr int kRun = 120, kShortRun = 12;
    // How long it is flat after a short run, though the flat frames are right. Each time is twice the one before, up to
    // what a player who has closed such a map or scope may be left without 3D for.
    static constexpr std::uint64_t kRestMs = 10000, kLongestRestMs = 30000;
    // Flat frames without a right scene, and for how long, before another function is looked for.
    static constexpr int kFlats = 10;
    static constexpr std::uint64_t kFlatMs = 2000;
    bool draws_ = false;
    int run_ = kRun, wrong_ = 0, flats_ = 0;
    std::uint64_t rest_ = kRestMs, restsUntil_ = 0, flatSince_ = 0;
};

// A scene that is drawn in 3D though the frame went by without what should have come of it: no view was worked out where
// one should have been. Only the renderer shows that there was a scene, by asking for the frame's picture, and it does so
// after the frame was handed to it. So it is known when the frame's slot comes round again.
template <std::size_t N>
class UnseenScenes {
public:
    // Any thread: the renderer asks for the picture of the frame in `slot`. Whether for the first time in that frame.
    bool Asked(std::size_t slot) { return !asked_[slot].exchange(true, std::memory_order_relaxed); }
    // Game thread: `slot` is for a new frame. Whether the last one in it had such a scene.
    bool Reuse(std::size_t slot) {
        const bool asked = asked_[slot].exchange(false, std::memory_order_relaxed);
        return std::exchange(without_[slot], false) && asked;
    }
    // Game thread: the frame in `slot` was handed to the renderer, `without` what should have come of a scene.
    void Drawn(std::size_t slot, bool without) { without_[slot] = without; }

private:
    std::array<std::atomic<bool>, N> asked_{};
    std::array<bool, N> without_{};
};

// The game's frames as they go by, each in 3D in one of N slots or flat.
template <std::size_t N>
class Frames {
public:
    // What a frame that was drawn says of those to come.
    enum class After {
        Nothing,
        Right,   // it was flat, and its scene as 3D needs it
        Missed,  // it was flat, and its scene wrong
        Stops,   // it was the last one in 3D for now
    };

    // Before a frame: what to do with it. `live` is whether the player that a function is taken for is still there.
    Trust::Step Next(bool wanted, bool taken, bool live, std::uint64_t now) {
        gone_ = taken && (replaced_ || !live);
        return trust_.Next(wanted, taken, gone_, now);
    }
    // That LetGo was for a player who is not the game's any more.
    bool Gone() const { return gone_; }
    void Taken(std::uint64_t now) {
        replaced_ = false;
        trust_.Taken(now);
    }
    bool Draws() const { return trust_.Draws(); }
    // The frame is to be in 3D in `slot`. Whether it is flat after all, as too many had a scene whose view was not seen.
    bool Unseen(std::size_t slot, std::uint64_t now) { return unseen_.Reuse(slot) && trust_.Stereo(Scene::Wrong, now); }
    // Any thread: the renderer asks for the picture of the frame in `slot`. Whether for the first time in that frame.
    bool Asked(std::size_t slot) { return unseen_.Asked(slot); }
    // The frame was drawn, in 3D in `slot` or flat.
    After Drawn(const FrameViews& views, std::optional<std::size_t> slot, std::uint64_t now) {
        if (!views.Whole()) return After::Nothing;
        replaced_ = views.Replaced();
        const Scene scene = views.Result();
        if (slot) {
            unseen_.Drawn(*slot, scene == Scene::None);
            return trust_.Stereo(scene, now) ? After::Stops : After::Nothing;
        }
        if (trust_.Draws()) return After::Nothing;
        trust_.Flat(scene, now);
        return scene == Scene::Right ? After::Right : scene == Scene::Wrong ? After::Missed : After::Nothing;
    }

private:
    Trust trust_;
    UnseenScenes<N> unseen_;
    bool gone_ = false, replaced_ = false;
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
    // Any thread: what the detour calls for it, which is the function, or the way round a detour in its own code.
    std::uintptr_t Call(std::size_t detour) const {
        const std::uintptr_t round = Round(detour);
        return round ? round : Of(detour);
    }
    // Game thread: 0 for one that has no such detour.
    std::uintptr_t Round(std::size_t detour) const { return round_[detour].load(std::memory_order_acquire); }
    void SetRound(std::size_t detour, std::uintptr_t round) { round_[detour].store(round, std::memory_order_release); }

private:
    std::array<std::atomic<std::uintptr_t>, N> of_{}, round_{};
};

// Of two vtables of which the first is a class made from the second's: the second's function in `slot`, where the first has
// one of its own there, or 0.
inline std::uintptr_t Overridden(std::span<const std::uintptr_t> games, std::span<const std::uintptr_t> engines, std::size_t slot) {
    return slot < games.size() && slot < engines.size() && games[slot] != engines[slot] ? engines[slot] : 0;
}

// Whether the engine's own function works out the player's projection, and not the game's, which gives the next that asks what
// it answered the last. An eye would get the other's. Between two frames for a player who stands inside, the aim would get
// what a mark was laid out by, which goes by the head.
inline bool AsksEngine(bool forEye, bool inside) { return forEye || inside; }

// Where among `words` the one that is `value` lies, where there is just one.
inline std::optional<std::size_t> OnlyAt(std::span<const std::uintptr_t> words, std::uintptr_t value) {
    const auto at = std::ranges::find(words, value);
    if (at == words.end() || std::find(at + 1, words.end(), value) != words.end()) return std::nullopt;
    return static_cast<std::size_t>(at - words.begin());
}

// A pointer in the engine's own memory that is another until it is given back.
class Lent {
public:
    // Not where it is something else than `from` already.
    void Lend(void** held, void* from, void* to) {
        if (*held != from) return;
        *held = to;
        held_ = held, from_ = from, to_ = to;
    }
    // Not where the engine has put another there meanwhile.
    void Return() {
        if (void** const held = std::exchange(held_, nullptr); held && *held == to_) *held = from_;
    }

private:
    void** held_ = nullptr;
    void* from_ = nullptr;
    void* to_ = nullptr;
};

// The functions between the engine's Draw and the first of the player's own that is known by its vtable, outermost first,
// from the functions on the stack from that one outwards. 0 is one of ours, which is where Draw was called. A game's own
// Draw may reach the engine's through others of the game's.
std::vector<std::uintptr_t> UnderDraw(std::span<const std::uintptr_t> outwards, std::uintptr_t enginesDraw);

// Which of the functions that are seen working out a view is taken for CalcSceneView. One that no right scene came
// through is passed over for a while, so that another gets its turn. It is not struck off: a menu or a load has no
// scene for the right one either.
template <std::size_t N>
class Candidates {
public:
    // Whether to take the function of `detour`, which is on the stack now. The longer ago one was given back for
    // showing nothing, the sooner it is taken again.
    bool Takes(std::size_t detour, std::uint64_t now) const {
        const unsigned given = givenBack_[detour];
        if (!given) return true;
        const auto before = std::ranges::count_if(givenBack_, [&](unsigned g) { return g && g < given; });
        return now - since_ >= kPassMs * static_cast<std::uint64_t>(before + 1);
    }
    // It was given back, as no right scene had come through it. Whether to say so, which is once for each.
    bool ShowedNothing(std::size_t detour, std::uint64_t now) {
        givenBack_[detour] = ++count_;
        since_ = now;
        return !std::exchange(told_[detour], true);
    }
    // A right scene came through it.
    void Showed(std::size_t detour) { givenBack_[detour] = 0; }

private:
    static constexpr std::uint64_t kPassMs = 1000;
    std::array<unsigned, N> givenBack_{};  // in which order, or 0
    std::array<bool, N> told_{};
    unsigned count_ = 0;
    std::uint64_t since_ = 0;
};

// Whether the picture that was made for the eyes, `madeFor` a size of the game's, is to be made again: for another
// size, or because the engine threw it away, as it does once the game has put an object of its own where it was kept.
inline bool Outdated(std::array<int, 2> madeFor, std::array<int, 2> size, bool live) { return !live || madeFor != size; }

// Whether that is done at once, as the game is flat until it is. The headset's size is a new one for good, where a window's may
// be one of many while it is dragged. One the engine threw away waits: it may be loading a level.
inline bool AgainAtOnce(bool headset, bool live) { return headset && live; }

// What 3D has the engine make: a second LocalPlayer, and the picture of the eyes, whose outer that player is. The
// engine points at neither, so both live by one empty field of its own that is given the picture. A player with no
// picture there goes with the next garbage collection, so it is not known here before it has one. An engine that says
// itself what the picture's outer is needs a second field, for the player.
class KeptObjects {
public:
    // The player as it was made. Alive() says whether it can be gone since.
    std::uintptr_t Player() const { return player_; }
    bool Alive();
    // Whether to ask the engine for a picture, which has refused one a moment ago otherwise.
    bool Asks(std::uint64_t now) const { return now >= asksAt_; }
    void Refused(std::uint64_t now) { asksAt_ = now + kAgainMs; }
    // A new player's first picture, by the engine's empty field at `field`, and the player by the one at `own` where
    // the picture does not keep it.
    void Keep(std::uintptr_t player, std::uintptr_t field, std::uintptr_t picture, std::uintptr_t own = 0);
    // Another one for the same player, in place of the last.
    void Keep(std::uintptr_t picture);
    bool Any() const { return picture_ != 0; }
    // The fields are emptied, but for what the game has put there itself.
    void LetGo();

private:
    static constexpr std::uint64_t kAgainMs = 1000;
    bool Holds() const { return picture_ && *reinterpret_cast<const std::uintptr_t*>(field_) == picture_; }
    bool HoldsPlayer() const { return !own_ || *reinterpret_cast<const std::uintptr_t*>(own_) == player_; }
    std::uintptr_t player_ = 0, field_ = 0, picture_ = 0, own_ = 0;
    std::uint64_t asksAt_ = 0;
};

// The engine object's field to keep the picture by: the first that the game has and leaves empty, or null. `held`
// says what is in the field of that name, and nothing where there is none.
const char* EmptyEngineField(const std::function<std::optional<std::uintptr_t>(const char*)>& held);

// Takes the object that a call has just added to an engine's array at `array` out of it again, and answers it. 0 when
// the array, which had `before` in it, does not have exactly one more.
std::uintptr_t TakeAdded(std::uintptr_t array, std::int32_t before);

// An engine object as it is before a call that lays the screen out for two players.
class AsItWas {
public:
    AsItWas(std::uintptr_t object, std::size_t size);
    // Puts back the words that have changed since and answers their offsets. One that holds an address, before or after,
    // stays as it is: what was there may be gone.
    std::vector<std::size_t> PutBack();

private:
    std::uintptr_t object_;
    std::vector<std::uint64_t> words_;
};

// Whether the engine has something of 3D's, for the line in the log that it has its own back.
class Given {
public:
    void Something() { given_ = true; }
    // All of it was taken back. Whether that is 3D going off: while it is `wanted`, it is flat for a while, which has a
    // line of its own.
    bool Off(bool wanted) { return std::exchange(given_, false) && !wanted; }

private:
    bool given_ = false;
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

// A place that is looked for in each frame's views until it was the same one in a few of them in a row, or in none of many:
// a menu's may not have it where the game's do.
class SamePlace {
public:
    enum class Now { Looking, Found, GivenUp };
    bool Looks() const { return same_ < kSame && looks_ < kLooks; }
    std::optional<std::size_t> At() const { return same_ == kSame ? std::optional(at_) : std::nullopt; }
    // Whether it has been looked for in vain for long enough to do without for now.
    bool Late() const { return !At() && looks_ >= kLate; }
    // What a look found, while it Looks.
    Now Look(std::optional<std::size_t> found) {
        same_ = !found ? 0 : same_ > 0 && *found == at_ ? same_ + 1 : 1;
        at_ = found.value_or(0);
        ++looks_;
        return same_ == kSame ? Now::Found : looks_ == kLooks ? Now::GivenUp : Now::Looking;
    }

private:
    static constexpr int kSame = 8, kLooks = 1200, kLate = 60;
    std::size_t at_ = 0;
    int same_ = 0, looks_ = 0;
};

// The game's functions that called the outermost of `views` on a stack, nearest first and `most` of them. `stack` has the
// function of each frame from the innermost out, and 0 for one that is not the game's. Those do not count: once 3D has drawn, its
// own detour of CalcSceneView stands between that and Draw, and a Draw that was let go must be found again past it.
template <class Views>
std::vector<std::uintptr_t> FunctionsAbove(const std::vector<std::uintptr_t>& stack, const Views& views, std::size_t most) {
    std::vector<std::uintptr_t> above;
    const auto outermost = std::find_if(stack.rbegin(), stack.rend(), [&](std::uintptr_t function) { return views.count(function) != 0; });
    if (outermost == stack.rend()) return above;
    for (auto frame = outermost.base(); frame != stack.end() && above.size() < most; ++frame)
        if (*frame) above.push_back(*frame);
    return above;
}

// Which of those is Draw: the nearest that has a place among the viewport client's virtual functions. Once one has drawn
// both eyes only its place will do, as a click in a menu asks for a view under the client's other virtual functions, and
// those take other arguments than Draw's.
class DrawChoice {
public:
    // `find` gives a function's place, with the `offset` of the base and the `slot` in its vtable, or none.
    template <class Find>
    auto Nearest(const std::vector<std::uintptr_t>& above, const Find& find)
        -> std::optional<std::pair<std::uintptr_t, typename decltype(find(std::uintptr_t{}))::value_type>> {
        for (const std::uintptr_t function : above) {
            if (not_.count(function)) continue;
            auto found = find(function);
            const std::optional<Place> place = found ? std::optional(Place{found->offset, found->slot}) : std::nullopt;
            if (!place || (proven_ && *proven_ != *place)) {
                not_.insert(function);
                continue;
            }
            taken_ = place;
            return std::pair{function, std::move(*found)};
        }
        return std::nullopt;
    }
    // The one that was last taken drew a frame with both eyes.
    void DrewBothEyes() {
        if (!proven_) proven_ = taken_;
    }

private:
    using Place = std::pair<std::size_t, std::size_t>;
    std::optional<Place> taken_, proven_;
    std::unordered_set<std::uintptr_t> not_;
};

// Whether to log again what may happen over and over: once in a minute, and kMost times in all.
class SaidAgain {
public:
    // It happened. `now` is in milliseconds.
    bool Says(std::uint64_t now) {
        ++times_;
        if (said_ == kMost || (said_ && now - at_ < kMs)) return false;
        ++said_;
        at_ = now;
        return true;
    }
    int Times() const { return times_; }

private:
    static constexpr std::uint64_t kMs = 60000;
    static constexpr int kMost = 20;
    int times_ = 0, said_ = 0;
    std::uint64_t at_ = 0;
};

// When to look for the engine's Draw. 3D does so for as long as it is on, or has something to give back that it takes
// a Draw to do. What follows the head goes without after the first looks.
class DrawLooks {
public:
    // Whether this render call looks.
    bool Next(bool wanted, bool holds) {
        if (std::exchange(wanted_, wanted) != wanted && wanted) looks_.Again();
        return looks_.Next(wanted || holds);
    }
    bool Late() const { return looks_.Late(); }
    // The function that was taken for it draws no views.
    void Missed(bool wanted) { wanted ? looks_.Again() : looks_.Stop(); }
    // It was given back for want of a use.
    void LetGo() { looks_.Again(); }

private:
    Looks looks_;
    bool wanted_ = false;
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
    virtual float Get(const wchar_t* name) = 0;
    // False only where the engine is known to have none of that name.
    virtual bool Has(const wchar_t* name) = 0;
    virtual void Set(const wchar_t* name, float value) = 0;
    // Takes back that the console set it, and closed it to the game's own menus. Newer engines show what those
    // have set meanwhile, and older ones do not know this and do nothing.
    virtual void Unset(const wchar_t* name) = 0;
    // What the game's own menu has it at, where that can be asked.
    virtual std::optional<float> Menu(const wchar_t* name) = 0;
    // Has the engine finish the frames it was handed, before which nothing may be changed. False while it cannot.
    virtual bool Finish() = 0;

protected:
    ~EngineSettings() = default;
};

// An engine setting that does not go with two views a frame, and what it is held at while 3D is on.
struct HeldSetting {
    const wchar_t* name;
    float value;
};

// Eye by eye into two pictures.
inline constexpr HeldSetting kHeldApart[] = {
    // Subnautica 2 (5.7) had a white glow in the right eye alone: what lights its smoke and particles was noise in the
    // second frame of a step for as long as the engine's passes took turns in one piece of memory.
    {L"r.RDG.TransientAllocator", 0},
    // The engine takes the sky's light anew a step in each frame it draws, twelve to a round, so the step that shows is
    // always one eye's. The Outer Worlds (4.27) grew brighter in the left eye alone every sixth picture.
    {L"r.SkyLight.RealTimeReflectionCapture.TimeSlice", 0},
};

// The frames on their way from the game thread to the one that presents them, each presented once and in turn. One
// that never comes to a Present would have every later picture taken for the frame before it, and nothing in the
// pictures tells. So they are counted anew, from none, before the first with a slot after a flat one, and
// whenever one is seen to be out of step.
class SlotsComing {
public:
    // The engine's threads are one frame apart each, so more than this are not on their way when the next is built.
    static constexpr int kOnTheirWay = 4;
    // One for each of those, for the next, and for the one that is being shown, which is not counted any more.
    static constexpr int kSlots = kOnTheirWay + 2;

    // The game thread, before a frame with a slot. If not, the engine has to present all that it was handed, and
    // then StartAgain.
    bool InStep();
    void StartAgain();
    // The game thread: a frame is handed to the renderer, to be drawn into the picture of `slot` or flat.
    void Built(std::optional<int> slot);
    // The renderer's `thread`, which may not be the presenting one and is ahead by one frame then at most: it asks
    // for the picture of `slot`.
    void Asked(int slot, std::uint32_t thread);
    struct Came {
        bool known = false;
        std::optional<int> slot;  // nothing for a flat one
    };
    // In every Present, on `thread`: the frame that is presented. `drawn` is whether it surely has a picture.
    Came Presents(bool drawn, std::uint32_t thread);

private:
    struct Frame {
        std::optional<int> slot;
        bool asked = false;
    };
    std::ptrdiff_t AskedBehindFront() const;
    void Lose();

    std::mutex lock_;
    std::deque<Frame> frames_;  // oldest first
    std::uint32_t builder_ = 0;
    bool inStep_ = false;
};

// What the settings of an engine that cannot be asked are at: what it was last told, and before that what the game's
// menu has them at.
class ToldSettings {
public:
    void Told(std::wstring_view name, float value) { told_[std::wstring(name)] = value; }
    // Throws where neither is known.
    float At(std::wstring_view name, std::optional<float> menu) const;

private:
    std::map<std::wstring, float> told_;
};

class HeldSettings {
public:
    // One that the game sets back often is left to it, unless they are held `always`.
    HeldSettings(EngineSettings& engine, std::span<const HeldSetting> settings, bool always = false)
        : engine_(engine), settings_(settings), always_(always) {}

    // Called again and again while 3D is on: the game may set one back. Whether all were at what they are held at
    // already, and so in every frame that the engine is still drawing.
    bool Hold();
    // Whether all are given back. False while the engine cannot be asked, and then it is to be called again.
    bool GiveBack();
    bool Any() const { return !held_.empty(); }

    // An older engine does not open a setting to the game's menu again once the console has set it. Whether there are
    // such, and to be called now and then while none are held: what the menu is changed to since is set for it.
    bool Follows() const { return held_.empty() && !closed_.empty(); }
    void Follow();

private:
    struct Held {
        const HeldSetting* setting;
        float was;         // what the game has it at
        bool byConsole;    // where its own menus do not reach it
        int times;
    };
    struct Closed {
        const HeldSetting* setting;
        float menu;        // as it was last seen, or last set here
    };
    void Close(const HeldSetting& s);

    EngineSettings& engine_;
    const std::span<const HeldSetting> settings_;
    const bool always_;
    std::vector<Held> held_;
    std::vector<Closed> closed_;
};

// Puts each of `entries`, vtable entries that were pointed at `ours`, back to `original`, and answers those that
// still point at `ours`: until there are none, a call may come through them. One that holds something else by now
// is another program's and is left alone. `say` is told what could not be written.
std::vector<std::uintptr_t> PutEntriesBack(const std::vector<std::uintptr_t>& entries, std::uintptr_t ours, std::uintptr_t original, const std::string& what,
                                           const std::function<void(const std::string&)>& say);

}  // namespace uht::eyes
