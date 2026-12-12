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

use windows::Win32::Foundation::{ERROR_FILE_NOT_FOUND, HANDLE, HWND, TRUST_E_NOSIGNATURE, TRUST_E_SUBJECT_NOT_TRUSTED, WIN32_ERROR};
use windows::Win32::Security::Cryptography::{CertGetCertificateContextProperty, CERT_SHA256_HASH_PROP_ID};
use windows::Win32::Security::WinTrust::{
    WTHelperGetProvCertFromChain, WTHelperGetProvSignerFromChain, WTHelperProvDataFromStateData, WinVerifyTrust, WINTRUST_ACTION_GENERIC_VERIFY_V2, WINTRUST_DATA,
    WINTRUST_DATA_0, WINTRUST_FILE_INFO, WTD_CHOICE_FILE, WTD_REVOKE_NONE, WTD_STATEACTION_CLOSE, WTD_STATEACTION_VERIFY, WTD_UI_NONE,
};
use windows::Win32::Storage::FileSystem::{MoveFileExW, MOVEFILE_DELAY_UNTIL_REBOOT};
use windows::Win32::System::Com::CoTaskMemFree;
use windows::Win32::System::Registry::{
    RegCloseKey, RegCreateKeyExW, RegDeleteTreeW, RegGetValueW, RegSetValueExW, HKEY, HKEY_LOCAL_MACHINE, KEY_WRITE, REG_OPTION_NON_VOLATILE, REG_SZ, RRF_RT_REG_SZ,
};
use windows::Win32::UI::Shell::{FOLDERID_ProgramFiles, SHGetKnownFolderPath, KF_FLAG_DEFAULT};
use windows_core::{w, HSTRING, PCWSTR, PWSTR};

use super::SOURCE;
use crate::NAME;

/// Goes up when HeadStart needs a newer media source than the one set up, which asks the player
/// to set it up again. (A build of HeadStart alone does not.)
const VERSION: u32 = 1;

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

fn class_key() -> String {
    format!(r"SOFTWARE\Classes\CLSID\{{{SOURCE:?}}}")
}

