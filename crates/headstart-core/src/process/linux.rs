// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The `process` functions on Linux, where the games are Windows programs that Wine or Proton
//! runs. A game is known by its Unix process id, as /proc and X11 give it; its Windows id is
//! known only inside its Wine session, where `inject` loads the backend (see inject_linux.rs).
//!
//! Wine maps a program's PE images from their files, so /proc/<pid>/maps lists the modules a
//! game has loaded by their Unix paths, which are the paths inside the game's own mount
//! namespace: a Proton game runs in the Steam Linux Runtime's container, which sees the home
//! folder and the Steam library where the host does, and is read through /proc/<pid>/root
//! for anything else.
//!
//! A Java game's own Linux build is a game here too, and so is a truck simulator's (native.rs).

use std::io;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use super::WindowedProcess;
use crate::Error;

mod native;
pub(crate) mod x11;

pub use native::JAVA_BACKEND;

/// FILETIME ticks (100 ns) from 1601 to the Unix epoch.
const UNIX_EPOCH_TICKS: u64 = 116_444_736_000_000_000;

fn proc_file(pid: u32, name: &str) -> PathBuf {
    PathBuf::from(format!("/proc/{pid}/{name}"))
}

fn read_proc(pid: u32, name: &str) -> Result<Vec<u8>, Error> {
    std::fs::read(proc_file(pid, name)).map_err(|e| gone_or(pid, e, name))
}

/// A process that has exited is named as one, so callers can tell it from a failed read.
fn gone_or(pid: u32, e: io::Error, what: &str) -> Error {
    if e.kind() == io::ErrorKind::NotFound {
        return Error::Invalid(format!("process {pid} is not running"));
    }
    Error::Io { what: format!("reading /proc/{pid}/{what}"), source: e }
}

/// The process's arguments as the kernel holds them: for a Wine program, its Windows command
/// line split the way Wine split it, the executable's Windows path first.
pub(crate) fn arguments(pid: u32) -> Result<Vec<String>, Error> {
    let raw = read_proc(pid, "cmdline")?;
    Ok(raw.split(|b| *b == 0).filter(|a| !a.is_empty()).map(|a| String::from_utf8_lossy(a).into_owned()).collect())
}

/// The process's environment when it started.
pub(crate) fn environment(pid: u32) -> Result<Vec<(String, String)>, Error> {
    let raw = read_proc(pid, "environ")?;
    Ok(raw
        .split(|b| *b == 0)
        .filter_map(|kv| {
            let kv = String::from_utf8_lossy(kv);
            let (k, v) = kv.split_once('=')?;
            Some((k.to_string(), v.to_string()))
        })
        .collect())
}

/// One variable of the process's environment when it started.
pub(crate) fn variable(pid: u32, name: &str) -> Result<Option<String>, Error> {
    Ok(environment(pid)?.into_iter().find(|(k, _)| k == name).map(|(_, v)| v))
}

/// Whether `arg` reads as the Windows path of an executable: a drive path (C:\x), an NT one
/// (\??\C:\x) or a UNC one (\\server\x), ending in .exe.
fn is_windows_exe(arg: &str) -> bool {
    let b = arg.as_bytes();
    let drive = b.len() > 3 && b[0].is_ascii_alphabetic() && b[1] == b':' && (b[2] == b'\\' || b[2] == b'/');
    let nt = arg.starts_with("\\??\\") || arg.starts_with("\\\\");
    (drive || nt) && arg.to_ascii_lowercase().ends_with(".exe")
}

/// Whether `arg` reads as a relative Windows path of an executable (Game.exe, ..\Win64\Game.exe):
/// how a program started by another, such as a game by its launcher, may be named. Not a Unix
/// path, nor one with a drive or a root.
fn is_relative_windows_exe(arg: &str) -> bool {
    let b = arg.as_bytes();
    let rooted = arg.starts_with(['\\', '/']) || (b.len() > 1 && b[1] == b':');
    !rooted && arg.len() > 4 && arg.to_ascii_lowercase().ends_with(".exe")
}

/// Whether `arg` reads as the full Unix path of a Windows executable, which Wine also takes:
/// `wine /games/Game.exe`, as a script or a launcher other than Steam may start a game.
fn is_unix_exe(arg: &str) -> bool {
    arg.starts_with('/') && arg.to_ascii_lowercase().ends_with(".exe")
}

/// The path a Wine program was started as, or `None` for a process Wine does not run. Wine
/// puts it first in the process's arguments, and runs every program through its loader (wine,
/// wine64, wine64-preloader and the like). It is mostly a full Windows path. It is relative
/// where the program's parent started it so (Blue Estate's launcher starts
/// ..\Win64\BEGame.exe), and a Unix path where Wine was given one. Either of those says too
/// little on its own, so it stands only where the loader is seen to be Wine's.
fn windows_exe(pid: u32) -> Result<Option<String>, Error> {
    let Some(first) = arguments(pid)?.into_iter().next() else { return Ok(None) };
    let absolute = is_windows_exe(&first);
    if !absolute && !is_relative_windows_exe(&first) && !is_unix_exe(&first) {
        return Ok(None);
    }
    let loader = std::fs::read_link(proc_file(pid, "exe")).ok();
    let by_wine = loader.as_deref().and_then(Path::file_name).map(|n| n.to_string_lossy().contains("wine"));
    // A process whose executable link is not readable is taken on an absolute path alone.
    let ok = if absolute { by_wine != Some(false) } else { by_wine == Some(true) };
    Ok(ok.then_some(first))
}

/// Whether the process is a Java game's own Linux build.
pub(crate) fn is_native_java(pid: u32) -> bool {
    native::is_java(pid)
}

/// The version of the truck simulator that runs in `pid`.
pub(crate) fn build(pid: u32) -> crate::scs::Build {
    if native::exe(pid).is_some() { crate::scs::Build::Linux } else { crate::scs::Build::Windows }
}

/// The path the game in `pid` was started as, which ends in its Windows executable's name, or
/// `None` for a process that is no game of either kind.
fn game_exe(pid: u32) -> Result<Option<String>, Error> {
    Ok(windows_exe(pid)?.or_else(|| native::exe(pid).map(|p| p.display().to_string())))
}

/// The file name in a Windows path.
fn windows_file_name(path: &str) -> &str {
    path.rsplit(['\\', '/']).next().unwrap_or(path)
}

/// The name a mapped image was loaded by. Linux shows a loaded file by the name it has now, and
/// HeadStart renames the truck simulators' plugin once it is loaded (`scs::Place::set_aside`).
fn module_name(path: &str) -> &str {
    match windows_file_name(path) {
        crate::scs::ASIDE => crate::scs::DLL,
        name => name,
    }
}

