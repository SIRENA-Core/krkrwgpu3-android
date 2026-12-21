# Android Rust 调度与 wgpu 实施记录

按[实施方案](Rust调度与wgpu渲染实施方案.md)分阶段记录。各阶段提交可通过 `git log --oneline -- docs/Rust调度与wgpu实施记录.md` 查询。仅使用测试程序和自建场景，不发布运行库。

## R0 · 2026-12-16

源码 `aaeeae3`，运行时代码与 `a649668` 相同。联想 TB375FC，Android 16，系统构建号尾段 260525，arm64-v8a，4 KiB 页，Mali-G615 MC5，GLES 驱动 r44p1-01eac0。NDK 28.0.13004108、android-28、CMake 3.31.1。

### 构建与身份

- 默认 SDK RelWithDebInfo 的 arm64 中间库，未启用 Vulkan。内核 Build ID `119c16588dc076e27993c031da4b4805bffa30fb`，SHA-256 `90b9de1662c579cd28e124fbc3718d47cb0c54f8f0a06eeababe4a27b0960f70`。SDL3 Build ID `c6ae4383b991cdf2c14bc5555f7273923e47581a`，SHA-256 `2ddc833d85427ca2ff721062aa7b9858f189646588a1b8779137bb895b48bec3`。
- 隔离 APK 1.82，SHA-256 `847c388713a7b781b903fad530e134b1ca4c235ab7f541b3201fdfe648d5ca12`。已解包核对两库哈希，匹配[联想记录最后一组 Release 配对库](联想TB375FC渲染验证.md)，即 `8a1d310` 加当时工作区修改，开启 SDL_GPU。保留原构建身份。

### 契约与判据

