// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Putting the media source where Windows' camera service can load it, which takes an
//! administrator, once: under Program Files, where only administrators may write, and registered
//! for every user, as the service runs as another one.
//!
//! The service can hold the DLL loaded for as long as it likes, so a new version goes into a new
//! folder and the registration moves to it. The old folder is deleted then, or by Windows at the
//! next restart.

use std::fs;
use std::io;
use std::os::windows::ffi::OsStrExt;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

use windows::Win32::Foundation::{ERROR_FILE_NOT_FOUND, WIN32_ERROR};
use windows::Win32::Storage::FileSystem::{MoveFileExW, MOVEFILE_DELAY_UNTIL_REBOOT};
use windows::Win32::System::Com::CoTaskMemFree;
use windows::Win32::System::Registry::{
    RegCloseKey, RegCreateKeyExW, RegDeleteTreeW, RegGetValueW, RegSetValueExW, HKEY, HKEY_LOCAL_MACHINE, KEY_WRITE, REG_OPTION_NON_VOLATILE, REG_SZ, RRF_RT_REG_SZ,
};
use windows::Win32::UI::Shell::{FOLDERID_ProgramFiles, SHGetKnownFolderPath, KF_FLAG_DEFAULT};
use windows_core::{w, GUID, HSTRING, PCWSTR, PWSTR};

use super::{EARLIER_SOURCES, SOURCE};
use crate::image_digest::image_digest;
use crate::NAME;

/// Goes up when HeadStart needs a newer media source than the one set up, which asks the player
/// to set it up again. (A build of HeadStart alone does not.) `SOURCE` changes with it.
const VERSION: u32 = 2;

/// The media source, in the folder of HeadStart's own programs and where setup puts it.
pub const DLL: &str = "HeadstartCamera.dll";

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Setup {
    Ready,
    Needed,
    /// An earlier HeadStart's is there, which this one cannot use.
    Outdated,
}

fn program_files() -> windows_core::Result<PathBuf> {
    // SAFETY: the string is the system's to free, once copied.
    unsafe {
        let path: PWSTR = SHGetKnownFolderPath(&FOLDERID_ProgramFiles, KF_FLAG_DEFAULT, None)?;
        let text = path.to_hstring();
        CoTaskMemFree(Some(path.0 as _));
        Ok(PathBuf::from(text.to_os_string()))
    }
}

fn home() -> windows_core::Result<PathBuf> {
    Ok(program_files()?.join(NAME))
}

fn class_key(source: GUID) -> String {
    format!(r"SOFTWARE\Classes\CLSID\{{{source:?}}}")
}

fn unregister(source: GUID) -> windows_core::Result<()> {
    // SAFETY: the path lives through the call.
    let deleted: WIN32_ERROR = unsafe { RegDeleteTreeW(HKEY_LOCAL_MACHINE, &HSTRING::from(class_key(source))) };
    if deleted == ERROR_FILE_NOT_FOUND {
        return Ok(());
    }
    deleted.ok()
}

fn registered() -> windows_core::Result<Option<PathBuf>> {
    let key = HSTRING::from(format!(r"{}\InprocServer32", class_key(SOURCE)));
    let mut text = [0u16; 1024];
    let mut bytes = size_of_val(&text) as u32;
    // SAFETY: writes at most `bytes` into `text`.
    let read = unsafe { RegGetValueW(HKEY_LOCAL_MACHINE, &key, None, RRF_RT_REG_SZ, None, Some(text.as_mut_ptr().cast()), Some(&mut bytes)) };
    if read == ERROR_FILE_NOT_FOUND {
        return Ok(None);
    }
    read.ok()?;
    let len = text.iter().position(|c| *c == 0).unwrap_or(text.len());
    Ok(Some(PathBuf::from(String::from_utf16_lossy(&text[..len]))))
}

pub fn check() -> windows_core::Result<Setup> {
    let Some(dll) = registered()? else { return Ok(Setup::Needed) };
    if !dll.exists() {
        return Ok(Setup::Needed);
    }
    Ok(if version_of(&dll) == Some(VERSION) { Setup::Ready } else { Setup::Outdated })
}

/// The folder a DLL is in is named for its version and when it was put there: 1-1765559000123.
fn version_of(dll: &Path) -> Option<u32> {
    dll.parent()?.file_name()?.to_str()?.split_once('-')?.0.parse().ok()
}

fn wide(path: &Path) -> Vec<u16> {
    path.as_os_str().encode_wide().chain([0]).collect()
}

fn checked(dll: &Path, ours: &str) -> Result<Vec<u8>, String> {
    let file = fs::read(dll).map_err(|e| format!("reading {}: {e}", dll.display()))?;
    match image_digest(&file) {
        Some(digest) if digest.map(|b| format!("{b:02x}")).concat() == ours => Ok(file),
        _ => Err(format!("{DLL} is not the one this HeadStart came with. Install HeadStart again.")),
    }
}

