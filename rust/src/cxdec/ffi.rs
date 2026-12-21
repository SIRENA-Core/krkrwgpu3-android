//! C ABI for the cxdec / Hxv4 decryption core, consumed by
//! `cpp/core/archive/CxdecRuntime.cpp`.
//!
//! Every handle is opaque and owned by the caller; strings are UTF-8 and
//! zero-terminated. Functions return 0 on success and a negative value on
//! failure; where `err_buf` is supplied it receives a human-readable message.
//!
//! Two Hxv4 families are supported:
//! * legacy bootstrap Hxv4 (`cxdec-tools` / usefulunpack): custom HxChacha index
//!   and Cx VM stream filter;
//! * modern "Special" Hxv4 (`xp3-brute` / hktkqj): XChaCha20-Poly1305 index and
//!   reconstructed DripValue native filter.

use std::ffi::{CStr, c_char};
use std::path::Path;
use std::ptr;
use std::slice;
use std::sync::Mutex;

use crate::cxdec::crypto::cx_hash;
use crate::cxdec::crypto::hxv4_compute::{HxEntryInfo, HxFilter, read_hx_index};
use crate::cxdec::crypto::hxv4_shellcode::{CxEncryption, CxScheme};
use crate::cxdec::derive_hxv4_scheme;
use crate::cxdec::hxv4_native::{Hxv4NativeFilterManager, Hxv4NativeFilterState};
use crate::cxdec::krkr_exe::{self, KrkrExeAnalysis};
use crate::cxdec::modern_hxv4::{self, Hxv4Index, Hxv4IndexKeys};

pub const KR_CXDEC_ABI_VERSION: u32 = 1;

