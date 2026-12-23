# S4 独立 Android 原生宿主（C 组）

仅测试 Android arm64-v8a、Debug；C 组 wgpu 宿主要求 API 29+，D 组软件宿主
`NATIVE_HOST_MIN_SDK=26` 可在 API 26 模拟器运行（见 S7 小节）。宿主不继承
SDLActivity、不启动 SDLThread，也不创建 SDL 窗口或使用 SDL 事件/输入；引擎由
`libkrkrwgpu3.so` 内的 Rust 会话/调度器和独立引擎线程驱动，画面经 wgpu 呈现到
`org.tvp.wgpu.EngineOutput/OutputLayer` 子图层，或在软件路径经
`org.tvp.wgpu.SoftwareOutput` 的普通 SurfaceView Surface 原生锁定呈现。本目录
的 APK 和脚本只服务于自建测试，不读取商业游戏资产。

## 构建原生宿主变体

按 `tests/render/README.md` 准备 JDK 17、NDK 28、SDK 35、vcpkg 和 Rust
工具链，使用独立构建目录：

```sh
cmake -S . -B "$BUILD_C" \
  -DCMAKE_PROJECT_krkrwgpu3_INCLUDE="$PWD/tests/render/contracts.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 \
  -DKR_ENABLE_WGPU=ON -DKR_ENABLE_RUST=ON -DKR_RUST_SCHEDULER=ON \
  -DKR_RUST_LOOP=OFF -DKR_NATIVE_HOST=ON -DKR_ENABLE_VULKAN=OFF
cmake --build "$BUILD_C" --target krkrwgpu3
```

`KR_NATIVE_HOST=ON` 只接受 arm64-v8a，并要求 `KR_ENABLE_RUST=ON`、
`KR_RUST_SCHEDULER=ON`、`KR_ENABLE_VULKAN=OFF`、`KR_RUST_LOOP=OFF`；
`KR_ENABLE_WGPU=ON` 为 C 组（wgpu 默认 + 启动失败回退软件），
`KR_ENABLE_WGPU=OFF` 为 D 组（无 wgpu presenter，默认/显式软件输出），不满足时
CMake 报错并打印有效组合。原生源清单排除
`android_core.cpp`、`android_host_ui.cpp`、`EngineSession.cpp`、`sdl3_entry.cpp`、
`sdl3_platform.cpp`、`sdl3_pump.cpp`、`sdl3_input.cpp`（`sdl3_dialog.cpp` 已由公共
UI 层取代并删除），时间/日志/CPU/语言/显示/URL/线程/文件/UI 请求等平台服务由
`cpp/environ/common/` 的公共实现提供（与 A/B 共用），音频使用同一份无 SDL 的
AAudio 后端 `cpp/environ/android/audio_aaudio.cpp`（运行期 `dlopen("libaaudio.so")`，
不直接链接 libaaudio）；不
`find_package`/链接 `SDL3::SDL3` 与 `SDL3_ttf::SDL3_ttf`，产物 `libkrkrwgpu3.so`
无 `DT_NEEDED libSDL3.so`、无 `DT_NEEDED libaaudio.so`、无 SDL 头或 `SDL_*` 符号
引用，也不导出 `SDL_main`/`SDL_App*`。`tests/render/contracts.cmake` 在
`KR_NATIVE_HOST` 时
跳过 `session_contract`；`file_contract` 不依赖 SDL，可从 `$BUILD_C` 构建并与
`libkrkrwgpu3.so` 一同运行（见 `tests/session/README.md` S5c）。

## 打包测试 APK

`libkrkrwgpu3.so` 已由 CMake POST_BUILD 自动剥离，C 组不再需要或打包
`libSDL3.so`：

```sh
export NATIVE_HOST_LIBS="$(mktemp -d)"
mkdir -p "$NATIVE_HOST_LIBS/arm64-v8a"
cp "$BUILD_C/libkrkrwgpu3.so" "$NATIVE_HOST_LIBS/arm64-v8a/"
./android/gradlew -p tests/nativehost/host assembleDebug --no-daemon
```

Gradle 工程 `tests/nativehost/host` 只编译 `org.tvp.nativehost` 与仓库
`android/native/java`（`org.tvp.wgpu`），assets 直接指向 `Res/`，JNI 库仅取自
`NATIVE_HOST_LIBS/arm64-v8a/libkrkrwgpu3.so`（缺失时抛 `GradleException`，目录中
即使残留 `libSDL*.so` 也在打包时排除），APK 的 `lib/arm64-v8a/` 只有
`libkrkrwgpu3.so`，禁用 release 变体。默认 minSdk 29，可用环境变量
`NATIVE_HOST_MIN_SDK=26` 生成普通 SurfaceView 软件宿主 APK。APK 产物为
`tests/nativehost/host/build/outputs/apk/debug/NativeHost-debug.apk`。

## 运行检查

```sh
ANDROID_SERIAL=... NATIVE_HOST_LIBS="$NATIVE_HOST_LIBS" \
  python3 -B tests/nativehost/check.py --isolated
```

