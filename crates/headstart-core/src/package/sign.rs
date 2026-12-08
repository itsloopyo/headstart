// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The catalog's signature: ECDSA P-256 over SHA-256 of the catalog's JSON, as `openssl dgst
//! -sha256 -sign` writes it (DER), checked with Windows' own CNG, and on Linux with the p256
//! crate.

use sha2::{Digest, Sha256};
#[cfg(windows)]
use windows_sys::Win32::Security::Cryptography::{
    BCryptCloseAlgorithmProvider, BCryptDestroyKey, BCryptImportKeyPair, BCryptOpenAlgorithmProvider, BCryptVerifySignature,
    BCRYPT_ALG_HANDLE, BCRYPT_ECCKEY_BLOB, BCRYPT_ECCPUBLIC_BLOB, BCRYPT_ECDSA_P256_ALGORITHM, BCRYPT_ECDSA_PUBLIC_P256_MAGIC,
    BCRYPT_KEY_HANDLE,
};

use crate::Error;

/// The catalog repo's public key (itsloopyo/cameraunlock-catalog, secret CATALOG_SIGNING_KEY): the
/// point's X then Y, 32 bytes each.
pub const CATALOG_KEY: &str = "c7fb86120dd5dd3fbecdca8a1023d34f3aad5197cfcf5f3c21dc5a84d8218ee169329fce31c478b68b248fe127c55faff2fc51b2c7eed98c2589038b73c7db07";

#[cfg(windows)]
const STATUS_INVALID_SIGNATURE: i32 = 0xC000_A000_u32 as i32;

const DER_INTEGER: u8 = 0x02;
const DER_SEQUENCE: u8 = 0x30;

fn hex(text: &str) -> Result<Vec<u8>, Error> {
    let not_hex = || Error::Invalid(format!("the key \"{text}\" is not hex"));
    let digits: Vec<u8> = text.chars().map(|c| c.to_digit(16).map(|d| d as u8)).collect::<Option<_>>().ok_or_else(not_hex)?;
    if digits.len() % 2 != 0 {
        return Err(not_hex());
    }
    Ok(digits.chunks_exact(2).map(|pair| pair[0] << 4 | pair[1]).collect())
}

/// One DER INTEGER as 32 big-endian bytes, and what follows it.
fn integer(der: &[u8]) -> Option<([u8; 32], &[u8])> {
    let (&tag, rest) = der.split_first()?;
    let (&len, rest) = rest.split_first()?;
    let len = len as usize;
    if tag != DER_INTEGER || len == 0 || len > 33 || rest.len() < len {
        return None;
    }
    let (value, rest) = rest.split_at(len);
    // DER keeps a leading zero only to clear the sign bit.
    if value.len() > 1 && value[0] == 0 && value[1] & 0x80 == 0 {
        return None;
    }
    let value = if value.len() == 33 {
        if value[0] != 0 {
            return None;
        }
        &value[1..]
    } else {
        value
    };
    let mut out = [0u8; 32];
    out[32 - value.len()..].copy_from_slice(value);
    Some((out, rest))
}

/// A DER ECDSA signature, `SEQUENCE { INTEGER r, INTEGER s }`, as CNG's r then s.
fn raw_signature(der: &[u8]) -> Option<[u8; 64]> {
    let (&tag, rest) = der.split_first()?;
    let (&len, body) = rest.split_first()?;
    if tag != DER_SEQUENCE || len as usize != body.len() {
        return None;
    }
    let (r, rest) = integer(body)?;
    let (s, rest) = integer(rest)?;
    if !rest.is_empty() {
        return None;
    }
    let mut out = [0u8; 64];
    out[..32].copy_from_slice(&r);
    out[32..].copy_from_slice(&s);
    Some(out)
}

/// Whether `signature` is `key`'s (hex X then Y) over `data`. Errors are for a key or a
/// signature that is not well formed, or CNG failing; a signature that does not match is `false`.
pub fn verify(key: &str, data: &[u8], signature: &[u8]) -> Result<bool, Error> {
    let point = hex(key)?;
    if point.len() != 64 {
        return Err(Error::Invalid(format!("the key holds {} bytes, and a P-256 point is 64", point.len())));
    }
    let Some(sig) = raw_signature(signature) else {
        return Err(Error::Invalid(format!("the signature ({} bytes) is not a DER ECDSA signature", signature.len())));
    };
    let hash = Sha256::digest(data);
    check(&point, &hash, &sig)
}

