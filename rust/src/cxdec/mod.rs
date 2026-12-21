//! Cxdec / Hxv4 archive decryption core.
//!
//! The crypto and parser code in this module is ported from `cxdec-tools`
//! (MIT, Copyright (c) 2026 bfloat16, https://github.com/1F1E33-float32/Cxdec_Tools)
//! as vendored by https://github.com/znso4pa/usefulunpack. See
//! `LICENSE-cxdec-tools` for the original license text.
//!
//! Two Hxv4 families are covered:
//! * legacy bootstrap Hxv4: bootstrap-derived keys (Argon2i / Keccak sponge /
//!   BLAKE2s key blocks), custom HxChacha index and per-entry HxFilter;
//! * modern Special Hxv4: authenticated XChaCha20-Poly1305 index and the
//!   reconstructed DripValue native content FilterManager.

pub mod compat_error;
pub mod crypto;
pub mod exe;
pub mod ffi;
pub mod hxv4_native;
pub mod io;
pub mod krkr_exe;
pub mod modern_hxv4;
pub mod pe_normalize;
pub mod tjs;
pub mod xp3;

use std::path::{Path, PathBuf};

use crypto::bootstrap_key::{
    BootstrapDerivedKeys, BootstrapStaticData, derive_bootstrap_keys_from_input,
};
use crypto::exe_resource::{
    archive_unique_key_from_bootstrap_pe, bootstrap_item_from_pe, is_params_payload,
    is_unique_payload, is_warning_payload,
};
use tjs::{
    ConstPools, ConstValue, Instruction, OP_CALLD, OP_CHGTHIS, OP_CONST, OP_SPDS, Tjs2File,
    Tjs2Object, TjsError, Variant, apply_const_flow, decode_instructions, load_tjs2_bytecode,
    object_data, reg,
};

/// Derived runtime scheme for one Hxv4 game.
pub struct Hxv4Scheme {
    pub derived: BootstrapDerivedKeys,
    pub startup_tjs: Vec<u8>,
    pub exe_path: PathBuf,
    /// Extra string appended to path/file lookups. The observed games use `xp3hnp`.
    pub hash_domain: String,
}

/// Reads a game EXE's embedded bres resources and derives the bootstrap keys.
pub fn derive_hxv4_scheme(game_dir: &Path) -> Result<Hxv4Scheme, String> {
    let detected = exe::detect_game_exe_resources(game_dir).map_err(|e| e.to_string())?;
    let derived = derive_bootstrap_keys_from_resources(
        &detected.resources.bootstrap,
        &detected.resources.startup_tjs,
    )?;
    Ok(Hxv4Scheme {
        derived,
        startup_tjs: detected.resources.startup_tjs,
        exe_path: detected.exe,
        hash_domain: "xp3hnp".to_owned(),
    })
}

/// Derives bootstrap runtime keys from decrypted BOOTSTRAP and STARTUP resources.
pub fn derive_bootstrap_keys_from_resources(
    bootstrap_pe: &[u8],
    startup_tjs: &[u8],
) -> Result<BootstrapDerivedKeys, String> {
    let static_data = bootstrap_static_data_from_pe(bootstrap_pe)?;
    let bootstrap_input = bootstrap_input_from_startup(startup_tjs)?;
    derive_bootstrap_keys_from_input(&static_data, &bootstrap_input)
        .map_err(|e| format!("bootstrap key derivation: {e}"))
}

/// Reads Cxdec bootstrap static key material from a PE image.
fn bootstrap_static_data_from_pe(data: &[u8]) -> Result<BootstrapStaticData, String> {
    let params_payload = bootstrap_item_from_pe(data, "PARAMS", is_params_payload)
        .map_err(|e| format!("bootstrap PARAMS: {e}"))?;
    let params = crypto::exe_resource::parse_bootstrap_params(&params_payload)
        .map_err(|e| format!("bootstrap PARAMS parse: {e}"))?;
    let warning = String::from_utf8(
        bootstrap_item_from_pe(data, "WARNING", is_warning_payload)
            .map_err(|e| format!("bootstrap WARNING: {e}"))?,
    )
    .map_err(|e| format!("bootstrap WARNING is not UTF-8: {e}"))?;
    let unique_utf16le = bootstrap_item_from_pe(data, "UNIQUE", is_unique_payload)
        .map_err(|e| format!("bootstrap UNIQUE: {e}"))?;
    let archive_unique_key = archive_unique_key_from_bootstrap_pe(data)
        .map_err(|e| format!("bootstrap archiveUniqueKey: {e}"))?;
    Ok(BootstrapStaticData {
        params_payload,
        params,
        warning,
        unique_utf16le,
        archive_unique_key,
    })
}

