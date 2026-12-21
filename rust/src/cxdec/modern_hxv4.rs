//! Modern Hxv4 "Special" index family: XChaCha20-Poly1305 authenticated index
//! table, strict native object parser and the engine-side SipHash/BLAKE2s
//! lookup hashes. Ported from `xp3-brute` (MIT License, see LICENSE-cxdec-tools
//! and NOTICE in the repository history / docs).

use crate::cxdec::compat_error::{Error, Result};
use chacha20poly1305::{KeyInit, XChaCha20Poly1305, XNonce, aead::Aead};
use flate2::read::ZlibDecoder;
use std::collections::{BTreeMap, HashMap};
use std::io::Read;

const HXV4_SALT: &str = "xp3hnp";
const HXV4_INDEX_MAX_UNCOMPRESSED: usize = 256 * 1024 * 1024;

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Hxv4IndexKeys {
    /// XChaCha20-Poly1305 key protecting the out-of-line Hxv4 table.
    pub key: [u8; 32],
    /// Selected 24-byte XChaCha20 nonce for this archive descriptor.
    /// The caller is responsible for selecting nonce0/nonce1 from the
    /// descriptor flag when both are known.
    pub nonce: [u8; 24],
}

impl Hxv4IndexKeys {
    pub fn from_hex(key: &str, nonce: &str) -> Result<Self> {
        Ok(Self {
            key: parse_hex_array::<32>(key)?,
            nonce: parse_hex_array::<24>(nonce)?,
        })
    }
}

/// HXV4 selects one of two 24-byte XChaCha nonces with descriptor bit 0.
/// Callers that already recovered both nonce slots should use this selector
/// rather than guessing from archive position or filename.
pub fn hxv4_special_nonce_slot(flags: u16) -> usize {
    (flags & 1) as usize
}

/// Return the authenticated 16-byte tag stored at the front of an HXV4
/// Special payload.  The remaining bytes are XChaCha20 ciphertext.
pub fn hxv4_special_tag(blob: &[u8]) -> Option<[u8; 16]> {
    let raw = blob.get(..16)?;
    let mut tag = [0u8; 16];
    tag.copy_from_slice(raw);
    Some(tag)
}

/// Return an explicit HXV4 `startup.tjs` entry when this archive actually
/// contains one.  `startup.tjs` is a bootstrap anchor of the main/data archive,
/// not a family-wide invariant: voice/image/etc. XP3 files must never have an
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Hxv4IndexEntry {
    /// Zero-based record number in the decoded Special table.
    pub record_index: usize,
    /// Raw first 64-bit integer from the authenticated Special record.
    ///
    /// Native `sub_10005850` consumes this integer as two independent dwords:
    /// the low dword is the synthetic XP3 lookup id, while the high dword is a
    /// packed locator/control value.
    pub packed: u64,
    /// High 16 bits of `packed >> 32`; selects the archive slot.
    pub archive_slot: u16,
    /// Low 16 bits of `packed >> 32`. `sub_10005850` writes this value to the
    /// fourth output parameter and `sub_10013CF0` uses bit 0 as `open_flag`.
    /// The historical field name is retained for API compatibility.
    pub filter_flag: u16,
    /// Low 32 bits of `packed`. This is passed to `sub_100179A0` and encoded as
    /// the synthetic Unicode XP3 `info` name.
    pub id: u64,
    pub entry_key: u64,
    pub path_hash: [u8; 8],
    pub name_hash: [u8; 32],
    pub path: Option<String>,
    pub name: Option<String>,
}

impl Hxv4IndexEntry {
    pub fn path_hash_hex(&self) -> String {
        hex_upper(&self.path_hash)
    }
    pub fn name_hash_hex(&self) -> String {
        hex_upper(&self.name_hash)
    }
    pub fn display_path(&self) -> String {
        let path = self.path.clone().unwrap_or_else(|| self.path_hash_hex());
        let name = self.name.clone().unwrap_or_else(|| self.name_hash_hex());
        if path == "/" || path.is_empty() {
            name
        } else {
            format!("{}/{}", path.trim_end_matches('/'), name)
        }
    }
}

#[derive(Clone, Debug, Default)]
pub struct Hxv4Index {
    pub entries: Vec<Hxv4IndexEntry>,
    pub decompressed_size: usize,
}

