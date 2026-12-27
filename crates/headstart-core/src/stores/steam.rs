// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! What Steam's own files say: the libraries it lists, the apps its manifests describe, the
//! app a running game is, and the box art its client has cached.

use std::path::{Path, PathBuf};

use serde::Serialize;

/// The quoted strings of a Valve KeyValues line, unescaped.
fn vdf_tokens(line: &str) -> Vec<String> {
    let mut out = Vec::new();
    let mut chars = line.chars();
    while let Some(c) = chars.next() {
        if c != '"' {
            continue;
        }
        let mut s = String::new();
        while let Some(c) = chars.next() {
            match c {
                '"' => break,
                '\\' => s.extend(chars.next()),
                c => s.push(c),
            }
        }
        out.push(s);
    }
    out
}

/// Every library folder `libraryfolders.vdf` lists.
pub(super) fn steam_libraries(vdf: &str) -> Vec<PathBuf> {
    vdf.lines()
        .map(vdf_tokens)
        .filter(|t| t.len() == 2 && t[0].eq_ignore_ascii_case("path"))
        .map(|t| PathBuf::from(&t[1]))
        .collect()
}

pub(super) fn read(path: &Path) -> Result<String, String> {
    let failed = |e: String| format!("reading {}: {e}", path.display());
    text(std::fs::read(path).map_err(|e| failed(e.to_string()))?).map_err(failed)
}

/// UTF-8, or UTF-16 after a byte order mark: Unreal's text writer, which Epic's launcher is
/// built on, writes UTF-16 for text that is not all ASCII.
fn text(bytes: Vec<u8>) -> Result<String, String> {
    match bytes.as_slice() {
        [0xFF, 0xFE, rest @ ..] if rest.len() % 2 == 0 => {
            String::from_utf16(&rest.chunks_exact(2).map(|c| u16::from_le_bytes([c[0], c[1]])).collect::<Vec<_>>()).map_err(|e| e.to_string())
        }
        [0xEF, 0xBB, 0xBF, rest @ ..] => String::from_utf8(rest.to_vec()).map_err(|e| e.to_string()),
        _ => String::from_utf8(bytes).map_err(|e| e.to_string()),
    }
}

pub(super) fn list(dir: &Path, ext: &str) -> Result<Vec<PathBuf>, String> {
    let mut out = Vec::new();
    for e in std::fs::read_dir(dir).map_err(|e| format!("listing {}: {e}", dir.display()))? {
        let p = e.map_err(|e| format!("listing {}: {e}", dir.display()))?.path();
        if p.extension().is_some_and(|x| x.eq_ignore_ascii_case(ext)) {
            out.push(p);
        }
    }
    Ok(out)
}

/// Every library folder the Steam client installed at `root` lists: none without Steam.
fn steam_library_folders(root: Option<&Path>) -> Result<Vec<PathBuf>, String> {
    let Some(root) = root else {
        return Ok(Vec::new());
    };
    let vdf = root.join("steamapps").join("libraryfolders.vdf");
    match std::fs::read_to_string(&vdf) {
        Ok(text) => Ok(steam_libraries(&text)),
        // Steam writes the list on its first run; before that nothing is installed.
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(Vec::new()),
        Err(e) => Err(format!("reading {}: {e}", vdf.display())),
    }
}

/// Every game the Steam client at `root` has fully installed, in every library on an attached drive.
pub(super) fn steam_apps_in(root: Option<&Path>) -> Result<Vec<SteamApp>, String> {
    let mut out = Vec::new();
    for lib in steam_library_folders(root)? {
        let apps = lib.join("steamapps");
        // A library on a drive that is not attached right now.
        if !apps.is_dir() {
            continue;
        }
        for acf in list(&apps, "acf")? {
            if let Some(app) = steam_app(&acf.display().to_string(), &lib, &read(&acf)?)? {
                out.push(app);
            }
        }
    }
    out.sort_by_key(|a| a.name.to_lowercase());
    Ok(out)
}

