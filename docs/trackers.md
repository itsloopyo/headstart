# Trackers

HeadStart listens for head tracking on UDP port 4242, in OpenTrack's format. You can use the webcam
tracker that's built in, or any OpenTrack compatible tracker.

## Webcam

A released HeadStart downloads the webcam tracker the first time it starts. See
[updates.md](updates.md#the-webcam-tracker).

Press Start on the Tracker page, look at the screen and keep your head still for a second and a half.
That sets your centre. The recenter key sets it again, whichever app is in front, so it also works
in a game you play through the Output port. On a Linux Wayland desktop, HeadStart only sees the
key while an X or XWayland window is in front.

You can pick the camera, its field of view and how much smoothing you want. HeadStart remembers all
three.

### Auto webcam

With **Auto webcam** on (top left of the window), you don't have to press Start. The webcam comes on
when a game has head tracking on and no other tracker has sent anything for three seconds. It goes
off when you close the last game.

- It uses the camera you picked. If you never picked one, it uses the first one it finds. If yours is
  unplugged, the webcam stays off.
- If you stop the webcam yourself, it stays off until no game has head tracking on.
- It works whether or not Auto inject is on.
- Turning it off stops a webcam it started. Other trackers work just the same either way.

In `settings.toml` it's `auto_start` under `[webcam]`. It's on unless you set it to `false`.

### Using a webcam and another tracker

Two trackers on one port would fight over your view, so the webcam gives way. It stops within about
two seconds of another tracker sending to the same port, and the Tracker page tells you why. With
Auto webcam on, it starts again once the other tracker has been quiet for ten seconds.

If you've set the webcam to send to a different port, to use it in another app, only you can start
it.

### Camera tilt

If your camera looks down at you, turning your head also looks like a tilt. HeadStart measures the
camera's angle when the webcam starts and corrects for it. The measured angle is in the webcam
settings, where you can also turn off **Level by camera tilt** (`camera_tilt` under `[webcam]` in
`settings.toml`).

It takes one reading a second until it has three. Until then, or if the measuring fails, your centre
is used as it is. A failure is written to `webcam.log`.

### If the camera stops sending pictures

After five seconds without a picture, HeadStart closes the camera and opens it again. It tries three
times, then stops with an error. Gaps of two seconds or more, and every retry, are in
`%LocalAppData%\com.cameraunlock.desktop\logs\webcam.log`.

### How it works

The tracker is [Headshot](https://github.com/itsloopyo/headshot-runtime), from the `headshot-runtime`
submodule. Its models find your head, read its pose and check there's a face, all on ONNX Runtime.
The tilt model is GeoCalib's. The code around it is in `crates/headstart-webcam`.

On Windows, frames come from Media Foundation as NV12, and only the brightness is used. Headshot
steadies a still head by itself. HeadStart's smoothing setting is an extra filter on top. Each pose is
sent once, as soon as it's ready, so games get them at the camera's frame rate.

## OpenTrack compatible trackers

The Tracker page shows this PC's address and port. From another device, send to that address. From
this PC, send to 127.0.0.1. You can change the port on that page, or with **Input port** at the top
left of the window.

[Headcam](https://headcam.app) is my free app that turns your phone into a tracker. Point it at the
same address and port.

## Split screen

In local split screen, each player can have their own tracker. Player 1 uses the normal port (4242),
player 2 the next one (4243), player 3 the one after that (4244), and so on. The webcam is player 1.
The Tracker page lists players two to eight, with their ports and whether each tracker is live.

It works in:

- Unreal Engine 3, 4 and 5 games, for up to four players
- Left 4 Dead 2
- Portal 2
- ObsCure
- games whose profile has `[players]`

In any other game, only player 1 is tracked.

## More than one game at once

Every open game gets your head tracking. HeadStart is the only thing listening on the tracker port.
It gives each game a free port of its own (`UdpPort` under `[Network]` in that game's options) and
passes the tracking on.

## Mouse look

Games that HeadStart has no backend for can use Mouse look. It turns your head movement into mouse
movement, so your aim moves with your view.

It only works while the game is in front, and pauses while the game shows a mouse cursor (you can turn
that off). Sensitivity and direction are set per game. If you stop it while the game is in front, your
view goes back to where it started.