[选择及 Stage V1 契约](../tests/render/README.md#r0-后端选择契约)在两组库分别执行。未指定、gl、gpu、opengl 均选 opengl，sw、software、wgpu 和未知值均选 software。vulkan 在默认库选 software，在实验库选 vulkan。两组各 9 项符合预期，Stage V1 均退出 0。此处只测参数选择与注册，不推断实际呈现。

同轮 A/B/G 使用上述同一 APK 的自建动画，关闭滤镜，每组 3 次独立冷启动，预热后各采 60 秒。以 SurfaceFlinger 帧间隔 P95 的三轮中位数为基线。采用原渲染方案的 10% 退化警戒线，出现新增黑屏、退出卡死或重复启动即暂停推广。这个场景用于回归检查，尚无可稳定复现的目标故障或需要 wgpu 解决的性能瓶颈，按方案最多推进至 R5 隔离原型。

**前台采样已于 2026-12-17 补齐。** 见下方同轮记录。

## R1 前置修复 · SDK 双 ABI

关闭 Rust 的 `:sdk:assembleRelease` 首次在 armeabi-v7a 失败。Live2D 的 show 和呈现钩子调用了仅在 `__aarch64__` 定义的方法，产生 5 处编译错误。按现有边界保护这些调用及注册，非 arm64 的合成入口返回 false。未改变 arm64 钩子和绑定。

JDK 17、Gradle 8.10、离线重新执行 `:sdk:assembleRelease --no-daemon --offline` 成功。AAR 含两个 ABI 各自的内核与 SDL3、classes.jar、D3DEmote.tjs 和字体。未在 32 位设备运行，未验证 Live2D 动画。

## R1 · 2026-12-16 · arm64 可选构建和内部 C ABI

基于 `fb9fe85` 加本阶段修改。工具链沿用 R0，vcpkg `a1cae005c39be7b18ba319fced856b68d7276271`，Rust 1.96.0，aarch64-linux-android，scheduler feature，panic=abort。Cargo.lock 仅含本地 crate，无第三方 crate、wgpu 或新增运行库。关闭 `KR_ENABLE_RUST` 可撤销探针。未调整 JNI、Java、资源或主循环。实验库不发布。

### 本地构建与产物

- 从 PATH 移除 Cargo 后，Gradle 离线执行默认 Release，两个 ABI 的配置与构建任务通过。额外向 armeabi-v7a 传 ON，实际开关仍为 OFF，生成的 Ninja 文件不含 Rust 定义或归档。
- 以下是 arm64 Ninja Release 经过打包脚本检查的本地产物，选项顺序为 Rust / SDL_GPU。两组 SDL_GPU 的 SDL3 完全相同。库身份随工具链和源码变化，不作为 TYN 白名单。

| 开关 | 库 | 字节 | Build ID | SHA-256 |
| --- | --- | ---: | --- | --- |
| 关 / 开 | libkrkrwgpu3.so | 28368680 | `ffd7a8cdf8d38a86c937e6e763aa4e85503e9f7d` | `c93123789cd2f24773985e84c23849b46049276ebe79d1ac9a7990d011828e20` |
| 关 / 开 | libSDL3.so | 2360592 | `79a1d8180a0b0db480bda250f98675ca70227efb` | `5d5d97c2cd8bbc07e6d447052a5cd17200e4762d58cb69090d4835cb54456159` |
| 开 / 开 | libkrkrwgpu3.so | 28369352 | `319bb29026bb1e75ec43d271f5e15f72a57f7630` | `150d9be73836e3aa6afe49f1e27f3f16274e3c632168942c2946ba3afb0fe1c0` |
| 开 / 关 | libkrkrwgpu3.so | 28353976 | `69193459edd86f2f585180bc7b9926f3030aa7b3` | `7cafdf0f03715a5413bf88a2844e195a37d799f0cc1a74d4669938f5a44a69ea` |
| 开 / 关 | libSDL3.so | 2053272 | `c6ae4383b991cdf2c14bc5555f7273923e47581a` | `9b1ae950c5b90168193f474c3f53dbcf7eba7230729ae025dcdba83f34def790` |

### 静态与真机验证

- 初版链接中 Rust 归档抢先解析数学函数及 `__emutls_get_address`。优先链接 NDK libm 和 compiler builtins 后，SDL_GPU 组开启探针增加 672 字节。两内核 `llvm-nm -D` 的名称和类型排序后完全一致，NEEDED 相同，无新增 `_Unwind_*` 或 `libc++_shared`。三组均通过 AArch64、LOAD 对齐、Build ID、SDL_main、Stage V1 和内部符号可见性检查。
- 在 R0 同一设备独立进程中，三组均通过后端选择、Stage V1 和 SDL_AppInit 缺参早退检查。开启 Rust 的两组均在早退前打印 ABI v1 成功日志，独立 rust_contract 检查版本、空回调、错误结果、无符号回绕与调用次数，均退出 0。
- 工作流增加仅构建选项，已在本地检查 YAML 语法、打包脚本和 Rust 格式。未触发远端 CI。以上未创建游戏窗口，不能说明真实呈现、游戏或 TYN 滤镜兼容性。

## R0 补验 · 2026-12-17 · TB375FC 同轮基线

使用 R0 已登记的隔离 APK、双库和设备，屏幕 2944×1840。运行 [baseline.py](../tests/render/baseline.py)，每轮按 A → B → G 顺序，测试内容为 640×360 自建动画。全部组关闭滤镜，B 确认 Vulkan 直出，G 的 SDL 呈现驱动为 opengles2。首次安装后进程未在 6 秒内就绪，未计入采样。确认内核 SHA-256 后完整重跑。下表使用启动命令返回后预热 6 秒的原脚本，后续脚本改为最多等 30 秒确认后端再预热。

| 组别 | 轮次 | 帧数 | 超过 100 ms | P50 ms | P95 ms | P99 ms | 最大 ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| A | 1 | 1821 | 0 | 33.32 | 41.65 | 49.95 | 58.62 |
| B | 1 | 1820 | 0 | 33.32 | 41.64 | 49.94 | 58.48 |
| G | 1 | 1820 | 0 | 33.32 | 41.65 | 49.99 | 58.48 |
| A | 2 | 1820 | 0 | 33.32 | 41.65 | 49.97 | 58.39 |
| B | 2 | 1819 | 0 | 33.32 | 41.64 | 49.66 | 58.63 |
| G | 2 | 1821 | 0 | 33.32 | 41.64 | 42.38 | 58.68 |
| A | 3 | 1821 | 0 | 33.32 | 41.65 | 49.97 | 58.52 |
| B | 3 | 1820 | 0 | 33.32 | 41.65 | 49.93 | 58.55 |
| G | 3 | 1820 | 0 | 33.32 | 41.66 | 50.00 | 58.61 |

P95 三轮中位数分别为 A 41.65 ms、B 41.64 ms、G 41.65 ms。本场景无法区分两条 GPU 路径的收益。未测首帧、GPU 时间、静止耗电、商业游戏或不同设备，未锁定系统温控和刷新率。维持原后端选择及 R5 停止条件。

### R2 · C++ 会话与 SDK 等待

- 单进程一次启动，含失败。EngineSession 在 SDLThread 串行处理借用文本的副本与输入，嵌套退出推迟到外层清理。保留同步进程退出。菜单和文件选择只回传请求令牌，输入与消息框使用单次结果。同步项见 README，未改 TYN、Res 或发布配置。
- SDK 销毁先请求停止。SDL 3.4.12 的 nativeQuit 会销毁活动与生命周期锁，故 join(1000) 超时后异步等线程结束。永久阻塞时不强拆这些锁。
- 构建通过，JDK 17 离线 assembleRelease，核对 AAR 两 ABI 各两库和两个 assets。静态检查 git diff --check。Java DialogResultTest、设备 session_contract、renderer_contract、stage_contract 通过。
- TB375FC / Android 16 / arm64，NDK 28，Release，Vulkan ON、Rust OFF，独立 Debug 宿主。内核 SHA-256 a1fac5d6d3a6b0ec9136d3faeba82efc190e680b02698d3a390e2c718d107384，Build ID 651de49d5ef9cedb5532652ef7142a5bad0c8a73。SDL3 SHA-256 5d5d97c2cd8bbc07e6d447052a5cd17200e4762d58cb69090d4835cb54456159，Build ID 79a1d8180a0b0db480bda250f98675ca70227efb。
- [复现](../tests/session/README.md) 9/9。三路径实际初始化、模态窗口定时关闭、启动期退出守卫、定时器 exit 不继续及 terminate 继续、输入与消息等待销毁均通过。首次 GLES 延迟脚本在 join 临界点结束，SDL 记录 EGLSurface 上下文仍可能活动，未证明 GLES 强制销毁安全。改用 Vulkan 延迟 5.5 秒确认超时路径及一次清理。
- 仍缺真实递归菜单、系统文件选择器、消息再投递次序、后台重试退出、混淆与商业脚本验证。上述结果限已测范围。

### R3 · 实验性 Rust 调度

- R2 之上增加无状态调度，Rust 决定先排空事件再执行当前事件或迭代，终止时短路。C++ 保留会话、异常处理及 SDLThread 归属。无结构体传递，仅同步借用 opaque 指针和函数。退出无须 Rust 析构。
- 同 R2 设备和构建，Rust ON，SDL 身份不变。内核 SHA-256 995a184f602fcb312b8fc199e15704e526bc1a3514a9a9bae209e1ae791ea1d6，Build ID 4a0c9cef05bfd81c70d51b42604e5490641eafad。NDK 构建、打包、git diff --check、stable 主机 Clippy 与设备四项契约通过。
- rust_contract 每组百万轮，七组中位数每轮直接 0.39 ns、Rust 3.88 ns，包含一次 19.90 ns 离群。允许直接调用内联，仅估算无业务调度成本。从 onDestroy 到内核清理日志各单次，A/C 为 30/27 ms，B/D 为 58/53 ms，软件为 34/30 ms。样本不足以判断加速。
- 价值限于验证跨语言嵌套与停止短路。增加双侧状态码与调度次序的维护成本，无实测收益支持默认启用，R4 采用 C++。关闭 KR_ENABLE_RUST 可独立回退。
- 同一套独立宿主脚本 9/9 通过，未覆盖项同 R2。

### R4 · 现有输出与隔离验证

- 分开坐标单位、读回方向、目标采样与 CPU 可访问性。DrawDeviceD3D 使用可从任一侧解除的贴图借用，原窗口纹理保留，按 sprite 身份移出列表。尺寸变化与切后台废弃旧输入快照，嵌套迭代后复核尺寸，成功呈现后保存逻辑尺寸、像素尺寸和 Sprite 变换。
- R2 消息框复测曾缺脚本返回哨兵，SDL 记录 EGLSurface 销毁早于 onDestroy。确认 finish 后提前到 onPause 取消等待，保留普通后台切换和 onDestroy 兜底。TYN 须同步两 Activity，见 README。
- 构建和静态检查通过，离线双 ABI Release AAR 含双库和资源。主机 ASan/UBSan 检查窗口先销毁、借用者先销毁、阻塞中撤销、旧代际、四角、黑边及逻辑/像素尺寸不同。Rust 资源退役与首帧模型 2/2，尚未绑定生产 GPU。SurfaceGate 仅允许有限 CPU 操作，不能包围等待 GPU 的释放操作。
- 同 R2 设备、配置和 SDL。内核 SHA-256 249b213ee5c919441bfee047afb7fade7af3993cf9de009c8699a3dd783e1ee7，Build ID c7f871bddbb78549af6a93b53ee5c07ff04d74aa。复测独立脚本 9/9。未测商业插件、竖屏、真实异步 GPU 退役、压缩纹理及宿主首帧确认，不能推断完整游戏兼容性。
- 触摸初测软件首帧附近两个点未命中。将四点注入起始时刻从 1.4 秒延后到 3.2 秒，三路径横屏共 12 点全部通过。这里只验证已有稳定画面的坐标，不保证首帧前接收触摸。

### R5 · 隔离 Vulkan 探针，停止 Activity 直呈接入

- 运行方法（原 `tests/wgpu/README.md`，已随探针退役）。单独 Debug APK，无游戏、内核或 TYN 依赖。Rust 1.96.0，aarch64-linux-android，NDK 28 API 28，Release staticlib，wgpu 31.0.1，raw-window-handle 0.6.2，pollster 0.4.0。已查锁定 Android 依赖许可。Cargo locked、主机 stable Clippy、差异检查通过。未新增生产构建开关或 CI 发布任务。
- TB375FC，Android 16，arm64，2944×1840。探针 SHA-256 0fe849970d78a23879d74a6a38e0de6880a102bcc00d969f19ba1a1df3e1b792，Build ID 950b8d545263b11c388c9a7b4604a73d06a9fdde，LOAD 对齐 0x4000。直接取 vcpkg SDL3，未经发布剥离，SHA-256 7108a4408bf2d5ff874e460e1b84f2513020d64e7ac6c3d8085660c1fe9c69df，Build ID 与 R2 相同。
- 实测 Vulkan，Mali-G615 MC5，v1.r44p1-01eac0，最大二维纹理 16384。窗口支持 Rgba8UnormSrgb、Rgba8Unorm、Rgba16Float、Rgb10a2Unorm，含 sRGB 和 Display P3，Inherit，Mailbox/Fifo。
- 冷启 3/3，非法 WGSL 捕获、离屏采样与带跨度读回、拒绝零尺寸、私有 reader 两方向取帧丢弃重配和呈现、消费者四角 RGBA 核对、未配置的 SDL 窗口 Surface 两代重建、退出全部通过。无游戏脚本。未验证设备丢失、真实窗口取帧中销毁、显示与首帧确认。
- 停止依据见测试说明。30.0.2 与 31.0.1 均在 Vulkan 释放交换链时等待设备空闲。未证明 UI 既不等待 GPU，又能在返回前结束全部旧窗口访问。保留隔离探针，不将私有 reader 结果计作 Activity 直呈。R0 同样未发现 B 组可复现故障或合成性能瓶颈。未进入 R6A 至 R8。

### R2 至 R4 补验 · 当前双调度

- 以 351c08d 为生产源码，测试宿主增加仅针对自身窗口的 UI 驱动。NDK Release、Vulkan ON、SDK Debug，设备与 SDL 同 R2。C++ 内核同 R4。Rust ON 内核 SHA-256 a65b23c44f4afbca25b73417ad43262573f512b9289220f5c2364fdc241d0601，Build ID c32e99dcc7a94261a60fc7af67128cdee66db06c。
- 两种调度均通过 [dialogs.py、startup.py](../tests/session/README.md) 四组补验。输入连续确认与取消分别返回字符串和 void，消息框第二按钮返回 1。F1 打开父菜单并选中子项，只触发一次脚本点击。无窗口启动自动退出，宿主销毁中断启动期模态循环且只清理一次。
- 两组设备 session_contract 通过，新增验证外层消息 A 投递 B，TVPBreathe 执行 B 并投递 E，然后返回执行 C、D，下一轮才收到 E。Rust ON 另复跑 R4 后的九项脚本、三路径十二个触摸点、渲染器和 Stage 契约，均通过。git diff --check 通过。旧宿主、混淆、真实系统文件选择器、后台重试和逐轮计数未覆盖。
- 测试包均已卸载。未跨仓修改或发布。

### R5 补验 · Activity 销毁同步

- 基于 3638d50。既有阻塞来自直接把宿主 Surface 与交换链绑定。复现与实现（原 `tests/wgpu`，已退役）改为 API 29+ 独立子图层，撤销输出与 GPU 资源回收分离。没有修改上游 wgpu 或删除等待 GPU 空闲的操作。只变更测试宿主和 SDLActivity 可选等待策略，TYN 同步范围见 README。
- 同 R5 工具链、设备、驱动与 SDL。探针 SHA-256 2048ab794cb01077e2d14db9ef6e4325479d58e87e0de65ee213dbcf31f9fb2e，Build ID 32797d0cadfb7938dab34fc98a17b06cadef2b04。探针 Debug APK、SDK 双 ABI Release AAR 及资源检查通过，主机 Clippy 与 git diff --check 通过。
- TB375FC Android 16 真机四次冷启 4/4，十代输出均按序撤销、摘除与回收。取帧后、重配后、提交后和呈现后分别 finish，摘除耗时 0–2 ms，super.onDestroy 耗时依次 2、2、1、1 ms。每轮最后的交换链均留到宿主销毁返回后再延迟 200 ms 释放。屏幕 RGB、离屏 RGBA、两方向 reader 均通过。检查停点间的时序，不宣称驱动内部挂死或跨设备验证通过。无游戏脚本。

### R5 补验 · 启动失败与单向回退

- 基于 88f695b。测试层注入无适配器、设备限额超限、配置预检超限、已配置交换链后 WGSL 验证失败、再叠加 GLES 拒绝。首次呈现请求后关闭回退。按序解绑子图层、收回引用、销毁 Vulkan 窗口再创建新路径。新依赖 libGLESv3 仅用于独立测试 APK。
- 同一平板与工具链，SDL 同 R5，探针 SHA-256 bdfe9014126aa1412e6c276962a43ec008b296858bbce32ac71d66c77bfa535b，Build ID be26a63d87d01eb6ba7909d65d4b05a7a8a445a6。Debug APK 与 Rust Release 构建通过，Clippy、差异、arm64 LOAD 0x4000、JNI 导出检查通过。
- `tests/wgpu/check.py`（已随探针退役）冷启 9/9。四种失败各一次回退 GLES，额外拒绝 GLES 时一次回退软件，四个象限均读到预期品红或青色。另四次销毁路径重跑通过，十代输出摘除 0–2 ms，宿主销毁 1–2 ms。没有启动游戏、没有改变默认后端。仍缺多设备、驱动内部失效、长期资源压力验证。

### R6A 准入复查 · SDL_GPU 前后台恢复

- [历史场景](联想TB375FC渲染验证.md)在 Vulkan + CAS 首次回前台采样曾出现全黑。复查使用自建 640×360 色块动画，在当前独立 SDK 宿主分别选择直出与 `-vkfilter=cas`。预期同进程恢复原画面，各轮仅重建输出，启动脚本始终执行一次。检查实际 Vulkan 驱动及滤镜，滤镜失效回退单独报错。
- 9eda6aa 加测试宿主变更。TB375FC，Android 16，arm64-v8a，Mali-G615 MC5，NDK 28，Rust OFF、Vulkan ON，Release 双库 SHA-256 与 Build ID 同 R4。Debug 宿主 APK SHA-256 bd123a7d999237b1b47318a9f5410fada53ca3374f6cd53d5482a422772a5b6a。原生和宿主构建通过，git diff --check 通过。
- [复现脚本](../tests/session/resume.py)在恢复命令返回一秒后检查日志和屏幕三点，每通道容差 5。只检查稳定画面，不能排除恢复初期闪黑、动画停顿或特定游戏故障。
- 结果为直出 10/10、CAS 10/10，均未重启进程或重复执行启动脚本。另有早期单独直出排练 10/10，不并入这组对照。两测试包均已卸载。当前未复现稳定黑屏，R0 也未设定需要 wgpu 解决的合成性能预算。按第 1、2 节保留 R5 原型，暂不进入 R6A。后续应携带复现脚本与失败画面时点，或给出目标场景和量化预算后再对照。

## 2026-12-17 · R6A 准入调查一，真实场景的帧时间

问题与复现：此前 R0 自建动画的 A、B、G 帧间隔接近，无法说明真实图层的成本。
预期同一场景可连续更新，需区分游戏更新、上传与最终呈现。使用平板上已有的 G1
游戏文件副本，独立调试宿主私有目录，每轮新进程、空存档，确认补丁提示后停在
静态页，约 7 秒后点中央，等待至少 17 秒至持续更新的页面，核对亮度和实际后端。
未接入 TYN、用户存档、附加滤镜或 wgpu。未插桩的 R4 配对库 B 直出静态页约
500 ms 保活，动态段 10 秒 130 帧，P95 100.05 ms，超过 100 ms 的间隔 12 个。

- 沿用 R0 的 TB375FC，Android 16、arm64-v8a、4 KiB 页、Mali-G615 MC5、
  r44p1-01eac0。横屏 2944×1840，亮度设置 50，系统峰值设置 120 Hz，未锁动态刷新。
  以 `98cd65a` 加本次测试改动，NDK 28.0.13004108、API 28、Release、
  KR_ENABLE_VULKAN=ON、KR_ENABLE_RUST=OFF。测试 CMake 注入 KR_SCENE_TRACE，
  核对生成规则同时保留 Vulkan 宏。首版计时宏被覆盖，无完整周期，弃样。
- 解包核对 SHA-256。内核 `67868f5c082beaf122a9b3a18ea133710148eef3088a82b5a616ce19031dd151`，
  Build ID `f138a9bb5cdb4b5d013fa3546e7801cce674d51d`。SDL3
  `5d5d97c2cd8bbc07e6d447052a5cd17200e4762d58cb69090d4835cb54456159`，
  Build ID `79a1d8180a0b0db480bda250f98675ca70227efb`。APK 含下一项恢复探针，
  只在再次恢复时采样，计时段未录屏。
- [scene.py](../tests/session/scene.py) 交替测 B 直出和 A GLES，每次 10 秒。
  左侧为 SurfaceFlinger 帧数与间隔，右侧为完整 KRScene 周期内按呈现次数
  加权的平均毫秒数。图层更新指 UpdateToDrawDevice 整段，含回调、插件与
  CompleteForWindow。CPU 只计该段当前线程，窗口列为 Begin、绘制、提交之和。

| 轮次 | 帧数 | P50 / P95 / P99 ms | >100 ms | 计时次数 | 图层更新 / CPU | 窗口更新 | 窗口绘制呈现 |
| --- | ---: | --- | ---: | ---: | --- | ---: | ---: |
| B1 | 129 | 83.30 / 100.00 / 100.10 | 6 | 117 | 76.658 / 76.046 | 0.554 | 0.601 |
| A1 | 555 | 16.67 / 33.32 / 33.40 | 0 | 499 | 15.785 / 8.998 | 0.744 | 1.375 |
| B2 | 129 | 83.31 / 100.38 / 116.67 | 14 | 117 | 76.829 / 76.126 | 0.551 | 0.618 |
| A2 | 557 | 16.67 / 33.27 / 33.40 | 0 | 502 | 15.679 / 8.981 | 0.75 | 1.391 |
| B3 | 128 | 83.29 / 100.00 / 100.08 | 7 | 117 | 77.321 / 76.589 | 0.539 | 0.611 |
| A3 | 559 | 16.67 / 33.30 / 33.40 | 0 | 501 | 15.696 / 9.019 | 0.768 | 1.405 |

B 每次呈现平均请求更新 3,686,400 字节，相当于整张 1280×720 RGBA8，
SDL_UpdateTexture 平均 0.326–0.341 ms，已包含在窗口更新中。B 每次呈现约
78 ms，图层更新约占 98%，且大部分为当前线程 CPU 时间。只替换约 0.61 ms
的窗口绘制呈现无法解释或消除与 A 的差距。下一步拆分图层更新和恢复首帧。

测量窗口起点的 HAL CPU 读数 A 44.0–46.8 ℃、B 83.9–86.4 ℃，首尾状态均为 0。
两组到达场景后温度明显不同，不能排除调频影响。未改设备性能限制，未获得
GPU 时间或物理总线流量。仅作单机定位，不是 R8 验收。未做 G2、CAS 或长稳。
静态检查 git diff --check 通过。另以关闭开关构建 arm64 Vulkan，库内无 KRScene。
默认 SDK 双 ABI assembleRelease 成功，AAR 含两套 JNI 库、脚本和字体。测试宿主
不改 SDK 契约，无 TYN 配套改动。

## 2026-12-17 · R6A 准入调查二，定位黑闪与网格开销

设备、G1 副本、场景、工具链及 SDL 同上一项。期望 Home 切回后尽快显示已有画面。
之前恢复一秒后检查会漏掉黑闪。改用[双路采样](../tests/session/README.md#恢复时的短暂黑帧)，
同一 PID，Home 后以 singleTop 恢复，每轮验证一次 Surface 重建。仅提交脱敏计数。

- R4 配对库未插桩，B 动态页 10/10 出现中央近黑，每轮 9–13 个解码帧，整屏近黑 0。
  上项计时库每轮结束另做两次恢复，B 共 6 次中央近黑 8–11 帧，首个有内容的
  PixelCopy 回调 128–148 ms，A 共 6 次中央近黑 0–1 帧，40–55 ms。
- 以 `426f7e3` 加本次首帧与网格计时，解包核对内核 SHA-256
  `2d10a618345be93e70334761a0577141f2b6703cbb1d5f29d70ffb712778748e`，
  Build ID `6d4bf4991c5e5a86c8b7e2cc384440decffd3e9e`。两后端各静态、动态三次。
  下表的灰度计数来自整屏录制，时间从 super.onResume 返回后算起。
  全部 12 次成功读取时均未采到黑帧，先前有无数据或 Surface 未就绪的回调。

| 路径 | 整屏近黑帧/次 | 中央近黑帧/次 | 首个有内容回调 ms |
| --- | ---: | ---: | --- |
| B 静态 | 14–15 | 60 | 551 / 535 / 548 |
| A 静态 | 0 | 0 | 40 / 29 / 37 |
| B 动态 | 0 | 10–14 | 127 / 153 / 148 |
| A 动态 | 0 | 0–2 | 63 / 35 / 45 |

静态 B 首轮呈现调用仅 0.28–0.43 ms 即返回成功，但随后约半秒没有可读缓冲。
SDL 3.4.12 的 Vulkan 提交可在交换链过期或 Surface 丢失时标记下次重建，
提交成功不保证已显示。未抓到驱动返回码，不能断定命中了哪条分支。当前静态
保活为 500 ms。优先在 B 验证主动补帧能否消除空窗，再决定兼容性准入。

动态 B 恢复首轮图层更新 79–93 ms，其中 DrawMesh 76–89 ms。稳态连续两段
各 13 次提交，DrawMesh 合计各约 945、948 ms，即每次约 73 ms，位于
BeforeCompletion 耗时范围内，InternalComplete2 每次约 2.7–2.8 ms。A 同场景
两段 DrawMesh 每次约 0.15 ms（CPU 调用时间）。B 沿用软件网格，R6A 保留
插件目标，替换最终窗口呈现不覆盖此热点。没有证据支持直接跳到 R6B 或 R6C。

静态检查和测试宿主构建通过。关闭计时另建 arm64 Vulkan 库无 KRFirst/KRScene，
默认 SDK 双 ABI AAR 构建及清单检查通过。没有修改宿主契约。录屏没有可靠的逐帧
时间戳，PixelCopy 回调也不是屏幕扫描时间，两者不能逐帧对齐。

## 2026-12-17 · B 组恢复修复与 R6A 再判定

承接前两项 G1 复现，设备和构建条件不变。静态场景提交后仍等到下一次保活，
动态场景又可能先耗费约 80 ms 重绘。先在现有 SDL_GPU 上消除这两段等待。

- 初版仅提前绘制一次，下一轮常规 Run 后补帧。计时内核 `fb96860001e41521f358afc6f2df0038eb9c53ca19c897386e3d47649e703743`
  （Build ID `8a270b52818215b3e24be17465faf7443a818339`），直出静态、动态各三次，
  firstLit 分别 50–53、56–78 ms。改用输出代际并关闭计时后，内核
  `7523c90792a66dead2f9357c084cdeac6161ad263274fccb8f477988ecb72288`
  （Build ID `afd149c94223ec848d007a020cddc37cc1f49de2`），直出静态五次
  44–66 ms，动态五次仍有 129、153 ms 两个慢样本。CAS 动态组切回时测试任务
  被移除，整组弃用。初版未作为最终修复。
- 最终版以 `f2c3756` 加本项改动构建。生命周期回调只记录前台代际。
  已有有效画面且尺寸相同时，SDLThread 用现有场景先呈现，下一轮再取帧绘制一次，
  之后恢复常规 Run。第二轮仍走后台、尺寸、设备与失败检查。首轮不发布触摸快照，
  补帧按代际限制，静态保活仍是 500 ms。尺寸改变时正常更新再请求补帧。
  保留原呈现钩子顺序。未更换 SDL、触碰存档或修改 Java/JNI 接口。
- 关闭 KR_SCENE_TRACE，arm64 Release Vulkan 配对库解包核对。内核 SHA-256
  `53f666ca53e3bc318cf40f28bd8473b57e29e43b3252e6a7df4a6c5b6f641786`，
  Build ID `550bc5f32a22649450023efdf82fa2abd739788f`，SDL3 同调查一。
  测试 APK SHA-256 `0c2b5080412555b2649f72df87dc7710ea8280fd2a4c1e25c171ffdf0ff6e6d9`。
  仍使用测试宿主 PixelCopy 和内存录屏。另构建默认 SDK assembleRelease，
  AAR 含双 ABI 两库、脚本与字体。git diff --check 通过。

| G1 最终复测 | 恢复次数 | 首个有内容回调 ms，按轮次 | 整屏近黑帧/次 | 中央近黑帧/次 |
| --- | ---: | --- | ---: | ---: |
| 直出静态 | 5 | 55 / 48 / 68 / 61 / 77 | 0 | 0–4 |
| 直出动态 | 5 | 59 / 88 / 102 / 105 / 79 | 0 | 2–7 |
| CAS 静态 | 3 | 67 / 77 / 63 | 0 | 2–3 |
| CAS 动态 | 3 | 48 / 94 / 71 | 0 | 1–5 |

16 次 first 均等于 firstLit，成功读取中 dark=0，末尾亮度与相应页面一致。
静态整屏黑闪未再出现。录屏仍有中央过渡暗区，动态页首帧仍可能慢于 GLES。
PixelCopy 存在采样间隔，不能排除漏采，也无法单凭录屏将剩余暗区归因于系统或
交换链。未验证 CAS 的逐像素锐化效果、旋转、特殊插件钩子或跨设备行为。

[静态回归](../tests/session/README.md#静态恢复回归)在全新安装上禁用自建脚本
定时器。以小于 250 ms 区分正常恢复和漏等保活。修复前用调查二的配对库，
直出第一次即 613 ms，按预期失败。最终版直出 10/10（42–77 ms），CAS 10/10
（41–72 ms）。同一进程只启动一次脚本，重建次数、驱动、滤镜和三处色块均符合预期。
另跑 check.py 9/9，含三后端启动退出、超时、模态、exit、terminate、输入和
消息框。测试副本随独立应用卸载，未保存商业游戏画面或提交设备日志。

**准入结论**　此前可复现的半秒空窗已在 B 组修复。残留中央暗区未测得对应的
游戏黑帧，尚无证据将其归为需更换窗口后端的故障。G1 主要成本是软件 DrawMesh
的三角形逐像素采样、掩码与混合所在调用，内部各步骤尚未分摊。R6A 会保留
这条路径，未获得同负载窗口合成的收益依据。维持 R5 隔离原型，不开放游戏 wgpu
入口。若后续能在修复版 B 定位到输出故障，或为同一窗口合成负载建立可量化预算
并证明有改善空间，再按方案复核。未进行 R8 长稳或第二台设备验证。

## 2026-12-17 · 软件 DrawMesh 专项一，负载与画面对照基线

以 `aed7de4` 为基线，沿用上项 TB375FC、Android 16、arm64-v8a、NDK 28、
Release Vulkan 直出、Rust 关闭及同一 SDL3（SHA-256
`5d5d97c2cd8bbc07e6d447052a5cd17200e4762d58cb69090d4835cb54456159`，
Build ID `79a1d8180a0b0db480bda250f98675ca70227efb`）。G1 独立副本空存档，
同一静态页点中央，等至少 17 秒，动态页面测 10 秒。期望连续更新且 RGBA 与旧版
完全一致。首轮计时库 `b020aa92c1438d46757bff3d569202e3dca73cb544070a3e4b60a0c8d0a42d29`
（Build ID `f6c0e44bdb3d0d3853f272baf9a5db237754507f`）实测 131 帧，
P95 100.03 ms，117 次内部呈现的 DrawMesh 均值 71.83 ms。

两次临时逐像素计数只做分类，不纳入性能对照。稳定期各举一个约一秒周期。

- 内核 `ebcbcdb938eba8fd014d825401eddde3f73506cfcb4d805a1232583c77a799a1`
  （Build ID `e530c9fbd0cf3de039ba535245544cd40a5a615d`）。102 次绘制、204 个
  三角形、137159226 个包围盒像素、68547362 个命中。无掩码，白色调制、模式 0、
  不透明度 1。源 Alpha 255、0、中间值分别 40735116、26551785、1260461。
- 内核 `d1dc80aeef3596f0396a8c6f05c5bb200d2b690366871e43f0b8b3ecf90ea2f1`
  （Build ID `66a53c1933d128654da69d0e7694ebdceeabdb7d`）。103 次绘制，
  69069201 个命中，均满足 du/dy 和 dv/dx 恰为零。过场有不满足的像素。

新增[测试构建对照](../tests/render/README.md#软件-drawmesh-对照)，从固定提交提取
旧函数，使用同一次游戏调用的完整输入比较输出。不同进程的动画帧不可直接相减。
先用未优化版本自检，内核 `395a8e7d7647d50957664a1f1fcc73f7ea6ac3bfb5078d124349fe099a3ec9f2`
（Build ID `816ef1a1afdd8f02ee2553fa7eed84182fe0451d`）。测试构建通过。
真机对照至少 2688 次调用，目标差异 0。git diff --check 通过。未改默认渲染行为。

## 2026-12-17 · 软件 DrawMesh 专项二，按行裁剪与纹理列复用

在 `adbba31` 基础上修改 TVPSoftwareRenderBackend，软件和 SDL_GPU 共用。仅在
普通混合、无掩码、白色调制、不透明度 1、非同一目标回采、UV 行列可分离且
裁剪包围盒至少 33×9 时进入。尺寸门槛用于避免小三角形摊销列缓存，未做全设备调优。
按边函数的单调性裁剪每个扫描行，保留原来的浮点逐次相加、边界包含和三角形顺序。
每列预计算纹理横坐标，每行只算一次纵坐标。Alpha 0 跳过、255 直接写，其余沿用
BlendPixels。后端仅复用一行列索引，其他情况继续原循环。未改变线程、滤镜、
渲染选择、插件接口、SDK 或 TYN 集成契约。

沿用专项一的设备、样本、SDL、配置。构建与验证分开记录如下。

- 真机 G1 逐次对照内核 SHA-256 `af977e7b77a299f181f65ca7e06746b363eb6e22c3ec242074775d17847168db`，
  Build ID `231c76d3cca8ab399556c446cff58db97bf319bb`。从静态页进入动态页，覆盖过场和
  持续绘制，最后报告 3264 次，目标逐字节差异 0。统计范围是软件网格输出，
  没有对不同时间的整屏截图做像素等价断言。
- 关闭对照和计时的 arm64 Vulkan 内核 SHA-256
  `6dbeaf630375ff55d0bece15466498c0c834f45dc64bb11cb33e00d8f278fc8b`，
  Build ID `ab3672e00a5759f35ff4a7b48808fcbd96523ae6`。解包核对配对库。
  两种构建均在平板通过 [mesh_contract](../tests/render/mesh_contract.cpp) 512 组
  目标比对，包含双绕序、UV 翻转、越界夹取、退化、透明、半透明、非轴向 UV、
  掩码反转、不同混合与不透明度。未验证所有插件和实际存取。
- 初轮 G1 Vulkan 直出计时从每次呈现 71.83 ms 降到 13.61 ms（仅 DrawMesh）。
  双 ABI 默认 SDK assembleRelease 成功，AAR 两套 JNI 库、脚本、字体正常。
  git diff --check 通过。armeabi-v7a 未上机。

## 2026-12-17 · 软件 DrawMesh 专项三，G1 对照和 R6A 复核

对照源码 `aed7de4` 与 `b8cac58` 的运行时代码。沿用专项一平板、G1、分辨率、
滤镜关闭与隔离宿主，arm64 Release，Rust 关闭。各轮空白存档冷进程，经同一
提示、静态页和中央点击进入动态页。每轮用亮度统计和实际后端日志检查场景，
不在帧间隔测量期间录屏。保留的计时轮顺序为旧、旧、新、旧、新、新。
另有一轮新版与设备上 mesh_contract 测试时间重叠，弃用并补测。
新计时内核 SHA-256 `327ecbc98d75e64a9a48b83a991e424f447cb730b56f8f6b9b5b59712bea3bed`，
Build ID `3dc83c0abd4b54d76e47063ff1d90c76498dca83`，旧版同专项一。均关闭逐次对照。

下表均为 SDL_GPU Vulkan 直出。SurfaceFlinger 采样约 10 秒，间隔单位 ms。
其余耗时按同一时窗内完整 KRScene 周期的呈现次数计算，每次呈现的毫秒数。
图层更新包含网格，窗口绘制呈现含 Begin、绘制及提交的 CPU 侧时间。

| 版本 | 帧数 | >100 ms | P50 / P95 / P99 | 计时次数 | DrawMesh | 图层更新 | 窗口更新 | 窗口绘制呈现 |
| --- | ---: | ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 旧 1 | 131 | 11 | 83.29 / 100.03 / 100.24 | 117 | 71.829 | 76.054 | 0.520 | 0.600 |
| 旧 2 | 129 | 10 | 83.30 / 100.07 / 100.11 | 120 | 71.849 | 76.065 | 0.526 | 0.600 |
| 旧 3 | 129 | 13 | 83.27 / 100.05 / 116.61 | 130 | 73.193 | 77.078 | 0.526 | 0.583 |
| 新 1 | 558 | 0 | 16.66 / 33.32 / 33.39 | 557 | 13.605 | 16.833 | 0.467 | 0.628 |
| 新 2 | 553 | 0 | 16.66 / 33.33 / 33.40 | 498 | 13.786 | 17.030 | 0.456 | 0.634 |
| 新 3 | 551 | 0 | 16.66 / 33.33 / 33.40 | 496 | 13.827 | 17.062 | 0.466 | 0.656 |

三轮中位数，DrawMesh 下降 80.8%，呈现帧数变为 4.29 倍。
HAL CPU 采样起点旧版 81.3–82.4 ℃、新版 85.9–89.1 ℃，首尾状态 0。
高帧率下单位时间更新和上传的次数增加。不能据单帧成本推断功耗或热稳定性。
未采 GPU 时间，没有锁频，未做 R8 长稳或跨设备验证。

再用关闭计时和对照的配对库各复测一轮，旧版为上次 B 恢复最终版
（内核 SHA-256 `53f666ca53e3bc318cf40f28bd8473b57e29e43b3252e6a7df4a6c5b6f641786`，
Build ID `550bc5f32a22649450023efdf82fa2abd739788f`），新版同专项二。
均核对 APK 内两库。下表亮度为缩小画面的 Y 均值，确认场景一致，
逐像素正确性依据专项二的同输入比对。

| 后端 | 版本 | 10 秒帧数 | P50 / P95 / P99 ms | >100 ms | 静态 / 动态亮度 |
| --- | --- | ---: | --- | ---: | --- |
| Vulkan 直出 | 旧 | 129 | 83.29 / 100.03 / 100.28 | 10 | 173.603 / 143.324 |
| Vulkan 直出 | 新 | 553 | 16.66 / 33.34 / 33.42 | 0 | 173.601 / 143.322 |
| software | 旧 | 129 | 83.30 / 99.98 / 100.03 | 6 | 173.608 / 143.326 |
| software | 新 | 560 | 16.66 / 33.31 / 33.39 | 0 | 173.609 / 143.325 |

新版直出另做 G1 静态、动态各 3 次 Home 恢复，沿用上轮双路采样。
静态 firstLit 为 68、68、60 ms，动态 55、77、85 ms。均与首次成功回调一致。
成功采样未读到近黑，录屏整屏近黑 0，中央仍有 1–5 个近黑解码帧。
不推断短暂暗区已消失。未重测 CAS、GLES、G2。独立测试宿主及样本副本已卸载。

**R6A 准入复核**　按方案第 1、2、5.2 节，兼容性方面当前 B 未再复现半秒黑屏，
没有把残留暗区定位到窗口合成。性能方面优化后每次呈现窗口更新约 0.47 ms，
绘制和提交约 0.63 ms，网格仍约 13.79 ms。两种呈现路径共用的软件网格优化
已有收益，不能归给 wgpu。缺少指向 R6A 的可复现故障或明确预算及同负载收益
依据。保留 R5 隔离验证，不开启游戏 wgpu 或跳过先决条件进入 R6B、R6C。

## 2026-12-17 · 迁移目标修订

基于 cd6f075。用户明确以跨平台及去除 SDL 为目标，TYN 宿主延后。
更新方案第 2.1 节，允许独立推进 R6A。旧版性能结论保留。先交付共用呈现器和
原生窗口，再验证游戏、替换非图形服务、清除构建与运行依赖。每阶段独立提交。
已对照环境、链接和 JNI 清单，文档差异检查通过。本次仅修订方案，未改变运行库。

## 2026-12-17 · R6A.1 共用窗口呈现器

以 f2a5760 加本项，新增[独立 Rust 模块](../rust/presenter/README.md)，不改 SDK 或 TYN。
共享 WGSL 顶点和片元程序，校验源行距、末行可读范围、边界与批次。
Rust 1.96.0，wgpu 31.0.1，stable Clippy 和 git diff --check 通过。
相同 gpu.rs 实测 Apple M1 Pro Metal 和 TB375FC Android 16 arm64 Mali-G615 MC5
Vulkan r44p1。两端均读回 6×2 整图逐字节通过，含黑边、方向、透明、RGB 恢复、
带填充的非整行末尾和右下角增量覆盖。NDK 28 API 28 Release 测试程序 SHA-256
`b61634d1dc7e8db781dc1e0d0d7d17de2e781932ced1f092dc3ae76d986832dc`，
NEEDED 仅 dl、m、c。仅验证离屏，尚无游戏帧、窗口生命周期或第二平台宿主结论。

## 2026-12-17 · R6A.2 原生窗口

基于 2b5fb01，增加 Android 原生窗口适配、内部 C 接口和原不带 SDL 的测试宿主（`tests/native`，已退役）。
NDK 28、arm64、Rust Release、API 29+ Debug APK，Android 目标 Clippy、差异检查通过。
APK 唯一 JNI 库 libnativeprobe.so SHA-256
`1c9806d6eb828f92ef7f9ea49b141380735f78a442321079ffd1087d05522349`，
Build ID `58eeb3fe0dbc3f190a3418389ab40915ab7e2c4e`，依赖 android、log、dl、m、c。
TB375FC Android 16，Vulkan，四代窗口同进程通过。每代四象限显示、触摸后对应
象限更新、撤销和释放通过，映射未见 libSDL。三次 Home 后恢复，最后返回并卸载。
零尺寸由视图和原生入口拒绝，未注入驱动挂起。尚未接入游戏或改动现有 SDK。

## 2026-12-17 · R6A.3 游戏直出接入

基于 27d512f，arm64 Android 28、NDK 28、Release，KR_ENABLE_WGPU=ON，
KR_ENABLE_RUST、KR_ENABLE_VULKAN、KR_SCENE_TRACE 均关，隔离 Debug APK。
窗口使用 CPU 副本，合并脏矩形，新输出全量上传。只在启动脚本前允许回退。
SDL 仍提供窗口、事件、输入、计时、音频等。游戏直出未接 CAS 和 GLES Stage V1。
宿主需另编入 OutputLayer、EngineOutput 并保留 JNI 名称，绑定条件见 README。
原 SDK、资源和 TYN 没有切换。

- 构建与静态检查通过。默认 Release AAR 含两 ABI 双库及脚本和字体。
  实验包核对 16 KB 对齐、动态依赖、JNI 和隐藏的 Rust 符号，APK 与 dist 哈希相符。
  内核 SHA-256 `66f4ff3ca2cc2b1e8d868eada6583ec089f64871f0461161c408900dd468e349`，
  Build ID `4d335f2e700d3c4ff3a28be338eecf03c564d911`。SDL3 SHA-256
  `5d5d97c2cd8bbc07e6d447052a5cd17200e4762d58cb69090d4835cb54456159`，
  Build ID `79a1d8180a0b0db480bda250f98675ca70227efb`。
- TB375FC，Android 16，arm64，Mali-G615 MC5。session_contract 返回 0。
  [会话脚本](../tests/session/wgpu.py)通过。Vulkan、wgpu 初始化、四角按下与退出、
  同进程静态三色块 Home 恢复三次、纯黑脚本提交、无子图层时单次启动到 GLES 均通过。
  恢复后采样不能排除切换瞬间黑闪。
- 首轮 G1 隔离副本，内核 Build ID `119a1a78e98b7fef7db5c0acdb11cb3359b23a5e`，
  同一 SDL。确认补丁提示后进入动态页，SurfaceFlinger 子图层 10 秒 551 帧，
  P95 33.33 ms，无超过 100 ms 的间隔。Home 后同进程提交第 2 代，亮度均值
  143.32 → 143.15。只用独立空存档目录，未读写原档。
- 最终包复测同一路线，启动与动态页亮度均值 173.60、143.32。使用
  frame_intervals.py 的采样算法，层名筛选为唯一的 `[BBQ] TVP wgpu`。
  10 秒 544 帧，P50/P95/P99 为 16.66/33.33/33.41 ms，超过 100 ms 为 0。
  两次短样本未显示相对优化后 SDL_GPU 有明显帧间隔改善。亮度统计不能证明逐像素一致。
- R6A 仍待上传故障注入、G2 剧情和存读档界面、动态底层与透明组合、CAS、长稳及混淆验证。
  尚未确认此前 G2 隔离样本的来源，不使用私人存档代替。

## 2026-12-17 · R6A.3 上传失败恢复

基于 685d3fc，沿用上一项的平板、Android 16、arm64、SDL3 与构建参数。
单独打开 KR_TEST_WGPU_RETRY，测试内核 SHA-256
`99f126bc2fb0ce3df4ee26364d886742f42802225241a19f08fdaf1e8ebe4663`，
Build ID `e367bda7a1b5a5165233063ca6ca74e108b4ba85`。构建、打包检查和差异检查通过。
静态 TJS 关闭定时器，首次启动和三次 Home 恢复逐代拒绝首次上传。
四代均只重试一次便提交，三处颜色正确，进程和脚本未重启。仅模拟上传返回失败，
未覆盖设备丢失。独立无 SDL 探针重跑四代通过，两测试包均已卸载。

## 2026-12-17 · R6A F 组联合构建

基于 4843390。KR_ENABLE_RUST 和 KR_ENABLE_WGPU 同开，SDL_GPU 和重试注入关闭。
呈现器通过可选路径依赖纳入调度，内核只链接一个 Rust 静态库。单开调度的依赖树
只含 kr_runtime，原 Rust 调度加 SDL_GPU 目录重建通过。两种呈现器配置使用独立输出目录。
默认开关不变。NDK 28 Release，隔离 arm64 APK 内核 SHA-256
`e2362529811b1c931ecce4b10cd909836240f20ecf244ca218e5fab40feaef1c`，
Build ID `09e093c5546b73a18cdd37c2ec369dbf916877fb`，SDL3 同 685d3fc。
打包符号检查、APK 双库哈希、差异检查、呈现器全特性 Clippy、Metal 像素测试通过。
TB375FC Android 16 上 rust_contract、session_contract 返回 0。会话脚本复测
wgpu Vulkan 四角、销毁、静态恢复三次、黑帧、无输出回退通过。未做同负载 E/F 性能归因。

## 2026-12-17 · R6A.3 G2 改用《猫娘乐园1》

按用户指定改用设备 `/sdcard/galgame/猫娘乐园1`。只复制 XP3、patch TJS 和 plugin
到隔离测试包的私有 `files/fixture`，未读、复制或覆盖原 `savedata`。测试机 TB375FC，
Android 16，arm64，合并 Rust 调度的 wgpu/Vulkan 内核 Build ID
`09e093c5546b73a18cdd37c2ec369dbf916877fb`。启动日志先报告 Rust ABI 探针，再初始化
wgpu Vulkan 和游戏脚本。标题、天气背景、店铺和搬家纸箱 CG、巧克拉角色立绘及至少两种
面部表情均显示。存档和读档界面可打开，游戏存档生成店铺缩略图，显示确认并完成写入。
wGPU 首次游戏输出和角色场景之后的 Home 恢复均成功，恢复时仍为同一进程并提交新 Surface
generation 2。SurfaceFlinger 10 秒自动播放样本 255 帧，P50/P95/P99 为
16.75/33.51/516.41 ms，超过 100 ms 的 10 个间隔。对照 OpenGL 同段 235 帧，
P50/P95/P99 为 16.85/33.53/516.50 ms，长间隔同为 10 个。该场景以叙事和间歇转场为主，
此样本不能用于连续动画性能结论。
用新建隔离存档实际读回该槽位时，wgpu 与 OpenGL 都持续显示黑屏约一分钟以上，进程仍在，
无崩溃或呈现失败。强制结束后重开新游戏，两后端均能正常进入剧情。读档异常在两种后端
重现，当前不能据此归因渲染后端，需进一步查存档格式或游戏启动参数，完成前不计入 R6A
通过。测试包仍安装，隔离私有游戏副本和其测试存档暂留平板，以便继续诊断。

## 2026-12-17 · G2 读档黑屏定位与窗口合成器 alpha 修复

承接上项《猫娘乐园1》读档黑屏。沿用其隔离测试包与 fixture，设备仍为 TB375FC、
Android 16、arm64-v8a、4 KiB 页、Mali-G615 MC5。源码 `fa2fec9` 加本项修改。

- 复现：宿主参数固定为 fixture 目录、`-savedir=<fixture>/savedata` 与
  `-render=opengl|wgpu|software`。OpenGL 与 wgpu 均表现为标题 → DATA LOAD →
  槽位 01 → LOAD 后整屏黑；进程存活，`GLRender present` 持续，无 TJS 异常，
  `krkrwgpu3-scn` 显示已恢复进入 `01_01.ks.scn`。
- 存档格式排查：同一存档以 `-render=software` 读档正常显示店铺外墙和存档记录的
  英文文本，与 `bookMarkInfo.lastText` 一致。存档文件为 185×104 24bpp BMP 缩略图
  （57878 字节）后追加带 BOM 的 UTF-16LE `(const) %[...]` 结构（saveStruct 偏移
  模式），`id`、`currentStorage`、`mainConductor`、`playTime` 等字段完整，恢复流程
  正常。同参数下新游戏与软件后端读档均正常，排除存档格式与启动参数。
- 渲染侧定位：读档后 `Live2D scene probe` 采样为
  `clear=100% / opaque=0% / colorOnly=100% / meanA=0`，即 RGB 是正确画面而 alpha
  全 0；新游戏对照为 `opaque=100% / meanA=255`。`TVPRenderOnce` 中
  `sceneNeedsKeyedAlpha=yes`，但 `useAlphaScene` 需要 Live2D underlay 钩子（本游戏
  未注册）或 `rgbOnly`（需 `emoteLayerUsed`，只在 EmotePlayer 绘制普通图层时置位）。
  标题直接读档/序章尚无 Emote 绘制，启发式未启用，回退到直通 alpha 绘制即黑屏；
  software 上屏不过滤 alpha，所以同一存档正常。
- 图层对比与注入验证：读档场景的可见图层与新游戏几乎一致，只多出 `obi` 层（上下
  黑边、中部 RGB 白且 alpha 0）；隐藏 `obi` 并强制整屏失效后 alpha 仍为 0，排除该
  层内容本身。用 `AfterInit.tjs` 覆盖注入（UTF-16LE + 原内容）把
  `loadTrigger.instance.fadein` 改为不淡出、直接删除淡出层后，读档探针变为
  `opaque=100% / meanA=255` 且画面完整显示。`loadTrigger.fadein` 会创建全屏
  `type=ltOpaque`、opacity 255→0（300 ms）的旧场景 `piledCopy` 层；淡出期间该层经
  `BltImage` 以 `bmCopy、opa<255、hda=false` 选中非 HDA 的 `ConstAlphaBlend`
  （`const_alpha_blend_functor` 输出 alpha=0），把窗口 DrawBuffer 全屏 alpha 清零；
  层删除后静态场景不再整屏重绘，alpha 保持 0。此前“打开存档界面后场景 alpha≈0”
  的记录属同一机制。
- 修复：`iTVPBaseBitmap` 增加 `HoldsAlpha()`（默认 false），`tTVPDestTexture` 按
  `HoldAlpha` 覆盖；`iTVPBaseBitmap::Blt` 对持 alpha 目标强制 `hda=true`
  （`opa==255` 的 `bmCopy` 仍走 `CopyRect`）。注册 `ConstAlphaBlend_HDA`
  （`const_alpha_blend_hda_functor`，混合 RGB、保留目标 alpha），接入 `bmCopy` 的
  HDA 槽与软件拉伸/仿射工厂，避免 stretch 路径回退。`HoldAlpha=false`（如
  DrawDeviceD3D）行为不变，RGB 混合结果与修复前一致，仅目标 alpha 由清零改为保持。
- 构建：基于 `fa2fec9` 加本项。默认 RelWithDebInfo 双 ABI `:sdk:assembleRelease`
  通过，AAR SHA-256 `30b80dc9ef3cf4711f66c59a45f0b5479eed73d07af963f1483f19b1cd333c77`
  （27617040 字节）。AAR 内 arm64 内核 SHA-256
  `08024727bada19ad4f114155d73b123651e0f46383c20f92db7a0fec6f9ab057`，
  Build ID `dd69fa2ea0a826432d33e3609f82100327ad3fb3`；SDL3 同 R1 默认库
  `9b1ae950…` / `c6ae4383…`。独立 wgpu 实验构建（Release，`KR_ENABLE_WGPU=ON`，
  Rust 与 SDL_GPU 关）通过，内核 SHA-256
  `0af07c0f275e4c925b91a2817f161f74fe48ef129a0170278eff7324c553c57d`，
  Build ID `5bdba7c480b86b7e13e82ca0b3340b3536944727`；SDL3 SHA-256
  `7108a440…`、Build ID `79a1d818…`（vcpkg Release，同 R5）；`libkr_presenter.a`
  42,201,788 字节。Debug 测试宿主按 `SESSION_LIBS` 打包两库安装，fixture 与存档保留。
- 真机验证：OpenGL 标题读档正常显示，`scene probe` 为 `opaque=100% / meanA=255`，
  继续点按推进文本正常，标题页、新游戏、游戏内 LOAD 页打开/返回无回归。wgpu 标题
  读档与游戏内读档（含 YES 确认）均正常显示，日志报告 `KR wgpu ready: Vulkan`、
  `Render backend initialized: wgpu`；`wgpu.py --isolated` 全部通过（四角触摸、静态
  恢复三代、纯黑帧、无输出回退 GLES）。software 同一存档读档正常。`git diff --check`
  通过，默认构建开关未变。诊断脚本与导出的层图像已从测试包清除，未读写
  `/sdcard/galgame/猫娘乐园1` 原档。
- 未覆盖：SDL_GPU Vulkan 构建、CAS、Live2D/Emote 叠加场景、其他游戏、旋转/IME、
  长稳、混淆宿主与 TYN 同步。修复只改变写入窗口 DrawBuffer 的 alpha 保留语义，
  RGB 结果不变，仍需在 R6A 剩余回归与 R6B/R6C 中复核。测试包（wgpu 修复内核，
  Rust 关）仍安装在平板，隔离 fixture 与测试存档保留。

## 2026-12-17 · Emote 与 Live2D 的 wgpu 首测（猫娘乐园1、炎孕6）

沿用上项隔离测试包与 wgpu 修复内核（`7788b9f` 构建，Rust 与 SDL_GPU 关），设备
仍为 TB375FC。两份样本均只使用复制到测试包私有 fixture 的副本，未读写
`/sdcard/galgame` 原存档。

- Emote（《猫娘乐园1》）：把 `galgame` 目录的立绘场景存档副本（`datasc.ksd`、
  `datasu.ksd`、`data_anchor.ksd`、`data0.bmp` 等）写入 fixture `savedata`，以
  `-render=wgpu` 启动并走标题 → DATA LOAD → 槽位 01 → LOAD。画面显示巧克力/香草
  E-mote 立绘、音符特效与中文文本；相隔 1.2 s 两帧的 800×800 中心区域有
  122,181/640,000 像素变化，动画在播放。日志报告
  `LoadModule(emoteplayer.dll) found`、`krkrwgpu3-emote: ResourceManager ctor`、
  `motionWorkLayer created OK`、`Render backend initialized: wgpu`。
- Live2D（《炎孕6》）：首轮复制游戏文件到 fixture 时排除了 `plugin/`，标题与读档
  停在空图层黑屏（OpenGL 与 wgpu 一致，探针 `opaque=100% / black=100%`）。定位为
  fixture 缺原版 `plugin/` 目录：缺目录时该游戏 `AfterInit.tjs` 仅 1 ms 结束且不创建
  场景；补回 `plugin/` 中 DLL 与 `.sig` 文件后 `AfterInit` 正常执行（96 ms）并显示
  标题。复制样本到 fixture 时需保留 `plugin/` 目录内容。随后把用户在 `galgame` 目录
  准备的读档包（`炎孕6_saves.zip`）中 `savecheck`、`datasc.ksd`、`datasu.ksd`、
  `data.cfu`、`data_anchor.ksd`、`data_0001_01.png` 的副本写入隔离 `savedata`，走
  游戏正常 UI：标题「つづきから」→ ロード 001-01 → ロード → YES，恢复进入
  `sc_4_041_01h.txt` 的 Live2D 场景。wgpu 与 OpenGL 对照均为 0 异常且画面一致：
  `Live2D hooks registered (pre-present + underlay)`、
  `Live2DModel.draw masks: drawables=114 masked=13`、`Live2DModel.composite model ->
  1920x1080`、`Live2D underlay hook: drew=1 rect=(0,92,2944,1656)`，探针
  `underlay=draw tick=17~18ms`；场景稳定后相隔 2 s 两帧 450,000 采样点中 280,071
  （62.2%）变化，动画持续播放。读档界面缩略图因 `data_0001_01.png` 实际是 TJS 书签
  数据而非图片报 `ImageLoad: invalid image` 并显示红色占位，不影响读档。
- 说明：从注入脚本直接调用 `kag.loadBookMark(12)` 也能读档，但绕过游戏读档流程会
  触发 `uimain.tjs` 钩子 `getCurrentMessageColor` 成员缺失异常和阻塞弹窗（错误处理器
  随后又报 `cap` 缺失）；走游戏自身 UI 无此异常。该现象属游戏读档前置状态依赖，不是
  wgpu 渲染差异，后续脚本注入排障不宜替代游戏读档入口。排障用屏幕坐标
  （2944×1840）：标题「つづきから」(1078,1493)，ロード (1776,1674)，确认 YES
  (1270,865)。
- 清理与未覆盖：设备上《炎孕6》的 5GB fixture 副本与注入脚本已删除，测试包（wgpu
  修复内核）保留安装；未提交测试存档或原始设备日志。未覆盖 Live2D 遮罩反转/滚动/
  动态按钮、E-mote 其他特效与连续创建销毁、其他游戏、长稳、混淆宿主与 TYN 同步。

## 2026-12-17 · 宿主渲染契约收窄为 wgpu 与软件并接入 SDK AAR

基于 `0293062` 加本项修改，设备仍为 TB375FC。目标：对宿主只提供 `wgpu` 与
`software` 两个渲染入口；GL 渲染代码保留在内核但不再向宿主开放；SDL_GPU Vulkan
仅保留为 `KR_ENABLE_VULKAN` 内部实验构建。

- 选择与回退：`TVPSelectRenderer` 在宿主契约构建（未启用 `KR_ENABLE_VULKAN`）
  只接受 `wgpu`、`software`（及 `sw` 别名）；arm64 wgpu 构建未传 `-render` 默认
  `wgpu`，其他构建默认 `software`；旧值 `gl/gpu/opengl/vulkan` 与未知值记
  `Unsupported renderer '…', using default '…'` 后落到默认，不再回退 GLES。
  `KR_ENABLE_VULKAN` 实验构建保留原 opengl/software/vulkan 选择与 GLES 回退不变。
  wgpu 启动失败（`wg::Prepare(true)` 超时或失败）改为关闭 wgpu、销毁 Vulkan 窗口、
  重建普通窗口并创建 SDL 渲染器，日志改为
  `wgpu unavailable before startup, falling back to software`，最终
  `Render backend initialized: software`。
- SDK 与宿主绑定：`android/sdk/build.gradle` 的 CMake 参数加入
  `-DKR_ENABLE_WGPU=ON`（arm64 为 wgpu，armeabi-v7a 仍为仅软件构建），源集并入
  `../native/java`；新增 `org.tvp.wgpu.**` 的混淆保留规则。`KRKRActivity` 在
  API 29+ 且参数请求 `wgpu` 或未传 `-render` 时自动调用
  `EngineOutput.bind(mSurface)`，提供 `shouldBindEngineOutput()` 供子类关闭；
  `EngineOutput` 在缺失 JNI 符号（如 v7a 或默认内核）时捕获
  `UnsatisfiedLinkError` 并释放 Surface，不崩溃。测试 `Probe` 移除自有绑定，
  新增 `renderer=default`（省略 `-render`）与 `wgpu-no-output` 通过
  `shouldBindEngineOutput()` 跳过绑定。
- 测试与脚本：`renderer_contract` 按构建变体断言新契约（wgpu 构建：未传/`wgpu`
  →wgpu，`sw`/`software`→software，`gl/gpu/opengl/vulkan/unknown`→wgpu；默认构建
  全部→software；`KR_ENABLE_VULKAN` 保留旧断言）；`wgpu.py` 新增 `wgpu-default`
  用例并把无输出用例期望改为回退 software；`package-tyn.sh` 更新 wgpu/SDL_GPU
  构建说明；CI `tyn-runtime.yml` 的 arm64 Release 默认改为 `KR_ENABLE_WGPU=ON`
  （勾选 `vulkan` 时改构建 SDL_GPU 实验并关闭 wgpu），非 Vulkan 构建前拉取
  presenter 的固定 Rust 工具链。`tests/render/README.md` 与
  `tests/session/README.md` 同步更新。
- 构建与静态校验：独立 wgpu Release 构建通过，内核 SHA-256
  `8b4f89a14e1f145b51cedd1c18ad5b33e4f26ddf51a37f1652f86ce5b91578ed`，Build ID
  `bd4818d14afb70aa1b664ff5e6db185d2dba3c8f`；`libSDL3.so` SHA-256
  `5d5d97c2cd8bbc07e6d447052a5cd17200e4762d58cb69090d4835cb54456159`，Build ID
  `79a1d8180a0b0db480bda250f98675ca70227efb`。默认 arm64 Release 构建内核
  SHA-256 `1f78464bf43614df760300843f4b32416f40d69110e49cbbf1a94ca24feb148d`，
  Build ID `8f9e9365d75ebd2abca4be57dc5e6eace9cde99d`。`:sdk:assembleRelease`
  双 ABI 成功（4m4s），AAR 29,470,071 字节 SHA-256
  `3bec61a05cdd413336c7f5b54cfc7027277b4fca11d7cf1406434e29bb26d9a4`；arm64
  `libkrkrwgpu3.so` 32,129,368 字节 SHA-256
  `83fd4099b6916562889979f3319a8c98a3d041d7d99c31ede325af4a1787e26a`，Build ID
  `00787b414f03c772e70886feb3484f1422a8f2d6`，含 2 个 EngineOutput JNI 符号且无
  `krwg_`/`kr_rust_` 导出；v7a `libkrkrwgpu3.so` 20,700,364 字节 SHA-256
  `41c4720e6b941066a29f936f169bc2bdf8bfd23d044cfdb9ec774ca1b537a112`，Build ID
  `5e8573866b416dcec2bbd4d2b3b81bb58ac4ad17`，无 wgpu 符号；`classes.jar` 含
  `KRKRActivity` 与 `org/tvp/wgpu/{EngineOutput,OutputLayer}`。
- 真机验证：TB375FC 上 wgpu 构建与默认构建的 `renderer_contract` 均退出 0；会话
  宿主新 SDK Java（KRKRActivity 自动绑定）在独立安装后执行
  `wgpu.py --isolated` 全过：`wgpu-touch`、`wgpu-static` 三代恢复、`wgpu-black`、
  `wgpu-default`（无 `-render` 默认 wgpu）、`wgpu-no-output`（启动回退 software）；
  再用 AAR 内 arm64 两库重装会话宿主重跑同一脚本同样全过。测试包已卸载，未提交
  构建产物或设备日志。
- 未覆盖：`KR_ENABLE_VULKAN` 实验构建本轮未重建（选择分支按 `#ifdef` 保持原样）；
  v7a 与 API<29 设备未真机运行（API<29 跳过自动绑定，wgpu 内核会回退 software）；
  CI 工作流未实际执行；混淆宿主、TYN 侧同步、其他游戏与长稳仍待验证。

## 2026-12-17 · wgpu GPU 网格/遮罩/目标渲染（Live2D/Emote 提速，P1/P2）

按[wgpu 网格与目标渲染实施方案](wgpu网格与目标渲染实施方案.md)的 D1–D4 拍板实施：
拆分设备/呈现器与 Surface、保留 `KR_WGPU_GPU_MESH=OFF` 旧 CPU 网格路径做 A/B、
本轮保持 `Live2DBlitToLayer` 走 `LockTarget` 回读、`LayerDrawRect/LayerSetBlend` 与
ETC2 留后续。基线 `74932f8` 加本项修改。

- Rust presenter：`lib.rs` 抽出共享纹理布局/图像创建与 `Compositor::record`；新增
  `gpu.rs`（RGBA8 纹理/目标、上传/清除/回读、`mesh.wgsl` 6 种混合管线、按帧顶点/
  索引/uniform 暂存与校验）与 `surface.rs`（v2 C ABI：持久 `KrPresenter` + 独立
  `KrSurface`、`krwg_abi_version()==2`、`krwg_texture_*`、`krwg_target_*`、
  `krwg_draw_mesh`、`krwg_present_layers`）。v1 `krwg_open/close/release/upload/
  present` 原样保留给 `tests/native` 与 `tests/wgpu` 独立探针。设备/队列/管线/资源
  跨 Surface 代际存活，Home 恢复只重建交换链。
- C++：`Output.{h,cpp}` 迁移到 v2（Surface 关闭/重开保留 presenter）；`Backend.inc`
  在 `KR_WGPU_GPU_MESH`（默认 ON）下把纹理/目标/遮罩/混合/DrawMesh 转发 GPU，
  underlay 目标作为呈现层直出（去掉 `g_overlayTex` 拷贝与 8 MB 上传）；窗口镜像仍为
  CPU Target + 脏区上传并保留按代际整幅重传；`KR_WGPU_GPU_MESH=OFF` 时保留原软件
  网格路径作 A/B。`cpp/wgpu.cmake` 的 Cargo `DEPENDS`
  补齐 `gpu.rs`/`surface.rs`/`mesh.wgsl`。`sdl3_entry.cpp` 的 wgpu 分支在新的
  Surface 代际首次出现时清零 `failedPresents`/重试延迟（恢复期间临时无 Surface
  的失败不计入新代）。`tests/render/wgpu_failure.cpp` 与 `contracts.cmake` 的注入
  包装改到 `krwg_surface_open`/`krwg_texture_upload`。
- 方向语义修正（实施中发现）：GPU 目标 `LockTarget` 回读采用**自下而上**行序并上报
  `Capabilities().bottomUpReadback=true`（`{normalizedWindow=false,
  bottomUpReadback=true, sampleTargetAsWindow=true, cpuTarget=false}`）。Emote 的
  顶点约定为 (-1,-1)=目标左上，依赖 GL 类目标渲染 + 自下而上回读得到正向 KAG 图层
  （直接 memcpy）；首版按自上而下回读时 Emote 图层上下颠倒，按自下而上修正后正常。
  Live2D 的 `Live2DBlitToLayer` 按 `bottomUpReadback` 翻转，underlay 直接采样目标纹理
  不翻转，均保持正向与 GL 对照一致。
- 真机验证（TB375FC）：
  - Rust `tests/gpu.rs` 主机 Metal（Apple M1 Pro）与真机 Mali-G615 Vulkan 均 3/3：
    方向、6 种混合（0/3、1/4、21、30/31/32）、遮罩/反向/覆盖率、modulation/opacity/
    uniform color、回读行序与校验、目标作层、非法句柄/别名/索引越界拒绝。
  - `renderer_contract`（wgpu 构建）退出 0；`wgpu.py --isolated` 全过；
    `wgpu.py --isolated --retry`（`KR_TEST_WGPU_RETRY=ON`）全过（每代恰好一次拒绝与
    恢复）；`KR_WGPU_GPU_MESH=OFF` 旧路径构建且 `wgpu.py --isolated` 全过。
  - 《炎孕6》Live2D 场景（隔离 fixture，正常 UI 读档 001-01）：画面与 GL 对照一致；
    《猫娘乐园1》Emote 场景读档画面正确（方向修正后）。
- 性能（同设备）：
  - 《炎孕6》Live2D（wgpu）：改造前约 3 fps（`compose≈1000ms/s`，约 330 ms/帧）→
    改造后约 20–23 fps（SurfaceFlinger P50 49.9 ms、P95 50.1 ms、>100 ms=0；
    `uploads≈23–26/s`，`compose≈940ms/s`，约 41 ms/帧）。
  - 剩余 compose 分项计时（临时插桩后移除）：`Live2DBridge.blit`
    `LockTarget 回读=24.4ms + 反预乘循环=6.2ms + layer Update≈0ms`，约 31 ms/帧；
    其余为软件 KAG 图层合成。按 D3 本轮未改桥回填；达到 ≥30 fps 需后续处理该项
    （反预乘查表/NEON、异步回读、或在保证游戏侧图层与触摸判定语义下按需/降频）。
  - 《猫娘乐园1》Emote（wgpu）：约 39 fps（`uploads≈39–41/s`，`compose≈950ms/s`）。
- 构建身份：最终 wgpu Release 内核（`/tmp/krwg-final`）
  SHA-256 `27017716fb95536375b92ac850f4ceb2bc302b5f14a7f98491edce2a37b9471d`
  （32,486,600 字节），Build ID `d37a06556da708c5e2661bd50de32b53f20319d0`；
  `libSDL3.so` SHA-256 `5d5d97c2cd8bbc07e6d447052a5cd17200e4762d58cb69090d4835cb54456159`
  （Build ID `79a1d8180a0b0db480bda250f98675ca70227efb`）。SDK `:sdk:assembleRelease`
  成功（增量 25 s），AAR 29,511,263 字节 SHA-256
  `40a3a93e6e0b997c4f88fa495baa759cb76c927a19c080d8aaed7f8bff16dc9d`；
  arm64 `libkrkrwgpu3.so` 32,226,952 字节 SHA-256
  `9ecc2a52311f266e62fa8623f45d1620e272b0c6a73b7ec4c00ccecd9401789a`，Build ID
  `df3a8ae803383406fd13e723e45c3dfa733dff10`（含 2 个 EngineOutput JNI 符号，
  无 `krwg_`/`kr_rust_` 导出）；v7a `libkrkrwgpu3.so` 20,700,364 字节 SHA-256
  `2e966b3be66cc618d0631fefdfac69648e90f6dc6131dd74fae46e14762033ee`，Build ID
  `75bd0038270270ac8f9ee6fa2e2b1e92455465e1`。用 AAR 内 arm64 两库重装会话宿主后
  `wgpu.py --isolated` 全过，《炎孕6》Live2D 冒烟（`uploads≈23–25/s`、
  `Live2D underlay hook: drew=1`、无校验/异常日志）正常。
- 未覆盖：Live2D ≥30 fps（桥回填回读 24 ms 待后续优化）；DrawDeviceD3D 的
  `LayerDrawRect/LayerSetBlend` GPU 化与 ETC2 原生纹理（本轮保持软件路径）；
  其他游戏、长稳、混淆宿主与 TYN 同步；`KR_ENABLE_VULKAN` 实验构建与 v7a 真机未复测。
  临时插桩已移除，测试包与 fixture 已清理。

## 2026-12-18 · SDL3 解耦与 Rust 运行时专项规划

基于 `d81a2b9` 核对 Android 源清单、SDL 回调、R3 分发、TVP 消息与模态迭代、
原生输出和现有测试入口。新增[专项方案](SDL3解耦与Rust运行时实施方案.md)，
将主方案 P1–P4 拆成 S0–S10。先固定 SDL 宿主对照调度，再换平台并清除依赖。
S0 尚待采集基线。此次只核对文档链接、命令入口和差异，未改执行逻辑，
未运行构建、脚本或真机测试。TYN 接入与发布另行安排。

## S0 · 2026-12-18 · 依赖盘点与 A/B 基线冻结

结论：S0 出口项完成。新增两份可追溯依赖清单和两个可复跑测试脚本，冻结 A（SDL3 +
C++ 调度 + wgpu）与 B（SDL3 + Rust 调度 + wgpu）的源码、工具链、GPU 网格、样本和
测量路线，记录已知差异的复现步骤。仅增加记录与测试，未修改默认运行逻辑、SDK 契约、
TYN 或发布。基线提交 `454f9e6` 加本阶段文档/测试改动。

### 改动范围与产物身份

- 改动：新增 [原生与构建依赖清单](SDL3解耦依赖清单-原生与构建.md)、
  [Java 与 JNI 依赖清单](SDL3解耦依赖清单-Java与JNI.md)；测试宿主
  `tests/session/host/.../Probe.java` 仅新增 `rawargs` extra（`@fixture`/`@savedata`
  占位符，原 extra 与行为不变）；新增 `tests/session/renderer_args.py`、
  `tests/session/baseline_metrics.py`，`tests/session/README.md` 补两节说明；
  方案进度行更新。未改 C++/Java 生产代码、CMake、vcpkg、SDK 或 TYN。
- 独立构建目录（不入库）：A/B 均为 arm64-v8a、API 28、Release、Ninja、
  `-DANDROID=true`、`-DCMAKE_PROJECT_krkrwgpu3_INCLUDE=$PWD/tests/render/contracts.cmake`、
  `KR_ENABLE_VULKAN=OFF`、`KR_ENABLE_WGPU=ON`、`KR_WGPU_GPU_MESH=ON`、
  `KR_TEST_WGPU_RETRY=OFF`；A `KR_ENABLE_RUST=OFF`，B `KR_ENABLE_RUST=ON`。
  构建目标 A：`krkrwgpu3 renderer_contract session_contract`；B 另加 `rust_contract`。
  用 `script/package-tyn.sh` 分别打包两库，再以同一 `SESSION_LIBS` 组装
  `tests/session/host` 调试 APK。SDK 默认 `:sdk:assembleRelease`（up-to-date）回归未变。
- 工具链：JDK 17.0.20、Gradle 8.10（wrapper）、NDK 28.0.13004108、
  CMake/Ninja 3.31.1、Rust 1.96.0（aarch64-linux-android，wgpu 31.0.1，B 带
  `--features scheduler`）、vcpkg `a1cae005c3`、仓库 overlay `sdl3 3.4.12`。

| 产物 | 字节 | Build ID | SHA-256 |
| --- | ---: | --- | --- |
| A `libkrkrwgpu3.so` | 32,486,600 | `17d1040256a0c1469c0c77f1ab97a964819e7f67` | `abd71a75d26f276104736b5d4bc1a839d745c91e388d56d9e301419672aa1a62` |
| B `libkrkrwgpu3.so` | 32,488,504 | `49a00d6801e1e360365b7dd37f62b224e26c7278` | `0dad50d5e41487b620e5da90b8f50e9b38874cb1fbb7b87cbab00a1e2c16aaf7` |
| A/B `libSDL3.so`（dist 剥离后） | 2,360,592 | `79a1d8180a0b0db480bda250f98675ca70227efb` | `5d5d97c2cd8bbc07e6d447052a5cd17200e4762d58cb69090d4835cb54456159` |
| `SessionTest-A.apk` / `SessionTest-B.apk` | — | — | `359da47d7f257d4f6a43dd9cc96269d3c7aaa8b89651d3efa5d30041b0b6d098` / `5ff3f3baa20782f338a7516fce252483787950a5e96618d845bf9bf07119fc49` |
| SDK 默认 `sdk-release.aar`（回归） | 29,511,263 | — | `40a3a93e6e0b997c4f88fa495baa759cb76c927a19c080d8aaed7f8bff16dc9d` |

- 固定基线要素：GPU 网格 ON；显示为联想 TB375FC 内置屏 2944×1840 横屏，系统
  `peak-refresh-rate` 120.0 Hz（支持 144/120/60/30）；固定游戏副本为 G2《猫娘乐园1》
  只读源 `/sdcard/galgame/猫娘乐园1`（666 MB；未复制、未读取其 `savedata` 与
  `全cg存档·`），S0 数值基线使用自建 `tests/render/startup.tjs` 640×360 场景与
  独立会话测试包，游戏路线在后续阶段回归时再复制到隔离 fixture。

### 依赖清单要点

- 原生与构建侧：`cpp/environ` 编入 10 个 TU，其中 9 个涉及 SDL（7 个 `sdl3/*.cpp`
  与 `Platform.cpp`、`android_core.cpp`；`unix_file.cpp` 无 SDL 调用）；`sdl3_input.cpp`
  未编译且与 `android_core.cpp` 重名 `TVPShowSimpleInputBox`。两 ABI 均 `NEEDED
  libSDL3.so`，导入 124 个 SDL 符号（12 类，两 ABI 一致），导出 `SDL_main` 与
  `SDL_AppInit/Event/Iterate/Quit`；JNI 导出 arm64 7 个、v7a 5 个。`SDL3_ttf` 实际使用 0
  （静态库未拉入成员），`SurfaceGate.h` 仅测试引用。`KR_WGPU_ACTIVE` 使 arm64 vcpkg
  仍安装 `sdl3[core,vulkan]`；`rust/src` 与 `rust/presenter` 无 SDL 引用或依赖。
  `Platform.cpp:14-25` 的 `TVPExitApplication → _exit` 特例单列，S1 追踪不返回语义。
- Java 与 JNI 侧：生产 Java 17 文件、6625 行；74 个 `native` 声明（67 个由
  `libSDL3.so` 实现，7 个由 `libkrkrwgpu3.so` 实现）；`SDL_GetAndroidJNIEnv` 仅
  `android_core.cpp:121,232` 两处；`consumer-rules.pro` 整包保留 `org.libsdl3.app.**`、
  `org.tvp.krkrwgpu3.**`、`org.tvp.wgpu.**`。入口按 17 组（A1–A3、B1–B5、C1–C6、D1–D3）
  映射到 S1–S8 与替代接口，详见两份清单。

### 构建与静态检查

- A/B 独立目录配置与上述目标构建通过；`package-tyn.sh` 检查两库 AArch64、LOAD 0x4000、
  Build ID、`NEEDED libSDL3.so`、`EngineOutput_offer/withdraw`、无 `krwg_/kr_rust_`
  动态导出、`SDL_main` 等通过。B 的 `.sym` 含 `kr_rust_version/probe` 且动态符号不泄漏。
- 设备契约（`/data/local/tmp` 临时目录，跑完删除）：A/B `renderer_contract` 退出 0
  （未传/wgpu→wgpu，sw/software→software，gl/gpu/opengl/vulkan/unknown 记警告→wgpu）；
  `session_contract` 退出 0；B `rust_contract` 退出 0；B 启动日志依次出现
  `Rust scheduler ABI v1 probe passed`、`Selected Render: wgpu`、`KR wgpu ready: Vulkan`、
  `Render backend initialized: wgpu`。
- SDK `:sdk:assembleRelease --no-daemon` BUILD SUCCESSFUL（up-to-date，AAR 内两 ABI
  两库与 assets 核对）；`git diff --check` 通过。

### 设备与基线结果

设备：联想 TB375FC（HA2DY81R），Android 16（API 36），arm64-v8a，4 KiB 页，
Mali-G615 MC5，GLES `OpenGL ES 3.2 v1.r44p1-01eac0`，横屏 2944×1840，密度 340，
峰值刷新率设置 120 Hz。请求与实际后端：A/B 默认与 `-render=wgpu` 均为
`Selected Render: wgpu` → `KR wgpu ready: Vulkan` → `Render backend initialized: wgpu`；
`-render=software/sw` 为 software（SDL 呈现器，未采帧间隔基线）。

脚本与契约检查：

- `tests/session/wgpu.py --isolated`：A、B 均全过（`wgpu-touch`、`wgpu-static` 三次
  Home 恢复 generation 2–4、`wgpu-black`、`wgpu-default`、`wgpu-no-output` 回退 software）。
- `tests/session/renderer_args.py --isolated`：A、B 均 25 例中 16 通过、9 例已知失败
  （见下）。两容器（ArrayList/String[]）基础用例通过。
- `tests/session/baseline_metrics.py --isolated`：A、B 均成功（默认 3 次冷启、10 秒静态、
  5 次输入、60 秒动画、10 次 Home 恢复、3 次退出，自建场景、测试包私有目录）。
- `tests/render/frame_intervals.py --serial ... --wgpu --seconds 60`（A，另一次独立采样，
  应用前台动画，唯一 `[BBQ] TVP wgpu` 子层）：frames=1820，>100 ms=0，
  P50 33.32 / P95 49.94 / P99 50.07 / P100 50.56 ms。

| 指标 | A（C++ 调度） | B（Rust 调度） |
| --- | ---: | ---: |
| 冷启动 `am start -W` TotalTime 中位数 ms | 284 | 279 |
| 冷启动 启动→后端初始化 中位数 ms | 964 | 949 |
| 冷启动 启动→首次呈现（generation 1 日志）中位数 ms | 1479 | 1465 |
| 冷启动 后端初始化→首次呈现 中位数 ms | 516 | 516 |
| 静态 CPU（全进程相对单核，10 s） | 2.97% | 2.77% |
| 静态线程数 / PSS / RSS / VmHWM | 36 / 243.44 MB / 368.18 MB / 317.35 MB | 37 / 242.31 MB / 368.25 MB / 317.54 MB |
| 输入→新呈现 Host 观测中位数 ms（含 adb 往返，tap 命令 59–88 ms） | 176.8 | 165.1 |
| 连续动画 60 s 帧数 / >100 ms 间隔 | 1820 / 0 | 1819 / 0 |
| 动画 P50 / P95 / P99 / max ms | 33.32 / 49.94 / 50.04 / 50.23 | 33.32 / 49.94 / 50.06 / 83.38 |
| Home 恢复（10 次）：`am` TotalTime 中位数 / 恢复→generation 日志中位数 ms | 42.5 / 123.0 | 43.5 / 127.0 |
| 退出（3 次）：onPause→quit / quit→main 返回 / onPause→onDestroy 中位数 ms | 43 / 3 / 699 | 44 / 2 / 621 |

测量口径与边界（写入脚本 docstring 与 README）：冷启动 `start_to_*` 含设备 `date`
采样与 `am start` 之间的 adb 往返；静态 CPU 为 `/proc/<pid>/stat` utime+stime 按
CLK_TCK=100 与墙钟换算，含全部进程线程；内存取 `dumpsys meminfo` App Summary
TOTAL PSS/RSS 与 `/proc/<pid>/status`；输入至新呈现为点击屏幕中心后轮询
SurfaceFlinger `[BBQ] TVP wgpu` latency 到新时间戳，含 adb 往返与轮询粒度，是上限，
可能命中 500 ms 保活帧，未与输入事件时间戳对齐；Home 恢复逐轮校验同一 pid、
`Startup script ended.` 仅一次、generation 2..11 各一次、`dark=0`，恢复用 `am start
-W --activity-single-top`；退出用 `--ez destroy true` 的 `finish()` 路径，日志顺序
`onPause() → KRKRWGPU3 quit successfully! → Finished main function`，Android 16 会缓存
finish 后的进程，不以 `pidof` 消失计时。A/B 数值接近，差异在单机单轮噪声内；
S0 只冻结基线，不作调度加速或退化结论。

### 已知差异与复现步骤

1. **Java 绑定与原生渲染器选择分歧（S1 修复对象）**：
   - 复现：安装 `SessionTest-A.apk` 或 `SessionTest-B.apk`（`SESSION_LIBS` 对应构建），
     `ANDROID_SERIAL=<serial> python3 -B tests/session/renderer_args.py --isolated`。
   - 预期（§4.2 基线契约）：A/B 25 例全部应按原生归一/首匹配语义得到预期
     `Selected Render` 与 backend，期望 wgpu 的用例出现一次 `KR wgpu ready: Vulkan`、
     `Render backend initialized: wgpu` 且无启动回退。
   - 实际：`opengl`、`gl`、`gpu`、`vulkan`、`unknown`、`dup-wgpu-opengl`、
     `dup-wgpu-software`、`sep-bare`、`stop-software` 共 9 例：`Selected Render: wgpu`
     但 `Render backend initialized: software` 且出现
     `wgpu unavailable before startup, falling back to software`（Java 按最后一个
     `-render` 判定而不绑定 EngineOutput；原生按首个归一匹配选 wgpu，无输出窗口等待后
     回退）。另有 `-render=software -render=wgpu`、`--render=software` 等 Java 多绑定
     software 内核的情形当前无绑定日志可观测，记录在 Java 清单 §6.2 #16/#22/#23/#26，
     S1 增加“请求/有效值/是否绑定/实际后端/回退原因”日志后纳入断言。
   - 原因定位：`KRKRActivity.requestsWgpuOutput()`（`android/sdk/java/org/tvp/krkrwgpu3/
     KRKRActivity.java:66-82`）与 `TVPInitProgramArguments`/`TVPGetCommandLine`
     （`cpp/core/utils/TVPSettings.cpp:63-115,255-281`）规则不同。
2. **wgpu 子图层下旧 `ResumeTrace` 的 `firstLit` 未测**：会话测试宿主
   `ResumeTrace` 用 `PixelCopy.request(SurfaceView)` 读取父 SurfaceView，而 wgpu 画面在
   `[BBQ] TVP wgpu` 独立子图层，实测 `KRResume` 汇总为 `first=-1 firstLit=-1 lit=0
   empty≈170 invalid=1 dark=0`。复现：`baseline_metrics.py --only resume --cycles 3`。
   S0 恢复基线以同一 pid、脚本只启动一次、generation 2..N 日志、`restore_ms`/
   `present_ms` 为准；双路首帧探针留在 TYN 宿主适配（读取方不在本仓），S4 新宿主
   需重新实现等价探针。
3. **宿主销毁后进程被系统缓存**：`finish()` 后日志已出现 `KRKRWGPU3 quit successfully!`
   与 `Finished main function`，`pidof` 仍返回原 pid（Android 16 缓存空进程），
   等待 pid 消失会误判未退出；复现：`am start -n org.tvp.sessiontest/.Probe --ez destroy
   true` 后观察日志与 `pidof`。脚本改为日志时钟；TJS `System.exit` 走
   `TVPExitApplication → _exit`（`Platform.cpp:14-25`）是独立路径，S1 单独追踪。

### 未执行项、残余 SDL 依赖与 S1 准入

- 未执行：S0 未运行 G2 游戏路线（数值基线用自建 640×360 场景；游戏副本身份与只读源
  已固定，G1/G2 画面与存读档在 S1/S4/S8 按矩阵回归）；未测 v7a 与 API<29 设备实机、
  真实音频输出（S6）、录制黑帧统计（既有 `flash.py` 未在本轮重跑）、TYN 宿主与混淆
  包；`:sdk:assembleRelease` 为增量 up-to-date 回归，未做 clean 重建。
- 残余 SDL 依赖：见两份清单；概括为 9 个纳入编译的 SDL 相关 TU、124 个导入
  `SDL_*` 符号、17 个原生入口组、17 个 Java 文件与 67 个 `libSDL3.so` native 声明、
  `NEEDED libSDL3.so` 与 `SDL_main` 入口、未使用的 `SDL3_ttf` 链接与 `sdl3_input.cpp`
  死文件、arm64 vcpkg `sdl3[vulkan]` feature、`sdl3_entry` 驱动的 wgpu/SDL 窗口与线程。
- S1 准入与验收：公共会话/输入协议（`cpp/environ/common`）在无 SDL 头文件环境下可
  编译，`EngineSession.h` 的 `SDL_AppResult`/`SDL_Event` 移至 SDL 适配器；拆分
  `sdl3_entry.cpp` 窗口准备/启动/单次推进/提交/销毁，保留同步重入；把 `SessionWait`、
  `OutputSnapshot` 可复用部分移入公共层；统一 Java 与原生输出选择并记录请求、有效值、
  是否绑定、实际后端、回退原因，使 `renderer_args.py` 25/25 通过（并新增绑定日志断言
  与 Java 解析单测）；A 组冷启动、参数矩阵、触摸、启动失败、模态与退出等价，回归
  `wgpu.py`、`renderer_contract`/`session_contract` 与基线指标不显著退化；失败时恢复
  旧入口与匹配 SDK。

## S1 · 2026-12-18 · 平台无关会话与输入协议

### S1a 渲染器判定统一与绑定日志（提交 1）

结论：Java 宿主与原生 `TVPSettings` 的渲染器选择规则统一，S0 记录的 9 个参数分歧
与隐藏绑定问题闭环；新增选择/绑定/回退原因日志。首次提交时尚未改变默认渲染行为
（有效选择结果与既有契约一致），只修正分歧参数与增加可观测性。

- 基线 `9b39a84`。新增 `android/sdk/java/org/tvp/krkrwgpu3/RendererArgs.java`（纯 Java，
  复刻 `TVPInitProgramArguments`/`TVPGetCommandLine`：`--` 终止、pending 折叠或补
  `yes`、`--x` 只去一横、首个 `=` 拆分、首个 `-render` 首匹配、大小写敏感、
  `software/sw` 与 `wgpu` 映射），`KRKRActivity` 改用其判定并记录一次
  `renderer requested=<v|(none)> effective=<e> bind=<bool>`（API<29 或 surface 为空仍
  不绑定）；`EngineOutput` 增 `KRWgpu` attach/revoke 日志；`Output.cpp/.h` 增
  `LastError()`（`no output surface`、`presenter create failed`、`surface open failed`）；
  `sdl3_entry.cpp` 回退日志追加原因并保留原前缀子串；`TVPSettings.cpp` 增
  `Render selection: requested=<v|(none)> effective=<e>`；更新 `renderer_args.py`
  （30 例，含空值、大小写、裸 `-render` 后接选项/`--` 等 5 例，断言原生/Java 选择、
  bind、attach/revoke、警告与回退）与 `tests/session/README.md`；新增
  `tests/session/RendererArgsTest.java`（54 组主机 JVM 断言）。
- 构建与静态检查：主机 `javac`+`java RendererArgsTest` 输出 `RendererArgsTest passed`；
  `python3 -m py_compile tests/session/renderer_args.py`、`git diff --check` 通过。
  A/B 独立目录增量重建并重新打包，新身份：A `libkrkrwgpu3.so` 32,487,656 B Build ID
  `e90bdd713ccc3dbf553ee0ef57eb08044b4a2818` SHA-256
  `41501016029d4cf53f41b397b32dfeab8bd2791552a3de4829c03e75c42c345e`；B 32,489,688 B
  Build ID `c8f6323983ff97f6b86f1ad15ebc29c346752e62` SHA-256
  `f7f8e383d457564931805638d0f1286e6fe9856387dc4319f24dfc28eac1409c`；SDL3 同 S0。
- 设备（TB375FC，Android 16，arm64，wgpu）：`renderer_args.py --isolated` A、B 均
  30/30 通过（S0 的 9 例失败与隐藏绑定改为按统一判定绑定/不绑定，Java 与原生 requested
  一致）；`wgpu.py --isolated` A、B 全过（含 `wgpu-no-output` 回退 software 与新的回退
  原因日志）；`renderer_contract`、`session_contract` A/B 退出 0，B `rust_contract`
  退出 0。未做完整基线指标重采（S1b 后统一回归）。

### S1b 公共会话/输入协议与 `sdl3_entry` 拆分（提交 2）

结论：平台无关会话/输入协议与 SDL 适配层分离完成，A/B 组功能与基线等价；S1 出口项
满足。

- 基线 `bdb4e54`。新增 `cpp/environ/common/`：`EngineResult.h`（Continue/Success/Failure）、
  `EngineEvent.h`（指针按下/移动/抬起/取消、键盘、文本、关闭、尺寸、前后台、设备
  丢失/重建；含纳秒单调时间、deviceId/pointerId、输入阶段、归一化坐标空间与自有
  文本副本）、`EngineSession.h`（中性 `StartEngine`/`HandleEngineEvent`/`TickEngine`/
  `DestroyEngine`/`RequestSessionStop`/`SessionStopping`/`CancelDialogWait`）、
  `EngineInput.h/.cpp`（原触摸状态机、单/多指点击、三指菜单、按键/文本/关闭与生命周期
  分发，经 `EngineEventHost` 回调映射游戏坐标、窗口逻辑尺寸、菜单与代际/后台状态；
  新增 PointerCancel 不发点击），并将 `SessionWait.h`、`OutputSnapshot.h` 从
  `sdl3/` 迁入 `common/`（旧文件删除，全部引用更新）。公共目录无 SDL 头文件或
  `SDL_AppResult`/`SDL_Event`/`SDL_*` 类型引用（仅诊断日志文字保留）。
- SDL 适配：`cpp/environ/sdl3/EngineSession.cpp` 只做 `SDL_Event→EngineEvent` 转换
  与转发，保持既有线程归属/队列/停止/延迟销毁/异常边界与 `KR_ENABLE_RUST` R3
  分发语义（Transfer 文本入队前已复制、Close 计数、非 owner 生命周期直通、`SDL_PumpEvents`
  取消检查）；`sdl3_entry.cpp` 拆出 `sdl3_platform.h/.cpp` 承担窗口属性/创建销毁、
  软件与 GL 初始化/回退、尺寸查询及 `PlatformView.h` 非循环函数，`sdl3_entry.cpp`
  保留启动核心、单次推进、提交决策、销毁与 `TVPDrawSceneOnce` 模态重入，全部条件
  编译与 `KR_SCENE_TIME` 计时点保留；`HandleEngineEvent` 改由公共 `DispatchEngineEvent`
  与宿主回调实现。`cpp/environ/CMakeLists.txt` 加入新源；`android_core.cpp`、
  `sdl3_dialog.cpp` 改包含公共头。
- 主机检查：`clang++ -std=c++17 -pthread -Icpp/environ tests/session/protocol_contract.cpp`
  编译运行通过（结果枚举、事件文本副本/字段、SessionWait 令牌/停止/重复完成、
  OutputSnapshot 四角/旧代际/非法尺寸/非 drawable 与布局静态断言，无 SDL 搜索路径）；
  `output_contract.cpp`（ASan/UBSan）通过；`git diff --check` 通过。新增
  `tests/session/protocol_contract.cpp` 与 `tests/session/README.md` S1b 小节。
- 构建与设备（TB375FC，Android 16，arm64，wgpu）：A/B 增量重建并重新打包/宿主，
  新身份 A `libkrkrwgpu3.so` 32,491,976 B Build ID
  `c32811d9df95cf889c3f001c6b5a81d32fa6ff03` SHA-256
  `f26159416ae8f2805d7490f9ca2ec97351e2a84581234f3c8be5f1e4dbd8b185`；B 32,493,576 B
  Build ID `c9f9d8ca6b9a6220a4dc647ce08a994e7ccdd401` SHA-256
  `3e26cf5b1b9443145db1fa0f362fa2d48e6147ec8e209c8d481a1aaac7632e9d`；SDL3 同 S0。
  A/B `renderer_contract`/`session_contract` 与 B `rust_contract` 均退出 0；
  `wgpu.py --isolated`、`renderer_args.py --isolated`（30/30）、`dialogs.py`
  （输入框确认/取消、消息框按钮、F1 子菜单）、`startup.py`（无窗口自动退出、模态中
  销毁退栈）A/B 全过；`baseline_metrics.py --isolated` A/B 全过：冷启动 am TotalTime
  281/291 ms、启动→首次呈现 1469/1470 ms；静态 CPU 2.86%/2.67%、线程 36/37、PSS
  242.99/243.43 MB；输入→新呈现 149/169 ms；60 s 动画 1819/1820 帧、>100 ms 0/0、
  P50 33.32/33.32、P95 49.94/49.86；Home 恢复 10 次 `am` 41/42.5 ms、generation 日志
  127.5/125 ms、dark 0；退出 onPause→quit 54/52 ms、quit→main 返回 4/2 ms。与 S0
  基线一致（在单机单轮波动内），A 组控制/触摸/模态/退出行为等价，未改呈现器。
- S1 遗留与下一阶段：未重跑独立 60 s 帧间隔脚本（由 metrics 动画段覆盖）、未测 v7a/
  API<29/游戏路线；`EngineInput` 的菜单/按键仍沿用 SDL 键码数值（S4 映射 Android
  键码）；公共协议只覆盖会话/输入/生命周期事件，平台 poll/wait/wake 在 S3 抽取，Rust
  会话状态/队列在 S2 迁入。S2 准入：Rust 会话所有权与事件队列（owner/代际/停止/
  嵌套深度/延迟销毁）、可替换时钟与模拟回调、乱序通知/重入/过期会话/回调失败/重复
  停止/停止中生产者/销毁期间消息测试；B 组取消 C++/Rust 双重排队，A 组保留原 C++ 会话；
  A/B 同输入序列脚本结果、事件相对顺序、退出码一致且清理恰好一次，失败切回 A。

## S2 · 2026-12-18 · Rust 会话所有权与事件队列

结论：B 组（`KR_ENABLE_RUST=ON`）的会话所有权、代际、停止、嵌套深度、事件队列与
延迟销毁迁入 Rust，C++ 不再维护第二份队列；A 组（`KR_ENABLE_RUST=OFF`）保留原
C++ 会话。主机单测、设备契约与 A/B 会话脚本结果一致，清理恰好一次，S2 出口满足。

- 基线 `d858c79`。新增 `rust/src/clock.rs`（`Clock` trait、`SystemClock` 单调纳秒、
  `ManualClock` 测试时钟）、`event.rs`（Rust 内部事件与 `KrEngineEvent` 判别值/字段
  对齐，非 UTF-8 自有字节文本副本、1 MiB 上限与指针/长度校验）、`session.rs`
  （`Session`：owner、depth、stopping/failed、`VecDeque<Event>`、queued_quits、
  wake_seq + Condvar 等待、回调不持锁调用、`finish` 先注销回调并清队列再调用
  destroy 一次、depth>0 延迟销毁、stale 拒绝）、`ffi.rs`（进程单次 claim 注册表、
  递增代际会话 id、lookup 不持锁调用、错误码与 `kr_session_*` 导出）；`lib.rs`
  保留旧 `kr_rust_version/probe/dispatch` 供 R3 对照，B 组运行路径不再调用
  `kr_rust_dispatch`。`cpp/environ/RustBridge.h` 增加独立编号的 Session ABI v2
  （`KR_SESSION_ABI_VERSION=2`、`KrEngineEvent` 88 B、`KrSessionCallbacks` 48 B，
  C++ `offsetof/sizeof` static_assert 与 Rust 测试一致）；`cpp/wgpu.cmake`/
  `cpp/rust.cmake` DEPENDS 加入新源。
- C ABI/语义：`kr_session_abi_version/create/is_owner/start/post/owner_event/tick/
  request_stop/stopping/pending_quit/quit`；结果码 0/1/2，错误码 0/-1/-2/-3/-4/-5。
  `start/owner_event/tick` 仅 owner 线程；`post/request_stop` 跨线程，`post` 返回前
  复制文本，stopping 时返回 `ERR_STOPPING`，销毁后旧 id `post→ERR_STALE`、
  `owner_event/tick→Failure`、`stopping→1`、`pending_quit→0`；create 校验版本、
  size、回调/context 非空，单进程一次 claim（失败/销毁后仍拒绝）；回调返回非 0..2
  视为 Failure；回调异常边界保持在 C++ `Guard`（EAbort/eTJSSilent 静默 Success，
  其他记录日志 Failure），不跨 FFI 展开。`cpp/environ/sdl3/EngineSession.cpp` 用
  `#ifdef KR_ENABLE_RUST` 分流：Rust 分支仅做 SDL_Event→KrEngineEvent 转换、线程归属
  查询/转发、stop/quit/pending_quit 查询；非 owner 生命周期事件仍直通
  `HandleEngineEvent`，其余入 Rust 队列；A 分支保留原 C++ `Session` 逐项行为。
- 测试与静态检查：`rust/` 下 `cargo test --features scheduler --locked` 31 项全过
  （FIFO/文本副本/Close 计数、owner_event 先排空、回调内同步 post/stop/quit 重入、
  重复 stop 幂等、停止后 post 拒绝、Failure 持久停止、非法回调码、start 早退/失败、
  depth>0 延迟销毁、销毁期间新消息 stale/无死锁、并发生产者与停止、Condvar 无丢失
  唤醒、ManualClock 注入、owner 线程判定、raw 布局/判别值）；`cargo +stable clippy
  --features scheduler --locked -- -D warnings` 通过（锁定的 1.96.0 工具链未安装
  clippy 组件，改用主机 stable 工具链检查；构建仍用 `--locked` 1.96.0）。
  `tests/render/rust_contract.cpp` 扩展设备 FFI 契约（ABI/布局、create 校验与重复
  创建、非 owner 拒绝、post 文本副本、队列先于当前事件、Close 计数递减、tick 先
  drain、回调重入 post/stop/quit 延迟销毁、失败后 stale、destroy 重入），保留旧 R3
  断言；`tests/render/README.md` 增 S2 小节。
- 构建与身份（A/B 独立目录增量重建，B 重新编译 `kr_runtime`/`kr_presenter`）：
  A `libkrkrwgpu3.so` 32,491,976 B Build ID `41a84f2451597955bbeb148a9986b11ef82f4c8e`
  SHA-256 `81cd927f385f5c8571103709ee3342a5c379c442a3dedd4a3575f051441ec7c9`；B
  32,503,736 B Build ID `39dd2bd88848b98c12c77b333c723dfb975bc3f0` SHA-256
  `4ac0741cf7ac17d492813c919ebbbdf56cc740c7f51d26c11cb0871ea0b66c20`；SDL3 同 S0。
  B 的 `.sym` 含本地 `kr_session_*`，动态符号表不导出 `kr_session_`/`kr_rust_`；
  `package-tyn.sh` 两库校验通过。
- 设备（TB375FC，Android 16，arm64，wgpu）：A/B `renderer_contract`、
  `session_contract` 退出 0；B `rust_contract` 退出 0（新会话 FFI 断言与旧 R3 纳秒
  输出正常）；A/B `wgpu.py --isolated`、`renderer_args.py --isolated`（30/30）、
  `dialogs.py`（输入/消息/子菜单）、`startup.py`（无窗口/模态退出）与
  `baseline_metrics.py --isolated` 全过。对比 A/B：
  - 冷启动 `am start -W` TotalTime / 启动→首次呈现中位数：A 298/1471 ms，
    B 304/1479 ms；静态 CPU A 2.67% / B 2.87%，PSS 242.35/242.23 MB，线程 37/37；
  - 输入→新呈现 164.7/154.8 ms；60 s 动画 1819/1820 帧、>100 ms 0/0、P50 33.32/
    33.32、P95 49.95/49.94 ms；
  - Home 恢复 10 次 `am` 41/41 ms、generation 日志 121/112.5 ms、dark 0/0；
  - 退出 onPause→quit 53/52 ms、quit→main 返回 2/2 ms、onPause→onDestroy 607/608 ms。
  脚本可见输出（触摸命中、输入框确认/取消、消息框按钮索引、子菜单一次点击、
  首次呈现日志、退出码）两组一致；A 组未改运行逻辑，数值与 S1 基线一致。
- 未执行与风险：未跑 G2 游戏与混淆宿主；v7a/API<29 未测；destroy 回调在请求 quit
  的调用线程执行（当前 SDL_AppQuit 在 owner 线程）；Condvar 等待接口尚未被主循环
  使用；未做后台停止与丢唤醒压力脚本（S3 出口）。
- S3 准入：Rust 单步决策与主循环调度（先 `SDL_AppIterate` 单步决策再独立 SDL
  变体切到 Rust 驱动循环，旧回调与主动泵互斥）；平台 poll/wait/wake 接口与 SDL
  过渡期唤醒；`TVPDrawSceneOnce`/`CancelDialogWait`/首次迭代共用决策，记录每轮
  原因/延迟/耗时/呈现/下一期限，保持两次短间隔后 500 ms 最多 9 次重试并区分无窗口
  与提交失败；通过 §3 重入、后台停止、丢唤醒压力测试，失败切回 S2 单步模式。

## S3 · 2026-12-18 · Rust 帧调度与独立驱动循环

结论：B 组默认回调模式中 Rust 帧调度器独立决定推进、呈现/保活跳过、等待、重试与
终止；独立 `KR_RUST_LOOP` 变体由 Rust 主动事件泵循环运行（无 SDL_App* 回调符号），
A 组保留原 TickEngine 行为。46 项主机 Rust 测试、主机协议/输出契约、A/B/loop 三组
真机回归与基线指标通过，S3 出口项满足。

- 基线 `2f07087`。新增 `rust/src/scheduler.rs`（`Scheduler`：`plan_enter` 按
  output_failed→terminate→presenting→background→retry 等待→GL 丢失→尺寸无效→
  advance 的优先级；`plan_present` 的 requested/surface_ready/首次/500 ms 保活；
  重试 16/16/500 ms、第 9 次失败、首失败警告、generation 变化重置；`no_window`
  不计失败、`fatal`；推进耗时与排队延迟统计、下一期限、`next_wait_ms`；可替换
  `ManualClock`/`SystemClock`）。`session.rs` 持有 `Mutex<Scheduler>` 并在 drain 记录
  排队延迟、停止时收敛等待；`ffi.rs` 导出独立编号 `KR_SCHED_ABI_VERSION=1` 的
  `kr_sched_abi_version/enter/present/note_generation/report_presented/report_retry/
  report_no_window/report_fatal/note_advance/note_wait/get_stats/next_wait_ms`
  （带 size/owner/stale/invalid 校验；`RustBridge.h` 结构偏移/sizeof 与 Rust 测试
  双向断言）。`cpp/wgpu.cmake`/`rust.cmake` 加入 `scheduler.rs` 依赖。
- C++ 接入：新增 `cpp/environ/common/PlatformPump.h`（中性 `PollEvent/WaitEvent/
  Wake/QuitPending/NowNs/InitializePump/ShutdownPump`）与 `sdl3/sdl3_pump.{h,cpp}`
  （`SDL_Event→EngineEvent` 转换、Poll、TERMINATING 过滤、`QuitPending` 与 Wake）。
  `sdl3_entry.cpp` 在 `KR_ENABLE_RUST && KR_RUST_SCHEDULER` 下按计划执行：进入决策
  （Fail/Terminate/Wait/Advance 与 request_present）、Run 计时上报、wgpu/GL/software
  呈现决策与 wgpu/GL/software/Vulkan 提交结果上报（`-2`/无窗口、0/重试、<0/致命，
  保持原日志与恢复提示）、~1 秒 `KRSched rounds= presents= retries= advance_us=
  queue_us= reason= wait_ms= next_deadline_ms=` 汇总（`advance_us` 为累计最大推进
  耗时，`queue_us` 为最大排队延迟）。`EngineSession.cpp`/`common/EngineSession.h`
  增 `HostTick()`/`HostEvent()` 供 `SDL_AppIterate`、`SDL_AppEvent`、启动首次迭代
  与 `TVPDrawSceneOnce` 共用；`CancelDialogWait` 经 `platform::QuitPending()`。
  CMake 选项 `KR_RUST_SCHEDULER`（默认 ON，`-DKR_RUST_SCHEDULER=OFF` 回退 S2 单步）
  与 `KR_RUST_LOOP`（默认 OFF，要求 Rust 调度激活；`contracts.cmake` 在该变体下跳过
  `session_contract`）。`KR_RUST_LOOP` 不定义 SDL_AppInit/Event/Iterate/Quit，以普通
  `SDL3/SDL_main.h` 导出 `SDL_main`，在 `main()` 中创建/启动 Rust 会话后循环：
  平台 Poll→事件处理、`HostTick`、按 `kr_sched_next_wait_ms`（有界）`WaitEvent`，
  停止由 `RequestSessionStop` 调 `Wake` 立即打断；旧回调与主动泵编译期互斥。
- 主会话验收修正（随阶段提交）：① `KRSched` 的 `advance_us` 从最近一轮改为累计最大
  值（避免静态轮 `Run()` 亚微秒显示 0，使推进耗时真实可观测）；② `scheduler.py`
  `start()` 捕获启动瞬间 `pidof` 非 0（进程尚未出现）并在后台停止用例等 READY 后
  再按 Home；③ loop 变体首次实测静态 CPU 100.8%：定位为 Android SDL3
  `SDL_WaitEventTimeout(1 ms)` 在 SDLThread 忙轮询；改为条件变量+有界超时等待，
  `Wake()` 立即打断，平台事件由循环每轮/超时后 Poll 收取（静态 1 ms、上限 16 ms，
  保持有界轮询，未把 500 ms 保活当时钟），修正后 loop 静态 CPU 3.36%，P95 回到
  49.94 ms；④ `renderer_args.py` 命中后端初始化后再短暂等待重读日志，避免偶发漏读
  宿主 attach Java 日志。
- 主机检查：`cargo test --features scheduler --locked --target-dir /tmp/s3-cargo` 46
  项通过（调度全策略/边界/重试序列/generation 重置/无窗口/统计/时钟，会话嵌套 tick
  与事件、drain 排队延迟、停止收敛、并发 post/stop/调度访问）；`cargo +stable clippy
  --features scheduler --locked -- -D warnings` 通过；`protocol_contract` 与
  `output_contract`（ASan/UBSan）通过；`git diff --check` 通过。`rust_contract.cpp`
  扩展 S3 契约（调度 ABI/布局、enter 优先级、present 保活边界、generation 重置、
  retry 16/16/500/9 与 first_warning、recovered、no_window、stats/next_wait、stale），
  设备 B/loop 退出 0。
- 构建与身份（Release arm64-v8a，独立目录；loop 为 `KR_RUST_LOOP=ON` 新目录）：

| 组 | `libkrkrwgpu3.so` 字节 | Build ID | SHA-256 |
| --- | ---: | --- | --- |
| A 回退基线（C++ 调度） | 32,494,856 | `ca400a94c18d63ae4a6cf71c5dfcbb99bf5bf219` | `9a8f4d4945b79da7faa6dd921dc9d0667ccab04ac63140d26fefe771c56b06a1` |
| B 回调 + Rust 调度 | 32,516,936 | `0bb748a1783ac93a2bac54804666eb9026a64517` | `2fd67cd88e659f75ece723abf2ddea8dd64c1d59ea5916f908fec701f0b5b25e` |
| B loop（Rust 驱动循环） | 32,515,128 | `a7a2fefbf95b2e7dc5c0cd17f76d769d7d07aa1d` | `347831589f5b8ebe9c55b7ebf4381d5cf2e47c972ae3a1b52fec967fd536ceb4` |

  SDL3 同 S0（`5d5d97c2…` / `79a1d818…`）。`package-tyn.sh` 三组校验通过；符号核对：
  默认 B 导出 `SDL_AppInit/Event/Iterate/Quit` 与 `SDL_main`，loop 变体仅导出
  `SDL_main` 与 `EngineOutput` JNI（无 `SDL_App*`），`kr_session_*`/`kr_sched_*` 为
  隐藏本地符号；`tests/render/contracts.cmake` 在 loop 下跳过 `session_contract`。
- 设备（TB375FC，Android 16，arm64，wgpu）：
  - 契约：A/B 默认 `renderer_contract`/`session_contract` 与 B `rust_contract` 退出 0；
    loop 变体 `renderer_contract`/`rust_contract` 退出 0；驱动/后端均为
    `Render backend initialized: wgpu`、`KR wgpu ready: Vulkan`。
  - 回归：A/B 回调与 loop 三组的 `wgpu.py --isolated`（触摸、静态 Home 三代恢复、
    纯黑、默认 wgpu、无输出回退 software）通过；`renderer_args.py` 30/30 通过；
    `dialogs.py`（输入确认/取消、消息框按钮、F1 两层菜单）与 `startup.py`（无窗口、
    模态中销毁）通过；B 回调与 loop 的 `scheduler.py` 通过（≥2 条 `KRSched` 且
    rounds/presents 增长、advance_us/next_deadline_ms 非零；Home→同进程 generation 2
    且脚本只启动一次；后台 `finish` 后 onPause/onDestroy/quit 各一次；模态启动期销毁
    退栈）。首轮偶发：B 首次 `dialogs.py` 未命中 `R2-BUTTON`，A 首次
    `renderer_args.py` 漏读 attach 日志，均在重跑/修正日志采样后稳定通过，无确定性
    产品失败。
  - `baseline_metrics.py --isolated` 对比（中位数）：

| 指标 | A（C++ 调度） | B 回调+Rust 调度 | B loop |
| --- | ---: | ---: | ---: |
| 冷启动 `am` TotalTime / 启动→首次呈现 ms | 293 / 1499 | 293 / 1471 | 293 / 1496 |
| 静态 CPU / 线程 / PSS | 2.77% / 37 / 240.23 MB | 2.77% / 37 / 240.25 MB | 3.36% / 37 / 240.47 MB |
| 输入→新呈现 Host ms（含 adb 往返） | 168.9 | 159.6 | 164.9 |
| 60 s 动画帧数 / >100 ms / P50 / P95 ms | 1822 / 0 / 33.32 / 49.85 | 1819 / 0 / 33.32 / 49.94 | 1820 / 0 / 33.32 / 49.94 |
| Home 恢复 10 次 `am` / generation 日志 ms | 46.0 / 133.0 | 44.5 / 122.5 | 43.5 / 122.5 |
| 退出 onPause→quit / quit→main 返回 ms | 45 / 3 | 47 / 3 | 48 / 3 |

  Home 恢复三组均同一 pid、`Startup script ended.` 一次、generation 2..11 各一次、
  `dark=0`；退出不等待 pid 消失（Android 16 缓存进程），均 force-stop 清理。三组
  基线在噪声内一致，A 组行为未变。
- 未执行与风险：未在设备做上传/呈现故障注入（`KR_TEST_WGPU_RETRY`/`RENDER_FAULT`
  属后续回归，重试/失败策略由 46 项 Rust 测试与 `rust_contract` 覆盖）；未跑 G2 游戏、
  混淆宿主、v7a/API<29；`KR_ENABLE_VULKAN` 实验分支未构建复测；loop 平台等待目前为
  有界条件变量等待+每轮 Poll（若 SDL3 Android `SDL_WaitEventTimeout` 后续修复可再
  评估事件阻塞等待，S4 原生宿主改用独立 poll/wait/wake）；每轮 `KRSched` 汇总为
  1 秒窗口、静态场景每秒一条日志。
- S4 准入：独立 Android 原生宿主（API 29+、arm64），复用 `OutputLayer` 子图层策略，
  UI 回调先注册、native 初始化与 Surface 任意先后；自管 JavaVM、全局引用、
  AssetManager、类加载与线程附加/脱离；宿主销毁后拒绝旧请求，Activity 引用按代际
  释放；输入框/菜单/文件选择/消息框改请求编号且确认/取消/销毁只完成一次；触摸
  单指/多指/取消、黑边、旋转与物理像素映射、返回/实体键/IME 组合文本与删除、中日文
  输入；停用旧 SDL 输入通道；C 组无 SDLActivity/SDLThread/SDL 窗口驱动即可运行完整
  脚本、弹窗并安全退出（残留 SDL 服务逐项列明，若服务仍要求 SDLActivity 先替换），
  失败回 B。

## S4 · 2026-12-18 · 独立 Android 原生宿主（C 组）

结论：新增 `KR_NATIVE_HOST` 平台变体（ANDROID_NATIVE + RUST 调度 + WGPU）与专用
测试 Activity/原生入口。C 组无 SDLActivity、SDLThread、SDL 窗口/事件/输入驱动，
`libkrkrwgpu3.so` 无 `DT_NEEDED libSDL3.so` 且无任何 `SDL_*` 动态符号，APK 仅含
`lib/arm64-v8a/libkrkrwgpu3.so`、DEX 无 `org.libsdl3.app`。真机 11 项宿主用例两轮
通过，A/B 默认组回归无影响，S4 出口满足。

- 基线 `7fb3e33`。CMake 新增 `KR_NATIVE_HOST`（要求 arm64-v8a、`KR_ENABLE_RUST=ON`、
  `KR_RUST_SCHEDULER=ON`、`KR_ENABLE_WGPU=ON`、`KR_ENABLE_VULKAN=OFF`、
  `KR_RUST_LOOP=OFF`，否则报错打印有效组合）；`KR_NATIVE_HOST` 独立 environ 源清单
  与编译定义，`contracts.cmake` 跳过 `session_contract`，`cmake_main.txt` 在原生
  变体不查找/链接 SDL3/SDL3_ttf（vcpkg manifest 清理留 S8）。`Output.h/.cpp` 仅新增
  `WakeStartupWait()` 打断启动等待。
- 原生平台（`cpp/environ/android/native/`）：
  - `native_core.cpp`：AssetManager/`GetResourceStream`、包/系统信息，替代
    `android_core.cpp`；
  - `native_pump.cpp`：实现 `PlatformPump.h` 的后端无关等待（条件变量+有界超时+跨线程
    `Wake`，无独立平台事件队列；UI 事件经 JNI 直达 Rust 队列）；
  - `native_session.cpp`：唯一引擎线程运行 Rust 会话/调度循环（`kr_session_start` →
    `HostTick` → `kr_sched_next_wait_ms` 有界 `WaitEvent` → 非 Continue 后
    `RequestSessionStop`/`kr_session_quit`；异常 `Guard`、单次销毁）；
  - `native_entry.cpp`：wgpu-only 的 `StartEngine/TickEngine/HandleEngineEvent/
    DestroyEngine`、`TVPDrawSceneOnce` 与 `PlatformView.h`/IME 接口；启动等待输出
    Surface 可早于/晚于引擎初始化且可由停止唤醒；调度接入 `kr_sched_*`（进入决策、
    推进计时、保活/请求呈现、重试 16/16/500 ms 最大 9 次、`no_window`/致命、`KRSched`
    每秒汇总）；事件经公共 `DispatchEngineEvent` 与 `EngineEventHost`；
  - `native_jni.cpp/.h`：`nativeHostAttach/Start/Destroy`、输入/按键/文本/返回/前后台/
    Surface JNI；保存 JavaVM、Activity/AssetManager 全局引用与类方法缓存；`ScopedEnv`
    每线程自取 JNIEnv、仅自行附加线程脱离；宿主代际校验拒绝旧代际调用；销毁时幂等
    停止/取消请求/释放引用，引擎线程句柄交 detached joiner 回收（UI 不等待）；
  - `native_ui.cpp`：输入框/消息框/菜单/文件选择请求表（kind 0–3、单调 `requestId`、
    确认/取消/dismiss/销毁只完成一次，迟到回调忽略），`TVPShowSimpleMessageBox/
    TVPShowSimpleInputBox/TVPInvokeMenu/TVPShowFileSelector/DirectorySelector/
    StopMenuWait/StopFileWait` 经 Java `hostShow*`/`hostCancelAll` 与
    `nativeOnUiResult` 完成；菜单保留原 `tTJSNI_MenuItem` 转换与子菜单递归。
- S4 验收阻塞与预迁移（`cpp/environ/native/`）：首次真机加载 `libSDL3.so` 即因
  SDL3 `JNI_OnLoad` 查找 `org.libsdl3.app.SDLActivity` 失败而 abort；按 S4“残留服务
  要求 SDLActivity 先替换”规则，为 C 组提供无 SDL 实现并解除对 `libSDL3.so` 的链接：
  `native_file.cpp`（POSIX 文件流/枚举/复制/删除/目录创建，保留 append/update 小于
  4 MiB 的 MemBuffer 回退与 TVP 存储名语义）、`native_thread.cpp`（std::thread/
  mutex/condition_variable/atomic 实现 tTVPThread/条件/临界区/自旋锁与线程 ID）、
  `native_utils.cpp`（`TVP_stat`、`TVPConsoleLog` 经 `__android_log_print` 标签
  `KRNative`、steady_clock 毫秒、平台名/语言/URL、屏幕查询）、`native_platform.cpp`
  （CPU 检测/核心数/RAM/`TVPExitApplication → _exit` 特例保留）、`native_audio.cpp`
  （`TVPInitDirectSound`/`TVPUninitDirectSound` no-op，`TVPCreateSoundBuffer` 记录提示
  并返回 nullptr 的静默桩，真实音频留 S6）。A/B 默认组仍用原 SDL 服务文件，行为
  未变；S5 将统一切换公共实现并补齐回归。
- 测试宿主与脚本（`tests/nativehost/`）：`host` 为独立 Debug Gradle 应用
  `org.tvp.nativehost`（无 appcompat，仅编译 `org.tvp.nativehost` 与
  `android/native/java` 的 `OutputLayer/EngineOutput`，assets=`Res/`，`NATIVE_HOST_LIBS`
  仅需 `libkrkrwgpu3.so`，禁用 release）。`NativeEngineActivity`：全屏 SurfaceView +
  隐藏 EditText；`EngineOutput.bind` 复用子图层，Surface 可延迟/任意顺序到达；
  `dispatchTouchEvent` 逐指归一化坐标 `nativePointer`；`dispatchKeyEvent` 映射
  Android keyCode→引擎沿用的 SDL scancode（F1=58、Enter=40、Esc=41、Backspace=42、
  Tab=43、Space=44、A–Z/0–9/方向/F1–F12 等），BACK 触发 Activity `finish()`（与
  SDLActivity 默认返回行为一致，原仅投 Close 不终止进程已修正）；IME
  `InputConnectionWrapper` 的 `commitText` 走 `nativeText`（UTF-8 中/日/假名/补充
  平面）、`deleteSurroundingText` 每次发 Backspace 42、`sendKeyEvent` 复用按键映射；
  `hostShow*` 在 UI 线程显示 AlertDialog/SAF 选择器、`AtomicBoolean` 单次完成并回调
  `nativeOnUiResult`；`hostCancelAll` 在停止/销毁时取消本代；测试钩子 `autoDrive
  dialogs|submenu|menu|ime|touch2`、`imeTest`、`destroy`+`destroyDelayMs`、
  `delayedSurface`/`surfaceDelayMs`。`check.py --isolated` 仅安装/使用本包私有
  fixture 与自建脚本，检查 APK DEX 无 `Lorg/libsdl3/`、APK 仅含 libkrkrwgpu3.so、
  ELF NEEDED 无 libSDL、动态符号无 `SDL_*`、运行 maps 无 libSDL；覆盖 11 项设备用例。
- 真机验收（TB375FC，Android 16，arm64，wgpu；原生变体 `S4/native` 独立目录）：
  `check.py --isolated` 连续两轮输出 `cold-start ok`、`touch-corners ok`、
  `touch-multi-cancel ok`、`dialogs ok`、`submenu ok`、`ime ok`、`hardware-f1 ok`、
  `home-resume ok`、`modal-destroy ok`、`dialog-destroy ok`、`delayed-surface ok`、
  `all native host cases passed`。覆盖：冷启动日志 `Selected Render: wgpu`/`KR wgpu
  ready: Vulkan`/`Render backend initialized: wgpu`/`KR wgpu submitted generation 1`、
  三点颜色采样、BACK 安全退出与 quit 一次；四角触摸 ±2 游戏像素、两指右键与单指
  取消不误触发点击；输入框确认/取消、消息框右按钮、F1 两层菜单（请求完成序列
  `(1,0,0),(2,0,-1),(3,1,1)` 与两次菜单）；IME `commitText("中文テスト")`、
  `setComposingText/commitText("変換")` 产生 中/文/テ/ス/ト/変/換 `onKeyPress` 且
  `deleteSurroundingText` 产生 VK_BACK 8 down/up；硬件 F1 菜单点击一次；Home→同进程
  generation 2 恢复；模态与输入框显示中销毁各取消一次并 quit 一次；Surface 延迟
  1500 ms 到达仍正常启动/呈现。原生变体设备 `renderer_contract`/`rust_contract`
  退出 0。
- 构建与身份（Release arm64-v8a，独立目录）：

| 组 | `libkrkrwgpu3.so` 字节 | Build ID | SHA-256 |
| --- | ---: | --- | --- |
| C 原生宿主（无 SDL 依赖） | 32,511,632 | `e0031effe1c8d5e50e3c8f765271f19d5908faf7` | `1d20cbee55f5de2067d9ed964b982b65b73bcfcc650ebc8f8338a032837c628b` |
| A 回退组（重建回归） | 32,494,984 | `92154fbbbfacb7b78e20006ac0f29f3e62432bc0` | `887acf7e4fff6e35e2583c766d6d96412b44d148740ed46f8c144de7f64ea6b6` |
| B 回调+调度组（重建回归） | 32,517,160 | `975dfcee42b93c5350a4480263b8fe1451f518be` | `ab0fe686c6a3242b8e36e1b9a21d05670df5d691482fa98cc831153347279260` |

  C 组 `llvm-readelf -d` NEEDED 为 `libm/libandroid/libmediandk/libEGL/libGLESv3/
  liblog/libdl/libc`（无 SDL），`llvm-nm -D` 无 `SDL_*`，导出 12 个
  `Java_org_tvp_nativehost_NativeEngineActivity_*` 与 2 个
  `Java_org_tvp_wgpu_EngineOutput_*`；APK `lib/arm64-v8a/libkrkrwgpu3.so` 单个 32,511,632 B。
  A/B 重建后 `wgpu.py --isolated`（B 另跑 `scheduler.py`）全过，行为未受 `Output.cpp`
  的 `WakeStartupWait` 增量影响。
- 未执行与风险：SAF 文件选择器只验证了请求表/接线与销毁取消路径（输入框销毁），
  未在设备上操作系统文件选择器 UI；IME 以程序调用真实 `InputConnectionWrapper`
  替代真实软键盘候选交互；三指菜单、旋转、黑边、低于 API 29、三指/黑屏之外的
  渲染异常注入、G2 完整游戏、音频（当前静默桩，视频/音频脚本不覆盖）、长稳与
  混淆宿主未测；`TVPGetCurrentLanguage`/屏幕查询为原生简化实现，S5a 统一回归；
  Java 请求表依赖 AlertDialog/WindowInspector 点击文本的测试宿主假设。
- S5 准入：按 S5a 时间与工具、S5b 线程与同步、S5c 文件与资源、S5d UI 与 JNI 逐类
  将 A/B 组与公共层切换到无 SDL 实现（复用/完善 `cpp/environ/native` 并移入公共
  目录），每子项独立提交并做 A/B 回归；S5d 清理残余 `SDL_GetAndroidJNIEnv`/SDL
  对话框/事件泵并统一 UI 请求生命周期；失败按服务切回旧实现并重建匹配宿主。

## S5 · 2026-12-18 · 公共服务逐类迁移

### S5a 时间与工具（提交 1）

结论：时间/工具/日志/CPU/显示/语言/URL 服务统一为三组共用的无 SDL 公共实现，旧
`Platform.cpp` 与 `sdl3/sdl3_utils.cpp` 出构建；A/B 导入的 SDL 符号由 124 降至 106，
C 组仍为 0；A/B/C 真机平台脚本与既有回归通过。

- 基线 `3db032b`。新增 `cpp/environ/common/{PlatformServices.h,PlatformLog.cpp,
  PlatformInfo.cpp,PlatformTime.cpp,CpuInfo.cpp}`（自 S4b `native_utils/native_platform`
  提升）；删除 `cpp/environ/Platform.cpp`、`cpp/environ/sdl3/sdl3_utils.cpp`、
  `cpp/environ/native/native_{utils.h,utils.cpp,platform.cpp}`；更新
  `native_{entry,jni,session,file,audio}.cpp` 包含与 `cpp/environ/CMakeLists.txt`
  两个源清单（A/B/C 共用公共源，各符号单一定义）。公共实现不含 SDL 头/调用。
- 行为：`TVP_stat`（POSIX stat 秒字段）、`tTVPScreen`（经 `TVPGetWindowSize` 平台
  接口，回退 1280×720）、`TVPConsoleLog`（printf 变参 + 长消息动态缓冲，UTF-8
  中/日文原样，日志标签统一 `KRKRWGPU3`）、`TVPGetPlatformName`（"Android"）、
  `TVPGetCurrentLanguage`（`persist.sys.locale`/`ro.product.locale` → xx_YY，缺省
  en_US，无 Activity 可用）、`TVPGetRoughTickCount`（steady_clock 毫秒单调）、
  CPU 检测（`/proc/cpuinfo`、`std::thread::hardware_concurrency`、系统内存/NEON 与
  原 CPU Vendor/cores/RAM/features 日志）、`TVPExitApplication → _exit` 特例与清理
  注释保留；内存查询仍由 `unix_file.cpp` 提供。`TVPOpenPatchLibUrl` 用弱钩子
  `kr_platform_open_url`：C 组在有效宿主代际经 `native_jni` 启动 `ACTION_VIEW`，
  A/B 或失败时记录 `TVPOpenPatchLibUrl: no host activity` 并返回。
- 测试与脚本：新增 `tests/session/platform.py`（`--isolated`，`--native-host` 指向
  C 组；覆盖 `System.getTickCount` 200 ms 循环与快速连续调用单调、中文/日文与
  >2048 字节长日志、CPU/平台日志字段、`System.platformName`/`processorNum`/
  `screenWidth×Height` 与单次 quit）；同步日志标签过滤：`tests/session/{wgpu.py,
  resume.py,baseline_metrics.py,renderer_args.py}`、`tests/render/baseline.py` 与
  两份 README（兼容保留 SDL/APP 过滤项）；`renderer_args.py` 在命中后端初始化后
  轮询等待 `EngineOutput attach` 证据（最多 1.5 s），消除 Java 宿主日志偶发晚到
  导致的误报。
- 真机（TB375FC，Android 16，arm64）：`platform.py --isolated` A、B 与
  `platform.py --isolated --native-host` C 均通过（两次独立启动 tick 200 ms
  示例：A 782→982/771→971、B 774→974/779→979、C 272→472/268→468；screen
  2944×1840、cpu 8；长 UTF-8 日志完整）。A/B `wgpu.py`、B `scheduler.py`、
  A `baseline_metrics.py --only exit --exit-runs 2`、A `renderer_args.py`（30/30，
  首次偶发 attach 日志晚到、加固采样后稳定）与 C `tests/nativehost/check.py`
  （11 项）全过。
- 产物身份（Release arm64 重建）：

| 组 | `libkrkrwgpu3.so` 字节 | Build ID | SHA-256 |
| --- | ---: | --- | --- |
| A | 32,495,192 | `46ca51e5b1e2e5420776f664162ddd66fe7d9097` | `224c7cbcf792568c44e657f9ebada1dd64f266c366fce7a66158655496789248` |
| B | 32,517,384 | `a58d3fa266c253ae54bc6ca71116d9c14798cde1` | `b312dc02acc678a16f5b0da4abf6a834486f9cc9040b4839683b6ac8a7b92a4e` |
| C | 32,513,936 | `a6f10cc91363044249d6909aae94b679d9e428aa` | `57155eaeeedc3cabe06fa2b1db3f78bd3ef346e14614cc49c9e595cbb160a23b` |

  C 组 NEEDED 无 libSDL、`llvm-nm -D` 无 `SDL_*`；A/B `UN` 仍依赖 SDL3（窗口/事件/
  音频/对话框等待后续子项）。
- 未执行与风险：`TVPGetCurrentLanguage` 与 URL 打开无 TJS 直接暴露，仅代码路径与
  无宿主失败日志检查，未真实打开外部浏览器；显示信息等价原为 SDL primary display
  尺寸，现取窗口逻辑尺寸（A/B 启动后均 2944×1840）；未重采基线与长稳；S5b 线程与
  同步、S5c 文件与资源、S5d UI 与 JNI 待实施。

### S5b 线程与同步（提交 2）

结论：无 SDL 线程/同步实现提升为 A/B/C 共用 `cpp/environ/common/Threads.cpp`，移除
`native_thread.cpp` 与 `sdl3/sdl3_thread.cpp`；A/B SDL 导入符号 106 → 90，C 组仍 0；
主机契约与三组真机回归通过。

- 基线 `9e09585`。迁移实现并修正并发边界：`Sleep` 通知早到丢失（循环+谓词/原子
  标记）、析构未 Resume 线程的唤醒/安全 join、StopThread 并发 join 串行化与自 join
  防护/幂等、条件等待期间临界区 owner 清除与恢复/异常安全、解锁 owner 校验、
  `tTJSUniqueLock::owns` 状态、退出回调查询列表加锁后复制调用、spinlock 初始化。
  头文件接口不变；C 组 `native_thread.cpp` 与 A/B `sdl3_thread.cpp` 删除，CMake 两
  分支统一引用 `common/Threads.cpp`。
- 主机测试：新增 `tests/session/thread_contract.cpp`（主机自包含桩；覆盖临界区同线程
  重入返回 false/跨线程互斥/UniqueLock 转移、Condition 超时/notify/等待期间释放
  临界区/owner 恢复/虚假唤醒、ThreadEvent、`tTVPThread` Resume/OnExit/WaitFor/
  StopThread/Sleep 跨线程唤醒/IsCurrentThread/析构安全、线程 ID 唯一稳定、自旋锁、
  `TVPExecThreadTask`、退出回调一次）；命令写入 `tests/session/README.md` S5b 小节。
  `clang++ -std=c++17 -pthread -fsanitize=address,undefined ... thread_contract.cpp
  common/Threads.cpp` 通过（普通构建与 `_KRKRWGPU3_ANDROID` 宏下亦过）；`protocol_contract`、
  `output_contract` 回归通过；`git diff --check` 通过。
- 构建与身份（Release arm64 重建；B `SDL_` 未定义符号 90，C 0）：

| 组 | `libkrkrwgpu3.so` 字节 | Build ID | SHA-256 |
| --- | ---: | --- | --- |
| A | 32,502,400 | `d6fa4727de2d8c74b2743fca3fbca5972b29c252` | `d78bc350b0bea4ad386e3fc695369f975773164745f690986bd9c4f144c49091` |
| B | 32,524,496 | `57b06dc9341511f973f3416c713d5756ee43bc74` | `4eb320991e7d2b8266c18832b2a677461802431dcac9c1c8658fc4eb8b570bf9` |
| C | 32,518,256 | `f03183d04aad733b7c576b569e5c587d7dbddea8` | `6154ab6897991da72c13d8e9adfd4f4dfbe1322b8387c8bad1be052603366b0b` |

- 真机（TB375FC，Android 16，arm64）：A `renderer_contract`/`session_contract` 退出 0，
  `platform.py`、`wgpu.py`、`dialogs.py`（含 submenu）、`startup.py` 通过；B
  `renderer_contract`/`session_contract`/`rust_contract` 退出 0，`platform.py`、
  `wgpu.py`、`scheduler.py`（loop/resume/background/modal）、`dialogs.py`、
  `startup.py` 通过；C `tests/nativehost/check.py` 11 项与
  `platform.py --native-host` 通过。
- 未执行与风险：未做高并发长稳/线程泄漏观测；未测 v7a/低 API；S5c 文件与资源、
  S5d UI 与 JNI 待实施。

### S5c 文件与资源（提交 3）

结论：无 SDL 文件/目录/路径实现提升为 A/B/C 共用 `cpp/environ/common/FileStream.cpp`，
移除 `native_file.cpp` 与 `sdl3/sdl3_file.cpp`；A/B SDL 导入符号 90 → 75，C 组 0；
新增 `file_contract` 设备契约三组通过，A/B/C 真机回归通过。

- 基线 `bce866d`。迁移并修正：`SetEndOfStorage` 按当前偏移 `ftruncate`（MemBuffer
  同步）、MemBuffer 回退保持 `O_APPEND` 追加、复制目录/文件源缺失返回 false、
  定义 `_FILE_OFFSET_BITS=64`（v7a 64 位偏移）、析构写回失败仅记日志不抛异常；
  其余读写/Seek/EOF/GetSize/Flush、WRITE/APPEND/UPDATE、小于 4 MiB 回退、递归
  删除/复制/枚举/小写列举/中日文路径与 TVP 存储名语义保持一致；`unix_file.cpp`
  与 APK `AAsset` 资源流（`GetResourceStream`）不变。CMake A/B/C 三组统一引用；
  `sdl3/sdl3_file.cpp`、`native/native_file.cpp` 删除。
- 测试：`tests/render/contracts.cmake` 增加 `file_contract`（`EXCLUDE_FROM_ALL`、
  `-UNDEBUG`、链接 `krkrwgpu3`）；新增 `tests/session/file_contract.cpp` 覆盖建目录、
  空/二进制文件、EOF、各 whence Seek 与边界、GetSize、SetEndOfStorage 截断、Flush、
  WRITE/APPEND/UPDATE、只读 <4 MiB MemBuffer 回退及 0/≥4 MiB 拒绝、中文/日文路径与
  `TVP_stat`、>4 GiB 稀疏文件 64 位偏移、改名/递归复制/列举（小写、跳过 `.`/`..`）/
  递归删除/默认目录/SearchPath/Unix 媒体适配；输出 `FileContract passed` 并清理临时
  目录（媒体 private-tree 分支按环境输出 skip 说明）。`tests/session/README.md` 增
  S5c 节；`tests/nativehost/README.md` 残留列表更新（文件资源已公共化）。
- 真机（TB375FC，Android 16，arm64）：`file_contract` A/B（两库）与 C（仅
  libkrkrwgpu3.so）均输出 `FileContract skip: ...` 后 `FileContract passed`、退出 0。
  排查记录：首次误推送 S5b 时期旧 `dist/libkrkrwgpu3.so`（仍编译 SDL file 实现），
  在无 SDL 初始化的 shell 可执行中调用 `SDL_GetPathInfo` 于 libSDL3 空指针崩溃；
  换用 S5c 新鲜构建库后三组通过，验证了公共 POSIX 文件实现去掉该启动依赖的必要性。
  A `wgpu.py`/`platform.py`/`dialogs.py`；B `wgpu.py`/`scheduler.py`/`startup.py`；
  C `tests/nativehost/check.py` 11 项与 `platform.py --native-host` 全过。
- 产物身份（Release arm64 重建；B `SDL_` 未定义符号 75，C 0）：

| 组 | `libkrkrwgpu3.so` 字节 | Build ID | SHA-256 |
| --- | ---: | --- | --- |
| A | 32,494,560 | `0e1bf5541e998fc9112b5c1de179577d77f938c6` | `d53a4adfb67c759fa380eb34306c1fe07f3cea080f6317aaa3317af71c05ca56` |
| B | 32,516,608 | `b03eac31f20b9e834b6f2f1beaaca0e6f2ef2753` | `4b19d67de57a18f41d7bcc8ca849122c48e6786ddb6d7a048718efc37097dcd4` |
| C | 32,518,656 | `2e60a03bcaa8da00007b4b99116577a2e6b3f7e6` | `06c419ff3c7e5a11d5f897ba6d1b2d45fd2abedca3c582763219a8b77c69a586` |

- 未执行与风险：未测 v7a 真机（仅 `-fsyntax-only` 核对 `_FILE_OFFSET_BITS=64`）；
  XP3 与真实游戏存读档未在本子项单测（沿用后续游戏回归）；主机只读回退在
  `/data/local/tmp`（shell uid 2000）下部分权限场景打印 skip；S5d UI 与 JNI 待实施。

### S5d UI 与 JNI（提交 4）

结论：UI 请求生命周期与消息框/输入框/菜单/文件选择器公共化，A/B 宿主改用自管
JavaVM/Activity 全局引用与请求编号 Java `HostUiBridge`，C 组复用同一公共请求层；
A/B 不再引用 `SDL_GetAndroidJNIEnv` 或 SDL 对话框，`sdl3_dialog.cpp` 删除；A/B SDL
导入符号 75 → 71，C 组 0；主机契约与三组真机回归通过。S5 阶段完成。

- 基线 `f92a06e`。新增 `cpp/environ/common/HostUiRequests.{h,cpp}`（全局单调
  requestId、kind 0 输入/1 消息/2 菜单/3 文件、单次完成/重复与迟到忽略、20 ms 条件
  等待、`CancelDialogWait()` 协作、`CancelAll` 清理）、`HostUi.{h,cpp}`（可替换
  `Backend` 与 `TVPShowSimpleMessageBox` 三载/`TVPShowSimpleInputBox`/`TVPInvokeMenu`
  子菜单递归/`TVPShowFileSelector`/`TVPShowDirectorySelector`/`StopMenuWait`/
  `StopFileWait` 公共实现；先清本地等待再通知后端取消）；C 组 `native_ui.cpp` 收敛
  为后端（经 `native_jni` 调 Java hostShow*/hostCancelAll，`nativeOnUiResult` 校验
  宿主代际/参数后调用公共 Complete）；A/B 新增 `cpp/environ/android/android_host_ui.
  {h,cpp}`（捕获 JavaVM/Activity 全局引用与 HostUiBridge 方法缓存、ScopedEnv 每线程
  附加/自脱离、代际失效拒绝旧请求、`AttachHost/ReleaseHost` 按代际替换释放、强
  `kr_platform_open_url` 经 ACTION_VIEW）；`android_core.cpp` 去除 SDL 头/
  `SDL_GetAndroidJNIEnv`/UI 函数，仅保留 AssetManager 资源流/平台串/`nativeRequestStop`/
  `nativeReleaseHost`；`sdl3_dialog.cpp` 删除；`EngineSession.cpp` 公共/两种路径
  `CancelDialogWait` 统一经 `platform::QuitPending()`（无直接 `SDL_PumpEvents`/
  `SDL_HasEvent` 调用）。
- Java：新增 `android/sdk/java/org/tvp/krkrwgpu3/HostUiBridge.java`（任意线程调用→
  `runOnUiThread`；请求表 `ConcurrentHashMap<Long,RequestState>` + `AtomicBoolean`
  单次完成；输入框 EditText/确认取消；消息框 AlertDialog 按原下标返回；菜单
  AlertDialog 列表含 CHECKBOX/SUBMENU(" ▸")/SEPARATOR 映射与 origins；SAF 文件/目录
  选择 `startActivityForResult` 与请求码映射、`onActivityResult` 返回 URI/取消；
  `cancelAll` 关闭全部并各完成一次；native 回调 `nativeOnUiResult(request,kind,
  code,text)`）；`KRKRActivity` 停止/销毁改 `HostUiBridge.cancelAll(this)`、转发
  `onActivityResult`、`onDestroy` 调 `nativeReleaseHost`；`KRKRCall` 类保留但 C++
  不再调用。Probe 测试宿主菜单点击兼容 `" ▸"` 后缀。
- 主机检查：`hostui_contract.cpp`（`clang++ -std=c++17 -pthread -fsanitize=address,
  undefined -Icpp/environ ... common/HostUiRequests.cpp`）输出 `HostUiContract passed`
  （唯一递增 ID/kind、单次完成、重复/迟到忽略、等待移除后迟到忽略、CancelDialogWait
  取消清理、CancelAll 唤醒清理、并发请求/complete 安全）；`protocol_contract` 回归
  通过；`git diff --check` 通过；Android-35 `javac` 语法检查 SDK/Probe 通过。
- 构建与身份（Release arm64 重建；B `SDL_` 未定义 71，C 0）：

| 组 | `libkrkrwgpu3.so` 字节 | Build ID | SHA-256 |
| --- | ---: | --- | --- |
| A | 32,515,912 | `3adbf0be5b000571d5e53fedf3cb0bf89829729a` | `d0da5d4d8afd397393f98b6f337313c945df6dded7b60d71ce795b9e3c06d186` |
| B | 32,537,928 | `aac1b2ca16dd112abf484c7f2d7c848b90eb743e` | `14ac325c8f399c12220acdddb2e0d7ea881249df4036e6a2978d6eaf255cd33a` |
| C | 32,525,400 | `33feb646f5b4f6e71a1d79ab83720070a8badc1c` | `c2882eabc7f37d06fa25a3e7d9c2266096294d9f786fb6bca09aae52afa06b49` |

  A/B `llvm-nm -D` 不再有 `SDL_GetAndroidJNIEnv`、`SDL_ShowMessageBox`、
  `SDL_ShowOpenFolderDialog`/`SDL_ShowSaveFileDialog` 等符号；C 仍完全无 `SDL_*`。
- 真机（TB375FC，Android 16，arm64）：A `renderer_contract`/`session_contract` 退出 0，
  `dialogs.py`（输入确认/取消、消息框 Right、F1 子菜单）、`startup.py`（无窗口/
  模态销毁）、`wgpu.py`、`platform.py` 通过；另验证输入框阻塞期间宿主销毁：
  `S5D-CANCELLED`/`S5D-AFTER` 各一次、`HostUiBridge finish request=1 kind=0 code=-1`
  一次、`KRKRWGPU3 quit successfully!` 一次。B `renderer_contract`/`session_contract`/
  `rust_contract` 退出 0，`dialogs.py`、`startup.py`、`wgpu.py`、`scheduler.py`
  （loop/resume/background/modal）通过。C `tests/nativehost/check.py` 11 项通过
  （首轮 delayed-surface 等待 `Selected Render` 超时，整轮重跑 11 项全过，判为测试
  日志采样瞬态）与 `platform.py --native-host` 通过。
- 未执行与风险：真实旋转（测试宿主固定横屏）、真实系统文件选择器交互、混淆宿主
  按名查找将在 S10 复验；Java SDK 改动（HostUiBridge/KRKRActivity 新 nativeReleaseHost）
  需在 S10 交接 TYN 同步；C 组音频仍为静默桩。

### S5 阶段结论

- 公共层已承载时间/工具/日志/CPU/平台、线程/同步、文件/资源与 UI 请求/菜单/对话框
  服务；A/B 仅保留 SDL 宿主自身所需窗口/GL/软件上屏/事件/音频/日志辅助（71 个导入
  SDL 符号），C 组无任何 SDL 动态依赖。
- 各子项独立提交（`9e09585`、`bce866d`、`f92a06e`、本提交），每项均有主机契约或
  设备回归；任一项可通过切回上一提交并配对该宿主二进制回退。S6 准入：独立音频输出
  （按 `iTVPSoundBuffer` 语义评估 CPAL/Oboe/AAudio/miniaudio 后选型，回调预分配缓冲、
  欠载计数、先停数据后释放设备，覆盖 BGM/语音/音效并发、暂停/恢复/跳转/结束/退出
  与延迟欠载记录）。

## 2026-12-18 · S6 独立音频输出（AAudio）

结论：A/B/C 三组音频输出统一改为 `cpp/environ/android/audio_aaudio.cpp`（无 SDL、
运行期 `dlopen("libaaudio.so")`），删除 `sdl3/sdl3_audio.cpp` 与 `native/native_audio.cpp`
静默桩；`sdl3_entry.cpp` 只保留 `SDL_INIT_VIDEO`，不再初始化 SDL 音频。三组并发
音频、暂停/恢复、跳转、自然结束、停止释放与退出真机通过，既有 wgpu/startup/dialogs/
scheduler/原生宿主 11 项回归通过。S6 阶段完成。

- 基线 `50e049d`。选型比较（完整表见 `tests/session/README.md` S6 小节）：
  CPAL（新增 Rust crates/锁文件/许可与跨语言回调所有权，不采用）、Oboe（新增 C++
  prefab/Gradle 依赖与打包维护，不采用）、miniaudio（vendored 第三方源码/许可并重复
  封装 AAudio，不采用）、AAudio（NDK API 26+ 系统库，仅包含头文件取类型/枚举，
  运行期 `dlopen`/`dlsym` 单例函数表不卸载，`libkrkrwgpu3.so` 无 `DT_NEEDED
  libaaudio.so`，可加载性保留 API<26；无第三方依赖，直接控制回调/延迟/欠载/流生命
  周期，多流由系统混音；**采用**）。
- 实现：每个 `iTVPSoundBuffer` 独立打开 OUTPUT/SHARED/`AAUDIO_FORMAT_PCM_I16` 流，
  源采样率优先、低延迟失败按 `low_latency→none→48000` 记录 `AAudio open retry`/`rate
  fallback` 并用线性重采样；1/2 声道、8/16/32 位（含浮点）经 `TVPConvertPCMTo16bits`
  转 S16；每实例预分配 `max(256 KiB, bufcount*8 KiB)` 环形缓冲，`AppendBuffer` 满则整体
  拒绝，回调仅短锁复制、音量/双声道 pan、欠载补零并统计 `_underruns`/`_underrunFrames`；
  `GetCurrentPlaySamples` 返回自 Reset 起累计已消费源帧（`_consumedStreamFrames` 与
  `_positionStreamFrames` 分离，重采样按源/流速率换算），`GetLatencySamples/Seconds`
  为 `bufferSizeInFrames+framesPerBurst`；`Stop`/`Reset` 清空队列并递增 `AAudio reset
  gen=`。暂停/恢复为回调层软件状态（`_playing` 原子标记，保持 AAudio 流 `STARTED`，
  暂停时回调输出静音不消费队列/不推进位置，恢复只置位不再调用 `requestStart`）；
  析构先置 `closing` 使回调填零并返回 `AAUDIO_CALLBACK_RESULT_STOP`，记录
  `closingObserved` 后等回调退场（上限 400 ms，超时记录 `AAudio release wait
  timeout state=<n> callbackActive=<n>`）再直接 `AAudioStream_close`，不调用
  `requestPause`/`requestStop`/`requestFlush`。稳定日志 `AAudio init/open/open
  failed/open retry/rate fallback/reset gen/error/close submitted= played= underruns=
  underrunFrames= latencyMs=/unavailable`（标签 `KRKRWGPU3`）。
- 修复过程：初版直接调用 `requestPause` 时本机流停留在 `PAUSING`（枚举 5），恢复
  `requestStart` 返回 `-885 AAUDIO_ERROR_TIMEOUT`、位置冻结，析构 `requestStop` 停留
  `STOPPING`（枚举 9）超时；改为软件暂停并让回调 STOP 关闭流后全部消失。测试脚本
  原以打开前为计时零点且短音 0.8 s/0.6 s，首帧初始化使首个 Timer 回调延后约 500 ms，
  tone3 恰在 0.5 s L1 环回绕边界采样到 0；改为三次 `play()` 后计时、音效延长到
  1.4 s/1.2 s、阶段阈值 300/700/1000/1300/1800/2050/2450/2650/2800 ms，并修正
  单分组正则匹配类型（`["true"]`/`["false"]`）。
- 构建与身份（Release arm64 重建；A/B `SDL_` 未定义符号均 53，C 0；C `DT_NEEDED`
  无 `libSDL3.so`/`libaaudio.so`；SDL3 仍为 `5d5d97c2cd8bbc07e6d447052a5cd17200e4762d58cb69090d4835cb54456159`
  / Build ID `79a1d8180a0b0db480bda250f98675ca70227efb`）：

| 组 | `libkrkrwgpu3.so` 字节 | Build ID | SHA-256 |
| --- | ---: | --- | --- |
| A | 32,526,728 | `2013a55779cd3e2e26c6c33cfafcc1f7e82eb450` | `059e7c76151f0386d029f6158bf4402ac7e0692067260b3400dd5e6f3603c860` |
| B | 32,548,920 | `b95885341ebea555af822ebee060f13a471fadb5` | `ab9020fd465d384cee51b370e38c383258462858ee6de01ac4e673acef727386` |
| C | 32,544,312 | `fbd0802e3f4a145015b3cc596cd88130d34dbeb4` | `9ccc3530b67682d23a5df07493484a551ed8a7dc11f63a6a74e8e274cb93be8e` |

  A/B 经 `script/package-tyn.sh` 重新打包，`SessionTest-A/B.apk` 与 `NativeHost-debug.apk`
  以最终库重建。新增 `tests/session/audio.py` 与 `tests/session/README.md` S6 说明、
  `tests/nativehost/README.md` 音频说明；`git diff --check` 通过。
- 真机（TB375FC，Android 16，arm64，API 36）：`python3 -B tests/session/audio.py
  --isolated`（A/B）与 `--native-host`（C）各通过。三条流打开参数：44100/1ch
  `bursts=472 bufferFrames=1418 mode=none`（自动重试降级）、48000/2ch 与 48000/1ch
  均 `bursts=256 bufferFrames=2048 mode=low_latency`；估算延迟 42.86/48.00/48.00 ms
  （min/avg/max 42.86/46.29/48.00 ms，`bufferSizeInFrames+framesPerBurst` 公式）。
  最终轮关流汇总（submitted/played/underruns/underrunFrames）：
  - A：126776/92469/0/0、67200/67200/3/640、57600/57600/6/1536，总计
    251576/217269/9/2176；位置采样 tone1/2/3 `(544ms,23997)`/`(533ms,25600)`/
    `(533ms,25600)`，暂停两采样均为 `(816ms,35992)`，恢复 `(1232ms,54366)`，
    跳转 `(1501ms,66200)→(787ms,34736)`。
  - B：126776/92131/0/0、67200/67200/2/384、57600/57600/3/768，总计
    251576/216931/5/1152；位置 `(524,23128)`/`(528,25344)`/`(517,24832)`，暂停
    `(800,35286)` 不变，恢复 `(1216,53632)`，跳转 `(1488,65627)→(783,34574)`。
  - C：126776/92001/0/0、67200/67200/2/384、57600/57600/2/512，总计
    251576/216801/4/896；位置 `(320,14118)`/`(330,15872)`/`(314,15104)`，暂停
    `(800,35286)` 不变，恢复 `(1222,53899)`，跳转 `(1494,65894)→(783,34574)`。
  三组均出现递增 `AAudio reset gen=`（打开/跳转/停止/释放），`A6-FREED`/`A6-DONE`/
  `Startup script ended.`/`KRKRWGPU3 quit successfully!` 各一次，无 `AAudio open
  failed`/`unavailable`/`error=`/`release wait timeout`/FATAL/脚本错误。回归：
  A `wgpu.py`/`startup.py`/`dialogs.py` 通过；B `wgpu.py`/`scheduler.py`（loop/resume/
  background/modal）/`dialogs.py` 通过；C `tests/nativehost/check.py` 11 项全过
  （均以最终库重建的宿主运行）。
- 未执行与风险：耳机插拔/蓝牙路由切换、音频焦点（来电/他应用抢占）、视频音画同步
  未在真机注入测量（无物理插拔/焦点注入条件，亦未做声学采集）；视频音频复用同一
  `iTVPSoundBuffer` 但未跑视频同步脚本；`GetLatencySeconds` 为缓冲+burst 估算，未用
  `AAudioStream_getTimestamp` 校准；API 26–28 未验证实际出声；未做长稳/句柄/内存
  统计；单声道 pan 仅存储不改变输出（TJS pan 经 3D no-op 路径）。AAudio 低延迟模式
  在设备上可能由系统降级（日志记录实际 mode），暂停/停止/析构未依赖异步状态跃迁。
  失败回退：切回 `50e049d` 并配对重建该提交的宿主/库（旧 SDL 音频与 C 静默桩）。
- 下阶段准入：S7 原生软件输出分离 CPU 合成与呈现，C 组 wgpu 失败回退/显式软件 D 组
  验证颜色、方向、透明、黑边、触摸、恢复与退出。

## 2026-12-18 · S7 原生软件输出

结论：CPU 图层合成与 SDL_Renderer 上屏分离，A/B/C/D 共用原生软件呈现
（`cpp/environ/android/software_output.cpp` + `TVPSoftwareRenderBackend` 内部 CPU
帧缓冲），SDL 软件路径不再调用 `SDL_CreateRenderer`/`SDL_Render*`/SDL 纹理；
新增 D 组软件专用原生宿主（`KR_NATIVE_HOST=ON + KR_ENABLE_WGPU=OFF`）与 C 组 wgpu
启动失败注入。D 组显式软件与 C 组注入回退运行同一真机脚本通过（颜色、方向、透明、
黑边、触摸、恢复、退出），A/B 软件回退、C 组原 11 项与音频回归通过；另在 API 26
arm64 模拟器用 minSdk 26 D 宿主验证普通 SurfaceView 撤销/重建同步。S7 阶段完成。

- 基线 `206928f`。改动：
  - 新增 `cpp/environ/PlatformSoftware.h`、`cpp/environ/android/software_output.cpp`、
    `android/native/java/org/tvp/wgpu/SoftwareOutput.java`；`TVPCompositor.cpp` 的
    软件后端不再调用 `TVP*TextureBackend`，窗口纹理改为内部 CPU `Texture`，
    `BeginFrame` 分配 RGBA 帧（不透明黑底），`UpdateWindowTexture` 按行复制更新区，
    `DrawWindowTexture` 最近邻缩放合成（正常窗口绘制沿用旧 SDL 颜色因子 ONE/ZERO
    的 RGB 复制语义，保留 RGB-only/alpha=0 场景；`DrawWindowTextureScreen` 保留
    目标路径并对帧缓冲/Texture 做 max(rgb) 键控合成；`ProbeSceneTexture` 支持
    Texture+Target），`EndFrame` 调用 `software::PresentFrame`；`TVPWgpuBackend`
    显式 `EndFrame() override {}`，不触发软件呈现。删除 `PlatformView.h` 的四个
    软件纹理/呈现回调与 `sdl3_platform.cpp`/`native_entry.cpp` 中对应定义。
  - 原生软件呈现：`software_output.cpp` 以 `ANativeWindow_lock` 取得实际
    `ANativeWindow_Buffer` 的 width/height/stride/format，检查 32 位
    `WINDOW_FORMAT_RGBA_8888`/`RGBX_8888` 或 `RGB_565`（四舍五入量化），全缓冲填
    不透明黑（含 stride padding），按 `min(bufW/srcW, bufH/srcH)` 居中适配，按行
    复制或最近邻缩放，再 `ANativeWindow_unlockAndPost`；`SurfaceLock` RAII 保证
    成功 lock 恰好 unlock 一次、失败 lock 不 unlock；窗口引用由
    `shared_ptr<Window>`/`ANativeWindow_acquire/release` 配对，所有 ANativeWindow
    调用在互斥区外。SDL 直接附件 `AttachNativeWindow/DetachNativeWindow`；原生
    宿主 JNI `offer/withdraw` 维护 pending/current，拒绝 `id<=lastAcceptedId` 的过期
    offer，withdraw 只摘匹配 pending，`Prepare/PresentFrame/HasDisplayedSurface`
    仅接受 `current==pending` 的活动窗口，present 成功且窗口仍活动时才更新
    `submitted`；首次成功记录
    `Software output window=<req> buffer=<actual> stride=<n> format=<n>`，锁/解锁/
    非法缓冲告警限频。`SoftwareOutput.java` 直接使用父 `SurfaceView` 的
    `SurfaceHolder`（不依赖 SurfaceControl，API<29 可用），`surfaceChanged` 换代
    offer、`surfaceDestroyed`/`detach` withdraw，不调用 `Surface.release()`。
  - A/B SDL 宿主：`InitSoftwareRenderer` 从
    `SDL_GetWindowProperties` 的 `SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER` 取
    ANativeWindow 并 `software::AttachNativeWindow`，日志
    `SWRender Backend: native`；`DestroyRenderer`/`DestroyWindow`/`FallbackToSoftware`
    配对 detach。scheduled/non-scheduled 软件分支只调用 `TVPRenderOnce`，以
    `software::LastPresentOK()` 决定 `RetryPresent("native software present")`；
    `MapFinger` 对软件同样要求 `software::HasDisplayedSurface()`；`DestroyEngine`
    按实际 renderer 关闭 wgpu/软件输出。`PlatformView.h` 删除四个纹理/呈现回调。
    A/B `SDL_` 未定义符号 53 → 42，SDL_Render*/SDL_*Texture* 符号全部消失
    （剩余为窗口/属性/GL/事件/日志与两处驱动枚举）。
  - 原生 C/D：`CMakeLists.txt` 放宽 `KR_NATIVE_HOST` 允许 `KR_ENABLE_WGPU=ON`（C）
    或 `OFF`（D）；`cpp/cmake_main.txt` 对原生源按 `KR_WGPU_ACTIVE` 条件追加
    `KR_ENABLE_WGPU=1`/`KR_WGPU_GPU_MESH=1`/presenter include（D 不编译 wgpu 宏与
    `kr_presenter`）。`native_entry.cpp` 条件编译 wgpu：`wg::Prepare(true)` 返回
    `no output surface` 时继续等待，其他初始化错误记录
    `wgpu unavailable before startup, falling back to software: <reason>`，先
    `wg::Close()` 关闭交换链/Surface 再进入软件路径；软件路径经
    `krhost::CallJavaRequestSoftwareOutput`（`native_jni.cpp` 新 method cache
    `hostRequestSoftwareOutput(J)V`）让 Activity 撤销 wgpu `OutputLayer` 后绑定
    `SoftwareOutput`，等待 `software::Prepare(true)` 并记 `KR software ready: native`；
    `TickEngine` 软件分支走 `Prepare(false)→SchedNoteGeneration→SchedPresent→
    TVPRenderOnce→LastPresentOK→SchedReportPresented`，新代记录
    `KR software submitted generation %llu` 并更新同一 `displayed` 坐标快照；
    `MapFinger` 使用按 renderer 分派的输出活动性；`DestroyEngine` 关闭两种输出。
    `native_jni.cpp` 新增 `nativeDefaultRenderer`（wgpu/software）；`RendererArgs.java`
    从 `android/sdk/java` 移入共享 `android/native/java/org/tvp/krkrwgpu3/`；
    `NativeEngineActivity` 默认参数去掉强制 `-render=wgpu`，用
    `nativeDefaultRenderer()+RendererArgs` 决定是否绑定 wgpu 子图层，父
    `SurfaceView` 固定 `PixelFormat.RGBA_8888`，新增 `hostRequestSoftwareOutput`
    并在销毁时 detach 软件/wgpu 输出。
  - API<29：`tests/render/contracts.cmake` 新增 `KR_TEST_WGPU_STARTUP_FAIL`（与
    `KR_TEST_WGPU_RETRY` 互斥），`tests/render/wgpu_startup_failure.cpp` 包装
    `krwg_surface_open` 首次返回 nullptr 并记 `KRTest` `injected wgpu startup
    failure`。`tests/nativehost/host/build.gradle` 支持 `NATIVE_HOST_MIN_SDK`
    （默认 29）。为在 API 26 模拟器加载，`cpp/environ/CMakeLists.txt` 在
    `ANDROID_PLATFORM` < 28 时加入 `cpp/environ/android/glob_compat.cpp`
    （fnmatch/readdir 最小 `glob/globfree`，解决 FFmpeg `libavformat.a img2dec.o`
    在 API<28 的 `glob` 未定义；默认 android-28 构建不含）。
  - 测试：新增 `tests/nativehost/software.py`（D 显式/ C 注入回退共用；自建 640×360
    场景含 `0x80ffffff` alpha128 子图层，断言 `Software output window=` 的
    stride/format、三色与透明叠加、按实际 buffer 的黑边、两次触摸与恢复后第三次
    触摸坐标快照、Home 恢复后新 `KR software submitted generation 2`、脚本结束一次、
    BACK 退出一次；回退模式断言 `surface open failed` 回退日志且早于
    `SoftwareOutput attach`）；`tests/session/README.md` 与
    `tests/nativehost/README.md` 增补 S7 说明与 `RendererArgs.java` 新路径。
- 修复过程：初版软件呈现直接使用 `ANativeWindow_lock` 后按截断量化 RGB_565，A/B
  的 SDL 窗口实际为 RGB_565，`wgpu-no-output` 回退红色误差 6 超 ±5，改为四舍五入
  量化后通过；CPU 窗口合成最初按 alpha 混合，会把 RGB-only（alpha=0）窗口内容
  整屏跳过，改为按旧 SDL 颜色因子复制 RGB；测试中途发现 6 位 TJS 颜色高字节为 0
  导致子图层透明，透明用例改用 `0x80ffffff`；`KR software ready: native` 偶发被
  高日志量/未清 logcat 淹没，脚本改为尽力 `logcat -c`；API 26 模拟器首次
  `ImmersiveModeConfirmation` 浮层抢占 BACK，测试前设置
  `immersive_mode_confirmations confirmed`。
- 构建与身份（Release arm64，独立构建目录；C-inject 为同一 C 配置加
  `KR_TEST_WGPU_STARTUP_FAIL=ON`；D-api26 为 `-DANDROID_PLATFORM=android-26` +
  `KR_ENABLE_WGPU=OFF`；SDL3 仍为
  `5d5d97c2cd8bbc07e6d447052a5cd17200e4762d58cb69090d4835cb54456159`
  / Build ID `79a1d8180a0b0db480bda250f98675ca70227efb`）：

| 组 | `libkrkrwgpu3.so` 字节 | Build ID | SHA-256 |
| --- | ---: | --- | --- |
| A | 32,535,560 | `ed7852b0795248e26df594d16a65608f2a02e14b` | `25abced42be4b446c5a3d6be945a33323abe1103acf049f34d3a97ca4c5789f5` |
| B | 32,557,736 | `3b72599a48aebd57142c6da6198ee0ac4e586ad2` | `056df876d6435bff79186004c1c8e93600e5e2a916f0596af16ca93a0c3aae97` |
| C | 32,556,680 | `7e5800edce1d4255ef4fd2c0b7fb8c3675e09c0c` | `8566cec3f3ed6d0ed8e24e3a45a004b0f5335a44f6a78e483d0eacc5ef5aa0e4` |
| D | 28,758,184 | `2872f616c235d2f74f7eab044186e60f08192840` | `8695723ec09d19d5f67482d2ccede9633f0d5c9dbbbb04d8f4ce306d60af6277` |
| C-inject | 32,556,920 | `20108fd023893a254f0a50fb19ad1430b56a4791` | `d0615b7e34d1daa2ff0625ea93cc29af368fcf1b4570df9f24c03ccd26676332` |
| D-api26 | 28,764,344 | `c238f02a154dcc8fa0da85312c1c93397c435b98` | `f5fdb8ff1d3d3aca930c39d34c6ed1ac16940c5bb92dd849b80c02dd60a0002c` |

  A/B `SDL_` 未定义均 42；C/C-inject/D/D-api26 为 0，`DT_NEEDED` 无
  `libSDL3.so`/`libaaudio.so`；D 两构建无 wgpu presenter/`kr_presenter` 链接且
  `build.ninja` 中 `native_entry.cpp` 无 `KR_ENABLE_WGPU` 宏。A/B 经
  `script/package-tyn.sh` 重新出包（dist SHA-256 与上表一致）；A/B/C/D/inject 宿主
  APK 以最终库重建，D-api26 以 `NATIVE_HOST_MIN_SDK=26` 重建；APK SHA-256：
  A `8773bd97a5fae0724ede67fc4c5d9a6c67a0b6199320d55bc6e44040ac516b6e`、
  B `763fc2ed520c1ba1cd0b45ed3458b327cbec6d632e4065cdd52b36f1facb7168`、
  C `3ecd6292377ed3ed1ba4e65ef20bdf85c0895a3f70b8388c23078179ca589b57`、
  D `7268a97a282746252a3df3cd5b3b4a43330b12484eb1f333803244121d636c4f`、
  C-inject `6987a6b8982631d42f20455dab8c5c85ef68ee5b4c893c425188285528b54d5`。
  `git diff --check` 通过。
- 真机（TB375FC，Android 16，arm64）：
  - D 显式软件：`software.py --isolated --explicit-software` 通过；
    `Render selection: requested=software effective=software`，无 wgpu 日志；
    `Software output window=2944x1840 buffer=2944x1840 stride=2944 format=1`；
    640×360 游戏三色、alpha128 白叠加 `(139,153,162)`、上下黑边（16:10 屏）、
    两次触摸、Home 恢复新代 `KR software submitted generation 2`、恢复后触摸
    坐标一致（80,60）、BACK 后 quit 一次。
    （API 29+ 之前一轮未经 RGBA_8888 设置时父 SurfaceView 为 `format=4` 也已
    渲染成功；设置 `PixelFormat.RGBA_8888` 后 D 真机与模拟器均为 format=1。）
  - C 注入回退：同一脚本 `--fallback-inject` 通过；日志
    `wgpu unavailable before startup, falling back to software: surface open failed`
    早于 `SoftwareOutput attach`，无 `KR wgpu ready:`。C 普通 `check.py` 11 项全过、
    `audio.py --native-host` 通过。
  - A/B 回归：`wgpu.py`（触控/静态恢复 3 代/黑帧/默认/无输出回退软件采三色）A/B
    通过；A `startup.py`/`dialogs.py`、B `scheduler.py`/`dialogs.py` 通过；
    A/B `renderer_args.py` 各 30/30 通过（A 在模拟器占用宿主机负载时首轮出现 2 例
    Java `EngineOutput attach` 日志 1.5 s 内未落盘，关闭模拟器后整轮 30/30；与
    S7 改动无关的日志采样瞬态）。设备端 `mesh_contract` 输出
    `512 software mesh comparisons passed`。
- API 26 模拟器（`system-images;android-26;google_apis;arm64-v8a` 1280×720
  SwiftShader，D-api26 宿主 install 成功 minSdk=26）：`software.py
  --isolated --explicit-software` 通过——`Software output window=1280x720
  buffer=1280x720 stride=1280 format=1`，颜色/透明/触摸，`SoftwareOutput revoke
  generation=1`（Home）→ `software offered/attach generation=2` →
  `KR software submitted generation 2`，恢复后触摸 `80,60,0`，BACK 退出一次；验证
  普通 SurfaceView 的 Surface 销毁/重建与代际切换同步。模拟器 AVD 使用后已删除。
- 未执行与风险：API 26–28 真机未验证（仅有 API 26 arm64 模拟器，SwiftShader；
  API 26 上 `C` 组未测——其 Java 侧 wgpu 子图层依赖 API 29+，`minSdk` 默认 29）；
  A/B 显式软件/恢复仅由参数矩阵与 `wgpu-no-output` 回退采样/日志覆盖，未在 SDL
  宿主做独立 Home/触摸矩阵；SDL 窗口 surface 为 RGB 565，颜色经四舍五入量化；
  旧 `tests/render/faults.cpp`（包装 SDL_CreateRenderer/SDL_RenderPresent）与
  `baseline.py` G 组未按新路径重跑；C/D/A/B 的 wgpu 运行期失败仍按既有契约
  `FailOutput`，仅启动脚本前允许回退；Live2D/Emote/真实游戏在软件输出下的遮罩、
  透明与性能未测（仅自建场景与 `mesh_contract`）；长稳/内存与跨设备像素比较未做；
  A/B `SDL_GetNumRenderDrivers/GetRenderDriver` 保留给旧对照构建，S8 清理。
  失败回退：保留 S6 提交 `206928f` 及匹配宿主/库重新构建（旧 SDL_Renderer 软件
  路径与 wgpu 宿主），不混装不同阶段库/宿主。
- 下阶段准入：S8 无 SDL 完整构建——在 project()/vcpkg 解析前决定平台，限定
  `vcpkg.json` 的 sdl3/sdl3-ttf/SDL Vulkan feature，独立原生源清单去 SDL 头/
  `SDL_main`/链接/旧 Java glue/打包规则，新检查脚本与产物说明，保留
  `script/package-tyn.sh` 旧双库身份检查；C/D 跑隔离完整游戏。

## 2026-12-18 · S8 无 SDL 完整构建

结论：原生宿主（C/D）在全新构建目录与全新 vcpkg 安装树中不再安装、编译、链接
或打包任何 SDL 组件；新增单库打包 `script/package-native.sh` 与独立无 SDL 证明
`script/check-native.py`，保留旧双库校验 `script/package-tyn.sh`。全新 C/D 构建
通过编译清单、链接映射、vcpkg 依赖树、ELF、宿主 APK/DEX 与运行期进程 maps 无
SDL 检查，并在隔离副本上跑完《猫娘乐园1》标题→新游戏→剧情→隔离存档/读档→退出；
A/B 新配置兼容构建与旧双库打包通过。S8 阶段完成。

- 基线 `d8c6bcc`。改动：
  - `vcpkg.json`：把 `sdl3`/`sdl3-ttf` 从基础依赖移入 `sdl` feature；`vulkan`
    feature 继续只声明 `sdl3[vulkan]`。`CMakeLists.txt` 在 `project()`/vcpkg 解析前
    完成平台判定：原生 `KR_NATIVE_HOST=ON` 强制 `USE_SDL3=OFF` 且
    `VCPKG_MANIFEST_FEATURES` 为空；非原生 A/B 自动追加 `sdl` feature，仅
    `KR_ENABLE_VULKAN=ON` 追加 `vulkan` feature。`KR_WGPU_ACTIVE` 不再隐式拉入
    SDL Vulkan feature（旧 53→42 符号后 A/B wgpu 只依赖 SDL3 core）。
  - `sdl3_entry.cpp`：wgpu 启动窗口只设 `SDL_WINDOW_RESIZABLE`，不再用
    `SDL_WINDOW_VULKAN`（wgpu 画面经 EngineOutput Surface，SDL 窗口仅承载
    input/lifecycle）；旧 `KR_ENABLE_VULKAN` SDL_GPU 分支保留该标志。这是切分
    vcpkg feature 后全新 A 组首测暴露的问题（无 SDL Vulkan 编译的 SDL3 创窗口
    失败导致 `window create failed` 回退软件），修复后 A 组 wgpu 与软件回退全过。
  - 清理死 SDL/旧胶水文件：删除 `cpp/environ/sdl3/sdl3_input.cpp`（未编译的
    `SDL3_ttf` 输入 UI）与 `android/sdk/java/org/tvp/krkrwgpu3/KRKRCall.java`
    （仅自身引用 `SDLActivity` 的旧 Java glue）；旧 `android/sdk` 的
    `org.libsdl3.app`/`KRKRActivity` 仅保留给 A/B 兼容包，原生宿主源集不含它们。
  - 新增 `script/package-native.sh`：仅接受 `KR_NATIVE_HOST=ON` 且
    `USE_SDL3=OFF` 的构建；只复制单一 `libkrkrwgpu3.so` 到 dist（dist 不得含
    `libSDL*`），校验 AArch64、每个 LOAD 对齐 `0x4000`/`0x10000`、40 hex Build ID、
    NEEDED 无 `libSDL*`/`libaaudio`、动态符号无 `SDL_` 定义/导入/无
    `krwg_`/`kr_rust_` 泄漏、`krkrwgpu3_register_stage` 与
    `Java_org_tvp_wgpu_SoftwareOutput_offer/withdraw` 存在、WGPU 构建含
    `EngineOutput_offer/withdraw`、Rust `.sym` 含 `kr_rust_version/probe`；生成
    单库 `runtime.md`（无本地绝对路径，声明 wgpu/software 能力、Source、Build ID、
    SHA 与 engine/Cubism Core 许可，注明 SDL3 未安装未打包）和仅含
    `libkrkrwgpu3.so` 的 `SHA256SUMS`。
  - 新增 `script/check-native.py`：`--build/--dist` 加可选 `--map/--apk/--bin`；
    屏蔽 `krkrwgpu3`/`krkrwgpu3` 合法名称后检查 CMakeCache（native/USE_SDL3=OFF/
    KR_ENABLE_VULKAN=OFF）、vcpkg_installed 目录/status/info 无 sdl 且含
    ffmpeg/freetype 等 24 个唯一包/无 sdl3 与 sdl3-ttf、compile_commands.json
    无 `/sdl3/`/旧宿主源/`_KRKRWGPU3_USE_SDL3`/`KR_ENABLE_VULKAN=1` 且包含
    native_entry/audio_aaudio/software_output、build.ninja 的 `libkrkrwgpu3.so`
    链接块无 SDL、链接映射非空且无 SDL、dist 单库 SHA/runtime 标记/ELF/符号/sym、
    APK 的 `lib/` 仅 `lib/arm64-v8a/libkrkrwgpu3.so`、classes*.dex 无
    `Lorg/libsdl3/`/`SDLActivity`/`SDLThread`/`SDLSurface`/`org.libsdl3`、assets
    非空无 SDL 名、APK 内 ELF 同样检查。旧 `script/package-tyn.sh` 未改动并继续
    校验 A/B 双库身份。
  - 测试脚本 `tests/nativehost/software.py` 增加启动后与恢复后 `run-as cat
    /proc/<pid>/maps` 断言无 `libSDL` 且含 `libkrkrwgpu3.so`。README
    （`tests/session/README.md`、`tests/nativehost/README.md`）补充 S8 构建、
    feature 拆分、打包/检查脚本与完整游戏路线说明。
- 构建与身份（全新构建目录 + 全新 vcpkg 安装树；`Release arm64-v8a API 28 NDK
  28.0.13004108`；C/D 启用 `CMAKE_EXPORT_COMPILE_COMMANDS=ON` 与
  `-Wl,-Map=...`）：

| 组 | 构建目录 | `libkrkrwgpu3.so` 字节 | Build ID | SHA-256 |
| --- | --- | ---: | --- | --- |
| A（兼容） | `S8/A` | 32,535,560 | `55101dac257f6d0c8e090078faeb7138be7fee7a` | `13218ee38ed30f16ddbe82577308d2f1e029ee7495f638448fd3f62cc10842bf` |
| B（兼容） | `S8/B` | 32,557,704 | `6b1b697878edba134b9984c9f83958ea760ef0d2` | `36aad173cc7889ff13b4bf097ff032c9d69b736dce4c6366fade69423424b524` |
| C（原生 wgpu） | `S8/C` | 32,556,680 | `35b69dbc140f417d05208388b0cadae20e4e1bbc` | `c3225b0716419384e25262f27bdbd08e3031e48c47009602eab6f82f2b107212` |
| D（原生 software） | `S8/D` | 28,758,184 | `942d33136b34a7757e6ee39b63b0ee4599f5de88` | `072460c21288d302939081730bf19fd0fdc8c21956cdf2436f46d7128ebd2fef` |

  兼容 A/B 全新构建的 `vcpkg_installed` 含 `sdl3`、`sdl3-ttf` 但 `Feature: vulkan`
  计数 0，新 dist `libSDL3.so` 2,053,272 字节 Build ID
  `c6ae4383b991cdf2c14bc5555f7273923e47581a` SHA-256
  `9b1ae950c5b90168193f474c3f53dbcf7eba7230729ae025dcdba83f34def790`；旧
  `package-tyn.sh` 校验通过，A/B `SDL_` 未定义均 42 且无 SDL_Render* 符号。
  C/D 原生构建 `vcpkg_installed` 无任何 sdl 路径/info/status 包，`compile_commands`
  分别 313/312 条且无 SDL/旧宿主源/禁止宏，`libkrkrwgpu3.map` 32,723,575 /
  24,239,074 字节无 SDL；`libkrkrwgpu3.so` NEEDED 8 项无 SDL/libaaudio，`SDL_`
  动态定义/导入 0，无 `krwg_`/`kr_rust_` 动态导出；`script/check-native.py` 对 C/D
  均输出 `PASS cmake/config`、`PASS vcpkg (24 packages, no SDL)`、
  `PASS compile_commands`、`PASS build/link inputs`、`PASS link map`、
  `PASS dist`、`PASS apk (4 dex, 2 assets entries, no SDL)` 与
  `native no-SDL checks passed`。宿主 APK SHA-256：S8/C
  `5f89c515dfd7a505bbe9fece3e5173ffbec9c2a2f3bc0bb6a94a0f2f2e44f3f5`（APK lib
  仅 `lib/arm64-v8a/libkrkrwgpu3.so`，assets 根为 `D3DEmote.tjs` 与
  `DroidSansFallback.ttf`）、S8/D
  `55940be58c62a31decb0587497c9c690ec4d22ba7b0097716f4cb573f53f6b60`；兼容
  `SessionTest-A/B.apk` 哈希 `0cd91860087616c6e0c54caaf5b43b929b3b4a7c2b44b3f3fa86d555bf0f7620`
  / `dd6c3dce4f8e41551fe0b76df05beb131e67fb68902c790297091d2642e59838`。
- 真机与模拟器验证（TB375FC，Android 16，arm64）：
  - 全新 A/B 兼容构建：`wgpu.py --isolated`（含触控、静态恢复 3 代、黑帧、默认、
    `wgpu-no-output` 软件回退）均通过；`package-tyn.sh` 通过。S8 修改未触碰 C/D
    之外的运行时代码，S7 的 A/B `startup/dialogs/scheduler/renderer_args` 回归保持
    有效。C 全新构建 `tests/nativehost/check.py --isolated` 11 项通过；D 全新构建
    `tests/nativehost/software.py --isolated --explicit-software` 通过（含 maps
    断言）。
  - 完整游戏（G2《猫娘乐园1》，仅复制 XP3/patch.tjs/plugin 到隔离 fixture，
    savedata 每组前清空，不读取原 `savedata`/`全cg存档·`）：
    * C（`S8/C/NativeHost-C.apk`）：`Render selection: requested=(none)
      effective=wgpu`、`KR wgpu ready: Vulkan`、`Render backend initialized: wgpu`、
      `KR wgpu submitted generation 1`；启动语言页显示正常，点 OK → 标题（GAME
      START/DATA LOAD/CONFIG/EXTRA/EXIT）→ GAME START 进入序章天空与
      “Pâtisserie La Soleil / Kashou”剧情对话；点击 Q.S 后隔离 savedata 生成
      `data100.bmp`(136464 B)/`datasc.ksd`(5580 B)/`datasu.ksd`(3986 B)；点击 Q.L
      并点击推进后恢复同一剧情对话；`/proc/9575/maps` 中 `libSDL` 0 行、
      `libkrkrwgpu3` 3 行；BACK 后 `KRKRWGPU3 quit successfully!` 一次，无
      ShowException/FATAL/TJS 脚本错误。
    * D（`S8/D/NativeHost-D.apk`，默认 software）：`Render selection:
      requested=(none) effective=software`、`KR software ready: native`、
      `Render backend initialized: software`、`Software output window=2944x1840
      buffer=2944x1840 stride=2944 format=1`、`KR software submitted generation 1`；
      同一路线进入语言页/标题/剧情对话，Q.S 生成隔离 `data100.bmp`(136916 B)/
      `datasc.ksd`(5576 B)/`datasu.ksd`(3950 B)，Q.L 恢复剧情，`/proc/10348/maps`
      中 `libSDL` 0 行、`libkrkrwgpu3` 3 行；BACK 正常退出且无错误日志。C/D 画面
      方向、颜色与文字内容均通过真机截图核对；未覆盖标题 DATA LOAD/CONFIG/EXTRA
      子页与更长章节。
- 未执行与风险：未生成新的原生 SDK AAR（旧 `android/sdk` AAR 继续作为 A/B 兼容
  包保留 SDL Java 胶水与双库；原生交付本次以单库 dist + 原生宿主 APK 证明，
  TYN AAR/宿主接入按计划在 S10 另行处理）；未重跑 S8 全新构建的 API 26 模拟器
  路径（S7 已验证同一 SurfaceHolder 软件路径，S8 只改构建/依赖）；未覆盖其他游戏、
  v7a、长稳/性能与所有菜单分支；遗留的旧 SDL_GPU 对照构建与 `SDL_GetNumRenderDrivers`
  仅存在于兼容配置，不影响原生无 SDL 证明；`script/check-native.py` 以
  `krkrwgpu3` 名称屏蔽避免误报，检查的是本次全新 C/D 构建与 APK（含 DEX/资产/ELF/
  链接映射/maps）。失败回退：回 `d8c6bcc` 并配对重建该提交的 A/B/C/D 宿主与库，
  不混装不同阶段宿主/运行库。
- 下阶段准入：S9 第二平台完整游戏（首选 macOS Metal），先审计 Android 专用
  CMake/JNI/资源/解码/插件条件，再补桌面窗口/输入/时钟/音频/关闭事件，用同一
  Rust 调度/渲染核心完成目录与 XP3 启动、脚本、输入、音频、缩放、后台恢复、
  存读档与退出，并列明插件/授权限制。

- 下阶段准入：S9 第二平台完整游戏（首选 macOS Metal），先审计 Android 专用
  CMake/JNI/资源/解码/插件条件，再补桌面窗口/输入/时钟/音频/关闭事件，用同一
  Rust 调度/渲染核心完成目录与 XP3 启动、脚本、输入、音频、缩放、后台恢复、
  存读档与退出，并列明插件/授权限制。

## 2026-12-19 · S9 macOS Metal 第二平台宿主

结论：新增独立 macOS arm64 宿主 `macos/`，复用同一份 Rust 会话/帧调度 ABI、
C++ TVP/TJS2/KAG 核心与 wgpu presenter 的 Metal Surface；完成目录与 XP3 启动、
鼠标/键盘、音频、窗口缩放、后台恢复、隔离存读档与游戏内退出。Apple M1 Pro
（macOS 27.2.1，1920×1080 副屏 1x；此前也在内建 Retina 2x 屏跑过标题/剧情）
上跑通 G2《猫娘乐园1》完整路线并正常退出。S9 阶段完成。

- 基线 `0ffae0b`。改动：
  - `CMakeLists.txt` 在 `APPLE AND NOT ANDROID` 时走 `macos/CMakeLists.txt` 并
    提前返回；`macos/CMakeLists.txt` 复用 `KRKRWGPU3_CORE_SRC`/`KRKRWGPU3_PLUGINS_SRC`/
    `KRKRWGPU3_TJS2_SRC` 公共源清单，排除 `krkrlive2d.cpp`、`krkrgles.cpp` 与
    `live2d/*`，用 cargo 构建 `libkr_presenter.a`（`--locked --release --features
    scheduler`），链接 Homebrew SDL3/FFmpeg/png/freetype/jpeg/libvorbis/opus/
    webp/oniguruma/plutovg/z 与 Cocoa/Metal/QuartzCore/OpenGL/AudioToolbox/
    CoreAudio/CoreVideo/CoreGraphics/ImageIO/Foundation/IOKit。
  - 公共可移植补丁：`PlatformServices.h`/`PlatformLog.cpp` 在非 Android 用枚举
    与 stderr `[KRKRWGPU3]` 输出；`PlatformInfo.cpp`/`FileStream.cpp` 为非 Apple
    `st_*tim` 提供 Apple `st_*timespec` 辅助、`TVPGetPlatformName` macOS、
    `TVPGetCurrentLanguage` 环境变量回退、资源路径处理；`unix_file.cpp` 的
    `/proc/meminfo` 打不开时返回 0；`tjsConfig.cpp` 接受 `__APPLE__`；
    `TVPPlugin.cpp`/`win32dialog.cpp` 在非 Android 使用 `Platform.h` 日志/桩。
    Android 路径均保留原分支，未改变行为。
  - `rust/presenter`：`surface.rs` 按平台选择 Android Vulkan / macOS Metal 的
    raw-window-handle（`AppKitWindowHandle` + `Metal` backend）；`gpu.rs` 新增
    `capture_layers`，C ABI 新增 `krwg_surface_capture`（测试/诊断用，把
    `last_layers` 重建到离屏 Rgba8 纹理后回读，不影响正常上屏）；`krwg.h` 同步
    声明。
  - `macos/macos_output.cpp/.h`：用 `SDL_MetalView` 实现 `krkrwgpu3::wg` 的
    Prepare/Close/Queue/Present/Texture/Target/Mesh/Read 与 `CaptureFrame`。
  - `macos/macos_platform.mm`：SDL3 Cocoa 窗口 + `SDL_Metal_CreateView`、鼠标/
    键盘/文本/缩放/最小化恢复/关闭事件翻译；`KR_MAC_AUTOMATION` 自动化
    （click/key/shot/quit/resize/minimize/restore，坐标按当前逻辑窗口换算，点击
    带 motion；shot 通过 presenter 回读保存 PNG）；平台窗口/资源/版本函数；
    同步 HostUi 后端；SDL3 音频后端重写为每缓冲区 `SDL_OpenAudioDeviceStream`
    + `SDL_GetAudioStreamQueued` 消费进度统计（队列块/processedBlocks/播放位置），
    修复旧实现 queued 永不递减导致 WaveSoundBuffer 状态卡在 play、`end.ks`
    等待 sysse 结束而退出挂起的问题。
  - `macos/macos_entry.cpp`：wgpu-only 引擎入口，沿用 `EngineEvent`/
    `EngineSession`/Rust 调度回调与错误重试，`TVPGetWindowSize` 提供逻辑/像素
    尺寸；`macos/macos_main.cpp` 用 `kr_session_*` 回调启动并循环
    `PumpSdlEvents → tick → WaitSdlEvent`，退出请求走会话停止/销毁。
  - `macos/README.md` 记录构建、运行、自动化与插件/授权限制。
  - Android 回归：公共补丁重编 A/B/C/D 四组构建均通过；用新 C 库重新打包
    `NativeHost-debug.apk` 并在真机执行 `tests/nativehost/check.py --isolated`
    全部 11 项通过（其他组设备回归因 Android 分支未变未重复）。
- 产物身份（`Release`，构建目录 `krsdl3-build/S9/macos`，Xcode 27.0/SDK 27.0，
  Rust 1.96.0，SDL 3.4.16，wgpu 31.0.1）：

| 产物 | 字节 | UUID / SHA-256 |
| --- | ---: | --- |
| `krkrwgpu3_macos` | 17,217,472 | UUID `2CCDC7F1-29E0-356D-A0D1-26050A7B754F`；SHA-256 `057522a9a7bd532133f5799dec0a3b41ed0d69adc9a3184c8d467ca0bcb65b72` |
| `cargo-presenter/release/libkr_presenter.a` | 30,514,808 | SHA-256 `91763ac88525fef8407c74e36d535b31d054d387e935a6df62eed8e4d78fcc67` |

- 验证（真机 macOS 27.2.1 / Apple M1 Pro / 1920×1080 副屏；游戏用已有隔离副本
  `/tmp/g2_mac`，不读取原存档，每轮前清空其 `savedata`）：
  - 完整游戏 G2《猫娘乐园1》：语言页 OK → 标题（GAME START/DATA LOAD/CONFIG/
    EXTRA/EXIT）→ GAME START → 序章天空 → Pâtisserie La Soleil 剧情对话
    “I turned my head to look at the empty bakery which didn't even have any
    signage yet.”；点击 Q.S 后隔离 savedata 写入 `data100.bmp`(138,122 B) 与
    `datasc.ksd`/`datasu.ksd`，Q.S 按钮高亮并显示 QUICK SAVE；Q.L 日志出现
    `停止:se:1000`/`停止:bgm:1000` 并恢复同一台词与对话 UI，随后两次点击推进到
    “There was also a large window which let lots of sunlight in.”，证明读档可继续
    推进；发送 SDL_QUIT 弹出 AskExit，点击 YES 后 `end.ks` 置黑并等待系统 SE
    结束，最终进程退出码 0，无 ShowException/Script exception/audio open failed。
    截图（presenter 回读）`final_title/pre/qs/restored/after/ask` 均正常上屏，
    尺寸 1920×1080；存档文件最终为 `data100.bmp` 138,122 B、
    `datasc.ksd` 5,656 B、`datasu.ksd` 4,256 B、`data_anchor.ksd` 80,492 B。
  - 启动形态：自制单文件 XP3（`startup.tjs` UTF-16LE BOM，窗口+图块动画）直接以
    文件参数启动，日志 `Done. (contains 1 file(s), 1 segment(s))`、
    `Loading startup script ...>startup.tjs`、`Startup script ended.`、
    `KR wgpu submitted generation 1/2`，640×360 截图正常；真实
    `/tmp/g2_mac/data.xp3` 直接启动也进入其内嵌语音页脚本流程。
  - 输入：G2 全路线鼠标点击（含 hover motion、Q.S/Q.L、AskExit YES）有效；自制
    窗口 `onKeyDown` + `KR_MAC_AUTOMATION` `key,return` 收到 scancode 40/VK_RETURN
    后正常退出（rc=0）。
  - 音频：自制 44.1 kHz 16-bit 立体声 WAV（1 秒 440 Hz）经 WaveSoundBuffer 播放，
    0.5 s 状态为 `play`，3.5 s 状态转为 `stop` 后 `System.exit(0)`，进程 rc=0；
    G2 `end.ks` 的 sysse 等待也随状态变为 stop 而正常结束。
  - 窗口缩放与后台恢复：自制 16:9 动画场景先由脚本设为 640×360，自动化
    `resize,960,540` 后重新打开 surface（`KR wgpu submitted generation 3`），
    截图尺寸 640×360→960×540；`minimize` 后调度连续打印 `reason=Background
    wait_ms=8`，`restore` 后恢复 `RequestedPresent` 与约 31 次/秒 SWRender
    upload，恢复截图颜色方向正确且动画继续。G2 启动时游戏自行全屏到 1920×1080，
    点击坐标与 `OutputSnapshot` 映射随逻辑尺寸变化保持正确。
- 未执行与风险：macOS 未编入 Live2D/Cubism（缺少已授权 arm64 Cubism Core，且
  不允许空注册冒充）与 `krkrgles`；仅支持 wgpu Metal，无 GL 回退；音频 pan 不
  施加声像、延迟查询为 0；宿主 UI 为 SDL 基础消息框/文本输入，未做原生 IME 候选
  窗；未做签名、公证、app bundle 打包；未覆盖 macOS 上其他游戏、长稳/性能、
  14 代以上运行库组合与真机外接/内建屏全部缩放组合；未在 S9 重新做 A/B/D 组的
  设备端全量回归（仅重编通过且 Android 分支未改，S8 结果保持）。失败回退：回
  `0ffae0b` 并配对重建 S8 的 A/B/C/D 库/宿主与 dist，不混装不同阶段产物；macOS
  变体独立位于 `macos/` 与根 CMake Apple 分支，可单独撤回。
- 下阶段准入：S10 交付与 TYN 后续接入——先在本仓库提交交接清单，列出加载顺序、
  库名和哈希、JNI 与混淆规则、资源、参数、代际、首帧、输入、宿主销毁、独立进程、
  存档路径与错误上报，并明确 GLES Stage V1 与 wgpu 滤镜边界；TYN 宿主、版本锁、
  打包、图形桥校验与 APK 检查工具须另行授权后再改，混淆包验收/更新/整包回滚/
  旧资产验证未完成时标记待交接，不宣称 TYN 已可用。

## 2026-12-19 · S10 交付与 TYN 交接清单

结论：本仓库侧 S10 交付完成——新增 [原生宿主交接清单](原生宿主交接清单.md)，逐项
列明加载顺序、当前库名/字节/Build ID/SHA-256、JNI 与 Java 类/回调方法签名、
线程与代际、资源资产、参数与存档路径、首帧/输出代际、输入/IME、宿主销毁、
错误上报、混淆保留规则，以及 GLES Stage V1 与 wgpu 滤镜边界。按方案，TYN 宿主、
版本锁、打包、图形桥校验与 APK 检查工具未修改；混淆包验收、更新与整包回滚、
旧版资产验证标记为待 TYN 授权后实施，不宣称 TYN 已可直接使用单库或通过验收。
S10 阶段在本仓库范围内完成并单独提交。

- 基线 `08cc865`（S9）。改动：仅新增 `docs/原生宿主交接清单.md` 并更新本记录/
  方案进度；未改运行时代码、未改 TYN、未发布。
- 交付身份核验：用 S9 源码当前重建的 A/B/C/D 库重新打包
  `S10/A-dist`/`B-dist`/`C-dist`/`D-dist`。A `libkrkrwgpu3.so` 32,535,672 B /
  Build ID `5b146e8c185904a2c6de2ee11b0645d4f284865e` / SHA-256
  `0aabeaf6f0f2e8d1eea458a038b58cff75a3d7729b82282aa53a93e6b9032bdb`；B
  32,557,832 B / `cb4a1721af03747dbb228efc9ee7cc8a0065683a` /
  `940f7fa4f184bbeb00c88f0509b3ab375430edf990dcefa0efeabcbce609629a`；C
  32,556,776 B / `96c6cbdea2b79173f38d17dc9f28b38ec61c604d` /
  `ac8e59cc2439692e6075543b779af8b9275bd39ecddecb0fcc004118fce9895a`；D
  28,758,136 B / `19b72be804a75423f2fc6c80c8caedd4a57f4ffc` /
  `620caf68c6a415eb57c6787bdb7b4f832c342c227fe9ab0b76d5c2f4cf92289f`；双库
  组 `libSDL3.so` 2,053,272 B / `c6ae4383b991cdf2c14bc5555f7273923e47581a` /
  `9b1ae950c5b90168193f474c3f53dbcf7eba7230729ae025dcdba83f34def790`。
  `script/package-tyn.sh` 对 A/B 打包校验通过；`script/package-native.sh` 对
  C/D 打包后 `script/check-native.py` 均通过（cmake/config、vcpkg 24 包无 SDL、
  compile_commands、build/link inputs、link map、dist、apk 无 SDL）。S9 的
  Android C 宿主机真机回归 `tests/nativehost/check.py --isolated` 11 项通过；
  其 APK SHA-256 `4de6a05add5d3564827cbd6bf56c11d9f824fb6668ecd432bd6857ffb531cd3b`
  （仅测试宿主）。
- 未执行与风险：TYN 未授权未改动；当前单库 JNI 导出名仍绑定测试宿主
  `org.tvp.nativehost.NativeEngineActivity`，生产宿主需要后续新增/迁移 JNI 桥，
  不得直接把测试宿主当生产类；未生成混淆包/未在 TYN 验证更新、整包回滚、旧资产
  或图形桥；未做 20 分钟长稳/多游戏/多设备。交接清单 §6 已逐项标记待交接。
- 下阶段：无（S0–S10 本仓库计划完成）；后续 TYN 接入须单独立项授权，沿用清单
  §6 的混淆包验收、更新/回滚与旧资产验证门禁，未通过不宣称 TYN 可用。

## S10 后续 · 单库发布决策与收尾计划

基于 `9ffd543` 新增[原生单库发布与运行时收尾清单](原生单库发布与运行时收尾清单.md)。
按用户决定，后续 CI/CD 停止分发双库，TYN 新宿主由用户单独接入。
当前只提交计划与索引，旧工作流仍需按清单 01 关闭双库出口。
本次核对文档链接与差异，未改运行时和工作流，未构建、真机测试或发布。

## 2026-12-19 · 收尾 01 关闭双库 CI 出口

结论：双库 CI 出口已关闭，发布入口保持关闭；未改运行时、本地兼容构建与历史 Release。

- 基线 `2f777ef`。改动：删除 `.github/workflows/tyn-runtime.yml`（原 build 调
  `script/package-tyn.sh`、上传双库 artifact，release job 用 `gh release create`
  发布 `libkrkrwgpu3.so`+`libSDL3.so`；`workflow_dispatch` 含 vulkan/rust_probe/
  publish 输入；使用 `cubism-build` 环境与 `.vcpkg-cache` 缓存）。推送前远端同一
  工作流 id `455312578` 已用 `gh workflow disable` 置为 `disabled_manually`。
- 排查：仓库仅此一个工作流，`.github/workflows/` 现为空；`.github` 下无
  `workflow_call`/`workflow_dispatch`/`upload-artifact`/`gh release`/`package-tyn`
  调用，无复用工作流；未提交缓存/构建目录（无 `.vcpkg-cache`、无
  `local.properties`）；`script/package-tyn.sh` 保留未改供本地 A/B 回归。
- 远端历史任务与资产：`gh run list` 无 queued/in_progress/waiting 运行；4 个历史
  `tyn-arm64-*` Release 与标签未修改，保留校验信息。
- 验收：可触发 CI 入口为空，无 workflow 可上传 artifact 或创建 Release；新单库
  工作流尚未上线，发布入口关闭。本次仅工作流删除与文档记录，未构建、未真机、
  未发布。
- 未覆盖：单库流水线（属 05）未在本项搭建；本地 A/B 构建与 `package-tyn.sh`
  回归未在本项重复执行。

## 2026-12-19 · 收尾 02 最终销毁在引擎线程执行

结论：完成。任意线程调用 `quit` 只请求停止并唤醒 owner；`destroy` 仅在 owner 线程、
最外层回调退出（depth 0）后恰好执行一次，非 owner 不再提前销毁或注销会话。

- 基线 `78ef3ad`。改动：`rust/src/session.rs` 的 `finish` 在非 owner 线程直接返回，
  `start`/`owner_event`/`tick` 在 `stopping` 早退路径释放锁后调用 `finish` 完成延迟
  销毁，`quit` 任意线程请求停止、清空队列并 `wake_seq`+`notify_all` 唤醒 owner；
  `rust/src/ffi.rs` 的 `kr_session_quit` 保持任意线程可调用，非 owner 不提前
  `cleanup_session`；`cpp/environ/RustBridge.h` 更新回调/`destroy`/`quit` 契约
  （ABI 版本、布局、错误码不变）；SDL `EngineSession.cpp`、Android
  `native_session.cpp`、macOS `macos_main.cpp` 的收尾调用处补 owner 线程说明（调用
  位置本就在 owner，无行为变更）。测试：Rust 新增 6 项（worker 空闲 quit 后 owner
  tick/quit 收尾、owner start/owner_event 早退收尾、嵌套回调内 worker quit 等最外层
  退出、4 并发 worker quit/stop/post 不销毁、worker quit 唤醒 `wait_change`），
  `TestCtx`/`FfiCtx` 记录创建线程与 destroy 线程并断言匹配、与 worker 不同；全局 FFI
  测试补 worker 重复 quit、post 拒绝与 owner 销毁；`tests/render/rust_contract.cpp`
  断言创建/destroy/worker 线程并用 `fork` 独立子进程覆盖 worker 空闲期重复/并发
  quit 与 owner `tick`/`quit` 两种收尾及 stale；`tests/render/README.md` 同步。
- 静态检查：`cargo test --features scheduler --locked` 52 项通过（`/tmp/s02-cargo-test`）；
  `cargo +stable clippy --features scheduler --locked -- -D warnings` 通过；
  `cargo +stable fmt --check` 仅报告既有未改文件（clock.rs/event.rs 等）的基线差异，
  本项未改无关格式；`git diff --check` 通过。
- 构建与身份（增量）：C 组 `libkrkrwgpu3.so` 32,557,192 B / Build ID
  `bfd1ae45299f3a777581ceb9a01d8f47e35fc856` / SHA-256
  `21ca90c6d74da5428fcde9ed36a25fd7675a2329e4aa0e5f1d195ae2eeecc7b8`；C
  `rust_contract` 7,481,280 B；B 组 `libkrkrwgpu3.so` 32,558,232 B / Build ID
  `508a230cbfa902a7c9b1408089d4da2700b73f22` / SHA-256
  `9b9c0e0687d060114a99a9d6614965cc0bb883d8a5e69b4cad73a5bf4117f15c`（验证 SDL
  调用方编译）。新 C 库重建测试宿主 `NativeHost-debug.apk` 18,315,622 B / SHA-256
  `e39eddc74588e44dfa9989deb953815f562230af341c55be9aafef40ea4937cd`（仅测试
  宿主，非交付 SDK）。
- 真机（TB375FC，Android 16，arm64，C 组）：`rust_contract` 退出码 0（含 fork
  子进程；创建/destroy 线程匹配、worker 非 owner、stale 拒绝）；`tests/nativehost/check.py
  --isolated` 11 项全部通过（cold-start/touch-corners/touch-multi-cancel/dialogs/
  submenu/ime/hardware-f1/home-resume/modal-destroy/dialog-destroy/delayed-surface）；
  `tests/session/audio.py --isolated --native-host` 通过（3 路 open/close、reset
  代际与无错误）。模态与后台销毁路径通过说明等待可退出且清理一次。
- 未覆盖与风险：进程强制结束不走会话清理；未在 A/B 真机宿主重跑全部用例（仅 B 组
  编译通过；Android A/B 分支未改行为）；macOS 仅调用处注释变化，`krkrwgpu3_macos`
  增量编译链接通过（17,217,472 B），未重跑完整 G2 回归。回退：撤回本项会话/契约/
  测试改动，恢复旧库与旧测试宿主 APK，不混装。

## 2026-12-19 · 收尾 03 消除检查到休眠之间的唤醒竞态

结论：完成。平台泵以 `WakeSequence()` + 带 `seenSequence` 的 `WaitEvent` 统一通知
序号与等待前复查；各主循环在取样/计划前取得序号并在等待后更新，事件在「计划后、
真正等待前」到达时不再睡满 16 ms 周期；Java 输入/窗口、surface offer/withdraw、
C++ 用户消息/定时器与 Rust 会话唤醒源全部接入，保留 16 ms 有界等待。

- 基线 `93d9f1f`。改动：
  - `cpp/environ/common/PlatformPump.h` 新增 `uint64_t WakeSequence()`；`WaitEvent`
    改为 `WaitEvent(event, timeoutMs, seenSequence)`。`native_pump.cpp`、
    `sdl3_pump.cpp`、`macos/macos_platform.mm` 同步实现：Wake/InitializePump/
    ShutdownPump 递增序号；等待前若序号已变或 timeout<=0 立即返回 0，否则条件变量
    等待序号变化或有界超时（≤16 ms）。macOS 主循环仍用有界 SDL_WaitEventTimeout，
    `Wake()` 只记录序号（不推新 SDL 事件）。
  - 循环：`native_session.cpp` `RunNativeEngine`、`EngineSession.cpp` `KR_RUST_LOOP`
    `main`、`native_entry.cpp` 两处启动等待均先取样 `seen`（首轮循环前），
    `WaitEvent(..., seen)` 返回后更新 `seen = WakeSequence()`。
  - Rust 会话 waker：`rust/src/session.rs` 增加 `WakeFn`/`Waker` 与
    `Session::set_waker`，`post` 成功、`request_stop` 首次进入 stopping、`quit`
    记录销毁请求后均在释放 state 锁后调用 waker；`finish` 销毁时清空 waker 不再
    调用。`ffi.rs` 导出 owner-only `kr_session_set_waker`（stale→`ERR_STALE`、
    非 owner→`ERR_OWNER`、null 清除、成功→`OK`），`RustBridge.h` 同步声明与契约
    （ABI/布局不变）。`native_session.cpp` 与 `EngineSession.cpp` loop 分支安装
    `SessionWake` thunk 调 `platform::Wake()`。
  - 其他唤醒源：`TVPApplication::PostUserMessage` 入队后（释放队列锁）调用
    `platform::Wake()`（定时器/图片加载等后台 C++ 用户消息）；`wgpu/Output.cpp`
    `EngineOutput_offer/withdraw` 与 `android/software_output.cpp`
    `SoftwareOutput_offer/withdraw` 在状态变化后调用 `Wake()`；`PostEngineEvent`/
    `RequestSessionStop`/`UpdateSurface` 原 Wake 保留（重复唤醒允许）。
  - 测试：Rust 新增 waker 测试（worker post/request_stop/quit 锁外调用并可重入
    查询/post、清除与销毁后不调用）；FFI 生命周期测试补 owner-only/清除/销毁后
    不触发与唤醒计数。新增 `tests/nativehost/pump_contract.cpp` 与
    `tests/render/contracts.cmake` 的 `pump_contract` 目标（真实
    `native_pump.cpp` + Rust 会话 FFI，不依赖 SDL/JNI），同步更新
    `tests/nativehost/README.md` 与 `tests/render/README.md`。
- 静态检查：`cargo test --features scheduler --locked` 54 项通过；`cargo +stable
  clippy --features scheduler --locked -- -D warnings` 通过；`git diff --check` 通过。
  `cargo +stable fmt --check` 对既有未改文件仍有基线差异，未改无关格式。
- 构建与身份（增量，Release arm64-v8a）：C `libkrkrwgpu3.so` 32,558,840 B / Build ID
  `1346f94fd6f9f6f83e9ed1f6a3361a8cea65b57b` / SHA-256
  `9f2508789dc29577523ea6449534cf1a613e076c5e0e48555a5364ebb1bb63c1`；C
  `pump_contract` 7,350,480 B、`rust_contract` 7,481,504 B；B `libkrkrwgpu3.so`
  32,558,712 B / Build ID `45915c6f4de6d5e5537584c6e8851c5312a97343` / SHA-256
  `3460e99e7d5443d03f44f762efbf02d9c84181f4f74a38f2098ec1c25a9ed9b9`；D
  `libkrkrwgpu3.so` 28,760,136 B / Build ID
  `5ea9510a35ecf14e86c488e576fc97c62035ae98` / SHA-256
  `70dd604b871ab2a80b7d63599241b68b27a53fd29cdec8dce7c21d1af5688df4`；D
  `pump_contract` 7,350,448 B；`krkrwgpu3_macos` 增量编译链接通过。C 测试宿主
  `NativeHost-debug.apk` 33,143,936 B / SHA-256
  `6ba62f80c789593b9855b2a9b61953d9d0b77719401d94658582346884b64861`（仅测试宿主，
  包含 02+03 改动）。
- 真机（TB375FC，Android 16，arm64）：
  - C `pump_contract` rc=0：`touch=0us resume=0us timer=0us stop=1us
    clamp100=16151us zero=0us stale=0us bounded25=16163us fresh30=17964us`；40 轮
    等待中唤醒延迟 min=1208 / avg=2842.7 / max=5040 us；`spurious_wakes=1`
    （过期序号立即返回，新序号仍睡有界片）；四类屏障注入（触摸 `kr_session_post`、
    恢复 EnterForeground、`platform::Wake` 定时器/用户消息、`kr_session_request_stop`
    waker）均在取样计划后注入并立即返回（不靠 200 ms 超时），停止后 tick 返回
    SUCCESS、owner quit 销毁一次。D `pump_contract` rc=0：touch/resume/timer/stop
    0/0/0/0us、clamp100=16261us、zero=1us、stale=0us、bounded25=16256us、
    fresh30=16276us，延迟 min=1232 / avg=2906.9 / max=5614 us。
  - C `rust_contract` rc=0（02 契约回归）；部署最新 C 库测试宿主后在全新安装状态
    重跑 `tests/nativehost/check.py --isolated` 11 项全过（含 home-resume、
    modal-destroy、dialog-destroy、delayed-surface）；`tests/session/audio.py
    --isolated --native-host` 通过（3 路 open/close、reset 代际、无错误）。
  - 静态 CPU 与退出：C 宿主静态场景（无 Timer）10.09 s 采样 15 ticks = **1.49%**，
    日志含 `KR wgpu ready: Vulkan`/`generation 1`/`Startup script ended.` 各一次；
    B 会话宿主新库（`SessionTest-debug.apk`）`baseline_metrics.py --isolated --only
    static,exit --static-seconds 5 --exit-runs 2`：静态 CPU **2.94%**、线程 38、
    PSS 247.90 MB；退出中位 onPause→quit **39.5 ms**、quit→main 返回 1.0 ms、
    onPause→main 返回 40.5 ms、onPause→onDestroy 649.0 ms。后台/模态等待退出见
    modal-destroy/dialog-destroy 与 A/B 既有 scheduler 路径（未重复 scheduler.py）。
- 复核补充（02）：`tests/nativehost/check.py` 仅在测试包未安装时安装 APK；02 期间
  机器上残留旧包可能复用旧库，故在 03 卸载后全新安装 C 新库 APK 重跑 11 项与
  audio.py，覆盖 02 会话与 03 等待改动。
- 未覆盖与风险：macOS 主循环仍用有界 SDL_WaitEventTimeout，未接入平台等待序号与
  waker 即时唤醒（`Wake` 只记序号；属第二平台既有行为，未在 macOS 做延迟测量）；
  A/B 真机未重跑 scheduler.py 全部用例（仅 B 编译、静态/退出测量与 C 原生路径
  完整验证）；未做长稳/多设备。回退：撤回本项改动恢复旧库/旧工具，不混装。

## 2026-12-19 · 收尾 04 AAudio 断线恢复与回调退出

结论：完成 AAudio 后端安全关闭/断线重开与调用方失败路径修复；data/error 回调共用
在途计数与流代际隔离，实时回调只报告原子状态，控制线程安全关闭旧流、至多 3 次
退避重开；回调不退出时 `Release` 有界等待后记 deferred 并保留对象（泄漏换安全）；
BGM/语音/视频在打开失败时不再空指针崩溃。蓝牙/有线切换、音频焦点与视频音画同步
无条件实测，列为未测。

- 基线 `2f8e9b3`。改动：
  - `cpp/environ/android/audio_aaudio.cpp`：`DataCallbackThunk`/`ErrorCallbackThunk`
    共用 RAII `_callbackActive` 计数并校验 `stream == _activeStream`（旧流迟到回调
    清零并返回 STOP/错误忽略，不碰队列与状态）；`OnStreamError` 仅原子置
    `_errorCode/_streamError/_needsReopen`，不在实时回调取锁、调 AAudio 或打印；
    data 回调在 closing/error 时静音返回 STOP。控制线程 `MaybeRecoverLocked()` 在
    `Play/AppendBuffer/GetRemainBuffers/IsBufferValid/GetLatencySamples/Seconds`
    触发：首次消费错误码打一次 `AAudio error=<code>`（状态断开打 `AAudio
    disconnected`），`_activeStream=null` 后有界等回调退出（`AAudio reopen deferred
    callbackActive=` 分支不关闭不重开），安全 `closeStream` 后最多 3 次重开
    （模式/采样率回退，退避 20/60 ms，日志 `AAudio reopen attempt=`/`AAudio reopen
    failed attempts=3`）；成功重开保留未消费队列、播放位置、音量/pan 与暂停状态
    （`_playing` 为真则 `requestStart`），已消费帧不重播，旧流代际回调被忽略；实际
    采样率变化且队列非空或最终失败时清队清位（`AAudio reopen rate change ...
    queue cleared`/`AAudio reopen cleared pending queue`），`IsPlaying()` 在错误/
    重开前为 false；`Play()` 在 `_reopenFailed` 后允许一次新的有界恢复。`Release`
    经幂等 `ShutdownStream()`：有界等待回调空闲后 close 一次并输出原格式 close 摘要；
    超时（data 或 error 回调在途）记录 `AAudio release timeout ... deferred`，不
    close 不 delete（对象/流故意保留防 UAF）。保留正常 `AAudio open`/`AAudio close`/
    `AAudio reset gen=` 日志与行为；`KR_TEST_AAUDIO_FAKE=1` 下可注入 fake 函数表与
    析构计数，生产宏关闭时仍走 `dlopen("libaaudio.so")+dlsym`（无 `libaaudio.so`
    NEEDED）。文件头补充路由切换/焦点/暂停/跳转/失败/关闭策略说明。
  - 调用方：`cpp/core/script/tjsNativeWaveSoundBuffer.cpp` 在无 `SoundBuffer` 时
    `StartPlay` 清标志提前返回、`Play` 保持/置 `ssStop` 不抛异常，`CreateSoundBuffer`
    仅成功时缓存格式且 `!SoundBuffer` 强制重建，`StopPlay`/`FillDSBuffer`/
    `SetSamplePosition`/`Stop`/`GetTotalTime` 补空指针/除零保护；正常路径不变。
    `cpp/core/media/movie/VideoPlayerAudio.{h,cpp}` 析构/`Destroy` 改用
    `m_soundDevice->Release()`，全部 `m_soundDevice->` 先判空，`Create` 失败清理
    swr/audio_buf 并置 `m_audioUnavailable` 避免每帧重建与日志风暴（新 `OpenStream`
    重置），`SYNC_STARTING` 延迟按 0 并照常发送启动消息，视频无音频设备时继续无声
    播放不崩溃。
  - 测试：新增 `tests/audio/aaudio_fake.{h,cpp}`（完整 fake AAudio 函数表、open/
    start 失败脚本、实际采样率/通道/格式/状态注入、回调阻塞 gate、计数/析构 hook）
    与 `tests/audio/audio_contract.cpp`（自包含日志/转换 stub，不链 krkrwgpu3/SDL）；
    `tests/render/contracts.cmake` 新增 `audio_contract` 目标（`KR_TEST_AAUDIO_FAKE=1`）；
    新增 `tests/session/audio_failure.py`（自建 200000 Hz 单声道 PCM16 坏 WAV，引擎
    RIFF 可打开但 AAudio 采样率上限拒绝；断言 open/play/stop/重试/查询 status=stop、
    位置 0、Timer 仍存活、`AAudio open failed`、退出与脚本结束各一次、无 FATAL/TJS
    错误）；`tests/nativehost/README.md` 补 `audio_contract`/`audio_failure.py` 说明。
- 版本与支持范围：SDK `minSdk 21`、原生目标 `android-28`、C 宿主 API 29+、D 宿主
  `NATIVE_HOST_MIN_SDK=26` 可至 API26；AAudio 运行期加载，API<26 缺 `libaaudio.so`
  或缺符号时保持可加载但 `TVPCreateSoundBuffer` 记录 `AAudio open failed: AAudio
  unavailable...` 并返回 nullptr（BGM/语音 `status=stop` 不崩溃、视频无声继续），
  最低出声支持仍为 Android 8.0/API 26；本项真机为 Android 16/API 36，未在 API26–28
  真机验证出声。
- 静态/编译：`git diff --check` 通过；C 构建 `krkrwgpu3/rust_contract/pump_contract/
  audio_contract`、A/B 构建 `krkrwgpu3`、D 构建 `krkrwgpu3/audio_contract`、
  `krkrwgpu3_macos` 增量编译链接均通过。身份（Release arm64-v8a，增量）：C
  `libkrkrwgpu3.so` 32,563,720 B / Build ID `18ee7c4fbab52812295222e36183c8a61d610808`
  / SHA-256 `b3f103350ae975c864a67d49f823b7f3c566a79090bd79427f00ab7a3918ba09`；C/D
  `audio_contract` 3,685,512 B；A 32,540,920 B / `bc17f6ac5b9d3de02cc115f34ffa1f69719a12a0`
  / `a7b29b844c02d27b5135ce296c5307cac99629972d17a19bb1b111ba0d4f2716`；B
  32,563,528 B / `72929088193838b11f45c83b1cedad146766347f` /
  `43c764ed1856490b52dd6e35413522308f9bed9e1ea9f6a87de4dc12a4f5b4f5`；D
  28,765,000 B / `d95b75fe7303b7cfd61e1284aea5575d42939f4a` /
  `c4a64455dad69cd8db90a40ce31b3e156ad13eb8e8ceb1edd9bd7cbbbd5e1c51`。C 新库重建
  测试宿主 `NativeHost-debug.apk` 33,144,548 B / SHA-256
  `fe9fed4fe367b92e79783a6e95c8a08e15e0f2d6e9a03551e908697282340c6f`（仅测试宿主）。
- 真机（TB375FC，Android 16，arm64）：
  - 故障注入契约（fake，C/D 均 rc=0，10 项全部 PASS）：`normal_lifecycle`、
    `error_callback_reopen_continue`、`reopen_failure_bounded_clears_queue`、
    `reopen_rate_change_clears_queue`、`reopen_preserves_pause_state`、
    `reopen_deferred_blocked_error`、`release_blocked_data_callback`、
    `release_blocked_error_callback`、`release_waits_finite_callback`、
    `open_failures_and_mismatches`（断线重开续播不重播旧帧、旧流迟到隔离、3 次有界
    重试清队、采样率变化清队、暂停跨重开、data/error 回调阻塞时 Release 超时泄漏
    不关闭不删除、有限回调 Release 关闭一次、打开失败/格式/通道不匹配）。
  - 正常与失败脚本：全新安装 04 库 APK 后 `tests/session/audio.py --isolated
    --native-host` 通过（3 路 open/close、reset 代际、无错误）；新增
    `tests/session/audio_failure.py --isolated --native-host` 通过：`statuses=['stop']`
    `aliveElapsedMs=513` `aaudioFailures=2` `openStatus=stop` `playStatus=stop`，
    无 FATAL/TJS 错误并正常退出；`tests/nativehost/check.py --isolated` 11 项全过；
    `pump_contract`/`rust_contract` rc=0。
  - 后台/恢复自建夹具（4 秒 440 Hz 音调，Timer 每 400 ms 记录）：同 pid，位置
    384→784→…→3584（自然结束回 0），状态 play→stop，`BG-PLAY`/`BG-DONE`/
    `Startup script ended.`/`KRKRWGPU3 quit successfully!` 各一次，无 `AAudio error=`/
    `AAudio open failed`。
- 未测与风险：蓝牙/有线音频设备切换（设备未连接外部音频设备，无法物理触发路由
  切换；仅 fake 断线与状态断开覆盖）；音频焦点抢占/恢复（引擎不管理平台音频焦点，
  测试宿主无 AudioManager 焦点控制，系统默认行为未测，宿主/TJS 以 Pause/Play 控制）；
  视频音画同步与视频音频真实播放（VideoPlayerAudio 仅静态修复+编译通过，无设备视频
  夹具，S6 亦未做设备验证）；API26–28 真机出声、长稳/跨设备/进程强制结束未覆盖。
  回退：撤回本项各源/测试/脚本改动并重建 A/B/C/D 库与测试宿主，不混装。

## 2026-12-19 · 收尾 05 建立原生单库 CI/CD

结论：建立仅手动触发的原生单库工作流；首轮以 `publish=false` 只构建/校验 C/D 并
检查实际 artifact，正式发布保留显式 `publish=true`、新标签与 `release` 环境门禁，
本轮不触发发布。

- 基线 `60c9f0c`。改动：
  - 新增 `.github/workflows/native-runtime.yml`：仅 `workflow_dispatch`（输入
    `publish` 默认 false，仅授权发布时使用）；`verify-c` 在 ubuntu-24.04 干净
    `build-c` 配置 `KR_NATIVE_HOST=ON/KR_ENABLE_RUST=ON/KR_ENABLE_WGPU=ON/
    KR_ENABLE_VULKAN=OFF/KR_RUST_SCHEDULER=ON/KR_RUST_LOOP=OFF`、Release、arm64-v8a、
    android-28、`CMAKE_EXPORT_COMPILE_COMMANDS=ON`、链接 map、contracts.cmake，
    核对 cache 实际 `USE_SDL3=OFF` 等，构建 `krkrwgpu3 rust_contract pump_contract
    audio_contract`，`package-native.sh` 出 `dist-c`，用同一库构建隔离
    `NativeHost-debug.apk`，运行 `check-native.py --apk --map --expect-wgpu on` 与
    负向拒绝自测，上传 artifact `native-arm64-single`（仅 `libkrkrwgpu3.so`、
    `SHA256SUMS`、`runtime.md`）；`redownload-verify` 在新 job 下载 artifact 并按
    精确三项文件/单行校验/SHA-256/`check-native.py --dist-only` 复核；
    `verify-d` 干净 `build-d` 配置 `KR_ENABLE_WGPU=OFF` 只构建校验 D 组且不上传/
    不进入发布；`publish` 仅在 `inputs.publish==true && main` 且 `needs: [verify-c,
    redownload-verify, verify-d]` 后执行（`contents: write`、`environment: release`，
    下载后再次白名单+dist-only 复核，拒绝覆盖已存在 tag/Release，新标签
    `native-arm64-<sha7>-<run>`，资产为白名单三项，不禁用/修改历史 Release）。
    锁定 NDK 28.0.13004108、CMake 3.31.1、vcpkg `a1cae005...`、Rust 1.96.0
    （rust-toolchain.toml）、Cubism 私有库固定提交 `6059fb5c...` + `sha256sum -c
    SHA256SUMS`（`cubism-build` 环境 `CUBISM_DEPLOY_KEY`，不缓存/不上传私库）；
    C/D vcpkg 二进制缓存目录与 key 分离（`.vcpkg-cache-c`/`.vcpkg-cache-d`）；actions
    按既有 pinned SHA。
  - `script/package-native.sh`：dist 打包前拒绝非白名单条目/符号链接，打包后复核
    恰好 `libkrkrwgpu3.so`、`SHA256SUMS`、`runtime.md` 三个普通文件；runtime.md 新增
    `Platform:`、`Minimum:`（C API29+ wgpu / D API26+ 软件验证 / AAudio API26+）、
    `Host constraints:`（仅加载 libkrkrwgpu3.so、org.tvp.wgpu EngineOutput/
    SoftwareOutput 与当前 org.tvp.nativehost.NativeEngineActivity JNI 桥、生产 TYN
    桥未包含）、`Fallback:`（wgpu 默认、启动失败回退原生软件、无 GLES/GL/Vulkan/SDL
    回退；D 仅软件）等字段。
  - `script/check-native.py`：配置校验强制 `ANDROID_ABI=arm64-v8a`、
    `KR_NATIVE_HOST=ON`、`USE_SDL3=OFF`、`KR_ENABLE_VULKAN=OFF`、
    `KR_ENABLE_RUST=ON`、`KR_RUST_SCHEDULER=ON`、Release，新增
    `--expect-wgpu {on,off,any}`（默认 any，`--dist-only` 默认 on）；dist 精确三项
    普通文件（拒绝符号链接/额外项）、`SHA256SUMS` 恰好一行仅 `libkrkrwgpu3.so`、
    runtime.md 全 marker 无本地路径；新增 `--dist-only --dist` 供下载后/发布前无
    构建树复核。
  - 新增 `script/test-native-guards.sh`：正向（build+dist 与 dist-only）通过后对
    dist 临时副本注入 7 类篡改并断言 `check-native.py` 拒绝：extra-file、
    old-sdl-library、wrong-hash、checksum-extra-entry、wrong-abi（非 AArch64 ELF +
    重写合法哈希）、missing-runtime-marker、symlink。`tests/nativehost/README.md`
    补 CI 单库流水线/负向自测说明。
- 本地验证（S8 C/D 构建目录 + 04 测试宿主 APK，非干净目录）：
  - `bash script/package-native.sh C /tmp/kr05-dist-c`（Build ID `18ee7c4f...`）、D
    `/tmp/kr05-dist-d`（`d95b75fe...`）成功；`check-native.py --build C --dist
    /tmp/kr05-dist-c --apk NativeHost-debug.apk --map C/libkrkrwgpu3.map
    --expect-wgpu on` 全 PASS（cmake/config、vcpkg 24 包无 SDL、compile_commands
    318 项、build/link、link map 32,728,551 B、dist、apk 4 dex/2 assets、无 SDL）；
    D `--expect-wgpu off` 全 PASS（compile_commands 317 项、map 24,242,881 B）；
    `--dist-only` C PASS。
  - `bash script/test-native-guards.sh C /tmp/kr05-dist-c --apk ... --map ...
    --expect-wgpu on` 通过，打印 `REJECTED` 7 类与 `native package guard checks
    passed`；Ruby YAML 解析 `yaml ok`；`.github/workflows/native-runtime.yml` 无
    `package-tyn`/`libSDL3.so`/`tyn-runtime`/旧实验输入引用。
  - `git diff --check` 通过。
- 远端首轮运行与 artifact 身份：`git push origin main` 后在 `main`（提交
  `58efa911f46f17708f08c62b2859ab8c81d12e87`）以 `gh workflow run
  native-runtime.yml --ref main -f publish=false` 触发 verify-only 运行
  **50364445286**（<https://github.com/SIRENA-Core/krkrwgpu3-android/actions/runs/50364445286>）：
  `verify-c` success、`verify-d` success、`redownload-verify` success、`publish`
  skipped（publish=false，未授权未触发）。`gh run download 50364445286 -n
  native-arm64-single` 实际 artifact 恰好三文件：`libkrkrwgpu3.so` 32,562,176 B /
  Build ID `411f324afbdf9f64231963d5874ace413581a54b` / SHA-256
  `142267f2269c4b3728d558558dd5ac2cbb4e052e38de975623ce3c27825178d3`、
  `SHA256SUMS` 81 B（单行仅 `libkrkrwgpu3.so`）、`runtime.md` 1,577 B（`Source:
  58efa911...`、`Platform:`/`Minimum:`/`Host constraints:`/`Fallback:` 等字段）；
  下载到本地后用 `check-native.py --dist-only --expect-wgpu on` 再次 PASS
  （Build ID/NEEDED 8/白名单/SHA/runtime 标记）。`gh release list` 无新 Release
  （历史 `tyn-arm64-*` 保持不动），`gh workflow list --all` 仅新
  `Native single-library runtime` active（旧双库工作流无入口）。C 组干净构建
  可复现、D 组未上传/未进发布目录、负向自测与 publish 门禁（needs 全部验证 +
  下载后再次校验）均在 CI 生效。
- 未测/风险：正式 `publish=true` 未授权未执行（`environment: release` 审批与
  新标签创建路径仅静态审查，未实际触发）；CI 未在 runner 运行设备契约/真机测试
  （仅构建 `rust_contract/pump_contract/audio_contract` 与 CD 静态/APK 检查）；
  runner 首次执行已证明 SDK 许可/JDK17/Gradle/Rust/vcpkg 可用，但缓存的首次冷
  启动耗时未单独统计；D 组仅静态/链接验证，设备验证见 06。

## 2026-12-19 · 收尾 07 校准项目说明

结论：README、AGENTS 与根 CMake 注释已按当前路线校准（原生 C 单库首选、旧 A/B
双库仅本地/历史资产、D 仅验证、macOS 第二平台宿主），旧 `tyn-runtime.yml`/双库
发布指引与“Rust 默认关闭/仅实验”等过时说法已移除；文档链接与命令核对通过。

- 基线 `58efa91`。改动：`README.md` 重写交付路线/组合表、TYN 接入与
  `native-runtime.yml` 验证/发布门禁说明、C/D 干净构建与 `package-native.sh`/
  `check-native.py`/`test-native-guards.sh` 示例（参数与工作流一致）、工具链/
  Cubism 许可、旧 A/B legacy SDK 与 `package-tyn.sh` 说明、渲染/GLES Stage V1/
  `-vkfilter=cas`/AAudio 边界、Rust 与契约测试入口（rust_contract/pump_contract/
  audio_contract 等）、macOS Metal 宿主章节及限制交接（JNI 测试宿主、混淆、发布
  授权）；`AGENTS.md` 仅更新仓库边界交付路线与发布/交付段（保留其余规范）；
  `CMakeLists.txt` 仅更新 KR_NATIVE_HOST 与 16KB 对齐过时注释，未改逻辑/默认值。
- 自查：README 40 个、AGENTS 7 个相对链接全部存在；`git diff --check` 通过；
  文档命令与 `.github/workflows/native-runtime.yml`、`script/package-native.sh`、
  `script/check-native.py`、`tests/nativehost/README.md`、`macos/README.md` 一致。
- 验收复跑：在独立干净 clone（`git clone` 到
  `/Volumes/HUAWEI-M2LITE/app/krsdl3-build/S12/readme-clone`，HEAD `ad262d5`，
  `CUBISM_CORE_ROOT` 指向本机已授权副本）按 README 原样执行 C 组 configure
  （Release/arm64-v8a/android-28/flag 与工作流一致）、`cmake --build build-c
  --target krkrwgpu3 rust_contract pump_contract audio_contract`、`package-native.sh
  build-c dist-c`、同库构建 `NativeHost-debug.apk`、`check-native.py --build
  build-c --dist dist-c --apk ... --map build-c/libkrkrwgpu3.map --expect-wgpu on`
  与 `test-native-guards.sh` 全部通过：dist `libkrkrwgpu3.so` 32,564,072 B / Build ID
  `a47faab4c4e1adcee5a801bf2a36752b76411131` / SHA-256
  `6ca4681ac0e84418879e22a376f6754659b55c714e33e67c686bd92f9284ca39`；checker
  PASS cmake/config（USE_SDL3=OFF、wgpu ON、rust ON）、vcpkg 24 包无 SDL、
  compile_commands 318 项、build/link 1 块、link map 32,729,031 B、dist（8 NEEDED、
  SHA/runtime 标记）、apk（4 dex/2 assets）与 `--dist-only` 复核；guards 拒绝
  extra-file/old-sdl-library/wrong-hash/checksum-extra-entry/wrong-abi/
  missing-runtime-marker/symlink 7 类并打印 `native package guard checks passed`。
  另注：无 `.git` 的 `git archive` 快照执行 `package-native.sh` 会因无法解析 git
  HEAD 失败（`error: cannot resolve git HEAD`），应使用带 `.git` 的 clone/工作区
  （CI checkout 满足）。
- 未覆盖/后续关注：`cpp/cmake_main.txt` 少量历史注释与 `tests/render/README.md`
  旧 A/B 口径未逐条改写（不影响当前单库/双库区分）；CMake option help 文本与
  SDK Gradle 的 wgpu 参数后续可一并校准；README C 组命令未重复执行 legacy A/B
  Gradle AAR 与 macOS 构建（macOS 构建在 09/既有 S9 覆盖）。

## 2026-12-19 · 收尾 06 事件队列压力与长稳验证（一）事件队列

结论（事件队列部分）：Rust 事件队列在持续并发注入与极端洪峰下无饥饿、无丢事件、
每线程顺序与文本字节保留、Close 计数正确、quit 清队不回调残留；测试负载下未出现
需合并 Move/批处理的饥饿，未改生产队列语义。

- 基线 `2163502`。改动：`rust/src/session.rs` 仅 `#[cfg(test)]` 新增 3 个压力测试
  （持续 4 线程 5936 混合事件+帧推进+顺序/文本/Close；20000 Move 极端洪峰峰值与
  单 tick 排空；大积压 quit 清队/不回调残留/destroy 一次）；新增
  `tests/nativehost/queue_contract.cpp` 与 `tests/render/contracts.cmake` 的
  `queue_contract` 目标（`KR_NATIVE_HOST`，链接 kr_presenter/kr_runtime，3 worker
  各 1500 事件、owner 约 16ms tick、文本 UTF-8 字节/每线程序号/Close/退出校验）；
  `tests/nativehost/README.md` 补说明。
- 静态/单测：`cargo test --features scheduler --locked -- --nocapture` 57 项全过。
  指标：持续注入 `events=5936 peak_sampled=5034 oldest_delay_ms=16.000`（帧/ tick
  2 轮，`closes=16`，延迟上限 16 ms）；极端洪峰 `events=20007 moves=20000
  peak_exact=20007 oldest_delay_ms=216.060 drain_ticks=1`；大积压退出
  `queued=1237 closes=3 callbacks=0 destroy=1`、部分排空后 `queued=1236
  callbacks=1 destroy=1`。顺序断言：所有事件保留（不合并 Move），Down→Move→Up、
  KeyDown/Up、TextInput 字节、Close 相对顺序与 pending_quit 计数均正确。
- 真机构建与运行（TB375FC Android 16）：C 构建 `queue_contract` 7,364,216 B；
  设备运行 `queue_contract: posted=4500 handled=4500 ticks=10 oldest_ms=16.159
  peak_approx=545` / `PASS`，退出码 0（近似峰值为采样值，契约同时断言全部顺序/
  文本/Close/退出清理）。
- 未测/后续：长稳 20 分钟混合场景、多设备/低版本软件路径与旋转/音频切换等仍待
  本项后续小节记录；极端洪峰 20007 事件单 tick 排空 216ms 属一次性极端注入（非
  现实输入速率），未触发 Move 合并需求。

## 2026-12-19 · 收尾 08 Live2D 同步回读（一）测量与低风险优化

结论：完成分段计时与无精度变化优化（精确反预乘 LUT、identity/缩放分路径、保留
legacy 对照开关）；同设备 Live2D 连续动画三轮 60 s 约 24 fps（P50≈33.5 ms、
P95≈50 ms、>100 ms=0），同步 `LockTarget` 回读 avg≈24.7 ms 仍是瓶颈，未达稳定
30 FPS 目标；`transform` 由 legacy 4.31 ms 降至 2.39 ms（约 -44%）。未改变
underlay 直连/GPU 网格与 bottomUpReadback 契约。

- 基线 `a29c97e`（06 队列部分完成后；工作树含 06 soak.py）。改动：
  `cpp/plugins/krkrlive2d.cpp` 在 `Live2DBlitToLayer` 加入 `steady_clock` 四段
  计时并累计（readback=LockTarget、transform=缩放/翻行/反预乘、update=
  SetImageModified+Update、unlock=UnlockTarget），前 3 次及每 300 次输出
  `Live2DBridge.stats frames=... last/avg/max_{readback,transform,update,unlock}_ms
  legacy=%d`（保留原 `Live2DBridge.blit` 与 16 ms 节流/触发条件）；256×256 惰性
  精确 LUT（`(c*255+a/2)/a` clamp 255，a=0/255 直拷）替代半透明逐像素除法；
  identity 与最近邻缩放分路径消除每像素分支（缩放/翻转表达式与原实现一致）；
  默认 optimized，Android 通过 `__system_property_get("debug.kr.l2d.legacy")`
  非空且非 0 切回原始 `BlitLayerLegacy` 逐像素除法对照，其他平台用
  `KR_L2D_LEGACY_BLIT`；`tests/render/README.md` 补字段/开关说明。
- 构建身份（C，Release arm64-v8a）：`libkrkrwgpu3.so` 32,566,056 B / Build ID
  `e18225d4b0d4886b0f053bafd74e1bb20f34873c` / SHA-256
  `047165603bb4a6aed516c1a654872e55cdb7fc61b99ccd9bb3eb66300a7c94ec`；测试宿主
  `NativeHost-C-l2d.apk` 33,146,827 B / SHA-256
  `90684ed4fa75e6fd76caf4b3b04b3b2ee370b1bc1346e6342696382e684ae76a`（仅测试）。
  D 组亦增量重编通过（`libkrkrwgpu3.so` 28,767,304 B）。
- 真机测量（TB375FC Android 16 arm64 Mali-G615，炎孕6 隔离副本 4.7GB 含 plugin/
  读档包副本；走标题→つづきから→ロード 001-01→YES 进入 Live2D 场景；日志
  `Live2D hooks registered`、`Live2DModel.draw masks drawables=114 masked=13`、
  `Live2D underlay hook drew=1`、`Live2DBridge.blit`）：
  - optimized：frames=300/1500/1800 时 `avg_readback_ms=24.06/24.67/24.71`
    （max 38.48/39.25），`avg_transform_ms=2.38/2.39/2.39`（max 多数 2.49，
    偶发 14.39），`avg_update_ms=0.00`（max 0.05），`avg_unlock_ms=0.00`；
  - legacy（`debug.kr.l2d.legacy=1` 重启）：frames=300 时
    `avg_readback_ms=25.14`（max 40.19）、`avg_transform_ms=4.31`（max 6.97），
    日志 `legacy=1`（证明开关与对照路径可用）；画面/日志无 ShowException/FATAL。
  - 帧间隔三轮 60 s（`tests/render/frame_intervals.py --wgpu`，optimized）：
    第 1 轮 frames=1451 / >100ms=0 / P50=33.51 / P95=50.04 / P99=50.12 /
    max=83.27 ms；第 2 轮 frames=1449 / 0 / 33.56 / 50.05 / 50.15 / 66.70 ms；
    第 3 轮 frames=1440 / 0 / 33.67 / 50.05 / 50.30 / 99.92 ms（约 24 fps）。
  - 场景内存/资源：`dumpsys meminfo` 与 `/proc` 采样：PSS 1,106,220 KB、RSS
    1,224,173 KB、线程 47、FD 240、`TVP wgpu` 层 2；无 AAudio error。
- 评估与选择：纹理直用会破坏 KAG 图层 CPU 像素/命中测试（`LockCPURead`）需大改
  图层架构，未选；按需同步可能跳过图层回填影响 checkTouch/画面内容，无足够
  场景证据前未选；异步多缓冲需新增 Rust/插件 ABI、多缓冲与约 1 帧滞后，未实现；
  SIMD/精确 LUT 已实施 LUT+分路径（未加 NEON）；保留对照：`KR_WGPU_GPU_MESH=OFF`
  的 CPU 网格构建选项与 `debug.kr.l2d.legacy`/`KR_L2D_LEGACY_BLIT` 原始标量循环。
- 未达/未测：稳定 30 FPS 未达（同步回读等待与 8MB 行翻/拷贝主导；GPU 网格提交
  与 CPU KAG 合成未单独计时，无 GPU timer/wgpu 内部细粒度上报）；未做 NEON/异步
  多缓冲/纹理直用；未测其它 Live2D 场景与长稳（06 混合长稳覆盖部分时间）；未在
  非 TB375FC 设备/GPU 对照。回退：撤回本项 krkrlive2d.cpp/README 改动并重建库与
  测试宿主；运行期可临时 `debug.kr.l2d.legacy=1` 切回旧标量路径。

## 2026-12-19 · 收尾 06 事件队列压力与长稳验证（二）混合长稳脚本与短跑

结论：新增可复现的隔离混合长稳脚本 `tests/nativehost/soak.py`，真机 240 s 短跑
（C 组）四阶段全部通过，覆盖 G2 新游戏/Q.S/Q.L/菜单、G2 Emote、Live2D 读档动画、
视频样本、生命周期动作与指标采样；20 分钟 C/D 正式长稳与多设备记录在后续小节。

- 基线 `06293a8`。改动：新增 `tests/nativehost/soak.py`（仅写测试包私有 fixture、
  只读 `/sdcard/galgame` 的准备包，不安装/卸载 APK、不改原存档；阶段按 --minutes
  分配 G2 新游戏 30%、G2 Emote 10%、Live2D 40%、Video 20%，通过 move 根 fixture
  条目切换游戏、默认启动参数避免 rawargs 嵌套路径问题；穿插前后台/旋转/音量/
  冷启动优雅或强制重启；每 5s 采样 PSS/RSS/线程/FD/GPU 层/输出代际/AAudio 欠载/
  错误计数/tap 延迟；Live2D 阶段用 SurfaceFlinger latency 采样帧间隔；校验黑屏、
  存档大小、Emote/Live2D/Video 标记、FATAL/ShowException/TJS/Unhandled/ANR/AAudio
  错误；结束打印趋势与 PASS/FAIL）；`tests/nativehost/README.md` 补 soak.py 说明。
- 短跑修正（真机适配）：`parse_wm_size` 优先 `dumpsys window displays` 的
  `cur=2944x1840`（`wm size` 物理为 1840x2944 竖屏尺寸而当前锁定 90° 横屏）；
  `cold_restart_graceful` 按 Android 16 行为在 quit 日志出现且离开前台后接受成功
  （进程可能被缓存不消失），不再误报 25 s 超时；ANR 全局标记移除会误匹配
  `targetProcess: org.tvp.nativehost,` 的 `Process:` 子串；Live2D 进入等待
  `Startup script ended.` 后 8s，补充选中槽位 `(500,500)` 再点ロード与 YES。
- 短跑结果（C 组，240 s，metrics `/tmp/soak_dry_c4.csv` 未入库）：PASS
  `phases=g2_new=ok,g2_emote=ok,l2d=ok,video=ok`；lifecycle `home_resume=2 rotate=2
  audio=2 cold=2 graceful=1 launches=7 errors=0`；G2 Q.S 存档
  `data100.bmp=136916 datasc.ksd=5576-5582 datasu.ksd=3990-4260`、Q.L 截图非黑、
  菜单开/关正常；Emote 日志 685 条、菜单/截图 ok；Live2D 读档
  `live2d_markers=ok`、frame_probe 12 s frames=286（P50=49.83 ms，>100 ms=1）；
  Video `VID-START/AAudio open/VID-TICK` `pos=1829..55836 frame=54..1673`；无
  黑屏/错误；趋势：PSS mid≈1114 MB（跨游戏峰值），tap 57–110 ms，under-run
  来自视频/切场景瞬态（errors=0）。
- 未覆盖：20 分钟正式 C/D 混合运行、第二设备/低版本软件路径在本项后续小节记录。

## 2026-12-19 · 收尾 09 macOS 平台服务替换

结论：macOS 宿主已移除 SDL3 窗口/音频依赖，改为 AppKit + CAMetalLayer +
CoreAudio + 原生 UI/IME；共享 wgpu 后端补齐 GPU target 窗口绘制、GPU 层的
`LayerDrawRect/LayerSetBlend` 与资源延迟销毁，完整游戏路线、缩放/后台恢复、
音频、存读档和退出均已验证。干净构建与运行均无 SDL。

- 基线 `9ffd543`（macOS S9 SDL 宿主实现 `08cc865`）。改动：
  - `macos/macos_platform.mm` 重写为 AppKit 原生平台层：`NSApplication`/
    `NSWindow`/自定义 `KRContentView`（NSTextInputClient、first responder、
    tracking area、CAMetalLayer）、键鼠映射与 `KR_MAC_AUTOMATION` 自动化
    （click/key/shot/resize/minimize/restore/quit 直接投递事件或调用原生窗口
    操作）；`TVPSetWindowFullscreen` 保持原 styleMask/level，将现有窗口 frame
    扩展到当前屏幕并恢复原 frame（切换 styleMask/level 会导致 CAMetalLayer
    重建后 wgpu acquire 失败；将全屏改成不调整窗口的实验会让《猫娘乐园1》
    停在 1280×720 黑屏、无法进入标题）；CoreAudio `kAudioUnitSubType_
    DefaultOutput` AudioUnit 每缓冲区输出、PCM 转换、队列/播放位置/暂停/
    代际与销毁等待；NSAlert/NSOpenPanel/NSSavePanel 宿主 UI；原生 IME 文本
    提交与 first responder。
  - `macos/CMakeLists.txt` 移除 SDL3 头文件/链接，`macos_platform.mm` 以 ARC
    编译；`macos_internal.h`/`macos_entry.cpp`/`macos_main.cpp`/
    `macos_output.cpp` 适配原生视图/输出；`macos/README.md` 更新构建、运行、
    宿主行为、自动化与限制。
  - 共享渲染修复（`cpp/core/render/wgpu/Backend.inc`）：`DrawWindowTexture`/
    `DrawWindowTextureScreen` 支持 GPU target/texture 句柄（此前 macOS 无
    Live2D/GLES 钩子时 D3D 合成目标绑定到主 sprite 后落入 `Failed()`，表现为
    持续 `wgpu acquire` 重试/黑屏）；补齐 `LayerSetBlend`/`LayerDrawRect` 的
    GPU 网格路径（D3D `ComposeLayerManager`、`DrawEmoteTarget`、转场快照依赖
    该接口，此前继承的软件实现使用 CPU `CurrentTarget` 为空而空操作）；
    `rust/presenter/src/gpu.rs` 对已进入当前帧命令/网格的资源延迟到
    `draw_layers` 记录并提交后释放，避免同帧销毁的贴图让 `record_frame` 报
    `missing texture`。Android C/D 库与契约目标重新构建通过；C 组更新库在
    TB375FC 上启动《猫娘乐园1》标题页（`/tmp/android_c09_title.png`）显示正常。
- 构建与产物身份（macOS `Release`，Xcode 27.0/SDK 27.0，Rust 1.96.0，
  构建目录 `krsdl3-build/S9/macos`，`cmake --build ... --target krkrwgpu3_macos`
  无待办；`cargo test --locked --release` 3 项通过）：

| 产物 | 字节 | UUID/哈希 |
| --- | ---: | --- |
| `krkrwgpu3_macos` | 17,283,648 | UUID `6D935384-6955-371E-96E4-050F79B3E3A0`；SHA-256 `70b0f2b91685768e2af0a61ac21926cd74aebb97cae66b526369b49190aae8a8` |

  另在全新目录 `S12/macos-clean` 重新 configure/build（Release，`-j 4`）成功：
  `krkrwgpu3_macos` 17,283,712 B / SHA-256
  `0d869018e1e1daccb5a7d114445d469977f2235a1bca3e822301656a0b29cde7`，
  `otool -L` 无 SDL，`/tmp/mac_scene` 启动/截图 640×360/quit rc0。

  Android 回归产物：C `libkrkrwgpu3.so` 32,568,616 B Build ID
  `e2800ae937e45ad307f4e1c9fd231205149f9b88` SHA-256
  `5a46fc3325f559453734285ea754a5acfc611215beac109560276666587c820e`；
  D `libkrkrwgpu3.so` 28,767,304 B Build ID
  `7065413a0c592ee6271402a52eb60163da58b8db`（未受软件路径改动影响，与 08 相同）；
  测试宿主 `/tmp/NativeHost-C-09.apk` 18,319,134 B SHA-256
  `6ee399044b3db933c89158d980807019d792adac95b52d174b1d146bb07fd127`。
- 动态依赖与进程映射：`otool -L krkrwgpu3_macos` 仅列 ffmpeg/libpng/freetype/
  jpeg-turbo/libvorbis/opusfile/webp/oniguruma/plutovg/libz 与 Cocoa、Metal、
  QuartzCore、OpenGL、AudioToolbox、CoreAudio、CoreGraphics、ImageIO、
  CoreVideo、Foundation、IOKit、libobjc/libSystem 等系统库，无 SDL；运行
  `/tmp/mac_scene` 时 `lsof -p` 未发现 SDL 动态库映射。
- 验证（macOS 27.2.1 / Apple M1 Pro，`/tmp/g2_mac` 为只读源复制出的隔离
  副本，不读取原存档）：
  - 完整游戏《猫娘乐园1》：标题（GAME START/DATA LOAD/CONFIG/EXTRA/EXIT）
    → 点击 GAME START 加载进入序章天空与对话（“Thank you very much! I'm
    heading out now!”、角色名 Mover 与底部 UI）→ Q.S 写入隔离 `savedata`
    `data100.bmp` 133,950 B、`datasc.ksd` 5,574 B、`datasu.ksd` 4,044 B、
    `data_anchor.ksd` 78,394 B 并高亮 Q.S 按钮 → Q.L 恢复同一台词与 UI
    （截图 `/tmp/mac_g2_l3.png`）→ 自动化 quit 投递关闭事件显示 AskExit
    对话框（`/tmp/mac_g2_r_ask.png`）→ 点击 YES 后退出码 0、无 ShowException/
    `Render present failed`/`Render output unavailable`/audio open failed。
  - 缩放/后台恢复：G2 剧情中 `resize,1280,720` 后输出提交 generation 3，
    截图 1920×1048→1280×720（`/tmp/mac_g2_resize.png`），`minimize` 期间
    调度 `reason=Background`，`restore` 后 presents 51→52→... 继续推进
    （`/tmp/mac_g2_resumed.png`），随后退出码 0。自建 640×360 动画场景
    `tests/render/startup.tjs` 复跑：`resize,960,540` 提交 generation 3、
    截图 640×360→960×540，minimize/restore 后动画截图与恢复前不同且 presents
    继续增长，quit 退出码 0。
  - 音频：`/tmp/mac_audio` 自制 1 秒 44.1 kHz 16-bit 立体声 WAV 经
    `WaveSoundBuffer` 播放，0.5 s 状态 `play`、3.5 s 状态 `stop` 后
    `System.exit(0)`，进程退出码 0、无 audio open failed；G2 运行中 BGM/语音
    路径未出现错误日志。
  - 构建清理：清理临时调试输出后重跑 `cmake --build` 无待办；临时日志与
    `/tmp` 产物不入库，`git diff --check` 通过。
- 未覆盖与限制：macOS 不编入 Live2D/Cubism 与 `krkrgles`（缺少已授权 arm64
  Cubism Core，含 Live2D 场景按缺失插件处理）；仅 wgpu Metal，无 GL/软件
  回退；未签名、未公证、未做 app bundle/发布打包；未覆盖外部显示器切换、
  休眠唤醒、全键盘快捷键与 IME 候选窗定位细节；Android A/B 组与 TYN 未在本项
  重跑/改动。回退：撤回本项 macOS 文件与共享 wgpu 修复（`Backend.inc`/
  `rust/presenter/src/gpu.rs`）并重建对应产物；macOS 变体与 Android 分支相互
  独立，可整体撤回 `macos/` 与根 CMake Apple 分支。

## 2026-12-19 · 收尾 06 事件队列压力与长稳验证（三）正式 C/D 长稳、多设备与夹具修正

结论：C/D 两组在联想平板 TB375FC 上各完成一次 20 分钟（实测 22.45/22.34 min）
四阶段混合长稳，均 `soak: PASS`、`errors=0`；事件队列压力（本项一）、多设备
（Pixel_10a Android 17/16KB 页 C wgpu Vulkan；API26 arm64 模拟器 D android-26
软件输出）、D 显式软件与 C 启动失败降级复跑均通过。旋转动作 10 次均因测试宿主
`AndroidManifest.xml` 固定 `screenOrientation="landscape"` 记录为 skip，未实际旋转；
其余生命周期/存档/画面/音频路径无崩溃、死锁、重复启动、黑屏或存档损坏。

- 基线 `2163502`（06 初始）/`b0d1731`（纳入 09 共享 wgpu 合成修复后的最终库）。
  本项（三）修正 `tests/nativehost/soak.py` 与 README：
  - 首次 D 20min 在 `g2_new/qsave` 失败为软件路径首屏时序：`Startup script
    ended.` 之后 `UILoader.tjs`/`KAGEnvPlayer.tjs` 仍需数秒加载，固定 sleep 点击
    OK/GAME START 落在语言页或过渡页，后续 Q.S 未命中。改为等待
    `UILoader.tjs`、`KAGEnvPlayer.tjs` 日志并等待 3.5s，Q.S 最多重试 3 轮；
    `enter_g2_emote` 同样先等 `UILoader.tjs`。D 短跑 60s PASS（`/tmp/soak_d_dry60.log`）。
  - 夹具切换修正：`software.py`/测试脚本会在 fixture 根留下同名 `startup.tjs`，
    原 `stage_fixture` 在 `other/video/startup.tjs` 与根同名文件同时存在时保留旧根
    文件，导致下一轮 video 阶段缺 `VID-START`；改为按阶段从 `other/<phase>` 强制
    恢复根条目，`other/video/startup.tjs` 作为原稿保留并 `cp` 到根，非 video 阶段
    清除根的同名残留。修正调试时误删的 L2D 隔离副本同名条目（data/evimage/patch/
    patch2/voice/plugin）已从只读 `/sdcard/galgame/炎孕6` 重新复制回 `other/l2d`
    （未读写其 `savedata`/`全cg存档`），C 短跑 40s 四阶段 PASS（`/tmp/soak_c_dry_fix4.log`）。
  - README 记录两个加载等待与夹具原稿规则。
- 最终真机长稳（均平板 HA2DY81R/TB375FC，Android 16/API 36，arm64-v8a，4 KiB 页，
  Mali-G615 MC5，2944×1840，隔离 fixture；只写测试包私有 `files/fixture`）：
  - C 组（wgpu/Vulkan，`/tmp/NativeHost-C-09.apk` 内 `libkrkrwgpu3.so` Build ID
    `e2800ae937e45ad307f4e1c9fd231205149f9b88`，SHA-256
    `5a46fc3325f559453734285ea754a5acfc611215beac109560276666587c820e`）：
    `/tmp/soak_c_20_final.log` PASS，`minutes=22.45 phases=g2_new=ok,g2_emote=ok,
    l2d=ok,video=ok home_resume=10 rotate=10 audio=10 cold=3 errors=0`；
    G2 Q.S `data100.bmp=136916/135204`、`datasc.ksd=5576..5582`、
    `datasu.ksd=3952..4686`，Q.L 非黑、菜单开关正常；Emote `emote_logs=747`；
    Live2D `live2d_markers=ok`、强杀冷启 pid 轮换；Video 64 ticks
    `pos=1839..127846 frame=55..3831`；CSV rows=172。趋势：PSS 按阶段
    590.5–602.5 / 771.6–775.3 / 1065.9–1200.2 / 422.6–475.3 MB（L2D 资源峰值后随
    视频进程冷启回落，无单调泄漏）；线程 45–57（视频/FFmpeg 阶段 54–57，其余
    45–49）；FD 219–245 有界；`TVP wgpu` 层恒为 2；output generation 计数
    1→18 随前后台/冷启增长；AAudio `closes=6 submitted=1,472,970
    played=1,370,058 underruns=35 underrunFrames=7,990 errors=0`（欠载集中切换/视频
    启动瞬态）；tap 延迟 n=20 min 61.7 / median 80.4 / max 130.7 ms；SurfaceFlinger
    3 轮 60s 帧探针本轮均提示无 presentation timestamps 而跳过（08 已单独完成
    Live2D 三轮 60s 帧间隔）。
  - D 组（software，D 库 Build ID `7065413a0c592ee6271402a52eb60163da58b8db`，
    SHA-256 `aa2ea3b2e68fea9d79063af825e08dc2621775cb642160a9bad3ae6bab87221a`）：
    `/tmp/soak_d_20_final.log` PASS，`minutes=22.34 phases=g2_new=ok,g2_emote=ok,
    l2d=ok,video=ok home_resume=10 rotate=10 audio=10 cold=3 errors=0`；
    G2 Q.S 同上尺寸范围，Q.L/菜单正常；Emote `emote_logs=452`；Live2D 三轮 60s
    SurfaceFlinger `frames=171`、P50=349.88 / P95=366.56–366.61 / P99=366.62–383.20
    ms、>100ms=170（软件合成约 2.85 fps）；Video 65 ticks
    `pos=1831..129830 frame=54..3891`；CSV rows=144。趋势：PSS 阶段峰值
    440.8–475.9 / 519.5–547.1 / 814.8–866.6 / 265.8–286.7 MB（同样随阶段/冷启回落）；
    线程 43–54；FD 178–222 有界；`gpu_layers=0`（软件输出无 GPU 层）；generation
    计数 1→18；AAudio `closes=8 submitted=1,876,368 played=1,774,495
    underruns=54 underrunFrames=12,791 errors=0`；tap 延迟 n=20 min 58.5 / median
    76.2 / max 96.4 ms；无 FATAL/ShowException/TJS/ANR/重复启动/黑屏/存档异常。
- 多设备与低版本（ABI 均 arm64-v8a）：
  - 平板 TB375FC：Android 16/API 36，4 KiB 页，Mali-G615 MC5，2944×1840；
    C wgpu/Vulkan 与 D software 上述 20min 长稳。
  - Pixel_10a AVD：Android 17/API 37，16 KiB 页（`getconf PAGE_SIZE=16384`，
    `system-images/android-37.2/google_apis_playstore_ps16k/arm64-v8a`，1080×2424）；
    C 组 APK（08 库）启动/渲染/退出正常，日志 `KR wgpu ready: Vulkan`、
    `Render backend initialized: wgpu`、`KRKRWGPU3 quit successfully!`，截图
    `/tmp/emu_c_scene.png`；未在该 AVD 跑 20min 混合。
  - `kr_api26` AVD：Android 8.0/API 26，arm64-v8a，2560×1600，SwiftShader；D 组
    `-DANDROID_PLATFORM=android-26` 构建（含 `glob_compat.cpp`）产物
    `/tmp/NativeHost-D-api26.apk` 以 `software.py --isolated --explicit-software`
    通过；C 组 API26 不在支持范围（wgpu 子图层 API29+）。
  - 复跑：更新 C 注入库（`S12/C-inject`，`KR_TEST_WGPU_STARTUP_FAIL=ON`）构建
    `/tmp/NativeHost-C-inject-06.apk` 后 `software.py --isolated --fallback-inject`
    输出 `software-output fallback ok`；D `software.py --isolated --explicit-software`
    输出 `software-output explicit ok`；C/D `package-native.sh`+`check-native.py`
    在 `b0d1731` 后复跑均 PASS（C Build ID `e2800ae9…` 8 NEEDED、APK 4 dex/2 assets；
    D Build ID `7065413a…` 8 NEEDED、APK 4 dex/2 assets）。Rust `cargo test
    --locked --features scheduler` 57 项通过，presenter `cargo test --locked
    --release` 3 项通过。
- 未覆盖/限制：测试宿主 manifest 固定横屏导致两轮 20min 中 10 次 rotate 均为
  skip，旋转后 Surface/生成代际恢复实际未验证；C 最终长稳的 SurfaceFlinger 帧探针
  3 轮跳过；多设备中的 Pixel_10a/API26 仅做启动/显式软件检查，未跑 20min；未在
  真实不同 GPU 手机/平板做 20min 交叉；未做音频蓝牙/焦点切换（04 记录已列未测）；
  原始日志、CSV、截图、游戏资源和存档未入库。回退：撤回本项 `tests/nativehost/
  soak.py`/README/文档改动即可回到 06(二) 脚本；产品库回退参见 08/09 记录。
