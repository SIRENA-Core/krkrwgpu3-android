// live2d_core.cpp
// Cubism Core 4（官方静态库 libLive2DCubismCore.a）实例化的最小封装。
// 仅 arm64-v8a 构建；moc3 以 in-place revive 方式加载，缓冲归本类所有。
#include "live2d_core.h"

#include <cstdlib>
#include <cstring>

#include "Live2DCubismCore.h"

namespace krkrwgpu3
{
namespace
{
void* AlignUp(void* p, size_t align)
{
    return reinterpret_cast<void*>((reinterpret_cast<uintptr_t>(p) + align - 1) &
                                   ~(uintptr_t)(align - 1));
}
csmMoc* ToMoc(void* p) { return static_cast<csmMoc*>(p); }
csmModel* ToModel(void* p) { return static_cast<csmModel*>(p); }
} // namespace

Live2DModelCore::~Live2DModelCore()
{
    Destroy();
}

bool Live2DModelCore::Load(const uint8_t* mocBytes, size_t size)
{
    Destroy();
    if (!mocBytes || size == 0)
        return false;

    // 1) 校验 moc3 版本（本游戏为 MOC3 v4，Core 5 支持 3.x~5.x）
    const csmMocVersion ver = csmGetMocVersion(mocBytes, (unsigned int)size);
    if (ver == csmMocVersion_Unknown)
        return false;

    // 2) 拷贝到 64 字节对齐缓冲并在原位 revive
    mocBase_ = std::malloc(size + csmAlignofMoc);
    if (!mocBase_)
        return false;
    mocSize_ = size;
    void* alignedMoc = AlignUp(mocBase_, csmAlignofMoc);
    std::memcpy(alignedMoc, mocBytes, size);
    moc_ = csmReviveMocInPlace(alignedMoc, (unsigned int)size);
    if (!moc_)
    {
        Destroy();
        return false;
    }

    // 3) 实例化模型到 16 字节对齐缓冲
    modelSize_ = csmGetSizeofModel(ToMoc(moc_));
    if (modelSize_ == 0)
    {
        Destroy();
        return false;
    }
    modelBase_ = std::malloc(modelSize_ + csmAlignofModel);
    if (!modelBase_)
    {
        Destroy();
        return false;
    }
    model_ = csmInitializeModelInPlace(ToMoc(moc_), AlignUp(modelBase_, csmAlignofModel),
                                       (unsigned int)modelSize_);
    if (!model_)
    {
        Destroy();
        return false;
    }

    // 4) 统计与画布
    paramCount_ = csmGetParameterCount(ToModel(model_));
    partCount_ = csmGetPartCount(ToModel(model_));
    drawableCount_ = csmGetDrawableCount(ToModel(model_));
    csmVector2 sizePx, originPx;
    csmReadCanvasInfo(ToModel(model_), &sizePx, &originPx, &ppu_);
    canvasW_ = sizePx.X;
    canvasH_ = sizePx.Y;
    canvasOriginX_ = originPx.X;
    canvasOriginY_ = originPx.Y;
    return true;
}

void Live2DModelCore::Destroy()
{
    // in-place：无 csmFree，释放我们自己的缓冲即可
    if (modelBase_)
    {
        std::free(modelBase_);
        modelBase_ = nullptr;
        model_ = nullptr;
    }
    if (mocBase_)
    {
        std::free(mocBase_);
        mocBase_ = nullptr;
        moc_ = nullptr;
    }
    paramCount_ = partCount_ = drawableCount_ = 0;
    canvasW_ = canvasH_ = ppu_ = 0;
}

int Live2DModelCore::GetParameterCount() const
{
    return model_ ? csmGetParameterCount(ToModel(model_)) : 0;
}
const char* Live2DModelCore::GetParameterId(int index) const
{
    if (!model_ || index < 0 || index >= paramCount_)
        return "";
    return csmGetParameterIds(ToModel(model_))[index];
}
float Live2DModelCore::GetParameterValue(int index) const
{
    if (!model_ || index < 0 || index >= paramCount_)
        return 0.0f;
    return csmGetParameterValues(ToModel(model_))[index];
}
void Live2DModelCore::SetParameterValue(int index, float value)
{
    if (!model_ || index < 0 || index >= paramCount_)
        return;
    csmGetParameterValues(ToModel(model_))[index] = value;
}
float Live2DModelCore::GetParameterMin(int index) const
{
    if (!model_ || index < 0 || index >= paramCount_)
        return 0.0f;
    return csmGetParameterMinimumValues(ToModel(model_))[index];
}
float Live2DModelCore::GetParameterMax(int index) const
{
    if (!model_ || index < 0 || index >= paramCount_)
        return 0.0f;
    return csmGetParameterMaximumValues(ToModel(model_))[index];
}
float Live2DModelCore::GetParameterDefault(int index) const
{
    if (!model_ || index < 0 || index >= paramCount_)
        return 0.0f;
    return csmGetParameterDefaultValues(ToModel(model_))[index];
}

int Live2DModelCore::GetPartCount() const
{
    return model_ ? csmGetPartCount(ToModel(model_)) : 0;
}
const char* Live2DModelCore::GetPartId(int index) const
{
    if (!model_ || index < 0 || index >= partCount_)
        return "";
    return csmGetPartIds(ToModel(model_))[index];
}

float Live2DModelCore::GetPartOpacity(int index) const
{
    if (!model_ || index < 0 || index >= partCount_)
        return 0.0f;
    return csmGetPartOpacities(ToModel(model_))[index];
}

void Live2DModelCore::SetPartOpacity(int index, float value)
{
    if (!model_ || index < 0 || index >= partCount_)
        return;
    csmGetPartOpacities(ToModel(model_))[index] = value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value);
}

