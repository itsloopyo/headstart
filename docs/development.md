# Development

HeadStart is a [Tauri 2](https://tauri.app) app: Rust underneath, with a React window. It works out
which engine a game uses, loads the backend for that engine into the game, and passes your head
tracking to it.

One backend covers every game on its engine. Whatever is different about a particular game goes in a
small TOML file, its **profile**.

- [Building](#building)
- [Command line](#command-line)
- [Backends](#backends)
- [Profiles](#profiles)
- [Where everything is](#where-everything-is)

## Building

This is for Windows. [Linux is below](#on-linux).

You need pnpm 10.17.0, Rust, MSVC with CMake, and the .NET SDK. [Pixi](https://pixi.sh) brings Node,
the GitHub CLI and the JDK.

```sh
git submodule update --init       # cameraunlock-core (the shared tracking pipeline and config) and headshot-runtime
pixi run test                     # every backend's tests, the Rust workspace and the web tests
pixi run dev                      # the window with hot reload
pixi run build                    # the release build, target/release/headstart.exe, without the tests
pixi run build debug              # a debug build, target/debug/headstart.exe, which lists pre-release games
pixi run package                  # the tests, then the release installer, under target/release/bundle/nsis
pixi run package slim             # the same without the webcam tracker's files, as a release is built
pixi run reset                    # for trying a first start: moves your HeadStart settings into a dated folder (packages and logs stay)
```

**The first build takes an hour or more.** The webcam tracker needs ONNX Runtime 1.32.0, and HeadStart
builds it from source so that players don't need the Visual C++ runtime. That needs git, CMake and
Visual Studio 2022's C++ build tools. It happens once per PC: the finished DLL is kept in
`%LOCALAPPDATA%/headshot`, and every checkout copies it from there into `vendor/onnxruntime/win32-x64`.

### Building backends

Always build them through Pixi. A plain `cmake --build` doesn't have MSVC's paths.

```sh
pixi run backend saber        # build and test one backend
pixi run backend-x86 source   # the same for a 32-bit one
pixi run native-cache-stats   # how much ccache is saving you
```

There's one CMake tree per architecture, `native/build/x64` and `native/build/x86`, so the shared code
only compiles once in each.

Never ship anything from the `-build-dev` tasks. They let the test rig send input to the game.

### The headshot-runtime submodule

Every local build and test uses headshot-runtime's tip: whichever is further along of `main` in
`../headshot-runtime` and `main` on GitHub. That's `pixi run dev`, `build`, `test` and `package`, on
Windows and Linux. GitHub's own builds use the commit this repo pins. Looking for the tip needs the
network: set `HEADSTART_RUNTIME=pinned` to build whatever the submodule is on.

`pixi run release` uses headshot-runtime's latest published release, and commits the new pin itself. If
the tip has newer tracker code than that release, it stops and lists it: run `pixi run release patch` in
headshot-runtime first.

If the submodule has uncommitted changes, they get built, and the build tells you.

### Testing the webcam tracker

`crates/headstart-webcam/tests/replay.rs` plays a recording (`.hcr`) through the tracker and writes a
CSV, so you can compare it with headcam-android's run of the same recording. The top of the file lists
the variables it reads.

`depth_bench.rs`, beside it, measures how good the position is, mostly depth, and compares it with an
earlier run.

### On Linux

HeadStart runs on Linux, mostly for games that use Proton or Wine. The app, the window and
`headstart-cli` are Linux programs. The backends are still Windows DLLs, cross-compiled, and the truck
simulators' plugin is built as a Linux library too.

You need Rust (from rustup) and the libraries Tauri uses. Pixi brings the rest. `pixi run linux-check`
tells you what's missing and how to install it, and every Linux build runs it first. On Debian, Ubuntu
and Mint the libraries are:

```
libwebkit2gtk-4.1-dev libayatana-appindicator3-dev librsvg2-dev libsoup-3.0-dev libgtk-3-dev libssl-dev libxcb1-dev libdbus-1-dev
```

The backends also need Microsoft's C runtime and Windows SDK. [xwin](https://github.com/Jake-Shadle/xwin)
downloads them once, which accepts Microsoft's licence for them.

```sh
pixi run fetch-xwin      # into ~/.local/share/xwin, or where XWIN says
rustup target add x86_64-pc-windows-msvc i686-pc-windows-msvc
pixi run dev             # the backends, both headstart-clis, then the window
pixi run dev release     # the same with the release build
pixi run package         # the tests, then target/release/bundle/deb, rpm and tar
```

If you have more than one Steam, `HEADSTART_STEAM` picks the one a debug build lists games from, and
installs and starts them through: `deb` (your distribution's own package counts too), `snap` or
`flatpak`. Release builds ignore it. It doesn't change how HeadStart looks for running games.

```sh
HEADSTART_STEAM=snap pixi run dev
```

`pixi run test-sandbox` runs the tests that start programs in sandboxes like Flatpak's, and CI runs it on every
build. It is apart from `pixi run test` because it needs `bwrap` and leave to make user namespaces, which
Ubuntu 24.04 and later give only after `sudo sysctl kernel.apparmor_restrict_unprivileged_userns=0`.

`pixi run test` runs the backends' tests under Wine. `scripts/wine-run.sh` picks the Wine: `HEADSTART_WINE`
if you set it, then `wine` on your PATH, then the newest numbered Proton in your Steam libraries. The
32-bit tests need a Wine that runs 32-bit programs (on Ubuntu, `wine32:i386` beside `wine64`). They run
on a hidden display of their own, which needs `xvfb-run` (on Ubuntu, `xvfb`). The tests
get a Wine prefix of their own for each Wine, in `~/.cache/headstart`, or under `XDG_CACHE_HOME`.

The tasks have the same names as on Windows. The Linux versions are under `[target.linux-64.tasks]` in
`pixi.toml`, and `src-tauri/tauri.linux.conf.json` changes what gets bundled.

L.A. Noire's backend (bondi) is left out of the Linux packages. Its shaders need `fxc` from the Windows
SDK, which xwin doesn't download. To build it, put an `fxc` on your PATH or pass `-DBONDI_FXC=`.

How it works there:

- **Finding games.** HeadStart looks for processes running under Wine's loader, and reads their modules
  from `/proc/<pid>/maps` (`process/linux.rs` in `crates/headstart-core/src`). It finds windows through
  X11, or XWayland if you're on Wayland. Steam is the only store it can start games from
  (`stores/linux.rs`).
- **Loading a backend.** It runs the Windows `headstart-cli.exe wine-load` inside the game's own Wine
  session (`headstart-cli-x86.exe` for a 32-bit game, which a 64-bit program cannot list the modules of there),
  and that loads the DLL into the game (`inject_linux.rs`, `wine_load.rs`). If the game's
  wineserver has gone, it refuses, and doesn't start a new one.
- **Snap and Flatpak.** Their games run in a sandbox, so the helper joins its namespaces, process ids
  included, and looks for the wineserver in the sandbox's `/tmp`. HeadStart copies the backend
  and the helper to `~/.local/share/com.cameraunlock.desktop/sandbox` when the game can't see them
  (`sandbox.rs`). Nothing is written to the game's folder. A Snap game finds HeadStart's settings and
  logs through links in the Snap's own config and data folders. Flatpak hides the home folder, so the
  player lets the app see HeadStart's folders first: **Allow access** in the message across the top of
  the window, or `headstart-cli flatpak-allow <pid>`, which both run `flatpak override --user`. The app
  may then write the settings and only read the rest. Its games log to
  `~/.var/app/<app>/data/com.cameraunlock.desktop/logs`.
  `flatpak override --user --reset com.valvesoftware.Steam` takes that back, and with it every other
  override you have set for Steam.
- **Linux Java games.** Project Zomboid's own Linux version works without Wine. HeadStart attaches the
  package's agent through the JVM (`inject_java.rs`). The game still goes by its Windows exe name
  (`process/linux/native.rs`).
- **The truck simulators' own Linux versions.** They load the plugin as a Linux library, which
  `scripts/native-linux.sh` builds from `native/linux` against glibc 2.28 with libc++ linked in. It
  reads HeadStart's hotkeys from the X server, so none work in a game that draws straight to Wayland.
- **Files.** Settings are in `~/.config/com.cameraunlock.desktop` and logs in
  `~/.local/share/com.cameraunlock.desktop`. Backends running under Wine use the same folders, and name
  their files by Unix process id (`native/common/src/wine_host.cpp`). A data-dir file can name a Unix
  folder.
- **Input.** The recenter key and mouse look use X11 (`input_linux.rs`). Notifications use
  `notify-send`, the online warning uses zenity or kdialog, and Start with Windows writes an XDG
  autostart entry.
- **Webcam.** headshot-runtime opens it and reads the frames (its `headshot-v4l2` crate). `camera_linux.rs`
  sets the exposure and focus, and puts them back afterwards. The rest of the tracker is the same as on Windows.
- **Packages.** There's a `.deb`, an `.rpm` for Fedora with the same files (its dependencies are
  Fedora's package names, in `tauri.linux.conf.json`), and a `.tar.gz` of the same files that runs
  from anywhere. All three [update themselves](updates.md#on-linux).
  `scripts/linux-tarball.sh` explains why there's no AppImage.
- **Tray.** tray-icon panics when it can't load libayatana-appindicator, so `tray.rs` checks for it
  first. Stock GNOME shows no tray icons at all, so it also asks whether anything will show one: a
  StatusNotifierWatcher on the session bus, or an X11 system tray (`tray_host.rs`). Without either,
  the close button minimizes the window and a login start puts it on the taskbar minimized.

Not there yet: centring a game's window, and starting games from stores other than
Steam.

### Licence files

The installer puts `LICENSE`, `THIRD-PARTY-NOTICES.md` and `THIRD-PARTY-LICENSES.txt` beside
`headstart.exe`, along with the Rust standard library's copyright file. `pixi run third-party-licenses`
writes the last two, from the Rust crates and npm packages HeadStart uses.

### Releasing

A release reaches players only once you've tried it.

1. `pixi run release patch` (or `minor`, `major`, `X.Y.Z`) runs the tests, sets the version, and pushes
   the release commit and its tag. The Release workflow builds and signs it. It installs the current
   release on a clean Windows machine and installs the new one over it, the way HeadStart updates
   itself, and stops if the result differs from a fresh install. Then it publishes the new version as
   a GitHub pre-release.
2. A pre-release reaches no player. HeadStart updates to the release the catalog names, and the catalog
   and the README's download links both follow GitHub's latest release, which is never a
   pre-release. Turn on **Test updates** once
   ([updates.md](updates.md#testing-an-update-before-its-out)), and HeadStart offers it to you as an update.
3. `pixi run promote vX.Y.Z` once you're happy. It makes the release the latest, has the catalog name
   it so every installed copy updates, and announces it on Discord.

If the pre-release is no good, don't promote it. Fix the problem and release again. The same goes for
a release whose workflow failed before publishing. Promote writes the notes again from the commits
since the latest release, so the notes and the announcement list everything players get, including
what was in a version that was never promoted.

The update check fails if the old version leaves a file behind that a fresh install doesn't have.
The installer only overwrites files, apart from `backend\`, which it replaces whole. A release that
renames or drops a file anywhere else needs `src-tauri/installer-hooks.nsh` to delete the old one.

Every file of a release comes twice. The full one, for people to download, carries the webcam tracker.
The `-updater-only` one doesn't, and it's the one the catalog names for updates. The tracker is a pack
on a pre-release of its own, `webcam-<system>-<key>`, which the Release workflow publishes first if
what it's made from has changed. To make a release's files here: `pixi run webcam-pack make`,
`pixi run package slim`, `pixi run release-bundles`. Every other build carries the
tracker's files. Don't delete a `webcam-...` release that a published version names: installed copies of
HeadStart download from it.

headstart.decoupled.cam serves the full files, which the catalog names under `downloads`.

### Code signing

Signing is off. SSL.com bills for every signature, and a release makes about 75, most of them on files
that haven't changed. To turn it on, set the repository variable: `gh variable set CODE_SIGNING --body on`.
`gh variable delete CODE_SIGNING` turns it off again. Any other value, or none, is off. A tag built while
it's off comes out unsigned, and Windows may warn about an unknown publisher when the installer is run.

GitHub runs the workflow that's in the tagged commit, and v0.1.6 and earlier sign whatever the variable says.
A `content-X.Y.Z` branch made from one of those needs the commit that added this section cherry-picked first.

### Releasing games without a new version

Profiles, and the engines under them, can go out to everyone on the latest HeadStart without a new
version ([how it works](updates.md#how-game-support-is-downloaded)). App code can't.

1. Land the change on main and push it.
2. Make a branch from the latest release's tag, the first time: `git switch -c content-X.Y.Z vX.Y.Z`,
   then `git submodule update`. After that, `git switch content-X.Y.Z`.
3. `git cherry-pick -x` each commit you want from main. A content release refuses a commit that isn't
   on main, or that was picked without `-x`, because the next version wouldn't have it.
4. `pixi run release-content` runs the tests, lists any app code that changed and won't ship, and
   pushes the branch with the next tag, `content-X.Y.Z-rN`. The Content workflow builds it. It
   rebuilds the engines only if something they're built from has changed, and then runs their tests
   and signs them. It checks that HeadStart X.Y.Z, as released, can use the result. Then it publishes
   a GitHub pre-release, which reaches no one.
5. `pixi run promote content-X.Y.Z-rN` sends it out. It never becomes the latest release, and there's
   no Discord post.

To undo one, release another. A revision never goes back down.

The engines a release is tested with are the ones in the newest promoted revision that rebuilt them,
or the ones HeadStart was released with. So if you release one with engines and don't promote it, the
next one builds its own.

`release-content` can't see every mistake. HeadStart's app only reads a profile's `[game]` section and
its settings, so the check on the released app doesn't notice a key the engine doesn't know. The
engines' own tests do that. And if you revert a fix on main after it went out, nothing notices.

`pixi run promote vX.Y.Z` refuses a new version that doesn't have every commit players already got
this way, and names the ones it's missing.

## Command line

`headstart-cli` does what the window does, for scripts and launchers. Every command takes `--json`.

```sh
pixi run cli -- list                 # windowed processes and the engine each runs on
pixi run cli -- scan <pid>           # one process's engine, with the evidence for it
pixi run cli -- inject <pid>         # load the backend into a running game (--dll, --port)
pixi run cli -- play <game>          # start a game without its anti-cheat ([game.no_anticheat]) and load the backend
pixi run cli -- status <pid>         # whether the backend is loaded and what its log says
pixi run cli -- centre <pid>         # centre a windowed game's window on its monitor, as HeadStart does
pixi run cli -- oldmods <pid>        # whether one of the old per-game head tracking mods is installed
pixi run cli -- survey               # every game Steam has installed, and what would claim it
pixi run cli -- track                # print the tracker's pose as it arrives (--port)
pixi run cli -- catalog update       # fetch the signed package catalog and keep it
pixi run cli -- package install <id> # download a package the catalog lists (--channel, --mirror)
pixi run cli -- package rollback <id> # go back to the package's previous version
pixi run cli -- version
pixi run cli -- help                 # every command with its options
```

Some games need an extra flag:

| Game | Flag |
|---|---|
| Pre-release games (`inject` and `play`) | `--prerelease` |
| PunkBuster games (`inject`) | `--accept-warning` |
| Games with a warning about online play (`inject` and `play`) | `--accept-online-warning` |
| Games with no profile (`inject`) | `--untested` |

If the catalog has a package for a game, `inject` loads the package, not a profile. It fails if the
package isn't downloaded yet. See [packages.md](packages.md).

`survey` only reads files. It can't see which modules a game loads, or which mod a Source game is
running.

## Backends

Each backend is a folder inside `backend`, where HeadStart is installed. Add a folder to add a backend,
or delete it to remove one. You don't have to rebuild HeadStart.

A backend folder has:

- `manifest.toml` (below)
- the DLL that gets injected
- a `profiles` folder, with one TOML file per game
- anything else the backend needs, like a managed host or Java jars

If any backend is broken, HeadStart loads none of them and lists every problem on the Games page.
Broken means a manifest that's missing or doesn't parse, a missing DLL, or two backends claiming the
same games.

```toml
name = "example"            # must be the folder's name
label = "Example backend"   # shown in HeadStart
about = "what it does"      # optional
dll = "Example.dll"         # inside this folder; HeadStart matches loaded modules by this file name
dll_x86 = "x86/Example.dll" # optional, for 32-bit games
needs_profile = true        # optional: the backend refuses a game no profile names

# One [[game]] table per kind of game the backend serves. A game is the backend's when
# every condition given in one table holds; a list holds when any of its entries does.
[[game]]
label = "Example Game"          # shown as the game's engine; optional with a detector
about = "notes for this game"   # optional, replaces the top-level about
detector = "unreal-engine"      # one of HeadStart's built-in engine detectors
exe = ["Example*.exe"]          # the executable's file name
files = ["Data", "../Content/Paks"]  # paths from the exe's folder, '..' first for a parent
modules = ["example_core.dll"]  # modules loaded in the game
product = ["*Example*"]         # version info of the exe: product name
company = ["Example Studio"]    # version info: company name
description = ["Example*"]      # version info: file description
vr_full_size = true             # optional: Automatic resolution leaves the game at the VR headset's full size
```

Upper and lower case don't matter. `*` matches anything, and `?` matches one character. Each `[[game]]`
needs a detector or at least one list. Without a detector, it needs a label too.

`vr_full_size` is for an engine that can't change the size of its pictures often, such as one that keeps the
memory of the old ones. A resolution the player sets by hand still counts. Automatic resolution leaves every
game with a package at full size too.

The detectors are `unreal-engine`, `unreal-engine-3`, `unity-mono`, `unity-il2cpp`, `re-engine`,
`red-engine`, `creation-engine` and `openvr`. They're in `crates/headstart-core/src/engine.rs`.

If two backends claim a running game, HeadStart doesn't load either one, and shows which manifests
clash.

In this repo, a backend's manifest is `native/<name>/manifest.toml` and its profiles are in
`native/<name>/profiles`. `src-tauri/tauri.conf.json` copies them into `backend/<name>/`.

### Feature lines

Backends log a line for each feature: `feature: <name> on`, or `feature: <name> off: <reason>`
(`native/common/src/feature_log.h`). That's where a game's page gets its list. The names are `head`,
`crosshair`, `light-follow`, `lean-collision`, `zoom`, `ads`, `first-person`, `frame-rate` and `stereo`
(3D).

### A game's settings and log

They're named after the game's exe, without `.exe`:

- Settings: `%AppData%\com.cameraunlock.desktop\games\<exe name>.ini`
- Log: `%LocalAppData%\com.cameraunlock.desktop\logs\<exe name>.log`, or `<exe name>.<pid>.log` for a
  second copy of the game

A setting of `default` uses the value in the game's profile. If the profile has none, it uses
`%AppData%\CameraUnlock\Defaults.ini`. HeadStart's Settings page and the game's page edit these files
for you.

If you copy a backend DLL somewhere else, put a `UniversalHeadTracking.data-dir` file beside it with a
folder's path on one line. Its settings and log go there, as `UniversalHeadTracking.<exe name>.ini` and
`.log`. `headstart-cli inject --dll <copy>` writes that file for you, using the copy's own folder or
`--data-dir`.

### Pre-release games

Games I'm still working on are in a private repo, `itsloopyo/headstart-prerelease`, cloned beside the
main checkout. Only debug builds include them.

**If you don't have that repo,** or want a build without it, set `HEADSTART_NO_PRERELEASE=1` before you
build. If the repo is missing and you don't, the build stops and tells you. `CI` does the same thing
where the repo is missing. Both only work in a git clone. CMake remembers the choice, so a build
folder configured with one of them set won't build once neither is (on Windows it's configured again
by itself).

**If you do,** it's laid out like this one:

- `native/<name>/profiles/` has the profiles.
- `native/<name>/manifest.prerelease.toml` has the `[[game]]` tables.
- `native/<name>/tests/<stem>.prerelease.inc` has C++ tests. `native/<name>/tests/<stem>.cpp` here
  includes them, and runs them with `PrereleaseTests()`.
- `managed/UniversalHeadTracking.Unity.Tests/` has C# tests, which the Unity test project compiles in.

`scripts/prerelease.mjs` adds the games to the debug build, and `native/common/prerelease.cmake` finds
them for the backends. Backends that only have pre-release games are in
`src-tauri/tauri.prerelease.conf.json`.

Every worktree uses the copy beside the main checkout, so don't leave uncommitted edits in it. To try a
change, make a worktree of headstart-prerelease and set `HEADSTART_PRERELEASE` to its full path.

## Profiles

### How a profile is matched

HeadStart looks in the backend's `profiles` folder for one of these:

- a file named after the exe
- a `[game] exe` or `also_exe` that matches, along with `[game] files` and `[game] product` if they're
  there
- a Source game's mod folder
- a Java program's main class

### Games with no profile

If a backend recognises the engine but there's no profile, the game is untested.

- **Release builds** never load into it. `headstart-cli inject --untested` tries it with the engine's
  defaults.
- **Debug builds** offer a button on the game's page: "Try it. If it doesn't work, I'll ask for a
  profile". They still refuse if Easy Anti-Cheat or BattlEye is there.
- **Backends with `needs_profile = true`** are never tried without one.

The game's page can also copy the details for a profile request. That includes a `[game]` table to
start from, with the name, the exe, the product name, some `files` to choose from, and the Steam id if
it can find it.

### What a profile has to say

The tests fail if a shipped profile leaves any of these out.

**The crosshair.** One of:

- a `[reticle]` section that moves it to where the shot lands. In an Unreal 4 or 5 game, list in `covers`
  the entries of `name` that lay a scope's black over the whole screen, or the scene shows beside it when
  the head is turned
- `[game] crosshair = "none: <why>"` if the game has none. In Unreal and HPL3 profiles,
  `[absent] crosshair` works too.
- `[game] crosshair = "backend: <source file>: <how>"` if the backend's own code moves it. An Unreal 4 or 5 game that
  puts its crosshair on the world itself may do so from a point at a fixed distance, which is off the shot once the head
  leans. If the function it asks for that point has a parameter that makes it trace, as the shot does, name both in
  `[aim_point]`: `function = "/Script/Module.Class:Function"`, a function of a component of the weapon, and `traced =
  "bParameter"`. It may take nothing else. While head tracking is on the crosshair then shows the traced point, with any aim
  assist that is in it. Check that the player's shots pass it as true, since only calls without it are answered anew

**Culling.** Games skip drawing what's off screen, so things can vanish when you turn your head.
`[game] culling` says how that's avoided:

- `"backend: <source file>: <how>"` if the backend's code handles it
- `"proven: <captures>"` if you've compared turning your head with turning the mouse, at yaw +60 and -60
  and pitch +45
- `"unproven: <what is known>"`, only for games on a list in the tests. Don't add to that list.

**Sights.** An `[ads]` section that says how to tell the player is aiming, or
`[absent] ads = "<what the game lacks>"` for a game with no aiming. There's a list in the tests of games
still waiting for this.

**The held gun.** When you turn your head, the gun and arms should slide across the screen exactly as
the world does. One of:

- a `[weapon]` or `[weapon_pass]` section that corrects them
- `[game] weapon = "none: <why>"` if there's no gun or arms in view
- `[game] weapon = "world: <evidence>"` if the gun is drawn with the world's projection
- `[game] weapon = "backend: <source file>: <how>"` if the backend's own code corrects it

A game can keep what the player isn't holding just outside its own picture, where a turned head or a headset
shows it. In the IL2CPP backend a `[[put_away]]` stops drawing it: `under` is the path to it, and the other
keys are a `[[gate]]`'s, which holds while it's put away.

Games known or suspected to get this wrong are on another list that should only shrink. A pre-release
game with this unsettled has to say "held gun" in its `[game] prerelease`.

### Other profile keys

**`[game] prerelease = "<what is still wrong>"`** parks a game. Release builds don't list it or turn it
on. If it's running, its page says it's parked, and why. Debug builds list it, marked Pre-release, and
it works like any other.

**`[game] steam_flat_option = 0`** selects Steam launch option zero when Play starts the game with HeadStart immersive VR.
Use the number of the game's desktop entry in Steam's launch configuration. SteamVR can close a game running its own
VR session when HeadStart takes over the scene. This choice applies to that launch only.

**`[game] seated = true`** is for a game the player drives or flies for the whole of. **Raise my view**, the player's
own setting for VR, isn't for it, as its camera is already where the seat has the driver's eyes. Leave it out for a game
where the player also walks.

**`[game] seen_in = ["3d", "vr"]`** says what the game has been seen working in: played, with both eyes'
pictures looked at. While 3D or VR is on, the Games page lists only the games that have it. Leave out what
nobody has tried yet, and say above the key when it was seen.

**`[view] keep_game_fov = "<why>"`** keeps the game's own field of view, whatever the player's setting
is. It's for games where the lens is part of how a shot is framed. The player sees your reason next to
the setting. Zoom compensation still works. Backends that can't change the field of view refuse this
key.

**Cutscenes.** If a profile can tell when a cutscene is playing, the game gets a CutsceneTracking
setting, off by default. It keeps head tracking on in those cutscenes. A cutscene with its own camera
can still turn it off, and first person waits until the cutscene ends. A conversation doesn't take the
player out of first person by itself. In a VR headset, cutscenes play on a flat screen even with the
setting on, except behind a gate that is marked `conversation` too.

**`[widescreen]`** (Unity and RenderWare) gives the game a Widescreen setting, on by default. Changes
apply from the next frame.

- **Unity:** on hides the game's black bars while the player's camera fills the screen, and off brings
  them back. A `bars` path should point to a Behaviour the game leaves on, because HeadStart turns it
  back on.
- **RenderWare:** on widens the view and the culling, keeps the 2D at 4:3 and draws black sides. Off
  leaves the picture as the game draws it.

**`[stereo]`** is for 3D, which a backend with `stereo = true` in its manifest draws in every game it
can. A `[[game]]` table there with `stereo = false` leaves its games out. Most games need nothing here.
`screen_m` is how far away something is when it sits level with the screen, 1 metre by default: raise it
in a game played from far above. In first person it is 1 metre at most. In a Mono game `screen_at` is a path to something
in the scene that is level with the screen for as long as it is there and active, whatever `screen_m` says. It's for a
tablet the player holds up whose text the game draws with the HUD: level with the screen, the two stay together. `off = "<why>"` turns 3D off in a
game where it can't be right, and the player sees your reason. In an Unreal 4 or 5 game `flat_while` lists paths:
while all of them read true, both eyes see the game's one picture, and head tracking goes on. It's for a menu whose background the game changes in
a way that only suits a single view, such as one it draws mirrored and turns round. `flat_until_play` names the class
of the main menu's player controller: under any other controller a level is flat, in 3D and in a VR headset, until
a second after the head is first let onto the view in it. It's for a game that crashes when a level's first pictures are
drawn for two eyes. In an Unreal game `eye_by_eye =
true` hands the engine's renderer each eye as a frame of its own. It's for an engine that draws something for the
first view of a frame only, so that the right eye lacks it, and for one whose last steps take every view to begin at
the left edge of the screen: from Unreal 4.13 on the right eye is then drawn into a picture of its own first, and in
Unreal Engine 3 each eye is drawn as if it were the whole screen, for which a 64-bit game is refused 3D. Shadows are
drawn twice either way, so leave it out where nothing is missing. And in an Unreal 4 or 5 game `without` lists paths
to components whose meshes are not drawn while 3D or VR is switched on, with those of all that is attached to them.
A path to an array is not read. It's for something worn on the face, such as a diving mask's rim, which is so close
that the eyes can't bring their two pictures of it together. In an Unreal 4 or 5 game `engine_limits` lists console
settings and what to set them to, such as `["RenderTargetPool.Threshold 4000"]`. It's for a limit inside the engine that two
eyes go past. They are set once, as both eyes are first drawn in 3D or VR, and not put back until the game is closed, so
never list one that the game's own menu changes. What a higher limit lets the engine keep then stays on the graphics card in
flat play too: Edith Finch had 1.7 GB of pictures after VR. A name the engine does not have changes nothing and is not
reported, so measure that it helps. In a Mono game `without` lists paths to the game's own
components, each a Behaviour the game leaves on, a Renderer or a renderer feature of URP, that are off while 3D is
drawn and inside a VR headset, such as an image effect on the HUD's camera whose picture hides the scene. A path to
an array of them, as `GetComponentsInChildren` gives, turns off all of those. In a Mono game `scene_effects` lists
the types of the image effects that the game has on its HUD's camera and that change the whole picture, such as its
brightness setting. The HUD is apart from the scene while 3D is drawn and inside a VR headset, so the player's
camera gets one of each for that long, as it is when Unity adds it by its type. In a Mono game `per_eye` lists
fields, as `"Type.field"`, of a component on the player's camera that builds its picture up from its last one, as
some games draw their clouds. Name every field in which it keeps that picture, where it was seen from and how often
it has run. The right eye then has a set of its own, which starts out from the left eye's numbers and matrices, with no textures. If its shader reads that picture from a texture
set for all shaders (`Shader.SetGlobalTexture`), name that texture in `per_eye_textures`, so that each eye reads its own. If the component drops its last picture at times, name
in `per_eye_restart` a field of it that holds another object from then on: the right eye then starts again from the left's. In a
Mono game `hold` lists fields of
the game's components that have another value while the eyes of a headset are drawn, as
`hold = [{ field = "Type.field", value = 0, during = "Update" }]`. `during` is the component's own method that reads the
field, one that runs in every frame and doesn't work out the field's next value from the last. The value is there only while
that method runs, so a menu or a new level can set the field at any time, and the first run after the eyes are no longer
drawn has the game's value again. `value` is true or false, a number, or the name of an enum's value. It
does nothing in 3D on a screen. If the game lacks the field or the method, the log says so with the profile's name and the
field is left alone. In a Mono game on a newer Unity
`hud_cameras` lists paths to the cameras that the game itself has draw into the picture of the player's camera, HUD
and all, as a custom pass of HDRP's does. Their canvases then go over the picture like any other HUD, in 3D and
inside a VR headset.

**`[vr]`** (Unity, Unreal 3, 4 and 5, Source and REDengine) is for standing inside the game with a VR headset on.

In REDengine it has `eye_raise_m`, how many metres over the game's camera the player's eyes are in a headset, for a game
whose camera is under the character's own eyes, and `eye_raise_unless`, the paths of the poses in which the camera is left
where the game has it, as in a crouch. It is also left there in a vehicle and down the sights. The aim stays the camera's.

In Unity, `scale` is how many of the game's units make a metre, 1 by default: a number, or a path where the
character grows and shrinks.
In a Mono game `eye_offset_m` is `[right, up, forward]`, how many metres from the game's camera the player's eyes are with the
head at the centre. It's for a game whose camera is inside the character's neck or chest, which a flat screen hides
with the near clip. Forward is level where `up` says which way is up. The aim, and the shot with it, stays the camera's, and with lean
collision on the eyes stop at a ceiling or a wall on the way there.
A Respawn game has `[vr] eye_up_m`, how many metres above the game's camera the eyes are, while the player stands: it goes in a crouch, in a Titan, with the sights up, in scripted scenes, and where the game watches with a camera of its own. The player's own height setting is on top of it, and goes with the sights up too.
Its near plane comes in as the player leans in a headset, by the headset's own edges, so that a lean stopped at a wall doesn't show what is behind it.
`near_clip_m`, also for a Mono game, is how near the eyes see, where the game's camera cuts away more than that. The flat
screen keeps the game's near clip.
For a Mono game, `min_reticle_m` sets the closest distance in metres at which the headset draws the aim mark.
Green Hell uses 0.75 so a nearby hit stays beyond the fade. The shot still follows the game's aim.
`up` is which way is up for the player however the game tips its camera: `"world"`, which is the default,
`"camera"` for a game in free fall or a cockpit, where only the camera's own up means anything, or a path to
a vector, as on a planet to walk around. A game with `yaw_mode = "camera"` has to give one, or nobody can be
inside it. Without `up`, the camera's own up also counts while a `[[camera_yaw]]` gate holds.
An eye of a headset does not look at the middle of its picture. `centred = true` has it do so, for a game with a
shader that takes that for granted, as one does that works out how deep the water is from the camera's view
matrix. The picture is then wider than what the headset shows of it, so it's a little less sharp.
Unity picks a mesh's level of detail by how much of the picture's height it fills, and an eye sees much higher
than the game's camera, so inside a headset each level gives way to the next one nearer the player. In a Mono game
`flat_detail = true` in `[vr]` has them change as far away as at the game's own field of view, by raising `QualitySettings.lodBias` while
the eyes are drawn. It's for a game where the nearer change is seen, such as one that has a second mesh in a plant's
place from some distance on and then draws both. The eyes draw more detail with it, so measure the pictures a second.
It does nothing on HDRP, which sets the bias itself.
A `[[scope]]` with `each_eye = true` runs its method once for each eye, with the game's camera there: inside a
headset as the eyes are drawn and not where the game calls it, and in 3D where the game calls it, for the left
eye, and once more for the right one. It's for a method that places other cameras by the player's, as portals do,
or that asks Unity to draw a mesh for the player's camera by name, as grass may.
Add `fills_view = true` for one that lays something across the camera's whole picture, such as fog on a quad:
an eye doesn't look at the middle of its picture, so the method sees a wider view that is centred on the eye.
A `tracked` or `drawn` `[[scope]]` whose method places something on the HUD by where the camera sees it, such as a
waypoint or a name over a head, needs `on_hud = true`. Inside the game the HUD is on a panel in front of the player,
which comes to where they look once that is well past its edges and goes back when they look ahead again. The method
sees the world through that panel, wherever it is, so the mark is on its object there too. On a flat screen a Mono game's
method sees it at the player's own field of view (`GameFov`), as it is drawn. In a Mono game
`view = "clean"` with `on_hud = true` does that inside the headset, and on a flat screen has the method see from where the game has the camera,
for marks that a module moves there or a canvas that hangs in front of the camera. Any other method sees
all that both eyes do, for one that leaves out what is not in view.
A `[[scope]]` with `view = "skipped"` (Mono games only) names a method that does not run while the cameras draw for
the eyes of a headset, or at all while 3D is on. It's for a script that has the camera draw to a smaller texture of
its own and then puts that on the screen, as a render scale setting may: name both the method that does the one and
the other.
One with `view = "after_eyes"` (Mono games only) names a method that takes something on by a step each time a camera
has drawn, such as a script's `OnPostRender` that moves the sea's waves. With both eyes drawn it runs once, after them,
so the eyes see the same waves.
`without` is `[stereo]`'s for a VR headset only: for a script that takes the scene's camera off the texture an eye
is drawn into, for example. A Renderer or a renderer feature of URP is off only as the eyes are drawn, so the game can go on
switching it itself.
`carried` (Mono games only) lists paths that are true while the game turns the player's camera itself, as in a vehicle or a cutscene.
On foot the aim moves freely in the view before the view turns with it. While one of these holds, the view turns
with the camera all the way, or the vehicle would stay to one side of the player. It goes on for a second of game time
after the last of them ends in play, as the game may still be turning its camera back.
`ground` (Mono games only) is a path to a component of what the player stands on or rides, for a game that turns the player with it,
as a planet or a ship. The view turns as much. Without it the aim drifts to one side of the view as the ground turns. A path
that reads null is no ground, as in a jump, and a change from one body to another turns nothing by itself.

In Unreal, `scale` is a number that multiplies the engine's 100 units a metre, and `off = "<why>"` keeps the player
out of a game where it can't be right. Inside the game a dot under 1 degree wide takes the crosshair's place.
`aim_ring_deg = 4` puts a ring that many degrees wide round it, for a game whose aim goes all over the picture. In an Unreal 4 or 5 game
`aim_mark = true` shows the dot in a game that has no crosshair and still goes by the aim to choose what the player can use.
In an Unreal 4 or 5 game `hands` lists
the components that are the player's own hands and what they hold, for a game that draws them small and close to the
camera, and `hands_scale` how many times as large, and as far away, they are drawn for the eyes. With the head
where the game has it they cover the same of the view, and what is attached to one goes with it. Measure the scale in the
game so that they come out life-size: they reach that much further too, and go into a near wall sooner. When one has
its collision on, or carries a part that has, as static meshes do unless the game turns it off, all of them are left alone
until the game makes new ones, and the log names the part. The game's own place and size are put back after
each frame, but code of the game's that runs in it, such as a HUD that traces from the muzzle, reads the larger one: check
the crosshair and the shots. None may also be in `[[follow]]`, `[[eye_anchor]]` or `[weapon]` `parts`, and none may be attached to
one that is, which is not checked.

In an Unreal 4 or 5 game `[held]` is for what the character holds to read, where the game tilts its camera down at the
hands. In a headset the view stays level, so that would be a long look down. While `object` reads a skinned mesh component
whose mesh asset is in `meshes`, it is turned round the eye, up by `share` of what the game's camera is tilted down and to the middle of the player's view, and as high as the player has set their eyes, and the
bones in `arms` of the mesh at `body` go with it. A game that reads nothing at
`object` partway through can name a path in `while`: what was held stays up for as long as that reads a component attached to it. What physics moves, or what is attached to something else, is left where the game has it, and the log says so. It eases in and out, and is for the headset's picture alone: the game's
camera, and what the player picks and drags by it, stay as they are. List only what has been seen to look right in the
game: a door that is opened by hand can be used through the same path. The log names each mesh that is used.

In an Unreal 4 or 5 game `flat_while` in `[vr]` lists paths, and while all of them read true the game is played on the
headset's flat screen, where the picture doesn't turn with the head. It's for a part of a game with something in it that can
only be right for one view. `[stereo]`'s key of that name is for 3D alone, so a part that needs both is listed in each.

In an Unreal 4 or 5 game `crosshair` lists which entries of `[reticle]`
`widget` and `name` are the crosshair itself. Inside the game a mark in the world takes its place, so it's moved off
the screen, and the others, such as an interaction prompt, stay where the game has them. Without the key all of them
are moved off, and with `[]` none. In a profile without `[reticle]`, for a game that puts its crosshair on the shot
itself, it lists the classes of the crosshair's widgets. The HUD's marks on things in the world are laid out for the panel the HUD is on
when a widget asks for the view. In an Unreal 4 or 5 game `marks_before_draw = true` is for one whose own code does
that before the frame is drawn, with one of the engine's functions that put a point of the world on the screen or a
copy of its own by that name. Leave it out where the game also chooses what to lock on to or to use by those: that
choice would then go by the head. `marks_by` is for a game that has code of its own for it: it lists the native classes, by
path, whose overrides of their parent's functions, such as its tick, ask LocalPlayer's `GetProjectionData` themselves
before the frame is drawn and lay out the marks by the answer, such as `["/Script/DeadIsland.DIHUD"]`. What those
functions call is still told the aim's view. Leave out a class whose functions also pick by the answer. `marks_late` lists the game's own native functions, by path, that a widget which moves
itself finds its place with, such as `["/Script/TheAscent.TADirectionalWidget:CalculateClampedPosition"]`. The widget is
painted there a frame later, so it's told where the panel will be by then and stays on its object while the panel moves.
`culls_before_draw = true` is for one that works out a view of its own between frames
and leaves out of the picture what that doesn't hold, as ABZU does with its fish: the view then has the frustum of what
the eyes see. The log says when a game works out such a view and from where. Leave the key out where the game chooses
what to lock on to, to use or to see an enemy by that frustum, for the same reason.

In Source, `scale` is how many of the game's metres the player's own makes, 1 by default, with the engine's unit at 2.54 cm,
and `off = "<why>"` keeps the player out as it does in Unreal.

Zoom in a headset magnifies inside the scope only. The world round it stays as wide as the lenses have it.
In an Unreal 3, 4 or 5 game, or a Unity one, `glass` in `[vr]` lists paths, and while all of
them read true the player looks through a scope, binoculars or a visor's zoom. It has to be false at the hip, so it
includes the path that says the sights are up. A round glass 30 degrees across, 1 m away, then stands over what the
clean aim meets, and shows it as many times larger as the game's own field of view says. The shot lands on the dot in
its middle, however the head is turned. Iron sights have no glass and magnify nothing: leave them out. While the glass
is up, a flat scope that lies black over all four corners of the HUD's panel has its black left off. The magnification
is measured from `[zoom] base` where the profile has one, and otherwise from the field of view the hip was seen at for
longest. If VR comes on while a scope is already up and the profile has no `[zoom] base`, the hip has not been seen yet,
so there is no glass until the player lowers the scope once. A `[[gate]]` that holds the head still while a scope is up
would put a VR player out of the game and onto the flat screen: in a Unity game,
`flat_only = true` leaves it unread in a headset. A `head_direction` scope answers along the aim while the glass is up.

The picture in the glass has another size than an eye's. An image effect that makes something anew whenever the size
changes then does so twice in every frame, and one that adapts to the brightness goes on in the eyes from what it met in
the glass. In a Mono game `glass_fields` in `[vr]` lists the fields it keeps those in, as `"Type.field"`, or
`"Type.field.field"` where they are on an object that the component holds. The glass then has a set of its own, which
starts out empty, and the two eyes go on sharing the game's. Leave out what the player's settings are kept in.

The glass covers what a canvas that a scene's camera draws has in the middle of the screen. An overlay canvas is on the HUD's
panel, over the glass, and needs nothing. In a Mono game `under_glass` in `[vr]` lists the parts of such a HUD that the player has to
read meanwhile, as `{ path = "...", top = 0.28 }`: `path` to a component on a `RectTransform`, or that itself, and `top`, how
far below the middle of the screen its top is, in heights of the screen. While the glass is up the part starts just below its
rim, wherever the aim has that. For one part under another, give the lower one a smaller `top` than it has, by the height of the
upper. They are moved only as each frame is drawn, so the game always finds them in their own place, and the flat screen never sees them
moved. A canvas that stands in the world cannot be moved so.

A game that cannot draw the glass in time is worse in a headset than one without it. `vr::SlowGlass`
(`vr/vr_slow_glass.h`) watches for that. When the headset gets new pictures for fewer than half of its frames for a second,
it leaves the glass out until the scope is raised again, and from the second time in a row until VR is switched off and
on. A game that is under half with the scope down as well keeps its glass. The log has a line for each time, with both rates.

A backend draws the picture in the glass and `native/common` does the rest (`vr/vr_glass.h` explains the parts). Once a
frame `vr::Zoom` turns the game's field of view into a magnification, or 1 for no glass. While there is one, the backend
has the engine draw one more view, `GlassPixels` and `GlassLens` wide, from the clean camera along the shot, says
where each eye sees the glass (`GlassAt`, handed to `Headset::GlassAt` in place of the aim's mark), and hands the picture
to `Headset::Show` with the eyes. The publishers draw it into both eyes, so the app needs to know nothing of it. In
Unreal 4 and 5 the extra view is a `SceneCapture2D` (`scope_capture.cpp`), drawn with the exposure and colours the eye's
own view came out with in the frame before (`view_settings.h`).
In Unreal 3 it is one more view of the frame, to the right of both eyes' in the same picture, with the game's own effects
(`ue3_glass.h`). A game with `glass` has that room beside the eyes all the time it is played in VR, and any other game has
none. An Unreal profile says `glass_cross = false` for a camera, which shoots nothing. The glass comes up at 1.2 times and
goes below 1.1, or below `glass_least`, for a game whose camera narrows the view a little before it is zoomed. With
`glass_from` it comes up at that many times instead, for a game that says the same of plain sights as of a scope. In Unreal 3
`aims_in_glass = true` in a `[[follow]]` keeps that light on the aim while the glass is up. There is no glass with `[stereo] eye_by_eye`,
in a game that draws in a shape of its own, or in one that ends its scene in the window's back buffer: the log says why.
In Source the client's `RenderView` runs once more ahead of both eyes, with no held gun and no HUD, and its picture is
copied out of the back buffer (`TwoEyes::DrawInside`, `TurnsD3D9::MagnifiedDone`). Where the game draws a scope of its own
over the whole picture, `own_scope` names the weapon's networked bool that says so. The glass then stands in for it in VR:
the bool is held at 0 while the glass and the eyes are drawn and put back after each frame, and the held weapon is left out.
Where the glass is not drawn, the game's own scope and weapon stay as they are.
In Unreal 4 and 5 `own_scope` is the name of the post process material that the game lays its scope over the picture with, in
a post process component of the pawn's. It weighs nothing while a frame for the headset is drawn, with a glass or without.
In Unity the game's own cameras draw a third time, after both eyes, without the ones that draw the held gun or lay
something over the picture, and without the HUD (`DrawGlass` in `Seams/Vr.cs` and in `vr.cpp`). A game on HDRP has
no glass yet: HDRP keeps its exposure and last picture for each camera, so the eyes would go on from what the glass
showed. A game whose module puts the picture together itself has none either.

## Where everything is

| Folder | What's in it |
|---|---|
| `src-tauri/` | The app: tracker ports, injection and settings |
| `src/` | The React window |
| `crates/headstart-core/` | Engine detection, manifests, profile matching, injection, the OpenTrack receiver, stores, mouse look and packages |
| `crates/headstart-cli/` | The command line |
| `crates/headstart-webcam/` | The webcam tracker's camera, session and sender |
| `crates/headstart-headset/` | Games in a VR headset: the picture on a SteamVR overlay with the headset's movement as head tracking, or the player inside the game through OpenXR |
| `crates/headstart-camera/` | HeadStart Camera: the frames for other apps, and setting the camera up on Windows and Linux |
| `crates/headstart-firewall/` | Whether Windows Firewall lets a tracker on another device reach HeadStart, and the rule that does |
| `crates/headstart-camera-source/` | The DLL Windows' camera service loads for HeadStart Camera |
| `headshot-runtime/` | Submodule: the Headshot tracker and its models |
| `native/<engine>/` | One backend each: source, tests, manifest and profiles |
| `native/common/` | Code the backends share |
| `managed/` | The Unity backend's C# side and its tests |
| `cameraunlock-core/` | Submodule: the tracking pipeline, config files and hotkeys, shared with my per-game mods |
