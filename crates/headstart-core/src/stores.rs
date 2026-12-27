// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Which supported games are installed, read from each store's own install records, and
//! starting one through its store so the store's launcher and its checks run as they would from
//! the store itself. A game is started from its executable only when its profile names how
//! it starts around its launcher (`[game.no_anticheat]`, `[game.direct_start]`, `DirectStart`).

use std::collections::{BTreeMap, BTreeSet};
use std::path::{Path, PathBuf};

use serde::{Deserialize, Serialize};

/// A game's ids in the stores that sell it, from its profile's `[game]` table.
#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
pub struct StoreIds {
    /// Steam app id.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub steam: Option<u32>,
    /// Epic's AppName, as the launcher's install manifests record it.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub epic: Option<String>,
    /// GOG product id.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub gog: Option<u64>,
    /// Package identity name of a Microsoft Store or Xbox app build, optionally followed by
    /// `!<application id>` for a package that declares more than one application.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub microsoft: Option<String>,
    /// Ubisoft Connect's game id, the key its install record has under
    /// `HKLM\SOFTWARE\WOW6432Node\Ubisoft\Launcher\Installs` and the number its own
    /// shortcuts launch (`uplay://launch/<id>/0`).
    #[serde(skip_serializing_if = "Option::is_none")]
    pub ubisoft: Option<u32>,
}

impl StoreIds {
    pub fn is_empty(&self) -> bool {
        self.steam.is_none() && self.epic.is_none() && self.gog.is_none() && self.microsoft.is_none() && self.ubisoft.is_none()
    }

    /// Refuses ids no store could have. `source` names the profile in the message.
    pub fn check(&self, source: &str) -> Result<(), String> {
        if self.steam == Some(0) {
            return Err(format!("{source}: [game] steam must be a Steam app id above 0"));
        }
        if self.gog == Some(0) {
            return Err(format!("{source}: [game] gog must be a GOG product id above 0"));
        }
        if self.ubisoft == Some(0) {
            return Err(format!("{source}: [game] ubisoft must be a Ubisoft Connect game id above 0"));
        }
        if self.epic.as_deref().is_some_and(|a| a.trim().is_empty()) {
            return Err(format!("{source}: [game] epic must be the game's Epic AppName"));
        }
        if let Some(m) = &self.microsoft {
            let (name, app) = split_microsoft(m);
            if !is_package_name(name) || app.is_some_and(str::is_empty) {
                return Err(format!(
                    "{source}: [game] microsoft must be a package identity name (letters, digits, '.' and '-'), \
                     optionally followed by !<application id>, not \"{m}\""
                ));
            }
        }
        Ok(())
    }
}

fn split_microsoft(id: &str) -> (&str, Option<&str>) {
    match id.split_once('!') {
        Some((name, app)) => (name, Some(app)),
        None => (id, None),
    }
}

/// A Microsoft Store package identity name: letters, digits, '.' and '-'.
pub fn is_package_name(s: &str) -> bool {
    !s.is_empty() && s.chars().all(|c| c.is_ascii_alphanumeric() || c == '.' || c == '-')
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Store {
    Steam,
    Epic,
    Gog,
    Microsoft,
    Ubisoft,
}

impl Store {
    pub fn label(self) -> &'static str {
        match self {
            Store::Steam => "Steam",
            Store::Epic => "Epic Games Launcher",
            Store::Gog => "GOG Galaxy",
            Store::Microsoft => "Microsoft Store",
            Store::Ubisoft => "Ubisoft Connect",
        }
    }
}

/// Which stores' links Windows can open here: each store's URI scheme has a handler, which its
/// app registers when it is installed.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct Clients {
    pub steam: bool,
    pub epic: bool,
    pub gog: bool,
    pub microsoft: bool,
    pub ubisoft: bool,
}

/// One store that sells a game, as the Games page offers it to a player who has not installed it.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Offer {
    pub store: Store,
    pub label: &'static str,
    /// The store's app is on this PC, so its links open.
    pub client: bool,
    /// GOG Galaxy lists the game as owned in this store.
    pub owned: bool,
    /// Opens the store's app on the game, to install it. None where the store has no such link
    /// or its app is not on this PC.
    pub install: Option<String>,
    pub page: Option<Page>,
}