脚本检查 APK DEX 不包含 `Lorg/libsdl3/`，APK 仅打包 `lib/arm64-v8a/libkrkrwgpu3.so`，
`libkrkrwgpu3.so` 的 ELF `DT_NEEDED` 不含 `libSDL*` 且动态符号无 `SDL_*` 导入；在
测试包未安装时安装 Debug APK，通过 `run-as` 写入测试包私有
`files/fixture/startup.tjs`，依次覆盖：冷启动/画面/返回键/退出与进程映射（断言
`libkrkrwgpu3.so` 已映射且 maps 无 `libSDL`）、四角触摸与两指右键/取消、输入框/
消息框/菜单与 F1 子菜单、IME 中文/日文/组合文本/删除与硬件 F1、Home 恢复新输出
代际、模态/对话框销毁与延迟 Surface。日志文本（标签 `KRKRWGPU3`）按内容匹配，不
按 tag 过滤。结束时 force-stop，并在本脚本安装时卸载。脚本只依赖自建脚本与包内
目录，不访问游戏资产。

### 平台泵等待契约 pump_contract

`tests/render/contracts.cmake` 在 `KR_NATIVE_HOST` 下生成独立目标 `pump_contract`，
直接编译真实 `cpp/environ/android/native/native_pump.cpp` 并链接 `kr_presenter`
（C 组）或 `kr_runtime`（D 组），不依赖 SDL/JNI/`libkrkrwgpu3.so`。测试覆盖
`WakeSequence()` 与带 `seenSequence` 的 `WaitEvent`：Rust 会话 waker 驱动的触摸
PointerDown、EnterForeground 恢复、定时器/用户消息 `Wake` 与 `request_stop` 停止
唤醒（均在 owner 取样计划后由屏障注入并断言不靠 200 ms 超时返回）、有界夹取与
零超时、过期序号虚假唤醒、唤醒后仍保持有界睡眠，以及 40 轮等待中唤醒延迟统计。

```sh
cmake --build "$BUILD_C" --target pump_contract
adb shell "mkdir -p /data/local/tmp/pump_contract"
adb push "$BUILD_C/pump_contract" /data/local/tmp/pump_contract/
adb shell "cd /data/local/tmp/pump_contract && chmod 755 pump_contract && ./pump_contract"
```

退出码 0 并打印 `pump_contract: PASS ...` 与延迟统计行；D 组（`KR_ENABLE_WGPU=OFF`）
同样从对应构建目录取 `pump_contract` 运行。

### 事件队列压力契约 queue_contract

`tests/render/contracts.cmake` 在 `KR_NATIVE_HOST` 下新增独立目标 `queue_contract`，
源为 `tests/nativehost/queue_contract.cpp`，仅包含 `RustBridge.h`/`EngineEvent.h`，
链接 `kr_presenter`（C 组）或 `kr_runtime`（D 组）及 `android log dl`，不依赖
SDL/JNI/`libkrkrwgpu3.so`。3 个 worker 线程按脚本持续注入每线程 1500 个混合事件
（大量同 device/pointer 的相邻 PointerMove、PointerDown/Up/Cancel、KeyDown/Up、
含 UTF-8 中/日字节的 TextInput 与少量 Close），事件带同源单调时间戳与每线程序号；
owner 线程以约 16 ms 帧推进 `kr_session_tick`，结束后排空。契约逐事件校验每线程
顺序、关键输入状态机、字段与文本逐字节保留、Close 计数、`pending_quit`/
`stopping` 与退出清理（残留积压不回调、`destroy` 恰好一次、后续 `post` 返回
STALE、`tick` 失败），并打印近似队列峰值、最老事件时延与帧推进摘要行
`queue_contract: posted=... handled=... ticks=... oldest_ms=... peak_approx=...`
及 `queue_contract: PASS`。

```sh
cmake --build "$BUILD_C" --target queue_contract
adb shell "mkdir -p /data/local/tmp/queue_contract"
adb push "$BUILD_C/queue_contract" /data/local/tmp/queue_contract/
adb shell "cd /data/local/tmp/queue_contract && chmod 755 queue_contract && ./queue_contract"
```

## 无 SDL 依赖（S4 C 组，S5a/S5b/S5c/S5d 公共服务，S6 AAudio 音频）

C 组完全不链接、不加载 `libSDL3.so`，也不包含 SDL 头：Java 只调用
`System.loadLibrary("krkrwgpu3")`，`libkrkrwgpu3.so` 无 `DT_NEEDED libSDL3.so` 与
`SDL_*` 动态符号。S5a 将时间/工具/日志/CPU/语言/显示/URL 服务提升为
`cpp/environ/common/` 公共实现，A/B/C 三组编译同一份无 SDL 源码（原
`Platform.cpp`、`sdl3/sdl3_utils.cpp` 及 `cpp/environ/native/native_utils.*`、
`native_platform.cpp` 已删除）：

- 日志/工具：`PlatformServices.h` 提供 `krkrwgpu3::native` 日志辅助（logcat 标签
  `KRKRWGPU3`，替换 S4 的 `KRNative`；C 组 `native_entry` 等日志统一此标签）；
  `PlatformLog.cpp` 提供 `TVPConsoleLog`（printf 风格变参、超过 2 KiB 动态缓冲，
  UTF-8 中/日文原样输出）；`PlatformInfo.cpp` 提供 `TVP_stat`（POSIX stat）、
  平台名 `Android`、系统属性语言（`persist.sys.locale`/`ro.product.locale`，
  缺省 `en_US`）以及 `TVPOpenPatchLibUrl`。
- 时间/退出/显示：`PlatformTime.cpp` 以 `std::chrono::steady_clock` 提供毫秒
  单调 `TVPGetRoughTickCount`（保留 `Platform.h` 的 `TVPGetTickCount` 宏），
  `tTVPScreen` 经 `TVPGetWindowSize` 取窗口逻辑尺寸并回退 1280×720；
  `TVPExitApplication` 保留原 `_exit()` 清理与 Android 全局析构竞态注释。
