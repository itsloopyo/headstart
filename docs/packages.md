# Packages and the catalog

Some head tracking mods are too big to ship inside HeadStart. Project Zomboid's has about 470 MB of
art. Those are **packages**: each one is built and released from its own repo, and HeadStart downloads
it when you turn on head tracking in its game.

The **catalog** is a signed list of the packages. It also tells HeadStart when there's a new version of
HeadStart.

Packages never go into the game's folder. HeadStart keeps them in a folder of its own and loads them
into the running game.

## For players

- **Downloading.** Press Play. If you don't have the newest version of the package, HeadStart downloads
  it first and then starts the game. The game's tile shows the progress.
- **Offline?** The game starts with the version you have. If you don't have one, HeadStart tells you
  and doesn't start the game.
- **Starting the game another way.** When head tracking is turned on in that game, by Auto head tracking or
  by hand, HeadStart checks for a newer version first, the same as Play. If it already checked in the
  last five minutes, it uses that answer. If you don't have the newest version, it downloads it and
  turns head tracking on once the download is finished. If the download fails, head tracking turns
  on with the version you have.
- **Updates.** Once you have a package, HeadStart downloads new versions in the background. A running
  game keeps the version it started with.
- **Settings.** Use the cog on the game's tile, or right-click it.
- **Deleting.** That same dialog deletes one package. **Delete downloads** in Settings deletes them
  all. Close the game first. Play downloads the package again.
- **Pre-release versions.** Turn on **Pre-release versions** under the cog on the game's tile to get
  new versions before everyone else. The tile says when you're on one. When the release after it comes
  out, HeadStart moves you to that. Turn it off to go back to the released version straight away.
- **Going back a version.** `headstart-cli package rollback <id>`. HeadStart keeps the previous version
  on disk, so there's nothing to download. Your choice sticks until a newer version comes out.

The rest of this page is for developers.

## The catalog

The catalog is one file, at `https://catalog.cameraunlock.com/catalog.signed`.

- The first line is the signature in hex: ECDSA P-256 over the SHA-256 of everything after it, DER
  encoded, as `openssl dgst -sha256 -sign` writes it.
- The rest is JSON.

They're in one file so a cache can't serve one catalog with another one's signature.

```json
{
  "schema": 1,
  "sequence": 42,
  "app": {
    "version": "0.1.1",
    "installer": { "url": "https://github.com/itsloopyo/headstart/releases/download/v0.1.1/HeadStart_0.1.1_x64-setup.exe", "sha256": "...", "size": 98765432 }
  },
  "app_linux": {
    "version": "0.1.1",
    "deb": { "url": "https://github.com/itsloopyo/headstart/releases/download/v0.1.1/Headstart_0.1.1_amd64.deb", "sha256": "...", "size": 98765432 },
    "tar": { "url": "https://github.com/itsloopyo/headstart/releases/download/v0.1.1/Headstart_0.1.1_amd64.tar.gz", "sha256": "...", "size": 98765432 },
    "rpm": { "url": "https://github.com/itsloopyo/headstart/releases/download/v0.1.1/Headstart-0.1.1-1.x86_64.rpm", "sha256": "...", "size": 98765432 }
  },
  "packages": [
    {
      "id": "project-zomboid-headtracking",
      "repo": "itsloopyo/project-zomboid-headtracking",
      "name": "Project Zomboid Head Tracking",
      "game": { "name": "Project Zomboid", "exe": "ProjectZomboid64.exe", "steam": 108600 },
      "kind": "java-agent",
      "channels": {
        "stable": { "version": "0.3.0", "manifest": { "url": "...", "sha256": "...", "size": 0 } },
        "dev": { "version": "0.3.0-nightly.20261203.74e767179", "manifest": { "url": "...", "sha256": "...", "size": 0 } }
      }
    }
  ]
}
```

A package's entry says which game it's for and where its manifest is. The signed catalog has the
manifest's hash, and the manifest has every file's hash, so one signature covers everything HeadStart
loads.

### What HeadStart accepts

- The signature has to match the public key built into HeadStart.
- `sequence` can't be lower than the last one it accepted, so nobody can replay an old catalog. If it's
  the same, the whole file has to be identical.

HeadStart keeps the last good catalog in `%LocalAppData%\com.cameraunlock.desktop\catalog\catalog.signed`
and checks it again every time it reads it, so it works offline. It fetches a new one when it starts,
every six hours, and when you press Play on a game with a package. When Auto head tracking or you turn on
a game with a package that you started another way, it fetches one first unless it fetched one in
the last five minutes. `headstart-cli catalog update` does it by hand. If a fetch fails, the Games
page says so and the old one stays in use.