impl Hxv4Index {
    pub fn by_id(&self) -> HashMap<u64, &Hxv4IndexEntry> {
        self.entries
            .iter()
            .filter(|entry| entry.archive_slot == 0)
            .map(|entry| (entry.id, entry))
            .collect()
    }
}

pub fn decrypt_hxv4_special_plaintext(blob: &[u8], keys: &Hxv4IndexKeys) -> Result<Vec<u8>> {
    if blob.len() < 21 {
        return Err(Error::format("Hxv4 special index is too short"));
    }
    let cipher = XChaCha20Poly1305::new_from_slice(&keys.key)
        .map_err(|_| Error::invalid("invalid Hxv4 XChaCha20 key length"))?;
    let mut sealed = Vec::with_capacity(blob.len());
    sealed.extend_from_slice(&blob[16..]);
    sealed.extend_from_slice(&blob[..16]);
    cipher
        .decrypt(XNonce::from_slice(&keys.nonce), sealed.as_ref())
        .map_err(|_| Error::format("Hxv4 XChaCha20-Poly1305 authentication failed"))
}

/// Authenticate, decrypt, and zlib-decompress the Hxv4 Special index.
pub fn decrypt_hxv4_special_payload(blob: &[u8], keys: &Hxv4IndexKeys) -> Result<Vec<u8>> {
    let decrypted = decrypt_hxv4_special_plaintext(blob, keys)?;
    if decrypted.len() <= 4 {
        return Err(Error::format("Hxv4 special-index plaintext is truncated"));
    }

    let expected = u32::from_le_bytes(decrypted[..4].try_into().unwrap()) as usize;
    if expected == 0 || expected > HXV4_INDEX_MAX_UNCOMPRESSED {
        return Err(Error::format(format!(
            "Hxv4 special-index uncompressed size is unreasonable: {expected}"
        )));
    }
    let mut decoder =
        ZlibDecoder::new(&decrypted[4..]).take(HXV4_INDEX_MAX_UNCOMPRESSED as u64 + 1);
    let mut inflated = Vec::with_capacity(expected.min(16 * 1024 * 1024));
    decoder
        .read_to_end(&mut inflated)
        .map_err(|e| Error::format(format!("Hxv4 special-index zlib failed: {e}")))?;
    if inflated.len() > HXV4_INDEX_MAX_UNCOMPRESSED {
        return Err(Error::format(
            "Hxv4 special-index decompressed size is unreasonable",
        ));
    }
    if inflated.len() != expected {
        return Err(Error::format(format!(
            "Hxv4 special-index size mismatch: got {}, expected {}",
            inflated.len(),
            expected
        )));
    }
    Ok(inflated)
}

pub fn decrypt_hxv4_special_index(blob: &[u8], keys: &Hxv4IndexKeys) -> Result<Hxv4Index> {
    let inflated = decrypt_hxv4_special_payload(blob, keys)?;
    let mut cursor = Cursor::new(&inflated);
    let root = read_hx_object(&mut cursor, 0)?;
    if cursor.pos != inflated.len() {
        return Err(Error::format(format!(
            "Hxv4 index deserializer left {} trailing bytes",
            inflated.len() - cursor.pos
        )));
    }
    let entries = extract_hx_index_entries(&root)?;
    Ok(Hxv4Index {
        entries,
        decompressed_size: inflated.len(),
    })
}

#[derive(Clone, Debug)]
#[allow(dead_code)]
enum HxObject {
    Null,
    String(String),
    Bytes(Vec<u8>),
    Int(i64),
    Float(f64),
    Array(Vec<HxObject>),
    Dict(BTreeMap<String, HxObject>),
}

struct Cursor<'a> {
    data: &'a [u8],
    pos: usize,
}
impl<'a> Cursor<'a> {
    fn new(data: &'a [u8]) -> Self {
        Self { data, pos: 0 }
    }
    fn take(&mut self, n: usize) -> Result<&'a [u8]> {
        if n > self.data.len().saturating_sub(self.pos) {
            return Err(Error::format("truncated Hxv4 index object"));
        }
        let out = &self.data[self.pos..self.pos + n];
        self.pos += n;
        Ok(out)
    }
    fn remaining(&self) -> usize {
        self.data.len().saturating_sub(self.pos)
    }
    fn u8(&mut self) -> Result<u8> {
        Ok(self.take(1)?[0])
    }
    fn be_i32(&mut self) -> Result<i32> {
        Ok(i32::from_be_bytes(self.take(4)?.try_into().unwrap()))
    }
    fn be_i64(&mut self) -> Result<i64> {
        Ok(i64::from_be_bytes(self.take(8)?.try_into().unwrap()))
    }
}

