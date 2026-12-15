# Cubism Core 私有构建依赖

arm64-v8a 需要 Cubism SDK for Native 5 r.5。请从 [Live2D 官方下载页](https://www.live2d.com/sdk/download/native/) 获取授权副本，遵守[专有软件许可](LICENSE.md)。不要将 SDK 原件提交到公开仓库。

本地 CMake 配置时传入 `-DCUBISM_CORE_ROOT=/path/to/Core`，或将以下文件按原目录放在本目录下。其他 ABI 无需此依赖。

- `include/Live2DCubismCore.h`
- `lib/android/arm64-v8a/libLive2DCubismCore.a`

GitHub Actions 通过仅限 main 分支的 cubism-build 环境读取 CUBISM_DEPLOY_KEY。该密钥只读访问私有依赖库，工作流按完整提交号检出并校验 SHA256SUMS。升级时同步更新私库校验文件及工作流引用。不得将私库目录加入缓存、构建附件或 Release。
