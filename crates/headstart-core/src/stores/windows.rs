// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Reading each store's install records from the registry and the disk, and handing a launch
//! to the shell.

use std::collections::{BTreeMap, BTreeSet};
use std::ffi::{c_char, c_int, c_void, CStr, CString};
use std::path::{Path, PathBuf};

use windows_sys::Win32::Foundation::{ERROR_FILE_NOT_FOUND, ERROR_MORE_DATA, ERROR_NO_MORE_ITEMS, ERROR_SUCCESS};
use windows_sys::Win32::System::Com::{CoInitializeEx, CoUninitialize, COINIT_APARTMENTTHREADED, COINIT_DISABLE_OLE1DDE};
use windows_sys::Win32::System::Registry::{
    RegCloseKey, RegEnumKeyExW, RegGetValueW, RegOpenKeyExW, HKEY, HKEY_CLASSES_ROOT, HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE, KEY_READ,
    RRF_RT_REG_DWORD, RRF_RT_REG_SZ,
};
use windows_sys::Win32::UI::Shell::{ShellExecuteExW, SEE_MASK_FLAG_NO_UI, SEE_MASK_NOASYNC, SHELLEXECUTEINFOW};
use windows_sys::Win32::UI::WindowsAndMessaging::SW_SHOWNORMAL;

use super::steam::{list, read, SteamApp};
use super::{epic_manifest, package_identity, Clients, EpicApp, Installs, Launch, MicrosoftPackage};
use crate::win::wide;
use crate::Error;

const GOG_GAMES: &str = r"SOFTWARE\WOW6432Node\GOG.com\Games";
const GOG_GALAXY: &str = r"SOFTWARE\WOW6432Node\GOG.com\GalaxyClient\paths";
const UBISOFT_LAUNCHER: &str = r"SOFTWARE\WOW6432Node\Ubisoft\Launcher";
const UBISOFT_INSTALLS: &str = r"SOFTWARE\WOW6432Node\Ubisoft\Launcher\Installs";
const APPX_PACKAGES: &str =
    r"Software\Classes\Local Settings\Software\Microsoft\Windows\CurrentVersion\AppModel\Repository\Packages";

fn os_error(what: String, code: u32) -> Error {
    Error::Os { what, source: std::io::Error::from_raw_os_error(code as i32) }
}

fn root_name(root: HKEY) -> &'static str {
    if root == HKEY_CURRENT_USER {
        "HKCU"
    } else if root == HKEY_CLASSES_ROOT {
        "HKCR"
    } else {
        "HKLM"
    }
}

/// A string value, or `None` when the key or the value does not exist.
fn reg_string(root: HKEY, key: &str, value: &str) -> Result<Option<String>, Error> {
    let (k, v) = (wide(key), wide(value));
    let mut len: u32 = 0;
    let what = || format!(r"reading {}\{key}\{value}", root_name(root));
    loop {
        let rc = unsafe { RegGetValueW(root, k.as_ptr(), v.as_ptr(), RRF_RT_REG_SZ, std::ptr::null_mut(), std::ptr::null_mut(), &mut len) };
        match rc {
            ERROR_SUCCESS => {}
            ERROR_FILE_NOT_FOUND => return Ok(None),
            rc => return Err(os_error(what(), rc)),
        }
        let mut buf = vec![0u16; (len as usize).div_ceil(2)];
        let rc = unsafe {
            RegGetValueW(root, k.as_ptr(), v.as_ptr(), RRF_RT_REG_SZ, std::ptr::null_mut(), buf.as_mut_ptr().cast(), &mut len)
        };
        match rc {
            ERROR_SUCCESS => {
                let end = buf.iter().position(|&c| c == 0).unwrap_or(buf.len());
                return Ok(Some(String::from_utf16_lossy(&buf[..end])));
            }
            ERROR_MORE_DATA => continue,
            rc => return Err(os_error(what(), rc)),
        }
    }
}

