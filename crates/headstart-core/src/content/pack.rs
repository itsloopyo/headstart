// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! A pack: files in one brotli stream of a magic line, a line of JSON listing each file's path
//! and size, then the files' bytes in that order. scripts/pack.mjs writes them.

use std::collections::BTreeSet;
use std::fs::{File, OpenOptions};
use std::io::{BufReader, ErrorKind, Read, Write};
use std::path::Path;

use serde::Deserialize;

use crate::package::{check_path, store::io};
use crate::Error;

const MAGIC: &[u8] = b"headstart-pack 1\n";
/// Each far above any pack Headstart is released with.
const MAX_LIST: usize = 1024 * 1024;
const MAX_FILES: usize = 4096;
const MAX_BYTES: u64 = 512 * 1024 * 1024;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Listed {
    path: String,
    size: u64,
}

/// What a pack may hold.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Holds {
    /// Manifests and profiles: .toml files and nothing else.
    Profiles,
    /// The backends' other files: no .toml.
    Engines,
    /// The webcam tracker's files.
    Webcam,
}

pub(crate) fn is_toml(path: &Path) -> bool {
    path.extension().is_some_and(|e| e.eq_ignore_ascii_case("toml"))
}

/// Unpacks the pack at `pack` into the folder `into`, which must hold none of its files yet.
/// `Error::Invalid` is a pack that is wrong; anything else is the disk's.
pub fn unpack(pack: &Path, into: &Path, holds: Holds) -> Result<(), Error> {
    let what = pack.display().to_string();
    let bad = |why: String| Error::Invalid(format!("{what}: {why}"));
    let file = File::open(pack).map_err(io(format!("opening {what}")))?;
    let mut stream = brotli_decompressor::Decompressor::new(BufReader::new(file), 64 * 1024);

    let mut magic = [0u8; MAGIC.len()];
    read_all(&mut stream, &mut magic, &what)?;
    if magic != MAGIC {
        return Err(bad("it is not a pack this HeadStart reads".into()));
    }
    let mut list = Vec::new();
    loop {
        let mut byte = [0u8];
        read_all(&mut stream, &mut byte, &what)?;
        if byte[0] == b'\n' {
            break;
        }
        if list.len() == MAX_LIST {
            return Err(bad("its list of files is too long".into()));
        }
        list.push(byte[0]);
    }
    let list: Vec<Listed> = serde_json::from_slice(&list).map_err(|e| bad(format!("its list of files does not parse: {e}")))?;
    if list.len() > MAX_FILES {
        return Err(bad(format!("it lists {} files, and may hold {MAX_FILES}", list.len())));
    }
    let total = list.iter().try_fold(0u64, |sum, f| sum.checked_add(f.size)).filter(|t| *t <= MAX_BYTES);
    if total.is_none() {
        return Err(bad(format!("it lists more than {MAX_BYTES} bytes")));
    }
    let mut seen = BTreeSet::new();
    for f in &list {
        check_path(&f.path, &what)?;
        if !seen.insert(f.path.to_lowercase()) {
            return Err(bad(format!("it lists {} twice", f.path)));
        }
        let toml = is_toml(Path::new(&f.path));
        match holds {
            Holds::Profiles if !toml => return Err(bad(format!("{} is not a profile", f.path))),
            Holds::Engines if toml => return Err(bad(format!("{} is a profile, in a pack of engines", f.path))),
            _ => {}
        }
    }
    for f in &list {
        if let Some(inside) = Path::new(&f.path).ancestors().skip(1).find(|a| seen.contains(&a.to_string_lossy().to_lowercase())) {
            return Err(bad(format!("it lists {} as a file and as a folder", inside.display())));
        }
    }

    for f in &list {
        let to = into.join(&f.path);
        let dir = to.parent().expect("a pack's file is inside the folder it is unpacked into");
        std::fs::create_dir_all(dir).map_err(io(format!("making {}", dir.display())))?;
        let mut out = OpenOptions::new().write(true).create_new(true).open(&to).map_err(io(format!("making {}", to.display())))?;
        let mut left = f.size;
        let mut buf = [0u8; 64 * 1024];
        while left > 0 {
            let n = buf.len().min(usize::try_from(left).unwrap_or(usize::MAX));
            read_all(&mut stream, &mut buf[..n], &what)?;
            out.write_all(&buf[..n]).map_err(io(format!("writing {}", to.display())))?;
            left -= n as u64;
        }
        out.sync_all().map_err(io(format!("flushing {}", to.display())))?;
    }
    match stream.read(&mut [0u8]) {
        Ok(0) => Ok(()),
        Ok(_) => Err(bad("it holds more than it lists".into())),
        Err(e) => Err(unreadable(e, &what)),
    }
}

fn read_all(from: &mut impl Read, into: &mut [u8], what: &str) -> Result<(), Error> {
    from.read_exact(into).map_err(|e| unreadable(e, what))
}

