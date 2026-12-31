// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d12.h>

#include <array>
#include <cstdint>

#include "unity_vr.h"

// A Unity game's frames for a player who stands inside it with a headset on, from its main thread to HeadStart's
// app. Used by both Unity backends (IL2CPP and Mono). One for the process, and the main thread's where nothing
// else is said.
namespace uht::unity::vr_frames {

struct Hooks {
    // On the render thread before the first picture for a headset is drawn: the 3D presenter puts what it draws in
    // the same block, and has to be done with it.
    void (*standAside)() = nullptr;
    // Direct3D 12, before the first frame: has the overlay call Present12 with each frame it draws over.
    void (*compose12)() = nullptr;
};
// `bridgeOn` is what the pictures of a game on Direct3D 9 are carried to.
void Begin(const Hooks& hooks, D3D_DRIVER_TYPE bridgeOn = D3D_DRIVER_TYPE_HARDWARE);

// `texture` is any of the game's, for the Direct3D device it is on. Then how its UI writes, as stereo::HudLayer has it.
// Throws std::runtime_error when it is not Direct3D 9's, 11's or 12's.
void Start(IUnknown* texture, bool linear, bool alphaSquared);
bool Direct3D12();

struct Seen {
    std::int64_t id;
    std::int32_t width, height;  // of one eye's picture
    // From where the player's eyes are with no lean, which is `raise` metres above the place they stand.
    Vector3 head;
    float raise;
};
// 1 with VR up and the newest View taken in, 0 with VR down, -1 once something has failed for good. `next` waits
// for one that no picture was drawn from yet. `centred` has each eye look at the middle of its picture, which then
// shows more than the headset does. The HUD's panel is where the last View of the frame before has it: a game's scripts
// lay the HUD out before the first Look of a frame.
int Look(bool next, bool centred, Seen* seen);
// How many metres of Seen's raise what is over the player leaves them. All that is here goes by that from then on, and the
// Views to come are taken to be as far short of theirs until the next is said.
void RaisedBy(float metres);

Quaternion Body(const Quaternion& camera, const Vector3& up, bool hasAim);
// Once a frame, before Body: vr::Ground's Turn for the way the player's body faces.
void Stand(std::int64_t ground, const Quaternion& turned);

// EyeInWorld, for an eye of the View that was taken in last.
Placed Place(int eye, const Vector3& from, const Quaternion& level, const Vector3& lean, float scale);
// Column by column, as Unity keeps a matrix.
std::array<float, 16> Projection(int eye, float nearPlane, float farPlane);
// FieldAround, for that eye.
float FieldOfView(int eye, float aspect);
// SightOfHud or SightOfEyes, from where the head is in that View. `aspect` is the shape of the game's own picture.
Sight SightOf(bool hud, const Vector3& from, const Quaternion& level, float scale, float aspect);
// unity::CanvasOnPanel, for the panel in this frame.
OnPanel CanvasOnPanel(const Vector3& eye, const Vector3& from, const Quaternion& level, float scale, float reach, float across);

// The vertical field of view, in degrees, of the picture for the glass the player looks through (vr_glass.h), or 0 where
// there is no glass. Once in each frame that is drawn for the eyes. The rest is as vr::Zoom has it.
float GlassField(float field, bool through, bool aiming, float setting);
// How wide and high that picture is.
int GlassPixels();
// Has the next World show that picture, drawn by the game's own camera, which is turned as `clean` where the eyes were
// placed from and aims at `aim`. On Direct3D 12 it is MakeGlass12's.
void Magnify(IUnknown* picture, const Quaternion& clean, const Vector3& aim);

// For CommandBuffer.IssuePluginEvent or GL.IssuePluginEvent with the ids below, once the frame is drawn.
using EventFn = void(__stdcall*)(int id);
EventFn Events();
// Hands both eyes over, with the HUD that is on the screen, and a mark at `aim` where the game is `aimed`. The
// pictures are upside down, as Unity's textures on Direct3D are. On Direct3D 12 `left` is MakeEyes12's, with the
// right eye beside the left one, and `right` is null.
int World(IUnknown* left, IUnknown* right, bool aimed, const Vector3& aim);
// Hands the screen over as it is.
int Flat();
// No more pictures, until the next one.
int End();

// Direct3D 12: a texture for the game to copy both eyes into, each `width` by `height`, in the format of `like` and on
// its device. It goes with the next one or with FreeEyes12, once no frame on its way uses it.
// Throws std::runtime_error when Direct3D refuses it.
ID3D12Resource* MakeEyes12(ID3D12Resource* like, int width, int height);
void FreeEyes12();
// The same for the picture in the glass, `size` wide and high.
ID3D12Resource* MakeGlass12(ID3D12Resource* like, int size);
void FreeGlass12();

// Pictures for a headset are going out, or on their way. The render thread's to ask.
bool Showing();
// In Present, on the queue the swap chain presents on, with `screen` the back buffer in the PRESENT state. Whether
// the frame is a headset's: 3D leaves it alone.
bool Present12(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen);

}  // namespace uht::unity::vr_frames
