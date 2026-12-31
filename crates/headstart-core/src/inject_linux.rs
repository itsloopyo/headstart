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
//! at different paths, loads into no game. Steam from Flatpak runs its games in a sandbox with
//! process ids and a /tmp of its own as well, and Wine starts there only with both.

use std::fs::File;
use std::io::Read;
use std::os::fd::AsRawFd;
use std::os::unix::process::CommandExt;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::time::{Duration, Instant};

use crate::process::{self, host_path, is_x86, module_names, path_inside, root_drive, wine_prefix};
use crate::{sandbox, Error};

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
    let helper = helper(x86)?;
    if let Some(sandbox) = session.sandbox(pid)? {
        // `inject` copies what this one hides.
        sandbox::check(pid, &sandbox)?;
        if !sandbox::is_ours(&full) {
            seen_at(pid, &full)?;
        }
        return game_root(pid).map(|_| ());
    }
    load_path(pid, &full)?;
    if session.container.is_some() {
        seen_at(pid, &helper)?;
    }
    Ok(())
}

fn resolve(pid: u32, dll: &Path) -> Result<(PathBuf, bool), Error> {
    crate::scs::check_not_plugin(dll)?;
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
    let mut helper = helper(x86)?;
    let mut visible = full.clone();
    if let Some(sandbox) = session.sandbox(pid)? {
        sandbox::check(pid, &sandbox)?;
        sandbox::link(pid, &sandbox)?;
        visible = sandbox::backend(pid, &full)?;
        helper = sandbox::helper(pid, &helper)?;
    }
    let (dll_inside, load_as) = load_path(pid, &visible)?;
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
/// starts a Proton game in a user and a mount namespace of its own, and Flatpak in a process
/// id namespace too.
struct Container {
    /// Each namespace with its setns flag, in the order they are joined.
    joins: Vec<(File, libc::c_int)>,
    own_pids: bool,
}

impl Container {
    /// None for a game in this process's user namespace. It sees this process's files, or has
    /// mounts of its own that only an administrator may enter: the helper then starts here.
    fn of(pid: u32) -> Result<Option<Container>, Error> {
        let game = pid.to_string();
        let name = |of: &str, kind: &str| format!("/proc/{of}/ns/{kind}");
        let open = |of: &str, kind: &str| File::open(name(of, kind)).map_err(|e| Error::Io { what: format!("opening {}", name(of, kind)), source: e });
        let own_user = open("self", "user")?;
        let user = open(&game, "user")?;
        if same_namespace(&user, &own_user)? || same_namespace(&open(&game, "mnt")?, &open("self", "mnt")?)? {
            return Ok(None);
        }
        let own_pids = !same_namespace(&open(&game, "pid")?, &open("self", "pid")?)?;
        let kinds: &[(&str, libc::c_int)] = if own_pids { &[("pid", libc::CLONE_NEWPID), ("mnt", libc::CLONE_NEWNS)] } else { &[("mnt", libc::CLONE_NEWNS)] };
        let mut joins = Vec::new();
        let mut in_user = own_user;
        // A namespace is joined from the user namespace it was made in, which in a container
        // within a container is not the game's own. A user namespace cannot be joined twice.
        for (kind, flag) in kinds {
            let namespace = open(&game, kind)?;
            let owner = owner(&namespace, &name(&game, kind))?;
            if !same_namespace(&owner, &in_user)? {
                in_user = owner.try_clone().map_err(|e| Error::Io { what: "keeping a namespace open".into(), source: e })?;
                joins.push((owner, libc::CLONE_NEWUSER));
            }
            joins.push((namespace, *flag));
        }
        if !same_namespace(&user, &in_user)? {
            joins.push((user, libc::CLONE_NEWUSER));
        }
        Ok(Some(Container { joins, own_pids }))
    }

    /// Has `command` start inside the container. One that may not be entered fails the start
    /// with the system's refusal.
    fn enter(self, command: &mut Command) {
        let join = move || {
            for (namespace, flag) in &self.joins {
                // SAFETY: setns is a system call on a descriptor this closure owns.
                if unsafe { libc::setns(namespace.as_raw_fd(), *flag) } != 0 {
                    return Err(std::io::Error::last_os_error());
                }
            }
            if self.own_pids {
                // SAFETY: this is the child of a fork, with one thread.
                unsafe { continue_in_a_child()? };
            }
            Ok(())
        };
        // SAFETY: between fork and exec the closure allocates nothing and takes no lock of this
        // program's. Its own fork takes libc's, which the first fork left free in the child.
        unsafe { command.pre_exec(join) };
    }
}

/// A joined process id namespace holds the children of the process that joined it, never that
/// process. Returns in a child; the caller stays behind, and ends as the child does.
///
/// # Safety
/// Only between fork and exec.
unsafe fn continue_in_a_child() -> std::io::Result<()> {
    // The process that stays behind needs it, where a refusal could no longer be reported: one
    // that kept spawn's pipe would hold spawn until the helper ended. This range is empty.
    if libc::syscall(libc::SYS_close_range, libc::c_uint::MAX, libc::c_uint::MAX, 0) != 0 {
        return Err(std::io::Error::last_os_error());
    }
    match libc::fork() {
        -1 => Err(std::io::Error::last_os_error()),
        0 => {
            // `inject` kills the process that stays behind when the helper takes too long.
            if libc::prctl(libc::PR_SET_PDEATHSIG, libc::SIGKILL) != 0 {
                return Err(std::io::Error::last_os_error());
            }
            Ok(())
        }
        child => {
            // Command::spawn waits until every copy of a pipe of its own is closed.
            libc::syscall(libc::SYS_close_range, 0, libc::c_uint::MAX, 0);
            let mut status = 0;
            while libc::waitpid(child, &mut status, 0) == -1 {
                if std::io::Error::last_os_error().raw_os_error() != Some(libc::EINTR) {
                    libc::_exit(127);
                }
            }
            libc::_exit(if libc::WIFEXITED(status) { libc::WEXITSTATUS(status) } else { 128 + libc::WTERMSIG(status) })
        }
    }
}

fn same_namespace(a: &File, b: &File) -> Result<bool, Error> {
    use std::os::unix::fs::MetadataExt;
    let id = |f: &File| f.metadata().map(|m| (m.dev(), m.ino())).map_err(|e| Error::Io { what: "reading a namespace".into(), source: e });
    Ok(id(a)? == id(b)?)
}

/// The user namespace that `namespace`, opened from `name`, was made in.
fn owner(namespace: &File, name: &str) -> Result<File, Error> {
    use std::os::fd::FromRawFd;
    const NS_GET_USERNS: libc::c_ulong = 0xb701;
    // SAFETY: the ioctl takes no argument and returns a new descriptor, which the File then owns.
    unsafe {
        let fd = libc::ioctl(namespace.as_raw_fd(), NS_GET_USERNS as _);
        if fd < 0 {
            return Err(Error::Io { what: format!("finding what {name} belongs to"), source: std::io::Error::last_os_error() });
        }
        Ok(File::from_raw_fd(fd))
    }
}

impl Session {
    /// The Flatpak or Snap sandbox the game's container is of.
    fn sandbox(&self, pid: u32) -> Result<Option<sandbox::Sandbox>, Error> {
        if self.container.is_none() {
            return Ok(None);
        }
        sandbox::of(pid)
    }

    fn of(pid: u32) -> Result<Session, Error> {
        let prefix = wine_prefix(pid)?;
        let container = Container::of(pid)?;
        if !server_runs(pid, &prefix, container.is_some()) {
            return Err(Error::Invalid(format!(
                "the wineserver of process {pid}'s prefix {} cannot be reached from here, so HeadStart cannot load into it",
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
        let wine = if container.is_some() { wine } else { host_path(pid, &wine) };
        Ok(Session { wine, env, container })
    }
}

/// Whether the wineserver of `prefix`, as the game in `pid` sees it, has its socket where the
/// helper will look: in the game's container, or here.
fn server_runs(pid: u32, prefix: &Path, contained: bool) -> bool {
    let root = if contained { PathBuf::from(format!("/proc/{pid}/root")) } else { PathBuf::from("/") };
    server_socket(&root, &host_path(pid, prefix)).is_some_and(|s| s.exists())
}

/// The socket a prefix's running wineserver listens on: Wine names its folder by the prefix
/// folder's device and inode, under /tmp/.wine-<uid> of the `root` the game sees.
fn server_socket(root: &Path, prefix: &Path) -> Option<PathBuf> {
    use std::os::unix::fs::MetadataExt;
    let m = std::fs::metadata(prefix).ok()?;
    let uid = unsafe { libc::getuid() };
    Some(root.join(format!("tmp/.wine-{uid}/server-{:x}-{:x}/socket", m.dev(), m.ino())))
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

/// The paths the game knows `file` by: its path in the game's mount namespace, and the Windows
/// path the game opens it by, through the drive the game's prefix maps the Unix root to.
pub(crate) fn load_path(pid: u32, file: &Path) -> Result<(PathBuf, String), Error> {
    let inside = seen_at(pid, file)?;
    let windows = format!("{}{}", game_root(pid)?, inside.to_string_lossy().replace('/', "\\"));
    Ok((inside, windows))
}

/// The drive the game's prefix maps the Unix root to.
fn game_root(pid: u32) -> Result<String, Error> {
    let prefix = wine_prefix(pid)?;
    root_drive(&host_path(pid, &prefix))
        .ok_or_else(|| Error::Invalid(format!("no drive in the Wine prefix {} maps the Unix root /", prefix.display())))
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

// Steam's container has its own Xauthority file and Vulkan driver manifests.
// The helper enters that container, where the desktop's paths may not exist.
fn headset_variable(key: &str) -> bool {
    matches!(
        key,
        "DISPLAY" | "WAYLAND_DISPLAY" | "XAUTHORITY" | "XDG_CONFIG_HOME" | "XDG_RUNTIME_DIR"
            | "VK_DRIVER_FILES" | "VK_ICD_FILENAMES" | "VK_LOADER_DRIVERS_SELECT" | "VK_IMPLICIT_LAYER_PATH" | "VK_LAYER_PATH"
            | "__NV_PRIME_RENDER_OFFLOAD" | "__VK_LAYER_NV_optimus" | "__GLX_VENDOR_LIBRARY_NAME"
            | "PROTON_VR_RUNTIME" | "VR_PATHREG_OVERRIDE" | "XR_RUNTIME_JSON"
    )
}

fn headset_environment(command: &mut Command, environment: Vec<(String, String)>) {
    // A host VK_DRIVER_FILES would take precedence over a container's VK_ICD_FILENAMES.
    if environment.iter().any(|(key, _)| matches!(key.as_str(), "VK_DRIVER_FILES" | "VK_ICD_FILENAMES")) {
        command.env_remove("VK_DRIVER_FILES").env_remove("VK_ICD_FILENAMES");
    }
    command.envs(environment.into_iter().filter(|(key, _)| headset_variable(key)));
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_headset_uses_the_games_display_and_vulkan_drivers_but_keeps_its_own_library_settings() {
        for key in ["DISPLAY", "XAUTHORITY", "VK_DRIVER_FILES", "VK_ICD_FILENAMES", "VK_LOADER_DRIVERS_SELECT", "__NV_PRIME_RENDER_OFFLOAD", "XR_RUNTIME_JSON"] {
            assert!(headset_variable(key), "{key}");
        }
        for key in ["LD_PRELOAD", "LD_LIBRARY_PATH", "VK_INSTANCE_LAYERS", "WINEDLLOVERRIDES"] {
            assert!(!headset_variable(key), "{key}");
        }
    }

    #[test]
    fn a_container_with_only_the_older_vulkan_variable_wins_over_the_host() {
        let mut command = Command::new("wine");
        command.env("VK_DRIVER_FILES", "/host/driver.json");
        headset_environment(&mut command, vec![("VK_ICD_FILENAMES".into(), "/container/driver.json".into())]);
        let env: std::collections::BTreeMap<_, _> = command.get_envs().collect();
        assert_eq!(env[std::ffi::OsStr::new("VK_DRIVER_FILES")], None);
        assert_eq!(env[std::ffi::OsStr::new("VK_ICD_FILENAMES")], Some(std::ffi::OsStr::new("/container/driver.json")));
    }

    #[test]
    fn a_prefix_s_server_socket_is_named_by_its_folder() {
        let dir = tempfile::tempdir().unwrap();
        let socket = server_socket(Path::new("/"), dir.path()).unwrap().display().to_string();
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

    /// `sleep` started by bwrap in namespaces of its own. Killed when dropped.
    struct Boxed {
        bwrap: std::process::Child,
        sleep: u32,
    }

    impl Boxed {
        /// `args` are bwrap's, up to the command it runs.
        fn start(args: &[&str]) -> Boxed {
            let bwrap = Command::new("bwrap").args(args).args(["sleep", "60"]).spawn().unwrap();
            let mut boxed = Boxed { bwrap, sleep: 0 };
            let deadline = Instant::now() + Duration::from_secs(10);
            while boxed.sleep == 0 {
                assert!(Instant::now() < deadline, "bwrap started no sleep");
                std::thread::sleep(Duration::from_millis(20));
                boxed.sleep = sleep_under(boxed.bwrap.id()).unwrap_or(0);
            }
            boxed
        }
    }

    impl Drop for Boxed {
        fn drop(&mut self) {
            self.bwrap.kill().unwrap();
            self.bwrap.wait().unwrap();
        }
    }

    fn sleep_under(pid: u32) -> Option<u32> {
        let children = std::fs::read_to_string(format!("/proc/{pid}/task/{pid}/children")).ok()?;
        children.split_whitespace().map(|p| p.parse().unwrap()).find_map(|p| {
            let sleeps = std::fs::read(format!("/proc/{p}/cmdline")).is_ok_and(|c| c.starts_with(b"sleep\0"));
            if sleeps { Some(p) } else { sleep_under(p) }
        })
    }

    fn run_in(pid: u32, command: &mut Command) -> std::process::Output {
        Container::of(pid).unwrap().expect("bwrap's namespaces are its own").enter(command);
        command.output().unwrap()
    }

    /// A stand-in for the Steam Linux Runtime, where a folder of this test's is empty.
    #[test]
    #[ignore = "needs bwrap and leave to make user namespaces: pixi run test-sandbox"]
    fn a_command_entered_into_a_game_s_container_sees_the_container_s_files() {
        let dir = tempfile::tempdir().unwrap();
        let marker = dir.path().join("marker");
        std::fs::write(&marker, b"").unwrap();
        let boxed = Boxed::start(&["--unshare-user", "--die-with-parent", "--bind", "/", "/", "--tmpfs", dir.path().to_str().unwrap()]);
        let mut test = Command::new("test");
        test.arg("-e").arg(&marker);
        assert!(test.status().unwrap().success(), "outside");
        assert_eq!(run_in(boxed.sleep, &mut test).status.code(), Some(1), "inside");
    }

    /// A stand-in for Flatpak's sandbox, and for the Steam Linux Runtime's inside it.
    /// Ubuntu's AppArmor profile for /usr/bin/bwrap refuses the inner one, so the task runs a copy.
    #[test]
    #[ignore = "needs bwrap and leave to make user namespaces: pixi run test-sandbox"]
    fn a_command_entered_into_a_sandbox_has_the_sandbox_s_process_ids() {
        let flatpak = ["--unshare-user", "--unshare-pid", "--die-with-parent", "--bind", "/", "/", "--proc", "/proc", "--tmpfs", "/tmp"];
        let runtime = ["bwrap", "--unshare-user", "--bind", "/", "/", "--tmpfs", "/mnt"];
        for args in [flatpak.to_vec(), [&flatpak[..], &runtime[..]].concat()] {
            let boxed = Boxed::start(&args);
            // /proc/self is only there for a process /proc's own namespace holds.
            let out = run_in(boxed.sleep, Command::new("sh").args(["-c", "readlink /proc/self && readlink /proc/self/ns/user /proc/self/ns/mnt /proc/self/ns/pid; exit 7"]));
            let said = String::from_utf8(out.stdout).unwrap();
            let lines: Vec<&str> = said.lines().collect();
            assert_eq!(out.status.code(), Some(7), "{said}{}", String::from_utf8_lossy(&out.stderr));
            for (line, kind) in lines[1..].iter().zip(["user", "mnt", "pid"]) {
                assert_eq!(Path::new(line), std::fs::read_link(format!("/proc/{}/ns/{kind}", boxed.sleep)).unwrap());
            }
            assert_eq!(lines.len(), 4, "{said}");
        }
    }

    #[test]
    #[ignore = "needs bwrap and leave to make user namespaces: pixi run test-sandbox"]
    fn a_wineserver_in_a_sandbox_is_found_through_the_sandbox_s_root() {
        let prefix = format!("/tmp/headstart-sandboxed-prefix-{}", std::process::id());
        let script = format!(
            "mkdir {prefix} && d=/tmp/.wine-$(id -u)/server-$(stat -c %D {prefix})-$(printf %x $(stat -c %i {prefix})) && mkdir -p $d && touch $d/socket && exec \"$@\""
        );
        let boxed = Boxed::start(&[
            "--unshare-user", "--unshare-pid", "--die-with-parent", "--bind", "/", "/", "--proc", "/proc", "--tmpfs", "/tmp", "sh", "-c", &script, "sh",
        ]);
        assert!(server_runs(boxed.sleep, Path::new(&prefix), true));
        assert!(!server_runs(boxed.sleep, Path::new(&prefix), false), "this process's /tmp has none");
    }

    #[test]
    #[ignore = "needs bwrap and leave to make user namespaces: pixi run test-sandbox"]
    fn a_command_killed_from_outside_a_sandbox_ends_inside_it() {
        let boxed = Boxed::start(&["--unshare-user", "--unshare-pid", "--die-with-parent", "--bind", "/", "/", "--proc", "/proc"]);
        let mut command = Command::new("sleep");
        command.arg("50").stdout(Stdio::piped());
        Container::of(boxed.sleep).unwrap().unwrap().enter(&mut command);
        let began = Instant::now();
        let mut child = command.spawn().unwrap();
        child.kill().unwrap();
        child.wait().unwrap();
        // The sleep holds the pipe's other end until it ends.
        child.stdout.take().unwrap().read_to_end(&mut Vec::new()).unwrap();
        assert!(began.elapsed() < Duration::from_secs(10));
    }

    #[test]
    fn this_test_process_is_refused_as_no_wine_program() {
        let err = check(std::process::id(), Path::new("/proc/self/exe")).unwrap_err().to_string();
        assert!(err.contains("not a PE image") || err.contains("not a Windows program"), "{err}");
    }
}

/// DXGI handles and the game's picture mappings belong to its Wine session.
pub fn headset_command(pid: u32) -> Result<Command, Error> {
    let session = Session::of(pid)?;
    let mut path = helper(false)?.with_file_name("headstart-vr.exe");
    if session.sandbox(pid)?.is_some() {
        path = sandbox::helper(pid, &path)?;
    }
    if session.container.is_some() {
        path = seen_at(pid, &path)?;
    }
    // Proton ships the native OpenXR loader here. Its D3D11 bridge needs DXVK.
    let libs = session.wine.parent().unwrap().parent().unwrap().join("lib/x86_64-linux-gnu");
    let mut command = Command::new(session.wine);
    let paths = std::env::var_os("LD_LIBRARY_PATH").unwrap_or_default();
    let search = std::iter::once(libs).chain(std::env::split_paths(&paths).filter(|p| !p.as_os_str().is_empty()));
    command.env("LD_LIBRARY_PATH", std::env::join_paths(search).map_err(|e| Error::Invalid(e.to_string()))?);
    command.arg(path).arg(process::exe_path(pid)?).arg(process::started(pid)?.to_string());
    for (key, _) in std::env::vars_os() {
        if key.to_string_lossy().starts_with("WINE") || key == "LD_PRELOAD" {
            command.env_remove(key);
        }
    }
    command.envs(session.env).env("WINEDLLOVERRIDES", "mscoree,mshtml=;d3d11,dxgi=n").env("WINEDEBUG", "-all").current_dir(std::env::temp_dir());
    headset_environment(&mut command, process::environment(pid)?);
    if let Some(container) = session.container {
        container.enter(&mut command);
    }
    Ok(command)
}