/// Extracts the first bootstrap argument from STARTUP.TJS bytecode.
///
/// Newer Wamsoft wrapper scripts can compile the top-level `_bootStrap(...)`
/// call with a different instruction layout. If exact disassembly cannot find
/// it, fall back to the ranked DATA-pool string candidates used by the modern
/// recovery path (the bootstrap prefix is normally the first candidate).
fn bootstrap_input_from_startup(startup_tjs: &[u8]) -> Result<String, String> {
    let parse_error = match load_tjs2_bytecode(startup_tjs) {
        Ok(file) => match startup_bootstrap_input(&file) {
            Ok(value) => return Ok(value),
            Err(err) => err.to_string(),
        },
        Err(err) => err.to_string(),
    };
    crate::cxdec::krkr_exe::bootstrap_input_candidates(startup_tjs)
        .into_iter()
        .next()
        .ok_or(parse_error)
}

/// Finds the string argument passed to the startup bootstrap function.
fn startup_bootstrap_input(file: &Tjs2File) -> tjs::Result<String> {
    let Some(top) = file.objects.get(file.toplevel as usize) else {
        return Err(TjsError::new("STARTUP.TJS toplevel object is out of range"));
    };
    if !top_level_has_bootstrap_registration(top, &file.const_pools) {
        return Err(TjsError::new(
            "STARTUP.TJS bootstrap function object not found",
        ));
    }

    let instructions = decode_instructions(&top.code);
    let mut regs: Vec<Option<ConstValue>> = Vec::new();
    let mut matches = Vec::new();
    for instr in &instructions {
        if instr.op == OP_CALLD
            && is_bootstrap_call(top, &file.const_pools, instr)
            && let Some(value) = call_first_string_arg(instr, &regs)
        {
            matches.push(value);
        }
        apply_const_flow(top, &file.const_pools, instr, &mut regs);
    }

    matches.sort();
    matches.dedup();
    match matches.len() {
        0 => Err(TjsError::new(
            "STARTUP.TJS bootstrap input string not found from disasm",
        )),
        1 => Ok(matches.remove(0)),
        _ => Err(TjsError::new(
            "STARTUP.TJS bootstrap input string is ambiguous",
        )),
    }
}

fn top_level_has_bootstrap_registration(top: &Tjs2Object, pools: &ConstPools) -> bool {
    let instructions = decode_instructions(&top.code);
    let Some(instr) = instructions.first() else {
        return false;
    };
    if instr.op != OP_CONST || instr.operands.len() < 2 {
        return false;
    }
    if !matches!(
        object_data(top, instr.operands[1]),
        Some(Variant::InterObject(_) | Variant::InterGenerator(_))
    ) {
        return false;
    }

    let mut next = 1usize;
    if next < instructions.len() && instructions[next].op == OP_CHGTHIS {
        next += 1;
    }
    next < instructions.len() && is_bootstrap_registration(top, pools, &instructions[next])
}

fn is_bootstrap_registration(object: &Tjs2Object, pools: &ConstPools, instr: &Instruction) -> bool {
    if instr.op != OP_SPDS || instr.operands.len() < 3 || instr.operands[0] != -1 {
        return false;
    }
    let Some(Variant::String(name_index)) = object_data(object, instr.operands[1]) else {
        return false;
    };
    pools
        .strings
        .get(*name_index as usize)
        .is_some_and(|name| name == "_bootStrap")
}

