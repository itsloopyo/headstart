// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Where a game's settings file and log are, the rule native/common's paths.cpp follows too:
//! a `UniversalHeadTracking.data-dir` file beside the backend DLL names the folder both go
//! in, under the names a rig builds beside its copy. Without one, settings go in
//! `%APPDATA%\com.cameraunlock.desktop\games\<exe stem>.ini` and logs in
//! `%LOCALAPPDATA%\com.cameraunlock.desktop\logs\<exe stem>.log`. The fixture in
//! tests/fixtures/game-paths holds both languages to the same reading.

use std::path::{Path, PathBuf};

use crate::Error;

/// Headstart's bundle id, src-tauri/tauri.conf.json's `identifier`, and its app data folders' name.
pub const BUNDLE_ID: &str = "com.cameraunlock.desktop";

/// The file beside a backend DLL that names the folder its games' files go in.
pub const DATA_DIR_FILE: &str = "UniversalHeadTracking.data-dir";

/// The two known folders the central files go under.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Known {
    /// %APPDATA%.
    pub roaming: PathBuf,
    /// %LOCALAPPDATA%.
    pub local: PathBuf,
}

impl Known {
    /// The folders Windows gives this user (SHGetKnownFolderPath).
    pub fn from_os() -> Result<Known, Error> {
        let roaming = dirs::config_dir().ok_or_else(|| Error::Invalid("Windows gave no roaming app data folder".into()))?;
        let local = dirs::data_local_dir().ok_or_else(|| Error::Invalid("Windows gave no local app data folder".into()))?;
        Ok(Known { roaming, local })
    }

    /// The folders of the game in `pid`: a Flatpak app's games log, and find their orders, in
    /// the app's own data folder.
    pub fn for_game(pid: u32) -> Result<Known, Error> {
        #[cfg(target_os = "linux")]
        if let Some(local) = crate::sandbox::flatpak_data(pid)? {
            return Ok(Known { local, ..Known::from_os()? });
        }
        let _ = pid;
        Known::from_os()
    }

    /// Where Headstart keeps every game's settings file.
    pub fn games(&self) -> PathBuf {
        self.roaming.join(BUNDLE_ID).join("games")
    }

    /// Where Headstart keeps every game's log.
    pub fn logs(&self) -> PathBuf {
        self.local.join(BUNDLE_ID).join("logs")
    }

    /// Where Headstart leaves a backend its order before injecting it.
    fn orders(&self) -> PathBuf {
        self.local.join(BUNDLE_ID).join("orders")
    }

    /// Where Headstart keeps the packages it has downloaded (docs/packages.md).
    pub fn packages(&self) -> PathBuf {
        self.local.join(BUNDLE_ID).join("packages")
    }

    /// Where Headstart keeps the last catalog it took.
    pub fn catalog(&self) -> PathBuf {
        self.local.join(BUNDLE_ID).join("catalog")
    }

    /// Where Headstart keeps the profiles, engines and webcam tracker it has downloaded.
    pub fn content(&self) -> PathBuf {
        self.local.join(BUNDLE_ID).join("content")
    }

    /// Where Headstart keeps the installer of its own next version.
    pub fn update(&self) -> PathBuf {
        self.local.join(BUNDLE_ID).join("update")
    }
}

/// Why a data-dir file is refused.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Refused {
    Relative,
    Empty,
    Lines,
    Bom,
    NotUtf8,
    Control,
}

impl Refused {
    /// The word the fixture names it by.
    pub fn word(self) -> &'static str {
        match self {
            Refused::Relative => "relative",
            Refused::Empty => "empty",
            Refused::Lines => "lines",
            Refused::Bom => "bom",
            Refused::NotUtf8 => "utf8",
            Refused::Control => "control",
        }
    }

    fn why(self) -> &'static str {
        match self {
            Refused::Relative => "it names a relative path; it must name an absolute folder",
            Refused::Empty => "it is empty; it must hold one line naming an absolute folder",
            Refused::Lines => "it has more than one line; it must hold one line naming an absolute folder",
            Refused::Bom => "it starts with a byte order mark; it must be UTF-8 without one",
            Refused::NotUtf8 => "it is not UTF-8 text",
            Refused::Control => "its folder holds a control character (a NUL, a tab or the like)",
        }
    }
}