/// Where a game's page in a store is.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(tag = "kind", content = "target", rename_all = "snake_case")]
pub enum Page {
    Url(String),
    /// A search for the game's name in the store's app, for a store whose page Headstart cannot
    /// name from the profile's id.
    Search(String),
    /// GOG's page, whose address GOG's catalog gives for the product id.
    Gog(u64),
}

/// The stores that sell a game, owned ones first, then those whose app is on this PC, each
/// group in Steam, Epic, GOG, Microsoft, Ubisoft Connect order. `owned` holds GOG Galaxy's
/// release keys for the games it lists as owned, such as `steam_220` or `gog_1207658924`.
/// Galaxy keys most Ubisoft games by an id profiles do not hold, so none is marked owned.
pub fn offers(ids: &StoreIds, name: &str, clients: Clients, owned: &BTreeSet<String>) -> Vec<Offer> {
    let offer = |store: Store, client: bool, key: Option<String>, install: Option<String>, page: Option<Page>| Offer {
        store,
        label: store.label(),
        client,
        owned: key.is_some_and(|k| owned.contains(&k)),
        install: install.filter(|_| client),
        page,
    };
    let mut out = Vec::new();
    if let Some(id) = ids.steam {
        out.push(offer(
            Store::Steam,
            clients.steam,
            Some(format!("steam_{id}")),
            Some(format!("steam://install/{id}")),
            Some(Page::Url(format!("https://store.steampowered.com/app/{id}/"))),
        ));
    }
    if let Some(app) = &ids.epic {
        out.push(offer(
            Store::Epic,
            clients.epic,
            Some(format!("epic_{app}")),
            Some(format!("com.epicgames.launcher://apps/{}?action=install", percent_encode(app))),
            None,
        ));
    }
    if let Some(id) = ids.gog {
        out.push(offer(Store::Gog, clients.gog, Some(format!("gog_{id}")), Some(format!("goggalaxy://openGameView/{id}")), Some(Page::Gog(id))));
    }
    if ids.microsoft.is_some() {
        let search = clients.microsoft.then(|| Page::Search(format!("ms-windows-store://search/?query={}", percent_encode(name))));
        out.push(offer(Store::Microsoft, clients.microsoft, None, None, search));
    }
    if let Some(id) = ids.ubisoft {
        out.push(offer(Store::Ubisoft, clients.ubisoft, None, Some(format!("uplay://install/{id}")), None));
    }
    out.sort_by_key(|o| (!o.owned, !o.client));
    out
}

/// Every byte but letters, digits and `-._~` as %XX, for a query or path segment.
fn percent_encode(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    for b in s.bytes() {
        if b.is_ascii_alphanumeric() || b"-._~".contains(&b) {
            out.push(b as char);
        } else {
            out.push_str(&format!("%{b:02X}"));
        }
    }
    out
}

/// How to start one installed game: a file or URI handed to the shell, with arguments.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Launch {
    pub store: Store,
    pub file: String,
    pub args: Option<String>,
    /// The install folder, where the store's records give one Headstart may start the
    /// game's own executable from (not a Microsoft Store package's).
    pub root: Option<PathBuf>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
