// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Box art for the Games page, served to the page as `boxart://<id>`. A game's art is found by
//! its Steam app id, else its Microsoft Store package name, else its id in GOG's games database.
//! It comes from Headstart's own folder, where the page puts art it downloaded with the player's
//! yes (from Steam, the Microsoft Store or GOG's games database), or from the Steam client's own
//! cache on disk.

use std::borrow::Cow;
use std::collections::BTreeMap;
use std::fmt;
use std::path::{Path, PathBuf};

use headstart_core::{net, stores};
use serde::{de::Error as _, Deserialize, Deserializer, Serialize, Serializer};
use tauri::http::{header, Request, Response, StatusCode};
use tauri::{AppHandle, Emitter};

use crate::settings;

/// Steam's store API, which names each app's art files, and the CDN that serves them. An app's
/// 600 x 900 portrait is its `library_capsule_2x`: `library_600x900_2x.jpg` at the top of the
/// app's folder for older apps, under a hashed folder for newer ones, where the top one is a 404.
const STORE_API_HOST: &str = "api.steampowered.com";
const CDN_HOST: &str = "shared.steamstatic.com";
/// Far above a one-app store item (Roadside Research's runs to about 3 KB).
const MAX_STORE_ITEM_BYTES: u64 = 1 << 20;
/// GOG's games database, which GOG Galaxy reads its library's covers from. It finds a game by its
/// own id or by a store's id for it, and has portrait covers for games Steam has none for.
const GAMESDB_HOST: &str = "gamesdb.gog.com";
const GAMESDB_IMAGE_HOST: &str = "images.gog.com";
/// Far above a game's entry (F.E.A.R.'s runs to about 20 KB).
const MAX_GAMESDB_BYTES: u64 = 1 << 20;
/// The Microsoft Store's product catalog, which finds a product by its package family name.
const CATALOG_HOST: &str = "displaycatalog.mp.microsoft.com";
/// Where the catalog's images are, and the query that makes one a 600 x 900 JPEG like Steam's.
const IMAGE_HOST: &str = "store-images.s-microsoft.com";
const IMAGE_SIZE: &str = "?w=600&h=900&format=jpg";
/// Far above any portrait Steam or the Microsoft Store serves (they run to about 300 KB).
const MAX_ART_BYTES: u64 = 4 << 20;
/// Far above a product's catalog entry (Minecraft's runs to about 100 KB).
const MAX_CATALOG_BYTES: u64 = 8 << 20;
/// Held while box art downloads.
static DOWNLOADING: std::sync::Mutex<()> = std::sync::Mutex::new(());
/// How long one Download box art may take in all; the games not reached by then are listed.
const DOWNLOAD_FOR: std::time::Duration = std::time::Duration::from_secs(120);

/// What finds a game's box art: its Steam app id, else its Microsoft Store package name, else
/// its id in GOG's games database. The page and the settings file hold a Steam app id as a
/// number, a package name as a string and a games database id as `gamesdb:<id>`, a string
/// because the ids run past the integers JavaScript holds exactly.
#[derive(Debug, Clone, PartialEq, Eq, PartialOrd, Ord)]
pub enum ArtId {
    Steam(u32),
    /// A package identity name, as a profile's `microsoft` id names it before any `!`.
    Microsoft(String),
    /// A profile's `gamesdb` id.
    GamesDb(u64),
}

/// How a games database id is written; ':' is in no package name, so it is never taken for one.
const GAMESDB_PREFIX: &str = "gamesdb:";

/// An art id as written, before it is checked.
#[derive(Debug, Clone, PartialEq, Deserialize)]
#[serde(untagged)]
pub enum RawArtId {
    Number(i64),
    Text(String),
}

impl ArtId {
    pub fn new(raw: &RawArtId) -> Result<Self, String> {
        match raw {
            RawArtId::Number(n) => match u32::try_from(*n) {
                Ok(app) if app > 0 => Ok(ArtId::Steam(app)),
                _ => Err(format!("{n}, which is not a Steam app id")),
            },
            RawArtId::Text(text) => match text.strip_prefix(GAMESDB_PREFIX) {
                // Digits only, so the id has one spelling: no sign, no leading zero.
                Some(digits) => match digits.parse::<u64>() {
                    Ok(id) if id > 0 && id.to_string() == digits => Ok(ArtId::GamesDb(id)),
                    _ => Err(format!("{text:?}, which is not an id in GOG's games database")),
                },
                None if stores::is_package_name(text) => Ok(ArtId::Microsoft(text.clone())),
                None => Err(format!("{text:?}, which is not a Microsoft Store package name")),
            },
        }
    }

    /// The id the `boxart` scheme's path holds: a Steam app id, `microsoft-<package name>` or
    /// `gamesdb-<id>`.
    fn from_path(path: &str) -> Option<Self> {
        let raw = if let Some(name) = path.strip_prefix("microsoft-") {
            RawArtId::Text(name.to_string())
        } else if let Some(id) = path.strip_prefix("gamesdb-") {
            RawArtId::Text(format!("{GAMESDB_PREFIX}{id}"))
        } else if !path.is_empty() && path.bytes().all(|b| b.is_ascii_digit()) {
            RawArtId::Number(path.parse().ok()?)
        } else {
            return None;
        };
        ArtId::new(&raw).ok()
    }
}

impl Serialize for ArtId {
    fn serialize<S: Serializer>(&self, s: S) -> Result<S::Ok, S::Error> {
        match self {
            ArtId::Steam(app) => s.serialize_u32(*app),
            ArtId::Microsoft(name) => s.serialize_str(name),
            ArtId::GamesDb(id) => s.serialize_str(&format!("{GAMESDB_PREFIX}{id}")),
        }
    }
}

