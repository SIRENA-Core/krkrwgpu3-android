# 阶段记录：Kirikiroid2Web 补齐 Phase 6（host 插件测试体系与收尾）

- 日期：2026-12-19
- 基线 HEAD：`7e5e64b`（Phase 4 真机修复）
- 关联：`docs/Kirikiroid2Web插件与Emote补齐计划.md` §4 Phase 6

## 改动概览

| 文件/目录 | 内容 |
|---|---|
| `macos/CMakeLists.txt` | 将除 `macos_main.cpp` 外的宿主源抽为 OBJECT 库 `krkrwgpu3_macos_core`，`krkrwgpu3_macos` 通过 `$<TARGET_OBJECTS:...>` 链接；新增 `KR_BUILD_PLUGIN_TESTS`（默认 ON）并引入 `tests/plugin-tests` |
| `tests/plugin-tests/CMakeLists.txt` | 新增 `plugin_tests` 可执行目标，链接 `krkrwgpu3_macos_core` 对象与宿主库，定义 `TEST_FILES_PATH`，添加 ctest 用例；测试侧启用 `-ffp-contract=off` |
| `tests/plugin-tests/run.sh` | host 测试运行脚本（支持 `PLUGIN_TESTS_BIN`/`KR_BUILD_DIR`，透传过滤参数） |
| `tests/plugin-tests/main.cpp`、`test_config.h`、`support/ncb_test_support.h`、`tvp_get_list_at.cpp` | 测试入口、夹具路径与 TJS/ncbind 测试支持、存储列表 helper |
| `tests/plugin-tests/files/tjs2/test.tjs` | 自建最小 TJS 夹具（不复制游戏资产） |
| `tests/plugin-tests/shim/catch2/**` | 最小 Catch 兼容层扩展：`REQUIRE_FALSE`、`REQUIRE_THROWS(_AS/_WITH)`、`REQUIRE_NOTHROW`、`CHECK`、可变参数断言、`SECTION`、`SKIP`、`Approx`、`Session` 等 |
| `tests/plugin-tests/shim/impl/*.h`、`shim/Plugin*.h` | 为 motionplayer 用例提供本项目核心头映射/测试期兼容壳 |
| `tests/plugin-tests/lzfs-dll.cpp`、`alphamovie-dll.cpp`、`psbfile-dll.cpp`、`motionplayer-ttstr-hash-test.cpp`、`motionplayer-dll.cpp` | 移植 krkr2-web 插件测试（含 `motionplayer-dll.cpp` 全部 357 个 TEST_CASE），适配窄字符 `TJS_N`、本项目 include 布局与测试支持层 |
| `cpp/core/render/RenderManager.cpp` | 修正 `tTVPSoftwareTexture2D::Update` 为参考语义的 packed-atlas 子区域复制（支持 `rect.left/top` 与行跨度） |
| `cpp/plugins/motionplayer/PlayerCore.cpp` | `initialNonChainEvaluationTime_guess` 对 `-0.0`/NaN 返回 `+0.0`，避免宿主编译器将有序比较降为 `fminnm` 后传播 `-0.0` |

## 测试结果

| 项 | 结果 |
|---|---|
| `cmake --build .../S9/macos --target plugin_tests -j 8` | PASS |
| `cmake --build .../S9/macos --target krkrwgpu3_macos -j 8` | PASS（OBJECT 库重构后宿主可执行仍正常链接） |
| `./tests/plugin-tests/run.sh` | **398 cases：359 passed / 0 failed / 39 skipped** |
| `[ttstr_hash]` 过滤运行 | 13 passed |
| `ctest -N` | 发现 `plugin_tests` |
| 移植后新增的产品对齐修复 | 软件纹理子区域更新、非链时钟种子负零两用例已取消 skip 并通过 |

### Skip 清单（39）

- **30 个夹具缺失 skip**：11 个 psbfile fixture 用例、1 个 lzfs LZ4 fixture 用例、18 个 motionplayer fixture 用例；夹具为外部游戏/emote 资产，可用环境变量 `KRKR2_TEST_FILES_DIR` / `KRKR2_LZFS_FIXTURE_DIR` 提供后启用。
- **9 个显式 skip（已记录原因）**：
  1. `tTVPDrawDevice` 旧索引契约：本项目核心无该参考专用测试壳类。
  2. Bezier patch 逐位舍入：核心对象未按测试目标加 `-ffp-contract=off`，宿主 clang 将 FMUL+FADD 收缩为 FMA。
  3. Motion D3D 后端私有 OpenGL manager：无头测试无真实 OpenGL 上下文（其余 D3D 缓存/目标契约已由测试壳覆盖）。
  4. `Plugins.link` 模块键：本项目 `TVPLoadInternalPlugin` 使用 `TVPExtractStorageName` 提取 basename，与参考“精确模块键”不同。
  5. autoload 模块键：同上，`plugin/` 前缀会被解析为 basename。
  6–9. DrawDeviceD3D / D3DLayer 的 4 个参考面测试：本项目 `DrawDeviceD3D` 为独立实现，缺少参考的 `D3DLayerObjectNativeInstance`、`CopyMatrixForListener` 与 `D3DLayerObject::OnUpdate` 监听扇出（脚本 `onUpdate` 由 `D3DLayer::DriveOnUpdate` 驱动）。

## 收尾检查（6.4）

- 旧 `cpp/plugins/emoteplayer/`、旧 `motionPlayer.cpp`、旧 `D3DEmotePlayer.{h,cpp}`、`psbfile/PSBData.*` 均已删除；`grep` 无残留 include/符号。
- `cpp/plugins/CMakeLists.txt` 源列表已切换为 motionplayer/新 psbfile/psdfile/lzfs；`vcpkg.json` 干净（lz4、boost-spirit、boost-phoenix；测试使用内置 Catch shim，未新增 Android 依赖）。
- `git diff --check` 通过。
- 全量构建矩阵：Android arm64-v8a C 组（wgpu，`S12/C-inject`）PASS；D 组（软件，`S12/D-api26`）PASS；macOS Metal 宿主（`S9/macos`）PASS。
- 真机复验：TB375FC 上重新部署修复后的 C 组构建并加载《猫娘乐园1》存档，背景、立绘（Chocola/Vanilla）、表情、对话框均正常，无 `Script exception`；D 组软件构建此前同一场景已验证通过。

## 遗留事项

- fixture 驱动的 psbfile/lzfs/motionplayer 用例需提供外部夹具目录后再跑（当前 30 skip 有记录）。
- 真机会话 wgpu 仍回退软件（`surface open failed`），Emote 软件合成约 920ms，wgpu 硬件路径帧率与呈现需在 wgpu 可用宿主上复核。
- D3DEmote / D3DLayer 参考面（尤其监听矩阵与 `hitTest` 完整仿射逆变换）与 NEKOPARA 类 stencil 场景待专项游戏样本验证。
- `Plugins.link` 模块键语义若需与参考完全一致，需单独评估对现有插件加载路径的兼容影响。
