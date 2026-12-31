# VR

HeadStart can put you inside a game with a VR headset, or show the game on a big screen in front of you.
Turn on **VR headset** at the top left of the window, next to Auto head tracking.
On Linux, connect your headset and run the Windows version of the game through Proton.
HeadStart starts its OpenXR helper in the game's Proton session. You don't need to change
the game's launch options or install a separate helper.

It's for the games that work in 3D: some of those made with Unity, with Unreal Engine 3, 4 and 5 or with Valve's Source engine, and
Euro Truck Simulator 2, American Truck Simulator, SnowRunner, Skyrim Special Edition, Fallout 4, Fallout 3, Fallout: New Vegas, Resident Evil 2, Resident Evil 7, Kingdom Come: Deliverance II, Titanfall 2 and Cyberpunk 2077. While VR is on, the Games page lists only the games known to work in it, with a button to show the others. If you have
VR show games on a screen, those are the ones known to work in 3D. A game's page
in HeadStart says when VR is on and doesn't work in that game.

Minecraft: Java Edition has VR in version 26.4, while the game draws with Vulkan: in its Video Settings, set
**Graphics API** to **Prefer Vulkan** and restart the game. If it draws with OpenGL, or is version 26.1, 26.2 or
26.3, it stays on the monitor with its ordinary picture, head tracking goes on, and the game's page says why.

Once you have turned VR on for the first time, **Home** or **Ctrl+Shift+V** jumps between VR and flat while
you play one of those games. You can pick another key in Settings, under **VR headset**. If the game uses Home
itself, that still happens too.

If the headset stops answering or shows nothing, turn VR off and on again to have HeadStart start over with
it.

## Inside the game

You stand where the game's camera is and look around by moving your head. HeadStart talks to the headset
through OpenXR, so your headset's software has to be this PC's OpenXR runtime. Virtual Desktop and SteamVR
both have a setting for that.

Connect the headset to this PC and put it on, then start a game. Settings tells you what HeadStart is
waiting for. Your headset software sets the centre. Use its recenter control to change where straight
ahead is. HeadStart's recenter key only affects the webcam.

- Your head comes from the headset, so you don't need a tracker. A webcam stops while you are inside a
  game and starts again afterwards.
- With a level horizon and a HeadStart aim mark, the view starts turning when you aim 15 degrees to
  either side of straight ahead. Change that with **Aim before turning** under **VR headset** in Settings, from
  0 (the view always turns with your aim) to 60 degrees. The view always turns by the time your aim is
  15 degrees inside either side of the headset's field of view, so a high setting may make no difference.
  Aim up and down with the mouse or controller and look up and down with your head.
  Looking around leaves your aim where you put it. Movement still follows the game's controls.
- If a game feels as if your eyes are at chest height, turn up **Raise my view** under **VR headset** in Settings. It
  puts your eyes up to 30 cm above where the game has its camera, and you can change it while you play. Your aim stays
  where it is, so what you hold looks lower the higher you set this. A low ceiling stops your view in games where
  it stops you leaning into walls. Truck, rally and racing games leave it out. In a game where you walk and
  also drive, such as Pacific Drive, it counts in the vehicle too, so turn it down there if you're too close to the roof.
  Project Zomboid's head tracking mod has to be new enough to know the setting. With an older one your eyes stay where they are.
- The aim mark matches the depth of the target when the game reports a hit. It moves closer
  immediately and eases back over 100 milliseconds. With no hit it settles at 100 metres.
  It fades below half a metre and disappears at 20 centimetres. In games that can only
  check for level geometry, the mark can appear behind a character.
- The HUD spans about 70 degrees across when you're centered. You can glance at its corners
  before it follows you as you turn further away.
- When the game shows a Windows cursor over its window, HeadStart also draws it in the headset.
- On Direct3D 11 and 12, and in Minecraft, HeadStart shows the left eye's view in the game window on the monitor.
- Menus are on a screen in front of you. While the game loads or is minimised, you see its last picture.
- When your headset's software has said for five seconds that the headset is off your head or shows
  something else, the game goes back to the monitor. It's in the headset again as soon as you are.
- While several players share the screen in a Unity game, you see that screen in front of you, flat.
- A game that can't put you inside it yet is shown in 3D on a screen in front of you. Depth, Pop-out and
  HUD depth, under **3D display** in Settings, are for that screen too. HeadStart doesn't read your head for these
  games here: use another tracker, or the SteamVR screen.

In some Unreal Engine 4 and 5 games, a part of the HUD is still wrong from the inside:

- A mark the HUD puts over something in the world may not line up with it, where the game works out the mark's
  place in a way of its own.
- The game's own crosshair may stay on the screen in front of you. The mark in the world is where you aim.

## On a screen (SteamVR, Windows only)

Pick this as the **Headset view** in Settings to have every game on a screen. It needs SteamVR. Start
SteamVR and put the headset on, then start a game. Settings tells you what HeadStart is waiting for. The
screen sits in front of SteamVR's seated position. Use SteamVR to reset that position.
While the game loads or is minimised, its last picture stays on the screen.

With **Follow the headset** on, HeadStart also reads your head movement from SteamVR, so you don't need
another tracker. A webcam stops while the headset shows a game and starts again afterwards. If another
tracker is sending to HeadStart, the head movement comes from that one until it has been quiet for ten
seconds.

## VR and 3D together

The **VR headset** and **3D display** switches don't depend on each other. With both on, your 3D display shows the game in 3D
whenever you aren't inside it, so you can take the headset off and carry on at the display.

## What it costs

The game is drawn twice, so it runs slower. How much depends on the game and your graphics card. If it's
too slow, turn down the game's own graphics settings. Inside a game you can also lower
**Resolution** in Settings, under **VR headset**: it's in percent of the width and height your headset asks for, so a
lower one is faster and softer. HeadStart makes it as large as your headset asks for with AMD's FSR 1,
which keeps more of its detail. **Automatic resolution** is on until you turn it off: HeadStart lowers the
resolution when your graphics card can't keep up with the headset, down to 80%, and raises it again when it can. It leaves Project Zomboid at 100%: for a lower resolution there,
turn it off and set **Resolution** yourself. It's drawn twice for as long as VR is on, whether or
not you wear the headset, so turn VR off when you play on your monitor.

VR turns off the same effects as 3D does, and has the same limits: see [3d.md](3d.md#what-it-costs). While
you're inside a Unity game it also turns off the vignette, lens distortion, colour fringes, depth of field
and film grain it knows, which are drawn for a flat picture, and URP's Panini projection. In an Unreal Engine
4 or 5 game it's the vignette, colour fringes, lens flares and dirt, film grain, motion blur and depth of
field, and in most of them the shafts of light around the sun. An Unreal Engine 3 game keeps all of these.
A Source game loses its motion blur, and SnowRunner its motion blur, vignette, depth of field, film grain and lens flares. Resident Evil 2, Resident Evil 3 and Resident Evil 7 lose their
motion blur, depth of field, lens flares, colour fringes, film grain and lens distortion. In all three ray tracing is off as well while VR is on.
Kingdom Come: Deliverance II and Cyberpunk 2077 lose the same as SnowRunner and their colour fringes. Cyberpunk 2077 also loses the haze in its air in a headset whose screens are set at an angle to each other.
In Portal the arm behind the gun isn't drawn: the game has no texture for it, and a flat
screen never shows it. In Titanfall 2 a scope magnifies nothing in VR.

Once VR has been on in an Unreal Engine 4 or 5 game, a frame limit or a post processing quality you change in the
game's own menu may do nothing, or not all it should, until you restart the game.

In `settings.toml` these are under `[vr]`.
