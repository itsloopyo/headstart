// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Making HeadStart's v4l2loopback device, which takes root, once: now, and at every start of the
//! computer by two files under /etc. A device OBS or the player set up stays as it is.

use std::fs::{self, File};
use std::io;
use std::os::fd::AsRawFd;
use std::path::{Path, PathBuf};
use std::process::Command;

use super::device::nodes;
use super::{loaded_version, new_enough};
use crate::NAME;

/// After the files v4l2loopback's own package may have (Fedora's is 98-v4l2loopback.conf), as the
/// last value of an option is the one the module gets.
const OPTIONS: &str = "modprobe.d/zz-headstart-camera.conf";
const LOAD: &str = "modules-load.d/headstart-camera.conf";

/// OBS writes its virtual camera to the first device it finds, whatever its label, so it gets one
/// of its own ahead of HeadStart's, with the label it would have made it with. Their numbers leave
/// /dev/video0, which some apps take unasked, to a real webcam: the module can load before its driver.
const OPTIONS_TEXT: &str = "# HeadStart Camera (https://github.com/itsloopyo/headstart). Uninstalling HeadStart deletes this file.\n\
options v4l2loopback devices=2 video_nr=40,41 exclusive_caps=1,1 card_label=\"OBS Virtual Camera,HeadStart Camera\"\n";
const LOAD_TEXT: &str = "# HeadStart Camera (https://github.com/itsloopyo/headstart). Uninstalling HeadStart deletes this file.\nv4l2loopback\n";

/// Where a person's own module options go, and where a package's do.
const THEIRS: [&str; 3] = ["/etc/modprobe.d", "/run/modprobe.d", "/usr/local/lib/modprobe.d"];
const PACKAGED: [&str; 2] = ["/usr/lib/modprobe.d", "/lib/modprobe.d"];

const ROOT_PATH: &str = "/usr/sbin:/usr/bin:/sbin:/bin";

/// How far this computer is from having the camera.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Setup {
    Ready,
    /// v4l2loopback is here, and [`install`] can make the device.
    Needed,
    /// The player has to install v4l2loopback first.
    NoModule,
    /// The version there is, empty where it does not say.
    OldModule(String),
}

pub fn check() -> io::Result<Setup> {
    let version = match loaded_version() {
        Some(version) => version,
        None => {
            let out = Command::new("modinfo").args(["-F", "version", "v4l2loopback"]).env("PATH", ROOT_PATH).output()?;
            if !out.status.success() {
                return Ok(Setup::NoModule);
            }
            String::from_utf8_lossy(&out.stdout).trim().to_string()
        }
    };
    Ok(if !new_enough(&version) {
        Setup::OldModule(version)
    } else if nodes()?.is_empty() {
        Setup::Needed
    } else {
        Setup::Ready
    })
}

/// Whether one of `dirs` has a line about v4l2loopback in a file that is not HeadStart's.
fn mentioned(dirs: &[&str]) -> io::Result<bool> {
    let own = Path::new(OPTIONS).file_name();
    for dir in dirs {
        let files = match fs::read_dir(dir) {
            Ok(files) => files,
            Err(e) if e.kind() == io::ErrorKind::NotFound => continue,
            Err(e) => return Err(e),
        };
        for file in files {
            let path = file?.path();
            if path.file_name() != own && path.extension().is_some_and(|e| e == "conf") && about_the_module(&String::from_utf8_lossy(&fs::read(&path)?)) {
                return Ok(true);
            }
        }
    }
    Ok(false)
}

fn about_the_module(text: &str) -> bool {
    text.lines().any(|l| {
        let mut words = l.split_whitespace();
        !l.trim_start().starts_with('#') && words.nth(1).is_some_and(|w| w.replace('-', "_") == "v4l2loopback")
    })
}

fn modprobe(args: &[&str]) -> Result<(), String> {
    let out = Command::new("modprobe").args(args).env("PATH", ROOT_PATH).output().map_err(|e| format!("running modprobe: {e}"))?;
    if out.status.success() {
        return Ok(());
    }
    Err(format!("modprobe {}: {}", args.join(" "), String::from_utf8_lossy(&out.stderr).trim()))
}

/// v4l2loopback.h's struct v4l2_loopback_config.
#[repr(C)]
struct Config {
    output_nr: i32,
    unused: i32,
    card_label: [u8; 32],
    sizes: [u32; 4],
    max_buffers: i32,
    max_openers: i32,
    debug: i32,
    announce_all_caps: i32,
}

const _: () = assert!(size_of::<Config>() == 72 && NAME.len() < 32);

/// The numbers v4l2loopback has had for these since 0.15.
const ADD: u64 = 1 << 30 | 72 << 16 | (b'~' as u64) << 8 | 1;
const REMOVE: u64 = 1 << 30 | 4 << 16 | (b'~' as u64) << 8 | 2;