/// Every file the process has mapped, by the path inside its own mount namespace, in the order
/// the mappings run, each once.
fn mapped_files(pid: u32) -> Result<Vec<String>, Error> {
    let maps = read_proc(pid, "maps")?;
    let mut out: Vec<String> = Vec::new();
    for line in String::from_utf8_lossy(&maps).lines() {
        // address perms offset dev inode path: the path is everything after the fifth field.
        let mut rest = line;
        for _ in 0..5 {
            rest = rest.trim_start();
            rest = rest.find(' ').map_or("", |i| &rest[i..]);
        }
        let path = rest.trim();
        let path = path.strip_suffix(" (deleted)").unwrap_or(path);
        if !path.starts_with('/') {
            continue;
        }
        if !out.iter().any(|p| p == path) {
            out.push(path.to_string());
        }
    }
    Ok(out)
}

/// The PE files among them.
fn mapped_images(pid: u32) -> Result<Vec<String>, Error> {
    let mut files = mapped_files(pid)?;
    files.retain(|path| {
        let lower = module_name(path).to_ascii_lowercase();
        [".exe", ".dll", ".drv", ".asi", ".ocx"].iter().any(|e| lower.ends_with(e))
    });
    Ok(files)
}

/// A path inside the process's mount namespace, as this process can open it: the same path
/// where it names the same file here, else through /proc/<pid>/root.
pub(crate) fn host_path(pid: u32, inside: &Path) -> PathBuf {
    use std::os::unix::fs::MetadataExt;
    let through_root = proc_file(pid, "root").join(inside.strip_prefix("/").unwrap_or(inside));
    // /proc/<pid>/root may be closed to this process; the path then stands as it is.
    let Ok(there) = std::fs::metadata(&through_root) else { return inside.to_path_buf() };
    match std::fs::metadata(inside) {
        Ok(here) if here.dev() == there.dev() && here.ino() == there.ino() => inside.to_path_buf(),
        _ => through_root,
    }
}

/// The path of a host file as the process sees it: the same path where its mount namespace
/// holds the same file there, else under /run/host, where the Steam Linux Runtime's container
/// puts the host's /usr and /etc. `None` when the process sees the file nowhere.
pub fn path_inside(pid: u32, host: &Path) -> Option<PathBuf> {
    use std::os::unix::fs::MetadataExt;
    let here = std::fs::metadata(host).ok()?;
    let root = proc_file(pid, "root");
    let same = |inside: &Path| {
        std::fs::metadata(root.join(inside.strip_prefix("/").unwrap_or(inside)))
            .is_ok_and(|there| there.dev() == here.dev() && there.ino() == here.ino())
    };
    if !root.exists() || std::fs::read_dir(&root).is_err() {
        // Nothing tells; the process most likely shares this one's view.
        return Some(host.to_path_buf());
    }
    if same(host) {
        return Some(host.to_path_buf());
    }
    let run_host = Path::new("/run/host").join(host.strip_prefix("/").unwrap_or(host));
    same(&run_host).then_some(run_host)
}

/// The Wine prefix the process runs in.
pub(crate) fn wine_prefix(pid: u32) -> Result<PathBuf, Error> {
    match variable(pid, "WINEPREFIX")? {
        Some(p) if p.starts_with('/') => Ok(PathBuf::from(p)),
        // Wine's own default.
        _ => dirs::home_dir().map(|h| h.join(".wine")).ok_or_else(|| Error::Invalid(format!("process {pid} names no Wine prefix and there is no home folder"))),
    }
}

/// The Unix path a Windows path names in a Wine prefix, through the prefix's drive links. Wine
/// finds files without regard to case; so does this, a folder at a time, where the path as
/// written is not there. `see` gives the path this process opens to look at a path the Wine
/// program names (host_path for a program in a container; the path itself in the tests).
pub(crate) fn unix_path(prefix: &Path, windows: &str, see: &dyn Fn(&Path) -> PathBuf) -> Option<PathBuf> {
    let windows = windows.strip_prefix("\\??\\").unwrap_or(windows);
    let b = windows.as_bytes();
    if b.len() < 2 || !b[0].is_ascii_alphabetic() || b[1] != b':' {
        return None;
    }
    let devices = prefix.join("dosdevices");
    let link = devices.join(format!("{}:", (b[0] as char).to_ascii_lowercase()));
    let target = std::fs::read_link(see(&link)).ok()?;
    // Wine's drive links are mostly relative (c: -> ../drive_c): the drive's folder is made
    // plain first, so that a `..` steps out of the folder it names and not out of dosdevices.
    let drive = lexically_plain(&if target.is_absolute() { target } else { devices.join(target) });
    Some(walk_case_blind(&drive, &drive, &windows[2..], see))
}

/// `path` with its `.` left out and each `..` taking the folder before it away, without
/// following links (the root stays the root).
fn lexically_plain(path: &Path) -> PathBuf {
    use std::path::Component;
    let mut out = PathBuf::new();
    for c in path.components() {
        match c {
            Component::CurDir => {}
            Component::ParentDir => {
                out.pop();
            }
            other => out.push(other),
        }
    }
    out
}

/// `start` followed by a relative Windows path, a folder at a time, each matched without
/// regard to case where it is not there as written, looked at through `see`. A `..` steps out
/// of a folder but never above `root`, as Windows keeps a path inside its drive. `start` is a
/// plain path inside `root`.
fn walk_case_blind(root: &Path, start: &Path, windows: &str, see: &dyn Fn(&Path) -> PathBuf) -> PathBuf {
    let mut path = start.to_path_buf();
    for part in windows.split(['\\', '/']).filter(|p| !p.is_empty() && *p != ".") {
        if part == ".." {
            if path != root && path.starts_with(root) {
                path.pop();
            }
            continue;
        }
        let exact = path.join(part);
        path = if see(&exact).exists() {
            exact
        } else {
            std::fs::read_dir(see(&path))
                .ok()
                .and_then(|entries| entries.flatten().find(|e| e.file_name().to_string_lossy().eq_ignore_ascii_case(part)))
                .map(|e| path.join(e.file_name()))
                .unwrap_or(exact)
        };
    }
    path
}

