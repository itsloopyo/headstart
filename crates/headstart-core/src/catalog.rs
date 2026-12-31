// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The games Headstart supports, for showing to the user: every game a backend ships a
//! profile for in `backend/<name>/profiles/*.toml`, and the wider rules in its manifest
//! that claim games it has no profile for.

use std::path::{Path, PathBuf};

use serde::{Deserialize, Serialize};

use crate::manifest::{glob, Backend, Backends, PackageSeen};
use crate::stores::StoreIds;
use crate::Error;

mod declaration;
mod exe_start;

use declaration::excuse_error;
pub use declaration::{
    headstart_excuse, parse_crosshair, parse_culling, parse_local_players, parse_weapon, CrosshairDeclaration, CullingDeclaration,
    LocalPlayersDeclaration, WeaponDeclaration,
};
use exe_start::Around;
pub use exe_start::ExeStart;

pub(crate) const PROFILES_DIR: &str = "profiles";

#[derive(Debug, Deserialize)]
struct ProfileFile {
    game: Option<ProfileGame>,
    java: Option<ProfileJava>,
    /// Read only to see whether the profile places the game's crosshair; the keys are the
    /// backend's.
    reticle: Option<toml::Table>,
    absent: Option<toml::Table>,
    /// Read only to see whether the profile says when the sights are up; the keys are the
    /// backend's.
    ads: Option<toml::Value>,
    /// `[weapon]` and `[weapon_pass]`, read only to see whether the backend corrects the held gun;
    /// the keys are the backend's.
    weapon: Option<toml::Value>,
    weapon_pass: Option<toml::Value>,
    stereo: Option<ProfileStereo>,
    /// The Cathode backend's camera modifier, whose `aiming` values are the sights up.
    #[cfg(test)]
    modifier: Option<toml::Table>,
    /// `[[module]]`s, for the ones that are the game's aim test (AIM_MODULES).
    #[cfg(test)]
    module: Option<Vec<toml::Table>>,
}

/// The keys Headstart reads; `rest` holds every other, so that one no backend reads either
/// (`BACKEND_GAME_KEYS`) fails here, before Headstart decides anything from the profile.
#[derive(Debug, Deserialize)]
struct ProfileGame {
    name: Option<String>,
    exe: Option<String>,
    #[serde(default)]
    also_exe: Vec<String>,
    #[serde(rename = "mod")]
    mod_: Option<String>,
    #[serde(default)]
    also_mod: Vec<String>,
    #[serde(default)]
    files: Vec<String>,
    product: Option<String>,
    anticheat: Option<Vec<String>>,
    no_anticheat: Option<ExeStart>,
    direct_start: Option<ExeStart>,
    /// `[game] crosshair`: for a profile with no `[reticle]`, what becomes of the game's
    /// crosshair (see [`CrosshairDeclaration`]).
    crosshair: Option<String>,
    /// `[game] culling`: how the head-turned view is kept from being culled (see
    /// [`CullingDeclaration`]).
    culling: Option<String>,
    /// `[game] weapon`: how the held gun and arms are drawn (see [`WeaponDeclaration`]).
    weapon: Option<String>,
    /// `[game] prerelease`: what is still wrong with the profile.
    prerelease: Option<String>,
    /// `[game] online_warning`: why playing the game online with Headstart in it can get the
    /// player banned, citing the evidence.
    online_warning: Option<String>,
    /// `[game] online_advice`: see [`OnlineWarning::advice`].
    online_advice: Option<String>,
    /// `[game] online_mode`: see [`OnlineWarning::LeaveOff`].
    online_mode: Option<String>,
    /// `[game] local_players`: how the game draws the players on one PC (see
    /// [`LocalPlayersDeclaration`]).
    local_players: Option<String>,
    /// `[game] seated`: see [`CatalogGame::seated`].
    #[serde(default)]
    seated: bool,
    /// `[game] seen_in`: see [`CatalogGame::seen_in`].
    #[serde(default)]
    seen_in: Vec<SeenIn>,
    /// `[game] stereo_args`: see [`CatalogGame::stereo_args`].
    stereo_args: Option<Vec<String>>,
    steam_flat_option: Option<u32>,
    /// `[game] gamesdb`: the game's id in GOG's games database (gamesdb.gog.com), which finds
    /// its box art when no store id does.
    gamesdb: Option<u64>,
    #[serde(flatten)]
    stores: StoreIds,
    #[serde(flatten)]
    rest: std::collections::BTreeMap<String, toml::Value>,
}

/// The `[game]` keys a backend reads and Headstart does not: `engine` (native/common/src/
/// profile_shared.cpp ReadGame, native/re/src/profile.cpp ReadGame and the Unity backend's
/// Profile.Parse.cs ParseGame) and `pdb_dirs` (native/pdb/src/profile.cpp).
const BACKEND_GAME_KEYS: &[&str] = &["engine", "pdb_dirs"];

/// What the app reads of `[stereo]`: how the backend draws the game in 3D. The backend reads the rest, and refuses a key it
/// does not know.
#[derive(Debug, Deserialize)]
struct ProfileStereo {
    /// Why the game is not drawn in 3D.
    off: Option<String>,
    /// How far from the eye the screen sits, in metres.
    screen_m: Option<f64>,
}

/// A way of showing a game besides flat on a monitor.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Deserialize, Serialize)]
pub enum SeenIn {
    #[serde(rename = "3d")]
    Stereo,
    /// The player inside the game, with a VR headset on.
    #[serde(rename = "vr")]
    Vr,
}

#[derive(Debug, Deserialize)]
struct ProfileJava {
    main: OneOrMany,
}

#[derive(Debug, Deserialize)]
#[serde(untagged)]
enum OneOrMany {
    One(String),
    Many(Vec<String>),
}

fn id_as_string<S: serde::Serializer>(id: &Option<u64>, s: S) -> Result<S::Ok, S::Error> {
    match id {
        Some(id) => s.serialize_str(&id.to_string()),
        None => s.serialize_none(),
    }
}

#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize)]
pub struct CatalogGame {
    pub name: String,
    /// Executable names the profile is for. Empty when the profile picks its game some
    /// other way (a Source mod folder).
    pub exes: Vec<String>,
    /// For a game on the Java backend, what the Java launcher runs for it (`[java] main`),
    /// since its executable is java.exe or javaw.exe whatever the game.
    pub java_mains: Vec<String>,
    /// For a Source game, the mod folders it runs from (`[game] mod`, `also_mod`).
    pub mods: Vec<String>,
    /// Files beside the executable that tell this game from another with the same one.
    pub files: Vec<String>,
    /// The executable's version-info product name, when the profile needs it to tell
    /// two games with one executable apart.
    pub product: Option<String>,
    /// Where the game is sold, for finding an install to start.
    pub stores: StoreIds,
    /// `[game] gamesdb`, as a string: the ids run past the integers JavaScript holds exactly.
    #[serde(serialize_with = "id_as_string")]
    pub gamesdb: Option<u64>,
    /// "Easy Anti-Cheat" or "BattlEye" when `[game] anticheat` names `eac` or `battleye`.
    /// Headstart never loads a backend into such a game, and the backends refuse it too
    /// (native/common/src/profile_shared.h RefusedAntiCheat). The other names are the
    /// backends' to read.
    pub refused_anticheat: Option<&'static str>,
    /// "PunkBuster" when `[game] anticheat` names `punkbuster`: Headstart loads into the game
    /// only when the player turns it on by hand and accepts a warning first, every time.
    /// Auto head tracking never loads into it; Play does only once the player accepts the warning.
    pub manual_anticheat: Option<&'static str>,
    /// How the game starts without its anti-cheat launcher (`[game.no_anticheat]`), for a
    /// game whose `refused_anticheat` is set.
    pub no_anticheat: Option<ExeStart>,
    /// How Play starts the game from its own executable around a launcher that does not start
    /// on the player's PC (`[game.direct_start]`), for a game with no Easy Anti-Cheat or BattlEye.
    pub direct_start: Option<ExeStart>,
    /// `[game] prerelease`: what is still wrong with the profile. A release build of Headstart
    /// parks such a game (`profiled::parked`); a development build shows it as any other.
    pub prerelease: Option<String>,
    /// `[game] online_warning` or `online_mode`: what the player is told about playing the game
    /// online with Headstart in it. Before Headstart first loads into a process of the game it
    /// tells the player, in a window in front of the game, and loads only on OK. It is asked only
    /// once the anti-cheat checks have let the game through.
    #[serde(skip)]
    pub online_warning: Option<OnlineWarning>,
    /// The profile has `[stereo] off`: the backend does not draw this game in 3D.
    #[serde(skip)]
    pub stereo_off: bool,
    /// `[game] seated`: the player is in a driver's or pilot's seat for the whole of the game, whose camera is at the
    /// height the seat has. The height a player sets for VR is not for it.
    #[serde(skip)]
    pub seated: bool,
    /// `[game] seen_in`: what the game has been seen working in, in play. With 3D or VR on, the
    /// Games page lists only the games that have it.
    pub seen_in: Vec<SeenIn>,
    /// `[game] stereo_args`: what Play starts the game's executable with while 3D or VR is on, for a
    /// game that asks the player at its start what to draw with, and can be started with a renderer
    /// the backend has no second eye for.
    #[serde(skip)]
    pub stereo_args: Option<Vec<String>>,
    /// Steam launch option that leaves the headset to HeadStart when the game also has native VR.
    #[serde(skip)]
    pub steam_flat_option: Option<u32>,
    /// The id of the catalog package that is this game's head tracking, for a game Headstart's
    /// catalog lists rather than a profile. Such a game has no profile file and no settings
    /// Headstart edits: the package keeps its own.
    pub package: Option<String>,
    /// The game stands for its package's dev build, which a development build of Headstart
    /// lists beside the game itself. No running process is ever taken for it: one Play starts
    /// from it is the game, loaded with the dev build.
    pub dev_build: bool,
    /// The profile's file. A backend takes `<exe stem>.toml` for a game whatever
    /// executables it names.
    #[serde(skip)]
    pub path: PathBuf,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct CatalogBackend {
    pub name: String,
    pub label: String,
    pub games: Vec<CatalogGame>,
    /// Labels of the manifest's `[[game]]` rules that claim more than the profiled games.
    pub others: Vec<String>,
    /// What HeadStart says of the packages the backend loads.
    #[serde(skip)]
    pub packages: Vec<PackageSeen>,
}

/// A profile's warning about playing its game online.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum OnlineWarning {
    /// The game may ban the player: they are told to play offline or on private servers only.
    MayBan {
        /// `[game] online_warning`: the evidence, which the player is not shown.
        why: String,
        /// `[game] online_advice`: what the player is told after the warning's own text, for a
        /// game where playing offline or on private servers is not all there is to it.
        advice: Option<String>,
    },
    /// `[game] online_mode`: the name of the game's one online player versus player mode, which
    /// the player is asked to leave head tracking off for. No ban is known of, and none is
    /// spoken of.
    LeaveOff { mode: String },
}