const CONTROL: &str = "/dev/v4l2loopback";

fn number(node: &Path) -> Option<i32> {
    node.file_name()?.to_str()?.strip_prefix("video")?.parse().ok()
}

/// Past every video device there is: OBS writes to the first loopback device, which stays the one
/// it was.
fn free_number() -> io::Result<i32> {
    let mut highest = 9;
    for entry in fs::read_dir("/sys/class/video4linux")? {
        highest = highest.max(number(&entry?.path()).unwrap_or(0));
    }
    Ok(highest + 1)
}

fn add_device() -> Result<(), String> {
    let nr = free_number().map_err(|e| format!("listing the video devices: {e}"))?;
    let mut config = Config { output_nr: nr, unused: nr, card_label: [0; 32], sizes: [0; 4], max_buffers: 0, max_openers: 0, debug: 0, announce_all_caps: 0 };
    config.card_label[..NAME.len()].copy_from_slice(NAME.as_bytes());
    let control = File::open(CONTROL).map_err(|e| format!("opening {CONTROL}: {e}"))?;
    // SAFETY: the request's number is that of this struct, which lives through the call.
    if unsafe { libc::ioctl(control.as_raw_fd(), ADD as _, &config) } < 0 {
        return Err(format!("adding the camera: {}", io::Error::last_os_error()));
    }
    Ok(())
}

fn remove_device(node: &Path) -> io::Result<()> {
    let number = number(node).ok_or(io::ErrorKind::InvalidInput)?;
    let control = File::open(CONTROL)?;
    // SAFETY: the request takes the device's number by value.
    if unsafe { libc::ioctl(control.as_raw_fd(), REMOVE as _, libc::c_long::from(number)) } < 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(())
}

/// Whether the camera will be there after the computer restarts.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Installed {
    ForGood,
    /// The player has options of their own for v4l2loopback, which HeadStart's would change.
    UntilRestart,
}

/// Makes the camera. Run as root.
pub fn install() -> Result<Installed, String> {
    match check().map_err(|e| format!("looking for v4l2loopback: {e}"))? {
        Setup::NoModule => return Err("v4l2loopback is not installed".into()),
        Setup::OldModule(v) => return Err(format!("v4l2loopback {v} is too old to use safely")),
        Setup::Ready | Setup::Needed => {}
    }
    let lasts = if mentioned(&THEIRS).map_err(|e| format!("reading the module options: {e}"))? { Installed::UntilRestart } else { Installed::ForGood };
    if lasts == Installed::ForGood {
        for (path, text) in [(OPTIONS, OPTIONS_TEXT), (LOAD, LOAD_TEXT)] {
            let path = PathBuf::from("/etc").join(path);
            fs::create_dir_all(path.parent().expect("it is under /etc")).and_then(|()| fs::write(&path, text)).map_err(|e| format!("writing {}: {e}", path.display()))?;
        }
    }
    if loaded_version().is_none() {
        modprobe(&["v4l2loopback"])?;
    }
    if nodes().map_err(|e| format!("listing the video devices: {e}"))?.is_empty() {
        add_device()?;
    }
    Ok(lasts)
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Removed {
    Now,
    /// An app has the camera open. The files that make it at a start are gone.
    AtRestart,
}

/// Takes out all that [`install`] put in. Run as root.
pub fn remove() -> Result<Removed, String> {
    for path in [OPTIONS, LOAD] {
        let path = PathBuf::from("/etc").join(path);
        match fs::remove_file(&path) {
            Ok(()) => {}
            Err(e) if e.kind() == io::ErrorKind::NotFound => {}
            Err(e) => return Err(format!("deleting {}: {e}", path.display())),
        }
    }
    let nodes = nodes().map_err(|e| format!("listing the video devices: {e}"))?;
    if nodes.is_empty() {
        return Ok(Removed::Now);
    }
    // Loaded with HeadStart's options and no other's, the module goes too, with OBS's device. (While
    // an app has either open it does not, and HeadStart's device goes by itself.)
    let others = mentioned(&THEIRS).and_then(|t| Ok(t || mentioned(&PACKAGED)?)).map_err(|e| format!("reading the module options: {e}"))?;
    if !others && loaded_with_our_options() && modprobe(&["-r", "v4l2loopback"]).is_ok() {
        return Ok(Removed::Now);
    }
    let mut gone = Removed::Now;
    for node in &nodes {
        match remove_device(node) {
            Ok(()) => {}
            Err(e) if e.raw_os_error() == Some(libc::EBUSY) => gone = Removed::AtRestart,
            Err(e) => return Err(format!("removing {}: {e}", node.display())),
        }
    }
    Ok(gone)
}

/// The module shows no labels it was loaded with, so: two exclusive devices, which OBS does not ask
/// for, and those two the ones there are.
fn loaded_with_our_options() -> bool {
    let exclusive = fs::read_to_string("/sys/module/v4l2loopback/parameters/exclusive_caps").unwrap_or_default();
    let mut labels: Vec<String> = fs::read_dir("/sys/devices/virtual/video4linux")
        .into_iter()
        .flatten()
        .filter_map(|e| fs::read_to_string(e.ok()?.path().join("name")).ok())
        .map(|n| n.trim().to_string())
        .collect();
    labels.sort();
    exclusive.starts_with("Y,Y") && labels == [NAME, "OBS Virtual Camera"]
}

/// What to run to get a v4l2loopback new enough, on the distributions this knows.
pub fn how_to_get_it() -> Option<&'static str> {
    let release = fs::read_to_string("/etc/os-release").ok()?;
    get_it_on(&release, Path::new("/run/ostree-booted").exists())
}

