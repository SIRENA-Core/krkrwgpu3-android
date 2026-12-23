# SDL3 解耦依赖清单：原生与构建侧

- 更新时间：2026-12-18
- 盘点基线：`454f9e6`（`main`，S0 阶段）；工作区另有并行 S0 改动（`tests/session/host/.../Probe.java`、未跟踪的 `tests/session/renderer_args.py`、`tests/session/baseline_metrics.py` 与 Java 侧清单），不在本文基线内，本次未修改任何既有文件。
- 范围：本仓库 `cpp/`、根与子目录 CMake、`vcpkg.json`/覆盖端口、`rust/`、`tests/`、`android/sdk/build.gradle` 与 `android/` 内 Java 契约（仅限 C++ 侧调用面）。Java 胶水的完整逐项清单见 [SDL3解耦依赖清单-Java与JNI.md](SDL3解耦依赖清单-Java与JNI.md)，本文不重复展开。
- 方法：只读静态盘点，核对 CMake 源清单、现有 arm64/armeabi-v7a `compile_commands.json` 与 `build.ninja` 链接行、NDK 28 `llvm-nm`/`llvm-readelf` 对 `libkrkrwgpu3.so`/`libSDL3.so` 的符号分析，以及全仓源码扫描。未执行 adb、构建或 git 写操作。
- 口径：路径均相对仓库根；`文件:行号` 以基线 `454f9e6` 为准。无法从仓库直接证实的线程/运行时语义标「待确认」。

## 0. 结论摘要

1. **动态依赖**：arm64 与 v7a 的 `libkrkrwgpu3.so` 均 `NEEDED libSDL3.so`，各导入 **124 个** SDL 符号（两 ABI 清单完全一致）；导出 5 个 SDL 入口符号 `SDL_main`、`SDL_AppInit/Event/Iterate/Quit`；不导入也不定义任何 `TTF_*`（`SDL3_ttf` 为静态库且未被拉入任何成员）。
2. **实际编译面**：`cpp/environ` 编入 10 个 TU（7 个 `sdl3/*.cpp`，以及不在 sdl3 目录的 `Platform.cpp`、`android_core.cpp`、`unix_file.cpp`；其中 `unix_file.cpp` 无 SDL 调用，`Platform.cpp`/`android_core.cpp` 含有 `SDL_Has*`/`SDL_GetAndroidJNIEnv` 等调用），另 `cpp/core` 中 `sdl3_entry.cpp` 的呈现/窗口代码与 `Output.cpp`（仅 arm64）直接参与。`sdl3_input.cpp`、`vulkan/Presenter.cpp`、`android_video.cpp` 均未编译；`SurfaceGate.h` 仅被测试引用。
3. **条件面**：`USE_SDL3` 被根 CMake 强制 ON；SDK 构建传 `KR_ENABLE_WGPU=ON`，仅 arm64 生效（v7a 无 `KR_ENABLE_WGPU` 定义、无 `Output.cpp`）；`KR_ENABLE_RUST=OFF`（无 `kr_rust_*` 符号，Rust 侧以 `--features scheduler` 为开关）；`KR_ENABLE_VULKAN=OFF`，但 `vcpkg` 仍因 `KR_WGPU_ACTIVE` 为 arm64 安装 `sdl3[core,vulkan]`（3.4.12）。
4. **Rust/呈现器**：`rust/src` 与 `rust/presenter` 均无 SDL 引用或 `sdl` Cargo 依赖；wgpu 输出桥仅经 `Output.cpp` JNI（`EngineOutput.offer/withdraw`）与 `ANativeWindow`/`krwg` v2，仍寄生在 SDL 窗口与 SDLThread 之上。Rust 调度探针 `kr_rust_dispatch/kr_rust_probe` 在当前 SDK 产物中未启用。
5. **JNI/宿主**：C++ 导出 7 个 JNI 符号（arm64；v7a 少 2 个 wgpu 入口），2 处 `SDL_GetAndroidJNIEnv()`（`android_core.cpp:121,232`）；SDL Java 胶水经 `SDLActivity.nativeRunMain` 调用内核 `SDL_main`，由 `libSDL3.so` 提供 `JNI_OnLoad`/`SDL_GetAndroidJNIEnv`/`SDL_EnterAppMainCallbacks`。

## 1. 方法与证据

### 1.1 盘点对象与基线身份

| 项目 | 证据/数值 |
| --- | --- |
| 构建目录 | `out/android/RelWithDebInfo/6r4e3t4y/{arm64-v8a,armeabi-v7a}`（Gradle `RelWithDebInfo`；另有旧目录 `5o65s4d1` 未采用） |
| Gradle 传入 | `android/sdk/build.gradle:20`：`-DANDROID_PLATFORM=android-28 -DANDROID=true -DKR_ENABLE_WGPU=ON`；`metadata_generation_command.txt`：`CMAKE_SYSTEM_VERSION=21`、`ANDROID_PLATFORM=android-28` |
| CMakeCache 开关 | 两 ABI 均 `USE_SDL3=ON`、`USE_FFMPEG=ON`、`KR_ENABLE_WGPU=ON`、`KR_WGPU_GPU_MESH=ON`、`KR_ENABLE_RUST=OFF`、`KR_ENABLE_VULKAN=OFF`（`CMakeCache.txt`） |
| 编译清单 | arm64 300 条（core 95、environ 10、plugins 156、tjs2 39）；v7a 298 条；arm64 独有 `cpp/core/render/wgpu/Output.cpp`、`cpp/plugins/live2d/live2d_core.cpp` |
| vcpkg 包 | arm64：`sdl3[core,vulkan]@3.4.12`、`sdl3-ttf@3.2.2#1`、`freetype@2.14.3`；v7a：`sdl3@3.4.12`、`sdl3-ttf@3.2.2#1`（`vcpkg-manifest-install.log`） |
| 产物 | `out/android/sdk/intermediates/cxx/RelWithDebInfo/6r4e3t4y/obj/{abi}/libkrkrwgpu3.so` 与同名 `.sym`（未剥离副本）、`libSDL3.so` |
| 身份（arm64） | `libkrkrwgpu3.so` 32,226,952 B，BuildID `df3a8ae803383406fd13e723e45c3dfa733dff10`，SHA-256 `9ecc2a52…01789a`；`libSDL3.so` 12,007,296 B，SHA-256 `7108a440…9c69df` |
| 身份（v7a） | `libkrkrwgpu3.so` 20,700,364 B，BuildID `75bd0038270270ac8f9ee6fa2e2b1e92455465e1`，SHA-256 `2e966b3b…2033ee`；`libSDL3.so` 8,054,128 B，SHA-256 `296f49a5…5da3374` |
| 工具链 | NDK `28.0.13004108` `/Users/weiss/Library/Android/sdk/ndk/28.0.13004108/toolchains/llvm/prebuilt/darwin-x86_64/bin/`；CMake/Ninja `3.31.1` |

### 1.2 CMake 源清单与编译命令

- 根 `CMakeLists.txt:54` 强制 `USE_SDL3 ON CACHE ... FORCE`；`cmake_main.txt:20-22` 定义 `_KRKRWGPU3_USE_SDL3=1`；`:96-100` 直接 `find_package(SDL3)`/`SDL3_ttf` 并链接；`:139-155` 控制 `wgpu.cmake`/`rust.cmake` 与 `KR_ENABLE_RUST=1` 源属性。
- `cpp/environ/CMakeLists.txt:5-16` 列出 10 个源：`Platform.cpp`、`android/android_core.cpp`、`unix/unix_file.cpp`、`sdl3/{sdl3_dialog,sdl3_utils,EngineSession,sdl3_entry,sdl3_file,sdl3_thread,sdl3_audio}.cpp`；`:18-20` 仅在 `NOT USE_FFMPEG` 时加入 `android_video.cpp`（当前未编译）。
- `cpp/core/CMakeLists.txt:103-120` 仅在 `KR_ENABLE_VULKAN` 时加入 `render/vulkan/Presenter.cpp` 与 `sharpen.inc`；`:122-133` 在 `KR_WGPU_ACTIVE` 时加入 `render/wgpu/Output.cpp`，并给 `Output.cpp`、`TVPCompositor.cpp`、`TVPSettings.cpp`、`sdl3_entry.cpp` 追加 `KR_ENABLE_WGPU=1`/`KR_WGPU_GPU_MESH=1` 与 `rust/presenter` 头路径。
- `cpp/plugins/CMakeLists.txt` 末尾：`live2d/live2d_core.cpp` 仅 `arm64-v8a`；`wuffmpeg.cpp` 仅 `USE_FFMPEG`。
- 实际编译命令核对：两 ABI 各 296/298 个 TU 使用同一基础宏集（`_KRKRWGPU3_ANDROID=1`、`_KRKRWGPU3_EGL=1`、`_KRKRWGPU3_LIB=1`、`_KRKRWGPU3_USE_FFMPEG=1`、`_KRKRWGPU3_USE_SDL3=1`、`ANDROID` 等）；仅 arm64 的上述 4 个源多出 `KR_ENABLE_WGPU=1`、`KR_WGPU_GPU_MESH=1`。两 ABI 均无 `KR_ENABLE_RUST`、`KR_ENABLE_VULKAN`、`_KRKRWGPU3_GL`、`KR_SCENE_TRACE`。
- 链接行（`build.ninja` `LINK_LIBRARIES`）：两 ABI 均含 `libSDL3_ttf.a`、`libSDL3.so`、`libfreetype.a`；arm64 额外含 `libLive2DCubismCore.a`、`cargo/.../libkr_presenter.a`；v7a 无 Rust。链接选项含 `-Wl,--exclude-libs,libkr_presenter.a` 与 `-Wl,-z,max-page-size=16384`。
- 源文件归属：`rust/presenter` 由 `cpp/wgpu.cmake` 构建（`KR_RUST_ACTIVE` 时加 `--features scheduler`）；`rust/src` 仅当 `KR_RUST_ACTIVE` 且 `KR_WGPU_ACTIVE=OFF` 时经 `cpp/rust.cmake` 编为 `kr_runtime`。当前两者均走 `wgpu.cmake` 且不带 scheduler。

### 1.3 ELF 证据

`llvm-readelf -d` / `llvm-nm -D` 结果：

| 库 | NEEDED（按顺序） | 关键导出/导入 |
| --- | --- | --- |
| `libkrkrwgpu3.so` arm64/v7a | `libm.so`、`libandroid.so`、`libmediandk.so`、`libEGL.so`、`libGLESv3.so`、`liblog.so`、`libdl.so`（仅 arm64 顺序在 SDL3 前）、`libSDL3.so`、`libc.so` | 导入 124 个 `SDL_*`；导出 `SDL_main`、`SDL_AppInit`、`SDL_AppEvent`、`SDL_AppIterate`、`SDL_AppQuit`；JNI 导出 arm64 7 个、v7a 5 个 |
| `libSDL3.so` arm64/v7a | `libm.so`、`libOpenSLES.so`、`libdl.so`、`liblog.so`、`libandroid.so`、`libGLESv1_CM.so`、`libGLESv2.so`、`libc.so` | SONAME `libSDL3.so`；导出 1269 个 `SDL_*` 与 `JNI_OnLoad`、`SDL_EnterAppMainCallbacks`、`SDL_GetAndroidJNIEnv`；导出动态符号表不含 `Java_*`，JNI 方法经 `JNI_OnLoad`/`RegisterNatives` 注册（strings 可见 `Java_org_libsdl_app_SDLActivity_*` 与 `org/libsdl3/app/SDLActivity`） |