int Live2DModelCore::GetDrawableCount() const
{
    return model_ ? csmGetDrawableCount(ToModel(model_)) : 0;
}
int Live2DModelCore::GetOffscreenCount() const
{
    return model_ ? csmGetOffscreenCount(ToModel(model_)) : 0;
}
const char* Live2DModelCore::GetDrawableId(int d) const
{
    if (!model_ || d < 0 || d >= drawableCount_)
        return "";
    return csmGetDrawableIds(ToModel(model_))[d];
}
int Live2DModelCore::GetDrawableVertexCount(int d) const
{
    if (!model_ || d < 0 || d >= drawableCount_)
        return 0;
    return csmGetDrawableVertexCounts(ToModel(model_))[d];
}
const float* Live2DModelCore::GetDrawableVertexPositions(int d) const
{
    if (!model_ || d < 0 || d >= drawableCount_)
        return nullptr;
    return (const float*)csmGetDrawableVertexPositions(ToModel(model_))[d];
}
const float* Live2DModelCore::GetDrawableVertexUvs(int d) const
{
    if (!model_ || d < 0 || d >= drawableCount_)
        return nullptr;
    return (const float*)csmGetDrawableVertexUvs(ToModel(model_))[d];
}
int Live2DModelCore::GetDrawableIndexCount(int d) const
{
    if (!model_ || d < 0 || d >= drawableCount_)
        return 0;
    return csmGetDrawableIndexCounts(ToModel(model_))[d];
}
const unsigned short* Live2DModelCore::GetDrawableIndices(int d) const
{
    if (!model_ || d < 0 || d >= drawableCount_)
        return nullptr;
    return csmGetDrawableIndices(ToModel(model_))[d];
}
int Live2DModelCore::GetDrawableMaskCount(int d) const
{
    if (!model_ || d < 0 || d >= drawableCount_)
        return 0;
    return csmGetDrawableMaskCounts(ToModel(model_))[d];
}
const int* Live2DModelCore::GetDrawableMasks(int d) const
{
    if (!model_ || d < 0 || d >= drawableCount_)
        return nullptr;
    return csmGetDrawableMasks(ToModel(model_))[d];
}
bool Live2DModelCore::IsDrawableInvertedMask(int d) const
{
    if (!model_ || d < 0 || d >= drawableCount_)
        return false;
    return (csmGetDrawableConstantFlags(ToModel(model_))[d] & csmIsInvertedMask) != 0;
}
bool Live2DModelCore::IsDrawableVisible(int d) const
{
    if (!model_ || d < 0 || d >= drawableCount_)
        return false;
    return (csmGetDrawableDynamicFlags(ToModel(model_))[d] & csmIsVisible) != 0;
}
bool Live2DModelCore::IsDrawableCulling(int d) const
{
    if (!model_ || d < 0 || d >= drawableCount_)
        return false;
    return (csmGetDrawableConstantFlags(ToModel(model_))[d] & csmIsDoubleSided) == 0;
}
float Live2DModelCore::GetDrawableOpacity(int d) const
{
    if (!model_ || d < 0 || d >= drawableCount_)
        return 0.0f;
    return csmGetDrawableOpacities(ToModel(model_))[d];
}
const float* Live2DModelCore::GetDrawableMultiplyColors(int d) const
{
    if (!model_ || d < 0 || d >= drawableCount_)
        return nullptr;
    // csmGetDrawableMultiplyColors 返回 csmVector4*，[d] 即第 d 个元素的指针
    return (const float*)&csmGetDrawableMultiplyColors(ToModel(model_))[d].X;
}
int Live2DModelCore::GetDrawableTextureIndex(int d) const
{
    if (!model_ || d < 0 || d >= drawableCount_)
        return -1;
    return csmGetDrawableTextureIndices(ToModel(model_))[d];
}
int Live2DModelCore::GetDrawableBlendMode(int d) const
{
    if (!model_ || d < 0 || d >= drawableCount_)
        return 0;
    // Core: 0=Normal 1=Additive 2=Multiplicative 3=Screen
    return csmGetDrawableBlendModes(ToModel(model_))[d];
}
const int* Live2DModelCore::GetDrawablePartIndices() const
{
    return model_ ? csmGetDrawableParentPartIndices(ToModel(model_)) : nullptr;
}
const int* Live2DModelCore::GetDrawableRenderOrders() const
{
    return model_ ? csmGetRenderOrders(ToModel(model_)) : nullptr;
}

float Live2DModelCore::GetCanvasWidth() const { return canvasW_; }
float Live2DModelCore::GetCanvasHeight() const { return canvasH_; }
float Live2DModelCore::GetPixelsPerUnit() const { return ppu_; }
float Live2DModelCore::GetCanvasOriginX() const { return canvasOriginX_; }
float Live2DModelCore::GetCanvasOriginY() const { return canvasOriginY_; }

void Live2DModelCore::Update()
{
    if (model_)
        csmUpdateModel(ToModel(model_));
}

void Live2DModelCore::ResetModel()
{
    if (!model_)
        return;
    const float* defs = csmGetParameterDefaultValues(ToModel(model_));
    if (defs)
        std::memcpy(csmGetParameterValues(ToModel(model_)), defs,
                    (size_t)paramCount_ * sizeof(float));
}
} // namespace krkrwgpu3