/// A key's subkey names, or `None` when the key does not exist.
fn reg_subkeys(root: HKEY, key: &str) -> Result<Option<Vec<String>>, Error> {
    let k = wide(key);
    let mut handle: HKEY = std::ptr::null_mut();
    match unsafe { RegOpenKeyExW(root, k.as_ptr(), 0, KEY_READ, &mut handle) } {
        ERROR_SUCCESS => {}
        ERROR_FILE_NOT_FOUND => return Ok(None),
        rc => return Err(os_error(format!(r"opening {}\{key}", root_name(root)), rc)),
    }
    let mut names = Vec::new();
    let result = loop {
        // Registry key names are at most 255 characters.
        let mut buf = [0u16; 256];
        let mut len = buf.len() as u32;
        let rc = unsafe {
            RegEnumKeyExW(
                handle,
                names.len() as u32,
                buf.as_mut_ptr(),
                &mut len,
                std::ptr::null(),
                std::ptr::null_mut(),
                std::ptr::null_mut(),
                std::ptr::null_mut(),
            )
        };
        match rc {
            ERROR_SUCCESS => names.push(String::from_utf16_lossy(&buf[..len as usize])),
            ERROR_NO_MORE_ITEMS => break Ok(Some(names)),
            rc => break Err(os_error(format!(r"listing {}\{key}", root_name(root)), rc)),
        }
    };
    unsafe { RegCloseKey(handle) };
    result
}


/// Where the Steam client is installed, from its own registry value. None without Steam.
pub fn steam_root() -> Result<Option<PathBuf>, String> {
    Ok(reg_string(HKEY_CURRENT_USER, r"Software\Valve\Steam", "SteamPath").map_err(|e| e.to_string())?.map(PathBuf::from))
}

/// The account that is logged in to the Steam client that runs now. The client may leave it behind
/// where it did not close by itself.
pub fn steam_user() -> Result<Option<u32>, String> {
    let (key, value) = (r"Software\Valve\Steam\ActiveProcess", "ActiveUser");
    let (k, v) = (wide(key), wide(value));
    let (mut user, mut len) = (0u32, 4u32);
    match unsafe { RegGetValueW(HKEY_CURRENT_USER, k.as_ptr(), v.as_ptr(), RRF_RT_REG_DWORD, std::ptr::null_mut(), (&raw mut user).cast(), &mut len) } {
        ERROR_SUCCESS => Ok((user != 0).then_some(user)),
        ERROR_FILE_NOT_FOUND => Ok(None),
        rc => Err(os_error(format!(r"reading HKCU\{key}\{value}"), rc).to_string()),
    }
}

/// Every game Steam has fully installed, in every library on an attached drive.
pub fn steam_apps() -> Result<Vec<SteamApp>, String> {
    super::steam::steam_apps_in(steam_root()?.as_deref())
}

fn steam() -> Result<BTreeMap<u32, Option<PathBuf>>, String> {
    super::steam::steam_installs_in(steam_root()?.as_deref())
}

fn epic() -> Result<BTreeMap<String, EpicApp>, String> {
    let data = std::env::var_os("ProgramData").ok_or("the ProgramData environment variable is not set")?;
    let dir = Path::new(&data).join(r"Epic\EpicGamesLauncher\Data\Manifests");
    if !dir.is_dir() {
        return Ok(BTreeMap::new());
    }
    let mut out = BTreeMap::new();
    for item in list(&dir, "item")? {
        if let Some((name, app)) = epic_manifest(&item.display().to_string(), &read(&item)?)? {
            out.insert(name, app);
        }
    }
    Ok(out)
}

