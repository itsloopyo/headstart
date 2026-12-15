// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Loads a backend DLL into a Windows game that Wine or Proton runs on Linux. The backend is
//! the Windows DLL Headstart loads on Windows, and it is loaded the same way, with LoadLibraryW
//! on a remote thread, by the Windows build of headstart-cli (wine_load.rs) run in the game's own
//! Wine session: the game's Wine, prefix and synchronisation settings, so it joins the
//! wineserver the game runs under. The checks before the load are made here, from /proc.
//!
//! The helper comes in both sizes, and a game gets the one of its own: from a 64-bit process
//! Wine refuses the module snapshot of a 32-bit one (ERROR_PARTIAL_COPY).
//!
//! A Proton game runs in the Steam Linux Runtime's container, which sees the home folder where
//! the host does and the host's /usr under /run/host. The helper is started inside that
//! container, and it and the game are handed every file by the path the container shows it at.
//! Started outside, Wine looks for the helper's own file on the host and then has the game's
//! wineserver open it in the container, so a HeadStart installed under /usr, which the two see
//! at different paths, loads into no game.

use std::fs::File;
use std::io::Read;
use std::os::fd::AsRawFd;
use std::os::unix::process::CommandExt;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::time::{Duration, Instant};

use crate::process::{self, host_path, is_x86, module_names, path_inside, root_drive, wine_prefix};
use crate::Error;

/// How long the helper may take: Wine's start in the session, then the 30 s it gives the
/// game's LoadLibraryW, as `inject` on Windows does.
const HELPER_TIMEOUT: Duration = Duration::from_secs(60);
const LOAD_TIMEOUT_SECS: u32 = 30;

/// Names the Windows headstart-cli.exe to run in a 64-bit game's session, over the places
/// `helper` looks.
pub const HELPER_VARIABLE: &str = "HEADSTART_WINE_HELPER";
/// Names the 32-bit headstart-cli-x86.exe to run in a 32-bit game's session, likewise.
pub const HELPER_X86_VARIABLE: &str = "HEADSTART_WINE_HELPER_X86";
const HELPER_X64: &str = "headstart-cli.exe";
const HELPER_X86: &str = "headstart-cli-x86.exe";

/// Whether a module with this DLL's file name is loaded in the process.
pub fn is_loaded(pid: u32, dll: &Path) -> Result<bool, Error> {
    let name = dll.file_name().ok_or_else(|| Error::Invalid(format!("{} names no file", dll.display())))?;
    let name = name.to_string_lossy();
    Ok(module_names(pid)?.iter().any(|m| m.eq_ignore_ascii_case(&name)))
}

/// The backend DLL the game in `pid` loaded: a copy of `bundled` by its file name, wherever
/// it was loaded from, or `bundled` while none is.
pub fn loaded_dll(pid: u32, bundled: &Path) -> Result<PathBuf, Error> {
    let name = bundled.file_name().ok_or_else(|| Error::Invalid(format!("{} names no file", bundled.display())))?;
    Ok(process::module_path(pid, &name.to_string_lossy())?.unwrap_or_else(|| bundled.to_path_buf()))
}

/// Refuses what `inject` would refuse before it touches the game: a DLL that is not there, one
/// already loaded, one whose bitness is not the game's, or a game whose Wine session cannot be
/// joined. A caller that writes files for the game runs this first, so a refused load leaves
/// nothing behind.
pub fn check(pid: u32, dll: &Path) -> Result<(), Error> {
    if process::is_native_java(pid) {
        return crate::inject_java::check(pid, dll);
    }
    let (full, x86) = resolve(pid, dll)?;
    let session = Session::of(pid)?;
    load_path(pid, &full)?;
    let helper = helper(x86)?;
    if session.container.is_some() {
        seen_at(pid, &helper)?;
    }
    Ok(())
}

fn resolve(pid: u32, dll: &Path) -> Result<(PathBuf, bool), Error> {
    let full = std::path::absolute(dll).map_err(|e| Error::Io { what: format!("resolving {}", dll.display()), source: e })?;
    if !full.is_file() {
        return Err(Error::Invalid(format!("backend DLL not found: {}", full.display())));
    }
    if is_loaded(pid, &full)? {
        return Err(Error::AlreadyLoaded { pid, dll: full.display().to_string() });
    }
    let x86 = is_x86(pid)?;
    let dll_x86 = dll_is_x86(&full)?;
    if dll_x86 != x86 {
        return Err(Error::Invalid(format!("{} is a {} DLL and process {pid} is {}", full.display(), bits(dll_x86), bits(x86))));
    }
    Ok((full, x86))
}