struct EpicApp {
    namespace: String,
    item: String,
    location: Option<PathBuf>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
struct MicrosoftPackage {
    family: String,
    root: PathBuf,
}

/// What every store on this machine has installed, read once.
#[derive(Debug, Default)]
pub struct Installs {
    /// By app id, the install folder when the app manifest names one.
    steam: BTreeMap<u32, Option<PathBuf>>,
    epic: BTreeMap<String, EpicApp>,
    galaxy: Option<PathBuf>,
    gog: BTreeMap<u64, PathBuf>,
    /// By package identity name.
    microsoft: BTreeMap<String, MicrosoftPackage>,
    /// Ubisoft Connect's UbisoftConnect.exe, when it is installed.
    ubisoft_client: Option<PathBuf>,
    /// Ubisoft Connect game ids whose install folder is there, and the folder.
    ubisoft: BTreeMap<u32, PathBuf>,
    /// One line per store whose records were there but could not be read. A store that
    /// is not installed is not a problem and has no line.
    pub problems: Vec<String>,
}

impl Installs {
    /// How to start the game these ids name, through the first store in Steam, Epic, GOG,
    /// Microsoft, Ubisoft Connect order that has it installed. `None` when none has. An
    /// error when the only install is one Headstart cannot start.
    pub fn find(&self, ids: &StoreIds) -> Result<Option<Launch>, String> {
        if let Some((id, dir)) = ids.steam.and_then(|id| self.steam.get(&id).map(|d| (id, d))) {
            return Ok(Some(Launch { store: Store::Steam, file: format!("steam://rungameid/{id}"), args: None, root: dir.clone() }));
        }
        if let Some((name, app)) = ids.epic.as_ref().and_then(|n| self.epic.get(n).map(|a| (n, a))) {
            return Ok(Some(Launch {
                store: Store::Epic,
                file: epic_uri(&app.namespace, &app.item, name),
                args: None,
                root: app.location.clone(),
            }));
        }
        let gog = ids.gog.and_then(|id| self.gog.get(&id).map(|p| (id, p)));
        if let (Some(client), Some((id, path))) = (&self.galaxy, gog) {
            return Ok(Some(Launch {
                store: Store::Gog,
                file: client.display().to_string(),
                args: Some(format!("/command=runGame /gameId={id} /path={}", quoted(&path.display().to_string()))),
                root: Some(path.clone()),
            }));
        }
        if let Some(m) = &ids.microsoft {
            let (name, app) = split_microsoft(m);
            if let Some(pkg) = self.microsoft.get(&name.to_ascii_lowercase()) {
                let app = match app {
                    Some(a) => a.to_string(),
                    None => only_application(&pkg.root)?,
                };
                return Ok(Some(Launch {
                    store: Store::Microsoft,
                    file: format!(r"shell:AppsFolder\{}!{app}", pkg.family),
                    args: None,
                    root: None,
                }));
            }
        }
        let ubisoft = ids.ubisoft.and_then(|id| self.ubisoft.get(&id).map(|d| (id, d)));
        if let (Some(_), Some((id, dir))) = (&self.ubisoft_client, ubisoft) {
            return Ok(Some(Launch { store: Store::Ubisoft, file: ubisoft_uri(id), args: None, root: Some(dir.clone()) }));
        }
        if ubisoft.is_some() {
            return Err("installed from Ubisoft Connect, and Ubisoft Connect itself is not installed".into());
        }
        if gog.is_some() {
            return Err("installed from GOG, and HeadStart starts GOG games through GOG Galaxy, which is not installed".into());
        }
        Ok(None)
    }
}

/// `path` in quotes as Windows splits a command line: the backslashes before the closing quote
/// are doubled, or `D:\` would end `\"` and run the argument on to the end of the line.
fn quoted(path: &str) -> String {
    let bare = path.trim_end_matches('\\');
    format!("\"{bare}{}\"", "\\".repeat(2 * (path.len() - bare.len())))
}

/// The URI Epic's own desktop shortcuts use.
fn epic_uri(namespace: &str, item: &str, app: &str) -> String {
    format!("com.epicgames.launcher://apps/{namespace}%3A{item}%3A{app}?action=launch&silent=true")
}

/// The URI Ubisoft Connect's own desktop and Start menu shortcuts use.
fn ubisoft_uri(id: u32) -> String {
    format!("uplay://launch/{id}/0")
}

/// The one application a package declares, read from its AppxManifest.xml.
fn only_application(root: &Path) -> Result<String, String> {
    let path = root.join("AppxManifest.xml");
    let text = std::fs::read_to_string(&path).map_err(|e| format!("reading {}: {e}", path.display()))?;
    let ids = application_ids(&text);
    match ids.as_slice() {
        [one] => Ok(one.clone()),
        [] => Err(format!("{} declares no application", path.display())),
        many => Err(format!(
            "{} declares {} applications ({}); the profile's microsoft id has to name one as <package>!<application>",
            path.display(),
            many.len(),
            many.join(", ")
        )),
    }
}

/// The Id of every `<Application>` element in an AppX manifest.
fn application_ids(manifest: &str) -> Vec<String> {
    let mut out = Vec::new();
    let mut rest = manifest;
    while let Some(at) = rest.find("<Application") {
        rest = &rest[at + "<Application".len()..];
        if !rest.starts_with(|c: char| c.is_whitespace()) {
            continue;
        }
        let tag = &rest[..rest.find('>').unwrap_or(rest.len())];
        if let Some(id) = attribute(tag, "Id") {
            out.push(id.to_string());
        }
    }
    out
}

fn attribute<'a>(tag: &'a str, name: &str) -> Option<&'a str> {
    let mut rest = tag;
    loop {
        let at = rest.find(name)?;
        let before = rest[..at].chars().last();
        let after = rest[at + name.len()..].trim_start();
        rest = &rest[at + name.len()..];
        if before.is_some_and(char::is_whitespace) {
            if let Some(v) = after.strip_prefix('=') {
                let v = v.trim_start();
                let quote = v.chars().next()?;
                if quote == '"' || quote == '\'' {
                    let v = &v[1..];
                    return v.find(quote).map(|end| &v[..end]);
                }
            }
        }
    }
}

