# Settings and files

The **Settings** page has the defaults for all your games. Each game's page has its own settings, and
those win.

**Closing the window** leaves HeadStart in the tray, so your games keep their head tracking.
Right-click the tray icon for quick controls, or pick Exit to quit. If you'd rather the close button
quit, turn off **Keep running in the tray when I close the window**.

**Updates** install by themselves the next time HeadStart starts. You can turn that off with
**Auto update**, at the top left of the window. See [updates.md](updates.md).

**The box at the top left of the window** has a few things you can change without opening Settings:

- **Auto inject** turns head tracking on when you switch to a supported game, however you started it.
- **Auto webcam** starts the webcam when a game needs it. See [trackers.md](trackers.md).
- **3D** draws games for a 3D display or 3D glasses. See [3d.md](3d.md).
- **VR** shows games in a VR headset. See [vr.md](vr.md).
- **Auto update** installs new versions of HeadStart by itself. See [updates.md](updates.md).
- **Start with Windows** (on Linux, **Start with Linux**) starts HeadStart in the system tray when you
  sign in.
- **Recenter key** is the key that recenters the webcam or a VR headset. It works
  whichever app is in front, except on a Linux Wayland desktop, where it works only while an X or
  XWayland window is in front.
- **Input port** is the port your tracker sends to.
- **Output port** sends the webcam's tracking to another app. Leave it empty to use the webcam in
  HeadStart.
- **Curves** chooses whose response curves player 1's trackers other than the webcam use: the tracker's
  own, or HeadStart's. See [trackers.md](trackers.md).
- If you have more than one webcam, you can pick which one to use.

## Where things are kept

| What | Where |
|---|---|
| Defaults for every game | `%AppData%\CameraUnlock\Defaults.ini` |
| One game's settings | `%AppData%\com.cameraunlock.desktop\games\<exe name>.ini` |
| HeadStart's own settings | `%AppData%\com.cameraunlock.desktop\settings.toml` |
| A game's log | `%LocalAppData%\com.cameraunlock.desktop\logs\<exe name>.log` |
| The webcam's log | `%LocalAppData%\com.cameraunlock.desktop\logs\webcam.log` |
