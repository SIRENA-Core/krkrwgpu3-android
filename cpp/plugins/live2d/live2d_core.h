// live2d_core.h
// Cubism Core 4 实例封装：moc3 加载 → csmModel 实例 → 参数/Part/Drawable 查询与每帧更新。
// 内部仅持有不透明 handle，不向调用方暴露 Live2DCubismCore.h。
#pragma once
#include <cstdint>
#include <cstddef>
#include <vector>

namespace krkrsdl3
{
class Live2DModelCore
{
public:
    Live2DModelCore() = default;
    ~Live2DModelCore();
    Live2DModelCore(const Live2DModelCore&) = delete;
    Live2DModelCore& operator=(const Live2DModelCore&) = delete;

    // 用 .moc3 原始字节实例化模型（内部拷贝并对齐，调用后可释放传入缓冲）。成功返回 true。
    bool Load(const uint8_t* mocBytes, size_t size);

    // 参数
    int GetParameterCount() const;
    const char* GetParameterId(int index) const;
    float GetParameterValue(int index) const;
    void SetParameterValue(int index, float value);
    float GetParameterMin(int index) const;
    float GetParameterMax(int index) const;

    // Part
    int GetPartCount() const;
    const char* GetPartId(int index) const;

    // Drawable（每帧 Update 后取用）
    int GetDrawableCount() const;
    const char* GetDrawableId(int drawable) const;
    int GetDrawableVertexCount(int drawable) const;
    const float* GetDrawableVertexPositions(int drawable) const; // 每顶点 2 float (x,y)
    const float* GetDrawableVertexUvs(int drawable) const;       // 每顶点 2 float (u,v)
    int GetDrawableIndexCount(int drawable) const;
    const unsigned short* GetDrawableIndices(int drawable) const;
    float GetDrawableOpacity(int drawable) const;
    const float* GetDrawableMultiplyColors(int drawable) const;  // 4 float (R,G,B,A)
    int GetDrawableTextureIndex(int drawable) const;
    int GetDrawableBlendMode(int drawable) const; // 0=normal 1=add 2=multiply 3=screen
    const int* GetDrawableRenderOrders() const;   // 与 drawable 数等长，绘制排序用

    // 画布信息（像素）
    float GetCanvasWidth() const;
    float GetCanvasHeight() const;
    float GetPixelsPerUnit() const;

    // 每帧：按当前参数重算几何（参数设置后必须先 Update 再取 drawable）
    void Update();
    // 重置参数为默认值
    void ResetModel();
    // 释放
    void Destroy();

private:
    void* moc_ = nullptr;      // csmMoc*
    void* model_ = nullptr;    // csmModel*
    void* mocBase_ = nullptr;  // moc 缓冲原指针（含对齐偏移）
    void* modelBase_ = nullptr;
    size_t mocSize_ = 0;
    size_t modelSize_ = 0;
    int paramCount_ = 0;
    int partCount_ = 0;
    int drawableCount_ = 0;
    float canvasW_ = 0;
    float canvasH_ = 0;
    float ppu_ = 0;
};
} // namespace krkrsdl3