- 两 ABI 导入清单逐项 `diff` 为空（`/tmp/sdl_undef_arm64-v8a.txt` 与 v7a 版完全一致）。
- `TTF_*`：`llvm-nm -D` 导入/导出均为 0；`.sym` 无任何 `TTF_` 符号（仅有引擎自有 `_ZN3TJS...TTF...` 解码函数）；链接行中的 `libSDL3_ttf.a` 未被拉入成员。
- `krwg_*` 在 `libkrkrwgpu3.so` 动态符号表为 0（`--exclude-libs` 隐藏），在 `.sym` 中为本地 `t` 符号；`kr_rust_*` 在当前产物中完全不存在。
- 断言式复跑命令（仓库根执行）：

```sh
NDK=/Users/weiss/Library/Android/sdk/ndk/28.0.13004108/toolchains/llvm/prebuilt/darwin-x86_64/bin
OBJ=out/android/sdk/intermediates/cxx/RelWithDebInfo/6r4e3t4y/obj
for abi in arm64-v8a armeabi-v7a; do
  $NDK/llvm-readelf -d $OBJ/$abi/libkrkrwgpu3.so | grep -E 'NEEDED|SONAME'
  $NDK/llvm-nm -D $OBJ/$abi/libkrkrwgpu3.so | grep ' U SDL_' | wc -l     # 124
  $NDK/llvm-nm -D $OBJ/$abi/libkrkrwgpu3.so | grep -E ' [TDBR] (SDL_|TTF_)'
  $NDK/llvm-nm -D $OBJ/$abi/libkrkrwgpu3.so | grep -E ' T (Java_|JNI_OnLoad)'
done
shasum -a 256 $OBJ/arm64-v8a/libkrkrwgpu3.so $OBJ/arm64-v8a/libSDL3.so \
  $OBJ/armeabi-v7a/libkrkrwgpu3.so $OBJ/armeabi-v7a/libSDL3.so
```

```sh
# 编译集合、宏与链接库复核
python3 - <<'EOF'
import json, collections
for abi in ("arm64-v8a", "armeabi-v7a"):
    p = f"out/android/RelWithDebInfo/6r4e3t4y/{abi}/compile_commands.json"
    d = json.load(open(p))
    g = collections.defaultdict(list)
    for e in d:
        defs = tuple(sorted(x for x in e["command"].split() if x.startswith("-D")))
        g[defs].append(e["file"].split("krkrwgpu3-android/")[-1])
    print(abi, len(d), [(len(v), k) for k, v in g.items()])
EOF
grep -n -A4 '^build .*libkrkrwgpu3.so:' out/android/RelWithDebInfo/6r4e3t4y/arm64-v8a/build.ninja | grep LINK_LIBRARIES
grep -n -A4 '^build .*libkrkrwgpu3.so:' out/android/RelWithDebInfo/6r4e3t4y/armeabi-v7a/build.ninja | grep LINK_LIBRARIES
```

### 1.4 124 个导入 SDL 符号分类

| 类别 | 数量 | 符号（去 `@SDL3_0.0.0`） | 主要定义/使用文件 |
| --- | ---: | --- | --- |
| 会话/主循环/事件/IME | 6 | `SDL_EnterAppMainCallbacks`、`SDL_PollEvent`、`SDL_PumpEvents`、`SDL_HasEvent`、`SDL_StartTextInput`、`SDL_StopTextInput` | `EngineSession.cpp`、`sdl3_entry.cpp` |
| GL 窗口上下文 | 8 | `SDL_GL_CreateContext`、`DestroyContext`、`GetCurrentContext`、`GetProcAddress`、`MakeCurrent`、`SetAttribute`、`SetSwapInterval`、`SwapWindow` | `sdl3_entry.cpp` |
| 窗口/显示/驱动枚举 | 16 | `SDL_CreateWindowWithProperties`、`DestroyWindow`、`GetWindowSize`、`GetWindowSizeInPixels`、`GetWindowPosition`、`GetWindowTitle`、`SetWindowTitle`、`SetWindowSize`、`SetWindowFullscreen`、`ShowWindow`、`HideWindow`、`GetPrimaryDisplay`、`GetCurrentDisplayMode`、`GetDisplayUsableBounds`、`GetNumRenderDrivers`、`GetRenderDriver` | `sdl3_entry.cpp`、`sdl3_utils.cpp`、`TVPSettings.cpp`（间接） |
| 软件渲染器/纹理/属性 | 17 | `SDL_CreateRenderer`、`DestroyRenderer`、`GetRendererName`、`SetRenderVSync`、`RenderClear`、`RenderPresent`、`RenderTexture`、`SetRenderDrawColor`、`CreateTexture`、`DestroyTexture`、`UpdateTexture`、`SetTextureBlendMode`、`ComposeCustomBlendMode`、`CreateProperties`、`DestroyProperties`、`SetNumberProperty`、`SetStringProperty` | `sdl3_entry.cpp` |
| 音频 | 17 | `SDL_OpenAudioDevice`、`CloseAudioDevice`、`CreateAudioStream`、`DestroyAudioStream`、`BindAudioStream`、`UnbindAudioStream`、`PutAudioStreamData`、`ClearAudioStream`、`PauseAudioStreamDevice`、`ResumeAudioStreamDevice`、`GetAudioStreamQueued`、`GetAudioStreamGain`、`SetAudioStreamGain`、`GetAudioPlaybackDevices`、`GetAudioDeviceName`、`InitSubSystem`、`QuitSubSystem` | `sdl3_audio.cpp`、`sdl3_entry.cpp` |
| 线程/同步/时间 | 18 | `SDL_CreateThreadRuntime`、`WaitThread`、`GetThreadID`、`GetCurrentThreadID`、`CreateMutex`、`DestroyMutex`、`LockMutex`、`UnlockMutex`、`CreateCondition`、`DestroyCondition`、`WaitCondition`、`WaitConditionTimeout`、`SignalCondition`、`BroadcastCondition`、`LockSpinlock`、`UnlockSpinlock`、`Delay`、`GetTicks` | `sdl3_thread.cpp`、`sdl3_entry.cpp`、`sdl3_utils.cpp` |
| 文件/目录/IO | 16 | `SDL_IOFromFile`、`CloseIO`、`ReadIO`、`WriteIO`、`SeekIO`、`FlushIO`、`GetIOSize`、`GetIOStatus`、`GetPathInfo`、`EnumerateDirectory`、`CreateDirectory`、`RemovePath`、`RenamePath`、`GetCurrentDirectory`、`getenv`、`free` | `sdl3_file.cpp`、`sdl3_utils.cpp` |
| 对话框 | 3 | `SDL_ShowMessageBox`、`ShowOpenFolderDialog`、`ShowSaveFileDialog` | `sdl3_dialog.cpp` |
| 初始化/退出 | 2 | `SDL_Init`、`SDL_Quit` | `sdl3_entry.cpp` |
| 日志/错误 | 6 | `SDL_Log`、`LogError`、`LogWarn`、`LogMessageV`、`GetError`、`SetError` | 多处 |
| CPU/平台/语言/URL | 14 | `SDL_HasMMX/SSE/SSE2/SSE3/SSE41/SSE42/AVX/AVX2/NEON`、`GetNumLogicalCPUCores`、`GetSystemRAM`、`GetPlatform`、`GetPreferredLocales`、`OpenURL` | `Platform.cpp`、`sdl3_utils.cpp` |
| Android JNI | 1 | `SDL_GetAndroidJNIEnv` | `android_core.cpp:121,232` |

## 2. SDL 入口总表（原生侧）

调用类型口径：**直接**＝源码直接调用 SDL API/回调；**传递**＝经现有封装/头文件间接到 SDL；**条件**＝受宏控制且需注明当前是否生效。线程口径：**SDLThread**＝SDL 主回调线程（`Session.owner`，`EngineSession.cpp:172` 记录）；另有 UI 线程、工作线程、音频线程。

### 2.1 会话、事件与主循环

| 入口组 | 文件:行号（代表） | 调用类型与线程 | 替代接口 | 相关测试 | 负责阶段与理由 |
| --- | --- | --- | --- | --- | --- |
| **A1** SDL 主回调与入口符号（`SDL_main/SDL_AppInit/SDL_AppEvent/SDL_AppIterate/SDL_AppQuit`、`SDL_EnterAppMainCallbacks`） | `sdl3_entry.cpp:1-6`（`SDL_MAIN_NOIMPL/USE_CALLBACKS` 与包含）、`:112-308` `StartEngine`、`:466-560` `HandleEngineEvent`、`:562-841` `TickEngine`、`:849-890` `DestroyEngine`、`:843-847` 未用 `SDL_Fail`；`EngineSession.cpp:1-5`、`:168-175`、`:177-225`、`:227-230`、`:232-243`、`:42-52` `Finish`、`:123-143` `Drain`；`RustBridge.h:9-18`；`rust/src/lib.rs:4-61` | 直接调用＋导出符号（`libSDL3` 经 `SDL_main`/`SDL_EnterAppMainCallbacks` 进入）；`KR_ENABLE_RUST` 分支为条件（当前 OFF）；入口回调由 SDL 主循环在 SDLThread 调用；`SDL_AppEvent` 非 owner 调用入队（`EngineSession.cpp:186-223`），实际回调线程「待确认」 | S1：`cpp/environ/common` 拟新增会话/输入协议、平台结果枚举；保留 `EngineSession.h` 仅作 SDL 适配器；`PlatformView.h` `TVPDrawSceneOnce`；S2/S3 迁入 Rust 会话/调度 | `tests/session/session_contract.cpp:55-62`（直接调用 SDL_App*）；`tests/render/rust_contract.cpp`；`tests/session/*.py` 退出/重入 | **S1**（剥离 `SDL_AppResult`/`SDL_Event` 公共边界，拆窗口/启动/推进/呈现/销毁）；**S2**（`EngineSession.cpp:21-145` 会话状态/队列迁 Rust）；**S3**（`TickEngine` 决策/重试/唤醒） |
| **A2** 事件与生命周期分发（RESIZE/BACKGROUND/FOREGROUND/QUIT/KEY/TEXT/FINGER） | `EngineSession.cpp:181-222`（`TERMINATING`、非 owner 队列、生命周期直通）；`sdl3_entry.cpp:310-464` 触摸状态机、`:466-560` 事件 switch、`:342/363` `SDL_GetTicks`、`:513` `SDL_GetWindowPosition`、`:557-558` 每次事件请求呈现 | 直接回调内处理；SDLThread；跨线程事件经 `Session::pending`（`EngineSession.cpp:20-25,204-219`）转交 owner；`SDL_GetTicks`/窗口尺寸在事件中使用 | S1 事件协议（单调时间、坐标空间、文本副本）；`eventCallbackFun.h` `KRKR_Trig_*`；`OutputSnapshot.h` 坐标映射；S4 原生输入通道 | `tests/session/session_contract.cpp`；`tests/session/touch.py`、`check.py`、`dialogs.py`、`wgpu.py`；`tests/wgpu/src/lib.rs` 触摸探针 | **S1**（平台无关输入/生命周期事件）；**S3**（request/唤醒）；**S4**（Android 输入与生命周期改由原生宿主交付，停用 SDL 输入通道） |
| **A3** 模态/嵌套泵与取消检查 | `MainWindowLayer.cpp:380-404` `ShowWindowAsModal` → `:391` `TVPDrawSceneOnce(30)`；`sdl3_entry.cpp:917-945`（`SDL_AppIterate`、`SDL_PollEvent`、`SDL_AppEvent`）；`EngineSession.cpp:160-166` `CancelDialogWait`（`SDL_PumpEvents`/`SDL_HasEvent`）；`SessionWait.h:53-69` 20 ms 轮询 | 直接嵌套调用（在 SDLThread 回调栈内同步重入）；SDLThread；`TVPDrawSceneOnce` 仅 modal 路径调用 | S1/S3：单一 `pump_once`/`advance` 决策与平台 poll/wait/wake；`SessionWait` 与 `OutputSnapshot` 可复用逻辑移入公共层（方案 S1）；保留同步重入语义 | `tests/session/session_contract.cpp:40-53`（`TVPBreathe` 批次）；`tests/session/dialogs.py`、`check.py`（两层菜单脚本在 host `Probe`） | **S1/S3**；理由：当前模态等待直接驱动 SDL 迭代/事件，必须与主循环统一决策，否则重入/停止竞态 |
| **D3** 进程退出 `_exit` 特例（非 SDL API，属 SDL 退出链） | `Platform.cpp:14-25`（清理后 `_exit(code)`）；调用者 `TVPApplication.cpp:190,199`、`TVPSystem.cpp:1438`；`EngineSession.cpp:232-243` `SDL_AppQuit`→`Finish`→`DestroyEngine`；`sdl3_entry.cpp:849-890` | 直接系统调用；SDLThread；`TVPExitApplication` 不返回 | S1 追踪调用者是否依赖不返回语义；S2–S4 将正常结束转为宿主可观察终态（`Platform.cpp:20-24` 注释记录 `exit()` 与 Android 线程析构竞态）；不得直接改 return/exit | `tests/session/check.py`、`Dialogs.py`、`startup.py` 断言 `KRKRWGPU3 quit successfully!`；`session_contract` 早退 | **S1**（行为冻结/追踪）；**S2–S4**（终态上报）；旧独立进程兜底 |