fn gog() -> Result<(Option<PathBuf>, BTreeMap<u64, PathBuf>), String> {
    let mut games = BTreeMap::new();
    for id in reg_subkeys(HKEY_LOCAL_MACHINE, GOG_GAMES).map_err(|e| e.to_string())?.unwrap_or_default() {
        let key = format!(r"{GOG_GAMES}\{id}");
        let Ok(n) = id.parse::<u64>() else { continue };
        if let Some(path) = reg_string(HKEY_LOCAL_MACHINE, &key, "path").map_err(|e| e.to_string())? {
            games.insert(n, PathBuf::from(path));
        }
    }
    let galaxy = reg_string(HKEY_LOCAL_MACHINE, GOG_GALAXY, "client")
        .map_err(|e| e.to_string())?
        .map(|dir| Path::new(&dir).join("GalaxyClient.exe"))
        .filter(|exe| exe.is_file());
    Ok((galaxy, games))
}

fn microsoft() -> Result<BTreeMap<String, MicrosoftPackage>, String> {
    let mut out = BTreeMap::new();
    for full in reg_subkeys(HKEY_CURRENT_USER, APPX_PACKAGES).map_err(|e| e.to_string())?.unwrap_or_default() {
        let Some((name, family)) = package_identity(&full) else { continue };
        let key = format!(r"{APPX_PACKAGES}\{full}");
        let Some(root) = reg_string(HKEY_CURRENT_USER, &key, "PackageRootFolder").map_err(|e| e.to_string())? else {
            continue;
        };
        out.insert(name.to_ascii_lowercase(), MicrosoftPackage { family, root: PathBuf::from(root) });
    }
    Ok(out)
}

/// The package family name of every Microsoft Store package installed for this user, by
/// its identity name in lower case.
pub fn microsoft_families() -> Result<BTreeMap<String, String>, String> {
    Ok(microsoft()?.into_iter().map(|(name, p)| (name, p.family)).collect())
}

/// Ubisoft Connect's client, and every game id whose install record names a folder that
/// is there. Ubisoft Connect leaves an empty key behind for a game it uninstalled, and a
/// game on a drive that is not attached has its folder missing; neither counts.
fn ubisoft() -> Result<(Option<PathBuf>, BTreeMap<u32, PathBuf>), String> {
    let mut games = BTreeMap::new();
    for id in reg_subkeys(HKEY_LOCAL_MACHINE, UBISOFT_INSTALLS).map_err(|e| e.to_string())?.unwrap_or_default() {
        let Ok(n) = id.parse::<u32>() else { continue };
        let key = format!(r"{UBISOFT_INSTALLS}\{id}");
        let dir = reg_string(HKEY_LOCAL_MACHINE, &key, "InstallDir").map_err(|e| e.to_string())?;
        if let Some(d) = dir.filter(|d| !d.trim().is_empty() && Path::new(d).is_dir()) {
            games.insert(n, PathBuf::from(d));
        }
    }
    let client = reg_string(HKEY_LOCAL_MACHINE, UBISOFT_LAUNCHER, "InstallDir")
        .map_err(|e| e.to_string())?
        .map(|dir| Path::new(&dir).join("UbisoftConnect.exe"))
        .filter(|exe| exe.is_file());
    Ok((client, games))
}

/// Reads every store's install records. A store whose records cannot be read gives no
/// games and a line in `problems`; the others are read as usual.
pub fn scan() -> Installs {
    let mut out = Installs::default();
    match steam() {
        Ok(s) => out.steam = s,
        Err(e) => out.problems.push(format!("Steam: {e}")),
    }
    match epic() {
        Ok(e) => out.epic = e,
        Err(e) => out.problems.push(format!("Epic Games Launcher: {e}")),
    }
    match gog() {
        Ok((galaxy, games)) => {
            out.galaxy = galaxy;
            out.gog = games;
        }
        Err(e) => out.problems.push(format!("GOG: {e}")),
    }
    match microsoft() {
        Ok(m) => out.microsoft = m,
        Err(e) => out.problems.push(format!("Microsoft Store: {e}")),
    }
    match ubisoft() {
        Ok((client, games)) => {
            out.ubisoft_client = client;
            out.ubisoft = games;
        }
        Err(e) => out.problems.push(format!("Ubisoft Connect: {e}")),
    }
    out
}