pub fn inject(pid: u32, dll: &Path) -> Result<(), Error> {
    if process::is_native_java(pid) {
        return crate::inject_java::inject(pid, dll);
    }
    let (full, x86) = resolve(pid, dll)?;
    let session = Session::of(pid)?;
    let (dll_inside, load_as) = load_path(pid, &full)?;
    let helper = helper(x86)?;
    // The helper reads both where it runs.
    let (helper, dll_read) = if session.container.is_some() { (seen_at(pid, &helper)?, dll_inside) } else { (helper, full.clone()) };
    let exe = process::exe_path(pid)?;
    let started = process::started(pid)?;

    let mut command = Command::new(&session.wine);
    command
        .arg(&helper)
        .args(["--json", "wine-load", "--exe"])
        .arg(&exe)
        .args(["--started", &started.to_string(), "--dll"])
        .arg(&dll_read)
        .args(["--load-as", &load_as]);
    // Headstart's own Wine settings, if it has any, are not the game's.
    for (k, _) in std::env::vars_os() {
        if k.to_string_lossy().starts_with("WINE") || k == "LD_PRELOAD" {
            command.env_remove(k);
        }
    }
    command.envs(session.env.iter().map(|(k, v)| (k, v))).env("WINEDEBUG", "-all");
    // Its working folder is somewhere Wine can show it as a drive path. (In a container it is
    // the container's root, which entering one makes it.)
    command.current_dir(std::env::temp_dir());
    let place = if session.container.is_some() { "inside the game's container" } else { "in the game's Wine session" };
    if let Some(container) = session.container {
        container.enter(&mut command);
    }
    let mut child = command
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .spawn()
        .map_err(|e| Error::Io { what: format!("starting {} {place}", session.wine.display()), source: e })?;

    let deadline = Instant::now() + HELPER_TIMEOUT;
    let status = loop {
        if let Some(status) = child.try_wait().map_err(|e| Error::Io { what: "waiting for the Wine helper".into(), source: e })? {
            break status;
        }
        if Instant::now() >= deadline {
            // The load thread may still be running in the game; the backend it starts then runs.
            let _ = child.kill();
            let _ = child.wait();
            return Err(Error::LoadTimedOut { pid, secs: HELPER_TIMEOUT.as_secs() as u32 });
        }
        std::thread::sleep(Duration::from_millis(50));
    };
    let mut out = String::new();
    let mut err = String::new();
    if let Some(mut s) = child.stdout.take() {
        let _ = s.read_to_string(&mut out);
    }
    if let Some(mut s) = child.stderr.take() {
        let _ = s.read_to_string(&mut err);
    }
    let reply = out.lines().rev().find_map(|l| serde_json::from_str::<serde_json::Value>(l.trim()).ok());
    match reply {
        Some(v) if v.get("windows_pid").is_some() && status.success() => Ok(()),
        Some(v) if v.get("error").is_some() => {
            let message = v["error"]["message"].as_str().unwrap_or("the Wine helper failed").to_string();
            Err(match v["error"]["kind"].as_str() {
                Some("already-loaded") => Error::AlreadyLoaded { pid, dll: full.display().to_string() },
                Some("timed-out") => Error::LoadTimedOut { pid, secs: LOAD_TIMEOUT_SECS },
                _ => Error::Invalid(format!("in the game's Wine session: {message}")),
            })
        }
        _ => {
            // Wine says on stdout why it started no program.
            let said = out.lines().chain(err.lines()).map(str::trim).filter(|l| !l.is_empty() && !l.contains("Fontconfig")).collect::<Vec<_>>().join("; ");
            Err(Error::Invalid(format!(
                "the Wine helper {} ended with {status} and no answer{}",
                helper.display(),
                if said.is_empty() { String::new() } else { format!(": {said}") }
            )))
        }
    }
}

/// The game's Wine, the environment that joins its session and the container the helper
/// starts in, if the game runs in one. `wine` is the path where the helper starts.
struct Session {
    wine: PathBuf,
    env: Vec<(String, String)>,
    container: Option<Container>,
}

/// The namespaces of a game that does not see this process's files: the Steam Linux Runtime
/// starts a Proton game in a user and a mount namespace of its own.
struct Container {
    user: File,
    mount: File,
}