/// Every app the Steam client at `root` has fully installed, by id, with the install folder
/// where its manifest names one.
pub(super) fn steam_installs_in(root: Option<&Path>) -> Result<std::collections::BTreeMap<u32, Option<PathBuf>>, String> {
    let mut installed = std::collections::BTreeMap::new();
    for lib in steam_library_folders(root)? {
        let apps = lib.join("steamapps");
        // A library on a drive that is not attached right now.
        if !apps.is_dir() {
            continue;
        }
        for acf in list(&apps, "acf")? {
            let text = read(&acf)?;
            let (id, complete) = steam_manifest(&acf.display().to_string(), &text)?;
            if complete {
                installed.insert(id, acf_value(&text, "installdir").map(|d| lib.join("steamapps").join("common").join(d)));
            }
        }
    }
    Ok(installed)
}

/// An app manifest's id, and whether Steam counts it fully installed (StateFlags bit 4;
/// an update waiting sets other bits beside it).
pub(super) fn steam_manifest(source: &str, acf: &str) -> Result<(u32, bool), String> {
    let id = acf_value(acf, "appid")
        .and_then(|v| v.parse::<u32>().ok())
        .ok_or_else(|| format!("{source} has no numeric appid"))?;
    let flags = acf_value(acf, "StateFlags")
        .and_then(|v| v.parse::<u32>().ok())
        .ok_or_else(|| format!("{source} has no numeric StateFlags"))?;
    Ok((id, flags & 4 != 0))
}

/// A game Steam has fully installed, and the folder it is in.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct SteamApp {
    pub id: u32,
    pub name: String,
    pub dir: PathBuf,
}

/// The installed app an app manifest in `library`'s steamapps folder describes, or `None`
/// while Steam does not count it fully installed.
pub(super) fn steam_app(source: &str, library: &Path, acf: &str) -> Result<Option<SteamApp>, String> {
    let (id, complete) = steam_manifest(source, acf)?;
    if !complete {
        return Ok(None);
    }
    let name = acf_value(acf, "name").ok_or_else(|| format!("{source} has no name"))?;
    let dir = acf_value(acf, "installdir").ok_or_else(|| format!("{source} has no installdir"))?;
    Ok(Some(SteamApp { id, name, dir: library.join("steamapps").join("common").join(dir) }))
}

/// A running game's Steam app id and the file it was read from.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct SteamAppId {
    pub id: u32,
    pub from: String,
}

/// The Steam app id of the game whose executable is `exe`: from the app manifest whose
/// installdir is the folder the game sits in under a library's steamapps/common, else
/// from a steam_appid.txt beside the executable. `None` when neither names one.
pub fn steam_app_id(exe: &Path) -> Result<Option<SteamAppId>, String> {
    let dir = exe.parent().ok_or_else(|| format!("{} is not in a folder", exe.display()))?;
    let named = |p: &Path, name: &str| p.file_name().is_some_and(|n| n.to_string_lossy().eq_ignore_ascii_case(name));
    let install = dir.ancestors().find(|a| {
        a.parent().is_some_and(|common| named(common, "common") && common.parent().is_some_and(|s| named(s, "steamapps")))
    });
    if let Some(install) = install {
        let steamapps = install.parent().and_then(Path::parent).expect("the ancestor was found by its two parents");
        let installdir = install.file_name().expect("an ancestor with a parent has a name").to_string_lossy();
        let entries = std::fs::read_dir(steamapps).map_err(|e| format!("listing {}: {e}", steamapps.display()))?;
        for e in entries {
            let path = e.map_err(|e| format!("listing {}: {e}", steamapps.display()))?.path();
            let is_manifest = path.extension().is_some_and(|x| x.eq_ignore_ascii_case("acf"))
                && path.file_name().is_some_and(|n| n.to_string_lossy().to_ascii_lowercase().starts_with("appmanifest_"));
            if !is_manifest {
                continue;
            }
            let acf = std::fs::read_to_string(&path).map_err(|e| format!("reading {}: {e}", path.display()))?;
            let source = path.display().to_string();
            if acf_value(&acf, "installdir").is_some_and(|d| d.eq_ignore_ascii_case(&installdir)) {
                let (id, _) = steam_manifest(&source, &acf)?;
                return Ok(Some(SteamAppId { id, from: source }));
            }
        }
    }
    let txt = dir.join("steam_appid.txt");
    match std::fs::read_to_string(&txt) {
        Ok(text) => {
            let id = text.trim().parse::<u32>().map_err(|_| format!("{} holds {:?}, not a Steam app id", txt.display(), text.trim()))?;
            Ok(Some(SteamAppId { id, from: txt.display().to_string() }))
        }
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(None),
        Err(e) => Err(format!("reading {}: {e}", txt.display())),
    }
}

