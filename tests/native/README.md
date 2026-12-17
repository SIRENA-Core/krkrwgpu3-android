# R6A.2 独立输出

仅测试 Android API 29+、arm64。全新临时 JNI 目录，JDK 17、NDK 28、SDK 35、
rustup 和闲置横屏设备。设置 ANDROID_NDK_HOME、ANDROID_SERIAL，在仓库根目录运行

```sh
export NATIVE_LIBS="$(mktemp -d)"
bash tests/native/build.sh
python3 -B tests/native/check.py --isolated
```

脚本要求测试包名未使用。安装后检查同一进程的四代输出，每次点击不同象限，
核对局部更新前后四处像素以及进程映射，最后卸载。原始截图仅在内存采样。
OutputLayer 向工作线程交付独立子图层的 Surface。UI 摘掉图层后，工作线程依次
销毁交换链、释放 ANativeWindow 和 Java Surface。JNI 桥仅属于测试包，不载入游戏。