/// Reads one profile's `[game]` name and executables, and `[java] main`. `source` names
/// the file in errors.
pub fn parse_profile(source: &str, text: &str) -> Result<CatalogGame, String> {
    let p: ProfileFile = toml::from_str(text).map_err(|e| format!("{source}: {}", e.to_string().trim_end()))?;
    let (reticle, absent) = (p.reticle.is_some(), absent_crosshair(&p));
    let weapon_section = weapon_section(&p);
    check_absent(source, &p)?;
    let game = p.game.ok_or_else(|| format!("{source} has no [game] table"))?;
    let name = game.name.filter(|n| !n.trim().is_empty()).ok_or_else(|| format!("{source} gives no [game] name"))?;
    let java_mains = match p.java.map(|j| j.main) {
        None => Vec::new(),
        Some(OneOrMany::One(m)) => vec![m],
        Some(OneOrMany::Many(m)) => m,
    };
    if let Some(key) = game.rest.keys().find(|k| !BACKEND_GAME_KEYS.contains(&k.as_str())) {
        return Err(format!("{source}: [game] has an unknown key '{key}'"));
    }
    game.stores.check(source)?;
    if game.gamesdb == Some(0) {
        return Err(format!("{source}: [game] gamesdb must be the game's id in GOG's games database, above 0"));
    }
    if game.gamesdb.is_some() && (game.stores.steam.is_some() || game.stores.microsoft.is_some()) {
        return Err(format!(
            "{source}: [game] gamesdb is for a game with no steam or microsoft id, which find its box art first"
        ));
    }
    check_crosshair(source, game.crosshair.as_deref(), reticle, absent)?;
    if let Some(culling) = game.culling.as_deref() {
        parse_culling(culling).map_err(|e| format!("{source}: {e}"))?;
    }
    if let Some(weapon) = game.weapon.as_deref() {
        parse_weapon(weapon).map_err(|e| format!("{source}: {e}"))?;
        if let Some(section) = weapon_section {
            return Err(format!("{source}: [game] weapon and [{section}] both say how the held gun is drawn; keep one"));
        }
    }
    if game.prerelease.as_deref().is_some_and(|p| p.trim().is_empty()) {
        return Err(format!("{source}: [game] prerelease must say what is still wrong with the profile"));
    }
    if game.online_warning.as_deref().is_some_and(|w| w.trim().is_empty()) {
        return Err(format!("{source}: [game] online_warning must say why the game may ban a player online, citing the evidence"));
    }
    if game.online_advice.as_deref().is_some_and(|a| a.trim().is_empty()) {
        return Err(format!("{source}: [game] online_advice must say what the player is told"));
    }
    if game.online_advice.is_some() && game.online_warning.is_none() {
        return Err(format!("{source}: [game] online_advice is shown in the warning [game] online_warning turns on, and there is none"));
    }
    if game.online_mode.as_deref().is_some_and(|m| m.trim().is_empty()) {
        return Err(format!("{source}: [game] online_mode must name the mode the player leaves head tracking off for"));
    }
    if game.online_mode.is_some() && game.online_warning.is_some() {
        return Err(format!("{source}: [game] online_mode is for a game with no known ban risk, and online_warning says there is one; keep one"));
    }
    if let Some(local) = game.local_players.as_deref() {
        parse_local_players(local).map_err(|e| format!("{source}: {e}"))?;
    }
    let stereo_off = stereo_off(source, p.stereo.as_ref())?;
    if stereo_off && !game.seen_in.is_empty() {
        return Err(format!("{source}: [game] seen_in says the game works in 3D or VR, and [stereo] off keeps it from both; keep one"));
    }
    let anticheat = game.anticheat.unwrap_or_default();
    check_anticheat_names(source, &anticheat)?;
    let refused = refused_anticheat(&anticheat);
    let exes: Vec<String> = game.exe.into_iter().chain(game.also_exe).collect();
    check_starts(source, game.no_anticheat.as_ref(), game.direct_start.as_ref(), refused, &exes)?;
    if game.steam_flat_option.is_some() {
        if game.stores.steam.is_none() {
            return Err(format!("{source}: [game] steam_flat_option needs a steam id"));
        }
        if game.stereo_args.is_some() || game.direct_start.is_some() || game.no_anticheat.is_some() || refused.is_some() {
            return Err(format!("{source}: [game] steam_flat_option requires Steam to start the game directly"));
        }
    }
    if let Some(args) = &game.stereo_args {
        if args.is_empty() || args.iter().any(|a| a.trim().is_empty()) {
            return Err(format!("{source}: [game] stereo_args must be what the game is started with in 3D and VR"));
        }
        if game.stores.steam.is_none() || exes.len() != 1 {
            return Err(format!("{source}: [game] stereo_args is for a game with a steam id and one exe, which is what Play starts"));
        }
        if refused.is_some() || game.no_anticheat.is_some() || game.direct_start.is_some() {
            return Err(format!("{source}: [game] stereo_args is for a game that Steam starts by itself, and this one has a launcher or anti-cheat to go around"));
        }
    }
    let online_key = if game.online_mode.is_some() { "online_mode" } else { "online_warning" };
    let online_warning = match (game.online_warning, game.online_mode) {
        (Some(why), _) => Some(OnlineWarning::MayBan { why, advice: game.online_advice }),
        (None, mode) => mode.map(|mode| OnlineWarning::LeaveOff { mode }),
    };
    if online_warning.is_some() && refused.is_some() && game.no_anticheat.is_none() {
        return Err(format!(
            "{source}: [game] {online_key} is for a game HeadStart loads into, and this one's anticheat keeps it out with no [game.no_anticheat]"
        ));
    }
    if !java_mains.is_empty() && (game.product.is_some() || !game.files.is_empty()) {
        return Err(format!(
            "{source}: [game] product and files describe the executable, which for a Java game is the JVM; [java] main picks the game"
        ));
    }
    Ok(CatalogGame {
        name,
        exes,
        java_mains,
        mods: game.mod_.into_iter().chain(game.also_mod).collect(),
        files: game.files,
        product: game.product,
        stores: game.stores,
        gamesdb: game.gamesdb,
        refused_anticheat: refused,
        manual_anticheat: manual_anticheat(&anticheat),
        no_anticheat: game.no_anticheat,
        direct_start: game.direct_start,
        prerelease: game.prerelease,
        online_warning,
        stereo_off,
        seated: game.seated,
        seen_in: game.seen_in,
        stereo_args: game.stereo_args,
        steam_flat_option: game.steam_flat_option,
        ..CatalogGame::default()
    })
}

/// Whether the profile's `[stereo]` turns 3D off for the game.
fn stereo_off(source: &str, stereo: Option<&ProfileStereo>) -> Result<bool, String> {
    let Some(stereo) = stereo else { return Ok(false) };
    if stereo.off.as_deref().is_some_and(|why| why.trim().is_empty()) {
        return Err(format!("{source}: [stereo] off must say why the game is not drawn in 3D"));
    }
    if stereo.screen_m.is_some_and(|m| !(m.is_finite() && m > 0.0)) {
        return Err(format!("{source}: [stereo] screen_m must be a distance in metres, above 0"));
    }
    Ok(stereo.off.is_some())
}

/// Refuses a `[game.no_anticheat]` for a game with no refused anti-cheat, a
/// `[game.direct_start]` beside one or for a game with one, and either start that does not
/// fit the game's `exes`.
fn check_starts(
    source: &str,
    no_anticheat: Option<&ExeStart>,
    direct_start: Option<&ExeStart>,
    refused: Option<&str>,
    exes: &[String],
) -> Result<(), String> {
    if let Some(start) = no_anticheat {
        if refused.is_none() {
            return Err(format!(
                "{source}: [game.no_anticheat] is for a game whose [game] anticheat names eac or battleye; this one's does not"
            ));
        }
        start.check(source, Around::AntiCheat, exes)?;
    }
    if let Some(start) = direct_start {
        if no_anticheat.is_some() {
            return Err(format!("{source}: [game.direct_start] and [game.no_anticheat] both say how Play starts the game; keep one"));
        }
        if let Some(ac) = refused {
            return Err(format!(
                "{source}: [game.direct_start] is for a game with no Easy Anti-Cheat or BattlEye, and this one's [game] anticheat names {ac}: its start around the anti-cheat is [game.no_anticheat]"
            ));
        }
        start.check(source, Around::Launcher, exes)?;
    }
    Ok(())
}

/// Refuses an `[absent] crosshair` or `[absent] ads` reason that blames Headstart, and an
/// `[absent] ads` in a profile that has `[ads]`.
fn check_absent(source: &str, p: &ProfileFile) -> Result<(), String> {
    if let Some(why) = absent_reason(p, "crosshair") {
        if let Some(excuse) = headstart_excuse(why) {
            return Err(format!("{source}: [absent] crosshair {}", excuse_error(excuse)));
        }
    }
    if let Some(why) = absent_reason(p, "ads") {
        if let Some(excuse) = headstart_excuse(why) {
            return Err(format!(
                "{source}: [absent] ads blames HeadStart (\"{excuse}\"): sights the backend cannot read yet are backend work, \
                 not a reason; say what the game lacks, or read the sights with [ads]"
            ));
        }
        if p.ads.is_some() {
            return Err(format!("{source}: [absent] ads says the game has no sights, and the profile has [ads]; keep one"));
        }
    }
    Ok(())
}

/// Refuses a `[game] anticheat` name that is not one of `ANTICHEATS`, or one given twice.
fn check_anticheat_names(source: &str, anticheat: &[String]) -> Result<(), String> {
    for (i, n) in anticheat.iter().enumerate() {
        if !ANTICHEATS.contains(&n.as_str()) {
            return Err(format!("{source}: [game] anticheat '{n}' is not one of {} (an empty list is none)", ANTICHEATS.join(", ")));
        }
        if anticheat[..i].contains(n) {
            return Err(format!("{source}: [game] anticheat names '{n}' twice"));
        }
    }
    Ok(())
}

/// The profile `text`'s `[game] local_players`, or None when it gives none.
#[cfg(test)]
pub(crate) fn local_players_declared(text: &str) -> Result<Option<String>, String> {
    let p: ProfileFile = toml::from_str(text).map_err(|e| e.to_string())?;
    Ok(p.game.and_then(|g| g.local_players))
}

/// The profile `text`'s `[game] culling`, or None when it gives none.
#[cfg(test)]
pub(crate) fn culling_declared(text: &str) -> Result<Option<String>, String> {
    let p: ProfileFile = toml::from_str(text).map_err(|e| e.to_string())?;
    Ok(p.game.and_then(|g| g.culling))
}

