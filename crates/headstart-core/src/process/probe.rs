// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The evidence about a game that `engine::identify` reads: from the running process, or from
//! its files alone for one that is not running.

#[cfg(windows)]
use std::ffi::c_void;
use std::path::{Path, PathBuf};

#[cfg(windows)]
use windows_sys::Win32::Storage::FileSystem::{GetFileVersionInfoSizeW, GetFileVersionInfoW, VerQueryValueW};
#[cfg(windows)]
use windows_sys::Win32::System::Diagnostics::Debug::ReadProcessMemory;
#[cfg(windows)]
use windows_sys::Win32::System::Threading::{OpenProcess, PROCESS_QUERY_LIMITED_INFORMATION, PROCESS_VM_READ};

use super::eos::eos_anticheat;
use super::{exe_path, is_x86, module_names};
use crate::engine::{anticheat_file, ends_with_ci, Probe};
#[cfg(windows)]
use crate::win::{from_wide, os_error, wide, Handle};
use crate::Error;

/// What was read from each file, with the size and modified time it had then.
type ByStamp<T> = std::collections::HashMap<PathBuf, (u64, std::time::SystemTime, T)>;

/// The CompanyName, ProductName and FileDescription of a file's version resource, in that
/// order. What a resource that loaded says is kept while the file's size and modified time
/// stay the same, so a probe every refresh loads it once. A file whose resource did not load
/// is read again each time, since a failure to load may pass.
fn version_strings(path: &Path) -> [Option<String>; 3] {
    use std::collections::HashMap;
    use std::sync::{Mutex, OnceLock};
    static SEEN: OnceLock<Mutex<ByStamp<[Option<String>; 3]>>> = OnceLock::new();
    let seen = SEEN.get_or_init(|| Mutex::new(HashMap::new()));
    // Taken before the resource is read, so a file that changes meanwhile is read again.
    let stamp = std::fs::metadata(path).and_then(|m| Ok((m.len(), m.modified()?))).ok();
    if let Some((len, at)) = stamp {
        let known = seen.lock().unwrap().get(path).filter(|e| e.0 == len && e.1 == at).map(|e| e.2.clone());
        if let Some(strings) = known {
            return strings;
        }
    }
    let strings = read_version_strings(path);
    if let (Some((len, at)), Some(strings)) = (stamp, &strings) {
        seen.lock().unwrap().insert(path.to_path_buf(), (len, at, strings.clone()));
    }
    strings.unwrap_or_default()
}

/// The three strings from one read of the file's version resource, or `None` when it has
/// none or it did not load.
#[cfg(windows)]
fn read_version_strings(path: &Path) -> Option<[Option<String>; 3]> {
    let file = wide(&path.display().to_string());
    let size = unsafe { GetFileVersionInfoSizeW(file.as_ptr(), std::ptr::null_mut()) };
    if size == 0 {
        return None;
    }
    let mut data = vec![0u8; size as usize];
    if unsafe { GetFileVersionInfoW(file.as_ptr(), 0, size, data.as_mut_ptr() as *mut c_void) } == 0 {
        return None;
    }
    Some(query_version_strings(&data))
}

/// CompanyName, ProductName and FileDescription out of a version resource laid out as
/// GetFileVersionInfoW hands it over.
#[cfg(windows)]
fn query_version_strings(data: &[u8]) -> [Option<String>; 3] {
    let mut ptr: *mut c_void = std::ptr::null_mut();
    let mut len = 0u32;
    let translation = wide("\\VarFileInfo\\Translation");
    let (lang, page) = if unsafe { VerQueryValueW(data.as_ptr() as *const c_void, translation.as_ptr(), &mut ptr, &mut len) } != 0
        && len >= 4
    {
        let pair = unsafe { std::slice::from_raw_parts(ptr as *const u16, 2) };
        (pair[0], pair[1])
    } else {
        (0x0409, 0x04B0)
    };
    ["CompanyName", "ProductName", "FileDescription"].map(|key| {
        let query = wide(&format!("\\StringFileInfo\\{lang:04x}{page:04x}\\{key}"));
        let mut ptr: *mut c_void = std::ptr::null_mut();
        let mut len = 0u32;
        if unsafe { VerQueryValueW(data.as_ptr() as *const c_void, query.as_ptr(), &mut ptr, &mut len) } == 0 || len == 0 {
            return None;
        }
        let text = unsafe { std::slice::from_raw_parts(ptr as *const u16, len as usize) };
        let s = from_wide(text).trim().to_string();
        (!s.is_empty()).then_some(s)
    })
}

/// The version strings of a module loaded in a running process, read from its image in
/// memory: the Game Pass (GDK) builds of Kingdom Come: Deliverance I and II keep their
/// executables where no other process may open them (access denied, 2026-11-26), and the
/// loaded image holds the same resource. A module with no version resource gives none.
#[cfg(windows)]
fn module_version_strings(pid: u32, name: &str) -> Result<[Option<String>; 3], Error> {
    let mut base = None;
    super::each_module(pid, &mut |m| {
        if from_wide(&m.szModule).eq_ignore_ascii_case(name) {
            base = Some(m.modBaseAddr as usize);
        }
        base.is_none()
    })?;
    let base = base.ok_or_else(|| Error::Invalid(format!("process {pid} has no module {name}")))?;
    let process = unsafe { OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, 0, pid) };
    if process.is_null() {
        return Err(os_error(format!("OpenProcess({pid}) to read the version resource of {name}")));
    }
    let process = Handle(process);
    let read = |at: usize, len: usize| -> Result<Vec<u8>, Error> {
        let mut out = vec![0u8; len];
        let mut got = 0usize;
        if unsafe { ReadProcessMemory(process.0, at as *const c_void, out.as_mut_ptr() as *mut c_void, len, &mut got) } == 0
            || got != len
        {
            return Err(os_error(format!("ReadProcessMemory({at:#x}, {len}) in {name} of process {pid}")));
        }
        Ok(out)
    };
    let resource = image_version_resource(base, &read).map_err(|e| match e {
        Error::Invalid(what) => Error::Invalid(format!("{name} in process {pid}: {what}")),
        e => e,
    })?;
    Ok(resource.map_or([None, None, None], |r| query_version_strings(&r)))
}

