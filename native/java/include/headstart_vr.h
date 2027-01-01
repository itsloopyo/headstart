// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <stddef.h>
#include <stdint.h>

// VR for a Java game's own mod that HeadStart loads as a package: the mod draws the world once from each of the
// player's eyes with OpenGL, and HeadStart shows it in the headset. UniversalHeadTracking.Java.dll exports these
// functions by the names below. The mod has to work without them too: it is started by hand without HeadStart, and by
// HeadStarts from before there was VR for it.
//
// FINDING THEM. The DLL is in the process before the mod's agentmain runs. Ask kernel32's
// GetModuleHandleW(L"UniversalHeadTracking.Java.dll") for it, never LoadLibrary, and GetProcAddress for each name. No
// module, or no HeadStartVr_Version, is a HeadStart without VR for mods. x64 Windows, the platform's own C calling
// convention, which is java.lang.foreign's default. No function but HeadStartVr_Version may be
// linked as `critical`: each can wait, or start something, the first time.
//
// VERSIONS. HeadStartVr_Version answers the newest version the HeadStart that runs has. Each later one keeps every
// function and struct of the ones before it as they are, and adds new functions, so a mod goes on where the answer is at
// least the version it was written for, and leaves VR alone where it is less.
//
// UNITS AND AXES. Metres, radians and OpenGL's axes: x to the right, y up, z back, so the player looks along -z. Turns
// are unit quaternions, x y z w. A pose takes a point from its own space to the space it is given in: p' = turn * p + at.
//
// With a 3D display alone, Show the first flat picture to give HeadStart the window size. Begin then supplies
// a stationary head and off-centre projections at the monitor's refresh rate. Show packs the pictures into the
// window's back buffer before the mod swaps it. This path uses the OpenGL compatibility context of Project Zomboid.
//
// THE ROOM. Its origin is where the player's eyes are when they stand or sit still, and its -z is straight ahead, as the
// player last centred it in the headset. The mod puts the origin at the game character's eyes and turns it with the
// character's body, about the world's up axis alone. The head's pose in it is the whole of head tracking: while
// HeadStartVr_Begin answers HEADSTART_VR_WORLD or HEADSTART_VR_FLAT the mod takes nothing from its UDP tracker.
//
// THREADS. HeadStartVr_Begin is called from one thread, once for each frame. HeadStartVr_Show and HeadStartVr_End are
// called from the thread that has the game's OpenGL context current, which may be another one or the same. The other
// functions can be called from any.
//
// A FRAME
//   1. state = HeadStartVr_Begin(&frame)
//   2. HEADSTART_VR_WORLD, with a world to see: draw the world from both eyes into a texture each, and the HUD alone into a
//      texture that was cleared to 0,0,0,0. Show them with `frame.frame`.
//      HEADSTART_VR_WORLD in a menu or a loading screen, HEADSTART_VR_FLAT or HEADSTART_VR_WAITING: draw the screen as
//      without VR, and Show it with frame 0. HeadStart opens the headset only once a game has a picture, so a mod that
//      shows none while it waits is left waiting.
//      HEADSTART_VR_OFF or HEADSTART_VR_FAILED: draw as without VR, and call HeadStartVr_End.
//   3. Present the game's window as ever. Turn vsync off (swap interval 0) while the state is WORLD or FLAT, and back
//      afterwards, or the headset gets no more frames than the monitor. What the window shows is the mod's choice; the
//      other games show the left eye with the HUD over it.

