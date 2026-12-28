# How HeadStart updates itself

HeadStart downloads new versions by itself and installs them the next time it starts. It never
installs one while you're playing. To get one straight away, press **Restart to update** in Settings.

To decide for yourself, turn off **Auto update** at the top left of the window
(`update_automatically = false` in `settings.toml`). HeadStart then tells you when there's a new
version, and you press **Download** and **Restart to update**.

Only an installed release updates itself. A development build, or a copy you run from another folder,
doesn't. Settings says if yours doesn't.

### Testing an update before it's out

In Settings, click the line under **Updates** that says where the update stands seven times, and
turn on **Test updates**. HeadStart then updates to pre-releases too, the same way as to any release, and
**Check now** looks for one straight away. It stays on until you turn it off, which doesn't
put back the version before: the copy stays on the pre-release until there's something newer. The catalog names the
pre-release in `preview`, which every other copy ignores.

## Game support between versions

HeadStart can also take new and changed games without a full update. It downloads them in the
background and uses them straight away, with no restart. A game you're already playing keeps what it
started with. With **Auto update** off, Settings shows a **Download** button
instead.

A full update takes the place of anything downloaded this way.

## The webcam tracker

The installer you download includes the webcam tracker, so everything works offline. Updates leave it
out, which makes them smaller, and HeadStart keeps the tracker it has. When a new version changes the
tracker, HeadStart downloads the new one in the background the first time that version starts, whether
or not it updates itself. The first update from a version before 0.1.0 downloads it too.

If you press Start on the webcam before it's there, HeadStart tells you how far it's got. If the
download fails, it tries again after ten minutes, or when you press Start.

## On Linux

- **The `.tar.gz`** updates like Windows does, with no password. Keep the `Headstart` folder somewhere
  you can write to, like your home folder, and don't put anything else in it: the whole folder gets
  replaced, so HeadStart leaves it alone if it finds something that isn't its own.
- **The `.deb` and the `.rpm`** ask for your password, because they install for the whole system. HeadStart asks the
  next time you open it. If it started hidden when you logged in, it shows a notification instead. If
  you close the password prompt, HeadStart won't ask again for that version. Press **Try again** in
  Settings when you want it.

## If an update doesn't install

Settings shows the reason, with a **Try again** button that downloads the installer again. HeadStart
won't retry that version by itself, but it will install the next one as normal.

If HeadStart says your copy may be part old and part new, run the installer again.

## The details