If the kept catalog no longer passes, for example because the signing key changed, injecting stops and
tells you to run `headstart-cli catalog update`. The next catalog fetched replaces it, without the
`sequence` check. If the file can't be read at all, because another program has it open, the update
stops instead.

### Old versions of HeadStart

An old HeadStart has to be able to read the catalog that tells it there's a new one. So:

- It ignores top-level keys it doesn't know.
- If it can't read the `app` entry (`app_linux` on Linux), it says there's a release it can't read, and the packages still
  work.
- If it can't read a package's entry, it skips that one and uses the rest. Loading that game fails with
  the reason, and doesn't fall back to a profile. `headstart-cli catalog update` lists what was skipped.
- This file stays on `schema` 1. A new schema gets a new file.

Builds from before the `app` entry existed refuse any key they don't know. The catalog can't have an
`app` entry until nobody uses those builds.

### The `app` entry

The version is `X.Y.Z`. The installer has to be an `.exe` on that version's own release under
`itsloopyo/headstart`. That repo is built into HeadStart, so the catalog can't point anywhere else.

### Who writes it

Only the catalog repo's Pin workflow, which signs it with a key in that repo's secrets. When a package
repo makes a release, it asks that workflow to pin it. The workflow:

1. downloads the manifest and checks it by the same rules HeadStart uses
2. checks each file's hash and size against GitHub's own record of the release
3. writes the entry

A version can't be reused for a different build. If a version is on both channels, both need the same
manifest. So every dev build needs its own version, like `0.3.0-nightly.20261203.74e767179`.

## The package manifest

The package's build writes `cameraunlock-package.toml` and publishes it with the release.

```toml
schema = 1
id = "project-zomboid-headtracking"
version = "0.3.0"
kind = "java-agent"
# What the package and HeadStart's backend agree on. If HeadStart doesn't know this number,
# it won't load the package, and tells the player to update HeadStart.
interface = 1

[[file]]
path = "ProjectZomboidHeadTracking.jar"
url = "https://github.com/itsloopyo/project-zomboid-headtracking/releases/download/v0.3.0/ProjectZomboidHeadTracking-<hash>.jar"
sha256 = "..."
size = 0

[[file]]
path = "ProjectZomboidHeadTracking-cabins.jar"
url = "https://github.com/itsloopyo/project-zomboid-headtracking/releases/download/v0.3.0/ProjectZomboidHeadTracking-cabins-1cc3be4da58e.jar"
sha256 = "..."
size = 142525792

[java_agent]
jar = "ProjectZomboidHeadTracking.jar"

[java_agent.properties]
"cameraunlock.zomboid.gameDirectory" = "{data}"
"cameraunlock.zomboid.udpPort" = "{port}"
```

`path` is where the file goes in the package's folder. The main jar's `Class-Path` finds the art jars
by these names. `url` has to be https, on `github.com`, under the package's own `repo`.

## Java agents

`java-agent` is the only kind of package so far. It's a `java.lang.instrument` agent.

HeadStart injects its Java backend, which finds the running VM, sets the manifest's properties and
calls `Agent_OnAttach` in `instrument.dll` with the jar's path. The agent's `agentmain` then runs. By
then the game has already loaded its classes, so the agent has to patch loaded classes. Project
Zomboid's does, from 0.2.1.

Calling `Agent_OnAttach` directly works even with `-XX:-EnableDynamicAgentLoading`, which a future Java
will make the default. Java 25 still prints "A Java agent has been loaded dynamically" to the game's
standard error.

Interface 1 fills in these placeholders:

- `{package}`: the package's folder.
- `{data}`: the game's own folder, `%AppData%\com.cameraunlock.desktop\games\<exe name without .exe>\`, or on
  Linux `~/.local/share/com.cameraunlock.desktop/package-data/<exe name without .exe>/`,
  for the agent's settings and log. HeadStart creates it first.
- `{port}`: the UDP port for player 1's tracking. Player 2 is the next port up, and so on. The app picks
  free ports. `headstart-cli inject` uses `--port`, or 4242.

**Jar paths.** `Agent_OnAttach` reads the path in the PC's ANSI code page, not UTF-8. If the code page
can't spell the path, HeadStart uses its short (8.3) name. If the drive doesn't have those, the load
fails and the log says why. The path can't contain `=`, because that's where the agent's options start.

The load is logged in the game's usual backend log, so it shows on the Games page like any other
backend.

## Package settings

A package keeps its settings in a file in its `{data}` folder. To get a settings page in HeadStart, it
ships `cameraunlock-settings.json` at the top of its folder, as another `[[file]]`. cameraunlock-core
generates that from the package's own settings (`cameraunlock_config_schema`), so nobody writes it by
hand.