impl<'de> Deserialize<'de> for ArtId {
    fn deserialize<D: Deserializer<'de>>(d: D) -> Result<Self, D::Error> {
        ArtId::new(&RawArtId::deserialize(d)?).map_err(D::Error::custom)
    }
}

impl fmt::Display for ArtId {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            ArtId::Steam(app) => write!(f, "Steam app {app}"),
            ArtId::Microsoft(name) => write!(f, "Microsoft Store package {name}"),
            ArtId::GamesDb(id) => write!(f, "GOG games database game {id}"),
        }
    }
}

#[derive(Debug, Serialize)]
pub struct BoxArt {
    /// The ids with portrait art, in Steam's cache or downloaded.
    found: Vec<ArtId>,
    /// The ids with no art that Headstart cannot download on this PC: Microsoft Store games that
    /// are not installed, since the store's catalog finds a product only by its installed package.
    unavailable: Vec<ArtId>,
    /// An id whose art could not be looked for, so its game shows its name instead.
    problems: Vec<String>,
}

/// Where Headstart keeps the art it downloaded: `%LocalAppData%\com.cameraunlock.desktop\box-art`.
pub fn folder() -> Result<PathBuf, String> {
    Ok(dirs::data_local_dir().ok_or("Windows gave HeadStart no local app data folder")?.join(settings::BUNDLE_ID).join("box-art"))
}

fn downloaded(folder: &Path, id: &ArtId) -> PathBuf {
    match id {
        ArtId::Steam(app) => folder.join(format!("{app}.jpg")),
        ArtId::Microsoft(name) => folder.join(format!("microsoft-{}.jpg", name.to_ascii_lowercase())),
        ArtId::GamesDb(id) => folder.join(format!("gamesdb-{id}.jpg")),
    }
}

/// The art Headstart downloaded for `id`, if it has.
fn find_downloaded(folder: &Path, id: &ArtId) -> Result<Option<PathBuf>, String> {
    let file = downloaded(folder, id);
    match std::fs::metadata(&file) {
        Ok(_) => Ok(Some(file)),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(None),
        Err(e) => Err(format!("reading {}: {e}", file.display())),
    }
}

/// The art for `id`: one Headstart downloaded first, which for a Steam app replaces the portrait
/// Steam generated from its landscape header; then, for a Steam app, Steam's cached portrait.
fn find(steam: Option<&Path>, folder: &Path, id: &ArtId) -> Result<Option<PathBuf>, String> {
    if let Some(file) = find_downloaded(folder, id)? {
        return Ok(Some(file));
    }
    match (steam, id) {
        (Some(root), ArtId::Steam(app)) => stores::steam_library_art(root, *app),
        _ => Ok(None),
    }
}

/// The installed Microsoft Store packages' family names by lower case identity name, read
/// only when `ids` hold a Microsoft Store game. An error stays with the Microsoft Store games,
/// so Steam's art is still found.
fn families(ids: &[ArtId]) -> Result<BTreeMap<String, String>, String> {
    if !ids.iter().any(|id| matches!(id, ArtId::Microsoft(_))) {
        return Ok(BTreeMap::new());
    }
    stores::microsoft_families().map_err(|e| format!("HeadStart could not read which Microsoft Store games are installed: {e}"))
}

/// Which of `ids` have portrait art, in Steam's cache or downloaded, and which of the rest
/// Headstart cannot download.
#[tauri::command]
pub async fn box_art(ids: Vec<ArtId>) -> Result<BoxArt, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let mut out = BoxArt { found: Vec::new(), unavailable: Vec::new(), problems: Vec::new() };
        let root = stores::steam_root()?;
        let folder = folder()?;
        let families = families(&ids);
        if let Err(e) = &families {
            out.problems.push(e.clone());
        }
        for id in ids {
            match find(root.as_deref(), &folder, &id) {
                Ok(Some(_)) => out.found.push(id),
                Ok(None) => {
                    if let ArtId::Microsoft(name) = &id {
                        if !families.as_ref().is_ok_and(|f| f.contains_key(&name.to_ascii_lowercase())) {
                            out.unavailable.push(id);
                        }
                    }
                }
                Err(e) => out.problems.push(format!("{id}: {e}")),
            }
        }
        Ok(out)
    })
    .await
    .map_err(|e| e.to_string())?
}

#[derive(Debug, Serialize)]
pub struct Downloaded {
    /// The ids whose art Headstart downloaded.
    got: Vec<ArtId>,
    /// One line per id whose art did not download, saying why.
    failed: Vec<String>,
}

/// How far a download has got, sent to the page as `box-art-progress` after each game.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
pub struct Progress {
    /// The games tried or passed over so far.
    done: usize,
    total: usize,
    /// Of those done, the ones whose art did not download.
    failed: usize,
}