struct Key(HKEY);

impl Key {
    fn create(path: &str) -> windows_core::Result<Key> {
        let mut key = HKEY::default();
        // SAFETY: the path lives through the call, which writes one handle.
        unsafe { RegCreateKeyExW(HKEY_LOCAL_MACHINE, &HSTRING::from(path), None, None, REG_OPTION_NON_VOLATILE, KEY_WRITE, None, &mut key, None) }.ok()?;
        Ok(Key(key))
    }

    fn set(&self, name: PCWSTR, value: &str) -> windows_core::Result<()> {
        let bytes: Vec<u8> = value.encode_utf16().chain([0]).flat_map(u16::to_le_bytes).collect();
        // SAFETY: both live through the call.
        unsafe { RegSetValueExW(self.0, name, None, REG_SZ, Some(&bytes)) }.ok()
    }
}

impl Drop for Key {
    fn drop(&mut self) {
        // SAFETY: this holds the key.
        let _ = unsafe { RegCloseKey(self.0) };
    }
}

/// Why the last [`install`] failed, left beside where the DLL goes: whoever asked for it runs as
/// another user, and sees only that it did.
const FAILURE: &str = "setup-error.txt";

pub fn last_failure() -> Option<String> {
    fs::read_to_string(home().ok()?.join(FAILURE)).ok()
}

/// Puts the media source beside this program in place and registers it, if it is the one with the
/// image digest `ours`, in hexadecimal. Run as administrator.
pub fn install(ours: &str) -> Result<(), String> {
    let home = home().map_err(|e| format!("finding Program Files: {e}"))?;
    fs::create_dir_all(&home).map_err(|e| format!("making {}: {e}", home.display()))?;
    match fs::remove_file(home.join(FAILURE)) {
        Err(e) if e.kind() != io::ErrorKind::NotFound => return Err(format!("deleting {}: {e}", home.join(FAILURE).display())),
        _ => {}
    }
    place(&home, ours).inspect_err(|why| {
        // (The failure itself is on this program's error output as well.)
        let _ = fs::write(home.join(FAILURE), why);
    })
}

fn place(home: &Path, ours: &str) -> Result<(), String> {
    let exe = std::env::current_exe().map_err(|e| format!("finding this program: {e}"))?;
    // What is checked is what is written, whatever becomes of the file it was read from.
    let file = checked(&exe.with_file_name(DLL), ours)?;
    // A name no folder had before: Windows may still have an older one to delete at the next restart.
    let now = SystemTime::now().duration_since(UNIX_EPOCH).map_err(|e| format!("reading the clock: {e}"))?;
    let to = home.join(format!("{VERSION}-{}", now.as_millis()));
    fs::create_dir(&to).map_err(|e| format!("making {}: {e}", to.display()))?;
    let dll = to.join(DLL);
    let placed = fs::write(&dll, &file).map_err(|e| format!("writing {}: {e}", dll.display()));
    if let Err(e) = placed.and_then(|()| register(&dll).map_err(|e| format!("registering {}: {e}", dll.display()))) {
        let _ = delete_folder(&to);
        return Err(e);
    }
    for earlier in EARLIER_SOURCES {
        unregister(earlier).map_err(|e| format!("deleting an earlier registration: {e}"))?;
    }
    for old in folders(home).map_err(|e| format!("reading {}: {e}", home.display()))? {
        if old != to {
            let _ = delete_folder(&old);
        }
    }
    Ok(())
}

fn register(dll: &Path) -> windows_core::Result<()> {
    let class = class_key(SOURCE);
    Key::create(&class)?.set(PCWSTR::null(), NAME)?;
    let server = Key::create(&format!(r"{class}\InprocServer32"))?;
    server.set(w!("ThreadingModel"), "Both")?;
    server.set(PCWSTR::null(), &dll.to_string_lossy())
}

fn folders(home: &Path) -> io::Result<Vec<PathBuf>> {
    Ok(fs::read_dir(home)?.collect::<io::Result<Vec<_>>>()?.into_iter().map(|e| e.path()).filter(|p| p.is_dir()).collect())
}

/// Deletes one of the media source's folders, or has Windows do it at the next restart where the
/// camera service still has the DLL. Returns whether it is gone.
fn delete_folder(dir: &Path) -> Result<bool, String> {
    let dll = dir.join(DLL);
    let _ = fs::remove_file(&dll);
    if fs::remove_dir(dir).is_ok() {
        return Ok(true);
    }
    for path in [&dll, dir].into_iter().filter(|p| p.exists()) {
        delete_at_restart(path)?;
    }
    Ok(false)
}

