# Cxdec / Hxv4 运行时解密支持

日期：2026-12-21（Hxv4 legacy/modern + 启动引导层；含两个真实样本离线验证）

本次为 `krkrsdl3` 增加 XP3 内容加密运行时与 Hxv4 启动引导层，覆盖目前已知的全部 Hxv4 形态：

| 类型 | XP3 形态 | 支持内容 |
| --- | --- | --- |
| Hxv4 · legacy bootstrap 系（`cxdec-tools` / usefulunpack） | 索引内含 `Hxv4` chunk，条目名为 entry id 派生的合成 Unicode 名 | EXE 资源静态派生 bootstrap 密钥、HxChacha 索引解密（zlib + 大端 TJS Variant）、逐条目的 `HxFilter`（span + header key）流过滤、`pathHash`/`fileHash` 逻辑名查找 |
| Hxv4 · modern Special 系（`xp3-brute` / `hktkqj`） | 同样的 `Hxv4` descriptor + 合成 Unicode 条目名 | EXE 资源静态派生（含 SteamStub 3.1 归一化、嵌套 PE）、XChaCha20-Poly1305 索引认证解密、重建 `FilterManager` / DripValue VM 原生过滤状态（128 lanes、xoroshiro128++/**、4 层流异或）、路径/文件名哈希查找 |
| Hxv4 启动引导层 | 游戏 EXE 内嵌加密 `STARTUP.TJS` | 以 EXE 解密出的 `TJS2100` 字节码作为启动脚本；`System.bootStrap`、`System.checkSignature`、`Storages.setDefaultPath`、`Storages.CompoundStorageMedia`、`Storages.archiveUniqueKey`、`Storages.mountBRes`、`Plugins.linkZ(bres://…)`；`arc://` 存储媒体与默认路径前缀 |

没有内置任何具体游戏的密钥、`drip_program.json` 或游戏资源；所有参数均在打开游戏目录时从用户自己的游戏文件现场派生。测试仅使用合成 fixture 与公开算法向量。

## 代码位置

- 解密核心（Rust，feature `cxdec`，默认开启）：
  - `rust/src/cxdec/crypto/`：legacy Hxv4（移植自 MIT 的 `cxdec-tools`，Copyright (c) 2026 bfloat16，见 `rust/src/cxdec/LICENSE-cxdec-tools`）：`hxv4_compute.rs`（Hx 索引/HxFilter）、`hxv4_shellcode.rs`（Cx VM / 控制块 / Hx 随机）、`cx_hash.rs`、`bootstrap_alg.rs`、`bootstrap_key.rs`、`exe_resource.rs`。
  - `rust/src/cxdec/mod.rs`：从 EXE 资源派生 legacy `Hxv4Scheme` 与 TJS2 字节码反汇编提取。
  - `rust/src/cxdec/hxv4_native.rs`：重建 `Hxv4NativeFilterManager`（DripValue VM / 状态机），移植自 MIT 的 `xp3-brute`。
  - `rust/src/cxdec/modern_hxv4.rs`：modern Hxv4 索引的 XChaCha20-Poly1305 认证解密、严格大端 TJS 对象解析、`hxv4_path_hash` / `hxv4_filename_hash`。
  - `rust/src/cxdec/krkr_exe.rs` + `pe_normalize.rs` + `compat_error.rs`：EXE/嵌套 PE/SteamStub 分析、`derive_bootstrap_shared`（Argon2i + Keccak sponge + BLAKE2s）、nonce0/nonce1/archive seed 候选、重建原生 FilterManager，移植自 `xp3-brute`。
  - `rust/src/cxdec/tjs.rs`、`exe.rs`、`xp3.rs`：TJS2 字节码解析子集、EXE 资源读取、合成 XP3 回归测试解析器。
  - `rust/src/cxdec/ffi.rs`：`kr_cxdec_*` C ABI（统一处理 legacy/modern scheme、索引、过滤器与哈希查询）。
- C++ 归档层与引导层接入：
  - `cpp/core/archive/CxdecRuntime.h/.cpp`：C++ 门面；未链接 Rust 时编译为空实现。
  - `cpp/core/archive/CxdecBootstrap.h/.cpp`：按项目目录缓存 Hxv4 scheme，提供启动脚本与 `pathHash`/`fileHash` 给 TJS 钩子。
  - `cpp/core/archive/TVPArchive.h/.cpp`：`ResolveExtraIndex` 钩子供哈希寻址条目使用。
  - `cpp/core/archive/XP3Archive.h/.cpp`：解析 `Hxv4` chunk、绑定合成名、构建 `(pathHash, fileHash) -> entry` 查找表、在 `Read` 中按逻辑偏移应用 HxFilter / modern FilterState。
  - `cpp/core/archive/TVPStorage.cpp/.h`：`TVPSetDefaultStoragePath`（相对路径前缀）、`arc://` Hxv4 存储媒体（按 patch/data 优先级搜索项目 XP3 归档）。
  - `cpp/core/script/tjsNativeSystem.cpp`：`System.bootStrap`、`System.checkSignature`。
  - `cpp/core/script/tjsNativeStorages.cpp`：`Storages.setDefaultPath`、`mountBRes`、`archiveUniqueKey`、`_cxdecPathHash`、`_cxdecFileHash`、嵌套 `Storages.CompoundStorageMedia` 原生类。
  - `cpp/core/script/tjsNativePlugins.cpp`：`Plugins.linkZ`，忽略 `bres://` 的 bootstrap 插件加载（已由内置实现取代）。
  - `cpp/core/script/TVPScript.cpp`：启动时若存在 Hxv4 scheme 且解密出 `TJS2100` 的 `STARTUP.TJS`，改用 `TVPExecuteBytecode` 执行并跳过归档 `startup.tjs` 查找。
- 构建：`cpp/rust.cmake` 使用 `scheduler,cxdec`，`cpp/wgpu.cmake` 通过 presenter 的 `kr_runtime`（默认 `cxdec` feature）打包；两条路径均定义 `KR_CXDEC_RUST=1`。Rust 依赖锁在 `rust/Cargo.lock` 与 `rust/presenter/Cargo.lock`：`aes 0.8`、`argon2 0.5.3`、`blake2 0.10.6`、`chacha20poly1305 0.10`、`flate2 1`、`keccak 0.2`、`pelite 0.10`、`sha3 0.12`。

## 关键流程

### Hxv4 · legacy bootstrap 系

```
game.exe (+ salt)
  ├─ TEXT/127 -> bres://./<startup_key>/
  ├─ RCDATA/STARTUP.TJS -> ChaCha8(SHA3-384(startup_key_utf16le + salt)) -> TJS2100
  ├─ 反汇编 STARTUP.TJS -> bootstrap prefix / bootstrap filter path
  ├─ 遍历游戏目录全部 EXE 候选取首个能解出合法 bres 资源者（跳过 BootStrap/Uninstall 等壳）
  ├─ bootstrap 输入优先用 STARTUP.TJS 反汇编；新模板布局不匹配时回退 DATA 池字符串候选
  └─ RCDATA/BOOTSTRAP -> ChaCha8 -> skip 8 -> zlib -> 随机 MZ DLL（仅供静态扫描配置）
       └─ PARAMS / WARNING / UNIQUE / archiveUniqueKey -> Argon2i + Keccak + BLAKE2s
          -> control_block, hx_filter_key, default/alternate 索引 key

XP3 index "Hxv4" descriptor -> 读入表
  -> HxChacha + zlib + TJS Variant -> (pathHash, fileHash, entry_id, key)
  -> 条目内容 zlib 后按 (entry_id, key, hx_filter_key) 派生 HxFilter -> 按 CurPos 流解密
```

### Hxv4 · modern Special 系

```
game.exe（可含 SteamStub / 嵌套 PE -> pe_normalize + scan_pe_candidates）
  ├─ 提取 STARTUP.TJS / BOOTSTRAP / TEXT/127 与 salt（bres 解密同源）
  ├─ PARAMS / WARNING / UNIQUE + archive seed 候选
  ├─ derive_bootstrap_shared: Argon2i(8KiB, 3 passes, 1 lane, 64 bytes) + Keccak sponge
  ├─ nonce0 = derive_nonce0(unique_utf16le, archive_seed)，nonce1 来自 shared
  └─ CxSponge(136, 0x1f).squeeze(0x2000) -> 1024-word control table
       └─ Hxv4NativeFilterManager::from_params_and_table + holder words (nonce0 前 8 字节)

XP3 "Hxv4" payload: tag[16] || XChaCha20-Poly1305 ciphertext（tag 前置换位后认证）
  -> 明文: u32 原始大小 + zlib(大端 TJS Variant)
  -> 记录: packed64 (低 32 位=id，次 16 位=archive_slot，低 16 位=local/filter flag), entry_key
  -> 合成名 hxv4_fake_name(id) 绑定 XP3 条目
  -> 过滤器: manager.state_for_entry(entry_key, local_flag) 按逻辑偏移 apply（对称 XOR）
  -> 查找哈希: path_hash(空根或带尾斜杠目录前缀) [8B 小端存储字节序 SipHash-2-4] + filename_hash [32B BLAKE2s]
```

### 启动引导层

1. `TVPExecuteStartupScript` 开始时清空默认路径；若 `CxdecBootstrap::ProjectScheme()` 能从项目目录 EXE 得到 Hxv4 scheme 与解密后的 `STARTUP.TJS`，先用 `TVPExecuteBytecode` 执行该字节码并提前返回。
2. 预置少量脚本兼容函数：`global.getFullPath` 转发 `Storages.getFullPath`，`global.parseArchiveIndex` 返回空数组，`global.isExistentStorageNoSearchNoNormalize` 转发到 `Storages` 方法，并提供 `rootDomain_` 兜底（均为 Wamsoft 启动脚本直接使用但非标准全局的符号）。
3. 脚本使用到的 Wamsoft 引导 API 由原生类提供：
   - `System.bootStrap(prefix, cb)` 返回 32 字节 octet（仅作脚本透传）；
   - `System.checkSignature(...)` 返回 true（兼容运行时不校验 `.sig`）；
   - `Storages.setDefaultPath(path)` 设置相对存储名前缀（典型值 `arc://./` 或 `file:///.../data.xp3>`）；
   - `Storages.CompoundStorageMedia(name, mediaName, hashKey)` 暴露 `pathHash/fileHash/mount/entryDomain/assignDomain/assignFiles/clearDomain`，内部真实路由由归档层完成；`mount` 首包返回 domain 0（脚本据此识别初始域），后续按实例递增；
   - `arc://` 媒体把逻辑路径发给项目内每个 XP3 归档的 Hxv4 哈希查找，按 `patch.xp3`、`data.xp3`、其余顺序匹配；
   - `Plugins.linkZ("bres://.../bootstrap")` 直接成功返回，不再尝试加载 Windows DLL。

## 验证记录

```text
$ cd rust && cargo test --lib --no-default-features --features scheduler,cxdec
test result: ok. 99 passed; 0 failed

$ cargo check --locked --target aarch64-linux-android --no-default-features --features scheduler,cxdec
Finished

$ cd rust/presenter && cargo check --locked --target aarch64-linux-android --features scheduler
Finished

$ NDK clang++ -std=c++17 -fsyntax-only（带/不带 -DKR_CXDEC_RUST）
CxdecBootstrap.cpp / CxdecRuntime.cpp / TVPStorage.cpp / XP3Archive.cpp /
tjsNativeStorages.cpp / tjsNativeSystem.cpp / tjsNativePlugins.cpp / TVPScript.cpp
全部 0 errors
```

Rust 测试覆盖（99 项）新增：

- `cxdec::hxv4_archive_tests::synthetic_hxv4_archive_index_and_content_round_trip`：legacy Hx 索引/HxFilter 合成归档还原
- `cxdec::krkr_exe::tests::modern_hxv4_synthetic_recovery_and_filter_round_trip`：modern XChaCha20-Poly1305 索引加密 + `recover_hxv4_keys_from_analysis` 密钥恢复 + 原生 FilterManager 流过滤往返
- `cxdec::modern_hxv4::tests::hxv4_hash_vectors_match_reference_algorithm`：modern 路径/文件名哈希公开向量（`218649617CA9D494`、`D9FB4859…48E9`），以及索引表小端存储字节序（`94D4A97C61498621`、与 legacy `path_hash("scenario/")` 一致）
- `cxdec::modern_hxv4::tests::xchacha_poly1305_tag_prefix_round_trip`：tag 前置布局的认证解密与对象解析
- `cxdec::modern_hxv4::tests::malformed_modern_counts_and_non_ascii_hex_are_rejected`：modern 畸形数组计数、非 ASCII hex 与超大声明解压大小拒绝
- `cxdec::hxv4_archive_tests::bootstrap_input_falls_back_to_data_pool_candidate`：STARTUP.TJS 反汇编失败时 DATA 池候选回退
- `cxdec::hxv4_native::tests::*`：128 lane 构建、`drip64` 回归向量、流过滤对称性
- `cxdec::ffi::tests::ffi_modern_lookup_hashes_and_filter_round_trip`：modern FFI 查找哈希候选（带尾斜杠/裸目录/rooted）与过滤往返
- `cxdec::ffi::tests::ffi_hxv4_index_and_filter_round_trip`：legacy FFI 索引/过滤往返；附带零填充/截断 Hxv4 索引拒绝测试
- `cxdec::ffi::tests::modern_records_skip_non_local_archive_slots`：modern 索引仅暴露本地 `archive_slot == 0` 记录
- `cxdec::crypto::hxv4_compute::tests::*`：legacy Hx 索引畸形长度/嵌套深度拒绝与随机输入不 panic
- `cxdec::tjs::tests::*`：TJS2100 DATA/OBJS 异常计数拒绝与随机输入不 panic
- `cxdec::xp3::tests::*`：损坏 zlib 返回错误而非 panic、超大索引长度无分配拒绝、64KiB 分块边界处的内嵌 XP3 magic 定位
- 以及既有 bootstrap KDF 公开向量、TJS2 反汇编、XP3 解析等测试

宿主 C++ harness 链接 `libkr_runtime.a` 验证：`abi=1 available=1`，`hash_pair` 输出 `94d4a97c61498621` 等。

真实样本离线验证（本机临时诊断工具与测试目录未随 PR 提交，样本、路径与密钥派生数据均不纳入仓库）：

```text
Legacy bootstrap 样本（2026-12 全量离线验证）：
  15 个 plain XP3（另有 1 个伪装为 .xp3 的 PE32 补丁模块）
  entries=48115 records=48114 bound=48114 unbound_records=0
  dummy=15；unbound_entries=1（data.xp3 中明文 316B startup.tjs 诱饵/警告脚本）
  --full 解密并校验（跳过占位）：tested=48099 ok=48099 fail=0
```

该样本使用 XP3 `0x17` 指针块（真实索引偏移在 archive+0x20），C++ `XP3Archive::Init` 已加入处理；伪装成 `.xp3` 的非归档文件不再中止 auto-path 重建。样本实际命中 legacy bootstrap 家族（HxChacha 索引 + `HxFilter`）。

```text
Modern Special 样本（2026-12 全量离线验证）：
  13 个 plain XP3（patch.xp3 flags=0x1 使用 nonce1，其余 flags=0x0 使用 nonce0）
  entries=62034 records=62033 bound=62033 unbound_records=0
  dummy=13；unbound_entries=1（data.xp3 中明文 316B startup.tjs 诱饵脚本）
  --full 解密并校验：tested=62020 ok=62020 fail=0
  逻辑名查找 startup.tjs 与 system/initialize.tjs 均命中
```

该样本命中 modern Special 家族（XChaCha20-Poly1305 Hxv4 表 + 重建原生 DripValue FilterManager），并实测发现/修正了 modern 查找哈希边界：索引表的 `path_hash` 以**小端字节序**存储（与 legacy `cx_hash::path_hash` 同字节序，例如根路径 `94D4A97C61498621`），目录路径带尾部 `/`（如 `scenario/`、`system/`）；FFI `lookup_hashes`/`hash_path` 已改用该存储字节序并保留带尾斜杠、裸目录和 rooted 候选；根路径是空字符串 hash（`94D4A97C61498621`），而字面量 `/` 在参考 Python `resource_hash.py` 中走普通字符串 hash（`FEDC8DEB8EA3C229`），两者已区分。

## 已知边界与后续

1. **真实商业游戏仅完成离线核心验证**：已用本机真实目录验证 legacy bootstrap 家族（《魔女的夜宴（官中）》15 个 XP3、48,114 条记录绑定解密、48,099 条非占位条目全量 Adler32 通过）和 modern Special 家族（《ライムライト・レモネードジャム（汉化硬盘版）》13 个 XP3、62,033 条记录绑定解密、62,020 条非占位条目全量 Adler32 通过，覆盖 nonce0/nonce1）；尚未在设备上跑完整 Android 启动流程（启动脚本、资源加载、Live2D/动态 CG、存档）。仓库与本次改动不含任何游戏资产。
2. **modern 系的 effective-filter 回退未移植**：`xp3-brute` 对无法重建 FilterManager 的个别旧标题还有一套从明文统计推断逐条 effective filter 的回退算法，本次未包含；当前覆盖能由 PARAMS/control table 重建原生 FilterManager 的全部已知 modern 标题。
3. **启动引导层是兼容子集**：针对 Wamsoft 典型 `STARTUP.TJS`（`System.bootStrap`、`Storages.CompoundStorageMedia`、`arc://`）实现；不同游戏若在启动脚本中调用其它自定义 bootstrap 插件方法，可能还需要补对应桩。`.sig` 签名校验被跳过，`bres://` 资源/插件不提供实际挂载（`mountBRes` 返回 -1，`Plugins.linkZ(bres://…)` 直接成功）。
4. **AutoPath 枚举**：Hxv4 条目为合成名，`GetFirstIndexStartsWith` 无法列出真实目录；显式 `arc://` 逻辑路径与归档内哈希查找可用。
5. **性能**：modern 密钥恢复包含 Argon2i 与候选循环，仅首次打开某归档/项目时发生；过滤器在条目首次读取时惰性派生并缓存。
