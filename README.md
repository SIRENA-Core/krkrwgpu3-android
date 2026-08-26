# 介绍

专注 Android 平台的 SDL3 krkr-like 视觉小说引擎 Native SDK。本仓库只提供
Native 引擎、SDL3 Java glue、JNI 宿主和构建工具，不包含游戏库、独立启动器或
面向最终用户的 APK 产品层。

# 目录结构说明

```
📁android/    # Android Library/AAR 工程
├── 📁sdk/    # SDL3 Java glue、JNI 宿主与 Native 构建入口
📁cpp/        # 主要代码文件夹
├── 📁 core/ # 核心代码
    ├── 📁 archive/# 数据包格式相关代码
    ├── 📁 main/   # 引擎运行内核代码 窗体/事件循环/线程等
    ├── 📁 media/  # 媒体文件格式相关代码
        ├── 📁 font/      # 字体系统
        ├── 📁 image/     # 图片解码
        ├── 📁 movie/     # 视频解码
        ├── 📁 sound/     # 音频解码
    ├── 📁 msg/    # 调试信息/提示信息
    ├── 📁 render/ # 渲染相关代码
    ├── 📁 script/ # tjs2 native绑定代码
    ├── 📁 utils/  # 工具包
├── 📁 environ/ # Android、SDL3 和必要的 Unix 文件适配代码
├── 📁 plugins/ # 扩展插件代码
├── 📁 tjs2/    # tjs2语言内核代码
├── 📄 cmake_main.txt   # Android native 编译脚本
📁Res/   # 程序资源文件
📁script # Android 构建脚本
📁vcpkg/ # 自定义vcpkg依赖
📄.clang-format # 格式化代码风格定义文件
📄CMakeLists.txt/CMakePresets.json # CMake配置文件
📄vcpkg.json/vcpkg-configuration.json # vcpkg配置文件
```

# 依赖库说明

- oniguruma:用于tjs2语言内核的正则表达式匹配
- zlib:基础压缩算法
- ffmpeg:音视频解码
- libpng/libwebp/libjpeg-turbo:图片解码
- libvorbis/opusfile:音频解码
- freetype:字体渲染
- plutosvg:2D矢量图绘制
- sdl3/glad:Android SDL3 与 EGL/GLES 支持

使用说明：对于api稳定的库默认采用最新版本，对于api有较大改动的库采用能兼容的最高版本。

# 外部环境依赖

- cmake/ninja: native 构建工具
- vcpkg:包管理工具
- Android SDK/Android NDK:安卓构建工具链

# 构建

```bash
cd android
./gradlew :sdk:assembleRelease
```

主要产物：

```text
out/android/sdk/outputs/aar/sdk-release.aar
out/android/sdk/intermediates/cxx/RelWithDebInfo/*/obj/arm64-v8a/libSDL3.so
out/android/sdk/intermediates/cxx/RelWithDebInfo/*/obj/arm64-v8a/libkrkrsdl3.so
```

默认同时构建 `arm64-v8a` 与 `armeabi-v7a`。AAR 包含 SDL3 Java glue、
`KRKRActivity/KRKRCall`、引擎 assets 和对应 Native 库。

# 宿主集成

SDK 不向宿主应用注入 Activity、存储权限、FileProvider 或界面资源。宿主需要在
自己的 Manifest 中声明继承自 `org.tvp.krkrsdl3.KRKRActivity` 的 Activity，并以
`gameargs` extra 传入参数列表。列表首项是游戏启动文件，后续项目为 TVP 参数：

```kotlin
val args = arrayListOf(
    "/storage/emulated/0/game/data.xp3",
    "-render=opengl",
    "-savedir=/storage/emulated/0/game/savedata",
)
intent.putStringArrayListExtra(KRKRActivity.EXTRA_GAME_ARGS, args)
```

文件访问权限、存档目录策略、Activity 导出状态、屏幕方向和进程隔离均由宿主应用
自行决定。TyranorNext 当前采用独立 `:krkrsdl3` 进程并维护自己的宿主 Activity。

# 补充说明

当前分支已移除非 Android 平台和独立 Android 启动器入口，后续优化和兼容性排障
只围绕 Android Native SDK 展开。