/// Reads a data-dir file's bytes: UTF-8 with no byte order mark, one line holding an absolute
/// folder path with no control character (Unicode Cc: U+0000-U+001F, U+007F-U+009F), and at
/// most one line break after it. Trailing `\` or `/` are dropped unless the folder is a drive
/// root (`C:\`).
pub fn read_data_dir(bytes: &[u8]) -> Result<PathBuf, Refused> {
    if bytes.starts_with(&[0xEF, 0xBB, 0xBF]) {
        return Err(Refused::Bom);
    }
    let text = std::str::from_utf8(bytes).map_err(|_| Refused::NotUtf8)?;
    let line = text.strip_suffix("\r\n").or_else(|| text.strip_suffix('\n')).unwrap_or(text);
    if line.contains(['\r', '\n']) {
        return Err(Refused::Lines);
    }
    if line.is_empty() {
        return Err(Refused::Empty);
    }
    if line.chars().any(char::is_control) {
        return Err(Refused::Control);
    }
    if !is_absolute(line) {
        return Err(Refused::Relative);
    }
    let mut folder = line;
    while folder.len() > 3 && folder.ends_with(['\\', '/']) {
        folder = &folder[..folder.len() - 1];
    }
    Ok(PathBuf::from(folder))
}

/// A drive path (`C:\x`) or a UNC path (`\\server\share`), on every platform the tests run on;
/// on Linux a Unix one too (`/x`), which the backend under Wine reads through Wine's drives
/// (native/common/src/paths.cpp).
fn is_absolute(line: &str) -> bool {
    let b = line.as_bytes();
    let drive = b.len() >= 3 && b[0].is_ascii_alphabetic() && b[1] == b':' && matches!(b[2], b'\\' | b'/');
    drive || line.starts_with(r"\\") || (cfg!(unix) && line.starts_with('/'))
}

/// Where a game's files are and why.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Place {
    /// The folder a data-dir file beside the DLL names.
    DataDir { file: PathBuf, folder: PathBuf },
    Central(Known),
}

impl Place {
    /// For the backend DLL at `dll`: the folder its data-dir file names, or `known`.
    pub fn for_dll(dll: &Path, known: Known) -> Result<Place, Error> {
        let dir = dll.parent().ok_or_else(|| Error::Invalid(format!("{} has no folder", dll.display())))?;
        let file = dir.join(DATA_DIR_FILE);
        match std::fs::read(&file) {
            Ok(bytes) => {
                let folder = read_data_dir(&bytes)
                    .map_err(|why| Error::Invalid(format!("{} is refused: {}", file.display(), why.why())))?;
                Ok(Place::DataDir { file, folder })
            }
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(Place::Central(known)),
            Err(e) => Err(Error::Io { what: format!("reading {}", file.display()), source: e }),
        }
    }

    /// The settings file of the game whose exe is `exe`.
    pub fn settings(&self, exe: &Path) -> Result<PathBuf, Error> {
        let stem = stem(exe)?;
        Ok(match self {
            Place::DataDir { folder, .. } => folder.join(format!("UniversalHeadTracking.{stem}.ini")),
            Place::Central(known) => known.games().join(format!("{stem}.ini")),
        })
    }

    /// The log of the game whose exe is `exe`; with `pid`, the one a backend that found
    /// another copy of the game logging keeps for that process.
    pub fn log(&self, exe: &Path, pid: Option<u32>) -> Result<PathBuf, Error> {
        let stem = stem(exe)?;
        let pid = pid.map(|p| format!(".{p}")).unwrap_or_default();
        Ok(match self {
            Place::DataDir { folder, .. } => folder.join(format!("UniversalHeadTracking.{stem}{pid}.log")),
            Place::Central(known) => known.logs().join(format!("{stem}{pid}.log")),
        })
    }

    /// The order Headstart leaves for the backend it injects into process `pid`.
    pub fn order(&self, pid: u32) -> PathBuf {
        match self {
            Place::DataDir { folder, .. } => folder.join(format!("UniversalHeadTracking.{pid}.order.toml")),
            Place::Central(known) => known.orders().join(format!("{pid}.toml")),
        }
    }