/// Downloads a portrait for each of `ids` that Headstart has not downloaded one for yet, one game
/// at a time, into Headstart's folder: from Steam, else GOG's games database, for a Steam app;
/// from the Microsoft Store for a package; from GOG's games database for its id. A Steam app's
/// cached portrait does not stop the download, since the page also asks for the apps whose
/// cached portrait Steam generated. One run at a time, since two would write the same files.
#[tauri::command]
pub async fn download_box_art(app: AppHandle, ids: Vec<ArtId>) -> Result<Downloaded, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let _running = match DOWNLOADING.try_lock() {
            Ok(held) => held,
            Err(std::sync::TryLockError::WouldBlock) => return Err("HeadStart is already downloading box art. Try again once that is done.".into()),
            // A run that panicked left nothing behind the lock to put right: it guards no data.
            Err(std::sync::TryLockError::Poisoned(held)) => held.into_inner(),
        };
        let folder = folder()?;
        std::fs::create_dir_all(&folder).map_err(|e| format!("HeadStart could not make {}: {e}", folder.display()))?;
        let families = families(&ids);
        let mut out = Downloaded { got: Vec::new(), failed: Vec::new() };
        let started = std::time::Instant::now();
        let total = ids.len();
        for (n, id) in ids.into_iter().enumerate() {
            download_one(&folder, &families, started, id, &mut out);
            let progress = Progress { done: n + 1, total, failed: out.failed.len() };
            app.emit("box-art-progress", progress).map_err(|e| {
                format!("HeadStart stopped downloading box art after {} of {total} games, as it could not tell the page how far it had got: {e}", n + 1)
            })?;
        }
        Ok(out)
    })
    .await
    .map_err(|e| e.to_string())?
}

/// Downloads `id`'s portrait unless one is here already or the run is out of time, and records
/// in `out` how it went.
fn download_one(folder: &Path, families: &Result<BTreeMap<String, String>, String>, started: std::time::Instant, id: ArtId, out: &mut Downloaded) {
    if started.elapsed() > DOWNLOAD_FOR {
        out.failed.push(format!("{id}: not tried, as the downloads had taken over {} s", DOWNLOAD_FOR.as_secs()));
        return;
    }
    let fetched = match find_downloaded(folder, &id) {
        // Art downloaded since the page looked needs no download.
        Ok(Some(_)) => return,
        Ok(None) => match &id {
            ArtId::Steam(app) => fetch_steam(folder, *app),
            ArtId::Microsoft(name) => match families.as_ref().map(|f| f.get(&name.to_ascii_lowercase())) {
                Ok(Some(family)) => fetch_microsoft(folder, name, family),
                Ok(None) => Err("not installed from the Microsoft Store on this PC, and the store's catalog finds a game only by its installed package".into()),
                Err(e) => Err(e.clone()),
            },
            ArtId::GamesDb(game) => fetch_gamesdb(folder, &id, &format!("/games/{game}")),
        },
        Err(e) => Err(e),
    };
    match fetched {
        Ok(()) => out.got.push(id),
        Err(e) => out.failed.push(format!("{id}: {e}")),
    }
}

/// Steam's 600 x 900 portrait for `app`, else, when Steam has none, GOG's games database's cover.
fn fetch_steam(folder: &Path, app: u32) -> Result<(), String> {
    // input_json={"ids":[{"appid":<app>}],"context":{"country_code":"US"},"data_request":{"include_assets":true}}
    let path = format!(
        "/IStoreBrowseService/GetItems/v1/?input_json=%7B%22ids%22%3A%5B%7B%22appid%22%3A{app}%7D%5D%2C%22context%22%3A%7B%22country_code%22%3A%22US%22%7D%2C%22data_request%22%3A%7B%22include_assets%22%3Atrue%7D%7D"
    );
    let url = format!("https://{STORE_API_HOST}{path}");
    let answer = net::get(STORE_API_HOST, &path, MAX_STORE_ITEM_BYTES)?;
    if answer.status != 200 {
        return Err(format!("{url} answered {}", answer.status));
    }
    let id = ArtId::Steam(app);
    let gog_release = format!("/platforms/steam/external_releases/{app}");
    let file = match portrait_file(&answer.body).map_err(|e| format!("{url}: {e}"))? {
        Portrait::Steam(file) => file,
        Portrait::None => {
            return fetch_gamesdb(folder, &id, &gog_release)
                .map_err(|e| format!("Steam has no 600 x 900 box art for this game, and GOG's cover did not download: {e}"));
        }
        Portrait::Unlisted(success) => {
            return fetch_gamesdb(folder, &id, &gog_release)
                .map_err(|e| format!("Steam's store does not list this game (success {success}), and GOG's cover did not download: {e}"));
        }
    };
    download_jpeg(CDN_HOST, &format!("/store_item_assets/steam/apps/{app}/{file}"), &downloaded(folder, &id))
}

#[derive(Deserialize)]
struct StoreItems {
    response: StoreResponse,
}

#[derive(Deserialize)]
struct StoreResponse {
    #[serde(default)]
    store_items: Vec<StoreItem>,
}

#[derive(Deserialize)]
struct StoreItem {
    success: u32,
    assets: Option<Assets>,
}

#[derive(Deserialize)]
struct Assets {
    library_capsule: Option<String>,
    library_capsule_2x: Option<String>,
}

/// What a GetItems answer for one app says of its portrait.
#[derive(Debug, PartialEq)]
enum Portrait {
    /// The file of the 600 x 900 portrait, under the app's folder on the CDN.
    Steam(String),
    /// Steam has no portrait of the game's own.
    None,
    /// Steam's store does not list the app (a game taken off sale), with the answer's `success`.
    Unlisted(u32),
}