/// A stream that is not brotli, or ends early, is a wrong pack; any other fault is the disk's.
fn unreadable(e: std::io::Error, what: &str) -> Error {
    match e.kind() {
        ErrorKind::InvalidData | ErrorKind::UnexpectedEof => Error::Invalid(format!("{what}: it does not unpack: {e}")),
        _ => Error::Io { what: format!("reading {what}"), source: e },
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;

    /// A pack holding `raw`, in a brotli stream of one uncompressed run after another.
    pub(crate) fn brotli_of(raw: &[u8]) -> Vec<u8> {
        // A bit writer for the stream's headers: WBITS 24, then uncompressed meta-blocks.
        struct Bits(Vec<u8>, u32);
        impl Bits {
            fn put(&mut self, value: u64, count: u32) {
                for i in 0..count {
                    if self.1 % 8 == 0 {
                        self.0.push(0);
                    }
                    *self.0.last_mut().unwrap() |= (((value >> i) & 1) as u8) << (self.1 % 8);
                    self.1 += 1;
                }
            }
            fn align(&mut self) {
                self.1 = self.0.len() as u32 * 8;
            }
        }
        let mut b = Bits(Vec::new(), 0);
        b.put(0b1111, 4);
        for chunk in raw.chunks(65536) {
            b.put(0, 1); // not the last meta-block
            b.put(0, 2); // its length in four nibbles
            b.put(chunk.len() as u64 - 1, 16);
            b.put(1, 1); // uncompressed
            b.align();
            b.0.extend_from_slice(chunk);
            b.align();
        }
        b.put(0b11, 2); // the last meta-block, empty
        b.0
    }

    pub(crate) fn pack_of(files: &[(&str, &[u8])]) -> Vec<u8> {
        let list: Vec<_> = files.iter().map(|(path, bytes)| serde_json::json!({ "path": path, "size": bytes.len() })).collect();
        listing(&serde_json::to_string(&list).unwrap(), &files.iter().flat_map(|(_, b)| b.to_vec()).collect::<Vec<_>>())
    }

    fn listing(list: &str, bytes: &[u8]) -> Vec<u8> {
        brotli_of(&[MAGIC, list.as_bytes(), b"\n", bytes].concat())
    }

    fn unpacked(bytes: &[u8], holds: Holds) -> Result<tempfile::TempDir, String> {
        let dir = tempfile::tempdir().unwrap();
        let file = dir.path().join("x.pack");
        std::fs::write(&file, bytes).unwrap();
        unpack(&file, &dir.path().join("out"), holds).map_err(|e| e.to_string())?;
        Ok(dir)
    }

    #[test]
    fn reads_the_pack_the_script_wrote() {
        let bytes = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/fixtures/pack/small.pack")).unwrap();
        let dir = unpacked(&bytes, Holds::Profiles).unwrap();
        let read = |p: &str| std::fs::read_to_string(dir.path().join("out").join(p)).unwrap();
        assert_eq!(read("unity/manifest.toml"), "name = \"unity\"\n");
        assert_eq!(read("unity/profiles/Game.toml"), "[game]\n");
    }

    #[test]
    fn a_file_larger_than_a_read_comes_out_whole() {
        let big: Vec<u8> = (0..200_000u32).map(|n| (n % 251) as u8).collect();
        let dir = unpacked(&pack_of(&[("a/b.dll", &big), ("a/empty.txt", b"")]), Holds::Engines).unwrap();
        assert!(std::fs::read(dir.path().join("out/a/b.dll")).unwrap() == big);
        assert_eq!(std::fs::read(dir.path().join("out/a/empty.txt")).unwrap(), b"");
    }

    #[test]
    fn a_pack_that_is_not_what_it_says_is_refused() {
        let refused = |bytes: &[u8], holds, why: &str| {
            let e = unpacked(bytes, holds).err().unwrap_or_else(|| panic!("taken, not refused for \"{why}\""));
            assert!(e.contains(why), "{e}");
        };
        for path in ["../x.dll", "/x.dll", "C:/x.dll", "a\\x.dll", "a/../x.dll", "CON", "a/x.dll.", ""] {
            refused(&pack_of(&[(path, b"x")]), Holds::Webcam, "path");
        }
        refused(&pack_of(&[("a/x.dll", b"x"), ("A/X.dll", b"y")]), Holds::Engines, "twice");
        refused(&pack_of(&[("a", b"x"), ("a/x.dll", b"y")]), Holds::Engines, "as a folder");
        refused(&pack_of(&[("a/x.dll", b"x")]), Holds::Profiles, "not a profile");
        refused(&pack_of(&[("a/x.TOML", b"x")]), Holds::Engines, "is a profile");
        refused(b"not brotli at all", Holds::Engines, "does not unpack");
        refused(&brotli_of(b"headstart-pack 2\n[]\n"), Holds::Engines, "not a pack");
        refused(&brotli_of(b"headstart-pack 1\n[]"), Holds::Engines, "does not unpack");
        refused(&listing("{}", b""), Holds::Engines, "does not parse");
        refused(&listing(r#"[{"path": "a", "size": 2}]"#, b"x"), Holds::Engines, "does not unpack");
        refused(&listing(r#"[{"path": "a", "size": 1}]"#, b"xy"), Holds::Engines, "more than it lists");
        refused(&listing(r#"[{"path": "a", "size": 99999999999}]"#, b"x"), Holds::Engines, "lists more than");
        refused(&listing(r#"[{"path": "a", "size": 18446744073709551615}, {"path": "b", "size": 2}]"#, b"x"), Holds::Engines, "lists more than");
        let many: Vec<_> = (0..=MAX_FILES).map(|n| serde_json::json!({ "path": format!("f{n}"), "size": 0 })).collect();
        refused(&listing(&serde_json::to_string(&many).unwrap(), b""), Holds::Engines, "may hold");
    }
}
