# macOS Metal 宿主（S9）

macOS arm64 桌面宿主，用 SDL3 提供 Cocoa 窗口/输入/音频，由既有 Rust 会话/调度器
驱动 C++ TVP 引擎，画面经共享 Rust presenter 的 wgpu Metal 后台上屏。macOS 变体
独立在根 `CMakeLists.txt` 的 Apple 分支与 `macos/` 中，可按提交整体撤回，不影响
Android 路径。

## 构建

需要 Xcode Command Line Tools（本机 Xcode 27.0 / SDK 27.0）、Rust 1.96.0 与
Homebrew 依赖：`sdl3`（3.4.16）、`ffmpeg`、`freetype`、`libpng`、`jpeg-turbo`、
`libvorbis`、`opusfile`、`webp`、`oniguruma`、`plutovg`、`glm`。

```sh
cmake -S . -B ../../krsdl3-build/S9/macos -DCMAKE_BUILD_TYPE=Release
cmake --build ../../krsdl3-build/S9/macos --target krkrsdl3_macos -j 8
```

Rust presenter/调度静态库由 CMake 的 `cargo build --locked --release --features
scheduler` 在构建目录 `cargo-presenter/` 中生成，并链接进单一可执行文件。

## 运行

```sh
./krkrsdl3_macos <game-dir-or-xp3> [-render=wgpu] -savedir=/path/to/savedata/
```

必须使用 wgpu Metal（默认即 wgpu；`-render=software` 不受支持）。游戏目录与单个
XP3 参数均支持。宿主的资源查找在可执行文件目录、`Res/` 与项目目录中尝试
`GetResourceStream`；存档写入 `-savedir` 指定的目录。

## 自动化（仅测试）

环境变量 `KR_MAC_AUTOMATION` 接受以 `;` 分隔的动作：

- `t,click,nx,ny`：向当前逻辑窗口推送鼠标移动+左键按下/抬起；`nx,ny` 为当前窗口
  逻辑坐标的 0..1 归一化值（窗口全屏/缩放后按当时尺寸换算）。
- `t,key,name`：推送一条 SDL 键盘按下/抬起（名称如 `return`、`space`）。
- `t,shot,path`：读取 presenter 最近一次提交的图层并重绘到离屏纹理，保存 PNG
  （不依赖系统录屏权限；若读回失败才回退 `CGWindowListCreateImage`）。
- `t,quit`：推送 `SDL_EVENT_QUIT`，走与关闭窗口相同的游戏退出确认流程。
- `t,resize,w,h`、`t,minimize`、`t,restore`：调整窗口尺寸/最小化/恢复，用于验证
  输出代际与后台恢复。

## 不支持的插件与限制

- 不编入 `krkrlive2d.cpp`、Live2D Cubism 绑定与 `krkrgles.cpp`：macOS 没有随仓库
  提交的已授权 arm64 `libLive2DCubismCore.a`，也不以空注册冒充 Live2D 通过；含
  Live2D 的场景在 macOS 上按缺失插件处理。
- 渲染仅支持 wgpu Metal；兼容的旧 OpenGL/GLES 宿主代码不参与 macOS 目标。
- 音频经 SDL3 每缓冲区的设备流转换/消费并统计队列以驱动 WaveSoundBuffer 状态与
  等待音效结束；pan 仅记录不施加声像，延迟查询返回 0。
- 宿主对话框使用 SDL 原生消息框/文本输入基础实现，未做 macOS 原生 IME 候选窗。
- 未做签名、公证、app bundle 与发布打包；仅作为开发/测试可执行文件运行。
