// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The catalog and the packages it lists: `catalog update`, `package install` and
//! `package rollback`.

use std::path::{Path, PathBuf};

use headstart_core::game_files::Known;
use headstart_core::package::store::{self as package_store, Source, Store, Web};
use headstart_core::package::{self, sign, Catalog, Channel, Entry};
use headstart_core::Error;
use serde_json::json;

use crate::absolute;
use crate::args::{option, reject_unknown, Failure, Usage};

/// The catalog: --catalog's (signed with --key, or the catalog key), or the one Headstart kept;
/// None when Headstart has kept none, so no game has a package.
pub fn catalog(rest: &[String]) -> Result<Option<Catalog>, Failure> {
    let key = option(rest, "--key")?;
    match option(rest, "--catalog")? {
        Some(folder) => {
            let folder = absolute(Path::new(folder))?;
            let kept = package::kept_catalog(&folder, key.unwrap_or(sign::CATALOG_KEY))?;
            Ok(Some(kept.ok_or_else(|| Error::Invalid(format!("{} holds no {}", folder.display(), package::CATALOG_FILE)))?.0))
        }
        None if key.is_some() => Err(Usage("--key goes with --catalog".into()).into()),
        None => {
            let dir = Known::from_os()?.catalog();
            let kept = package::kept_catalog(&dir, sign::CATALOG_KEY)
                .map_err(|e| Error::Invalid(format!("{e}; 'headstart-cli catalog update' fetches a new catalog over it")))?;
            Ok(kept.map(|(c, _)| c))
        }
    }
}

pub fn store(rest: &[String]) -> Result<Store, Failure> {
    let root = match option(rest, "--store")? {
        Some(folder) => absolute(Path::new(folder))?,
        // Only what the catalog key signed goes in Headstart's own store.
        None if option(rest, "--key")?.is_some() => return Err(Usage("--key needs --store: a catalog signed with another key never fills Headstart's own store".into()).into()),
        None => Known::from_os()?.packages(),
    };
    Ok(Store::open(root.clone(), &mut || {
        eprintln!("Waiting for another Headstart to finish with {}...", root.display());
        Ok(())
    })?)
}

pub fn cmd_catalog(json: bool, rest: &[String]) -> Result<(), Failure> {
    match rest.first().map(String::as_str) {
        Some("update") => {
            reject_unknown(rest, 1, &[])?;
            let dir = Known::from_os()?.catalog();
            let taken = package::update_catalog(&dir)?;
            let catalog = &taken.catalog;
            if json {
                let ids: Vec<&str> = catalog.packages.iter().map(|p| p.id.as_str()).collect();
                println!(
                    "{}",
                    json!({ "sequence": catalog.sequence, "packages": ids, "set_aside": catalog.set_aside, "replaced": taken.replaced, "folder": dir })
                );
            } else {
                if let Some(why) = &taken.replaced {
                    println!("{why}");
                }
                println!("Catalog sequence {} taken into {}.", catalog.sequence, dir.display());
                for p in &catalog.packages {
                    println!("  {} for {} ({})", p.id, p.game.name, p.game.exe);
                }
                for aside in &catalog.set_aside {
                    println!("  Set aside, this Headstart cannot read it: {}", aside.why);
                }
            }
            Ok(())
        }
        _ => Err(Usage("'catalog' takes one action: 'catalog update'".into()).into()),
    }
}

/// The web, but a file whose name is in the mirror folder is read from there.
struct Mirrored(PathBuf);

impl Source for Mirrored {
    fn fetch(&self, url: &str, limit: u64, sink: &mut dyn FnMut(&[u8]) -> Result<(), String>) -> Result<(), String> {
        let name = url.rsplit('/').next().unwrap_or_default();
        let local = self.0.join(name);
        if !local.is_file() {
            return Web.fetch(url, limit, sink);
        }
        let bytes = std::fs::read(&local).map_err(|e| format!("reading {}: {e}", local.display()))?;
        if bytes.len() as u64 > limit {
            return Err(format!("{} is more than {limit} bytes", local.display()));
        }
        bytes.chunks(1 << 20).try_for_each(sink)
    }
}

fn entry<'a>(catalog: &'a Catalog, id: &str) -> Result<&'a Entry, Failure> {
    catalog.get(id).ok_or_else(|| Error::Invalid(format!("the catalog lists no package {id}")).into())
}

pub fn cmd_package(json: bool, rest: &[String]) -> Result<(), Failure> {
    let (action, id) = match rest {
        [action, id, ..] if !id.starts_with("--") => (action.as_str(), id.as_str()),
        _ => return Err(Usage("'package' needs an action and a package id: 'package install <id>' or 'package rollback <id>'".into()).into()),
    };
    let store = store(rest)?;
    match action {
        "install" => {
            reject_unknown(rest, 2, &["--channel", "--mirror", "--catalog", "--key", "--store"])?;
            let channel = match option(rest, "--channel")? {
                None | Some("stable") => Channel::Stable,
                Some("dev") => Channel::Dev,
                Some(other) => return Err(Usage(format!("--channel {other} is not stable or dev")).into()),
            };
            let catalog = catalog(rest)?.ok_or_else(|| Error::Invalid("Headstart has no catalog yet; give one with --catalog".into()))?;
            let entry = entry(&catalog, id)?;
            let release = entry.release(channel).ok_or_else(|| Error::Invalid(format!("{id} has no release on that channel")))?;
            let source: Box<dyn Source> = match option(rest, "--mirror")? {
                Some(folder) => Box::new(Mirrored(absolute(Path::new(folder))?)),
                None => Box::new(Web),
            };
            let (mut shown, mut of) = (0u64, 0u64);
            let installed = store.install(source.as_ref(), entry, release, &mut |p: package_store::Progress| {
                // The total grows once the manifest is in and says what else to fetch.
                if p.total != of {
                    (shown, of) = (p.done * 10 / p.total, p.total);
                }
                // A line a tenth of the way, so a long download shows it is moving.
                if !json && p.done * 10 / p.total > shown {
                    shown = p.done * 10 / p.total;
                    eprintln!("{} of {} MB", p.done >> 20, p.total >> 20);
                }
            })?;
            store.make_current(id, &release.version, package_store::Line::Released)?;
            let left = store.prune()?;
            if json {
                println!("{}", json!({ "id": id, "version": release.version, "folder": installed.dir, "not_deleted": left }));
            } else {
                println!("{id} {} is in {} and loads next.", release.version, installed.dir.display());
                for line in &left {
                    println!("Left for next time: {line}");
                }
            }
            Ok(())
        }
        "rollback" => {
            reject_unknown(rest, 2, &["--store"])?;
            let version = store.roll_back(id, package_store::Line::Released)?;
            if json {
                println!("{}", json!({ "id": id, "version": version }));
            } else {
                println!("{id} {version} loads next.");
            }
            Ok(())
        }
        other => Err(Usage(format!("unknown package action '{other}': install or rollback")).into()),
    }
}
