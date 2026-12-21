# macOS Metal 原生宿主

macOS arm64 桌面宿主，不使用第三方窗口/音频库：窗口与输入由 Cocoa/AppKit 提供，
画面由共享 Rust presenter 的 wgpu Metal 后端渲染到内容视图的 `CAMetalLayer`，
音频由 CoreAudio AudioUnit 输出，对话框/文件选择/输入法均为系统原生实现。既有
Rust 会话/调度器与 C++ TVP/TJS2/KAG 核心与 Android 版本共用。macOS 变体独立在
根 `CMakeLists.txt` 的 Apple 分支与 `macos/` 中，可按提交整体撤回，不影响 Android
路径。

## 构建

需要 Xcode Command Line Tools（本机 Xcode 27.0 / SDK 27.0）、Rust 1.96.0 与
Homebrew 依赖：`ffmpeg`、`freetype`、`libpng`、`jpeg-turbo`、`libvorbis`、
`opusfile`、`webp`、`oniguruma`、`plutovg`、`glm`。链接 Cocoa/Metal/QuartzCore/
AudioToolbox/CoreAudio/CoreGraphics/ImageIO/CoreVideo/Foundation/IOKit，
不链接 SDL3、OpenGL 或任何窗口/音频第三方运行库。`macos_platform.mm` 以 ARC 编译。

```sh
cmake -S . -B ../../krsdl3-build/S9/macos -DCMAKE_BUILD_TYPE=Release
cmake --build ../../krsdl3-build/S9/macos --target krkrwgpu3_macos -j 8
```

Rust presenter/调度静态库由 CMake 的 `cargo build --locked --release --features
scheduler` 在构建目录 `cargo-presenter/` 中生成，并链接进单一可执行文件。

## 运行

```sh
./krkrwgpu3_macos <game-dir-or-xp3> [-render=wgpu] -savedir=/path/to/savedata/
```

必须使用 wgpu Metal（默认即 wgpu；`-render=software` 不受支持）。游戏目录与单个
XP3 参数均支持。宿主的资源查找在可执行文件目录、`Res/` 与项目目录中尝试
`GetResourceStream`；存档写入 `-savedir` 指定的目录。

宿主行为：

- 窗口：`NSApplication` + 可缩放 `NSWindow`（默认 1280×720 逻辑点），内容视图
  为自定义 `NSView`（`NSTextInputClient`、first responder、鼠标移动 tracking
  area），wgpu 使用其 `CAMetalLayer`。窗口缩放/移动屏幕时按 `backingScaleFactor`
  计算像素尺寸，调用 `ResizeOutput` 并投递 `Resize` 事件。
- 生命周期：关闭按钮/`windowShouldClose`、Cmd+Q/`applicationShouldTerminate`
  都只投递 `Close` 事件进入游戏退出确认流程，不直接销毁窗口；最小化/
  `applicationDidHide` 投递 `EnterBackground`，恢复/`applicationDidUnhide`
  投递 `EnterForeground`。
- 输入：鼠标归一化坐标（左上原点）投递 `PointerMove/Down/Up`；键盘把 macOS
  硬件键码映射为引擎沿用的 USB/HID scancode（A–Z=4–29、0–9=30–39、
  Return=40、Escape=41、Backspace=42、Tab=43、Space=44、F1–F12=58–69、
  方向键 79–82，Return 的 keycode 为 `VK_RETURN`）；`keyDown` 经
  `interpretKeyEvents:` 驱动 `NSTextInputClient`，提交文本投递 `TextInput`，
  `TVPShowIME`/`TVPHideIME` 控制输入上下文与 first responder。
- 全屏：`TVPSetWindowFullscreen` 将现有窗口 frame 扩展到当前屏幕并同步输出
  尺寸（保持原 styleMask/level，避免重建 Metal 内容视图），退出全屏时恢复
  原 frame。
- 音频：每个 `iTVPSoundBuffer` 拥有一个 `kAudioUnitSubType_DefaultOutput`
  AudioUnit；源 PCM（8/16/32 位整型或 32 位浮点、1/2 声道）转换为交错 S16
  写入预分配环形缓冲，实时回调按块消费并应用音量/pan，维护
  `_submittedBytes/_consumedBytes/_blocks/_processedBlocks` 以驱动
  `WaveSoundBuffer` 状态、播放位置与等待音效结束；暂停为软件静音不消费队列，
  Stop/Reset 清队并递增代际，释放时停止并注销 AudioUnit，控制线程与回调共同持有对象，最后一个回调在后台队列安排析构。
  `TVPInitDirectSound`/`TVPUninitDirectSound` 幂等；打开失败记录
  `[KRKRWGPU3] audio open failed ...` 并返回空指针。
- 宿主 UI：`NSAlert` 消息/输入/菜单框（按传入按钮顺序返回下标或取消 -1），
  `NSOpenPanel`/`NSSavePanel` 文件与目录选择，同步在引擎主线程调用。

## 自动化（仅测试）

环境变量 `KR_MAC_AUTOMATION` 接受以 `;` 分隔、格式为 `t,type,args` 的动作
（动作在每轮事件泵/等待前按时间执行，直接投递引擎事件或调用原生窗口操作）：

- `t,click,nx,ny`：向当前逻辑窗口投递鼠标移动+左键按下/抬起；`nx,ny` 为当前
  窗口逻辑坐标的 0..1 归一化值（窗口全屏/缩放后按当时尺寸换算）。
- `t,key,name`：投递键盘按下/抬起（名称支持 `return`、`space`、`escape`、
  `tab`、`backspace`、`delete`、`f1`..`f12`、方向键及字母/数字等）。
- `t,shot,path`：读取 presenter 最近一次提交的图层并重绘到离屏纹理，保存 PNG
  （不依赖系统录屏权限；若读回失败才回退窗口截图）。
- `t,quit`：投递 `Close` 事件，走与关闭窗口相同的游戏退出确认流程。
- `t,resize,w,h`、`t,minimize`、`t,restore`：调整窗口尺寸/最小化/恢复，用于
  验证输出代际、Resize 事件与后台恢复。

## 不支持的插件与限制

- 不编入 `krkrlive2d.cpp`、Live2D Cubism 绑定与 `krkrgles.cpp`：macOS 没有随仓库
  提交的已授权 arm64 `libLive2DCubismCore.a`，也不以空注册冒充 Live2D 通过；含
  Live2D 的场景在 macOS 上按缺失插件处理。
- 渲染仅支持 wgpu Metal；兼容的旧 OpenGL/GLES 宿主代码不参与 macOS 目标。
- 音频通过 CoreAudio 每缓冲区 AudioUnit 输出，延迟查询返回 0；输入法候选窗
  位置基于视图左下角，未在游戏内绘制预编辑文本。
- 未做签名、公证、app bundle 与发布打包；仅作为开发/测试可执行文件运行。