    /// The folder a package loaded into the game whose exe is `exe` keeps its own settings
    /// and log in: a package's `{data}`. On Linux it is not in the games' settings folder, which a
    /// Flatpak app may write (`sandbox`): a link left there would have a game that runs outside
    /// the sandbox write its log over a file of the player's. One from a build that kept it there
    /// is copied here first.
    pub fn package_data(&self, exe: &Path) -> Result<PathBuf, Error> {
        let stem = stem(exe)?;
        Ok(match self {
            Place::DataDir { folder, .. } => folder.join(format!("UniversalHeadTracking.{stem}")),
            #[cfg(not(target_os = "linux"))]
            Place::Central(known) => known.games().join(stem),
            #[cfg(target_os = "linux")]
            Place::Central(known) => {
                let data = known.local.join(BUNDLE_ID).join("package-data").join(&stem);
                take_package_data(&known.games().join(&stem), &data)?;
                data
            }
        })
    }

    /// The folders the files go in, which Headstart makes before it injects.
    pub fn folders(&self) -> Vec<PathBuf> {
        match self {
            Place::DataDir { folder, .. } => vec![folder.clone()],
            Place::Central(known) => vec![known.games(), known.logs()],
        }
    }
}

fn stem(exe: &Path) -> Result<String, Error> {
    let stem = exe.file_stem().ok_or_else(|| Error::Invalid(format!("{} names no file", exe.display())))?.to_string_lossy();
    // "...exe" has the stem "..", which joined onto the games folder names its parent.
    if stem.chars().all(|c| c == '.') {
        return Err(Error::Invalid(format!("{} has no name before its extension to make a folder of", exe.display())));
    }
    Ok(stem.into_owned())
}

/// Copies the files of `old` to `new`, where there is an old folder and no new one. A link in
/// the old one is passed over.
#[cfg(target_os = "linux")]
fn take_package_data(old: &Path, new: &Path) -> Result<(), Error> {
    let there = |p: &Path| std::fs::symlink_metadata(p).is_ok_and(|m| m.is_dir());
    if new.exists() || !there(old) {
        return Ok(());
    }
    let taking = new.with_extension("taking");
    if there(&taking) {
        std::fs::remove_dir_all(&taking).map_err(|e| Error::Io { what: format!("deleting {}", taking.display()), source: e })?;
    }
    copy_files(old, &taking)
        .and_then(|()| std::fs::rename(&taking, new))
        .map_err(|e| Error::Io { what: format!("copying {} to {}", old.display(), new.display()), source: e })
}

#[cfg(target_os = "linux")]
fn copy_files(from: &Path, to: &Path) -> std::io::Result<()> {
    use std::os::unix::fs::OpenOptionsExt;
    std::fs::create_dir_all(to)?;
    for entry in std::fs::read_dir(from)? {
        let entry = entry?;
        let (kind, to) = (entry.file_type()?, to.join(entry.file_name()));
        if kind.is_dir() {
            copy_files(&entry.path(), &to)?;
        } else if kind.is_file() {
            let mut file = std::fs::OpenOptions::new().read(true).custom_flags(libc::O_NOFOLLOW).open(entry.path())?;
            std::io::copy(&mut file, &mut std::fs::File::create(&to)?)?;
        }
    }
    Ok(())
}

