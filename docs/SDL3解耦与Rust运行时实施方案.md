# SDL3 解耦与 Rust 运行时实施方案

> 历史快照：本文保留 S0–S9 实施阶段当时的路径与结论；`Platform.cpp`、`EngineSession.h` 等已移除，当前交付路线见 [README](../README.md)。

2026-12-19 · 方案基线 `d81a2b9` · Android 首站 · S0–S9 已完成，S10 本仓库交接清单已提交（TYN 接入待授权）

**后续安排**　见[原生单库发布与运行时收尾清单](原生单库发布与运行时收尾清单.md)。后续 CI/CD 停止分发 SDL 双库，旧 A/B 仅供本地回归，保留历史资产。TYN 新宿主由用户另行接入。下文的兼容构建与交接安排按此更新。

**目标**　在独立 Android 宿主中，用 Rust 调度完整游戏，保留 C++ TVP、TJS2、KAG 和插件语义。用 wgpu 输出画面，GPU 不可用时可选原生软件输出。最终从新构建的源码清单、依赖、宿主和运行进程中消除 SDL，再以第二个平台的完整游戏验证可移植性。

**首个里程碑**　在相同 SDL 宿主、相同 wgpu 配置和相同游戏下，对照 C++ 与 Rust 调度。先把重入、停止、事件顺序做对，再换 Android 宿主。首期不要求迁完 GPU 图层或解决全部 Live2D 回读成本。