/// The drive letter a Wine prefix maps the Unix root to (Z: in a default prefix), as "Z:".
pub(crate) fn root_drive(prefix: &Path) -> Option<String> {
    let devices = std::fs::read_dir(prefix.join("dosdevices")).ok()?;
    let mut drives: Vec<String> = devices
        .flatten()
        .filter_map(|e| {
            let name = e.file_name().to_string_lossy().to_ascii_lowercase();
            let is_drive = name.len() == 2 && name.as_bytes()[0].is_ascii_alphabetic() && name.ends_with(':');
            (is_drive && std::fs::read_link(e.path()).is_ok_and(|t| t == Path::new("/"))).then(|| name.to_ascii_uppercase())
        })
        .collect();
    drives.sort();
    drives.pop()
}

/// The id the process has where it runs, by which its backend names its files: a sandbox can
/// have process ids of its own. One that is not running keeps the id it is asked by.
pub fn file_pid(pid: u32) -> Result<u32, Error> {
    file_pid_in(pid, std::fs::read_to_string(proc_file(pid, "status")))
}

fn file_pid_in(pid: u32, status: io::Result<String>) -> Result<u32, Error> {
    match status {
        Ok(status) => own_id(&status).ok_or_else(|| Error::Invalid(format!("/proc/{pid}/status gives no NSpid"))),
        // ESRCH: it ended between the open and the read.
        Err(e) if e.kind() == io::ErrorKind::NotFound || e.raw_os_error() == Some(libc::ESRCH) => Ok(pid),
        Err(e) => Err(Error::Io { what: format!("reading /proc/{pid}/status"), source: e }),
    }
}

/// NSpid lists a process's ids from the reader's namespace in to its own.
fn own_id(status: &str) -> Option<u32> {
    status.lines().find_map(|l| l.strip_prefix("NSpid:"))?.split_whitespace().last()?.parse().ok()
}

/// The full path of a process's executable, as the process's mount namespace names it: the
/// image Wine mapped for the program it was started as, else that program's Windows path
/// through the prefix's drives, or a relative one from its current folder.
pub fn exe_path(pid: u32) -> Result<PathBuf, Error> {
    if let Some(native) = native::exe(pid) {
        return Ok(native);
    }
    let Some(windows) = windows_exe(pid)? else {
        return Err(Error::Invalid(format!("process {pid} is not a Windows program running under Wine or Proton")));
    };
    let name = windows_file_name(&windows);
    if let Some(mapped) = mapped_images(pid)?.into_iter().find(|p| windows_file_name(p).eq_ignore_ascii_case(name)) {
        return Ok(PathBuf::from(mapped));
    }
    if is_unix_exe(&windows) {
        return Ok(PathBuf::from(windows));
    }
    let see = |inside: &Path| host_path(pid, inside);
    if is_relative_windows_exe(&windows) {
        // Wine keeps a program's current folder as the process's own, and the parent mostly
        // starts the program from there; but it may name the program from a folder of its own
        // and start it in another. So the folder counts only where the program is found in it.
        let Ok(cwd) = std::fs::read_link(proc_file(pid, "cwd")) else {
            return Err(Error::Invalid(format!("process {pid} runs {windows}, a relative path, and its current folder is not readable")));
        };
        let cwd = match cwd.to_str().and_then(|c| c.strip_suffix(" (deleted)")) {
            Some(c) => PathBuf::from(c),
            None => cwd,
        };
        let found = walk_case_blind(Path::new("/"), &cwd, &windows, &see);
        return if see(&found).is_file() {
            Ok(found)
        } else {
            Err(Error::Invalid(format!("process {pid} runs {windows}, which is not in its current folder {}", cwd.display())))
        };
    }
    unix_path(&wine_prefix(pid)?, &windows, &see)
        .ok_or_else(|| Error::Invalid(format!("process {pid} runs {windows}, which its Wine prefix's drives do not lead to")))
}

/// The machine's boot time in seconds since the Unix epoch, from /proc/stat.
fn boot_time() -> Result<u64, Error> {
    let stat = std::fs::read_to_string("/proc/stat").map_err(|e| Error::Io { what: "reading /proc/stat".into(), source: e })?;
    stat.lines()
        .find_map(|l| l.strip_prefix("btime "))
        .and_then(|v| v.trim().parse().ok())
        .ok_or_else(|| Error::Invalid("/proc/stat gives no boot time".into()))
}

/// The fields of /proc/<pid>/stat after the command name, which may hold spaces and brackets:
/// the state first.
fn stat_fields(pid: u32) -> Result<Vec<String>, Error> {
    let stat = String::from_utf8_lossy(&read_proc(pid, "stat")?).into_owned();
    let close = stat.rfind(')').ok_or_else(|| Error::Invalid(format!("/proc/{pid}/stat has no command name")))?;
    Ok(stat[close + 1..].split_whitespace().map(str::to_string).collect())
}

/// When the process started, as FILETIME ticks (100 ns since 1601): the boot time and the
/// start time /proc gives. The backend under Wine reads the same two (native/common/src/wine_host.cpp),
/// so an order Headstart leaves names the process the backend finds itself in.
pub fn started(pid: u32) -> Result<u64, Error> {
    Ok(UNIX_EPOCH_TICKS + boot_time()? * 10_000_000 + started_after_boot(pid)?)
}

/// How long after boot the process started, in ticks of 100 ns.
fn started_after_boot(pid: u32) -> Result<u64, Error> {
    // starttime, in clock ticks since boot, is stat's 22nd field: the 20th after the name.
    let ticks: u64 = stat_fields(pid)?
        .get(19)
        .and_then(|t| t.parse().ok())
        .ok_or_else(|| Error::Invalid(format!("/proc/{pid}/stat gives no start time")))?;
    let hz = u64::try_from(unsafe { libc::sysconf(libc::_SC_CLK_TCK) }).ok().filter(|h| *h > 0).unwrap_or(100);
    Ok(ticks * (10_000_000 / hz))
}

/// The kernel's clock since boot, which setting the time does not move, in ticks of 100 ns.
fn since_boot() -> Result<u64, Error> {
    let uptime = std::fs::read_to_string("/proc/uptime").map_err(|e| Error::Io { what: "reading /proc/uptime".into(), source: e })?;
    let seconds: f64 = uptime
        .split_whitespace()
        .next()
        .and_then(|s| s.parse().ok())
        .ok_or_else(|| Error::Invalid("/proc/uptime gives no time".into()))?;
    Ok((seconds * 1e7) as u64)
}

/// How long the process had run at `now`, as `since_boot` gives it.
fn ran_for(pid: u32, now: u64) -> Result<Duration, Error> {
    Ok(Duration::from_nanos(now.saturating_sub(started_after_boot(pid)?) * 100))
}