#[cfg_attr(not(windows), allow(dead_code))]
#[derive(Deserialize)]
#[serde(rename_all = "PascalCase")]
struct EpicItem {
    app_name: String,
    catalog_namespace: String,
    catalog_item_id: String,
    #[serde(rename = "bIsIncompleteInstall", default)]
    incomplete: bool,
    #[serde(default)]
    install_location: Option<String>,
}

#[cfg_attr(not(windows), allow(dead_code))]
/// One Epic install manifest (`*.item`): its AppName and how to launch it, or `None` while
/// the install is incomplete.
fn epic_manifest(source: &str, json: &str) -> Result<Option<(String, EpicApp)>, String> {
    let item: EpicItem = serde_json::from_str(json).map_err(|e| format!("{source}: {e}"))?;
    if item.incomplete {
        return Ok(None);
    }
    let location = item.install_location.filter(|l| !l.trim().is_empty()).map(PathBuf::from);
    Ok(Some((item.app_name, EpicApp { namespace: item.catalog_namespace, item: item.catalog_item_id, location })))
}

#[cfg_attr(not(windows), allow(dead_code))]
/// A package full name is `Name_Version_Architecture_ResourceId_PublisherId` (ResourceId
/// may be empty) and its family name is `Name_PublisherId`. Names cannot hold '_'.
fn package_identity(full_name: &str) -> Option<(String, String)> {
    let parts: Vec<&str> = full_name.split('_').collect();
    if parts.len() != 5 || parts[0].is_empty() || parts[4].is_empty() {
        return None;
    }
    Some((parts[0].to_string(), format!("{}_{}", parts[0], parts[4])))
}

/// Starting a game from its own executable around its launcher, as its profile's
/// `[game.no_anticheat]` or `[game.direct_start]` names, in the install a store's records found.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct DirectStart {
    pub exe: PathBuf,
    pub args: Vec<String>,
    pub dir: PathBuf,
    /// The launcher this start goes around, as a file name. Empty for [`start_with`]'s.
    pub skips: String,
    /// The anti-cheat the launcher is ("Easy Anti-Cheat", "BattlEye") for a start from
    /// `[game.no_anticheat]`: the game is told it was started without it
    /// (`guard::STARTED_WITHOUT_ENV`). `None` for a start around a launcher with no anti-cheat.
    pub anticheat: Option<&'static str>,
    /// The Steam app id, handed to the game as Steam itself does (SteamAppId,
    /// SteamGameId) for a game Steam installed.
    pub steam_app: Option<u32>,
}

/// How to start the game `launch` found from its own executable around its launcher, the
/// anti-cheat launcher of `anticheat` when it is given. An error when the store gives no
/// install folder Headstart may start from, or when the install does not hold the
/// executable, the folder, or the launcher the profile says it goes around: then the
/// install is not the one the profile describes.
pub fn direct_start(launch: &Launch, ids: &StoreIds, start: &crate::catalog::ExeStart, anticheat: Option<&'static str>) -> Result<DirectStart, String> {
    let around = match anticheat {
        Some(_) => "without its anti-cheat",
        None => "around its launcher",
    };
    let root = launch.root.as_ref().ok_or_else(|| {
        format!("installed from {}, which gives HeadStart no install folder to start the game {around} from", launch.store.label())
    })?;
    let exe = start.exe_in(root);
    if !exe.is_file() {
        return Err(format!("{} is not there, so the install is not the one the profile describes", exe.display()));
    }
    let skips = start.skips_in(root);
    if !skips.is_file() {
        let launcher = if anticheat.is_some() { "the anti-cheat launcher" } else { "the launcher" };
        return Err(format!("{launcher} {} is not there, so the install is not the one the profile describes", skips.display()));
    }
    let dir = start.dir_in(root);
    if !dir.is_dir() {
        return Err(format!("{} is not a folder, so the install is not the one the profile describes", dir.display()));
    }
    let skips = skips.file_name().expect("checked to be a file").to_string_lossy().into_owned();
    let steam_app = if launch.store == Store::Steam { ids.steam } else { None };
    Ok(DirectStart { exe, args: start.args.clone(), dir, skips, anticheat, steam_app })
}

