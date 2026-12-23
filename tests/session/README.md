# R2 会话回归

> **legacy A/B 冻结说明（2026-12-19）**：本目录中的 `tests/session/host/`、`script/package-tyn.sh`、`android/sdk/` 旧宿主、`KR_RUST_LOOP`/`KR_ENABLE_VULKAN`/`USE_FFMPEG=OFF` 实验仅属 legacy A/B 兼容回归，不再扩展且不接入 CI。原生 C/D 请使用 [tests/nativehost/README.md](../nativehost/README.md) 及支持 `--native-host` 的脚本入口。

使用 JDK 17、NDK 28.0.13004108 和空闲的 arm64 测试机。仅使用自建脚本。
先按[契约构建说明](../render/README.md#r0-后端选择契约)配置启用 SDL_GPU 的测试目录。
以下命令从仓库根目录执行。先设置 ANDROID_SERIAL、ANDROID_NDK_HOME 和 TEST_BUILD。

```sh
cmake --build "$TEST_BUILD" --target session_contract stage_contract renderer_contract
bash script/package-tyn.sh "$TEST_BUILD" "$TEST_BUILD/dist"
javac -d "$TEST_BUILD/java-test" android/sdk/java/org/libsdl3/app/DialogResult.java tests/session/DialogResultTest.java
java -cp "$TEST_BUILD/java-test" DialogResultTest
```

将 session_contract 和 dist 内两库放到设备独立临时目录，在该目录运行
`LD_LIBRARY_PATH=. ./session_contract`，预期退出 0。覆盖早退、重复启动和清理、
通知先到、过期令牌、重复通知和停止唤醒。删除本次临时目录。

## SDK 宿主

测试宿主使用当前 SDK Java 与 Res，不依赖 TYN。仅 Debug，启动入口要求 DUMP 权限。
确认设备没有 `org.tvp.sessiontest` 再安装。脚本反复停止该包，覆盖它的私有测试文件。
不复用已有安装，不将测试包或日志加入仓库。

```sh
export SESSION_LIBS="$(mktemp -d)"
mkdir -p "$SESSION_LIBS/arm64-v8a"
cp "$TEST_BUILD"/dist/*.so "$SESSION_LIBS/arm64-v8a/"
android/gradlew -p tests/session/host assembleDebug --no-daemon
adb shell pm path org.tvp.sessiontest
adb install tests/session/host/build/outputs/apk/debug/SessionTest-debug.apk
python3 -B tests/session/check.py --isolated
adb uninstall org.tvp.sessiontest
```

每项用新进程检查日志哨兵，包含两种参数容器、三条渲染路径、模态循环、
启动期与定时器退出，以及输入框和消息框等待时销毁。首帧像素、实际存档、混淆、
TYN 宿主与旧版 Java 回调另测。保持新旧 SDK 与运行库配对。

## R4 输出、借用与触摸

在主机执行，clang++ 使用主机工具链。Rust 仅用于测试资源表与首帧模型。

```sh
clang++ -std=c++17 -pthread -fsanitize=address,undefined -Icpp/environ tests/session/output_contract.cpp -o "$TEST_BUILD/output"
"$TEST_BUILD/output"
rustc +1.96.0 --edition 2024 --test tests/session/resources.rs -o "$TEST_BUILD/resources"
"$TEST_BUILD/resources"
```

独立宿主卸载前执行 `python3 -B tests/session/touch.py --isolated`。
在宿主 Surface 内按 640×360 居中视口生成四组按下及抬起，逐个检查 TJS
onMouseDown 坐标，允许两像素误差。不要在测试时触摸设备。

## 追加会话用例

在同一测试包卸载前分别执行下列脚本，均须独占测试进程。

```sh
python3 -B tests/session/dialogs.py --isolated
python3 -B tests/session/startup.py --isolated
```

前者使用 Android 10 以上测试宿主自己的窗口视图，点击输入确认与取消、
自定义消息框第二个按钮，发送 F1 后依次点击父菜单与子项。核对 TJS 的字符串、
void、按钮索引与一次 onClick。后者核对无窗口自动退出及宿主销毁时模态循环退栈。
session_contract 同时检查用户消息批次内再投递，TVPBreathe 嵌套处理与下一轮顺序。

## R6A 准入复查

仅在闲置的横屏测试机、已安装的独立调试宿主上运行
`python3 -B tests/session/resume.py --isolated`。每组启动自建色块动画，分别检查
SDL_GPU Vulkan 直出和 CAS。每组按 Home 再恢复原任务十次。检查同一进程、
一次脚本启动、Surface 销毁与重建、真实驱动和滤镜。前台恢复命令返回一秒后开始
检查日志与画面。原始 RGBA/RGBX 截图只在内存采样红块、蓝块和背景，每通道允许
误差 5。检查点不能排除更短的黑闪或证明动画持续更新，也不验证滤镜锐化效果。

## 隔离场景计时

另用空白的测试安装。按上面的契约构建配置加上 `-DKR_SCENE_TRACE=ON`，
重新构建、打包两库并组装调试宿主。该开关由 tests/render/contracts.cmake
注入，仅限单 SDLThread、无模态重入的 Android 场景。用自建脚本或获准使用的
样本副本填充私有 files/fixture，另建空 savedata，不复制原档。不要同时运行
会写入 startup.tjs 的其他测试。设定 ANDROID_SERIAL 后从仓库根目录执行

```sh
adb shell am start -W -n org.tvp.sessiontest/.Probe --es renderer vulkan
# 到达目标场景、确认实际后端后
python3 -B tests/session/scene.py --seconds 10
```

重复时先停止测试进程，保持场景、显示和滤镜条件相同。结束后卸载测试宿主。
帧间隔来自 SurfaceFlinger 的同一 BLAST 层。KRScene 统计使用该时窗内完整的
约一秒周期，单位为微秒，按实际提交调用次数折算毫秒。两组帧数不必相等。
run 包含图层更新 compose 和窗口更新 upload，cpu 仅为 compose 的当前线程
CPU 时间。mirror、bytes 仅计 Vulkan 后端请求 SDL_UpdateTexture 的时间和
字节数，可能包含其他纹理。begin 仅计 Vulkan，draw 含钩子，present 为呈现
调用耗时。各项有包含关系，不能直接加总，也不代表 GPU 执行时间。

## 恢复时的短暂黑帧

只在空闲、横屏、无敏感通知的专用测试机使用。按上节启动时追加
`--ez traceResume true`。选择中央非黑的静态图和动画页，分别执行

```sh
python3 -B tests/session/flash.py --isolated --cycles 3
adb logcat -d --pid="$(adb shell pidof org.tvp.sessiontest)" -s KRResume KRFirst
```

每轮 Home 后回到同一进程并检查 Surface 销毁与重建。需 adb、ffmpeg 及支持
screenrecord 原始 H.264 输出的设备。5 秒全屏录制仅在内存中处理，统计整屏和
中央半宽半高内至少 98% 灰度不超过 8 的解码帧。包含桌面和系统切换动画，不能
把帧数换算成毫秒。结束时仍在游戏前台，测试后停止并卸载独立宿主。

KRResume 在再次 onResume 返回后对 SDL SurfaceView 异步 PixelCopy 约 1.5 秒。
first 和 firstLit 是第一次成功、第一次中央有内容的回调延迟（毫秒），-1 表示
未观测到。empty 为暂时无数据，invalid 含 Surface 未就绪，dark 才是读到近黑。
KRFirst 是测试内核输出代际改变后首次成功呈现所在 tick 的耗时（微秒），
不保证已经上屏。before 含 onPaint，layers 计 InternalComplete2，mesh 和 rect
分别计后端 DrawMesh 和 LayerDrawRect，可能嵌在上述阶段内。采样会扰动时序。

### 静态恢复回归

仅在全新、可丢弃的测试安装上执行 `python3 -B tests/session/resume.py --isolated --static`。
与原动画测试一样，这会写入测试包私有 startup.tjs。关闭脚本定时器，直出与 CAS
各恢复 10 次。每轮核对进程、启动次数、Surface、滤镜及色块，并检查 PixelCopy
首个有内容回调早于 250 ms，成功采样中没有中央近黑。阈值用于 TB375FC 区分正常
启动与漏等一个 500 ms 保活周期，不是跨设备验收预算。原动画命令保持不变。

## 实验性 wgpu 直出

单独配置 arm64 目录，使用 rust/presenter 的工具链和 Android 目标。
在上文 SDK 宿主安装步骤前执行以下构建。

```sh
cmake -S . -B "$TEST_BUILD" -DKR_ENABLE_WGPU=ON -DKR_ENABLE_RUST=OFF -DKR_ENABLE_VULKAN=OFF
cmake --build "$TEST_BUILD" --target krkrwgpu3 session_contract
bash script/package-tyn.sh "$TEST_BUILD" "$TEST_BUILD/dist"
```

使用 API 29+ 横屏平板，安装后将 check.py 命令换成
`python3 -B tests/session/wgpu.py --isolated`，完成后卸载。
检查 Vulkan 后端、四角触摸与退出、静态三色块跨三次 Home 恢复、游戏纯黑帧、
不传 `-render` 时默认走 wgpu，以及刻意跳过 EngineOutput 绑定时启动前回退到
software。宿主渲染契约只接受 `wgpu` 与 `software`（含旧别名 `sw`）；其他值与
旧参数记录警告后落到默认后端。SDK 的 KRKRActivity 在请求或默认 wgpu 时自动绑定
EngineOutput（API 29+，非 wgpu 内核缺 JNI 符号时忽略），测试 Probe 仅在
`wgpu-no-output` 用例通过 `shouldBindEngineOutput` 跳过。测试包会覆盖自身测试目录。
不要在非 wgpu 内核上手动要求测试宿主绑定 wgpu JNI。无 SDL 的独立呈现器另见
[原生窗口测试](../native/README.md)。

用已加载 tests/render/contracts.cmake 的独立目录加 `-DKR_TEST_WGPU_RETRY=ON`，
重新构建、打包和安装，执行 `python3 -B tests/session/wgpu.py --isolated --retry`。
此项仅在测试内核链接时拦截每代第一次上传，要求每代恰好一次拒绝、一次恢复，
并重新检查无定时更新的静态画面。完成后卸载并关闭该选项。
普通包在持续动画场景下可执行
`python3 -B tests/render/frame_intervals.py --serial "$ANDROID_SERIAL" --wgpu --seconds 10`。
要求有且仅有一个匹配的子图层，历史丢失或层被替换时丢弃样本。

F 组将 KR_ENABLE_RUST 改为 ON，另构建并在设备执行 rust_contract。
确认同一进程先后报告 `Rust scheduler ABI v1 probe passed`、`KR wgpu ready: Vulkan`
和 `Render backend initialized: wgpu`。仅调度时不启用 KR_ENABLE_WGPU，
Cargo 根目录用 rust，组合时用 rust/presenter 的 scheduler feature。

## S1 参数绑定矩阵

使用已安装的独立会话测试包（`SESSION_LIBS` 为含 wgpu 内核的构建）、API 29+ 设备，
设置 `ANDROID_SERIAL` 后从仓库根目录执行

```sh
python3 -B tests/session/renderer_args.py --isolated
```

脚本覆盖 30 个用例：原有 25 例（两种参数容器、无参、wgpu、software、sw、旧 GL 别名
与未知值、重复、分离式参数、`--render` 归一和 `--` 终止）加上空值 `-render=`、
大小写 `-render=WGPU`、裸 `-render` 后接选项、裸 `-render` 后接 `--` 和
`-render=software -render` 五例。S0 记录的 9 例失败（opengl/gl/gpu/vulkan/unknown、
dup-wgpu-opengl、dup-wgpu-software、sep-bare、stop-software）已由 S1 统一判定修复：
Java `KRKRActivity` 改用 `RendererArgs`，与原生 `TVPInitProgramArguments`、
`TVPGetCommandLine` 按相同的归一、折叠、`--` 终止和首匹配规则得到请求值与有效值。
从 S1 起 30 例全部预期通过。脚本读取 `KRKRWGPU3`、`SDL/APP`、`KRKRActivity`、`KRWgpu` 日志并逐例
断言原生 `Render selection: requested=... effective=...`、`Selected Render`、
`Render backend initialized`，Java `renderer requested=... effective=... bind=...`，
`EngineOutput attach ... accepted=...`/`revoke`，`KR wgpu ready: Vulkan`，
启动回退行缺失，以及 `Unsupported renderer` 与各例期望一致；只输出摘要、不保存原始
日志，结束后停止测试包。

主机 JVM 单测直接校验 `RendererArgs` 的解析矩阵（复用 DialogResultTest 的目录约定）：

```sh
javac -d "$TEST_BUILD/java-test" android/native/java/org/tvp/krkrwgpu3/RendererArgs.java tests/session/RendererArgsTest.java
java -cp "$TEST_BUILD/java-test" RendererArgsTest
```

## S0 基线指标

同一独立测试包与 API 29+ 横屏设备上独占测试进程并设置 `ANDROID_SERIAL` 后执行

```sh
python3 -B tests/session/baseline_metrics.py --isolated
```

可选参数及默认值：`--renderer wgpu`、`--seconds 60`、`--static-seconds 10`、
`--cycles 10`、`--cold-runs 3`、`--input-runs 5`、`--exit-runs 3`、
`--only cold,static,input,animation,resume,exit`。脚本只写测试包私有
startup.tjs，不接触游戏资源或存档，不保存原始日志，结束时 force-stop 测试包。
输出均为 key=value，失败退出非零；时间单位为 ms，内存为 MB：

- cold：每次停止进程、清日志并采样设备时钟后执行 `am start -W`，报告 am
  TotalTime、启动到后端初始化/首次呈现的设备时钟日志差值，取中位数。
- static CPU：关闭定时器的静态场景预热后，按 /proc/pid/stat 的 utime+stime
  ticks 与 CLK_TCK 计算相对单核的百分比。
- 内存：dumpsys meminfo App Summary 的 TOTAL PSS/RSS 加 /proc/pid/status 的
  VmRSS/VmHWM（KiB 换算 MB）。
- 输入至新呈现：前台静态场景点击屏幕中心，轮询 SurfaceFlinger `[BBQ] TVP wgpu`
  子层 latency 直到出现更新的呈现时间戳；含 adb 往返，是上限，SF 侧输入对齐未测。
- 连续动画：复用 frame_intervals.measure 采样指定秒数，报告帧数、>100 ms 间隔和
  P50/P95/P99/max。
- Home 恢复：静态场景加 `--ez traceResume true`，Home 后恢复；要求同一 pid、
  脚本只启动一次、每代一次代次日志。restore_ms 为 am TotalTime，present_ms 为
  生成日志 epoch 差（含 adb 启动延迟）。wgpu 子图层下旧 ResumeTrace 的
  first/firstLit 未测（PixelCopy 读父 SurfaceView），原值照常输出，恢复以
  restore_ms/present_ms 与上述日志为准。
- 退出：动画场景加 `--ez destroy true`，每轮核对各标记恰好一次，记录
  onPause→KRKRWGPU3 quit successfully!→Finished main function 及 onPause→onDestroy
  的日志差值并取中位数；Android 16 会缓存 finish 的进程，不等 pid 消失，结束后
  force-stop 清理。

## S1b 公共会话/输入协议

`cpp/environ/common` 保存平台无关协议，不包含 SDL 头文件或 SDL 类型：
`EngineResult.h` 定义继续、正常结束与失败；`EngineEvent.h` 定义指针点击/移动/取消、
键盘、文本、关闭、尺寸、前后台与设备丢失/重置事件，携带单调时间（纳秒）、设备与
指针 ID、输入阶段、归一化坐标空间及拥有的文本副本；`EngineSession.h` 声明中性
`StartEngine`/`HandleEngineEvent`/`TickEngine`/`DestroyEngine` 与停止查询；
`SessionWait.h` 与 `OutputSnapshot.h` 为原 SDL 目录迁入的可复用等待与坐标快照；
`EngineInput.h`/`EngineInput.cpp` 保留原触摸状态机与事件翻译，经 `EngineEventHost`
回调取得游戏像素映射、窗口逻辑尺寸、菜单与生命周期处理，输入状态仅由引擎线程访问。
SDL 类型转换、线程归属/队列与生命周期直通保留在 `cpp/environ/sdl3/EngineSession.cpp`；
窗口/平台准备与 `PlatformView.h` 非循环操作在 `cpp/environ/sdl3/sdl3_platform.cpp`；
`cpp/environ/sdl3/sdl3_entry.cpp` 保留启动核心、单次推进、销毁与模态重入。

公共协议可在不含 SDL 头文件搜索路径的主机直接编译运行契约（覆盖结果枚举、
事件文本副本与字段、SessionWait 令牌/停止/重复完成、OutputSnapshot 四角与代际/
尺寸/非 drawable 分支及布局静态断言）：

```sh
clang++ -std=c++17 -pthread -Icpp/environ tests/session/protocol_contract.cpp -o /tmp/protocol_contract
/tmp/protocol_contract
```

`tests/session/output_contract.cpp` 的包含路径改为 `common/OutputSnapshot.h` 与
`sdl3/SurfaceGate.h`；`tests/session/session_contract.cpp` 改为包含
`common/EngineSession.h` 与 `common/SessionWait.h`，SDL 适配器的早退、重复启动、
TVPBreathe 与清理断言保持不变。

## S3 Rust 帧调度与独立循环

B 组默认启用 Rust 帧调度（`-DKR_RUST_SCHEDULER=ON`，仅 `KR_ENABLE_RUST=ON` 的
arm64 构建生效）。每轮由 Rust 根据停止、终止、呈现中、后台、重试等待、GL 上下文
丢失、尺寸无效等标志决定推进、等待或失败，并管理 `present`/500 ms 保活、首次两次
16 ms 后 500 ms 最多 9 次的重试、输出代际重置、无窗口与致命失败区分以及推进/排队
统计；C++ 只执行窗口、引擎与后端调用。`-DKR_RUST_SCHEDULER=OFF` 回退 S2 单步：
Rust 会话仍存在，但 `TickEngine` 使用原 C++ 计数与延迟逻辑。

独立 SDL 变体使用单独 CMake 目录并开启 `-DKR_RUST_LOOP=ON`（要求 arm64
`KR_ENABLE_RUST=ON` 且 `KR_RUST_SCHEDULER=ON`，默认关闭）。该变体不编译
`SDL_AppInit/AppEvent/AppIterate/AppQuit`，由 `EngineSession.cpp` 经普通
`SDL3/SDL_main.h` 导出 `SDL_main`，以 Rust 决策驱动平台泵循环：轮询/等待平台事件
或内部推入的 SDL 用户唤醒事件，处理 TERMINATING/Close 后进入 `HostTick()`，并用
`kr_sched_next_wait_ms` 决定有界等待（停止时为 0）。`TVPDrawSceneOnce`、
`CancelDialogWait` 和 `StartEngine` 首次迭代走同一 `HostTick`/`HostEvent` 与平台
泵路径；`contracts.cmake` 在该变体不生成依赖 `SDL_App*` 的 `session_contract`，
其余目标（`krkrwgpu3`、`renderer_contract`、`rust_contract`、`stage_contract`）
保持。打包与宿主装配步骤与 S2 相同，但在独立构建目录重新打包两库并重装测试宿主，
不得在回调包与 loop 包之间混装 `libkrkrwgpu3.so`/`libSDL3.so`。之后可在该包上执行
`wgpu.py`、`renderer_args.py`、`dialogs.py`、`startup.py`、`scheduler.py` 与
`baseline_metrics.py` 回归，日志标记保持一致。

在上述独立测试包（回调或 loop 变体，渲染器 wgpu）上执行：

```sh
python3 -B tests/session/scheduler.py --isolated
```

脚本只输出摘要、失败退出非零，结束时 force-stop 测试包。依次检查：启动动画场景
并等待首帧日志；抓取至少两行 `KRSched` 汇总，要求 `rounds` 与 `presents` 增长，
每行稳定包含 `KRSched rounds= presents= retries= advance_us= queue_us= reason=
wait_ms= next_deadline_ms=` 字段；按 Home 1.2 s 后 `--activity-single-top` 恢复，
要求同一 pid、`Startup script ended.` 仅一次、出现 generation 2 且 `KRSched` 继续；
以 `--ez destroy true` 启动后在约 0.3–0.5 s 按 Home，约 4 s 后核对 `onPause()`、
`onDestroy()` 与 `KRKRWGPU3 quit successfully!` 各一次（后台停止，Android 16 可缓存
进程，不要求 pid 消失）；最后启动启动期 `showModal()` 且 `destroy=true` 的场景，
核对嵌套期间退出正常并完成清理。`KRSched` 的 `advance_us` 为窗口内最近一次推进
耗时，`queue_us` 为累计最大事件排队延迟，`wait_ms` 为当前有界等待上限，
`next_deadline_ms` 为绝对单调时钟毫秒，`reason` 为最近决策/上报原因名，
`retries` 为累计失败呈现上报次数。Rust 调度契约另见
[渲染契约说明](../render/README.md#s3-rust-帧调度契约)。

## S5a 平台时间与工具（公共实现）

S5a 将 `TVPConsoleLog`、`TVP_stat`、`tTVPScreen`、`TVPGetPlatformName`、
`TVPGetCurrentLanguage`、`TVPOpenPatchLibUrl`、`TVPGetRoughTickCount`/
`TVPGetTickCount`、CPU 检测与 `TVPExitApplication` 迁入 `cpp/environ/common/`
（`PlatformServices.h`、`PlatformLog.cpp`、`PlatformInfo.cpp`、`PlatformTime.cpp`、
`CpuInfo.cpp`），A/B/C 三组共用无 SDL 实现；原 `Platform.cpp` 与
`sdl3/sdl3_utils.cpp` 已从源清单删除。日志统一写入 logcat 标签 `KRKRWGPU3`；
A/B 中仍由 SDL 自身输出的 Java/`SDL_Log` 行保留 `SDL`、`SDL/APP` 标签，
回归脚本同时读取两类标签。`tTVPScreen` 通过 `TVPGetWindowSize` 取窗口逻辑
尺寸并在无效时回退 1280×720。`TVPOpenPatchLibUrl` 无宿主时记录
`TVPOpenPatchLibUrl: no host activity` 并返回；C 组在有效宿主代际下经
`native_jni` 以 `ACTION_VIEW` 打开，A/B 无平台钩子时同样显式失败。

在已安装的独立测试宿主（`org.tvp.sessiontest`，含 wgpu 内核）上设置
`ANDROID_SERIAL` 后执行：

```sh
python3 -B tests/session/platform.py --isolated
```

脚本只写测试包私有 `files/fixture/startup.tjs`，结束后 force-stop 清理，不访问
游戏资产。默认连续两次冷启动 Probe；每次核对 `S5-TICK start end delta` 单调且
`delta` 在 150–800 ms、连续 `S5-RAPID` 不倒退、`S5-LOG 中文テスト` 在 `KRKRWGPU3`
标签下恰好一次、超过 2048 字节的 `S5-LONG ... 終` 完整输出、启动日志含
`CPU Vendor:`/`CPU cores:`/`CPU RAM:`/`CPU features:` 各一次，
`System.platformName` 为 `Android` 且 `processorNum>=1`、`screenWidth/Height>0`，
并以 `destroy=true` 安全退出且 `KRKRWGPU3 quit successfully!` 恰好一次。C 组原生
宿主同脚本加 `--native-host` 运行（包名 `org.tvp.nativehost`），检查项一致。
`System.language` 未在 TJS 暴露，语言与 `TVPOpenPatchLibUrl` 无 Activity 路径以
静态代码检查为准；`TVPGetCurrentLanguage` 读取
`persist.sys.locale`/`ro.product.locale`，缺省 `en_US`。

## S5b 线程与同步（公共实现）

S5b 将线程/同步服务迁入 `cpp/environ/common/Threads.cpp`，A/B/C 三组构建共用该
无 SDL 实现（源清单统一引用 `common/Threads.cpp`，原 `sdl3/sdl3_thread.cpp` 与
`native/native_thread.cpp` 已删除）。实现基于 `std::thread`、`std::mutex`、
`std::condition_variable` 与原子操作，保持 `PlatformThread.h`/`PlatformMutex.h`
接口：`tTVPThread` 默认 Suspended，Resume 后执行 Execute/OnExit，析构会唤醒未
Resume 的等待线程并安全 join，`WaitFor`/`StopThread` 串行 join 且自等待直接返回；
`tTVPThreadEvent` 的 timeout=0 为无限等待；`tTJSCriticalSection` 同线程重入返回
false，`tTJSUniqueLock` 正确维护 lock/unlock 状态；`tTVPCondition` 在等待期间清除
owner 并在重新持有锁后恢复（异常路径同样保持锁状态）；退出回调在互斥保护下复制
列表后调用。Sleep 以唤醒代际与 Terminated 谓词等待，避免通知早于进入等待而丢失；
条件等待由调用方按谓词循环容忍虚假唤醒/早醒。

主机契约测试自包含，在测试文件内提供 `TVPInternalError`、`TVPGetProcessorNum`、
`TVPThrowExceptionMessage`、`TJSAllocVariantString`、`tTJSVariantString::Release`
的最小链接桩，覆盖递归锁与跨线程互斥、`tTJSUniqueLock` lock/unlock 转移、
`tTVPCondition` 超时/notify_one/notify_all/等待期间释放临界区/owner 保持/早醒循环、
`tTVPThreadEvent` 超时/Set 唤醒/连续 Set、`tTVPThread` 默认 Suspended/Resume/
OnExit/WaitFor/StopThread/Sleep 跨线程唤醒/自等待/未 Resume 析构、线程标识唯一
稳定、自旋锁互斥、`TVPExecThreadTask` 调用计数与 `TVPGetThreadNum` 合理范围，以及
退出回调恰好执行一次。预期输出 `ThreadContract passed`：

```sh
clang++ -std=c++17 -pthread -fsanitize=address,undefined \
  -Icpp/environ -Icpp/core/main -Icpp/core/utils -Icpp/tjs2 -Icpp/tjs2/native \
  -Icpp/core/render -Icpp/core/msg \
  tests/session/thread_contract.cpp cpp/environ/common/Threads.cpp -o "$TEST_BUILD/thread_contract"
"$TEST_BUILD/thread_contract"
```

三组构建须分别重建匹配的库与宿主；设备端回归沿用 `session_contract`、
`renderer_args.py`、`dialogs.py`、`startup.py` 等现有脚本。

## S5c 文件与资源（公共实现）

S5c 将无 SDL 文件/目录/路径实现迁入 `cpp/environ/common/FileStream.cpp`，A/B/C
三组共用同一份源码（原 `sdl3/sdl3_file.cpp` 与 `native/native_file.cpp` 已删除，
`unix/unix_file.cpp` 保留）。实现基于 POSIX
`open/read/write/lseek/fsync/ftruncate/stat/opendir/mkdir/remove/rename/getcwd`，
保持 `PlatformFile.h` 符号与 TVP 存储名语义，并在迁移时修正：
- `tTVPLocalFileStream`（`TVPCreateLocalFileStream`）：READ/WRITE/APPEND/UPDATE
  打开；WRITE 自动创建父目录；APPEND 支持新建文件，真实文件用 `O_APPEND`，
  内存回退在每次写入前定位到末尾以保持追加语义；UPDATE 打开现有文件；源内定义
  `_FILE_OFFSET_BITS=64` 使 32 位 ABI 也使用 64 位偏移；Seek
  支持 SET/CUR/END，失败返回 `(tjs_uint64)-1` 且位置不变；Read/Write 循环处理
  EINTR 与部分读写，EOF 返回 0；`SetEndOfStorage` 按当前位置截断（真实文件
  `ftruncate`，内存流调用 `tTVPMemoryStream::SetEndOfStorage`）；`Flush` 使用
  `fsync`。APPEND/UPDATE 打开失败且现有文件 `0 < size < 4 MiB` 时读入
  `tTVPMemoryStream` 并在析构时写回，写回失败只记录错误（不再从析构抛异常），
  0 字节或 ≥4 MiB 文件不进入 MemBuffer 回退并抛 `Cannot open storage`。
- 目录与路径：`TVPGetDefaultFileDir`（getcwd）、`TVPGetAppStoragePath`、
  `TVPCheckExistentLocalFile/Folder`（stat）、`TVPSearchPath`（`;` 分隔）、
  `TVPDeleteFile`、`TVPDeleteFolder`（lstat 递归删除）、`TVPRenameFile`、
  `TVPCopyFile`（单文件与目录递归复制，源不存在或打开失败返回 false）、
  `TVPListDir`、`TVPGetLocalFileListAt`（跳过 `.`/`..`，回调名小写化、保留原始
  `NativeName`，Mode 为 `S_IFDIR`/`S_IFREG`，时间取秒级 stat）、
  `TVPCreateFolders`（递归创建）。
- 边界不变：`unix/unix_file.cpp` 的 `tTVPFileMedia`（域/大小写不敏感本地名解析）、
  `TVPPreNormalizeStorageName`、`TVPTruncateFile`、文件属性与内存信息继续保留；
  APK 资源流 `GetResourceStream`/AAssetManager 仍由 `android/android_core.cpp`
  （A/B，`setNativeAssetManager`）和 `android/native/native_core.cpp`（C，宿主
  注册 AssetManager）提供，不经过本地文件实现。

设备契约 `tests/session/file_contract.cpp`（`contracts.cmake` 新增
`file_contract` 目标，`EXCLUDE_FROM_ALL`、`-UNDEBUG`、链接 `krkrwgpu3`，不含 SDL
头/库）在 `/data/local/tmp/file_contract_<pid>` 临时目录运行，结束递归删除，成功
输出 `FileContract passed`，失败输出 `FileContract failed: ...` 并退出非 0。覆盖：
递归建目录、空文件/二进制读写与 EOF、Seek 各 whence 与负偏移/边界、GetSize、
SetEndOfStorage 截断、Flush；WRITE 新建/覆盖、APPEND 追加/新建、UPDATE 修改/
截断，只读文件下 <4 MiB APPEND/UPDATE 的 MemBuffer 回退写回（含 SetEndOfStorage）
以及 0 字节/≥4 MiB 拒绝回退；中文/日文目录文件名读写与 `TVP_stat`；>4 GiB 稀疏
偏移写入/读回（失败时打印 skip）；改名、文件与目录递归复制、`TVPListDir`、
`TVPGetLocalFileListAt`、递归删除、默认目录与存储路径、`TVPSearchPath`、
`TVPTruncateFile`/属性与文件媒体大小写不敏感解析。

主机仅做语法自检（无需链接引擎符号）：

```sh
clang++ -std=c++17 -fsyntax-only \
  -Icpp/environ -Icpp/core/archive -Icpp/core/main -Icpp/core/utils -Icpp/core/msg \
  -Icpp/core/render -Icpp/core/script -Icpp/core/media/font -Icpp/core/media/image \
  -Icpp/core/media/movie -Icpp/core/media/sound -Icpp/core/utils/math \
  -Icpp/tjs2 -Icpp/tjs2/native -Icpp/plugins \
  tests/session/file_contract.cpp
```

A/B 设备运行（两库放同一临时目录，`LD_LIBRARY_PATH=.`）：

```sh
cmake --build "$TEST_BUILD" --target file_contract
DEV_DIR="/data/local/tmp/kr_file_contract_$$"
adb shell "mkdir -p $DEV_DIR"
adb push "$TEST_BUILD/file_contract" "$DEV_DIR/"
adb push "$TEST_BUILD"/dist/libkrkrwgpu3.so "$TEST_BUILD"/dist/libSDL3.so "$DEV_DIR/"
adb shell "cd $DEV_DIR && chmod 755 file_contract && LD_LIBRARY_PATH=. ./file_contract"
adb shell "rm -rf $DEV_DIR"
```

C 组从原生宿主构建目录取 `file_contract` 与 `libkrkrwgpu3.so`（无 SDL 库）同样推送
执行：`cmake --build "$BUILD_C" --target krkrwgpu3 file_contract`，将
`$BUILD_C/file_contract` 与 `$BUILD_C/libkrkrwgpu3.so` 推入上述临时目录后运行。
以 root 运行导致权限位不生效时，只读回退用例打印 skip 并继续；以 shell 用户运行
时完整覆盖。XP3/游戏存读档与 APK 资源流另由宿主与脚本回归验证。

## S5d UI 与 JNI（公共实现）

S5d 将 UI 请求生命周期与 TVP 弹框/菜单/文件选择实现迁入
`cpp/environ/common/HostUi.{h,cpp}` 与 `HostUiRequests.{h,cpp}`，A/B/C 三组共用：

- 请求表与后端：`HostUiRequests` 为线程安全 `mutex+condition_variable` 表，
  `Kind` 固定为 0 输入/1 消息/2 菜单/3 文件，`Begin(kind)` 分配全局单调
  `requestId>0`；`Complete(kind, request, code, text)` 只接受首个匹配且未完成的
  回调（重复、迟到、未知或 kind 不匹配回调忽略）；`Wait(request)` 以 20 ms 周期
  等待并在 `krkrwgpu3::CancelDialogWait()` 为真、`CancelAll()` 或完成时移除条目；
  `CancelAll` 清空并唤醒等待。`HostUi` 定义可替换的静态 `Backend`（ShowInput/
  ShowMessage/ShowMenu/ShowFile/CancelAll/Dismiss，线程安全注册/清理）以及公共
  `TVPShowSimpleMessageBox` 三个重载、`TVPShowSimpleInputBox`、`TVPInvokeMenu`
  （含子菜单递归与 captions/types/checked/origins 映射）、`TVPShowFileSelector`、
  `TVPShowDirectorySelector`（含 rootdir 前缀检查）、`StopMenuWait`/`StopFileWait`。
  后端发送失败即时 `Complete(-1)` 结束等待；`CancelAllRequests` 先清本地等待再调用
  后端 `CancelAll`，保证 Java dismiss 回调因请求已移除而被忽略（单次语义）。
- C 组：`android/native/native_ui.cpp` 收敛为原生宿主后端，静态注册 `Backend`，
  Show* 校验 `krhost::CurrentGeneration()` 后经现有 `native_jni` 调用 Java
  `hostShow*/hostCancelAll/hostDismissRequest`；`nativeOnUiResult` 校验代际与参数后
  完成公共请求表；`CancelHostUiRequests` 调公共取消，`RequestSessionStop` 仍立即
  唤醒等待。C 组仍无 SDL 源码、头、链接或 `SDL_*` 符号。
- A/B 组：新增 `android/android_host_ui.{h,cpp}`，在 UI 线程 `setNativeAssetManager`
  调用上下文缓存 `JavaVM*`、Activity 全局引用、`org.tvp.krkrwgpu3.HostUiBridge`
  类与静态方法 ID（避免跨线程类加载器问题），自管每线程 `ScopedEnv`（仅自附加
  线程脱离），不依赖 `SDL_GetAndroidJNIEnv`；`AttachHost`/`ReleaseHost` 按代际
  替换/释放 Activity 引用，旧代际或已释放宿主回调被忽略或找不到请求条目；
  提供强 `kr_platform_open_url` 经 Activity `ACTION_VIEW` 打开链接（无宿主仍由
  `TVPOpenPatchLibUrl` 记录显式失败）。`android_core.cpp` 去掉 SDL 头与 UI 函数，
  仅保留 `setNativeAssetManager`、`nativeRequestStop`、`GetResourceStream`、
  `TVPGetPackageVersionString`/`TVPGetOSName` 与新增 `nativeReleaseHost`。
  `sdl3_dialog.cpp` 已删除；`EngineSession.cpp` A 路径 `CancelDialogWait` 使用
  `platform::QuitPending()`，不再直接调用 SDL 事件泵函数。
- Java SDK：新增 `org.tvp.krkrwgpu3.HostUiBridge`，静态方法接收 Activity，任意线程
  可调用，内部经 `runOnUiThread` 显示 AlertDialog/SAF；Activity 为 null/正在结束/
  已销毁时立即完成取消一次；每个请求使用 `ConcurrentHashMap` + `AtomicBoolean`
  单次完成并回调 C++ `nativeOnUiResult(request, kind, code, text)`。输入框正/负
  按钮返回 0/-1 与文本；消息框按按钮数映射正/中/负或列表返回原下标（空数组默认
  `确定`）；菜单以 AlertDialog 列表呈现 NORMAL/CHECKBOX（`[x]`/`[ ]` 前缀）/
  SUBMENU（`" ▸"` 后缀）/SEPARATOR（跳过），保持原下标映射；文件选择按 mode
  0/1/2 启动 SAF 并用 `0x5500` 起请求码映射，`onActivityResult` 返回 URI 或 -1；
  `cancelAll`/`cancelRequest` 完成 -1 且仅一次。`KRKRActivity` 在 `stopSession`
  与 `onDestroy` 调用 `HostUiBridge.cancelAll(this)`，`onDestroy` 调用
  `nativeReleaseHost()`（旧库缺符号时捕获 `UnsatisfiedLinkError`），并覆盖
  `onActivityResult` 先转发 `HostUiBridge.onActivityResult`；`KRKRCall.java` 已删除。
  `tests/session/host/.../Probe.java` 仅让点击
  文本匹配兼容子菜单 `" ▸"` 后缀；`consumer-rules.pro` 的
  `org.tvp.krkrwgpu3.**` 已覆盖新类。
- 残留与兼容：A/B 仍保留 `SDLActivity`、SDL 窗口/输入与 SDL 事件泵（B 组
  Rust 循环除外；音频已由 S6 AAudio 后端替代），但 `android_core.cpp` 已无 `SDL_GetAndroidJNIEnv`、
  `SDL_ShowMessageBox`、`SDL_ShowOpenFolderDialog`、`SDL_ShowSaveFileDialog`
  引用；`nm -D` 应无这些 SDL UI/JNI 符号导入。SDK Java 有新增类与行为变更，TYN
  需单独同步宿主与混淆规则后再接入；C 组无 SDL 依赖。`DialogResult`
  仍保留供旧宿主/引用与既有单测使用。

主机请求表契约（仅编译纯请求表部分，桩 `krkrwgpu3::CancelDialogWait`）：

```sh
clang++ -std=c++17 -pthread -fsanitize=address,undefined \
  -Icpp/environ tests/session/hostui_contract.cpp \
  cpp/environ/common/HostUiRequests.cpp -o "$TEST_BUILD/hostui_contract"
"$TEST_BUILD/hostui_contract"
```

覆盖：kind 合法值/非法值拒绝、全局唯一递增 requestId、单次完成与重复/迟到/未知/
kind 不匹配回调忽略、其他线程完成时 Wait、`CancelDialogWait` 为真取消并清理、
`CancelAll` 唤醒等待并清空、多并发请求/多线程完成与等待、并发重复完成仅一次接受、
Wait/Complete 竞态与等待中 CancelAll。预期输出 `HostUiContract passed`。
A/B 设备回归沿用 `dialogs.py`、`startup.py`、`check.py`、`scheduler.py` 及
`tests/nativehost/check.py`（C 组 11 项）；重点验证输入确认/取消、消息按钮下标、
F1 子菜单、模态与输入/菜单等待中销毁、SAF 文件选择与 Activity 重建后的请求拒绝。

## S6 独立音频输出（AAudio）

S6 将 A/B/C 三组共用的音频输出迁移到 `cpp/environ/android/audio_aaudio.cpp`，
删除 `sdl3/sdl3_audio.cpp` 与 `native/native_audio.cpp` 静默桩；`sdl3_entry.cpp` 只保留
`SDL_Init(SDL_INIT_VIDEO)`（`SDL_Quit` 保留，用于视频/事件清理），不再调用
`SDL_INIT_AUDIO` 或任何 SDL 音频 API。未新增第三方依赖，不改 Cargo/vcpkg/Java。

### 选型比较

| 候选 | 接入与依赖 | 最低系统/ABI | 优点 | 代价/风险 | 结论 |
| --- | --- | --- | --- | --- | --- |
| CPAL | Rust crate，需新增 crates、锁文件、许可证、构建步骤与 C++/Rust 所有权桥接 | 视后端；Android 仍需 AAudio/OpenSL | 跨平台 Rust 统一接口 | 新增依赖与构建/许可成本，现有音频在 C++ 引擎线程，跨语言回调和队列所有权复杂 | 不采用 |
| Oboe | C++ prefab/Gradle 依赖，随 APK 打包 | API 16+（内部选 AAudio/OpenSL） | 自动兼容旧设备，封装延迟/路由 | 新增第三方库与打包/升级维护，最低 API 兼容收益不在当前验证范围 | 不采用 |
| AAudio | NDK API 26+ 系统库（`<aaudio/AAudio.h>` 类型/枚举），运行期 `dlopen`/`dlsym`，不直接链接 | Android 8.0/API 26+（可加载性保留 API<26） | 无第三方依赖；直接回调、延迟、欠载和流生命周期控制；多流由系统混音 | 需要自行处理 S16 转换、队列、延迟估算与旧系统降级；API 26 以下无输出 | **采用** |
| miniaudio | 单头 C 源码需 vendored，随项目维护 | 跨平台（Android 走 AAudio/OpenSL） | 单文件、接口完整 | 需要引入/维护第三方源码与许可证，重复封装 AAudio，当前只面向 Android | 不采用 |

### 后端设计与语义

- 动态加载：首次使用经 `dlopen("libaaudio.so", RTLD_NOW | RTLD_LOCAL)` 与
  `dlsym` 解析 `AAudio_*` 函数表（进程内单例，不 `dlclose`），失败只记录一次
  `AAudio unavailable: ... (requires Android 8.0 / API 26)`；`libkrkrwgpu3.so` 不新增
  `DT_NEEDED libaaudio.so`。`TVPInitDirectSound` 只预热该函数表并记录
  `AAudio init: libaaudio.so loaded`，`TVPUninitDirectSound` 安全无操作；缺少库时
  `TVPCreateSoundBuffer` 记录 `AAudio open failed: AAudio unavailable: ...` 并返回
  `nullptr`，引擎其余功能仍可用。最低支持记为 Android 8.0/API 26，C/D 验证 API 29+。
- 格式与打开：要求 1/2 声道、8/16/32 位（32 位可浮点）、采样率 1..192000；其他
  声道/位深/浮点组合记录 `AAudio open failed: invalid format ...` 并失败。每实例
  独立打开一个 OUTPUT/SHARED/PCM_I16 低延迟流，`ChannelCount` 等于源声道，
  `SampleRate` 优先源采样率；打开失败依次重试 `mode=none`（记录
  `AAudio open retry: ...`），源采样率非 48000 时再回退 48000（记录
  `AAudio rate fallback: source=<n> retry=48000 ...`），回退后流采样率与源不同则
  在生产者侧做线性重采样并记录实际速率。内部统一经 `TVPConvertPCMTo16bits`
  转换为 S16 交错（16 位整型走直通），不接受其他格式。
- 环形缓冲与队列：每实例预分配固定环形 S16 缓冲，容量取
  `max(256 KiB, bufcount * 8 KiB)`（TJS 4 块、视频 8 块均远小于 256 KiB），
  回调不分配、不阻塞；`AppendBuffer` 在调用线程锁内转换并写入，满则整体拒绝并
  保持计数一致；`GetRemainBuffers` 为已排队未消费的 AppendBuffer 块数，
  `IsBufferValid` 保持 `processed>0 || (processed+queued)<bufcount` 原语义。
- `GetCurrentPlaySamples` 单位：经核对 `tjsNativeWaveSoundBuffer.cpp:1958,2272,2585`
  使用处，返回值是**自上次 Reset 起已消费的源采样帧数**（sample granule 单位，
  与 L1 环形块索引 `offset / AccessUnitSamples % L1BufferUnits` 和
  `FilteredPositionToDecodePosition(offset)` 一致）。原 SDL 实现返回队列剩余字节
  除以 `BitsPerSample*Channels`（既非帧也非已播放位置），与 TJS 位置映射不符；
  AAudio 后端改为累计已消费帧，回退重采样时按源/流采样率换算。
- 回调：从环形缓冲按设备格式读取帧（S16），不足帧补零并累计 `underruns` 次数与
  `underrunFrames`（暂停/停止时不计数）；音量（0..1+ 乘法）和 pan（双声道左右
  平衡 `1-|pan|`，单声道只存储不改变声道；TJS `pan` 目前经 `BufferCanControlPan=false`
  的 3D `SetPosition` 路径，`SetPosition` 与原 SDL 一样为 no-op）在锁内应用；仅持有
  短互斥区，不持锁调用 AAudio API。传入 null 音频缓冲时使用 Init 预分配的
  scratch（析构前保留）。
- 延迟：`GetLatencySamples` 返回 `bufferSizeInFrames + framesPerBurst`（流采样帧），
  `GetLatencySeconds` 除以流采样率；流关闭或无数据时返回 0 并记录一次
  `AAudio latency unavailable: ...`。关闭日志中的 `latencyMs` 使用同一缓存公式。
- 生命周期：`Play` 首次对 OPEN 流调用 `requestStart`；暂停/恢复/停止改为回调层
  软件状态（`_playing` 原子标记）：`Pause` 仅置 `_playing=false`（回调输出静音、
  不消费队列、不推进位置），`Play` 遇已 `STARTED` 流仅恢复 `_playing=true`，不调用
  `requestPause`/`requestStart`，避免本机 AAudio 在低延迟流上停留 `PAUSING`/`STOPPING`
  与恢复超时；`Stop` 清空队列/计数并置 `_playing=false`；`Reset` 清空队列并递增
  seek 代际、保持原播放状态（回调只读当前代际的环形数据）。`Release`/析构先置
  `closing` 停止接收新数据，数据回调观察到 `closing` 后填零置 `closingObserved`
  并返回 STOP，析构等待 `callbackObserved` 或非运行状态且 `callbackActive==0`
  （上限 400 ms，超时记录 `AAudio release wait timeout ...`）后直接
  `AAudioStream_close`（不调用 `requestStop`，避免本机 STOPPING 停滞），迟到回调
  不会访问已释放内存。错误回调只记录 `AAudio error=<code>` 并标记失败（不调用
  AAudio 控制 API），数据回调随后返回 STOP 让流停止。
- 稳定日志（标签 `KRKRWGPU3`）：
  - `AAudio init: libaaudio.so loaded`
  - `AAudio open rate=<n> channels=<n> bursts=<n> bufferFrames=<n> mode=<low_latency|none|power_saving|unknown>`
  - `AAudio open failed: ...` / `AAudio open retry: ...` / `AAudio rate fallback: ...`
  - `AAudio reset gen=<n>`
  - `AAudio error=<code>`
  - `AAudio close submitted=<frames> played=<frames> underruns=<n> underrunFrames=<n> latencyMs=<x>`
    （`submitted` 为被接受的源采样帧，`played` 为已从环形队列消费并渲染的源采样帧，
    `underrunFrames` 为输出流静音帧数，`latencyMs` 为设备延迟估算）
  - `AAudio unavailable: ...`

### 设备测试脚本 audio.py

只在已安装的自建测试包私有 `files/fixture/` 写入 3 个用 Python 生成的 PCM16
WAV（440 Hz 单声道 44100 Hz 3.0 s、880 Hz 立体声 48000 Hz 1.4 s、220 Hz 单声道
48000 Hz 1.2 s）与 `startup.tjs`，不访问游戏资产，结束 force-stop；要求 API 29+
设备和已安装的 `org.tvp.sessiontest`（C 组为 `org.tvp.nativehost`，安装方式同
`tests/nativehost/check.py` / README）。从仓库根目录执行：

```sh
python3 -B tests/session/audio.py --isolated
python3 -B tests/session/audio.py --isolated --native-host
```

脚本以三次 `play()` 返回后的 `System.getTickCount()` 为计时零点，阶段阈值依次为
300/700/1000/1300/1800/2050/2450/2650/2800 ms；首帧初始化可能让首个 30 ms 定时器
回调延后到约 500 ms，因此短音效取 1.4 s/1.2 s 以保证并发位置、暂停/恢复和自然
结束采样落在播放期间，且首帧回绕边界（TJS L1 环 0.5 s）后仍有足够数据。

A/B 走 Probe（脚本用 `--es test dialogs --ez destroy true` 获得 Probe 现有的 5.5 s
销毁窗口；该测试名只触发 Probe 的 UI 自动点击助手，找不到匹配视图且不影响脚本），
C 组走 `NativeEngineActivity --ez destroy true --ei destroyDelayMs 6500`。脚本
覆盖并断言：三个 WaveSoundBuffer 同时 `open`/`play`（`A6-OPEN` 校验格式与总时长，
`A6-STATUS` 校验 play/stop 事件，`A6-POS` 校验并发的 3 个正播放位置）；暂停/恢复
（`A6-PAUSE`/`A6-UNPAUSE`、`A6-PAUSED-POS1/2` 间隔 300 ms 内位置基本冻结、
`A6-RESUME-POS` 继续推进）；自然结束（1.4 s/1.2 s 短音效在 1.8 s 前的
`A6-END tone2/tone3 status=stop`）；seek（`A6-SEEK`/`A6-SEEK-POS`：设置
`samplePosition=17640` 后位置回跳且从目标继续前进，并出现递增的
`AAudio reset gen=`）；停止、释放与退出（`A6-STOP`、`A6-FREED`、`A6-DONE`，
`WaveSoundBuffer.freeDirectSound()` 同步关闭三条流）。日志断言恰好 3 条
`AAudio open`（字段数字有效、声道 1/2、mode 合法）、3 条 `AAudio close`（解析
`submitted`/`played`/`underruns`/`underrunFrames`/`latencyMs`，要求
`submitted>0`、`played>0`、`played<=submitted`，单流欠载帧不超过
`max(4800, submitted*20%)`、总量不超过 `max(9600, totalSubmitted*20%)`）、
`KRKRWGPU3 quit successfully!` 与 `Startup script ended.` 各一次，无
`AAudio open failed`/`AAudio unavailable`/`AAudio error=` 及 FATAL/脚本错误。
脚本打印每条流的提交/播放帧、欠载次数与帧数、延迟 min/avg/max、reset 代际与
pos/sample 摘要供记录；AAudio 打开失败时打印 AAudio 日志摘录并以非零退出。

### 未覆盖项

- 真机未验证耳机插拔/蓝牙路由切换、音频焦点（来电/其他应用抢占）与通话音量
  路由；AAudio 错误回调只覆盖断开标记与日志路径，不自动重建流。
- 视频音频路径（`VideoPlayerAudio`）复用同一 iTVPSoundBuffer，但未在设备上做
  视频音画同步测量；`GetLatencySeconds` 仅基于流缓冲与 burst 估算，未用
  `AAudioStream_getTimestamp` 校准。
- 未在 API 26–28 真机验证实际出声（仅保留 dlopen 降级路径，要求 API 29+ 验证）；
  未做 20 分钟长稳/内存/句柄统计与声学采集，欠载和延迟只有脚本日志统计。
- 单声道流的 pan 不改变输出（仅存储）；TJS `pan` 属性当前走 3D `SetPosition`
  no-op 路径，`SetPan`/`GetPan` 仅由直接调用 iTVPSoundBuffer 的代码验证。
- 低延迟模式在无 MMAP 设备上会由系统降级为普通共享流（日志记录实际 mode），
  未对不同设备的实际输出延迟/欠载做跨设备对照。

## S7 原生软件输出（共享后端与 A/B 路径）

S7 将 CPU 图层合成与 SDL_Renderer 上屏分离：新增 `cpp/environ/PlatformSoftware.h`
与 `cpp/environ/android/software_output.cpp`（A/B/C/D 共用），以及
`android/native/java/org/tvp/wgpu/SoftwareOutput.java`（原生宿主普通 SurfaceView
的 SurfaceHolder 回调，可直接用于 API<29，不依赖 SurfaceControl）。`TVPSoftwareRenderBackend`
不再调用 SDL 纹理/呈现回调，而是在 `BeginFrame` 分配 RGBA 帧缓冲、把窗口纹理
（内部 CPU Texture，`UpdateWindowTexture` 按行列复制）与 overlay/目标以 CPU 缩放
合成到帧（正常窗口绘制沿用旧 SDL 颜色因子 ONE/ZERO 的 RGB 复制语义，保留 RGB-only
alpha=0 场景；`DrawWindowTextureScreen` 保持按 max(rgb) 键控合成），`EndFrame`
调用 `software::PresentFrame`。

- 呈现锁定：`software_output.cpp` 用 `ANativeWindow_lock` 取实际 buffer 的
  width/height/stride/format，检查 32 位 RGBA_8888/RGBX_8888 或 RGB_565（四舍五入
  量化），整缓冲填不透明黑，按 `min(bufW/srcW, bufH/srcH)` 居中适配，按行复制
  或最近邻缩放，再 `ANativeWindow_unlockAndPost`；成功锁必然配对一次解锁（含错误
  分支），失败的 lock 不调用 unlock；`shared_ptr<Window>` 保持 ANativeWindow 引用，
  互斥区外执行所有 ANativeWindow 调用。首次成功呈现记录
  `Software output window=<请求> buffer=<实际> stride=<n> format=<n>`；锁/解锁/格式
  错误按频率记录 `Software output lock/unlock failed` 或 `invalid buffer`。
- A/B SDL 宿主：`InitSoftwareRenderer` 从 `SDL_GetWindowProperties` 的
  `SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER` 取得 ANativeWindow 并
  `software::AttachNativeWindow`（acquire 引用），不再创建 SDL_Renderer 或
  SDL_Texture；`DestroyWindow`/`DestroyRenderer` 调用 `DetachNativeWindow` 配对释放。
  两个软件呈现分支只调用 `TVPRenderOnce` 并通过 `software::LastPresentOK()` 判断
  是否需要 `RetryPresent("native software present")`。`PlatformView.h` 与
  `sdl3_platform.cpp` 删除 `TVP*TextureBackend` 四个回调；A/B `SDL_` 未定义符号
  由 53 降至 42（所有 SDL_CreateRenderer/SDL_Render*/SDL_*Texture* 符号消失）。
  `wgpu.py --isolated` 的 `wgpu-no-output` 用例通过原生软件输出回退并采样 640×360
  三色块；TB375FC 上 SDL 窗口实际格式为 RGB_565（format=4），四舍五入量化后与
  参考色误差在既有 ±5 容差内。`renderer_args.py` 的 software 用例同时覆盖该路径。
- 原生宿主（C/D）见 `tests/nativehost/README.md` S7 小节：C 组 wgpu 启动失败在
  关闭交换链后经 Java `hostRequestSoftwareOutput` 撤销 wgpu 子图层并交付普通
  SurfaceView 的独立软件 Surface；D 组 `KR_ENABLE_WGPU=OFF` 显式/默认软件；统一
  真机脚本 `tests/nativehost/software.py` 校验颜色/方向/透明/黑边/触摸/恢复/退出。

## S8 无 SDL 构建与兼容包说明

`vcpkg.json` 将 `sdl3`/`sdl3-ttf` 移入 `sdl` feature，SDL Vulkan feature 仅在
`KR_ENABLE_VULKAN=ON` 的旧对照构建启用；根 `CMakeLists.txt` 在 `project()` 前决定
平台：非原生 A/B 构建自动启用 `sdl` feature，原生 `KR_NATIVE_HOST=ON` 强制
`USE_SDL3=OFF` 且不安装 SDL，构建树无 `sdl3`/`sdl3-ttf`。A/B 的 wgpu 分支不再给
SDL 窗口设置 `SDL_WINDOW_VULKAN`（画面经 EngineOutput Surface 呈现），因此 wgpu
构建仅依赖 SDL3 core。旧双库打包脚本 `script/package-tyn.sh` 保持原样并继续供
A/B 兼容包使用；原生单库打包/无 SDL 检查与完整游戏流程见
`tests/nativehost/README.md` 的 S8 小节（`script/package-native.sh`、
`script/check-native.py`）。
