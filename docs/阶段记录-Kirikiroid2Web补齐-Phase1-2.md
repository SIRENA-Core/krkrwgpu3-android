# 阶段记录：Kirikiroid2Web 补齐 Phase 1 / Phase 2

- 日期：2026-12-19
- 基线 HEAD：`e8bb0dc`（Phase 0）
- 计划：`docs/Kirikiroid2Web插件与Emote补齐计划.md`

## Phase 1.1 核心 KAGParser emb escape

| 项 | 结果 |
|---|---|
| 改动文件 | `cpp/core/script/tjsNativeKAGParser.cpp`、`cpp/plugins/ExtKAGParser/ExtKAGParser.cpp` |
| 语义 | `tag_emb` 读取 `escape` 参数（缺省/void 视为 true，否则 `operator bool()`）；仅 escape 为真时统计与转义 `[`；ExtKAGParser 仅在 `tagkind == tag_emb` 读取（`[&exp]` 保持原语义） |
| 验证 | macOS 宿主合成 TJS 冒烟：`[emb exp="'[myprobe]'" escape=false]` 解析出 `tagname=myprobe`；默认（无 escape）分支产生字面文本 `[myprobe2]` 的字符标签序列；Android C/D 编译通过 |

## Phase 1.2 lzfs.dll（LZ4F）

| 项 | 结果 |
|---|---|
| 改动文件 | `cpp/plugins/lzfs.cpp`（空桩替换为 148 行 LZ4F 媒介实现）、`vcpkg.json`（加 `lz4`）、`macos/CMakeLists.txt`（链接 Homebrew `lz4`）、`cpp/cmake_main.txt`（Android `find_package(lz4)` + `lz4::lz4`） |
| 适配 | `TJS_W→TJS_N`；include 映射 `TVPDebug.h`/`TVPMsg.h`/`TVPStorage.h`/`UtilStreams.h`；`static_assert(LZ4_VERSION_NUMBER == 10704)` 移除（vcpkg 基线 1.x / Homebrew 1.11.x，记录于文件头注释）；保留 `lzfs_done` 对称反注册（与 psbfile/memfile/varfile 惯例一致） |
| 验证 | macOS 宿主 TJS 冒烟：`Storages.isExistentStorage("lzfs://./lzfsscript.lz4")=1`，`Scripts.execStorage("lzfs://./lzfsscript.lz4")` 解压执行得到 `lzfs_magic=12345`（contentSize 帧）；无 contentSize 帧按参照保留 `GetSize() != contentSize` 判断并抛解压失败（与参照实现一致）；Android C 组链接通过 |

## Phase 1.3 psdfile（psd.dll）

| 项 | 结果 |
|---|---|
| 新增目录 | `cpp/plugins/psdfile/`：`main.cpp`、`psdclass.{h,cpp}`、`psdclass_loadstream.cpp`、`psdclass_loadstreambase.cpp`、`psdclass_loadmem.cpp`（Windows LOAD_MEMORY 分支裁剪为空占位）、`psdparse/*`（14 个源/头）、`manual.tjs`、`readme.txt` |
| 适配 | include 映射到 `TVPMsg.h`/`TVPEvent.h`/`TVPScript.h`/`TVPStorage.h`/`TVPGraphicsLoader.h`/`drawable.h`/`UtilStreams.h`；去掉 PluginStub/tp_stub/typedefine/combase；`TJS_W→TJS_N`；模块 `NCB_MODULE_NAME=TJS_N("psd.dll")`；`psdparse/psdfile.cpp` 遗留 `psbfile.dll` 宏删除；`boost::iostreams::mapped_file_source` 替换为 `std::ifstream+std::vector` FileBuffer，仅依赖 `boost-spirit`/`boost-phoenix`（`vcpkg.json` 新增两项）；`IStream` 路径改 `tTJSBinaryStream`/`tTVPMemoryStream` |
| 构建接线 | `cpp/plugins/CMakeLists.txt` 加入 12 个源；`macos/CMakeLists.txt` 过滤 `psdfile/.*.cpp`（macOS 宿主只用 Homebrew 依赖，无 Boost） |
| 验证 | Android C 组 arm64 编译链接通过（vcpkg boost 1.91 头文件；psdfile 全部目标编译、仅历史 warning）；macOS 宿主不编译该插件；**运行时冒烟待 Phase 4/6 设备测试**（无 PSD 样本，暂只验证类/媒介注册） |

## Phase 2 psbfile 替换

| 项 | 结果 |
|---|---|
| 改动目录 | `cpp/plugins/psbfile/`：删除 `PSB.cpp`、`PSBFile.h`、旧 `PSBFile.cpp`/`PSBMedia.*`；新增参照版 `PSBFile.cpp`（744 行，编译后 ~1274 行含注释）、`PSBRawFile.{h,cpp}`、`PSBMedia.{h,cpp}`、`PSBMediaRegistry.{h,cpp}`、`PSBDispatch.h`、`PSBPackedInternal.h`；过渡保留 `PSBData.{h,cpp}`（旧 emoteplayer 仍引用，Phase 3 移除） |
| 适配 | `TJS_W→TJS_N`；模块 `PSBFile.dll`（LoadModule 小写归一与旧 `psbfile.dll` 等价）；include 映射 `TVPMsg.h`/`TVPStorage.h`/`UtilStreams.h`/`ncbind/ncbind.hpp`；窄字符 tjs2 无 `tTJSNarrowStringHolder` 改为直接 `const char*`；`PSBFile.cpp` 顶部补 `<vector>`（先于 `TVPMsg.h` 满足 `tjsConfig.h` 的 vector 声明） |
| 构建接线 | `cpp/plugins/CMakeLists.txt` 更新 psbfile 源列表 |
| 验证 | macOS 宿主与 Android C 组编译链接通过；macOS 宿主 TJS 冒烟：`Plugins.link("PSBFile.dll")` 后 `typeof PSBFile=Object`、`new PSBFile()` 成功；PSB 实际解析在 Phase 3 Emote 联调 |

## 静态与构建

| 检查 | 结果 |
|---|---|
| `git diff --check` | 通过 |
| macOS 宿主 | `cmake --build /Volumes/HUAWEI-M2LITE/app/krsdl3-build/S9/macos --target krkrwgpu3_macos -j 8` → PASS |
| Android C 组（arm64-v8a，wgpu） | `VCPKG_ROOT=/Users/weiss/opencode/vcpkg ANDROID_NDK_HOME=~/Library/Android/sdk/ndk/28.0.13004108 cmake --build /Volumes/HUAWEI-M2LITE/app/krsdl3-build/S12/C-inject --target krkrwgpu3 -j 6` → PASS（vcpkg 安装 lz4/boost-spirit/boost-phoenix） |
| Android D 组（arm64-v8a，软件） | `VCPKG_ROOT=... ANDROID_NDK_HOME=... cmake --build /Volumes/HUAWEI-M2LITE/app/krsdl3-build/S12/D-api26 --target krkrwgpu3 -j 6` → PASS |
| 任务包产物 | macOS 宿主合成夹具 `/tmp/krkrwgpu3-p1-smoke`：lzfs/PSBFile/KAGParser emb 冒烟输出见上 |