fn absent_reason<'a>(p: &'a ProfileFile, feature: &str) -> Option<&'a str> {
    p.absent.as_ref().and_then(|t| t.get(feature)).and_then(|v| v.as_str()).filter(|why| !why.trim().is_empty())
}

/// `[[module]]`s that are the game's aim test, reading when the sights are up in code of their
/// own: The Forest's (managed/UniversalHeadTracking.Unity/Runtime/Modules/TheForest.cs, AimTest).
#[cfg(test)]
const AIM_MODULES: &[&str] = &["unity.the_forest.ads_rig"];

/// Whether the profile `text` says when the game's sights are up (`[ads]`, the Cathode
/// backend's `[modifier] aiming`, or an aim-test `[[module]]`) or what the game lacks that
/// would put them up (`[absent] ads`). Far Cry 5, Far Cry 2 and Jump Space shipped with
/// neither, so the player's aim mode did nothing in them (owner, 2026-11-08).
#[cfg(test)]
pub(crate) fn sights_settled(text: &str) -> Result<bool, String> {
    let p: ProfileFile = toml::from_str(text).map_err(|e| e.to_string())?;
    let modifier = p.modifier.as_ref().and_then(|m| m.get("aiming")).and_then(|a| a.as_array()).is_some_and(|a| !a.is_empty());
    let module = p.module.iter().flatten().any(|m| m.get("name").and_then(|n| n.as_str()).is_some_and(|n| AIM_MODULES.contains(&n)));
    Ok(p.ads.is_some() || absent_reason(&p, "ads").is_some() || modifier || module)
}

/// The section through which the backend corrects the held gun, if the profile has one.
fn weapon_section(p: &ProfileFile) -> Option<&'static str> {
    if p.weapon.is_some() {
        Some("weapon")
    } else if p.weapon_pass.is_some() {
        Some("weapon_pass")
    } else {
        None
    }
}

/// Whether the profile `text` settles how the held gun is drawn: a `[weapon]` or `[weapon_pass]`
/// section, or `[game] weapon`, and if the last, the declaration it gives.
#[cfg(test)]
pub(crate) fn weapon_settled(text: &str) -> Result<Option<Option<String>>, String> {
    let p: ProfileFile = toml::from_str(text).map_err(|e| e.to_string())?;
    if weapon_section(&p).is_some() {
        return Ok(Some(None));
    }
    Ok(p.game.and_then(|g| g.weapon).map(Some))
}

fn absent_crosshair(p: &ProfileFile) -> bool {
    absent_reason(p, "crosshair").is_some()
}

/// A `[game] crosshair` is for a profile that neither places the crosshair (`[reticle]`)
/// nor says the game has none (`[absent] crosshair`): one profile, one answer.
fn check_crosshair(source: &str, declared: Option<&str>, reticle: bool, absent: bool) -> Result<(), String> {
    let Some(value) = declared else { return Ok(()) };
    parse_crosshair(value).map_err(|e| format!("{source}: {e}"))?;
    if reticle {
        return Err(format!("{source}: [game] crosshair is for a profile with no [reticle], and this one has one"));
    }
    if absent {
        return Err(format!("{source}: [game] crosshair and [absent] crosshair both say what becomes of the crosshair; keep one"));
    }
    Ok(())
}

/// Whether the profile `text` settles the game's crosshair: `[reticle]`, `[absent]
/// crosshair`, or `[game] crosshair`, and if the last, the declaration it gives.
#[cfg(test)]
pub(crate) fn crosshair_settled(text: &str) -> Result<Option<Option<String>>, String> {
    let p: ProfileFile = toml::from_str(text).map_err(|e| e.to_string())?;
    if p.reticle.is_some() || absent_crosshair(&p) {
        return Ok(Some(None));
    }
    Ok(p.game.and_then(|g| g.crosshair).map(Some))
}

/// The names `[game] anticheat` takes; the backends keep the same list
/// (native/common/src/profile_shared.h kAntiCheats, and the Unity backend's Profile.cs AntiCheats).
const ANTICHEATS: &[&str] = &["eac", "battleye", "vac", "punkbuster", "fairfight", "ea", "ricochet", "vanguard", "gameguard", "xigncode", "other"];

/// The anti-cheat in `names` (a profile's `[game] anticheat`) that Headstart never loads into.
pub fn refused_anticheat(names: &[String]) -> Option<&'static str> {
    names.iter().find_map(|n| match n.as_str() {
        "eac" => Some("Easy Anti-Cheat"),
        "battleye" => Some("BattlEye"),
        _ => None,
    })
}

/// The anti-cheat in `names` (a profile's `[game] anticheat`) that Headstart loads alongside
/// only by hand, after the player accepts a warning: PunkBuster (owner, 2026-11-05).
pub fn manual_anticheat(names: &[String]) -> Option<&'static str> {
    names.iter().find_map(|n| (n == "punkbuster").then_some("PunkBuster"))
}

pub(crate) fn read_profiles(dir: &Path) -> Result<Vec<CatalogGame>, Error> {
    let read = match std::fs::read_dir(dir) {
        Ok(r) => r,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(Vec::new()),
        Err(e) => return Err(Error::Io { what: format!("listing {}", dir.display()), source: e }),
    };
    let mut games = Vec::new();
    for e in read {
        let path = e.map_err(|e| Error::Io { what: format!("listing {}", dir.display()), source: e })?.path();
        if !path.extension().is_some_and(|x| x.eq_ignore_ascii_case("toml")) {
            continue;
        }
        let text = std::fs::read_to_string(&path).map_err(|e| Error::Io { what: format!("reading {}", path.display()), source: e })?;
        let mut game = parse_profile(&path.display().to_string(), &text).map_err(Error::Invalid)?;
        game.path = path;
        games.push(game);
    }
    games.sort_by_key(|g| g.path.file_name().map(|n| n.to_string_lossy().to_lowercase()));
    Ok(games)
}

/// The labels of `backend`'s rules that a profiled game's executable does not fully
/// account for: a detector, a module or a file rule, or an exe no profile names.
fn other_rules(backend: &Backend, games: &[CatalogGame]) -> Vec<String> {
    let profiled = |pattern: &String| games.iter().flat_map(|g| &g.exes).any(|exe| glob(pattern, exe));
    let mut out: Vec<String> = Vec::new();
    for g in &backend.games {
        let only_profiled_exes = g.detector.is_none()
            && g.modules.is_empty()
            && g.product.is_empty()
            && g.company.is_empty()
            && g.description.is_empty()
            && !g.exe.is_empty()
            && g.exe.iter().all(profiled);
        if !only_profiled_exes && !out.contains(&g.label) {
            out.push(g.label.clone());
        }
    }
    out
}

