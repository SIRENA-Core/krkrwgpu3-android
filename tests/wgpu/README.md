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

检查脚本拒绝已有同名包。临时安装后冷启九次，每次检查独立 PID 的日志，最后卸载。
测试时显示四象限色块，不启动游戏。分三层验证。

1. 仅启用 Vulkan、std、WGSL，使用 wgpu 自带 TextureBlitter。注入非法着色器并检查
   验证错误作用域，随后上传 2×2 RGBA，渲染后按 256 字节行距读回并逐字节核对。
2. SDLThread 独占的 AImageReader 提供私有 ANativeWindow，无 Activity 生命周期依赖。
   分别测试 128×64、64×128，拒绝零宽度，配置 FIFO，取帧后丢弃，重配，取帧绘制并
   present。Android 消费端按实际行距检查左上红、右上半透明预乘绿、左下透明、右下蓝。
   只在测试线程等待提交。每轮回收 Surface 后才能删除 reader。
3. 创建唯一 SDL_WINDOW_VULKAN 窗口。SDK 的 SDLSurface 继续处理生命周期和输入。
   仅在测试子类中使用 [SurfaceView.getSurfaceControl](https://developer.android.com/reference/android/view/SurfaceView#getSurfaceControl())
   作为挂载点，由 [Transaction.reparent](https://developer.android.com/reference/android/view/SurfaceControl.Transaction#reparent(android.view.SurfaceControl,%20android.view.SurfaceControl))
   挂载独立的缓冲图层。每代从该图层构造 Surface，ANativeWindow_fromSurface 取得原生引用，
   JNI 全局引用保留 Java 包装。wgpu 从不访问 SurfaceHolder 的 Surface。脚本仅在探针
   前台时通过 adb 原始 RGBA/RGBX 截图在内存检查四象限 RGB，容差 4，不保存截图。

## 启动回退

测试宿主的 finishAt 参数 1–4 选择销毁停点，5–9 选择启动故障。故障仅在首次
请求呈现前允许回退。wgpu 先释放交换链，UI 摘掉子图层，SDLThread 收回独立窗口
引用、设备、Vulkan 窗口，再创建 GLES 窗口。每条路径至多一次。检查脚本核对唯一
日志序列和真实屏幕颜色。回退成功仍记为 wgpu 路径未启动。

| 参数 | 注入 | 预期 |
| --- | --- | --- |
| 5 | 配置后创建非法 WGSL | GLES 品红 |
| 6 | 同 5，另拒绝 GLES 上下文 | 销毁上下文，重建普通 SDL 窗口，软件合成路径青色 |
| 7 | 清空可枚举后端 | GLES 品红 |
| 8 | 请求不可能的二维纹理上限 | GLES 品红 |
| 9 | 配置预检输入超限宽度 | GLES 品红 |

软件路径与内核一致，SDL 呈现器可使用硬件。测试只验证启动和呈现资源，
不启动脚本或测试混合，不处理 panic 后回退。

## 销毁同步

[Android 销毁约束](https://developer.android.com/reference/android/view/SurfaceHolder.Callback#surfaceDestroyed(android.view.SurfaceHolder))
要求回调返回前结束对持有者 Surface 的访问。wgpu-core 31.0.1 的 src/instance.rs
中 Surface::drop 调用 unconfigure_inner。wgpu-hal 的 src/vulkan/instance.rs
经 unconfigure 进入 src/vulkan/swapchain/native.rs 的 release_resources，执行
device_wait_idle。因此不把 SDL 属性中的原窗口交给交换链。

- UI 在父类 surfaceDestroyed 之前原子撤销代际，隐藏子图层并提交脱离父级的事务，
  释放本地控制句柄。独立图层允许在途调用完成，UI 无须等 GPU 或 SDLThread。
- SDLThread 在驱动调用之间核对代际，丢弃已撤销的帧。退出 Rust 后依次释放
  ANativeWindow、Java Surface 与全局引用。下一代可提前入队。队列有界，锁内不调用驱动。
- 仅独立宿主覆盖 joinSDLThreadOnDestroy()，由原有后台线程等待 SDLThread 结束
  再 nativeQuit。SDK 默认等待策略不变。此实验要求 API 29 以上，未改变正式 minSdk。
- 四次冷启分别在已取帧、重配后、提交后尚未呈现、请求呈现后 finish。前置代际通过
  隐藏与恢复 SurfaceView 重建。测试线程保留实际资源，等待撤销，最后一代还等待
  super.onDestroy 返回，然后故意延后 200 ms 释放。按日志顺序与数量验证清理，
  任一摘除或销毁耗时达到 200 ms 判失败。停点在驱动调用的边界，不代表注入了驱动挂死。
  测试用延时、同步点和截图不进入游戏。

Rust 工具链 1.96.0，依赖声明的最高最低版本为 1.87，未实测最低版本。
Cargo.lock 隔离于生产 staticlib。wgpu、raw-window-handle 与 pollster 可选 MIT，
依赖中另含 Apache-2.0、ISC、Zlib、Unicode-3.0 等条款。仅本地测试，若分发须按锁定版本
附对应许可与声明。探针原生目标 API 28，测试 APK 要求 API 29，不扩大 SDK 的兼容承诺。