impl Container {
    /// None for a game in this process's user namespace. It sees this process's files, or has
    /// mounts of its own that only an administrator may enter: the helper then starts here.
    fn of(pid: u32) -> Result<Option<Container>, Error> {
        let game = pid.to_string();
        let name = |of: &str, kind: &str| format!("/proc/{of}/ns/{kind}");
        let read = |of: &str, kind: &str| {
            std::fs::read_link(name(of, kind)).map_err(|e| Error::Io { what: format!("reading {}", name(of, kind)), source: e })
        };
        let open = |kind: &str| File::open(name(&game, kind)).map_err(|e| Error::Io { what: format!("opening {}", name(&game, kind)), source: e });
        if read(&game, "user")? == read("self", "user")? || read(&game, "mnt")? == read("self", "mnt")? {
            return Ok(None);
        }
        Ok(Some(Container { user: open("user")?, mount: open("mnt")? }))
    }

    /// Has `command` start inside the container. One that may not be entered fails the start
    /// with the system's refusal.
    fn enter(self, command: &mut Command) {
        let join = move || {
            // The user namespace first: it is what allows the other.
            for (ns, kind) in [(&self.user, libc::CLONE_NEWUSER), (&self.mount, libc::CLONE_NEWNS)] {
                // SAFETY: setns is a system call on a descriptor this closure owns.
                if unsafe { libc::setns(ns.as_raw_fd(), kind) } != 0 {
                    return Err(std::io::Error::last_os_error());
                }
            }
            Ok(())
        };
        // SAFETY: between fork and exec the closure makes system calls only: it takes no lock
        // and allocates nothing.
        unsafe { command.pre_exec(join) };
    }
}

impl Session {
    fn of(pid: u32) -> Result<Session, Error> {
        let prefix = wine_prefix(pid)?;
        if !server_socket(&prefix).is_some_and(|s| s.exists()) {
            return Err(Error::Invalid(format!(
                "the wineserver of process {pid}'s prefix {} cannot be reached from here (Steam from Flatpak or Snap keeps it in a sandbox of its own), so HeadStart cannot load into it",
                prefix.display()
            )));
        }
        let wine = wine_of(pid)?;
        // The game's Wine settings, which must match its wineserver's (the synchronisation
        // primitives above all), without what only its own start reads.
        const OWN: [&str; 6] = ["WINESERVERSOCKET", "WINELOADERNOEXEC", "WINEPRELOADRESERVE", "WINE_LD_PRELOAD", "WINEDEBUG", "WINEDLLOVERRIDES"];
        let mut env: Vec<(String, String)> = process::environment(pid)?
            .into_iter()
            .filter(|(k, _)| k.starts_with("WINE") && !OWN.contains(&k.as_str()))
            .collect();
        if !env.iter().any(|(k, _)| k == "WINEPREFIX") {
            env.push(("WINEPREFIX".into(), prefix.display().to_string()));
        }
        // Should anything in Wine start a prefix update, it installs no Mono or Gecko.
        env.push(("WINEDLLOVERRIDES".into(), "mscoree,mshtml=".into()));
        let container = Container::of(pid)?;
        let wine = if container.is_some() { wine } else { host_path(pid, &wine) };
        Ok(Session { wine, env, container })
    }
}

/// The socket a prefix's running wineserver listens on: Wine names its folder by the prefix
/// folder's device and inode, under /tmp/.wine-<uid>.
fn server_socket(prefix: &Path) -> Option<PathBuf> {
    use std::os::unix::fs::MetadataExt;
    let m = std::fs::metadata(prefix).ok()?;
    let uid = unsafe { libc::getuid() };
    Some(PathBuf::from(format!("/tmp/.wine-{uid}/server-{:x}-{:x}/socket", m.dev(), m.ino())))
}

/// The wine launcher of the Wine that runs the game, as the game sees it: the bin/wine above
/// the loader it runs through (Proton's files/bin/wine, or /usr/bin/wine).
fn wine_of(pid: u32) -> Result<PathBuf, Error> {
    let loader = std::fs::read_link(format!("/proc/{pid}/exe"))
        .map_err(|e| Error::Io { what: format!("reading the program process {pid} runs"), source: e })?;
    for dir in loader.ancestors().skip(1) {
        let wine = dir.join("bin/wine");
        if host_path(pid, &wine).is_file() {
            return Ok(wine);
        }
    }
    Err(Error::Invalid(format!("no bin/wine above {}, the Wine loader process {pid} runs", loader.display())))
}

/// The path the game's mount namespace shows a file of HeadStart's at.
fn seen_at(pid: u32, file: &Path) -> Result<PathBuf, Error> {
    path_inside(pid, file).ok_or_else(|| {
        Error::Invalid(format!(
            "process {pid} cannot see {}: its container shows neither that folder nor the host's /usr. Install HeadStart in your home folder",
            file.display()
        ))
    })
}