fn read_hx_object(cursor: &mut Cursor<'_>, depth: usize) -> Result<HxObject> {
    if depth > 128 {
        return Err(Error::format("Hxv4 index nesting limit exceeded"));
    }
    match cursor.u8()? {
        0x00 | 0x01 => Ok(HxObject::Null),
        0x02 => Ok(HxObject::String(read_hx_string(cursor)?)),
        0x03 => {
            let count = checked_count(cursor.be_i32()?, "Hxv4 byte array")?;
            Ok(HxObject::Bytes(cursor.take(count)?.to_vec()))
        }
        0x04 => Ok(HxObject::Int(cursor.be_i64()?)),
        0x05 => Ok(HxObject::Float(f64::from_bits(cursor.be_i64()? as u64))),
        0x81 => {
            let count = checked_count(cursor.be_i32()?, "Hxv4 array")?;
            if count > 2_000_000 || count > cursor.remaining() {
                return Err(Error::format("Hxv4 array count is unreasonable"));
            }
            let mut out = Vec::with_capacity(count);
            for _ in 0..count {
                out.push(read_hx_object(cursor, depth + 1)?);
            }
            Ok(HxObject::Array(out))
        }
        0xC1 => {
            let count = checked_count(cursor.be_i32()?, "Hxv4 dictionary")?;
            if count > 1_000_000 || count > cursor.remaining() / 2 {
                return Err(Error::format("Hxv4 dictionary count is unreasonable"));
            }
            let mut out = BTreeMap::new();
            for _ in 0..count {
                let name = read_hx_string(cursor)?;
                let value = read_hx_object(cursor, depth + 1)?;
                out.insert(name, value);
            }
            Ok(HxObject::Dict(out))
        }
        other => Err(Error::format(format!(
            "unknown Hxv4 index object type 0x{other:02x}"
        ))),
    }
}

fn read_hx_string(cursor: &mut Cursor<'_>) -> Result<String> {
    let chars = checked_count(cursor.be_i32()?, "Hxv4 string")?;
    let bytes = chars
        .checked_mul(2)
        .ok_or_else(|| Error::format("Hxv4 string length overflow"))?;
    let raw = cursor.take(bytes)?;
    let words: Vec<u16> = raw
        .chunks_exact(2)
        .map(|p| u16::from_be_bytes([p[0], p[1]]))
        .collect();
    Ok(String::from_utf16_lossy(&words))
}

fn checked_count(value: i32, what: &str) -> Result<usize> {
    if value < 0 {
        return Err(Error::format(format!("negative {what} length")));
    }
    Ok(value as usize)
}