/// How to start the game `launch` found from its own executable `exe` with `args`, which its store
/// would ask the player for.
pub fn start_with(launch: &Launch, ids: &StoreIds, exe: &str, args: &[String]) -> Result<DirectStart, String> {
    let root = launch.root.as_ref().ok_or_else(|| format!("installed from {}, which gives HeadStart no install folder to start the game from", launch.store.label()))?;
    let path = root.join(exe);
    if !path.is_file() {
        return Err(format!("{} is not there, so the install is not the one the profile describes", path.display()));
    }
    let steam_app = if launch.store == Store::Steam { ids.steam } else { None };
    Ok(DirectStart { exe: path, args: args.to_vec(), dir: root.clone(), skips: String::new(), anticheat: None, steam_app })
}

/// Starts the game as `start` says, with this process as its parent. The child's handle
/// is what tells later that Headstart started it.
pub fn start_direct(start: &DirectStart) -> Result<std::process::Child, crate::Error> {
    let mut c = std::process::Command::new(&start.exe);
    c.args(&start.args).current_dir(&start.dir);
    if let Some(id) = start.steam_app {
        c.env("SteamAppId", id.to_string()).env("SteamGameId", id.to_string());
    }
    if start.anticheat.is_some() {
        c.env(crate::guard::STARTED_WITHOUT_ENV, &start.skips);
    }
    c.spawn().map_err(|e| crate::Error::Io { what: format!("starting {}", start.exe.display()), source: e })
}

#[cfg(target_os = "linux")]
mod linux;
mod steam;
#[cfg(windows)]
mod windows;

