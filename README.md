# krsdl3-android

本仓库专为 [Tyranor Next（TYN）](https://github.com/SIRENA-Core/Tyranor-Next) 提供 Android 版 **krkrsdl3** 内核支持。这里维护吉里吉里（krkr）引擎内核、TJS2、原生插件，以及 Android 原生宿主/旧 SDK 与独立隔离的 macOS Metal 第二平台宿主。兼容性修复与性能优化围绕 TYN 的游戏运行需求展开。当前分支不提供独立播放器 APK。

**当前交付路线**

- **Android 首选目标：C 组原生单库**（`KR_NATIVE_HOST=ON`、`USE_SDL3=OFF`），唯一运行库 `libkrkrsdl3.so`（arm64-v8a），Rust 会话/调度 + wgpu 默认渲染（启动失败回退内置原生软件输出），宿主 API 29+。当前 JNI 仍绑定测试宿主，尚未由 TYN 接入，也尚未通过 CI 发布。
- **旧 A/B 双库（legacy，已冻结）**（`libkrkrsdl3.so` + `libSDL3.so`，含 SDL3 窗口/输入/旧渲染与兼容 SDK）仅供本地回归与历史 Release；CI/CD 已停止分发双库，旧 `tyn-arm64-*` Release 资产保留不改。旧路线不再扩展功能、不接入 CI，新增工作只进入原生 C/D 与 macOS。
- **D 组原生单库**（`KR_ENABLE_WGPU=OFF`，纯软件）仅独立验证（API 26+ 测试宿主），不与 C 组同名混发，不进入发布目录。
- **macOS Metal 宿主**（`macos/`）为第二平台开发/测试宿主，独立于 Android，可按提交撤回。

**想在 Android 上运行游戏？** 请前往 [TYN 下载应用](https://github.com/SIRENA-Core/Tyranor-Next/releases)。本仓库的 [Releases](https://github.com/SIRENA-Core/krsdl3-android/releases) 历史上提供 TYN 构建所需的双库运行库，不提供独立播放器 APK；新的单库发布只在显式授权后通过下方工作流创建新标签。

## 交付组合与现状

| 组合 | 构建内容与默认输出 | 运行库与宿主 | 状态与适用 |
| --- | --- | --- | --- |
| C 组原生单库 | `KR_NATIVE_HOST=ON`、`USE_SDL3=OFF`、`KR_ENABLE_RUST=ON`、`KR_RUST_SCHEDULER=ON`、`KR_ENABLE_WGPU=ON`、`KR_ENABLE_VULKAN=OFF`、`KR_RUST_LOOP=OFF`；Rust 会话/调度 + wgpu 默认 + 原生软件回退 | 仅 `libkrkrsdl3.so`；当前 JNI 绑定测试宿主 `org.tvp.nativehost.NativeEngineActivity` 与 `org.tvp.wgpu.EngineOutput`/`OutputLayer`/`SoftwareOutput` | Android 首选目标；API 29+；TYN 接入待单独授权；未发布 |
| D 组原生单库 | 同上但 `KR_ENABLE_WGPU=OFF`；仅原生软件输出，不编入 wgpu presenter | 仅 `libkrkrsdl3.so`；同一套测试宿主 JNI | 仅独立验证；API 26+ 测试宿主（`NATIVE_HOST_MIN_SDK=26`）；不上传、不发布 |
| 旧 A/B 双库 | `KR_NATIVE_HOST=OFF`、`USE_SDL3=ON`；旧 SDK/AAR 与兼容构建，默认 OpenGL ES/软件，`KR_ENABLE_RUST=ON` 可选 | `libSDL3.so` + `libkrkrsdl3.so`；旧 `KRKRActivity`/SDLActivity 宿主 | 仅本地回归与历史 `tyn-arm64-*` 资产；CI/CD 停发；不得与原生单库混装 |
| macOS Metal 宿主 | 根 CMake Apple 分支与 `macos/`；AppKit/Cocoa 提供窗口、输入与系统 UI，CoreAudio 输出音频，共享 Rust 会话/调度 + wgpu Metal presenter 输出到 `CAMetalLayer` | 单一可执行文件 `krkrsdl3_macos` | 第二平台开发/测试；不编入 Live2D/Cubism 与 krkrgles；无签名/公证/打包 |

## TYN 如何使用本仓库（当前待接入）

TYN 既有流程按 `gradle/krkrsdl3.properties` 锁定的历史 Release 版本下载两份 `arm64-v8a` 运行库，分别校验 SHA-256 后打入 APK。该约定对应旧 A/B 双库，**本轮决策为 CI/CD 停止分发双库**，只保留历史标签、旧资产和校验信息，不修改已发布 Release。旧双库仅作为历史资产格式与本地回归参考：

| 历史双库文件 | 旧 A/B 中的用途 | 旧 TYN 分发方式 |
| --- | --- | --- |
| `libkrkrsdl3.so` | 吉里吉里引擎内核 | 打包为 `assets/engine-runtime/krkrsdl3.zip.xz`，首次启动该内核时解压 |
| `libSDL3.so` | 旧窗口、输入和音频等平台支持 | 随 APK 的 `lib/arm64-v8a/` 分发 |

新的 Android 首选目标是由 C 组提供的原生单库：唯一运行库 `libkrkrsdl3.so`，不依赖 `libSDL3.so`，使用独立原生宿主循环与测试宿主 JNI。**当前单库的 JNI 导出名仍绑定测试宿主 `org.tvp.nativehost.NativeEngineActivity` 以及 `org.tvp.wgpu.*`，不包含生产 TYN JNI 桥，不能直接替换 TYN 旧宿主双库。** TYN 新宿主、版本锁、打包、图形桥校验、混淆规则与 APK 检查由用户后续单独授权接入；交接约束、JNI 清单、资源/资产要求与待办验收见[原生宿主交接清单](docs/原生宿主交接清单.md)及[原生单库发布与运行时收尾清单](docs/原生单库发布与运行时收尾清单.md)。

下文的 AAR、`KRKRActivity`/`HostUiBridge` 与宿主示例均为 legacy A/B SDK 用法，仅用于旧双库兼容和本地回归，不适用于原生单库 C/D。

## 通过 GitHub Actions 验证与发布内核

新工作流 [Native single-library runtime](.github/workflows/native-runtime.yml) 仅在 `main` 分支通过 `workflow_dispatch` 手动触发，输入 `publish` 默认为 `false`。默认运行只做构建和校验，不会上传或创建 Release；旧双库工作流已删除并在远端停用，当前 CI 没有双库上传或发布出口。

- **`verify-c`**：在干净 `build-c` 目录构建 C 组（`-DANDROID=ON -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28 -DKR_NATIVE_HOST=ON -DKR_ENABLE_RUST=ON -DKR_ENABLE_WGPU=ON -DKR_ENABLE_VULKAN=OFF -DKR_RUST_SCHEDULER=ON -DKR_RUST_LOOP=OFF -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON`，并启用链接 map 与 `tests/render/contracts.cmake`），核对 CMakeCache 中 `USE_SDL3=OFF` 等实际值；构建 `krkrsdl3 rust_contract pump_contract audio_contract`，用 [script/package-native.sh](script/package-native.sh) 打出 `dist-c`，用同一 `libkrkrsdl3.so` 构建隔离测试宿主 `NativeHost-debug.apk`，运行 `script/check-native.py --build build-c --dist dist-c --apk ... --map build-c/libkrkrsdl3.map --expect-wgpu on` 与负向拒绝自测 `script/test-native-guards.sh`，再核对 dist 白名单后上传 artifact `native-arm64-single`，其中仅包含 `libkrkrsdl3.so`、`SHA256SUMS`、`runtime.md` 三个普通文件。
- **`redownload-verify`**：在新 job 下载该 artifact，核对三项白名单、单行 `SHA256SUMS` 与 SHA-256，并在没有构建目录的情况下执行 `python3 script/check-native.py --dist-only --dist downloaded --expect-wgpu on` 复核。
- **`verify-d`**：在干净 `build-d` 目录用 `KR_ENABLE_WGPU=OFF` 配置并构建 D 组（`KR_NATIVE_HOST=ON`、`USE_SDL3=OFF`、`KR_ENABLE_VULKAN=OFF`），只构建 `krkrsdl3 rust_contract pump_contract audio_contract`、打包并执行 `check-native.py --expect-wgpu off`；不上传 artifact，也不进入发布目录。
- **`publish`**：只有在 `inputs.publish == true`、`github.ref == 'refs/heads/main'` 且 `verify-c`、`redownload-verify`、`verify-d` 全部成功后才执行；使用 `environment: release` 和 `contents: write`，再次按白名单与 `--dist-only` 复核下载的 `native-arm64-single`，拒绝覆盖已存在的标签或 Release，以新标签 `native-arm64-<sha7>-<run>` 创建 Release，资产仅限 `libkrkrsdl3.so`、`SHA256SUMS`、`runtime.md`（`runtime.md` 同时作为发布说明）。任一验证失败都会阻断发布任务。

工作流从私有库按固定提交检出[构建依赖 Cubism Core](third_party/CubismCore/README.md)并用 `SHA256SUMS` 校验（`cubism-build` 环境与 `CUBISM_DEPLOY_KEY`，不缓存、不上传私库），锁定 NDK 28.0.13004108、CMake 3.31.1、JDK 17、固定 vcpkg 提交与 Rust 1.96.0。正式发布必须在获得任务授权后再手动勾选 `publish`；旧 `tyn-arm64-*` 标签与资产保持不变，不补发、不改发双库。

## 构建与工具链

### 工具链与依赖

- **JDK 17**；Android SDK（`compileSdk 35`、Build Tools 34.0.0，CI 同时安装 35.0.0）；**Android NDK 28.0.13004108**；**CMake 3.31.1**（最低 3.28）与 Ninja。
- **vcpkg**：CI 将 `VCPKG_REV` 固定到确定提交；依赖基线锁定于 [vcpkg.json](vcpkg.json) 与 [vcpkg-configuration.json](vcpkg-configuration.json)。原生 C/D 构建的 `VCPKG_MANIFEST_FEATURES` 为空，不安装 SDL；旧 A/B 兼容构建才启用 `sdl` 特性（`sdl3`/`sdl3-ttf`），仅旧 `KR_ENABLE_VULKAN=ON` SDL_GPU 对照构建再启用 `vulkan` 特性。设置 `VCPKG_ROOT` 或将 vcpkg 放到仓库同级 `../vcpkg`。
- **Rust 1.96.0**：版本与目标由 [rust/rust-toolchain.toml](rust/rust-toolchain.toml) 和 [rust/presenter/rust-toolchain.toml](rust/presenter/rust-toolchain.toml) 锁定，目标为 `aarch64-linux-android`；Cargo 使用 `--locked` 构建静态库并链接进内核。
- **Cubism Core**：仅 `arm64-v8a` 构建需要已授权的私有库。按[私有依赖说明](third_party/CubismCore/README.md)与[许可说明](third_party/CubismCore/LICENSE.md)获取并放置 `third_party/CubismCore/`，或通过 `-DCUBISM_CORE_ROOT=<Core 目录>` 指定；未授权不得提交到公开仓库。CI 从私有库固定提交检出并用 `SHA256SUMS` 校验，不放入缓存、artifact 或 Release。其他 ABI 不需要该库。
- 宿主验证还需要 `adb` 与 Python 3；macOS 宿主另需 Xcode Command Line Tools 与 Homebrew 依赖，见 [macos/README.md](macos/README.md)。

### 原生单库 C 组（首选 Android 目标）

先准备已授权 Cubism Core，并设置 `ANDROID_NDK_HOME`、`JAVA_HOME`、`VCPKG_ROOT`。以下命令与 `.github/workflows/native-runtime.yml` 的 `verify-c` 一致，链接 map、契约目标和 `tests/render/contracts.cmake` 均按工作流启用：

```sh
export ANDROID_NDK_HOME=/path/to/android-ndk-r28
export JAVA_HOME=/path/to/jdk-17
export VCPKG_ROOT=/path/to/vcpkg
CUBISM_CORE_ROOT=/path/to/Core   # 本地授权副本，或使用仓库默认 third_party/CubismCore；CI 用 .cubism-sdk/CubismCore
BUILD=build-c

cmake -S . -B "$BUILD" -G Ninja \
  -DANDROID=ON -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28 \
  -DCUBISM_CORE_ROOT="$CUBISM_CORE_ROOT" \
  -DKR_NATIVE_HOST=ON -DKR_ENABLE_RUST=ON -DKR_ENABLE_WGPU=ON \
  -DKR_ENABLE_VULKAN=OFF -DKR_RUST_SCHEDULER=ON -DKR_RUST_LOOP=OFF \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
  -DCMAKE_SHARED_LINKER_FLAGS="-Wl,-Map=$PWD/$BUILD/libkrkrsdl3.map" \
  -DCMAKE_PROJECT_krkrsdl3_INCLUDE="$PWD/tests/render/contracts.cmake"

cmake --build "$BUILD" --target krkrsdl3 rust_contract pump_contract audio_contract --parallel 4
bash script/package-native.sh "$BUILD" dist-c

mkdir -p ci/nativehost-libs/arm64-v8a
cp "$BUILD/libkrkrsdl3.so" ci/nativehost-libs/arm64-v8a/
NATIVE_HOST_LIBS="$PWD/ci/nativehost-libs" \
  ./android/gradlew -p tests/nativehost/host assembleDebug --no-daemon

python3 script/check-native.py \
  --build "$BUILD" --dist dist-c \
  --apk tests/nativehost/host/build/outputs/apk/debug/NativeHost-debug.apk \
  --map "$BUILD/libkrkrsdl3.map" \
  --expect-wgpu on

bash script/test-native-guards.sh "$BUILD" dist-c \
  --apk tests/nativehost/host/build/outputs/apk/debug/NativeHost-debug.apk \
  --map "$BUILD/libkrkrsdl3.map" \
  --expect-wgpu on
```

产物与检查：

- `dist-c/` 只允许 `libkrkrsdl3.so`、`SHA256SUMS`、`runtime.md` 三个普通文件；`package-native.sh` 会拒绝额外文件、符号链接、残留 `libSDL*`、缺少 AArch64/Build ID/16 KB 对齐、`DT_NEEDED libSDL*`/`libaaudio`、泄漏的 `SDL_*`/`krwg_`/`kr_rust_` 动态符号以及缺失 JNI 契约符号的包。
- `check-native.py` 检查 CMakeCache（`KR_NATIVE_HOST=ON`、`USE_SDL3=OFF`、`KR_ENABLE_RUST=ON`、`KR_RUST_SCHEDULER=ON`、`KR_ENABLE_VULKAN=OFF`、`KR_ENABLE_WGPU=ON`、Release）、`vcpkg_installed` 无任何 SDL/glad 包/路径、`compile_commands.json` 仅原生源、链接输入与 map 无 SDL、dist 白名单与 `SHA256SUMS`/`runtime.md` 标记、隔离 APK（仅 `lib/arm64-v8a/libkrkrsdl3.so`、DEX/资产无 SDL）以及 ELF/JNI 符号（额外拒绝 `libEGL`/`libGLES*` 依赖和 `gl*`/`egl*` 动态符号）。`--dist-only` 可在没有构建目录时复核下载产物。
- `test-native-guards.sh` 对 dist 副本注入额外文件、旧 `libSDL3.so`、伪造的 `libEGL`/`libGLESv3` 依赖、错误哈希、额外校验行、错误 ABI、缺失 `runtime.md` 标记和符号链接，要求 `check-native.py` 全部拒绝。

### 原生单库 D 组（仅验证）

D 组用于纯软件原生路径的独立验证，使用与 C 组相同的工具链和 `package-native.sh`/`check-native.py`，但不参与上传或发布。将上面的配置改为 `KR_ENABLE_WGPU=OFF`、`BUILD=build-d`、`dist-d` 即可：

```sh
BUILD=build-d
cmake -S . -B "$BUILD" -G Ninja \
  -DANDROID=ON -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28 \
  -DCUBISM_CORE_ROOT="$CUBISM_CORE_ROOT" \
  -DKR_NATIVE_HOST=ON -DKR_ENABLE_RUST=ON -DKR_ENABLE_WGPU=OFF \
  -DKR_ENABLE_VULKAN=OFF -DKR_RUST_SCHEDULER=ON -DKR_RUST_LOOP=OFF \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
  -DCMAKE_SHARED_LINKER_FLAGS="-Wl,-Map=$PWD/$BUILD/libkrkrsdl3.map" \
  -DCMAKE_PROJECT_krkrsdl3_INCLUDE="$PWD/tests/render/contracts.cmake"

cmake --build "$BUILD" --target krkrsdl3 rust_contract pump_contract audio_contract --parallel 4
bash script/package-native.sh "$BUILD" dist-d
python3 script/check-native.py --build "$BUILD" --dist dist-d \
  --map "$BUILD/libkrkrsdl3.map" --expect-wgpu off
```

D 组验证宿主可用 `NATIVE_HOST_MIN_SDK=26` 构建 API 26+ 测试 APK（流程见 [tests/nativehost/README.md](tests/nativehost/README.md)），但 D 组产物不得进入发布目录，也不得与 C 组同名混发。

### 旧 A/B 兼容 SDK（legacy）与双库本地回归

以下仅属于旧 A/B 双库兼容路线，不是原生单库 C/D 的构建或交付入口。首次检出后先按[私有依赖说明](third_party/CubismCore/README.md)将已授权的头文件和 arm64 静态库放到 `third_party/CubismCore/` 对应位置；Gradle 使用该默认路径，不会自动下载 SDK。

**legacy A/B 冻结范围（2026-12-19）**　旧路线已冻结：仅保留用于本地兼容回归和历史资产核对，不扩展功能、不接入 CI，新增能力只进入原生 C/D 与 macOS。以下路径统一视为 legacy A/B，只能通过显式旧构建参数（如 `KR_NATIVE_HOST=OFF`、`USE_SDL3=ON`）使用，不是 C/D 主路线默认入口：

| legacy 路径 | 用途 |
| --- | --- |
| `android/sdk/` | 旧 A/B SDK/AAR、`KRKRActivity`、`HostUiBridge` 与 SDL3 Java glue |
| `cpp/environ/sdl3/` | 旧 SDL3 窗口/事件/平台适配与 `EngineSession` |
| `cpp/environ/android/android_core.cpp`、`android_host_ui.*`、`android_video.cpp` | 旧 Android JNI/UI 胶水与休眠系统视频回退 |
| `cpp/core/render/vulkan/` | 仅 `KR_ENABLE_VULKAN=ON` 的旧 SDL_GPU Vulkan 对照后端 |
| `tests/session/host/`、`tests/render/tyn/` | 旧 A/B 会话与 TYN 渲染测试宿主 |
| `script/package-tyn.sh`、`vcpkg/ports/sdl3/` | 旧双库打包与 SDL3 依赖覆盖 |

旧路线中还保留以下休眠/未验证开关，当前 C/D 与 macOS 不启用、不宣称验收：`KR_RUST_LOOP`（旧 SDL 主循环变体）、`KR_ENABLE_VULKAN`（旧 SDL_GPU Vulkan 对照）、`USE_FFMPEG=OFF` 与 `cpp/environ/android/android_video.cpp`（系统视频回退；默认 FFmpeg 才是支持路径）。

```bash
cd android
./gradlew :sdk:assembleRelease --no-daemon
```

主要产物（默认同时构建 `arm64-v8a` 与 `armeabi-v7a`，下例为 arm64-v8a）：

```text
out/android/sdk/outputs/aar/sdk-release.aar
out/android/sdk/intermediates/cxx/RelWithDebInfo/*/obj/arm64-v8a/libSDL3.so
out/android/sdk/intermediates/cxx/RelWithDebInfo/*/obj/arm64-v8a/libkrkrsdl3.so
```

AAR 是 legacy A/B 兼容 SDK：包含 SDL3 Java glue、`KRKRActivity`/`HostUiBridge`、引擎 assets 和对应 Native 库，默认声明 `minSdk 21`，原生目标为 `android-28`。双库本地打包继续使用 [script/package-tyn.sh](script/package-tyn.sh) `<build-dir> <dist-dir>`：它复制 `libkrkrsdl3.so` 并剥离 `libSDL3.so`，校验 AArch64、LOAD 对齐、Build ID、`SDL_main`、Stage V1、可选 wgpu `EngineOutput`/Rust 符号与 Vulkan 特性，并生成 `runtime.md`/`SHA256SUMS`；这与原生单库的 `package-native.sh` 及三项 dist 白名单是两套产物，不得混装或交由新工作流上传。

## 渲染兼容性、滤镜与音频边界

- **原生单库 C 组**：默认 wgpu，启动初始化失败时记录日志并回退到内置原生软件输出；`-render=software` 可直接走软件输出；`-render=wgpu|software` 由宿主与内核共用同一解析规则。不编译或链接 OpenGL ES/EGL/Vulkan SDL_GPU 后端，产物不含 `libEGL.so`/`libGLESv2.so`/`libGLESv3.so` 依赖与 GL 导入符号，也不存在 GLES/OpenGL/Vulkan/SDL 回退路径；`check-native.py` 会拒绝这些依赖。**D 组**只编入软件输出（默认即 software）。
- **旧 A/B 双库**：默认 OpenGL ES，可用 `-render=software` 选择软件合成；软件模式的最终呈现仍可能使用 GPU。系统 ANGLE 可用于 GLES 对照测试。
- **GLES 舞台接口 V1**：只覆盖 GLES3 后端，默认不注册，软件合成不调用；宿主未注册时内核直接显示。公开头文件与接口说明见 [tests/render/README.md](tests/render/README.md) 与 `cpp/core/render/krkrsdl3_stage.h`。**wgpu 后端不调用 GLES Stage V1 回调**，也不向宿主暴露 GLES FBO/纹理；该符号在单库中保留只为 ABI 一致，在 wgpu/software 路径不生效。旧 A/B SDK 的 GLES 舞台与滤镜路径只对 `opengl` 后端有效。
- **Vulkan 实验对照**：仅在旧 A/B 的 `-DKR_ENABLE_VULKAN=ON` SDL_GPU 对照构建中启用（旧 SDL_GPU 管理设备与交换链，需配套同构建的两份旧双库），支持 `-render=vulkan` 与 `-vkfilter=cas`，窗口合成和锐化走 Vulkan，图层/网格/遮罩保留 CPU 实现，启动前探测失败依次尝试 GLES 和软件合成；详见[实机记录](docs/联想TB375FC渲染验证.md)。原生单库 C/D 与 macOS 都不编译该路径，**wgpu 不支持 `-vkfilter=cas`**，目前也没有 wgpu 后端滤镜桥/CAS。
- **音频（AAudio）**：A/B/C 共用无 SDL 的 AAudio 后端 `cpp/environ/android/audio_aaudio.cpp`，运行期 `dlopen("libaaudio.so")`/`dlsym`，不新增 `DT_NEEDED libaaudio.so`。库可在 `minSdk 21`/原生目标 `android-28` 上加载，但实际出声需要 Android 8.0/API 26+，本仓库真机验证为 API 29+。打开失败记录 `AAudio open failed...` 并返回 `nullptr`，BGM/语音 `status` 停止且不崩溃，视频继续无声播放；断线重开、回调退出与队列/播放位置规则见[实施记录](docs/Rust调度与wgpu实施记录.md)的收尾 04 记录。
- 方案与记录：[Android 渲染兼容性与 Vulkan 后端实施方案](docs/Android渲染兼容性与Vulkan后端实施方案.md)、[Rust 调度与 wgpu 渲染实施方案](docs/Rust调度与wgpu渲染实施方案.md)、[Rust 调度与 wgpu 实施记录](docs/Rust调度与wgpu实施记录.md)、[隔离宿主与渲染回归方法](tests/render/README.md)、[联想 TB375FC 验证结果与限制](docs/联想TB375FC渲染验证.md)。

## Rust、契约测试与验证入口

Rust 工具链锁定为 1.96.0，目标 `aarch64-linux-android`（见 [rust/rust-toolchain.toml](rust/rust-toolchain.toml) 与 [rust/presenter/rust-toolchain.toml](rust/presenter/rust-toolchain.toml)），Cargo 以 `--locked` 构建 Rust 静态库并链接进内核（C 组由 `rust/presenter` 以 `scheduler` 特性生成 `libkr_presenter.a`，D 组等由 `rust/` 生成 `libkr_runtime.a`）。**C/D 原生宿主必须启用 Rust 会话/调度**（`-DKR_ENABLE_RUST=ON -DKR_RUST_SCHEDULER=ON`，否则 CMake 配置报错），C 组同时链接 wgpu presenter；D 组链接运行时调度与软件输出。legacy A/B 可按需开启 `-DKR_ENABLE_RUST=ON`（仅 arm64 生效）以使用 Rust 会话/调度，不要求默认启用。

启用 `-DCMAKE_PROJECT_krkrsdl3_INCLUDE="$PWD/tests/render/contracts.cmake"` 后可按需构建契约目标：

- `rust_contract`：Rust 会话/调度 ABI 与行为契约（Rust 会话、调度 ABI、销毁线程、重入、stale 与 fork 子进程用例），需与同构建 `libkrkrsdl3.so` 一起推到设备独立目录运行。
- `pump_contract`：仅 `KR_NATIVE_HOST` 下生成，直接编译真实 `native_pump.cpp` 并链接 `kr_presenter`（C 组）或 `kr_runtime`（D 组），不依赖 SDL/JNI/`libkrkrsdl3.so`，覆盖平台泵唤醒序号与等待契约。
- `audio_contract`：编译 `audio_aaudio.cpp` 与 fake AAudio 函数表（`KR_TEST_AAUDIO_FAKE=1`），不链接 `libkrkrsdl3.so` 或 SDL，覆盖 AAudio 生命周期、断线重开、回调退出、打开失败与格式/通道不匹配。
- `file_contract`：平台文件契约，不依赖 SDL，可从原生构建目录构建并配合 `libkrkrsdl3.so` 运行。
- `layer_contract`、`debug_contract`、`archive_contract`、`startup_contract`：内核表层行为契约，覆盖指针 down-owner、Layer accessibility JSON、TJS 行钩子、XP3 `hnfn`/`eliF` 别名与归档根目录优先级、启动补丁空函数保护和延迟重放；说明见 [tests/core/README.md](tests/core/README.md)。
- 旧 A/B 渲染/会话契约：`renderer_contract`、`mesh_contract`、`stage_contract`、`session_contract`（`session_contract` 在 `KR_NATIVE_HOST` 或 `KR_RUST_LOOP` 变体跳过）；`contracts.cmake` 还提供 `KR_TEST_WGPU_RETRY`/`KR_TEST_WGPU_STARTUP_FAIL` 等测试注入选项，仅限专用测试构建。

主机侧 Rust 单元测试可在 `rust/` 下执行 `cargo test --features scheduler --locked`。设备与宿主回归入口：

- [tests/nativehost/README.md](tests/nativehost/README.md)：C/D 原生宿主与隔离 APK 构建、`pump_contract`、`audio_contract`、`tests/nativehost/check.py`（冷启动/触摸/UI/IME/恢复/销毁等）、`tests/nativehost/software.py`（D 显式软件与 C 启动回退）、`tests/session/audio.py` 与 `tests/session/audio_failure.py` 的 `--native-host` 用法。
- [tests/render/README.md](tests/render/README.md)：旧 A/B 渲染/会话/调度回归、`rust_contract`、`mesh_contract`/`renderer_contract`/`stage_contract`、故障注入与 G2 完整游戏隔离验证。
- [tests/session/README.md](tests/session/README.md)：S6 AAudio、S7 软件输出、S5d UI/JNI、S1 参数矩阵与 S3 调度等会话宿主回归脚本说明。
- [tests/core/README.md](tests/core/README.md)：`layer_contract`、`debug_contract`、`archive_contract`、`startup_contract` 的表层行为契约与 TJS 行钩子/Layer accessibility 诊断接口。

## macOS Metal 宿主（第二平台）

macOS arm64 桌面宿主位于 `macos/`，在根 `CMakeLists.txt` 的 Apple 分支进入，可按提交整体撤除，不影响 Android 构建路径。窗口与输入由 Cocoa/AppKit 提供，音频由 CoreAudio AudioUnit 输出，系统 UI 使用原生面板；Rust 会话/调度器驱动 C++ TVP 引擎，画面经共享 Rust presenter 的 wgpu Metal 后端渲染到 `CAMetalLayer`，不依赖 SDL3 或 OpenGL；窗口、输入、音频与自动化/限制详见 [macos/README.md](macos/README.md)。

```sh
cmake -S . -B ../../krsdl3-build/S9/macos -DCMAKE_BUILD_TYPE=Release
cmake --build ../../krsdl3-build/S9/macos --target krkrsdl3_macos -j 8
./krkrsdl3_macos <game-dir-or-xp3> [-render=wgpu] -savedir=/path/to/savedata/
```

需要 Xcode Command Line Tools、Rust 1.96.0 与 Homebrew 依赖（`ffmpeg`、`freetype`、`libpng`、`jpeg-turbo`、`libvorbis`、`opusfile`、`webp`、`oniguruma`、`plutovg`、`glm`，完整列表与自动化开关见 [macos/README.md](macos/README.md)）。macOS 不编入 `krkrlive2d.cpp`、Live2D/Cubism 绑定与 `krkrgles.cpp`，仅支持 wgpu Metal（`-render=software` 不支持），未做签名、公证、app bundle 与发布打包。

## legacy A/B SDK 宿主示例与会话约定

以下仅适用于旧 A/B 双库兼容 SDK（`android/sdk` 与 `android/native/java`），不是原生单库 C/D 的宿主接口；原生单库的加载顺序、JNI 签名、代际/线程与销毁契约见[原生宿主交接清单](docs/原生宿主交接清单.md)。

SDK 不向宿主应用注入 Activity、存储权限、FileProvider 或界面资源。宿主需要在自己的 Manifest 中声明继承自 `org.tvp.krkrsdl3.KRKRActivity` 的 Activity，并以 `gameargs` extra 传入参数列表。列表首项是游戏启动文件，后续项目为 TVP 参数（旧 A/B 示例）：

```kotlin
val args = arrayListOf(
    "/storage/emulated/0/game/data.xp3",
    "-render=opengl",
    "-savedir=/storage/emulated/0/game/savedata",
)
intent.putStringArrayListExtra(KRKRActivity.EXTRA_GAME_ARGS, args)
```

文件访问权限、存档目录策略、Activity 导出状态、屏幕方向和进程隔离均由宿主应用管理。旧 SDK 的既有会话约束：同一进程只启动一次内核，失败后也需新进程重开，SDLThread 负责脚本、输入与绘制；修改 `KRKRActivity`/`HostUiBridge`/`android/sdk/java/org/libsdl3/app/` 时同步输入等待、菜单请求、暂停/销毁停止、消息框退出逻辑与 `consumer-rules.pro`（保留 `org.tvp.krkrsdl3.**`、`org.tvp.wgpu.**`、`org.libsdl3.app.**` 及菜单嵌套类），并在混淆宿主复测。Res 无变更时仍需按 [tests/session/README.md](tests/session/README.md) 的独立验证步骤核对。

## 当前限制与交接

- **JNI 绑定测试宿主**：C/D 当前导出 `org.tvp.nativehost.NativeEngineActivity` 的 `nativeDefaultRenderer`/`nativeHostAttach`/`nativeHostStart`/`nativeHostDestroy`/`nativePointer`/`nativeKey`/`nativeText`/`nativeBack`/`nativeForeground`/`nativeSurface`/`nativeOnUiResult` 等 JNI 符号，以及 `org.tvp.wgpu.EngineOutput`/`SoftwareOutput` 的 `offer`/`withdraw`。这些名称按 `javah` 规则固定，混淆或重命名会导致 `RegisterNatives`/动态链接或 `GetMethodID` 按名查找失败；测试宿主不属于生产 SDK，不能直接把 `tests/nativehost` 当作 TYN 生产类发布。
- **TYN 新宿主待单独接入**：本轮未修改 TYN 的宿主、版本锁、打包、图形桥校验、混淆规则或 APK 检查工具；混淆包验收、更新/整包回滚与旧版资产验证完成前，原生单库标记为待交接，不宣称 TYN 已可直接使用单库。生产 JNI 桥、需要保留的类/方法、加载顺序、资源/资产打包与待办验收逐项见[原生宿主交接清单](docs/原生宿主交接清单.md)。
- **混淆 keep 规则**：旧 SDK 的 `android/sdk/consumer-rules.pro` 保留 `org.tvp.krkrsdl3.**`、`org.tvp.wgpu.**`、`org.libsdl3.app.**`；原生单库必须至少保留 `org.tvp.wgpu.**`（`EngineOutput`、`OutputLayer`、`SoftwareOutput`）、`org.tvp.krkrsdl3.RendererArgs` 与宿主 JNI 类/方法名（目前为 `org.tvp.nativehost.NativeEngineActivity` 及 `hostShow*/hostRequestSoftwareOutput/hostDismissRequest/hostCancelAll` 等回调），生产宿主新增类/Activity 也须加入 keep 规则并重做混淆包验收。
- **API 与产物范围**：C 组原生 wgpu 宿主 API 29+，启动失败回退原生软件输出；D 组仅软件验证、API 26+ 测试宿主；AAudio 实际出声需 Android 8.0/API 26+（库可在更低 API 加载但无音频输出）。D 组不得进发布目录或与 C 组同名混发；C/D 均不走 OpenGL ES/Vulkan SDL_GPU，也不支持 `-vkfilter=cas`。macOS 仅 wgpu Metal，不含 Live2D/Cubism 与 krkrgles，无签名/打包。
- **历史资产与新单库**：旧 `tyn-arm64-*` Release 与 `script/package-tyn.sh` 保留用于本地 A/B 回归和历史资产核对，但 CI 已无任何双库上传或发布出口；新 `native-runtime.yml` 默认只验证，只有显式 `publish=true`、main 分支、全部验证通过且获授权后才以新标签发布三项白名单。当前单库尚未发布；不要把不同阶段的库、dist、宿主 APK/Java 或混淆规则混装。
- 其余未覆盖项（音频路由切换/焦点/视频音画同步、API 26–28 真机出声、20 分钟长稳与多设备等）见[原生单库发布与运行时收尾清单](docs/原生单库发布与运行时收尾清单.md)、[Rust调度与wgpu实施记录](docs/Rust调度与wgpu实施记录.md) 的 01–05 收尾记录与 [tests/nativehost/README.md](tests/nativehost/README.md)。

## 目录结构说明

```
📁android/             # Android 工程
├── 📁sdk/             # legacy A/B SDK：SDL3 Java glue、KRKRActivity/HostUiBridge
├── 📁native/java/     # 原生单库共享 Java：org.tvp.wgpu.EngineOutput/OutputLayer/SoftwareOutput、RendererArgs
📁cpp/                 # 主要 C/C++ 源码
├── 📁core/            # 核心代码
│   ├── 📁archive/     # 数据包格式
│   ├── 📁main/        # 引擎内核（窗口/事件循环/线程等）
│   ├── 📁media/       # 媒体格式（font/image/movie/sound）
│   ├── 📁msg/         # 调试/提示信息
│   ├── 📁render/      # 渲染代码（含 wgpu/GLES Stage 接口）
│   ├── 📁script/      # TJS2 native 绑定
│   └── 📁utils/       # 工具包
├── 📁environ/         # Android 原生宿主、Unix 文件、common 公共服务、legacy SDL3 适配、AAudio 与软件输出
├── 📁plugins/         # 扩展插件
├── 📁tjs2/            # TJS2 语言内核
├── 📄cmake_main.txt   # Android native 源清单与链接
├── 📄wgpu.cmake       # 原生 wgpu presenter/Rust 静态库接入
└── 📄rust.cmake       # Rust 会话/调度静态库接入
📁macos/               # macOS Metal 第二平台宿主（见 macos/README.md）
📁rust/                # Rust 会话/调度（rust/src）与 wgpu presenter（rust/presenter）
📁tests/               # 原生宿主、渲染、会话、音频与契约测试（各子目录 README）
📁script/              # package-native.sh、check-native.py、test-native-guards.sh、package-tyn.sh
📁docs/                # 实施方案、交接/收尾清单与阶段记录
📁Res/                 # 程序资源文件
📁vcpkg/               # 自定义 vcpkg 覆盖配置
📄.github/workflows/native-runtime.yml  # 手动原生单库验证/发布门禁
📄.clang-format        # 格式化代码风格定义
📄CMakeLists.txt/CMakePresets.json      # CMake 配置与预设
📄vcpkg.json/vcpkg-configuration.json   # vcpkg 依赖与基线
```

## 依赖库说明

- oniguruma：用于 TJS2 语言内核的正则表达式匹配
- zlib：基础压缩算法
- ffmpeg：音视频解码
- libpng/libwebp/libjpeg-turbo：图片解码
- libvorbis/opusfile：音频解码
- freetype：字体渲染
- plutovg：2D 矢量图绘制
- glad：仅 legacy A/B 兼容构建的 EGL/GLES 支持；原生单库 C/D 不安装、不链接
- sdl3/sdl3-ttf：仅 legacy A/B 兼容构建的窗口/输入/音频与 SDL3 Java glue；原生单库 C/D 不安装、不链接
- Rust（`rust/`、`rust/presenter/`）：原生 C/D 与 macOS 的会话/调度和 wgpu 呈现静态库
- AAudio：Android 系统音频库，运行期 `dlopen`，不直接链接
- Cubism Core：私有 arm64 Live2D 依赖，仅 arm64 构建使用，按授权与许可放置

使用说明：对于 API 稳定的库默认采用最新版本，对于 API 有较大改动的库采用能兼容的最高版本。

## 外部环境依赖

- cmake 3.31.1 / ninja：原生构建工具（最低 CMake 3.28）
- vcpkg：包管理工具（CI 固定提交，基线见 `vcpkg.json`/`vcpkg-configuration.json`）
- Android SDK / Android NDK 28.0.13004108 / JDK 17：Android 构建与测试宿主工具链
- Rust 1.96.0（rustup，目标 `aarch64-linux-android`）：Rust 会话/调度与 wgpu presenter
- Python 3 与 adb：测试脚本与真机回归
- Xcode Command Line Tools 与 Homebrew 依赖：仅 macOS 宿主，详见 [macos/README.md](macos/README.md)