pub(super) fn acf_value(acf: &str, key: &str) -> Option<String> {
    acf.lines().map(vdf_tokens).find(|t| t.len() == 2 && t[0].eq_ignore_ascii_case(key)).map(|mut t| t.remove(1))
}

/// What the player has set as launch options of the game `app` for the account `user`, which is
/// logged in to the Steam client at `root`: nothing where they have set none.
pub fn steam_launch_options(root: &Path, user: u32, app: u32) -> Result<Option<String>, String> {
    let file = root.join("userdata").join(user.to_string()).join("config").join("localconfig.vdf");
    launch_options_in(&read(&file)?, app).map_err(|e| format!("{}: {e}", file.display()))
}

fn launch_options_in(vdf: &str, app: u32) -> Result<Option<String>, String> {
    let app = app.to_string();
    let wanted = ["Software", "Valve", "Steam", "apps", &app];
    let (mut inside, mut last, mut found): (Vec<String>, String, _) = (Vec::new(), String::new(), None);
    for line in vdf.lines() {
        match line.trim() {
            "{" => inside.push(std::mem::take(&mut last)),
            "}" => {
                inside.pop().ok_or("it closes more than it opens")?;
            }
            _ => {
                let mut t = vdf_tokens(line);
                let here = || inside.len() == wanted.len() + 1 && inside[1..].iter().zip(wanted).all(|(a, b)| a.eq_ignore_ascii_case(b));
                if t.len() == 2 && t[0].eq_ignore_ascii_case("LaunchOptions") && here() {
                    found = t.pop();
                } else if t.len() == 1 {
                    last = t.remove(0);
                }
            }
        }
    }
    if inside.is_empty() { Ok(found.filter(|o| !o.trim().is_empty())) } else { Err("it ends too early".into()) }
}

/// The arguments that launch options give a game, None for those that do more: `%command%` stands
/// for the game in a line of the player's own.
pub fn launch_arguments(options: &str) -> Option<Vec<String>> {
    if options.to_ascii_lowercase().contains("%command%") {
        return None;
    }
    let (mut out, mut arg, mut quoted) = (Vec::new(), None::<String>, false);
    for c in options.chars() {
        match c {
            '"' => {
                quoted = !quoted;
                arg.get_or_insert_default();
            }
            c if c.is_whitespace() && !quoted => out.extend(arg.take()),
            c => arg.get_or_insert_default().push(c),
        }
    }
    out.extend(arg);
    (!quoted).then_some(out)
}