/// The game's settings file, after moving one from where builds before the central folders
/// kept it: beside the backend DLL, `UniversalHeadTracking.<exe stem>.ini`. Only for a DLL
/// Headstart bundles; a data-dir place keeps its files where they are.
///
/// The old file is copied to `<stem>.ini.taking` beside the central file, renamed
/// `.ini.moved` (which the installer's carry of `UniversalHeadTracking.*.ini` across upgrades
/// leaves behind), and the copy renamed into place. A step that fails undoes the ones before
/// it, so the old file is where it was and the next call tries again. A central file that
/// already exists is kept, and the old file is still renamed `.ini.moved` so it is not read
/// as current; its content stays there.
pub fn take_old_settings(place: &Place, dll: &Path, exe: &Path) -> Result<PathBuf, Error> {
    let new = place.settings(exe)?;
    if let Place::DataDir { .. } = place {
        return Ok(new);
    }
    let dir = dll.parent().ok_or_else(|| Error::Invalid(format!("{} has no folder", dll.display())))?;
    let old = dir.join(format!("UniversalHeadTracking.{}.ini", stem(exe)?));
    if !old.is_file() {
        return Ok(new);
    }
    let moved = old.with_extension("ini.moved");
    if moved.exists() {
        return Err(Error::Invalid(format!(
            "{} and {} both exist: the settings were moved to {} once already; delete or rename one of the two",
            old.display(),
            moved.display(),
            new.display()
        )));
    }
    let set_aside = |why: &str| format!("renaming {} to {} {why}", old.display(), moved.display());
    if new.exists() {
        std::fs::rename(&old, &moved).map_err(|e| Error::Io {
            what: set_aside(&format!("(the central {} already exists and is kept)", new.display())),
            source: e,
        })?;
        return Ok(new);
    }
    let folder = new.parent().ok_or_else(|| Error::Invalid(format!("{} has no folder", new.display())))?;
    std::fs::create_dir_all(folder)
        .map_err(|e| Error::Io { what: format!("making the folder {}", folder.display()), source: e })?;
    let taking = new.with_extension("ini.taking");
    let drop_taking = |step: String| -> String {
        match std::fs::remove_file(&taking) {
            Ok(()) => step,
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => step,
            Err(e) => format!("{step}; and the partial copy {} could not be deleted ({e})", taking.display()),
        }
    };
    // Copying would follow one to the file it leads to.
    if std::fs::symlink_metadata(&taking).is_ok_and(|m| m.is_symlink()) {
        std::fs::remove_file(&taking).map_err(|e| Error::Io { what: format!("deleting the link {}", taking.display()), source: e })?;
    }
    if let Err(e) = std::fs::copy(&old, &taking) {
        return Err(Error::Io { what: drop_taking(format!("copying {} to {}", old.display(), taking.display())), source: e });
    }
    if let Err(e) = std::fs::rename(&old, &moved) {
        return Err(Error::Io { what: drop_taking(set_aside(&format!("after copying it to {}", taking.display()))), source: e });
    }
    if let Err(e) = std::fs::rename(&taking, &new) {
        let undo = match std::fs::rename(&moved, &old) {
            Ok(()) => format!("{} was renamed back, so the next load moves it again", old.display()),
            Err(u) => format!(
                "and renaming {} back to {} failed too ({u}): the settings are in {}; rename it back to {} by hand",
                moved.display(),
                old.display(),
                moved.display(),
                old.display()
            ),
        };
        return Err(Error::Io {
            what: drop_taking(format!("renaming {} to {}; {undo}", taking.display(), new.display())),
            source: e,
        });
    }
    Ok(new)
}

