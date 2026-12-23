# 阶段记录：Kirikiroid2Web 补齐 Phase 0（准备与基线）

- 日期：2026-12-19
- 基线 HEAD：`c297e76babf4103e8999c6d0b24c2d7cbab830b3`
- 参照仓库：`/Volumes/HUAWEI-M2LITE/app/kirikiroid2-web` HEAD `443ccb37b181cebe2cdc4472f0aa8c58b88ed51e`（工作树干净）
- 计划文档：`docs/Kirikiroid2Web插件与Emote补齐计划.md`
- 素材清单：`docs/Kirikiroid2Web移植素材清单.md`（121 个文件 + 2 个单文件哈希）

## 环境核对

| 项 | 值 |
|---|---|
| macOS 宿主构建目录 | `/Volumes/HUAWEI-M2LITE/app/krsdl3-build/S9/macos`（CMake source=`/Volumes/HUAWEI-M2LITE/app/krsdl3-android`，Ninja，Release） |
| Android C 组构建目录 | `/Volumes/HUAWEI-M2LITE/app/krsdl3-build/S12/C-inject`（arm64-v8a，`KR_NATIVE_HOST=ON`，`KR_ENABLE_WGPU=ON`，vcpkg manifest 模式） |
| NDK | `~/Library/Android/sdk/ndk/28.0.13004108` |
| vcpkg | `/Users/weiss/opencode/vcpkg/vcpkg`（VCPKG_ROOT 需显式导出）；二进制缓存已有 `lz4_arm64-android`、`boost-{config,core,system,iostreams,phoenix,spirit}_arm64-android` |
| Rust | `rustc/cargo 1.96.x`，已安装 `aarch64-linux-android` 目标 |
| Homebrew | ffmpeg/freetype/libpng/jpeg-turbo/libvorbis/opusfile/webp/oniguruma/plutovg/glm 已装；`lz4 1.11.1` 已装；boost/catch2 未装 |
| 真机 | adb 设备 `HA2DY81R`（联想 TB375FC，Android 16 arm64）在线 |

## 基线构建

| 命令 | 结果 |
|---|---|
| `cmake --build /Volumes/HUAWEI-M2LITE/app/krsdl3-build/S9/macos --target krkrwgpu3_macos -j 8` | PASS（重新编译 309 目标后链接成功） |
| `cmake --build /Volumes/HUAWEI-M2LITE/app/krsdl3-build/S12/C-inject --target krkrwgpu3 -j 6` | PASS（`ninja: no work to do`，基线已同步） |

## 计划校正（相对计划初稿的环境变化）

1. 仓库自计划撰写后已提交 `bccf65b`（单库清理并移除 GL/EGL 依赖）与 `485c965`（冻结旧 A/B 路线）。本计划执行门禁改为：Android arm64 C 组（wgpu）+ D 组（软件）+ macOS Metal 宿主；不再设 GL / A/B 回归门禁。
2. macOS 宿主仅支持 wgpu Metal（`macos/README.md`），无 `-render=software`；多后端验证改为 macOS Metal + Android C 组 wgpu + Android D 组软件。
3. lzfs 版本：vcpkg 基线 lz4 与 Homebrew lz4 1.11.1 均非参考的 1.7.4，移除 web 的精确版本 `static_assert`，以 LZ4F API 兼容为准并在测试中覆盖两路径。
4. macOS 宿主无法直接使用 vcpkg 的 boost；psdfile 在 macOS 宿主编译时可先按目录过滤（Android 构建为实际验收门禁），或待引入 boost 头文件后恢复编译（Phase 1.3 执行时确定并记录）。

## 素材与样本

- 参照源码清单与 SHA-256 见 `docs/Kirikiroid2Web移植素材清单.md`。
- 真机游戏样本目录 `/sdcard/galgame`（含猫娘乐园1 等）；后续 Phase 3/4 真机验收使用。
