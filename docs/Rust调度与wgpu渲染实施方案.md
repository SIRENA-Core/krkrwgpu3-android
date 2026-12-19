# Rust 调度、跨平台 wgpu 渲染与 SDL3 退出方案（Android 首站）

> 历史快照：本文记录当时的实施方案与路径；其中 `Platform.cpp`、`KRKRCall.java`、`sdl3_dialog.cpp`、`tyn-runtime.yml` 等文件已删除或迁移，当前交付路线见 [README](../README.md) 与 [原生单库发布与运行时收尾清单](原生单库发布与运行时收尾清单.md)。

**状态**　2026-12-17 按跨平台目标重开 R6A。本文回应 [Issue #3](https://github.com/SIRENA-Core/krsdl3-android/issues/3) 及其讨论。R3 调度可选，默认关闭。R6A.3 已在隔离宿主接入游戏直出，仍使用 SDL 平台服务。《猫娘乐园1》通过标题、剧情、角色、菜单与后台恢复；读档黑屏已定位为窗口合成缓冲 alpha 被淡出层清零并修复（commit 7788b9f），OpenGL、wgpu 与软件读档验证通过；Emote（《猫娘乐园1》立绘存档）与 Live2D（《炎孕6》12 号存档）已在 wgpu 与 OpenGL 对照通过。宿主渲染契约已收窄为 wgpu（arm64 wgpu 构建默认，启动失败回退 software）与 software，SDK AAR 接入 wgpu 与 Java 自动绑定，旧 GL 参数与未知值只记警告并落到默认，SDL_GPU Vulkan 仅保留为内部实验构建。R6A 因其余游戏、长稳、混淆宿主与 TYN 同步等未覆盖项保持实验状态，详见实施记录。其余接口、参数及验收要求为拟议设计，范围限于本仓库的内核、Android SDK、依赖补丁、构建和测试。

**决策**　保留 C++ 核心、TJS2、KAG、XP3、存档、音频及插件绑定。分别验证 Rust 会话调度与 wgpu Vulkan 渲染。现有 `-render=vulkan` 始终指向 SDL_GPU，候选后端使用独立的 `-render=wgpu`。对宿主只提供 wgpu 与 software 两个渲染入口：arm64 wgpu 构建默认 wgpu、启动失败回退 software，其他构建仅 software；早期 GLES 默认选择与旧 GL/未知参数不再对宿主开放，仅 `KR_ENABLE_VULKAN` 内部实验构建保留既有 GLES/Vulkan 对照。最终目标为独立于 SDL 的内核和平台适配层，旧路径在交付切换前保留。

**当前进度**　见[分阶段实施记录](Rust调度与wgpu实施记录.md)。R0 已完成后端选择、Stage V1 和 A、B、G 同轮采样。R2 至 R4 已提交会话、调度和后端能力改造，剩余验收项见记录。R5 已在 TB375FC 通过独立子图层的 Activity 销毁同步与启动回退验证。G1 真机复查定位到 B 组恢复时静态画面可能等待一个保活周期。现有 SDL_GPU 补帧后，直出与 CAS 共 16 次恢复未再出现整屏近黑，切换中的短暂中央暗区仍可观察到。G1 软件网格优化后，B 组动态页 P95 帧间隔中位数由 100.05 ms 降至 33.33 ms。此前按性能目标停在 R5。现按第 2.1 节推进新路径。

## 1. R0 现有能力与实验目标

[原渲染方案](Android渲染兼容性与Vulkan后端实施方案.md)中的部分窗口、合成、滤镜及恢复工作已落地。以下事实以当前源文件和编译条件为准。

| 位置 | 已有行为 | 对实验的约束 |
| --- | --- | --- |
| [参数解析](../cpp/core/utils/TVPSettings.cpp#L196)和 [SDL 入口](../cpp/environ/sdl3/sdl3_entry.cpp#L77) | 宿主契约构建只接受 `wgpu` 与 `software`（含 `sw`）：arm64 wgpu 构建未指定时默认 wgpu、失败回退 software；默认构建仅 software；旧 GL 参数与未知值记警告落到默认。`KR_ENABLE_VULKAN` 内部实验构建保留旧的 opengl/software/vulkan 选择与 GLES 回退 | 记录原始请求、编译能力、每次尝试、最终后端及失败原因；宿主契约构建不再查询 SDL 渲染驱动 |
| [Vulkan 呈现](../cpp/core/render/vulkan/Presenter.cpp#L64)和 [锐化着色器](../cpp/core/render/vulkan/sharpen.frag) | SDL_GPU 管理设备与交换链。启动前验证 Vulkan 驱动及 2×2 离屏上传、采样和读回。支持 `-vkfilter=cas`，部分滤镜失败可直出 | wgpu 需要与这条路径同负载对比。分别记录设备初始化、真实呈现、滤镜是否生效 |
| [后端工厂](../cpp/core/render/TVPCompositor.cpp#L2274)、[Vulkan 后端](../cpp/core/render/vulkan/Backend.inc#L4)与 [图层管理器](../cpp/core/render/RenderManager.cpp#L5557) | Vulkan 继承软件后端，窗口纹理保留 CPU 副本，按脏矩形更新 GPU 镜像。默认图层管理器仍为 software，插件网格和掩码可在 CPU 处理 | 分开测量窗口呈现与图层合成。动态底层、D3D 合成及视频可能发生整幅上传，不能按普通窗口的脏矩形估算 |
| [逐帧入口](../cpp/environ/sdl3/EngineSession.cpp) | 三条路径均有 500 ms 静态保活。SDL_GPU 从后台恢复后会补一次呈现。尺寸查询失败、Vulkan Begin 失败、交换或呈现失败共用 [RetryPresent](../cpp/environ/sdl3/sdl3_entry.cpp#L66)。前两次各等至少 16 ms，之后 500 ms，第 9 次失败进入 `FailOutput` | 查询成功但尺寸为零不计失败。GLES 上下文改变、Vulkan 收到设备丢失或重置事件直接报错。各类故障分别统计 |
| [Android SDL 补丁](../vcpkg/ports/sdl3/android-vulkan.patch) | Vulkan 窗口跳过 EGL 备份与恢复，SDL_GPU 将提交失败传给上层，释放原生窗口前清空属性 | 补丁有构建条件。属性清空不能消除查询与销毁的竞态，SDL_GPU 的提交补丁也不覆盖 wgpu |

[联想实机记录](联想TB375FC渲染验证.md)已有 G1、G2 和 SDL_GPU 故障注入。G2 在 GLES 和初版 Vulkan 都出现过黑屏，修复涉及 Emote 主场景的 Alpha 处理。最终配对库验证了 Vulkan 下存档与读档界面的显示和操作，未验证实际存取。GLES 对照的 SDL3 版本不同。10 次后台恢复中曾有一次采样全黑。上述结果不能证明通用驱动故障、跨设备稳定性或 wgpu 收益。

R0 用同一份启用 SDL_GPU 的配对库和隔离 APK 重采本文第 6 节的 A、B、G，以免换 SDL3 或补丁影响对照。另用默认构建核对未传参数、旧别名及未知值。两份方案组号不同，记录时写全实际后端。每轮登记设备、系统、GPU 驱动、页大小、源码、构建开关和双库身份。明确具体故障的复现条件或性能预算、允许退化范围与测量方法。仅以性能或兼容性立项时，缺少两项依据则止于 R5。跨平台迁移按第 2.1 节验收。

## 2. 实施顺序与停止条件

各阶段独立验收和回退，阶段内按问题拆分提交。R3 与 R4 共享 R2 的 C++ 接口。R4 必须能在关闭 Rust 调度时工作。R6A 后可直接走 R7，只有测量支持时才投入 R6B、R6C。

| 阶段 | 实施范围 | 通过条件 |
| --- | --- | --- |
| R0 基线 | 核对源码、构建变体、现有样本及测量工具 | 对照结果可复现，列明未覆盖项和继续条件 |
| R1 构建 | Rust staticlib、内部 C ABI、版本查询、双向调用、CI | 关闭开关无需 Rust，SDK 双 ABI 构建通过。开启后 arm64 实机完成双向调用，ABI、链接和体积有记录 |
| R2 C++ 核心 | 从 SDL 回调抽取生命周期，原 C++ 入口先使用。处理重入、等待取消、部分初始化失败及退出 | 原入口通过第 3 节用例，脚本副作用与旧基线一致，无重复启动和清理 |
| R3 可选调度 | Rust 调用 R2 接口，沿用原有 GLES、SDL_GPU 和软件路径 | 通过同一组重入和退出用例，记录调度成本。未通过时关闭调度，继续用 C++ 驱动 R4 |
| R4 输出与资源 | 在现有后端拆分能力、定义句柄所有权、统一尺寸快照，先模拟再接 Android 回调 | 第 4 节的销毁并发、触摸、旧回调、资源释放和首帧测试通过，原三条路径无回归 |
| R5 最小呈现 | 隔离进程的唯一 SDL 窗口验证 wgpu、Vulkan 与 Surface，不接游戏 | 确认真实驱动、方向色块、透明边缘、重建和故障行为。没有可靠的销毁同步或启动回退时停止 |
| R6A 窗口合成 | CPU 图层与插件目标保持不变，只替换窗口合成和呈现 | 与 B 组同负载比较，基础 TJS、G2、透明窗口与触摸通过。达不到预定目标时保留实验状态 |
| R6B 条件实施 | 测量表明上传、读回或目标复制为瓶颈时，迁移 GPU 纹理、离屏目标与同步 | 读写一致、资源有界、无常规帧整屏往返。独立报告收益和回退成本 |
| R6C 条件实施 | 确认 CPU 图层合成为瓶颈，且 R6B 已通过后，再引入 wgpu 图层管理器 | 方法、文字、混合、插件像素访问和脚本可见行为通过回归。保留 CPU 管理器可选构建 |
| R7 复杂内容 | 按实际采用的 R6 路径完成插件、视频、转场和滤镜回归 | 每项有样本、能力和失败记录，未覆盖能力不得标为支持 |
| R8 评估与交付 | 对照、跨设备、构建产物和回滚演练 | 按第 6 节分别决定调度与渲染是否保留、扩大试用或停止。默认值变更另行决策 |

**调度与渲染分开决策。** R3 用 C 对 A、D 对 B 核对脚本顺序、停止延迟和每轮调度成本。R2 已解决的问题计入 C++ 基线，不能归为 Rust 收益。R3 即使通过等价性测试，仍需独立说明保留调度层的收益和维护成本。E 组可以单独验证 wgpu。

若 R5 后的目标是兼容性，先用当前 B 组证明问题仍存在，再将最小复现带入 R6A。若目标是性能，先用相同的合成负载验证有改善空间。R6A 后若问题仍存在且测量指向图层或上传环节，可按表进入相应实验，不能凭色块或平均 FPS 推进全量迁移。

**原性能目标复核**　[实测记录](Rust调度与wgpu实施记录.md)区分了 Surface 无数据、读到黑帧和整屏录制中的过渡暗区。[静态回归](../tests/session/README.md#静态恢复回归)可复现修复前的半秒等待，后续用修复后的 B 作为对照。若仍有兼容性问题，需带入可在该版本复现的场景和时点。G1 动态页三轮实测，软件 [DrawMesh](../cpp/core/render/TVPCompositor.cpp#L985) 每次呈现耗时中位数从 71.85 ms 降至 13.79 ms。优化后窗口绘制与提交约 0.63 ms，仍未建立更换窗口呈现的收益依据。优化版直出恢复 6 次未见整屏黑帧，中央过渡暗区仍存在，尚未定位到窗口合成。下次复核须使用包含网格优化与恢复补帧的 B 组。

### 2.1 跨平台迁移与 SDL 退出顺序

P1–P4 按 [SDL3 解耦与 Rust 运行时实施方案](SDL3解耦与Rust运行时实施方案.md) 的 S0–S10 拆分实施。先在 SDL 宿主对照 C++ 与 Rust 调度，再切换原生宿主和平台服务。下文第 3 节描述 R2/R3 过渡架构，新运行时的会话归属、重入和等待规则见专项方案第 3 节。

本轮目标由性能探索扩展为独立的架构迁移。准入依据是能否去除平台耦合，
R5 的生命周期验证和补帧后的 B 组作为起点。保留性能数据作回归基线。
R6A 可立即实施。R6B、R6C 仍按瓶颈决定，不要求把 CPU 图层重写才可退出 SDL。

| 阶段 | 交付和边界 | 验收与回退 |
| --- | --- | --- |
| R6A.1 共用呈现器 | Rust 独立模块接收 RGBA、脏矩形、行距和绘制区域。Surface 由平台注入。核心不导入 SDL、JNI 或 Android 窗口类型 | 用同一实现做离屏真 GPU 读回和上传边界测试。首选 macOS Metal 和 Android Vulkan。没有适配器须报告未测。可单独撤回模块 |
| R6A.2 原生窗口 | Android 独立宿主直接创建输出。复用 R5 的独立子图层与代际撤销，原生引用持有至交换链释放。渲染线程持有设备，UI 不等待 GPU | APK 不含 SDL Java、so 或 SDL 运行时依赖。检查真机颜色、触摸、后台重建、销毁和无效尺寸。失败时结束测试，不修改现有宿主 |
| R6A.3 游戏合成 | C++ 工厂和逐帧入口接入同一呈现器。保留 DrawMesh、原始 CPU 副本及呈现钩子顺序。先在隔离 SDK 宿主跑 TJS 和真实游戏，分开记录过渡构建仍用到的 SDL 服务 | 黑边、方向、透明、触摸、恢复、停机、上传重试及 G2 按第 5 节验证。保留原版 SDK 独立可启动 |
| P1 生命周期和输入 | 提取平台无关的启动、事件、迭代、停止协议。SDL_Event、SDL_AppResult 留在旧适配层。Android 管理线程、IME、多指、返回键、菜单和弹框 | 复跑 R2–R4 会话、重入、后台、生命周期与触摸测试。保留线程归属和脚本退出语义 |
| P2 非图形服务 | 替换文件与目录、AssetManager、系统信息、线程同步、时钟、日志、URL、对话框、音频输出和 JNI 线程绑定 | 每类独立提交。验证路径编码、XP3、存档副本、取消、暂停恢复、缓冲位置、视频同步、退出。缺失能力显式报错，禁止用空实现通过验收 |
| P3 无 SDL 内核 | 用独立构建裁掉 SDL 源、头、链接、vcpkg 依赖、SDLActivity 和打包逻辑。默认旧版另行保留至交付切换 | 干净构建不安装 SDL，检查编译命令、依赖树、ELF NEEDED/未定义符号、APK 与进程映射。必须跑完整引擎和游戏，只有呈现器通过不能宣称完成 |
| P4 跨平台及交付 | 同一呈现器至少两种原生 GPU 后端实测。第二平台的窗口、输入和音频另做适配，记录移植缺口。按 R7、R8 回归与交付 | 离屏通过不等于第二平台游戏可用。跨设备、20 分钟长稳、插件、混淆和回滚完成后再评审默认切换 |

**依赖清单**　[环境清单](../cpp/environ/CMakeLists.txt)实际编入 SDL 文件、线程、工具、对话框、
音频、入口与会话，另有 Unix 文件适配。`sdl3_input.cpp` 未列入 Android 构建。
`Platform.cpp`（已移除）读取 SDL CPU 信息，[Android 适配](../cpp/environ/android/android_core.cpp)
通过 SDL 获得 JNIEnv，[链接清单](../cpp/cmake_main.txt)依赖 SDL3 和 SDL3_ttf。
[合成器](../cpp/core/render/TVPCompositor.cpp)的软件网格可复用，软件窗口纹理与 SDL 呈现器需分离。
每轮按源清单及产物重核，文件名包含 sdl3 不能作为依赖判据。

**宿主边界**　TYN 留待用户后续改造。本仓库先提供可独立验证的 SDK 和测试宿主。
交接时逐项列明库加载顺序、Build ID、Surface 和代际、游戏参数、资源与存档路径、
首帧、输入和弹框、退出、混淆规则与滤镜接口。Stage V1 的 GLES 句柄不能给 wgpu。
不替换 TYN 文件，不改其校验，不发布。原 SDK 回滚时还原匹配的 Java、资源和两库。
无 SDL 宿主启动失败要向调用方明确返回，不能在进程内偷偷加载 SDL。下文涉及 SDLThread、
双库、SDL 窗口和 GLES 回退的约束仅适用于旧版和仍依赖 SDL 的过渡构建。

## 3. 调度边界与内部 C ABI

```text
SDK / JNI → SDL3 回调 → C++ 入口或 Rust 调度器（二选一）
                         ↓
                C++ TVP / TJS2 / 插件
                         ↓
                图层管理器（默认 CPU）
                         ↓
                C++ 窗口合成适配器
                  ├─ GLES / 软件 / SDL_GPU Vulkan
                  └─ 批量命令 → Rust wgpu → Vulkan
```

SDLThread 驱动唯一主循环。C++ 持有脚本、插件和图层对象。R2 提供会话标识、退出状态及唯一清理入口，R3 只决定调用时机，R4 管理输出代际。Rust 渲染独立持有设备、队列、Surface、资源表及在途工作。Rust 调度关闭时 C++ 也能调用 Rust 渲染。每个窗口同时只允许一个呈现者。

### 3.1 接口与异常

- 控制接口按 `create → start → event/tick → request_stop → destroy` 拆分。渲染接口分为输出绑定与解绑、资源创建、批量提交、读回和退役。两组接口均限内部使用，以版本、结构体大小、定宽整数和状态码描述。C/C++ 与 Rust 双侧验证大小、对齐和字段偏移。
- 批量命令定义操作码、长度、带代际的资源 ID、源与目标矩形、混合方式、上传偏移和行跨度。提交前检查整批的资源类型、代际、读写顺序、边界和乘加溢出。拒绝无效批次，不允许部分执行后报告成功。
- 默认只在调用期间借用内存。异步上传返回前取得副本或显式转移所有权。同步读回先提交相关写入，只等待读回依赖。禁止逐像素跨语言调用、借用 Rust 可变状态或持锁回调 C++、传递 STL 或脚本对象所有权。
- C++ 在本侧处理异常及静默退出。R1 固定 `panic=abort`，不自定义全局分配器，不能承诺 panic 后恢复。若改用 unwind，在 Rust FFI 入口捕获并终止受损会话。禁止异常跨 ABI 展开，常规失败通过状态返回。

### 3.2 启动与退出

[参数列表](../cpp/core/utils/TVPSettings.cpp#L16)为进程静态状态。先拒绝重复启动，再解析参数、初始化 SDL、选择输出、创建窗口和后端，最后调用 [StartApplication](../cpp/core/main/TVPApplication.cpp#L91)。首版同进程只允许启动一个核心，退出重开使用新进程。重建窗口或回退都不得额外启动游戏。

`StartApplication()` 捕获 `EAbort` 和 `eTJSSilent` 后仍可能返回 true。记录启动阶段和明确的结果，不能只看布尔值。[脚本加载](../cpp/core/script/TVPScript.cpp#L1374)已有归档和 `System/Initialize.tjs` 兼容回退。分别统计会话启动次数与内部脚本尝试次数，保留现有搜索顺序和副作用。覆盖无效入口、部分初始化、静默中止、启动后无窗口及重复关闭。

| 退出来源 | 必须保留的行为 | R2 验收 |
| --- | --- | --- |
| [System.exit](../cpp/core/script/tjsNativeSystem.cpp#L65) | 保留 `TVPStartupSuccess` 守卫。生效后同步终止，不得让后续脚本继续执行 | 用退出后的哨兵写入检查。未验证安全退栈前保留现有同步终止路径 |
| [System.terminate 与关窗](../cpp/core/main/TVPSystem.cpp#L1418) | [terminate 和 exit](../cpp/core/script/tjsNativeSystem.cpp#L49) 都检查 `TVPStartupSuccess`。保留 terminate 的异步退出和退出码，关窗另受 `TVPTerminateOnWindowClose` 控制 | 在启动脚本内及启动完成后的定时器中分别调用。后者覆盖后台、重试、模态窗口。[Run](../cpp/core/main/TVPApplication.cpp#L170) 可直接进入进程退出 |
| 脚本异常、输出失败、紧急终止 | 分开记录静默中止、可重试错误和致命错误。保留原 `Platform.cpp`（已移除）的紧急退出对全局析构竞态的规避 | 不依赖 Rust Drop、Java finally 或异步通知必达。另测进程退出后重开 |

可正常返回的路径在最外层统一清理。停止接收任务、取消等待、停止资源生产者，在后端有效时释放插件、图层与纹理，再释放呈现器、上下文、窗口及 SDL。按已完成的初始化步骤逆序清理。核对 [OnExit](../cpp/core/main/TVPApplication.cpp#L262) 和 [SDL_AppQuit](../cpp/environ/sdl3/EngineSession.cpp) 的职责。[TVPSystemUninit](../cpp/core/main/TVPSystem.cpp#L354) 的标志会复位，须另设会话级清理守卫。记录退出期限与超时后行为，覆盖 SDK [等待 SDLThread 最多 1000 ms](../android/sdk/java/org/libsdl3/app/SDLActivity.java#L703) 后仍调用 nativeQuit 的场景。

### 3.3 重入、跨线程回调和等待

[SDL_AppInit](../cpp/environ/sdl3/EngineSession.cpp) 末尾直接迭代。[模态窗口](../cpp/core/render/MainWindowLayer.cpp#L383)通过 [TVPDrawSceneOnce](../cpp/environ/sdl3/sdl3_entry.cpp#L747) 再次迭代并分发事件。还要覆盖递归子菜单、`TVPBreathe` 再入消息处理及 `Close()` 同步执行脚本。记录嵌套深度与每轮呈现次数，允许不同帧分别呈现。取得帧目标后直至呈现或丢弃，禁止再次取帧。对可返回的嵌套退出只请求停止，正常清理延迟到最外层。

R2、R3 先保持以下行为，并记录各轮 `Run`、消息、定时器和呈现次数。

- [SDL_AppIterate](../cpp/environ/sdl3/EngineSession.cpp) 在检查输出失败后优先处理终止。后台、退避、零尺寸以及失败后的重试帧跳过常规 `Run()`。成功呈现清零后下一轮才恢复。SDL_GPU 恢复时若输出尺寸未变且有上次有效画面，先用现有场景重绘并在下一轮补帧，两次均通过正常取帧与呈现检查后再恢复常规更新。正常静止时仍先执行 `Run()` 再判断是否需要呈现。不能把 500 ms 保活当成脚本节拍。
- [ProcessMessages](../cpp/core/main/TVPApplication.cpp#L189) 在锁内换出队列，锁外执行回调，再推进定时器。回调中新投递的消息留到下一次处理，可能由 [TVPBreathe](../cpp/core/main/TVPEvent.cpp#L1220) 嵌套触发。测试回调内再次投递、打开模态窗口和请求退出的顺序。

**线程要求**　[SDL_AppEvent](https://wiki.libsdl.org/SDL3/SDL_AppEvent) 可能与迭代或退出并发。[SDL 3.4.12 的事件分发](https://github.com/libsdl-org/SDL/blob/release-3.4.12/src/main/SDL_main_callbacks.c#L65-L105) 在 AppInit 返回 `SDL_APP_CONTINUE` 后才安装监听器，遇到即时生命周期事件还会先分发已排队的事件。当前[事件入口](../cpp/environ/sdl3/EngineSession.cpp) 直接处理关窗和输入。R2 要让 SDLThread 独占脚本、输入分发和 GPU 提交，异线程回调只更新原子状态或投递自有载荷，复制文本等借用数据。覆盖启动脚本阻塞期间销毁、输入排队时切后台、退出与回调并发。停止请求必须能直接唤醒阻塞点，不能只排队等下一轮迭代。

| 现有等待点 | 改造要求 |
| --- | --- |
| [菜单 JNI 与递归循环](../cpp/environ/android/android_core.cpp#L193) | 由会话 ID、菜单请求 ID、条目 ID 替代 JNI 读取全局菜单和事件携带裸指针。仅 SDLThread 解析有效对象。QUIT 向外传播，避免其他事件反复入队。测试子菜单、迟到点击与重复关闭 |
| 输入框（原 `KRKRCall.java`，已删除） | 替换无期限轮询共享标志。无 Activity、确认、取消、销毁及迟到结果都只能完成请求一次 |
| SDL 消息框（原 `sdl3_dialog.cpp`，已删除） | `FailOutput` 和 [ShowException](../cpp/core/main/TVPApplication.cpp#L162) 都会走此路径。[SDLActivity](../android/sdk/java/org/libsdl3/app/SDLActivity.java#L1586) 先投递 UI 任务，再无期限等待 dismiss 通知。覆盖通知先到、无法显示、宿主销毁和重复关闭。错误提示不得卡住退出，保留正常脚本弹框的按钮返回值 |
| 文件和目录选择（原 `sdl3_dialog.cpp`，已删除） | 回调不持有可提前返回的栈地址。独立请求对象同步发布结果，取消后保留安全的回调上下文直到能确认不再回调。测试无响应、超时、销毁与下一次请求 |

## 4. R4 输出、资源与首帧

### 4.1 拆分后端能力

[IsHardware()](../cpp/core/render/TVPCompositor.h#L31) 同时控制多种历史约定。现有 SDL_GPU 后端继承软件实现，仍返回 false。先在原有后端引入显式能力并验证行为等价，逐项替换调用点。不得仅靠将 wgpu 标为硬件后端来复用 GLES 分支。

| 能力 | 需核对的使用点 | 验收 |
| --- | --- | --- |
| 窗口坐标单位 | [窗口合成](../cpp/core/render/TVPCompositor.cpp#L2350)、[Live2D 底层](../cpp/plugins/krkrlive2d.cpp#L2381) | 像素与归一化只转一次，缩放、居中及黑边一致 |
| 读回行方向与跨度 | [Live2D 图层回填](../cpp/plugins/krkrlive2d.cpp#L2531) | 四角标记、非紧密行距、裁剪读回都正确 |
| 目标直接采样、CPU 可访问性 | [DrawDeviceD3D](../cpp/plugins/DrawDeviceD3D/DrawDeviceD3D.cpp#L643) | 分别验证目标别名和锁定上传，不向 GPU 目标索取未同步的 CPU 指针 |
| 图层合成、压缩纹理、混合与掩码 | [后端接口](../cpp/core/render/TVPCompositor.h#L100)和 [图层管理器](../cpp/core/render/RenderManager.h) | 每项区分原生、CPU 回退和不支持。不可用操作须报告原因 |

[TVPSprite](../cpp/environ/PlatformView.h#L21) 用联合体存放不同类型的纹理，`borrowedTexture` 不能单独证明所有权。[D3D 析构](../cpp/plugins/DrawDeviceD3D/DrawDeviceD3D.cpp#L74)手动解除外部目标别名。C++ 适配器须区分窗口纹理、离屏目标、采样视图与借用关系。Rust 资源表校验会话、设备代际、槽位、槽位代际和类型。释放别名不得销毁原目标，原目标退役后拒绝新引用，等所有相关提交完成再回收。测试窗口先销毁、插件先销毁、读回中销毁、重复释放和槽位复用。

### 4.2 Surface 与输入

**R5 实测调整**　[隔离探针](../tests/wgpu/README.md)使用 API 29+ 独立 SurfaceControl 子图层。第 2、3 项的直接借用方案仅保留为风险说明。实际交换链使用子图层自有 Surface，父窗口只负责挂载和输入。先撤销代际并脱离父级，SDLThread 独立回收，禁止对 SurfaceHolder 原窗口采用延迟释放策略。旧系统仍使用现有后端。

1. 分别维护会话、输出和设备代际。旋转不自动废弃全部设备纹理。以 SDK [SDLSurface](../android/sdk/java/org/libsdl3/app/SDLSurface.java#L100) 的创建、尺寸改变、暂停及销毁顺序核对原生通知。先模拟连续重建、同地址复用和迟到事件。
2. 在与销毁互斥的有效期内查询 [SDL 窗口属性](https://wiki.libsdl.org/SDL3/SDL_GetWindowProperties)。使用 `SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER` 取得 `ANativeWindow`，`SDL_PROP_WINDOW_ANDROID_SURFACE_POINTER` 指向 EGLSurface。跨出借用期前用 [ANativeWindow_acquire](https://developer.android.com/ndk/reference/group/a-native-window#anativewindow_acquire) 取得额外引用。创建通知、有效尺寸、当前代际和前台条件齐备后才允许取帧。
3. [Android 销毁回调](https://developer.android.com/reference/android/view/SurfaceHolder.Callback#surfaceDestroyed(android.view.SurfaceHolder)) 返回前必须确保渲染线程停止访问旧 Surface。R4 在 SDK 或 [SDL 原生销毁入口](https://github.com/libsdl-org/SDL/blob/release-3.4.12/src/core/android/SDL_android.c#L1206-L1240) 明确同步点。先使旧代际失效，封闭取帧与呈现入口，协调在途提交，丢弃未呈现帧。SDLThread 释放 wgpu Surface 后再归还额外引用。禁止 UI 线程等待 GPU 空闲或持有 SDL 活动锁等待 SDLThread。仅轮询属性、持有引用或收到后台事件均不足以通过。R4 用模拟阻塞验证，R5 在真实取帧、重配、呈现期间触发销毁，若无法保证同步则停止接入。
4. 重建时重新查询尺寸、格式与呈现能力。[输入](../cpp/environ/sdl3/sdl3_entry.cpp#L362)使用逻辑尺寸，GLES 和 Vulkan 呈现使用物理像素，[游戏命中](../cpp/core/render/MainWindowLayer.cpp#L902)还依赖 Sprite 偏移与缩放。按输出代际发布同一份逻辑尺寸、物理尺寸、游戏尺寸、视口和缩放快照。嵌套迭代返回后重新检查快照。测试逻辑与物理尺寸不同、横竖屏、四角按钮、黑边和重建中的触摸。
5. 统一记录是否请求刷新、是否保活、是否实际提交和失败次数。保留 [TVPRequestPresent / TVPConsumePresentRequest](../cpp/core/render/TVPCompositor.cpp#L74)。GLES 上下文改变沿用 `FailOutput`，首次原型不承诺设备丢失后全量恢复。

**首帧契约**　区分预热、测试和游戏帧，记录会话、输出代际、帧号。分别记录内核提交、请求呈现和宿主确认当前输出取得游戏帧。[wgpu 的 Queue::present](https://docs.rs/wgpu/latest/wgpu/struct.Queue.html#method.present) 只安排呈现，没有同步显示成功返回值。队列完成也不能证明画面已显示。内核只报告候选帧，宿主确认同代际的有效游戏帧后才可通知就绪一次。无法关联时标为未验证。

R5 在隔离宿主验证呈现与重建，用模拟事件检查离屏探测、无游戏内容的清屏、提交失败、旧代际及重复通知均不触发就绪。R6A 用真实 TJS 纯黑帧验证，不以亮度判断就绪，不向游戏 Surface 提交测试图。

## 5. wgpu 接入与兼容回归

### 5.1 R5 独立最小帧

R5 依据实际工具链验证并锁定 wgpu、raw-window-handle 和着色器输入所需的 features，记录 Rust 最低版本、Cargo.lock 与 Android 目标。仅启用所需的 Vulkan 图形后端。[本仓库固定的 SDL 3.4.12](../vcpkg/ports/sdl3/vcpkg.json#L3) 在 [Android 只允许一个 SDL 窗口](https://github.com/libsdl-org/SDL/blob/release-3.4.12/src/video/android/SDL_androidwindow.c#L32-L89)。测试进程不启动游戏，以 `SDL_WINDOW_VULKAN` 创建唯一窗口，按第 4 节取得原生句柄，由 wgpu 创建 Surface。[原生句柄](https://docs.rs/wgpu/latest/wgpu/enum.SurfaceTargetUnsafe.html#variant.RawHandle) 须有效至 Surface 释放完毕。同一窗口不创建 SDL_GPU 呈现器或 EGLSurface。验证适配器与 Surface 兼容性、格式、颜色空间、透明度、呈现模式、限额和实际驱动。

先离屏验证纹理上传、采样、着色器、透明边缘与读回，再显示方向色块。本次核对的 [wgpu 文档版本为 31.0.1](https://docs.rs/wgpu/31.0.1/wgpu/struct.Device.html)，[隔离探针](../tests/wgpu/README.md)锁定同版本。下表保留直接呈现的验收要求，故障注入区分可返回的失败、异步错误和进程终止。

| 阶段 | 行为与验收 |
| --- | --- |
| [配置与重配](https://docs.rs/wgpu/latest/wgpu/struct.Surface.html#method.configure) | 预检非零尺寸、格式及颜色空间，释放旧帧，串行配置与提交。重配可能等待 GPU 空闲，合并重复尺寸事件。无效配置或仍持有旧帧可能 panic，`panic=abort` 下无法进程内回退 |
| [取帧](https://docs.rs/wgpu/latest/wgpu/enum.CurrentSurfaceTexture.html) | Success 正常绘制。Suboptimal 带有效帧，处理完再安排重配。Timeout 有界重试，Occluded 暂停并保留刷新需求。Outdated 重配，Lost 核对设备状态并等待有效输出重建 Surface。Validation 记录错误并停止重复提交同一批次 |
| [设备与异步结果](https://docs.rs/wgpu/latest/wgpu/struct.Device.html) | 初始化时接入错误作用域、未捕获错误和设备丢失回调。为读回、回调及退役安排轮询，覆盖静止、暂停与退出。回调携带代际，禁止重入脚本。运行中设备丢失或内存不足时停止提交并安全退出 |

### 5.2 R6A 窗口合成

在 [TVPInitializeRenderBackend](../cpp/core/render/TVPCompositor.cpp#L2274) 增加 C++ 适配器，沿用 CPU 图层和插件目标。现有 `vk::Open` 在启动脚本前创建呈现器，合成后端可到首次创建纹理或绘制才初始化。wgpu 启动探测要提前覆盖必要的设备、Surface 配置和管线创建。同步修改 [SDL 逐帧分支](../cpp/environ/sdl3/sdl3_entry.cpp#L515) 的物理尺寸查询、取帧、呈现和退出清理。仅修改工厂会落入使用 `tvp_renderer` 的软件呈现分支。

**上传与重试**　[tTVPBasicDrawDevice::Show](../cpp/core/render/DrawDevice.cpp#L585) 先消费脏区与全量标志，非 GLES 分支还处理单独的全量请求。[窗口层](../cpp/core/render/MainWindowLayer.cpp#L513) 调整尺寸时覆盖整图。[TVPUpdateTexture](../cpp/core/render/TVPCompositor.cpp#L2505) 已将源指针偏移到更新区域。对 RGBA8 的非空矩形按原行距逐行取数，校验最小可读跨度 `(h - 1) * pitch + w * 4`，避免重复偏移或读过末行。区分 [Queue::write_texture 与缓冲区复制的行对齐要求](https://docs.rs/wgpu/latest/wgpu/struct.TexelCopyBufferLayout.html)。覆盖非零起点、右下角窄矩形、带填充行距和连续更新。上传失败或镜像重建时，适配器保留待同步区域或从 CPU 副本全量重传，用无后续写入的静止场景验证恢复。单独请求再呈现不会重建已消费的脏区。

- 宿主契约下 wgpu 启动失败（未绑定输出、无可用 Vulkan 设备等）采用 `wgpu → 软件` 回退：在 `StartApplication()` 前关闭 wgpu、销毁 Vulkan 窗口、按普通窗口重建并创建 SDL 渲染器，每条路径最多一次，回退成功仍记候选后端未通过。早期拟议的 `wgpu → GLES → 软件` 未对宿主开放；`KR_ENABLE_VULKAN` 内部实验构建保留既有 `vulkan → GLES → 软件` 对照不变。两条 Vulkan 路径互不隐式替代。
- 保留 PrePresent → BeginFrame → 条件底层 → 窗口合成 → Overlay → EndFrame。每个钩子只有一个槽，禁止覆盖 [Live2D 注册](../cpp/plugins/krkrlive2d.cpp#L2467)。区分普通、预乘、对话框及 RGB 恢复合成，逐项验证混合因子、裁剪、插值和颜色通道。
- 保留[主场景判定](../cpp/core/render/TVPCompositor.cpp#L2421)。有效主图的采样 `clearRatio > 0.9`，且已注册 Underlay 钩子或满足 RGB 恢复条件，才走 `DrawWindowTextureScreen`。RGB 恢复要求[使用过普通 Emote 图层](../cpp/plugins/emoteplayer/emoteplayerclass.cpp#L846)、`meanAlpha == 0` 且 `colorOnlyRatio > 0`。普通叠加层不走此分支。[GLES 探针](../cpp/core/render/TVPCompositor.cpp#L1530)对同一纹理每六次探测更新缓存，[CPU 探针](../cpp/core/render/TVPCompositor.cpp#L690)只识别 Target，每隔 16 行、列采样。R6A 保留可探测的 CPU 副本。
- 分别测试钩子已注册、[Live2D 最近 1500 ms 活跃](../cpp/core/render/TVPCompositor.cpp#L2372)和[本帧实际画出底层](../cpp/plugins/krkrlive2d.cpp#L2450)三种状态。[SDL_GPU 合成](../cpp/core/render/vulkan/Backend.inc#L87)在上述 Screen 分支中，无底层时直接复制，有底层时用 `max(R,G,B)` 作 Alpha 并按预乘混合，随后恢复原贴图。用纯黑占位、透明对话框、静态 CG 切换和下一帧无更新检查残留。
- 先做直出，再对照现有基础 CAS。验证启用、关闭、失败直出与高对比边缘，区分着色器已创建和实际生效。[Stage V1](../cpp/core/render/krkrsdl3_stage.h) 保留 GLES3、RGBA8、FBO 和现有注册校验。wgpu 不传入 GPU 句柄，不调用 GLES 舞台回调。

### 5.3 R6B 与 R6C 分开验证

**R6B 纹理与离屏目标**　定义 CPU 副本和 GPU 纹理最近写入方、脏区、锁定与解锁、目标转采样及读回同步。[MainWindowLayer](../cpp/core/render/MainWindowLayer.cpp#L536) 先尝试原生纹理复制，再回退 CPU 上传。对原生句柄先核对类型和设备，禁止把 GL 名称当成 wgpu 资源 ID。测试同源同目标、掩码复用、异步退役和设备失效。无 CPU 副本时不能报告已成功回退。

**R6C 图层管理器**　仅在创建图层及缓存方法前选择管理器，不在脚本运行中热切换。清点 [LayerBitmap 静态方法和字体路径](../cpp/core/render/LayerBitmap.cpp#L2468)、[LayerEx 可写像素缓冲](../cpp/plugins/LayerExBase.hpp#L184)及 [RenderManager](../cpp/core/render/RenderManager.cpp#L5568) 的软件判定。先列出方法、参数、纹理格式、脚本可见结果及回退表，再迁移填充、复制、普通与预乘混合、仿射、透视、插值、掩码和文字。必须保留尚未迁移方法的可验证 CPU 路径。

### 5.4 R7 复杂内容

| 用例 | 核对项 |
| --- | --- |
| G1 与 G2 副本 | G1 标题、剧情、对话、菜单、后台恢复和退出。G2 标题 → 新游戏 → 第一章 → 存档页 → 读档页。另用隔离存档验证实际写入与读取，不覆盖原档 |
| Live2D、Emote、DrawDeviceD3D | 动态底层、普通图层与 D3D 路径、遮罩反转、网格、回填方向、按钮命中、静态 CG 切换、连续创建销毁。G2 在 R6A 首测，后续各路径重测 |
| 视频与转场 | 默认 FFmpeg 的 [CPU RGBA 上传](../cpp/core/media/movie/KRMovieOverlay.cpp#L53)、暂停、跳转、恢复、结束和资源释放。验证逐像素规则转场、gamma、灰度、模糊、颜色表与 ETC2 软件解码 |
| 不支持的能力 | 启动前已知限制选择兼容路径。运行中只使用已验证的局部回退，无法继续时明确失败并允许退出，禁止重启脚本或空实现返回成功 |

## 6. 构建、对照与回滚

### 6.1 构建矩阵

以下沿用现有 `KR_ENABLE_VULKAN`，R1 新增 `KR_ENABLE_RUST`（R3 已接入可选调度），拟新增 `KR_ENABLE_WGPU`（仅渲染），均默认关闭。表中为 arm64 目标组合。R1 用调度开关验证最小双向调用，R3 才接管调度，R5 起才构建 wgpu。

| 调度开关 | SDL_GPU 开关 | wgpu 开关 | 用途 |
| --- | --- | --- | --- |
| 关 | 关 | 关 | 无 Rust 工具链的默认构建 |
| 关 | 开 | 关 | 现有 SDL_GPU 对照，无 Rust 依赖 |
| 开 | 关 | 关 | Rust 调度与原 GLES、软件 |
| 开 | 开 | 关 | Rust 调度与现有 SDL_GPU |
| 关 | 关 | 开 | C++ 调度与 Rust wgpu，仍需 Rust 工具链 |
| 开 | 关 | 开 | Rust 调度与 Rust wgpu |

- 首轮采用分开的 Vulkan 构建，同时启用两个 Vulkan 实现时在配置阶段明确拒绝。先按 ABI 计算实际开关，再在 [project() 之前](../CMakeLists.txt#L66)为任一 Vulkan 路径启用 [vcpkg 的 vulkan feature](../vcpkg.json)，核对 [SDL3 port](../vcpkg/ports/sdl3/portfile.cmake#L1) 实际应用补丁。仅 SDL_GPU 组合编译现有 [Presenter 与 sharpen.inc](../cpp/core/CMakeLists.txt#L103)。现有 `KR_ENABLE_VULKAN` 宏按源文件设置，wgpu 的参数选择、SDL 入口与合成工厂须同时拿到独立宏。[打包脚本](../script/package-tyn.sh#L15) 目前仅识别 SDL_GPU 开关，需按实际构建标识实现。
- 任一 Rust 开关启用时，以 NDK 28.0.13004108、android-28 和固定 Rust 工具链构建 `aarch64-linux-android` staticlib，按 Cargo feature 分离调度与渲染。使用 `--locked`，关闭渲染时检查依赖树不引入 wgpu。在 [CMake 链接目标](../cpp/cmake_main.txt#L29)声明输入、输出和依赖，按 ABI、配置及 features 隔离产物。静态链接进 `libkrkrsdl3.so`，沿用动态 `libSDL3.so`。
- [SDK](../android/sdk/build.gradle#L19) 的 armeabi-v7a 保持纯 C++，配置日志明确实际生效的开关。保留 SDK 双 ABI AAR 校验，按阶段验证 arm64 六组原生构建。若停止 R3，跳过后续依赖调度的组合并注明原因。原 `tyn-runtime.yml`（已删除）仅构建 arm64，扩展时保持实验任务默认不发布。私有 Cubism 原件与中间产物不得进入公开缓存或附件。
- 对比两库 SHA-256、Build ID、架构、各 LOAD 段 16 KiB 对齐、NEEDED、`_Unwind_*`、动态符号和体积。保留 JNI、SDL_main、Stage V1 及既有必要 C++ 导出，不新增 `libc++_shared`。编译并实机执行 [C 契约测试](../tests/render/stage_contract.c)。记录依赖许可，段对齐与 16 KiB 页设备实测分别报告。

**宿主配套**　仅更新两份库不会同步 Java 或资源。R2 若调整请求 ID、菜单或输入签名，逐项对齐 [android_core.cpp](../cpp/environ/android/android_core.cpp)、`KRKRCall`（已删除）、[KRKRActivity](../android/sdk/java/org/tvp/krkrsdl3/KRKRActivity.java) 和[混淆规则](../android/sdk/consumer-rules.pro)。R2 消息框和 R4 Surface 若改 Java，另列 SDLActivity、SDLSurface、SDL JNI 注册及销毁顺序。R6A 单列新参数、实际后端、首帧确认和滤镜能力。TYN 需单独同步对应宿主、必要资源及双库身份，在混淆包验证。未同步前保持旧入口可用，不向旧库传 `wgpu`。

### 6.2 运行对照与故障测试

| 组别 | 调度 | 渲染 | 主要比较 |
| --- | --- | --- | --- |
| A | C++ | GLES | 同轮传统基线 |
| B | C++ | SDL_GPU Vulkan | 现有 Vulkan 基线 |
| C | Rust | GLES | C 对 A，调度影响 |
| D | Rust | SDL_GPU Vulkan | D 对 B，调度兼容性 |
| E | C++ | wgpu Vulkan | E 对 B，同为 CPU 图层时比较呈现 |
| F | Rust | wgpu Vulkan | 通过呈现器 scheduler feature 合并为一个静态库。F 对 E，调度影响。F 对 D，渲染差异 |
| G | C++ | 软件合成 | 显式软件作为基线，启动回退单列，记录实际 SDL 呈现驱动 |

先比较直出。A、C 分别与 B、D 共用对应调度的 SDL_GPU 构建，G 用 B 的配对库。E、F 使用独立 wgpu 构建，对比 B、D 时核对 SDL3 哈希和补丁差异。若 R4 改动 SDL3，同步重采受影响的对照组。R6B、R6C 各自与上一步使用相同调度及负载比较。若 R3 停止，C、D、F 标为未执行，继续 A、B、E、G。各组必须记录请求与实际后端，回退结果单列，不计入目标后端性能。

[隔离入口 RenderTest](../tests/render/tyn/java/RenderTest.java#L24) 当前只支持显式 GLES、`--ez vk true` 和优先级更高的 `--ez sw true`。R0 测默认值或未知值需另传原始参数，R6A 改用[独立会话宿主](../tests/session/README.md#实验性-wgpu-直出)。现有 `--ez cas true` 在 GLES 打开宿主滤镜及分析浮层，在 Vulkan 追加 `-vkfilter=cas`。滤镜组先核对处理分辨率、着色器、浮层和实际输出，条件不同则单列功能结果。

按[隔离测试说明](../tests/render/README.md)使用独立测试包和游戏副本。保留 [SDL 故障 1–8](../tests/render/faults.cpp)，其中 7、8 包装 SDL_GPU 创建，4 包装 SDL_RenderPresent，不能代替 wgpu 故障注入。新增仅测试构建启用的 Rust 注入点，分别检查下列行为。

| 注入时机 | 期望结果 |
| --- | --- |
| 启动前无适配器、设备创建失败、配置预检或必要着色器失败 | 对可捕获的失败释放已创建资源，按第 5 节启动回退。R5 不启动游戏，R6A 游戏只启动一次。panic 单列为进程失败 |
| 取帧超时、尺寸过期、Surface 丢失、提交期间销毁 | 按错误类型重试、重配或重绑。没有过期呈现、重复取帧或无限等待 |
| 运行中设备丢失、内存不足、无效句柄、批次越界 | 失效设备停止提交。无效命令整批拒绝，记录原因，无越界访问或重复释放 |
| 可选滤镜创建失败、关闭时迟到回调 | 能安全直出时保留原画面。关闭后拒绝旧请求，释放计数配对 |

### 6.3 R8 验收与回滚

1. 首测联想 TB375FC，Android 16、Mali-G615 MC5、4 KiB 页。扩大试用前补测 Adreno、其他 Android 版本、16 KiB 页设备和不具备所需 Vulkan 能力的环境。真实故障、模拟故障、未测项目分栏。仅提交脱敏统计，不提交商业游戏画面、原档或原始日志。
2. 固定样本片段、分辨率、刷新率、亮度、滤镜及起始温度范围。每组性能测量至少三轮，另做冷启动 5 次、前后台恢复 10 次、退出重开 5 次和连续运行 20 分钟。每次恢复检查首个有效帧及持续更新。用[自建动画](../tests/render/startup.tjs)扩展四角、文字、透明边缘、按钮、读回及模态重入测试。纯色区逐像素对比，边缘误差阈值在采样前约定。
3. 记录冷启动到首个游戏帧、P50/P95/P99 帧间隔、CPU 图层耗时、GPU 时间、上传与读回次数及字节数、FFI 调用与批次数、静态提交次数、资源创建释放和峰值、内存与温度。[frame_intervals.py](../tests/render/frame_intervals.py) 只覆盖连续帧间隔。未采得 GPU 时间时标为缺失，不用 CPU 提交时间替代。[SWRender perf](../cpp/core/render/DrawDevice.cpp#L31) 也用于 SDL_GPU，统计非 GLES 绘制设备的更新耗时、请求像素和全量原因。另在后端统计实际传输，区分脏区、[D3D 整图](../cpp/plugins/DrawDeviceD3D/DrawDeviceD3D.cpp#L663)、视频、底层、RGB 恢复、探针与游戏主动读回。
4. 性能和兼容性实验须有可重复的兼容性修复或达到 R0 预设预算，跨平台路线须通过第 2.1 节全链路验收，且无新增黑屏、触摸偏移、重复脚本初始化、死锁或持续资源增长。缺证据则保持默认关闭。分别记录 Rust 调度与 wgpu 的结论，保留现有 SDL_GPU 对照，淘汰后端须另行评审。
5. 回滚演练覆盖下次启动选择已验证后端、仅关闭调度、仅关闭 wgpu、同时关闭两者后无 Rust 工具链重建。恢复上一组配对库并核对身份，保留旧版资产。授权发布前从最终交付物复测，记录源码、工具链、features、许可、体积、ABI、已知限制和回滚版本，排除故障注入构建。
