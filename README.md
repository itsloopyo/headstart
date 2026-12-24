# HeadStart

<!-- languages -->
[English](README.md) | [简体中文](docs/readme/README.zh-CN.md) | [Русский](docs/readme/README.ru.md) | [Українська](docs/readme/README.uk.md) | [Español](docs/readme/README.es.md) | [Português (Brasil)](docs/readme/README.pt-BR.md) | [Deutsch](docs/readme/README.de.md) | [Français](docs/readme/README.fr.md) | [日本語](docs/readme/README.ja.md) | [Polski](docs/readme/README.pl.md) | [한국어](docs/readme/README.ko.md) | [Türkçe](docs/readme/README.tr.md) | [繁體中文](docs/readme/README.zh-TW.md) | [ไทย](docs/readme/README.th.md) | [Italiano](docs/readme/README.it.md) | [Čeština](docs/readme/README.cs.md)
<!-- /languages -->

<p align="center"><b>Download HeadStart</b></p>

<p align="center">
<a href="https://headstart.decoupled.cam/download/windows"><img src="assets/download-windows.svg" height="36" alt="Download HeadStart for Windows"></a>
<a href="#linux"><img src="assets/download-linux.svg" height="36" alt="Linux"></a><a href="https://headstart.decoupled.cam/download/deb"><img src="assets/download-deb.svg" height="36" alt="Download HeadStart for Ubuntu, Mint (.deb)"></a><a href="https://headstart.decoupled.cam/download/rpm"><img src="assets/download-rpm.svg" height="36" alt="Download HeadStart for Fedora (.rpm)"></a><a href="https://headstart.decoupled.cam/download/tar"><img src="assets/download-tar.svg" height="36" alt="Download HeadStart for Linux (.tar.gz)"></a>
</p>

<p align="center"><img src="https://raw.githubusercontent.com/itsloopyo/itsloopyo/main/assets/readme-clip.gif" width="600" alt="Portal 2 with head tracking"></p>

Head tracking for PC games. Look around with your head, aim with your mouse or controller.

