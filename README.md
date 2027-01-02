# krkrwgpu3-android

面向 [Tyranor Next（TYN）](https://github.com/SIRENA-Core/Tyranor-Next) 的 Android 版 **krkrwgpu3** 内核仓库：维护吉里吉里/TJS2 引擎、原生插件、Android 原生单库宿主与独立 macOS Metal 宿主。当前交付以 arm64-v8a 原生单库为中心，唯一运行库为 `libkrkrwgpu3.so`。

## 字体缩放

原生宿主可选传 `-font-scale=0.95` 缩小动态文字。有效倍率为 0.5 至 2.0，缺省为 1.0，非法值告警后恢复原始大小。启动时确定倍率，字体来源和界面语言不影响倍率。FreeType 主字体和补字字体使用相同的像素高度，测量与绘制均按四舍五入后的高度执行。脚本读取的字体大小仍为逻辑值，避免重复缩放。TextRender 保留显式行距、最小行高和行内图片尺寸。映射的预渲染字体按相同倍率缩放字形、步进和基线度量，保留原字体外观；脚本自行计算的固定布局可能无法随文字调整。

## 备用字体

原生宿主可在启动时传入单个参数 `-default-font=<绝对路径>`。宿主应先将用户选择的单字体 TTF 或 OTF 导入应用私有目录，大小上限为 64 MiB。内核优先尝试游戏目录中的 `default.ttf`、`default.ttc`、`default.otf`、`default.otc`，再尝试导入字体，最后使用内置字体。导入字体缺字时由内置字体补充。游戏指定的可用字体与预渲染字形仍优先，切换需重新启动游戏。

`-font-scale` 与 `-default-font` 作用于 FreeType 动态文字、TJS 原生文字和 TextRender；LayerExDraw 自带的 GDI+ 矢量文字（plutovg）不读取这两个参数。

## 交付路线

| 路线 | 状态 | 说明 |
| --- | --- | --- |
| C 组原生单库 | Android 主交付，可 CI 发布 | `KR_NATIVE_HOST=ON`、`USE_SDL3=OFF`；Rust 会话/调度 + wgpu 默认 + 原生软件回退；API 29+；JNI 为 `org.tvp.nativehost.NativeEngineActivity` 与 `org.tvp.wgpu.*` |
| D 组原生单库 | 仅验证，不发布 | `KR_ENABLE_WGPU=OFF` 的纯软件构建；API 26+ 测试宿主 |
| 旧 A/B 双库 | 已冻结 | 仅供本地兼容回归与历史 `tyn-arm64-*` Release；不扩展、不接入 CI |
| macOS Metal 宿主 | 第二平台 | Cocoa/AppKit、CoreAudio、`CAMetalLayer` + wgpu Metal；不依赖 SDL/OpenGL，不含 Live2D/Cubism 与 `krkrgles` |

原生 C/D 不安装或链接 SDL3、glad、EGL、GLESv2/v3，`-render` 仅开放 `wgpu`（C 组）与 `software`；[script/check-native.py](script/check-native.py) 与 [script/test-native-guards.sh](script/test-native-guards.sh) 会拒绝 SDL/GL 依赖和动态符号。wgpu 2D 图层 GPU 合成默认不激活，需显式传入 `-wgpulayer=yes`（或 `on`/`1`）开启；未传入时保持软件图层合成，wgpu 呈现后端不受影响。`KR_WGPU_GPU_MESH=OFF` 关闭旧合成器的 GPU 网格/遮罩/目标转发路径用于对照验证（启用 `-wgpulayer=yes` 时新图层管理器仍使用 Rust GPU 网格）。legacy A/B 的冻结目录与休眠开关（`KR_RUST_LOOP`、`KR_ENABLE_VULKAN`、`USE_FFMPEG=OFF`、`android_video.cpp`）见[旧目录架构与弃用清理方案](docs/旧目录架构与弃用清理方案.md)。

## CI 发布与 TYN 版本锁定

- 工作流 [native-runtime.yml](.github/workflows/native-runtime.yml) 仅在 `main` 分支由 `workflow_dispatch` 手动触发。`publish=false` 只构建并校验 C/D；`publish=true` 需全部验证通过并经 `release` environment 门禁，发布标签 `native-arm64-<sha7>-<run>`，资产仅限 `libkrkrwgpu3.so`、`SHA256SUMS`、`runtime.md`。
- TYN 的 `gradle/krkrwgpu3.properties` 锁定发布标签与 `libkrkrwgpu3.so` SHA-256；Gradle 通过 `fetchKrkrWgpu3Runtime` 下载并校验，升级时同步更新标签和哈希。
- 本地等价验证：`script/package-native.sh`、`script/check-native.py`、`script/test-native-guards.sh`。

## 构建与验证

工具链：JDK 17、Android SDK `compileSdk 35`、NDK `28.0.13004108`、CMake `3.31.1`（最低 3.28）与 Ninja、vcpkg（基线见 [vcpkg.json](vcpkg.json)）、Rust `1.96.0`（`aarch64-linux-android`，见 [rust/rust-toolchain.toml](rust/rust-toolchain.toml)）。设置 `ANDROID_NDK_HOME`、`JAVA_HOME`、`VCPKG_ROOT`；`arm64-v8a` 需要按[私有依赖说明](third_party/CubismCore/README.md)准备 `third_party/CubismCore/`，CI 从私有仓库固定提交检出。

### C 组原生单库

```sh
BUILD=build-c
cmake -S . -B "$BUILD" -G Ninja \
  -DANDROID=ON -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28 \
  -DKR_NATIVE_HOST=ON -DKR_ENABLE_RUST=ON -DKR_ENABLE_WGPU=ON \
  -DKR_ENABLE_VULKAN=OFF -DKR_RUST_SCHEDULER=ON -DKR_RUST_LOOP=OFF \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
  -DCMAKE_SHARED_LINKER_FLAGS="-Wl,-Map=$PWD/$BUILD/libkrkrwgpu3.map" \
  -DCMAKE_PROJECT_krkrwgpu3_INCLUDE="$PWD/tests/render/contracts.cmake"

cmake --build "$BUILD" --target krkrwgpu3 layer_contract debug_contract \
  archive_contract startup_contract file_contract audio_contract \
  rust_contract pump_contract --parallel 4
bash script/package-native.sh "$BUILD" dist-c
python3 script/check-native.py --build "$BUILD" --dist dist-c \
  --map "$BUILD/libkrkrwgpu3.map" --expect-wgpu on
bash script/test-native-guards.sh "$BUILD" dist-c \
  --map "$BUILD/libkrkrwgpu3.map" --expect-wgpu on
```

[CMakePresets.json](CMakePresets.json) 提供 `C group native arm64-v8a` / `D group native arm64-v8a` 快速配置预设；旧三 ABI 预设已标记为 `Legacy A/B`。D 组将 `KR_ENABLE_WGPU=ON` 改为 `OFF`，使用 `dist-d` 与 `--expect-wgpu off`，只作软件路径验证。产物与门禁细节见 [tests/nativehost/README.md](tests/nativehost/README.md) 与 [tests/core/README.md](tests/core/README.md)。

### 测试宿主

```sh
NATIVE_HOST_LIBS="$PWD/ci/nativehost-libs"
mkdir -p "$NATIVE_HOST_LIBS/arm64-v8a"
cp "$BUILD/libkrkrwgpu3.so" "$NATIVE_HOST_LIBS/arm64-v8a/"
./android/gradlew -p tests/nativehost/host assembleDebug --no-daemon

ANDROID_SERIAL=<serial> NATIVE_HOST_LIBS="$NATIVE_HOST_LIBS" \
  python3 -B tests/nativehost/check.py --isolated
```

测试宿主只使用自建 fixture，不读取游戏资产；D 组可加 `NATIVE_HOST_MIN_SDK=26` 构建软件宿主并用 `tests/nativehost/software.py --isolated --explicit-software` 验证。更多脚本（UI/IME/恢复/软件输出/长稳/音频）见 [tests/nativehost/README.md](tests/nativehost/README.md)。

### macOS Metal 宿主

```sh
cmake -S . -B ../../krsdl3-build/S9/macos -DCMAKE_BUILD_TYPE=Release
cmake --build ../../krsdl3-build/S9/macos --target krkrwgpu3_macos -j 8
./krkrwgpu3_macos <game-dir-or-xp3> [-render=wgpu] -savedir=/path/to/savedata/
```

仅支持 wgpu Metal；依赖、输入/音频/自动化与限制见 [macos/README.md](macos/README.md)。

## 契约与测试入口

- [tests/core/README.md](tests/core/README.md)：`layer_contract`、`debug_contract`、`archive_contract`、`startup_contract`、`file_contract` 等表层行为契约，以及 TJS 行钩子/Layer accessibility 诊断接口。
- [tests/nativehost/README.md](tests/nativehost/README.md)：C/D 原生宿主、`pump_contract`、`audio_contract`、`check.py`、`software.py`、`soak.py` 与音频脚本的 `--native-host` 用法。
- 旧 A/B 渲染/会话回归见 [tests/render/README.md](tests/render/README.md) 与 [tests/session/README.md](tests/session/README.md)；这些目录中的旧宿主属于冻结 legacy 路线。
- Rust 主机测试：`cd rust && cargo test --features scheduler --locked`；presenter 测试见 [rust/presenter/README.md](rust/presenter/README.md)。

## 目录结构

```text
android/native/java/    原生单库共享 Java（org.tvp.wgpu.EngineOutput/OutputLayer/SoftwareOutput、RendererArgs）
android/sdk/            legacy A/B SDK（冻结，仅本地回归）
cpp/core/               TVP 核心：archive、main、media、render、script、utils
cpp/environ/            平台服务：android/native 原生宿主、common、AAudio、软件输出；sdl3 为 legacy 冻结路径
cpp/plugins/            内置原生插件（TJS2/Emote/Live2D/KAG/压缩/数据库等）
cpp/tjs2/               TJS2 语言内核
macos/                  macOS AppKit + Metal 第二平台宿主
rust/                   Rust 会话/调度与 wgpu presenter（rust/presenter）
tests/                  原生宿主、核心契约、音频/会话/渲染回归与隔离宿主
script/                 原生单库打包/门禁、legacy 双库打包
docs/                   方案、实施记录、交接清单与清理计划
Res/                    程序资源（D3DEmote.tjs、回退字体）
vcpkg/                  vcpkg 覆盖端口与 triplet
```

## 依赖与文档

- 运行依赖：FFmpeg、FreeType、libpng/webp/jpeg-turbo、libvorbis/opusfile、oniguruma、plutovg、glm、Rust wgpu；AAudio 运行期 `dlopen`；Cubism Core 仅 `arm64-v8a` 私有依赖。legacy A/B 额外使用 glad、SDL3/SDL3_ttf 与 EGL/GLESv3，原生 C/D 不安装也不链接。
- 发布与交接：[原生宿主交接清单](docs/原生宿主交接清单.md)、[原生单库发布与运行时收尾清单](docs/原生单库发布与运行时收尾清单.md)、[清理方案](docs/旧目录架构与弃用清理方案.md)、[Rust 调度与 wgpu 实施记录](docs/Rust调度与wgpu实施记录.md)。
- 许可证：本仓库采用 [GNU Affero General Public License v3.0](LICENSE)（AGPL-3.0）。Kirikiri Z/TJS2 上游版权与许可声明见 [LICENSE-KIRIKIRI-Z](LICENSE-KIRIKIRI-Z)，Cubism Core 见 [third_party/CubismCore/LICENSE.md](third_party/CubismCore/LICENSE.md)，mdkparser 见 [cpp/plugins/mdkparser/LICENSE.md](cpp/plugins/mdkparser/LICENSE.md)，其余依赖按其锁定版本元数据中的许可分发。

## 致谢
- [krkrsdl3](https://github.com/krkrsdl3/krkrsdl3)：项目基础
- [kirikiroid2-web](https://github.com/fenghengzhi/kirikiroid2-web)：参考部分缺失的插件重新实现，移植其Emote插件
- [AetherKrkr](https://github.com/AetherKiri/AetherKrkr): 参考部分缺失的插件重新实现
