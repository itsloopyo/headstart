// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! What a game from Flatpak or Snap needs before a backend can run in it. Its sandbox gives it
//! settings and data folders of its own, where the backend looks for HeadStart's.
//!
//! In Snap's they are linked to HeadStart's real ones, which its sandbox lets its games follow.
//! Flatpak's hides those until the player lets the app see them (`allow`), and then shows them
//! in the app's own folders too, so nothing is linked. The app may write the settings, which a
//! hotkey saves, and no more: what it could write it could also change or make a link of, under a
//! game that runs outside the sandbox. Its games' logs and orders stay in the app's own data
//! folder (`Known::for_game`).
//!
//! A backend or helper the sandbox hides, as it hides /usr, is copied into HeadStart's data
//! folder first. A game from neither is left as it is.

use std::path::{Path, PathBuf};
use std::process::Command;
use std::time::Duration;

use sha2::{Digest, Sha256};

use crate::game_files::{Known, BUNDLE_ID};
use crate::process::{host_path, path_inside, variable};
use crate::Error;

/// Where the copies go, in HeadStart's data folder.
const COPIES: &str = "sandbox";
/// What of HeadStart's data folder a game's backend reads, and what it writes.
const READ: [&str; 3] = [COPIES, "packages", "content"];
const WRITTEN: [&str; 2] = ["logs", "orders"];
const SETTINGS: &str = "games";
/// The folder of the Defaults.ini every game reads, in the settings folder.
const DEFAULTS: &str = "CameraUnlock";
/// An earlier copy goes once it is this old and no running program has it open.
const COPY_KEPT: Duration = Duration::from_secs(24 * 60 * 60);