/// Every backend's profiled games, sorted by name, and its wider rules.
pub fn catalog(backends: &Backends) -> Vec<CatalogBackend> {
    let mut out = Vec::new();
    for b in &backends.list {
        let mut games = b.profiles.clone();
        games.sort_by_cached_key(|g| g.name.to_lowercase());
        let others = other_rules(b, &games);
        out.push(CatalogBackend { name: b.name.clone(), label: b.label.clone(), games, others, packages: b.packages.clone() });
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::manifest::{parse, MANIFEST_NAME};

    fn game(name: &str, exes: &[&str]) -> CatalogGame {
        CatalogGame { name: name.into(), exes: exes.iter().map(|s| s.to_string()).collect(), ..CatalogGame::default() }
    }

    #[test]
    fn reads_what_the_java_launcher_runs_for_a_java_game() {
        let text = "[game]
name = \"Minecraft: Java Edition\"
[java]
main = \"net.minecraft.client.main.Main\"
";
        assert_eq!(parse_profile("x.toml", text).unwrap().java_mains, vec!["net.minecraft.client.main.Main".to_string()]);
        let text = "[game]
name = \"Two\"
[java]
main = [\"a.Main\", \"b.Main\"]
";
        assert_eq!(parse_profile("x.toml", text).unwrap().java_mains, vec!["a.Main".to_string(), "b.Main".to_string()]);
        for key in ["product = \"Java\"", "files = [\"java.dll\"]"] {
            let text = format!("[game]\nname = \"Java\"\n{key}\n[java]\nmain = \"a.Main\"\n");
            let e = parse_profile("j.toml", &text).unwrap_err();
            assert!(e.contains("j.toml: [game] product and files") && e.contains("[java] main picks the game"), "{e}");
        }
    }

    #[test]
    fn reads_the_game_table_and_ignores_the_backends_sections() {
        let g = parse_profile(
            "x.toml",
            "schema = 1\n[game]\nname = \"The Forest\"\nexe = \"TheForest.exe\"\nalso_exe = [\"TheForestVR.exe\"]\nengine = \"unity\"\n[camera]\npath = \"a.b\"\n",
        )
        .unwrap();
        assert_eq!(g, game("The Forest", &["TheForest.exe", "TheForestVR.exe"]));
        let portal = parse_profile("x.toml", "[game]\nname = \"Portal\"\nmod = \"portal\"\nalso_mod = [\"portal_x\"]\n").unwrap();
        assert_eq!(portal, CatalogGame { mods: vec!["portal".into(), "portal_x".into()], ..game("Portal", &[]) });
        let soc = parse_profile("x.toml", "[game]\nname = \"SoC\"\nexe = \"xrEngine.exe\"\nfiles = [\"fsgame_soc.ltx\"]\n").unwrap();
        assert_eq!(soc.files, vec!["fsgame_soc.ltx".to_string()]);
        let kcd = parse_profile("x.toml", "[game]\nname = \"KCD\"\nexe = \"KingdomCome.exe\"\nproduct = \"KCD\"\n").unwrap();
        assert_eq!(kcd.product.as_deref(), Some("KCD"));
    }

    #[test]
    fn reads_what_is_still_wrong_with_a_pre_release_profile_and_refuses_a_blank_one() {
        let read = |line: &str| parse_profile("x.toml", &format!("[game]\nname = \"G\"\nexe = \"g.exe\"\n{line}"));
        assert_eq!(read("").unwrap().prerelease, None);
        assert_eq!(read("prerelease = \"the gun swings\"").unwrap().prerelease.as_deref(), Some("the gun swings"));
        for blank in ["prerelease = \"\"", "prerelease = \"  \""] {
            let e = read(blank).unwrap_err();
            assert!(e.contains("x.toml: [game] prerelease must say what is still wrong"), "{e}");
        }
        assert!(read("prerelease = true").unwrap_err().contains("x.toml"));
    }

    #[test]
    fn reads_the_anticheat_headstart_never_loads_into() {
        let read = |list: &str| {
            parse_profile("x.toml", &format!("[game]\nname = \"G\"\nexe = \"g.exe\"\n{list}")).unwrap().refused_anticheat
        };
        assert_eq!(read(""), None);
        assert_eq!(read("anticheat = []"), None);
        assert_eq!(read("anticheat = [\"vac\", \"other\"]"), None);
        assert_eq!(read("anticheat = [\"eac\"]"), Some("Easy Anti-Cheat"));
        assert_eq!(read("anticheat = [\"vac\", \"battleye\"]"), Some("BattlEye"));
        let bad = |list: &str| parse_profile("x.toml", &format!("[game]
name = \"G\"
{list}")).unwrap_err();
        assert!(bad("anticheat = [\"EAC\"]").contains("'EAC' is not one of"), "{}", bad("anticheat = [\"EAC\"]"));
        assert!(bad("anticheat = [\"vac\", \"vac\"]").contains("'vac' twice"));
    }

    #[test]
    fn refuses_a_game_key_no_reader_takes() {
        let read = |line: &str| parse_profile("x.toml", &format!("[game]\nname = \"G\"\nexe = \"g.exe\"\n{line}\n"));
        assert_eq!(read("anti_cheat = [\"eac\"]").unwrap_err(), "x.toml: [game] has an unknown key 'anti_cheat'");
        assert_eq!(read("Anticheat = [\"eac\"]").unwrap_err(), "x.toml: [game] has an unknown key 'Anticheat'");
        for known in ["engine = \"unity\"", "pdb_dirs = [\"bin\"]", "steam = 220", "mod = \"portal\"", "crosshair = \"none: a car\""] {
            assert!(read(known).is_ok(), "{known}: {:?}", read(known));
        }
    }

    #[test]
    fn reads_the_anticheat_headstart_loads_alongside_only_by_hand() {
        let read = |list: &str| parse_profile("x.toml", &format!("[game]
name = \"G\"
exe = \"g.exe\"
{list}")).unwrap();
        assert_eq!(read("").manual_anticheat, None);
        assert_eq!(read("anticheat = []").manual_anticheat, None);
        assert_eq!(read("anticheat = [\"vac\"]").manual_anticheat, None);
        let pb = read("anticheat = [\"punkbuster\"]");
        assert_eq!((pb.manual_anticheat, pb.refused_anticheat), (Some("PunkBuster"), None));
        assert_eq!(read("anticheat = [\"vac\", \"punkbuster\"]").manual_anticheat, Some("PunkBuster"));
        // EAC or BattlEye beside it still refuses the game whatever the player accepts.
        let both = read("anticheat = [\"punkbuster\", \"battleye\"]");
        assert_eq!((both.manual_anticheat, both.refused_anticheat), (Some("PunkBuster"), Some("BattlEye")));
        let bad = parse_profile("x.toml", "[game]
name = \"G\"
anticheat = \"punkbuster\"
").unwrap_err();
        assert!(bad.contains("x.toml"), "{bad}");
    }

    const RON: &str = r#"[game]
name = "Ready or Not"
exe = "ReadyOrNotSteam-Win64-Shipping.exe"
anticheat = ["eac"]
"#;
    const RON_START: &str = r#"[game.no_anticheat]
exe = "ReadyOrNot/Binaries/Win64/ReadyOrNotSteam-Win64-Shipping.exe"
skips = "ReadyOrNot.exe"
evidence = "the bootstrapper's ApplicationPath"
online = "servers refuse it"
"#;

    #[cfg(windows)]
    #[test]
    fn reads_how_a_game_starts_without_its_anticheat_launcher() {
        let g = parse_profile("x.toml", &format!("{RON}{RON_START}args = [\"-dx11\"]\n")).unwrap();
        assert_eq!(g.refused_anticheat, Some("Easy Anti-Cheat"));
        let start = g.no_anticheat.unwrap();
        assert_eq!(start.args, vec!["-dx11".to_string()]);
        let root = Path::new(r"D:\Ready Or Not");
        assert_eq!(start.exe_in(root), PathBuf::from(r"D:\Ready Or Not\ReadyOrNot\Binaries\Win64\ReadyOrNotSteam-Win64-Shipping.exe"));
        assert_eq!(start.skips_in(root), PathBuf::from(r"D:\Ready Or Not\ReadyOrNot.exe"));
        assert_eq!(start.dir_in(root), PathBuf::from(r"D:\Ready Or Not\ReadyOrNot\Binaries\Win64"));
        let with_dir = parse_profile("x.toml", &format!("{RON}{RON_START}dir = \"ReadyOrNot\"\n")).unwrap();
        assert_eq!(with_dir.no_anticheat.unwrap().dir_in(root), PathBuf::from(r"D:\Ready Or Not\ReadyOrNot"));
        assert!(parse_profile("x.toml", RON).unwrap().no_anticheat.is_none());
    }

    #[test]
    fn reads_the_online_warning_only_for_a_game_headstart_loads_into() {
        let warned = |game: &str, start: &str| parse_profile("x.toml", &format!("{game}online_warning = \"SEGA may ban\"\n{start}"));
        let plain = "[game]\nname = \"G\"\nexe = \"g.exe\"\n";
        let sega = Some(OnlineWarning::MayBan { why: "SEGA may ban".into(), advice: None });
        assert_eq!(warned(plain, "").unwrap().online_warning, sega);
        assert_eq!(parse_profile("x.toml", plain).unwrap().online_warning, None);
        assert_eq!(warned(RON, RON_START).unwrap().online_warning, sega);
        let e = warned(RON, "").unwrap_err();
        assert!(e.contains("x.toml: [game] online_warning is for a game HeadStart loads into"), "{e}");
        for blank in ["\"\"", "\" \""] {
            let e = parse_profile("x.toml", &format!("{plain}online_warning = {blank}\n")).unwrap_err();
            assert!(e.contains("x.toml: [game] online_warning must say why"), "{e}");
            let e = warned(plain, &format!("online_advice = {blank}\n")).unwrap_err();
            assert!(e.contains("x.toml: [game] online_advice must say what"), "{e}");
        }
        let advised = warned(plain, "online_advice = \"Never Ranked.\"\n").unwrap().online_warning.unwrap();
        assert_eq!(advised, OnlineWarning::MayBan { why: "SEGA may ban".into(), advice: Some("Never Ranked.".into()) });
        let e = parse_profile("x.toml", &format!("{plain}online_advice = \"Never Ranked.\"\n")).unwrap_err();
        assert!(e.contains("x.toml: [game] online_advice is shown in the warning"), "{e}");
    }

    /// Each parser refuses a `[game]` key it does not know, so one that misses a warning key
    /// fails to load the game after the player clicked OK.
    #[test]
    fn every_backend_s_parser_knows_the_online_keys() {
        let root = Path::new(env!("CARGO_MANIFEST_DIR")).join("../..");
        for parser in [
            "native/common/src/profile_shared.cpp",
            "native/re/src/profile.cpp",
            "managed/UniversalHeadTracking.Unity/Profiles/Profile.Parse.cs",
        ] {
            let text = std::fs::read_to_string(root.join(parser)).unwrap();
            for key in ["online_warning", "online_advice", "online_mode"] {
                assert!(text.contains(&format!("\"{key}\"")), "{parser} does not take [game] {key}");
            }
        }
    }

    #[test]
    fn reads_the_online_mode_to_leave_head_tracking_off_for() {
        let plain = "[game]\nname = \"G\"\nexe = \"g.exe\"\n";
        let moded = |game: &str, mode: &str, rest: &str| parse_profile("x.toml", &format!("{game}online_mode = \"{mode}\"\n{rest}"));
        assert_eq!(moded(plain, "Versus", "").unwrap().online_warning, Some(OnlineWarning::LeaveOff { mode: "Versus".into() }));
        let e = moded(plain, " ", "").unwrap_err();
        assert!(e.contains("x.toml: [game] online_mode must name the mode"), "{e}");
        let e = moded(plain, "Versus", "online_warning = \"VAC\"\n").unwrap_err();
        assert!(e.contains("x.toml: [game] online_mode is for a game with no known ban risk"), "{e}");
        let e = moded(plain, "Versus", "online_advice = \"Never Ranked.\"\n").unwrap_err();
        assert!(e.contains("x.toml: [game] online_advice is shown in the warning"), "{e}");
        let e = moded(RON, "Versus", "").unwrap_err();
        assert!(e.contains("x.toml: [game] online_mode is for a game HeadStart loads into"), "{e}");
    }

    #[test]
    fn refuses_a_no_anticheat_start_that_does_not_hold_together() {
        let bad = |text: String| parse_profile("x.toml", &text).unwrap_err();
        let e = bad(format!("{}{RON_START}", RON.replace(r#"["eac"]"#, r#"["vac"]"#)));
        assert!(e.contains("is for a game whose [game] anticheat names eac or battleye"), "{e}");
        let e = bad(format!("{}{RON_START}", RON.replace("anticheat = [\"eac\"]\n", "")));
        assert!(e.contains("is for a game whose [game] anticheat names eac or battleye"), "{e}");
        for (from, to, says) in [
            (r#"exe = "ReadyOrNot/"#, r#"exe = "../ReadyOrNot/"#, "no empty, '.' or '..' name"),
            (r#"exe = "ReadyOrNot/"#, r#"exe = "ReadyOrNot//"#, "no empty, '.' or '..' name"),
            (r#"exe = "ReadyOrNot/"#, r#"exe = "C:/ReadyOrNot/"#, "not one with a drive"),
            (r#"exe = "ReadyOrNot/"#, r#"exe = "/ReadyOrNot/"#, "not one with a drive or a root"),
            (r#"skips = "ReadyOrNot.exe""#, r#"skips = "..\\ReadyOrNot.exe""#, "no empty, '.' or '..' name"),
            ("-Shipping.exe", "-Shipping.bat", "does not name an .exe"),
            (r#"skips = "ReadyOrNot.exe""#, r#"skips = "ReadyOrNot.ini""#, "does not name an .exe"),
            ("-Shipping.exe\"", "-Other.exe\"", "is not an executable [game] exe or also_exe names"),
            (r#"skips = "ReadyOrNot.exe""#, r#"skips = "x/ReadyOrNotSteam-Win64-Shipping.exe""#, "skips names the game's own"),
            (r#"evidence = "the bootstrapper's ApplicationPath""#, r#"evidence = " ""#, "evidence must say"),
            (r#"online = "servers refuse it""#, r#"online = """#, "online must say"),
            ("online = ", "elsewhere = \"x\"\nonline = ", "unknown field"),
            (r#"Win64/ReadyOrNotSteam-Win64-Shipping.exe""#, r#"Win64/start_protected_game.exe""#, "named as Easy Anti-Cheat's own"),
            (r#"Win64/ReadyOrNotSteam-Win64-Shipping.exe""#, r#"Win64/Game_BE.exe""#, "named as BattlEye's own"),
        ] {
            let e = bad(format!("{RON}{}", RON_START.replacen(from, to, 1)));
            assert!(e.contains(says), "{from} -> {to}: {e}");
        }
        for key in ["skips", "evidence", "exe"] {
            let kept: String = RON_START.lines().filter(|l| !l.starts_with(&format!("{key} ="))).map(|l| format!("{l}\n")).collect();
            let e = bad(format!("{RON}{kept}"));
            assert!(e.contains(&format!("missing field `{key}`")), "{key}: {e}");
        }
        let kept: String = RON_START.lines().filter(|l| !l.starts_with("online =")).map(|l| format!("{l}\n")).collect();
        let e = bad(format!("{RON}{kept}"));
        assert!(e.contains("[game.no_anticheat] needs online"), "{e}");
    }

    const BL: &str = r#"[game]
name = "Borderlands Game of the Year Enhanced"
exe = "BorderlandsGOTY.exe"
anticheat = []
"#;
    const BL_START: &str = r#"[game.direct_start]
exe = "Binaries/Win64/BorderlandsGOTY.exe"
skips = "Binaries/Win64/Launcher.exe"
evidence = "the launcher stops with Initialization error"
"#;

    #[cfg(windows)]
    #[test]
    fn reads_how_a_game_starts_around_its_launcher() {
        let g = parse_profile("x.toml", &format!("{BL}{BL_START}")).unwrap();
        assert_eq!((g.refused_anticheat, &g.no_anticheat), (None, &None));
        let start = g.direct_start.unwrap();
        let root = Path::new(r"D:\Borderlands");
        assert_eq!(start.exe_in(root), PathBuf::from(r"D:\Borderlands\Binaries\Win64\BorderlandsGOTY.exe"));
        assert_eq!(start.skips_in(root), PathBuf::from(r"D:\Borderlands\Binaries\Win64\Launcher.exe"));
        assert_eq!(start.dir_in(root), PathBuf::from(r"D:\Borderlands\Binaries\Win64"));
        assert_eq!(start.online, None);
        assert!(parse_profile("x.toml", BL).unwrap().direct_start.is_none());
        let punkbuster = parse_profile("x.toml", &format!("{}{BL_START}", BL.replace("[]", r#"["punkbuster"]"#))).unwrap();
        assert!(punkbuster.direct_start.is_some(), "a start around a launcher leaves PunkBuster's warning to Play");
    }

    #[test]
    fn reads_the_gog_games_database_id_and_hands_it_on_as_a_string() {
        let votv = "[game]\nname = \"Voices of the Void\"\nexe = \"VotV-Win64-Shipping.exe\"\ngamesdb = 55958606455284348\n";
        let g = parse_profile("x.toml", votv).unwrap();
        assert_eq!(g.gamesdb, Some(55958606455284348));
        assert_eq!(serde_json::to_value(&g).unwrap()["gamesdb"], "55958606455284348");
        assert!(parse_profile("x.toml", &votv.replace("55958606455284348", "0")).unwrap_err().contains("[game] gamesdb must be"));
        assert!(parse_profile("x.toml", &format!("{votv}steam = 1\n")).unwrap_err().contains("[game] gamesdb is for a game with no steam"));
        assert_eq!(serde_json::to_value(parse_profile("x.toml", BL).unwrap()).unwrap()["gamesdb"], serde_json::Value::Null);
    }

    #[test]
    fn refuses_a_direct_start_that_does_not_hold_together() {
        let bad = |text: String| parse_profile("x.toml", &text).unwrap_err();
        let e = bad(format!("{}{BL_START}", BL.replace("[]", r#"["eac"]"#)));
        assert!(e.contains("[game.direct_start] is for a game with no Easy Anti-Cheat or BattlEye") && e.contains("[game.no_anticheat]"), "{e}");
        let ron_and_bl = RON.replace("exe = \"ReadyOrNotSteam-Win64-Shipping.exe\"\n", "exe = \"ReadyOrNotSteam-Win64-Shipping.exe\"\nalso_exe = [\"BorderlandsGOTY.exe\"]\n");
        let e = bad(format!("{ron_and_bl}{RON_START}{BL_START}"));
        assert!(e.contains("both say how Play starts the game"), "{e}");
        for (from, to, says) in [
            (r#"exe = "Binaries/"#, r#"exe = "../Binaries/"#, "[game.direct_start] exe \"../Binaries/Win64/BorderlandsGOTY.exe\" must be names"),
            (r#"skips = "Binaries/Win64/Launcher.exe""#, r#"skips = "D:/Launcher.exe""#, "not one with a drive"),
            ("BorderlandsGOTY.exe\"\nskips", "Other.exe\"\nskips", "is not an executable [game] exe or also_exe names"),
            (r#"Win64/Launcher.exe""#, r#"Win64/BorderlandsGOTY.exe""#, "skips names the game's own"),
            (r#"Win64/Launcher.exe""#, r#"Win64/Launcher.ini""#, "does not name an .exe"),
            (r#"Win64/Launcher.exe""#, r#"Win64/start_protected_game.exe""#, "named as Easy Anti-Cheat's launcher is"),
            (r#"evidence = "the launcher stops with Initialization error""#, r#"evidence = """#, "evidence must say"),
            ("evidence = ", "online = \"o\"\nevidence = ", "has no key 'online'"),
            ("evidence = ", "elsewhere = \"x\"\nevidence = ", "unknown field"),
        ] {
            let e = bad(format!("{BL}{}", BL_START.replacen(from, to, 1)));
            assert!(e.starts_with("x.toml: ") && e.contains(says), "{from} -> {to}: {e}");
        }
        for key in ["exe", "skips", "evidence"] {
            let kept: String = BL_START.lines().filter(|l| !l.starts_with(&format!("{key} ="))).map(|l| format!("{l}\n")).collect();
            let e = bad(format!("{BL}{kept}"));
            assert!(e.contains(&format!("missing field `{key}`")), "{key}: {e}");
        }
    }

    #[test]
    fn reads_the_store_ids() {
        let g = parse_profile(
            "x.toml",
            "[game]\nname = \"Trepang2\"\nexe = \"a.exe\"\nsteam = 1164940\ngog = 1599916752\nepic = \"Parsley\"\nmicrosoft = \"Team17DigitalLimited.Trepang2\"\nubisoft = 5266\n",
        )
        .unwrap();
        assert_eq!(
            g.stores,
            StoreIds {
                steam: Some(1164940),
                epic: Some("Parsley".into()),
                gog: Some(1599916752),
                microsoft: Some("Team17DigitalLimited.Trepang2".into()),
                ubisoft: Some(5266),
            }
        );
        assert!(parse_profile("x.toml", "[game]\nname = \"A\"\nsteam = \"220\"\n").unwrap_err().starts_with("x.toml: "));
        assert!(parse_profile("x.toml", "[game]\nname = \"A\"\nsteam = 0\n").unwrap_err().contains("steam must be"));
        assert!(parse_profile("x.toml", "[game]\nname = \"A\"\nubisoft = 0\n").unwrap_err().contains("ubisoft must be"));
    }

    #[test]
    fn a_flat_option_needs_a_steam_launch() {
        let read = |keys: &str| parse_profile("x.toml", &format!("[game]\nname = \"A\"\nexe = \"A.exe\"\n{keys}")).map(|g| g.steam_flat_option);
        assert_eq!(read("steam = 5"), Ok(None));
        assert_eq!(read("steam = 5\nsteam_flat_option = 0"), Ok(Some(0)));
        assert!(read("steam_flat_option = 0").unwrap_err().contains("needs a steam id"));
        assert!(read("steam = 5\nsteam_flat_option = -1").is_err());
        assert!(read("steam = 5\nsteam_flat_option = 0\nstereo_args = [\"-force-d3d11\"]").unwrap_err().contains("requires Steam"));
    }

    #[test]
    fn a_profile_says_what_its_game_is_started_with_in_3d() {
        let read = |keys: &str| parse_profile("x.toml", &format!("[game]\nname = \"A\"\n{keys}")).map(|g| g.stereo_args);
        let whole = "exe = \"A.exe\"\nsteam = 5\n";
        assert_eq!(read(whole), Ok(None));
        assert_eq!(read(&format!("{whole}stereo_args = [\"-force-d3d11\"]\n")), Ok(Some(vec!["-force-d3d11".to_string()])));
        for (keys, why) in [
            (format!("{whole}stereo_args = []\n"), "must be what"),
            (format!("{whole}stereo_args = [\" \"]\n"), "must be what"),
            ("exe = \"A.exe\"\nstereo_args = [\"-x\"]\n".to_string(), "a steam id and one exe"),
            (format!("{whole}also_exe = [\"B.exe\"]\nstereo_args = [\"-x\"]\n"), "a steam id and one exe"),
            (format!("{whole}anticheat = [\"eac\"]\nstereo_args = [\"-x\"]\n"), "to go around"),
        ] {
            let e = read(&keys).unwrap_err();
            assert!(e.contains(why), "{keys}: {e}");
        }
    }

    #[test]
    fn a_profile_says_that_its_game_is_played_from_a_seat() {
        let read = |keys: &str| parse_profile("x.toml", &format!("[game]\nname = \"A\"\n{keys}")).map(|g| g.seated);
        assert_eq!(read(""), Ok(false));
        assert_eq!(read("seated = true\n"), Ok(true));
    }

    #[test]
    fn a_profile_says_what_its_game_was_seen_in() {
        let read = |keys: &str| parse_profile("x.toml", &format!("[game]\nname = \"A\"\n{keys}")).map(|g| g.seen_in);
        assert_eq!(read(""), Ok(vec![]));
        assert_eq!(read("seen_in = [\"3d\", \"vr\"]\n"), Ok(vec![SeenIn::Stereo, SeenIn::Vr]));
        assert!(read("seen_in = [\"hologram\"]\n").unwrap_err().starts_with("x.toml: "));
        for seen in ["3d", "vr"] {
            assert!(read(&format!("seen_in = [\"{seen}\"]\n[stereo]\noff = \"flat\"\n")).unwrap_err().contains("keep one"));
        }
        let shown = serde_json::to_value(CatalogGame { seen_in: vec![SeenIn::Stereo, SeenIn::Vr], ..CatalogGame::default() }).unwrap();
        assert_eq!(shown["seen_in"], serde_json::json!(["3d", "vr"]));
    }

    #[test]
    fn a_profile_can_turn_3d_off_for_its_game() {
        let read = |stereo: &str| parse_profile("x.toml", &format!("[game]\nname = \"A\"\n{stereo}")).map(|g| g.stereo_off);
        assert_eq!(read(""), Ok(false));
        assert_eq!(read("[stereo]\nscreen_m = 3.5\n"), Ok(false));
        assert_eq!(read("[stereo]\nwithout = [\"find(HudTilt)\"]\n"), Ok(false));
        assert_eq!(read("[stereo]\noff = \"the HUD is drawn into the scene\"\n"), Ok(true));
        for (stereo, what) in [
            ("off = \" \"", "[stereo] off must say why"),
            ("off = true", "invalid type: boolean"),
            ("screen_m = 0", "[stereo] screen_m must be a distance"),
            ("screen_m = inf", "[stereo] screen_m must be a distance"),
        ] {
            let e = read(&format!("[stereo]\n{stereo}\n")).unwrap_err();
            assert!(e.starts_with("x.toml") && e.contains(what), "{stereo}: {e}");
        }
    }

    #[test]
    fn refuses_a_profile_with_no_name() {
        assert!(parse_profile("x.toml", "schema = 1\n").unwrap_err().contains("x.toml has no [game] table"));
        assert!(parse_profile("x.toml", "[game]\nexe = \"a.exe\"\n").unwrap_err().contains("gives no [game] name"));
        assert!(parse_profile("x.toml", "[game]\nname = \" \"\n").unwrap_err().contains("gives no [game] name"));
        assert!(parse_profile("x.toml", "[game\n").unwrap_err().starts_with("x.toml: "));
    }

    fn backend(text: &str) -> Backend {
        let folder = toml::from_str::<toml::Table>(text).unwrap()["name"].as_str().unwrap().to_string();
        parse(&folder, &Path::new(r"C:\Headstart\backend").join(&folder).join(MANIFEST_NAME), text).unwrap()
    }

    #[test]
    fn exe_rules_a_profile_covers_are_not_other_games() {
        let b = backend(
            "name = \"b\"\nlabel = \"B backend\"\ndll = \"b.dll\"\n\
             [[game]]\nlabel = \"One\"\nexe = [\"One.exe\"]\n\
             [[game]]\nlabel = \"Two\"\nexe = [\"Two*.exe\"]\nfiles = [\"data\"]\n\
             [[game]]\nlabel = \"Three\"\nexe = [\"Three.exe\"]\n",
        );
        let games = [game("One", &["one.exe"]), game("Two", &["Two_x64.exe"])];
        assert_eq!(other_rules(&b, &games), vec!["Three".to_string()]);
    }

    #[test]
    fn detector_and_module_rules_are_other_games() {
        let b = backend(
            "name = \"u\"\nlabel = \"U backend\"\ndll = \"u.dll\"\n\
             [[game]]\ndetector = \"unreal-engine\"\n\
             [[game]]\nlabel = \"Cry\"\nmodules = [\"WHGame.dll\"]\n\
             [[game]]\ndetector = \"unreal-engine\"\nlabel = \"Unreal Engine 4/5\"\nexe = [\"x.exe\"]\n",
        );
        assert_eq!(other_rules(&b, &[game("X", &["x.exe"])]), vec!["Unreal Engine 4/5".to_string(), "Cry".to_string()]);
    }

    #[test]
    fn every_shipped_profile_names_its_game() {
        let mut count = 0;
        for native in crate::shipped::natives() {
            for (_, dir) in crate::shipped::backend_folders(&native) {
                count += read_profiles(&dir.join(PROFILES_DIR)).unwrap_or_else(|e| panic!("{e}")).len();
            }
        }
        assert!(count > 0, "no profiles found");
    }

    /// Shipped profiles whose game has a crosshair that head tracking does not yet put on
    /// the shot (left at screen centre), from the reticle audit of 2026-11-05 (Headstart's
    /// notes "Reticle audit 2026-11-05"). Each is a bug to fix with a `[reticle]` or backend
    /// code. The list only shrinks: a profile that settles its crosshair must come off it, and
    /// a new profile never goes on it. A pre-release profile is not held to it (owner,
    /// 2026-11-17: "crosshair not on the shot is fine, they'll be marked as pre-release
    /// anyway") and is never named here, since pre-release games are kept private
    /// (crate::shipped).
    const CROSSHAIR_NOT_ON_THE_SHOT: &[&str] = &[];

    /// Whether `file`, from the repo at `root`, is a source file of `backend`'s own, or of the
    /// native code every backend shares, or for Unity of its managed backend.
    fn backend_file(root: &Path, backend: &str, file: &str) -> bool {
        let own = file.starts_with(&format!("native/{backend}/"))
            || file.starts_with("native/common/")
            || (backend == "unity" && file.starts_with("managed/"));
        own && !file.split('/').any(|part| part == "..") && root.join(file).is_file()
    }

    /// Whether a profile's text marks it pre-release (`[game] prerelease`).
    fn prerelease(text: &str) -> bool {
        toml::from_str::<toml::Table>(text).unwrap().get("game").and_then(|g| g.get("prerelease")).is_some()
    }

    /// A profile's `[game] prerelease`, what is still wrong with it.
    fn prerelease_text(text: &str) -> Option<String> {
        toml::from_str::<toml::Table>(text).unwrap().get("game")?.get("prerelease")?.as_str().map(str::to_owned)
    }

    #[test]
    fn a_cited_file_is_one_of_the_backend_s_own() {
        let root = Path::new(env!("CARGO_MANIFEST_DIR")).join("../..");
        assert!(backend_file(&root, "criterion", "native/criterion/src/cull.cpp"));
        assert!(backend_file(&root, "criterion", "native/common/src/profile_shared.cpp"));
        assert!(backend_file(&root, "unity", "managed/UniversalHeadTracking.Unity/Host.cs"));
        assert!(!backend_file(&root, "criterion", "native/cry/src/cry_view_hook.cpp"));
        assert!(!backend_file(&root, "cry", "managed/UniversalHeadTracking.Unity/Host.cs"));
        assert!(!backend_file(&root, "criterion", "native/criterion/src/no_such_file.cpp"));
        assert!(!backend_file(&root, "criterion", "native/criterion/../cry/src/cry_view_hook.cpp"));
    }

    /// Shipped profiles whose `[game] culling` is still `unproven:`, from the culling sweep of
    /// 2026-11-08, each under what kept it open. The list only shrinks: a profile that names the
    /// code handing its cull the drawn view, or the captures showing nothing missing, comes off
    /// it, and a new profile never goes on it. A pre-release profile is not held to it (owner,
    /// 2026-11-17) and is never named here.
    const CULLING_UNPROVEN: &[&str] = &[
        // The pose reaches what draws, but which stage or pass culls was not found in the code:
        // Great Circle's callers of Render.
        "idtech/TheGreatCircle.toml",
        // The game's code was not there to read: not installed here (DOOM, Requiem).
        "idtech/DOOMx64.toml",
        "re/re9.toml",
    ];

    #[test]
    fn every_shipped_profile_says_how_nothing_the_head_sees_is_culled() {
        let root = Path::new(env!("CARGO_MANIFEST_DIR")).join("../..");
        let profiles = crate::shipped::profiles();
        assert!(!profiles.is_empty(), "no profiles found");
        let mut problems = Vec::new();
        let mut seen = Vec::new();
        for (backend, name, path) in profiles {
            let key = format!("{backend}/{name}");
            let text = std::fs::read_to_string(&path).unwrap();
            match culling_declared(&text).unwrap_or_else(|e| panic!("{key}: {e}")) {
                None => problems.push(format!(
                    "native/{key} does not say how nothing the head turns to is culled: give [game] culling = \
                     \"backend: <source file>: <how the pose reaches what decides visibility>\", \
                     \"proven: <captures at head yaw +-60 and pitch +45>\" or \"unproven: <what is known>\""
                )),
                Some(value) => match parse_culling(&value) {
                    Err(e) => problems.push(format!("native/{key}: {e}")),
                    Ok(CullingDeclaration::Backend { file, .. }) if !backend_file(&root, &backend, file) => problems.push(
                        format!("native/{key}: [game] culling names {file}, which is not a file of the {backend} backend"),
                    ),
                    Ok(CullingDeclaration::Unproven(_)) if !CULLING_UNPROVEN.contains(&key.as_str()) && !prerelease(&text) => problems.push(format!(
                        "native/{key} says its culling is unproven: a profile names the code that hands its cull the \
                         drawn view (\"backend: ...\") or the captures that show nothing missing (\"proven: ...\")"
                    )),
                    Ok(CullingDeclaration::Backend { .. } | CullingDeclaration::Proven(_))
                        if CULLING_UNPROVEN.contains(&key.as_str()) =>
                    {
                        problems.push(format!("native/{key} settles its culling now; take it off CULLING_UNPROVEN"))
                    }
                    Ok(_) => {}
                },
            }
            seen.push(key);
        }
        for listed in CULLING_UNPROVEN {
            if !seen.iter().any(|k| k == listed) {
                problems.push(format!("CULLING_UNPROVEN names {listed}, which is no shipped profile"));
            }
        }
        assert!(problems.is_empty(), "{}", problems.join("\n"));
    }

    /// Backends that give each local player's view its own tracker (UdpPort + n - 1) with no
    /// `[players]` section, each with the file that tells the players apart. The Unity backends do
    /// it through a profile's `[players]`.
    const SPLIT_SCREEN_BACKENDS: &[(&str, &str)] = &[
        // GameInstance.LocalPlayers in UE4 and UE5, Engine.GamePlayers in UE3 (ue3_path.cpp LocalPlayerOf).
        ("unreal", "native/unreal/src/view_scene.cpp"),
        // The engine's CSplitScreen slots, in the games built with it (Left 4 Dead 2, Portal 2).
        ("source", "native/source/src/view_hook.cpp"),
        // The two seats of ObsCure's split screen.
        ("obscure", "native/obscure/src/view.cpp"),
    ];

    /// Shipped profiles whose game seats several players on one PC with no tracker for each of
    /// them yet, from the sweep of 2026-12-03, each under what it needs. The list only shrinks: a
    /// profile whose players all get a view of their own comes off it, and a new profile never
    /// goes on it. A pre-release profile instead says "split screen" in its `[game] prerelease`.
    const LOCAL_PLAYERS_OWED: &[&str] = &[
        // Its own split screen, and the profile reads player one's camera rig alone.
        "unity/Risk of Rain 2.toml",
        // Local co-op that nobody has seen drawn.
        "unreal/BEGame.toml",
    ];

    #[test]
    fn every_shipped_profile_gives_each_player_on_the_pc_a_tracker() {
        let root = Path::new(env!("CARGO_MANIFEST_DIR")).join("../..");
        for (backend, file) in SPLIT_SCREEN_BACKENDS {
            assert!(backend_file(&root, backend, file), "SPLIT_SCREEN_BACKENDS names {file}, which is not a file of the {backend} backend");
        }
        let mut problems = Vec::new();
        let mut seen = Vec::new();
        for (backend, name, path) in crate::shipped::profiles() {
            let key = format!("{backend}/{name}");
            let text = std::fs::read_to_string(&path).unwrap();
            seen.push(key.clone());
            let players = toml::from_str::<toml::Table>(&text).unwrap().contains_key("players");
            let Some(value) = local_players_declared(&text).unwrap_or_else(|e| panic!("{key}: {e}")) else {
                problems.push(format!(
                    "native/{key} does not say how the game draws the players on one PC: give [game] local_players = \
                     \"one: <evidence>\", \"split: <evidence>\", \"shared: <evidence>\" or \"unseen: <what is known>\""
                ));
                continue;
            };
            let declared = match parse_local_players(&value) {
                Ok(d) => d,
                Err(e) => {
                    problems.push(format!("native/{key}: {e}"));
                    continue;
                }
            };
            let covered = match declared {
                LocalPlayersDeclaration::One(_) => {
                    if players {
                        problems.push(format!("native/{key} has [players], and its [game] local_players says the game seats one player on a PC"));
                    }
                    true
                }
                LocalPlayersDeclaration::Split(_) => players || SPLIT_SCREEN_BACKENDS.iter().any(|(b, _)| *b == backend),
                // One camera for everyone, or drawn in a way nobody has seen: only a view built for each
                // player ([players] over views a module makes, as Untitled Goose Game's) gives each a tracker.
                LocalPlayersDeclaration::Shared(_) | LocalPlayersDeclaration::Unseen(_) => players,
            };
            let listed = LOCAL_PLAYERS_OWED.contains(&key.as_str());
            let names_it = prerelease_text(&text).is_some_and(|t| t.to_lowercase().contains("split screen"));
            if covered && listed {
                problems.push(format!("native/{key} gives each player on the PC a tracker now; take it off LOCAL_PLAYERS_OWED"));
            } else if !covered && !listed && !names_it {
                problems.push(format!(
                    "native/{key} seats several players on one PC ({value}) and does not give each a tracker: give it [players], \
                     or a backend that tells the local players apart (SPLIT_SCREEN_BACKENDS){}",
                    if prerelease(&text) { ", or say \"split screen\" in its [game] prerelease" } else { "" }
                ));
            }
        }
        for listed in LOCAL_PLAYERS_OWED {
            if !seen.iter().any(|k| k == listed) {
                problems.push(format!("LOCAL_PLAYERS_OWED names {listed}, which is no shipped profile"));
            }
        }
        assert!(problems.is_empty(), "{}", problems.join("\n"));
    }

    #[test]
    fn every_shipped_profile_naming_a_game_pass_exe_names_its_package() {
        let mut named = 0;
        let mut missing = Vec::new();
        for (backend, name, path) in crate::shipped::profiles() {
            let key = format!("native/{backend}/{name}");
            let game = parse_profile(&key, &std::fs::read_to_string(&path).unwrap()).unwrap();
            if !game.exes.iter().any(|e| e.contains("-WinGDK-")) {
                continue;
            }
            named += 1;
            if game.stores.microsoft.is_none() {
                missing.push(key);
            }
        }
        assert!(named > 0, "no profile names a -WinGDK- exe");
        assert!(missing.is_empty(), "no [game] microsoft, so the Xbox app's copy is never seen installed: {}", missing.join(", "));
    }

    #[test]
    fn every_shipped_profile_settles_its_crosshair() {
        let root = Path::new(env!("CARGO_MANIFEST_DIR")).join("../..");
        let mut problems = Vec::new();
        let mut seen = Vec::new();
        for (backend, name, path) in crate::shipped::profiles() {
            let key = format!("{backend}/{name}");
            let text = std::fs::read_to_string(&path).unwrap();
            let settled = crosshair_settled(&text).unwrap_or_else(|e| panic!("{key}: {e}"));
            let listed = CROSSHAIR_NOT_ON_THE_SHOT.contains(&key.as_str());
            seen.push(key.clone());
            match settled {
                None if !listed && !prerelease(&text) => problems.push(format!(
                    "native/{key} has no [reticle] and does not say what becomes of the game's crosshair: place it with \
                     [reticle], or give [game] crosshair = \"none: <why the game has none>\" or \
                     \"backend: <source file>: <how the backend moves it>\""
                )),
                Some(_) if listed => problems.push(format!(
                    "native/{key} settles its crosshair now; take it off CROSSHAIR_NOT_ON_THE_SHOT"
                )),
                Some(Some(value)) => {
                    if let Ok(CrosshairDeclaration::Backend { file, .. }) = parse_crosshair(&value) {
                        if !backend_file(&root, &backend, file) {
                            problems.push(format!(
                                "native/{key}: [game] crosshair names {file}, which is not a file of the {backend} backend"
                            ));
                        }
                    }
                }
                _ => {}
            }
        }
        for listed in CROSSHAIR_NOT_ON_THE_SHOT {
            if !seen.iter().any(|k| k == listed) {
                problems.push(format!("CROSSHAIR_NOT_ON_THE_SHOT names {listed}, which is no shipped profile"));
            }
        }
        assert!(problems.is_empty(), "{}", problems.join("\n"));
    }

    /// Shipped profiles whose held gun or arms are known or suspected to slide across the screen apart
    /// from the world when the head turns, from the fleet audit of 2026-12-01 (a read of each backend's
    /// code). The owner's rule (2026-12-01): the gun and arms slide exactly as the world does, at the hip
    /// and down the sights, at every screen shape. Each is work to do, ending in a `[weapon]` section or a
    /// `[game] weapon` declaration. The list only shrinks: a profile that settles its gun must come off
    /// it, and a new profile never goes on it. Pre-release games are kept private (crate::shipped) and
    /// never named here, but they are held to this too: one whose gun is unsettled says "held gun" in its
    /// `[game] prerelease`, so it cannot leave pre-release with the gun unsettled.
    const HELD_WEAPON_NOT_ON_THE_AIM: &[&str] = &[
        // UE3 shooters with no [weapon] whose gun is not known to be drawn at a FOV of its own on a mesh of the
        // pawn or its weapon, which the unreal backend's TurnFoundWeapon turns.
        "unreal/BioShockInfinite.toml",
        "unreal/Dishonored.toml",
        "unreal/MirrorsEdge.toml",
        // UE4 and UE5 shooters with no [weapon]: their builds' MinimalViewInfo has no ForegroundFOV, so the
        // foreground turn is not made (native/unreal/src/view_hook.cpp StartForeground), and the fleet audit
        // suspects each draws its gun at a FOV of its own some other way that nothing here turns.
        "unreal/DeadIsland-Win64-Shipping.toml",
        "unreal/FSD-Win64-Shipping.toml",
        "unreal/Ghostrunner-Win64-Shipping.toml",
        "unreal/Scorn-Win64-Shipping.toml",
        "unreal/SystemReShock-Win64-Shipping.toml",
        "unreal/VotV-Win64-Shipping.toml",
        // Skyrim's profile has no [weapon_pass], the section through which the Creation backend turns the
        // first-person weapon pass (native/creation/src/creation_weapon.cpp, used by Starfield).
        "creation/SkyrimSE.toml",
        // Not yet known whether the game draws the gun, or the arms and what they hold, at its own FOV: nobody
        // has read how it draws them, or measured them against the world on a head turn.
        "bedrock/Minecraft.Windows.toml",
        "cathode/AI.toml",
        "cry/KingdomComeDeliverance.toml",
        "cry/KingdomComeDeliverance2.toml",
        "exported/DyingLightGame_x64_rwdi.toml",
        "hpl3/Soma.toml",
        "idtech/Doom3.toml",
        "idtech/Doom3BFG.toml",
        "idtech/TheGreatCircle.toml",
        "lithtech/FEAR.toml",
        "nms/NMS.toml",
        "obscure/Obscure.toml",
        "pdb/q2rtx.toml",
        "rage/RDR2.toml",
        "re/re9.toml",
        "red/Cyberpunk2077.toml",
        "unity-il2cpp/Shadows of Doubt.toml",
        "unity/Eternal Afternoon.toml",
        "unity/Firewatch.toml",
        "unity/GH.toml",
        "unity/ObraDinn.toml",
        "unity/OuterWilds.toml",
        "unity/PEAK.toml",
        "unity/Pathologic.toml",
        "unity/REPO.toml",
        "unity/Shipbreaker.toml",
        "unity/Subnautica.toml",
        "unity/SubnauticaZero.toml",
        "unity/TheForest.toml",
        "unity/screencheat.toml",
        "unity/yapyap.toml",
        "unreal/CPPFPS-Win64-Shipping.toml",
        "unreal/FinchGame.toml",
        "unreal/ModernStoryteller01-Win64-Shipping.toml",
        "unreal/OLGame.toml",
        "unreal/Oregon-Win64-Shipping.toml",
        "unreal/PenDriverPro-Win64-Shipping.toml",
        "unreal/Ride-Win64-Shipping.toml",
        "unreal/StillWakesTheDeep.toml",
        "unreal/Subliminal-Win64-Shipping.toml",
        "unreal/Subnautica2-Win64-Shipping.toml",
    ];

    #[test]
    fn every_shipped_profile_settles_its_held_weapon() {
        let root = Path::new(env!("CARGO_MANIFEST_DIR")).join("../..");
        let profiles = crate::shipped::profiles();
        assert!(!profiles.is_empty(), "no profiles found");
        let mut problems = Vec::new();
        let mut seen = Vec::new();
        for (backend, name, path) in profiles {
            let key = format!("{backend}/{name}");
            let text = std::fs::read_to_string(&path).unwrap();
            let settled = weapon_settled(&text).unwrap_or_else(|e| panic!("{key}: {e}"));
            let listed = HELD_WEAPON_NOT_ON_THE_AIM.contains(&key.as_str());
            let pre = prerelease(&text);
            seen.push(key.clone());
            if listed && pre {
                problems.push(format!(
                    "native/{key} is pre-release and HELD_WEAPON_NOT_ON_THE_AIM names it: pre-release games are never named here; \
                     its [game] prerelease says \"held gun\" instead"
                ));
            }
            match settled {
                Some(_) if pre && prerelease_text(&text).is_some_and(|t| t.to_lowercase().contains("held gun")) => {
                    problems.push(format!(
                        "native/{key} settles its held gun now; take \"held gun\" out of its [game] prerelease"
                    ))
                }
                None if pre => {
                    if !prerelease_text(&text).is_some_and(|t| t.to_lowercase().contains("held gun")) {
                        problems.push(format!(
                            "native/{key} does not say how its held gun is drawn, and its [game] prerelease does not name the held \
                             gun: give [game] weapon (\"none: ...\", \"world: ...\" or \"backend: ...\"), or say in [game] \
                             prerelease what is wrong with the held gun"
                        ));
                    }
                }
                None if !listed => problems.push(format!(
                    "native/{key} does not say how its held gun and arms are drawn: give [game] weapon = \
                     \"none: <why no held gun or arms are in view>\", \"world: <evidence the gun is drawn with the world's \
                     projection>\" or \"backend: <source file>: <how the backend corrects the gun>\", or correct it with a \
                     [weapon] section"
                )),
                Some(_) if listed => {
                    problems.push(format!("native/{key} settles its held gun now; take it off HELD_WEAPON_NOT_ON_THE_AIM"))
                }
                Some(Some(value)) => match parse_weapon(&value) {
                    Err(e) => problems.push(format!("native/{key}: {e}")),
                    Ok(WeaponDeclaration::Backend { file, .. }) if !backend_file(&root, &backend, file) => problems.push(
                        format!("native/{key}: [game] weapon names {file}, which is not a file of the {backend} backend"),
                    ),
                    Ok(_) => {}
                },
                _ => {}
            }
        }
        for listed in HELD_WEAPON_NOT_ON_THE_AIM {
            if !seen.iter().any(|k| k == listed) {
                problems.push(format!("HELD_WEAPON_NOT_ON_THE_AIM names {listed}, which is no shipped profile"));
            }
        }
        assert!(problems.is_empty(), "{}", problems.join("\n"));
    }

    #[test]
    fn a_weapon_declaration_is_the_profile_s_one_answer() {
        let head = "[game]\nname = \"G\"\nexe = \"g.exe\"\n";
        let none = "weapon = \"none: a car\"\n";
        assert!(parse_profile("x.toml", &format!("{head}{none}")).is_ok());
        assert!(parse_profile("x.toml", &format!("{head}weapon = \"drifts\"\n")).unwrap_err().contains("[game] weapon must be"));
        assert!(parse_profile("x.toml", &format!("{head}weapon = \"none: not yet checked\"\n"))
            .unwrap_err()
            .contains("[game] weapon blames HeadStart"));
        for section in ["[weapon]\nparts = [\"pawn.Arms\"]\n", "[weapon_pass]\nenabled = true\n"] {
            assert!(parse_profile("x.toml", &format!("{head}{none}{section}")).unwrap_err().contains("keep one"), "{section}");
            assert_eq!(weapon_settled(&format!("{head}{section}")), Ok(Some(None)));
        }
        assert_eq!(weapon_settled(head), Ok(None));
        assert_eq!(weapon_settled(&format!("{head}{none}")), Ok(Some(Some("none: a car".into()))));
    }

    /// Shipped profiles that neither say when the sights are up nor what the game lacks, from
    /// the sights sweep of 2026-11-08: games with sights, a scope or an aim stance whose state
    /// is still to be found in a running game or read by backend code, and games not yet
    /// checked for any. Each is work to do, with an `[ads]` or an `[absent] ads` at its end. The list only
    /// shrinks: a profile that settles its sights must come off it, and a new profile never
    /// goes on it. A pre-release profile is not held to it (owner, 2026-11-17) and is never
    /// named here; its `prerelease` says why its sights are unsettled.
    const SIGHTS_NOT_READ: &[&str] = &[
        // The game's aim state is still to be found in a running game. Kingdom Come: Deliverance
        // has no actor expansion classes for KCD2's expansion_state recipe to read, only the
        // rpgmodule causes C_BowDrawBeginCause and C_BowDrawEndCause, and is not installed here.
        "cry/KingdomComeDeliverance.toml",
        // System Shock binds AimDownSights and Zoom (OPTION_Controls_InputBind_AimDownSights in its
        // options); no run has read where it keeps that state, and the game is not installed to read
        // it from.
        "unreal/SystemReShock-Win64-Shipping.toml",
        // The backend reads no aim state for this game: backend code first. Prey's weapons zoom
        // (PreyDll.dll names WeaponZoomedHFOV, g_weaponZoomIn and cl_zoomToggle), but CArkWeapon
        // and CPlayer have no RTTI of their own (PreyDll names them only inside DeleteWithRelease
        // templates). The cry backend reads Warhorse's expansion_state and Crysis's weapon zoom
        // flow node (native/cry/src/cry_actor.cpp); PreyDll.dll has not been looked at for the node.
        "cry/Prey.toml",
        "idtech/TheGreatCircle.toml",
        // No Man's Sky narrows the view as the multi-tool aims; no-mans-sky-headtracking's offline
        // search of NMS.exe (its notes, 2026-09-05) found no condition, flag or camera
        // behaviour for it, and its next lead needs the game driven, which no rig here can do.
        "nms/NMS.toml",
        // The id Tech backend reads [ads] aiming off a live object through id Tech 6's type
        // tables (Wolfenstein II reads <idPlayer>.playerVolatile.zoom.zoomedIn), but DOOM (2016)'s
        // idPlayer is laid out apart from Wolfenstein II's (its focusTracker sits on idPlayer, not
        // under playerVolatileUnsaved), and neither DOOMx64.exe nor DOOMx64vk.exe is installed
        // here, nor a record of their type tables kept, to read its zoom field's name from.
        "idtech/DOOMx64.toml",
        // SkyrimSE.exe is not installed here (the Skyrim Special Edition folder holds only Data),
        // so where the game keeps a drawn bow or crossbow and its zoom could not be looked for in
        // its code, and the Creation backend reads only Fallout 4's gun state and Starfield's iron
        // sights flag.
        "creation/SkyrimSE.toml",
        // Not yet known whether the game has sights, a scope or an aim at all. Eternal Afternoon,
        // R.E.P.O., YAPYAP and Shadows of Doubt are not installed here, so nothing of theirs is on
        // disk to read.
        "unity/Eternal Afternoon.toml",
        "unity/REPO.toml",
        "unity/yapyap.toml",
        "unity-il2cpp/Shadows of Doubt.toml",
        "unreal/BEGame.toml",
        "unreal/PenDriverPro-Win64-Shipping.toml",
        "unreal/Ride-Win64-Shipping.toml",
        "unreal/Subnautica2-Win64-Shipping.toml",
        "unreal/VotV-Win64-Shipping.toml",
        // BioShock Remastered zooms: its User.ini binds Z to ZoomCycle (rig run s10-bs1r).
        // Whether the zoom raises the gun to a sight, and what reads truthy while zoomed, is not
        // known, and the remaster is not installed to read it from.
        "unreal2/BioshockHD.toml",
    ];


    #[test]
    fn every_shipped_profile_says_when_the_sights_are_up() {
        let mut problems = Vec::new();
        let mut seen = Vec::new();
        for (backend, name, path) in crate::shipped::profiles() {
            let key = format!("{backend}/{name}");
            let text = std::fs::read_to_string(&path).unwrap();
            let settled = sights_settled(&text).unwrap_or_else(|e| panic!("{key}: {e}"))
                || crate::prefs::profile::BACKENDS_THAT_READ_THE_SIGHTS.contains(&backend.as_str());
            let listed = SIGHTS_NOT_READ.contains(&key.as_str());
            seen.push(key.clone());
            if !settled && !listed && !prerelease(&text) {
                problems.push(format!(
                    "native/{key} does not say when the sights are up, so the player's aim mode does nothing in it: \
                     give [ads] aiming, or [absent] ads = \"<what the game lacks: no gun, no sights or zoom, a car>\""
                ));
            }
            if settled && listed {
                problems.push(format!("native/{key} says when the sights are up now; take it off SIGHTS_NOT_READ"));
            }
        }
        for listed in SIGHTS_NOT_READ {
            if !seen.iter().any(|k| k == listed) {
                problems.push(format!("SIGHTS_NOT_READ names {listed}, which is no shipped profile"));
            }
        }
        assert!(problems.is_empty(), "{}", problems.join("\n"));
    }

    #[test]
    fn an_ads_declaration_is_read_and_held_to_the_game() {
        let head = "[game]\nname = \"G\"\nexe = \"g.exe\"\n";
        assert_eq!(sights_settled(head), Ok(false));
        assert_eq!(sights_settled(&format!("{head}[ads]\naiming = \"a.b\"\n")), Ok(true));
        assert_eq!(sights_settled(&format!("{head}[absent]\nads = \"a racing game with no weapon\"\n")), Ok(true));
        assert_eq!(sights_settled(&format!("{head}[absent]\nads = \"  \"\n")), Ok(false));
        assert_eq!(sights_settled(&format!("{head}[absent]\ncrosshair = \"none\"\n")), Ok(false));
        assert_eq!(sights_settled(&format!("{head}[modifier]\naiming = [3]\n")), Ok(true));
        assert_eq!(sights_settled(&format!("{head}[modifier]\ngate = [47]\n")), Ok(false));
        assert_eq!(sights_settled(&format!("{head}[[module]]\nname = \"unity.the_forest.ads_rig\"\n")), Ok(true));
        assert_eq!(sights_settled(&format!("{head}[[module]]\nname = \"unity.other\"\n")), Ok(false));
        assert!(parse_profile("x.toml", &format!("{head}[absent]\nads = \"the game has no aim-down-sights or zoom\"\n")).is_ok());
        for excuse in [
            "the backend reads no aim state yet",
            "HeadStart cannot find the sights flag",
            "not yet found",
            "the sights are left for now",
            "the x64 build is unimplemented",
        ] {
            let err = parse_profile("x.toml", &format!("{head}[absent]\nads = \"{excuse}\"\n")).unwrap_err();
            assert!(err.contains("[absent] ads blames HeadStart"), "{excuse}: {err}");
        }
        let err = parse_profile("x.toml", &format!("{head}[ads]\naiming = \"a.b\"\n[absent]\nads = \"no gun\"\n")).unwrap_err();
        assert!(err.contains("keep one"), "{err}");
    }

    #[test]
    fn a_crosshair_declaration_is_the_profile_s_one_answer() {
        let head = "[game]\nname = \"G\"\nexe = \"g.exe\"\n";
        let none = "crosshair = \"none: a car\"\n";
        assert!(parse_profile("x.toml", &format!("{head}{none}")).is_ok());
        assert!(parse_profile("x.toml", &format!("{head}crosshair = \"centre\"\n")).unwrap_err().contains("[game] crosshair must be"));
        assert!(parse_profile("x.toml", &format!("{head}{none}[reticle]\ndistance_m = 50\n"))
            .unwrap_err()
            .contains("has one"));
        assert!(parse_profile("x.toml", &format!("{head}{none}[absent]\ncrosshair = \"none\"\n"))
            .unwrap_err()
            .contains("keep one"));
        assert_eq!(crosshair_settled(head), Ok(None));
        assert_eq!(crosshair_settled(&format!("{head}[reticle]\n")), Ok(Some(None)));
        assert_eq!(crosshair_settled(&format!("{head}[absent]\ncrosshair = \"x\"\n")), Ok(Some(None)));
        assert_eq!(crosshair_settled(&format!("{head}{none}")), Ok(Some(Some("none: a car".into()))));
    }
}
