# krsdl3-android

本仓库专为 [Tyranor Next（TYN）](https://github.com/SIRENA-Core/Tyranor-Next) 提供 Android 版 **krkrsdl3** 内核支持。这里维护基于 SDL3 的吉里吉里引擎、TJS2、原生插件和 Android SDK，兼容性修复与性能优化围绕 TYN 的游戏运行需求展开。当前分支已移除非 Android 平台和独立 Android 启动器入口。

**想在 Android 上运行游戏？** 请前往 [TYN 下载应用](https://github.com/SIRENA-Core/Tyranor-Next/releases)。本仓库的 [Releases](https://github.com/SIRENA-Core/krsdl3-android/releases) 提供构建 TYN 所需的原生运行库，不提供独立播放器 APK。

## TYN 如何使用本仓库

TYN 构建时，Gradle 按 `gradle/krkrsdl3.properties` 锁定的 Release 版本下载两份 `arm64-v8a` 运行库，分别校验 SHA-256 后打入 APK。玩家无需另行下载。

| 运行库 | 用途 | 在 TYN 中的分发方式 |
| --- | --- | --- |
| `libkrkrsdl3.so` | 吉里吉里引擎内核 | 打包为 `assets/engine-runtime/krkrsdl3.zip.xz`，首次启动该内核时解压 |
| `libSDL3.so` | 窗口、输入和音频等平台支持 | 随 APK 的 `lib/arm64-v8a/` 分发 |

TYN 自行维护游戏库、启动流程、存档目录策略和运行在独立 `:krkrsdl3` 进程中的宿主 Activity。下文的 AAR 与宿主示例供 SDK 开发和接口核对使用。更新运行库时，还需核对 TYN 图形桥依赖的两个 ELF Build ID 和导出符号，验证 OpenGL 滤镜是否正常。

## 通过 GitHub Actions 发布内核

在 main 分支手动运行 [TYN Android runtime](.github/workflows/tyn-runtime.yml)。默认只验证构建，勾选 Publish 才会上传运行库并发布。工作流从私有仓库获取[构建依赖 Cubism Core](third_party/CubismCore/README.md)，用 NDK 28.0.13004108 和固定版本的 vcpkg 构建 arm64 Release，检查 ELF 架构、16 KB 段对齐、Build ID 和接口符号，编译 C 契约测试。选择发布并通过检查后以 `tyn-arm64-提交短哈希-运行编号` 创建新 Release，附两份库和 SHA256SUMS，保留旧版。

TYN 接入时核对两份库的身份和接口，更新下载锁与图形桥，再从公开 Release 构建隔离测试包。CI 编译契约测试，执行与游戏画面验收见[真机测试](tests/render/README.md)。

## Android 渲染兼容性

默认使用 OpenGL ES，可用 `-render=software` 选择软件合成。软件模式的最终呈现仍可能使用 GPU。系统 ANGLE 可用于 GLES 对照测试。

可选的 C++ Vulkan 后端使用 SDL_GPU 管理设备和交换链。配置 CMake 时传入 `-DKR_ENABLE_VULKAN=ON`，或在工作流中选择 `vulkan`，并配套使用同一构建的两份运行库。仅实验构建支持 `-render=vulkan`，可追加 `-vkfilter=cas`。窗口合成和锐化走 Vulkan，图层、网格与遮罩保留 CPU 实现。启动前探测失败依次尝试 GLES 和软件合成。详见[实机记录](docs/联想TB375FC渲染验证.md)。

- [实施方案及阶段条件](docs/Android渲染兼容性与Vulkan后端实施方案.md)
- [Rust 调度与 wgpu 渲染候选方案](docs/Rust调度与wgpu渲染实施方案.md)
- [隔离宿主与渲染回归方法](tests/render/README.md)
- [联想 TB375FC 验证结果与限制](docs/联想TB375FC渲染验证.md)

开发版提供[可选 GLES 舞台接口 V1](tests/render/README.md#gles-舞台接口-v1)，供 TYN 在合成后处理滤镜。宿主未注册时仍由内核直接显示。已发布的旧库继续使用原图形桥。

## 目录结构说明

```
📁android/    # Android Library/AAR 工程
├── 📁sdk/    # SDL3 Java glue、JNI 宿主与 Native 构建入口
📁cpp/        # 主要代码文件夹
├── 📁 core/ # 核心代码
    ├── 📁 archive/# 数据包格式相关代码
    ├── 📁 main/   # 引擎运行内核代码 窗体/事件循环/线程等
    ├── 📁 media/  # 媒体文件格式相关代码
        ├── 📁 font/      # 字体系统
        ├── 📁 image/     # 图片解码
        ├── 📁 movie/     # 视频解码
        ├── 📁 sound/     # 音频解码
    ├── 📁 msg/    # 调试信息/提示信息
    ├── 📁 render/ # 渲染相关代码
    ├── 📁 script/ # tjs2 native绑定代码
    ├── 📁 utils/  # 工具包
├── 📁 environ/ # Android、SDL3 和必要的 Unix 文件适配代码
├── 📁 plugins/ # 扩展插件代码
├── 📁 tjs2/    # tjs2语言内核代码
├── 📄 cmake_main.txt   # Android native 编译脚本
📁Res/   # 程序资源文件
📁script # Android 构建脚本
📁vcpkg/ # 自定义vcpkg依赖
📄.clang-format # 格式化代码风格定义文件
📄CMakeLists.txt/CMakePresets.json # CMake配置文件
📄vcpkg.json/vcpkg-configuration.json # vcpkg配置文件
```

## 依赖库说明

- oniguruma:用于tjs2语言内核的正则表达式匹配
- zlib:基础压缩算法
- ffmpeg:音视频解码
- libpng/libwebp/libjpeg-turbo:图片解码
- libvorbis/opusfile:音频解码
- freetype:字体渲染
- plutovg:2D矢量图绘制
- sdl3/glad:Android SDL3 与 EGL/GLES 支持

使用说明：对于api稳定的库默认采用最新版本，对于api有较大改动的库采用能兼容的最高版本。

## 外部环境依赖

- cmake/ninja: native 构建工具
- vcpkg:包管理工具
- Android SDK/Android NDK:安卓构建工具链

## 本地构建 Android SDK

首次检出后，先按[私有依赖说明](third_party/CubismCore/README.md)将已授权的头文件和 arm64 静态库放到 `third_party/CubismCore/` 对应位置。以下 Gradle 命令使用该默认路径，不会自动下载 SDK。

```bash
cd android
./gradlew :sdk:assembleRelease
```

主要产物：

```text
out/android/sdk/outputs/aar/sdk-release.aar
out/android/sdk/intermediates/cxx/RelWithDebInfo/*/obj/arm64-v8a/libSDL3.so
out/android/sdk/intermediates/cxx/RelWithDebInfo/*/obj/arm64-v8a/libkrkrsdl3.so
```

默认同时构建 `arm64-v8a` 与 `armeabi-v7a`。AAR 包含 SDL3 Java glue、
`KRKRActivity/KRKRCall`、引擎 assets 和对应 Native 库。

## 可选 Rust 调度验证

R3 在 arm64 通过 Rust 调用启动、事件、迭代和清理，事件和迭代先排空跨线程队列。默认关闭，可与下方 wgpu 实验组合。
SDK 和 Release 默认构建无需 Rust。实验构建需 rustup，版本和目标见
[rust-toolchain.toml](rust/rust-toolchain.toml)。在已配置的 arm64 Android Ninja 构建目录使用以下命令。

```sh
cmake -S . -B "$TEST_BUILD" -DKR_ENABLE_RUST=ON
cmake --build "$TEST_BUILD" --target krkrsdl3 rust_contract
```

Cargo 以 `--locked` 构建 staticlib 并静态链接进内核。可与 `KR_ENABLE_VULKAN` 组合，其他 ABI 保持纯 C++。
将 `rust_contract` 推送至设备独立临时目录执行，期望退出 0。实验内核在 SDL_AppInit 开始时执行同版探针，成功输出 `Rust scheduler ABI v1 probe passed`。
工作流的 `rust_probe` 选项仅验证构建，禁止与发布同时使用。
详见[阶段记录](docs/Rust调度与wgpu实施记录.md)。

## SDK 宿主集成示例

SDK 不向宿主应用注入 Activity、存储权限、FileProvider 或界面资源。宿主需要在
自己的 Manifest 中声明继承自 `org.tvp.krkrsdl3.KRKRActivity` 的 Activity，并以
`gameargs` extra 传入参数列表。列表首项是游戏启动文件，后续项目为 TVP 参数：

```kotlin
val args = arrayListOf(
    "/storage/emulated/0/game/data.xp3",
    "-render=opengl",
    "-savedir=/storage/emulated/0/game/savedata",
)
intent.putStringArrayListExtra(KRKRActivity.EXTRA_GAME_ARGS, args)
```

文件访问权限、存档目录策略、Activity 导出状态、屏幕方向和进程隔离均由宿主应用管理。

## SDK 会话与宿主同步

同一进程只启动一次内核，失败后也需新进程重开。SDLThread 负责脚本、输入与绘制。
同步 R2 到 TYN 时，除更新双库身份及图形桥验证外，还需同步以下代码。

- KRKRActivity 在 isFinishing 为真的 onPause 和销毁时调用 nativeRequestStop() 并取消输入和菜单请求。
- KRKRCall 同步输入等待、showMenuRequest(long,int,int,MenuItemData[]) 及
  nativeMenuResult(long,int)。旧 showDynamicMenu 回调保留，但无法辨别跨请求迟到点击。
- 同步 org.libsdl3.app 的 DialogResult 和 SDLActivity 消息框与退出逻辑。
  UI 线程等待 SDLThread 最多 1000 ms，超时后由另一线程等其结束再 nativeQuit。
  无法中断永久阻塞的脚本，仍需宿主管理独立进程。
- 保持 consumer-rules.pro 两包及菜单嵌套类的保留规则。在混淆宿主复测。
  Res 无变更。[独立验证步骤](tests/session/README.md)

[wgpu 隔离探针](tests/wgpu/README.md) 仅用于本地验证。
R6A 的 [arm64 游戏实验](tests/session/README.md#实验性-wgpu-直出) 单独开启
`KR_ENABLE_WGPU=ON` 和 `-render=wgpu`，关闭 SDL_GPU。可选 `KR_ENABLE_RUST=ON` 将调度和呈现合入同一 Rust 静态库。默认 SDK 不包含该入口。
Android 29+ 测试宿主按原顺序加载 SDL3、内核，另编入 `android/native/java`，
在 Surface 首次回调前调用 `EngineOutput.bind(mSurface)`。混淆时保留
`-keep class org.tvp.wgpu.EngineOutput { *; }`。输出使用独立子图层，未接入 GLES Stage V1 或 CAS。
仍依赖 SDL 窗口、事件、音频等服务。Res 未变，TYN 暂不切换宿主或运行库。

R5 探针仅在 API 29 以上使用独立 SurfaceControl 子图层。SDK 的 SDLActivity
增加受保护的 joinSDLThreadOnDestroy()，默认行为不变，仅测试宿主关闭 UI 等待。
当前 TYN 无须新增 JNI 或资源。未来如采用该模式须同步 SDLActivity 和子图层
生命周期、原生引用管理与混淆规则，不能只关闭等待。