- CPU：`CpuInfo.cpp` 以 `/proc/cpuinfo`、`std::thread::hardware_concurrency` 与
  `/proc`/`sysconf` 提供 `TVPDetectCPU`/`TVPGetCPUType`/`TVPGetProcessorNum` 与
  `CPU Vendor:`/`CPU cores:`/`CPU RAM:`/`CPU features:` 启动日志；内存信息
  `TVPGetMemoryInfo`/`TVPGetSystemFreeMemory`/`TVPGetSelfUsedMemory`/
  `TVPRelinquishCPU` 仍由 `unix_file.cpp` 提供。
- URL 无 Activity 行为：`TVPOpenPatchLibUrl` 调用弱钩子
  `kr_platform_open_url`；A/B 使用弱默认返回 false 并记录
  `TVPOpenPatchLibUrl: no host activity`，不崩溃；C 组由 `native_jni.cpp` 强覆盖，
  在有效宿主代际下通过缓存 Activity 启动 `ACTION_VIEW`，无有效代际或 JNI 失败
  时同样记录明确错误并返回。
- 文件与资源：`cpp/environ/common/FileStream.cpp` 使用 POSIX（open/read/write/
  lseek/fsync/ftruncate/stat/opendir/mkdir/remove/rename/getcwd），与 A/B 共用，
  保留 append/update 打开失败时 <4 MiB 文件的 MemBuffer 回退写回和
  `SetEndOfStorage` 截断；`unix_file.cpp` 继续提供媒体映射与大小写不敏感本地名
  解析、内存信息与文件时间/属性/截断；C 组 `native_core.cpp` 的
  `GetResourceStream` 仍从宿主注册的 AssetManager 读取 APK AAsset，不依赖本地
  文件适配。
- 线程与同步：`cpp/environ/common/Threads.cpp` 基于 `std::thread`/`std::mutex`/
  `std::condition_variable`/原子操作实现 `tTVPThread`、`tTVPThreadEvent`、
  `tTJSCriticalSection`（同线程重复加锁返回 false）、`tTVPCondition`、
  `tTJSSpinLock` 及线程任务/退出回调。
- 音频：见下节 S6；原 `native_audio.cpp` 静默桩已删除，`cpp/environ/android/audio_aaudio.cpp`
  为 A/B/C 共用的无 SDL、无 `libaaudio` 直接依赖实现。

A/B 组与 C 组共享上述公共平台服务（时间/工具/日志/CPU/线程/文件/UI 请求/音频），仍
分别保留 SDL 宿主（窗口/输入/事件泵与 Java HostUiBridge）与原生宿主（UI 后端
与 `native_jni`）。S5d 已完成 UI 与 JNI 迁移：公共 `HostUi`/`HostUiRequests` 统一
请求编号、单次完成与取消；C 组 `native_ui.cpp` 收敛为原生宿主后端；A/B 的
`android_core.cpp` 去掉 SDL 头、`SDL_GetAndroidJNIEnv` 与 UI/对话框函数，
`sdl3_dialog.cpp` 已删除，改由 `android_host_ui.cpp` 经 Java `HostUiBridge` 转发并
提供强 `kr_platform_open_url`。S6 已以 AAudio 替换真实音频，S8 清理 vcpkg 与剩余
SDL 依赖（C 组音频无 SDL 残留）。

## 音频（S6 AAudio）

C 组音频由 `cpp/environ/android/audio_aaudio.cpp` 提供，与 A/B 共用同一份源码：
包含 `<aaudio/AAudio.h>` 只取类型/枚举，运行期 `dlopen("libaaudio.so", RTLD_NOW |
RTLD_LOCAL)` + `dlsym` 解析 `AAudio_*` 函数表并保持单例不卸载，因此
`libkrkrwgpu3.so` 无 `DT_NEEDED libaaudio.so`，在 API<26 上仍可加载；缺少库时
`TVPCreateSoundBuffer` 记录 `AAudio open failed: AAudio unavailable: ...
(requires Android 8.0 / API 26)` 并返回 `nullptr`。最低支持为 Android 8.0/API 26，
本宿主验证范围仍为 API 29+ arm64。每个 `iTVPSoundBuffer` 独立持有一个
OUTPUT/SHARED/`AAUDIO_FORMAT_PCM_I16`、优先低延迟（失败降级 `none` 并记录）的
AAudio 流，源格式 1/2 声道、8/16/32 位（含 32 位浮点）经 S16 转换写入预分配环形
缓冲（≥256 KiB），回调只做短临界区复制、音量/双声道 pan、欠载补零计数；暂停为
软件状态（保持 AAudio 流 `STARTED`，回调输出静音且不推进位置），停止/跳转清空
队列并递增 seek 代际，析构置 `closing` 让回调返回 STOP 并等待回调退场（有界
400 ms）后直接关闭流。日志标签 `KRKRWGPU3` 的输出与字段语义见
`tests/session/README.md` S6 小节（`AAudio open`/`AAudio close submitted=...
played=... underruns=... underrunFrames=... latencyMs=...`/`AAudio reset gen=`/
`AAudio error=`/`AAudio unavailable:`）。

### AAudio 断线恢复契约 audio_contract

