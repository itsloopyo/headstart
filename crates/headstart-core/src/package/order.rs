// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The order Headstart leaves for a backend before injecting it: what package to load into
//! the game, with every placeholder already filled in. The backend reads its own process's
//! order as it starts and deletes it; with none it runs from its profiles. An order names
//! when its process started, so one left for an earlier process that had the same id is
//! told apart and not loaded.

use std::collections::BTreeMap;
use std::io::Write;
use std::path::{Path, PathBuf};

use serde::{Deserialize, Serialize};

use super::store::Installed;
use super::{fill, Kind};
use crate::game_files::Place;
use crate::Error;

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Order {
    pub id: String,
    pub version: String,
    /// The game process's creation time, as Windows' FILETIME, from [`crate::process::started`].
    pub process_started: u64,
    /// The package's folder.
    pub package: PathBuf,
    pub java_agent: Option<JavaAgentOrder>,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct JavaAgentOrder {
    /// The agent jar's full path.
    pub jar: PathBuf,
    pub properties: BTreeMap<String, String>,
}

impl Order {
    /// The order to load `installed` into the game, with paths as its JVM sees them.
    pub fn for_package(place: &Place, exe: &Path, pid: u32, installed: &Installed, port: u16) -> Result<Order, Error> {
        let started = crate::process::started(pid)?;
        #[cfg(target_os = "linux")]
        if !crate::process::is_native_java(pid) {
            return Self::with_paths(place, exe, started, installed, port, |path| {
                crate::inject::load_path(pid, &path).map(|(_, windows)| PathBuf::from(windows))
            });
        }
        Self::with_paths(place, exe, started, installed, port, Ok)
    }

    fn with_paths(
        place: &Place,
        exe: &Path,
        process_started: u64,
        installed: &Installed,
        port: u16,
        game_path: impl Fn(PathBuf) -> Result<PathBuf, Error>,
    ) -> Result<Order, Error> {
        let m = &installed.manifest;
        let data = place.package_data(exe)?;
        std::fs::create_dir_all(&data).map_err(|e| Error::Io { what: format!("making {}", data.display()), source: e })?;
        let data = game_path(data)?;
        let package = game_path(installed.dir.clone())?;
        let java_agent = match m.kind {
            Kind::JavaAgent => {
                let agent = m.java_agent.as_ref().expect("a checked java-agent manifest has [java_agent]");
                let properties = agent
                    .properties
                    .iter()
                    .map(|(k, v)| fill(v, &package, &data, port).map(|v| (k.clone(), v)))
                    .collect::<Result<_, _>>()
                    .map_err(Error::Invalid)?;
                let jar = game_path(installed.dir.join(&agent.jar))?;
                // The JVM reads anything after an '=' in an agent's jar path as its arguments.
                if jar.to_string_lossy().contains('=') {
                    return Err(Error::Invalid(format!("{} holds an '=', which a Java agent's jar path cannot", jar.display())));
                }
                Some(JavaAgentOrder { jar, properties })
            }
        };
        Ok(Order { id: m.id.clone(), version: m.version.clone(), process_started, package, java_agent })
    }
}

/// A new file at `path` in place of any there. A sandboxed game can write where its order and log
/// go, and a link it left there would be followed to a file of the player's.
pub(crate) fn write_new(path: &Path) -> std::io::Result<std::fs::File> {
    match std::fs::remove_file(path) {
        Err(e) if e.kind() != std::io::ErrorKind::NotFound => return Err(e),
        _ => std::fs::OpenOptions::new().write(true).create_new(true).open(path),
    }
}

/// Leaves `order` for the backend about to be injected into `pid`, or, with None, makes sure
/// no order is there: one left by an earlier process with the same id would be read as this one's.
pub fn prepare(place: &Place, pid: u32, order: Option<&Order>) -> Result<(), Error> {
    let path = place.order(crate::process::file_pid(pid)?);
    match order {
        Some(order) => {
            let dir = path.parent().expect("an order is inside a folder");
            std::fs::create_dir_all(dir).map_err(|e| Error::Io { what: format!("making {}", dir.display()), source: e })?;
            let text = toml::to_string(order).map_err(|e| Error::Invalid(format!("writing the order for process {pid}: {e}")))?;
            write_new(&path).and_then(|mut f| f.write_all(text.as_bytes())).map_err(|e| Error::Io { what: format!("writing {}", path.display()), source: e })
        }
        None => match std::fs::remove_file(&path) {
            Ok(()) => Ok(()),
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(()),
            Err(e) => Err(Error::Io { what: format!("deleting {}", path.display()), source: e }),
        },
    }
}

#[cfg(test)]
mod tests {
    use super::super::{tests as pkg, Catalog, Manifest};
    use super::*;
    use crate::game_files::{Known, DATA_DIR_FILE};

    fn installed(dir: &Path) -> Installed {
        let entry = Catalog::parse(&pkg::catalog_json(1)).unwrap().packages.remove(0);
        Installed { dir: dir.to_path_buf(), manifest: Manifest::parse(&pkg::manifest_toml("0.3.0"), &entry, "0.3.0").unwrap() }
    }

    #[test]
    fn an_order_names_the_jar_and_fills_the_data_folder() {
        let tmp = tempfile::tempdir().unwrap();
        let place = Place::Central(Known { roaming: tmp.path().join("Roaming"), local: tmp.path().join("Local") });
        let package = tmp.path().join("pkg");
        let order = Order::with_paths(&place, Path::new("PZ.exe"), 5, &installed(&package), 4242, Ok).unwrap();
        let data = place.package_data(Path::new("PZ.exe")).unwrap();
        assert!(data.is_dir());
        let agent = order.java_agent.as_ref().unwrap();
        assert_eq!(agent.jar, package.join("Mod.jar"));
        assert_eq!(agent.properties["mod.home"], data.to_string_lossy());
        assert_eq!(agent.properties["mod.port"], "4242");

        prepare(&place, 77, Some(&order)).unwrap();
        let back: Order = toml::from_str(&std::fs::read_to_string(place.order(77)).unwrap()).unwrap();
        assert_eq!(back, order);
        prepare(&place, 77, None).unwrap();
        assert!(!place.order(77).exists());
        prepare(&place, 77, None).unwrap();
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn wine_paths_are_filled_before_properties_are_joined() {
        let tmp = tempfile::tempdir().unwrap();
        let place = Place::Central(Known { roaming: tmp.path().join("Roaming"), local: tmp.path().join("Local") });
        let mut pkg = installed(&tmp.path().join("Mod files"));
        let props = &mut pkg.manifest.java_agent.as_mut().unwrap().properties;
        props.insert("args".into(), "/debug dir={package}".into());
        let order = Order::with_paths(&place, Path::new("PZ.exe"), 5, &pkg, 23000, |path| {
            Ok(format!(r"Y:\{}", path.strip_prefix(tmp.path()).unwrap().display().to_string().replace('/', "\\")).into())
        }).unwrap();
        let agent = order.java_agent.unwrap();
        assert_eq!(agent.jar, Path::new(r"Y:\Mod files\Mod.jar"));
        assert_eq!(agent.properties["args"], r"/debug dir=Y:\Mod files");
        assert_eq!(agent.properties["mod.port"], "23000");
        assert!(agent.properties["mod.home"].starts_with(r"Y:\Local\"));
    }

    /// native/java's tests read the same file, so both languages agree on what an order holds.
    #[test]
    fn an_order_is_written_as_the_fixture_the_java_backend_reads() {
        let order = Order {
            id: "zomboid".into(),
            version: "0.3.0".into(),
            process_started: 134070912000000000,
            package: PathBuf::from(r"C:\Users\p\pkg\zomboid\0.3.0"),
            java_agent: Some(JavaAgentOrder {
                jar: PathBuf::from(r"C:\Users\p\pkg\zomboid\0.3.0\Mod.jar"),
                properties: [
                    ("cameraunlock.zomboid.gameDirectory".to_string(), r"C:\Users\p\games\PZ".to_string()),
                    ("z.empty".to_string(), String::new()),
                ]
                .into(),
            }),
        };
        let fixture = Path::new(env!("CARGO_MANIFEST_DIR")).join("tests/fixtures/order/order.toml");
        assert_eq!(toml::to_string(&order).unwrap(), std::fs::read_to_string(fixture).unwrap());
    }

    #[cfg(unix)]
    #[test]
    fn a_link_left_where_a_file_goes_is_not_followed() {
        let tmp = tempfile::tempdir().unwrap();
        let (file, link) = (tmp.path().join("player's"), tmp.path().join("7.toml"));
        std::fs::write(&file, "kept").unwrap();
        std::os::unix::fs::symlink(&file, &link).unwrap();
        write_new(&link).unwrap().write_all(b"order").unwrap();
        assert_eq!(std::fs::read_to_string(&file).unwrap(), "kept");
        assert_eq!(std::fs::read_to_string(&link).unwrap(), "order");
    }

    #[test]
    fn a_jar_path_with_an_equals_sign_is_refused() {
        let tmp = tempfile::tempdir().unwrap();
        let place = Place::Central(Known { roaming: tmp.path().join("Roaming"), local: tmp.path().join("Local") });
        let e = Order::with_paths(&place, Path::new("PZ.exe"), 5, &installed(&tmp.path().join("a=b")), 4242, Ok).unwrap_err().to_string();
        assert!(e.contains("'='"), "{e}");
    }

    #[test]
    fn a_rig_s_order_goes_in_its_data_dir_folder() {
        let tmp = tempfile::tempdir().unwrap();
        let folder = tmp.path().join("rig");
        let place = Place::DataDir { file: tmp.path().join(DATA_DIR_FILE), folder: folder.clone() };
        let order = Order::with_paths(&place, Path::new("PZ.exe"), 5, &installed(&tmp.path().join("pkg")), 4242, Ok).unwrap();
        prepare(&place, 9, Some(&order)).unwrap();
        assert!(folder.join("UniversalHeadTracking.9.order.toml").is_file());
        assert!(folder.join("UniversalHeadTracking.PZ").is_dir());
    }
}