/// Makes the folders a game's files go in, naming the folder and the OS error when one can't
/// be made.
pub fn make_folders(place: &Place) -> Result<(), Error> {
    for folder in place.folders() {
        std::fs::create_dir_all(&folder)
            .map_err(|e| Error::Io { what: format!("making the folder {}", folder.display()), source: e })?;
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[cfg(windows)]
    #[test]
    fn a_settings_file_beside_the_dll_moves_once_to_a_central_folder_that_has_none() {
        let tmp = tempfile::tempdir().unwrap();
        let known = Known { roaming: tmp.path().join("Roaming"), local: tmp.path().join("Local") };
        let backend = tmp.path().join("backend").join("rage");
        std::fs::create_dir_all(&backend).unwrap();
        let dll = backend.join("UniversalHeadTracking.Rage.dll");
        let exe = Path::new(r"C:\Games\RDR2\RDR2.exe");
        let old = backend.join("UniversalHeadTracking.RDR2.ini");
        std::fs::write(&old, "[General]\r\nUdpPort=5000\r\n").unwrap();
        let place = Place::Central(known.clone());

        let new = take_old_settings(&place, &dll, exe).unwrap();
        assert_eq!(new, known.games().join("RDR2.ini"));
        assert_eq!(std::fs::read_to_string(&new).unwrap(), "[General]\r\nUdpPort=5000\r\n");
        assert!(!old.exists());
        let moved = backend.join("UniversalHeadTracking.RDR2.ini.moved");
        assert_eq!(std::fs::read_to_string(&moved).unwrap(), "[General]\r\nUdpPort=5000\r\n");
        assert!(!known.games().join("RDR2.ini.taking").exists());

        // An old file next to a .moved one is refused by both names, and nothing changes.
        std::fs::write(&old, "again").unwrap();
        let e = take_old_settings(&place, &dll, exe).unwrap_err().to_string();
        assert!(e.contains(&old.display().to_string()) && e.contains(&moved.display().to_string()), "{e}");
        assert_eq!(std::fs::read_to_string(&old).unwrap(), "again");
        std::fs::remove_file(&moved).unwrap();

        // A central file already there is kept, and the old one is still set aside.
        std::fs::write(&old, "older").unwrap();
        std::fs::write(&new, "kept").unwrap();
        take_old_settings(&place, &dll, exe).unwrap();
        assert_eq!(std::fs::read_to_string(&new).unwrap(), "kept");
        assert!(!old.exists());
        assert_eq!(std::fs::read_to_string(&moved).unwrap(), "older");

        // A data-dir place is the file's own place.
        std::fs::rename(&moved, &old).unwrap();
        let dir = Place::DataDir { file: backend.join(DATA_DIR_FILE), folder: backend.clone() };
        assert_eq!(take_old_settings(&dir, &dll, exe).unwrap(), old);
        assert_eq!(std::fs::read_to_string(&old).unwrap(), "older");
        assert!(!moved.exists());
    }

    #[cfg(windows)]
    #[test]
    fn a_failed_move_leaves_the_old_settings_in_place_and_names_the_files() {
        let tmp = tempfile::tempdir().unwrap();
        let known = Known { roaming: tmp.path().join("Roaming"), local: tmp.path().join("Local") };
        let backend = tmp.path().join("backend").join("rage");
        std::fs::create_dir_all(&backend).unwrap();
        let dll = backend.join("UniversalHeadTracking.Rage.dll");
        let exe = Path::new(r"C:\Games\RDR2\RDR2.exe");
        let old = backend.join("UniversalHeadTracking.RDR2.ini");
        std::fs::write(&old, "mine").unwrap();
        let place = Place::Central(known.clone());

        // A folder where the copy goes makes the copy fail.
        let taking = known.games().join("RDR2.ini.taking");
        std::fs::create_dir_all(&taking).unwrap();
        let e = take_old_settings(&place, &dll, exe).unwrap_err().to_string();
        assert!(e.contains(&old.display().to_string()) && e.contains(&taking.display().to_string()), "{e}");
        assert_eq!(std::fs::read_to_string(&old).unwrap(), "mine");
        assert!(!known.games().join("RDR2.ini").exists());
        assert!(!backend.join("UniversalHeadTracking.RDR2.ini.moved").exists());

        // Cleared, the next call moves it.
        std::fs::remove_dir(&taking).unwrap();
        let new = take_old_settings(&place, &dll, exe).unwrap();
        assert_eq!(std::fs::read_to_string(&new).unwrap(), "mine");
        assert!(!old.exists() && !taking.exists());
    }

    fn fixtures() -> PathBuf {
        Path::new(env!("CARGO_MANIFEST_DIR")).join("tests/fixtures/game-paths")
    }

    fn rows(path: &Path) -> Vec<Vec<String>> {
        let text = std::fs::read_to_string(path).unwrap();
        text.lines()
            .filter(|l| !l.starts_with('#') && !l.is_empty())
            .skip(1)
            .map(|l| l.split('\t').map(str::to_string).collect())
            .collect()
    }

    fn known(root: &Path) -> Known {
        Known { roaming: root.join("Roaming"), local: root.join("Local") }
    }

    #[cfg(windows)]
    #[test]
    fn each_exe_in_the_fixture_gives_its_paths_in_both_places() {
        let root = Path::new(r"C:\Users\p\AppData");
        let central = Place::Central(known(root));
        let folder = PathBuf::from(r"C:\Rigs\ob");
        let dir = Place::DataDir { file: folder.join(DATA_DIR_FILE), folder: folder.clone() };
        let table = rows(&fixtures().join("paths.tsv"));
        assert!(table.len() >= 4);
        for row in table {
            let exe = Path::new(&row[0]);
            assert_eq!(central.settings(exe).unwrap(), root.join("Roaming").join(&row[1]), "{}", row[0]);
            assert_eq!(central.log(exe, None).unwrap(), root.join("Local").join(&row[2]), "{}", row[0]);
            assert_eq!(dir.settings(exe).unwrap(), folder.join(&row[3]), "{}", row[0]);
            assert_eq!(dir.log(exe, None).unwrap(), folder.join(&row[4]), "{}", row[0]);
        }
    }

    #[cfg(windows)]
    #[test]
    fn each_order_in_the_fixture_is_where_both_places_say() {
        let root = Path::new(r"C:\Users\p\AppData");
        let central = Place::Central(known(root));
        let folder = PathBuf::from(r"C:\Rigs\ob");
        let dir = Place::DataDir { file: folder.join(DATA_DIR_FILE), folder: folder.clone() };
        let table = rows(&fixtures().join("orders.tsv"));
        assert!(table.len() >= 2);
        for row in table {
            let pid: u32 = row[0].parse().unwrap();
            assert_eq!(central.order(pid), root.join("Local").join(&row[1]), "{}", row[0]);
            assert_eq!(dir.order(pid), folder.join(&row[2]), "{}", row[0]);
        }
    }

    #[test]
    fn an_exe_whose_stem_is_dots_gives_no_folder_outside_the_games_folder() {
        let central = Place::Central(known(Path::new(r"C:\Users\p\AppData")));
        for exe in ["...exe", "..exe"] {
            assert!(matches!(central.package_data(Path::new(exe)), Err(Error::Invalid(_))), "{exe}");
            assert!(matches!(central.settings(Path::new(exe)), Err(Error::Invalid(_))), "{exe}");
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn a_package_s_data_is_copied_once_out_of_the_games_folder_and_no_link_is_followed() {
        let tmp = tempfile::tempdir().unwrap();
        let known = Known { roaming: tmp.path().join("config"), local: tmp.path().join("share") };
        let old = known.games().join("PZ");
        std::fs::create_dir_all(&old).unwrap();
        std::fs::write(old.join("CameraUnlock.ini"), "mine").unwrap();
        std::os::unix::fs::symlink("/etc/passwd", old.join("PZ.log")).unwrap();
        let place = Place::Central(known.clone());
        let data = place.package_data(Path::new("PZ.exe")).unwrap();
        assert!(data.starts_with(&known.local));
        assert_eq!(std::fs::read_to_string(data.join("CameraUnlock.ini")).unwrap(), "mine");
        assert!(std::fs::symlink_metadata(data.join("PZ.log")).is_err());
        std::fs::write(old.join("CameraUnlock.ini"), "changed").unwrap();
        place.package_data(Path::new("PZ.exe")).unwrap();
        assert_eq!(std::fs::read_to_string(data.join("CameraUnlock.ini")).unwrap(), "mine");
    }

    #[cfg(windows)]
    #[test]
    fn a_package_s_data_folder_is_beside_the_game_s_settings() {
        let root = Path::new(r"C:\Users\p\AppData");
        let exe = Path::new("ProjectZomboid64.exe");
        assert_eq!(
            Place::Central(known(root)).package_data(exe).unwrap(),
            root.join("Roaming").join(r"com.cameraunlock.desktop\games\ProjectZomboid64")
        );
        let folder = PathBuf::from(r"C:\Rigs\pz");
        let dir = Place::DataDir { file: folder.join(DATA_DIR_FILE), folder: folder.clone() };
        assert_eq!(dir.package_data(exe).unwrap(), folder.join("UniversalHeadTracking.ProjectZomboid64"));
    }

    #[test]
    fn the_fixture_s_folder_name_is_tauri_s_identifier() {
        let conf: serde_json::Value = serde_json::from_str(
            &std::fs::read_to_string(Path::new(env!("CARGO_MANIFEST_DIR")).join("../../src-tauri/tauri.conf.json")).unwrap(),
        )
        .unwrap();
        assert_eq!(conf["identifier"], BUNDLE_ID);
        for row in rows(&fixtures().join("paths.tsv")) {
            assert!(row[1].starts_with(&format!("{BUNDLE_ID}\\")) && row[2].starts_with(&format!("{BUNDLE_ID}\\")), "{row:?}");
        }
    }

    #[test]
    fn each_sample_data_dir_file_reads_as_the_fixture_says() {
        let dir = fixtures().join("data-dir");
        let cases = rows(&dir.join("cases.tsv"));
        assert_eq!(cases.len(), 10);
        for row in cases {
            let got = read_data_dir(&std::fs::read(dir.join(&row[0])).unwrap());
            let refused = row.get(2).map(String::as_str).unwrap_or("");
            match got {
                Ok(folder) => assert_eq!((folder.to_str().unwrap(), refused), (row[1].as_str(), ""), "{}", row[0]),
                Err(why) => assert_eq!((row[1].as_str(), why.word()), ("", refused), "{}", row[0]),
            }
        }
    }

    #[test]
    fn a_data_dir_file_beside_the_dll_is_used_and_a_bad_one_is_refused_by_name() {
        let tmp = tempfile::tempdir().unwrap();
        let dll = tmp.path().join("uht_unity.dll");
        let root = tmp.path().join("appdata");
        assert_eq!(Place::for_dll(&dll, known(&root)).unwrap(), Place::Central(known(&root)));

        let folder = tmp.path().join("rig");
        std::fs::write(tmp.path().join(DATA_DIR_FILE), format!("{}\r\n", folder.display())).unwrap();
        let place = Place::for_dll(&dll, known(&root)).unwrap();
        assert_eq!(place.settings(Path::new("Game.exe")).unwrap(), folder.join("UniversalHeadTracking.Game.ini"));
        assert_eq!(place.log(Path::new("Game.exe"), Some(42)).unwrap(), folder.join("UniversalHeadTracking.Game.42.log"));

        std::fs::write(tmp.path().join(DATA_DIR_FILE), "rig").unwrap();
        let e = Place::for_dll(&dll, known(&root)).unwrap_err().to_string();
        assert!(e.contains(DATA_DIR_FILE) && e.contains("relative"), "{e}");
    }

    // The central folders drop the engine, so two backends naming one exe stem would share a
    // settings file and a log.
    #[test]
    fn no_exe_stem_is_named_by_two_backends_profiles() {
        let mut owner: std::collections::BTreeMap<String, String> = std::collections::BTreeMap::new();
        let mut seen = 0;
        for (name, _, path) in crate::shipped::profiles() {
            let doc: toml::Table = toml::from_str(&std::fs::read_to_string(&path).unwrap())
                .unwrap_or_else(|e| panic!("{}: {e}", path.display()));
            let Some(doc) = doc.get("game").and_then(|g| g.as_table()) else { continue };
            let mut exes: Vec<String> = doc.get("exe").and_then(|v| v.as_str()).map(str::to_string).into_iter().collect();
            if let Some(also) = doc.get("also_exe").and_then(|v| v.as_array()) {
                exes.extend(also.iter().map(|v| v.as_str().expect("also_exe holds strings").to_string()));
            }
            for exe in exes {
                seen += 1;
                let stem = stem(Path::new(&exe)).unwrap().to_ascii_lowercase();
                if let Some(other) = owner.insert(stem.clone(), name.clone()) {
                    assert_eq!(other, name, "{stem} is named by the {other} and {name} backends' profiles");
                }
            }
        }
        assert!(seen > 100, "read {seen} exe names");
    }

    #[test]
    fn making_the_folders_names_the_one_a_file_stands_in() {
        let tmp = tempfile::tempdir().unwrap();
        let place = Place::Central(known(tmp.path()));
        make_folders(&place).unwrap();
        assert!(known(tmp.path()).games().is_dir() && known(tmp.path()).logs().is_dir());

        let blocked = tmp.path().join("blocked");
        std::fs::write(&blocked, "").unwrap();
        let e = make_folders(&Place::DataDir { file: blocked.join(DATA_DIR_FILE), folder: blocked.clone() })
            .unwrap_err()
            .to_string();
        assert!(e.contains(&blocked.display().to_string()), "{e}");
    }
}