`tests/render/contracts.cmake` 新增独立目标 `audio_contract`，直接编译
`cpp/environ/android/audio_aaudio.cpp`、`tests/audio/aaudio_fake.cpp` 与
`tests/audio/audio_contract.cpp`（`KR_TEST_AAUDIO_FAKE=1` 替换运行期 dlopen
函数表），不链接 `libkrkrwgpu3.so` 或 SDL。覆盖正常生命周期、错误回调只报告状态与
断线重开续播、重开失败有界重试与清队、采样率变化重开清队、暂停状态跨重开、
回调阻塞时释放延迟（泄漏保安全）与有界等待、打开失败及格式/通道不匹配。

```sh
cmake --build "$BUILD_C" --target audio_contract
adb shell "mkdir -p /data/local/tmp/audio_contract"
adb push "$BUILD_C/audio_contract" /data/local/tmp/audio_contract/
adb shell "cd /data/local/tmp/audio_contract && chmod 755 audio_contract && LD_LIBRARY_PATH=. ./audio_contract"
```

退出码 0 并打印各用例 `audio_contract: PASS ...`；失败打印原因并返回非 0。

C 组设备检查（需先按上文构建/安装 `org.tvp.nativehost` 调试包）：

```sh
ANDROID_SERIAL=... python3 -B tests/session/audio.py --isolated --native-host
```

脚本只写测试包私有 `files/fixture/` 的三条自建 WAV 与 `startup.tjs`，验证并发三流、
暂停/恢复、seek、自然结束、停止与释放关闭，断言 3 条 open/close 摘要、递增 reset
代际、`KRKRWGPU3 quit successfully!` 一次且无 FATAL/脚本错误，打印延迟/欠载摘要。

### 音频失败夹具 audio_failure.py

缺库/缺符号/音频格式打开失败时 BGM 与语音调用方的安全行为由同一测试包上的
`tests/session/audio_failure.py` 覆盖（不安装包，只写测试包私有 `files/fixture/`）：

```sh
ANDROID_SERIAL=... python3 -B tests/session/audio_failure.py --isolated --native-host
```

脚本只生成自建的 200000 Hz 单声道 PCM16 坏 WAV `bad.wav`（引擎 RIFF 解码器可
打开，AAudio 后端因采样率超过 192000 拒绝创建并返回 `nullptr`）与最小窗口
`startup.tjs`；验证 `open()`/`play()` 不崩溃、失败后 `status` 为 `stop` 且
`position`/`samplePosition` 为 0、定时器回调继续执行，再次 `stop()`/`play()`、
查询、改参和 `freeDirectSound()` 安全，并断言日志至少含一次 `AAudio open failed`、
`KRKRWGPU3 quit successfully!` 与 `Startup script ended.` 各一次且无 FATAL/TJS
脚本错误。

## 原生软件输出（S7）

共享实现与 A/B 路径见 `tests/session/README.md` S7 小节。原生宿主侧：

- C 组（`KR_ENABLE_WGPU=ON`）：`native_entry.cpp` 在 `wg::Prepare(true)` 返回
  `no output surface` 时继续等待；返回 `presenter create failed`/`surface open failed`
  等其他初始化错误时记录
  `wgpu unavailable before startup, falling back to software: <reason>`，先
  `wg::Close()` 关闭 wgpu 交换链/Surface，再经 JNI `hostRequestSoftwareOutput(gen)`
  让 Activity 撤销 wgpu `OutputLayer` 并绑定 `SoftwareOutput`（普通 SurfaceView
  SurfaceHolder，不释放 SurfaceHolder 的 Surface），随后等待 `software::Prepare(true)`
  并记录 `KR software ready: native`。软件帧提交沿 Rust 调度器路径记录
  `KR software submitted generation <n>`。
- D 组（`KR_ENABLE_WGPU=OFF`，`KR_NATIVE_HOST=ON`）：默认渲染器为 software，
  不链接 `kr_presenter`/不编译 wgpu 宏；`NativeEngineActivity` 通过
  `nativeDefaultRenderer()` 与共享 `RendererArgs`（已移至
  `android/native/java/org/tvp/krkrwgpu3/RendererArgs.java`）选择输出，默认参数不
  再强制 `-render=wgpu`。软件路径的 `OutputLayer` 不创建，改用父 SurfaceView 的
  `SurfaceHolder` Surface；`Video` 暂停/恢复时 `surfaceDestroyed`→`withdraw`、
  新 `surfaceChanged`→新代际 offer，`software::Prepare(false)` 淘汰旧窗口并采用
  新代际；`PresentFrame` 只接受当前活动代际（stale generation offer/withdraw 被
  忽略），窗口销毁后旧的 stale 结果不会置 `submitted`。触摸沿用
  `OutputSnapshot` 与 `displayed` 坐标快照，并在 `software::HasDisplayedSurface()`
  为真时映射；切后台/恢复后新代际仍用同一快照。
- 锁窗呈现实现 `cpp/environ/android/software_output.cpp`：`ANativeWindow_lock`
  后检查实际 `ANativeWindow_Buffer` 的 width/height/stride/format
  （WINDOW_FORMAT_RGBA_8888/RGBX_8888/RGB_565），全缓冲填黑、居中适配 16:9 或
  原比例帧、按行复制或最近邻缩放后 `ANativeWindow_unlockAndPost`；RAII 保证成功
  lock 恰好 unlock 一次、失败 lock 不 unlock，窗口引用通过
  `shared_ptr<Window>`/`ANativeWindow_acquire` 配对。日志：
  `Software output offered generation=<n> WxH`、
  `SoftwareOutput attach/revoke generation=<n> ...`（Java）、
  `Software output window=<req> buffer=<actual> stride=<n> format=<n>`（每窗口
  首次成功提交）、锁/格式错误告警。