/// Whether the process runs a 32-bit Windows program, from its executable's PE header: Wine's
/// WoW64 runs one in a 64-bit Unix process. A game's own Linux build is never counted as one.
pub fn is_x86(pid: u32) -> Result<bool, Error> {
    if native::exe(pid).is_some() {
        return Ok(false);
    }
    let exe = host_path(pid, &exe_path(pid)?);
    Ok(super::probe_file(&exe)?.x86)
}

/// Whether the process is running, and not a zombie waiting for its parent.
fn alive(pid: u32) -> bool {
    stat_fields(pid).is_ok_and(|f| f.first().is_some_and(|s| s != "Z" && s != "X"))
}

/// Every running Wine program and game of native.rs's, and the path it was started as.
fn games() -> Vec<(u32, String)> {
    let Ok(entries) = std::fs::read_dir("/proc") else { return Vec::new() };
    let own = std::process::id();
    entries
        .flatten()
        .filter_map(|e| e.file_name().to_str()?.parse::<u32>().ok())
        .filter(|pid| *pid != own)
        .filter_map(|pid| Some((pid, game_exe(pid).ok()??)))
        .collect()
}

/// A running program from a Steam library that Wine does not run and that is no game of native.rs's.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SteamProgram {
    pub pid: u32,
    /// Its executable as /proc/<pid>/exe names it, inside the process's own mount namespace.
    pub link: PathBuf,
    /// Its executable as this process opens it; `None` for a program the caller already knew.
    pub exe: Option<PathBuf>,
}

/// Every running program from a Steam library that Wine does not run and that is no game of
/// native.rs's: a game's own Linux build, which Headstart cannot load into, or one of Steam's own tools (the Linux runtime, Proton's loader before Wine
/// names the program). Which game, if any, is the caller's to tell, by the Steam app the
/// executable's folder belongs to. A program `known` names by its id and executable link is
/// listed as it is, without its arguments and libraries being read again.
pub fn steam_native_programs(known: impl Fn(u32, &Path) -> bool) -> Result<Vec<SteamProgram>, Error> {
    let entries = std::fs::read_dir("/proc").map_err(|e| Error::Io { what: "listing /proc".into(), source: e })?;
    let own = std::process::id();
    Ok(entries
        .flatten()
        .filter_map(|e| e.file_name().to_str()?.parse::<u32>().ok())
        .filter(|pid| *pid != own)
        .filter_map(|pid| {
            let link = std::fs::read_link(proc_file(pid, "exe")).ok()?;
            native::in_steam_library(&link).then_some(())?;
            if known(pid, &link) {
                return Some(SteamProgram { pid, link, exe: None });
            }
            // A process whose arguments cannot be read is left out: it may be a Wine program.
            windows_exe(pid).ok()?.is_none().then_some(())?;
            native::exe(pid).is_none().then_some(())?;
            let exe = host_path(pid, &link);
            Some(SteamProgram { pid, link, exe: Some(exe) })
        })
        .collect())
}

/// The processes with a titled window in the window manager's client list; `None` when there
/// is no X display to ask.
pub fn titled_windows() -> Option<std::collections::BTreeSet<u32>> {
    x11::titles().map(|t| t.into_keys().collect())
}

/// How long a program drawing through Wine's Wayland driver, whose window is never on an X
/// display, runs before it is listed: a load before the game's engine is up could fail.
const WAYLAND_WAIT: Duration = Duration::from_secs(20);
/// The same for any other program with no window here, which may only be slow to open one.
const WINDOW_WAIT: Duration = Duration::from_secs(60);

/// A running game or other Wine program, as `list_windowed` weighs it.
struct Program {
    pid: u32,
    /// The path it was started as.
    started_as: String,
    /// Its executable, where that could be found.
    exe: Option<PathBuf>,
    /// Its Wine prefix; `None` for a game's own Linux build.
    prefix: Option<PathBuf>,
    ran: Duration,
    /// Vulkan or OpenGL is loaded, as Wine loads one for Direct3D too.
    draws: bool,
    wayland: bool,
    /// A HeadStart backend is loaded.
    loaded: bool,
}

impl Program {
    /// `now` is `since_boot`'s. An error for a process that has closed. One whose files under
    /// /proc may not be read (its loader was given capabilities) is kept as one that shows
    /// nothing, so that it is listed by its window, and its row says why it cannot be read.
    fn of(pid: u32, started_as: String, now: u64) -> Result<Program, Error> {
        let ran = ran_for(pid, now)?;
        let own_build = native::exe(pid).is_some();
        let files = mapped_files(pid).unwrap_or_default();
        Ok(Program {
            pid,
            started_as,
            exe: exe_path(pid).ok(),
            prefix: if own_build { None } else { wine_prefix(pid).ok() },
            ran,
            draws: draws(&files, own_build),
            wayland: draws_through_wayland(&files),
            loaded: if own_build { native::backend(pid).is_some() } else { files.iter().any(|f| super::is_backend(windows_file_name(f))) },
        })
    }
}

fn any_named(files: &[String], starts: &[&str]) -> bool {
    files.iter().any(|f| starts.iter().any(|s| windows_file_name(f).starts_with(s)))
}

/// Whether a process with `files` mapped has Vulkan or OpenGL loaded: the Unix half of Wine's
/// own libraries for them, or the system's in a game's own Linux build. (Wine's halves ended
/// in .dll.so before they were split from the Windows ones.)
fn draws(files: &[String], own_build: bool) -> bool {
    any_named(files, if own_build { &["libGL.so", "libEGL.so", "libvulkan.so"] } else { &["winevulkan.so", "winevulkan.dll.so", "opengl32.so", "opengl32.dll.so"] })
}

fn draws_through_wayland(files: &[String]) -> bool {
    any_named(files, &["winewayland."])
}

/// Whether a program started as `path` is one of Wine's own, from the prefix's Windows folder.
fn is_wine_s_own(path: &str) -> bool {
    if is_unix_exe(path) {
        return path.to_ascii_lowercase().contains("/drive_c/windows/");
    }
    let path = path.strip_prefix("\\??\\").unwrap_or(path).replace('/', "\\").to_ascii_lowercase();
    path.get(1..).is_some_and(|p| p.starts_with(":\\windows\\"))
}

