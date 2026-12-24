# VR

HeadStart can put you inside a game with a VR headset, or show the game on a big screen in front of you.
Turn on **VR** at the top left of the window, next to Auto inject. It works on Windows only.

It's for the games that work in 3D: some of those made with Unity or with Unreal Engine 4 and 5. While VR is
on, the Games page lists only the games known to work in it, with a button to show the others. If you have
VR show games on a screen, those are the ones known to work in 3D. A game's page
in HeadStart says when VR is on and doesn't work in that game.

Once you have turned VR on for the first time, **Home** or **Ctrl+Shift+V** jumps between VR and flat while
you play one of those games. You can pick another key in Settings, under **VR**. If the game uses Home
itself, that still happens too.

If the headset stops answering or shows nothing, turn VR off and on again to have HeadStart start over with
it.

## Inside the game

You stand where the game's camera is and look around by moving your head. HeadStart talks to the headset
through OpenXR, so your headset's software has to be this PC's OpenXR runtime. Virtual Desktop and SteamVR
both have a setting for that.

Connect the headset to this PC and put it on, then start a game. Settings tells you what HeadStart is
waiting for. The direction you face when the game comes up is straight ahead. Press the recenter key to
make it the one you face now.

- Your head comes from the headset, so you don't need a tracker. A webcam stops while you are inside a
  game and starts again afterwards.
- You still aim with the mouse or the controller, and a mark in the world shows where.
- Menus are on a screen in front of you. While the game loads or is minimised, you see its last picture.
- When your headset's software has said for five seconds that the headset is off your head or shows
  something else, the game goes back to the monitor. It's in the headset again as soon as you are.
- While several players share the screen in a Unity game, you see that screen in front of you, flat.
- A game that can't put you inside it yet is shown in 3D on a screen in front of you. Depth, Pop-out and
  HUD depth, under **3D** in Settings, are for that screen too. HeadStart doesn't read your head for these
  games here: use another tracker, or the SteamVR screen.

In Unreal Engine 4 and 5 games, some of the HUD is still wrong from the inside:

- Marks the HUD puts over things in the world, such as the distance to your next goal in RoboCop: Rogue
  City, are on the screen in front of you with the rest of the HUD. They don't line up with what they mark.
- In a few games you see two crosshairs. The mark in the world is where you aim. The game's own crosshair
  stays on that screen, and you can ignore it. The games are Dead Island 2, High on Life, The Vanishing of
  Ethan Carter Redux, Tiny Tina's Wonderlands, and the Definitive Editions of Grand Theft Auto III, Vice
  City and San Andreas. In The Ascent it's the pointer you aim the mouse with.

## On a screen (SteamVR)

Pick this as the **Headset view** in Settings to have every game on a screen. It needs SteamVR. Start
SteamVR and put the headset on, then start a game. Settings tells you what HeadStart is waiting for. The
screen stands where you were looking when it appeared. Press the recenter key to put it in front of you
again. If SteamVR saw the headset lying off your head when the screen appeared, the screen also moves in
front of you once, a few seconds after you put the headset on. While the game loads or is minimised, its
last picture stays on the screen.

With **Follow the headset** on, HeadStart also reads your head movement from SteamVR, so you don't need
another tracker. A webcam stops while the headset shows a game and starts again afterwards. If another
tracker is sending to HeadStart, the head movement comes from that one until it has been quiet for ten
seconds.

## VR and 3D together

The VR and 3D switches don't depend on each other. With both on, your 3D display shows the game in 3D
whenever you aren't inside it, so you can take the headset off and carry on at the display.

## What it costs

The game is drawn twice, so it runs slower. How much depends on the game and your graphics card. If it's
too slow, turn down the game's own graphics settings. It's drawn twice for as long as VR is on, whether or
not you wear the headset, so turn VR off when you play on your monitor.

VR turns off the same effects as 3D does, and has the same limits: see [3d.md](3d.md#what-it-costs). While
you're inside a Unity game it also turns off the vignette, lens distortion, colour fringes, depth of field
and film grain it knows, which are drawn for a flat picture, and URP's Panini projection. In an Unreal Engine
4 or 5 game it's the vignette, colour fringes, lens flares and dirt, film grain, motion blur and depth of
field.

In `settings.toml` these are under `[vr]`.