- 构建与注入：`tests/render/contracts.cmake` 新增
  `-DKR_TEST_WGPU_STARTUP_FAIL=ON`（要求 `KR_WGPU_ACTIVE`，与
  `KR_TEST_WGPU_RETRY` 互斥），`tests/render/wgpu_startup_failure.cpp` 用
  `--wrap=krwg_surface_open` 让首次 surface open 返回 nullptr 并记 `KRTest`
  `injected wgpu startup failure`。D 组独立目录示例：
  `-DKR_NATIVE_HOST=ON -DKR_ENABLE_WGPU=OFF -DKR_ENABLE_RUST=ON -DKR_RUST_SCHEDULER=ON -DKR_ENABLE_VULKAN=OFF`。
- API<29：D 组普通 SurfaceView 路径在 API 26 arm64 模拟器
  （`system-images;android-26;google_apis;arm64-v8a`，1280×720，SwiftShader）用
  `NATIVE_HOST_MIN_SDK=26` 宿主 APK 验证；为绕过 FFmpeg img2dec 对 API 28 才加入
  的 `glob/globfree` 的引用，`-DANDROID_PLATFORM=android-26` 构建自动编译
  `cpp/environ/android/glob_compat.cpp`（fnmatch/readdir 最小实现），SDK 默认
  android-28 构建不包含它。模拟器首次沉浸模式确认浮层会抢占 BACK，测试前需
  `adb shell settings put secure immersive_mode_confirmations confirmed`。

### 软件输出真机/模拟器脚本 software.py

D 组显式软件与 C 组注入回退运行同一脚本（只写测试包私有 fixture，不访问游戏
资产）：

```sh
# D 组（NativeHost-debug.apk 为 -DKR_ENABLE_WGPU=OFF 内核；API26 用 NATIVE_HOST_MIN_SDK=26）
ANDROID_SERIAL=... python3 -B tests/nativehost/software.py --isolated --explicit-software
# C 组注入构建（KR_ENABLE_WGPU=ON + KR_TEST_WGPU_STARTUP_FAIL=ON）
ANDROID_SERIAL=... python3 -B tests/nativehost/software.py --isolated --fallback-inject
```

场景为 640×360 背景/红左上/蓝右下 + 子图层 `0x80ffffff`（alpha 128）透明叠加；
脚本断言 `Software output window=` 的 stride>=buffer 宽与合法格式、游戏三色点与
透明叠加色、按实际缓冲比例计算的黑边、两次触摸（含恢复后第三次触摸验证坐标快照）、
同一进程 Home 恢复后新 `KR software submitted generation 2`、启动脚本结束一次、
BACK 后 `KRKRWGPU3 quit successfully!` 一次且无 FATAL/脚本错误。显式模式额外断言
`Render selection: requested=software effective=software` 且无 `KR wgpu ready:`；
回退模式断言
`wgpu unavailable before startup, falling back to software: surface open failed`、
无 `KR wgpu ready:`，且回退日志出现在 `SoftwareOutput attach` 之前（交换链先关闭，
再交付独立软件 Surface）。

### 真机长稳混合脚本 soak.py（06）

构建测试 APK 时设置 `NATIVE_HOST_ROTATION=1` 即可跟随用户方向，默认仍固定横屏。
开始前将设备锁定横屏。旋转必须观测到横竖尺寸互换、输出代际或 Resize 更新、恢复原尺寸与非黑画面。
跳过旋转、阶段、音量验证或已安排的帧探针均输出 PARTIAL（退出码 2），
完整 20 分钟要求三轮帧探针。运行错误为 FAIL（1），全部通过为 PASS（0）。
短跑只代表实际安排的覆盖量，不能代替 20 分钟验收。
可用 `python3 -B -m unittest discover -s tests/nativehost -p test_soak.py` 离线自测。

`soak.py` 只使用已安装的 `org.tvp.nativehost`（不安装/卸载 APK，结束时
force-stop 且不清除 fixture），需要通过 `run-as` 移动隔离夹具：
`files/fixture/other/g2`（《猫娘乐园1》XP3/patch.tjs/plugin/voice 等）、
`files/fixture/other/l2d`（《炎孕6》data/live2d/scn/video/voice 等与 plugin）、
`files/fixture/other/video`（自建 `startup.tjs` 与 `sample.mp4`）。主会话需预先准备
这些目录；脚本按阶段把固定条目在 `other/<phase>` 与 fixture 根之间 `mv`
（`other/video/startup.tjs` 保留原稿并覆盖根目录同名脚本，避免此前的
`software.py`/菜单测试脚本残留为下一阶段启动脚本），默认启动参数（不使用
rawargs）读取根目录，根 `other` 目录保留。存档只从设备上的
只读 zip 副本流式提取到内存/临时文件并写入隔离 `files/fixture/savedata`：
`/sdcard/galgame/猫娘乐园1_saves.zip`（Emote 样本
`datasc.ksd datasu.ksd data_anchor.ksd data0.bmp data.cfu savecheck`）与
`/sdcard/galgame/炎孕6_saves.zip`（Live2D 样本 `savecheck datasc.ksd
datasu.ksd data.cfu data_anchor.ksd data_0001_01*`），不读写 `/sdcard/galgame`
原 `savedata`/`全cg存档`，不向仓库写入日志/截图/存档。