### 2.2 窗口、呈现与 wgpu 输出

| 入口组 | 文件:行号（代表） | 调用类型与线程 | 替代接口 | 相关测试 | 负责阶段与理由 |
| --- | --- | --- | --- | --- | --- |
| **B1** 视频子系统与窗口（`SDL_Init` 的 VIDEO 与 AUDIO 子系统、Properties、Window、标题/尺寸/全屏/显示信息） | `sdl3_entry.cpp:139-143` `SDL_Init`、`:145-147` 初始化后 `TVPSelectRenderer`、`:150-207` Properties 与 `CreateWindowWithProperties`、`:289` `HideWindow`、`:304` `ShowWindow`、`:892-915` 标题/尺寸/全屏、`:56-60` `QuerySize`、`:889` `SDL_Quit`；`sdl3_utils.cpp:35-87` `tTVPScreen` 显示查询；调用者 `MainWindowLayer.cpp:184,430,447,476,493`、`TVPApplication.cpp:41,134`、`tjsNativeSystem.cpp:760,770,778-828`、`windowEx.cpp:1089-1116` | 直接；SDLThread；`TVPSelectRenderer` 依赖 `SDL_INIT_VIDEO` 后的驱动枚举（`TVPSettings.cpp:184,196-228`）；`SDL_GetWindowSize` 也在 `QuerySize`/触摸中使用 | S4 原生宿主窗口（复用 `OutputLayer` 子图层、显式 JavaVM/AssetManager）；S5a 显示信息/语言；S7 软件窗口；`PlatformView.h` 既有窗口契约；`Platform.h` `tTVPScreen` | `tests/render/renderer_contract.cpp`、`tests/render/baseline.py`；`tests/session/check.py`、`resume.py`、`wgpu.py`；`tests/wgpu` 启动回退 | **S4**（窗口与生命周期）；**S5a**（显示/尺寸信息）；**S7**（软件上屏窗口）；理由：窗口创建/全屏/标题是宿主角色的核心 |
| **B2** GL/EGL 上下文与交换 | `sdl3_entry.cpp:241-281`（`SDL_GL_SetAttribute/CreateContext/MakeCurrent/GetProcAddress/SetSwapInterval`）、`:582-584` 与 `:623-624` 上下文变化检测、`:710-757` GL 呈现循环、`:870-877` 销毁；条件：`:8-12,243-262` `_KRKRWGPU3_GL` 分支**未生效**，实际走 `#else` GLES 分支（`:249-252`） | 直接；SDLThread；条件编译 `_KRKRWGPU3_GL` 未定义，GLES 路径当前有效 | S4 原生 EGL 窗口/上下文（保留 `glad`、`gladLoadEGLLoader`）；S7 软件回退路径（`sdl3_entry.cpp:223-239` 重建窗口）；S8 移除 SDL_GL/SDL_Window；`PlatformView.h` | `tests/render/faults.cpp:18-32` 包装 `SDL_GL_MakeCurrent/SwapWindow/GetCurrentContext`；`tests/render/README.md` 组 4/6/7/8；`tests/session/check.py`；`tests/wgpu/README.md` 回退 | **S4**（宿主窗口+GL 上下文）；**S8**（无 SDL 构建需移除全部 `SDL_GL_*`）；理由：GL 上下文属于窗口驱动，非独立服务 |
| **B3** 软件渲染器/纹理桥与驱动枚举 | `sdl3_entry.cpp:209-239` `initSoftwareRenderer`/`fallbackToSoftware`、`:282-286`、`:758-819` 软件呈现（`SetRenderDrawColor/RenderClear/RenderTexture` 经 `TVPRenderOnce`、`RenderPresent`）、`:1097-1114` `TVPListAllRenderBackend`（`GetNumRenderDrivers/GetRenderDriver`，仅 `KR_ENABLE_VULKAN` 下由 `TVPSettings.cpp:200` 调用）、`:1116-1156` `TVPCreate/Update/Destroy/RenderTextureBackend`；`TVPCompositor.cpp:428,739-767` 经 `PlatformView.h` 调用上述封装；注释仅 `TVPCompositor.cpp:41,775`、`TVPCompositor.h:256` | 直接（`sdl3_entry`）＋传递依赖（`TVPCompositor.cpp` 通过 `PlatformView.h` 的 `TVPCreateTextureBackend` 等回调进入 SDL 纹理）；SDLThread | S7 分离 CPU 图层合成与上屏（Android 独占软件窗口加锁/stride/黑边/解锁，失败保持锁配对）；`PlatformView.h` `TVPSprite`/`WindowTextureLoan` 保留；`TVPCompositor` 的 PrePresent→BeginFrame→Underlay→窗口→Overlay→EndFrame 与 `TVPRequestPresent/TVPConsumePresentRequest` 契约不变；S8 去 SDL | `tests/render/renderer_contract.cpp`、`mesh_contract.cpp`、`stage_contract.c`；`tests/render/faults.cpp:20` 包装 `SDL_RenderPresent`；`tests/session/output_contract.cpp`（`WindowTextureLoan`）；`tests/render/baseline.py` | **S7**；理由：软件纹理与 Present 全在 SDL_Renderer 上，需独立原生软件输出；`SDL_GetNumRenderDrivers/GetRenderDriver` 属 S7/S8 清理 |
| **B4** Vulkan/SDL_GPU 对照呈现（条件未编译） | `cpp/core/render/vulkan/Presenter.cpp:2,8-147`（`SDL_CreateRenderer("gpu")`、`SDL_GetGPURendererDevice`、`SDL_CreateGPUShader/GPURenderState`、`SDL_RenderReadPixels` 等）；`Presenter.h:2-11`；`sdl3_entry.cpp:182-201,604-614,678-708,865-866`；`cpp/core/CMakeLists.txt:103-120`；`CMakeLists.txt:66-79` | 条件编译 `KR_ENABLE_VULKAN`（当前 OFF，文件不在 `compile_commands.json`）；但 `CMakeLists.txt:77-79` 在 `KR_WGPU_ACTIVE` 时仍追加 `VCPKG_MANIFEST_FEATURES vulkan` → arm64 安装 `sdl3[core,vulkan]`；SDLThread | S8 将 `vulkan` feature 限定到旧对照配置，移除 SDL_GPU 与 SDL Vulkan feature 绑定；实验包与测试脚本按主方案保留独立对照；wgpu 的 Vulkan 由 Rust `wgpu` feature 提供，与 SDL Vulkan 无关 | `tests/render/renderer_contract.cpp`（`KR_CONTRACT_VULKAN` 分支当前未启用）；`tests/render/faults.cpp:6-12`（`RENDER_FAULT=7` 包装 `SDL_CreateRenderer`/`SDL_GPU_RENDERER`）；旧 `tests/session/README.md` 记录 SDL_GPU 实验 | **S8**（构建/依赖清理）；不纳入 S1–S7 主路径迁移；理由：当前 SDK 不编译该分支，但它使 arm64 vcpkg 携带 SDL Vulkan |
| **B5** wgpu 输出桥（JNI + `krwg` v2，寄生 SDL 宿主/线程） | `cpp/core/render/wgpu/Output.cpp:13-40` `Window`（`JavaVM`/`ANativeWindow`/`Surface` 析构 `:24-38`）、`:68-88` `Java_org_tvp_wgpu_EngineOutput_offer`、`:90-95` `withdraw`、`:98-101` `HasDisplayedSurface`、`:103-114` `Close`、`:116-165` `Prepare`（startup 等 2 秒、`krwg_surface_open`）、`:166-186` `Present` 及纹理/目标/网格封装；`Output.h`；`rust/presenter/krwg.h`；`sdl3_entry.cpp:20-22`、`:64-67`、`:163-181`（`SDL_WINDOW_VULKAN` 创建+`wg::Prepare(true)`，失败回退 software）、`:641-677` wgpu 呈现、`:867-869` `wg::Close`；`EngineOutput.java:8-19`、`OutputLayer.java:17-64`；`KRKRActivity.java:52-56` | `Output.cpp` 本身无 SDL 调用；**传递依赖**：由 SDL 窗口/事件循环/SDLThread 驱动，`sdl3_entry` 中 wgpu 分支直接使用 `SDL_GetTicks/Delay/Log` 与 SDL 窗口；JNI 直接导出；UI 线程调用 `offer/withdraw`，SDLThread 调用 `Prepare/Present` | 复用 `OutputLayer` 子图层策略（S4 独立宿主），保留 `krwg` v2 设备/Surface 分离与 CPU 副本；S8 去除 SDL 窗口/事件后仍需默认 arm64 wgpu 输出；S1/S3 接入新呈现契约 | `tests/wgpu`（R5 SDL 宿主探针）、`tests/native`（R6A.2 无 SDL 探针，`check.py:61` 断言进程 maps 无 libsdl）、`tests/session/wgpu.py`、`tests/render/contracts.cmake`（`KR_TEST_WGPU_RETRY`）、`tests/render/wgpu_failure.cpp`、`tests/render/renderer_contract.cpp` | **S4**（宿主/线程/JNI 契约）；**S8**（从 SDL 窗口解绑并纳入无 SDL 构建）；理由：呈现器已 SDL-free，剩余依赖在宿主与 `sdl3_entry` 的 SDL 窗口驱动 |

### 2.3 平台服务：线程、时间/工具、文件、UI、音频

