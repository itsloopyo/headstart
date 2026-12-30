// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

// Everything the Gamebryo backend reads or hooks, found in the 32-bit game
// image with no per-build address: native console command descriptors, MSVC
// and NetImmerse RTTI, named settings and strings, and the shape of the code
// around them, decoded with HDE32. A candidate that is not the only one, or a
// shape that does not hold, fails discovery with what was looked for.
// After fallout-new-vegas-headtracking src/runtime_discovery.cpp, which proved
// it on the Steam (2011-07-01) and Game Pass (2016-01-21) New Vegas images.
// Fallout 3's Steam image (2021-05-21) is a recompile of the same engine with
// SSE floats and inlined getters, so where its code takes another shape the
// recipe looks for both, and only one candidate may match either.
namespace uht::gamebryo {

// Absolute addresses in the running image.
struct Addresses {
    std::uint32_t timeDateStamp = 0;
    std::uint32_t sizeOfImage = 0;
    std::uint32_t checkSum = 0;
    std::uintptr_t playerBase = 0;
    std::uintptr_t sceneGraphBase = 0;
    std::uintptr_t interfaceManager = 0;
    std::uintptr_t calcCullingPlanes = 0;
    std::uintptr_t tileSetFloatValue = 0;
    std::uintptr_t consoleOpen = 0;
    std::uintptr_t menuVisibility = 0;
    std::uintptr_t fovSetting = 0;
    std::uintptr_t hudMainMenu = 0;
    std::uintptr_t tesWorld = 0;
    std::uintptr_t castRay = 0;
    // New Vegas's cast takes a bool after the ray (always true, ret 8);
    // Fallout 3's recompile folded it away (ret 4).
    bool castRayTakesFlag = true;
    std::uintptr_t gameMain = 0;
    std::uintptr_t renderAccumulator = 0;
    std::uintptr_t setupSkyGeometry = 0;
    std::uintptr_t currentRenderPass = 0;
    std::uintptr_t currentAccumulator = 0;
    std::uintptr_t setCameraFov = 0;
    std::uintptr_t updateCameraProjection = 0;
    std::uintptr_t updateFirstPerson = 0;
    std::uintptr_t aimPick = 0;
    // The step of the game's main object that draws a frame, for 3D and VR. 0 where it was not found, for noRenderFrame.
    std::uintptr_t renderFrame = 0;
    // The two ways that the step has to draw the world, where the game's own frame calls them itself and the step is no more
    // than one of the callers (Fallout 3). 0 where it is the only one.
    std::array<std::uintptr_t, 2> renderWays{};
    // The renderer, and the function that ends its frame where that is one drawn into a texture. Found with renderFrame.
    std::uintptr_t renderer = 0;
    std::uintptr_t endFrame = 0;
    // The three calls with which the game's loop decides, once a frame and before it draws, which rooms and bounded groups of
    // objects the world camera sees: all of them are forgotten (the world, true, true), then the occluders are tested (the
    // scene, the camera) and then the rooms and groups (the world, the camera). 0 where they were not found, for noSeenRooms.
    std::uintptr_t forgetSeen = 0;
    std::uintptr_t seeOccluders = 0;
    std::uintptr_t seeRooms = 0;
    // The absolute operand of each load in the aim pick that reads the
    // SceneGraph global only to take its camera next (Fallout 3: three; New
    // Vegas: none).
    std::vector<std::uintptr_t> aimPickSceneLoads;
};

// Member offsets and engine constants.
struct Layout {
    // The camera's point of view (IsPC1stPerson's byte), and the byte after
    // it that says the third-person body is the one shown.
    std::uint32_t playerThirdPerson = 0;
    std::uint32_t playerThirdPersonBody = 0;
    // The player's third-person 3D: the node at +renderStateNode of the
    // object at +playerRenderState.
    std::uint32_t playerRenderState = 0;
    std::uint32_t renderStateNode = 0;
    std::uint32_t playerCombat = 0;
    std::uint32_t sceneCamera = 0;
    std::uint32_t cameraTransform = 0;
    std::uint32_t cameraPosition = 0;
    std::uint32_t cameraFrustum = 0;
    std::uint32_t uiMode = 0;
    std::uint32_t uiGameplayMode = 0;
    std::uint32_t tileVisible = 0;
    std::uint32_t accumulatorCamera = 0;
    std::uint32_t mainWeaponCamera = 0;
    std::uint32_t hudCrosshair = 0;
    // Fallout 3's HUD shows the crosshair tile while bit hudCrosshairFlag is
    // set in the HUD's shown flags (+hudShownFlags) and in its mask
    // (+hudFlagMask, which bCrossHair:GamePlay sets): set in play and while
    // aiming, clear while aiming through a scope. New Vegas leaves these 0;
    // its HUD shows no crosshair while the player aims.
    std::uint32_t hudShownFlags = 0;
    std::uint32_t hudFlagMask = 0;
    std::uint32_t hudCrosshairFlag = 0;
    // The HUD's byte that says a weapon's scope is over the screen. 0 where it was not found.
    std::uint32_t hudScope = 0;
    // The renderer's frame: 0 for none, 1 for one drawn to the screen and 2 for one drawn into a texture.
    std::uint32_t rendererFrame = 0;
    std::uint32_t playerFirstPersonRoot = 0;
    std::uint32_t nodeLocalPosition = 0;
    std::uint32_t playerCell = 0;
    std::uint32_t playerProcess = 0;
    std::uint32_t processAds = 0;
    std::uint32_t processController = 0;
    std::uint32_t controllerPhantom = 0;
    std::uint32_t phantomObject = 0;
    std::uint32_t objectFilter = 0;
    std::uint32_t layerCamera = 0;
    std::uint32_t layerAim = 0;
    std::uint32_t raySize = 0;
    std::uint32_t rayStart = 0;
    std::uint32_t rayEnd = 0;
    std::uint32_t rayFilter = 0;
    std::uint32_t rayFraction = 0;
    std::uint32_t rayShapeKey = 0;
    std::uint32_t rayRootShapeKey = 0;
    float worldToHavok = 0;
    std::uint32_t collisionGroupMask = 0;
    std::uint32_t nodeParent = 0;
    std::uint32_t nodeWorldScale = 0;
    // A Setting's value: the member the INI reader stores GetPrivateProfileIntA's answer in.
    std::uint32_t settingValue = 0;
    // NiObjectNET's name, a pooled C string: what its viewer strings print as m_kName.
    std::uint32_t objectName = 0;
    // NiNode's children: the array's pointer, and the 16-bit count of its
    // slots that NiNode's own loops over its children run to.
    std::uint32_t nodeChildren = 0;
    std::uint32_t nodeChildCount = 0;
    // NiFrustum's extent (left, right, top, bottom, near, far, then the
    // orthographic flag), as NiFrustum's viewer string reads it.
    std::uint32_t frustumBytes = 0;
    // NiFrustumPlanes' side planes, from the left one on: the first plane the
    // plane builder stores after it tests the frustum's orthographic flag.
    std::uint32_t sidePlanes = 0;
    // The bytes the game allocates for an NiCamera.
    std::uint32_t cameraSize = 0;
};

// What a game's profile asks discovery to find besides the engine's own
// anchors: the float setting the zoom compensates against, and the menus its
// gates name, by RTTI class.
struct Request {
    std::string fovSetting;
    std::vector<std::string> menus;
    bool head = false;
};

struct Bindings {
    Addresses addr{};
    Layout layout{};
    // Menu type id of each requested menu class.
    std::map<std::string, std::uint32_t> menus;
    std::vector<std::uint32_t> playerVtables;
    std::uint32_t sceneVtable = 0;
    std::uint32_t cameraVtable = 0;
    std::uint32_t hudVtable = 0;
    std::uint32_t processVtable = 0;
    std::vector<std::uint32_t> tileVtables;
    std::vector<std::uint32_t> nodeVtables;
    std::vector<std::uint32_t> geometryVtables;
    std::uint32_t skyVtable = 0;
    std::uint32_t accumulatorVtable = 0;
    std::uint32_t rigTranslationCaller = 0;
    std::string noRenderFrame;
    std::string noSeenRooms;
};

// Discovery over a copy of the mapped image (`size` is SizeOfImage) loaded at
// `imageBase`. False with `why` set, and `out` cleared, when anything it needs
// is missing or ambiguous.
bool Discover(const std::uint8_t* mappedImage, std::size_t size, std::uint32_t imageBase, const Request& request,
              Bindings& out, std::string& why);

}  // namespace uht::gamebryo