```sh
ANDROID_SERIAL=... python3 -B tests/nativehost/soak.py --isolated --group c --minutes 20
ANDROID_SERIAL=... python3 -B tests/nativehost/soak.py --isolated --group d --minutes 20 \
  --metrics-out /tmp/soak_d_metrics.csv
# 短跑调优（小数分钟或直接指定总秒数）
ANDROID_SERIAL=... python3 -B tests/nativehost/soak.py --isolated --group c --dry-seconds 120
```

脚本先检查设备 ABI/API、`wm size`（默认 2944×1840 实测坐标，其他分辨率按比例缩放）
与包已安装，再启动一次 G2 日志验证当前安装与 `--group` 一致（C 要求
`Render selection: ... effective=wgpu` 与 `KR wgpu ready: Vulkan`，D 要求
`effective=software` 与 `KR software ready: native`；从日志判断而不检查 APK 文件）。
阶段按总时长分配：G2 新游戏/真实存读档/菜单 30%、G2 Emote 与菜单 10%、Live2D 40%、
Video 20%；G2 清空隔离 savedata 走语言页 OK→GAME START→剧情推进/Q.S/Q.L
（检查 `data100.bmp`/`datasc.ksd`/`datasu.ksd` 存在且大小合理、读档后仍可推进且
截图非黑；入口先等待 `UILoader.tjs`/`KAGEnvPlayer.tjs` 加载日志并重试 Q.S，避免
软件输出较慢时固定延时点击落空）与齿轮 CONFIG 开关；Emote 走标题→DATA LOAD→
槽位 01 LOAD（等待 8 s，
检查 `krkrwgpu3-emote:` 日志与非黑截图）；Live2D 走标题「つづきから」→「ロード」→YES
并等待 `Live2D hooks registered`/`Live2DModel.draw masks`/`Live2D underlay hook`
（默认缺失即失败，`--allow-missing-l2d` 仅告警跳过该阶段）；Video 等待
`VID-START`/`AAudio open` 并确认 `VID-TICK` 的 e/pos/frame 递增与非黑截图。
各阶段按比例穿插 Home/同进程恢复、旋转（不支持时记录 skip，崩溃或黑屏失败）、
媒体音量变化与冷启动/退出重开，媒体流每次只变一档并立即恢复核对，读不到范围时跳过，恢复失败为 FAIL。音量变化不覆盖蓝牙路由或音频焦点。G2 至少一次以 `--ez destroy true` 自动 finish
并断言 `KRKRWGPU3 quit successfully!` 一次，其余为 force-stop 冷重启并验证新 pid、
`Startup script ended.` 与 generation 1 各一次。每阶段至少 5 次 `input tap` 延迟探针；
Live2D 阶段在 20 分钟运行中做 3 轮 60 秒 SurfaceFlinger 帧间隔采样（短跑按可用时间
缩短或跳过，采样失败计入覆盖缺口）。每约 5 秒写入 CSV（阶段/pid/PSS/RSS/线程数/FD 数/
`TVP wgpu` 层数/输出 generation 计数、AAudio open/close 与欠载、错误计数、tap 延迟、
帧间隔）并打印趋势摘要；任一 FATAL/ShowException/TJS script error/Unhandled
exception/ANR/AAudio error/非预期进程死亡/重复启动或退出/黑屏/存档异常即非零退出并
汇总原因；全部通过输出 `soak: PASS group=<g> minutes=... phases=... home_resume=...
rotate=... audio=... cold=... errors=0`。验收记录保存原始日志与设备 CSV 摘要，
不提交游戏资源、截图或存档。

## 无 SDL 完整构建与单库打包（S8）

- 平台与 vcpkg：`CMakeLists.txt` 在 `project()` 及 vcpkg 清单解析前完成
  `KR_NATIVE_HOST_ACTIVE`/`KR_ENABLE_WGPU` 判定，原生模式强制
  `USE_SDL3=OFF` 且 `VCPKG_MANIFEST_FEATURES` 为空；非原生 A/B 兼容构建自动启用
  `vcpkg.json` 的 `sdl` feature（安装 `sdl3`/`sdl3-ttf`），只有旧 SDL_GPU 对照
  `KR_ENABLE_VULKAN=ON` 才启用 `vulkan` feature。原生全新构建目录的
  `vcpkg_installed` 不再包含任何 sdl 路径、`vcpkg/info/sdl*` 或状态包；`libSDL3.so`
  不存在。`wgpu` A/B 窗口不再设置 `SDL_WINDOW_VULKAN`（输出走 EngineOutput），
  与 SDL Vulkan feature 解耦。死文件 `cpp/environ/sdl3/sdl3_input.cpp` 与
  `android/sdk/java/org/tvp/krkrwgpu3/KRKRCall.java` 删除；旧 `android/sdk` 内的
  `org.libsdl3.app` Java 胶水仅保留给 A/B 兼容包。
- 全新原生构建需启用编译清单与链接映射，例如：

```sh
cmake -S . -B "$BUILD" -G Ninja -DANDROID=true -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-28 -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
  -DCMAKE_SHARED_LINKER_FLAGS="-Wl,-Map=$BUILD/libkrkrwgpu3.map" \
  -DCMAKE_PROJECT_krkrwgpu3_INCLUDE="$PWD/tests/render/contracts.cmake" \
  -DKR_NATIVE_HOST=ON -DKR_ENABLE_RUST=ON -DKR_RUST_SCHEDULER=ON \
  -DKR_ENABLE_VULKAN=OFF -DKR_ENABLE_WGPU=ON   # D 组用 OFF
cmake --build "$BUILD" --target krkrwgpu3
```

