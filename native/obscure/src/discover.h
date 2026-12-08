// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "code.h"

// Every address and member offset the backend uses, read from the running
// game's own code and RTTI when the backend starts. Each part is found on its
// own; a part whose search finds nothing, or more than one answer, is left out
// and says why, and only the parts that need it go without.
namespace uht::obscure::found {

// CZoeCamera's members (offsets), as its SetFov and the builds read them.
struct Camera {
    std::uintptr_t fovX = 0, fovY = 0, nearPlane = 0;
    std::uintptr_t eye = 0, right = 0, up = 0, forward = 0;
    std::uintptr_t viewDirty = 0, planesDirty = 0;
    // The projection matrix (4 rows of 4 floats).
    std::uintptr_t projection = 0;
};

// What the head on the game's own camera needs: the level draw, the camera it
// draws through, the game and its players, and the display.
struct Core {
    // Globals holding the CZoeDisplayDX9 and the CGame.
    std::uintptr_t display = 0, game = 0;
    // The static CZoeRenderTM the level is drawn through.
    std::uintptr_t render = 0;
    // CZoeRenderTM::Render, CZoeRender::SetCamera and the return address of
    // its call in CGame::Draw just before the level's Render.
    std::uintptr_t draw = 0, setCamera = 0, levelSetCameraReturn = 0;
    // CZoeCamera's SetFov and its three builds.
    std::uintptr_t setFov = 0, buildView = 0, buildProjection = 0, buildPlanes = 0;
    // CRealPlayer's update and its whole-window tint.
    std::uintptr_t playerUpdate = 0, playerTint = 0;

