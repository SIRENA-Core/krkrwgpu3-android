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

**前台采样待补。** 测试机正在运行正式游戏，本次先完成不占用前台的检查。新增[三轮采样程序](../tests/render/README.md#r0-同轮采样)。在取得同轮数据之前不作性能结论，不开始 R2 生命周期改造。

## R1 前置修复 · SDK 双 ABI

关闭 Rust 的 `:sdk:assembleRelease` 首次在 armeabi-v7a 失败。Live2D 的 show 和呈现钩子调用了仅在 `__aarch64__` 定义的方法，产生 5 处编译错误。按现有边界保护这些调用及注册，非 arm64 的合成入口返回 false。未改变 arm64 钩子和绑定。

JDK 17、Gradle 8.10、离线重新执行 `:sdk:assembleRelease --no-daemon --offline` 成功。AAR 含两个 ABI 各自的内核与 SDL3、classes.jar、D3DEmote.tjs 和字体。未在 32 位设备运行，未验证 Live2D 动画。
