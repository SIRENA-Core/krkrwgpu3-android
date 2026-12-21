# krkrwgpu3 真机渲染回归

> **legacy A/B 冻结说明（2026-12-19）**：本文档的 `tests/render/tyn/` TYN 宿主、SDL3/GLES 回归、`KR_ENABLE_VULKAN` 对照和 `script/package-tyn.sh` 流程属于已冻结的 legacy A/B 路线，仅用于本地兼容回归，不再扩展且不接入 CI。原生 C/D 测试见 [tests/nativehost/README.md](../nativehost/README.md)；C/D 的渲染/表层契约见 [tests/core/README.md](../core/README.md)。

这里的 `startup.tjs` 是自建 640×360 测试场景，左上红块、右下蓝块、中央白块每 33 ms 移动一次。用于检查方向、缩放、持续呈现和后台恢复。测试不依赖游戏资产。

## 构建隔离宿主

需要独立的 [TYN 工作区](https://github.com/SIRENA-Core/Tyranor-Next)，先按其构建说明准备 Siglus 等依赖。在 TYN 根目录执行以下命令，`KR` 指向本仓库的绝对路径。

```sh
export KR=/path/to/krkrwgpu3-android
TYRANOR_APPLICATION_ID=com.tyranor.next.krprobe TYRANOR_APP_LABEL=KRProbe \
  ./gradlew -I "$KR/tests/render/tyn/probe.gradle" :app:assembleDebug --no-configuration-cache
```

初始化脚本只为该包名的 Debug 构建提供受 `android.permission.DUMP` 限制的测试入口，遇到已有 Debug Manifest 时停止。它会占用 TYN 默认 Debug 输出路径，结束后重新执行常规构建。APK 默认使用 TYN 锁定的 Release，**本地编译内核不会自动生效**。运行前核对待测包名、两库哈希与滤镜桥身份。

## 在一台设备上运行

使用空闲测试设备。先确认没有同名应用，再安装。不要覆盖已有安装。

```sh
export ANDROID_SERIAL='<设备序列号>'
P=com.tyranor.next.krprobe
adb shell pm path "$P"
adb install app/build/outputs/apk/debug/app-debug.apk
adb shell run-as "$P" mkdir -p files/fixture
adb shell -T run-as "$P" tee files/fixture/startup.tjs < "$KR/tests/render/startup.tjs" >/dev/null
adb shell am start -W -n "$P/probe.RenderTest"
```

默认走目录入口和 GLES。每组先正常退出，必要时仅对测试包执行 `adb shell am force-stop "$P"`，避免复用上次的单实例宿主。启动命令可追加以下布尔参数。

| 参数 | 测试路径 |
| --- | --- |
| `--ez sw true` | 软件合成，独立记录 SDL 呈现驱动 |
| `--ez cas true` | GLES + CAS + 性能浮层，检查滤镜实际状态。软件模式忽略 |
| `--ez archive true` | 仅从测试包私有目录 `files/sample/data.xp3` 启动自备合法副本，使用该目录独立的 `savedata/` |
| `--ez direct true` | 直接传入测试脚本路径，单独排查入口问题，不计入目录基线 |

需验证 ANGLE 时按[实施方案](../../docs/Android渲染兼容性与Vulkan后端实施方案.md)限定测试包并恢复系统原值。观察引擎的 `OpenGL Vendor` 和 `OpenGL Version`，不能只看配置值。脚本、日志和截图均不得包含或上传商业游戏内容。

## 采样与判读

画面稳定后使用 Python 3.9+，每条路径至少冷启动三次。采样期间保持前台，禁止触摸或切换应用。

```sh
python3 "$KR/tests/render/frame_intervals.py" --serial "$ANDROID_SERIAL" --seconds 60
```

脚本只读 SurfaceFlinger 的实际呈现时间戳，按最近秩报告相邻帧间隔和超过 100 ms 的次数。它面向约 30 fps 的连续动画，不测冷启动、GPU 执行耗时或静止画面。采样窗口两端没有后续帧的停顿不能由间隔统计发现。设备不提供有效时间戳、窗口重建、历史丢失或画面中断时丢弃该轮。

另测静止场景时仅在测试副本中将 `probeTimer.enabled` 设为 `false`，确认前后台切换后两角颜色正确。检查进程未重启、恢复后未重复执行启动脚本。测试结束后清理本次安装的隔离包，避免保留游戏副本。

## 本地候选库与故障注入

先按正常配置生成独立的 Android arm64 Ninja 构建目录。普通候选库不传注入参数。**仅在专用测试目录**配置以下选项，CMake 缓存会保留这些值。不要分发注入产物。

```sh
cmake -S "$KR" -B "$TEST_BUILD" \
  -DCMAKE_PROJECT_krkrwgpu3_INCLUDE="$KR/tests/render/faults.cmake" -DRENDER_FAULT=2
cmake --build "$TEST_BUILD" --target krkrwgpu3
```

隔离宿主首次成功启动解压运行库后，可在其私有目录临时替换内核。先确认本机文件和设备端临时文件的 SHA-256 一致再改名。每轮重新启动后再次核对文件，若被重新解压覆盖则该轮无效。保持 SDL3 和 TYN 的身份检查不变。只使用前文安装的测试包。

```sh
P=com.tyranor.next.krprobe
D=files/engine_runtime/krkrwgpu3
adb shell am force-stop "$P"
adb shell -T run-as "$P" tee "$D/candidate" < "$TEST_BUILD/libkrkrwgpu3.so" >/dev/null &&
  adb shell run-as "$P" chmod 400 "$D/candidate" &&
  test "$(shasum -a 256 "$TEST_BUILD/libkrkrwgpu3.so" | cut -c1-64)" = \
       "$(adb shell run-as "$P" sha256sum "$D/candidate" | cut -c1-64)" &&
  adb shell run-as "$P" mv "$D/candidate" "$D/libkrkrwgpu3.so"
```

链接器只包装内核对 SDL 的直接调用。每组使用新进程和自建场景。除第 4 组外使用默认 GLES。

| RENDER_FAULT | 模拟条件 | 预期 |
| --- | --- | --- |
| 1 | 初始化绑定失败 | 启动脚本前回退到软件合成 |
| 2 | 前三次交换失败 | 同场景恢复，另测静态场景 |
| 3 | 第 32 次交换后持续失败 | 有限重试后显示错误，可退出 |
| 4 | SDL_RenderPresent 前两次失败 | 用 `--ez sw true` 或 `--ez vk true` 启动后恢复 |
| 5 | 2 秒后读不到当前上下文 | 报错退出，停止使用旧资源 |
| 6 | 初始 700 ms 像素尺寸为零 | 等待有效尺寸后呈现 |
| 7 | 创建 SDL_GPU 渲染器失败 | Vulkan 请求回退到 GLES |
| 8 | SDL_GPU 与 GL 绑定均失败 | Vulkan 请求回退到软件合成 |

## GLES 舞台接口 V1

[公开 C 头文件](../../cpp/core/render/krkrwgpu3_stage.h)由内核维护，TYN 在 `engine/src/main/cpp/` 保存同名副本。两边独立构建，升级前用 `cmp` 比较。此接口只覆盖 GLES 3。默认不注册，软件合成不调用。旧发布库没有此符号，宿主仍按已验证身份选择旧桥。

- 宿主在运行 SDL 主循环的同一线程调用 `krkrwgpu3_register_stage`，按版本、结构体大小、后端和能力位注册。表按值复制，回调代码必须存活到同一线程在帧间传入空指针注销。禁止抛异常、重入或跨线程操作 GL。
- PrePresent 执行后，`begin` 接收主图尺寸和物理窗口尺寸。主图不可用时传 0×0。返回 0 让本帧直出。接受时宿主提供自己的完整 RGBA8 帧缓冲，底边为 y=0，保留原合成的透明度和混合方式。颜色纹理及深度模板附件由宿主管理，内核只借用到本帧结束。
- 内核按原有顺序绘制下层、主图和叠加层。`mapRect` 将归一化窗口矩形转换为目标矩形，原始输入坐标与缩放不变。它只覆盖经合成器提交的绘制。直接绑定默认帧缓冲的第三方插件需单独验证。
- 每次接受后调用一次 `finish`。成功时宿主输出至默认帧缓冲，滤镜失败时画出未处理的完整画布。中断时取消本帧，SDL 仍唯一负责交换。`invalidate` 在 GLES 后端关闭前通知代际失效，宿主不能假定此时仍能删除 GL 对象。

使用 NDK 的 arm64 Clang 编译 [C 契约测试](stage_contract.c)。将可执行文件、同一构建的内核及配套 SDL3 放入设备上的独立临时目录，执行后删除该目录。测试检查版本、大小、后端、能力位、缺失回调、重复注册及解绑重装。它不创建图形上下文，另需按上文验证画面。

```sh
"$NDK_BIN/aarch64-linux-android28-clang" -std=c11 -Wall -Wextra -Werror \
  "$KR/tests/render/stage_contract.c" -L"$TEST_BUILD" -lkrkrwgpu3 -o stage_contract
# 设备临时目录内
LD_LIBRARY_PATH=. ./stage_contract
```

## Vulkan 候选

用 `-DKR_ENABLE_VULKAN=ON` 构建配对运行库，按 TYN 的候选构建说明打包到隔离宿主。启动 `probe.RenderTest` 时附加 `--ez vk true`，再加 `--ez cas true` 可测 Vulkan 锐化。软件开关优先。检查 `KR Vulkan ready: driver=vulkan`、实际后端、色块方向和移动白条。故障 7、8 要求同时传入 Vulkan 开关。每次切换候选后检查两库身份，故障版验收后恢复无注入构建。

## R0 后端选择契约

在独立的 arm64 原生构建目录里追加以下配置，分别测默认（仅软件）与 wgpu 构建；
SDL_GPU 实验构建另行配置。与故障注入分开使用。

```sh
cmake -S "$KR" -B "$TEST_BUILD" \
  -DCMAKE_PROJECT_krkrwgpu3_INCLUDE="$KR/tests/render/contracts.cmake"
cmake --build "$TEST_BUILD" --target renderer_contract stage_contract
```

将这两个程序和该构建的配对库放入设备独立临时目录。默认构建和 wgpu 构建
（arm64 加 `-DKR_ENABLE_WGPU=ON`）运行 `LD_LIBRARY_PATH=. ./renderer_contract`；
默认构建中未传参数与 `wgpu/gl/gpu/opengl/vulkan/unknown` 均落到 software，
wgpu 构建中未传参数与 `wgpu` 为 wgpu，`software/sw` 为 software，其余值记警告后
落到默认 wgpu。启用 SDL_GPU 的实验构建保留旧对照契约，改传 `vulkan`。
再运行 `LD_LIBRARY_PATH=. ./stage_contract`。均应退出 0。测试结束后删除该临时目录。

选择测试直接调用 TVPSetCommandLine 和 TVPSelectRenderer。宿主契约构建不再查询
SDL 渲染驱动；SDL_GPU 实验构建仍按编译进库的驱动列表判断 GLES 可用性。
它不启动 Activity、解析完整 argv 或创建窗口。实际呈现、启动回退和帧间隔须用隔离宿主另测。
旧 TYN RenderTest 的默认 GLES 路径只适用于旧库或 SDL_GPU 实验构建；
wgpu 与 software 的呈现、自动绑定和回退见[会话宿主 wgpu 回归](../session/README.md#实验性-wgpu-直出)。

## R0 同轮采样

只在空闲测试机上使用。按前文安装已核验两库的 Vulkan 隔离 APK，并写入原版自建脚本。
以下命令会反复停止和启动测试包，依次测 GLES、SDL_GPU 和软件合成三轮，每次最多等 30 秒确认实际后端，再预热 6 秒、采样 60 秒。
传入从 APK 运行库包解出的内核 SHA-256，另行登记 APK 与 SDL3 身份。保持前台，不操作设备。
用 force-stop 隔离各轮，退出正确性需另测。

```sh
python3 -B "$KR/tests/render/baseline.py" --serial "$ANDROID_SERIAL" --kernel-sha256 "$KERNEL_SHA256"
```

## 软件 DrawMesh 对照

在已配置的隔离 Android 契约测试目录生成旧版绘制函数，需要本地包含 aed7de4。
从仓库根目录运行

```sh
python3 -B tests/render/mesh_reference.py "$TEST_BUILD"
cmake -S . -B "$TEST_BUILD" -DKR_MESH_REFERENCE=ON -DKR_SCENE_TRACE=OFF
cmake --build "$TEST_BUILD" --target krkrwgpu3
```

按 [SDK 测试宿主说明](../session/README.md)打包，使用独立样本副本。
用 `adb logcat -s KRMesh` 检查累计调用数持续增长且 different 一直为 0。
每次以同一目标初值、纹理、掩码和几何参数执行新旧函数，逐字节比较整个 RGBA
目标。仅打印累计数量。此构建包含额外的复制和绘制，不计性能。
完成后重新配置 `-DKR_MESH_REFERENCE=OFF`。对照文件留在构建目录。

另构建 `cmake --build "$TEST_BUILD" --target mesh_contract`。将 mesh_contract
与相同配置的两库放入同一设备临时目录，以 `LD_LIBRARY_PATH=. ./mesh_contract`
运行。使用软件后端和固定随机种子，比对 512 组完整目标。第二次绘制使用略低于
1 的红色调制量，保证所有字节仍舍入为原值，同时禁止进入优化路径。
预期退出 0，打印 512 software mesh comparisons passed。删除本轮设备临时目录。

## S2 Rust 会话 FFI 契约

B 组（`KR_ENABLE_RUST=ON`）的会话所有权已迁入 `rust/src/`：

- `clock.rs`：可替换时钟 `Clock`，生产用 `SystemClock`（`Instant` 锚点单调纳秒），
  测试用 `ManualClock`（`AtomicU64`，`advance`/`set`）验证停止时间戳与状态变化。
- `event.rs`：内部 `EngineEvent` 与 `KrEngineEvent`（C ABI v2）互转。判别值、阶段和
  坐标空间与 `cpp/environ/common/EngineEvent.h` 一致；文本为自有字节副本（不假定
  UTF-8/NUL 结尾），`from_raw` 校验结构大小、枚举范围、空指针长度与 1 MiB 上限。
- `session.rs`：单会话状态机，持有会话代际 id、owner 线程、停止/失败标志、嵌套
  `depth`、跨线程事件队列、Close 计数、唤醒序号及延迟销毁。回调一律不持锁调用，
  允许同步重入 `post`/`request_stop`/`quit` 与查询；回调返回码仅接受 0/1/2。
  `quit` 任意线程可调用，只请求停止、清空队列并唤醒 owner；`destroy` 仅在 owner
  线程且最外层回调退出（`depth == 0`）后由 `finish` 先注销 callbacks、清空队列
  再恰好调用一次，非 owner 的 `quit`/`finish` 不执行销毁或注销会话。
- `ffi.rs`：全局注册表（每进程仅允许一次成功 `create`，失败不占名额；已占用后
  再次 `create` 返回 0）与 `kr_session_*` 导出。注册表锁只覆盖查找/插入/移除，
  调用会话方法或回调前克隆 `Arc<Session>` 并释放锁，销毁回调中重入 FFI 不会死锁。
  旧 id 在销毁后视为 stale：`post` 返回 `KR_SESSION_ERR_STALE`，`owner_event`/`tick`
  返回 `KR_SESSION_FAILURE`，`stopping` 返回 1（fail-closed），`pending_quit` 返回 0。
- 常量与错误码：`KR_SESSION_ABI_VERSION=2`，`CONTINUE/SUCCESS/FAILURE=0/1/2`，
  `OK=0, ERR_VERSION=-1, ERR_INVALID=-2, ERR_STALE=-3, ERR_STOPPING=-4, ERR_OWNER=-5`。
  `start`/`owner_event`/`tick` 非 owner 或 stale 返回失败（2）；`post` 跨线程安全，
  返回前复制事件文本，空指针/非法事件返回 `ERR_INVALID`。布局由
  `cpp/environ/RustBridge.h` 的 `static_assert`/`offsetof` 与 Rust 测试共同校验。

B 组 `cpp/environ/sdl3/EngineSession.cpp` 的 SDL 回调只做 `SDL_Event` 翻译与转发：
非 owner 的输入/关闭事件经 `kr_session_post` 入 Rust 队列，owner 事件经
`kr_session_owner_event`（先 drain 再处理当前事件），`SDL_AppIterate` 经
`kr_session_tick`（先 drain 再 tick），`SDL_AppQuit` 经 `kr_session_quit`。
旧 `kr_rust_dispatch` 仍导出并保留在 `rust_contract` 旧 R3 断言中作对照，B 组运行
路径不再调用它，C++/Rust 双重排队已取消。A 组（`KR_ENABLE_RUST=OFF`）继续走原
C++ `Session` 实现不变。

主机单元测试（在 `rust/` 下，不依赖设备）：

```sh
cargo test --features scheduler --locked --target-dir /tmp/s2-cargo-test
```

覆盖时钟推进/替换、事件 raw↔internal 校验与字节副本、FIFO/Close 计数、同步重入
post/stop/quit、延迟销毁、销毁期间消息与回调注销、并发生产者与停止、唤醒序号与
条件变量等待、Registry 过期会话与全局 FFI 序列。设备契约与 R0 一样在 B 组独立
arm64 构建中执行：

```sh
cmake --build "$BUILD_B" --target krkrwgpu3 rust_contract
```

将 `rust_contract`、`libkrkrwgpu3.so` 与配套 `libSDL3.so` 放入设备独立临时目录，
以 `LD_LIBRARY_PATH=. ./rust_contract` 运行。测试先断言旧 R3 版本/probe/dispatch
与七轮纳秒开销输出，再校验 S2 结构布局、create 校验与单进程单次创建、非 owner
拒绝与跨线程 post 文本副本、队列先于当前事件、Close 计数与 tick 顺序、回调内
重入 post/stop/quit 及失败后 stale 语义；记录并断言创建线程、destroy 线程与普通
工作线程，并在父进程创建会话前以 `fork` 独立子进程覆盖工作线程空闲期 quit、
重复/并发 quit 与 owner 通过 `tick`/`quit` 收尾，进程退出码应为 0。由于单会话
约束，主进程只运行一次该契约程序，子进程各自独立运行单会话用例。

## S3 Rust 帧调度契约

B 组默认使用 Rust 帧调度（`-DKR_RUST_SCHEDULER=ON`，仅 `KR_ENABLE_RUST=ON` 的
arm64 构建生效）。Rust `scheduler.rs` 独立决定每轮推进、等待、呈现/保活、重试
（前两次 16 ms、之后 500 ms、最多 9 次）、输出代际重置、无窗口与致命失败，并记录
执行原因、推进耗时与事件排队延迟；`ffi.rs` 导出独立编号的调度 ABI v1
（`kr_sched_abi_version()==1`，沿用会话 id、owner 校验与 `KR_SESSION_ERR_*` 错误
码），结构均带 `size` 且 32/64 位偏移一致。`cpp/environ/common/PlatformPump.h`
定义不暴露 SDL 类型的 poll/wait/wake/quit-peek/单调时钟接口，`sdl3/sdl3_pump.cpp`
用 `SDL_PollEvent`、`SDL_WaitEventTimeout` 和注册的 SDL 用户事件实现跨线程唤醒，
并过滤 TERMINATING（调用 `RequestSessionStop`）。`WakeSequence()` 返回
Wake/InitializePump/ShutdownPump 递增的泵通知序号，`WaitEvent(event, timeoutMs,
seenSequence)` 在等待前复查序号：变化时立即返回 0（避免检查到休眠之间丢失唤醒），
否则保持 16 ms 有界等待。`HostTick`/`HostEvent` 统一
`SDL_App*` 回调、`StartEngine` 首次迭代、`TVPDrawSceneOnce` 和 Rust 主动循环的
入口；`CancelDialogWait` 通过平台泵检查待处理 QUIT。

在调度构建中，C++ 约每 1000 ms 输出一行稳定字段的汇总日志：

```text
KRSched rounds=<n> presents=<n> retries=<n> advance_us=<n> queue_us=<n> reason=<name> wait_ms=<n> next_deadline_ms=<n>
```

`advance_us` 为窗口内最近一次 `Application::Run()` 耗时（微秒），`queue_us` 为累计
最大事件排队延迟，`wait_ms` 为当前有界等待上限（≤16 ms），`next_deadline_ms` 为
最近期限的绝对毫秒值，`reason` 为最近决策/上报原因名（如 `Advance`、
`KeepAliveSkip`、`RequestedPresent`、`Background`、`RetryWait`、`NoWindow`、
`Fatal`），`retries` 为累计失败呈现上报次数。现有 `KR wgpu submitted generation`、
`GLRender present`、`SWRender present` 与恢复日志的数量语义保持不变。

`-DKR_RUST_SCHEDULER=OFF` 回退 S2 单步：Rust 会话与旧队列保留，`TickEngine` 走原
C++ 单步行为。`-DKR_RUST_LOOP=ON` 启用独立 SDL 变体（默认 OFF，要求 arm64
`KR_ENABLE_RUST=ON` 且 `KR_RUST_SCHEDULER=ON`，否则配置失败）：不编译
`SDL_AppInit/AppEvent/AppIterate/AppQuit`，经普通 `SDL3/SDL_main.h` 导出
`SDL_main`，由 Rust 调度驱动的平台事件泵循环运行，并在每次等待后调用单次
`HostTick()`；与回调模式编译期互斥，`contracts.cmake` 在该变体跳过依赖
`SDL_App*` 的 `session_contract`，其余契约目标继续生成。`rust_contract` 新增 S3
断言：ABI 版本与结构布局、非法/过期/非 owner 拒绝、`enter` 优先级（输出失败、
终止、呈现中、后台、GL 丢失、尺寸无效、推进）、`present` 请求/首次/500 ms 保活
边界（499/500）、generation 重置、重试 16/16/500… 第 9 次失败与首次警告、
`report_presented` 恢复计数、无窗口不计失败、致命失败、推进/等待统计、
`next_wait_ms` 上限与停止归零，以及销毁后的 stale 错误码。设备端
`scheduler.py` 用例见[会话宿主说明](../session/README.md#s3-rust-帧调度与独立循环)。

## Live2D 图层回填计时与对照

游戏脚本经 `glesCapture`/`glesCopyLayer` 回填 Live2D 帧时，内核按原有稀疏日志节奏
（前 3 次及每 300 次）在 `krkrwgpu3-live2d` 日志输出 `Live2DBridge.stats` 一行：
`frames` 为累计回填帧数，`last/avg/max_*_ms` 分别对应 `readback`（`LockTarget`
含 GPU 提交等待与行翻）、`transform`（缩放/翻行/反预乘写入图层位图）、`update`
（`Update` 提交）及 `unlock`（`UnlockTarget`）耗时，`legacy` 表示当前转换路径
（0 为优化实现，1 为原始标量对照）。

默认使用精确反预乘查找表并分开 identity/缩放路径。真机切回原始标量逐像素除法
实现作正确性对照：Android 执行 `adb shell setprop debug.kr.l2d.legacy 1`（`0`
切回优化），其他平台设置 `KR_L2D_LEGACY_BLIT=1`（空或 `0` 为优化）。开关在每次
回填时读取，两种路径共用上述计时字段；可配合 `tests/render/frame_intervals.py`
或宿主采样脚本在连续动画场景对比帧间隔与回填耗时，验证后恢复默认优化路径。
