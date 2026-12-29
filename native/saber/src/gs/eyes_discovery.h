// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo
#pragma once

#include <array>
#include <string>

#include "sun.h"
#include "x64/image.h"

// What 3D and VR need of the gs engine (RoadCraft), found like the camera is: from strings, shapes of code and what the
// functions do to their arguments.
namespace uht::saber::gs {

// The engine draws a frame from a list of views. One function draws any of them, and leaves work out for those that only
// fill a small picture in the cab or the HUD.
struct EyesCode {
    // The game's side: MakeView(list, camera, flags, ...) adds a view, and the player's is made with these flags, by the
    // call that returns here. Views begin 8 bytes into the list.
    unsigned makeView = 0, playerViewReturn = 0, playerViewFlags = 0;
    unsigned listCount = 0;  // in the list
    // How many slots its views were given. A slot is a view's place among what is made ready for the game's full views.
    unsigned listSlots = 0;
    // In a view: the 16 bytes that it is known by from frame to frame, the first four of them its slot.
    unsigned viewName = 0;
    // BuildFrame(scene, list) makes the player's view with that call, and has the first in the list go on from what it keeps of
    // the last frame's in the scene, from `kept` to the byte `hasKept` that says it does.
    unsigned buildFrame = 0;
    unsigned kept = 0, hasKept = 0;
    unsigned cameraCallbacks = 0;  // global: how many are called with the camera first, an int
    // From here on it adds the small pictures, and jumps to the second where there are to be none.
    unsigned smallPictures = 0, noSmallPictures = 0;

    // The render thread's side: DrawView(renderer, options, index).
    unsigned drawScene = 0, drawView = 0;
    unsigned frame = 0;                               // global: the frame being drawn, a pointer
    unsigned views = 0, viewCount = 0, viewSize = 0;  // in the frame
    // ToScreen(picture, view, bool): the last step of the player's view.
    unsigned toScreen = 0;
    // The seconds that everything drawn moves on by in a frame, a float.
    unsigned timeStep = 0;
    // BeginNext(renderer, wait, aside): has the graphics card work out which instances the next frame shows, once a frame. A view
    // asks for it at several places, and it is done at the first where the game has the next frame ready. It is not done in a
    // view without the player's flag, nor while both bytes of nextHeld are set, nor again once the byte at nextBegun in the
    // renderer is. Told to wait, it first calls AwaitNext(nextWaiter, nextReady, false).
    unsigned beginNext = 0, nextBegun = 0, awaitNext = 0, nextWaiter = 0, nextReady = 0;
    std::array<unsigned, 2> nextHeld{};
    // Where CopiesAside(), the graphics card copies what moves for the next frame on a queue of its own, once the commands have
    // been told that what is drawn from it is done: Tell(commands, {doneName, its length or -1}, doneMode), of which `tell` is
    // the place in their virtual table and the mode how they are handed over. A view tells them so with the player's flag alone.
    unsigned copiesAside = 0, doneName = 0, tell = 0, doneMode = 0;
    // Moves the bounced light on by a frame.
    unsigned stepLight = 0;
    // Whether what is simulated on the graphics card moves on, a bool.
    unsigned simulates = 0;
    // MeasureShadows(shadows, view, depth) has the graphics card measure how much of the sun's shadows the picture shows, and
    // the next frame's are cut to it. It keeps one measure for all views, on a buffer of the game's own picture's size, for as
    // many cascades as the view's sun has. A view that no sun was put to yet has -1 of them, which the shader counts up to.
    unsigned measureShadows = 0;
    unsigned cascades = 0, measured = 0;  // in the shadows: how many are being measured, a byte, and were, an int

    // ReadyLights(shadows, view, ...) makes the lights ready that cast shadows in a view of the list.
    unsigned readyLights = 0;
    eyes::SunShape sun;

    // At the end of a view FileResults(device) empties the table of how much of each light a view shows, whose marks of which entries
    // are in use are last, and has AddResult(table, light and view, count) put in what the graphics card has counted for this one.
    unsigned fileResults = 0, addResult = 0;
    unsigned results = 0, resultMarks = 0;  // global, a pointer

    // HudIsEarly(settings): whether the HUD is drawn by another thread from the middle of the player's view on. If not, it is
    // drawn once the views of the frame are.
    unsigned hudIsEarly = 0;