/// What `read_version_strings` reads on Linux, where no Win32 call does: the version resource
/// found through the file's section table, walked as VerQueryValueW walks it.
#[cfg(not(windows))]
fn read_version_strings(path: &Path) -> Option<[Option<String>; 3]> {
    let image = std::fs::read(path).ok()?;
    let read = |at: usize, len: usize| -> Result<Vec<u8>, Error> {
        let offset = file_offset(&image, at).ok_or_else(|| Error::Invalid(format!("address {at:#x} is in no section of the file")))?;
        image.get(offset..offset + len).map(<[u8]>::to_vec).ok_or_else(|| Error::Invalid("the file is cut short".into()))
    };
    let resource = image_version_resource(0, &read).ok()??;
    Some(parse_version_strings(&resource))
}

/// Where an image's relative address `rva` lies in its file: in the headers as it is, else
/// through the section that holds it.
#[cfg(not(windows))]
fn file_offset(image: &[u8], rva: usize) -> Option<usize> {
    let u16_at = |at: usize| image.get(at..at + 2).map(|b| u16::from_le_bytes([b[0], b[1]]) as usize);
    let u32_at = |at: usize| image.get(at..at + 4).map(|b| u32::from_le_bytes(b.try_into().unwrap()) as usize);
    let pe = u32_at(0x3C)?;
    let sections = u16_at(pe + 6)?;
    let optional = u16_at(pe + 20)?;
    let table = pe + 24 + optional;
    // SizeOfHeaders, at +60 of the optional header in PE32 and PE32+ alike.
    if rva < u32_at(pe + 24 + 60)? {
        return Some(rva);
    }
    (0..sections).find_map(|i| {
        let at = table + i * 40;
        let (virtual_size, address, raw_size, raw) = (u32_at(at + 8)?, u32_at(at + 12)?, u32_at(at + 16)?, u32_at(at + 20)?);
        let size = virtual_size.max(raw_size);
        (rva >= address && rva < address + size && rva - address < raw_size).then(|| raw + (rva - address))
    })
}

/// CompanyName, ProductName and FileDescription out of a VS_VERSIONINFO, as `query_version_strings`
/// reads them on Windows: from the string table of the first language VarFileInfo's Translation
/// names, else US English in Unicode.
#[cfg(not(windows))]
fn parse_version_strings(data: &[u8]) -> [Option<String>; 3] {
    let none = [None, None, None];
    let Some(root) = VersionNode::at(data, 0, data.len()) else { return none };
    let translation = root
        .children(data)
        .filter(|c| c.key == "VarFileInfo")
        .flat_map(|c| c.children(data).collect::<Vec<_>>())
        .find(|v| v.key == "Translation")
        .and_then(|v| data.get(v.value..v.value + 4).map(|b| (u16::from_le_bytes([b[0], b[1]]), u16::from_le_bytes([b[2], b[3]]))));
    let (lang, page) = translation.unwrap_or((0x0409, 0x04B0));
    let table = format!("{lang:04x}{page:04x}");
    let Some(strings) = root
        .children(data)
        .filter(|c| c.key == "StringFileInfo")
        .flat_map(|c| c.children(data).collect::<Vec<_>>())
        .find(|t| t.key.eq_ignore_ascii_case(&table))
    else {
        return none;
    };
    ["CompanyName", "ProductName", "FileDescription"].map(|key| {
        let node = strings.children(data).find(|n| n.key == key)?;
        // A string's wValueLength counts UTF-16 units, its terminator included.
        let units: Vec<u16> = data
            .get(node.value..(node.value + node.value_length * 2).min(node.end))?
            .chunks_exact(2)
            .map(|b| u16::from_le_bytes([b[0], b[1]]))
            .take_while(|&u| u != 0)
            .collect();
        let s = String::from_utf16_lossy(&units).trim().to_string();
        (!s.is_empty()).then_some(s)
    })
}

/// One block of a VS_VERSIONINFO: its key, where its value starts, its value's length as the
/// block gives it, and where its children start and the block ends.
#[cfg(not(windows))]
struct VersionNode {
    key: String,
    value: usize,
    value_length: usize,
    children: usize,
    end: usize,
}

#[cfg(not(windows))]
impl VersionNode {
    fn at(data: &[u8], at: usize, limit: usize) -> Option<VersionNode> {
        let u16_at = |o: usize| data.get(o..o + 2).map(|b| u16::from_le_bytes([b[0], b[1]]) as usize);
        let length = u16_at(at)?;
        if length < 6 || at + length > limit {
            return None;
        }
        let (value_length, kind) = (u16_at(at + 2)?, u16_at(at + 4)?);
        let mut units = Vec::new();
        let mut o = at + 6;
        loop {
            let u = u16_at(o)? as u16;
            o += 2;
            if u == 0 {
                break;
            }
            units.push(u);
        }
        let align = |o: usize| (o + 3) & !3;
        let value = align(o);
        // Text values count UTF-16 units, binary ones bytes.
        let value_bytes = if kind == 1 { value_length * 2 } else { value_length };
        Some(VersionNode {
            key: String::from_utf16_lossy(&units),
            value,
            value_length,
            children: align(value + value_bytes),
            end: at + length,
        })
    }