#[cfg(target_os = "linux")]
pub use linux::{clients, galaxy_owned, gog_page, is_linux_build, launch, microsoft_families, scan, steam_apps, steam_data, steam_root};
pub use steam::{launch_arguments, steam_app_id, steam_launch_options, steam_library_art, SteamApp, SteamAppId};
#[cfg(windows)]
pub use windows::{clients, galaxy_owned, gog_page, launch, microsoft_families, scan, steam_apps, steam_root, steam_user};

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn reads_an_epic_manifest_and_skips_an_incomplete_install() {
        let item = |incomplete: bool| {
            format!(
                r#"{{"FormatVersion":0,"bIsIncompleteInstall":{incomplete},"AppName":"Parsley","CatalogNamespace":"313f","CatalogItemId":"533f","DisplayName":"Stories Untold"}}"#
            )
        };
        let (name, app) = epic_manifest("x.item", &item(false)).unwrap().unwrap();
        assert_eq!(name, "Parsley");
        assert_eq!(
            epic_uri(&app.namespace, &app.item, &name),
            "com.epicgames.launcher://apps/313f%3A533f%3AParsley?action=launch&silent=true"
        );
        assert_eq!(epic_manifest("x.item", &item(true)).unwrap(), None);
        assert!(epic_manifest("x.item", "{").unwrap_err().starts_with("x.item: "));
    }

    #[test]
    fn a_package_full_name_gives_its_name_and_family() {
        assert_eq!(
            package_identity("Microsoft.MinecraftUWP_1.26.6005.0_x64__8wekyb3d8bbwe"),
            Some(("Microsoft.MinecraftUWP".into(), "Microsoft.MinecraftUWP_8wekyb3d8bbwe".into()))
        );
        assert_eq!(package_identity("Microsoft.MinecraftUWP_8wekyb3d8bbwe"), None);
    }

    #[test]
    fn reads_the_application_ids_of_an_appx_manifest() {
        let one = r#"<Package><Applications>
            <Application Id="Game" Executable="GameLaunchHelper.exe" EntryPoint="Windows.FullTrustApplication">
            <uap:VisualElements DisplayName="x"/></Application></Applications></Package>"#;
        assert_eq!(application_ids(one), vec!["Game".to_string()]);
        let two = r#"<Applications><Application
            EntryPoint="a" Id='One'/><Application Id="Two" /></Applications>"#;
        assert_eq!(application_ids(two), vec!["One".to_string(), "Two".to_string()]);
    }

    fn installs() -> Installs {
        let mut i = Installs::default();
        i.steam.insert(220, Some(PathBuf::from(r"C:\Steam\steamapps\common\Half-Life 2")));
        i.epic.insert("Parsley".into(), EpicApp { namespace: "ns".into(), item: "it".into(), location: Some(PathBuf::from(r"C:\Epic\Parsley")) });
        i.gog.insert(1599916752, PathBuf::from(r"C:\G\Trepang2"));
        i.ubisoft.insert(5266, PathBuf::from(r"C:\Ubisoft\Far Cry 6"));
        i.microsoft.insert(
            "microsoft.minecraftuwp".into(),
            MicrosoftPackage { family: "Microsoft.MinecraftUWP_8wekyb3d8bbwe".into(), root: PathBuf::from(r"C:\nowhere") },
        );
        i
    }

    #[test]
    fn starts_through_the_first_store_that_has_the_game() {
        let mut i = installs();
        let ids = StoreIds { steam: Some(220), gog: Some(1599916752), ..Default::default() };
        let hl2 = i.find(&ids).unwrap().unwrap();
        assert_eq!(hl2.file, "steam://rungameid/220");
        assert_eq!(hl2.root, Some(PathBuf::from(r"C:\Steam\steamapps\common\Half-Life 2")));

        let gog = StoreIds { steam: Some(1164940), gog: Some(1599916752), ..Default::default() };
        assert!(i.find(&gog).unwrap_err().contains("GOG Galaxy, which is not installed"));
        let also_microsoft = StoreIds { microsoft: Some("Microsoft.MinecraftUWP!Game".into()), ..gog.clone() };
        assert_eq!(i.find(&also_microsoft).unwrap().unwrap().store, Store::Microsoft);
        i.galaxy = Some(PathBuf::from(r"C:\Galaxy\GalaxyClient.exe"));
        let l = i.find(&gog).unwrap().unwrap();
        assert_eq!((l.store, l.file.as_str()), (Store::Gog, r"C:\Galaxy\GalaxyClient.exe"));
        assert_eq!(l.args.unwrap(), r#"/command=runGame /gameId=1599916752 /path="C:\G\Trepang2""#);
        i.gog.insert(1599916752, PathBuf::from(r"D:\"));
        assert_eq!(i.find(&gog).unwrap().unwrap().args.unwrap(), r#"/command=runGame /gameId=1599916752 /path="D:\\""#);

        let epic = StoreIds { epic: Some("Parsley".into()), ..Default::default() };
        assert_eq!(i.find(&epic).unwrap().unwrap().store, Store::Epic);
        assert_eq!(i.find(&epic).unwrap().unwrap().root, Some(PathBuf::from(r"C:\Epic\Parsley")));
        assert_eq!(i.find(&StoreIds { steam: Some(400), ..Default::default() }).unwrap(), None);
    }

    #[test]
    fn offers_every_store_the_profile_names_owned_first_then_those_whose_app_is_here() {
        let ids = StoreIds {
            steam: Some(2369390),
            epic: Some("Kestrel".into()),
            gog: Some(1207658924),
            microsoft: Some("Ubisoft.FarCry6".into()),
            ubisoft: Some(5266),
        };
        let clients = Clients { steam: true, epic: false, gog: true, microsoft: true, ubisoft: false };
        let owned: BTreeSet<String> = ["gog_1207658924".to_string(), "uplay_5266".to_string(), "steam_220".to_string()].into();
        let got = offers(&ids, "Far Cry 6: Gold", clients, &owned);
        let order: Vec<_> = got.iter().map(|o| (o.store, o.owned, o.client)).collect();
        assert_eq!(
            order,
            vec![
                (Store::Gog, true, true),
                (Store::Steam, false, true),
                (Store::Microsoft, false, true),
                (Store::Epic, false, false),
                (Store::Ubisoft, false, false),
            ]
        );
        let by = |s: Store| got.iter().find(|o| o.store == s).unwrap();
        assert_eq!(by(Store::Steam).install.as_deref(), Some("steam://install/2369390"));
        assert_eq!(by(Store::Steam).page, Some(Page::Url("https://store.steampowered.com/app/2369390/".into())));
        assert_eq!(by(Store::Gog).install.as_deref(), Some("goggalaxy://openGameView/1207658924"));
        assert_eq!(by(Store::Gog).page, Some(Page::Gog(1207658924)));
        assert_eq!(by(Store::Microsoft).install, None);
        assert_eq!(by(Store::Microsoft).page, Some(Page::Search("ms-windows-store://search/?query=Far%20Cry%206%3A%20Gold".into())));
        // No app, no install link: the shell would have nothing to open it with.
        assert_eq!(by(Store::Ubisoft).install, None);
        assert_eq!(by(Store::Epic).install, None);
        let epic = offers(&StoreIds { epic: Some("Kestrel".into()), ..Default::default() }, "x", Clients { epic: true, ..Default::default() }, &BTreeSet::new());
        assert_eq!(epic[0].install.as_deref(), Some("com.epicgames.launcher://apps/Kestrel?action=install"));
        assert_eq!(epic[0].page, None);
        assert!(offers(&StoreIds::default(), "x", clients, &owned).is_empty());
    }

    #[test]
    fn starts_a_ubisoft_connect_game_through_its_uri_and_only_with_the_client_there() {
        let mut i = installs();
        let fc6 = StoreIds { steam: Some(2369390), ubisoft: Some(5266), ..Default::default() };
        assert!(i.find(&fc6).unwrap_err().contains("Ubisoft Connect itself is not installed"));
        i.ubisoft_client = Some(PathBuf::from(r"C:\Ubisoft\UbisoftConnect.exe"));
        let l = i.find(&fc6).unwrap().unwrap();
        assert_eq!((l.store, l.file.as_str(), l.args), (Store::Ubisoft, "uplay://launch/5266/0", None));
        assert_eq!(l.root, Some(PathBuf::from(r"C:\Ubisoft\Far Cry 6")));
        i.steam.insert(2369390, Some(PathBuf::from(r"D:\Steam\steamapps\common\Far Cry 6")));
        assert_eq!(i.find(&fc6).unwrap().unwrap().store, Store::Steam);
        assert_eq!(i.find(&StoreIds { ubisoft: Some(5059), ..Default::default() }).unwrap(), None);
    }

    // Microsoft Store packages are Windows' alone.
    #[cfg(windows)]
    #[test]
    fn a_microsoft_id_can_name_its_application() {
        let i = installs();
        let ids = StoreIds { microsoft: Some("Microsoft.MinecraftUWP!Game".into()), ..Default::default() };
        assert_eq!(i.find(&ids).unwrap().unwrap().file, r"shell:AppsFolder\Microsoft.MinecraftUWP_8wekyb3d8bbwe!Game");
        assert_eq!(i.find(&ids).unwrap().unwrap().root, None, "a package's executable is not HeadStart's to start");
        let unnamed = StoreIds { microsoft: Some("Microsoft.MinecraftUWP".into()), ..Default::default() };
        assert!(i.find(&unnamed).unwrap_err().contains(r"C:\nowhere\AppxManifest.xml"));
    }

    fn ron_start() -> crate::catalog::ExeStart {
        crate::catalog::ExeStart {
            exe: "ReadyOrNot/Binaries/Win64/ReadyOrNotSteam-Win64-Shipping.exe".into(),
            args: vec!["-dx11".into()],
            dir: None,
            skips: "ReadyOrNot.exe".into(),
            evidence: "e".into(),
            online: Some("o".into()),
        }
    }

    #[test]
    fn a_direct_start_is_built_from_the_install_a_store_found() {
        let root = tempfile::tempdir().unwrap();
        let bin = root.path().join("ReadyOrNot").join("Binaries").join("Win64");
        std::fs::create_dir_all(&bin).unwrap();
        std::fs::write(bin.join("ReadyOrNotSteam-Win64-Shipping.exe"), b"").unwrap();
        let ids = StoreIds { steam: Some(1144200), ..Default::default() };
        let steam = Launch { store: Store::Steam, file: "steam://rungameid/1144200".into(), args: None, root: Some(root.path().into()) };
        let e = direct_start(&steam, &ids, &ron_start(), EAC).unwrap_err();
        assert!(e.contains("ReadyOrNot.exe is not there"), "{e}");
        std::fs::write(root.path().join("ReadyOrNot.exe"), b"").unwrap();
        let d = direct_start(&steam, &ids, &ron_start(), EAC).unwrap();
        assert_eq!(d, DirectStart {
            exe: bin.join("ReadyOrNotSteam-Win64-Shipping.exe"),
            args: vec!["-dx11".into()],
            dir: bin.clone(),
            skips: "ReadyOrNot.exe".into(),
            anticheat: EAC,
            steam_app: Some(1144200),
        });
        let epic = Launch { store: Store::Epic, root: Some(root.path().into()), ..steam.clone() };
        assert_eq!(direct_start(&epic, &ids, &ron_start(), EAC).unwrap().steam_app, None);
        let package = Launch { store: Store::Microsoft, root: None, ..steam.clone() };
        assert!(direct_start(&package, &ids, &ron_start(), EAC).unwrap_err().contains("gives HeadStart no install folder"));
        std::fs::remove_file(bin.join("ReadyOrNotSteam-Win64-Shipping.exe")).unwrap();
        assert!(direct_start(&steam, &ids, &ron_start(), EAC).unwrap_err().contains("is not there"));
    }

    const EAC: Option<&str> = Some("Easy Anti-Cheat");

    #[test]
    fn a_start_around_a_plain_launcher_is_built_from_the_install_and_says_no_anticheat() {
        let root = tempfile::tempdir().unwrap();
        let bin = root.path().join("Binaries").join("Win64");
        std::fs::create_dir_all(&bin).unwrap();
        std::fs::write(bin.join("BorderlandsGOTY.exe"), b"").unwrap();
        let start = crate::catalog::ExeStart {
            exe: "Binaries/Win64/BorderlandsGOTY.exe".into(),
            args: Vec::new(),
            dir: None,
            skips: "Binaries/Win64/Launcher.exe".into(),
            evidence: "e".into(),
            online: None,
        };
        let ids = StoreIds { steam: Some(729040), ..Default::default() };
        let steam = Launch { store: Store::Steam, file: "steam://rungameid/729040".into(), args: None, root: Some(root.path().into()) };
        let e = direct_start(&steam, &ids, &start, None).unwrap_err();
        assert!(e.starts_with("the launcher ") && e.contains("Launcher.exe is not there"), "{e}");
        std::fs::write(bin.join("Launcher.exe"), b"").unwrap();
        assert_eq!(direct_start(&steam, &ids, &start, None).unwrap(), DirectStart {
            exe: bin.join("BorderlandsGOTY.exe"),
            args: Vec::new(),
            dir: bin.clone(),
            skips: "Launcher.exe".into(),
            anticheat: None,
            steam_app: Some(729040),
        });
        let package = Launch { store: Store::Microsoft, root: None, ..steam.clone() };
        assert!(direct_start(&package, &ids, &start, None).unwrap_err().contains("to start the game around its launcher"));
    }

    #[test]
    fn a_start_with_what_the_store_would_ask_for_is_the_games_own_executable() {
        let root = tempfile::tempdir().unwrap();
        let ids = StoreIds { steam: Some(3527290), ..Default::default() };
        let steam = Launch { store: Store::Steam, file: "steam://rungameid/3527290".into(), args: None, root: Some(root.path().into()) };
        let args = vec!["-force-d3d11".to_string()];
        assert!(start_with(&steam, &ids, "PEAK.exe", &args).unwrap_err().contains("PEAK.exe is not there"));
        std::fs::write(root.path().join("PEAK.exe"), b"").unwrap();
        assert_eq!(start_with(&steam, &ids, "PEAK.exe", &args).unwrap(), DirectStart {
            exe: root.path().join("PEAK.exe"),
            args,
            dir: root.path().into(),
            skips: String::new(),
            anticheat: None,
            steam_app: Some(3527290),
        });
    }

    #[test]
    fn refuses_ids_no_store_has() {
        let bad = |ids: StoreIds| ids.check("x.toml").unwrap_err();
        assert!(bad(StoreIds { steam: Some(0), ..Default::default() }).contains("steam must be"));
        assert!(bad(StoreIds { gog: Some(0), ..Default::default() }).contains("gog must be"));
        assert!(bad(StoreIds { epic: Some(" ".into()), ..Default::default() }).contains("epic must be"));
        assert!(bad(StoreIds { microsoft: Some("Microsoft.MinecraftUWP_8wekyb3d8bbwe".into()), ..Default::default() })
            .contains("package identity name"));
        assert!(bad(StoreIds { microsoft: Some("A.B!".into()), ..Default::default() }).contains("package identity name"));
        assert!(bad(StoreIds { ubisoft: Some(0), ..Default::default() }).contains("ubisoft must be"));
        assert_eq!(StoreIds { microsoft: Some("A.B!Game".into()), steam: Some(1), ..Default::default() }.check("x"), Ok(()));
    }
}