const STATUS_OK: i32 = 0;
const STATUS_INVALID_ARG: i32 = -1;
const STATUS_UNSUPPORTED: i32 = -2;
const STATUS_PANIC: i32 = -4;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct KrCxdecHxRecord {
    pub path_hash: [u8; 8],
    pub file_hash: [u8; 32],
    pub entry_id: i64,
    pub key: i64,
    pub local_flag: u32,
    pub reserved: u32,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct KrCxdecLookupCandidate {
    pub path_hash: [u8; 8],
    pub file_hash: [u8; 32],
}

struct OldRuntime {
    cx: Mutex<CxEncryption>,
    filter_key: u64,
    default_index_key: (Vec<u8>, Vec<u8>),
    alternate_index_key: (Vec<u8>, Vec<u8>),
}

struct ModernRuntime {
    key: [u8; 32],
    nonce0: [u8; 24],
    nonce1: [u8; 24],
    native_filter: Hxv4NativeFilterManager,
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum ActiveVariant {
    Old,
    Modern,
}

struct SchemeInner {
    game_dir: String,
    old: Option<OldRuntime>,
    modern_analysis: Option<KrkrExeAnalysis>,
    modern: Option<ModernRuntime>,
    active: Option<ActiveVariant>,
}

pub struct KrCxdecScheme {
    inner: Mutex<SchemeInner>,
    startup_tjs: Vec<u8>,
    hash_domain: String,
}

pub struct KrCxdecIndex {
    records: Vec<KrCxdecHxRecord>,
}

enum FilterKind {
    Old(HxFilter),
    Modern(Hxv4NativeFilterState),
}

pub struct KrCxdecFilter {
    kind: FilterKind,
}

fn write_err(err_buf: *mut c_char, err_cap: usize, msg: &str) {
    if err_buf.is_null() || err_cap == 0 {
        return;
    }
    let bytes = msg.as_bytes();
    let count = bytes.len().min(err_cap - 1);
    unsafe {
        ptr::copy_nonoverlapping(bytes.as_ptr(), err_buf as *mut u8, count);
        *(err_buf.add(count)) = 0;
    }
}

unsafe fn cstr_to_str<'a>(ptr: *const c_char) -> Result<&'a str, &'static str> {
    if ptr.is_null() {
        return Err("null string");
    }
    unsafe { CStr::from_ptr(ptr) }
        .to_str()
        .map_err(|_| "invalid UTF-8 string")
}

fn analyze_game_exe(game_dir: &Path) -> Result<KrkrExeAnalysis, String> {
    let probe = game_dir.join("data.xp3");
    let candidates = krkr_exe::discover_game_executables(&probe, None)?;
    if candidates.is_empty() {
        return Err(format!("no PE executable found in {}", game_dir.display()));
    }
    let mut errors = Vec::new();
    for exe in candidates {
        match krkr_exe::analyze_krkr_exe(&exe) {
            Ok(analysis) => return Ok(analysis),
            Err(e) => errors.push(format!("{}: {e}", exe.display())),
        }
    }
    Err(format!(
        "no Hxv4 bootstrap executable analyzed: {}",
        errors.join("; ")
    ))
}

fn build_old_runtime(derived: &crate::cxdec::Hxv4Scheme) -> Result<OldRuntime, String> {
    let params = &derived.derived.params;
    let cx_scheme = CxScheme {
        mask: params.mask,
        offset: params.offset,
        prolog_order: params.prolog_order,
        odd_branch_order: params.odd_branch_order,
        even_branch_order: params.even_branch_order,
        control_block: Some(derived.derived.control_block.clone()),
        tpm_file_name: None,
        nana_random_seed: None,
        hx_random_type: Some(params.hx_random_type),
    };
    let cx = CxEncryption::new(cx_scheme, None).map_err(|e| format!("Hxv4 VM init failed: {e}"))?;
    let keys = &derived.derived.hx_table_keys;
    Ok(OldRuntime {
        cx: Mutex::new(cx),
        filter_key: derived.derived.hx_filter_key,
        default_index_key: (keys.default_key1.to_vec(), keys.default_key2.to_vec()),
        alternate_index_key: (keys.alternate_key1.to_vec(), keys.alternate_key2.to_vec()),
    })
}

fn build_hxv4_scheme(game_dir: &Path) -> Result<KrCxdecScheme, String> {
    let mut errors: Vec<String> = Vec::new();
    let mut old = None;
    let mut startup_tjs: Vec<u8> = Vec::new();
    let mut hash_domain = "xp3hnp".to_owned();

    match derive_hxv4_scheme(game_dir) {
        Ok(derived) => match build_old_runtime(&derived) {
            Ok(rt) => {
                startup_tjs = derived.startup_tjs.clone();
                hash_domain = derived.hash_domain.clone();
                old = Some(rt);
            }
            Err(e) => errors.push(format!("legacy Hxv4 VM: {e}")),
        },
        Err(e) => errors.push(format!("legacy Hxv4: {e}")),
    }

    let mut modern_analysis = None;
    if old.is_none() {
        match analyze_game_exe(game_dir) {
            Ok(analysis) => {
                if startup_tjs.is_empty() {
                    startup_tjs = analysis.startup_tjs.clone();
                }
                modern_analysis = Some(analysis);
            }
            Err(e) => errors.push(format!("modern Hxv4: {e}")),
        }
    }

    if old.is_none() && modern_analysis.is_none() {
        return Err(errors.join("; "));
    }
    Ok(KrCxdecScheme {
        inner: Mutex::new(SchemeInner {
            game_dir: game_dir.to_string_lossy().into_owned(),
            old,
            modern_analysis,
            modern: None,
            active: None,
        }),
        startup_tjs,
        hash_domain,
    })
}

fn old_records(data: &[u8], old: &OldRuntime, flags: u16) -> Result<Vec<KrCxdecHxRecord>, String> {
    let (key1, key2) = if flags & 1 == 0 {
        &old.default_index_key
    } else {
        &old.alternate_index_key
    };
    let map = read_hx_index(data, key1, key2, None)
        .map_err(|e| format!("Hxv4 index decrypt failed: {e}"))?;
    let mut records = Vec::with_capacity(map.len());
    for info in map.values() {
        let mut path_hash = [0u8; 8];
        let mut file_hash = [0u8; 32];
        if info.path_hash.len() != path_hash.len() || info.file_hash.len() != file_hash.len() {
            return Err("unexpected Hxv4 hash length".to_string());
        }
        path_hash.copy_from_slice(&info.path_hash);
        file_hash.copy_from_slice(&info.file_hash);
        records.push(KrCxdecHxRecord {
            path_hash,
            file_hash,
            entry_id: info.id,
            key: info.key,
            local_flag: 0,
            reserved: 0,
        });
    }
    Ok(records)
}

fn modern_records(index: &Hxv4Index) -> Vec<KrCxdecHxRecord> {
    index
        .entries
        .iter()
        .filter(|e| e.archive_slot == 0)
        .map(|e| KrCxdecHxRecord {
            path_hash: e.path_hash,
            file_hash: e.name_hash,
            entry_id: e.id as i64,
            key: e.entry_key as i64,
            local_flag: e.filter_flag as u32,
            reserved: 0,
        })
        .collect()
}

fn open_modern_index(
    inner: &mut SchemeInner,
    data: &[u8],
    flags: u16,
) -> Result<Vec<KrCxdecHxRecord>, String> {
    if inner.modern.is_none() && inner.modern_analysis.is_none() {
        // Legacy derivation succeeded earlier, so modern EXE analysis was not
        // attempted; do it lazily now when the legacy index table does not fit.
        let dir = inner.game_dir.clone();
        match analyze_game_exe(Path::new(&dir)) {
            Ok(analysis) => inner.modern_analysis = Some(analysis),
            Err(e) => return Err(format!("modern Hxv4 EXE analysis failed: {e}")),
        }
    }
    if inner.modern.is_none() {
        let analysis = inner
            .modern_analysis
            .as_ref()
            .ok_or_else(|| "modern Hxv4 analysis unavailable".to_string())?;
        let recovery = krkr_exe::recover_hxv4_keys_from_analysis(analysis, data, flags)?;
        let records = modern_records(&recovery.index);
        inner.modern = Some(ModernRuntime {
            key: recovery.key,
            nonce0: recovery.nonce0,
            nonce1: recovery.nonce1,
            native_filter: recovery.native_filter,
        });
        inner.active = Some(ActiveVariant::Modern);
        return Ok(records);
    }
    let decrypt_existing = {
        let modern = inner.modern.as_ref().expect("checked above");
        let nonce = if flags & 1 != 0 {
            modern.nonce1
        } else {
            modern.nonce0
        };
        let keys = Hxv4IndexKeys {
            key: modern.key,
            nonce,
        };
        modern_hxv4::decrypt_hxv4_special_index(data, &keys)
    };
    match decrypt_existing {
        Ok(index) => {
            inner.active = Some(ActiveVariant::Modern);
            Ok(modern_records(&index))
        }
        Err(first_error) => {
            // A later archive may select the other nonce slot or a different
            // archive seed; re-run the validated recovery loop before failing.
            if let Some(analysis) = inner.modern_analysis.as_ref() {
                if let Ok(recovery) =
                    krkr_exe::recover_hxv4_keys_from_analysis(analysis, data, flags)
                {
                    let records = modern_records(&recovery.index);
                    inner.modern = Some(ModernRuntime {
                        key: recovery.key,
                        nonce0: recovery.nonce0,
                        nonce1: recovery.nonce1,
                        native_filter: recovery.native_filter,
                    });
                    inner.active = Some(ActiveVariant::Modern);
                    return Ok(records);
                }
            }
            Err(format!("modern Hxv4 index decrypt failed: {first_error}"))
        }
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_cxdec_abi_version() -> u32 {
    KR_CXDEC_ABI_VERSION
}

/// Derives an Hxv4 scheme (legacy bootstrap or modern Special family) from the
/// game's own EXE resources. Returns null if neither family is present.
#[unsafe(no_mangle)]
pub extern "C" fn kr_cxdec_scheme_open_hxv4(
    game_dir_utf8: *const c_char,
    err_buf: *mut c_char,
    err_cap: usize,
) -> *mut KrCxdecScheme {
    let dir = match unsafe { cstr_to_str(game_dir_utf8) } {
        Ok(s) => s,
        Err(e) => {
            write_err(err_buf, err_cap, e);
            return ptr::null_mut();
        }
    };
    match build_hxv4_scheme(Path::new(dir)) {
        Ok(scheme) => Box::into_raw(Box::new(scheme)),
        Err(e) => {
            write_err(err_buf, err_cap, &e);
            ptr::null_mut()
        }
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_cxdec_scheme_free(scheme: *mut KrCxdecScheme) {
    if !scheme.is_null() {
        unsafe {
            drop(Box::from_raw(scheme));
        }
    }
}

/// Returns the decrypted embedded `STARTUP.TJS` bytecode; pointer remains valid
/// until the scheme is freed.
#[unsafe(no_mangle)]
pub extern "C" fn kr_cxdec_scheme_startup_tjs(
    scheme: *const KrCxdecScheme,
    out_len: *mut usize,
) -> *const u8 {
    if scheme.is_null() {
        if !out_len.is_null() {
            unsafe { *out_len = 0 };
        }
        return ptr::null();
    }
    let scheme = unsafe { &*scheme };
    if !out_len.is_null() {
        unsafe { *out_len = scheme.startup_tjs.len() };
    }
    scheme.startup_tjs.as_ptr()
}

/// Returns the extra domain string used by legacy Hxv4 path/file hashes.
#[unsafe(no_mangle)]
pub extern "C" fn kr_cxdec_scheme_hash_domain(
    scheme: *const KrCxdecScheme,
    out_len: *mut usize,
) -> *const u8 {
    if scheme.is_null() {
        if !out_len.is_null() {
            unsafe { *out_len = 0 };
        }
        return ptr::null();
    }
    let scheme = unsafe { &*scheme };
    if !out_len.is_null() {
        unsafe { *out_len = scheme.hash_domain.len() };
    }
    scheme.hash_domain.as_ptr()
}

/// Computes the legacy Hxv4 directory/file hashes from UTF-8 inputs.
#[unsafe(no_mangle)]
pub extern "C" fn kr_cxdec_hash_pair(
    extra_utf8: *const c_char,
    directory_utf8: *const c_char,
    filename_utf8: *const c_char,
    out_path_hash: *mut u8,
    out_file_hash: *mut u8,
) -> i32 {
    if out_path_hash.is_null() || out_file_hash.is_null() {
        return STATUS_INVALID_ARG;
    }
    let extra = match unsafe { cstr_to_str(extra_utf8) } {
        Ok(s) => s,
        Err(_) => return STATUS_INVALID_ARG,
    };
    let directory = match unsafe { cstr_to_str(directory_utf8) } {
        Ok(s) => s,
        Err(_) => return STATUS_INVALID_ARG,
    };
    let filename = match unsafe { cstr_to_str(filename_utf8) } {
        Ok(s) => s,
        Err(_) => return STATUS_INVALID_ARG,
    };
    let path = cx_hash::path_hash(directory, extra);
    let file = cx_hash::file_hash(filename, extra);
    unsafe {
        ptr::copy_nonoverlapping(path.as_ptr(), out_path_hash, 8);
        ptr::copy_nonoverlapping(file.as_ptr(), out_file_hash, 32);
    }
    STATUS_OK
}

/// Returns candidate `(path_hash, file_hash)` pairs for a logical in-archive
/// path. Legacy Hxv4 has one candidate; modern Hxv4 hashes the parent directory
/// with both unrooted and rooted spellings.
#[unsafe(no_mangle)]
pub extern "C" fn kr_cxdec_scheme_lookup_hashes(
    scheme: *const KrCxdecScheme,
    logical_utf8: *const c_char,
    out: *mut KrCxdecLookupCandidate,
    max: usize,
) -> usize {
    if scheme.is_null() || out.is_null() || max == 0 {
        return 0;
    }
    let logical = match unsafe { cstr_to_str(logical_utf8) } {
        Ok(s) => s,
        Err(_) => return 0,
    };
    let scheme = unsafe { &*scheme };
    let active = match scheme.inner.lock() {
        Ok(inner) => active_variant(&inner),
        Err(_) => return 0,
    };
    let slash = logical.rfind('/');
    let file = match slash {
        Some(pos) => &logical[pos + 1..],
        None => logical,
    };
    if file.is_empty() {
        return 0;
    }
    let mut count = 0usize;
    if active == ActiveVariant::Old {
        let dir = match slash {
            Some(pos) => &logical[..pos + 1],
            None => "",
        };
        let path = cx_hash::path_hash(dir, &scheme.hash_domain);
        let file_hash = cx_hash::file_hash(file, &scheme.hash_domain);
        unsafe {
            (*out).path_hash.copy_from_slice(&path);
            (*out).file_hash.copy_from_slice(&file_hash);
        }
        return 1;
    }
    if active == ActiveVariant::Modern {
        let file_hash = modern_hxv4::hxv4_filename_hash(file);
        let mut push = |dir: &str| {
            if count >= max {
                return;
            }
            let path = modern_hxv4::hxv4_path_hash_stored(dir);
            unsafe {
                (*out.add(count)).path_hash = path;
                (*out.add(count)).file_hash = file_hash;
            }
            count += 1;
        };
        match slash {
            None => push(""),
            Some(pos) => {
                // Real Hxv4 Special index tables hash directory paths with a
                // trailing slash (e.g. "scenario/") and the root as "/". Keep
                // the bare and rooted spellings as bounded fallbacks for
                // variants produced by other title builds.
                let dir = &logical[..=pos];
                push(dir);
                if !dir.starts_with('/') {
                    push(&format!("/{dir}"));
                }
                if pos > 0 {
                    let bare = &logical[..pos];
                    push(bare);
                    if !bare.starts_with('/') {
                        push(&format!("/{bare}"));
                    }
                }
            }
        }
        return count;
    }
    0
}

fn active_variant(inner: &SchemeInner) -> ActiveVariant {
    inner.active.unwrap_or(if inner.old.is_some() {
        ActiveVariant::Old
    } else {
        ActiveVariant::Modern
    })
}

/// Computes one directory/path hash with the active Hxv4 family.
#[unsafe(no_mangle)]
pub extern "C" fn kr_cxdec_scheme_hash_path(
    scheme: *const KrCxdecScheme,
    value_utf8: *const c_char,
    out_hash: *mut u8,
) -> i32 {
    if scheme.is_null() || out_hash.is_null() {
        return STATUS_INVALID_ARG;
    }
    let value = match unsafe { cstr_to_str(value_utf8) } {
        Ok(s) => s,
        Err(_) => return STATUS_INVALID_ARG,
    };
    let scheme = unsafe { &*scheme };
    let variant = match scheme.inner.lock() {
        Ok(inner) => active_variant(&inner),
        Err(_) => return STATUS_PANIC,
    };
    let hash: [u8; 8] = match variant {
        ActiveVariant::Old => cx_hash::path_hash(value, &scheme.hash_domain),
        ActiveVariant::Modern => modern_hxv4::hxv4_path_hash_stored(value),
    };
    unsafe {
        ptr::copy_nonoverlapping(hash.as_ptr(), out_hash, 8);
    }
    STATUS_OK
}

/// Computes one filename hash with the active Hxv4 family.
#[unsafe(no_mangle)]
pub extern "C" fn kr_cxdec_scheme_hash_file(
    scheme: *const KrCxdecScheme,
    value_utf8: *const c_char,
    out_hash: *mut u8,
) -> i32 {
    if scheme.is_null() || out_hash.is_null() {
        return STATUS_INVALID_ARG;
    }
    let value = match unsafe { cstr_to_str(value_utf8) } {
        Ok(s) => s,
        Err(_) => return STATUS_INVALID_ARG,
    };
    let scheme = unsafe { &*scheme };
    let variant = match scheme.inner.lock() {
        Ok(inner) => active_variant(&inner),
        Err(_) => return STATUS_PANIC,
    };
    let hash: [u8; 32] = match variant {
        ActiveVariant::Old => cx_hash::file_hash(value, &scheme.hash_domain),
        ActiveVariant::Modern => modern_hxv4::hxv4_filename_hash(value),
    };
    unsafe {
        ptr::copy_nonoverlapping(hash.as_ptr(), out_hash, 32);
    }
    STATUS_OK
}

/// Decrypts and parses an Hxv4 index payload (already read from the archive).
#[unsafe(no_mangle)]
pub extern "C" fn kr_cxdec_hxv4_open_index(
    scheme: *const KrCxdecScheme,
    blob: *const u8,
    len: usize,
    flags: u16,
    err_buf: *mut c_char,
    err_cap: usize,
) -> *mut KrCxdecIndex {
    if scheme.is_null() || (blob.is_null() && len != 0) {
        write_err(err_buf, err_cap, "invalid argument");
        return ptr::null_mut();
    }
    let scheme = unsafe { &*scheme };
    let data: &[u8] = if len == 0 {
        &[]
    } else {
        unsafe { slice::from_raw_parts(blob, len) }
    };
    let mut inner = match scheme.inner.lock() {
        Ok(g) => g,
        Err(_) => {
            write_err(err_buf, err_cap, "Hxv4 scheme lock poisoned");
            return ptr::null_mut();
        }
    };

    let mut records: Option<Vec<KrCxdecHxRecord>> = None;
    let mut errors: Vec<String> = Vec::new();
    let prefer_modern = inner.active == Some(ActiveVariant::Modern);

    if !prefer_modern {
        if let Some(old) = inner.old.as_ref() {
            match old_records(data, old, flags) {
                Ok(recs) => {
                    inner.active = Some(ActiveVariant::Old);
                    records = Some(recs);
                }
                Err(e) => errors.push(e),
            }
        }
    }
    if records.is_none() {
        match open_modern_index(&mut inner, data, flags) {
            Ok(recs) => {
                records = Some(recs);
            }
            Err(e) => errors.push(e),
        }
    }
    if records.is_none() && prefer_modern {
        if let Some(old) = inner.old.as_ref() {
            match old_records(data, old, flags) {
                Ok(recs) => {
                    inner.active = Some(ActiveVariant::Old);
                    records = Some(recs);
                }
                Err(e) => errors.push(e),
            }
        }
    }
    match records {
        Some(records) => Box::into_raw(Box::new(KrCxdecIndex { records })),
        None => {
            write_err(err_buf, err_cap, &errors.join("; "));
            ptr::null_mut()
        }
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_cxdec_index_len(index: *const KrCxdecIndex) -> usize {
    if index.is_null() {
        return 0;
    }
    unsafe { &*index }.records.len()
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_cxdec_index_get(
    index: *const KrCxdecIndex,
    i: usize,
    out: *mut KrCxdecHxRecord,
) -> i32 {
    if index.is_null() || out.is_null() {
        return STATUS_INVALID_ARG;
    }
    let index = unsafe { &*index };
    match index.records.get(i) {
        Some(rec) => {
            unsafe {
                *out = *rec;
            }
            STATUS_OK
        }
        None => STATUS_INVALID_ARG,
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_cxdec_index_free(index: *mut KrCxdecIndex) {
    if !index.is_null() {
        unsafe {
            drop(Box::from_raw(index));
        }
    }
}

/// Creates a streaming content filter for one Hxv4 entry. `local_flag` is the
/// per-entry filter flag for the modern family (ignored by the legacy family).
#[unsafe(no_mangle)]
pub extern "C" fn kr_cxdec_hxv4_filter_new(
    scheme: *const KrCxdecScheme,
    entry_id: i64,
    entry_key: i64,
    local_flag: u32,
    err_buf: *mut c_char,
    err_cap: usize,
) -> *mut KrCxdecFilter {
    if scheme.is_null() {
        write_err(err_buf, err_cap, "invalid argument");
        return ptr::null_mut();
    }
    let scheme = unsafe { &*scheme };
    let inner = match scheme.inner.lock() {
        Ok(g) => g,
        Err(_) => {
            write_err(err_buf, err_cap, "Hxv4 scheme lock poisoned");
            return ptr::null_mut();
        }
    };
    if inner.active == Some(ActiveVariant::Modern) {
        if let Some(modern) = inner.modern.as_ref() {
            let state = modern
                .native_filter
                .state_for_entry(entry_key as u64, local_flag as u16);
            return Box::into_raw(Box::new(KrCxdecFilter {
                kind: FilterKind::Modern(state),
            }));
        }
    }
    if let Some(old) = inner.old.as_ref() {
        let mut cx = match old.cx.lock() {
            Ok(g) => g,
            Err(_) => {
                write_err(err_buf, err_cap, "Hxv4 VM lock poisoned");
                return ptr::null_mut();
            }
        };
        let entry = HxEntryInfo::new(entry_id, entry_key);
        match HxFilter::from_entry_info(&mut cx, old.filter_key, &entry) {
            Ok(filter) => {
                return Box::into_raw(Box::new(KrCxdecFilter {
                    kind: FilterKind::Old(filter),
                }));
            }
            Err(e) => {
                write_err(
                    err_buf,
                    err_cap,
                    &format!("Hxv4 filter derivation failed: {e}"),
                );
                return ptr::null_mut();
            }
        }
    }
    if let Some(modern) = inner.modern.as_ref() {
        let state = modern
            .native_filter
            .state_for_entry(entry_key as u64, local_flag as u16);
        return Box::into_raw(Box::new(KrCxdecFilter {
            kind: FilterKind::Modern(state),
        }));
    }
    write_err(err_buf, err_cap, "no Hxv4 filter backend available");
    ptr::null_mut()
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_cxdec_filter_decrypt(
    filter: *const KrCxdecFilter,
    offset: u64,
    buf: *mut u8,
    len: usize,
) -> i32 {
    if filter.is_null() || (buf.is_null() && len != 0) {
        return STATUS_INVALID_ARG;
    }
    if len == 0 {
        return STATUS_OK;
    }
    let filter = unsafe { &*filter };
    let data = unsafe { slice::from_raw_parts_mut(buf, len) };
    match &filter.kind {
        FilterKind::Old(f) => f.decrypt(offset, data),
        FilterKind::Modern(f) => f.apply(offset, data),
    }
    STATUS_OK
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_cxdec_filter_free(filter: *mut KrCxdecFilter) {
    if !filter.is_null() {
        unsafe {
            drop(Box::from_raw(filter));
        }
    }
}

// Keep unused constants referenced for ABI clarity when compiled with warnings.
const _: i32 = STATUS_UNSUPPORTED;

#[cfg(test)]
mod tests {
    use super::*;
    use crate::cxdec::crypto::cx_hash::{file_hash, path_hash};
    use std::ffi::CString;

    #[test]
    fn ffi_hash_pair_matches_core_hash() {
        let extra = CString::new("xp3hnp").unwrap();
        let directory = CString::new("").unwrap();
        let filename = CString::new("startup.tjs").unwrap();
        let mut path = [0u8; 8];
        let mut file = [0u8; 32];
        let rc = kr_cxdec_hash_pair(
            extra.as_ptr(),
            directory.as_ptr(),
            filename.as_ptr(),
            path.as_mut_ptr(),
            file.as_mut_ptr(),
        );
        assert_eq!(rc, STATUS_OK);
        assert_eq!(path, path_hash("", "xp3hnp"));
        assert_eq!(file, file_hash("startup.tjs", "xp3hnp"));
    }

    #[test]
    fn ffi_hxv4_index_and_filter_round_trip() {
        use crate::cxdec::crypto::hxv4_compute::HxChachaDecryptor;
        use crate::cxdec::crypto::hxv4_shellcode::{
            CONTROL_BLOCK_SIGNATURE, CxEncryption, CxScheme,
        };
        use flate2::Compression;
        use flate2::write::ZlibEncoder;
        use std::io::Write as _;

        let key1 = [0x11u8; 32];
        let key2 = [0x22u8; 16];
        let filter_key: u64 = 0x1122_3344_5566_7788;
        let entry_key: i64 = 0x1234_5678_9abc_def0u64 as i64;
        let entry_id: i64 = 7;
        let path_h = path_hash("bg/", "xp3hnp");
        let file_h = file_hash("a.png", "xp3hnp");

        // Build the Hxv4 table blob: 16-byte prefix + HxChacha(4-byte size + zlib(TJS variant)).
        let mut table = Vec::new();
        table.push(0x81);
        table.extend_from_slice(&2i32.to_be_bytes());
        table.push(0x03);
        table.extend_from_slice(&8i32.to_be_bytes());
        table.extend_from_slice(&path_h);
        table.push(0x81);
        table.extend_from_slice(&2i32.to_be_bytes());
        table.push(0x03);
        table.extend_from_slice(&32i32.to_be_bytes());
        table.extend_from_slice(&file_h);
        table.push(0x81);
        table.extend_from_slice(&2i32.to_be_bytes());
        table.push(0x04);
        table.extend_from_slice(&entry_id.to_be_bytes());
        table.push(0x04);
        table.extend_from_slice(&entry_key.to_be_bytes());
        let mut compressed = Vec::new();
        {
            let mut enc = ZlibEncoder::new(&mut compressed, Compression::default());
            enc.write_all(&table).unwrap();
            enc.finish().unwrap();
        }
        let mut plain = vec![0u8; 4];
        plain.extend_from_slice(&compressed);
        let mut crypt = HxChachaDecryptor::new(&key1, &key2, [1, 0]).unwrap();
        crypt.decrypt_in_place(&mut plain);
        let mut blob = vec![0u8; 16];
        blob.extend_from_slice(&plain);

        // Minimal CxEncryption for the Hx random path.
        let mut block = CONTROL_BLOCK_SIGNATURE.to_vec();
        block.resize(4096, 0);
        for (i, b) in block
            .iter_mut()
            .enumerate()
            .skip(CONTROL_BLOCK_SIGNATURE.len())
        {
            *b = (i % 251) as u8;
        }
        let words: Vec<u32> = block
            .chunks_exact(4)
            .map(|q| u32::from_le_bytes([q[0], q[1], q[2], q[3]]))
            .collect();
        let cx = CxEncryption::new(
            CxScheme {
                mask: 0x275,
                offset: 0x380,
                prolog_order: [2, 1, 0],
                odd_branch_order: [3, 0, 5, 4, 2, 1],
                even_branch_order: [2, 6, 0, 4, 7, 3, 1, 5],
                control_block: Some(words),
                tpm_file_name: None,
                nana_random_seed: None,
                hx_random_type: Some(0),
            },
            None,
        )
        .unwrap();
        let scheme = KrCxdecScheme {
            inner: Mutex::new(SchemeInner {
                game_dir: String::new(),
                old: Some(OldRuntime {
                    cx: Mutex::new(cx),
                    filter_key,
                    default_index_key: (key1.to_vec(), key2.to_vec()),
                    alternate_index_key: (vec![0x33; 32], vec![0x44; 16]),
                }),
                modern_analysis: None,
                modern: None,
                active: Some(ActiveVariant::Old),
            }),
            startup_tjs: Vec::new(),
            hash_domain: "xp3hnp".to_owned(),
        };

        let mut err = [0i8; 128];
        let index = kr_cxdec_hxv4_open_index(
            &scheme,
            blob.as_ptr(),
            blob.len(),
            0,
            err.as_mut_ptr(),
            err.len(),
        );
        assert!(!index.is_null());
        assert_eq!(kr_cxdec_index_len(index), 1);
        let mut rec = KrCxdecHxRecord {
            path_hash: [0; 8],
            file_hash: [0; 32],
            entry_id: 0,
            key: 0,
            local_flag: 0,
            reserved: 0,
        };
        assert_eq!(kr_cxdec_index_get(index, 0, &mut rec), STATUS_OK);
        assert_eq!(rec.path_hash, path_h);
        assert_eq!(rec.file_hash, file_h);
        assert_eq!(rec.entry_id, entry_id);
        assert_eq!(rec.key, entry_key);
        kr_cxdec_index_free(index);

        // Malformed / truncated index blobs must be rejected without panicking.
        let zeros = vec![0u8; 64];
        assert!(
            kr_cxdec_hxv4_open_index(
                &scheme,
                zeros.as_ptr(),
                zeros.len(),
                0,
                err.as_mut_ptr(),
                err.len()
            )
            .is_null()
        );
        assert!(
            kr_cxdec_hxv4_open_index(
                &scheme,
                blob.as_ptr(),
                blob.len() - 1,
                0,
                err.as_mut_ptr(),
                err.len()
            )
            .is_null()
        );

        let filter =
            kr_cxdec_hxv4_filter_new(&scheme, entry_id, entry_key, 0, err.as_mut_ptr(), err.len());
        assert!(!filter.is_null());
        let mut data = b"hello hxv4 stream".to_vec();
        let original = data.clone();
        assert_eq!(
            kr_cxdec_filter_decrypt(filter, 0, data.as_mut_ptr(), data.len()),
            STATUS_OK
        );
        assert_ne!(data, original);
        assert_eq!(
            kr_cxdec_filter_decrypt(filter, 0, data.as_mut_ptr(), data.len()),
            STATUS_OK
        );
        assert_eq!(data, original);
        assert_eq!(
            kr_cxdec_filter_decrypt(filter, 0, data.as_mut_ptr(), 0),
            STATUS_OK
        );
        kr_cxdec_filter_free(filter);
    }

    #[test]
    fn ffi_modern_lookup_hashes_and_filter_round_trip() {
        use crate::cxdec::hxv4_native::Hxv4NativeFilterManager;
        let params = [
            2u8, 0, 6, 5, 1, 4, 3, 7, 1, 5, 3, 2, 0, 4, 1, 0, 2, 1, 0xe2, 0x02, 0x83, 0x02,
        ];
        let table: Vec<u32> = (0..1024u32).map(|x| x.wrapping_mul(0x9e37_79b9)).collect();
        let manager = Hxv4NativeFilterManager::from_params_and_table(&params, &table).unwrap();
        let scheme = KrCxdecScheme {
            inner: Mutex::new(SchemeInner {
                game_dir: String::new(),
                old: None,
                modern_analysis: None,
                modern: Some(ModernRuntime {
                    key: [0x11; 32],
                    nonce0: [0x22; 24],
                    nonce1: [0x33; 24],
                    native_filter: manager,
                }),
                active: Some(ActiveVariant::Modern),
            }),
            startup_tjs: Vec::new(),
            hash_domain: "xp3hnp".to_owned(),
        };

        let logical = CString::new("scenario/sub/start.ks").unwrap();
        let mut out = [KrCxdecLookupCandidate {
            path_hash: [0; 8],
            file_hash: [0; 32],
        }; 4];
        let n = kr_cxdec_scheme_lookup_hashes(&scheme, logical.as_ptr(), out.as_mut_ptr(), 4);
        assert_eq!(n, 4);
        let file_h = modern_hxv4::hxv4_filename_hash("start.ks");
        assert_eq!(out[0].file_hash, file_h);
        assert_eq!(
            out[0].path_hash,
            modern_hxv4::hxv4_path_hash_stored("scenario/sub/")
        );
        assert_eq!(
            out[1].path_hash,
            modern_hxv4::hxv4_path_hash_stored("/scenario/sub/")
        );
        assert_eq!(
            out[2].path_hash,
            modern_hxv4::hxv4_path_hash_stored("scenario/sub")
        );
        assert_eq!(
            out[3].path_hash,
            modern_hxv4::hxv4_path_hash_stored("/scenario/sub")
        );

        let root = CString::new("startup.tjs").unwrap();
        let n = kr_cxdec_scheme_lookup_hashes(&scheme, root.as_ptr(), out.as_mut_ptr(), 4);
        assert_eq!(n, 1);
        assert_eq!(out[0].path_hash, modern_hxv4::hxv4_path_hash_stored(""));
        assert_eq!(
            out[0].file_hash,
            modern_hxv4::hxv4_filename_hash("startup.tjs")
        );
        // TJS-visible pathHash("") must use the same stored byte order as lookup.
        let empty = CString::new("").unwrap();
        let mut path_hash = [0u8; 8];
        assert_eq!(
            kr_cxdec_scheme_hash_path(&scheme, empty.as_ptr(), path_hash.as_mut_ptr()),
            STATUS_OK
        );
        assert_eq!(path_hash, modern_hxv4::hxv4_path_hash_stored(""));
        assert_eq!(path_hash[..4], [0x94, 0xd4, 0xa9, 0x7c]);
        let slash = CString::new("/").unwrap();
        assert_eq!(
            kr_cxdec_scheme_hash_path(&scheme, slash.as_ptr(), path_hash.as_mut_ptr()),
            STATUS_OK
        );
        assert_eq!(path_hash, modern_hxv4::hxv4_path_hash_stored("/"));
        assert_eq!(path_hash[..4], [0xfe, 0xdc, 0x8d, 0xeb]);

        let mut err = [0i8; 128];
        let filter = kr_cxdec_hxv4_filter_new(
            &scheme,
            7,
            0x1122_3344_5566_7788,
            1,
            err.as_mut_ptr(),
            err.len(),
        );
        assert!(!filter.is_null());
        let mut data = b"modern hxv4 stream payload".to_vec();
        let original = data.clone();
        assert_eq!(
            kr_cxdec_filter_decrypt(filter, 5, data.as_mut_ptr(), data.len()),
            STATUS_OK
        );
        assert_ne!(data, original);
        assert_eq!(
            kr_cxdec_filter_decrypt(filter, 5, data.as_mut_ptr(), data.len()),
            STATUS_OK
        );
        assert_eq!(data, original);
        kr_cxdec_filter_free(filter);
        kr_cxdec_scheme_free(Box::into_raw(Box::new(scheme)));
    }

    #[test]
    fn modern_records_skip_non_local_archive_slots() {
        use crate::cxdec::modern_hxv4::{Hxv4Index, Hxv4IndexEntry};
        let mk = |slot: u16, id: u64| Hxv4IndexEntry {
            record_index: 0,
            packed: (u64::from(slot) << 48) | id,
            archive_slot: slot,
            filter_flag: 0,
            id,
            entry_key: 0x1234,
            path_hash: [0; 8],
            name_hash: [0; 32],
            path: None,
            name: None,
        };
        let index = Hxv4Index {
            entries: vec![mk(0, 7), mk(1, 8), mk(0, 9)],
            decompressed_size: 0,
        };
        let records = modern_records(&index);
        assert_eq!(records.len(), 2);
        assert_eq!(records[0].entry_id, 7);
        assert_eq!(records[1].entry_id, 9);
    }

    #[test]
    fn ffi_null_arguments_are_rejected_without_crashing() {
        assert!(kr_cxdec_scheme_open_hxv4(ptr::null(), ptr::null_mut(), 0).is_null());
        assert_eq!(
            kr_cxdec_hxv4_filter_new(ptr::null(), 1, 2, 0, ptr::null_mut(), 0),
            ptr::null_mut()
        );
        assert!(kr_cxdec_index_len(ptr::null()) == 0);
        assert_eq!(
            kr_cxdec_filter_decrypt(ptr::null(), 0, ptr::null_mut(), 0),
            STATUS_INVALID_ARG
        );
    }
}