    fn children<'a>(&self, data: &'a [u8]) -> impl Iterator<Item = VersionNode> + 'a {
        let (mut at, end) = (self.children, self.end);
        std::iter::from_fn(move || {
            if at >= end {
                return None;
            }
            let node = VersionNode::at(data, at, end)?;
            at = (node.end + 3) & !3;
            Some(node)
        })
    }
}

/// The version resource of the image loaded at `base`, as `read(address, length)` reads it,
/// laid out as GetFileVersionInfoW hands one over; `None` when it has none. A malformed image
/// is an `Error::Invalid` saying what is wrong with it.
fn image_version_resource(base: usize, read: &dyn Fn(usize, usize) -> Result<Vec<u8>, Error>) -> Result<Option<Vec<u8>>, Error> {
    let u16_at = |b: &[u8], at: usize| u16::from_le_bytes([b[at], b[at + 1]]);
    let u32_at = |b: &[u8], at: usize| u32::from_le_bytes(b[at..at + 4].try_into().unwrap());
    let bad = |what: &str| Error::Invalid(what.to_string());
    let dos = read(base, 0x40)?;
    if &dos[..2] != b"MZ" {
        return Err(bad("the image does not start with MZ"));
    }
    let pe = base + u32_at(&dos, 0x3C) as usize;
    let nt = read(pe, 24 + 2)?;
    if &nt[..4] != b"PE\0\0" {
        return Err(bad("no PE signature where the DOS header points"));
    }
    // The resource entry of the data directory, the third: optional header +112 in PE32+,
    // +96 in PE32.
    let directory = match u16_at(&nt, 24) {
        0x20B => pe + 24 + 112 + 2 * 8,
        0x10B => pe + 24 + 96 + 2 * 8,
        m => return Err(bad(&format!("optional header magic {m:#06x}"))),
    };
    let entry = read(directory, 8)?;
    let (root_rva, root_size) = (u32_at(&entry, 0) as usize, u32_at(&entry, 4) as usize);
    if root_rva == 0 || root_size == 0 {
        return Ok(None);
    }
    let root = base + root_rva;
    // What the first entry of the resource directory at `dir` (from the root) whose id is
    // among `ids` points at, in the order `ids` gives; any entry's when `ids` is empty.
    let find = |dir: usize, ids: &[u32]| -> Result<Option<u32>, Error> {
        if dir + 16 > root_size {
            return Err(bad("a resource directory lies past the end of the resources"));
        }
        let head = read(root + dir, 16)?;
        let count = u16_at(&head, 12) as usize + u16_at(&head, 14) as usize;
        if dir + 16 + count * 8 > root_size {
            return Err(bad("a resource directory's entries run past the end of the resources"));
        }
        let entries: Vec<(u32, u32)> =
            read(root + dir + 16, count * 8)?.chunks(8).map(|e| (u32_at(e, 0), u32_at(e, 4))).collect();
        if ids.is_empty() {
            return Ok(entries.first().map(|e| e.1));
        }
        Ok(ids.iter().find_map(|id| entries.iter().find(|e| e.0 == *id)).map(|e| e.1))
    };
    const SUBDIRECTORY: u32 = 0x8000_0000;
    const RT_VERSION: u32 = 16;
    const VS_VERSION_INFO: u32 = 1;
    let Some(by_type) = find(0, &[RT_VERSION])? else { return Ok(None) };
    if by_type & SUBDIRECTORY == 0 {
        return Err(bad("the version resources are not a directory"));
    }
    let Some(by_name) = find((by_type & !SUBDIRECTORY) as usize, &[VS_VERSION_INFO])? else { return Ok(None) };
    if by_name & SUBDIRECTORY == 0 {
        return Err(bad("the version resource's languages are not a directory"));
    }
    // Language neutral, then US English, as FindResourceW tries them on an English system;
    // any other language after.
    let languages = (by_name & !SUBDIRECTORY) as usize;
    let data = match find(languages, &[0, 0x409])? {
        Some(d) => Some(d),
        None => find(languages, &[])?,
    };
    let Some(data) = data else { return Ok(None) };
    if data & SUBDIRECTORY != 0 || data as usize + 16 > root_size {
        return Err(bad("the version resource's data entry is not one inside the resources"));
    }
    let data = read(root + data as usize, 16)?;
    let (rva, size) = (u32_at(&data, 0) as usize, u32_at(&data, 4) as usize);
    // A VS_VERSIONINFO's length is a u16.
    if size > 0xFFFF {
        return Err(bad(&format!("a version resource of {size} bytes")));
    }
    // GetFileVersionInfoW leaves as much room again after the resource, which VerQueryValue
    // may write converted copies of its strings into; the buffer handed over is laid out the same.
    let mut resource = read(base + rva, size)?;
    // VerQueryValueW walks the resource by its own wLength, so one that claims more than was
    // read would send it past the end of the buffer.
    if size < 2 || u16_at(&resource, 0) as usize > size {
        return Err(bad(&format!("a version resource of {size} bytes that says it is longer")));
    }
    resource.resize(size * 2, 0);
    Ok(Some(resource))
}

pub(super) fn entry_names(dir: &Path) -> Vec<String> {
    std::fs::read_dir(dir)
        .map(|it| it.flatten().map(|e| e.file_name().to_string_lossy().into_owned()).collect())
        .unwrap_or_default()
}

/// The largest DLL looked into for the mark. The CameraUnlock mods are a few MB; game
/// DLLs past this size (Far Cry 6's 500 MB FC_m64d3d12.dll) are not read.
const MARK_SCAN_LIMIT: u64 = 16 << 20;