    // Members (offsets): CZoeRender's display, world and camera; CZoeWorld's
    // camera; CGame's level world and its two CRealPlayers; CRealPlayer's
    // character.
    std::uintptr_t renderDisplay = 0, renderWorld = 0, renderCamera = 0, worldCamera = 0;
    std::uintptr_t levelWorld = 0, players = 0, playerCharacter = 0;
    // CZoeDisplay's vtable offsets for the view and the projection from a camera.
    std::uintptr_t displaySetView = 0, displaySetProjection = 0;
    Camera camera;
};

// The display's own frame: what a split window, the HUD halves and the
// remaster need besides the camera.
struct Screen {
    // CZoeDisplayDX9's Present (a member that presents the device) and its vtable.
    std::uintptr_t present = 0, vtable = 0;
    // Its Direct3D device, 2D width and height (offsets), and the vtable
    // offsets of Begin2D, End2D and Fill.
    std::uintptr_t device = 0, width = 0, height = 0;
    std::uintptr_t begin2D = 0, end2D = 0, fill = 0;
};

// A character's body: its skeleton and bones, and the skinning.
struct Body {
    // CPlayerHuman: its skeleton, position and facing, and SetDirection's
    // vtable offset.
    std::uintptr_t characterSkeleton = 0, position = 0, facing = 0, setDirection = 0;
    // CZoeSkeleton: its world matrix, bone count and bone array; CZoeBone's
    // size, name, parent index, animated matrix, its origin row and skin matrix.
    std::uintptr_t skeletonWorld = 0, boneCount = 0, bones = 0;
    std::uintptr_t boneSize = 0, boneName = 0, boneParent = 0, boneMatrix = 0, boneOrigin = 0, boneSkin = 0;
    // CZoeGeometrySkinMeshDX9: Skin, its destructor and its skeleton member.
    std::uintptr_t skin = 0, meshDestroy = 0, meshSkeleton = 0;
};

// The items players hold: guns and flashlights.
struct Items {
    // The vtables of the five guns and three flashlights.
    std::vector<std::uintptr_t> guns, flashlights;
    // Vtable offsets of an item's direction and muzzle, and a gun's fire.
    std::uintptr_t direction = 0, muzzle = 0, fire = 0;
    // CItWeapon's holder; CPlayerHuman's locked monster and object.
    std::uintptr_t owner = 0, lockedMonster = 0, lockedObject = 0;
};

// A character's aim: CPlayerHuman's next state, and the state the aim button
// asks for.
struct Aim {
    std::uintptr_t state = 0;
    std::uint32_t aiming = 0;
};

// The collision world's segment query and the hits it gives back.
// Room for a hit list, which the game's own constructor fills; discovery
// refuses a constructor that writes past it.
inline constexpr std::size_t kHitListRoom = 0x100;

struct Collision {
    std::uintptr_t world = 0;  // CGame's CNoeWorld (offset)
    std::uintptr_t segment = 0, clear = 0;
    // The hit list's constructor and the two functions that walk it (rewind,
    // and next, which answers the next hit or 0), all __thiscall on the list.
    std::uintptr_t construct = 0, rewind = 0, next = 0;
    std::uintptr_t hitObject = 0, hitPoint = 0, hitNormal = 0, objectCollision = 0, collisionType = 0;
    // The collision types the player's own query passes through.
    std::uint32_t passes[2]{};
};

// The game's input and a player's controller.
struct Input {
    std::uintptr_t input = 0;  // global holding the CHVInputDX9
    // CHVInputDX9's controller list; CHVControlerDX9's type, last poll's
    // result, mouse state and right stick; CRealPlayer's first bound axis and
    // an axis's controller.
    std::uintptr_t controllers = 0, type = 0, polled = 0, mouse = 0, rightX = 0, rightY = 0;
    // The controller list's first node, and a node's controller and the node
    // after it, read off the list's own rewind and next.
    std::uintptr_t firstNode = 0, nodeController = 0, nodeNext = 0;
    // Why the controller list's nodes could not be read; empty when they were.
    // Only the game's mouse is found by walking them.
    std::string nodesWhy;
    std::uintptr_t firstAxis = 0, axisController = 0;
    std::uint32_t keyboard = 0, mouseType = 0, firstPad = 0, lastPad = 0, pollRead = 0;
};

// How the game turns its controllers into a player's actions.
struct Actions {
    // The input's update of every bound axis from its controller (the
    // function a CHVInputDX9 vtable entry points at), its once-a-frame flag
    // and the frame's milliseconds; the keyboard's DirectInput key state on
    // its controller and the input's table of DirectInput keys by the game's
    // key code; an axis's key code, its value (1000 held), this frame's press
    // and release and how long it has been held.
    std::uintptr_t evaluate = 0, evaluated = 0, frameMs = 0, keys = 0, keyTable = 0;
    std::uintptr_t code = 0, value = 0, pressed = 0, released = 0, held = 0;
    // A CRealPlayer's axis for the game's action, aim, change target and
    // change character, and every axis it keeps.
    std::uintptr_t action = 0, aim = 0, target = 0, character = 0;
    std::vector<std::uintptr_t> slots;
};

// A real player's HUD (its draw, and CRealPlayer's member holding it), the
// item labels it draws, and the 2D area's left edge.
struct Hud {
    std::uintptr_t draw = 0, playerHud = 0;
    std::vector<std::uintptr_t> labelDraws;
    std::uintptr_t left = 0;
};

// The display's draw rect and what reads its size for the 3D, and the file open.
struct Wide {
    std::uintptr_t updateRect = 0, fullscreen = 0, keep43 = 0, left = 0, height = 0;
    // CZoeWorld::SetScreen(width, height): every caller passes the display's 2D size.
    std::uintptr_t worldSetScreen = 0;
    // The HUD item world's draw in CGame::Draw and its call's return address.
    std::uintptr_t itemDraw = 0, itemDrawReturn = 0;
    // The display member that saves a screenshot the size of the 2D area.
    std::uintptr_t screenshot = 0;
};
struct Files {
    std::uintptr_t open = 0;
    int readMode = 0;
};

// What a dev build reads besides: the display's SetFog and frame rate, and
// the global holding the game's frame timer with its last frame's length.
struct Dev {
    std::uintptr_t setFog = 0, fps = 0, timer = 0, frameMs = 0;
};

template <class T>
struct Part {
    std::optional<T> value;
    std::string why;  // why it was not found
};

struct Found {
    Core core;
    Part<Screen> screen;
    Part<Body> body;
    Part<Items> items;
    Part<Aim> aim;
    Part<Collision> collision;
    Part<Input> input;
    Part<Actions> actions;
    Part<Hud> hud;
    Part<Wide> wide;
    Part<Files> files;
    Part<Dev> dev;
};

// Everything, from the game's code. Throws when the core is not found.
Found Discover(const code::Code& code);

// The parts one at a time; each throws with what it saw when it does not find one answer.
Core FindCore(const code::Code& code);
Body FindBody(const code::Code& code);
Items FindItems(const code::Code& code);
Aim FindAim(const code::Code& code, const Core& core);
Collision FindCollision(const code::Code& code);
Input FindInput(const code::Code& code);
Actions FindActions(const code::Code& code, const Input& input);
Screen FindScreen(const code::Code& code, const Core& core);
Hud FindHud(const code::Code& code, const Core& core, const Wide& wide);
Wide FindWide(const code::Code& code, const Core& core, const Screen& screen);
Files FindFiles(const code::Code& code);
Dev FindDev(const code::Code& code, const Core& core, const Screen& screen);

// What the backend found, once Install has run. The parts that were not found are empty.
const Found& Get();
void Install(Found found);

// The CGame, 0 before the game has made it.
std::uintptr_t Game();
// Local player `seat`'s CRealPlayer (0 or 1), 0 when there is none.
std::uintptr_t RealPlayer(int seat);

}  // namespace uht::obscure::found
