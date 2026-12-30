# Trackers

HeadStart listens for head tracking on UDP port 4242, in OpenTrack's format. You can use the webcam
tracker that's built in, or any OpenTrack compatible tracker.

## Webcam

Press Start on the Tracker page, look at the screen and keep your head still for a second and a half.
That sets your centre. The recenter key sets it again, whichever app is in front, so it also works
in a game that gets the webcam's tracking through **Send to port**. On a Linux Wayland desktop, HeadStart only sees the
key while an X or XWayland window is in front.

You can pick the camera, its field of view and how much smoothing you want. HeadStart remembers all
three. Until you set a field of view, HeadStart uses the one the camera's maker lists, if it knows the
camera, or works one out from the picture a few seconds after the webcam starts.

### Auto webcam

With **Auto webcam** on (top left of the window), you don't have to press Start. The webcam comes on
when a game has head tracking on and no other tracker has sent anything for three seconds. It goes
off when you close the last game.

- It uses the camera you picked. If you never picked one, it uses the first one it finds. If yours is
  unplugged, the webcam stays off.
- If you stop the webcam yourself, it stays off until no game has head tracking on.
- It works whether or not Auto head tracking is on.
- Turning it off stops a webcam it started. Other trackers work just the same either way.

In `settings.toml` it's `auto_start` under `[webcam]`. It's on unless you set it to `false`.

### Using a webcam and another tracker

Two trackers on one port would fight over your view, so the webcam gives way. It stops within about
two seconds of another tracker sending to the same port, and the Tracker page tells you why. With
Auto webcam on, it starts again once the other tracker has been quiet for ten seconds.

If you've set the webcam to send to a different port, to use it in another app, only you can start
it.

### Camera tilt

If your camera looks down at you, leaning toward the screen also looks like moving down. HeadStart
measures the camera's angle and corrects for it, when the webcam starts and again each time you
recenter, in case you've moved the camera. The measured angle is in the webcam settings, where you
can also turn off **Level by camera tilt** (`camera_tilt` under `[webcam]` in `settings.toml`). With
it off, the field of view isn't worked out from the picture either.

It takes one reading a second until it has three. After a recenter, your centre keeps its last
correction until then, or if the measuring fails. When the webcam starts, it's used uncorrected until
then. A failure is written to `webcam.log`.

### Webcam passthrough

**Webcam passthrough** on the Tracker page lets other apps show your webcam while HeadStart uses it,
as a camera called HeadStart Camera. The [README](../README.md#use-your-webcam-in-obs-too) says how to
use it and what it needs. In `settings.toml` it's `share` under `[webcam]`, and it's off unless you set
it to `true`.

The first time you turn it on, HeadStart sets the camera up as administrator or root:

- On Windows, it puts `HeadstartCamera.dll` in `C:\Program Files\HeadStart Camera` and registers it under
  `HKEY_LOCAL_MACHINE\SOFTWARE\Classes\CLSID`. Windows' own camera service loads it. The camera itself
  is only there while HeadStart's webcam runs.
- On Linux, it writes `/etc/modprobe.d/zz-headstart-camera.conf` and
  `/etc/modules-load.d/headstart-camera.conf`, loads `v4l2loopback` and makes a device of its own. It
  makes one for OBS's virtual camera too, ahead of its own, as OBS uses the first one it finds. A
  device that's already there is left as it is. If you have options of your own for `v4l2loopback`
  under `/etc/modprobe.d`, HeadStart doesn't write its files, and you set the camera up again after
  each restart.

Frames go straight from HeadStart to the camera in memory, and only while another app is showing it.
Nothing is written to disk. If the other app is slower than the camera, it misses frames, and the
tracking goes on as before. On Linux, HeadStart sends a black picture while its webcam is stopped, in the
size of the webcam last shared, so an app that was open first has your picture once the webcam starts.
That size is in `shared-camera.json`, beside `settings.toml`. `webcam.log` says when the camera
is ready, when another app shows it and why sharing failed. On Linux, `headstart.log` has that for the
black picture.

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

**Tracking response**, under Advanced on the Tracker page, sets how far the game goes for how far your
head went, one axis at a time: a sensitivity, and a curve that can speed up or slow down away from the
centre, the same both ways or each way its own. For the webcam
it is the last thing done to a pose before it is sent, after the smoothing, so games, the head at the
top of the window and mouse look all get the shaped pose.
The presets (Even, Cockpit, Look behind) set the curves of all six axes at once and leave the
sensitivities, and the two reset buttons put one axis or all of them back to as tracked.
Shaped yaw and roll stop at 180 degrees, and pitch at straight up or down.

**Curves**, at the left of the window, chooses whose curves player 1's other trackers use: Headcam,
OpenTrack or any other OpenTrack compatible tracker. The webcam always uses HeadStart's.

- **Tracker**, the default, passes the tracker's poses to the games as they arrive.
- **HeadStart** puts each pose through Tracking response, with the same curves and sensitivities for
  every tracker. A tracker that has curves of its own applies them before HeadStart gets the pose, so
  leave those even, or the two add up. The same goes for the webcam's own poses if you send them to
  another app that sends them back to HeadStart: they come back shaped, so choose **Tracker**. Tracker
  smoothing comes after the response here.

In `settings.toml`, HeadStart's curves are `response = true` under `[tracker]`. The curve and the rules
for editing it are headshot-runtime's (`headshot::response`).

## OpenTrack compatible trackers

The Tracker page shows this PC's address and port. From another device, send to that address. From
this PC, send to 127.0.0.1. You can change the port on that page, or with **Listen on port** at the top
left of the window.

[Headcam](https://headcam.app) is my free app that turns your phone into a tracker. The Tracker page
shows a QR code for it: in Headcam, open the **Connection** settings, tap **Scan QR Code** and point the
phone at the code. That fills in this PC's address and port. You can also type them in yourself.

The code holds a link, `headcam://<address>?tracking=<port>`.

### Another program is using the port

Only one program can have the port. HeadStart looks when it opens, and if something else has it, a warning
shows at the top of every page. On Windows it names the program. Close it and the warning goes by itself. If
you need it open, change **Listen on port** at the left of the window, then set your tracker to the same port.

A game with its own head tracking mod can have the port too. There's no warning for that unless a game with
HeadStart's head tracking on needs the port.

### Nothing arrives from my phone

Check that the phone is on the same network as your PC, and that it sends to the address and port on the
Tracker page. If it is, look at the firewall. Only other devices go through it: a tracker on the same
PC isn't affected.

**On Windows**, HeadStart checks this for you when it opens. If Windows Firewall could keep your phone out, a
warning shows at the top of every page. **Don't show this again** turns that off, and a
switch in Settings turns it back on. The Tracker page still says so when nothing has arrived for a few seconds. **Allow through firewall** asks for an administrator's
permission, then adds a rule called **HeadStart head tracking**. It lets HeadStart receive UDP on any port, so you
can change the port later without doing this again. If you once said no when Windows asked about
HeadStart, the UDP blocks Windows made then are taken out. A rule someone made by hand stays, and the page
tells you its name. Uninstalling HeadStart removes its own rule.

HeadStart only looks at Windows Firewall. If you use another firewall, let HeadStart through there.

**On Linux**, HeadStart doesn't check or change the firewall. If you have one on, open the ports yourself.
These commands open player 1's port and the seven after it, for split screen:

```sh
sudo ufw allow 4242:4249/udp                                                             # ufw
sudo firewall-cmd --permanent --add-port=4242-4249/udp && sudo firewall-cmd --reload     # firewalld
```

If you change the port in HeadStart, open the new one the same way.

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
