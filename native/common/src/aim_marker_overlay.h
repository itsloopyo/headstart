// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <optional>

#include <cameraunlock/camera/lean_line_sweep.h>

#include "aim_marker.h"
#include "view_types.h"

struct IDirect3DDevice9;
struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11Texture2D;
struct ID3D12CommandQueue;
struct ID3D12Device;
struct ID3D12Resource;
struct ID3D12CommandList;
struct IDXGISwapChain;

// The free look aim marker, core's mark (cameraunlock/rendering/aim_marker.h
// DrawAimMark), drawn over the frame on core's Direct3D 9, 11 or 12 overlay.
// Link uht_common_marker, which delay-loads the Direct3D DLLs; MinHook must be
// initialised before the first call.
namespace uht::view {

enum class Renderer { D3D9, D3D11, D3D12, Other };

// Once, before the first PublishAimMarker, by a backend the engine tells which
// renderer it draws with. `name` is the renderer as the game named it, for the
// log. A backend that does not call it gets the renderer of the swap chain the
// game presents, watched on one Present the first time a marker is wanted; a
// Direct3D 9 game presents no DXGI swap chain, so its backend has to name it.
// Direct3D 9's overlay goes in at once, so its Present hook is there for
// ReadD3D9Frames from the start.
void StartAimMarker(Renderer renderer, const char* name);

// `watch` is called in every Present on the thread that presents, before the
// marker is drawn, from the first Present after the overlay is in. The overlay
// goes in now, for the renderer StartAimMarker named or else the one a Present
// shows, so a backend that times its frame by Present has it before any marker
// is wanted. Once per process.
void WatchPresents(void (*watch)());

// The marker as this frame would have it: `x` and `y` are shares of the picture from its top left.
struct Mark {
    bool shown = false;
    float x = 0, y = 0;
    float opacity = 0;
};

// Direct3D 11 only: `compose` is called in every Present, before the marker is drawn, with the
// picture about to be shown, which it may draw over. It answers whether it drew the marker itself.
// The overlay goes in now, as for WatchPresents. Once per process.
using ComposeD3D11 = bool (*)(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* screen, const Mark& mark);
void ComposeD3D11Frames(ComposeD3D11 compose);

// The same for a game on Direct3D 9, whose picture is the back buffer of `device`.
using ComposeD3D9 = bool (*)(IDirect3DDevice9* device, const Mark& mark);
void ComposeD3D9Frames(ComposeD3D9 compose);

// The same for a game on Direct3D 12. `queue` is the one its swap chain presents on, and `screen` is in
// the PRESENT state, in which it is to be left. A backend that cannot say which renderer the game draws
// with asks for both.
using ComposeD3D12 = bool (*)(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Resource* screen, const Mark& mark);
void ComposeD3D12Frames(ComposeD3D12 compose);

// Direct3D 12 only, from inside `compose`: what the overlay's own hooks see besides. `submitted` gets the
// command lists of every submission before they go to `queue`, on the thread that submits, and
// `presented` the back buffer the next frame is drawn into, in the PRESENT state, after each Present of
// the game's swap chain, with the queue that one presents through: Direct3D takes the device away for a
// back buffer that is written to on any other. A swap chain made anew may have another queue than the last,
// as frame generation brings its own, and `queue` is null until it is known. Null for nobody, and then
// nothing of it is left in a submission or a Present.
struct Follow12 {
    void (*submitted)(ID3D12CommandQueue* queue, UINT count, ID3D12CommandList* const* lists);
    void (*presented)(ID3D12Resource* next, ID3D12CommandQueue* queue);
};
void FollowD3D12(const Follow12* follow);

// Direct3D 12 only, on the thread that presents, before a game throws its swap chain away for another on the same window: Direct3D
// refuses that one while anything holds a back buffer of the first, and the overlay holds them all. The next Present takes them
// up again. A game that only resizes its back buffers needs no such call.
void LetGoOfBackBuffers();

// On the thread that presents: from `on` until it is off, no frame waits for the monitor, whatever vsync the game
// asks for. On Direct3D 9, where each that is shown would, those that come too soon for it are left out
// (monitor_pace.h). The game's own setting stays as it is: Unity builds its swap chain anew each time that changes.
// The overlay goes in now, as for WatchPresents, and until it is in the game waits, so it is to be called each frame.
void PresentUnsynced(bool on);

// For a Direct3D 9 backend with a hook of its own on Present, beside which the overlay's cannot go in: the overlay stays out,
// and the backend asks LeavesOut9 before it passes on a Present of the game's. Before anything else of this file is used.
void OwnPresents9();
// Whether that frame is to be left out, as PresentUnsynced has it.
bool LeavesOut9(IDirect3DDevice9* device);

// The renderer the overlay was chosen for; nothing before it is known. Any thread.
std::optional<Renderer> OverlayRenderer();

// Shows a swap chain that is not the game's from inside `compose`. Every swap chain of a process
// presents through the hooked Present, which would draw the overlay on this one as well.
HRESULT PresentOurOwn(IDXGISwapChain* swap);

// Direct3D 9 only: `read` is called with the IDirect3DDevice9 in the overlay's
// Present after the marker is drawn and before the frame is shown, so a dev
// capture shares the one Present hook a process can have.
void ReadD3D9Frames(void (*read)(void* device));

// Once a frame: where the clean aim lands in the drawn view, NDC with x right
// and y up, and the opacity from PoseApplier::MarkerOpacity(). Not visible, or
// opacity 0, draws nothing. The overlay installs on the first frame with a
// marker to draw.
void PublishAimMarker(bool visible, float ndcX, float ndcY, float opacity);

// The same from the clean and the drawn rotation, for a backend that knows the
// field of view along one axis only: the other comes from the back buffer.
void PublishAimMarker(float opacity, const Rot& clean, const Rot& drawn, const marker::Lens& lens);

// The same with the point the clean aim hits, seen from the eye the frame is
// drawn from, so a lean moves the marker as it moves the shot across the view.
// With no point (nothing hit, no cast) it is the call above.
void PublishAimMarker(float opacity, const Rot& clean, const Rot& drawn, const marker::Lens& lens, const Vec3& drawnEye,
                      const std::optional<Vec3>& point);

// The backend's line cast along the clean aim, in shared cm. Core's
// LineCastFn contract has it skip the player's own body; one that does not (a
// profile that names no object to skip) puts the marker on the player.
// The lean's line casts are one where the backend has them.
struct AimCast {
    cameraunlock::camera::LineCastFn cast = nullptr;
    void* context = nullptr;
};

// The renderer is known and its overlay is in, so a published marker is drawn.
// Until then nothing is drawn, and a cast for the marker would be wasted.
bool AimMarkerDraws();

// The overlay has gone in or given up, so AimMarkerDraws() no longer changes.
bool AimMarkerSettled();

// What the clean aim from `cleanEye` along `clean` hits within kAimCastCm;
// nothing when it hits nothing there or the cast cannot run. Call it only
// while a marker is wanted (opacity above 0) and AimMarkerDraws(): it casts
// every time.
constexpr double kAimCastCm = 10000;
std::optional<Vec3> CastAim(const AimCast& aim, const Vec3& cleanEye, const Rot& clean);

}  // namespace uht::view