fn get_it_on(os_release: &str, ostree: bool) -> Option<&'static str> {
    let field = |name: &str| os_release.lines().find_map(|l| l.strip_prefix(name)?.strip_prefix('=')).map_or("", |v| v.trim_matches('"'));
    let version: f64 = field("VERSION_ID").parse().unwrap_or(0.0);
    let like = |id: &str| field("ID") == id || field("ID_LIKE").split(' ').any(|l| l == id);
    // Mint and its like number themselves apart from the Ubuntu under them.
    let ubuntu = field("UBUNTU_CODENAME");
    if like("ubuntu") {
        return match ubuntu {
            "noble" => Some("sudo apt install linux-generic-hwe-24.04 linux-modules-v4l2loopback-generic-hwe-24.04"),
            _ if field("ID") == "ubuntu" && version >= 26.0 => Some("sudo apt install linux-modules-v4l2loopback-generic"),
            _ => None,
        };
    }
    if field("ID") == "debian" {
        return (version >= 13.0).then_some("sudo apt install v4l2loopback-dkms");
    }
    if like("fedora") {
        return Some(if ostree { "rpm-ostree install akmod-v4l2loopback" } else { "sudo dnf install akmod-v4l2loopback" });
    }
    like("arch").then_some("sudo pacman -S v4l2loopback-dkms")
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_person_s_own_options_for_the_module_are_seen() {
        assert!(about_the_module("options v4l2loopback devices=4\n"));
        assert!(about_the_module("# mine\n  blacklist v4l2loopback\n"));
        assert!(about_the_module("options v4l2-loopback x\noptions v4l2loopback video_nr=9"));
        assert!(!about_the_module("# options v4l2loopback devices=4\noptions snd_hda_intel model=auto\n"));
    }

    #[test]
    fn headstart_s_own_file_comes_after_a_package_s() {
        let name = |p: &str| p.rsplit('/').next().unwrap().to_string();
        assert!(*name(OPTIONS) > *"98-v4l2loopback.conf" && *name(OPTIONS) > *"v4l2loopback.conf");
        assert!(OPTIONS_TEXT.contains(&format!(",{NAME}\"")));
    }

    #[test]
    fn each_distribution_is_told_its_own_command() {
        let on = |text: &str, ostree| get_it_on(text, ostree).unwrap_or("none");
        assert!(on("ID=ubuntu\nID_LIKE=debian\nVERSION_ID=\"24.04\"\nUBUNTU_CODENAME=noble", false).contains("hwe-24.04"));
        assert!(on("ID=linuxmint\nID_LIKE=\"ubuntu debian\"\nVERSION_ID=\"22.1\"\nUBUNTU_CODENAME=noble", false).contains("hwe-24.04"));
        assert_eq!(on("ID=ubuntu\nID_LIKE=debian\nVERSION_ID=\"22.04\"\nUBUNTU_CODENAME=jammy", false), "none");
        assert_eq!(on("ID=ubuntu\nVERSION_ID=\"26.04\"\nUBUNTU_CODENAME=resolute", false), "sudo apt install linux-modules-v4l2loopback-generic");
        assert_eq!(on("ID=debian\nVERSION_ID=\"13\"", false), "sudo apt install v4l2loopback-dkms");
        assert_eq!(on("ID=debian\nVERSION_ID=\"12\"", false), "none");
        assert_eq!(on("ID=fedora\nVERSION_ID=43", false), "sudo dnf install akmod-v4l2loopback");
        assert_eq!(on("ID=bazzite\nID_LIKE=\"fedora\"\nVERSION_ID=43", true), "rpm-ostree install akmod-v4l2loopback");
        assert_eq!(on("ID=cachyos\nID_LIKE=arch", false), "sudo pacman -S v4l2loopback-dkms");
        assert_eq!(on("ID=nixos", false), "none");
    }
}