/// The portrait library art the Steam client has cached for an app, read from disk and
/// never fetched. Steam keeps it in `appcache/librarycache/<app>/`, at the top or one hashed
/// folder down, as `library_600x900.jpg` or, in newer caches, the half size
/// `library_capsule.jpg`. The larger is taken first. Where Steam left more than one hashed
/// folder holding it, the newest file is the art Steam shows now. None when Steam has cached
/// none for the app.
pub fn steam_library_art(steam_root: &Path, app: u32) -> Result<Option<PathBuf>, String> {
    const NAMES: [&str; 2] = ["library_600x900.jpg", "library_capsule.jpg"];
    let dir = steam_root.join("appcache").join("librarycache").join(app.to_string());
    let mut folders = Vec::new();
    match std::fs::read_dir(&dir) {
        Ok(entries) => {
            for e in entries {
                let entry = e.map_err(|e| format!("listing {}: {e}", dir.display()))?;
                let path = entry.path();
                if entry.file_type().map_err(|e| format!("reading {}: {e}", path.display()))?.is_dir() {
                    folders.push(path);
                }
            }
        }
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(None),
        Err(e) => return Err(format!("listing {}: {e}", dir.display())),
    }
    for name in NAMES {
        let top = dir.join(name);
        if top.is_file() {
            return Ok(Some(top));
        }
        let mut newest: Option<(std::time::SystemTime, PathBuf)> = None;
        for folder in &folders {
            let file = folder.join(name);
            let modified = match std::fs::metadata(&file) {
                Ok(m) if m.is_file() => m.modified().map_err(|e| format!("reading {}: {e}", file.display()))?,
                Ok(_) => continue,
                Err(e) if e.kind() == std::io::ErrorKind::NotFound => continue,
                Err(e) => return Err(format!("reading {}: {e}", file.display())),
            };
            if newest.as_ref().is_none_or(|(t, _)| modified > *t) {
                newest = Some((modified, file));
            }
        }
        if let Some((_, file)) = newest {
            return Ok(Some(file));
        }
    }
    Ok(None)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_players_launch_options_are_those_of_the_game_and_no_other_place() {
        let vdf = |options: &str| {
            format!(
                "\"UserLocalConfigStore\"\n{{\n\t\"apps\"\n\t{{\n\t\t\"5\"\n\t\t{{\n\t\t\t\"LaunchOptions\"\t\t\"-elsewhere\"\n\t\t}}\n\t}}\n\t\"Software\"\n\t{{\n\t\t\"valve\"\n\t\t{{\n\t\t\t\"Steam\"\n\t\t\t{{\n\t\t\t\t\"apps\"\n\t\t\t\t{{\n\
                 \"4\"\n{{\n\"LaunchOptions\" \"-four\"\n}}\n\"5\"\n{{\n\"LastPlayed\" \"1\"\n\"cloud\"\n{{\n\"LaunchOptions\" \"-deeper\"\n}}\n{options}}}\n}}\n}}\n}}\n}}\n}}\n"
            )
        };
        let set = vdf("\"LaunchOptions\"\t\t\"-nolog -name \\\"A B\\\"\"\n");
        assert_eq!(launch_options_in(&set, 5), Ok(Some("-nolog -name \"A B\"".into())));
        assert_eq!(launch_options_in(&set, 4), Ok(Some("-four".into())));
        assert_eq!(launch_options_in(&set, 6), Ok(None));
        assert_eq!(launch_options_in(&vdf(""), 5), Ok(None));
        assert_eq!(launch_options_in(&vdf("\"LaunchOptions\" \"\"\n"), 5), Ok(None));
        assert!(launch_options_in(&set[..set.len() - 4], 5).is_err(), "half a file");
        let root = tempfile::tempdir().unwrap();
        assert!(steam_launch_options(root.path(), 7, 5).unwrap_err().contains("localconfig.vdf"));
        std::fs::create_dir_all(root.path().join("userdata/7/config")).unwrap();
        std::fs::write(root.path().join("userdata/7/config/localconfig.vdf"), set).unwrap();
        assert_eq!(steam_launch_options(root.path(), 7, 4), Ok(Some("-four".into())));
    }

    #[test]
    fn launch_options_that_are_a_line_of_the_players_own_are_no_arguments() {
        let args = |o: &str| launch_arguments(o).map(|a| a.join("|"));
        assert_eq!(args(r#" -nolog  -name "A B" -x="C D" "" "#), Some("-nolog|-name|A B|-x=C D|".into()));
        assert_eq!(args(r#""C:\tool.exe" %COMMAND% -nolog"#), None);
        assert_eq!(args(r#"-name "A B"#), None);
    }

    #[test]
    fn steam_library_art_is_found_at_the_top_or_one_hashed_folder_down() {
        let root = tempfile::tempdir().unwrap();
        let cache = root.path().join("appcache").join("librarycache");
        assert_eq!(steam_library_art(root.path(), 10), Ok(None));
        std::fs::create_dir_all(cache.join("10")).unwrap();
        std::fs::write(cache.join("10").join("header.jpg"), b"h").unwrap();
        assert_eq!(steam_library_art(root.path(), 10), Ok(None));
        std::fs::write(cache.join("10").join("library_600x900.jpg"), b"a").unwrap();
        assert_eq!(steam_library_art(root.path(), 10), Ok(Some(cache.join("10").join("library_600x900.jpg"))));

        let hashed = cache.join("220").join("ac2f074d790656a06ef8305bd54a6f64e9a70082");
        std::fs::create_dir_all(&hashed).unwrap();
        std::fs::create_dir_all(cache.join("220").join("5925343a8312ea07f234d48170963aafae4158bf")).unwrap();
        std::fs::write(hashed.join("library_600x900.jpg"), b"a").unwrap();
        assert_eq!(steam_library_art(root.path(), 220), Ok(Some(hashed.join("library_600x900.jpg"))));
    }

    #[test]
    fn steam_library_art_takes_the_capsule_when_there_is_no_larger_art_and_the_newest_of_several() {
        let root = tempfile::tempdir().unwrap();
        let app = root.path().join("appcache").join("librarycache").join("1091500");
        let old = app.join("6399de67cce3cecadce7900e03f6e09ff910a235");
        let new = app.join("812a216dbc8e6bc613cbbebcdb797ae707900a9c");
        std::fs::create_dir_all(&old).unwrap();
        std::fs::create_dir_all(&new).unwrap();
        std::fs::write(old.join("library_capsule.jpg"), b"old").unwrap();
        std::fs::write(new.join("library_capsule.jpg"), b"new").unwrap();
        let earlier = std::time::SystemTime::now() - std::time::Duration::from_secs(86_400);
        std::fs::File::options().write(true).open(old.join("library_capsule.jpg")).unwrap().set_modified(earlier).unwrap();
        assert_eq!(steam_library_art(root.path(), 1091500), Ok(Some(new.join("library_capsule.jpg"))));

        std::fs::write(old.join("library_600x900.jpg"), b"big").unwrap();
        assert_eq!(steam_library_art(root.path(), 1091500), Ok(Some(old.join("library_600x900.jpg"))));
    }

    #[test]
    fn steam_library_art_reads_the_cache_as_steam_lays_it_out() {
        // Cyberpunk 2077's folder on a real PC: each picture in its own hashed folder, a loose
        // hashed .jpg at the top, and only the small capsule for the box art.
        let root = tempfile::tempdir().unwrap();
        let app = root.path().join("appcache").join("librarycache").join("1091500");
        let files = [
            "37680a273aeee84646db37ed0423aafee948d845/logo.png",
            "6399de67cce3cecadce7900e03f6e09ff910a235/library_capsule.jpg",
            "6897c3848f3e0350d512f59d5bae174a1e3739f9.jpg",
            "812a216dbc8e6bc613cbbebcdb797ae707900a9c/library_header.jpg",
            "cf8cec802dc47d0f24b75f9eee135e96812e2652/library_hero.jpg",
            "cf8cec802dc47d0f24b75f9eee135e96812e2652/library_hero_blur.jpg",
        ];
        for f in files {
            let path = app.join(f);
            std::fs::create_dir_all(path.parent().unwrap()).unwrap();
            std::fs::write(path, b"x").unwrap();
        }
        assert_eq!(
            steam_library_art(root.path(), 1091500),
            Ok(Some(app.join("6399de67cce3cecadce7900e03f6e09ff910a235").join("library_capsule.jpg")))
        );
    }

    /// Checks this PC's Steam cache: HEADSTART_STEAM_ART_IDS names the app ids, comma separated,
    /// that must have box art. `cargo test -p headstart-core steam_art_on_this_pc -- --ignored --nocapture`
    #[cfg(windows)]
    #[test]
    #[ignore = "checks this PC's Steam cache: set HEADSTART_STEAM_ART_IDS"]
    fn steam_art_on_this_pc() {
        let ids = std::env::var("HEADSTART_STEAM_ART_IDS").expect("HEADSTART_STEAM_ART_IDS names the app ids to check");
        let root = crate::stores::steam_root().expect("reading Steam's install folder from the registry").expect("Steam is installed");
        let mut missing = Vec::new();
        for id in ids.split(',').map(|i| i.trim().parse::<u32>().unwrap_or_else(|e| panic!("{i:?} is not an app id: {e}"))) {
            let art = steam_library_art(&root, id);
            println!("{id}: {art:?}");
            if !matches!(art, Ok(Some(_))) {
                missing.push(id);
            }
        }
        assert!(missing.is_empty(), "no box art for {missing:?}");
    }

    #[test]
    fn reads_every_library_steam_lists() {
        let vdf = "\"libraryfolders\"\n{\n\t\"0\"\n\t{\n\t\t\"path\"\t\t\"C:\\\\Program Files (x86)\\\\Steam\"\n\t\t\"label\"\t\t\"\"\n\t\t\"apps\"\n\t\t{\n\t\t\t\"228980\"\t\t\"447944\"\n\t\t}\n\t}\n\t\"1\"\n\t{\n\t\t\"path\"\t\t\"D:\\\\SteamLibrary\"\n\t}\n}\n";
        assert_eq!(steam_libraries(vdf), vec![PathBuf::from(r"C:\Program Files (x86)\Steam"), PathBuf::from(r"D:\SteamLibrary")]);
    }

    #[cfg(windows)]
    #[test]
    fn a_steam_app_is_installed_when_state_flags_has_bit_4() {
        let acf = |flags: u32| format!("\"AppState\"\n{{\n\t\"appid\"\t\t\"548430\"\n\t\"name\"\t\t\"Deep Rock Galactic\"\n\t\"StateFlags\"\t\t\"{flags}\"\n}}\n");
        assert_eq!(steam_manifest("a.acf", &acf(4)), Ok((548430, true)));
        assert_eq!(steam_manifest("a.acf", &acf(6)), Ok((548430, true)));
        assert_eq!(steam_manifest("a.acf", &acf(1026)), Ok((548430, false)));
        assert!(steam_manifest("a.acf", "\"AppState\"\n{\n}\n").unwrap_err().contains("a.acf has no numeric appid"));
        let with_dir = |flags: u32| format!("\"AppState\"\n{{\n\t\"appid\"\t\t\"548430\"\n\t\"name\"\t\t\"Deep Rock Galactic\"\n\t\"StateFlags\"\t\t\"{flags}\"\n\t\"installdir\"\t\t\"FSD\"\n}}\n");
        let app = steam_app("a.acf", Path::new(r"D:\Steam"), &with_dir(4)).unwrap().unwrap();
        assert_eq!(app, SteamApp { id: 548430, name: "Deep Rock Galactic".into(), dir: PathBuf::from(r"D:\Steam\steamapps\common\FSD") });
        assert_eq!(steam_app("a.acf", Path::new(r"D:\Steam"), &with_dir(1026)).unwrap(), None);
        assert!(steam_app("a.acf", Path::new(r"D:\Steam"), &acf(4)).unwrap_err().contains("a.acf has no installdir"));
    }

    #[test]
    fn reads_steam_s_files_in_a_mixed_script_library() {
        let root = tempfile::tempdir().unwrap();
        let client = root.path().join("游戏 клиент");
        let lib = root.path().join("игра ゲーム 게임 เกม ığİ");
        std::fs::create_dir_all(client.join("steamapps")).unwrap();
        let game = lib.join("steamapps").join("common").join("İğne ゲーム");
        std::fs::create_dir_all(&game).unwrap();
        let vdf = format!("\"libraryfolders\"\n{{\n\t\"1\"\n\t{{\n\t\t\"path\"\t\t\"{}\"\n\t}}\n}}\n", lib.display().to_string().replace('\\', "\\\\"));
        std::fs::write(client.join("steamapps").join("libraryfolders.vdf"), vdf).unwrap();
        let acf = "\"AppState\"\n{\n\t\"appid\"\t\t\"77\"\n\t\"name\"\t\t\"İğne 游戏\"\n\t\"StateFlags\"\t\t\"4\"\n\t\"installdir\"\t\t\"İğne ゲーム\"\n}\n";
        std::fs::write(lib.join("steamapps").join("appmanifest_77.acf"), acf).unwrap();
        assert_eq!(steam_apps_in(Some(&client)).unwrap(), [SteamApp { id: 77, name: "İğne 游戏".into(), dir: game.clone() }]);
        assert_eq!(steam_installs_in(Some(&client)).unwrap()[&77], Some(game.clone()));
        assert_eq!(steam_app_id(&game.join("игра.exe")).unwrap().unwrap().id, 77);
    }

    #[test]
    fn a_store_s_file_is_read_as_utf_8_or_utf_16() {
        let words = "{\"InstallLocation\":\"D:\\\\游戏 игра เกม ığİ 𠮷\"}";
        let utf16: Vec<u8> = [0xFF, 0xFE].into_iter().chain(words.encode_utf16().flat_map(u16::to_le_bytes)).collect();
        let bom: Vec<u8> = [0xEF, 0xBB, 0xBF].into_iter().chain(words.bytes()).collect();
        let tmp = tempfile::tempdir().unwrap();
        let file = tmp.path().join("ゲーム.item");
        for bytes in [words.as_bytes(), &utf16, &bom] {
            std::fs::write(&file, bytes).unwrap();
            assert_eq!(read(&file).unwrap(), words);
        }
        std::fs::write(&file, [b'a', 0xC3]).unwrap();
        assert!(read(&file).unwrap_err().contains("ゲーム.item"));
    }

    #[test]
    fn finds_a_steam_app_id_by_the_install_folder_then_by_steam_appid_txt() {
        let root = tempfile::tempdir().unwrap();
        let apps = root.path().join("SteamLibrary").join("steamapps");
        let bin = apps.join("common").join("Vanishing").join("Binaries").join("Win64");
        std::fs::create_dir_all(&bin).unwrap();
        let acf = |id: u32, dir: &str| {
            format!("\"AppState\"\n{{\n\t\"appid\"\t\t\"{id}\"\n\t\"StateFlags\"\t\t\"4\"\n\t\"installdir\"\t\t\"{dir}\"\n}}\n")
        };
        std::fs::write(apps.join("appmanifest_258520.acf"), acf(258520, "Vanishing Old")).unwrap();
        std::fs::write(apps.join("appmanifest_400430.acf"), acf(400430, "vanishing")).unwrap();
        let exe = bin.join("Astronaut-Win64-Shipping.exe");
        let found = steam_app_id(&exe).unwrap().unwrap();
        assert_eq!(found.id, 400430);
        assert!(found.from.ends_with("appmanifest_400430.acf"), "{}", found.from);

        let loose = root.path().join("Games").join("Vanishing");
        std::fs::create_dir_all(&loose).unwrap();
        assert_eq!(steam_app_id(&loose.join("Game.exe")).unwrap(), None);
        std::fs::write(loose.join("steam_appid.txt"), "258520\r\n").unwrap();
        assert_eq!(steam_app_id(&loose.join("Game.exe")).unwrap().unwrap().id, 258520);
        std::fs::write(loose.join("steam_appid.txt"), "spacewar").unwrap();
        assert!(steam_app_id(&loose.join("Game.exe")).unwrap_err().contains("not a Steam app id"));
    }
}