All you need is a webcam. Open HeadStart, pick one of the [138 supported games](#supported-games) and
start playing. It doesn't change any of your game files.
The exceptions are Euro Truck Simulator 2 and American Truck Simulator: when you start one,
HeadStart puts a small plugin in the game's folder and points the head tracking lines in its
controls files at it. It undoes both after you close the game.

Already have a head tracker? You can use that instead, as long as it's
[OpenTrack](https://github.com/opentrack/opentrack) compatible.

HeadStart runs on Windows, and [on Linux](#linux) for games you play through Proton.

## Getting started

<p align="center"><img src="assets/games-page.jpg" width="800" alt="HeadStart's Games page"></p>

1. [Download HeadStart](https://headstart.decoupled.cam/download/windows) ([Linux](#linux)), install it and open it.
2. On the **Tracker** page, pick **Webcam** and press Start. A green box around your head means it
   can see you. Using another tracker? Set it to send to the address and port shown on that page.
3. Look at the screen and keep your head still for a second or two, so the webcam knows where your
   centre is. You can press Delete to set it again at any time.
4. On the **Games** page, click a game to start it.

You can also start games the way you normally do. Turn on **Auto inject** at the top left of the
window and leave HeadStart in the tray. When you switch to a supported game, it turns head tracking on
for you.

No webcam? My free app, [Headcam](https://headcam.app), turns your phone or tablet into a head tracker.

## What you get

- **Look and aim separately.** Look around with your head while you aim with your mouse or stick as
  usual. The crosshair stays where your shots will land.
- **Lean as well as look around**, without poking your head through walls.
- **Torches follow your head**, and your character's head moves with yours in games that allow it.
- **A first person view in third person games**, with shooter controls where the game allows it.
- **Split screen head tracking**, with a tracker for each player.
- **3D** for 3D displays and 3D glasses, in some games. [Here's how it works](docs/3d.md).
- **VR**: play some games from the inside with a VR headset. [Here's how it works](docs/vr.md).
- **Fixes for older games**, like frame rate unlocks. You can turn each one off.

Not every game has all of these. Check the game's page in HeadStart to see what it has.

## Keys

| Keys | What it does |
|---|---|
| End or Ctrl+Shift+Y | Turn head tracking on or off |
| Delete or Ctrl+Shift+R | Recenter the webcam or a VR headset |
| Home or Ctrl+Shift+V | Jump between VR and flat, once you have turned VR on |
| ScrollLock or Ctrl+Shift+B | Switch first person on or off |
| Insert or Ctrl+Shift+U | Change the aim mode |
| PageUp or Ctrl+Shift+G | Switch between turning and leaning, just turning, or just leaning |
| PageDown or Ctrl+Shift+H | Switch between turning around the world's vertical axis and the camera's own |

You can change them all in HeadStart, and all but the recenter and VR keys for just one game too. If you
use a phone or another tracker, recenter it in its own app.

## Anti-cheat and multiplayer

**Please read this before you play online.**

- **Easy Anti-Cheat and BattlEye:** HeadStart never runs alongside them. Some games can be started
  without their anti-cheat, and HeadStart does that for you.
- **Games that might ban you online:** HeadStart warns you first. Only play those offline or on
  private servers.
- **PunkBuster:** You get a warning before head tracking turns on. Don't join online servers with
  head tracking injected.
- **Euro Truck Simulator 2 and American Truck Simulator:** TruckersMP can ban players who use tools
  that change the game. Never play on TruckersMP with HeadStart's plugin in the game.
- **PvP:** HeadStart tries to turn itself off when it can tell you're in a PvP match, but it
  can't tell in every game, and it does not remove the injected mod.

The full rules are in [docs/anti-cheat.md](docs/anti-cheat.md).

## Supported games

A game update can break head tracking until I fix it. If that happens, tell me on
[Discord](https://discord.gg/8H97rteh3b).

<details>
<summary>All 138 games</summary>

- ABZU
- Alien: Isolation
- Aliens: Colonial Marines
- American Truck Simulator
- Amnesia: The Dark Descent
- Assetto Corsa EVO
- Assetto Corsa Rally
- BioShock 2
- BioShock 2 Remastered
- BioShock Infinite
- BioShock Remastered
- Black & White
- Black Mesa
- Blue Estate
- Blue Prince
- Bully: Scholarship Edition
- Burnout Paradise: The Ultimate Box
- Cyberpunk 2077
- Dead Island 2
- Dead Space (2023)
- Deep Rock Galactic
- Deus Ex: Human Revolution
- Deus Ex: Human Revolution - Director's Cut
- Dishonored
- DOOM (2016)
- DOOM 3
- DOOM 3: BFG Edition
- DOOM Eternal
- Dungeon Defenders
- Dying Light
- Dying Light 2
- Easy Delivery Co
- Eternal Afternoon
- Euro Truck Simulator 2
- F.E.A.R.
- Fallout 3
- Fallout 4
- Fallout: New Vegas
- Far Cry 5
- Far Cry 6
- Firewatch
- Garry's Mod
- Ghostrunner
- Ghostrunner 2
- Gone Home
- Grand Theft Auto III - The Definitive Edition
- Grand Theft Auto IV (single player only)
- Grand Theft Auto: San Andreas - The Definitive Edition
- Grand Theft Auto: Vice City - The Definitive Edition
- Green Hell
- Half-Life 2
- Hardspace: Shipbreaker
- High on Life
- Hogwarts Legacy
- Horizon Chase Turbo
- Indiana Jones and the Great Circle
- Jump Space
- Kingdom Come: Deliverance
- Kingdom Come: Deliverance II
- L.A. Noire
- Left 4 Dead 2
- Metro 2033 Redux
- Minecraft: Bedrock Edition
- Minecraft: Java Edition 26.1 and later
- Mirror's Edge
- MudRunner
- No Man's Sky
- ObsCure
- Outer Wilds
- Outlast
- Pacific Drive
- Pathologic 2
- PEAK
- Portal
- Portal 2
- Portal with RTX
- Prey
- Project Zomboid
- Quake II RTX
- R.E.P.O.
- Red Dead Redemption 2 (single player only)
- Red Eclipse (single player only)
- Resident Evil 2
- Resident Evil 3
- Resident Evil 5
- Resident Evil 6
- Resident Evil 7 biohazard
- Resident Evil Requiem
- Return of the Obra Dinn
- Risk of Rain 2
- RoadCraft
- Roadside Research
- RoboCop: Rogue City
- RV There Yet?
- S.T.A.L.K.E.R.: Call of Prypiat Enhanced Edition
- S.T.A.L.K.E.R.: Shadow of Chornobyl Enhanced Edition
- Scorn
- Screencheat
- Shadows of Doubt
- SnowRunner
- SOMA
- Spec Ops: The Line
- Starfield
- Still Wakes the Deep
- Subliminal
- Subnautica
- Subnautica 2
- Subnautica: Below Zero
- Superliminal
- System Shock
- System Shock 2: 25th Anniversary Remaster
- Tacoma
- Tesla Effect: A Tex Murphy Adventure
- The Ascent
- The Elder Scrolls IV: Oblivion Remastered (the Microsoft Store version)
- The Elder Scrolls V: Skyrim Special Edition
- The Forest
- The Forgotten City
- The Last of Us Part II Remastered
- The Outer Worlds: Spacer's Choice Edition
- The Painscreek Killings
- The Stanley Parable
- The Vanishing of Ethan Carter Redux
- The Witness
- Tiny Tina's Wonderlands
- Titanfall 2 (single player only)
- Trepang2
- Valheim
- Viewfinder
- Voices of the Void
- What Remains of Edith Finch
- Wobbly Life
- Wolfenstein II: The New Colossus
- Wolfenstein: The New Order
- Wreckfest
- Wreckfest 2
- YAPYAP
- Zeepkist

</details>

Want one that isn't here? Ask on [Discord](https://discord.gg/8H97rteh3b). In the meantime,
**Mouse look** works in some other games. It moves the mouse when you move your head, so your aim
moves too.

## Use your webcam in OBS too

HeadStart can share your webcam's picture while it tracks with it, so you can stream or call with the
same camera. Other apps see it as a second camera, called **HeadStart Camera**.

1. On the **Tracker** page, under **Webcam**, turn on **Webcam passthrough**. The first time, your
   system asks for permission to add the camera.
2. Start the webcam.
3. In OBS, add a **Video Capture Device** source and pick **HeadStart Camera** as the device. In Discord
   and other apps, pick it as your camera in their settings. Don't pick your webcam itself: HeadStart
   is using it.

**On Windows** you need Windows 11. Windows 10 can't add a camera like this.

**On Linux** you need the `v4l2loopback` kernel module, version 0.15 or newer. If you don't have it,
HeadStart tells you what to install:

- **Ubuntu 24.04 and Mint 22:** `sudo apt install linux-generic-hwe-24.04 linux-modules-v4l2loopback-generic-hwe-24.04`,
  then restart. The kernel Ubuntu 24.04 first came with has an older `v4l2loopback`, which HeadStart won't
  use because of its security holes.
- **Debian 13:** `sudo apt install v4l2loopback-dkms`. Debian 12's is too old.
- **Fedora:** `sudo dnf install akmod-v4l2loopback`, from [RPM Fusion](https://rpmfusion.org/Configuration).
  On image-based Fedoras, `rpm-ostree install akmod-v4l2loopback`.
- **Arch:** `sudo pacman -S v4l2loopback-dkms`, with the headers for your kernel.

Some things to know:

- It's the picture only, with no sound. Pick your microphone separately. In OBS, add an **Audio Input
  Capture** source for it.
- The picture is only there while HeadStart's webcam is running. On Linux, other apps see black while
  HeadStart is open with its webcam stopped. On Windows, the camera is only on their lists while the
  webcam is running, so start the webcam before you pick it.
- It's the picture HeadStart tracks with. HeadStart keeps the exposure short so a moving head stays
  sharp, so it can be darker and grainier than your webcam usually looks.
- On Linux, only one app can show it at a time.
- On Linux, open HeadStart before OBS. If OBS was open first and its source stays black, restart OBS.
- On Linux, close OBS before you turn sharing on for the first time. The OBS in Ubuntu 24.04 can
  crash when any camera is plugged in or added.

Uninstalling HeadStart takes the camera out again. On Windows, it tells you if your PC
needs a restart to finish that. If it does, `C:\Program Files\HeadStart Camera` stays until you restart.
If you use the `.tar.gz` or `rpm-ostree`, run
`sudo <HeadStart's folder>/lib/Headstart/bin/headstart-cli camera-remove` first (for `rpm-ostree` the folder
is `/usr`).

## Linux

Pick the download for your distribution:

- **Ubuntu 24.04, Mint 22, Pop!_OS and later:** the [`.deb`](https://headstart.decoupled.cam/download/deb).
- **Fedora 40 and later, and Nobara:** the [`.x86_64.rpm`](https://headstart.decoupled.cam/download/rpm). On Bazzite, Silverblue and other
  image-based Fedoras, install it with `rpm-ostree install`. It doesn't update itself there:
  install each new version the same way.
- **Anything else:** the [`.tar.gz`](https://headstart.decoupled.cam/download/tar). Unpack it somewhere in your home folder and run
  `Headstart/bin/headstart`. You'll need to install WebKitGTK 4.1, GTK 3,
  libayatana-appindicator, zenity, `gdbus` and `notify-send` yourself:

  ```sh
  sudo dnf install webkit2gtk4.1 libayatana-appindicator-gtk3 zenity libnotify            # Fedora
  sudo pacman -S webkit2gtk-4.1 libayatana-appindicator zenity libnotify                 # Arch
  sudo apt install libwebkit2gtk-4.1-0 libayatana-appindicator3-1 zenity libnotify-bin libglib2.0-bin   # Debian
  ```

The `.deb` and the `.rpm` install those for you. All three update themselves, but the `.deb` and the
`.rpm` ask for your password each time.

If HeadStart doesn't open, run `Headstart/bin/headstart` (or `headstart`, for the `.deb` and `.rpm`) in
a terminal, and paste the output into [Discord](https://discord.gg/8H97rteh3b).

If your phone's tracking doesn't reach HeadStart, your firewall may be blocking it.
[Here's how to open the port](docs/trackers.md#nothing-arrives-from-my-phone).

HeadStart also loads into games from the Snap and Flatpak versions of Steam. With Flatpak, HeadStart asks for access
to its own folders the first time you turn on head tracking: press **Allow access**, then restart Steam.

If a game has its own Linux version, pick a Proton version for it in Steam, under Properties >
Compatibility. You don't need to do this for Project Zomboid, Euro Truck Simulator 2 or American
Truck Simulator, whose Linux versions take head tracking too. HeadStart tells you when any other
game is running its Linux version, and marks it on the Games page.

## Help

Something not working? On the game's page, press **Copy the details for a problem report** and paste
it into [Discord](https://discord.gg/8H97rteh3b).

If a game still has one of my older head tracking mods installed, HeadStart offers to remove it for
you. It keeps a copy of the files.

For more detail, see the guides to [settings and files](docs/settings.md),
[trackers](docs/trackers.md), [3D](docs/3d.md) and [VR](docs/vr.md).

## Building from source

You need [Pixi](https://pixi.sh), [pnpm](https://pnpm.io) 10.17.0, Rust, MSVC with CMake and the
.NET SDK. For Linux, see [docs/development.md](docs/development.md#on-linux).

```sh
git submodule update --init
export HEADSTART_NO_PRERELEASE=1   # in PowerShell: $env:HEADSTART_NO_PRERELEASE = 1
pixi run dev        # the app with hot reload
pixi run test       # all the tests
pixi run build      # target/release/headstart.exe
```

`HEADSTART_NO_PRERELEASE` leaves out the games I'm still working on, which are in a private
repository. [docs/development.md](docs/development.md) explains how it all works.

## Licence

HeadStart is free, and I'll never charge for it. The source is here so you can see what it does and
help improve it if you'd like to, but it isn't open source. You can change it and build it
for yourself, and send me pull requests. You need my written permission to share a build, or to use
the code or game profiles in something else. The exact terms are in [LICENSE](LICENSE), and for pull
requests in [CONTRIBUTING.md](CONTRIBUTING.md).

Head tracking by Headshot: https://github.com/itsloopyo/headshot-runtime. Its models have their own licence, in
`headshot-runtime/models/headshot/LICENSE`. The camera tilt net is GeoCalib's, copyright 2024 ETH
Zurich, under CC BY 4.0. Everything else I've used is in
[THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).

HeadStart has no game code or assets in it, and isn't affiliated with or endorsed by any game's
developer or publisher, or by any engine maker or store.