- 单库打包（不改旧双库脚本）：A/B 兼容包继续用 `script/package-tyn.sh`（仍校验
  `libkrkrwgpu3.so`+`libSDL3.so` 双库身份、`SDL_main` 等）；原生单库使用新
  `script/package-native.sh "$BUILD" "$DIST"`，只复制 `libkrkrwgpu3.so` 并生成
  `runtime.md`/`SHA256SUMS`，校验 AArch64、每个 LOAD 对齐 0x4000/0x10000、
  Build ID、NEEDED 无 `libSDL*`/`libaaudio`、动态符号无 `SDL_`/无
  `krwg_`/`kr_rust_` 泄漏、存在 `krkrwgpu3_register_stage` 与
  `SoftwareOutput_offer/withdraw`（wgpu 构建另有 `EngineOutput_offer/withdraw`）、
  Rust `.sym` 含 `kr_rust_version/probe`。产物清单注明
  `single library · no SDL runtime dependency` 与许可证（AGPL-3.0/第三方声明/Cubism Core，
  SDL3 不安装不打包）。
- 独立无 SDL 证明脚本：

```sh
ANDROID_SERIAL=... python3 -B script/check-native.py \
  --build "$BUILD" --dist "$DIST" --map "$BUILD/libkrkrwgpu3.map" --apk "$BUILD/NativeHost-debug.apk"
```

  检查项（通过打印 `PASS` 类别行）：CMakeCache `KR_NATIVE_HOST=ON`、
  `USE_SDL3=OFF`、`KR_ENABLE_VULKAN=OFF`；vcpkg_installed 目录/状态/Depends 无
  SDL 且含 ffmpeg/freetype 等 24 个包；compile_commands 无 `/sdl3/`/旧宿主源/
  `_KRKRWGPU3_USE_SDL3`/`KR_ENABLE_VULKAN=1` 且含 native_entry/audio_aaudio/
  software_output；build.ninja 的 `libkrkrwgpu3.so` 链接块与链接映射无 SDL；
  dist 单库 SHA/runtime 标记/ELF 对齐/Build ID/NEEDED/动态符号与 `.sym` 无 SDL；
  APK 的 `lib/` 仅 `arm64-v8a/libkrkrwgpu3.so`、classes*.dex 无
  `Lorg/libsdl3/`/`SDLActivity`/`SDLThread`/`SDLSurface`/`org.libsdl3`、assets
  非空且无 SDL 名、APK 内 ELF 同样无 SDL。脚本先屏蔽 `krkrwgpu3`/`krkrwgpu3`
  合法名称再搜索 `SDL`，避免把仓库/库名误判为 SDL。
- CI 单库流水线与负向自测（05）：`.github/workflows/native-runtime.yml` 仅手动触发，
  `verify-c` 从干净目录构建 C 组（`KR_NATIVE_HOST=ON`、`KR_ENABLE_RUST=ON`、
  `KR_ENABLE_WGPU=ON`、`KR_ENABLE_VULKAN=OFF`，核对 `USE_SDL3=OFF`），`verify-d`
  只验证 D 组（`KR_ENABLE_WGPU=OFF`）且不上传发布，`redownload-verify`/`publish`
  在下载后再次按白名单复核。`runtime.md` 记录 `Platform:`、`Minimum:`、
  `Host constraints:`、`Fallback:` 等字段。打包与校验只接受
  `libkrkrwgpu3.so`、`SHA256SUMS`、`runtime.md` 三个普通文件（无符号链接/额外文件），
  `SHA256SUMS` 恰好一行 `libkrkrwgpu3.so`；`check-native.py --dist-only --dist DIR`
  可在没有构建目录时复核下载产物。负向自测：
  `bash script/test-native-guards.sh "$BUILD" "$DIST" [check-native 可选参数...]`
  会篡改 dist 副本（额外文件、旧 `libSDL3.so`、错误哈希、额外校验行、非 AArch64
  ELF、缺失 runtime 标记、符号链接），要求全部被 `check-native.py` 拒绝。
- 完整游戏隔离验证（G2《猫娘乐园1》）：只把只读源的 XP3、patch.tjs、plugin
  复制到 `files/fixture`，不读取/复制原 `savedata` 与 `全cg存档·`，每组前清空隔离
  `savedata`；C（wgpu）与 D（software）分别安装对应宿主 APK 启动，走语言确认→
  GAME START→第一章剧情→Q.S 快速存档（生成隔离 `data100.bmp`/`datasc.ksd`/
  `datasu.ksd`）→Q.L 快速读档并恢复剧情→BACK 退出；同时用 `run-as cat
  /proc/<pid>/maps` 断言映射无 `libSDL` 且含 `libkrkrwgpu3.so`。`software.py`
  也新增进程映射无 SDL 断言。

## JNI、代际与线程约定

- `nativeHostAttach(AssetManager)` 在 UI 线程调用，保存 JavaVM、Activity 与
  AssetManager 全局引用、类/方法缓存，返回递增的宿主代际 `gen>0`（绑定前
  先回收旧引擎线程）。
- `nativeHostStart(gen, argv)` 校验代际且只允许启动一次；argv 直接是
  `["krkrwgpu3", ...]`，对应 C++ `argc/argv`。唯一引擎线程运行 Rust 会话循环：
  `kr_session_start` 后循环 `HostTick()` 与 `kr_sched_next_wait_ms()` 上限 16 ms
  的 `platform::WaitEvent`；Input/生命周期事件经 `kr_session_post` + `Wake`
  直接进入 Rust 队列，原生平台队列始终为空。