| 入口组 | 文件:行号（代表） | 调用类型与线程 | 替代接口 | 相关测试 | 负责阶段与理由 |
| --- | --- | --- | --- | --- | --- |
| **C1** 线程/互斥/条件/自旋锁/延迟 | `sdl3_thread.cpp:27-145` `tTVPThread`（`CreateMutex/CreateCondition/CreateThread` `:39-52`、`WaitThread` `:81,127`、`Sleep` `:88-94`、`ThreadID` `:100`）、`:148-195` `tTVPThreadEvent`、`:250-258` `TVPGetCurrentThreadID/TVPSleepFor`、`:263-303` `tTJSCriticalSection`、`:364-386` `tTVPCondition`、`:391-402` `tTJSSpinLock` | 直接；横跨所有线程（创建图像加载/音频解码/视频/绘制工作线程；引擎线程等待）；`PlatformThread.h`/`PlatformMutex.h` 为既有抽象接口 | S5b：用标准线程/平台实现替换（复用既有头文件契约）；保持递归锁、超时、线程标识、自等待、join 语义；S4 宿主负责创建唯一引擎线程 | 现有 `tests/session/session_contract.cpp` 仅用 `std::thread` 测 `SessionWait`；`sdl3_thread` 无专门契约测试（待补 S5b）；`WaveDecodeThread.cpp:105`、`VideoPlayerAudio.cpp:657`、`MainWindowLayer.cpp:402` 调用 `TVPSleepFor` | **S5b**；理由：纯线程/同步服务，与 SDL 解耦独立 |
| **C2** 时间/CPU/日志/平台/语言/URL | `sdl3_utils.cpp:89-138`（`LogMessageV`、`GetPlatform`、`GetPreferredLocales`、`OpenURL`、`GetTicks`）；`Platform.cpp:148-208`（`SDL_Has*` 检测）、`:215-225` `GetProcessorNum`；`sdl3_entry.cpp:83-106,574-578,659-663,684-687,736,794,797-818`（GetTicks/Delay/Log）；`EngineSession.cpp:72-73`；`sdl3_audio.cpp:106,116,249`；`sdl3_dialog.cpp:89-93`；`Platform.h:65-66` 将 `TVPGetRoughTickCount` 暴露为 `TVPGetTickCount` | 直接；任意线程（日志/计时器/CPU 查询）；调度节拍在 SDLThread；`TVPGetRoughTickCount` 被 `TVPTimer`、`TVPStorage`、`TransIntf`、`VideoReferenceClock`、`tjsNative*`、`MainWindowLayer` 等大量调用 | S5a：单调时钟、延迟、日志、CPU 信息、语言、显示信息、URL；`Platform.h` 签名保留；S3 在 Rust 调度器内使用时序/唤醒时钟；`TVPGetProcessorNum` 可改 `/proc` 或 `std::thread` | 日志断言见 `tests/session/check.py:58,105`、`startup.py:23`、`dialogs.py:16`；时序见 `tests/session/resume.py`、`tests/render/frame_intervals.py`；无专门单测（待补 S5a） | **S5a**（时间/日志/CPU/语言/URL）、**S3**（调度 `SDL_Delay/GetTicks` 语义）；理由：服务粒度小、可独立验证 |
| **C3** 文件/目录/IOStream/路径 | `sdl3_file.cpp:27-37`（`SDL_IOFromFile/WriteIO/CloseIO`）、`:74-145` 递归删除（`EnumerateDirectory/GetPathInfo/RemovePath`）、`:152-227` 列表/文件信息回调、`:229-433` `tTVPLocalFileStream`（`IOFromFile` `:260,301,307`，`SeekIO` `:362-385`，`Read/Write/Flush/SetEndOfStorage/GetSize` `:387-430`，EOF `:553`，`CloseIO` 多处）、`:434-621` 目录操作（`GetCurrentDirectory`、`getenv/free` `:442,479`、`CreateDirectory` `:620`）；`sdl3_utils.cpp:15-33` `TVP_stat`（`GetPathInfo`）；`unix_file.cpp` 仅 `:64` 注释提及 SDL，无 SDL 调用 | 直接；引擎及工作线程（存储/图像加载/音频/视频）；阻塞 IO | S5c：复用 `PlatformFile.h` 与 `unix_file.cpp` POSIX 适配，区分原生文件与 APK 资源（`android_core.cpp:32-44` `AAssetManager`），保留 TVP 存储名规范；S8 去 SDL IO | 现有 `tests/session` 使用 `-savedir`/fixture（`Probe.java`、`check.py`）；`TVPStorage.cpp:1527` 文件选择；无文件契约单测（待补 S5c） | **S5c**；理由：`sdl3_file.cpp` 621 行整文件可替换为已有 Unix/AAsset 适配 |
| **C4** 消息框/文件选择对话框 | `sdl3_dialog.cpp:14-95`（`TVPShowSimpleMessageBox`，`SDL_ShowMessageBox` `:87`）、`:97-124` `SelectPath`（`SDL_ShowSaveFileDialog` `:114`、`ShowOpenFolderDialog` `:117`、`FileSelected` 回调 `:101-104`、`SDL_GetTicks` 300 s 超时 `:119-121`）、`:126-143` 选择器入口；调用者 `Platform.h` 声明、`TVPApplication.cpp:71,188`、`TVPScript.cpp:1363,1665,1682`、`RenderManager.cpp:2495`、`TransIntf.cpp:346`、`TVPArchive.cpp:388`、`TVPFont.cpp:208`、`tjsNativeSystem.cpp:471,483,490`、`TVPStorage.cpp:1527`、`fstat.cpp:761` | 直接；调用者在 SDLThread/错误路径；实际对话框由 SDL Java 胶水在 Java UI 线程展示；`FileSelected` 回调线程「待确认」；`CancelDialogWait` 在等待循环中调用 SDL 事件泵 | S5d：统一 UI 请求编号/取消/销毁只完成一次；用原生宿主 UI 请求替换 SDL 消息框/文件选择；`SessionWait` 复用；`Platform.h` 公开签名保持；S4 宿主 UI 生命周期 | `tests/session/dialogs.py`、`check.py`（输入/消息/销毁）、`tests/session/DialogResultTest.java`；`tests/render/README.md`；S5d 需新增取消/旋转/销毁用例 | **S5d**；理由：对话框/文件选择是 SDL Java 胶水与阻塞等待的集中点 |
| **C5** 输入框/菜单（C++ 侧 JNI UI） | `android_core.cpp:116-181` `TVPShowSimpleInputBox`（`SDL_GetAndroidJNIEnv` `:121`、`FindClass("KRKRCall")` `:124`、`ShowInputBox` `:131-151`、`WaitInputResult` `:159-165`、`GetInputResult` `:168-177`）；`:219-309` `TVPInvokeMenu`（`:232` env、`:237-268` 构建 `MenuItemData`/`MenuItemType`、`:271-288` `showMenuRequest`/回退 `showDynamicMenu`、`:292-297` 异常清理、`:301` `SessionWait::Wait(CancelDialogWait)`）；调用者 `tjsNativeSystem.cpp:96`、`sdl3_entry.cpp:366,514`（三指/F1） | 直接 JNI＋`SDL_GetAndroidJNIEnv`；SDLThread 发起并阻塞等待（20 ms 轮询）；Java UI 线程经 JNI 回调完成 `SessionWait`（`android_core.cpp:201-217`）；JNIEnv 跨线程获取语义「待确认」 | S5d/S4：请求编号 UI 协议（输入框/菜单/取消/销毁一次完成）；`SessionWait`、`eventCallbackFun.h`；Java 契约 `KRKRCall.java:37,85,96,105-170` 由原生宿主替代；S4 显式 JavaVM/线程附加 | `tests/session/dialogs.py`、`check.py`（`submenu` 脚本见 `Probe.java`）、`tests/session/DialogResultTest.java` | **S5d**（UI 请求与 JNIEnv 清理）；**S4**（宿主线程/生命周期）；理由：依赖 SDL 提供的 JNIEnv 与 SDL 事件泵取消 |
| **C6** 音频输出 | `sdl3_audio.cpp:14-232` `tTVPSoundBufferSDL`（格式映射 `:85-99`、`SDL_OpenAudioDevice` `:111`、`CreateAudioStream` `:113`、`Bind/AudioStream` `:120`、析构 `:124-136`、`Resume/Pause` `:143/150`、`Clear` `:163`、增益 `:170,175`、`PutAudioStreamData` `:194`、`GetAudioStreamQueued` `:37,217`）、`:235-257` `TVPInitDirectSound`（`InitSubSystem(AUDIO)` `:240`、`GetAudioPlaybackDevices/GetAudioDeviceName` `:243-250`、`QuitSubSystem` `:254`）、`:263-271` `TVPCreateSoundBuffer`；`sdl3_entry.cpp:139` `SDL_INIT_AUDIO`、`:889` `SDL_Quit`；`PlatformAudio.h` `iTVPSoundBuffer` | 直接；应用侧调用在引擎/音频管理线程（`_buffer_mtx` 保护）；SDL 内部设备回调线程由 SDL 管理（未传应用回调）；`SDL_Quit` 在退出路径 | S6：按 `PlatformAudio.h` 定义格式/队列/延迟语义，评估 CPAL（备选 Oboe/AAudio/miniaudio）；回调使用预分配缓冲与欠载计数，先停新数据再退场释放；`TVPInitDirectSound` 初始化枚举替换；S8 去 SDL 音频 | 现有测试未覆盖真实音频输出（`tests/session` 仅日志/脚本）；S6 需补 BGM/语音/音效、暂停/恢复/跳转/耳机/焦点/视频同步/退出与延迟欠载对照 | **S6**；理由：独立服务，可整体替换 `sdl3_audio.cpp` |

### 2.4 Android JNI/宿主与 Java 胶水入口（C++ 侧视角）