/// Which stores' URI schemes have a handler on this PC.
pub fn clients() -> Result<Clients, String> {
    let registered = |scheme: &str| reg_string(HKEY_CLASSES_ROOT, scheme, "URL Protocol").map(|v| v.is_some()).map_err(|e| e.to_string());
    Ok(Clients {
        steam: registered("steam")?,
        epic: registered("com.epicgames.launcher")?,
        gog: registered("goggalaxy")?,
        microsoft: registered("ms-windows-store")?,
        ubisoft: registered("uplay")?,
    })
}

/// The release keys GOG Galaxy lists as owned by its signed-in user, for GOG and for every
/// store linked to Galaxy (`gog_<id>`, `steam_<app id>`, `epic_<AppName>`, `uplay_<id>`).
/// Empty without Galaxy's database.
pub fn galaxy_owned() -> Result<BTreeSet<String>, String> {
    let data = std::env::var_os("ProgramData").ok_or("the ProgramData environment variable is not set")?;
    let path = Path::new(&data).join(r"GOG.com\Galaxy\storage\galaxy-2.0.db");
    if !path.is_file() {
        return Ok(BTreeSet::new());
    }
    owned_in(&path)
}

fn owned_in(path: &Path) -> Result<BTreeSet<String>, String> {
    let db = Sqlite::open_read_only(path)?;
    db.strings("SELECT r.releaseKey FROM LibraryReleases r JOIN LicensedReleases l ON l.libraryId = r.id WHERE l.isOwned = 1")
        .map(|keys| keys.into_iter().collect())
        .map_err(|e| format!("reading {}: {e}", path.display()))
}

const GOG_API: &str = "api.gog.com";

/// The address of a GOG product's page, from GOG's public catalog.
pub fn gog_page(id: u64) -> Result<String, String> {
    let path = format!("/products/{id}");
    let url = format!("https://{GOG_API}{path}");
    let answer = crate::net::get(GOG_API, &path, 1 << 20)?;
    if answer.status != 200 {
        return Err(format!("{url} answered {}", answer.status));
    }
    product_page(&answer.body).map_err(|e| format!("{url}: {e}"))
}

/// The product's page from GOG's catalog answer, refused unless it is on www.gog.com.
fn product_page(body: &[u8]) -> Result<String, String> {
    #[derive(serde::Deserialize)]
    struct Product {
        links: Links,
    }
    #[derive(serde::Deserialize)]
    struct Links {
        product_card: String,
    }
    let page = serde_json::from_slice::<Product>(body).map_err(|e| e.to_string())?.links.product_card;
    if !page.starts_with("https://www.gog.com/") {
        return Err(format!("it gave {page:?} as the product's page, which is not on www.gog.com"));
    }
    Ok(page)
}

const SQLITE_OK: c_int = 0;
const SQLITE_ROW: c_int = 100;
const SQLITE_DONE: c_int = 101;
const SQLITE_OPEN_READONLY: c_int = 1;

// Windows' own SQLite (winsqlite3.dll, part of Windows 10 and later).
#[link(name = "winsqlite3")]
extern "system" {
    fn sqlite3_open_v2(filename: *const c_char, db: *mut *mut c_void, flags: c_int, vfs: *const c_char) -> c_int;
    fn sqlite3_close(db: *mut c_void) -> c_int;
    fn sqlite3_busy_timeout(db: *mut c_void, ms: c_int) -> c_int;
    fn sqlite3_errmsg(db: *mut c_void) -> *const c_char;
    fn sqlite3_prepare_v2(db: *mut c_void, sql: *const c_char, bytes: c_int, stmt: *mut *mut c_void, tail: *mut *const c_char) -> c_int;
    fn sqlite3_step(stmt: *mut c_void) -> c_int;
    fn sqlite3_column_text(stmt: *mut c_void, column: c_int) -> *const u8;
    fn sqlite3_column_bytes(stmt: *mut c_void, column: c_int) -> c_int;
    fn sqlite3_finalize(stmt: *mut c_void) -> c_int;
}

