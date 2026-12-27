// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/re_engine/scene.h>

#include "aim_marker.h"
#include "profile.h"
#include "rt/rt.h"
#include "view_types.h"

// The game's reticle and its world markers, drawn by its GUI for the clean
// view, put where they belong in the view drawn along the head. The reticle's
// node goes to where the clean aim lands, and reticle panels and the GUIs drawn
// beside it move by how far it lands from the centre; the node that parents every marker is turned and moved
// as the picture is. After resident-evil-requiem-headtracking
// src/camera/gui_compensation.cpp.
namespace uht::re {

#ifdef UHT_DEV_INPUT
namespace dev {
// The dev console's switch for the lens mapping, to set the old placement
// beside the new one in one session.
bool LensMapOff();
void SetLensMapOff(bool off);
// Logs the lens strength and one mapped point at the next BeginRendering.
void ProbeLens();
}  // namespace dev
#endif

// One frame's views, in the shared frame.
struct HudFrame {
    // The game's camera, which the markers are placed from, and the view drawn.
    Rot clean, drawn;
    Vec3 drawnEye;
    // What the shot's line hits; nothing when the cast hit nothing.
    std::optional<Vec3> aimPoint;
    // The via.Camera the frame is drawn from.
    void* camera = nullptr;
    // The tangent of half the vertical field of view the frame is drawn at.
    double tanHalfVertical = 0;
    // The way the shot goes, which the reticle follows to the horizon when
    // there is no aimPoint: the game's camera's, or the gun's fire line's.
    Rot aim;
    // The player stands inside the game, and has a mark of their own: the reticle goes off the picture.
    bool away = false;
};

class Hud {
public:
    // Finds the GUI methods. Throws naming what is missing.
    Hud(const std::optional<profile::Reticle>& reticle, const std::optional<profile::Markers>& markers, rt::Scene& scene);

    // Places both for `frame`. True when a copy of the game's reticle was
    // placed and shows: its GameObject draws and its node and every node above
    // it are visible. Game thread.
    bool Apply(void* ctx, const HudFrame& frame);
    // Puts both back where the game keeps them, the reticle's node at the canvas
    // centre, the markers' parent at the origin and a view where it rested,
    // once after the last Apply. Game thread.
    void Clear(void* ctx);

private:
    // One GUI and its node.
    struct Element {
        void* component = nullptr;
        const rt::Type* componentType = nullptr;
        void* node = nullptr;
        const rt::Type* nodeType = nullptr;
        bool moved = false;
        // The component whose field holds the GUI, for a group named by one.
        void* owner = nullptr;
        const rt::Type* ownerType = nullptr;
        // Where the GUI's view or the panel rests, for a group with no node name.
        float restX = 0, restY = 0;
        // Where a panel was last put, to tell when the game has set it again.
        float placedX = 0, placedY = 0;
        // A panel under another panel that is moved, so it moves with that one.
        bool nested = false;
    };
    // Every GUI whose GameObject is named `gui`, or that a component of type
    // `owner` holds in its field at `guiField`, each with its one node named
    // `nodeName`, or its view when there is no name. A game can draw several
    // copies of one GUI (Requiem keeps ten Gui_ui2010), and each is moved alike.
    // A panel group is every panel an `owner` holds at `guiField`; its element's
    // component and node are both the panel.
    struct Group {
        std::string gui;
        std::string nodeName;
        bool markers = false;
        const rt::Type* owner = nullptr;
        int guiField = -1;
        // What the field must hold: via.gui.GUI, or for a panel group the field's type.
        const rt::Type* held = nullptr;
        bool panel = false;
        // A GUI drawn beside the reticle ([reticle] beside), moved as a view
        // group is but not the reticle itself.
        bool beside = false;
        // Searches in a row that found no GUI of a beside group's name; -1
        // once that has been said.
        int unfound = 0;
        std::vector<Element> found;
        bool saidNodes = false;
        bool saidCanvas = false;
        bool saidShows = false;
        bool saidRest = false;
    };

    // Calls `f` on each reticle group, then on the markers' group.
    template <class F>
    void EachGroup(F&& f) {
        for (Group& g : reticles_) f(g);
        if (markers_) f(*markers_);
    }