本文细化[主方案 §2.1](Rust调度与wgpu渲染实施方案.md#21-跨平台迁移与-sdl-退出顺序)。S0–S4 对应主方案 P1，S5–S6 对应 P2，S7–S8 对应 P3，S9–S10 对应 P4。与[网格专项](wgpu网格与目标渲染实施方案.md)的 P1/P2 分开记账。进度和产物身份写入[实施记录](Rust调度与wgpu实施记录.md)。

## 1. 基线与范围

| 已核对的入口 | 当前职责 | 迁移边界 |
| --- | --- | --- |
| [环境清单](../cpp/environ/CMakeLists.txt)、[链接清单](../cpp/cmake_main.txt) | Android 编入 SDL 会话、入口、工具、文件、线程、对话框、音频及 Unix 文件适配。直接链接 SDL3 与 SDL3_ttf | 按实际编译命令和符号盘点。`sdl3_input.cpp` 未列入当前 Android 清单，先查 TTF 实际使用再移除依赖 |
| [EngineSession](../cpp/environ/sdl3/EngineSession.cpp)、[Rust 调度入口](../rust/src/lib.rs) | SDLThread 驱动。C++ 管线程归属、事件队列、停止与销毁。R3 校验 ABI 并依次调用 drain 和 run | 将会话状态和下一步决策移入 Rust。保留可独立运行的 C++ 对照组 |
| [逐帧入口](../cpp/environ/sdl3/sdl3_entry.cpp)、[模态窗口](../cpp/core/render/MainWindowLayer.cpp) | 启动末尾立即迭代。模态期间再次迭代和轮询。另有输入映射、窗口尺寸、保活、失败重试 | 拆开平台事件、引擎推进、绘制和提交结果。保留同步重入 |
| [TVPApplication](../cpp/core/main/TVPApplication.cpp)、[TVPEvent](../cpp/core/main/TVPEvent.cpp) | 交换用户消息批次，推进定时器、脚本事件和窗口更新 | 保留 C++ 批次、优先级、连续事件与 TVPBreathe。Rust 负责唤醒，不复制第二份脚本队列 |
| [Android JNI](../cpp/environ/android/android_core.cpp)、[SDK Activity](../android/sdk/java/org/tvp/krkrwgpu3/KRKRActivity.java) | 依赖 SDLActivity、SDL 提供的 JNIEnv 和宿主静态方法 | 原生宿主独立加载，显式注册 JavaVM、资源、UI 请求与取消回调 |
| [输出桥](../cpp/core/render/wgpu/Output.cpp)、[呈现器](../rust/presenter/src/surface.rs) | v2 设备与 Surface 分离，旧代撤销，窗口保留 CPU 副本 | 复用已验证的呈现器。调度器只消费输出状态，GPU 资源仍由呈现器管理 |

SDK Gradle 已为 arm64 打开 wgpu，Rust 调度开关仍默认关闭。根 CMake 单独配置的默认值与 SDK 不同。v7a 当前保留软件路径。旧 SDL_GPU 对照构建单列。独立无 SDL 探针和 Metal 离屏读回均不能替代完整游戏验收。

保留现有游戏参数、存档规则、插件可见接口、FFmpeg 默认解码和 Cubism ABI 限制。TYN 宿主、分发和滤镜由后续独立任务处理。本方案不跨仓修改、不发布。

## 2. 目标架构与责任划分

```text
Android UI / 桌面平台事件循环
        │ 复制输入、请求编号、输出代际、停止与唤醒
        ▼
Rust Runtime ── 会话状态、待处理事件、时钟、重试、退出协调
        │ 唯一引擎线程，版本化 C ABI
        ▼
C++ TVPApplication → TJS2 / KAG / 插件 → TVPCompositor
        │                                 ├─ Rust wgpu → 原生 Surface
        └─ 平台服务接口                    └─ CPU 帧 → 原生软件输出
            └─ 文件、音频、线程、日志、宿主 UI
```

- UI 线程交付事件和窗口引用，处理对话框、菜单、IME。不得等待游戏脚本、GPU 或阻塞式线程汇合。
- 引擎线程独占脚本对象、插件、图层和 GPU 提交。S3 使用 SDLThread，S4 起由原生宿主启动唯一的引擎线程。线程创建者负责回收，Rust 拥有调度状态。禁止两个驱动同时调用 tick。
- 音频、视频解码及资源任务使用各自工作线程。结果携带会话编号，回到引擎线程才可触碰脚本。音频实时回调不调用 TJS、JNI、磁盘或阻塞等待。
- 先在现有 rust/src 下按 session、event、clock、scheduler、ffi 拆模块。沿用 rust/presenter 的可选 scheduler 依赖，组合构建只链接一份 Rust 静态库。模块需要独立复用时再拆 crate。首版用标准库线程、单调时钟与条件变量。
- C++ 复用现有 Platform*.h。拟新增 cpp/environ/common 下的会话、输入和输出协议，将 SDL 类型翻译保留在 cpp/environ/sdl3。平台接口不得暴露 SDL_Event、JNIEnv、Java 局部引用或 wgpu 内部对象。

## 3. 调度与接口契约

### 3.1 会话、窗口与退出

分开维护会话状态、前台标志和输出代际。每个进程先维持单次启动约束，失败后重新开局沿用新进程策略。同一进程内 Home 恢复只换输出，不重复运行启动脚本。

| 触发 | 必须执行的动作 | 验收不变量 |
| --- | --- | --- |
| 创建 → 初始化 | 校验 ABI、参数和平台能力，登记成功初始化的资源。准备输出后进入 StartApplication | 重复启动被拒绝。启动中可收到停止，部分失败按已完成步骤逆序清理 |
| 初始化 → 运行 | 处理首次迭代，允许启动脚本打开模态窗口 | 脚本只启动一次。纯黑游戏帧合法，测试清屏、空场景、旧代成功均不发首帧通知 |
| 进入后台 | 暂停常规绘制，按现有策略处理媒体、计时和激活事件。停止和取消始终可唤醒 | 不忙等，不把暂停时间计作呈现失败。恢复时避免补跑大量过期帧 |
| 撤销或替换窗口 | UI 标记旧代失效并摘掉子图层。引擎线程释放交换链后释放窗口引用 | 撤销幂等。迟到事件不关闭新窗口。尺寸为零不配置。无输出时不发布可点击快照 |
| 恢复前台 | 等到前台且新窗口有效。复用 presenter，必要时从 CPU 副本全量上传，立即请求首帧 | 只在有效代提交成功后更新尺寸与触摸映射。无后续脚本写入也要恢复 |
| 任意阶段 → 停止 | 拒绝新工作，唤醒等待者，取消输入、菜单、文件、消息框请求，停止任务生产者 | 退出不依赖下一帧或前台恢复。同步回调栈退至最外层才销毁 |
| 停止 → 已销毁 | 停止并回收异步任务，在后端有效时释放插件和图层，再销毁输出、设备和平台资源 | 清理只执行一次。迟到通知不触碰已释放对象。异常与正常退出分别报告 |

**进程退出特例**　`Platform.cpp`（已移除）中 TVPExitApplication 直接调用 `_exit` 规避 Android 全局析构竞态。S0 单列这条路径，S1 追踪调用者是否依赖不返回语义，S2–S4 将正常结束转换为宿主可观察的终态。不得直接把 `_exit` 改成 return 或 exit，也不能假定 Rust Drop 会在进程退出时执行。旧独立进程兜底路径与正常清理分别验证。

不可中断脚本或驱动挂起时，报告正在等待的阶段，保留仍在使用的资源，由宿主处理独立进程。禁止超时后从 UI 强制释放在用对象。无 SDL 路径也要保留这一约束。

### 3.2 拟议 C ABI

沿用 [RustBridge.h](../cpp/environ/RustBridge.h) 的固定宽度整数和版本校验。以下是拟议职责，具体签名在 S1 冻结。与呈现器 krwg ABI 分别编号。旧版 kr_rust_dispatch 留作过渡对照。

| 方向 | 拟议操作 | 数据、时机与所有权 |
| --- | --- | --- |
| 宿主 → Rust | create / start / post / request_stop | 创建返回带代际的会话标识。post 可跨线程，返回前复制文本与参数。停止幂等，控制消息可唤醒等待 |
| Rust → C++ | start_engine / handle_event / advance / present / shutdown | 仅引擎线程调用。advance 运行一次现有消息和定时器逻辑。present 单独报告提交、跳过、重试或致命失败 |
| C++ → Rust | wake / request_frame / pump_once | 入队、较早定时器、窗口更新均可唤醒。模态 pump 仅允许原线程同步进入，须返回退出状态和下次等待时间 |
| 平台 → 输出桥 | offer / revoke / resize | 平台适配器管理真实窗口引用。队列携带会话、代际、逻辑尺寸和物理像素。替换时释放未被消费的引用 |
| Rust → 宿主 | ready / failed / stopped | 附带会话、输出代际、实际后端和错误类别。每次终态只发布一次，UI 通过消息切回主线程 |

ABI 结构带版本与字节数，明确颜色格式、长度、行距、时间单位和枚举值。C++ 静态断言布局，Rust 测试尺寸与对齐。回调上下文只在约定生命周期内有效，禁止用跨线程裸指针代替会话查找。停止后先注销入口，待在途调用退出再回收。

C++ 在边界捕获 EAbort、eTJSSilent 并保持静默结束。其他异常在 C++ 侧记录后返回失败。Rust 校验空指针、长度、错误码和非法状态。禁止跨 ABI 展开异常。panic=abort 构建发生 panic 记为进程失败，不承诺软回退。

### 3.3 每轮执行与重入

1. 读取停止和生命周期状态。先处理撤销、取消与终止，不能让普通事件洪泛阻塞退出。区分可被游戏拒绝的关闭请求与宿主强制停止。
2. 取出当前批次的跨线程事件，释放队列锁，再按序交给 C++。同线程同步事件保留原调用时机。只考虑合并同指针、同代际、相邻的移动事件。按下、抬起、取消、按键、文本不得静默丢失。队列压力可观测，无法接收时显式报告。
3. 按当前模式推进 TVP。保留启动末尾首次迭代、用户消息交换批次、定时器和脚本优先级。TVPBreathe 仍由 C++ 控制。执行后重新核对停止、前后台和输出代际。
4. 有绘制请求、动画期限或恢复需求时提交。维持 PrePresent → BeginFrame → 动态底层 → 窗口 → Overlay → EndFrame。重试未完成的画面时保留脏区，不重复推进脚本。保持原有有界重试和故障报告，提交成功或换代后清理对应计数。
5. 取脚本定时器、连续事件、媒体、重试与保活的最近期限。先保持现有节奏。尚不能取得可靠期限时继续使用有界轮询，确认所有唤醒源接入后才延长静态等待。500 ms 保活不能充当恢复时钟。
6. 持锁检查队列与唤醒序号，在同一条件变量上限时等待。事件入队、PostUserMessage、提前到期的定时器、帧请求、恢复和退出都更新序号并通知。虚假唤醒后重新判断。后台等待也必须处理退出。

**重入规则**　启动、Close、菜单等回调可能同步打开模态窗口。将 TVPDrawSceneOnce 接到 pump_once，保持原 interval 的毫秒语义。记录 depth、presenting、stop_requested、destroy_pending。进入 C++ 前结束 Rust 独占借用并释放锁，返回后重新取状态。允许必要的嵌套事件处理，禁止正在呈现时递归提交。回归测试覆盖两层菜单、回调中停止、启动期退出、嵌套后恢复外层，断言没有重复消费、二次销毁或重绘风暴。

## 4. 构建与对照

### 4.1 现有开关和拟议配置

现有开关为 KR_ENABLE_RUST、KR_ENABLE_WGPU、KR_WGPU_GPU_MESH、KR_ENABLE_VULKAN。前两者分别控制调度与呈现，当前限定 arm64。根 [CMake](../CMakeLists.txt) 强制 USE_SDL3，wgpu 当前仍启用 SDL Vulkan feature。原生路径需要先解除这一绑定。

拟引入 KR_PLATFORM、KR_SCHEDULER 两个选择项。KR_RENDERER 表示构建的首选输出能力，不替代运行时 -render。WGPU 构建在 S7 后同时包含软件降级，SOFTWARE 构建用于证明无 GPU 依赖也能启动。旧开关在兼容期映射到统一配置，冲突时配置失败并打印有效组合。新开关落地前不要把下表当作可执行命令。

| 组别 | 平台 | 调度 | 首选输出 | 对照目的 |
| --- | --- | --- | --- | --- |
| A | SDL3 | CPP | WGPU | 固定现有兼容基线 |
| B | SDL3 | RUST | WGPU | B 对 A，仅切换调度。记录 R3 转发版和新状态机版的差别 |
| C | ANDROID_NATIVE | RUST | WGPU | C 对 B，仅切换宿主和平台服务，S8 才认定无 SDL |
| D | ANDROID_NATIVE | RUST | SOFTWARE | D 对 C，显式软件和启动降级分别验证 |
| E | 第二平台 | RUST | WGPU | 复用调度器、引擎协议和呈现器，验证平台差异 |

本表组名仅用于 S 系列。记录时同时写明平台、调度、渲染器、GPU 网格和实际回退结果，避免与主方案 A–G 混淆。各组使用独立 CMake、Cargo、vcpkg 与 Gradle 输出目录。首次新增原生变体时保持现有 SDK、CI 默认选择，用户确认交付前不替换旧宿主。

### 4.2 启动契约

- 兼容 gameargs 的 ArrayList 和 String 数组。argv[0] 是程序名，argv[1] 是游戏入口。目录、XP3、启动脚本、-savedir 和 -- 终止选项分别测试。
- S0 先复现 Java 与 C++ 选择分歧。[KRKRActivity](../android/sdk/java/org/tvp/krkrwgpu3/KRKRActivity.java) 当前按最后一个选项决定绑定，原生 [TVPSettings](../cpp/core/utils/TVPSettings.cpp) 取首个匹配。旧 GL 参数和未知值还可能使 Java 跳过绑定，内核选择 wgpu 后因无窗口回退。S1 统一判定并记录请求、有效值、是否绑定、实际后端及回退原因。
- 以当前 SDK 的 wgpu/software 契约为基线。无参数、wgpu、software、sw、旧 GL 别名、未知值、重复、分离式参数、-- 后参数均要覆盖。保留 SDL_GPU 实验包自己的解析与测试。不得将软件回退计作 wgpu 成功。
- 启动脚本前允许撤销失败的 GPU 输出再创建软件输出。脚本运行后禁止通过自动重启脚本恢复。设备丢失且资源不可重建时报告错误并安全退出。
- 兼容宿主仍按 SDL3、内核顺序加载。原生变体单独维护 Java 源集、Manifest、JNI 和混淆规则。不要把不同变体的宿主和库混装。

## 5. 分阶段实施清单

顺序为 S0 → S1 → S2 → S3 → S4 → S5 → S6 → S7 → S8 → S9 → S10。S1 冻结平台接口后，可提前拆 S5 的独立服务，单独提交并用 A/B 回归。S4 至 S7 允许过渡构建仍链接部分 SDL 服务，必须列明残留。每阶段按下述出口验收，失败保留上一可运行组合。

### S0　盘点与冻结基线

- 从 CMake 真实源清单、编译命令、依赖图、ELF 和 Java 调用列出每个 SDL 入口、调用方、线程、替代接口、测试及负责阶段。区分直接调用、传递依赖、条件编译、注释和未编译文件。
- 固定 A/B 的源码、工具链、GPU 网格、游戏副本、显示刷新率与测试路线。采集启动至首帧、静态 CPU、输入至首帧、连续动画、Home 恢复、退出延迟和内存。补原生参数与 Java 绑定的端到端用例。
- **出口**　依赖清单可追溯，基线能复跑，已知差异有复现步骤。仅增加记录和测试，不修改默认运行逻辑。

### S1　平台无关会话与输入协议

- 将原 `EngineSession.h`（已移除）中 SDL_AppResult、SDL_Event 从公共边界移出。定义继续、正常结束、失败三种结果，以及输入、关闭、生命周期、尺寸和输出变化事件。事件携带单调时间、设备/指针 ID、阶段、坐标空间及必要的文本副本。
- 拆分 sdl3_entry.cpp 中的窗口准备、启动核心、单次推进、提交与销毁。旧 SDL 回调只做类型转换和转发。将 SessionWait 与 OutputSnapshot 中可复用的逻辑移到公共层。将参数解析与输出绑定对齐，单独提交行为修复。
- **出口**　公共协议在无 SDL 头文件环境下可编译。A 组冷启动、参数矩阵、触摸、启动失败、模态与退出等价。失败时恢复旧入口和匹配的 SDK。

### S2　Rust 会话所有权与事件队列

- 将 owner 标识、会话代际、停止标志、嵌套深度、事件队列和延迟销毁迁入 Rust。B 组保留 SDL 回调驱动，取消 C++ 与 Rust 双重排队。A 组继续走原 C++ 会话。
- 建立可替换时钟与模拟回调，测试乱序通知、同步重入、过期会话、回调失败、重复停止、停止时仍有生产者及销毁期间到达的消息。事件队列销毁前先解除回调注册。
- **出口**　相同输入序列的两组脚本可见结果、事件相对顺序、退出码一致，清理恰好一次。故障时切回 A，不改变呈现器。

### S3　Rust 主循环与帧调度

- 先用 SDL_AppIterate 调用 Rust 单步决策，验证后在独立 SDL 变体切换到 Rust 驱动的循环。旧回调模式与主动事件泵互斥。核实 Android SDL glue 对事件线程和暂停的要求，不能在 SDL 回调中另起永久循环。
- 抽出平台 poll、wait、wake 接口。等待必须同时响应平台事件和内部工作。SDL 过渡期可通过平台唤醒事件打断等待。将 TVPDrawSceneOnce、CancelDialogWait 和首次迭代接入同一决策逻辑，避免双重轮询。
- 记录每轮执行原因、排队延迟、推进耗时、呈现次数与下一期限。输入、定时器、视频、连续动画和静态等待分别对照。原有失败重试先保持两次短间隔、随后退避、最多九次的行为，区分无有效窗口与实际提交失败。
- **出口**　Rust 能独立决定下一次推进、等待、重试与终止。通过 §3 重入用例、后台停止、丢失唤醒压力测试。失败切回 S2 单步模式。

### S4　独立 Android 宿主

- 新增本仓库专用测试 Activity 和原生入口，复用 [OutputLayer](../android/native/java/org/tvp/wgpu/OutputLayer.java) 的子图层策略。UI 注册回调后启动引擎，native 初始化与 Surface 可任意先后到达。初期以 API 29+、arm64 为验证范围，单列低版本策略。
- 自管 JavaVM、全局引用、AssetManager 和类加载。每个线程获取自身 JNIEnv，只有自行附加的线程负责脱离。宿主销毁后拒绝旧请求，Activity 引用按代际释放。输入框、菜单、文件选择和消息框改用请求编号，确认、取消、销毁均只完成一次。
- 触摸保留单指移动与点击、多指右键、取消、黑边、旋转及物理像素映射。输入按最近一次有效提交的快照定位。核验返回键、实体键、IME 组合文本、删除、中文和日文。停用旧 SDL 输入通道。
- **出口**　C 组无 SDLActivity、SDLThread 和 SDL 窗口驱动，能运行完整脚本、弹窗并安全退出。若残留服务要求 SDLActivity，先替换对应服务再验收，不伪造宿主。失败回 B。

### S5　公共服务逐类迁移

| 子项 | 实施内容 | 最小回归 |
| --- | --- | --- |
| S5a 时间与工具 | 单调时钟、延迟、日志、CPU、语言、显示信息、URL | 毫秒单位、回绕、暂停恢复、日志编码、无 Activity 时明确失败 |
| S5b 线程与同步 | 复用 [PlatformThread](../cpp/environ/PlatformThread.h) 和 [PlatformMutex](../cpp/environ/PlatformMutex.h)，用标准线程或平台实现 | 递归锁语义、超时、虚假唤醒、线程标识、自等待、退出 join |
| S5c 文件与资源 | 复用 [PlatformFile](../cpp/environ/PlatformFile.h) 和 Unix 适配，区分原生文件与 APK 资源，保留 TVP 存储名 | XP3、中文日文路径、空文件、EOF、64 位偏移、截断、改名、目录枚举、隔离存读档 |
| S5d UI 与 JNI | 清理残余 SDL_GetAndroidJNIEnv、SDL 对话框和事件泵，统一 UI 请求生命周期 | 主动取消、重复回调、旋转、宿主销毁、模态中退出、混淆后查找 |

每个子项单独提交。**出口**　新路径只保留明列的音频、软件呈现等残余依赖。按服务切回旧实现时重建匹配宿主，在新进程验证。

### S6　独立音频输出

- 按 [iTVPSoundBuffer](../cpp/environ/PlatformAudio.h) 定义格式、声道、采样率、音量、声像、队列余量、播放位置、延迟和清空语义。保留现有 TVP 解码、混合和 FFmpeg，同步核对视频时钟。
- 优先评估 CPAL，以 Oboe/AAudio、miniaudio 作备选。先比较现有 ABI、最低系统支持、格式转换、欠载、延迟、路由变化、许可证与构建成本，记录选型后再引入依赖。
- 回调使用预分配缓冲，欠载补静音并计数。区分已提交、已消费与实际播放样本。跳转清除旧队列并更新代际。先停止新数据，再确认回调退场，最后释放设备与缓冲。
- **出口**　BGM、语音、音效并发，暂停、恢复、跳转、自然结束、耳机切换、音频焦点、视频同步与退出均有结果。记录延迟和欠载对照。失败退回旧音频构建。

### S7　原生软件输出

- 分离 CPU 图层合成和 SDL_Renderer 上屏。Android 使用独占的软件窗口，锁定后检查格式、可用尺寸和实际 stride，按行复制或缩放，填充黑边，再解锁提交。失败路径保持锁与窗口引用配对。
- Vulkan 与 CPU 不同时连接同一生产端。启动降级时先关闭交换链，再交付独立软件 Surface。拒绝过期窗口，保留相同坐标快照。低于 API 29 的宿主需独立验证普通 SurfaceView 的撤销同步。
- **出口**　D 组显式软件、C 组注入设备或管线初始化失败均能运行同一脚本，启动一次。验证颜色、方向、透明、黑边、触摸、恢复与退出。失败保留兼容包。

### S8　无 SDL 完整构建

- 在 project() 及 vcpkg 依赖解析前决定平台。将 [vcpkg.json](../vcpkg.json) 的 sdl3、sdl3-ttf 及 SDL Vulkan feature 限定到兼容配置。检查覆盖端口、传递依赖、宏和生成文件。原生目标独立列源，移除 SDL_main、SDL 头、链接、旧 Java glue 和打包规则。
- 为单库或新依赖集合建立独立的检查脚本和产物说明。保留 [旧双库校验](../script/package-tyn.sh)，不得删掉旧版身份检查来让新包过关。核对动态导出、架构、每个 LOAD 段对齐、Build ID、哈希、资源与许可证。
- **出口**　全新构建目录和依赖安装树无需 SDL。编译清单、链接映射、依赖图、APK/AAR、DEX、ELF、进程映射均无 SDL。C/D 两组跑完整游戏。失败回前一组匹配的 APK，不在进程中改换运行库。

### S9　第二平台完整游戏

- 首选 macOS Metal，利用已有离屏验证。先审计 Android 专用 CMake、JNI、资源路径、解码与插件条件，再增加桌面窗口、输入、时钟、音频及关闭事件。桌面 UI 线程要求由适配层处理。
- **出口**　同一份 Rust 调度和渲染核心完成目录与 XP3 启动、脚本、触摸或鼠标、键盘、音频、窗口缩放、后台恢复、存读档和退出。列明不支持的插件与授权限制，禁止用空插件注册冒充通过。平台变体可单独撤回。

### S10　交付与 TYN 后续接入

本仓库先提交交接清单，列出加载顺序、库名和哈希、JNI 与混淆规则、资源、参数、代际、首帧、输入、宿主销毁、独立进程、存档路径和错误上报。列明 GLES Stage V1 与 wgpu 滤镜边界。

TYN 后续单独授权后再改其宿主、版本锁、打包、图形桥校验与 APK 检查工具。**出口**　混淆包完成验收，验证更新和整包回滚，旧版资产可用。未完成时标记待交接，不宣称 TYN 已可用。

## 6. 验证与记录

### 6.1 当前基线的复跑入口

使用 JDK 17、仓库 Gradle Wrapper、NDK 28.0.13004108、CMake 3.31.1 和仓库锁定的 Rust 工具链。设置 ANDROID_NDK_HOME、VCPKG_ROOT、ANDROID_SERIAL。以下命令从仓库根目录执行。BUILD_A 与 BUILD_B 指向两个已按[渲染契约说明](../tests/render/README.md)配置的独立 arm64 Android Ninja 目录，使用相同构建类型。不能指向 SDK 缓存或正式发布目录。

```sh
cmake -S . -B "$BUILD_A" -DCMAKE_PROJECT_krkrwgpu3_INCLUDE="$PWD/tests/render/contracts.cmake" \
  -DKR_ENABLE_VULKAN=OFF -DKR_ENABLE_WGPU=ON -DKR_WGPU_GPU_MESH=ON \
  -DKR_ENABLE_RUST=OFF -DKR_TEST_WGPU_RETRY=OFF
cmake --build "$BUILD_A" --target krkrwgpu3 renderer_contract session_contract

cmake -S . -B "$BUILD_B" -DCMAKE_PROJECT_krkrwgpu3_INCLUDE="$PWD/tests/render/contracts.cmake" \
  -DKR_ENABLE_VULKAN=OFF -DKR_ENABLE_WGPU=ON -DKR_WGPU_GPU_MESH=ON \
  -DKR_ENABLE_RUST=ON -DKR_TEST_WGPU_RETRY=OFF
cmake --build "$BUILD_B" --target krkrwgpu3 renderer_contract session_contract rust_contract
```

分别按[会话宿主说明](../tests/session/README.md)打包并核对设备端契约程序退出码。仅使用新装的独立测试包，先跑自建脚本，真实游戏另用隔离目录。wgpu.py 会覆盖 fixture，不要对已放入游戏的目录运行。旧 check.py 中要求 GLES、SDL_GPU 的用例须使用匹配的旧实验构建。C/D 独立宿主、无 SDL 检查及重入压力脚本均为待新增项。

```sh
# 已安装匹配 A 或 B 的空白测试宿主
python3 -B tests/session/wgpu.py --isolated

# 另行启动持续动画并确认唯一 wgpu 子图层后采样
python3 -B tests/render/frame_intervals.py --serial "$ANDROID_SERIAL" --wgpu --seconds 60

# SDK 回归与归档内容检查
(cd android && ./gradlew :sdk:assembleRelease --no-daemon)
unzip -l out/android/sdk/outputs/aar/sdk-release.aar
git diff --check
```

### 6.2 验收矩阵

下列次数为本专项建议的最低复测量。S0 实测后把设备、刷新率、测量方法、波动范围和允许退化量写入基线，后续沿用。没有采集到有效样本的指标写明未测。

| 检查 | 执行与判据 |
| --- | --- |
| 构建与身份 | 每组分开记录源码、构建类型、开关、APK 内库 SHA-256 与 Build ID。核对 arm64 和旧 v7a 产物。未运行的 ABI 不计真机通过 |
| 时序与重入 | 伪时钟重复播放同一输入，断言首次迭代、文本寿命、两层模态、事件批次、退出与清理顺序。覆盖队列空转入睡瞬间的唤醒、退出与定时器竞态 |
| 启动与输入 | 每组至少三次冷启动。覆盖无效入口、两种参数容器、默认输出、回退、四角及黑边、多指、旋转、IME、菜单、关闭被取消。自建 640×360 四角映射误差沿用现有脚本的 ±2 游戏像素 |
| 恢复与停机 | 静态与动画各做十次 Home 恢复。检查进程、脚本启动次数、有效代际、恢复首帧及黑闪。另做启动中销毁、后台退出、窗口连换、暂停时退出、重复撤销和上传故障注入 |
| 画面与游戏 | 自建纯黑、透明、脏区、方向及遮罩场景。G1 动态页，当前 G2《猫娘乐园1》标题与游戏内实际存读档、缩略图、Emote 表情、Live2D 底层和触摸。只用合法隔离副本和新建测试存档 |
| 性能 | 连续场景至少三轮，每轮 60 秒，记录实际呈现数、P50/P95/P99、超过 100 ms 的次数。静态单列 CPU、唤醒次数，动态单列脚本、GPU 回读、提交耗时。恢复用窗口可用至首个有效帧及逐帧画面核对，不能仅靠最终截图 |
| 音视频与长稳 | 至少 20 分钟混合负载，穿插切后台、跳转、菜单、音频焦点及退出。记录内存、线程、句柄、欠载、音画偏差和回调晚到。跨设备和混淆包分别列结果 |
| 无 SDL 证明 | S8 检查 vcpkg 安装树、compile_commands.json、链接映射和静态库来源。用 NDK llvm-readelf -h -l -d -n 与 llvm-nm -D 检查每个打包库。解包核对 DEX、JNI、资源和运行期 maps，排除间接加载。保留库名 libkrkrwgpu3.so 不构成 SDL 依赖 |

出现脚本重复启动、存档损坏、已销毁对象被访问、触摸错位、死锁或崩溃时停止该组切换。回到上一组复现同一用例，保留最小触发条件和修复前后证据。真实性能差异需同负载配对。Live2D 同步读回作为独立渲染课题，不把其收益计入 Rust 调度。

### 6.3 提交与阶段记录

每个完成阶段至少一个独立提交，S5 按服务拆分。提交前检查差异，阶段记录与对应代码同提交。仅通过部分检查时写“部分完成”，列剩余条件。记录使用基线提交和本次变更说明，归档时补最终提交号，避免自引用。禁止提交设备原始日志、商业资产、存档、密钥、本机路径配置和二进制产物。

```text
日期 / 阶段 / 结论
基线提交与改动范围 / 实际构建组合 / 工具链 / 产物身份
构建与静态检查
脚本及契约检查
设备 / 系统 / ABI / GPU / 请求与实际后端
操作步骤 / 预期 / 实际 / 对照指标 / 回退结果
未执行项及原因 / 残余 SDL 依赖 / 下一阶段准入条件
```

**首批提交建议**

1. S0 记录依赖清单和 A/B 可重复基线，保存参数分歧的失败用例。
2. S1 统一 Java 与原生输出选择，补宿主测试并校准 README 的默认构建说明。
3. S1 抽取平台无关事件和会话接口，保留 SDL 转换适配器，验证 A 组。
4. S2 引入 Rust 会话状态机、队列与模拟时钟，在 B 组验证重入与关停。