- `nativeHostDestroy(gen)` 幂等：请求停止会话、唤醒调度等待与 `wg::Prepare`
  的启动等待、取消本代 UI 请求（通知 Java `hostCancelAll`）、使代际失效并释放
  Activity/AssetManager/类全局引用；旧代际的输入/结果回调在 C++ 全部拒绝。
  引擎线程句柄转交 detached joiner 线程回收，不在 UI 线程等待。
- 每线程经 `ScopedEnv` 获取自身 `JNIEnv`；只有自行 `AttachCurrentThread` 的
  线程负责 `DetachCurrentThread`。引擎线程全程保持附加。
- UI 请求生命周期在 `cpp/environ/common/HostUi*`（S5d）：`HostUiRequests` 按
  `kind`（0 输入/1 消息/2 菜单/3 文件）分配全局单调 `requestId>0`，`Complete`
  只接受首个匹配回调，`Wait` 在完成、`CancelAll` 或 `CancelDialogWait()` 为真时
  移除条目；`HostUi` 定义可替换 `Backend`（ShowInput/ShowMessage/ShowMenu/
  ShowFile/CancelAll/Dismiss）与公共 `TVP*` 弹框/菜单/文件选择实现。C 组
  `native_ui.cpp` 收敛为原生宿主后端（经 `native_jni` 调用 Java
  `hostShow*/hostCancelAll`，`nativeOnUiResult` 按代际校验后完成公共请求表），
  `CancelHostUiRequests` 先清本地等待再通知后端取消；确认、取消、dismiss、
  Activity 销毁只完成一次，迟到或重复回调被忽略。引擎线程以 20 ms 周期检查
  `CancelDialogWait()`，停止/销毁/BACK/quit 立即取消并返回取消结果。
- Surface：wgpu 路径由 `OutputLayer` 负责子图层 Surface 的创建/撤销与代际号，
  继续调用 `EngineOutput.offer/withdraw`；软件路径在需要时由
  `hostRequestSoftwareOutput(gen)` 在 UI 线程绑定 `SoftwareOutput` 到父
  SurfaceView 的 `SurfaceHolder` Surface（不创建子图层、不调用
  `Surface.release()`），并撤销已关闭的 wgpu 子图层。Activity 自己的
  `SurfaceHolder.Callback` 只调用 `nativeSurface(gen,w,h,destroyed)`，更新原子
  尺寸并投递 Resize 唤醒引擎。`QuerySize` 在尺寸为 0 时返回无效，调度器按
  `SIZE_INVALID` 等待；`wgpu` 与 `software::WakeStartupWait()` 启动等待可被
  `krkrwgpu3::RequestSessionStop()` 打断。
- 输入：触摸归一化到全屏 view 尺寸后逐指调用 `nativePointer`（0 Down、1 Move、
  2 Up、3 Cancel）；Move 遍历全部指针，Cancel 取消全部活跃指针。按键把 Android
  keyCode 映射到引擎沿用的 USB/SDL scancode 数值（A–Z→4–29、0–9→30–39、
  ENTER→40、ESCAPE→41、DEL/Backspace→42、TAB→43、SPACE→44、F1–F12→58–69、
  DPAD 上/下/左/右→82/81/80/79），BACK 转 Close 请求。IME 包装
  `InputConnectionWrapper`：`commitText` 经 `nativeText` 发送 UTF-8（标准 UTF-8
  与 JNI modified UTF-8 互转，支持中/日/假名与补充平面），`setComposingText`
  更新编辑框，`deleteSurroundingText` 每次删除发送 Backspace 42 down/up，
  `sendKeyEvent` 走同一按键映射或 BACK。
- 测试钩子（仅测试宿主）：`--es autoDrive dialogs|submenu|menu|ime|touch2`
  （`menu` 只点击 Parent/Leaf，供硬件 F1 用例）、`--ez imeTest true`、
  `--ez destroy true` + `--ei destroyDelayMs`、`--ez delayedSurface true` /
  `--ei surfaceDelayMs`。Activity 日志标签 `NativeHost` 记录每次请求的唯一完成
  （`finish request=... kind=... code=...`）。

## 未覆盖项与风险

- 未验证真实商业游戏、Live2D/GPU 网格、长稳与性能；这些沿用 A/B 组的既有验收项。
- 屏幕旋转、三指菜单、低位深度/离屏 Surface 撤销竞态不在 S4 验证范围；软件
  输出、黑边、透明与普通 SurfaceView 撤销同步见 S7 小节（API<29 仅 API 26 arm64
  模拟器验证，无 API 26–28 真机）。
- SAF 文件选择器只验证了请求通路与代码路径的编译接线，未在设备上覆盖系统
  选择器交互；真实 IME 软键盘布局与候选提交由 `imeTest` 直接调用 wrapper
  代替。
- 音频输出已由 S6 的 AAudio 后端替代静默桩并通过 `tests/session/audio.py
  --isolated --native-host` 覆盖并发三流/暂停恢复/seek/自然结束/停止释放与退出；
  耳机/蓝牙路由切换、音频焦点、视频音画同步、API 26–28 真机与长稳欠载对照仍未
  验证（S6 未覆盖项同样适用于 C 组）。S5a 平台时间/日志/CPU/平台名与屏幕查询由
  `tests/session/platform.py --isolated --native-host` 在 C 组覆盖，语言
  `TVPGetCurrentLanguage` 与 `TVPOpenPatchLibUrl` 无宿主错误路径以静态代码和
  A/B 兼容回归为准（无对应 TJS 入口）。
