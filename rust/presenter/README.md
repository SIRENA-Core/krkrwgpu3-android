# 共用窗口呈现器

独立于调度库，默认 SDK 不构建。Rust 1.96.0，wgpu 31.0.1，Metal 与 Vulkan。
宿主用同一个设备和队列创建 Compositor、Image、输出视图。当前使用非 sRGB 的
RGBA8 或 BGRA8 输出，归一化左上角坐标。upload 输入从脏矩形首像素开始，
按字节传入原始行距。draw 按层顺序一次提交，最多 1024 层。设备和呈现器由
同一线程独占。替换设备时须重建管线并从 CPU 副本重传。

在此目录执行以下命令。GPU 测试要求真实可用的 Metal 或 Vulkan 适配器。
Android 需将 NDK 28 的 LLVM 工具目录放入 PATH，并设置 ANDROID_SERIAL。

```sh
cargo test --locked --test gpu -- --nocapture
export CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER="$(command -v aarch64-linux-android28-clang)"
cargo test --locked --test gpu --release --target aarch64-linux-android --no-run
```

将最后一行列出的测试可执行文件推送到独立的设备临时目录，运行时传入
`--nocapture`，检查实际后端与读回断言，之后删除本次创建的临时文件。
直接依赖的 wgpu、raw-window-handle、pollster、bytemuck 许可以锁定版本的
Cargo 元数据为准，发布前还需检查目标平台全部传递依赖及归属声明。

## v2 GPU 资源与网格（2026-12-17）

`krwg.h` 增加 v2 C ABI：持久 `KrPresenter`（设备/队列/管线/资源）与独立
`KrSurface`（Home/恢复只重建交换链），支持 RGBA8 纹理/目标的上传、清除与
自下而上同步回读，以及带遮罩/混合（含 Live2D PMA 语义）的索引网格绘制
（`src/gpu.rs`、`src/mesh.wgsl`、`src/surface.rs`）。v1 接口保留给 `tests/native`
与 `tests/wgpu` 独立探针。`tests/gpu.rs` 额外覆盖混合/遮罩/目标/回读契约。