| 入口组 | 文件:行号（代表） | 调用类型与线程 | 替代接口 | 相关测试 | 负责阶段与理由 |
| --- | --- | --- | --- | --- | --- |
| **D1** `SDL_GetAndroidJNIEnv` 与 AssetManager | `android_core.cpp:3-23`（含 `sdl3/EngineSession.h`、`SDL3/SDL_system.h`/`SDL3/SDL_events.h`；`#else` 的 SDL2 头/宏 `:16-23` 为未生效兼容分支）、`:27-31` `Java_org_tvp_krkrwgpu3_KRKRActivity_setNativeAssetManager`、`:32-44` `GetResourceStream`（`AAssetManager_open`）、`:121,232` 两处 `SDL_GetAndroidJNIEnv()`；Java 侧获取见 `KRKRActivity.java:23-24`（先 `SDL3` 后 `krkrwgpu3`）、`:50` | 直接调用 SDL Android API＋JNI 导出；`setNativeAssetManager` 在 Java UI 线程；`SDL_GetAndroidJNIEnv` 在 SDLThread（输入框/菜单路径）调用；`GetResourceStream` 在资源加载调用线程 | S4：原生宿主显式注册 `JavaVM`、全局引用、AssetManager 与类加载，每线程自取/自脱离 JNIEnv；S5d：清理残余 `SDL_GetAndroidJNIEnv`；`PlatformFile.h` 的资源流契约保留；方案拟新增 `cpp/environ/common` 宿主请求协议 | `tests/session/host/src/main/java/org/tvp/sessiontest/Probe.java`、`tests/session/check.py`、`tests/session/wgpu.py`；`tests/wgpu/host/.../Probe.java`（继承 `SDLActivity`） | **S4**（宿主与 JNIEnv）；**S5d**（残余清除）；理由：`SDL_GetAndroidJNIEnv` 直接绑定 SDL3 Android glue |
| **D2** SDL Java 胶水对内核的入口（`SDL_main` 调用链） | `SDLActivity.java:255-262` `main()` → `nativeRunMain(library,function,arguments)`、`:283-286` `getMainFunction()` 返回 `"SDL_main"`、`:887-889` 启动 `Thread(new SDLMain(),"SDLThread")`、`:1079-1124` native 声明；内核导出 `SDL_main`/`SDL_App*`（`EngineSession.cpp:168-243`、`sdl3_entry.cpp:1-6`）；`libSDL3.so` 导出 `JNI_OnLoad`、`SDL_EnterAppMainCallbacks`、`SDL_GetAndroidJNIEnv`；`consumer-rules.pro:17-19` keep `org.libsdl3.app.**` | 传递依赖：Java glue → `libSDL3.so` → 内核 `SDL_main` → `SDL_EnterAppMainCallbacks` → `SDL_AppInit/Event/Iterate/Quit`；SDLThread；Java UI 线程通过 `libSDL3.so` 的 native 方法与内核事件交互（完整表见 Java 侧文档） | S4：新增本仓库专用 Activity/原生入口，独立 Java 源集、Manifest、JNI 与混淆规则；自管 JavaVM/引用/请求编号；停用 SDLActivity/SDLThread；S8：从源码清单/打包/规则中移除旧 glue；保留 `script/package-tyn.sh:38,49,54` 的旧双库身份校验供兼容包使用 | `tests/session`（当前宿主继承 `KRKRActivity`）、`tests/render/tyn/java/RenderTest.java`、`tests/wgpu` 宿主；S4 出口需新宿主脚本与混淆包回归 | **S4**（宿主替换）；**S8**（胶水/规则/打包清理）；理由：入口由 SDL Java 胶水发起，无法在保留 glue 时宣称无 SDL |

## 3. 条件编译与残留

### 3.1 编译宏盘点

| 宏/选项 | 定义位置与条件 | 当前构建（arm64 / v7a） | 影响的 SDL 文件/分支 | 备注 |
| --- | --- | --- | --- | --- |
| `USE_SDL3` | `CMakeLists.txt:54` `FORCE ON`；`cmake_main.txt:20-22` → `_KRKRWGPU3_USE_SDL3=1` | 两者均 ON | `android_core.cpp:13-23` 选 SDL3 头；`#else` SDL2 兼容分支不生效 | S8 首要移除项 |
| `_KRKRWGPU3_ANDROID=1`、`_KRKRWGPU3_EGL=1`、`_KRKRWGPU3_LIB=1` | `CMakeLists.txt:89-93` `add_definitions` | 两者均定义 | 多文件平台分支；`_KRKRWGPU3_EGL` 与 GLES 路径相关 | 保留，无 SDL 语义 |
| `_KRKRWGPU3_GL` | 全仓 CMake 无定义（grep 无结果） | 两者均**未定义** | `sdl3_entry.cpp:8-12,243-262` 走 GLES `#else`；`TVPCompositor.cpp:19,124,1224,1342,1931`、`RenderManager.cpp:15,5225` 的桌面/GL3.3 分支不生效 | 死分支待清理（S8） |
| `KR_ENABLE_WGPU` | 根 option 默认 OFF；SDK `build.gradle:20` 传 ON；`CMakeLists.txt:69-75` 仅 arm64 置 `KR_WGPU_ACTIVE`；`cpp/core/CMakeLists.txt:122-133` 给 4 个源追加 `-DKR_ENABLE_WGPU=1` | arm64：4 个源定义；v7a：未定义 | `sdl3_entry.cpp:20-22,64-67,163-181,641-677,867-869`；`TVPSettings.cpp:231-252`；`Output.cpp` 仅 arm64 编译 | v7a CMakeCache 仍显示 `KR_ENABLE_WGPU=ON` 但未激活，记录组合时须写“有效值” |
| `KR_WGPU_GPU_MESH` | 根 option 默认 ON；同 4 源追加 `-DKR_WGPU_GPU_MESH=1`（`core/CMakeLists.txt:128-130`） | arm64 定义；v7a 无 | `cpp/core/render/wgpu/Backend.inc:16,126,145,219,238` | 与 SDL 无关，wgpu 内部路径 |
| `KR_ENABLE_RUST` | 根 option 默认 OFF；仅 `arm64` 且开启时 `KR_RUST_ACTIVE=ON`；`cmake_main.txt:145-155` 追加源属性 `KR_ENABLE_RUST=1`（`EngineSession.cpp`、`sdl3_entry.cpp`） | 两者均 OFF（`compile_commands` 无该宏） | `EngineSession.cpp:81-103` `kr_rust_dispatch` 分支；`sdl3_entry.cpp:39-47,118-126` 探针 | 当前产物无 `kr_rust_*`；开启且 wgpu 激活时由 `wgpu.cmake:5-8` 以 `--features scheduler` 合入 `libkr_presenter.a` |
| `KR_ENABLE_VULKAN` | 根 option 默认 OFF；`core/CMakeLists.txt:103-120` 仅在开启时编 `Presenter.cpp` 并定义 `KR_ENABLE_VULKAN=1`（3 源） | 两者均 OFF | `sdl3_entry.cpp:33-37,182-201,472-477,604-614,678-708,865-866`；`TVPSettings.cpp:198-228`；`TVPCompositor.cpp` 条件分支持 `Presenter` | 但 `vcpkg.json:24-27` 的 `vulkan` feature 在 `KR_WGPU_ACTIVE` 时仍被追加（`CMakeLists.txt:77-79`） |
| `USE_FFMPEG` / `_KRKRWGPU3_USE_FFMPEG` | option 默认 ON；`cmake_main.txt:16-19` 追加源与宏 | 两者 ON | FFmpeg 源参与；`android_video.cpp` 仅 OFF 编译（当前未编译） | 与 SDL 无直接关系 |
| `SDL_MAIN_USE_CALLBACKS` / `SDL_MAIN_NOIMPL` | 源码定义：`EngineSession.cpp:1`、`sdl3_entry.cpp:1-2`；测试 `session_contract.cpp:1-2` | 有效 | 使 `SDL_main.h` 生成回调式 `SDL_main` 并调用 `SDL_EnterAppMainCallbacks` | S8 移除 SDL_main 宏后需原生入口 |
| `KR_SCENE_TRACE` | 测试选项（`tests/render/contracts.cmake:28`），当前未设置 | 未定义 | `sdl3_entry.cpp:601-603,820-824`、`SceneTrace.h:67` 注释 | 仅测试计时 |
| `_KRKRWGPU3_WINDOWS` 等其它平台宏 | 未定义 | 未定义 | `sdl3_file.cpp:496` 等 Windows 分支不生效 | 非 Android 路径 |

### 3.2 每个 SDL 文件是否参与当前 Android 编译

| 文件 | 列入 CMake 清单 | arm64 编译 | v7a 编译 | 关键说明/结论 |
| --- | --- | --- | --- | --- |
| `cpp/environ/sdl3/sdl3_entry.cpp` | 是（`environ/CMakeLists.txt:12`） | 是 | 是 | 1156 行，242 处 SDL 引用；arm64 另带 `KR_ENABLE_WGPU/KR_WGPU_GPU_MESH` 宏 |
| `cpp/environ/sdl3/EngineSession.cpp` + `.h` | 是（`:11`） | 是 | 是 | 会话/主回调；`.h:3-11` 公开 `SDL_AppResult`/`SDL_Event` 类型，S1 需剥离 |
| `cpp/environ/sdl3/sdl3_dialog.cpp` | 是（`:9`） | 是 | 是 | SDL 消息框/文件选择对话框 |
| `cpp/environ/sdl3/sdl3_utils.cpp` | 是（`:10`） | 是 | 是 | 文件 stat、显示、日志、语言、URL、tick |
| `cpp/environ/sdl3/sdl3_file.cpp` | 是（`:13`） | 是 | 是 | SDL_IOStream/目录/路径（621 行） |
| `cpp/environ/sdl3/sdl3_thread.cpp` | 是（`:14`） | 是 | 是 | 线程/同步/延迟（416 行） |
| `cpp/environ/sdl3/sdl3_audio.cpp` | 是（`:15`） | 是 | 是 | SDL 音频设备/流（271 行） |
| `cpp/environ/sdl3/sdl3_input.cpp` | **否**（未列入 `environ/CMakeLists.txt:5-16`） | **否** | **否** | 453 行，84 处 `SDL_`/16 处 `TTF_` 引用；仅此处 `#include <SDL3_ttf/SDL_ttf.h>`（`:3`）；自带 `TVPInputQuery`（`:5`）与 `TVPShowSimpleInputBox`（`:442`），后者与 `android_core.cpp:116` 同签名，若加入会重复定义；属历史遗留死文件 |
| `cpp/environ/sdl3/SurfaceGate.h` | 头文件不单独编译 | 未包含于生产 TU | 未包含于生产 TU | 仅 `tests/session/output_contract.cpp:3,10` 引用；`cpp` 生产代码无引用；用途「待确认」（S7/预留或可清理） |
| `cpp/environ/sdl3/SessionWait.h`、`OutputSnapshot.h` | 头文件 | 间接编入（`EngineSession.cpp`、`sdl3_dialog.cpp`、`android_core.cpp`、`sdl3_entry.cpp`） | 同左 | `SessionWait.h:12` 注释称由 SDLThread 持有请求；`OutputSnapshot.h:26` 注释说明 SDL 归一化坐标；方案 S1 拟迁公共层 |
| `cpp/environ/Platform.cpp` | 是（`:6`） | 是 | 是 | `SDL_cpuinfo` 的 `SDL_Has*`/核心数/RAM；另有 `_exit` 退出特例 |
| `cpp/environ/android/android_core.cpp` | 是（`:7`） | 是 | 是 | SDL 头 + `SDL_GetAndroidJNIEnv` + KRKRCall JNI |
| `cpp/environ/unix/unix_file.cpp` | 是（`:8`） | 是 | 是 | 无 SDL 调用；仅 `:64` 注释提及 SDL |
| `cpp/core/render/wgpu/Output.cpp` + `Output.h` | 是（仅 `KR_WGPU_ACTIVE`，`core/CMakeLists.txt:123`） | 是 | **否** | 无 SDL 调用；直接 JNI `EngineOutput`；依赖 `ANativeWindow`/`krwg` |
| `cpp/core/render/vulkan/Presenter.cpp` + `.h` | 条件（`KR_ENABLE_VULKAN`，`core/CMakeLists.txt:112-113`） | **否** | **否** | SDL_GPU 对照，当前未编译 |
| `cpp/environ/android/android_video.cpp` | 条件（`NOT USE_FFMPEG`，`environ/CMakeLists.txt:18-20`） | **否** | **否** | 系统 MediaCodec 视频，当前未编译 |
| `cpp/core/render/TVPCompositor.cpp` | 是（`core/CMakeLists.txt:48`） | 是 | 是 | 仅 2 处注释提 SDL（`:41`、`:775`）与 `TVPCompositor.h:256` 注释；经 `PlatformView.h` 间接依赖软件纹理后端 |
| `cpp/core/utils/TVPSettings.cpp` | 是（`core/CMakeLists.txt:78`） | 是 | 是 | 仅注释 `:184,199`；`TVPListAllRenderBackend` 仅在 `KR_ENABLE_VULKAN` 下调用 |
| `cpp/core/render/MainWindowLayer.cpp`、`TVPApplication.cpp` 等 | 是 | 是 | 是 | 不含 SDL 头/直接调用；经 `PlatformView.h`/`Platform.h` 间接（`MainWindowLayer.cpp:184-493`，`TVPApplication.cpp:41,134`） |