/// The DLLs and ASIs beside the executable whose bytes carry the CameraUnlock mark
/// (`oldmods::carries_mark`). The answer for each file is kept while its size and modified
/// time stay the same, so a probe every refresh reads a file once. A file gone since the folder was listed is passed over; one
/// that is there and does not read is an error, since Auto head tracking must not go into a game
/// whose mods it could not look at.
fn marked_mods(dir: &Path, names: &[String]) -> Result<Vec<String>, Error> {
    use std::collections::HashMap;
    use std::io::ErrorKind;
    use std::sync::{Mutex, OnceLock};
    static SEEN: OnceLock<Mutex<ByStamp<bool>>> = OnceLock::new();
    let seen = SEEN.get_or_init(|| Mutex::new(HashMap::new()));
    let io = |path: &Path, source: std::io::Error| Error::Io { what: format!("reading {} to look for a head-tracking mod", path.display()), source };
    let mut out = Vec::new();
    for name in names {
        if !(ends_with_ci(name, ".dll") || ends_with_ci(name, ".asi")) {
            continue;
        }
        let path = dir.join(name);
        let meta = match std::fs::metadata(&path) {
            Ok(m) => m,
            Err(e) if e.kind() == ErrorKind::NotFound => continue,
            Err(e) => return Err(io(&path, e)),
        };
        if !meta.is_file() || meta.len() > MARK_SCAN_LIMIT {
            continue;
        }
        let modified = meta.modified().map_err(|e| io(&path, e))?;
        let known = seen.lock().unwrap().get(&path).filter(|(len, at, _)| *len == meta.len() && *at == modified).map(|e| e.2);
        let marked = match known {
            Some(m) => m,
            None => {
                let bytes = match std::fs::read(&path) {
                    Ok(b) => b,
                    Err(e) if e.kind() == ErrorKind::NotFound => continue,
                    Err(e) => return Err(io(&path, e)),
                };
                let m = crate::oldmods::carries_mark(&bytes);
                seen.lock().unwrap().insert(path, (meta.len(), modified, m));
                m
            }
        };
        if marked {
            out.push(name.clone());
        }
    }
    Ok(out)
}

/// Whether a folder is the Windows folder or under it (System32 holds thousands of DLLs and
/// no game), from %SystemRoot%.
pub(super) fn in_windows_directory(dir: &Path) -> bool {
    let Some(root) = std::env::var_os("SystemRoot") else { return false };
    let lower = |p: &Path| p.to_string_lossy().to_ascii_lowercase();
    let root = lower(Path::new(&root));
    let dir = lower(dir);
    dir == root || dir.starts_with(&format!("{root}\\"))
}

/// How many folders above the executable's own are looked in for an EOS bootstrapper and for
/// an anti-cheat's files: Ready or Not's bootstrapper is three up, at the install root above
/// `ReadyOrNot\Binaries\Win64`.
const LEVELS_ABOVE: usize = 4;

/// A folder above the executable's, and its entries.
pub(super) struct Above {
    pub dir: PathBuf,
    pub names: Vec<String>,
}

/// The `LEVELS_ABOVE` folders above the executable's, nearest first, without the Windows
/// folder. One that cannot be listed has no entries: a Microsoft Store game's exe sits under
/// WindowsApps, which a user cannot list.
pub(super) fn above(exe_dir: &Path) -> Vec<Above> {
    exe_dir
        .ancestors()
        .skip(1)
        .take(LEVELS_ABOVE)
        .filter(|d| !in_windows_directory(d))
        .map(|d| Above { dir: d.to_path_buf(), names: entry_names(d) })
        .collect()
}

/// Whether a folder is one of the Program Files folders themselves, from the environment.
/// They hold every program's folder, an anti-cheat's own among them (an EasyAntiCheat_EOS
/// folder was found in `C:\Program Files (x86)`), so their entries say nothing about one game.
fn is_program_files(dir: &Path) -> bool {
    let lower = |p: &Path| p.to_string_lossy().to_ascii_lowercase();
    ["ProgramFiles", "ProgramFiles(x86)", "ProgramW6432"].iter().filter_map(std::env::var_os).any(|p| lower(Path::new(&p)) == lower(dir))
}

/// The entries of the folders `above` the executable's that are named as an anti-cheat's own
/// files are (`Probe::anticheat_above`).
fn anticheat_above(above: &[Above]) -> Vec<String> {
    above
        .iter()
        .take_while(|a| !holds_many_games(&a.dir))
        .filter(|a| !is_program_files(&a.dir))
        .flat_map(|a| &a.names)
        .filter(|n| anticheat_file(n).is_some())
        .cloned()
        .collect()
}

/// Whether a folder is taken to hold more than one game's install: a drive's root, or a Steam
/// library's `steamapps\common`. What lies in it or above it is not counted as one game's.
fn holds_many_games(dir: &Path) -> bool {
    let named = |d: &Path, name: &str| d.file_name().is_some_and(|n| n.eq_ignore_ascii_case(name));
    dir.parent().is_none_or(|parent| named(dir, "common") && named(parent, "steamapps"))
}

fn root_directories(exe_dir: &Path) -> Vec<String> {
    // Unreal games keep the exe in Binaries/<platform>, or in Binaries itself (Mirror's Edge).
    let in_binaries = exe_dir.file_name().is_some_and(|n| n.eq_ignore_ascii_case("Binaries"));
    let root = if in_binaries { exe_dir.parent() } else { exe_dir.parent().and_then(Path::parent) };
    let Some(root) = root else { return Vec::new() };
    let Ok(dirs) = std::fs::read_dir(root) else { return Vec::new() };
    let mut out = Vec::new();
    for dir in dirs.flatten().filter(|e| e.file_type().is_ok_and(|t| t.is_dir())) {
        let name = dir.file_name().to_string_lossy().into_owned();
        if let Ok(subs) = std::fs::read_dir(dir.path()) {
            for sub in subs.flatten().filter(|e| e.file_type().is_ok_and(|t| t.is_dir())) {
                out.push(format!("{name}/{}", sub.file_name().to_string_lossy()));
            }
        }
        out.push(name);
    }
    out
}

