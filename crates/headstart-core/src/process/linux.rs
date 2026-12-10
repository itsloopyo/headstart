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
//! A Java game's own Linux build is a game here too (native.rs).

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

/// The Windows path a Wine program was started as, or `None` for a process Wine does not run.
/// Wine puts it first in the process's arguments, and runs every program through its loader
/// (wine, wine64, wine64-preloader and the like). The path is relative where the program's
/// parent started it so (Blue Estate's launcher starts ..\Win64\BEGame.exe); such a path says
/// too little on its own, so it stands only where the loader is seen to be Wine's.
fn windows_exe(pid: u32) -> Result<Option<String>, Error> {
    let Some(first) = arguments(pid)?.into_iter().next() else { return Ok(None) };
    let absolute = is_windows_exe(&first);
    if !absolute && !is_relative_windows_exe(&first) {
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
    native::exe(pid).is_some()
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

/// Every PE file the process has mapped, by the path inside its own mount namespace, in the
/// order the mappings run, each once.
fn mapped_images(pid: u32) -> Result<Vec<String>, Error> {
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
        let lower = path.to_ascii_lowercase();
        let image = [".exe", ".dll", ".drv", ".asi", ".ocx"].iter().any(|e| lower.ends_with(e));
        if image && !out.iter().any(|p| p == path) {
            out.push(path.to_string());
        }
    }
    Ok(out)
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
    // starttime, in clock ticks since boot, is stat's 22nd field: the 20th after the name.
    let ticks: u64 = stat_fields(pid)?
        .get(19)
        .and_then(|t| t.parse().ok())
        .ok_or_else(|| Error::Invalid(format!("/proc/{pid}/stat gives no start time")))?;
    let hz = u64::try_from(unsafe { libc::sysconf(libc::_SC_CLK_TCK) }).ok().filter(|h| *h > 0).unwrap_or(100);
    Ok(UNIX_EPOCH_TICKS + boot_time()? * 10_000_000 + ticks * (10_000_000 / hz))
}

/// Whether the process runs a 32-bit Windows program, from its executable's PE header: Wine's
/// WoW64 runs one in a 64-bit Unix process. A Linux Java game is never counted as one.
pub fn is_x86(pid: u32) -> Result<bool, Error> {
    if is_native_java(pid) {
        return Ok(false);
    }
    let exe = host_path(pid, &exe_path(pid)?);
    Ok(super::probe_file(&exe)?.x86)
}

/// Whether the process is running, and not a zombie waiting for its parent.
fn alive(pid: u32) -> bool {
    stat_fields(pid).is_ok_and(|f| f.first().is_some_and(|s| s != "Z" && s != "X"))
}

/// Every running Wine program and Linux Java game, and the path it was started as.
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

/// A running program from a Steam library that Wine does not run and that is no Java game.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SteamProgram {
    pub pid: u32,
    /// Its executable as /proc/<pid>/exe names it, inside the process's own mount namespace.
    pub link: PathBuf,
    /// Its executable as this process opens it; `None` for a program the caller already knew.
    pub exe: Option<PathBuf>,
}

/// Every running program from a Steam library that Wine does not run and that is no Java game:
/// a game's own Linux build, which Headstart cannot load into (only a Windows game under Proton,
/// or a Java game), or one of Steam's own tools (the Linux runtime, Proton's loader before Wine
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

/// Wine programs with a visible, titled top-level window: the ones a person could be playing.
/// Without an X display to ask, every Wine program outside the prefix's Windows folder.
/// Sorted by name.
pub fn list_windowed() -> Result<Vec<WindowedProcess>, Error> {
    let titles = x11::titles();
    let mut out: Vec<WindowedProcess> = games()
        .into_iter()
        .filter_map(|(pid, windows)| {
            let path = exe_path(pid).ok();
            let title = match &titles {
                Some(t) => t.get(&pid)?.clone(),
                None => {
                    if path.as_deref().and_then(Path::parent).is_some_and(super::probe::in_windows_directory) {
                        return None;
                    }
                    windows_file_name(&windows).to_string()
                }
            };
            let name = Path::new(windows_file_name(&windows)).file_stem().map(|s| s.to_string_lossy().into_owned()).unwrap_or_else(|| format!("pid {pid}"));
            Some(WindowedProcess { pid, name, title, exe_path: path.map(|p| p.display().to_string()) })
        })
        .collect();
    out.sort_by_cached_key(|p| p.name.to_ascii_lowercase());
    Ok(out)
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
        let backend = native::backend(pid).map(|_| JAVA_BACKEND.to_string());
        return Ok(own.into_iter().chain(native::modules(pid)).chain(backend).collect());
    }
    if windows_exe(pid)?.is_none() {
        return Err(Error::Invalid(format!("process {pid} is not a Windows program running under Wine or Proton")));
    }
    Ok(mapped_images(pid)?.iter().map(|p| windows_file_name(p).to_string()).collect())
}

/// The full path of a module loaded in a process, by its file name, as this process opens it.
pub fn module_path(pid: u32, name: &str) -> Result<Option<PathBuf>, Error> {
    if is_native_java(pid) {
        return Ok(native::backend(pid).filter(|_| name.eq_ignore_ascii_case(JAVA_BACKEND)));
    }
    Ok(mapped_images(pid)?.into_iter().find(|p| windows_file_name(p).eq_ignore_ascii_case(name)).map(|p| host_path(pid, Path::new(&p))))
}

/// The file name of the Headstart backend loaded in a process, if one is. Every backend's DLL
/// is named `UniversalHeadTracking.<engine>.dll`.
pub fn backend_module(pid: u32) -> Result<Option<String>, Error> {
    Ok(module_names(pid)?.into_iter().find(|n| n.to_ascii_lowercase().starts_with("universalheadtracking.")))
}

#[cfg(test)]
mod tests {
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
    fn plain_paths_lose_dots_without_following_links() {
        assert_eq!(lexically_plain(Path::new("/p/dosdevices/../drive_c/./x")), PathBuf::from("/p/drive_c/x"));
        assert_eq!(lexically_plain(Path::new("/../a")), PathBuf::from("/a"));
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
            let child = std::process::Command::new(&exe)
                .arg0(arg0)
                .args(["-c", "read -r _"])
                .stdin(std::process::Stdio::piped())
                .current_dir(cwd)
                .spawn()
                .unwrap();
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