    // CreateNamed(all, {name, its length}, ...) answers the picture that has the name already, or makes it. The pictures of a set are
    // named for what they are and their size, by the two calls that return to namedReturns.
    unsigned createNamed = 0;
    std::array<unsigned, 2> namedReturns{};

    // Smoothing(settings): which of its ways of smoothing edges the engine uses, 0 for its own and the others each an
    // upscaler's. Drawing calls it with the global straight before the call.
    unsigned smoothing = 0, settings = 0;

    // Reset(device, ...) fits the back buffers to the window, on the thread that draws. When how edges are smoothed and whether
    // frames are made in between is not what the device has noted down, it lets the swap chain go and makes another.
    unsigned reset = 0;

    // For smoothing, BuildFrame moves what a view shows by a part of a pixel: Sequence(frame, 0 across or 1 down) less a half, over
    // the size that the world is drawn at. The view has it in pixels.
    unsigned sequence = 0, moved = 0;             // in the list that BuildFrame fills: its first view's, two floats
    unsigned drawnSize = 0, shownSize = 0;        // in the device, two ints each: the world's, and that of the picture an upscaler makes of it

    // The engine's pictures: one row of them for each size that views are drawn at.
    unsigned pictures = 0;  // global, a pointer
    unsigned rows = 0, rowCount = 0, row = 0, rowSize = 0;
    unsigned addRow = 0;     // AddRow(pictures, width, height)
    unsigned enlarges = 0;   // in a row: whether some of its pictures are of another size, which follows, a bool and two ints
    unsigned removeRow = 0;  // RemoveRow(pictures, width, height): the first of that size after the game's own, and the last one takes its place

    // Beside its views' pictures the engine keeps buffers with a cell for each few pixels: some for the game's own size, and some
    // for a view of another, which SizeCells(cells, width, height) switches to and OwnCells(cells) back from. Those for another
    // size are what `cells` has from cellSize to cellsOn, where the size comes first and the switch last.
    unsigned cells = 0, sizeCells = 0, ownCells = 0, cellSize = 0, cellsOn = 0;
    // Has the renderer use the tiles, by which it sorts the lights, of the size that the pictures in use now are of.
    unsigned sizeTiles = 0;
    // What a view is finished with is one of its row's pictures: TakePicture(pictures, finish, 0) goes into `finishes` in the
    // renderer, and GivePicture(pictures, picture) takes it back.
    unsigned takePicture = 0, givePicture = 0, finishes = 0, finish = 0;
    // The rows' pictures are in one table, which its count follows: a byte in each entry that is set while it is taken, and its
    // pictures from `held` on. GivePicture goes on for ever with one that is not taken.
    unsigned table = 0, entrySize = 0, held = 0;

    // Some of a row's pictures are kept for the next frame. Clouds and fog are drawn a part at a time, and a global object has those of
    // the last view of all: four pointers at cloudsFrom, and which are which and of what frame up to cloudsTo.
    unsigned clouds = 0, cloudsFrom = 0, cloudsTo = 0;
    // The rest are kept for each place in the list of views. DrawView finds what the view had a frame ago at `last` in the
    // renderer and leaves what it is to have next at `next`: pointers, as many as go in between.
    unsigned last = 0, next = 0;

    // The Direct3D 12 commands being recorded.
    unsigned context = 0;     // global, a pointer
    unsigned transition = 0;  // Transition(picture, context, state, -1, -1, -1, true, true)
    unsigned commands = 0;    // Commands(context, queue)
    unsigned queues = 0, queueDepth = 0;  // in the context: the queues in use, a stack
    unsigned barriers = 0;                // in the context: those not yet recorded, for each queue
    unsigned barrierContext = 0;          // in the context: the one whose commands they go with
    unsigned native = 0;                  // in a picture: its ID3D12Resource
    unsigned device = 0;                  // global, a pointer
    unsigned backBuffers = 0, backBuffer = 0;  // in the device: pictures, and which of them is drawn on

    std::string error;
};

// All or nothing: false leaves `result` empty but for `error`.
bool DiscoverEyes(x64::ImageView image, EyesCode& result);

}  // namespace uht::saber::gs