/// The windowed processes among `programs`: each with a title in `titles`, and the games with
/// none. A game with none has run its wait and draws, which its launcher and crash reporter do
/// not, and no program of its prefix has a window here, unless it draws through Wayland. Of
/// several run from one executable, one with a title stands for the others, else the one that
/// has run longest: the rest are its helpers. A program HeadStart is on in is always listed.
fn windowed(programs: Vec<Program>, titles: &std::collections::BTreeMap<u32, String>) -> Vec<WindowedProcess> {
    let (titled, untitled): (Vec<Program>, Vec<Program>) = programs.into_iter().partition(|p| titles.contains_key(&p.pid));
    let one_prefix = |a: &Program, b: &Program| a.prefix.is_some() && a.prefix == b.prefix;
    let one_exe = |a: &Program, b: &Program| one_prefix(a, b) && a.exe.is_some() && a.exe == b.exe;
    let may_be_game = |p: &Program| p.draws && p.ran >= if p.wayland { WAYLAND_WAIT } else { WINDOW_WAIT } && !is_wine_s_own(&p.started_as);
    let listed = untitled.iter().filter(|p| {
        p.loaded
            || may_be_game(p)
                && !titled.iter().any(|t| one_exe(t, p) || (one_prefix(t, p) && !p.wayland))
                && !untitled.iter().any(|o| one_exe(o, p) && may_be_game(o) && (o.ran, p.pid) > (p.ran, o.pid))
    });
    let mut out: Vec<WindowedProcess> = titled
        .iter()
        .chain(listed)
        .map(|p| {
            let file = windows_file_name(&p.started_as);
            let name = Path::new(file).file_stem().map(|s| s.to_string_lossy().into_owned()).unwrap_or_else(|| format!("pid {}", p.pid));
            let title = titles.get(&p.pid);
            WindowedProcess {
                pid: p.pid,
                name,
                title: title.cloned().unwrap_or_else(|| file.to_string()),
                exe_path: p.exe.as_ref().map(|e| e.display().to_string()),
                window_unseen: title.is_none(),
            }
        })
        .collect();
    out.sort_by_cached_key(|p| p.name.to_ascii_lowercase());
    out
}

/// Wine programs a person could be playing: those with a visible, titled top-level window on
/// this X display, and games with none, marked `window_unseen` (`windowed`). A game's window
/// is not found here when it draws through Wine's Wayland driver or inside gamescope, or when
/// Steam runs in a sandbox with process ids of its own. Sorted by name.
pub fn list_windowed() -> Result<Vec<WindowedProcess>, Error> {
    let titles = x11::titles().unwrap_or_default();
    // One reading for all, so that which of two programs has run longer does not change.
    let now = since_boot()?;
    // A program that closed since /proc was listed is left out.
    let programs = games().into_iter().filter_map(|(pid, started_as)| Program::of(pid, started_as, now).ok()).collect();
    Ok(windowed(programs, &titles))
}

/// The process that owns the window the user is in, or `None` when no window has focus or
/// there is no X display to ask.
pub fn foreground_pid() -> Option<u32> {
    x11::active_pid()
}

/// Asks a game to close the way its window's close button does: WM_DELETE_WINDOW to each of
/// its top-level windows, which Wine hands the game as WM_CLOSE. Returns how many were asked.
pub fn request_close(pid: u32) -> Result<usize, Error> {
    x11::close(pid).ok_or_else(|| Error::Invalid("there is no X display to ask the game's windows to close through".into()))
}

/// Waits up to `timeout` for the process to exit. `true` once it has.
pub fn wait_exit(pid: u32, timeout: Duration) -> Result<bool, Error> {
    let deadline = Instant::now() + timeout;
    loop {
        if !alive(pid) {
            return Ok(true);
        }
        if Instant::now() >= deadline {
            return Ok(false);
        }
        std::thread::sleep(Duration::from_millis(50).min(deadline - Instant::now()));
    }
}

/// Ends the process at once. Only on the player's word: whatever the game had not saved is lost.
pub fn terminate(pid: u32) -> Result<(), Error> {
    let pid_t = libc::pid_t::try_from(pid).map_err(|_| Error::Invalid(format!("{pid} is not a process id")))?;
    if unsafe { libc::kill(pid_t, libc::SIGKILL) } != 0 {
        let e = io::Error::last_os_error();
        if e.raw_os_error() == Some(libc::ESRCH) {
            return Ok(());
        }
        return Err(Error::Os { what: format!("ending process {pid}"), source: e });
    }
    Ok(())
}

/// Every running process: its id and executable file name (`Game.exe` for a Wine program,
/// the command name for any other).
pub fn list_all() -> Result<Vec<(u32, String)>, Error> {
    let entries = std::fs::read_dir("/proc").map_err(|e| Error::Io { what: "listing /proc".into(), source: e })?;
    let mut out = Vec::new();
    for pid in entries.flatten().filter_map(|e| e.file_name().to_str()?.parse::<u32>().ok()) {
        let name = match game_exe(pid) {
            Ok(Some(w)) => windows_file_name(&w).to_string(),
            Ok(None) => match std::fs::read_to_string(proc_file(pid, "comm")) {
                Ok(c) => c.trim_end().to_string(),
                Err(_) => continue,
            },
            Err(_) => continue,
        };
        out.push((pid, name));
    }
    Ok(out)
}

/// Every running Wine program whose executable is inside `dir` (compared without case, as
/// Wine finds files), with its path.
pub fn running_in(dir: &Path) -> Result<Vec<(u32, PathBuf)>, Error> {
    let base = dir.to_string_lossy().trim_end_matches('/').to_lowercase() + "/";
    Ok(games()
        .into_iter()
        .filter_map(|(pid, _)| {
            let path = exe_path(pid).ok()?;
            path.to_string_lossy().to_lowercase().starts_with(&base).then_some((pid, path))
        })
        .collect())
}

/// The file names of the modules loaded in a process: the PE images Wine mapped from their
/// files. Wine's own builtin DLLs, which a Proton build loads from its install, are among them
/// only where Wine mapped them too.
pub fn module_names(pid: u32) -> Result<Vec<String>, Error> {
    if let Some(exe) = native::exe(pid) {
        let own = exe.file_name().map(|n| n.to_string_lossy().into_owned());
        let libraries = native::modules(pid).into_iter().filter(|m| !crate::scs::is_plugin(Path::new(m)));
        let backend = native::backend(pid).map(|b| native_backend_name(&b).to_string());
        return Ok(own.into_iter().chain(libraries).chain(backend).collect());
    }
    if windows_exe(pid)?.is_none() {
        return Err(Error::Invalid(format!("process {pid} is not a Windows program running under Wine or Proton")));
    }
    Ok(mapped_images(pid)?.iter().map(|p| module_name(p).to_string()).collect())
}

/// The name the backend at `path` in a game's own Linux build goes by: its Windows DLL's.
fn native_backend_name(path: &Path) -> &'static str {
    if crate::scs::is_plugin(path) { crate::scs::DLL } else { JAVA_BACKEND }
}