    void Find(void* ctx);
    // The System.String naming a component's GameObject, or null.
    void* Name(void* ctx, void* component) const;
    // The System.String naming a GUI node, or null.
    void* NodeName(void* ctx, void* node) const;
    bool Canvas(void* ctx, const Group& g, const Element& e, float& w, float& h) const;
    // The via.gui.View at the top of a panel's parents, or null.
    void* RootView(void* ctx, void* node) const;
    // Whether `ancestor` is among `node`'s parents.
    bool Under(void* ctx, void* node, void* ancestor) const;
    // Marks each panel that sits under another found panel.
    void Nest(void* ctx);
    // False when the node does not read as a via.gui.TransformObject.
    bool Place(void* ctx, const Group& g, const Element& e, float x, float y, float rollDeg) const;
    // Puts one element back as Clear does, when it was moved and its node lives.
    void PutBack(void* ctx, const Group& g, Element& e) const;
    // What `owner` holds in g's field when it is a g.held, or null when it holds
    // none or does not read.
    void* HeldBy(const Group& g, void* owner) const;
    // The GUI's via.gui.View, or null.
    void* View(void* ctx, void* component) const;
    // The node a group moves in `component`: its view, or its one node named
    // g.nodeName. Null when there is none, or more than one by that name.
    std::optional<Element> NodeIn(void* ctx, Group& g, void* component);
    bool Position(void* ctx, void* node, float& x, float& y) const;
    void* FindObjects(void* ctx, void* component);
    enum class Showing { No, Yes, Unread };
    Showing Shows(void* ctx, const Group& g, const Element& e) const;
    // Puts one copy of the reticle, on a canvas `w` by `h`, where the aim
    // lands, and sets `shows` when it shows there. False when it was not placed.
    bool PlaceReticle(void* ctx, Group& g, Element& e, const HudFrame& f, float w, float h, bool& shows) const;
    // Turns and moves the markers' parent as the picture is. False when it was not placed.
    bool PlaceMarkers(void* ctx, const Group& g, const Element& e, const HudFrame& f, float w, float h) const;

    using Getter = void* (*)(void* ctx, void* self);
    using Find1 = void* (*)(void* ctx, void* self, void* arg);
    using SizeGetter = void* (*)(void* out, void* ctx, void* self);
    using Vec3Setter = void (*)(void* ctx, void* self, const float* value);
    using BoolGetter = bool (*)(void* ctx, void* self);

    rt::Scene* scene_;
    std::vector<Group> reticles_;
    std::optional<Group> markers_;
    const rt::Type* guiType_ = nullptr;
    const rt::Type* viewType_ = nullptr;
    const rt::Type* playObjectType_ = nullptr;
    const rt::Type* transformObjectType_ = nullptr;
    Getter getView_ = nullptr;
    Getter objectName_ = nullptr;
    Find1 findObjects_ = nullptr;
    SizeGetter screenSize_ = nullptr;
    Vec3Setter setPosition_ = nullptr;
    Vec3Setter setRotation_ = nullptr;
    SizeGetter getPosition_ = nullptr;
    BoolGetter visible_ = nullptr;
    Getter parent_ = nullptr;
    BoolGetter draws_ = nullptr;
    Getter nodeName_ = nullptr;
    // via.Size's w and h, from the start of the value get_ScreenSize writes.
    int sizeW_ = -1, sizeH_ = -1;
    // RE Engine's lens distortion (via.render.LDRLensDistortion), which bends
    // the picture after it is projected and leaves the GUI alone, for a profile
    // that says its game draws through it ([reticle] lens_distortion). While it
    // is on, and the game's Lens Distortion option is not OFF, the reticle goes
    // where calcProjectedCoord shows the aim, called at BeginRendering with the
    // strength the lens holds then. Null pointers where the profile does not
    // ask or the engine lacks a part: the reticle is then placed by the
    // projection alone.
    using LensMap = void* (*)(void* out, void* ctx, void* self, const float* in);
    const rt::Type* postType_ = nullptr;
    const rt::Type* lensType_ = nullptr;
    Getter getLens_ = nullptr;
    BoolGetter lensEffective_ = nullptr;
    LensMap lensProjected_ = nullptr;
    Find1 getComponent_ = nullptr;
    using FloatGetter = float (*)(void* ctx, void* self);
    using IntGetter = int (*)(void* ctx, void* self);
    using StaticGetter = void* (*)(void* ctx);
    FloatGetter cameraAspect_ = nullptr;
    const rt::Type* configType_ = nullptr;
    StaticGetter renderConfig_ = nullptr;
    IntGetter lensSetting_ = nullptr;
    int lensOff_ = -1;
    // The drawn picture's width over its height, this frame.
    double lensAspect_ = 0;
    // This frame's lens, when it bends the picture; null when it does not.
    void* lens_ = nullptr;
    enum class LensState { Unread, On, Off, Missing };
    LensState lensState_ = LensState::Unread;
    // A lens that flickers between states (a camera that comes and goes) is
    // told about this many times, then no more.
    int lensLogsLeft_ = 16;
    // Sets lens_ from the post process on `camera`'s GameObject.
    void ReadLens(void* ctx, void* camera);
    void SayLens(LensState state, const char* why);
    // `p`, a point on a `w` by `h` canvas where the projection puts it, moved
    // to where the lens shows it.
    view::marker::Pixel Lensed(void* ctx, view::marker::Pixel p, double w, double h) const;
    int framesToSearch_ = 0;
    // A GUI whose node is never found is looked through on every search; how
    // long that took is said once, not every search.
    bool saidFruitlessSearch_ = false;
};

}  // namespace uht::re
