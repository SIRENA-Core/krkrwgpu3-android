# Android 端 Rust 调度、C++ 核心与 wgpu 渲染实施方案

**状态**　2026-12-16 修订，候选方案，尚未实施。以 krsdl3-android `a649668` 为基线，回应 [Issue #3](https://github.com/SIRENA-Core/krsdl3-android/issues/3)。范围限于本仓库的内核、Android SDK、依赖补丁、构建和测试。下文的 Rust 接口、开关、参数及验收要求均为拟议设计。

**决策**　保留 C++ 核心、TJS2、KAG、XP3、存档、音频及插件绑定。分别验证 Rust 会话调度与 wgpu Vulkan 渲染。现有 `-render=vulkan` 始终指向 SDL_GPU，候选后端使用独立的 `-render=wgpu`。保留 GLES 默认选择及软件入口。是否长期维护两条 Vulkan 路径，等 R8 对照结果再决定。

**首个交付**　先完成 R0 基线记录。获准实施后，首个代码提交仅做 R1 的构建接线与双向调用，不引入 wgpu、不改游戏主循环、不发布运行库。

## 1. R0 现有能力与实验目标

原稿基于 `a6039db`。[原渲染方案](Android渲染兼容性与Vulkan后端实施方案.md)中的部分窗口、合成、滤镜及恢复工作已落地。以下事实以当前源文件和编译条件为准。

| 位置 | 已有行为 | 对实验的约束 |
| --- | --- | --- |
| [参数解析](../cpp/core/utils/TVPSettings.cpp#L196)和 [SDL 入口](../cpp/environ/sdl3/sdl3_entry.cpp#L67) | 视频初始化后选择后端。未指定时优先可用 GLES，显式未知值落到软件。启用 `KR_ENABLE_VULKAN` 后识别 `vulkan` | 保留 `opengl/gl/gpu` 和 `software/sw`。记录原始请求、编译能力、每次尝试、最终后端及失败原因 |
| [Vulkan 呈现](../cpp/core/render/vulkan/Presenter.cpp#L64)和 [锐化着色器](../cpp/core/render/vulkan/sharpen.frag) | SDL_GPU 管理设备与交换链。启动前验证 Vulkan 驱动及 2×2 离屏上传、采样和读回。支持 `-vkfilter=cas`，部分滤镜失败可直出 | wgpu 需要与这条路径同负载对比。分别记录设备初始化、真实呈现、滤镜是否生效 |
| [后端工厂](../cpp/core/render/TVPCompositor.cpp#L2274)、[Vulkan 后端](../cpp/core/render/vulkan/Backend.inc#L4)与 [图层管理器](../cpp/core/render/RenderManager.cpp#L5557) | Vulkan 继承软件后端，窗口纹理保留 CPU 副本，按脏矩形更新 GPU 镜像。默认图层管理器仍为 software，插件网格和掩码可在 CPU 处理 | 分开测量窗口呈现与图层合成。动态底层、D3D 合成及视频可能发生整幅上传，不能按普通窗口的脏矩形估算 |
| [逐帧入口](../cpp/environ/sdl3/sdl3_entry.cpp#L471) | GLES、软件、SDL_GPU 都有 500 ms 静态保活。呈现失败时先短延迟重试，随后退避，连续第 9 次失败进入 `FailOutput`。后台和零尺寸暂停 | 新后端保留刷新请求和保活对照。区分可重试失败、失效输出和设备丢失 |
| [Android SDL 补丁](../vcpkg/ports/sdl3/android-vulkan.patch) | Vulkan 窗口跳过 EGL 备份与恢复，SDL_GPU 将提交失败传给上层，释放原生窗口前清空属性 | 补丁有构建条件。属性清空不能消除查询与销毁的竞态，SDL_GPU 的提交补丁也不覆盖 wgpu |

[联想实机记录](联想TB375FC渲染验证.md)已有 G1、G2 和 SDL_GPU 故障注入。G2 在 GLES 和初版 Vulkan 都出现过黑屏，修复涉及 Emote 主场景的 Alpha 处理。最终配对库验证了 Vulkan 下存档与读档界面的显示和操作，未验证实际存取。GLES 对照的 SDL3 版本不同。10 次后台恢复中曾有一次采样全黑。上述结果不能证明通用驱动故障、跨设备稳定性或 wgpu 收益。

R0 先登记设备、系统、GPU 驱动、页大小、源码、构建开关和双库身份。按第 6 节重采 A、B、G，明确具体故障的复现条件或性能预算、允许退化范围与测量方法。若两项都没有，最多做到 R5 的隔离原型。

## 2. 实施顺序与停止条件

每行独立提交、验收和回退。R3 与 R4 共享 R2 的 C++ 接口。R4 必须能在关闭 Rust 调度时工作。R6A 后可直接走 R7，只有测量支持时才投入 R6B、R6C。

| 阶段 | 实施范围 | 通过条件 |
| --- | --- | --- |
| R0 基线 | 核对源码、构建变体、现有样本及测量工具 | 对照结果可复现，列明未覆盖项和继续条件 |
| R1 构建 | Rust staticlib、内部 C ABI、版本查询、双向调用、CI | 关闭开关无需 Rust，SDK 双 ABI 构建通过。开启后 arm64 实机完成双向调用，ABI、链接和体积有记录 |
| R2 C++ 核心 | 从 SDL 回调抽取生命周期，原 C++ 入口先使用。处理重入、等待取消、部分初始化失败及退出 | 原入口通过第 3 节用例，脚本副作用与旧基线一致，无重复启动和清理 |
| R3 可选调度 | Rust 调用 R2 接口，沿用原有 GLES、SDL_GPU 和软件路径 | 通过同一组重入和退出用例，记录调度成本。失败时关闭调度，继续用 C++ 驱动 R4 |
| R4 输出与资源 | 在现有后端拆分能力、定义句柄所有权、统一尺寸快照，先模拟再接 Android 回调 | 第 4 节的销毁并发、触摸、旧回调、资源释放和首帧测试通过，原三条路径无回归 |
| R5 最小呈现 | 独立测试窗口验证 wgpu、Vulkan 与 Surface，不接游戏 | 确认真实驱动、方向色块、透明边缘、重建和故障行为。没有可靠的销毁同步或启动回退时停止 |
| R6A 窗口合成 | CPU 图层与插件目标保持不变，只替换窗口合成和呈现 | 与 B 组同负载比较，基础 TJS、G2、透明窗口与触摸通过。达不到预定目标时保留实验状态 |
| R6B 条件实施 | 测量表明上传、读回或目标复制为瓶颈时，迁移 GPU 纹理、离屏目标与同步 | 读写一致、资源有界、无常规帧整屏往返。独立报告收益和回退成本 |
| R6C 条件实施 | 确认 CPU 图层合成为瓶颈，且 R6B 已通过后，再引入 wgpu 图层管理器 | 方法、文字、混合、插件像素访问和脚本可见行为通过回归。保留 CPU 管理器可选构建 |
| R7 复杂内容 | 按实际采用的 R6 路径完成插件、视频、转场和滤镜回归 | 每项有样本、能力和失败记录，未覆盖能力不得标为支持 |
| R8 评估与交付 | 对照、跨设备、构建产物和回滚演练 | 按第 6 节分别决定调度与渲染是否保留、扩大试用或停止。默认值变更另行决策 |

若 R5 后的目标是兼容性，先用当前 B 组证明问题仍存在，再将最小复现带入 R6A。若目标是性能，先用相同的合成负载验证有改善空间。R6A 后若问题仍存在且测量指向图层或上传环节，可按表进入相应实验，不能凭色块或平均 FPS 推进全量迁移。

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
| [System.terminate 与关窗](../cpp/core/main/TVPSystem.cpp#L1418) | 保留异步退出和退出码。处理 [Run](../cpp/core/main/TVPApplication.cpp#L170) 当前直接进入进程退出的路径 | 后台、重试、模态窗口中都能停止。不能假定总会返回 SDL 回调 |
| 脚本异常、输出失败、紧急终止 | 分开记录静默中止、可重试错误和致命错误。保留 [紧急退出](../cpp/environ/Platform.cpp#L14) 对全局析构竞态的规避 | 不依赖 Rust Drop、Java finally 或异步通知必达。另测进程退出后重开 |

可正常返回的路径在最外层统一清理。停止接收任务、取消等待、停止资源生产者，在后端有效时释放插件、图层与纹理，再释放呈现器、上下文、窗口及 SDL。按已完成的初始化步骤逆序清理。核对 [OnExit](../cpp/core/main/TVPApplication.cpp#L262) 和 [SDL_AppQuit](../cpp/environ/sdl3/sdl3_entry.cpp#L672) 的职责。[TVPSystemUninit](../cpp/core/main/TVPSystem.cpp#L354) 的标志会复位，须另设会话级清理守卫。记录退出期限与超时后行为，覆盖 SDK [等待 SDLThread 最多 1000 ms](../android/sdk/java/org/libsdl3/app/SDLActivity.java#L703) 后仍调用 nativeQuit 的场景。

### 3.3 重入、跨线程回调和等待

[SDL_AppInit](../cpp/environ/sdl3/sdl3_entry.cpp#L220) 末尾直接迭代。[模态窗口](../cpp/core/render/MainWindowLayer.cpp#L383)通过 [TVPDrawSceneOnce](../cpp/environ/sdl3/sdl3_entry.cpp#L727) 再次迭代并分发事件。还要覆盖递归子菜单、`TVPBreathe` 再入消息处理及 `Close()` 同步执行脚本。记录嵌套深度与每轮呈现次数，允许不同帧分别呈现。取得帧目标后直至提交或丢弃，禁止再次取帧。嵌套退出只请求停止，正常清理延迟到最外层。

SDLThread 独占脚本、输入分发和 GPU 提交。并发回调只更新原子状态或投递自有载荷。停止请求必须能直接唤醒阻塞点。以下改造先在 R2 的 C++ 路径验证，R3 复用同一组用例。

| 现有等待点 | 改造要求 |
| --- | --- |
| [菜单 JNI 与递归循环](../cpp/environ/android/android_core.cpp#L193) | 由会话 ID、菜单请求 ID、条目 ID 替代 JNI 读取全局菜单和事件携带裸指针。仅 SDLThread 解析有效对象。QUIT 向外传播，避免其他事件反复入队。测试子菜单、迟到点击与重复关闭 |
| [输入框](../android/sdk/java/org/tvp/krkrsdl3/KRKRCall.java#L25) | 替换无期限轮询共享标志。无 Activity、确认、取消、销毁及迟到结果都只能完成请求一次 |
| [文件和目录选择](../cpp/environ/sdl3/sdl3_dialog.cpp#L95) | 回调不持有可提前返回的栈地址。独立请求对象同步发布结果，取消后保留安全的回调上下文直到能确认不再回调。测试无响应、超时、销毁与下一次请求 |

## 4. R4 输出、资源与首帧

### 4.1 拆分后端能力

[IsHardware()](../cpp/core/render/TVPCompositor.h#L31) 同时控制多种历史约定。现有 SDL_GPU 后端继承软件实现，仍返回 false。先在原有后端引入显式能力并验证行为等价，逐项替换调用点。不得仅靠将 wgpu 标为硬件后端来复用 GLES 分支。

| 能力 | 需核对的使用点 | 验收 |
| --- | --- | --- |
| 窗口坐标单位 | [窗口合成](../cpp/core/render/TVPCompositor.cpp#L2350)、[Live2D 底层](../cpp/plugins/krkrlive2d.cpp#L2379) | 像素与归一化只转一次，缩放、居中及黑边一致 |
| 读回行方向与跨度 | [Live2D 图层回填](../cpp/plugins/krkrlive2d.cpp#L2522) | 四角标记、非紧密行距、裁剪读回都正确 |
| 目标直接采样、CPU 可访问性 | [DrawDeviceD3D](../cpp/plugins/DrawDeviceD3D/DrawDeviceD3D.cpp#L643) | 分别验证目标别名和锁定上传，不向 GPU 目标索取未同步的 CPU 指针 |
| 图层合成、压缩纹理、混合与掩码 | [后端接口](../cpp/core/render/TVPCompositor.h#L100)和 [图层管理器](../cpp/core/render/RenderManager.h) | 每项区分原生、CPU 回退和不支持。不可用操作须报告原因 |

[TVPSprite](../cpp/environ/PlatformView.h#L21) 用联合体存放不同类型的纹理，`borrowedTexture` 不能单独证明所有权。[D3D 析构](../cpp/plugins/DrawDeviceD3D/DrawDeviceD3D.cpp#L74)手动解除外部目标别名。C++ 适配器须区分窗口纹理、离屏目标、采样视图与借用关系。Rust 资源表校验会话、设备代际、槽位、槽位代际和类型。释放别名不得销毁原目标，原目标退役后拒绝新引用，等所有相关提交完成再回收。测试窗口先销毁、插件先销毁、读回中销毁、重复释放和槽位复用。

### 4.2 Surface 与输入

1. 分别维护会话、输出和设备代际。旋转不自动废弃全部设备纹理。以 SDK [SDLSurface](../android/sdk/java/org/libsdl3/app/SDLSurface.java#L100) 的创建、尺寸改变、暂停及销毁顺序核对原生通知。先模拟连续重建、同地址复用和迟到事件。
2. 在与销毁互斥的有效期内查询窗口。若独立持有 `ANativeWindow`，在借用仍有效时取得额外引用。创建通知、有效尺寸、当前代际和前台条件齐备后才允许取帧。持有引用不代表输出仍可用。
3. 销毁开始时使旧代际失效，封闭取帧与呈现入口，协调在途提交，丢弃未呈现帧。销毁回调返回前必须确保不再访问旧 Surface。SDLThread 释放 wgpu Surface 后归还额外引用。禁止 UI 线程等待 GPU 空闲或与 SDLThread 相互等待。R4 必须用并发测试证明此顺序，单独轮询窗口属性不足以通过。
4. 重建时重新查询尺寸、格式与呈现能力。[输入](../cpp/environ/sdl3/sdl3_entry.cpp#L342)使用逻辑尺寸，GLES 和 Vulkan 呈现使用物理像素，[游戏命中](../cpp/core/render/MainWindowLayer.cpp#L902)还依赖 Sprite 偏移与缩放。按输出代际发布同一份逻辑尺寸、物理尺寸、游戏尺寸、视口和缩放快照。嵌套迭代返回后重新检查快照。测试逻辑与物理尺寸不同、横竖屏、四角按钮、黑边和重建中的触摸。
5. 统一记录是否请求刷新、是否保活、是否实际提交和失败次数。保留 [TVPRequestPresent / TVPConsumePresentRequest](../cpp/core/render/TVPCompositor.cpp#L74)。GLES 上下文改变沿用 `FailOutput`，首次原型不承诺设备丢失后全量恢复。

**首帧契约**　区分预热、测试和游戏帧，记录会话、输出代际、帧号和呈现结果。仅当前代际首次成功呈现的游戏帧产生就绪通知，纯黑游戏帧有效。离屏探测、提交失败、过期回调和重复通知不能触发就绪。R5 用独立测试 Surface 验证交换和重建，用模拟事件验证通知过滤。R6A 再用真实 TJS 黑帧验证，不向游戏 Surface 提交测试图。

## 5. wgpu 接入与兼容回归

### 5.1 R5 独立最小帧

R5 依据实际工具链验证并锁定 wgpu、raw-window-handle 和着色器输入所需的 features，记录 Rust 最低版本、Cargo.lock 与 Android 目标。仅启用所需的 Vulkan 图形后端。以 `SDL_WINDOW_VULKAN` 创建窗口，取得有效原生句柄后由 wgpu 创建 Surface。同一窗口不创建 SDL_GPU 呈现器或 EGLSurface。验证适配器与 Surface 兼容性、格式、颜色空间、透明度、呈现模式、限额和实际驱动。

先离屏验证纹理上传、采样、着色器、透明边缘与读回，再在独立窗口显示方向色块。超时跳过并有界重试，尺寸过期时重新配置，Surface 丢失时等待有效输出后重绑。配置前释放旧帧目标。设备丢失或内存不足时停止提交并安全退出。记录配置、取帧、提交和呈现各自的错误，不能把初始化成功当成已显示。

### 5.2 R6A 窗口合成

在 [TVPInitializeRenderBackend](../cpp/core/render/TVPCompositor.cpp#L2274) 增加 C++ 适配器，沿用 CPU 图层和插件目标。对接 [DrawDevice](../cpp/core/render/DrawDevice.cpp#L595) 的全量与脏矩形更新。[TVPUpdateTexture](../cpp/core/render/TVPCompositor.cpp#L2505) 已将源指针偏移到更新区域，上传时保留源行距，避免重复偏移。验证非零起点、窄矩形、尺寸变化和连续局部更新。

- 对实验请求拟采用 `wgpu → GLES → 软件`，与现有 `vulkan → GLES → 软件` 分别记录，每条路径最多一次。两条 Vulkan 路径互不隐式替代。仅允许在 `StartApplication()` 前切换，先逆序释放已创建资源，再按新标志重建窗口。GLES 后端若已由 `fetchGLInfo()` 创建，在上下文仍有效时关闭。回退成功仍记候选后端未通过。
- 保留 PrePresent → BeginFrame → 条件底层 → 窗口合成 → Overlay → EndFrame。每个钩子只有一个槽，禁止覆盖 [Live2D 注册](../cpp/plugins/krkrlive2d.cpp#L2461)。区分普通、预乘、对话框及 RGB 恢复合成，逐项验证混合因子、裁剪、插值和颜色通道。
- [Emote 标记](../cpp/plugins/emoteplayer/emoteplayerclass.cpp#L846)与[主场景判定](../cpp/core/render/TVPCompositor.cpp#L2384)必须保留。验证使用过普通 Emote 图层、主场景平均 Alpha 为零且 RGB 有效的正例，以及正常透明叠加层、纯黑画面、静态 CG 和动态底层切换的反例。保留 Live2D 活跃时间门控。[GLES 探针](../cpp/core/render/TVPCompositor.cpp#L1530)对同一纹理每六帧更新缓存，[CPU 目标](../cpp/core/render/TVPCompositor.cpp#L690)按行列稀疏采样。R6A 优先复用 CPU 副本，分开统计探针与游戏主动读回。
- 先做直出，再对照现有基础 CAS。验证启用、关闭、失败直出与高对比边缘，区分着色器已创建和实际生效。[Stage V1](../cpp/core/render/krkrsdl3_stage.h) 保留 GLES3、RGBA8、FBO 和现有注册校验。wgpu 不传入 GPU 句柄，不调用 GLES 舞台回调。

### 5.3 R6B 与 R6C 分开验证

**R6B 纹理与离屏目标**　定义 CPU 副本和 GPU 纹理最近写入方、脏区、锁定与解锁、目标转采样及读回同步。[MainWindowLayer](../cpp/core/render/MainWindowLayer.cpp#L536) 先尝试原生纹理复制，再回退 CPU 上传。对原生句柄先核对类型和设备，禁止把 GL 名称当成 wgpu 资源 ID。测试同源同目标、掩码复用、异步退役和设备失效。无 CPU 副本时不能报告已成功回退。

**R6C 图层管理器**　仅在创建图层及缓存方法前选择管理器，不在脚本运行中热切换。清点 [LayerBitmap 静态方法和字体路径](../cpp/core/render/LayerBitmap.cpp#L2468)、[LayerEx 可写像素缓冲](../cpp/plugins/LayerExBase.hpp#L178)及 [RenderManager](../cpp/core/render/RenderManager.cpp#L5568) 的软件判定。先列出方法、参数、纹理格式、脚本可见结果及回退表，再迁移填充、复制、普通与预乘混合、仿射、透视、插值、掩码和文字。必须保留尚未迁移方法的可验证 CPU 路径。

### 5.4 R7 复杂内容

| 用例 | 核对项 |
| --- | --- |
| G1 与 G2 副本 | G1 标题、剧情、对话、菜单、后台恢复和退出。G2 标题 → 新游戏 → 第一章 → 存档页 → 读档页。另用隔离存档验证实际写入与读取，不覆盖原档 |
| Live2D、Emote、DrawDeviceD3D | 动态底层、普通图层与 D3D 路径、遮罩反转、网格、回填方向、按钮命中、静态 CG 切换、连续创建销毁。G2 在 R6A 首测，后续各路径重测 |
| 视频与转场 | 默认 FFmpeg 的 [CPU RGBA 上传](../cpp/core/media/movie/KRMovieOverlay.cpp#L53)、暂停、跳转、恢复、结束和资源释放。验证逐像素规则转场、gamma、灰度、模糊、颜色表与 ETC2 软件解码 |
| 不支持的能力 | 启动前已知限制选择兼容路径。运行中只使用已验证的局部回退，无法继续时明确失败并允许退出，禁止重启脚本或空实现返回成功 |

## 6. 构建、对照与回滚

### 6.1 构建矩阵

以下沿用现有 `KR_ENABLE_VULKAN`，拟新增 `KR_ENABLE_RUST`（仅调度）和 `KR_ENABLE_WGPU`（仅渲染），均默认关闭。表中为 arm64 目标组合。R1 用调度开关验证最小双向调用，R3 才接管调度，R5 起才构建 wgpu。

| 调度开关 | SDL_GPU 开关 | wgpu 开关 | 用途 |
| --- | --- | --- | --- |
| 关 | 关 | 关 | 无 Rust 工具链的默认构建 |
| 关 | 开 | 关 | 现有 SDL_GPU 对照，无 Rust 依赖 |
| 开 | 关 | 关 | Rust 调度与原 GLES、软件 |
| 开 | 开 | 关 | Rust 调度与现有 SDL_GPU |
| 关 | 关 | 开 | C++ 调度与 Rust wgpu，仍需 Rust 工具链 |
| 开 | 关 | 开 | Rust 调度与 Rust wgpu |

- 首轮采用分开的 Vulkan 构建，同时启用两个 Vulkan 实现时在配置阶段明确拒绝。两个实现都须在 [project() 之前](../CMakeLists.txt#L59)启用 vcpkg 的 `vulkan` feature，核对 [SDL3 port](../vcpkg/ports/sdl3/portfile.cmake#L1) 实际应用补丁。仅 SDL_GPU 组合编译现有 [Presenter 与 sharpen.inc](../cpp/core/CMakeLists.txt#L103)。检查 [打包脚本](../script/package-tyn.sh#L15) 使用真实开关标识实现，不能用 SDL_GPU 符号证明 wgpu 已接入。
- 任一 Rust 开关启用时，以 NDK 28.0.13004108、android-28 和固定 Rust 工具链构建 `aarch64-linux-android` staticlib，按 Cargo feature 分离调度与渲染。使用 `--locked`，关闭渲染时检查依赖树不引入 wgpu。在 [CMake 链接目标](../cpp/cmake_main.txt#L29)声明输入、输出和依赖，按 ABI、配置及 features 隔离产物。静态链接进 `libkrkrsdl3.so`，沿用动态 `libSDL3.so`。
- [SDK](../android/sdk/build.gradle#L19) 的 armeabi-v7a 保持纯 C++，配置日志明确实际生效的开关。保留 SDK 双 ABI AAR 校验，另测 arm64 六组原生构建。[现有 CI](../.github/workflows/tyn-runtime.yml) 仅构建 arm64，扩展时保持实验任务默认不发布。私有 Cubism 原件与中间产物不得进入公开缓存或附件。
- 对比两库 SHA-256、Build ID、架构、各 LOAD 段 16 KiB 对齐、NEEDED、`_Unwind_*`、动态符号和体积。保留 JNI、SDL_main、Stage V1 及既有必要 C++ 导出，不新增 `libc++_shared`。编译并实机执行 [C 契约测试](../tests/render/stage_contract.c)。记录依赖许可，段对齐与 16 KiB 页设备实测分别报告。

### 6.2 运行对照与故障测试

| 组别 | 调度 | 渲染 | 主要比较 |
| --- | --- | --- | --- |
| A | C++ | GLES | 同轮传统基线 |
| B | C++ | SDL_GPU Vulkan | 现有 Vulkan 基线 |
| C | Rust | GLES | C 对 A，调度影响 |
| D | Rust | SDL_GPU Vulkan | D 对 B，调度兼容性 |
| E | C++ | wgpu Vulkan | E 对 B，同为 CPU 图层时比较呈现 |
| F | Rust | wgpu Vulkan | F 对 E，调度影响。F 对 D，渲染差异 |
| G | C++ | 软件合成 | 显式软件与启动回退，记录实际 SDL 呈现驱动 |

先比较直出，再比较共同支持的 CAS。R6B、R6C 各自与上一步使用相同调度及负载比较。若 R3 停止，C、D、F 标为未执行，继续 A、B、E、G。各组必须记录请求与实际后端，回退结果单列，不计入目标后端性能。

按[隔离测试说明](../tests/render/README.md)使用独立测试包和游戏副本。保留 [SDL 故障 1–8](../tests/render/faults.cpp)，其中 7、8 包装 SDL_GPU 创建，4 包装 SDL_RenderPresent，不能代替 wgpu 故障注入。新增仅测试构建启用的 Rust 注入点，分别检查下列行为。

| 注入时机 | 期望结果 |
| --- | --- |
| 无适配器、设备创建失败、初次配置失败、必要着色器失败 | 释放已创建资源，按第 5 节启动回退，游戏只启动一次 |
| 取帧超时、尺寸过期、Surface 丢失、提交期间销毁 | 按错误类型重试、重配或重绑。没有过期呈现、重复取帧或无限等待 |
| 运行中设备丢失、内存不足、无效句柄、批次越界 | 失效设备停止提交。无效命令整批拒绝，记录原因，无越界访问或重复释放 |
| 可选滤镜创建失败、关闭时迟到回调 | 能安全直出时保留原画面。关闭后拒绝旧请求，释放计数配对 |

### 6.3 R8 验收与回滚

1. 首测联想 TB375FC，Android 16、Mali-G615 MC5、4 KiB 页。扩大试用前补测 Adreno、其他 Android 版本、16 KiB 页设备和不具备所需 Vulkan 能力的环境。真实故障、模拟故障、未测项目分栏。仅提交脱敏统计，不提交商业游戏画面、原档或原始日志。
2. 固定样本片段、分辨率、刷新率、亮度、滤镜及起始温度范围。每组性能测量至少三轮，另做冷启动 5 次、前后台恢复 10 次、退出重开 5 次和连续运行 20 分钟。每次恢复检查首个有效帧及持续更新。用[自建动画](../tests/render/startup.tjs)扩展四角、文字、透明边缘、按钮、读回及模态重入测试。纯色区逐像素对比，边缘误差阈值在采样前约定。
3. 记录冷启动到首个游戏帧、P50/P95/P99 帧间隔、CPU 图层耗时、GPU 时间、上传与读回次数及字节数、FFI 调用与批次数、静态提交次数、资源创建释放和峰值、内存与温度。[frame_intervals.py](../tests/render/frame_intervals.py) 只覆盖连续帧间隔。未采得 GPU 时间时标为缺失，不用 CPU 提交时间替代。
4. 同一目标场景须有可重复的兼容性修复或达到 R0 预设预算，且无新增黑屏、触摸偏移、重复脚本初始化、死锁或持续资源增长。缺证据则保持默认关闭。分别记录 Rust 调度与 wgpu 的结论，保留现有 SDL_GPU 对照，淘汰后端须另行评审。
5. 回滚演练覆盖下次启动选择已验证后端、仅关闭调度、仅关闭 wgpu、同时关闭两者后无 Rust 工具链重建。恢复上一组配对库并核对身份，保留旧版资产。授权发布前从最终交付物复测，记录源码、工具链、features、许可、体积、ABI、已知限制和回滚版本，排除故障注入构建。
