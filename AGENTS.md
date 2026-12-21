# krkrwgpu3-android 开发规范

本文件适用于整个仓库。项目专为 [Tyranor Next（TYN）](https://github.com/SIRENA-Core/Tyranor-Next) 维护 Android 版 krkrwgpu3 内核。仓库名为 `krkrwgpu3-android`，CMake 目标和运行库名分别为 `krkrwgpu3`、`libkrkrwgpu3.so`，修改脚本时注意拼写。

## 开始工作

1. 先执行 `git status --short`，保留已有改动。阅读 [README](README.md)、涉及的实现、调用方和对应的 CMake 源文件清单。先确认文件参与当前 ABI 和后端的编译。
2. 兼容性修复先记录复现步骤、预期行为、实际行为和运行库身份。查阅 `docs/` 的问题记录与移植计划，按当前代码和可复现结果判断哪些问题仍然存在。
3. 优先在负责该行为的最小范围内修复。游戏特例须有样本证据、明确触发条件及不命中时的回归检查。不要为单个游戏改变全局脚本语义、禁用错误处理或强制切换渲染器。

## 仓库边界

- 本仓库维护引擎、平台适配、内置插件、SDK 宿主和运行资源。游戏库、权限申请、存档位置策略、启动界面、独立进程和画质滤镜由 TYN 维护。不要引入对 TYN 应用类的依赖。
- 交付路线：Android 首选 C 组原生单库（`KR_NATIVE_HOST=ON`、`USE_SDL3=OFF`，唯一运行库 `libkrkrwgpu3.so`，Rust 会话/调度 + wgpu 默认 + 软件回退）。当前 JNI 绑定 `org.tvp.nativehost.NativeEngineActivity` 与 `org.tvp.wgpu.*`；TYN 已使用该原生单库宿主，并通过 `gradle/krkrwgpu3.properties` 锁定发布标签与 SHA-256。修改 TYN 版本锁或跨仓宿主/打包仍需任务授权；详见 [原生宿主交接清单](docs/原生宿主交接清单.md) 与 [README](README.md)。旧 A/B 双库（`libkrkrwgpu3.so` + `libSDL3.so`）仅供本地兼容回归与历史 `tyn-arm64-*` Release，CI/CD 已停止分发双库；D 组（`KR_ENABLE_WGPU=OFF`）仅独立验证，不进入发布目录。原生 C/D 不编译或链接 SDL、glad、EGL/GLESv3，运行时仅选择 `wgpu`/`software`；OpenGL ES/EGL/glad 只保留给 legacy A/B。**仅更新运行库不会同步 SDK 的 Java 代码或资源。** 改动 `android/sdk/java/`、`android/native/java/`、`Res/` 或 JNI 契约时，逐项列出宿主和资源所需的配套改动。未经任务授权，不跨仓修改或发布。
- 原生单库宿主入口在 `tests/nativehost/host/`、`android/native/java/` 与 `cpp/environ/android/native/`；legacy A/B SDK 入口在 `android/sdk/`。根 `CMakeLists.txt` 选择 Android 工具链和依赖，`cpp/cmake_main.txt` 汇总四个子目录的源文件并链接共享库。新增编译单元要更新对应子目录的 `CMakeLists.txt`，同时检查条件编译和链接依赖。
- **legacy A/B 已冻结（2026-12-19）**：`android/sdk/`、`cpp/environ/sdl3/`、`cpp/environ/android/android_core.cpp`、`android_host_ui.*`、`android_video.cpp`、`cpp/core/render/vulkan/`、`tests/session/host/`、`tests/render/tyn/`、`script/package-tyn.sh`、`vcpkg/ports/sdl3/` 只做旧 A/B 本地回归与兼容修复，不扩展新功能、不接入 CI；不得把它们作为当前 C/D 主路线入口。`KR_RUST_LOOP`、`KR_ENABLE_VULKAN`、`USE_FFMPEG=OFF`（含 `android_video.cpp`）是冻结/未验证路径，不纳入当前验收，也不宣称支持。

## 从入口定位实现

| 场景 | 优先阅读 | 检查重点 |
| --- | --- | --- |
| Android 原生单库启动、输入框、菜单 | `cpp/environ/android/native/`、`cpp/environ/common/HostUi*`、`android/native/java/`、`tests/nativehost/host/` | JNI 签名、平台泵、请求编号、Surface/输出代际与宿主生命周期 |
| 旧 A/B 启动、输入框、菜单（legacy） | `android/sdk/java/org/tvp/krkrwgpu3/`、`cpp/environ/android/android_core.cpp` | 参数、AssetManager、JNI 签名和结果回传 |
| SDL 窗口、触摸、逐帧运行、退出（legacy A/B） | `cpp/environ/sdl3/sdl3_entry.cpp` | `SDL_AppInit`、`SDL_AppEvent`、`SDL_AppIterate`、`SDL_AppQuit` |
| 启动路径、参数和渲染选择 | `cpp/core/utils/TVPSettings.cpp` | 项目目录、归档、启动脚本和存档路径 |
| 引擎初始化、事件调度 | `cpp/core/main/TVPApplication.cpp`、`TVPSystem.cpp`、`TVPEvent.cpp` | 初始化顺序、异步任务、退出清理 |
| TJS2 语言与引擎接口 | `cpp/tjs2/`、`cpp/core/script/TVPScript.cpp` 及同目录绑定 | 区分解释器行为、TVP 原生类和插件扩展 |
| 文件、XP3 和文本流 | `cpp/core/archive/`、`cpp/environ/PlatformFile.h` | 存储名规范化、搜索顺序、流偏移、编码 |
| 图层与显示 | `cpp/core/render/LayerManager.cpp`、`RenderManager.cpp`、`TVPCompositor.cpp` | 图层更新、后端合成、最终呈现 |
| 字体、图片、视频、音频 | `cpp/core/media/`、`cpp/environ/` | 解码、缓冲、平台输出与资源释放 |
| 插件与脚本扩展 | `cpp/plugins/TVPPlugin.cpp`、`cpp/plugins/ncbind/`、具体插件目录 | 模块名、注册时机、脚本可见行为 |

## 关键约束

> 以下涉及 `KRKRActivity`、`android_core.cpp`、`SDL_AppInit`、SDL 窗口或 GL/GLES 的条目仅适用于 legacy A/B 兼容路线；原生 C/D 使用 `cpp/environ/android/native/`、`android/native/java/` 与 `tests/nativehost/`，不链接 SDL/EGL/GLES。

### 启动、线程和 JNI

- `KRKRActivity` 接受 `gameargs` 的 `ArrayList<String>` 和 `String[]` 两种形式。Java 列表首项是游戏入口，对应原生 `argv[1]`，`argv[0]` 为程序名。原生 C/D 保留 `-render=software|wgpu`（wgpu 仅 C 组）、legacy A/B 保留 `-render=software|opengl`，以及 `-savedir=<路径>` 和未传参数的默认行为。
- legacy A/B 的 `SDL_AppInit` 先解析参数，再初始化 SDL 视频和音频，随后选择渲染器并创建窗口。驱动枚举依赖视频子系统就绪。`StartApplication()` 初始化脚本引擎、基础系统、插件及系统控制，最后执行启动脚本。变更顺序时检查早退、部分初始化失败和再次启动。
- 修改 JNI 时，原生单库核对 `android/native/java/`、`cpp/environ/android/native/native_jni.cpp`、`cpp/environ/common/HostUi*` 与 `tests/nativehost/host/`；legacy A/B 先加载 SDL3 再加载内核，并核对 `KRKRActivity.java`、`HostUiBridge.java`、`cpp/environ/android/android_core.cpp` 和 `android/sdk/consumer-rules.pro`（`KRKRCall.java` 已删除）。包括按名称查找的静态方法、菜单嵌套类、字段及枚举；不要跨线程复用 `JNIEnv*` 或保存失效的局部引用。
- Android 界面操作放在 UI 线程，等待结果不得阻塞 UI 线程。修改弹窗时覆盖确认、取消、宿主销毁和重复回调，保证等待者只完成一次。现有 `WaitInputResult()` 轮询共享标志，不能据此假定销毁时会自动唤醒。
- 保留 `EAbort`、`eTJSSilent` 的静默退出语义。停止任务后再释放其依赖。退出时先处理应用退出和渲染后端清理，再销毁 GL 上下文或 SDL 渲染器、窗口，最后退出 SDL。

### 渲染、触摸与媒体

- 软件路径在 CPU 合成图层，SDL 仍可能使用硬件呈现。分别验证 `SDL_RenderPresent` 和 `SDL_GL_SwapWindow` 路径。保留 GL 初始化失败时重建窗口并回退软件渲染的逻辑。
- 区分游戏坐标、窗口逻辑尺寸和 drawable 物理像素。GL 视口使用 `SDL_GetWindowSizeInPixels`。变更缩放、黑边、旋转或图层变换时，同时验证画面与触摸命中位置。
- 只在持有正确上下文的线程操作 GL。修改合成或动态 CG 时核对 `TVPRequestPresent` 与 `TVPConsumePresentRequest`，检查静止时是否重复绘制、动画时是否漏帧，以及遮罩、透明度、上下方向和前后台恢复。
- 保留 `TVPCompositor.cpp` 的呈现顺序，依次为 PrePresent、BeginFrame、按需绘制动态 CG 底层、窗口合成、Overlay、EndFrame。每种钩子只保存一个回调，`krkrlive2d.cpp` 已使用 PrePresent 和 Underlay。新增回调时避免覆盖已有处理，并验证 GL 状态恢复。
- 默认启用 FFmpeg。`cpp/environ/android/android_video.cpp` 仅在关闭 `USE_FFMPEG` 时加入构建，属于 legacy/未验证系统视频回退；当前 C/D/macOS 不支持该关闭组合。修改解码和音频队列时验证结束、跳转、暂停恢复和退出，避免回调访问已销毁对象。

### 插件、脚本与数据

- 插件随内核编译。沿 `TVPLoadPluigins()`（源码原拼写）、`TVPLoadInternalPlugins()`、`ncbAutoRegister::LoadModule()` 核对预加载和按名加载。新增插件先检查 `NCB_MODULE_NAME`、同名注册、别名及 `dummyPluginStubs.cpp`。空注册只能说明模块名可识别。`ncbind.cpp` 捕获注册异常后仍可能记录模块名，验收须调用实际方法并检查返回值和副作用。
- 保持脚本可见的类名、方法、默认参数、返回类型及对象引用计数。修改 Emote 或 Live2D 时检查 `Res/D3DEmote.tjs` 与相关绑定。Cubism Core 仅在 `arm64-v8a` 链接，保留其他 ABI 的编译边界。
- 文件访问优先复用 TVP 存储与流接口。区分原生路径、规范化存储名和归档内路径。修改序列化时区分 UTF-8 字节数、转换后的编码单元数和写入字节数。用空值、空串、中日文、连续字段、截断输入及旧存档验证读写和流位置。测试使用副本，禁止覆盖用户原档。

## 构建和验证

使用 JDK 17 和 `android/` 下的 Gradle Wrapper。当前 SDK 工程配置为 Gradle 8.10、AGP 8.7.3、compileSdk 35、Build Tools 34.0.0、NDK 28.0.13004108、CMake 3.31.1。版本以 `android/build.gradle`、`android/sdk/build.gradle` 和 Wrapper 配置为准。

准备 Android SDK、Ninja 和完整的 vcpkg。设置 `VCPKG_ROOT` 或将 vcpkg 放到仓库同级的 `../vcpkg`。仓库内的 `vcpkg/` 提供覆盖配置，依赖基线在 `vcpkg.json`。保留旧 A/B 兼容构建的 SDL3 动态链接、glad/GLES 依赖和 16 KB 页对齐设置；原生单库 C/D 使用 `USE_SDL3=OFF` 且不安装或链接 SDL3/glad/EGL/GLESv3（vcpkg 不安装 SDL/glad），同样保持 16 KB 页对齐。

从仓库根目录执行以下命令，Windows 使用 `gradlew.bat`。

```sh
(cd android && ./gradlew :sdk:assembleRelease --no-daemon)
unzip -l out/android/sdk/outputs/aar/sdk-release.aar
git diff --check
```

- `script/build-android.bat` 调用 `:sdk:assembleRelease`，产物为 AAR。默认构建 `arm64-v8a` 和 `armeabi-v7a`，检查各 ABI 的 JNI 库及 `assets/`。SDK 声明 `minSdk 21`，原生目标为 `android-28`。声明值不能证明低版本设备可加载，修改兼容边界时核对实际导入符号和目标设备。
- 按改动选择验证。启动与 JNI 覆盖冷启动、失败、前后台、退出重开及混淆宿主。渲染覆盖 C/D 的 wgpu 与软件；OpenGL 只用于 legacy A/B。原生单库另检查 ELF 无 `libSDL*`/`libEGL`/`libGLES*` 依赖与 `SDL_*`/`gl*`/`egl*` 动态符号。插件与数据使用最小 TJS 脚本或可合法使用的样本，记录修复前后结果。纯文档变更检查路径、命令和差异即可。
- 提交说明中分开记录构建、静态校验、脚本测试和真机结果。真机记录设备、Android 版本、ABI、库身份、渲染器、复现步骤和结果。未执行的检查说明原因，不以编译成功代替游戏兼容性结论。

## 发布与交付

1. 原生单库发布前用 [script/package-native.sh](script/package-native.sh) 打包 C 组，并用 `script/check-native.py --build ... --dist ... --map ... --apk ... --expect-wgpu on` 及负向自测 `script/test-native-guards.sh` 校验配置、vcpkg 无 SDL、编译/链接输入、ELF 架构/对齐/Build ID/NEEDED/动态符号、dist 白名单与 SHA-256；`--dist-only` 可在没有构建目录时复核下载产物。记录源码提交、工具链、构建参数和产物来源。旧 A/B 兼容包继续用 `script/package-tyn.sh`，不得与单库混装。
2. CI/CD 只使用 `.github/workflows/native-runtime.yml` 手动触发：默认 `publish=false` 仅验证 C/D（D 组只验证不上传、不进发布目录）；仅当 `publish=true`、`main` 分支、全部验证通过、`environment: release` 且获得明确任务授权后，才以新标签 `native-arm64-<sha7>-<run>` 发布 `libkrkrwgpu3.so`、`SHA256SUMS`、`runtime.md` 三项白名单资产。不得在未授权时触发发布、修改历史 Release 或补发双库。
3. TYN 版本锁更新：发布成功后同步 TYN `gradle/krkrwgpu3.properties` 的 `release` 标签与 `libkrkrwgpu3.so` SHA-256，并用 `./gradlew fetchKrkrWgpu3Runtime` 校验下载；构建 APK 后用 `tools/check-krkrwgpu3-runtime.py` 检查库字节与 JNI 名称。当前单库 JNI 绑定 `org.tvp.nativehost.NativeEngineActivity` 与 `org.tvp.wgpu.*`；详见 [原生宿主交接清单](docs/原生宿主交接清单.md) 与 [README](README.md)。跨仓修改须有明确任务授权，历史 Release 不得覆盖。

## 代码与提交

- 使用 UTF-8。C/C++ 使用 C17、C++17，遵循 `.clang-format` 的四空格、Allman 花括号和 100 列设置。Java 沿用所在文件风格。只格式化涉及的代码，保留上游版权、许可和来源说明。
- 提交采用小写英文类型前缀和中文描述，例如 `fix(render): 修复旋转后触摸坐标偏移`。每次提交聚焦一个问题。构建或集成契约变化同步更新 README。
- 禁止提交游戏资产、私人存档、原始设备日志、密钥、本机路径配置和构建产物。新增或更新第三方依赖时核对许可和再分发条件，尤其是 `third_party/CubismCore/`。