```json
{
  "schema": 1,
  "file": "CameraUnlock.ini",
  "rows": [
    {
      "section": "General",
      "key": "FieldOfView",
      "label": "Field of view",
      "help": "Vertical field of view of the first person view, in degrees: 40 to 110.",
      "kind": "float",
      "default": "70.0",
      "follows_defaults": false,
      "live": true,
      "writable": true,
      "min": 40,
      "max": 110
    }
  ]
}
```

| Key | What it means |
|---|---|
| `file` | The settings file's name in `{data}`. Letters, digits, `.`, `-` and `_`, ending in `.ini`. |
| `section`, `key` | Printable ASCII with no spaces. |
| `kind` | `bool`, `int`, `float`, `enum`, `text` or `hotkeys`. |
| `min`, `max` | For `int` and `float`, and nothing else. |
| `choices` | For `enum`, and nothing else. The words the file accepts, in printable ASCII with no spaces. |
| `default` | The value when the file doesn't set one, written as the file would write it. |
| `follows_defaults` | The row uses the value in `Defaults.ini` unless the file sets its own. The file says `default` for that. `default` above is then what it gets when `Defaults.ini` has nothing either. |
| `live` | The package picks up a change while the game runs. Otherwise it needs a restart. |
| `writable` | Whether the package changes this row itself. HeadStart ignores it. |

HeadStart refuses the file if it has an unknown key or kind, a default that doesn't fit, or the same
row twice. The dialog says why.

The dialog works whether or not the game is running. HeadStart only changes the row you edited and
leaves the rest of the file exactly as it was. If the file has changed since HeadStart read it, the
write is refused and the dialog shows the new contents. There's still a tiny gap between that check and
the write, and a save the game makes in that gap is lost.

**Reset** writes `default` for a row that follows `Defaults.ini`, and the default value for any other.
If there's no settings file yet, HeadStart makes one with just the rows you changed.

## Where packages are kept

They're in `%LocalAppData%\com.cameraunlock.desktop\packages\`:

```
blobs\<sha256>                       every file downloaded, by its hash
<id>\<version>\                      the package, its files hard linked from blobs
<id>\<version>\cameraunlock-package.toml
<id>\current                         one line: the version HeadStart loads next
<id>\previous                        one line: the version before that
<id>\.dev-current, .dev-previous     the same two for the dev build
.lock                                held by whichever HeadStart has the store open
```

- **Downloads** are written as `<sha256>.part`, and renamed only once the size and hash match. If they
  don't, the file is deleted and the error gives the address and both hashes.
- **A file that's already in `blobs` isn't downloaded again.** A release that only changes the mod's
  code is a 4 MB download, without the art.
- **A version folder is always complete.** It's built as `.part-<version>` and renamed at the end.
- **Reserved names.** A package can't be called `blobs`, a version can't be called `current` or
  `previous`, and no file can replace the manifest.
- **Loading** checks the current version against the catalog. If the catalog lists that version, the
  manifest has to be the signed one.
- **Trying a catalog signed with another key** (`--catalog` with `--key`) needs `--store`, so it never
  touches HeadStart's own packages.

### Two HeadStarts at once

A development build and a release build share the store, and so does `headstart-cli`. Only one can have
it open. `headstart-cli` waits its turn. The app doesn't: it says the store is busy, and Play doesn't
start the game. If the game was already running, turn head tracking on again by hand.

They share the catalog too, and only the one that fetches a new catalog does the background updates
from it. Play still checks for itself.

### Background updates

HeadStart only updates a package in the background if you're on the version the last catalog named for
you: the stable one, or the pre-release if you get those. It leaves a version you chose yourself alone, like a rollback or a `--channel dev` install. It
never downloads a package you haven't used.

### Old versions

HeadStart keeps the current and previous versions and deletes anything older. Each one is renamed to
`.trash-<version>` first, so a half-deleted version is never mistaken for a real one. If a running game
has the files open, they're left whole and HeadStart tries again next time.

You can't delete downloads while one is in progress, or while a game that uses them is running. If
something still can't be deleted, the app says which version.

## Stable and dev

`stable` is a package's latest GitHub release. `dev` is the newest version that's out to be tried and
hasn't been promoted, or its nightly `dev` release if that was built later.

**Release builds of HeadStart use stable, unless the player turns on Pre-release versions for that
game** (`prerelease_games` in `settings.toml`, the `follow_prereleases` command). The game's package
then takes the dev release for as long as it's the later build, and stable again once that has overtaken it.

- A version out to be tried already has its final number, like `0.7.1`. Promoting it changes nothing
  for the players who have it, as it's the same build.
