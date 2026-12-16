# krkrsdl3 Android 渲染兼容性与 Vulkan 后端实施方案

**状态**　2026-12-15，已在联想 TB375FC 建立单机基线，第二阶段已开始。见[验证记录](联想TB375FC渲染验证.md)与[回归方法](../tests/render/README.md)。目前没有可稳定复现的设备故障，保留 GLES 默认值。已提前接入[第四阶段的 GLES 舞台接口 V1](../tests/render/README.md#gles-舞台接口-v1)，用于独立验证滤镜。2026-12-16 已加入可选 C++ SDL_GPU Vulkan 路径，窗口与交换链交给 SDL3，图层和插件仍使用 CPU 合成。完整 GPU 图层迁移、上下文丢失后的全部资源重建和跨设备验收尚未完成。

**方案关系**　[Android 端 Rust 调度、C++ 核心与 wgpu 渲染实施方案](Rust调度与wgpu渲染实施方案.md)提出以 Rust 的 wgpu 承接本方案第三阶段的 Vulkan 后端与第四阶段的滤镜接入。若采用该方案，本方案第三、四阶段暂缓，两种 Vulkan 实现择一推进；第一、二阶段结论与第五阶段验收原则继续适用，`-render=vulkan` 的滤镜执行方以该方案为准。

**首个交付目标**　在一台能复现问题的设备上，用同一 APK、同一存档副本和同一段操作，对比系统 GLES、系统 ANGLE 和软件合成。先判定问题跟随驱动、渲染路径、滤镜还是生命周期，再确定修复范围。

**发布原则**　保留当前 OpenGL ES 默认值与软件渲染入口。先修复已复现的问题，原生 Vulkan 作为独立实验后端逐步交付。若前两阶段已解决目标设备问题，可在此发布修复，Vulkan 另行评估投入。任何阶段都不要求用户迁移游戏或存档。

## 1. 现状与边界

基线为本仓库 `5a245b2` 及 TYN 锁定的 [tyn-arm64-7ad3642-1](https://github.com/SIRENA-Core/krsdl3-android/releases/tag/tyn-arm64-7ad3642-1)。该 Release 沿用历史二进制。先记录实测库身份，再用相同用例验证源码重编版，避免把构建差异归因于驱动。

| 位置 | 当前行为 | 本次要验证的风险 |
| --- | --- | --- |
| [TVPSettings.cpp](../cpp/core/utils/TVPSettings.cpp) | 解析 `-render`，选择软件或 OpenGL | 记录请求值与实际值，避免把回退当成测试成功 |
| [sdl3_entry.cpp](../cpp/environ/sdl3/sdl3_entry.cpp) | 创建 GLES 3 上下文，初始化失败可重建软件窗口。按呈现请求和 500 ms 保活决定是否交换 | 检查上下文绑定及交换结果、尺寸变化和恢复后的首帧。保活不能替代动态内容的刷新请求 |
| [TVPCompositor.h](../cpp/core/render/TVPCompositor.h) 与 [实现](../cpp/core/render/TVPCompositor.cpp) | 已有 `iTVPRenderBackend`，工厂只创建软件和 OpenGL 后端 | 接口中的 Vulkan 注释不代表实现。核对纹理句柄、读回、混合和上下方向的假设 |
| [RenderManager.cpp](../cpp/core/render/RenderManager.cpp) 与 [Live2D](../cpp/plugins/krkrlive2d.cpp) | 仍有直接 GL 操作和按 `IsHardware()` 选择方向的分支 | 新硬件后端需逐项核对，不能把硬件加速等同于 GL 坐标约定 |
| [TYN 图形桥](https://github.com/SIRENA-Core/Tyranor-Next/blob/main/engine/src/main/cpp/krkrsdl3_graphics.cpp) | 依赖双库 Build ID、C++ 符号、虚表和 GL 状态 | 换库后桥可能拒绝安装。确认滤镜实际生效，区分滤镜失效与内核显示失败 |

尚缺问题设备型号、系统构建号、GPU、现象及复现步骤。黑屏、错位、卡顿、闪退分别建用例。若在原生库加载或脚本启动期间已失败，先处理对应故障。当前两库的原生 API 28 依赖问题另行跟进。

## 2. 第一阶段 · 建立基线并验证 ANGLE

### 2.1 固定测试条件

1. 选取一台问题设备和一台现有表现正常的设备。使用隔离包名的 TYN 测试构建，固定屏幕刷新率、分辨率、游戏设置、系统电量模式和起始温度范围。存档使用同一份副本。
2. 选取一段可重复操作，覆盖冷启动、静态文字、连续动画、转场、切后台恢复和退出。先关闭滤镜及性能浮层。每组至少冷启动 3 次，预热后重复同一段 60 秒操作 3 次。对低频问题另按原复现时长延长观察。
3. 记录 APK 版本、两库哈希和 Build ID、设备、系统、GPU 与驱动、实际后端、首帧耗时、错误阶段、动画帧间隔 P50/P95/P99、峰值内存和温度变化。静态场景单独统计无效刷新，排除 500 ms 保活对动画帧时间的干扰。
4. 使用脱敏样本编号。截图、轨迹和设备输出留在本地，提交可复现的最小样例与汇总结果。禁止提交商业游戏、用户存档、原始路径或完整日志。

### 2.2 对照组

| 组别 | 操作 | 有效证据 |
| --- | --- | --- |
| A | TYN 选择 OpenGL，系统默认驱动 | 记录实际 GLES vendor、renderer、version。默认驱动本身可能已是 ANGLE |
| B | 同一 APK、同一 OpenGL 选项，在支持的 Android 15+ 设备上为测试包请求系统 ANGLE | 通过实际驱动信息或系统加载日志确认 ANGLE 及其后端。未生效标为未覆盖 |
| C | 恢复系统设置，选择软件渲染 | 确认 TVP 使用 CPU 合成，同时记录 SDL 最终呈现驱动。该组仍可能使用 GPU 显示 |
| D | 在 A、B 各自可显示时，沿用该组驱动再开启同一滤镜 | 核对桥安装结果、滤镜输出与无滤镜基线。桥安装失败单独记录 |

ANGLE 将 GLES 调用翻译到底层图形 API。此处验证系统提供的 Vulkan 路径。A、B 都传 `-render=opengl`，不能靠新增 `-render=angle` 字符串切换系统驱动。参考 [Android 官方 ANGLE 测试说明](https://developer.android.com/games/develop/vulkan/overview)。

仅在专用测试设备上执行下列步骤。先读取并保存原值，若已有其他包配置，换用干净设备或保留原有包名与驱动列表的一一对应关系。以下示例仅适用于两项原值均为 `null` 的设备。将变量替换成测试 APK 的实际 applicationId，不能填进程名。

```sh
PKG='<测试包名>'
adb shell settings get global angle_gl_driver_selection_pkgs
adb shell settings get global angle_gl_driver_selection_values

# A 组完成后才切换。测试前先正常退出游戏，保护存档。
adb shell settings put global angle_gl_driver_selection_pkgs "$PKG"
adb shell settings put global angle_gl_driver_selection_values angle
adb shell am force-stop "$PKG"
# 从 TYN 重新启动游戏，核实实际驱动并完成 B 组及其滤镜对照。
```

测试结束、失败或中断后均须恢复。原先有值的设备按保存值还原，禁止直接删除。恢复后重启测试包并复核两项设置和实际驱动。

```sh
adb shell settings delete global angle_gl_driver_selection_pkgs
adb shell settings delete global angle_gl_driver_selection_values
adb shell am force-stop "$PKG"
adb shell settings get global angle_gl_driver_selection_pkgs
adb shell settings get global angle_gl_driver_selection_values
```

### 2.3 依据结果分流

| 观察 | 下一步 |
| --- | --- |
| A 稳定复现，B 消失，恢复 A 后再现 | 优先排查驱动差异和 GLES 用法。单独评估系统 ANGLE 的可用范围及对同包其他引擎的影响 |
| A、B 失败，C 正常 | 检查共用的 GLES 着色器、帧缓冲、上下文及 GL 专用合成逻辑 |
| 仅 D 异常 | 排查 TYN 图形桥、状态恢复、滤镜尺寸和资源代际 |
| 仅切后台或旋转后异常 | 优先复核窗口、Surface、上下文重建及恢复后的首次呈现 |
| 所有组均失败或没有可确认的对照 | 分离脚本、资源、媒体、宿主和显示问题。补齐证据后再决定后端投入 |

**交付条件**　提交一份对照记录，明确可复现步骤、实际路径、成功次数及尚未排除的因素。未经验证不在正式包强制启用 ANGLE。独立打包 ANGLE 另需评估许可、包体、加载隔离和升级成本。

## 3. 第二阶段 · 修复 GLES 和恢复流程

按复现结果拆分提交，每项携带修复前后的同场景证据。

- [ ] **定位失败阶段。** 在 SDL 入口区分窗口创建、上下文绑定、着色器编译或链接、帧缓冲完整性、首帧和交换失败。复用已有检查，补齐返回值处理。TYN 仅接收稳定错误码和白名单字段，按会话去重，禁止逐帧写日志。
- [ ] **处理窗口变化。** 区分失焦、暂停、尺寸为零、Surface 替换和上下文丢失。暂停或无有效尺寸时停止提交。恢复时检查当前上下文及 drawable 像素尺寸，重设视口并请求完整重绘。仅尺寸变化时避免重建全部纹理。
- [ ] **处理资源失效。** 上下文失效后废弃旧代际句柄，在渲染线程按依赖顺序重建程序、纹理、渲染目标及插件资源。忽略过期回调。无法恢复时保留可退出的错误态，避免无限重试或静默重启游戏。
- [ ] **核对画面与输入。** 检查 GLSL ES 100/300 各程序的编译与链接结果、纹理格式、预乘 Alpha、黑边和触摸逆变换。保留按需呈现，为动画、视频和窗口恢复补充实际缺失的刷新请求。
- [ ] **保持启动约定。** 在脚本启动前完成可回退的后端初始化。脚本前探测使用离屏目标。失败时先在有效上下文中释放已创建的后端，再释放上下文和窗口，随后进入软件路径。运行中不得通过重新执行启动脚本实现回退。TYN 加载遮罩继续使用当前输出代际的有效首帧，黑色游戏帧也有效。

**通过条件**　原问题在同一用例中消失，正常设备与软件路径未出现新故障。故障注入可覆盖初始化失败、交换失败和恢复失败，退出后可重新启动。若问题已解决，优先交付本阶段修复。

## 4. 第三阶段 · 原生 Vulkan 实验后端

**启动条件**　仍有可复现的硬件渲染问题，或在明确的目标场景中有性能需求。先用实验构建验证收益，保留原有 GLES 和软件实现。以下拆分可独立评审。

| 里程碑 | 实施内容 | 合入条件 |
| --- | --- | --- |
| V1 窗口与最小帧 | 在 `cpp/core/render/vulkan/` 增加设备与交换链管理。更新 [核心源文件清单](../cpp/core/CMakeLists.txt)、[链接配置](../cpp/cmake_main.txt) 和 SDL 入口 | 真机显示已知色块和方向标记，窗口重建、退出和无 Vulkan 能力时的回退可重复验证 |
| V2 基础合成 | 实现 `TVPVulkanRenderBackend`，接入后端工厂。使用离线编译的 SPIR-V、纹理上传、离屏目标、矩形绘制、裁剪及普通与预乘 Alpha 混合 | 最小 TJS 场景的背景、文字、窗口、透明边缘和截图读回与基准一致 |
| V3 语义补齐 | 逐项覆盖 `iTVPRenderBackend` 的纹理复制、锁定与读回、ETC2、混合、遮罩与网格。清点 RenderManager 和插件中直接使用 GL 的分支 | 每项能力有用例和明确的不支持行为。禁止返回伪成功或把 GL 纹理 ID 当作 Vulkan 句柄 |
| V4 动态内容 | 接入 Live2D、Emote、视频纹理及转场。保留 PrePresent → BeginFrame → 条件底层绘制 → 窗口合成 → Overlay → EndFrame 顺序 | 动态 CG、遮罩反转、立绘命中、视频恢复、连续切场通过。新增回调不覆盖 Live2D 已占用的钩子 |

### 4.1 设备与资源生命周期

- 使用 [SDL3 Vulkan Surface 接口](https://wiki.libsdl.org/SDL3/SDL_Vulkan_CreateSurface)，创建带 `SDL_WINDOW_VULKAN` 的窗口并启用 SDL 要求的实例扩展。检查加载器、设备、图形与呈现队列、交换链扩展、格式和尺寸。不能只看 Android 版本或 GPU 名称。实验开关关闭时保持原构建可用。
- 每个在途帧独立管理命令缓冲、同步对象和上传缓冲。等 GPU 完成后再回收资源。禁止在正常逐帧路径调用设备全局等待。先保证正确性，再按测量结果优化批次与管线缓存。
- 获取或提交图像遇到 `VK_ERROR_OUT_OF_DATE_KHR` 时安排重建，`VK_SUBOPTIMAL_KHR` 在安全时点处理。无有效尺寸时暂停。获取失败且未提交的帧不能留下永远不会触发的围栏。参考 [Khronos 交换链重建说明](https://docs.vulkan.org/tutorial/latest/03_Drawing_a_triangle/04_Swap_chain_recreation.html)。
- Surface 丢失时重建 Surface 并复查呈现支持。设备丢失时停止旧代际提交，无法安全恢复则返回可退出错误并建议下次更换后端。退出前按资源依赖逆序释放，Surface 在 SDL 窗口销毁前释放。
- 每次提交标明后端、输出代际和呈现结果。最小色块使用独立测试 Surface，避免正式宿主的 PixelCopy 探针提前判定游戏就绪。

### 4.2 选择与回退

| 请求 | 拟定行为 |
| --- | --- |
| 旧设置、未设置、未知值 | 保留 TYN 现有 OpenGL 默认行为。旧别名继续可用 |
| `software` | 直接走软件合成，保留用户显式选择 |
| `opengl` | GLES 初始化失败沿用软件回退，显示实际使用的后端 |
| `vulkan` | 仅实验版本提供。启动前依次尝试 Vulkan、GLES、软件，每条路径最多一次。验证报告中回退记为 Vulkan 未通过 |
| `auto` | 验收完成后再开放。结合已验证的能力、已知问题和滤镜要求选择，显式单游戏设置优先 |

新增参数需同时修改 TYN 的 `EngineLauncher.normalizeKrkrsdl3Renderer`、全局及单游戏设置和内核 `TVPSelectRenderer`。旧内核不能接收新值。系统 ANGLE 是 GLES 驱动选择，只有能可靠控制并验证时才考虑提供独立入口。

## 5. 第四阶段 · TYN 图形桥与滤镜

1. **保留现有通路。** 先让实验 Vulkan 直接呈现。TYN 按实际后端判断滤镜能力。未适配时清楚说明限制，保留用户的滤镜配置。自动模式下，用户启用现有滤镜时优先采用已验证的 GLES 路径。
2. **建立版本化接口。** 内核导出小型 C ABI，协商版本、结构体大小、后端和能力位。定义会话创建、输出代际变化、帧处理及销毁回调。明确线程、纹理格式、尺寸、方向、Alpha、所有权和有效期。先用 GLES 验证接口，旧桥仅对已知库身份生效，禁止同一帧同时走两套处理。
3. **适配 Vulkan。** 首先实现无处理直通与单个基础滤镜。约定图像布局、队列同步和释放责任。现有 Java GLES 处理链不能直接消费 Vulkan 图像。避免每帧 GPU 回读再上传。逐个验证滤镜效果、开销及失败直出。
4. **验证降级。** 版本不匹配、接口缺失、滤镜初始化或运行失败时保持游戏直出。验证首帧、后台恢复和退出。保持 TYN 的 UI → core → engine 依赖方向，设置文案同步中、日、英三种资源。

**通过条件**　桥未安装、滤镜关闭、滤镜生效和滤镜失败四条路径均可启动与退出。新接口覆盖既有能力前保留旧桥和双库身份校验。

## 6. 第五阶段 · 验收、发布与回滚

### 6.1 建议验收矩阵

下列次数和阈值为首轮建议值，采集基线后再确认。没有设备或样本的格子写明未覆盖。

| 维度 | 至少覆盖 | 判定 |
| --- | --- | --- |
| 设备 | 问题机、正常对照机，尽量覆盖 Adreno 与 Mali、Android 15+ 与较早系统、16 KB 页设备 | 记录实测能力和驱动，不能用模拟器替代目标 GPU 结论 |
| 内容 | 静态文字、透明图层、转场、Live2D、Emote、视频、读档 | 无新增黑屏、错层、倒置、触摸偏移、字幕异常或存档变化 |
| 生命周期 | 每个候选后端冷启动 5 次、前后台或锁屏恢复 10 次、退出重开 5 次 | 无新增崩溃、卡死、首帧遮罩滞留或持续资源增长 |
| 性能 | 同机同场景，分别测普通动画、动态 CG 和静态页。另做 20 分钟连续运行 | 首帧与动画帧间隔 P95 的重复测量中位数若比可用基线劣化超过 10%，暂停默认切换并复查。无法启动的基线单列可用性 |
| 故障 | 无 Vulkan、初始化失败、尺寸为零、Surface 丢失、滤镜不可用 | 回退有界，实际路径可查，无重复执行脚本和旧帧误揭层 |

每个样本保留一行记录，按原故障分别统计，不能只写“可以运行”。

```text
样本编号 | 设备/系统/GPU | APK/双库身份 | 请求/实际后端/驱动 | 滤镜状态
复现步骤 | 预期/实际 | 成功次数/总次数 | 首帧/帧间隔/内存 | 降级原因 | 未覆盖项
```

### 6.2 构建与交付清单

- [ ] 在内核仓库执行下列命令。默认检查 arm64-v8a 与 armeabi-v7a 构建，Cubism Core 的能力验收仅针对 arm64-v8a。

```sh
(cd android && ./gradlew :sdk:assembleRelease --no-daemon)
unzip -l out/android/sdk/outputs/aar/sdk-release.aar
git diff --check
```

- [ ] 对最终交付的两份 arm64 库记录 SHA-256、Build ID、ABI、动态依赖、导出符号和每个 LOAD 段的 16 KB 对齐。记录源码提交、工具链、着色器生成步骤与许可。测试版先在隔离宿主中验证，禁止绕过正式下载校验。
- [ ] 经授权发布新标签，保留旧资产。在 TYN 单独提交锁文件、图形桥及必要的 Java 和资源变更。确认 SDK AAR 中的 Java 与资源不会随两份库自动更新。
- [ ] 在 TYN 仓库按其构建说明准备其他运行库，再执行下列检查。Release APK 同样执行最终字节检查，并在启用混淆的宿主中验证 JNI 与滤镜。

```sh
./gradlew fetchKrkrsdl3Runtime
./gradlew testDebugUnitTest assembleDebug --no-daemon
python3 tools/check-krkrsdl3-runtime.py app/build/outputs/apk/debug/*.apk
```

- [ ] 先开放实验选项，再按设备证据评估自动选择。未经独立验收不改变全局默认值。发生新增崩溃、黑屏、数据异常或无法恢复时停止推广。
- [ ] 回滚时先关闭实验入口，使已保存的新值安全映射到原有路径。必要时成对恢复上一版双库锁、对应图形桥和宿主契约，重新构建并复查 APK 与旧存档。已分发 APK 需通过应用更新交付修复，修改 GitHub Release 无法替换已安装的运行库。
