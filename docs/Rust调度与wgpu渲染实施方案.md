# Android 端 Rust 调度、C++ 核心与 wgpu 渲染实施方案

**状态**　候选方案，尚未实现。以本仓库 `a6039db` 为分析基线，回应 [Issue #3](https://github.com/SIRENA-Core/krsdl3-android/issues/3)。Issue 标题要求用 Rust 与 wgpu 重写引擎；本方案采用维护者评论中的折中方向，不整体重写 C++ 核心、TJS2 和现有脚本行为，只验证 Rust 会话调度与 wgpu 渲染两个独立模块。首轮原型范围为 R1–R5；首个交付仅 R1，提交默认关闭的构建开关。参考 [CrySirror](https://github.com/xmoezzz/CrySirror) 的“会话与输出分离”仅作概念参考，未核验其实现。

**文档关系**　若获采用，本方案替代[原渲染方案](Android渲染兼容性与Vulkan后端实施方案.md)第三阶段的原生 Vulkan 后端与第四阶段的 Vulkan 滤镜接入；原方案第一、二阶段的 GLES 排查和第五阶段的验收原则继续适用。两种 Vulkan 实现择一推进，避免同时维护两套 Vulkan 后端；若采用本方案，原方案第三、四阶段暂缓。

## 1. 决策范围

[原渲染方案](Android渲染兼容性与Vulkan后端实施方案.md)第三阶段提出用 C++ 直接管理 Vulkan（V1–V4）。本方案复用其窗口、合成、动态内容和 TYN 验收要求，改由 Rust 的 wgpu 管理 Vulkan 设备与呈现。R5–R7 对应原方案 V1–V4，R8 对应原方案第四、五阶段的桥接与验收；R1–R4 是 Rust 调度与输出梳理，不对应原里程碑。原方案 4.2 的 `-render=vulkan` 启动前逐项尝试与回退记录规则沿用，滤镜执行方以本方案 §4 为准。

[联想基线](联想TB375FC渲染验证.md)未稳定复现用户故障，验证记录只有游戏用例 G1，且该机为 4 KiB 页设备，16 KiB 页设备尚未覆盖。G1 用于回归，不能据此认定新系统存在通用 GLES 故障。允许先做隔离原型。进入完整图层迁移前，须有可复现的兼容性问题或明确的性能目标和测量结果。

| 待验证问题 | 实验 | 决策 |
| --- | --- | --- |
| Rust 接管调度会不会破坏现有行为 | 同一 C++ 核心和 GLES 后端，对比原入口与 Rust 入口 | 重入或生命周期无法可靠处理时，保留 C++ 调度，独立评估 Rust 渲染模块 |
| wgpu 能否可靠输出 | 独立色块、纹理上传、Surface 重建、故障注入 | 无法稳定恢复时停止提交并安全退出；无法回退到旧路径时停止游戏接入 |
| 迁移能否改善目标场景 | 同设备、同游戏片段、同画质对照 | 没有可验证收益时保留实验开关，默认路径不变 |

保留现有 TJS2、KAG 脚本行为、XP3、音频、存档和插件绑定。首轮不引入另一套解释器，不复制第三方源码或游戏资产。

## 2. 调用方向与所有权

```text
TYN / SDK Activity
  └─ 现有 JNI 和 SDL3 回调入口（跨线程事件先排队，SDLThread 驱动核心）
       └─ Rust 会话调度 ── C ABI ──> C++ TVP、TJS2、插件、图层
                                     ├─ 现有 GLES / 软件后端（默认）
                                     └─ C++ wgpu 适配器（TVPWgpuRenderBackend / TVPWgpuRenderManager）
                                          └─ 批量命令 ──> Rust wgpu ──> Vulkan ──> Surface
```

Rust 以 `aarch64-linux-android` 静态库链接进 `libkrkrsdl3.so`，沿用 `libSDL3.so`。不新增由 TYN 加载的第三份库。Rust 调度和 Rust 渲染使用独立状态，以 Cargo feature（默认不启用 wgpu 渲染）保证可分别编译和验证。首轮由 SDL 回调驱动，Rust 决定何时调用 C++ 核心，避免新增第二个主循环；但 C++ 会在回调内嵌套泵事件与迭代，Rust 入口必须按可重入设计。

| 责任方 | 持有的状态 | 不得跨越的边界 |
| --- | --- | --- |
| TYN | 启动参数、加载遮罩、滤镜配置、退出协议 | 应用类不进入内核。SDK Java 改动须在 TYN 单独同步。TYN 已有 Surface 就绪探针和正常退出处理。R4 定义内核通知契约，R8 接入正式宿主 |
| SDL3 与现有平台层 | 窗口、事件泵、输入、音频和 JNI 适配 | SDL 回调可能并发。脚本、图层和呈现由 SDLThread 串行驱动。同一窗口同一时刻只有一个呈现者。禁止 SDL、EGL 与 wgpu 重复交换 |
| Rust 调度 | 会话 ID、输出代际、状态转换和关闭请求 | 首版进程内仅一个活动核心；现有重复启动无守卫，销毁后重建依赖进程重启。窗口重建不得重跑启动脚本 |
| C++ 核心 | TVP 全局状态、脚本对象、插件和图层逻辑 | C++ 自行释放对象，禁止向 Rust 暴露 STL、虚表或脚本对象所有权 |
| Rust 渲染 | wgpu 设备、队列、Surface、纹理表、在途资源 | GPU 对象留在 Rust，C++ 仅持有带代际的资源句柄。SDL 借出的窗口指针不得由 Rust 释放。额外取得的引用由取得方配对释放，引用存活不代表输出有效 |

### 内部 C ABI 草案

以下接口名仅用于设计，暂不承诺对外导出。使用版本、结构体大小、定宽整数和明确的状态码。C/C++ 与 Rust 双侧验证大小、对齐和字段偏移。

- **控制接口**由 Rust 调用 C++。按 `create → start → event/tick → request_stop → destroy` 拆分。创建阶段只准备参数和资源，后端确定后才允许执行 `StartApplication()`。现状 `StartApplication` 捕获 `EAbort`/`eTJSSilent` 后仍返回 true，且无重复启动守卫；R2 抽取须明确部分初始化失败可释放的资源、唯一清理者和重复启动拒绝。
- **渲染接口**由 C++ 调用 Rust。按 `create_resource / submit_batch / readback / retire_resource` 分组。命令记录操作码、长度、资源 ID、源与目标矩形、混合方式和上传数据偏移。校验乘加溢出、行跨度、缓冲区长度、资源类型与代际。先验证整批再执行，保留绘制顺序。适配层需覆盖 `iTVPRenderBackend`（窗口合成）与 `iTVPRenderManager`（图层绘制）两类接口；现有插件已通过这两类接口绘制，无直接 GL 调用。
- **内存**默认仅在调用期间借用。异步上传须在返回前取得数据副本或显式转移所有权。同步读回先提交相关写入，只等待所需工作。禁止逐像素跨语言调用和常规帧整屏读回再上传。
- **异常**在各自语言内处理。C++ 区分静默退出、可重试错误和致命错误。Rust 固定 panic 策略，R1 默认 `panic=abort` 且不自定义 global allocator；采用 unwind 时在 FFI 入口捕获并终止受损会话，abort 构建不得承诺恢复。禁止异常跨 ABI 展开。
- **重入**调用 C++ 前释放 Rust 可变借用和锁，Rust 入口须可重入。嵌套点不止两处：`SDL_AppInit` 末尾直接调用 `SDL_AppIterate`；`TVPDrawSceneOnce` 在脚本栈内再驱动 `SDL_AppIterate`/`SDL_AppEvent`（模态窗口 `ShowWindowAsModal` 使用）；`TVPInvokeMenu` 在 `SDL_AppEvent` 内进入 `SDL_WaitEventTimeout` 循环并递归子菜单；文件选择和输入框涉及阻塞等待（见下文）；`TVPBreathe` 会再入 `ProcessMessages`；`Close()` 在事件回调内同步执行脚本。菜单等待循环遇 QUIT 直接跳出并丢弃退出请求，须先修复才能落实“退出请求延迟到最外层清理”。嵌套迭代发生在外层取帧之前，后果是同一外层迭代可能呈现两次，而非持有帧目标重入；R6 之后把“禁止在 acquire 与 present 之间重复取帧”作为新渲染接口的设计约束。

### R3 线程与等待

[SDL_AppEvent](https://wiki.libsdl.org/SDL3/SDL_AppEvent) 可能与迭代或退出并发。[现有入口](../cpp/environ/sdl3/sdl3_entry.cpp) 已用原子状态处理部分前后台事件。上面的重入规则只解决同线程嵌套，还需单独处理跨线程并发。

- SDLThread 独占可变会话状态，串行执行脚本、输入分发和 GPU 提交。其他线程只更新原子标志或投递带会话标识的事件。跨线程投递时复制必要载荷，禁止保留借用的 SDL 事件指针。
- 销毁前关闭事件入口并唤醒等待者。旧会话回调不得访问已销毁状态。退出请求须能打断菜单和输入等待，不能只依赖被阻塞的主循环消费队列。
- SDK 的 `WaitInputResult()` 无超时保障。TYN 的 `KRKRActivity.onDestroy()` 已调用 `KRKRCall.cancelPendingInput()`。分别验证 SDK 与 TYN 的确认、取消、销毁和迟到结果，文件选择另测。每次等待只能完成一次。

### R4 输出生命周期

会话从创建、运行到停止和销毁。输出可在同一会话内反复经历未绑定、就绪、暂停和重建。设备资源另记设备代际，单纯旋转无需使全部纹理失效。R4 将现有窗口指针、`outputFailed` 和尺寸比较等分散状态纳入统一管理。

**窗口引用。** [依赖基线](../vcpkg.json) 对应的 [SDL 3.4.12 Android 实现](https://github.com/libsdl-org/SDL/blob/release-3.4.12/src/core/android/SDL_android.c#L1307-L1346) 在销毁时释放原生窗口，但未同步清空 `SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER`。[3.4.16 对应实现](https://github.com/libsdl-org/SDL/blob/release-3.4.16/src/core/android/SDL_android.c#L1307-L1347) 已增加清空操作。R4 评估升级或回移修复，记录选择与 SDL 宿主兼容性。即使属性已清空，查询与销毁之间仍须同步。

1. 创建输出时，在与销毁互斥的有效期内取得窗口。若需独立持有 `ANativeWindow`，须在借用仍有效时取得额外引用。无有效创建通知或尺寸为零时暂停取帧。R5 使用 `SDL_WINDOW_VULKAN` 创建窗口，不混用 EGLSurface。
2. 销毁开始时关闭旧代际的取帧与呈现入口，递增输出代际。与正在执行的提交同步，丢弃未呈现帧，在平台销毁回调返回前确保停止访问旧 Surface。SDLThread 释放 wgpu Surface 后再归还自行持有的窗口引用。禁止 UI 线程等待 GPU 空闲或与 SDLThread 相互等待。
3. 仅在新 `surfaceCreated` 且尺寸有效后重新查询窗口、格式与呈现能力。按同一尺寸快照更新物理视口和逻辑触摸映射。拒绝旧代际回调，即使新旧窗口地址相同。
4. 超时跳过并有界重试，尺寸过期重新配置，Surface 丢失重新绑定。设备丢失或内存不足时停止提交，首版安全退出。禁止在脚本运行中自动重启游戏或热切后端。
5. GLES 与软件路径现有 500 ms 保活呈现。静态帧提交验收以该行为为基线，移除前另行评估 Surface 恢复风险。

### R4–R8 首帧与退出契约

**首帧。** TYN 的 `EngineSurfaceReadyProbe` 使用当前代际的 `PixelCopy.SUCCESS` 判断输出就绪，无法区分测试色块与游戏画面。

- R4 定义携带会话 ID、输出代际和帧用途的就绪通知。仅当前代际首次成功呈现的游戏帧可触发揭层，纯黑游戏帧有效。初始化、预热、测试帧和迟到通知均不得揭层。
- R5 的启动探测使用离屏目标。验证真实交换与重建时使用独立测试 Surface。若必须复用正式 Surface，先在隔离宿主接入显式通知并停用该会话的旧探针，包含已发出的异步请求。无法隔离时禁止向正式 Surface 提交测试帧。
- R8 正式宿主按内核能力选择一种就绪机制。旧库保留现有探针。验证首帧前重建、有效黑帧、失败提示、前后台恢复与重复通知。

**退出。** [TVPApplication.cpp](../cpp/core/main/TVPApplication.cpp) 的异常处理和异步终止可进入 [TVPExitApplication](../cpp/environ/Platform.cpp)。现有 `_exit()` 用于规避 Android 渲染线程与全局析构竞态。

- 正常退出由最外层统一收尾。拒绝新任务、唤醒等待者并停止生产者，在后端仍有效时释放插件与图层，随后释放后端、上下文、窗口及 SDL。正常返回沿用 TYN 现有 Java 清理流程。退出通知按会话去重。
- 分别核对 `System.exit`、`System.terminate`、关窗及异常路径。可控退出转为有界收尾，明确等待上限与超时行为。异常或无法安全收尾时保留紧急 `_exit()`，不执行全局析构，不要求完成常规清理。宿主不得依赖同进程异步通知或 Java `finally` 必达，另测进程直接终止后的恢复。

## 3. 八个实施阶段

阶段编号仅用于本方案。每阶段独立提交、验收和回退。R1 至 R5 为原型范围，R6 至 R8 需要根据实测结果决定是否继续。

| 阶段 | 实施内容 | 通过条件 |
| --- | --- | --- |
| R1 构建接线 | 新增独立 Rust crate、固定工具链（含 target 与 Cargo.lock，CI 同步固定）。以 Cargo feature 划分调度与渲染，关闭渲染 feature 时不引入 wgpu。用 NDK r28 编译 `aarch64-linux-android` 静态库，在 [CMake](../cpp/cmake_main.txt) 按开关链接；开关开启时 armeabi-v7a 保持纯 C++ 或禁用该开关，R1 明确二者之一。先做版本查询和双向调用，不引入 GPU | 关闭开关时无需 Rust，原 AAR 两种 ABI 可构建，并在 CI 校验。开启后 arm64 真机加载并调用成功，检查两库 16 KB 段对齐（沿用 `script/package-tyn.sh` 校验）、动态依赖（不新增 `libc++_shared`，检查 `NEEDED` 与 `_Unwind_*`）、`.dynsym` 差异（核对当前 Stage V1 的 C 导出与旧桥所需的 C++ 符号，不做全局隐藏。记录两库实际 Build ID，允许重编后变化，R8 接入时重新锁定）和体积 |
| R2 核心接口 | 从 SDL 回调抽取 C++ 生命周期接口，先让原入口调用。保留参数解析、SDL 初始化、窗口创建、插件注册与脚本启动顺序；按实际顺序处理早退与部分初始化失败，明确唯一清理者；增加重复启动守卫（现无，参数静态追加且不复位） | 原入口通过冷启动、无效入口、部分初始化失败、静默退出、重复关闭与重复启动拒绝测试。脚本仅启动一次 |
| R3 Rust 调度 | 通过内部开关让 Rust 驱动 R2 接口，仍用原 GLES 或软件。处理模态窗口、输入框、菜单与文件选择等待，修复菜单吞掉退出请求。区分同线程嵌套与跨线程投递 | 对比事件顺序、触摸、音频、首帧、退出与重开（重开按重新启动进程验证）。记录嵌套深度和每外层迭代呈现次数。并发注入暂停与退出，分别验证 SDK 和 TYN。允许嵌套迭代各自呈现，禁止同一帧重复提交、等待死锁或额外脚本初始化。单独报告调度开销 |
| R4 输出管理 | 引入会话与输出代际，先用模拟输出验证，再接 SDL 窗口生命周期；GLES 仍由原实现呈现。运行期上下文变化按现有 `FailOutput` 处理，落实窗口引用同步、首帧和退出契约 | 零尺寸、快速切后台、旋转、`surfaceDestroyed`/`surfaceCreated`、销毁后迟到回调均可测。无失效窗口访问、重复释放或旧代际揭层。模拟窗口销毁与提交并发、复用旧地址、正常退出及紧急 `_exit()`。窗口引用配对，退出等待有界 |
| R5 wgpu 最小帧 | 固定 wgpu 版本（候选 31.x，以 R5 提交的 Cargo.lock 为准，只启用 Vulkan feature）与 raw-window-handle。用 `SDL_WINDOW_VULKAN` 窗口经原生句柄由 wgpu 创建 Surface，验证设备、格式、透明度、呈现模式与 16 KiB 页对齐。离屏探测后在独立测试 Surface 绘制方向色块与带透明边缘的纹理 | 联想设备确认实际 Vulkan 后端与驱动，连续重建（含 `surfaceDestroyed`/`surfaceCreated`）成功。模拟无适配器、配置失败、超时及设备丢失。验证测试帧不揭层、随后有效黑色游戏帧正常揭层，隔离宿主记录通知来源 |
| R6 基础图层 | 在 `TVPInitializeRenderBackend` 增加 wgpu 实现（`TVPWgpuRenderBackend`），并决定是否同时提供 `iTVPRenderManager` 的 wgpu 适配（`TVPWgpuRenderManager`）；现有图层默认由固定 `"software"` 的 CPU 管理器合成，若只替换窗口合成与插件路径，基础图层仍为 CPU 合成。实现纹理增量上传、离屏目标、裁剪、矩形、混合模式表（含普通与预乘 Alpha、straight/premultiplied/dialogAlpha 场景模式）、仿射/透视与插值、填充与掩码、复制和读回 | 自建 TJS 场景显示背景、文字、按钮与透明窗口。比对基准帧和触摸命中，记录上传量、批次数、读回次数和帧耗时；静态提交次数对照 500 ms 保活基线或先移除保活 |
| R7 复杂内容 | 清点 core 中直接 GL 的路径（`TVPCompositor` 的 GL 后端与 `RenderManager` 的 OpenGL 管理器）及后端接口分支；插件已通过 `iTVPRenderBackend`/`iTVPRenderManager` 绘制，无直接 GL 调用。逐项处理混合、遮罩、网格、压缩纹理（含软件解码）、Live2D、Emote、视频（CPU RGBA 上传，无 OES 纹理）、转场与逐像素规则转场、gamma/灰度/模糊/颜色表、每 6 帧探针回读和 GPU→CPU 阴影回退 | 每项有独立样本、能力标识和失败行为。验证动态 CG 层序、暂停、跳转、连续切场、资源释放。缺少样本的能力标为未验证 |
| R8 TYN 接入 | 协商后端与滤镜能力，接入首帧、设置、诊断和发布校验；同步 TYN 的 `normalizeKrkrsdl3Renderer`（当前只识别 opengl/software）、全局与单游戏设置、三语言资源、stage 头副本与 Build ID 重钉。先直出，再迁移一个基础滤镜，最后逐项扩展 | 验证无桥、关闭、生效、失败直出和旧库路径。完成最终 APK 实机验证、双库锁定与回滚演练后再评估开放范围 |

### R5 后的继续条件

色块验证只能证明可以呈现。若目标是兼容性，记录受影响的设备、系统、驱动、操作步骤和 GLES 失败证据，选择最小复现场景进入 R6。若目标是性能，先约定场景、帧时间或内存预算，再用同一份合成负载进行小规模对照。两项均不具备时停在原型阶段。若 Rust 调度单独引入不可接受的回归，可从 R2 直接让 C++ 调用 Rust 渲染接口。

## 4. 兼容策略与 TYN 配套

- **启动选择**沿用旧设置和 `-render=opengl|software`，旧别名保留。实验构建可增加 `-render=vulkan`，TYN 需同步扩展 `normalizeKrkrsdl3Renderer`。日志分别记录请求、实际后端和回退原因。只在启动脚本执行前按 Vulkan → GLES → 软件逐一尝试，每种最多一次；GLES 成功路径在 `StartApplication()` 前已通过 [fetchGLInfo()](../cpp/core/render/TVPCompositor.cpp) 创建后端。脚本前另行离屏验证必要资源与着色器。探测失败时，在上下文仍有效时调用 `TVPShutdownRenderBackend()`，再释放上下文和窗口。其他后端也按实际初始化进度逆序清理。Vulkan 与 GLES 窗口标志不同，切换须重建窗口并重设属性。回退成功单独记录为 Vulkan 未通过。
- **插件**保持 PrePresent → BeginFrame → 按需绘制底层 → 窗口合成 → Overlay → EndFrame。每槽只保存一个回调，后注册覆盖；目前仅 Live2D 注册 PrePresent 与 Underlay，Overlay 空闲。保留 Live2D 已占用的回调、全局门控和每 6 帧场景探针。插件目前均通过后端接口绘制；启动前已知依赖 GLES 的内容沿用 GLES。运行中才发现不支持的操作时明确报错并允许退出，禁止空实现返回成功。
- **滤镜**保留 [Stage V1](../cpp/core/render/krkrsdl3_stage.h) 的 GLES FBO 语义。现有注册严格校验 GLES3 与 RGBA8，版本和能力值须匹配，`size >= sizeof(KrStageHost)`，允许尾部扩展，只有单一注册符号且无参数表；Vulkan 首版直出，不向旧桥传入 GPU 句柄，并明确 Vulkan 模式下 TYN 注册滤镜桥的拒绝或未安装行为。后续优先试验 TYN 下发版本化滤镜参数、Rust 在同一设备内执行后处理，需要新的 Stage 版本或符号，并同步 TYN 的 stage 头副本。滤镜策略仍由 TYN 管理。保留用户配置，未经验证的滤镜继续使用 GLES。
- **宿主**同步核对 TYN 的 `EngineLauncher.normalizeKrkrsdl3Renderer`、全局和单游戏设置、三语言资源、`LaunchContract`、`engine/src/main/cpp/krkrsdl3_graphics.cpp`、`gradle/krkrsdl3.properties`、`tools/check-krkrsdl3-runtime.py`、stage 头副本、双库 Build ID 校验和启动遮罩。按第 2 节的首帧与退出契约接入，保留旧库路径并验证紧急退出。仅更新两库不会同步 TYN 的 Java 代码和资源。
- **交付**沿用 [现有 CI](../.github/workflows/tyn-runtime.yml) 的私有 Cubism 依赖边界；现有 `workflow_dispatch` 默认 `publish=false`，实验任务默认只构建。CI 固定 Rust 工具链、target 与 Cargo.lock，Cargo 使用 `--locked`，记录工具链、features、依赖许可和产物大小；新增缓存不得包含私有 Cubism 编译物。不得把私有 SDK 放入公开缓存或附件。保留旧 Release 资产并更新 `runtime.md` 记录。

## 5. 测试、发布与回滚

按[隔离宿主说明](../tests/render/README.md)使用独立包名（`com.tyranor.next.krprobe`）和游戏副本。首测联想 TB375FC，Android 16（API 36），Mali-G615 MC5；该机为 4 KiB 页，验证时记录实际 Vulkan 驱动版本与页大小（外部资料对 GPU 子型号有分歧，以实机查询为准）。扩大开放前补充 Adreno、不同 Android 版本、16 KB 页设备及不具备所需 Vulkan 能力的环境。故障注入与真实设备结果分栏记录。

| 对照组 | 调度与后端 | 目的 |
| --- | --- | --- |
| A | 原 C++ + GLES | 在同一轮重新采集基线 |
| B | Rust + 原 GLES | 与 A 比较调度影响 |
| C | Rust + wgpu Vulkan | 与 B 比较渲染影响，仅比较双方已支持的同一负载 |
| D | 软件合成与强制失败路径 | 验证用户显式选择、启动回退及运行中退出 |

1. 固定分辨率、亮度、刷新率、滤镜和游戏片段。建议每组至少三轮，并沿用原方案首轮阈值：冷启动 5 次、前后台恢复 10 次、退出重开 5 次与 20 分钟连续运行。分别记录冷启动到首个游戏帧、稳定动画帧时间 P50/P95/P99、静态画面提交次数、峰值内存和温度。记录每轮原始统计及差异；静态场景不以高 FPS 为目标，静态提交次数对照现有 500 ms 保活基线或先移除保活。现有 `frame_intervals.py` 只统计连续动画间隔，冷启动首帧、静态提交、内存/温度与新场景需补充夹具并更新测试说明。
2. 自建场景覆盖四角方向、透明边缘、文字、遮罩、按钮命中、读回与弹窗重入。纯色区逐像素比较，抗锯齿边缘单独记录差异。建议连续执行十次前后台与输出重建，核对资源计数和退出后重开（重新启动进程）。
3. 游戏用例 G1 副本验证标题、进入剧情、对话推进、菜单、后台恢复与退出。未实际覆盖的 Live2D、Emote、视频和存读档单列。只提交脱敏统计，不提交游戏画面、原档或原始日志。
4. 发布前记录两库 SHA-256、Build ID、LOAD 对齐、依赖、导出符号、features 与许可。经授权创建新 Release 并保留旧资产，TYN 同步更新 `gradle/krkrsdl3.properties` 与双库身份校验并更新 `runtime.md`，用 `tools/check-krkrsdl3-runtime.py` 检查最终 APK，再从该 APK 复测。
5. 单设备回退在下次启动选择 GLES。发布回滚恢复上一组 TYN 宿主、图形桥和双库锁定值，保留旧 Release。若 Rust 构建本身异常，关闭实验编译开关并验证无 Rust 工具链的原构建。

**首个交付建议**　只实施 R1，提交默认关闭的构建开关、最小双向调用、ABI 测试和 CI 构建记录（固定 Rust 工具链与 `--locked`）。完成前不改游戏主循环、不引入 wgpu、不调整 TYN 正式发版配置。首轮原型目标为 R1–R5，R5 后按继续条件决定是否进入 R6。
