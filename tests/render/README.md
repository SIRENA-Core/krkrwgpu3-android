# krkrsdl3 真机渲染回归

这里的 `startup.tjs` 是自建 640×360 测试场景，左上红块、右下蓝块、中央白块每 33 ms 移动一次。用于检查方向、缩放、持续呈现和后台恢复。测试不依赖游戏资产。

## 构建隔离宿主

需要独立的 [TYN 工作区](https://github.com/SIRENA-Core/Tyranor-Next)，先按其构建说明准备 Siglus 等依赖。在 TYN 根目录执行以下命令，`KR` 指向本仓库的绝对路径。

```sh
export KR=/path/to/krsdl3-android
TYRANOR_APPLICATION_ID=com.tyranor.next.krprobe TYRANOR_APP_LABEL=KRProbe \
  ./gradlew -I "$KR/tests/render/tyn/probe.gradle" :app:assembleDebug --no-configuration-cache
```

初始化脚本只为该包名的 Debug 构建提供受 `android.permission.DUMP` 限制的测试入口，遇到已有 Debug Manifest 时停止。它会占用 TYN 默认 Debug 输出路径，结束后重新执行常规构建。APK 默认使用 TYN 锁定的 Release，**本地编译内核不会自动生效**。运行前核对待测包名、两库哈希与滤镜桥身份。

## 在一台设备上运行

使用空闲测试设备。先确认没有同名应用，再安装。不要覆盖已有安装。

```sh
export ANDROID_SERIAL='<设备序列号>'
P=com.tyranor.next.krprobe
adb shell pm path "$P"
adb install app/build/outputs/apk/debug/app-debug.apk
adb shell run-as "$P" mkdir -p files/fixture
adb shell -T run-as "$P" tee files/fixture/startup.tjs < "$KR/tests/render/startup.tjs" >/dev/null
adb shell am start -W -n "$P/probe.RenderTest"
```

默认走目录入口和 GLES。每组先正常退出，必要时仅对测试包执行 `adb shell am force-stop "$P"`，避免复用上次的单实例宿主。启动命令可追加以下布尔参数。

| 参数 | 测试路径 |
| --- | --- |
| `--ez sw true` | 软件合成，独立记录 SDL 呈现驱动 |
| `--ez cas true` | GLES + CAS + 性能浮层，检查滤镜实际状态。软件模式忽略 |
| `--ez archive true` | 仅从测试包私有目录 `files/sample/data.xp3` 启动自备合法副本，使用该目录独立的 `savedata/` |
| `--ez direct true` | 直接传入测试脚本路径，单独排查入口问题，不计入目录基线 |

需验证 ANGLE 时按[实施方案](../../docs/Android渲染兼容性与Vulkan后端实施方案.md)限定测试包并恢复系统原值。观察引擎的 `OpenGL Vendor` 和 `OpenGL Version`，不能只看配置值。脚本、日志和截图均不得包含或上传商业游戏内容。

## 采样与判读

画面稳定后使用 Python 3.9+，每条路径至少冷启动三次。采样期间保持前台，禁止触摸或切换应用。

```sh
python3 "$KR/tests/render/frame_intervals.py" --serial "$ANDROID_SERIAL" --seconds 60
```

脚本只读 SurfaceFlinger 的实际呈现时间戳，按最近秩报告相邻帧间隔和超过 100 ms 的次数。它面向约 30 fps 的连续动画，不测冷启动、GPU 执行耗时或静止画面。采样窗口两端没有后续帧的停顿不能由间隔统计发现。设备不提供有效时间戳、窗口重建、历史丢失或画面中断时丢弃该轮。

另测静止场景时仅在测试副本中将 `probeTimer.enabled` 设为 `false`，确认前后台切换后两角颜色正确。检查进程未重启、恢复后未重复执行启动脚本。测试结束后清理本次安装的隔离包，避免保留游戏副本。

## 本地候选库与故障注入

先按正常配置生成独立的 Android arm64 Ninja 构建目录。普通候选库不传注入参数。**仅在专用测试目录**配置以下选项，CMake 缓存会保留这些值。不要分发注入产物。

```sh
cmake -S "$KR" -B "$TEST_BUILD" \
  -DCMAKE_PROJECT_krkrsdl3_INCLUDE="$KR/tests/render/faults.cmake" -DRENDER_FAULT=2
cmake --build "$TEST_BUILD" --target krkrsdl3
```

隔离宿主首次成功启动解压运行库后，可在其私有目录临时替换内核。先确认本机文件和设备端临时文件的 SHA-256 一致再改名。每轮重新启动后再次核对文件，若被重新解压覆盖则该轮无效。保持 SDL3 和 TYN 的身份检查不变。只使用前文安装的测试包。

```sh
P=com.tyranor.next.krprobe
D=files/engine_runtime/krkrsdl3
adb shell am force-stop "$P"
adb shell -T run-as "$P" tee "$D/candidate" < "$TEST_BUILD/libkrkrsdl3.so" >/dev/null &&
  adb shell run-as "$P" chmod 400 "$D/candidate" &&
  test "$(shasum -a 256 "$TEST_BUILD/libkrkrsdl3.so" | cut -c1-64)" = \
       "$(adb shell run-as "$P" sha256sum "$D/candidate" | cut -c1-64)" &&
  adb shell run-as "$P" mv "$D/candidate" "$D/libkrkrsdl3.so"
```

链接器只包装内核对 SDL 的直接调用。每组使用新进程和自建场景。除第 4 组外使用默认 GLES。

| RENDER_FAULT | 模拟条件 | 预期 |
| --- | --- | --- |
| 1 | 初始化绑定失败 | 启动脚本前回退到软件合成 |
| 2 | 前三次交换失败 | 同场景恢复，另测静态场景 |
| 3 | 第 32 次交换后持续失败 | 有限重试后显示错误，可退出 |
| 4 | 软件呈现前两次失败 | 用 `--ez sw true` 启动后恢复 |
| 5 | 2 秒后读不到当前上下文 | 报错退出，停止使用旧资源 |
| 6 | 初始 700 ms 像素尺寸为零 | 等待有效尺寸后呈现 |
