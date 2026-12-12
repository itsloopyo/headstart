// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Also compiled into headstart-cli's build script, which keeps the digest of the media source
// that headstart-cli sets up.

use sha2::{Digest, Sha256};

/// The SHA-256 of a DLL but for what signing it changes: its checksum, where its signature is,
/// and the signature. (Authenticode's own digest.) None for a file that is no DLL.
pub fn image_digest(file: &[u8]) -> Option<[u8; 32]> {
    let u16_at = |at: usize| Some(u16::from_le_bytes(file.get(at..at.checked_add(2)?)?.try_into().ok()?));
    let u32_at = |at: usize| Some(u32::from_le_bytes(file.get(at..at.checked_add(4)?)?.try_into().ok()?) as usize);
    let pe = u32_at(0x3c)?;
    if file.get(..2)? != b"MZ" || file.get(pe..pe.checked_add(4)?)? != b"PE\0\0" {
        return None;
    }
    let optional = pe + 24;
    let directories = match u16_at(optional)? {
        0x20b => optional + 112,
        0x10b => optional + 96,
        _ => return None,
    };
    let (checksum, signature) = (optional + 64, directories + 4 * 8);
    let end = match u32_at(signature)? {
        0 => file.len(),
        // Nothing may follow the signature unseen.
        at if at.checked_add(u32_at(signature + 4)?)? == file.len() => at,
        _ => return None,
    };
    let mut digest = Sha256::new();
    digest.update(file.get(..checksum)?);
    digest.update(file.get(checksum + 4..signature)?);
    digest.update(file.get(signature + 8..end)?);
    Some(digest.finalize().into())
}