fn portrait_file(body: &[u8]) -> Result<Portrait, String> {
    let items: StoreItems = serde_json::from_slice(body).map_err(|e| format!("the answer is not a store item list: {e}"))?;
    let item = match items.response.store_items.as_slice() {
        [one] => one,
        other => return Err(format!("Steam's store answered with {} items, not one", other.len())),
    };
    if item.success != 1 {
        return Ok(Portrait::Unlisted(item.success));
    }
    let assets = item.assets.as_ref();
    let file = match (assets.and_then(|a| a.library_capsule_2x.as_deref()), assets.and_then(|a| a.library_capsule.as_deref())) {
        (Some(file), _) => file.to_string(),
        // Sniper Elite V2 Remastered, Red Eclipse and The Outer Worlds: Spacer's Choice name only
        // the 300 x 450 portrait, and the CDN serves the 600 x 900 one beside it.
        (None, Some(small)) if small.ends_with("library_600x900.jpg") => small.replace("library_600x900.jpg", "library_600x900_2x.jpg"),
        // A game with no library art of its own has "portrait.png": the Steam client generates
        // its portrait from the landscape header.
        _ => return Ok(Portrait::None),
    };
    let part_ok = |p: &str| !p.is_empty() && !p.starts_with('.') && p.bytes().all(|b| b.is_ascii_alphanumeric() || b"._-".contains(&b));
    let parts: Vec<&str> = file.split('/').collect();
    if parts.len() > 2 || !parts.iter().all(|p| part_ok(p)) || !file.ends_with(".jpg") {
        return Err(format!("Steam names the portrait {file:?}, not a .jpg in the app's folder"));
    }
    Ok(Portrait::Steam(file))
}

/// Downloads the portrait cover of the game at `path` in GOG's games database as `id`'s art.
/// The covers are near 2:3 but not on it (F.E.A.R.'s is 342 x 482), and the page crops them.
fn fetch_gamesdb(folder: &Path, id: &ArtId, path: &str) -> Result<(), String> {
    let url = format!("https://{GAMESDB_HOST}{path}");
    let answer = net::get(GAMESDB_HOST, path, MAX_GAMESDB_BYTES)?;
    match answer.status {
        200 => {}
        404 => return Err(format!("GOG's games database has no entry for this game ({url} answered 404)")),
        status => return Err(format!("{url} answered {status}")),
    }
    let cover = cover_path(&answer.body).map_err(|e| format!("{url}: {e}"))?;
    download_jpeg(GAMESDB_IMAGE_HOST, &cover, &downloaded(folder, id))
}

/// A games database entry: a release's (`/platforms/...`) holds its game, a game's (`/games/...`)
/// is the game.
#[derive(Deserialize)]
#[serde(untagged)]
enum GamesDbEntry {
    Release { game: GamesDbGame },
    Game(GamesDbGame),
}

#[derive(Deserialize)]
struct GamesDbGame {
    vertical_cover: Option<GamesDbImage>,
}

#[derive(Deserialize)]
struct GamesDbImage {
    url_format: String,
}

/// The path on the image host of the full size JPEG of the vertical cover in a games database
/// answer.
fn cover_path(body: &[u8]) -> Result<String, String> {
    let entry: GamesDbEntry = serde_json::from_slice(body).map_err(|e| format!("the answer is not a games database entry: {e}"))?;
    let (GamesDbEntry::Release { game } | GamesDbEntry::Game(game)) = entry;
    let Some(cover) = game.vertical_cover else {
        return Err("the entry has no portrait cover".into());
    };
    let format = &cover.url_format;
    let path = format
        .strip_prefix("https://")
        .and_then(|u| u.strip_prefix(GAMESDB_IMAGE_HOST))
        .and_then(|p| p.strip_suffix("{formatter}.{ext}?namespace=gamesdb"))
        .filter(|p| p.len() > 1 && p.starts_with('/') && p[1..].bytes().all(|b| b.is_ascii_alphanumeric()));
    match path {
        Some(path) => Ok(format!("{path}.jpg?namespace=gamesdb")),
        None => Err(format!("the entry gives the cover as {format:?}, not an image on {GAMESDB_IMAGE_HOST}")),
    }
}

/// Looks the installed package's product up in the Microsoft Store's catalog and downloads the
/// product's poster at 600 x 900.
fn fetch_microsoft(folder: &Path, name: &str, family: &str) -> Result<(), String> {
    if family.is_empty() || !family.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'.' || b == b'-' || b == b'_') {
        return Err(format!("Windows lists its package family as {family:?}, which is not a package family name"));
    }
    let path =
        format!("/v7.0/products/lookup?alternateId=PackageFamilyName&value={family}&market=US&languages=en-US&fieldsTemplate=details");
    let url = format!("https://{CATALOG_HOST}{path}");
    let answer = net::get(CATALOG_HOST, &path, MAX_CATALOG_BYTES)?;
    if answer.status != 200 {
        return Err(format!("{url} answered {}", answer.status));
    }
    let poster = poster_path(&answer.body).map_err(|e| format!("{url}: {e}"))?;
    download_jpeg(IMAGE_HOST, &format!("{poster}{IMAGE_SIZE}"), &downloaded(folder, &ArtId::Microsoft(name.to_string())))
}

#[derive(Deserialize)]
#[serde(rename_all = "PascalCase")]
struct Catalog {
    products: Vec<Product>,
}

#[derive(Deserialize)]
#[serde(rename_all = "PascalCase")]
struct Product {
    localized_properties: Vec<Listing>,
}

#[derive(Deserialize)]
#[serde(rename_all = "PascalCase")]
struct Listing {
    images: Vec<Image>,
}

#[derive(Deserialize)]
#[serde(rename_all = "PascalCase")]
struct Image {
    image_purpose: String,
    width: u32,
    height: u32,
    uri: String,
}