fn registered() -> windows_core::Result<Option<PathBuf>> {
    let key = HSTRING::from(format!(r"{}\InprocServer32", class_key()));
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

/// The folder a DLL is in is named for its version and which copy of it this is: 1-2.
fn version_of(dll: &Path) -> Option<u32> {
    dll.parent()?.file_name()?.to_str()?.split_once('-')?.0.parse().ok()
}

fn wide(path: &Path) -> Vec<u16> {
    path.as_os_str().encode_wide().chain([0]).collect()
}

/// The certificate a file is signed with, as its hash, or None for a file with no signature. Err
/// for one whose signature is not good.
fn signer(path: &Path) -> Result<Option<Vec<u8>>, String> {
    let name = wide(path);
    let mut file = WINTRUST_FILE_INFO { cbStruct: size_of::<WINTRUST_FILE_INFO>() as u32, pcwszFilePath: PCWSTR(name.as_ptr()), ..Default::default() };
    let mut data = WINTRUST_DATA {
        cbStruct: size_of::<WINTRUST_DATA>() as u32,
        dwUIChoice: WTD_UI_NONE,
        fdwRevocationChecks: WTD_REVOKE_NONE,
        dwUnionChoice: WTD_CHOICE_FILE,
        Anonymous: WINTRUST_DATA_0 { pFile: &mut file },
        dwStateAction: WTD_STATEACTION_VERIFY,
        ..Default::default()
    };
    let mut action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    // SAFETY: the structs live through both calls, the second of which frees what the first made,
    // and every pointer read in between is checked.
    unsafe {
        let status = WinVerifyTrust(HWND::default(), &mut action, (&raw mut data).cast());
        let hash = if status == 0 { certificate_hash(data.hWVTStateData) } else { None };
        data.dwStateAction = WTD_STATEACTION_CLOSE;
        WinVerifyTrust(HWND::default(), &mut action, (&raw mut data).cast());
        match status {
            0 => hash.map(Some).ok_or_else(|| format!("{} is signed by no certificate that can be read", path.display())),
            s if s == TRUST_E_NOSIGNATURE.0 => Ok(None),
            s if s == TRUST_E_SUBJECT_NOT_TRUSTED.0 => Err(format!("{} is not trusted", path.display())),
            s => Err(format!("{}: {}", path.display(), windows_core::HRESULT(s).message())),
        }
    }
}

unsafe fn certificate_hash(state: HANDLE) -> Option<Vec<u8>> {
    unsafe {
        let provider = WTHelperProvDataFromStateData(state);
        if provider.is_null() {
            return None;
        }
        let signer = WTHelperGetProvSignerFromChain(provider, 0, false, 0);
        if signer.is_null() {
            return None;
        }
        let cert = WTHelperGetProvCertFromChain(signer, 0).as_ref()?.pCert;
        let mut hash = vec![0u8; 32];
        let mut len = hash.len() as u32;
        CertGetCertificateContextProperty(cert, CERT_SHA256_HASH_PROP_ID, Some(hash.as_mut_ptr().cast()), &mut len).ok()?;
        Some(hash)
    }
}

/// Whether `dll` was made by whoever made the program at `exe`. A development build signs neither.
fn same_maker(exe: &Path, dll: &Path) -> Result<(), String> {
    let Some(ours) = signer(exe)? else { return Ok(()) };
    if signer(dll)? == Some(ours) {
        Ok(())
    } else {
        Err(format!("{} is not signed as HeadStart is", dll.display()))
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

/// Puts the media source beside this program in place and registers it. Run as administrator.
pub fn install() -> Result<(), String> {
    let home = home().map_err(|e| format!("finding Program Files: {e}"))?;
    fs::create_dir_all(&home).map_err(|e| format!("making {}: {e}", home.display()))?;
    match fs::remove_file(home.join(FAILURE)) {
        Err(e) if e.kind() != io::ErrorKind::NotFound => return Err(format!("deleting {}: {e}", home.join(FAILURE).display())),
        _ => {}
    }
    place(&home).inspect_err(|why| {
        // (The failure itself is on this program's error output as well.)
        let _ = fs::write(home.join(FAILURE), why);
    })
}

fn place(home: &Path) -> Result<(), String> {
    let exe = std::env::current_exe().map_err(|e| format!("finding this program: {e}"))?;
    let from = exe.with_file_name(DLL);
    let to = (1..).map(|copy| home.join(format!("{VERSION}-{copy}"))).find(|dir| !dir.exists()).expect("there is always another number");
    fs::create_dir_all(&to).map_err(|e| format!("making {}: {e}", to.display()))?;
    let dll = to.join(DLL);
    // Checked where only an administrator can change it any more.
    let placed = fs::copy(&from, &dll).map_err(|e| format!("copying {} to {}: {e}", from.display(), dll.display())).and_then(|_| same_maker(&exe, &dll));
    if let Err(e) = placed.and_then(|()| register(&dll).map_err(|e| format!("registering {}: {e}", dll.display()))) {
        delete_folder(&to);
        return Err(e);
    }
    for old in folders(home).map_err(|e| format!("reading {}: {e}", home.display()))? {
        if old != to {
            delete_folder(&old);
        }
    }
    Ok(())
}

fn register(dll: &Path) -> windows_core::Result<()> {
    let class = class_key();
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
fn delete_folder(dir: &Path) -> bool {
    let dll = dir.join(DLL);
    let _ = fs::remove_file(&dll);
    if fs::remove_dir(dir).is_ok() {
        return true;
    }
    for path in [&dll, dir] {
        // SAFETY: the path lives through the call.
        let _ = unsafe { MoveFileExW(PCWSTR(wide(path).as_ptr()), PCWSTR::null(), MOVEFILE_DELAY_UNTIL_REBOOT) };
    }
    false
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Removed {
    Now,
    /// The camera service has the DLL loaded: Windows deletes it when the computer restarts.
    AtRestart,
}

/// Takes out all that [`install`] put in. Run as administrator.
pub fn remove() -> Result<Removed, String> {
    // SAFETY: the path lives through the call.
    let deleted: WIN32_ERROR = unsafe { RegDeleteTreeW(HKEY_LOCAL_MACHINE, &HSTRING::from(class_key())) };
    if deleted != ERROR_FILE_NOT_FOUND {
        deleted.ok().map_err(|e| format!("deleting the registration: {e}"))?;
    }
    let home = home().map_err(|e| format!("finding Program Files: {e}"))?;
    let folders = match folders(&home) {
        Ok(folders) => folders,
        Err(e) if e.kind() == io::ErrorKind::NotFound => return Ok(Removed::Now),
        Err(e) => return Err(format!("reading {}: {e}", home.display())),
    };
    let _ = fs::remove_file(home.join(FAILURE));
    let gone = folders.iter().filter(|f| !delete_folder(f)).count() == 0;
    if gone && fs::remove_dir(&home).is_ok() {
        return Ok(Removed::Now);
    }
    // SAFETY: as above.
    unsafe { MoveFileExW(PCWSTR(wide(&home).as_ptr()), PCWSTR::null(), MOVEFILE_DELAY_UNTIL_REBOOT) }.map_err(|e| format!("deleting {}: {e}", home.display()))?;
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
    fn a_dll_signed_by_another_is_not_put_where_the_camera_service_loads_it() {
        let system = PathBuf::from(std::env::var("SystemRoot").unwrap());
        let unsigned = std::env::current_exe().unwrap();
        // Signed in the file itself, as HeadStart's are; most of Windows is signed by catalog.
        let microsoft = system.join(r"explorer.exe");
        assert!(signer(&unsigned).unwrap().is_none());
        assert!(signer(&microsoft).unwrap().is_some());
        same_maker(&microsoft, &microsoft).unwrap();
        same_maker(&unsigned, &unsigned).unwrap();
        assert!(same_maker(&microsoft, &unsigned).is_err());
    }
}
