# Cubism Core（vendored）

从 **Cubism SDK for Native 5 r.5**（live2d.com 官方下载）提取的 arm64 Android 静态库与头文件，
仅用于本地渲染 Live2D 动态CG（yanyun6krkr 等）。

- `include/Live2DCubismCore.h` — Core C API 头文件
- `lib/android/arm64-v8a/libLive2DCubismCore.a` — Android arm64-v8a 静态库
- 许可：**Live2D Proprietary Software 使用許諾契約書** 与 **Live2D Open Software 使用許諾契約書**
  （见 `LICENSE.md`，取自 SDK 的 Core/LICENSE.md）
  - 年营收 < 1000 万 JPY 的个人/小规模使用免 Release License
  - 禁止再分发 SDK 本体（本目录仅作为构建依赖随项目私有使用）

构建接入：见 `cpp/cmake_main.txt`（arm64-v8a 时链接本库）与 `cpp/plugins/CMakeLists.txt`
（`live2d/live2d_core.cpp` 仅在 arm64-v8a 参与编译）。