/// The paths the game knows `dll` by: its path in the game's mount namespace, and the Windows
/// path the game opens it by, through the drive the game's prefix maps the Unix root to.
fn load_path(pid: u32, dll: &Path) -> Result<(PathBuf, String), Error> {
    let inside = seen_at(pid, dll)?;
    let prefix = wine_prefix(pid)?;
    let drive = root_drive(&prefix)
        .ok_or_else(|| Error::Invalid(format!("no drive in the Wine prefix {} maps the Unix root /", prefix.display())))?;
    let windows = format!("{drive}{}", inside.to_string_lossy().replace('/', "\\"));
    Ok((inside, windows))
}

static BUNDLED: std::sync::OnceLock<PathBuf> = std::sync::OnceLock::new();

/// The helper an installed app carries among its resources, which are not beside its
/// executable on Linux (a .deb puts them in /usr/lib/<app>); looked at first. Set once.
pub fn set_bundled_helper(path: PathBuf) {
    let _ = BUNDLED.set(path);
}

/// The Windows headstart-cli of the game's size, which loads the backend in its session:
/// headstart-cli.exe for a 64-bit game, headstart-cli-x86.exe for a 32-bit one. The one its
/// variable (HEADSTART_WINE_HELPER, HEADSTART_WINE_HELPER_X86) names, else the first of these
/// that is there: beside the app's bundled helper (`set_bundled_helper`), in wine/ beside this
/// program, in a package's lib/Headstart/wine, and, in a cargo build's target folder, the
/// Windows build beside it. Each place is asked for the size the game needs, so a folder that
/// holds only the other size, such as one an older build left, is passed over.
pub fn helper(x86: bool) -> Result<PathBuf, Error> {
    let (variable, name) = if x86 { (HELPER_X86_VARIABLE, HELPER_X86) } else { (HELPER_VARIABLE, HELPER_X64) };
    if let Some(p) = std::env::var_os(variable) {
        let p = PathBuf::from(p);
        return if p.is_file() { Ok(p) } else { Err(Error::Invalid(format!("{variable} names {}, which is not there", p.display()))) };
    }
    let exe = std::env::current_exe().map_err(|e| Error::Io { what: "finding this program".into(), source: e })?;
    let dir = exe.parent().ok_or_else(|| Error::Invalid("this program has no folder".into()))?;
    let tried = helper_places(BUNDLED.get().map(PathBuf::as_path), dir, name);
    tried.iter().find(|p| p.is_file()).cloned().ok_or_else(|| {
        Error::Invalid(format!(
            "the {} Windows {name} that loads backends into {} games under Wine is missing; looked at {}",
            bits(x86),
            bits(x86),
            tried.iter().map(|p| p.display().to_string()).collect::<Vec<_>>().join(", ")
        ))
    })
}

/// Where `helper` looks for the helper called `name`, in order, for a program in `dir`.
fn helper_places(bundled: Option<&Path>, dir: &Path, name: &str) -> Vec<PathBuf> {
    let mut tried: Vec<PathBuf> = bundled.map(|b| b.with_file_name(name)).into_iter().collect();
    tried.push(dir.join("wine").join(name));
    // A package's own headstart-cli is in lib/Headstart/bin.
    tried.push(dir.with_file_name("wine").join(name));
    // target/<profile>/headstart: wine-helper.sh puts both sizes in target/x86_64-pc-windows-msvc/<profile>.
    if let (Some(profile), Some(target)) = (dir.file_name(), dir.parent()) {
        let windows = target.join("x86_64-pc-windows-msvc");
        tried.push(windows.join(profile).join(name));
        tried.push(windows.join("release").join(name));
    }
    tried.dedup();
    tried
}

fn bits(x86: bool) -> &'static str {
    if x86 {
        "32-bit"
    } else {
        "64-bit"
    }
}