/// The full path of a module loaded in a process, by its file name, as this process opens it.
pub fn module_path(pid: u32, name: &str) -> Result<Option<PathBuf>, Error> {
    if native::exe(pid).is_some() {
        return Ok(native::backend(pid).filter(|b| name.eq_ignore_ascii_case(native_backend_name(b))));
    }
    Ok(mapped_images(pid)?.into_iter().find(|p| module_name(p).eq_ignore_ascii_case(name)).map(|p| host_path(pid, Path::new(&p))))
}

/// The file name of the Headstart backend loaded in a process, if one is.
pub fn backend_module(pid: u32) -> Result<Option<String>, Error> {
    Ok(module_names(pid)?.into_iter().find(|n| super::is_backend(n)))
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;

    #[test]
    fn reads_windows_paths_as_wine_starts_programs() {
        assert!(is_windows_exe(r"S:\steamapps\common\Subnautica\Subnautica.exe"));
        assert!(is_windows_exe(r"C:\windows\system32\services.exe"));
        assert!(is_windows_exe(r"\??\Z:\home\me\Game.EXE"));
        assert!(!is_windows_exe("/usr/bin/bash"));
        assert!(!is_windows_exe(r"C:\Games\readme.txt"));
        assert!(!is_windows_exe(r"..\Win64\BEGame.exe"));
        assert!(is_relative_windows_exe(r"..\Win64\BEGame.exe"));
        assert!(is_relative_windows_exe("BEGame.exe"));
        assert!(!is_relative_windows_exe(r"C:\Games\Game.exe"));
        assert!(!is_relative_windows_exe(r"\\server\Game.exe"));
        assert!(!is_relative_windows_exe("/usr/bin/tool.exe"));
        assert!(!is_relative_windows_exe("bash"));
        assert!(is_unix_exe("/games/Game.EXE"));
        assert!(!is_unix_exe("/usr/bin/bash") && !is_unix_exe("Game.exe") && !is_unix_exe(r"Z:\games\Game.exe"));
        assert_eq!(windows_file_name(r"S:\steamapps\common\Subnautica\Subnautica.exe"), "Subnautica.exe");
    }

    #[test]
    fn this_test_process_is_no_wine_program() {
        let pid = std::process::id();
        assert_eq!(windows_exe(pid).unwrap(), None);
        assert!(exe_path(pid).unwrap_err().to_string().contains("not a Windows program"));
        assert!(alive(pid));
        assert!(started(pid).unwrap() > UNIX_EPOCH_TICKS);
        assert!(list_all().unwrap().iter().any(|(p, _)| *p == pid));
    }

    /// Every path as it is: the tests' files are this process's own.
    fn same(p: &Path) -> PathBuf {
        p.to_path_buf()
    }

    #[test]
    fn follows_a_prefix_s_drives_without_regard_to_case() {
        let dir = tempfile::tempdir().unwrap();
        let prefix = dir.path().join("pfx");
        let games = dir.path().join("Library/Steam Apps/Game");
        std::fs::create_dir_all(prefix.join("dosdevices")).unwrap();
        std::fs::create_dir_all(&games).unwrap();
        std::fs::write(games.join("Game.exe"), b"MZ").unwrap();
        std::os::unix::fs::symlink(dir.path().join("Library"), prefix.join("dosdevices/s:")).unwrap();
        std::os::unix::fs::symlink("/", prefix.join("dosdevices/z:")).unwrap();
        assert_eq!(unix_path(&prefix, r"S:\steam apps\GAME\game.exe", &same).unwrap(), games.join("Game.exe"));
        assert_eq!(unix_path(&prefix, r"\??\S:\Steam Apps\Game\Game.exe", &same).unwrap(), games.join("Game.exe"));
        let win32 = games.join("Win32");
        std::fs::create_dir_all(&win32).unwrap();
        assert_eq!(walk_case_blind(Path::new("/"), &win32, r"..\.\game.exe", &same), games.join("Game.exe"));
        assert_eq!(walk_case_blind(Path::new("/"), &win32, "../game.exe", &same), games.join("Game.exe"));
        assert_eq!(unix_path(&prefix, r"Q:\nothing", &same), None);
        assert_eq!(root_drive(&prefix).as_deref(), Some("Z:"));
    }

    #[test]
    fn a_missing_process_is_named_as_not_running() {
        assert!(read_proc(u32::MAX - 1, "stat").unwrap_err().to_string().contains("is not running"));
        assert!(!alive(u32::MAX - 1));
        assert!(wait_exit(u32::MAX - 1, Duration::ZERO).unwrap());
    }

    #[test]
    fn keeps_a_drive_path_inside_its_drive() {
        let dir = tempfile::tempdir().unwrap();
        let prefix = dir.path().join("pfx");
        let drive_c = prefix.join("drive_c");
        std::fs::create_dir_all(prefix.join("dosdevices")).unwrap();
        std::fs::create_dir_all(drive_c.join("Games")).unwrap();
        std::fs::write(drive_c.join("x.exe"), b"MZ").unwrap();
        // As Wine and Proton make it: relative.
        std::os::unix::fs::symlink("../drive_c", prefix.join("dosdevices/c:")).unwrap();
        assert_eq!(unix_path(&prefix, r"C:\x.exe", &same).unwrap(), drive_c.join("x.exe"));
        assert_eq!(unix_path(&prefix, r"C:\Games\..\x.exe", &same).unwrap(), drive_c.join("x.exe"));
        assert_eq!(unix_path(&prefix, r"C:\..\x.exe", &same).unwrap(), drive_c.join("x.exe"));
        assert_eq!(unix_path(&prefix, r"C:\..\..\..\X.EXE", &same).unwrap(), drive_c.join("x.exe"));
    }

    #[test]
    fn a_process_s_files_go_by_its_innermost_id() {
        assert_eq!(own_id("Name:\tGame.exe\nNSpid:\t43088\t65\n"), Some(65));
        assert_eq!(own_id("NSpid:\t43088\n"), Some(43088));
        assert_eq!(own_id("Name:\tGame.exe\n"), None);
        assert_eq!(file_pid(std::process::id()).unwrap(), std::process::id());
        assert_eq!(file_pid(u32::MAX).unwrap(), u32::MAX, "no process has this id");
        assert_eq!(file_pid_in(7, Err(io::Error::from_raw_os_error(libc::ESRCH))).unwrap(), 7, "it ended meanwhile");
        assert!(matches!(file_pid_in(7, Err(io::Error::from_raw_os_error(libc::EACCES))), Err(Error::Io { .. })));
        assert!(file_pid_in(7, Ok("Name:\tGame.exe\n".into())).unwrap_err().to_string().contains("NSpid"));
    }

    #[test]
    fn plain_paths_lose_dots_without_following_links() {
        assert_eq!(lexically_plain(Path::new("/p/dosdevices/../drive_c/./x")), PathBuf::from("/p/drive_c/x"));
        assert_eq!(lexically_plain(Path::new("/../a")), PathBuf::from("/a"));
    }

    /// Starts a program this test has just copied. While another test's child is between fork and
    /// exec it holds the copy open for writing, and Linux will not run it.
    pub(crate) fn start_copy(command: &mut std::process::Command) -> std::process::Child {
        let deadline = Instant::now() + Duration::from_secs(5);
        loop {
            match command.spawn() {
                Err(e) if e.raw_os_error() == Some(libc::ETXTBSY) && Instant::now() < deadline => std::thread::sleep(Duration::from_millis(5)),
                started => return started.unwrap(),
            }
        }
    }

    /// A stand-in for a Wine program: a copy of bash under `loader`'s name, started as `arg0`
    /// in `cwd`, waiting on a pipe no one writes to. (Not sleep, which may be a multicall
    /// binary that goes by the name it was started as.) Killed when dropped.
    struct Fake(std::process::Child);

    impl Fake {
        fn start(bin: &Path, loader: &str, arg0: &str, cwd: &Path) -> Fake {
            use std::os::unix::process::CommandExt;
            let exe = bin.join(loader);
            if !exe.exists() {
                std::fs::create_dir_all(bin).unwrap();
                std::fs::copy("/bin/bash", &exe).unwrap();
            }
            let mut command = std::process::Command::new(&exe);
            command.arg0(arg0).args(["-c", "read -r _"]).stdin(std::process::Stdio::piped()).current_dir(cwd);
            let child = start_copy(&mut command);
            // The kernel shows the new name and folder once exec is done.
            let deadline = Instant::now() + Duration::from_secs(5);
            while arguments(child.id()).ok().and_then(|a| a.into_iter().next()).as_deref() != Some(arg0) {
                assert!(Instant::now() < deadline, "the stand-in never ran");
                std::thread::sleep(Duration::from_millis(10));
            }
            Fake(child)
        }

        fn pid(&self) -> u32 {
            self.0.id()
        }
    }

    impl Drop for Fake {
        fn drop(&mut self) {
            let _ = self.0.kill();
            let _ = self.0.wait();
        }
    }

    /// A program that draws, through Wayland.
    fn program(pid: u32, started_as: &str, exe: &str, secs: u64) -> Program {
        Program {
            pid,
            started_as: started_as.into(),
            exe: Some(exe.into()),
            prefix: Some("/pfx".into()),
            ran: Duration::from_secs(secs),
            draws: true,
            wayland: true,
            loaded: false,
        }
    }

    /// The process ids listed, and whether each is listed without a window.
    fn listed(programs: Vec<Program>, titled: &[u32]) -> Vec<(u32, bool)> {
        let titles = titled.iter().map(|p| (*p, "A title".to_string())).collect();
        let mut out: Vec<_> = windowed(programs, &titles).into_iter().map(|w| (w.pid, w.window_unseen)).collect();
        out.sort();
        out
    }

    #[test]
    fn a_game_whose_window_is_not_on_this_display_is_listed_once_it_has_run_a_while() {
        let evo = |secs| program(7, r"S:\common\Assetto Corsa EVO\AssettoCorsaEVO.exe", "/g/AssettoCorsaEVO.exe", secs);
        assert_eq!(listed(vec![evo(19)], &[]), []);
        assert_eq!(listed(vec![evo(20)], &[]), [(7, true)]);
        assert_eq!(listed(vec![evo(1)], &[7]), [(7, false)], "a window is listed at once");
        let row = windowed(vec![evo(20)], &Default::default()).remove(0);
        assert_eq!((row.name.as_str(), row.title.as_str()), ("AssettoCorsaEVO", "AssettoCorsaEVO.exe"));
        let x11 = |secs| Program { wayland: false, ..evo(secs) };
        assert_eq!(listed(vec![x11(59)], &[]), [], "its window may be on its way");
        assert_eq!(listed(vec![x11(60)], &[]), [(7, true)], "inside gamescope, say");
        assert_eq!(listed(vec![Program { loaded: true, draws: false, ..x11(1) }], &[]), [(7, true)], "HeadStart is on in it");
    }

    #[test]
    fn wine_s_own_programs_are_not_listed_without_a_window() {
        for own in [r"C:\windows\system32\services.exe", r"c:\Windows\explorer.exe", r"\??\C:\windows\system32\steam.exe", "C:/windows/system32/winedevice.exe"] {
            assert_eq!(listed(vec![program(1, own, "/p/own.exe", 900)], &[]), [], "{own}");
            assert_eq!(listed(vec![program(1, own, "/p/own.exe", 900)], &[1]), [(1, false)], "{own}");
        }
        assert_eq!(listed(vec![program(1, "/home/me/pfx/drive_c/windows/system32/winecfg.exe", "/p/own.exe", 900)], &[]), []);
        assert_eq!(listed(vec![program(1, r"C:\windows games\a.exe", "/p/a.exe", 900)], &[]), [(1, true)]);
        assert_eq!(listed(vec![program(1, "/home/me/pfx/drive_c/Games/a.exe", "/p/a.exe", 900)], &[]), [(1, true)]);
        assert_eq!(listed(vec![program(1, "é.exe", "/p/é.exe", 900)], &[]), [(1, true)]);
    }

    /// Still Wakes the Deep's launcher has the game's own file name, a folder up, and Unity's
    /// crash handler sits beside the game: a backend claims either as it does the game.
    #[test]
    fn a_launcher_or_crash_handler_is_not_listed_for_its_game() {
        let stub = || Program { draws: false, ..program(1, r"C:\g\Game.exe", "/g/Game.exe", 900) };
        let game = |wayland| Program { wayland, ..program(2, r"C:\g\Win64\Game.exe", "/g/Win64/Game.exe", 890) };
        assert_eq!(listed(vec![stub(), game(true)], &[]), [(2, true)]);
        assert_eq!(listed(vec![stub(), game(false)], &[2]), [(2, false)]);
        let helper = |wayland| Program { wayland, ..program(3, r"C:\g\Helper.exe", "/g/Helper.exe", 890) };
        assert_eq!(listed(vec![game(false), helper(false)], &[2]), [(2, false)], "the game's window is here, so a helper's would be");
        assert_eq!(listed(vec![helper(false), game(true)], &[3]), [(2, true), (3, false)], "a launcher on X11 and its game on Wayland");
    }

    #[test]
    fn one_process_stands_for_the_others_run_from_its_executable() {
        let of = |pid, secs| program(pid, r"C:\g\Game.exe", "/g/Game.exe", secs);
        assert_eq!(listed(vec![of(1, 900), of(2, 800)], &[2]), [(2, false)], "the one with the window");
        assert_eq!(listed(vec![of(5, 800), of(9, 900), of(6, 800)], &[]), [(9, true)], "else the one that has run longest");
        assert_eq!(listed(vec![of(6, 800), of(5, 800)], &[]), [(5, true)], "or one of those started together");
        assert_eq!(listed(vec![Program { draws: false, ..of(1, 900) }, of(2, 800)], &[]), [(2, true)], "a copy that only watches over the game is not it");
        assert_eq!(listed(vec![Program { loaded: true, ..of(1, 900) }, of(2, 800)], &[2]), [(1, true), (2, false)], "HeadStart is on in the first");
        let java = |pid| Program { prefix: None, ..program(pid, "/usr/bin/java", "/usr/bin/java", 900) };
        assert_eq!(listed(vec![java(1), java(2)], &[1]), [(1, false), (2, true)], "a launcher and its game share a Java");
    }

    /// The paths are those of programs run under Debian's Wine 10.0.
    #[test]
    fn a_program_s_mapped_files_say_whether_and_through_what_it_draws() {
        let files = |names: &[&str]| names.iter().map(|n| format!("/usr/lib/x86_64-linux-gnu/wine/{n}")).collect::<Vec<_>>();
        let window = files(&["x86_64-windows/user32.dll", "x86_64-windows/winewayland.drv", "x86_64-unix/winewayland.so"]);
        assert!(!draws(&window, false) && draws_through_wayland(&window));
        assert!(draws(&files(&["x86_64-unix/opengl32.so"]), false));
        assert!(draws(&files(&["x86_64-unix/winevulkan.so"]), false));
        let x11 = files(&["x86_64-unix/winex11.so", "x86_64-unix/opengl32.so"]);
        assert!(draws(&x11, false) && !draws_through_wayland(&x11));
        let java = ["/usr/lib/x86_64-linux-gnu/libGL.so.1.7.0".to_string()];
        assert!(draws(&java, true) && !draws(&java, false));
    }

    #[test]
    fn a_program_that_shows_nothing_of_itself_is_listed_by_its_window() {
        let hidden = || Program { exe: None, prefix: None, draws: false, wayland: false, ..program(1, r"C:\g\Game.exe", "", 900) };
        assert_eq!(listed(vec![hidden()], &[1]), [(1, false)]);
        assert_eq!(listed(vec![hidden()], &[]), []);
        assert!(Program::of(u32::MAX - 1, "Game.exe".into(), 0).is_err(), "one that has closed");
    }

    #[test]
    fn a_process_just_started_has_run_no_time_to_speak_of() {
        let dir = tempfile::tempdir().unwrap();
        let wine = Fake::start(&dir.path().join("bin"), "wine64-preloader", r"C:\g\Game.exe", dir.path());
        assert!(ran_for(wine.pid(), since_boot().unwrap()).unwrap() < WAYLAND_WAIT);
        assert!(ran_for(u32::MAX - 1, 0).is_err());
    }

    #[test]
    fn finds_a_program_wine_started_by_its_unix_path() {
        let dir = tempfile::tempdir().unwrap();
        let bin = dir.path().join("wine/bin");
        let game = dir.path().join("My Games/Dinn");
        std::fs::create_dir_all(&game).unwrap();
        let exe = game.join("ObraDinn.exe");
        std::fs::write(&exe, b"MZ").unwrap();
        let path = exe.to_str().unwrap();

        let wine = Fake::start(&bin, "wine64-preloader", path, dir.path());
        assert_eq!(windows_exe(wine.pid()).unwrap().as_deref(), Some(path));
        assert_eq!(exe_path(wine.pid()).unwrap(), exe);
        assert!(games().iter().any(|(p, _)| *p == wine.pid()));
        assert!(list_all().unwrap().contains(&(wine.pid(), "ObraDinn.exe".into())));
        assert_eq!(running_in(&game).unwrap(), vec![(wine.pid(), exe.clone())]);

        // A Linux program may be called anything: one not run by Wine is no game.
        let native = Fake::start(&bin, "mono", path, dir.path());
        assert_eq!(windows_exe(native.pid()).unwrap(), None);
    }

    #[test]
    fn finds_a_program_wine_started_by_a_relative_path() {
        let dir = tempfile::tempdir().unwrap();
        let bin = dir.path().join("wine/bin");
        let game = dir.path().join("Blue Estate/Binaries");
        std::fs::create_dir_all(game.join("Win32")).unwrap();
        std::fs::create_dir_all(game.join("Win64")).unwrap();
        std::fs::write(game.join("Win64/BEGame.exe"), b"MZ").unwrap();

        // As Blue Estate's launcher starts the game.
        let wine = Fake::start(&bin, "wine64-preloader", r"..\win64\begame.exe", &game.join("Win32"));
        assert_eq!(windows_exe(wine.pid()).unwrap().as_deref(), Some(r"..\win64\begame.exe"));
        assert_eq!(exe_path(wine.pid()).unwrap(), game.join("Win64/BEGame.exe"));
        assert!(games().iter().any(|(p, _)| *p == wine.pid()));
        assert!(list_all().unwrap().contains(&(wine.pid(), "begame.exe".into())));
        assert_eq!(running_in(&game).unwrap(), vec![(wine.pid(), game.join("Win64/BEGame.exe"))]);

        // Named from a folder other than the one it runs in: no path, rather than a wrong one.
        let elsewhere = Fake::start(&bin, "wine64-preloader", r"Win64\BEGame.exe", &game.join("Win64"));
        assert_eq!(windows_exe(elsewhere.pid()).unwrap().as_deref(), Some(r"Win64\BEGame.exe"));
        assert!(exe_path(elsewhere.pid()).unwrap_err().to_string().contains("not in its current folder"));

        // A relative name says too little on its own: a program not run by Wine is no game.
        let native = Fake::start(&bin, "sleep", "BEGame.exe", &game.join("Win64"));
        assert_eq!(windows_exe(native.pid()).unwrap(), None);
        assert!(!games().iter().any(|(p, _)| *p == native.pid()));
    }
}