/// Everything `engine::identify` reads about a process. An executable path that cannot
/// be read is an error; an unreadable module list is recorded on the probe and the rest
/// of the evidence still counts.
pub fn probe(pid: u32) -> Result<Probe, Error> {
    let path = exe_path(pid)?;
    let (module_names, module_read_error, access_denied) = match module_names(pid) {
        Ok(m) => (m, None, false),
        Err(e) => (Vec::new(), Some(format!("module list unreadable ({e}): a 32-bit game or one running elevated")), e.access_denied()),
    };
    #[cfg_attr(not(windows), allow(unused_mut))]
    let mut files = files_of(&path);
    // Linux opens what Wine runs: a game whose executable this user cannot read does not start.
    #[cfg(windows)]
    let unnamed = files.company_name.is_none() && files.product_name.is_none() && files.file_description.is_none();
    #[cfg(windows)]
    if unnamed && matches!(std::fs::File::open(&path), Err(e) if e.kind() == std::io::ErrorKind::PermissionDenied) {
        // Recorded rather than failing the probe, as an unreadable module list is.
        match module_version_strings(pid, &files.executable_name) {
            Ok(strings) => [files.company_name, files.product_name, files.file_description] = strings,
            Err(e) => {
                files.version_read_error = Some(format!("the executable refuses to open and its running image's version resource did not read ({e})"))
            }
        }
    }
    // Only a running game is looked into for a mod under another name: the survey of
    // a library probes every executable in it from its files alone.
    // A DLL that does not read is recorded rather than failing the probe: callers ask
    // `probe` whether a game is still running, and a locked file must not answer no.
    let (marked_mods, mark_read_error) = match path.parent().filter(|d| !in_windows_directory(d)) {
        Some(d) => match marked_mods(d, &files.sibling_names) {
            Ok(m) => (m, None),
            Err(e) => (Vec::new(), Some(e.to_string())),
        },
        None => (Vec::new(), None),
    };
    Ok(Probe { module_names, module_read_error, access_denied, x86: is_x86(pid)?, marked_mods, mark_read_error, ..files })
}

pub(super) fn files_of(path: &Path) -> Probe {
    let dir = path.parent().map(Path::to_path_buf);
    let sibling_names = dir.as_deref().map(entry_names).unwrap_or_default();
    let above = dir.as_deref().map(above).unwrap_or_default();
    let (eos_anticheat, anticheat_read_error) = match eos_anticheat(path, &sibling_names, &above) {
        Ok(found) => (found, None),
        Err(e) => (None, Some(e)),
    };
    let [company_name, product_name, file_description] = version_strings(path);
    Probe {
        executable_name: path.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default(),
        executable_directory: dir.as_ref().map(|d| d.display().to_string()),
        module_names: Vec::new(),
        marked_mods: Vec::new(),
        mark_read_error: None,
        sibling_names,
        root_directories: dir.as_deref().map(root_directories).unwrap_or_default(),
        company_name,
        product_name,
        file_description,
        version_read_error: None,
        module_read_error: None,
        access_denied: false,
        x86: false,
        eos_anticheat,
        anticheat_read_error,
        anticheat_above: anticheat_above(&above),
    }
}

/// What `probe` reads of a game from its files alone, for one that is not running: no
/// modules, and 32-bit when its PE header says so.
pub fn probe_file(exe: &Path) -> Result<Probe, Error> {
    use std::io::Read;
    let io = |e| Error::Io { what: format!("reading {}", exe.display()), source: e };
    // A game's executable can be gigabytes, and the COFF header is in its first pages
    // unless the DOS header says otherwise: only then is the rest read.
    let mut file = std::fs::File::open(exe).map_err(io)?;
    let mut image = Vec::new();
    (&mut file).take(PE_HEAD_BYTES).read_to_end(&mut image).map_err(io)?;
    let coff = image.get(0x3C..0x40).map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]]) as u64);
    if coff.is_some_and(|at| at + 6 > PE_HEAD_BYTES) {
        file.read_to_end(&mut image).map_err(io)?;
    }
    // A .NET program's CLR header, which says whether it runs 64-bit, can sit past the head.
    if clr_flags_at(&image).is_some_and(|at| at + 4 > image.len()) {
        file.read_to_end(&mut image).map_err(io)?;
    }
    Ok(Probe { x86: pe_is_x86(&image).map_err(|e| Error::Invalid(format!("{}: {e}", exe.display())))?, ..files_of(exe) })
}

const PE_HEAD_BYTES: u64 = 64 * 1024;

/// The file offset of the Flags field of a PE32 image's CLR header, the header every .NET
/// program carries; `None` for a native image, or one whose headers `image` does not reach.
fn clr_flags_at(image: &[u8]) -> Option<usize> {
    let u16_at = |at: usize| image.get(at..at + 2).map(|b| u16::from_le_bytes([b[0], b[1]]) as usize);
    let u32_at = |at: usize| image.get(at..at + 4).map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]]) as usize);
    let pe = u32_at(0x3C)?;
    let optional = pe + 24;
    // PE32's optional header (magic 0x10B); its 15th data directory, at 208, is the CLR header's.
    if u16_at(optional)? != 0x10B || u32_at(optional + 92)? < 15 {
        return None;
    }
    let rva = u32_at(optional + 208)?;
    if rva == 0 {
        return None;
    }
    let sections = optional + u16_at(pe + 20)?;
    (0..u16_at(pe + 6)?).find_map(|i| {
        let s = sections + i * 40;
        let (virtual_size, address, raw_size, raw) = (u32_at(s + 8)?, u32_at(s + 12)?, u32_at(s + 16)?, u32_at(s + 20)?);
        // cb, the runtime version and the metadata directory come before the flags.
        (rva >= address && rva < address + virtual_size.max(raw_size)).then(|| raw + (rva - address) + 16)
    })
}