### 3.3 `SDL3_ttf` 实际使用核对

- 构建依赖：`vcpkg.json:15` `sdl3-ttf`；`cmake_main.txt:99-100` `find_package(SDL3_ttf CONFIG REQUIRED)` + `target_link_libraries(... SDL3_ttf::SDL3_ttf)`；两 ABI 链接行含 `libSDL3_ttf.a`（arm64 1,017,930 B，vcpkg 版本 `3.2.2#1`），vcpkg 记录其依赖 `freetype`（`freetype[core,zlib,png,bzip2,brotli]`）。
- 源码使用点：全仓唯一 `SDL3_ttf`/`TTF_` 引用在 `cpp/environ/sdl3/sdl3_input.cpp:3,14-435`（`TTF_Init/OpenFont/RenderText_Blended/CloseFont` 等 16 处）；`SDLActivity.java:302` 仅为注释。该文件不参与任何当前 ABI 编译（见 §3.2）。
- 产物证据：`libkrkrwgpu3.so` 两 ABI 的 `TTF_*` 未定义/已定义均为 0，`.sym` 无 `TTF_` 符号；静态库未被拉入成员。引擎字体渲染使用独立的 `Freetype::Freetype`（`cmake_main.txt:60-61`），因此移除 `SDL3_ttf` 不影响字体路径。
- 结论：**当前构建不存在实际 SDL_ttf 使用**。S8 可从 `vcpkg.json`/`cmake_main.txt` 删除 `sdl3-ttf`，并确认删除/归档 `sdl3_input.cpp`；无需替代接口（输入框由 `android_core.cpp:116-181` 走 `KRKRCall`）。

### 3.4 仅注释中的 SDL 引用（不计依赖）

`TVPCompositor.cpp:41,775`；`TVPCompositor.h:256`；`TVPSettings.cpp:184,199`；`TVPSettings.h:10`；`LoadBMP.cpp:115-116,391-392`；`unix_file.cpp:64`；`WaveDecodeThread.cpp:18-19`；`SurfaceGate.h:9`；`SessionWait.h:12`；`OutputSnapshot.h:26`；`PlatformView.h:42`；`EngineSession.cpp:29`；`OutputSnapshot.h`、`SceneTrace.h:67`；`docs/` 与 Java 注释（`SDLActivity.java:302`）。上述均未计入 §1.4 的 124 个导入符号。

## 4. Rust 与呈现器侧

### 4.1 `rust/src`（调度探针）

- `rust/Cargo.toml:1-17`：包 `kr_runtime`，`edition 2024`，`crate-type = ["staticlib","rlib"]`，唯一 feature `scheduler`，无任何依赖；`rust/Cargo.lock:1-7` 仅 `kr_runtime`。
- `rust/src/lib.rs:1-61`：`#[cfg(feature = "scheduler")] mod scheduler` 导出 `kr_rust_version()`（`:7`）、`kr_rust_probe(version,value,callback)`（`:12`）、`kr_rust_dispatch(version,phase,context,drain,run)`（`:33`）；阶段常量 `START=1, EVENT=2, TICK=3, DESTROY=4`（`:40-43`），`EVENT/TICK` 先 `drain` 后 `run`（`:55-58`），其余组合返回 `FAILURE`。仅 `:31` 注释提及 SDLThread，**无 SDL/Rust SDL crate 依赖**。
- C++ 边界：`cpp/environ/RustBridge.h:9-18`（`KR_RUST_ABI_VERSION 1`、`KR_START/KR_EVENT/KR_TICK/KR_DESTROY`、`kr_rust_dispatch`、`kr_rust_version`、`kr_rust_probe`）；`sdl3_entry.cpp:118-126` 在 `StartEngine` 校验版本/probe；`EngineSession.cpp:78-104` 在 `KR_ENABLE_RUST` 下把 `KR_START/EVENT/TICK/DESTROY` 交给 `kr_rust_dispatch`，`drain` 为 `Session::Drain`；`sdl3_entry.cpp:39-47` 的 `RustProbeIncrement`。
- 构建现状：`rust.cmake` 仅在 `KR_RUST_ACTIVE && !KR_WGPU_ACTIVE` 时 include（`cmake_main.txt:139-143`）；开启 `KR_ENABLE_RUST=ON` 且 wgpu 激活时，`wgpu.cmake:5-8` 以 `--features scheduler` 构建 `libkr_presenter.a`（`kr_presenter` 通过可选 path 依赖 `kr_runtime`，`rust/presenter/Cargo.toml:11-15`），使 `kr_rust_*` 经 presenter 静态库进入内核。当前 `KR_ENABLE_RUST=OFF`，`libkrkrwgpu3.so`/`.sym` 均无 `kr_rust_*`，`libkr_presenter.a` 未启用 scheduler。
- 测试：`tests/render/rust_contract.cpp:1-75` 覆盖 ABI 校验、probe 失败码、phase/drain 失败路径、嵌套调用与纳秒开销对比；`cmake_main.txt:145-155` 定义 `rust_contract`（arm64 Rust 激活时）；`docs/SDL3解耦与Rust运行时实施方案.md:199-213` 的 A/B 基线命令。
- 负责阶段：**S2**（会话状态/队列/时钟迁 Rust，取消 C++/Rust 双重排队）、**S3**（单步决策/主循环）；当前只是 ABI 探针，不具备会话所有权。

### 4.2 `rust/presenter`（wgpu 呈现器）

- `rust/presenter/Cargo.toml:1-23`：`kr_presenter`，`edition 2024`，`rust-version 1.87`，feature `scheduler` 可选依赖 `kr_runtime`；依赖 `bytemuck 1`、`wgpu =31.0.1`（default-features=false，features `std,vulkan,metal,wgsl`）、`raw-window-handle =0.6.2`、`pollster =0.4.0`。`rust/presenter/Cargo.lock` 无 `sdl` crate（grep 无结果）。
- 源码：`src/lib.rs:1-323`（Compositor/Image/Layer/Blend，wgpu 管线与上传/绘制）、`src/gpu.rs`、`src/surface.rs:5,116-120`（`raw_window_handle::{AndroidDisplayHandle,AndroidNdkWindowHandle}`，注释说明 owner 持有 `ANativeWindow`/Java `Surface`）、`src/android.rs:5,40-44`、`src/mesh.wgsl`、`src/window.wgsl`；全目录无 `SDL` 标识符。`krwg.h` 提供 v1/v2 C ABI（v2 持久 `KrPresenter` + 独立 `KrSurface`、纹理/目标/网格）。
- 构建：`cpp/wgpu.cmake:1-30` 以 cargo 构建 `aarch64-linux-android` release，生成 `libkr_presenter.a` 并 `--exclude-libs` 链入内核（仅 arm64）。
- 测试：`rust/presenter/tests/gpu.rs`（Metal/Vulkan 真机/本机，含 v2 混合/遮罩/目标/回读契约）；`tests/wgpu/src/lib.rs`（SDL 宿主 R5 探针，含 wgpu、`raw-window-handle`、`pollster`，无 `kr_presenter` 依赖）；`tests/native/probe.cpp`（无 SDL，直接 `krwg` v1 + `ANativeWindow`，`tests/native/check.py:61` 断言 `/proc/<pid>/maps` 无 `libsdl`）。
- 负责阶段：**S4**（宿主/线程/JNI 契约，复用 `OutputLayer`）、**S8**（证明无 SDL）；无需重写呈现器。

### 4.3 wgpu 输出桥现状（`org.tvp.wgpu.EngineOutput/OutputLayer` + `Output.cpp`）

| 层次 | 位置 | 现状 |
| --- | --- | --- |
| Java 绑定 | `android/sdk/java/org/tvp/krkrwgpu3/KRKRActivity.java:52-56`；`android/native/java/org/tvp/wgpu/EngineOutput.java:1-27`；`OutputLayer.java:1-64` | `KRKRActivity.onCreate` 在 API 29+ 且 `requestsWgpuOutput()` 时 `EngineOutput.bind(mSurface)`；`OutputLayer` 为子图层 `SurfaceControl` 生命周期回调 `attach(id,surface,w,h)`/`revoke(id)`，UI 线程持有/释放 `Surface`；`EngineOutput` 仅捕获 `UnsatisfiedLinkError`（非 wgpu 内核回退 software） |
| JNI 入口 | `Output.cpp:68-88` `Java_org_tvp_wgpu_EngineOutput_offer`；`:90-95` `withdraw` | `offer` 从 `Surface` 取 `ANativeWindow` + `NewGlobalRef` + 保存 `JavaVM*`；`withdraw` 仅当 `pending->id==id` 时摘除；导出符号仅 arm64（`JDK` 侧 `consumer-rules.pro:17-19` 保留 `org.tvp.wgpu.**`） |
| 原生呈现 | `Output.cpp:116-165` `Prepare`/`:166-186` `Present`/`:98-101` `HasDisplayedSurface`/`:103-114` `Close` | 状态机 `pending/current/surface/presenter/commands`；`Prepare(true)` 启动最多等 2 秒待 Java `offer`；首次 `krwg_presenter_create`；Surface 替换时 `krwg_surface_close` 后重开；`Present` 要求 generation 匹配且 `Active()`，空命令返回 -2（无窗口/无场景） |
| SDL 宿主驱动 | `sdl3_entry.cpp:163-181`（创建 `SDL_WINDOW_VULKAN` 属性窗口并 `wg::Prepare(true)`，失败销毁窗口并回退 software）、`:641-677`（`wg::Prepare(false)`、`TVPConsumePresentRequest`/500 ms 保活、`TVPRenderOnce`、`wg::Present`、重试/失败）、`:867-869`（关闭 presenter）、`:62-74`（`MapFinger` 在无已显示 wgpu 表面时不映射触摸） | wgpu 输出目前完全由 `sdl3_entry` 的 SDLThread 与 `SDL_Window` 驱动；`SDL_WINDOW_VULKAN` 仅用于给宿主窗口提供可用的 native window（经 `OutputLayer` 另有子图层 Surface）；`SDL_AppEvent` 驱动 resize/background/前台事件更新 `outputGeneration` |
| 构建开关 | `cpp/core/CMakeLists.txt:122-133`、`CMakeLists.txt:69-79`、`android/sdk/build.gradle:20`、`CMakeLists.txt:77-79` | 仅 arm64 激活；`KR_WGPU_GPU_MESH` 默认 ON；`vcpkg` arm64 因 `KR_WGPU_ACTIVE` 安装 `sdl3[core,vulkan]`，S8 需解除该耦合 |
| 测试 | `tests/wgpu`、`tests/native`、`tests/session/wgpu.py`、`tests/render/contracts.cmake`（`KR_TEST_WGPU_RETRY` + `wgpu_failure.cpp`）、`tests/render/renderer_contract.cpp` | R5 探针仍继承 `SDLActivity`；R6A.2 探针无 SDL；`tests/render/README.md` 记录 9 项启动/回退故障用例；`tests/session/wgpu.py` 覆盖 wgpu/software 切换与 touch |
| 已知待确认 | `Output.cpp:24-38` `~Window` 释放线程、`:103-114` `Close()` 未清 `pending`、`offer` 覆盖旧 `pending` 时析构线程 | 与 S4 自管 JavaVM/线程归属相关（详见 Java 侧清单 §6.3/§6.4） |