/// The path on the image host of the 2:3 poster in a catalog lookup's answer.
fn poster_path(body: &[u8]) -> Result<String, String> {
    let catalog: Catalog = serde_json::from_slice(body).map_err(|e| format!("the answer is not a catalog entry: {e}"))?;
    let product = match catalog.products.as_slice() {
        [] => return Err("the Microsoft Store lists no product for this package".into()),
        [one] => one,
        more => return Err(format!("the Microsoft Store lists {} products for this package, not one", more.len())),
    };
    let Some(listing) = product.localized_properties.first() else {
        return Err("the product has no store listing".into());
    };
    let Some(poster) = listing.images.iter().find(|i| i.image_purpose == "Poster") else {
        return Err("the Microsoft Store has no poster for this game".into());
    };
    if poster.width == 0 || u64::from(poster.width) * 3 != u64::from(poster.height) * 2 {
        return Err(format!("the Microsoft Store's poster is {} x {}, not a 2:3 portrait", poster.width, poster.height));
    }
    match poster.uri.strip_prefix("//").and_then(|u| u.strip_prefix(IMAGE_HOST)) {
        Some(path) if path.starts_with("/image/") && !path.contains(['?', '#']) => Ok(path.to_string()),
        _ => Err(format!("the poster is at {:?}, not an image on {IMAGE_HOST}", poster.uri)),
    }
}

/// Downloads the JPEG at `path` on `host` and keeps it as `file`.
fn download_jpeg(host: &str, path: &str, file: &Path) -> Result<(), String> {
    let url = format!("https://{host}{path}");
    let answer = net::get(host, path, MAX_ART_BYTES)?;
    if answer.status != 200 {
        return Err(format!("{url} answered {}", answer.status));
    }
    check_jpeg(&answer.content_type, &answer.body).map_err(|e| format!("{url} {e}"))?;
    keep(file, &answer.body)
}

/// Writes downloaded art to `file` whole, or leaves no file.
fn keep(file: &Path, body: &[u8]) -> Result<(), String> {
    let part = file.with_extension("jpg.part");
    let kept = std::fs::write(&part, body)
        .map_err(|e| format!("writing {}: {e}", part.display()))
        .and_then(|()| std::fs::rename(&part, file).map_err(|e| format!("renaming {} to {}: {e}", part.display(), file.display())));
    if kept.is_err() {
        // What was written is not art; a missing file is what remains either way.
        let _ = std::fs::remove_file(&part);
    }
    kept
}

/// A body Headstart keeps as art: a whole JPEG, as Steam's CDN and the Microsoft Store serve them.
fn check_jpeg(content_type: &str, body: &[u8]) -> Result<(), String> {
    if !content_type.eq_ignore_ascii_case("image/jpeg") {
        return Err(format!("sent {content_type:?}, not a JPEG"));
    }
    if !body.starts_with(&[0xFF, 0xD8, 0xFF]) {
        return Err(format!("sent {} bytes that are not a JPEG", body.len()));
    }
    if !body.ends_with(&[0xFF, 0xD9]) {
        return Err(format!("sent {} bytes of a JPEG with no end", body.len()));
    }
    Ok(())
}

/// The `boxart` scheme's answer: the art for the id in the path, 400 for a path that is no id,
/// 404 when there is none, and 500 with the reason when it could not be read.
pub fn serve(request: &Request<Vec<u8>>) -> Response<Cow<'static, [u8]>> {
    let path = request.uri().path().trim_start_matches('/');
    let (status, kind, body) = match ArtId::from_path(path) {
        None => (
            StatusCode::BAD_REQUEST,
            "text/plain",
            format!("{path:?} is neither a Steam app id, microsoft-<package name> nor gamesdb-<id>").into_bytes(),
        ),
        Some(id) => match art(&id) {
            Ok(Some(bytes)) => (StatusCode::OK, "image/jpeg", bytes),
            Ok(None) => (StatusCode::NOT_FOUND, "text/plain", b"No box art for this game is on this PC".to_vec()),
            Err(e) => {
                eprintln!("headstart: box art for {id}: {e}");
                (StatusCode::INTERNAL_SERVER_ERROR, "text/plain", e.into_bytes())
            }
        },
    };
    Response::builder()
        .status(status)
        .header(header::CONTENT_TYPE, kind)
        // The page reads the art's pixels to spot Steam's generated portraits, which a
        // canvas allows only for an image served with CORS.
        .header(header::ACCESS_CONTROL_ALLOW_ORIGIN, "*")
        .body(Cow::Owned(body))
        .expect("a response from a status, a content type and a body")
}

