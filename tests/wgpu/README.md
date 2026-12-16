# R5 隔离探针

仅 Debug，包名 org.tvp.wgputest，入口要求 DUMP 权限。独立 Rust 工程与 SDK 测试宿主，
不链接游戏内核，不打包游戏资源。没有新增游戏参数或向 TYN 导出接口。
在已完成 arm64 vcpkg 安装的机器上，从仓库根目录运行。需要 JDK 17、Android SDK 35、
NDK 28、rustup 和可用的 arm64 测试机。设置 ANDROID_SERIAL、ANDROID_NDK_HOME 和
TEST_BUILD，后者指向现有 Android CMake 构建目录。

```sh
export SDL_PREFIX="$TEST_BUILD/vcpkg_installed/arm64-android"
export PROBE_BUILD="$(mktemp -d)"
bash tests/wgpu/build.sh
python3 -B tests/wgpu/check.py --isolated
```

检查脚本拒绝已有同名包。临时安装后冷启三次，每次检查独立 PID 的日志，最后卸载。
测试时屏幕没有游戏或色块。分三层验证。

1. 仅启用 Vulkan、std、WGSL，使用 wgpu 自带 TextureBlitter。注入非法着色器并检查
   验证错误作用域，随后上传 2×2 RGBA，渲染后按 256 字节行距读回并逐字节核对。
2. SDLThread 独占的 AImageReader 提供私有 ANativeWindow，无 Activity 生命周期依赖。
   分别测试 128×64、64×128，拒绝零宽度，配置 FIFO，取帧后丢弃，重配，取帧绘制并
   present。Android 消费端按实际行距检查左上红、右上半透明预乘绿、左下透明、右下蓝。
   只在测试线程等待提交。每轮回收 Surface 后才能删除 reader。
3. 创建唯一 SDL_WINDOW_VULKAN 窗口。测试 SDLSurface 在父类销毁回调前关闭代际，
   禁止下一次借用，等待当前属性借用与未配置的 Surface 查询结束。SDLThread 从窗口属性
   获取 ANativeWindow，额外持有至 wgpu Surface 释放。用隐藏与恢复 SurfaceView 检查
   两代真实窗口的适配器支持、格式、颜色空间、透明度和呈现模式。

## 停止条件

禁止把 reader 的配置和提交代码直接移到 Activity 窗口的借用期间。检查 Cargo.lock 所锁
31.0.1 的源码可见，wgpu-core 的 src/instance.rs 中 Surface::drop 经过 unconfigure_inner
调用 HAL。wgpu-hal 的 src/vulkan/instance.rs 中 unconfigure 进入
src/vulkan/swapchain/native.rs 的 release_resources，调用 device_wait_idle。
UI 回调如等待这一步就会间接等待 GPU。先返回再清理又无法证明全部旧窗口访问已经结束。
当前门控只覆盖未配置的窗口。不得据此宣称可在 Activity 上安全呈现或通过 R6A 准入。

Rust 工具链 1.96.0，依赖声明的最高最低版本为 1.87，未实测最低版本。
Cargo.lock 隔离于生产 staticlib。wgpu、raw-window-handle 与 pollster 可选 MIT，
依赖中另含 Apache-2.0、ISC、Zlib、Unicode-3.0 等条款。仅本地测试，若分发须按锁定版本
附对应许可与声明。探针使用 API 28，不扩大 SDK 的兼容承诺。