### 4.4 `tests/` 中的 SDL 依赖点（原生侧相关）

| 测试路径 | SDL 依赖 | 说明/现状 |
| --- | --- | --- |
| `tests/render/contracts.cmake` | `session_contract` 链接 `SDL3::SDL3`；其余契约链接 `krkrwgpu3` | `mesh_contract`/`renderer_contract`/`stage_contract` 源文件无 SDL 头；`contracts.cmake:28-63` 可选 `KR_SCENE_TRACE`（源含 `sdl3_entry.cpp`）与 `KR_TEST_WGPU_RETRY`（包装 `krwg_*`） |
| `tests/render/faults.cpp` / `faults.cmake` | 直接包装 `SDL_CreateRenderer/GL_MakeCurrent/GL_SwapWindow/RenderPresent/GL_GetCurrentContext/GetWindowSizeInPixels` | 链接 `-Wl,--wrap=SDL_*`；仅测试内核，不应进入生产源码清单 |
| `tests/render/rust_contract.cpp` | 无 SDL；仅 `RustBridge.h` | `kr_rust_version/probe/dispatch` 契约与性能对比；`cmake_main.txt:148-154` 链接 `kr_presenter` 或 `kr_runtime` |
| `tests/render/renderer_contract.cpp`、`mesh_contract.cpp`、`stage_contract.c`、`wgpu_failure.cpp` | 无 SDL 直接调用；`renderer_contract.cpp` 依赖 `TVPSettings/TVPListAllRenderBackend`（其实现经 `sdl3_entry` 间接调 `SDL_GetNumRenderDrivers/GetRenderDriver`）；`wgpu_failure.cpp` 仅 `krwg` | 测试内核仍链接 `libkrkrwgpu3.so`（含 SDL） |
| `tests/session/session_contract.cpp` | 直接 `#include <SDL3/SDL_main.h>`、调用 `SDL_AppInit/Iterate/Quit`（`:55-62`），链接 `SDL3::SDL3`；包含 `sdl3/EngineSession.h`、`SessionWait.h` | 覆盖会话早退/重复停止/事件批次；S1 后需更新为新协议并保留 SDL 适配器对照 |
| `tests/session/output_contract.cpp` | 无 SDL 头；包含 `sdl3/OutputSnapshot.h`、`sdl3/SurfaceGate.h` | 主机 ASan/UBSan 手动编译（`tests/session/README.md:44`）；覆盖 `SurfaceGate`、`WindowTextureLoan`、`OutputSnapshot::Map` |
| `tests/session/DialogResultTest.java` | `import org.libsdl3.app.DialogResult` | Java 侧对话框结果测试，随 S4 Java 宿主变化 |
| `tests/wgpu/probe.cpp`、`tests/wgpu/build.sh`、`tests/wgpu/host` | 直接 `SDL3/SDL.h`、`SDL3/SDL_main.h`、`SDL_GL_*`、`SDL_Delay/GetTicks`、`SDLActivity` 子类、`libSDL3.so` | R5 探针仍以 SDL 为宿主；改造/保留为对照 |
| `tests/wgpu/src/lib.rs`、`tests/wgpu/Cargo.toml` | 无 SDL crate；仅注释提及 SDLThread | 独立 Rust 工程，wgpu 31.0.1 + raw-window-handle；不链接 `kr_presenter` |
| `tests/native/probe.cpp`、`build.sh`、`check.py` | 无 SDL；`check.py:61` 检查进程 maps 无 `libsdl` | 独立无 SDL 输出探针，可作为 S8 检查范式 |
| `tests/session/host/.../Probe.java`、`tests/session/host/build.gradle` | 继承 `KRKRActivity`（间接 SDLActivity）；`build.gradle:7` 要求运行时同时含 `libSDL3.so` 与 `libkrkrwgpu3.so` | S4 需独立宿主；当前为 A/B 回归基线 |
| `tests/session/*.py`（`check.py`、`dialogs.py`、`touch.py`、`wgpu.py`、`resume.py`、`flash.py`、`startup.py`） | 依赖 SDL 日志 tag（`-s SDL`）、`SDLActivity` 生命周期与 `KRKRWGPU3 quit successfully!` 日志 | S0 基线脚本；S4/S8 需同步更新或新增无 SDL 版本 |

## 5. Android JNI/宿主接口（C++ 侧调用与符号依赖）

| 符号/调用点 | 方向与文件:行号 | 线程 | 说明 |
| --- | --- | --- | --- |
| `Java_org_tvp_krkrwgpu3_KRKRActivity_setNativeAssetManager` | 导出 `android_core.cpp:27-31` ← `KRKRActivity.java:50,147` | Java UI 线程（`onCreate`） | `AAssetManager_fromJava` 保存全局 `mgr`；`GetResourceStream`（`:32-44`）在后续线程使用 |
| `Java_org_tvp_krkrwgpu3_KRKRActivity_nativeRequestStop` | 导出 `android_core.cpp:195-199` ← `KRKRActivity.java:131,145` | Java UI 线程（`onPause(isFinishing)`/`onDestroy`） | 调用 `krkrwgpu3::RequestSessionStop()`（`EngineSession.cpp:148-153`：置 `stopping` + `StopMenuWait/StopFileWait`）；不直接触碰 SDL 对象，供后台/销毁唤醒 |
| `Java_org_tvp_krkrwgpu3_KRKRCall_nativeMenuResult` / `nativeOnMenuItemClick` / `nativeOnMenuDismiss` | 导出 `android_core.cpp:201-217` ← `KRKRCall.java:161-163,176-177,202-203` | Java UI 线程 | 完成 `SessionWait<int> menuResult`（`:187`）；`nativeOnMenuItemClick` 兼容旧 `legacy` 无 token 路径（`:207-211`）；接收无 `JNIEnv` 持久化 |
| `KRKRCall` 静态方法调用（`ShowInputBox/WaitInputResult/GetInputResult`、`MenuItemData/MenuItemType`、`showMenuRequest/showDynamicMenu`） | `android_core.cpp:121-181`（输入框）、`:232-309`（菜单）；Java 定义 `KRKRCall.java:37,85,96,105-170` | 调用发生在 SDLThread（输入框 `WaitInputResult` 阻塞、菜单 `menuResult.Wait` 20 ms 轮询）；Java UI 线程执行 `runOnUiThread` | 依赖 `SDL_GetAndroidJNIEnv()`（`:121,232`）与按名称 `FindClass`/`GetStaticMethodID`/字段查找（`:124,131,159,168,237-258,271-279`）；`consumer-rules.pro:17` keep `org.tvp.krkrwgpu3.**` |
| `KRKRActivity`/`KRKRCall`/Java glue 启动链 | `SDLActivity.java:255-262,283-286,887-889`；`libSDL3.so` 导出 `JNI_OnLoad`、`SDL_EnterAppMainCallbacks`、`SDL_GetAndroidJNIEnv`；内核 `SDL_main`（`sdl3_entry.cpp:1-6`/`EngineSession.cpp`） | Java `SDLThread` 启动后执行 `SDL_main`；UI 线程做生命周期/输入回调 | `getMainSharedObject` 取最后库名 `libkrkrwgpu3.so`；`nativeRunMain` 在库中解析 `SDL_main`；`SDL_main` 经 `SDL_EnterAppMainCallbacks` 调 `SDL_App*`；`SRC` 侧 `SDLActivity` native 声明 44 个由 `libSDL3.so` 实现（详见 Java 侧文档） |
| `Java_org_tvp_wgpu_EngineOutput_offer/withdraw` | 导出 `Output.cpp:68-95` ← `EngineOutput.java:8-19` ← `OutputLayer.java:38-62` | UI 线程（Surface 回调） | `offer` 接收 `Surface`/尺寸/代际，`ANativeWindow_fromSurface` + `NewGlobalRef` + `GetJavaVM`；`withdraw` 摘 `pending`；`Window::~Window` 释放 `ANativeWindow`/调用 Java `Surface.release()`/`DeleteGlobalRef`，若在非附加线程先 attach（`Output.cpp:24-38`）；析构实际线程「待确认」 |
| 进程退出链 | `Platform.cpp:14-25`；调用 `TVPApplication.cpp:190,199`、`TVPSystem.cpp:1438`；JNI 侧 `KRKRActivity.onPause/onDestroy` | SDLThread（`_exit` 不返回） | 退出时不执行全局析构/Drop；S2–S4 须把正常结束转为可观察终态并保证旧 `_exit` 路径兼容 |
| 混淆/按名查找前提 | `android/sdk/consumer-rules.pro:17-19` | 构建期 | 三条整包 keep：`org.tvp.krkrwgpu3.**`、`org.tvp.wgpu.**`、`org.libsdl3.app.**`；S4 新宿主包需独立规则；库自身 `minifyEnabled=false` |

说明：完整 Java 源文件清单、74 个 native 声明归属、生命周期胶水逐方法与打包脚本核对见 [SDL3解耦依赖清单-Java与JNI.md](SDL3解耦依赖清单-Java与JNI.md)，本节仅覆盖 C++ 侧被调用点与导出符号。

## 6. 风险、待确认与阶段统计

### 6.1 风险与待确认