- A nightly is named after the release it was built on, so `0.7.0-nightly.20261223.f28bd3d59` is later
  than `0.7.0` and earlier than `0.7.1`. Any other suffix, like `0.7.0-dev.5`, counts as earlier than
  `0.7.0`.
- It uses the same `current` and `previous` as the released package. An update, a failed download and
  playing offline work the same as they do for a release.
- Turning it off makes the released version current again. After one pre-release that version is still
  on disk as `previous`. After more than one it's downloaded again, without the art.
- Use the switch, not the settings file: going back is done as the switch is turned off.
- A settings file is shared by both versions.

If a package only has a dev release, its tile has no switch, its game isn't turned on, and its page
says there's no stable release.

### Putting out a pre-release

In the package's repo:

1. `pixi run patch` (or `minor`, `major`) runs the tests, sets the version and pushes the tag. The
   Release workflow builds it, publishes it as a GitHub pre-release and has the catalog list it on
   `dev`. Players with Pre-release versions on get it at their next Play, or within six hours if
   HeadStart is running. Nobody else does, and Discord isn't told.
2. `pixi run promote` once it's good. That build becomes the latest release, the catalog lists it on
   `stable` for everyone, and it's announced on Discord. Its notes cover everything since the last
   promoted version.

If it's no good, don't promote it. Fix the problem and run `pixi run patch` again.

`pixi run release-nightly` still puts out a build from between versions. It replaces the repo's `dev`
release and announces it.

**Development builds** (`pixi run dev`, `pixi run build debug`) use stable as well, but also list each
dev release as a separate game, `<game> (dev build)`, among the pre-release games.

- Only Play on that tile loads the dev build. It also works on a game that's already running, as long
  as head tracking isn't on yet. Turned on any other way, the game gets the same package as in a release build.
- Each has its own current and previous version, and deleting one leaves the other.
- Once you've downloaded a dev build, it updates in the background like a stable one. If it misses an
  update, its tile offers it.
- A running game always shows as the normal game, never as its dev build.
- A package with no dev release has no dev build tile.

On the command line, `--channel` picks one, and stable is the default. `--channel dev` uses stable if
there's no dev release. `headstart-cli` only changes `current` and `previous`.

## Telling a backend what to load

Before it injects into a game with a package, HeadStart writes an order file:
`%LocalAppData%\com.cameraunlock.desktop\orders\<pid>.toml`, or `UniversalHeadTracking.<pid>.order.toml`
in a data-dir folder. It names the package's folder and, for a Java agent, the jar and its properties.

The backend reads its own order when it starts, then deletes it. With no order, it uses its profiles.
The order includes the process's start time, so one left behind for an old process with the same id is
deleted instead of used. If injecting fails, HeadStart deletes the order.

## VR

A package that draws its game itself can draw it for a VR headset too. The Java backend gives it where the
player's eyes are, and takes the pictures it drew from there, through the functions in
`native/java/include/headstart_vr.h`. The header is the whole of the agreement, and a package has to work
without the functions, because older versions of HeadStart don't have them.

- The package has VR if it calls them. Once it does, the game's page says so, and the VR key works in the game.
- The Games page lists only games known to work in VR while VR is on. Once somebody has played the released
  package in a headset, add this to the backend's `manifest.toml`, with a comment saying when it was seen. It isn't
  in the catalog or the package's manifest because older versions of HeadStart refuse a key they don't know.

```toml
[[package]]
id = "project-zomboid-headtracking"
seen_in = ["3d", "vr"]
```

The dev tile uses `seen_in` too unless the table gives it a separate list. For example, if only the dev
build supports 3D and VR, set `seen_in = []` and `dev_seen_in = ["3d", "vr"]`. Once those modes are
verified in the released build, move them to `seen_in` and remove `dev_seen_in`.

`uht_java_vr_scene`, built with the Java backend's tests, stands in for a game with such a package. It draws a
known scene through the same functions. `native/java/tests/vr_scene.cpp` says how to run it with a scripted
headset, and `native/java/tests/check-vr-scene.mjs` measures the pictures that come out.

## The repos

- **This repo** has the app, and every engine backend with its profiles.
- **A package repo** has one big mod and its release workflow. The workflow checks the manifest with the
  catalog repo's `pin.py --check`, publishes the release and starts the Pin workflow. Its token can
  start that workflow and read the catalog repo, and nothing else. Nightly dev releases work the same
  way.
- **The catalog repo**, `itsloopyo/cameraunlock-catalog`, has `catalog.signed` and the Pin workflow, and
  serves the file with GitHub Pages. The signing key is its `CATALOG_SIGNING_KEY` secret.