fn extract_hx_index_entries(root: &HxObject) -> Result<Vec<Hxv4IndexEntry>> {
    let HxObject::Array(root) = root else {
        return Err(Error::format("Hxv4 root object is not an array"));
    };
    if root.len() % 2 != 0 {
        return Err(Error::format("Hxv4 root array has odd pair count"));
    }

    let mut out = Vec::new();
    for pair in root.chunks_exact(2) {
        let HxObject::Bytes(path_hash) = &pair[0] else {
            return Err(Error::format("Hxv4 path hash is not an octet value"));
        };
        if path_hash.len() != 8 {
            return Err(Error::format(format!(
                "Hxv4 path hash has {} bytes, expected 8",
                path_hash.len()
            )));
        }
        let HxObject::Array(dir) = &pair[1] else {
            return Err(Error::format("Hxv4 path group is not an array"));
        };
        if dir.len() % 2 != 0 {
            return Err(Error::format("Hxv4 path group has odd pair count"));
        }

        let mut path = [0u8; 8];
        path.copy_from_slice(path_hash);
        for entry_pair in dir.chunks_exact(2) {
            let HxObject::Bytes(name_hash) = &entry_pair[0] else {
                return Err(Error::format("Hxv4 filename hash is not an octet value"));
            };
            if name_hash.len() != 32 {
                return Err(Error::format(format!(
                    "Hxv4 filename hash has {} bytes, expected 32",
                    name_hash.len()
                )));
            }
            let HxObject::Array(info) = &entry_pair[1] else {
                return Err(Error::format("Hxv4 record metadata is not an array"));
            };
            if info.len() != 2 {
                return Err(Error::format(format!(
                    "Hxv4 record metadata has {} values, expected 2",
                    info.len()
                )));
            }
            let HxObject::Int(packed) = &info[0] else {
                return Err(Error::format("Hxv4 packed locator is not an integer"));
            };
            let HxObject::Int(entry_key) = &info[1] else {
                return Err(Error::format("Hxv4 entry key is not an integer"));
            };
            if *packed < 0 {
                return Err(Error::format("Hxv4 packed locator is negative"));
            }

            let packed = *packed as u64;
            // `sub_10005850` proves the 64-bit layout: EAX (low32) is fed to
            // `sub_100179A0` to construct the fake XP3 name; EDX (high32) is
            // split into archive_slot=high16 and the per-entry local value=low16.
            let id = packed & 0xffff_ffff;
            let native_locator = (packed >> 32) as u32;
            let archive_slot = (native_locator >> 16) as u16;
            let filter_flag = native_locator as u16;
            let mut name = [0u8; 32];
            name.copy_from_slice(name_hash);
            out.push(Hxv4IndexEntry {
                record_index: out.len(),
                packed,
                archive_slot,
                filter_flag,
                id,
                entry_key: *entry_key as u64,
                path_hash: path,
                name_hash: name,
                path: None,
                name: None,
            });
        }
    }

    if out.is_empty() {
        return Err(Error::format("Hxv4 index contains no records"));
    }
    out.sort_by_key(|entry| (entry.archive_slot, entry.id, entry.record_index));
    Ok(out)
}

/// Hash a candidate Hxv4 directory/path name exactly as the known engine-side
/// implementation does: SipHash-2-4 with a zero key over UTF-16LE plus the
/// `xp3hnp` salt, followed by byte reversal.  `/` is a special root spelling.
pub fn hxv4_path_hash(path: &str) -> [u8; 8] {
    hxv4_path_hash_value(path).to_be_bytes()
}

/// Same path hash as [`hxv4_path_hash`], serialized in the byte order stored
/// in Hxv4 index tables and compared by generated-file lookup tables. This is
/// the little-endian form (the legacy `cx_hash::path_hash` order), and unlike
/// the display-oriented `hxv4_path_hash("/")` root alias it hashes the input
/// string literally: `""` is the archive root (`94d4a97c61498621`), while
/// `"/"` hashes the slash itself.
pub fn hxv4_path_hash_stored(path: &str) -> [u8; 8] {
    hxv4_path_hash_literal_value(path).to_le_bytes()
}

fn hxv4_path_hash_literal_value(path: &str) -> u64 {
    let mut text = path.to_string();
    text.push_str(HXV4_SALT);
    let bytes = utf16le_bytes(&text);
    siphash24_zero(&bytes)
}

fn hxv4_path_hash_value(path: &str) -> u64 {
    if path == "/" {
        hxv4_path_hash_literal_value("")
    } else {
        hxv4_path_hash_literal_value(path)
    }
}

/// Hash a candidate Hxv4 filename using the engine's BLAKE2s-like state with
/// UTF-16LE `xp3hnp` salt.  This is intentionally implemented locally rather
/// than depending on a C DLL so name dictionary recovery is cross-platform.
pub fn hxv4_filename_hash(name: &str) -> [u8; 32] {
    let mut text = name.to_string();
    text.push_str(HXV4_SALT);
    let data = utf16le_bytes(&text);
    let mut state = [
        0x6B08E647u32,
        0xBB67AE85,
        0x3C6EF372,
        0xA54FF53A,
        0x510E527F,
        0x9B05688C,
        0x1F83D9AB,
        0x5BE0CD19,
        0,
        0,
        0,
        0,
    ];
    let mut total = 0u32;
    let mut offset = 0usize;
    while offset < data.len() {
        let take = (data.len() - offset).min(64);
        total = total.wrapping_add(take as u32);
        state[8] = total;
        state[10] = if offset + take == data.len() {
            u32::MAX
        } else {
            0
        };
        let mut block = [0u8; 64];
        block[..take].copy_from_slice(&data[offset..offset + take]);
        blake2s_compress_custom(&mut state, &block);
        offset += take;
    }
    let mut out = [0u8; 32];
    for (i, word) in state[..8].iter().enumerate() {
        out[i * 4..i * 4 + 4].copy_from_slice(&word.to_le_bytes());
    }
    out
}