1. **`SDL_AppEvent` 实际回调线程（待确认）**：`EngineSession.cpp:186-223` 对非 owner 调用做入队并允许生命周期事件直通 `HandleEngineEvent`，但 SDL3 3.4.12 Android 胶水在主线程/SDLThread 的具体回调时机不可从本仓库直接验证；需在 S2/S3 设备端打点确认 `SDL_AppEvent` 与 `SDL_AppIterate/Quit` 的并发/重入约束，尤其 `WILL_ENTER_BACKGROUND/TERMINATING/QUIT` 与 `TickEngine` 的竞态。
2. **模态重入与 SDL 事件泵（待确认）**：`MainWindowLayer.cpp:391` 在回调栈内调用 `TVPDrawSceneOnce` → `SDL_AppIterate` + `SDL_PollEvent` + `SDL_AppEvent`；SDK 回调模式下是否允许在 `SDL_AppEvent/AppIterate` 内再调用 `SDL_PollEvent` 及嵌套两层模态的 SDL 状态，需在 S1/S3 用 `dialogs.py`/`submenu` 复现并对照。
3. **对话框回调线程与阻塞语义（待确认）**：`sdl3_dialog.cpp:101-104` 的 `FileSelected` 由 SDL 文件对话框回调，具体线程与是否可能与 `SessionWait::Stop` 并发待确认；`SDL_ShowMessageBox` 在 Android 经 Java glue `messageboxShowMessageBox` 阻塞调用线程（`SDLActivity.java:1608-1798`），若宿主销毁/取消时如何唤醒与返回需 S5d 验证。
4. **`SDL_GetAndroidJNIEnv` 的线程语义（待确认）**：两处调用均在 SDLThread（`android_core.cpp:121,232`），依赖 SDL3 返回该线程的 `JNIEnv*`；S4 自管 JavaVM 后必须显式 `AttachCurrentThread` 并区分附加线程脱离，不能复用 `JNIEnv*`；销毁期间从 UI 线程触发的回调（`nativeRequestStop` 等）与在途 `KRKRCall` 的竞态需按 Java 侧清单逐项回归。
5. **`TVPExitApplication` 不返回语义（待确认）**：`Platform.cpp:24` 直接 `_exit`，调用者 `TVPApplication.cpp:190,199`、`TVPSystem.cpp:1438` 是否依赖不返回/不析构；S1 需追踪并记录，S2–S4 不得简单替换为 `return/exit`，需保留旧独立进程兜底。
6. **渲染器选择时序与枚举（待确认）**：`sdl3_entry.cpp:139-147` 在 `SDL_Init(VIDEO|AUDIO)` 之后调用 `TVPSelectRenderer()`；`TVPSettings.cpp:184,196-228` 的非 Vulkan 路径只看参数，但 `TVPListAllRenderBackend` 在 `sdl3_entry.cpp:1097-1114` 依赖视频子系统；S4 原生宿主创建窗口前需确定有效后端与枚举顺序，参数判定与 Java `requestsWgpuOutput()` 的分歧按方案 S1 统一。
7. **`SDL3_ttf` 与死文件（待确认清理范围）**：实际 TTF 使用为 0（见 §3.3），但 `sdl3-ttf` 仍在 `vcpkg.json`/链接行；`sdl3_input.cpp` 是未编译死文件且与 `android_core.cpp:116` 重名 `TVPShowSimpleInputBox`。S8 删除 `sdl3-ttf` 与 `sdl3_input.cpp` 前需确认是否有外部脚本/旧补丁依赖；`SurfaceGate.h` 生产无引用，其用途待确认（仅 `output_contract.cpp`）。
8. **vcpkg `sdl3[vulkan]` 隐式耦合（待确认影响范围）**：`CMakeLists.txt:77-79` 因 `KR_WGPU_ACTIVE` 追加 `vulkan` feature，导致 arm64 `libSDL3.so` 启用 Vulkan 路径；S8 需拆分该 feature 到旧对照配置并在无 SDL 构建中证明 `vcpkg_installed` 无 sdl3/sdl3-ttf；v7a 当前无该 feature，不得以 v7a 代替 arm64 验证。
9. **`TVPListAllRenderBackend` 死代码依赖**：该函数始终编译并导入 `SDL_GetNumRenderDrivers/GetRenderDriver`，但仅有 `KR_ENABLE_VULKAN` 调用（`TVPSettings.cpp:200`）；S8 移除或迁移为 wgpu/原生后端枚举时需确认脚本可见 `Renderer` 查询语义（`tjsNativeSystem.cpp` 的相关方法）。
10. **`_KRKRWGPU3_GL` 死分支**：全仓未定义该宏，`sdl3_entry.cpp:243-262` 的 GL3.3 分支与 `TVPCompositor.cpp`/`RenderManager.cpp` `#if _KRKRWGPU3_GL` 均不生效；需确认是否保留桌面/GL3.3 兼容计划，S8 连同 SDL 头一起清理或归档。
11. **音频设备生命周期（待确认）**：`sdl3_audio.cpp:240-254` 的 `InitSubSystem/QuitSubSystem(AUDIO)` 只用于枚举，而 `StartEngine` `:139` 初始化 `SDL_INIT_AUDIO`、音频设备在 `TVPCreateSoundBuffer` 内按需 `SDL_OpenAudioDevice`；`SDL_Quit` 在 `DestroyEngine` 结尾调用，S6 需确认设备/流销毁顺序与 SDL 内部音频线程退出时机（现有测试未覆盖）。
12. **权限/进程面验证**：`libSDL3.so` NEEDED `libOpenSLES.so`/`libGLESv1_CM.so`/`libGLESv2.so`，S8 需沿方案 §6.2 用 `llvm-readelf -h -l -d -n`、`compile_commands.json`、链接映射及设备 `/proc/<pid>/maps`（参考 `tests/native/check.py:61` 的字符串检查）证明无 SDL 间接加载。
13. **Rust 探针与构建接线（待确认）**：当前 SDK 默认 `KR_ENABLE_RUST=OFF`；A 组（CPP）与 B 组（RUST）切换时，`KR_WGPU_ACTIVE=ON` 下走 `wgpu.cmake --features scheduler`，而 `KR_WGPU_ACTIVE=OFF` 才走 `rust.cmake`；需在 S2 验证两条路径只产生一份 `kr_rust_*` 且 `Session::Dispatch` 无双重排队。
14. **`Output.cpp` 生命周期（待确认）**：`Close()`（`:103-114`）未清 `pending`、`offer` 覆盖 `pending` 的旧 `Window` 在锁外析构、`~Window` 可能在 UI/引擎线程释放 Java 对象；S4 自管线程/引用后需明确代际与回收线程归属。

### 6.2 各阶段需迁移项数量统计

按 §2 入口组与资产的主责归属统计（跨阶段共享项在备注注明，合计 17 个入口组 + 构建/Rust/构建项，不要求行和等于单项数）：

| 阶段 | 主责/复用入口组数 | 入口组 | 主要原生/构建资产（数量） | 数量备注 |
| --- | ---: | --- | --- | --- |
| S1 平台无关会话与输入协议 | 4 组 | A1、A2、A3、D3 | `EngineSession.cpp/.h`、`sdl3_entry.cpp`、`SessionWait.h`、`OutputSnapshot.h`（5 文件）；拟新增 `cpp/environ/common` | 入口组 4；剥离 `SDL_AppResult/SDL_Event` 公共边界、拆 `sdl3_entry`、统一 poll/wait/wake；A1/A3 同时供 S2/S3 复用 |
| S2 Rust 会话所有权与事件队列 | 1 组（A1 子项） | A1 的 `KR_ENABLE_RUST` 分支 + `RustBridge.h`/`rust/src/lib.rs` | `EngineSession.cpp`、`sdl3_entry.cpp`、`RustBridge.h`、`rust/Cargo.toml`/`src/lib.rs`、`wgpu.cmake`/`rust.cmake`（6 文件） | 入口组 1；取消 C++/Rust 双重排队，状态/代际/队列迁入 Rust；`KR_ENABLE_RUST=OFF` 现状需保留 A 组 |
| S3 Rust 主循环与帧调度 | 2 组（复用 A1/A3）+ C2 调度子项 | A1 `TickEngine`、A3 `TVPDrawSceneOnce`/`CancelDialogWait`、C2 `SDL_Delay/GetTicks` 时序 | `sdl3_entry.cpp`、`EngineSession.cpp`、`MainWindowLayer.cpp`、`SessionWait.h`（4 文件） | 入口组 2 + 1 子项；重试计数/500 ms 保活/恢复首帧/模态 pump 接入统一决策 |
| S4 独立 Android 宿主 | 5 组（复用 A2） | B1 窗口/视频、B2 GL、B5 wgpu 宿主、D1 JNIEnv/Asset、D2 Java glue 入口；A2 输入采集 | 原生：`sdl3_entry.cpp`、`EngineSession.cpp`、`android_core.cpp`、`Output.cpp/.h`（4+1 文件）；Java：`OutputLayer/EngineOutput`、`KRKRActivity/KRKRCall`（4 文件）与 SDL glue `org.libsdl3.app`（13 文件），共 17 个 Java 文件 | 入口组 5；自管 JavaVM/global ref/AssetManager/输入/IME/请求编号；C 组出口要求无 SDLActivity/SDLThread |
| S5a 时间与工具 | 1 组（含 B1 显示子集） | C2 | `sdl3_utils.cpp`、`Platform.cpp`、`Platform.h`（3 文件） | 入口组 1；10 类左右服务函数（日志/时钟/CPU/语言/平台/URL/显示/内存） |
| S5b 线程与同步 | 1 组 | C1 | `sdl3_thread.cpp`、`PlatformThread.h`、`PlatformMutex.h`（3 文件） | 入口组 1；5 个类/设施（`tTVPThread`、`tTVPThreadEvent`、`tTJSCriticalSection`、`tTVPCondition`、`tTJSSpinLock`）+ 2 个线程工具函数 |
| S5c 文件与资源 | 1 组 | C3 | `sdl3_file.cpp`、`sdl3_utils.cpp`（`TVP_stat`）、`unix_file.cpp`、`PlatformFile.h`、`android_core.cpp`（`GetResourceStream`）（5 文件） | 入口组 1；621 行整文件 + 1 个 stat 适配 + AAsset 资源流 |
| S5d UI 与 JNI | 2 组 + D1 残余 | C4 消息框/文件选择、C5 输入框/菜单、D1 中 2 处 `SDL_GetAndroidJNIEnv` | `sdl3_dialog.cpp`、`android_core.cpp`（`:121,232`）、`SessionWait.h`、`KRKRCall`/`KRKRActivity`、`DialogResult.java`（5+ 文件） | 入口组 2；3 个 SDL 对话框 API + 2 处 JNIEnv + 输入框/菜单 4 组 UI 请求；含取消/销毁一次完成 |
| S6 独立音频输出 | 1 组 | C6 | `sdl3_audio.cpp`、`PlatformAudio.h`（2 文件） | 入口组 1；17 个 SDL 音频/InitSubSystem 导入符号、`iTVPSoundBuffer` 全部虚方法 |
| S7 原生软件输出 | 1 组（复用 B1 软件窗口） | B3 | `sdl3_entry.cpp`（软件路径 209-239,758-819,1116-1156）、`PlatformView.h`、`TVPCompositor.cpp`、`OutputLayer`（4 文件） | 入口组 1；17 个渲染器/纹理/属性导入符号中的软件上屏与纹理部分；CPU 合成与锁/stride/黑边/解锁 |
| S8 无 SDL 完整构建 | 3 组 | B4 + 构建/链接/打包 + 死文件清理 | `CMakeLists.txt`、`vcpkg.json`、`vcpkg-configuration.json`、`vcpkg/ports/sdl3`、`cmake_main.txt`、`environ/CMakeLists.txt`、`core/CMakeLists.txt`、`wgpu.cmake`、`sdl3_input.cpp`、`SurfaceGate.h`、`consumer-rules.pro`、`script/package-tyn.sh`（12+ 文件） | 入口组 3；2 个 SDL 链接依赖（SDL3、SDL3_ttf）+ 1 个 vcpkg feature + `USE_SDL3` + 5 个导出入口符号 + 1 未编译 TTF 文件 + 1 头文件 + Java glue/规则/打包 |

按资产汇总：**17 个入口组**（原生 A/B/C/D 四类共 17 行）、**9 个纳入编译的 SDL 相关 TU**（7 个 `sdl3/*.cpp` + `android_core.cpp` + `Platform.cpp`；`sdl3_entry.cpp` 1156 行、`sdl3_file.cpp` 621 行、`sdl3_thread.cpp` 416 行、`android_core.cpp` 309 行、`sdl3_audio.cpp` 271 行、`EngineSession.cpp` 243 行、`Platform.cpp` 226 行、`sdl3_dialog.cpp` 143 行、`sdl3_utils.cpp` 138 行）、**未编译/仅测试资产 4 项**（`sdl3_input.cpp` 453 行、`vulkan/Presenter.cpp/.h` 149 行、`android_video.cpp`、`SurfaceGate.h` 63 行）、**124 个导入 SDL 符号**（12 类）、**5 个导出 SDL 入口符号**、**7 个 JNI 导出符号**（arm64；v7a 5 个）、**1 个静态链接的 `SDL3_ttf`（0 使用）**、**1 个 vcpkg `sdl3[vulkan]` 隐式 feature**。
