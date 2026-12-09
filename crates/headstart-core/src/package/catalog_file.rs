// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! `catalog.signed`, the catalog as the catalog repo serves it and as Headstart keeps the last one
//! it took: checked against the catalog key, and never replaced by an older one.

use std::path::Path;

use super::{invalid, Catalog};
use super::{lock, sign};
use crate::Error;

/// The kept catalog's file in Headstart's catalog folder, as the catalog repo serves it.
pub const CATALOG_FILE: &str = "catalog.signed";
/// Where the catalog repo's Pages serve it.
pub const CATALOG_HOST: &str = "catalog.cameraunlock.com";
pub const CATALOG_PATH: &str = "/catalog.signed";
/// Far above any catalog the repo writes, and small enough to hold in memory.
const MAX_CATALOG_BYTES: u64 = 4 * 1024 * 1024;

/// A `catalog.signed` file's DER signature and catalog JSON: the signature in hex on the first
/// line, the JSON after it. One file, so no cache can pair one catalog with another's signature.
pub fn split_signed(signed: &[u8]) -> Result<(Vec<u8>, &[u8]), Error> {
    let at = signed.iter().position(|&b| b == b'\n').ok_or_else(|| invalid("the catalog file has no signature line".into()))?;
    let line = &signed[..at];
    if line.is_empty() || line.len() % 2 != 0 || !line.iter().all(|b| b.is_ascii_hexdigit()) {
        return Err(invalid("the catalog file's first line is not a signature in hex".into()));
    }
    let sig = line.chunks(2).map(|p| u8::from_str_radix(std::str::from_utf8(p).expect("hex digits are ASCII"), 16).expect("checked as hex")).collect();
    Ok((sig, &signed[at + 1..]))
}

/// Checks a `catalog.signed` file against `key` and returns its catalog and JSON.

fn open_signed<'a>(signed: &'a [u8], key: &str, what: &str) -> Result<(Catalog, &'a [u8]), Error> {
    let (signature, json) = split_signed(signed)?;
    if !sign::verify(key, json, &signature)? {
        return Err(invalid(format!("{what}'s signature is not the catalog key's: it was not written by the catalog repo")));
    }
    let text = std::str::from_utf8(json).map_err(|_| invalid(format!("{what} is not UTF-8")))?;
    Ok((Catalog::parse(text)?, json))
}

/// A catalog taken, and why the one kept before it was not checked against it, when it was not.
#[derive(Debug)]
pub struct Taken {
    pub catalog: Catalog,
    pub replaced: Option<String>,
}

/// Takes a downloaded `catalog.signed`: its signature must be `key`'s, and its sequence no
/// lower than the catalog kept in `dir`, which it then replaces. A catalog with the kept one's
/// sequence must be the kept one byte for byte. A kept catalog that no longer checks out (one
/// signed with a key this Headstart no longer holds) is replaced, and `Taken::replaced` says why.

pub fn take_catalog(dir: &Path, key: &str, signed: &[u8]) -> Result<Taken, Error> {
    let (catalog, json) = open_signed(signed, key, "the catalog served")?;
    std::fs::create_dir_all(dir).map_err(|e| Error::Io { what: format!("making {}", dir.display()), source: e })?;
    let _held = lock(&dir.join(".lock"), &mut || Ok(()))?;
    let replaced = match kept_sequence(dir, key) {
        Ok(Some((kept, kept_json))) => {
            if catalog.sequence < kept || (catalog.sequence == kept && json != kept_json.as_slice()) {
                return Err(invalid(format!(
                    "the catalog served is sequence {}, and HeadStart already took {kept}: it is stale or replayed",
                    catalog.sequence
                )));
            }
            if catalog.sequence == kept {
                // The kept file already holds this catalog, checked with this key: nothing is written.
                return Ok(Taken { catalog, replaced: None });
            }
            None
        }
        Ok(None) => None,
        // Only a kept catalog that does not check out is replaced; one that cannot be read now
        // (held open by another program) stops the update, or a replay would slip past.
        Err(e @ Error::Invalid(_)) => Some(format!("the catalog kept before was replaced without a sequence check: {e}")),
        Err(e) => return Err(e),
    };
    let path = dir.join(CATALOG_FILE);
    let part = dir.join(format!("{CATALOG_FILE}.part"));
    let written = (|| {
        use std::io::Write;
        let mut file = std::fs::File::create(&part)?;
        file.write_all(signed)?;
        file.sync_all()
    })();
    if let Err(e) = written {
        // The write's error is the one reported; the part file it left is only tidied away.
        let _ = std::fs::remove_file(&part);
        return Err(Error::Io { what: format!("writing {}", part.display()), source: e });
    }
    std::fs::rename(&part, &path).map_err(|e| Error::Io { what: format!("renaming {} to {}", part.display(), path.display()), source: e })?;
    Ok(Taken { catalog, replaced })
}


fn read_kept(dir: &Path) -> Result<Option<(Vec<u8>, String)>, Error> {
    let path = dir.join(CATALOG_FILE);
    match std::fs::read(&path) {
        Ok(b) => Ok(Some((b, path.display().to_string()))),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(None),
        Err(e) => Err(Error::Io { what: format!("reading {}", path.display()), source: e }),
    }
}

/// The catalog kept in `dir`, its signature checked again, with its JSON; None when none is kept.

pub fn kept_catalog(dir: &Path, key: &str) -> Result<Option<(Catalog, Vec<u8>)>, Error> {
    let Some((signed, what)) = read_kept(dir)? else { return Ok(None) };
    let (catalog, json) = open_signed(&signed, key, &what)?;
    Ok(Some((catalog, json.to_vec())))
}

/// The kept catalog's sequence and JSON, read from the signed JSON without parsing the rest: a
/// catalog this build cannot parse (one a newer Headstart took before a downgrade) still holds
/// back a replay of an older one.

fn kept_sequence(dir: &Path, key: &str) -> Result<Option<(u64, Vec<u8>)>, Error> {
    let Some((signed, what)) = read_kept(dir)? else { return Ok(None) };
    let (signature, json) = split_signed(&signed)?;
    if !sign::verify(key, json, &signature)? {
        return Err(invalid(format!("{what}'s signature is not the catalog key's: it was not written by the catalog repo")));
    }
    let sequence = serde_json::from_slice::<serde_json::Value>(json)
        .ok()
        .and_then(|v| v.get("sequence").and_then(|s| s.as_u64()))
        .ok_or_else(|| invalid(format!("{what} is signed but has no sequence")))?;
    Ok(Some((sequence, json.to_vec())))
}

/// Downloads the catalog repo's catalog and takes it into `dir`.

pub fn update_catalog(dir: &Path) -> Result<Taken, Error> {
    let url = format!("https://{CATALOG_HOST}{CATALOG_PATH}");
    let answer = crate::net::get(CATALOG_HOST, CATALOG_PATH, MAX_CATALOG_BYTES).map_err(|e| invalid(format!("fetching {url}: {e}")))?;
    if answer.status != 200 {
        return Err(invalid(format!("{url} answered {}", answer.status)));
    }
    take_catalog(dir, sign::CATALOG_KEY, &answer.body)
}