/// The signature `sig` (r then s) of the SHA-256 `hash` checked against the point `point`.
#[cfg(not(windows))]
fn check(point: &[u8], hash: &[u8], sig: &[u8; 64]) -> Result<bool, Error> {
    use p256::ecdsa::signature::hazmat::PrehashVerifier;
    use p256::ecdsa::{Signature, VerifyingKey};
    let mut sec1 = Vec::with_capacity(65);
    sec1.push(0x04);
    sec1.extend_from_slice(point);
    let key = VerifyingKey::from_sec1_bytes(&sec1).map_err(|_| Error::Invalid("the key is not a point on P-256".into()))?;
    // r or s out of range is a signature that does not match, as CNG says of one.
    let Ok(signature) = Signature::from_slice(sig) else { return Ok(false) };
    Ok(key.verify_prehash(hash, &signature).is_ok())
}

/// The signature `sig` (r then s) of the SHA-256 `hash` checked against the point `point`.
#[cfg(windows)]
fn check(point: &[u8], hash: &[u8], sig: &[u8; 64]) -> Result<bool, Error> {
    let mut blob = Vec::with_capacity(8 + 64);
    blob.extend_from_slice(&BCRYPT_ECDSA_PUBLIC_P256_MAGIC.to_le_bytes());
    blob.extend_from_slice(&32u32.to_le_bytes());
    blob.extend_from_slice(point);
    debug_assert_eq!(std::mem::size_of::<BCRYPT_ECCKEY_BLOB>(), 8);
    let cng = |what: &str, status: i32| Error::Invalid(format!("Windows' CNG failed {what} with NTSTATUS {:#010x}", status as u32));
    // SAFETY: every buffer outlives the call it is passed to, and each handle CNG gives is
    // released once, below.
    unsafe {
        let mut alg: BCRYPT_ALG_HANDLE = std::ptr::null_mut();
        let status = BCryptOpenAlgorithmProvider(&mut alg, BCRYPT_ECDSA_P256_ALGORITHM, std::ptr::null(), 0);
        if status != 0 {
            return Err(cng("opening ECDSA P-256", status));
        }
        let mut handle: BCRYPT_KEY_HANDLE = std::ptr::null_mut();
        let status = BCryptImportKeyPair(alg, std::ptr::null_mut(), BCRYPT_ECCPUBLIC_BLOB, &mut handle, blob.as_ptr(), blob.len() as u32, 0);
        if status != 0 {
            BCryptCloseAlgorithmProvider(alg, 0);
            return Err(cng("reading the key", status));
        }
        let status = BCryptVerifySignature(handle, std::ptr::null(), hash.as_ptr(), hash.len() as u32, sig.as_ptr(), sig.len() as u32, 0);
        BCryptDestroyKey(handle);
        BCryptCloseAlgorithmProvider(alg, 0);
        match status {
            0 => Ok(true),
            STATUS_INVALID_SIGNATURE => Ok(false),
            other => Err(cng("checking the signature", other)),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::path::PathBuf;

    fn fixture(name: &str) -> Vec<u8> {
        std::fs::read(PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("tests/fixtures/catalog").join(name)).unwrap()
    }

    fn test_key() -> String {
        String::from_utf8(fixture("test-key.hex")).unwrap().trim().to_string()
    }

    #[test]
    fn a_catalog_signed_with_openssl_checks_out() {
        assert!(verify(&test_key(), &fixture("catalog.json"), &fixture("catalog.json.sig")).unwrap());
    }

    #[test]
    fn a_changed_catalog_or_another_key_does_not() {
        let mut changed = fixture("catalog.json");
        changed[10] ^= 1;
        assert!(!verify(&test_key(), &changed, &fixture("catalog.json.sig")).unwrap());
        assert!(!verify(CATALOG_KEY, &fixture("catalog.json"), &fixture("catalog.json.sig")).unwrap());
    }

    /// published.signed is a copy of the catalog repo's catalog.signed.
    #[test]
    fn the_published_catalog_checks_out_with_the_key_headstart_holds() {
        let signed = fixture("published.signed");
        let (sig, json) = crate::package::split_signed(&signed).unwrap();
        assert!(verify(CATALOG_KEY, json, &sig).unwrap());
    }

    #[test]
    fn a_signature_that_is_not_der_is_an_error() {
        let mut sig = fixture("catalog.json.sig");
        sig[0] = 0x31;
        assert!(verify(&test_key(), &fixture("catalog.json"), &sig).is_err());
        assert!(verify(&test_key(), &fixture("catalog.json"), &[]).is_err());
        assert!(verify("abc", &fixture("catalog.json"), &fixture("catalog.json.sig")).is_err());
    }

    #[test]
    fn a_key_that_is_not_hex_is_an_error_whatever_its_characters() {
        assert_eq!(hex("0aFF").unwrap(), [0x0a, 0xff]);
        for key in ["é0", "aé", "0é0", "+f", "zz", "abc", "0 "] {
            assert_eq!(hex(key).unwrap_err().to_string(), format!("the key \"{key}\" is not hex"), "{key}");
        }
    }

    /// A fixture catalog and its signature as one `catalog.signed` file.
    fn signed(name: &str, sig: &str) -> Vec<u8> {
        let hex: String = fixture(sig).iter().map(|b| format!("{b:02x}")).collect();
        [hex.into_bytes(), b"\n".to_vec(), fixture(name)].concat()
    }

    #[test]
    fn a_catalog_is_taken_only_signed_and_never_older_than_the_last() {
        let tmp = tempfile::tempdir().unwrap();
        let dir = tmp.path();
        let take = |name: &str| super::super::take_catalog(dir, &test_key(), &signed(name, &format!("{name}.sig")));
        assert_eq!(take("catalog.json").unwrap().catalog.sequence, 3);
        assert_eq!(take("catalog.json").unwrap().catalog.sequence, 3, "the same catalog again is taken");
        let stale = take("catalog-2.json").unwrap_err().to_string();
        assert!(stale.contains("sequence 2") && stale.contains("stale"), "{stale}");
        assert!(take("catalog-3b.json").is_err(), "another catalog under a sequence already taken");
        assert_eq!(take("catalog-4.json").unwrap().catalog.sequence, 4);
        let (kept, json) = super::super::kept_catalog(dir, &test_key()).unwrap().unwrap();
        assert_eq!((kept.sequence, json), (4, fixture("catalog-4.json")));
        let forged = super::super::take_catalog(dir, &test_key(), &signed("catalog-4.json", "catalog.json.sig"));
        assert!(forged.unwrap_err().to_string().contains("signature"));
        let file = dir.join(super::super::CATALOG_FILE);
        std::fs::write(&file, signed("catalog-4.json", "catalog.json.sig")).unwrap();
        assert!(super::super::kept_catalog(dir, &test_key()).is_err(), "a kept catalog changed on disk");
        let taken = take("catalog-2.json").unwrap();
        assert_eq!(taken.catalog.sequence, 2, "a kept catalog that no longer checks out does not block the next");
        assert!(taken.replaced.unwrap().contains("signature"));
        assert!(take("catalog-2.json").unwrap().replaced.is_none());
    }

    #[test]
    fn a_kept_catalog_this_build_cannot_read_still_holds_back_an_older_one() {
        let tmp = tempfile::tempdir().unwrap();
        let dir = tmp.path();
        let key = String::from_utf8(fixture("downgrade-key.hex")).unwrap().trim().to_string();
        // A newer Headstart took a schema 2 catalog before the player went back to this build.
        std::fs::write(dir.join(super::super::CATALOG_FILE), signed("downgrade-schema-2.json", "downgrade-schema-2.json.sig")).unwrap();
        assert!(super::super::kept_catalog(dir, &key).is_err());
        let older = super::super::take_catalog(dir, &key, &signed("downgrade-5.json", "downgrade-5.json.sig"));
        let e = older.unwrap_err().to_string();
        assert!(e.contains("sequence 5") && e.contains("already took 9"), "{e}");
    }

    #[test]
    fn a_catalog_file_must_lead_with_a_hex_signature() {
        for bad in [&b"no newline"[..], b"\n{}", b"abc\n{}", b"zz\n{}"] {
            assert!(super::super::split_signed(bad).is_err(), "{:?}", String::from_utf8_lossy(bad));
        }
        let (sig, json) = super::super::split_signed(b"0aFF\n{\"x\": 1}\n").unwrap();
        assert_eq!((sig, json), (vec![0x0a, 0xff], &b"{\"x\": 1}\n"[..]));
    }

    #[test]
    fn short_integers_are_padded_and_a_needless_zero_is_refused() {
        let der = [0x30, 0x06, 0x02, 0x01, 0x05, 0x02, 0x01, 0x07];
        let raw = raw_signature(&der).unwrap();
        assert_eq!((raw[31], raw[63]), (5, 7));
        assert!(raw_signature(&[0x30, 0x07, 0x02, 0x02, 0x00, 0x05, 0x02, 0x01, 0x07]).is_none());
    }
}