#ifdef __cplusplus
extern "C" {
#endif

#define HEADSTART_VR_VERSION 1

// What HeadStartVr_Begin and HeadStartVr_State answer.
#define HEADSTART_VR_FAILED (-1)  // no VR in this game until it is started again. The log says why.
#define HEADSTART_VR_OFF 0        // the player has VR off in HeadStart
#define HEADSTART_VR_WAITING 1    // VR is on, and no headset is up yet: only a flat picture can go to it
#define HEADSTART_VR_FLAT 2       // a headset is up, and it is not known yet where the head is: only a flat picture can go to it
#define HEADSTART_VR_WORLD 3      // draw the world for both eyes

// One eye. 44 bytes.
typedef struct HeadStartVrEye {
    // The eye's pose in the head's space. An eye's pose in the room is head * eye:
    //   turn = head_turn * eye.turn;  at = head_turn * eye.at + head_at.
    // A turn of the eye is part of it (some headsets have their screens at an angle). A mod that keeps the head out of a
    // wall moves the head and leaves this as it is.
    float at[3];    // 0
    float turn[4];  // 12
    // The edges of the eye's picture, as distances one metre ahead of the eye: left and down are below 0. They differ
    // from side to side, so the projection is off centre. With near plane n and far plane f, glFrustum's six are
    // left*n, right*n, down*n, up*n, n, f, which is this matrix, column by column as OpenGL and JOML keep it
    // (depth from -1 to 1):
    //   m[0] = 2 / (right - left)                m[5] = 2 / (up - down)
    //   m[8] = (right + left) / (right - left)   m[9] = (up + down) / (up - down)
    //   m[10] = -(f + n) / (f - n)               m[11] = -1
    //   m[14] = -2 * f * n / (f - n)             all others 0
    // The picture must be drawn with exactly these edges.
    float left, right, up, down;  // 28, 32, 36, 40
} HeadStartVrEye;

// What one frame is drawn from. 168 bytes, aligned to 8.
typedef struct HeadStartVrFrame {
    uint64_t frame;           // 0: what HeadStartVr_Show is told. Never 0 with HEADSTART_VR_WORLD, else 0
    // From here on everything is 0 but with HEADSTART_VR_WORLD.
    uint32_t width, height;   // 8, 12: the size to draw each eye at, in pixels. It can change from one frame to the next
    float head_at[3];         // 16: the head's pose in the room, head_raise higher than it is
    float head_turn[4];       // 28
    HeadStartVrEye eyes[2];   // 44: the left eye, then the right one
    // The panel the HUD is shown on. It stands in the room, panel_distance from the origin the way -z points once it has
    // been turned by panel_turn, and faces the origin. It is panel_width wide, and as high as the HUD's picture is by its
    // own shape. HUD marks that belong to something in the world go where the line from the head (not from an eye) to that
    // thing goes through the panel.
    float panel_turn[4];      // 132
    float panel_width;        // 148
    float panel_distance;     // 152
    // Free aim: how far the game's aim may turn away from the body, to the left (0 or below) and to the right (0 or
    // above), before the body turns with it. So the player aims with the mouse inside what they see, and the world turns
    // only when the aim has gone as far to a side as the player's setting has it, or comes near the edge of what they see.
    float aim_left, aim_right;  // 156, 160: radians
    // How many metres of head_at's height are the player's own setting to look from higher up, and not where the head is. The
    // world is drawn from head_at as it is. The panel does not go up with it, so the line from the head to a thing goes
    // through a panel that is this much higher in the room than panel_distance and panel_turn say. 0 from a HeadStart from
    // before the setting, and until a HeadStartVr_Show has HEADSTART_VR_READS_RAISE.
    // A mod that keeps the head out of walls stops this part at the ceiling first, and then the rest of head_at from there.
    // What is left of it is then how much higher the panel is.
    float head_raise;         // 164
} HeadStartVrFrame;

// HeadStartVrPictures.flags
#define HEADSTART_VR_AIM 1u  // `aim` is where the game is aimed, and a mark is drawn on it in each eye
// The HUD was drawn with glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA) for the alpha too, over a clear texture, which
// leaves the square of its cover in alpha. Without this flag alpha is the cover itself, as
// glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA) leaves it. Either way the
// colour is times its cover, which both of them do.
#define HEADSTART_VR_HUD_ALPHA_SQUARED 2u
// The mod reads head_raise. Set it in every HeadStartVr_Show, flat pictures too: the player is raised only while the last
// one had it, as a mod that lays its HUD's marks out without head_raise would have them all too high.
#define HEADSTART_VR_READS_RAISE 4u

// What was drawn. 64 bytes, aligned to 8.
//
// The textures are names in the context that is current: GL_TEXTURE_2D, level 0, one sample, 8 bits a colour or more, a
// colour format that can be attached to a framebuffer (no integer one, and one with alpha for the HUD), with the rows as
// OpenGL draws them (the first is the bottom one). At most 8192 pixels each way. The context has OpenGL 3.0 or later.
// They hold what would go to a monitor (gamma-encoded colours). An sRGB format is read as it is stored, so what a shader
// wrote into one with GL_FRAMEBUFFER_SRGB on is right too. They are copied before HeadStartVr_Show returns, as far as
// OpenGL's own order goes, and stay the mod's: it may draw into them or delete them straight afterwards.
typedef struct HeadStartVrPictures {
    uint64_t frame;          // 0: HeadStartVrFrame.frame of the frame the world was drawn from, or 0 for a flat picture
    uint64_t hud_frame;      // 8: the frame whose panel the HUD's marks were laid out by, or 0 for the same as `frame`. For a
                             //     game that lays its HUD out before HeadStartVr_Begin, that is the frame before. Where the
                             //     panel stands is taken from it. A mod that draws many pictures from one frame of a slow
                             //     game names the same one for all of them: the panel is known for the last 128 frames of
                             //     the headset, over a second at 90 Hz. For an older one the oldest still known is taken, and
                             //     for one that was never begun `frame`. The picture is shown all the same. Not read in a
                             //     flat picture
    uint32_t eyes[2];        // 16, 20: the left eye's texture and the right one's. Not read in a flat picture
    uint32_t eye_width;      // 24: the size of each of the two
    uint32_t eye_height;     // 28
    uint32_t screen;         // 32: the HUD over nothing, or in a flat picture the whole screen, whose alpha is not read.
                             //     Always needed: a HUD that is off is a clear texture. Windows' own mouse pointer is
                             //     drawn over it where it is over the game's window, so the mod draws none of its own for it
    uint32_t screen_width;   // 36
    uint32_t screen_height;  // 40
    uint32_t flags;          // 44
    float aim[3];            // 48: with HEADSTART_VR_AIM, what the aim hits, or a point far along it, in the room. The aim
                             //     starts at the room's origin. HeadStart draws the mark at that depth for each eye, eases it
                             //     from one depth to the next and fades it close up. The mod draws no crosshair of its own.
                             //     The mark is worked out from the head's pose as HeadStartVr_Begin gave it. A mod that draws
                             //     from another place, as where a wall holds a lean back, adds to `aim` what takes its own
                             //     head_at to the one it was given (given - drawn), or the mark is off what is aimed at
    float aim_ring;          // 60: a ring round the mark, this many radians out from it, or 0 for none
} HeadStartVrPictures;

// What HeadStartVr_Show answers, or HEADSTART_VR_FAILED.
#define HEADSTART_VR_TAKEN 1
// This one is left out, and nothing is wrong: every picture is still on its way through the graphics card, six frames have
// been begun since its own, or the headset or VR went meanwhile. Carry on with the next HeadStartVr_Begin.
#define HEADSTART_VR_BUSY 0
// What was asked cannot be: a frame that was never begun, no texture, a size of 0, more than one sample, no
// context current. The log says which, once for each. Nothing is shown.
#define HEADSTART_VR_MISUSED (-2)

// Left out where the functions are looked up by name.
#if defined(_WIN32) && !defined(HEADSTART_VR_NO_DECLARATIONS)
#ifdef HEADSTART_VR_BUILD
#define HEADSTART_VR_API __declspec(dllexport)
#else
#define HEADSTART_VR_API __declspec(dllimport)
#endif

// HEADSTART_VR_VERSION of the HeadStart that runs.
HEADSTART_VR_API int32_t HeadStartVr_Version(void);

// What the last HeadStartVr_Begin answered. HEADSTART_VR_OFF before the first. Not a
// question to the headset, so it can be asked as often as one likes.
HEADSTART_VR_API int32_t HeadStartVr_State(void);

// Before the frame is laid out. Reads the player's VR switch and the headset, and fills in `out`, which the caller owns.
// With a headset up it first waits for the headset's next frame, at most 100 ms, and so keeps the headset's pace: a mod
// that has a frame limiter of its own leaves it out while the state is WORLD or FLAT. `out` is where the head will be when
// the frame is seen, so what is drawn has to follow it and not a later one.
// A frame that is begun and never shown is fine: the last picture stays. One that six others were begun after comes
// too late to be shown.
HEADSTART_VR_API int32_t HeadStartVr_Begin(HeadStartVrFrame* out);

// After the last draw into the textures and before the game's window is presented. Answers one of the three above, or
// HEADSTART_VR_FAILED. Every piece of OpenGL state is left as it was, and no GL error of HeadStart's is left. glGetError
// is emptied when a texture is seen for the first time or refused, so a mod that looks for errors of its own does it before.
// The context is the same one every time: for another, call HeadStartVr_End in the old one first. Not between
// glBeginConditionalRender and its end, nor in glBegin.
HEADSTART_VR_API int32_t HeadStartVr_Show(const HeadStartVrPictures* pictures);

// No more pictures: takes the last from the headset and lets go of all that is held on the graphics card. To be called
// whenever the state is OFF or FAILED, and before the OpenGL context is destroyed. Does nothing where nothing is held, so it
// can be called on every frame without VR. HeadStartVr_Show starts again.
HEADSTART_VR_API void HeadStartVr_End(void);

// VR cannot be shown in this game, for `why`: one line of English in UTF-8, without a full stop, that goes on from "the
// player cannot be inside this game: ". HeadStart shows it on the game's page. HeadStartVr_Begin answers
// HEADSTART_VR_FAILED from then on. The first reason is kept.
HEADSTART_VR_API void HeadStartVr_CannotBe(const char* why);
#endif

#ifdef __cplusplus
}
static_assert(sizeof(HeadStartVrEye) == 44 && offsetof(HeadStartVrEye, turn) == 12 && offsetof(HeadStartVrEye, left) == 28);
static_assert(sizeof(HeadStartVrFrame) == 168 && offsetof(HeadStartVrFrame, head_at) == 16 && offsetof(HeadStartVrFrame, eyes) == 44 &&
              offsetof(HeadStartVrFrame, panel_turn) == 132 && offsetof(HeadStartVrFrame, panel_width) == 148 &&
              offsetof(HeadStartVrFrame, aim_left) == 156);
static_assert(sizeof(HeadStartVrPictures) == 64 && offsetof(HeadStartVrPictures, hud_frame) == 8 && offsetof(HeadStartVrPictures, eyes) == 16 && offsetof(HeadStartVrPictures, screen) == 32 &&
              offsetof(HeadStartVrPictures, flags) == 44 && offsetof(HeadStartVrPictures, aim) == 48 && offsetof(HeadStartVrPictures, aim_ring) == 60);
#endif