fn is_bootstrap_call(object: &Tjs2Object, pools: &ConstPools, instr: &Instruction) -> bool {
    if instr.operands.len() < 4 || instr.operands[1] != -2 || instr.operands[3] != 2 {
        return false;
    }
    let Some(Variant::String(name_index)) = object_data(object, instr.operands[2]) else {
        return false;
    };
    pools
        .strings
        .get(*name_index as usize)
        .is_some_and(|name| name == "_bootStrap")
}

fn call_first_string_arg(instr: &Instruction, regs: &[Option<ConstValue>]) -> Option<String> {
    if instr.operands.len() < 5 || instr.operands[3] <= 0 {
        return None;
    }
    match reg(regs, instr.operands[4]) {
        Some(ConstValue::String(value)) => Some(value.clone()),
        _ => None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use tjs::Tjs2Object;

    #[test]
    fn extracts_startup_bootstrap_input_from_call_disasm() {
        let strings = vec![
            "_bootStrap".to_owned(),
            "Game/secret-startup-token".to_owned(),
            String::new(),
        ];
        let top = Tjs2Object {
            index: 0,
            parent: -1,
            name_string_index: -1,
            name: None,
            context_type: 0,
            max_variable_count: 0,
            variable_reserve_count: 0,
            max_frame_count: 0,
            func_decl_arg_count: 0,
            func_decl_unnamed_arg_array_base: 0,
            func_decl_collapse_base: 0,
            prop_setter: -1,
            prop_getter: -1,
            super_class_getter: -1,
            code: vec![
                OP_CONST, 1, 0, OP_CHGTHIS, 1, -1, OP_SPDS, -1, 1, 1, OP_CONST, 4, 2, OP_CONST, 5,
                3, OP_CALLD, 6, -2, 1, 2, 4, 5,
            ],
            data: vec![
                Variant::InterObject(1),
                Variant::String(0),
                Variant::String(1),
                Variant::String(2),
            ],
            scgetterps: Vec::new(),
            properties: Vec::new(),
        };
        let bootstrap = Tjs2Object {
            index: 1,
            parent: 0,
            name_string_index: 0,
            name: Some("_bootStrap".to_owned()),
            context_type: 1,
            max_variable_count: 0,
            variable_reserve_count: 0,
            max_frame_count: 0,
            func_decl_arg_count: 2,
            func_decl_unnamed_arg_array_base: 0,
            func_decl_collapse_base: 0,
            prop_setter: -1,
            prop_getter: -1,
            super_class_getter: -1,
            code: Vec::new(),
            data: Vec::new(),
            scgetterps: Vec::new(),
            properties: Vec::new(),
        };
        let file = Tjs2File {
            toplevel: 0,
            const_pools: ConstPools {
                strings,
                ..ConstPools::default()
            },
            objects: vec![top, bootstrap],
        };

        assert_eq!(
            startup_bootstrap_input(&file).unwrap(),
            "Game/secret-startup-token"
        );
    }
}

#[cfg(test)]
mod hxv4_archive_tests {
    use super::crypto::cx_hash::{file_hash, path_hash};
    use super::crypto::hxv4_compute::{HxChachaDecryptor, HxFilter, unicode_name_from_hash};
    use super::crypto::hxv4_shellcode::{CONTROL_BLOCK_SIGNATURE, CxEncryption, CxScheme};
    use super::xp3::{
        MAGIC, Xp3Archive, Xp3Cipher, Xp3Entry, Xp3HxDerivedIndexKeys, Xp3HxIndexKey, Xp3HxOptions,
    };
    use flate2::Compression;
    use flate2::write::ZlibEncoder;
    use std::io::Write as _;
    use std::path::PathBuf;

    fn chunk(sig: &[u8; 4], payload: &[u8]) -> Vec<u8> {
        let mut v = sig.to_vec();
        v.extend_from_slice(&(payload.len() as i64).to_le_bytes());
        v.extend_from_slice(payload);
        v
    }

    fn write_bytes(b: &[u8], out: &mut Vec<u8>) {
        out.push(0x03);
        out.extend_from_slice(&(b.len() as i32).to_be_bytes());
        out.extend_from_slice(b);
    }

    fn write_int(v: i64, out: &mut Vec<u8>) {
        out.push(0x04);
        out.extend_from_slice(&v.to_be_bytes());
    }

    fn write_array_header(count: usize, out: &mut Vec<u8>) {
        out.push(0x81);
        out.extend_from_slice(&(count as i32).to_be_bytes());
    }

    fn fake_control_block() -> Vec<u32> {
        let mut bytes = CONTROL_BLOCK_SIGNATURE.to_vec();
        bytes.resize(4096, 0);
        for (i, b) in bytes
            .iter_mut()
            .enumerate()
            .skip(CONTROL_BLOCK_SIGNATURE.len())
        {
            *b = (i % 251) as u8;
        }
        bytes
            .chunks_exact(4)
            .map(|q| u32::from_le_bytes([q[0], q[1], q[2], q[3]]))
            .collect()
    }

    fn adler32(data: &[u8]) -> u32 {
        let (mut a, mut b) = (1u32, 0u32);
        for &byte in data {
            a = (a + byte as u32) % 65521;
            b = (b + a) % 65521;
        }
        (b << 16) | a
    }

    fn build_hxv4_index_blob(
        key1: &[u8; 32],
        key2: &[u8; 16],
        domain: &str,
        files: &[(&str, &str, i64, i64)],
    ) -> (Vec<u8>, Vec<(String, i64)>) {
        let domain_hash = path_hash(domain, "xp3hnp");
        let mut table = Vec::new();
        write_array_header(2, &mut table);
        write_bytes(&domain_hash, &mut table);
        write_array_header(files.len() * 2, &mut table);
        let mut synthetic = Vec::new();
        for (dir, name, id, key) in files {
            let fh = file_hash(name, "xp3hnp");
            write_bytes(&fh, &mut table);
            write_array_header(2, &mut table);
            write_int(*id, &mut table);
            write_int(*key, &mut table);
            let _ = dir;
            synthetic.push((unicode_name_from_hash(*id as u32), *id));
        }
        // The domain used when hashing the file name is actually the extra
        // `xp3hnp`; directory is not part of this synthetic test's index.
        let mut compressed = Vec::new();
        {
            let mut enc = ZlibEncoder::new(&mut compressed, Compression::default());
            enc.write_all(&table).unwrap();
            enc.finish().unwrap();
        }
        let mut plain = vec![0u8; 4];
        plain.extend_from_slice(&compressed);
        let mut crypt = HxChachaDecryptor::new(key1, key2, [1, 0]).unwrap();
        crypt.decrypt_in_place(&mut plain);
        let mut blob = vec![0u8; 16];
        blob.extend_from_slice(&plain);
        (blob, synthetic)
    }

    fn make_cx() -> CxEncryption {
        let scheme = CxScheme {
            mask: 0x275,
            offset: 0x380,
            prolog_order: [2, 1, 0],
            odd_branch_order: [3, 0, 5, 4, 2, 1],
            even_branch_order: [2, 6, 0, 4, 7, 3, 1, 5],
            control_block: Some(fake_control_block()),
            tpm_file_name: None,
            nana_random_seed: None,
            hx_random_type: Some(0),
        };
        CxEncryption::new(scheme, None).unwrap()
    }

    struct HxTestCipher<'a> {
        cx: &'a mut CxEncryption,
        filter_key: u64,
    }

    impl Xp3Cipher for HxTestCipher<'_> {
        fn is_encrypted(&self, entry: &Xp3Entry) -> bool {
            entry.hx_info.is_some()
        }
        fn decrypt(&mut self, _hash: u32, _offset: u64, _data: &mut [u8]) -> std::io::Result<()> {
            Ok(())
        }
        fn decrypt_entry(
            &mut self,
            entry: &Xp3Entry,
            offset: u64,
            data: &mut [u8],
        ) -> std::io::Result<()> {
            let info = entry.hx_info.as_ref().unwrap();
            let mut entry_key = info.key as u64;
            if info.id & 0x1_0000_0000 == 0 {
                entry_key ^= self.filter_key;
            }
            let key = super::crypto::hxv4_compute::HxFilterKey::from_entry_key(
                self.cx, entry_key, !entry_key,
            )
            .map_err(|e| std::io::Error::new(std::io::ErrorKind::InvalidData, format!("{e}")))?;
            let filter = HxFilter::new(key);
            filter.decrypt(offset, data);
            Ok(())
        }
    }

    #[test]
    fn synthetic_hxv4_archive_index_and_content_round_trip() {
        let key1 = [0x11u8; 32];
        let key2 = [0x22u8; 16];
        let alt_key1 = [0x33u8; 32];
        let alt_key2 = [0x44u8; 16];
        let filter_key: u64 = 0x1122_3344_5566_7788;
        let plain_a = {
            let mut v = b"\x89PNG\r\n\x1a\n".to_vec();
            v.extend((0..5000u32).map(|i| (i % 251) as u8));
            v
        };
        let plain_b = b"// scenario text\n@say\n".to_vec();
        let files = [
            ("", "bg/a.png", 1i64, 0x1234_5678_9abc_def0u64 as i64),
            ("", "script/x.ks", 2i64, 0x0fed_cba9_8765_4321u64 as i64),
        ];
        let (blob, synthetic) = build_hxv4_index_blob(&key1, &key2, "", &files);

        // Encrypt entry contents with the same filter (XOR is symmetric).
        let mut cx = make_cx();
        let mut encrypted = Vec::new();
        for (i, plain) in [&plain_a, &plain_b].iter().enumerate() {
            let (_, id) = &synthetic[i];
            let info = super::crypto::hxv4_compute::HxEntryInfo::new(*id, files[i].3);
            let entry_key = (info.key as u64) ^ filter_key;
            let key = super::crypto::hxv4_compute::HxFilterKey::from_entry_key(
                &mut cx, entry_key, !entry_key,
            )
            .unwrap();
            let filter = HxFilter::new(key);
            let mut data = plain.to_vec();
            filter.decrypt(0, &mut data);
            encrypted.push(data);
        }

        let mut data_section = Vec::new();
        let mut records = Vec::new();
        for (i, ((name, _), content)) in synthetic.iter().zip(encrypted.iter()).enumerate() {
            let _ = files[i].0;
            let offset = 19 + data_section.len() as i64;
            records.push((name.clone(), offset, content.len() as i64));
            data_section.extend_from_slice(content);
        }
        let blob_offset = 19 + data_section.len() as i64;
        let mut file_chunks = Vec::new();
        for (i, (name, offset, len)) in records.iter().enumerate() {
            let mut info = Vec::new();
            info.extend_from_slice(&1u32.to_le_bytes());
            info.extend_from_slice(&(*len as i64).to_le_bytes());
            info.extend_from_slice(&(*len as i64).to_le_bytes());
            let units: Vec<u16> = name.encode_utf16().collect();
            info.extend_from_slice(&(units.len() as i16).to_le_bytes());
            for u in units {
                info.extend_from_slice(&u.to_le_bytes());
            }
            let mut segm = Vec::new();
            segm.extend_from_slice(&0i32.to_le_bytes());
            segm.extend_from_slice(&offset.to_le_bytes());
            segm.extend_from_slice(&(*len as i64).to_le_bytes());
            segm.extend_from_slice(&(*len as i64).to_le_bytes());
            let mut file_chunk = chunk(b"info", &info);
            file_chunk.extend(chunk(b"segm", &segm));
            let adlr = if i == 0 {
                adler32(&plain_a)
            } else {
                adler32(&plain_b)
            };
            file_chunk.extend(chunk(b"adlr", &adlr.to_le_bytes()));
            file_chunks.extend(chunk(b"File", &file_chunk));
        }
        let mut hux_payload = Vec::new();
        hux_payload.extend_from_slice(&blob_offset.to_le_bytes());
        hux_payload.extend_from_slice(&(blob.len() as u32).to_le_bytes());
        hux_payload.extend_from_slice(&0i16.to_le_bytes());
        let mut index = chunk(b"Hxv4", &hux_payload);
        index.extend(file_chunks);

        let mut archive = Vec::new();
        archive.extend_from_slice(MAGIC);
        let idx_pos = archive.len();
        archive.extend_from_slice(&0i64.to_le_bytes());
        archive.extend_from_slice(&data_section);
        archive.extend_from_slice(&blob);
        let index_offset = archive.len() as i64;
        archive.push(0u8);
        archive.extend_from_slice(&(index.len() as i64).to_le_bytes());
        archive.extend_from_slice(&index);
        archive[idx_pos..idx_pos + 8].copy_from_slice(&index_offset.to_le_bytes());

        let path: PathBuf =
            std::env::temp_dir().join(format!("krkrsdl3_hxv4_{}.xp3", std::process::id()));
        std::fs::write(&path, &archive).unwrap();
        let options = Xp3HxOptions {
            index_key1: None,
            index_key2: None,
            index_key_dict: Default::default(),
            derived_index_keys: Some(Xp3HxDerivedIndexKeys {
                default: Xp3HxIndexKey {
                    key1: key1.to_vec(),
                    key2: key2.to_vec(),
                },
                alternate: Xp3HxIndexKey {
                    key1: alt_key1.to_vec(),
                    key2: alt_key2.to_vec(),
                },
            }),
            names_file: None,
        };
        let mut arch = Xp3Archive::open_with_hx(&path, options).expect("open Hxv4 archive");
        assert_eq!(arch.entries.len(), 2);
        assert!(arch.entries.iter().all(|e| e.hx_info.is_some()));
        assert_eq!(arch.entries[0].hx_info.as_ref().unwrap().id, files[0].2);
        assert_eq!(arch.entries[0].hx_info.as_ref().unwrap().key, files[0].3);

        let mut cipher = HxTestCipher {
            cx: &mut cx,
            filter_key,
        };
        assert_eq!(arch.read_entry(0, &mut cipher).unwrap(), plain_a);
        assert_eq!(arch.read_entry(1, &mut cipher).unwrap(), plain_b);
        std::fs::remove_file(&path).ok();
    }

    fn wrap_minimal_tjs_with_string(text: &str) -> Vec<u8> {
        let mut data = Vec::new();
        // DATA layout: bytes/shorts/ints/longs/doubles counts (all zero).
        for _ in 0..5 {
            data.extend_from_slice(&0u32.to_le_bytes());
        }
        data.extend_from_slice(&1u32.to_le_bytes()); // string count
        let units: Vec<u16> = text.encode_utf16().collect();
        data.extend_from_slice(&(units.len() as u32).to_le_bytes());
        for unit in &units {
            data.extend_from_slice(&unit.to_le_bytes());
        }
        if units.len() & 1 == 1 {
            data.extend_from_slice(&0u16.to_le_bytes());
        }
        data.extend_from_slice(&0u32.to_le_bytes()); // octet count
        let mut objs = Vec::new();
        objs.extend_from_slice(&0i32.to_le_bytes()); // toplevel
        objs.extend_from_slice(&0i32.to_le_bytes()); // objcount

        let mut buf = b"TJS2100\0".to_vec();
        let total = 12 + 8 + data.len() + 8 + objs.len();
        buf.extend_from_slice(&(total as u32).to_le_bytes());
        buf.extend_from_slice(b"DATA");
        buf.extend_from_slice(&((data.len() + 8) as u32).to_le_bytes());
        buf.extend_from_slice(&data);
        buf.extend_from_slice(b"OBJS");
        buf.extend_from_slice(&((objs.len() + 8) as u32).to_le_bytes());
        buf.extend_from_slice(&objs);
        buf
    }

    #[test]
    fn bootstrap_input_falls_back_to_data_pool_candidate() {
        let tjs = wrap_minimal_tjs_with_string("Synthetic Bootstrap Prefix");
        assert_eq!(
            super::bootstrap_input_from_startup(&tjs).unwrap(),
            "Synthetic Bootstrap Prefix"
        );
    }
}