fn delete_at_restart(path: &Path) -> Result<(), String> {
    // SAFETY: the path lives through the call.
    unsafe { MoveFileExW(PCWSTR(wide(path).as_ptr()), PCWSTR::null(), MOVEFILE_DELAY_UNTIL_REBOOT) }.map_err(|e| format!("deleting {}: {e}", path.display()))
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Removed {
    Now,
    /// The camera service has the DLL loaded: Windows deletes it when the computer restarts.
    AtRestart,
}

/// Takes out all that [`install`] put in. Run as administrator. The registration goes last: the
/// uninstaller cannot see how this ended, and reads a registration still there as a failure.
pub fn remove() -> Result<Removed, String> {
    let removed = remove_files(&home().map_err(|e| format!("finding Program Files: {e}"))?)?;
    for source in EARLIER_SOURCES.into_iter().chain([SOURCE]) {
        unregister(source).map_err(|e| format!("deleting the registration: {e}"))?;
    }
    Ok(removed)
}

fn remove_files(home: &Path) -> Result<Removed, String> {
    let folders = match folders(home) {
        Ok(folders) => folders,
        Err(e) if e.kind() == io::ErrorKind::NotFound => return Ok(Removed::Now),
        Err(e) => return Err(format!("reading {}: {e}", home.display())),
    };
    let _ = fs::remove_file(home.join(FAILURE));
    // Every folder is tried before the first failure is reported.
    let tried: Vec<_> = folders.iter().map(|f| delete_folder(f)).collect();
    let gone = tried.into_iter().collect::<Result<Vec<_>, _>>()?.into_iter().all(|gone| gone);
    if gone && fs::remove_dir(home).is_ok() {
        return Ok(Removed::Now);
    }
    delete_at_restart(home)?;
    Ok(Removed::AtRestart)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_folder_says_which_version_is_in_it() {
        let dll = |dir: &str| PathBuf::from(r"C:\Program Files\HeadStart Camera").join(dir).join(DLL);
        assert_eq!(version_of(&dll("1-1")), Some(1));
        assert_eq!(version_of(&dll("12-3")), Some(12));
        assert_eq!(version_of(&dll("proof")), None);
    }

    #[test]
    fn removing_the_files_takes_every_folder_and_the_last_failure() {
        let home = std::env::temp_dir().join(format!("headstart-camera-remove-{}", std::process::id()));
        for dir in ["1-1", "1-2"] {
            fs::create_dir_all(home.join(dir)).unwrap();
            fs::write(home.join(dir).join(DLL), "dll").unwrap();
        }
        fs::write(home.join(FAILURE), "why").unwrap();
        assert_eq!(remove_files(&home), Ok(Removed::Now));
        assert!(!home.exists());
        assert_eq!(remove_files(&home), Ok(Removed::Now));
    }

    #[test]
    fn the_uninstaller_looks_for_the_registration_made_here() {
        let hooks = include_str!("../../../../src-tauri/installer-hooks.nsh");
        for source in EARLIER_SOURCES.into_iter().chain([SOURCE]) {
            assert!(hooks.contains(&format!("\"{}\"", class_key(source))), "{source:?}");
        }
    }

    #[test]
    fn only_the_dll_headstart_came_with_is_set_up() {
        let dir = std::env::temp_dir().join(format!("headstart-camera-{}", std::process::id()));
        fs::create_dir(&dir).unwrap();
        let dll = dir.join(DLL);
        // Any image does: this test's own.
        let image = fs::read(std::env::current_exe().unwrap()).unwrap();
        let ours = image_digest(&image).unwrap().map(|b| format!("{b:02x}")).concat();
        fs::write(&dll, &image).unwrap();
        assert_eq!(checked(&dll, &ours).unwrap(), image);
        let signed = signed(&image);
        fs::write(&dll, &signed).unwrap();
        assert_eq!(checked(&dll, &ours).unwrap(), signed);
        let mut other = signed.clone();
        other[0x1000] ^= 1;
        let mut longer = signed;
        longer.push(0);
        for bad in [other, longer, b"MZ".to_vec(), Vec::new()] {
            fs::write(&dll, bad).unwrap();
            assert!(checked(&dll, &ours).is_err());
        }
        fs::remove_file(&dll).unwrap();
        fs::remove_dir(&dir).unwrap();
    }

    /// `image` as signing leaves it: a checksum, a signature at its end and where that is.
    fn signed(image: &[u8]) -> Vec<u8> {
        let mut file = image.to_vec();
        let pe = u32::from_le_bytes(file[0x3c..0x40].try_into().unwrap()) as usize;
        let directory = pe + 24 + if file[pe + 25] == 2 { 112 } else { 96 } + 4 * 8;
        assert_eq!(file[directory..directory + 8], [0; 8], "the test's own image is not signed");
        let at = file.len() as u32;
        file[pe + 24 + 64] ^= 0x55;
        file[directory..directory + 4].copy_from_slice(&at.to_le_bytes());
        file[directory + 4..directory + 8].copy_from_slice(&16u32.to_le_bytes());
        file.extend([7; 16]);
        file
    }
}