fn art(id: &ArtId) -> Result<Option<Vec<u8>>, String> {
    let Some(file) = find(stores::steam_root()?.as_deref(), &folder()?, id)? else { return Ok(None) };
    std::fs::read(&file).map(Some).map_err(|e| format!("reading {}: {e}", file.display()))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_path_that_is_no_art_id_is_refused_before_any_file_is_read() {
        for path in [
            "/abc", "/..%2F..%2Fx", "/1/../2", "/-1", "/", "/0", "/microsoft-", "/microsoft-..%2Fx", "/microsoft-a/b", "/Microsoft-A.B",
            "/gamesdb-", "/gamesdb-0", "/gamesdb-01", "/gamesdb-+1", "/gamesdb-1a", "/gamesdb-..%2Fx", "/gamesdb-18446744073709551616",
        ] {
            let r = serve(&Request::builder().uri(format!("http://boxart.localhost{path}")).body(Vec::new()).unwrap());
            assert_eq!(r.status(), StatusCode::BAD_REQUEST, "{path}");
            assert_eq!(r.headers()[header::ACCESS_CONTROL_ALLOW_ORIGIN], "*");
        }
    }

    #[test]
    fn an_art_id_is_a_steam_app_id_a_package_name_or_a_games_database_id_from_the_page_the_settings_or_a_path() {
        let ids: Vec<ArtId> = serde_json::from_str(r#"[620, "Microsoft.MinecraftUWP", "gamesdb:55958606455284348"]"#).unwrap();
        assert_eq!(ids, vec![ArtId::Steam(620), ArtId::Microsoft("Microsoft.MinecraftUWP".into()), ArtId::GamesDb(55958606455284348)]);
        assert_eq!(serde_json::to_string(&ids).unwrap(), r#"[620,"Microsoft.MinecraftUWP","gamesdb:55958606455284348"]"#);
        for bad in ["gamesdb:", "gamesdb:0", "gamesdb:01", "gamesdb:+1", "gamesdb:-1", "gamesdb:1a"] {
            assert!(serde_json::from_str::<ArtId>(&format!("{bad:?}")).unwrap_err().to_string().contains("not an id in GOG's games database"), "{bad}");
        }
        assert_eq!(ArtId::from_path("gamesdb-55958606455284348"), Some(ArtId::GamesDb(55958606455284348)));
        assert_eq!(ArtId::GamesDb(7).to_string(), "GOG games database game 7");
        assert!(serde_json::from_str::<ArtId>("0").unwrap_err().to_string().contains("0, which is not a Steam app id"));
        assert!(serde_json::from_str::<ArtId>("4294967296").is_err());
        assert!(serde_json::from_str::<ArtId>(r#""A_B""#).unwrap_err().to_string().contains("not a Microsoft Store package name"));
        assert!(serde_json::from_str::<ArtId>(r#""A.B!Game""#).is_err());
        assert_eq!(ArtId::from_path("620"), Some(ArtId::Steam(620)));
        assert_eq!(ArtId::from_path("microsoft-Microsoft.MinecraftUWP"), Some(ArtId::Microsoft("Microsoft.MinecraftUWP".into())));
        assert_eq!(ArtId::Microsoft("A.B".into()).to_string(), "Microsoft Store package A.B");
    }

    #[test]
    fn downloaded_art_is_found_before_steam_s_cache_and_only_a_jpeg_is_kept() {
        let steam = std::env::temp_dir().join(format!("headstart-art-steam-{}", std::process::id()));
        let folder = std::env::temp_dir().join(format!("headstart-art-own-{}", std::process::id()));
        let cached = steam.join("appcache").join("librarycache").join("620");
        std::fs::create_dir_all(&cached).unwrap();
        std::fs::create_dir_all(&folder).unwrap();
        std::fs::write(cached.join("library_600x900.jpg"), b"steam").unwrap();
        let fear = steam.join("appcache").join("librarycache").join("21090");
        std::fs::create_dir_all(&fear).unwrap();
        std::fs::write(fear.join("library_600x900.jpg"), b"generated").unwrap();
        let (portal, indiana, minecraft, votv) = (
            ArtId::Steam(620),
            ArtId::Steam(2677660),
            ArtId::Microsoft("Microsoft.MinecraftUWP".into()),
            ArtId::GamesDb(55958606455284348),
        );
        std::fs::write(downloaded(&folder, &ArtId::Steam(21090)), b"gog").unwrap();
        std::fs::write(downloaded(&folder, &indiana), b"own").unwrap();
        std::fs::write(folder.join("microsoft-microsoft.minecraftuwp.jpg"), b"own").unwrap();
        std::fs::write(folder.join("gamesdb-55958606455284348.jpg"), b"gog").unwrap();
        assert_eq!(find(Some(&steam), &folder, &portal).unwrap(), Some(cached.join("library_600x900.jpg")));
        // A cover downloaded for a game whose cached portrait Steam generated is the one shown.
        assert_eq!(find(Some(&steam), &folder, &ArtId::Steam(21090)).unwrap(), Some(downloaded(&folder, &ArtId::Steam(21090))));
        assert_eq!(find_downloaded(&folder, &portal).unwrap(), None);
        assert_eq!(find(Some(&steam), &folder, &votv).unwrap(), Some(folder.join("gamesdb-55958606455284348.jpg")));
        assert_eq!(find(Some(&steam), &folder, &ArtId::GamesDb(1)).unwrap(), None);
        assert_eq!(find(Some(&steam), &folder, &indiana).unwrap(), Some(downloaded(&folder, &indiana)));
        assert_eq!(find(None, &folder, &indiana).unwrap(), Some(downloaded(&folder, &indiana)));
        assert_eq!(find(Some(&steam), &folder, &ArtId::Steam(1)).unwrap(), None);
        assert_eq!(find(Some(&steam), &folder, &minecraft).unwrap(), Some(folder.join("microsoft-microsoft.minecraftuwp.jpg")));
        assert_eq!(find(Some(&steam), &folder, &ArtId::Microsoft("Microsoft.4297127D64EC6".into())).unwrap(), None);
        std::fs::remove_dir_all(&steam).unwrap();
        std::fs::remove_dir_all(&folder).unwrap();

        assert!(check_jpeg("image/jpeg", &[0xFF, 0xD8, 0xFF, 0xE0, 0xFF, 0xD9]).is_ok());
        assert_eq!(check_jpeg("text/html", b"<html>").unwrap_err(), "sent \"text/html\", not a JPEG");
        assert_eq!(check_jpeg("image/jpeg", b"<html>").unwrap_err(), "sent 6 bytes that are not a JPEG");
        assert_eq!(check_jpeg("image/jpeg", &[0xFF, 0xD8, 0xFF, 0xE0, 0x00]).unwrap_err(), "sent 5 bytes of a JPEG with no end");
    }

    fn catalog(images: &str) -> Vec<u8> {
        format!(r#"{{"Products":[{{"ProductId":"9X","LocalizedProperties":[{{"ProductTitle":"T","Images":[{images}]}}]}}]}}"#).into_bytes()
    }

    #[test]
    fn the_catalog_s_one_2_by_3_poster_on_the_image_host_is_taken() {
        let logo = r#"{"ImagePurpose":"Logo","Width":300,"Height":300,"Uri":"//store-images.s-microsoft.com/image/apps.1.logo"}"#;
        let poster = r#"{"ImagePurpose":"Poster","Width":720,"Height":1080,"Uri":"//store-images.s-microsoft.com/image/apps.2.poster"}"#;
        assert_eq!(poster_path(&catalog(&format!("{logo},{poster}"))).unwrap(), "/image/apps.2.poster");
        assert_eq!(poster_path(&catalog(logo)).unwrap_err(), "the Microsoft Store has no poster for this game");
        let wide = r#"{"ImagePurpose":"Poster","Width":1080,"Height":720,"Uri":"//store-images.s-microsoft.com/image/x"}"#;
        assert!(poster_path(&catalog(wide)).unwrap_err().contains("1080 x 720, not a 2:3 portrait"));
        let empty = r#"{"ImagePurpose":"Poster","Width":0,"Height":0,"Uri":"//store-images.s-microsoft.com/image/x"}"#;
        assert!(poster_path(&catalog(empty)).unwrap_err().contains("0 x 0, not a 2:3 portrait"));
        for uri in ["//elsewhere.example/image/x", "//store-images.s-microsoft.com.example/image/x", "//store-images.s-microsoft.com/image/x?w=1", "https://store-images.s-microsoft.com/image/x"] {
            let other = format!(r#"{{"ImagePurpose":"Poster","Width":720,"Height":1080,"Uri":"{uri}"}}"#);
            assert!(poster_path(&catalog(&other)).unwrap_err().contains("not an image on store-images.s-microsoft.com"), "{uri}");
        }
        assert_eq!(poster_path(br#"{"Products":[]}"#).unwrap_err(), "the Microsoft Store lists no product for this package");
        assert!(poster_path(b"<html>").unwrap_err().starts_with("the answer is not a catalog entry"));
    }

    /// A JPEG's width and height, from its first start-of-frame segment.
    fn jpeg_size(jpeg: &[u8]) -> (u16, u16) {
        let mut at = 2;
        loop {
            assert_eq!(jpeg[at], 0xFF, "a segment starts at {at}");
            let marker = jpeg[at + 1];
            let length = usize::from(u16::from_be_bytes([jpeg[at + 2], jpeg[at + 3]]));
            if (0xC0..=0xCF).contains(&marker) && ![0xC4, 0xC8, 0xCC].contains(&marker) {
                let height = u16::from_be_bytes([jpeg[at + 5], jpeg[at + 6]]);
                let width = u16::from_be_bytes([jpeg[at + 7], jpeg[at + 8]]);
                return (width, height);
            }
            at += 2 + length;
        }
    }

    fn store_items(assets: &str) -> Vec<u8> {
        format!(r#"{{"response":{{"store_items":[{{"item_type":0,"id":3643170,"success":1,"assets":{{{assets}}}}}]}}}}"#).into_bytes()
    }

    #[test]
    fn the_store_s_library_capsule_2x_is_the_portrait_at_the_top_or_under_a_hashed_folder() {
        let file = |assets: &str| portrait_file(&store_items(assets)).unwrap();
        let steam = |f: &str| Portrait::Steam(f.to_string());
        assert_eq!(file(r#""library_capsule_2x":"library_600x900_2x.jpg""#), steam("library_600x900_2x.jpg"));
        let hashed = r#""library_capsule":"57308c86ef4c737e1524f68bae196cccfae011d4/library_capsule.jpg","library_capsule_2x":"57308c86ef4c737e1524f68bae196cccfae011d4/library_capsule_2x.jpg""#;
        assert_eq!(file(hashed), steam("57308c86ef4c737e1524f68bae196cccfae011d4/library_capsule_2x.jpg"));
        // Sniper Elite V2 Remastered's names only the 300 x 450 portrait.
        assert_eq!(file(r#""library_capsule":"library_600x900.jpg""#), steam("library_600x900_2x.jpg"));
        // F.E.A.R.'s: Steam has no library art of the game's own.
        assert_eq!(file(r#""library_capsule":"portrait.png""#), Portrait::None);
        assert_eq!(file(""), Portrait::None);
        for file in ["../x.jpg", "a/b/c.jpg", "/x.jpg", "x.png", "x.jpg?t=1", "a/.jpg", "a//b.jpg", "a\\\\b.jpg"] {
            let named = format!(r#""library_capsule_2x":"{file}""#);
            assert!(portrait_file(&store_items(&named)).unwrap_err().contains("not a .jpg in the app's folder"), "{file}");
        }
        // Deus Ex: Human Revolution's first release, taken off sale.
        assert_eq!(portrait_file(br#"{"response":{"store_items":[{"id":28050,"success":15}]}}"#).unwrap(), Portrait::Unlisted(15));
        assert_eq!(portrait_file(br#"{"response":{}}"#).unwrap_err(), "Steam's store answered with 0 items, not one");
        assert!(portrait_file(b"<html>").unwrap_err().starts_with("the answer is not a store item list"));
    }

    fn release(cover: &str) -> Vec<u8> {
        format!(r#"{{"id":"1","game":{{"id":"2","title":{{"*":"F.E.A.R."}},"vertical_cover":{cover}}}}}"#).into_bytes()
    }

    #[test]
    fn the_games_database_s_vertical_cover_on_its_image_host_is_taken() {
        let hash = "8c87160efa65955a4a5eaf06eb22902b9bf43baf9f9c16df356a8091a42e7f1f";
        let cover = format!(r#"{{"url_format":"https://images.gog.com/{hash}{{formatter}}.{{ext}}?namespace=gamesdb"}}"#);
        assert_eq!(cover_path(&release(&cover)).unwrap(), format!("/{hash}.jpg?namespace=gamesdb"));
        // A game's own entry, from /games/<id>, has no "game" around it.
        let game = format!(r#"{{"id":"55958606455284348","vertical_cover":{cover}}}"#);
        assert_eq!(cover_path(game.as_bytes()).unwrap(), format!("/{hash}.jpg?namespace=gamesdb"));
        assert_eq!(cover_path(&release("null")).unwrap_err(), "the entry has no portrait cover");
        for format in [
            "https://elsewhere.example/x{formatter}.{ext}?namespace=gamesdb",
            "https://images.gog.com.example/x{formatter}.{ext}?namespace=gamesdb",
            "http://images.gog.com/x{formatter}.{ext}?namespace=gamesdb",
            "https://images.gog.com/x{formatter}.{ext}",
            "https://images.gog.com/../x{formatter}.{ext}?namespace=gamesdb",
            "https://images.gog.com/{formatter}.{ext}?namespace=gamesdb",
        ] {
            let other = format!(r#"{{"url_format":"{format}"}}"#);
            assert!(cover_path(&release(&other)).unwrap_err().contains("not an image on images.gog.com"), "{format}");
        }
        assert!(cover_path(b"<html>").unwrap_err().starts_with("the answer is not a games database entry"));
    }

    #[test]
    #[ignore = "downloads from Steam's store API and CDN"]
    fn steam_gives_a_600_by_900_portrait_at_the_top_or_hashed_and_says_when_it_has_none() {
        let folder = std::env::temp_dir().join(format!("headstart-art-cdn-{}", std::process::id()));
        std::fs::create_dir_all(&folder).unwrap();
        // Indiana Jones and the Great Circle's portrait is at the top of its folder, Roadside
        // Research's under a hashed one.
        for app in [2677660, 3643170] {
            fetch_steam(&folder, app).unwrap();
            let jpeg = std::fs::read(downloaded(&folder, &ArtId::Steam(app))).unwrap();
            assert_eq!(jpeg_size(&jpeg), (600, 900), "{app}");
        }
        // Sniper Elite V2 Remastered's store item names only the 300 x 450 portrait.
        fetch_steam(&folder, 728740).unwrap();
        assert_eq!(jpeg_size(&std::fs::read(downloaded(&folder, &ArtId::Steam(728740))).unwrap()), (600, 900));
        // F.E.A.R. has no library art on Steam, so its cover comes from GOG's games database.
        fetch_steam(&folder, 21090).unwrap();
        let (w, h) = jpeg_size(&std::fs::read(downloaded(&folder, &ArtId::Steam(21090))).unwrap());
        assert!(h > w, "F.E.A.R.'s cover is {w} x {h}");
        // Voices of the Void, by its own id in the games database.
        let votv = ArtId::GamesDb(55958606455284348);
        fetch_gamesdb(&folder, &votv, "/games/55958606455284348").unwrap();
        let (w, h) = jpeg_size(&std::fs::read(downloaded(&folder, &votv)).unwrap());
        assert!(h > w, "Voices of the Void's cover is {w} x {h}");
        assert!(fetch_gamesdb(&folder, &votv, "/games/1").unwrap_err().contains("GOG's games database has no entry for this game"));
        // Deus Ex: Human Revolution's first release is off sale on Steam; GOG's games database
        // still has its cover.
        fetch_steam(&folder, 28050).unwrap();
        // App 1 is no game.
        assert!(fetch_steam(&folder, 1).unwrap_err().contains("does not list this game"));
        std::fs::remove_dir_all(&folder).unwrap();
    }

    #[test]
    #[ignore = "downloads from the Microsoft Store"]
    fn the_microsoft_store_gives_both_minecrafts_a_600_by_900_poster() {
        let folder = std::env::temp_dir().join(format!("headstart-art-ms-{}", std::process::id()));
        std::fs::create_dir_all(&folder).unwrap();
        for (name, family) in [
            ("Microsoft.MinecraftUWP", "Microsoft.MinecraftUWP_8wekyb3d8bbwe"),
            ("Microsoft.4297127D64EC6", "Microsoft.4297127D64EC6_8wekyb3d8bbwe"),
        ] {
            fetch_microsoft(&folder, name, family).unwrap();
            let jpeg = std::fs::read(downloaded(&folder, &ArtId::Microsoft(name.into()))).unwrap();
            assert_eq!(jpeg_size(&jpeg), (600, 900), "{name}");
        }
        assert!(fetch_microsoft(&folder, "No.Such", "No.Such_0000000000000").unwrap_err().contains("lists no product"));
        std::fs::remove_dir_all(&folder).unwrap();
    }

    #[test]
    fn an_app_steam_has_no_art_for_is_not_found_and_still_carries_cors() {
        // App 1 is no game, so no Steam cache holds art for it, and without Steam there is none.
        let r = serve(&Request::builder().uri("http://boxart.localhost/1").body(Vec::new()).unwrap());
        assert_eq!(r.status(), StatusCode::NOT_FOUND);
        assert_eq!(r.headers()[header::ACCESS_CONTROL_ALLOW_ORIGIN], "*");
    }
}