/// Whether a DLL on disk is built for x86, from its PE header. Any machine but x86 and
/// x64 is refused.
fn dll_is_x86(dll: &Path) -> Result<bool, Error> {
    let mut head = Vec::new();
    std::fs::File::open(dll)
        .and_then(|f| f.take(64 * 1024).read_to_end(&mut head))
        .map_err(|e| Error::Io { what: format!("reading {}", dll.display()), source: e })?;
    let bad = || Error::Invalid(format!("{} is not a PE image", dll.display()));
    let at = |o: usize, n: usize| head.get(o..o + n).ok_or_else(bad);
    if at(0, 2)? != b"MZ" {
        return Err(bad());
    }
    let pe = u32::from_le_bytes(at(0x3C, 4)?.try_into().unwrap()) as usize;
    if at(pe, 4)? != b"PE\0\0" {
        return Err(bad());
    }
    match u16::from_le_bytes(at(pe + 4, 2)?.try_into().unwrap()) {
        0x014C => Ok(true),
        0x8664 => Ok(false),
        m => Err(Error::Invalid(format!("{} is built for machine {m:#06x}, neither x86 nor x64", dll.display()))),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_prefix_s_server_socket_is_named_by_its_folder() {
        let dir = tempfile::tempdir().unwrap();
        let socket = server_socket(dir.path()).unwrap().display().to_string();
        assert!(socket.starts_with(&format!("/tmp/.wine-{}/server-", unsafe { libc::getuid() })), "{socket}");
        assert!(socket.ends_with("/socket"));
    }

    #[test]
    fn each_place_is_asked_for_the_helper_of_the_game_s_size() {
        let dir = tempfile::tempdir().unwrap();
        let target = dir.path().join("target");
        let release = target.join("release");
        let windows = target.join("x86_64-pc-windows-msvc").join("release");
        std::fs::create_dir_all(release.join("wine")).unwrap();
        std::fs::create_dir_all(&windows).unwrap();
        // An older build left a 64-bit helper alone in wine/; the build's own folder has both.
        std::fs::write(release.join("wine").join(HELPER_X64), b"").unwrap();
        std::fs::write(windows.join(HELPER_X64), b"").unwrap();
        std::fs::write(windows.join(HELPER_X86), b"").unwrap();
        let first = |name| helper_places(None, &release, name).into_iter().find(|p| p.is_file());
        assert_eq!(first(HELPER_X64), Some(release.join("wine").join(HELPER_X64)));
        assert_eq!(first(HELPER_X86), Some(windows.join(HELPER_X86)));
        let bundled = dir.path().join("res").join("wine").join(HELPER_X64);
        assert_eq!(helper_places(Some(&bundled), &release, HELPER_X86)[0], bundled.with_file_name(HELPER_X86));
    }

    #[test]
    fn a_game_that_sees_this_process_s_files_has_no_container() {
        assert!(Container::of(std::process::id()).unwrap().is_none());
    }

    /// A stand-in for the Steam Linux Runtime: bwrap puts `sleep` in a user and a mount
    /// namespace of its own, where a folder of this test's is empty.
    #[test]
    #[ignore = "needs bwrap and leave to make user namespaces, which a CI runner may not give"]
    fn a_command_entered_into_a_game_s_container_sees_the_container_s_files() {
        let dir = tempfile::tempdir().unwrap();
        let marker = dir.path().join("marker");
        std::fs::write(&marker, b"").unwrap();
        struct Held(std::process::Child);
        impl Drop for Held {
            fn drop(&mut self) {
                self.0.kill().unwrap();
                self.0.wait().unwrap();
            }
        }
        let bwrap = Held(
            Command::new("bwrap")
                .args(["--unshare-user", "--die-with-parent", "--bind", "/", "/", "--tmpfs"])
                .arg(dir.path())
                .args(["sleep", "60"])
                .spawn()
                .unwrap(),
        );
        let sees_marker = |enter: Option<Container>| {
            let mut test = Command::new("test");
            test.arg("-e").arg(&marker);
            if let Some(container) = enter {
                container.enter(&mut test);
            }
            test.status().unwrap().success()
        };
        let deadline = Instant::now() + Duration::from_secs(10);
        let inside = loop {
            let children = std::fs::read_to_string(format!("/proc/{0}/task/{0}/children", bwrap.0.id())).unwrap();
            let sleeping = children.split_whitespace().map(|p| p.parse::<u32>().unwrap()).find(|p| {
                std::fs::read(format!("/proc/{p}/cmdline")).is_ok_and(|c| c.starts_with(b"sleep\0"))
            });
            match sleeping {
                Some(pid) => break pid,
                None if Instant::now() < deadline => std::thread::sleep(Duration::from_millis(20)),
                None => panic!("bwrap started no sleep: {children:?}"),
            }
        };
        let container = Container::of(inside).unwrap().expect("bwrap's namespaces are its own");
        let (entered, outside) = (sees_marker(Some(container)), sees_marker(None));
        assert!(outside && !entered, "outside {outside}, entered {entered}");
    }

    #[test]
    fn this_test_process_is_refused_as_no_wine_program() {
        let err = check(std::process::id(), Path::new("/proc/self/exe")).unwrap_err().to_string();
        assert!(err.contains("not a PE image") || err.contains("not a Windows program"), "{err}");
    }
}