fn utf16le_bytes(text: &str) -> Vec<u8> {
    let mut out = Vec::with_capacity(text.len() * 2);
    for word in text.encode_utf16() {
        out.extend_from_slice(&word.to_le_bytes());
    }
    out
}

fn blake2s_compress_custom(state: &mut [u32; 12], block: &[u8; 64]) {
    const IV: [u32; 8] = [
        0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A, 0x510E527F, 0x9B05688C, 0x1F83D9AB,
        0x5BE0CD19,
    ];
    const SIGMA: [[usize; 16]; 10] = [
        [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15],
        [14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3],
        [11, 8, 12, 0, 5, 2, 15, 13, 10, 14, 3, 6, 7, 1, 9, 4],
        [7, 9, 3, 1, 13, 12, 11, 14, 2, 6, 5, 10, 4, 0, 15, 8],
        [9, 0, 5, 7, 2, 4, 10, 15, 14, 1, 11, 12, 6, 8, 3, 13],
        [2, 12, 6, 10, 0, 11, 8, 3, 4, 13, 7, 5, 15, 14, 1, 9],
        [12, 5, 1, 15, 14, 13, 4, 10, 0, 7, 6, 3, 9, 2, 8, 11],
        [13, 11, 7, 14, 12, 1, 3, 9, 5, 0, 15, 4, 8, 6, 2, 10],
        [6, 15, 14, 9, 11, 3, 0, 8, 12, 2, 13, 7, 1, 4, 10, 5],
        [10, 2, 8, 4, 7, 6, 1, 5, 15, 11, 9, 14, 3, 12, 13, 0],
    ];
    let mut v = [0u32; 16];
    v[..8].copy_from_slice(&state[..8]);
    v[8..].copy_from_slice(&IV);
    v[12] ^= state[8];
    v[13] ^= state[9];
    v[14] ^= state[10];
    v[15] ^= state[11];
    let mut m = [0u32; 16];
    for i in 0..16 {
        m[i] = u32::from_le_bytes(block[i * 4..i * 4 + 4].try_into().unwrap());
    }
    for s in SIGMA {
        g(&mut v, 0, 4, 8, 12, m[s[0]], m[s[1]]);
        g(&mut v, 1, 5, 9, 13, m[s[2]], m[s[3]]);
        g(&mut v, 2, 6, 10, 14, m[s[4]], m[s[5]]);
        g(&mut v, 3, 7, 11, 15, m[s[6]], m[s[7]]);
        g(&mut v, 0, 5, 10, 15, m[s[8]], m[s[9]]);
        g(&mut v, 1, 6, 11, 12, m[s[10]], m[s[11]]);
        g(&mut v, 2, 7, 8, 13, m[s[12]], m[s[13]]);
        g(&mut v, 3, 4, 9, 14, m[s[14]], m[s[15]]);
    }
    for i in 0..8 {
        state[i] ^= v[i] ^ v[i + 8];
    }
}
fn g(v: &mut [u32; 16], a: usize, b: usize, c: usize, d: usize, x: u32, y: u32) {
    v[a] = v[a].wrapping_add(v[b]).wrapping_add(x);
    v[d] = (v[d] ^ v[a]).rotate_right(16);
    v[c] = v[c].wrapping_add(v[d]);
    v[b] = (v[b] ^ v[c]).rotate_right(12);
    v[a] = v[a].wrapping_add(v[b]).wrapping_add(y);
    v[d] = (v[d] ^ v[a]).rotate_right(8);
    v[c] = v[c].wrapping_add(v[d]);
    v[b] = (v[b] ^ v[c]).rotate_right(7);
}