HeadStart finds out about new versions from the same signed catalog that lists packages
([packages.md](packages.md)). The catalog gives the version, and the installer's address, size and
SHA-256. It names the `-updater-only` files, which don't carry the webcam tracker. HeadStart only runs
an installer that matches. The steps below are for Windows.
[Linux is further down](#how-it-installs-on-linux).

1. HeadStart fetches the catalog when it starts, every six hours, when you press Play on a game with
   a package, and when a game with a package that was started another way is turned on, unless it
   fetched one in the last five minutes. Every 30 seconds it compares its own version with the
   catalog it has.
2. If there's a newer one, it downloads the installer to
   `%LocalAppData%\com.cameraunlock.desktop\update\Headstart-<version>-setup.exe` and checks it. If
   the download fails, it tries again after ten minutes.
3. The next time HeadStart starts, it runs the installer before it looks at any game. **Restart to
   update** does that at once, but HeadStart refuses while a running game has a backend loaded.
4. The installer runs with its progress window showing and nothing to click (`/P /UPDATE /R`). It
   closes HeadStart, replaces it, closes its window and starts the new version. If HeadStart had
   started hidden with Windows, the installer runs with no window (`/S`) and HeadStart stays hidden.

An "installed" copy is a release build in the folder the installer registered, which is the default
value of `HKCU\Software\itsloopyo\Headstart`. The installer always writes to that folder, so updating
a copy anywhere else would close it without replacing it.

### When the installer stops

Before it closes HeadStart, the installer checks that it can move `backend\` and replace
`headstart-cli.exe` (`src-tauri/installer-hooks.nsh`). If it can't, it exits with code 3 or 4 and
HeadStart keeps running. Under `/UPDATE` these two checks ask nothing: the installer exits at once and
HeadStart's Settings page says why. Anything that goes wrong after the installer has closed HeadStart
is shown in the installer's window, as it is in an install run by hand.

HeadStart notes the version in `update\failed` before it starts the installer, and the new version
clears the note the first time it starts. So an installer that fails after closing HeadStart isn't
run again at every start.

An install that stops part way leaves a `backend.old` folder beside `headstart.exe`. That's how
HeadStart knows to warn you.

### How it installs on Linux

The package is downloaded to `~/.local/share/com.cameraunlock.desktop/update/Headstart-<version>-package`
and checked the same way, and `update/failed` works the same. Nothing installs while a game has a
backend loaded, and HeadStart doesn't load one while it's installing.

- **`.tar.gz`:** `lib/Headstart/files.txt` lists everything in the package. HeadStart only replaces or
  deletes a folder with nothing else in it. It unpacks the new version beside its own folder and runs it with `--version`.
  If that fails, because your system is missing a library it needs for example, the old one stays.
  Otherwise the two folders swap places in one step, HeadStart restarts as the new version, and that
  deletes the old folder. The swap needs a file system that can do it. ext4, Btrfs and XFS can.
- **`.deb` and `.rpm`:** HeadStart runs `headstart-cli install-update` as root through `pkexec`. That
  asks dpkg, then rpm, which of them installed HeadStart, checks the catalog's signature again, copies
  the package to where only root can write, checks the copy against the catalog's `deb` or `rpm` and
  installs it with `apt-get` or `dnf`. So the password only ever installs a newer HeadStart that I
  signed. A catalog from before the `.rpm` names none, and an `.rpm` copy then sees no update. On an
  image-based Fedora (`/run/ostree-booted`), where dnf can't install, an `.rpm` copy doesn't update
  itself.

The code is in `src-tauri/src/update/linux.rs` and `crates/headstart-core/src/update_linux.rs`.

### How game support is downloaded

The catalog's `content` entry (`content_linux` on Linux) names one **content release**: the profiles,
and the engines they were tested with, for one version of HeadStart. HeadStart looks every 30 seconds
whether the catalog it has names a newer one for its own version. The code is in
`src-tauri/src/content.rs` and `crates/headstart-core/src/content/`.

1. It downloads the profiles, about 150 KB, and the engines if they aren't the ones it was installed
   with or already has. Each is one brotli file, checked against the catalog's size and SHA-256.
2. It builds a whole backend folder in
   `%LocalAppData%\com.cameraunlock.desktop\content\<version>-r<revision>` (on Linux, in
   `~/.local/share/com.cameraunlock.desktop/content`). Engines that haven't changed are copied, from
   its own `backend` folder or from the set it's using.
3. It loads that folder the same way it loads its own. If it doesn't load, HeadStart keeps what it
   has, says so in Settings, and leaves that revision alone until it's restarted or you press **Try
   again**. If the download fails, it tries again after ten minutes.
4. From then on every game it turns on gets its engine and profile from there. `headstart-cli` uses it
   too.

A set is only for the copy of HeadStart that downloaded it. A development build, or a copy in another
folder, uses its own `backend`. Old sets are deleted when HeadStart starts, unless a running game has
a backend loaded. Uninstalling on Windows deletes the whole `content` folder, unless something has a
file in it open.

### The webcam tracker's pack

`release.yml` builds HeadStart with the address, size and SHA-256 of a pack of the tracker's files
(`HEADSTART_WEBCAM_PACK`), and HeadStart unpacks it in `content\webcam-<sha256>`. The full
installer carries the pack as `webcam.pack`, and HeadStart only downloads it if that isn't there or
isn't the right one. The pack is on a GitHub release of
its own, `webcam-windows-<key>` or `webcam-linux-<key>`. The key is a hash of everything the pack is
made from, so versions share one until that changes. Don't delete the ones the current
versions name: installed copies download them. The packs of v0.1.0 to v0.2.0, which carried version 1.0
of the Headshot Model Licence, were deleted in December 2026, so a copy that old
with neither the tracker nor a working `webcam.pack` has to update HeadStart to get one.

### The log

Every step is in `%LocalAppData%\com.cameraunlock.desktop\logs\headstart.log`. If it's over 1 MiB when
HeadStart starts, it's moved to `headstart.prev.log`.

## Releasing

`release.yml` builds the tag for Windows and Linux. Once both have built, and the new Windows installer
has updated the latest release on a clean machine, it publishes the installer, the `.deb`, the
`.rpm` and the `.tar.gz` as one GitHub pre-release. Only a copy with Test updates on is offered a pre-release.
`pixi run promote vX.Y.Z` (`promote.yml`) makes it the latest release, then starts the catalog repo's
Pin workflow and waits for the live catalog to name the new version. The steps are in
[development.md](development.md#releasing).

For game support between versions, `pixi run release-content` pushes a tag `content-X.Y.Z-rN` and
`content.yml` builds it. The steps are in
[development.md](development.md#releasing-games-without-a-new-version).

- The catalog names HeadStart's release because its `packages.toml` has an `[app]` table. See the
  catalog repo's README.
- A version can't be reused. The catalog refuses a version it has already pinned with different
  files, and any version lower than the one it names.