fn io(what: &str, path: &Path, source: std::io::Error) -> Error {
    Error::Io { what: format!("{what} {}", path.display()), source }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Sandbox {
    /// By its app's id.
    Flatpak(String),
    Snap,
}

/// The sandbox the game in `pid` runs in.
pub fn of(pid: u32) -> Result<Option<Sandbox>, Error> {
    if let Some(app) = flatpak_app(pid)? {
        return Ok(Some(Sandbox::Flatpak(app)));
    }
    let Some(config) = config_folder(pid)? else { return Ok(None) };
    for name in ["SNAP_USER_COMMON", "SNAP_USER_DATA"] {
        if absolute(pid, name)?.is_some_and(|snap| config.starts_with(snap)) {
            return Ok(Some(Sandbox::Snap));
        }
    }
    Ok(None)
}

fn absolute(pid: u32, name: &str) -> Result<Option<PathBuf>, Error> {
    Ok(variable(pid, name)?.map(PathBuf::from).filter(|p| p.is_absolute()))
}

fn xdg_folder(pid: u32, name: &str, fallback: &str) -> Result<Option<PathBuf>, Error> {
    if let Some(folder) = absolute(pid, name)? {
        return Ok(Some(folder));
    }
    Ok(absolute(pid, "HOME")?.map(|home| home.join(fallback)))
}

/// The settings and data folders of the game in `pid`, by the paths it has them by.
fn config_folder(pid: u32) -> Result<Option<PathBuf>, Error> {
    xdg_folder(pid, "XDG_CONFIG_HOME", ".config")
}

fn data_folder(pid: u32) -> Result<Option<PathBuf>, Error> {
    xdg_folder(pid, "XDG_DATA_HOME", ".local/share")
}

/// The data folder of the Flatpak app the game in `pid` runs in, where its logs and orders are.
pub(crate) fn flatpak_data(pid: u32) -> Result<Option<PathBuf>, Error> {
    if flatpak_app(pid)?.is_none() {
        return Ok(None);
    }
    let Some(inside) = data_folder(pid)? else { return Ok(None) };
    let data = host_path(pid, &inside);
    let own = data.join(BUNDLE_ID);
    for folder in [own.clone(), own.join("logs"), own.join("orders")] {
        no_link(&folder)?;
    }
    Ok(Some(data))
}

/// Refuses a Flatpak game's log that is a link: the app could have a problem report show a file
/// the sandbox hides from it.
pub(crate) fn check_log(pid: u32, log: &Path) -> Result<(), Error> {
    if flatpak_app(pid)?.is_none() {
        return Ok(());
    }
    no_link(log)
}

fn no_link(path: &Path) -> Result<(), Error> {
    match std::fs::symlink_metadata(path) {
        Ok(m) if m.is_symlink() => Err(Error::Invalid(format!("{} is a link, and HeadStart follows none in a Flatpak app's folder. Delete it", path.display()))),
        Ok(_) => Ok(()),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(()),
        Err(e) => Err(io("looking for", path, e)),
    }
}

/// The Flatpak app the game in `pid` runs in.
pub fn flatpak_app(pid: u32) -> Result<Option<String>, Error> {
    let info = PathBuf::from(format!("/proc/{pid}/root/.flatpak-info"));
    match std::fs::read_to_string(&info) {
        Ok(text) => app_named(&text).map(Some).ok_or_else(|| Error::Invalid(format!("{} names no app", info.display()))),
        Err(e) if matches!(e.kind(), std::io::ErrorKind::NotFound | std::io::ErrorKind::PermissionDenied) => Ok(None),
        Err(e) => Err(io("reading", &info, e)),
    }
}

/// The `name` under [Application]. It goes on a command line, so only an app id's characters do.
fn app_named(info: &str) -> Option<String> {
    let section = info.lines().skip_while(|l| l.trim() != "[Application]").skip(1).take_while(|l| !l.starts_with('['));
    let name = section.filter_map(|l| l.strip_prefix("name=")).next()?.trim();
    let plain = name.starts_with(|c: char| c.is_ascii_alphanumeric()) && name.chars().all(|c| c.is_ascii_alphanumeric() || "._-".contains(c));
    plain.then(|| name.to_string())
}

/// HeadStart's folders that every sandboxed game is to see.
fn folders(known: &Known) -> Vec<PathBuf> {
    let data = known.local.join(BUNDLE_ID);
    let mut folders = vec![known.games(), known.roaming.join(DEFAULTS)];
    folders.extend(READ.iter().map(|f| data.join(f)));
    folders
}

fn make_folders(folders: &[PathBuf]) -> Result<(), Error> {
    folders.iter().try_for_each(|f| std::fs::create_dir_all(f).map_err(|e| io("making the folder", f, e)))
}

/// Refuses a game whose sandbox hides HeadStart's folders from it.
pub fn check(pid: u32, sandbox: &Sandbox) -> Result<(), Error> {
    check_for(pid, sandbox, &Known::from_os()?)
}

fn check_for(pid: u32, sandbox: &Sandbox, known: &Known) -> Result<(), Error> {
    let mut needed = folders(known);
    if *sandbox == Sandbox::Snap {
        needed.extend(WRITTEN.iter().map(|f| known.local.join(BUNDLE_ID).join(f)));
    }
    make_folders(&needed)?;
    let hidden = needed.iter().find(|f| path_inside(pid, f).as_ref() != Some(f));
    match sandbox {
        Sandbox::Flatpak(app) => {
            let config = config_folder(pid)?.ok_or_else(|| homeless(pid))?;
            let shown = |folder: &Path| same_folder(&through_root(pid, &config).join(folder), &known.roaming.join(folder));
            if hidden.is_some() || !shown(&Path::new(BUNDLE_ID).join(SETTINGS)) || !shown(Path::new(DEFAULTS)) {
                return Err(Error::FlatpakClosed { app: app.clone(), pid });
            }
        }
        Sandbox::Snap => {
            if let Some(hidden) = hidden {
                return Err(Error::Invalid(format!("process {pid} runs in a Snap sandbox that hides {}", hidden.display())));
            }
            let [(config, roaming), (data, local)] = own_folders(pid, known)?;
            standing(&config.join(BUNDLE_ID), &roaming.join(BUNDLE_ID))?;
            standing(&data.join(BUNDLE_ID), &local.join(BUNDLE_ID))?;
            if !set_aside(&config, &roaming) {
                standing(&config.join(DEFAULTS), &roaming.join(DEFAULTS))?;
            }
        }
    }
    Ok(())
}

fn homeless(pid: u32) -> Error {
    Error::Invalid(format!("process {pid} names no home folder"))
}

/// Has the game in `pid` find HeadStart's folders, before a backend it loads itself reads them.
pub fn make_reachable(pid: u32) -> Result<(), Error> {
    let Some(sandbox) = of(pid)? else { return Ok(()) };
    check(pid, &sandbox)?;
    link(pid, &sandbox)
}

/// The settings and data folders a Snap game has of its own, each with HeadStart's.
fn own_folders(pid: u32, known: &Known) -> Result<[(PathBuf, PathBuf); 2], Error> {
    let config = config_folder(pid)?.ok_or_else(|| homeless(pid))?;
    let data = data_folder(pid)?.ok_or_else(|| homeless(pid))?;
    Ok([(host_path(pid, &config), known.roaming.clone()), (host_path(pid, &data), known.local.clone())])
}

/// Links a Snap game's own folders to HeadStart's, after `check`.
pub fn link(pid: u32, sandbox: &Sandbox) -> Result<(), Error> {
    if *sandbox != Sandbox::Snap {
        return Ok(());
    }
    let known = Known::from_os()?;
    let [(config, roaming), (data, local)] = own_folders(pid, &known)?;
    link_named(BUNDLE_ID, &config, &roaming)?;
    link_named(BUNDLE_ID, &data, &local)?;
    link_defaults(&config, &roaming)
}

fn through_root(pid: u32, inside: &Path) -> PathBuf {
    PathBuf::from(format!("/proc/{pid}/root")).join(inside.strip_prefix("/").unwrap_or(inside))
}

fn same_folder(a: &Path, b: &Path) -> bool {
    use std::os::unix::fs::MetadataExt;
    let id = |p: &Path| std::fs::metadata(p).map(|m| (m.dev(), m.ino())).ok();
    id(a).is_some() && id(a) == id(b)
}

fn kept_defaults(here: &Path) -> PathBuf {
    here.join(format!("{DEFAULTS}.before-HeadStart"))
}

/// Whether `link_defaults` renames a folder that is there.
fn set_aside(here: &Path, real: &Path) -> bool {
    let folder = here.join(DEFAULTS);
    let own = std::fs::symlink_metadata(&folder).is_ok_and(|m| m.is_dir()) && !same_folder(&folder, &real.join(DEFAULTS));
    own && std::fs::symlink_metadata(kept_defaults(here)).is_err()
}

/// A head tracking mod that ran in the sandbox has made this folder there: it is kept, renamed.
fn link_defaults(here: &Path, real: &Path) -> Result<(), Error> {
    if set_aside(here, real) {
        let folder = here.join(DEFAULTS);
        std::fs::rename(&folder, kept_defaults(here)).map_err(|e| io("renaming", &folder, e))?;
    }
    link_named(DEFAULTS, here, real)
}

fn link_named(name: &str, here: &Path, real: &Path) -> Result<(), Error> {
    let (link, target) = (here.join(name), real.join(name));
    match standing(&link, &target)? {
        Standing::Leads => return Ok(()),
        Standing::Dangling => std::fs::remove_file(&link).map_err(|e| io("deleting the old link", &link, e))?,
        Standing::Nothing => std::fs::create_dir_all(here).map_err(|e| io("making the folder", here, e))?,
    }
    std::os::unix::fs::symlink(&target, &link).map_err(|e| io("linking", &link, e))
}

enum Standing {
    Nothing,
    Leads,
    /// A link to a folder that is gone, as one of HeadStart's is once the home folder has moved.
    Dangling,
}

/// What is where a link to `target` goes. Anything of the player's there is refused.
fn standing(link: &Path, target: &Path) -> Result<Standing, Error> {
    match std::fs::symlink_metadata(link) {
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(Standing::Nothing),
        Err(e) => Err(io("looking for", link, e)),
        Ok(_) if same_folder(link, target) => Ok(Standing::Leads),
        Ok(m) if m.is_symlink() && !link.exists() => Ok(Standing::Dangling),
        Ok(_) => Err(Error::Invalid(format!(
            "{} stands where HeadStart links a Snap game to its settings and logs. Move it away, then turn head tracking on again",
            link.display()
        ))),
    }
}

/// HeadStart's backend at `dll`, or it in a copy of its whole folder where the game in `pid`
/// cannot see it. A DLL that is not in one of HeadStart's backend folders is left where it is.
pub fn backend(pid: u32, dll: &Path) -> Result<PathBuf, Error> {
    if path_inside(pid, dll).is_some() || !is_ours(dll) {
        return Ok(dll.to_path_buf());
    }
    let mut files = Vec::new();
    list(dll.parent().ok_or_else(|| nameless(dll))?, Path::new(""), &mut files)?;
    copy(dll, files, &copies()?)
}

/// The helper at `file`, or a copy of it alone where the game in `pid` cannot see it.
pub fn helper(pid: u32, file: &Path) -> Result<PathBuf, Error> {
    if path_inside(pid, file).is_some() {
        return Ok(file.to_path_buf());
    }
    copy(file, vec![PathBuf::from(file.file_name().ok_or_else(|| nameless(file))?)], &copies()?)
}

/// Whether `dll` is in one of HeadStart's backend folders.
pub fn is_ours(dll: &Path) -> bool {
    dll.with_file_name("manifest.toml").is_file()
}

fn copies() -> Result<PathBuf, Error> {
    Ok(Known::from_os()?.local.join(BUNDLE_ID).join(COPIES))
}

fn nameless(file: &Path) -> Error {
    Error::Invalid(format!("{} is in no named folder", file.display()))
}

/// Copies `files` of `file`'s folder into `copies`, under a name their contents give: a game may
/// have an earlier copy loaded, which is never written over. Returns `file` in the copy.
fn copy(file: &Path, mut files: Vec<PathBuf>, copies: &Path) -> Result<PathBuf, Error> {
    let folder = file.parent().ok_or_else(|| nameless(file))?;
    let name = folder.file_name().ok_or_else(|| nameless(file))?.to_string_lossy().into_owned();
    files.sort();
    let mut hash = Sha256::new();
    for f in &files {
        let from = folder.join(f);
        let bytes = std::fs::read(&from).map_err(|e| io("reading", &from, e))?;
        hash.update(f.to_string_lossy().as_bytes());
        hash.update([0]);
        hash.update((bytes.len() as u64).to_le_bytes());
        hash.update(&bytes);
    }
    let digest: String = hash.finalize().iter().take(8).map(|b| format!("{b:02x}")).collect();
    let copy = copies.join(format!("{name}@{digest}"));
    if !copy.is_dir() {
        std::fs::create_dir_all(copies).map_err(|e| io("making the folder", copies, e))?;
        // Renamed into place whole, so a copy that is there is complete.
        let making = copies.join(format!(".making-{}", std::process::id()));
        if making.exists() {
            std::fs::remove_dir_all(&making).map_err(|e| io("deleting the unfinished copy", &making, e))?;
        }
        for f in &files {
            let to = making.join(f);
            let parent = to.parent().expect("a copied file is in the copy's folder");
            std::fs::create_dir_all(parent).map_err(|e| io("making the folder", parent, e))?;
            std::fs::copy(folder.join(f), &to).map_err(|e| io("writing", &to, e))?;
        }
        if let Err(e) = std::fs::rename(&making, &copy) {
            // Another HeadStart made the same copy meanwhile.
            if !copy.is_dir() {
                return Err(io("naming the copy", &copy, e));
            }
            std::fs::remove_dir_all(&making).map_err(|e| io("deleting", &making, e))?;
        }
        drop_earlier(&name, &copy, copies, COPY_KEPT)?;
    }
    Ok(copy.join(file.file_name().ok_or_else(|| nameless(file))?))
}

/// Deletes the copies of the folder `name` other than `copy`, and unfinished ones, that are
/// `kept` old and that no running program has open.
fn drop_earlier(name: &str, copy: &Path, copies: &Path, kept: Duration) -> Result<(), Error> {
    for e in std::fs::read_dir(copies).map_err(|e| io("reading", copies, e))? {
        let old = e.map_err(|e| io("reading", copies, e))?.path();
        let Some(called) = old.file_name().map(|n| n.to_string_lossy().into_owned()) else { continue };
        let earlier = called.starts_with(".making-") || called.rsplit_once('@').is_some_and(|(of, _)| of == name);
        if !earlier || old == copy {
            continue;
        }
        let made = std::fs::metadata(&old).and_then(|m| m.modified()).map_err(|e| io("reading", &old, e))?;
        if made.elapsed().unwrap_or_default() < kept || open(&format!("/{called}/")) {
            continue;
        }
        std::fs::remove_dir_all(&old).map_err(|e| io("deleting the earlier copy", &old, e))?;
    }
    Ok(())
}

/// Whether a running program has a file from the folder `named` in memory.
fn open(named: &str) -> bool {
    let Ok(processes) = std::fs::read_dir("/proc") else { return true };
    processes.flatten().any(|p| std::fs::read_to_string(p.path().join("maps")).is_ok_and(|maps| maps.contains(named)))
}

/// Every file under `root`, by its path from there.
fn list(root: &Path, under: &Path, files: &mut Vec<PathBuf>) -> Result<(), Error> {
    let folder = root.join(under);
    for e in std::fs::read_dir(&folder).map_err(|e| io("reading", &folder, e))? {
        let e = e.map_err(|e| io("reading", &folder, e))?;
        let path = under.join(e.file_name());
        if root.join(&path).is_dir() {
            list(root, &path, files)?;
        } else {
            files.push(path);
        }
    }
    Ok(())
}

/// Lets the Flatpak app the game in `pid` runs in see HeadStart's folders and Defaults.ini's, and
/// no other of the player's. It holds from the app's next start. Returns the app.
pub fn allow(pid: u32) -> Result<String, Error> {
    if !Path::new(&format!("/proc/{pid}")).exists() {
        return Err(Error::Invalid("the game has closed. Start it again, then allow access".into()));
    }
    let app = flatpak_app(pid)?.ok_or_else(|| Error::Invalid(format!("process {pid} runs in no Flatpak app")))?;
    // Flatpak passes over a folder that is not there when the app starts.
    make_folders(&folders(&Known::from_os()?))?;
    // It shows one within a folder of the app's own only where that folder is there.
    let home = dirs::home_dir().ok_or_else(|| Error::Invalid("there is no home folder".into()))?;
    make_folders(&shown_within(&home, &app))?;
    let out = Command::new("flatpak")
        .args(["override", "--user"])
        .args(shares())
        .arg(&app)
        .output()
        .map_err(|e| Error::Io { what: "starting flatpak".into(), source: e })?;
    if !out.status.success() {
        return Err(Error::Invalid(format!("flatpak override ended with {}: {}", out.status, String::from_utf8_lossy(&out.stderr).trim())));
    }
    Ok(app)
}

fn shown_within(home: &Path, app: &str) -> [PathBuf; 2] {
    ["config", "data"].map(|f| home.join(".var/app").join(app).join(f).join(BUNDLE_ID))
}

fn shares() -> Vec<String> {
    let mut shares = vec![
        format!("--filesystem=xdg-config/{BUNDLE_ID}/{SETTINGS}"),
        format!("--filesystem=xdg-config/{DEFAULTS}"),
    ];
    shares.extend(READ.iter().map(|f| format!("--filesystem=xdg-data/{BUNDLE_ID}/{f}:ro")));
    shares
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::process::linux::tests::start_copy;

    #[test]
    fn a_flatpak_app_is_named_by_its_info_file() {
        let info = "[Application]\nname=com.valvesoftware.Steam\nruntime=x\n\n[Instance]\nname=other\n";
        assert_eq!(app_named(info).as_deref(), Some("com.valvesoftware.Steam"));
        assert_eq!(app_named("[Instance]\nname=other\n"), None);
        assert_eq!(app_named("[Application]\nname=--filesystem=home\n"), None);
        assert_eq!(app_named("[Application]\nname=a b\n"), None);
    }

    #[test]
    fn a_snap_game_s_folder_is_linked_once_and_nothing_of_the_player_s_is_replaced() {
        let dir = tempfile::tempdir().unwrap();
        let (here, real) = (dir.path().join("snap/.config"), dir.path().join(".config"));
        std::fs::create_dir_all(real.join(BUNDLE_ID)).unwrap();
        let link = || link_named(BUNDLE_ID, &here, &real);
        link().unwrap();
        link().unwrap();
        std::fs::write(here.join(BUNDLE_ID).join("x"), b"1").unwrap();
        assert!(real.join(BUNDLE_ID).join("x").is_file());
        // A link left from before the home folder moved.
        std::fs::remove_file(here.join(BUNDLE_ID)).unwrap();
        std::os::unix::fs::symlink(dir.path().join("gone"), here.join(BUNDLE_ID)).unwrap();
        link().unwrap();
        assert!(here.join(BUNDLE_ID).join("x").is_file());
        let taken = dir.path().join("taken");
        std::fs::create_dir_all(taken.join(BUNDLE_ID)).unwrap();
        assert!(link_named(BUNDLE_ID, &taken, &real).unwrap_err().to_string().contains("Move it away"));
        assert!(taken.join(BUNDLE_ID).is_dir());
    }

    #[test]
    fn only_a_path_that_is_there_and_no_link_or_not_there_at_all_is_taken_for_no_link() {
        let dir = tempfile::tempdir().unwrap();
        let (file, link) = (dir.path().join("file"), dir.path().join("link"));
        std::fs::write(&file, "").unwrap();
        std::os::unix::fs::symlink(&file, &link).unwrap();
        no_link(&file).unwrap();
        no_link(&dir.path().join("gone")).unwrap();
        assert!(no_link(&link).unwrap_err().to_string().contains("is a link"));
        // Looking for a path under a file fails, and not with NotFound.
        assert!(matches!(no_link(&file.join("log")), Err(Error::Io { .. })));
    }

    fn program_with(vars: &[(&str, &Path)]) -> std::process::Child {
        let mut sleep = Command::new("sleep");
        sleep.arg("60").env_clear().env("PATH", "/usr/bin:/bin").envs(vars.iter().copied());
        sleep.spawn().unwrap()
    }

    #[test]
    fn only_a_game_whose_folders_are_a_snap_s_is_in_snap() {
        let dir = tempfile::tempdir().unwrap();
        let snap = dir.path().join("snap/steam/common");
        let (inside, elsewhere) = (snap.join(".config"), dir.path().join("rig"));
        for (vars, want) in [
            (vec![("XDG_CONFIG_HOME", inside.as_path()), ("SNAP_USER_COMMON", snap.as_path())], Some(Sandbox::Snap)),
            (vec![("XDG_CONFIG_HOME", elsewhere.as_path())], None),
            // A terminal that is itself a snap hands its variables to what it starts.
            (vec![("XDG_CONFIG_HOME", elsewhere.as_path()), ("SNAP_USER_COMMON", snap.as_path())], None),
        ] {
            let mut game = program_with(&vars);
            let found = of(game.id());
            game.kill().unwrap();
            game.wait().unwrap();
            assert_eq!(found.unwrap(), want, "{vars:?}");
        }
    }

    #[test]
    fn a_mod_s_defaults_in_the_sandbox_are_kept_beside_the_link() {
        let dir = tempfile::tempdir().unwrap();
        let (here, real) = (dir.path().join("snap"), dir.path().join("config"));
        for (folder, text) in [(&here, "mod"), (&real, "headstart")] {
            std::fs::create_dir_all(folder.join(DEFAULTS)).unwrap();
            std::fs::write(folder.join(DEFAULTS).join("Defaults.ini"), text).unwrap();
        }
        link_defaults(&here, &real).unwrap();
        link_defaults(&here, &real).unwrap();
        let read = |folder: &str| std::fs::read_to_string(here.join(folder).join("Defaults.ini")).unwrap();
        assert_eq!((read("CameraUnlock").as_str(), read("CameraUnlock.before-HeadStart").as_str()), ("headstart", "mod"));
    }

    #[test]
    fn flatpak_s_folders_are_made_through_the_links_steam_s_wrapper_leaves() {
        let home = tempfile::tempdir().unwrap();
        let app = home.path().join(".var/app/com.valvesoftware.Steam");
        std::fs::create_dir_all(app.join(".config")).unwrap();
        std::os::unix::fs::symlink(".config", app.join("config")).unwrap();
        make_folders(&shown_within(home.path(), "com.valvesoftware.Steam")).unwrap();
        assert!(app.join(".config").join(BUNDLE_ID).is_dir() && app.join("data").join(BUNDLE_ID).is_dir());
    }

    /// bwrap as Flatpak runs it: the home folder hidden, but for the app's own folder and `shown`.
    fn flatpak_like(root: &Path, shown: &[(PathBuf, PathBuf)]) -> std::process::Child {
        let app = root.join("app");
        let info = root.join("flatpak-info");
        std::fs::write(&info, "[Application]\nname=org.example.App\n").unwrap();
        let mut bwrap = Command::new("bwrap");
        bwrap.args(["--unshare-user", "--die-with-parent"]);
        for f in ["/usr", "/bin", "/lib", "/lib64"] {
            bwrap.args(["--ro-bind-try", f, f]);
        }
        bwrap.args(["--proc", "/proc", "--bind"]).arg(&app).arg(&app).arg("--ro-bind").arg(&info).arg("/.flatpak-info");
        for (from, to) in shown {
            bwrap.arg("--bind").arg(from).arg(to);
        }
        bwrap.args(["sh", "-c", "echo up; read -r _"]);
        bwrap.env("XDG_CONFIG_HOME", app.join("config")).env("XDG_DATA_HOME", app.join("data"));
        let mut child = bwrap.stdin(std::process::Stdio::piped()).stdout(std::process::Stdio::piped()).spawn().unwrap();
        std::io::Read::read_exact(child.stdout.as_mut().unwrap(), &mut [0; 3]).unwrap();
        child
    }

    /// The shell itself, which bwrap started.
    fn inside(bwrap: &std::process::Child) -> u32 {
        let mut pid = bwrap.id();
        while let Some(child) = std::fs::read_to_string(format!("/proc/{pid}/task/{pid}/children")).unwrap().split_whitespace().next() {
            pid = child.parse().unwrap();
        }
        pid
    }

    #[test]
    #[ignore = "needs bwrap and leave to make user namespaces: pixi run test-sandbox"]
    fn a_flatpak_sandbox_is_refused_until_headstart_s_folders_show_in_the_app_s_own() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path();
        let known = Known { roaming: root.join("home/config"), local: root.join("home/share") };
        let app = root.join("app");
        let own = app.join("config");
        let games = Path::new(BUNDLE_ID).join(SETTINGS);
        make_folders(&folders(&known)).unwrap();
        for f in [own.join(&games), own.join(DEFAULTS), app.join("data").join(BUNDLE_ID)] {
            std::fs::create_dir_all(f).unwrap();
        }
        let granted: Vec<_> = folders(&known).into_iter().map(|f| (f.clone(), f)).collect();
        let shown = [(known.games(), own.join(&games)), (known.roaming.join(DEFAULTS), own.join(DEFAULTS))];
        for (binds, open) in [(vec![], false), (granted.clone(), false), ([&granted[..], &shown[..]].concat(), true)] {
            let mut boxed = flatpak_like(root, &binds);
            let pid = inside(&boxed);
            let (found, checked, data) = (of(pid), check_for(pid, &Sandbox::Flatpak("org.example.App".into()), &known), flatpak_data(pid));
            boxed.kill().unwrap();
            boxed.wait().unwrap();
            assert_eq!(found.unwrap(), Some(Sandbox::Flatpak("org.example.App".into())));
            assert_eq!(data.unwrap(), Some(app.join("data")));
            match checked {
                Ok(()) => assert!(open),
                Err(Error::FlatpakClosed { .. }) => assert!(!open),
                Err(e) => panic!("{e}"),
            }
        }
        // A link in the app's folder would lead HeadStart's writes out of it.
        std::os::unix::fs::symlink(known.games(), app.join("data").join(BUNDLE_ID).join("logs")).unwrap();
        let mut boxed = flatpak_like(root, &[]);
        let refused = flatpak_data(inside(&boxed));
        boxed.kill().unwrap();
        boxed.wait().unwrap();
        assert!(refused.unwrap_err().to_string().contains("is a link"));
    }

    #[test]
    fn a_folder_is_copied_once_and_a_changed_one_anew() {
        let dir = tempfile::tempdir().unwrap();
        let (unity, copies) = (dir.path().join("unity"), dir.path().join("sandbox"));
        std::fs::create_dir_all(unity.join("profiles")).unwrap();
        std::fs::write(unity.join("a.dll"), b"1").unwrap();
        std::fs::write(unity.join("profiles/G.toml"), b"p").unwrap();
        let again = || {
            let mut files = Vec::new();
            list(&unity, Path::new(""), &mut files).unwrap();
            copy(&unity.join("a.dll"), files, &copies).unwrap()
        };
        let first = again();
        assert_eq!(std::fs::read(first.with_file_name("profiles").join("G.toml")).unwrap(), b"p");
        assert_eq!(again(), first);
        std::fs::write(unity.join("a.dll"), b"2").unwrap();
        let second = again();
        assert_eq!(std::fs::read(&second).unwrap(), b"2");
        assert!(first.exists(), "a game may be about to load it");
        let alone = copy(&unity.join("a.dll"), vec!["a.dll".into()], &copies).unwrap();
        assert_eq!(std::fs::read_dir(alone.parent().unwrap()).unwrap().count(), 1);
    }

    #[test]
    fn an_earlier_copy_goes_unless_a_program_has_it_open() {
        let dir = tempfile::tempdir().unwrap();
        let copies = dir.path();
        for f in ["unity@1", "unity@2", "unity@3", "unity-il2cpp@1", ".making-1"] {
            std::fs::create_dir_all(copies.join(f)).unwrap();
        }
        std::fs::copy("/usr/bin/sleep", copies.join("unity@2/sleep")).unwrap();
        let mut game = start_copy(Command::new(copies.join("unity@2/sleep")).arg("60"));
        let left = || {
            let mut names: Vec<String> = std::fs::read_dir(copies).unwrap().map(|e| e.unwrap().file_name().to_string_lossy().into_owned()).collect();
            names.sort();
            names
        };
        drop_earlier("unity", &copies.join("unity@3"), copies, COPY_KEPT).unwrap();
        let young = left();
        drop_earlier("unity", &copies.join("unity@3"), copies, Duration::ZERO).unwrap();
        game.kill().unwrap();
        game.wait().unwrap();
        assert_eq!(young.len(), 5);
        assert_eq!(left(), ["unity-il2cpp@1", "unity@2", "unity@3"]);
    }

    #[test]
    fn a_flatpak_app_may_write_only_settings() {
        let shares = shares();
        assert!(shares.iter().all(|s| s.contains(&format!("/{BUNDLE_ID}/")) || s.ends_with("/CameraUnlock")), "{shares:?}");
        let written: Vec<_> = shares.iter().filter(|s| !s.ends_with(":ro")).collect();
        assert_eq!(written, ["--filesystem=xdg-config/com.cameraunlock.desktop/games", "--filesystem=xdg-config/CameraUnlock"]);
    }
}