fn siphash24_zero(data: &[u8]) -> u64 {
    let mut v0 = 0x736f6d6570736575u64;
    let mut v1 = 0x646f72616e646f6du64;
    let mut v2 = 0x6c7967656e657261u64;
    let mut v3 = 0x7465646279746573u64;
    let full = data.len() / 8 * 8;
    for chunk in data[..full].chunks_exact(8) {
        let m = u64::from_le_bytes(chunk.try_into().unwrap());
        v3 ^= m;
        sipround(&mut v0, &mut v1, &mut v2, &mut v3);
        sipround(&mut v0, &mut v1, &mut v2, &mut v3);
        v0 ^= m;
    }
    let tail = &data[full..];
    let mut b = (data.len() as u64) << 56;
    for (i, &x) in tail.iter().enumerate() {
        b |= (x as u64) << (8 * i);
    }
    v3 ^= b;
    sipround(&mut v0, &mut v1, &mut v2, &mut v3);
    sipround(&mut v0, &mut v1, &mut v2, &mut v3);
    v0 ^= b;
    v2 ^= 0xff;
    for _ in 0..4 {
        sipround(&mut v0, &mut v1, &mut v2, &mut v3);
    }
    v0 ^ v1 ^ v2 ^ v3
}
fn sipround(v0: &mut u64, v1: &mut u64, v2: &mut u64, v3: &mut u64) {
    *v0 = v0.wrapping_add(*v1);
    *v1 = v1.rotate_left(13) ^ *v0;
    *v0 = v0.rotate_left(32);
    *v2 = v2.wrapping_add(*v3);
    *v3 = v3.rotate_left(16) ^ *v2;
    *v0 = v0.wrapping_add(*v3);
    *v3 = v3.rotate_left(21) ^ *v0;
    *v2 = v2.wrapping_add(*v1);
    *v1 = v1.rotate_left(17) ^ *v2;
    *v2 = v2.rotate_left(32);
}

fn parse_hex_array<const N: usize>(value: &str) -> Result<[u8; N]> {
    let clean = value
        .trim()
        .trim_start_matches("0x")
        .replace(' ', "")
        .replace(':', "")
        .replace('-', "");
    if !clean.is_ascii() || clean.len() != N * 2 {
        return Err(Error::invalid(format!("expected {} hex bytes", N)));
    }
    let mut out = [0u8; N];
    for i in 0..N {
        out[i] = u8::from_str_radix(&clean[i * 2..i * 2 + 2], 16)
            .map_err(|_| Error::invalid("invalid hex key"))?;
    }
    Ok(out)
}