struct Sqlite(*mut c_void);

impl Sqlite {
    fn open_read_only(path: &Path) -> Result<Sqlite, String> {
        let name = CString::new(path.to_str().ok_or_else(|| format!("{} is not valid Unicode", path.display()))?)
            .map_err(|e| format!("{}: {e}", path.display()))?;
        let mut db = std::ptr::null_mut();
        // SAFETY: `name` is NUL-terminated and outlives the call; `db` is written by SQLite, and
        // even on failure holds a handle that must be closed.
        let rc = unsafe { sqlite3_open_v2(name.as_ptr(), &mut db, SQLITE_OPEN_READONLY, std::ptr::null()) };
        let db = Sqlite(db);
        if rc != SQLITE_OK {
            return Err(format!("opening {}: {}", path.display(), db.message(rc)));
        }
        // GOG Galaxy writes it as it runs; a read waits out a write rather than failing on it.
        // SAFETY: the handle is open.
        unsafe { sqlite3_busy_timeout(db.0, 2000) };
        Ok(db)
    }

    fn message(&self, rc: c_int) -> String {
        if self.0.is_null() {
            return format!("SQLite error {rc}");
        }
        // SAFETY: a live handle's message is a NUL-terminated string SQLite owns until the next call.
        let text = unsafe { CStr::from_ptr(sqlite3_errmsg(self.0)) };
        format!("{} (SQLite error {rc})", text.to_string_lossy())
    }

    /// The first column of every row `sql` gives, as text.
    fn strings(&self, sql: &str) -> Result<Vec<String>, String> {
        let sql = CString::new(sql).map_err(|e| e.to_string())?;
        let mut stmt = std::ptr::null_mut();
        // SAFETY: the handle is open and `sql` is NUL-terminated and outlives the call.
        let rc = unsafe { sqlite3_prepare_v2(self.0, sql.as_ptr(), -1, &mut stmt, std::ptr::null_mut()) };
        if rc != SQLITE_OK {
            return Err(self.message(rc));
        }
        let mut out = Vec::new();
        let result = loop {
            // SAFETY: `stmt` was prepared on this handle and is finalized below.
            match unsafe { sqlite3_step(stmt) } {
                SQLITE_ROW => {
                    // SAFETY: column 0 of the current row, read before the next step; text is
                    // valid for `bytes` bytes, or null for a NULL value.
                    let (text, bytes) = unsafe { (sqlite3_column_text(stmt, 0), sqlite3_column_bytes(stmt, 0)) };
                    if !text.is_null() {
                        out.push(String::from_utf8_lossy(unsafe { std::slice::from_raw_parts(text, bytes as usize) }).into_owned());
                    }
                }
                SQLITE_DONE => break Ok(out),
                rc => break Err(self.message(rc)),
            }
        };
        // SAFETY: `stmt` came from prepare and is not used again.
        unsafe { sqlite3_finalize(stmt) };
        result
    }
}

impl Drop for Sqlite {
    fn drop(&mut self) {
        // SAFETY: every statement on the handle has been finalized; closing null is a no-op.
        unsafe { sqlite3_close(self.0) };
    }
}