/// Whether a PE image runs as an x86 process, from the machine field of its COFF header. A .NET
/// program built for any CPU is an x86 image that a 64-bit Windows, and Wine, run as a 64-bit
/// process: IL only, with neither 32BITREQUIRED nor 32BITPREFERRED in its CLR header.
pub(super) fn pe_is_x86(image: &[u8]) -> Result<bool, String> {
    let u16_at = |at: usize| image.get(at..at + 2).map(|b| u16::from_le_bytes([b[0], b[1]]));
    if image.get(..2) != Some(b"MZ") {
        return Err("not a PE image (no MZ header)".into());
    }
    let pe = image.get(0x3C..0x40).map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]]) as usize).ok_or("cut short")?;
    if image.get(pe..pe + 4) != Some(b"PE\0\0") {
        return Err("not a PE image (no PE signature)".into());
    }
    match u16_at(pe + 4).ok_or("cut short")? {
        0x014C => {
            const IL_ONLY: u32 = 0x1;
            const REQUIRED_32: u32 = 0x2;
            const PREFERRED_32: u32 = 0x2_0000;
            let flags = clr_flags_at(image).and_then(|at| image.get(at..at + 4)).map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]]));
            Ok(!flags.is_some_and(|f| f & IL_ONLY != 0 && f & (REQUIRED_32 | PREFERRED_32) == 0))
        }
        0x8664 | 0xAA64 => Ok(false),
        m => Err(format!("built for machine {m:#06x}, which HeadStart does not load into")),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A PE32 x86 image whose one section, .text, holds a CLR header with these flags.
    fn dotnet(flags: u32) -> Vec<u8> {
        let mut image = vec![0u8; 0x400];
        let put32 = |image: &mut Vec<u8>, at: usize, v: u32| image[at..at + 4].copy_from_slice(&v.to_le_bytes());
        let put16 = |image: &mut Vec<u8>, at: usize, v: u16| image[at..at + 2].copy_from_slice(&v.to_le_bytes());
        image[..2].copy_from_slice(b"MZ");
        put32(&mut image, 0x3C, 0x80);
        image[0x80..0x84].copy_from_slice(b"PE\0\0");
        put16(&mut image, 0x84, 0x014C);
        put16(&mut image, 0x86, 1); // sections
        put16(&mut image, 0x94, 224); // optional header size
        let optional = 0x98;
        put16(&mut image, optional, 0x10B);
        put32(&mut image, optional + 92, 16); // data directories
        put32(&mut image, optional + 208, 0x2008); // the CLR header's RVA
        let section = optional + 224;
        put32(&mut image, section + 8, 0x100); // virtual size
        put32(&mut image, section + 12, 0x2000); // virtual address
        put32(&mut image, section + 16, 0x100); // raw size
        put32(&mut image, section + 20, 0x200); // raw offset
        put32(&mut image, 0x208 + 16, flags);
        image
    }

    #[test]
    fn a_dotnet_program_for_any_cpu_runs_64_bit() {
        assert_eq!(pe_is_x86(&dotnet(0x1)), Ok(false), "any CPU runs 64-bit");
        assert_eq!(pe_is_x86(&dotnet(0x1 | 0x2)), Ok(true), "32BITREQUIRED");
        assert_eq!(pe_is_x86(&dotnet(0x1 | 0x2 | 0x2_0000)), Ok(true), "prefers 32-bit");
        assert_eq!(pe_is_x86(&dotnet(0x0)), Ok(true), "mixed native and IL code is x86");
        let tmp = tempfile::tempdir().unwrap();
        let exe = tmp.path().join("AnyCpu.exe");
        std::fs::write(&exe, dotnet(0x1)).unwrap();
        assert!(!probe_file(&exe).unwrap().x86);
    }

    #[test]
    fn probe_file_reads_a_coff_header_that_sits_past_the_head_it_reads_first() {
        let tmp = tempfile::tempdir().unwrap();
        for at in [0x100u32, 0xFFFB, 0x20000] {
            let exe = tmp.path().join(format!("At{at:x}.exe"));
            let mut image = vec![0u8; at as usize + 0x100];
            image[..2].copy_from_slice(b"MZ");
            image[0x3C..0x40].copy_from_slice(&at.to_le_bytes());
            image[at as usize..at as usize + 6].copy_from_slice(b"PE\0\0\x4C\x01");
            std::fs::write(&exe, &image).unwrap();
            assert!(probe_file(&exe).unwrap().x86, "COFF header at {at:#x}");
        }
    }

    // The test process is a Linux program here, not one running under Wine.
    #[cfg(windows)]
    #[test]
    fn probes_this_test_process() {
        let p = probe(std::process::id()).unwrap();
        assert!(p.executable_name.to_ascii_lowercase().ends_with(".exe"));
        assert!(p.module_names.iter().any(|m| m.eq_ignore_ascii_case("kernel32.dll")));
        assert!(p.module_read_error.is_none());
        assert!(!p.x86, "the test process is 64-bit");
    }

    #[cfg(windows)]
    #[test]
    fn reads_each_version_string_of_a_file_under_its_own_name() {
        let dll = Path::new(&std::env::var_os("SystemRoot").unwrap()).join("System32").join("kernel32.dll");
        let [company, product, description] = version_strings(&dll);
        assert_eq!(company.as_deref(), Some("Microsoft Corporation"));
        assert!(product.as_deref().is_some_and(|p| p.contains("Windows")), "{product:?}");
        assert!(description.is_some() && description != product, "{description:?}");
        assert_eq!(version_strings(&dll), [company, product, description], "the kept answer is the one read");
        assert_eq!(version_strings(&dll.with_file_name("no-such-file.dll")), [None, None, None]);
    }

    #[cfg(windows)]
    #[test]
    fn reads_a_loaded_module_s_version_strings_from_its_image() {
        let dll = Path::new(&std::env::var_os("SystemRoot").unwrap()).join("System32").join("kernel32.dll");
        let from_image = module_version_strings(std::process::id(), "kernel32.dll").unwrap();
        // FileDescription can come from a localised MUI file on disk, which the image does not
        // carry, so only the company and product are compared.
        assert!(from_image[1].as_deref().is_some_and(|p| p.contains("Windows")), "{from_image:?}");
        assert_eq!(from_image[..2], version_strings(&dll)[..2]);
        let own = std::env::current_exe().unwrap();
        let own = own.file_name().unwrap().to_string_lossy();
        assert_eq!(module_version_strings(std::process::id(), &own).unwrap(), [None, None, None]);
        assert!(module_version_strings(std::process::id(), "no-such-module.dll").is_err());
    }

    /// A PE32+ image with the resource tree `RT_VERSION / 1 / language`, one entry a level,
    /// whose version resource is `resource`; `None` gives an image with no resources.
    fn image(language: u32, resource: Option<&[u8]>) -> Vec<u8> {
        let put = |b: &mut Vec<u8>, at: usize, v: u32| b[at..at + 4].copy_from_slice(&v.to_le_bytes());
        let mut b = vec![0u8; 0x400];
        b[..2].copy_from_slice(b"MZ");
        put(&mut b, 0x3C, 0x80);
        b[0x80..0x84].copy_from_slice(b"PE\0\0");
        b[0x98..0x9A].copy_from_slice(&0x20Bu16.to_le_bytes());
        let Some(resource) = resource else { return b };
        let (root, data) = (0x200, 0x300);
        put(&mut b, 0x80 + 24 + 112 + 16, root as u32);
        put(&mut b, 0x80 + 24 + 112 + 16 + 4, 0x100);
        for (dir, id, next) in [(0x00, 16, 0x8000_0018), (0x18, 1, 0x8000_0030), (0x30, language, 0x48)] {
            b[root + dir + 14] = 1;
            put(&mut b, root + dir + 16, id);
            put(&mut b, root + dir + 20, next);
        }
        put(&mut b, root + 0x48, data as u32);
        put(&mut b, root + 0x48 + 4, resource.len() as u32);
        b[data..data + resource.len()].copy_from_slice(resource);
        b
    }

    fn reader(image: &[u8]) -> impl Fn(usize, usize) -> Result<Vec<u8>, Error> + '_ {
        |at, len| image.get(at..at + len).map(<[u8]>::to_vec).ok_or_else(|| Error::Os {
            what: format!("read past the image at {at:#x}"),
            source: std::io::ErrorKind::UnexpectedEof.into(),
        })
    }

    #[test]
    fn walks_an_image_s_resources_to_its_version_resource() {
        for language in [0, 0x409, 0x407] {
            let image = image(language, Some(b"\x04\0VI"));
            assert_eq!(image_version_resource(0, &reader(&image)).unwrap().unwrap(), b"\x04\0VI\0\0\0\0", "language {language:#x}");
        }
        let none = image(0, None);
        assert!(image_version_resource(0, &reader(&none)).unwrap().is_none());
        let long = image(0, Some(b"\xFF\0VI"));
        let e = image_version_resource(0, &reader(&long)).unwrap_err();
        assert!(matches!(&e, Error::Invalid(w) if w.contains("says it is longer")), "{e}");
        let mut not_pe = image(0, None);
        not_pe[0] = b'X';
        let e = image_version_resource(0, &reader(&not_pe)).unwrap_err();
        assert!(matches!(&e, Error::Invalid(w) if w.contains("MZ")), "{e}");
        let mut pe32 = image(0, None);
        pe32[0x98..0x9A].copy_from_slice(&0x30Bu16.to_le_bytes());
        let e = image_version_resource(0, &reader(&pe32)).unwrap_err();
        assert!(matches!(&e, Error::Invalid(w) if w.contains("0x030b")), "{e}");
    }

    #[test]
    fn marks_a_dll_that_names_cameraunlock_and_rereads_one_that_changed() {
        let dir = tempfile::tempdir().unwrap();
        let utf16 = |s: &str| s.encode_utf16().flat_map(|c| c.to_le_bytes()).collect::<Vec<u8>>();
        std::fs::write(dir.path().join("tobii_gameintegration_x64.dll"), [b"MZ\0\0".as_slice(), &utf16("CameraUnlock.ini")].concat()).unwrap();
        std::fs::write(dir.path().join("bink2w64.dll"), b"MZ\0\0BinkOpenTrack").unwrap();
        std::fs::write(dir.path().join("mod.asi"), b"MZ\0\0Far Cry 6 - CameraUnlock").unwrap();
        std::fs::write(dir.path().join("CameraUnlock.ini"), b"[CameraUnlock]").unwrap();
        let names = entry_names(dir.path());
        let mut found = marked_mods(dir.path(), &names).unwrap();
        found.sort();
        assert_eq!(found, vec!["mod.asi".to_string(), "tobii_gameintegration_x64.dll".to_string()]);
        // The game's own DLL put back in its place is read again: its size differs.
        std::fs::write(dir.path().join("tobii_gameintegration_x64.dll"), b"MZ\0\0Tobii.GameIntegration.dll").unwrap();
        assert_eq!(marked_mods(dir.path(), &names).unwrap(), vec!["mod.asi".to_string()]);
    }

    // Reads the test executable as a game's, which is a PE image only on Windows.
    #[cfg(windows)]
    #[test]
    fn reads_a_game_from_its_files() {
        let p = probe_file(&std::env::current_exe().unwrap()).unwrap();
        assert!(!p.x86);
        assert!(p.module_names.is_empty());
        assert!(p.executable_name.to_ascii_lowercase().ends_with(".exe"));
        let mut image = vec![0u8; 0x100];
        image[..2].copy_from_slice(b"MZ");
        image[0x3C] = 0x80;
        image[0x80..0x84].copy_from_slice(b"PE\0\0");
        image[0x84..0x86].copy_from_slice(&0x014Cu16.to_le_bytes());
        assert_eq!(pe_is_x86(&image), Ok(true));
        assert!(pe_is_x86(b"not an image").unwrap_err().contains("no MZ header"));
    }

    #[test]
    fn a_missing_process_is_an_error() {
        assert!(probe(0xFFFF_FFF0).is_err());
    }

    /// An Unreal install inside a library folder: the executable in `Game\Binaries\Win64`,
    /// and `at_root` at the install root.
    fn unreal_install(at_root: &[&str]) -> (tempfile::TempDir, PathBuf) {
        let library = tempfile::tempdir().unwrap();
        let root = library.path().join("common").join("Install");
        let bin = root.join("Game").join("Binaries").join("Win64");
        std::fs::create_dir_all(&bin).unwrap();
        for name in at_root {
            std::fs::write(root.join(name), b"").unwrap();
        }
        let exe = bin.join("Game-Win64-Shipping.exe");
        std::fs::write(&exe, b"").unwrap();
        (library, exe)
    }

    #[test]
    fn an_anticheat_at_the_install_root_above_the_executable_is_found() {
        let (_library, exe) = unreal_install(&["Game.exe"]);
        let p = files_of(&exe);
        assert_eq!((p.anticheat_above.as_slice(), crate::engine::anticheat(&p)), (&[][..], None));
        for (name, ac) in [("start_protected_game.exe", "Easy Anti-Cheat"), ("Game_BE.exe", "BattlEye")] {
            let (_library, exe) = unreal_install(&["Game.exe", name]);
            let p = files_of(&exe);
            assert_eq!(p.anticheat_above, [name]);
            assert_eq!(crate::engine::anticheat(&p), Some(ac));
        }
        for (folder, ac) in [("EasyAntiCheat", "Easy Anti-Cheat"), ("BattlEye", "BattlEye")] {
            let (_library, exe) = unreal_install(&[]);
            std::fs::create_dir(exe.ancestors().nth(4).unwrap().join(folder)).unwrap();
            assert_eq!(crate::engine::anticheat(&files_of(&exe)), Some(ac), "{folder}");
        }
    }

    // Program Files is named by Windows' environment.
    #[cfg(windows)]
    #[test]
    fn a_program_files_folder_s_own_entries_are_not_a_game_s_anticheat() {
        let program_files = PathBuf::from(std::env::var_os("ProgramFiles(x86)").unwrap());
        assert!(is_program_files(&program_files));
        assert!(is_program_files(Path::new(&program_files.to_string_lossy().to_uppercase())));
        assert!(!is_program_files(&program_files.join("Steam")));
        let names = vec!["EasyAntiCheat_EOS".to_string(), "Steam".to_string()];
        let inside = Above { dir: program_files.join("Steam"), names: names.clone() };
        assert_eq!(anticheat_above(&[Above { dir: program_files, names }]), Vec::<String>::new());
        assert_eq!(anticheat_above(&[inside]), ["EasyAntiCheat_EOS"]);
    }

    #[cfg(windows)]
    #[test]
    fn a_folder_that_holds_many_games_and_those_above_it_are_not_a_game_s_anticheat() {
        let names = vec!["EasyAntiCheat".to_string()];
        let at = |dir: &str| Above { dir: PathBuf::from(dir), names: names.clone() };
        assert_eq!(anticheat_above(&[at(r"D:\Lib\steamapps\common\Game")]), ["EasyAntiCheat"]);
        assert_eq!(anticheat_above(&[at(r"D:\Lib\SteamApps\Common"), at(r"D:\Lib\steamapps"), at(r"D:\Lib")]), Vec::<String>::new());
        assert_eq!(anticheat_above(&[at(r"D:\Games"), at("D:\\")]), ["EasyAntiCheat"]);
        assert_eq!(anticheat_above(&[at("D:\\"), at(r"D:\Games")]), Vec::<String>::new());
    }

    fn install(tag: &str, dirs: &[&str]) -> std::path::PathBuf {
        let root = std::env::temp_dir().join(format!("headstart-root-{tag}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        for d in dirs {
            std::fs::create_dir_all(root.join(d)).unwrap();
        }
        root
    }

    #[test]
    fn the_root_is_two_levels_above_an_exe_in_binaries_platform() {
        let root = install("win32", &["Binaries/Win32", "Engine", "TdGame/CookedPC"]);
        let dirs = root_directories(&root.join("Binaries/Win32"));
        std::fs::remove_dir_all(&root).unwrap();
        assert!(dirs.contains(&"Engine".to_string()) && dirs.contains(&"TdGame/CookedPC".to_string()), "{dirs:?}");
    }

    #[test]
    fn the_root_is_one_level_above_an_exe_directly_in_binaries() {
        let root = install("binaries", &["Binaries", "Engine", "TdGame/CookedPC"]);
        let dirs = root_directories(&root.join("Binaries"));
        std::fs::remove_dir_all(&root).unwrap();
        assert!(dirs.contains(&"Engine".to_string()) && dirs.contains(&"TdGame/CookedPC".to_string()), "{dirs:?}");
    }
}