fn hex_upper(bytes: &[u8]) -> String {
    let mut s = String::with_capacity(bytes.len() * 2);
    for b in bytes {
        use std::fmt::Write;
        let _ = write!(&mut s, "{b:02X}");
    }
    s
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn hxv4_hash_vectors_match_reference_algorithm() {
        assert_eq!(hex_upper(&hxv4_path_hash("/")), "218649617CA9D494");
        assert_eq!(hex_upper(&hxv4_path_hash("scenario")), "4EFCD0B6AF3787F6");
        // Index tables store the little-endian bytes (same order as legacy
        // cx_hash::path_hash); empty path is the root 94D4A97C61498621.
        assert_eq!(hex_upper(&hxv4_path_hash_stored("")), "94D4A97C61498621");
        // Literal "/" is not the empty root hash (matches the Python reference).
        assert_eq!(hex_upper(&hxv4_path_hash_stored("/")), "FEDC8DEB8EA3C229");
        assert_eq!(
            hxv4_path_hash_stored("scenario/"),
            crate::cxdec::crypto::cx_hash::path_hash("scenario/", "xp3hnp")
        );
        assert_eq!(
            hex_upper(&hxv4_filename_hash("macro_1.ks")),
            "8977D1C51B104017B9E9B8917878C781B6334A679973F290C60C6B674EC54243"
        );
        assert_eq!(
            hex_upper(&hxv4_filename_hash("startup.tjs")),
            "D9FB4859A254D7B9EDA6621CFBE7DFD9D428082090CA08E32A9314E7116548E9"
        );
    }

    #[test]
    fn malformed_modern_counts_and_non_ascii_hex_are_rejected() {
        // Array count larger than remaining input is rejected before allocation.
        let mut cursor = Cursor::new(&[0x81, 0, 0, 0, 2, 0x00][..]);
        assert!(read_hx_object(&mut cursor, 0).is_err());
        // Non-ASCII input whose byte length matches a hex key must not panic.
        let weird = format!("€{}", "0".repeat(61));
        assert!(Hxv4IndexKeys::from_hex(&weird, "").is_err());
        // Authenticated payload with an unreasonable declared size is rejected.
        use chacha20poly1305::KeyInit;
        let keys = Hxv4IndexKeys {
            key: [0x55; 32],
            nonce: [0x66; 24],
        };
        let cipher = XChaCha20Poly1305::new_from_slice(&keys.key).unwrap();
        let plaintext = (256usize * 1024 * 1024 + 1).to_le_bytes();
        let sealed = cipher
            .encrypt(XNonce::from_slice(&keys.nonce), plaintext.as_ref())
            .unwrap();
        let split = sealed.len() - 16;
        let mut stored = Vec::new();
        stored.extend_from_slice(&sealed[split..]);
        stored.extend_from_slice(&sealed[..split]);
        assert!(decrypt_hxv4_special_payload(&stored, &keys).is_err());
    }

    #[test]
    fn hxv4_string_reader_is_utf16be() {
        let mut data = Vec::new();
        data.extend_from_slice(&3i32.to_be_bytes());
        for word in "abc".encode_utf16() {
            data.extend_from_slice(&word.to_be_bytes());
        }
        let mut cursor = Cursor::new(&data);
        assert_eq!(read_hx_string(&mut cursor).unwrap(), "abc");
    }

    #[test]
    fn xchacha_poly1305_tag_prefix_round_trip() {
        use flate2::{Compression, write::ZlibEncoder};
        use std::io::Write;

        let mut table = Vec::new();
        table.push(0x81);
        table.extend_from_slice(&2i32.to_be_bytes());
        table.push(0x03);
        table.extend_from_slice(&8i32.to_be_bytes());
        table.extend_from_slice(&[0x11; 8]);
        table.push(0x81);
        table.extend_from_slice(&2i32.to_be_bytes());
        table.push(0x03);
        table.extend_from_slice(&32i32.to_be_bytes());
        table.extend_from_slice(&[0x22; 32]);
        table.push(0x81);
        table.extend_from_slice(&2i32.to_be_bytes());
        table.push(0x04);
        table.extend_from_slice(&7i64.to_be_bytes());
        table.push(0x04);
        table.extend_from_slice(&0x1122334455667788i64.to_be_bytes());
        let mut encoder = ZlibEncoder::new(Vec::new(), Compression::default());
        encoder.write_all(&table).unwrap();
        let compressed = encoder.finish().unwrap();
        let mut plaintext = Vec::new();
        plaintext.extend_from_slice(&(table.len() as u32).to_le_bytes());
        plaintext.extend_from_slice(&compressed);

        let keys = Hxv4IndexKeys {
            key: [0x33; 32],
            nonce: [0x44; 24],
        };
        let cipher = XChaCha20Poly1305::new_from_slice(&keys.key).unwrap();
        let sealed = cipher
            .encrypt(XNonce::from_slice(&keys.nonce), plaintext.as_ref())
            .unwrap();
        let split = sealed.len() - 16;
        let mut stored = Vec::new();
        stored.extend_from_slice(&sealed[split..]);
        stored.extend_from_slice(&sealed[..split]);

        let decrypted = decrypt_hxv4_special_plaintext(&stored, &keys).unwrap();
        assert_eq!(decrypted, plaintext);
        let decoded = decrypt_hxv4_special_payload(&stored, &keys).unwrap();
        assert_eq!(decoded, table);
        let index = decrypt_hxv4_special_index(&stored, &keys).unwrap();
        assert_eq!(index.entries.len(), 1);
        assert_eq!(index.entries[0].packed, 7);
        assert_eq!(index.entries[0].archive_slot, 0);
        assert_eq!(index.entries[0].filter_flag, 0);
        assert_eq!(index.entries[0].id, 7);
        assert_eq!(index.entries[0].entry_key, 0x1122334455667788);
    }

    #[test]
    fn hxv4_first_integer_splits_id_and_native_locator() {
        let root = HxObject::Array(vec![
            HxObject::Bytes(vec![0x11; 8]),
            HxObject::Array(vec![
                HxObject::Bytes(vec![0x22; 32]),
                HxObject::Array(vec![
                    HxObject::Int(0x0003_0042_1234_5678),
                    HxObject::Int(0x1234),
                ]),
            ]),
        ]);
        let index = extract_hx_index_entries(&root).unwrap();
        assert_eq!(index.len(), 1);
        assert_eq!(index[0].packed, 0x0003_0042_1234_5678);
        assert_eq!(index[0].archive_slot, 3);
        assert_eq!(index[0].filter_flag, 0x42);
        assert_eq!(index[0].id, 0x1234_5678);
    }
}
