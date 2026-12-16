// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Getting a game that is not installed: the stores that sell it, marked where GOG Galaxy
//! lists it as owned, and opening one of them on the game.

use std::collections::BTreeSet;

use headstart_core::stores::{self, Offer, Page, Store};
use serde::{Deserialize, Serialize};
use tauri::{AppHandle, Manager};

use crate::launch::catalog_game;
use crate::App;

#[derive(Serialize)]
pub struct Offers {
    offers: Vec<Offer>,
    /// Why ownership could not be read; the stores are still listed, none marked owned.
    problems: Vec<String>,
}

fn offers_for(app: &AppHandle, key: &str, owned: &BTreeSet<String>) -> Result<Vec<Offer>, String> {
    let game = catalog_game(app, key)?;
    Ok(stores::offers(&game.stores, &game.name, stores::clients()?, owned))
}

#[tauri::command]
pub async fn store_offers(app: AppHandle, key: String) -> Result<Offers, String> {
    app.state::<App>().ready()?;
    tauri::async_runtime::spawn_blocking(move || {
        let mut problems = Vec::new();
        // Galaxy's database is another program's file: when it cannot be read the stores are
        // still worth listing, and the reason is shown with them.
        let owned = stores::galaxy_owned().unwrap_or_else(|e| {
            problems.push(format!("GOG Galaxy's list of the games you own could not be read: {e}"));
            BTreeSet::new()
        });
        Ok(Offers { offers: offers_for(&app, &key, &owned)?, problems })
    })
    .await
    .map_err(|e| e.to_string())?
}

#[derive(Debug, Clone, Copy, PartialEq, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Link {
    Install,
    Page,
}

#[derive(Debug, PartialEq)]
enum Target {
    Open(String),
    GogProduct(u64),
}

/// What opening `link` for `store` means, from the offers worked out for the game.
fn target(offers: Vec<Offer>, key: &str, store: Store, link: Link) -> Result<Target, String> {
    let offer = offers.into_iter().find(|o| o.store == store).ok_or_else(|| format!("{key}'s profile names no {} id", store.label()))?;
    match (link, offer.install, offer.page) {
        (Link::Install, Some(uri), _) => Ok(Target::Open(uri)),
        (Link::Install, None, _) => Err(format!("{} cannot install it from here", offer.label)),
        (Link::Page, _, Some(Page::Url(url) | Page::Search(url))) => Ok(Target::Open(url)),
        (Link::Page, _, Some(Page::Gog(id))) => Ok(Target::GogProduct(id)),
        (Link::Page, _, None) => Err(format!("HeadStart has no page to open for it in {}", offer.label)),
    }
}

/// Opens one store's install screen or page for the game. The address is worked out here from
/// the profile, never taken from the page.
#[tauri::command]
pub async fn open_store_offer(app: AppHandle, key: String, store: Store, link: Link) -> Result<(), String> {
    app.state::<App>().ready()?;
    tauri::async_runtime::spawn_blocking(move || {
        let address = match target(offers_for(&app, &key, &BTreeSet::new())?, &key, store, link)? {
            Target::Open(address) => address,
            Target::GogProduct(id) => stores::gog_page(id)?,
        };
        #[cfg(target_os = "linux")]
        // The desktop's own handler for steam:// may be another Steam than the one Play uses.
        if address.starts_with("steam://") {
            let launch = stores::Launch { store: Store::Steam, file: address, args: None, root: None };
            return stores::launch(&launch).map_err(|e| e.to_string());
        }
        tauri_plugin_opener::open_url(&address, None::<&str>).map_err(|e| format!("Opening {address}: {e}"))
    })
    .await
    .map_err(|e| e.to_string())?
}

#[cfg(test)]
mod tests {
    use super::*;
    use headstart_core::stores::{Clients, StoreIds};

    #[test]
    fn opens_only_what_the_profile_and_this_pc_give() {
        let ids = StoreIds { steam: Some(220), gog: Some(1207658924), ubisoft: Some(5266), ..Default::default() };
        let clients = Clients { steam: true, gog: false, ubisoft: true, ..Default::default() };
        let offers = || stores::offers(&ids, "Half-Life 2", clients, &BTreeSet::new());
        let pick = |store, link| target(offers(), "source/Half-Life 2", store, link);
        assert_eq!(pick(Store::Steam, Link::Install), Ok(Target::Open("steam://install/220".into())));
        assert_eq!(pick(Store::Steam, Link::Page), Ok(Target::Open("https://store.steampowered.com/app/220/".into())));
        assert_eq!(pick(Store::Gog, Link::Page), Ok(Target::GogProduct(1207658924)));
        assert_eq!(pick(Store::Gog, Link::Install), Err("GOG Galaxy cannot install it from here".into()));
        assert_eq!(pick(Store::Ubisoft, Link::Install), Ok(Target::Open("uplay://install/5266".into())));
        assert_eq!(pick(Store::Ubisoft, Link::Page), Err("HeadStart has no page to open for it in Ubisoft Connect".into()));
        assert_eq!(pick(Store::Epic, Link::Install), Err("source/Half-Life 2's profile names no Epic Games Launcher id".into()));
    }
}