/// Hands the launch to the shell, the way a store's own shortcut does. Returns once the
/// shell has passed it on; the game itself starts after.
pub fn launch(l: &Launch) -> Result<(), Error> {
    let l = l.clone();
    // Some shell handlers are COM objects, so the call runs on a thread of its own
    // with an apartment set up for it, leaving the caller's thread as it was.
    std::thread::spawn(move || {
        let com = unsafe { CoInitializeEx(std::ptr::null(), (COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE) as u32) };
        let (verb, file) = (wide("open"), wide(&l.file));
        let args = l.args.as_deref().map(wide);
        let mut info: SHELLEXECUTEINFOW = unsafe { std::mem::zeroed() };
        info.cbSize = std::mem::size_of::<SHELLEXECUTEINFOW>() as u32;
        info.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
        info.lpVerb = verb.as_ptr();
        info.lpFile = file.as_ptr();
        info.lpParameters = args.as_ref().map_or(std::ptr::null(), |a| a.as_ptr());
        info.nShow = SW_SHOWNORMAL;
        let ok = unsafe { ShellExecuteExW(&mut info) } != 0;
        let err = std::io::Error::last_os_error();
        if com >= 0 {
            unsafe { CoUninitialize() };
        }
        if ok {
            Ok(())
        } else {
            let target = match &l.args {
                Some(a) => format!("{} {a}", l.file),
                None => l.file.clone(),
            };
            Err(Error::Os { what: format!("starting {target} through {}", l.store.label()), source: err })
        }
    })
    .join()
    .expect("the launch thread does not panic")
}

#[cfg(test)]
mod tests {
    use super::*;

    extern "system" {
        fn sqlite3_exec(db: *mut c_void, sql: *const c_char, callback: *const c_void, arg: *mut c_void, error: *mut *mut c_char) -> c_int;
    }

    #[test]
    fn reads_the_release_keys_galaxy_lists_as_owned() {
        let dir = tempfile::tempdir().unwrap();
        let folder = dir.path().join("游戏 игра ゲーム 게임 เกม ığİ");
        std::fs::create_dir(&folder).unwrap();
        let path = folder.join("galaxy-2.0.db");
        let name = CString::new(path.to_str().unwrap()).unwrap();
        let sql = CString::new(
            "CREATE TABLE LibraryReleases (id INTEGER PRIMARY KEY, userId INTEGER, releaseKey TEXT);
             CREATE TABLE LicensedReleases (libraryId INTEGER, isOwned INTEGER);
             INSERT INTO LibraryReleases VALUES (1, 7, 'gog_1207658924'), (2, 7, 'steam_220'), (3, 7, 'steam_400'), (4, 7, 'epic_Kestrel');
             INSERT INTO LicensedReleases VALUES (1, 1), (2, 1), (3, 0), (4, 1);",
        )
        .unwrap();
        let mut db = std::ptr::null_mut();
        // SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE
        unsafe {
            assert_eq!(sqlite3_open_v2(name.as_ptr(), &mut db, 2 | 4, std::ptr::null()), SQLITE_OK);
            assert_eq!(sqlite3_exec(db, sql.as_ptr(), std::ptr::null(), std::ptr::null_mut(), std::ptr::null_mut()), SQLITE_OK);
            sqlite3_close(db);
        }
        let owned = owned_in(&path).unwrap();
        assert_eq!(owned.into_iter().collect::<Vec<_>>(), ["epic_Kestrel", "gog_1207658924", "steam_220"]);
        let e = owned_in(&dir.path().join("none.db")).unwrap_err();
        assert!(e.starts_with("opening "), "{e}");
    }

    #[test]
    fn takes_the_product_page_from_gog_s_catalog_only_on_www_gog_com() {
        let body = |page: &str| format!(r#"{{"id":1207658924,"links":{{"product_card":"{page}","support":"x"}}}}"#);
        assert_eq!(product_page(body("https://www.gog.com/en/game/fallout_2").as_bytes()).unwrap(), "https://www.gog.com/en/game/fallout_2");
        assert!(product_page(body("https://evil.example/").as_bytes()).unwrap_err().contains("not on www.gog.com"));
        assert!(product_page(b"{}").is_err());
    }

    #[test]
    #[ignore = "reads this PC's GOG Galaxy database"]
    fn galaxy_owned_on_this_pc() {
        let owned = galaxy_owned().unwrap();
        println!("{} owned release keys", owned.len());
    }
}
