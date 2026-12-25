#include "DrawDeviceD3D.h"

#include "Platform.h"
#include "LayerManager.h"
#include "WindowIntf.h"
#include "tjsNativeLayer.h"
#include "TVPSystem.h"
#include "../motionplayer/BackendTexture2D.h"

#include <algorithm>


//---------------------------------------------------------------------------
// DrawDeviceD3D 实现
//---------------------------------------------------------------------------
namespace drawdevice
{

// 后端混合模式映射（Layer.type 常量 → 后端 SetBlendMode）
static int MapLayerTypeToBlendMode(int type)
{
    switch (type)
    {
        case 0: // ltBinder
        case 1: // ltOpaque
            return 2; // 覆盖
        case 2: // ltAlpha
            return 0;
        case 3: // ltAdditive
            return 3;
        case 5: // ltMultiplicative
            return 1;
        case 12: // ltAddAlpha
            return 3;
        default:
            return 0; // 其余类型近似 alpha（正确性由软件回退保证的场景极少）
    }
}

// Layer 合成方法 → 2D 网格混合模式（仿射四边形走 DrawMesh 时使用）
static int LayerToMeshBlendMode(int lbm)
{
    using namespace krkrwgpu3;
    switch (lbm)
    {
        case iTVPRenderBackend::LBM_COPY:
        case iTVPRenderBackend::LBM_ALPHA:
        case iTVPRenderBackend::LBM_CONSTALPHA:
            return 0;
        case iTVPRenderBackend::LBM_ADD:
            return 3;
        case iTVPRenderBackend::LBM_MUL:
        case iTVPRenderBackend::LBM_MUL_HDA:
            return 1;
        default:
            return 0;
    }
}

// ===========================================================================
// 构造 / 析构
// ===========================================================================
DrawDeviceD3D::DrawDeviceD3D(tjs_int w, tjs_int h) : Width(w), Height(h)
{
    ScreenW = w;
    ScreenH = h;
    EnsureBackend();

    // 注意：不切换全局渲染管理器——Layer 树保持完全软渲染
    // （tjsNativeLayer 无 GPU 路径），以保证与渲染基准一致；
    // GPU 加速只发生在独立 D3D 层（D3DLayer）与合成目标上。
}

DrawDeviceD3D::~DrawDeviceD3D()
{
    windowLoan.Reset();
    if (Backend)
    {
        if (WindowTexture)
            Backend->DestroyWindowTexture(WindowTexture);
        if (CompositeTarget)
            Backend->DestroyTarget(CompositeTarget);
        if (PrevCompositeTarget)
            Backend->DestroyTarget(PrevCompositeTarget);
        if (ScratchTexture)
            Backend->DestroyTexture(ScratchTexture);
    }
    for (auto& kv : Modules)
        delete kv.second;
    Modules.clear();
    for (auto& mi : Managers)
    {
        if (Backend && mi.ScratchTexture)
            Backend->DestroyTexture(mi.ScratchTexture);
        mi.ScratchTexture = nullptr;
        if (mi.Manager)
            mi.Manager->Release();
    }
    Managers.clear();
}

void DrawDeviceD3D::Destruct()
{
    delete this;
}

void DrawDeviceD3D::EnsureBackend()
{
    if (!Backend)
        Backend = krkrwgpu3::TVPGetRenderBackend();
}

bool DrawDeviceD3D::NeedsWindowUpload() const
{
    return Backend && !Backend->Capabilities().sampleTargetAsWindow;
}

// ===========================================================================
// iTVPDrawDevice —— 窗口 / 输入转发
// ===========================================================================
void DrawDeviceD3D::SetWindowInterface(iTVPWindow* window)
{
    Window = window;
}

void DrawDeviceD3D::AddLayerManager(iTVPLayerManager* manager)
{
    ManagerInfo info;
    info.Manager = manager;
    info.Primary = manager->GetPrimaryLayer();
    manager->AddRef();
    manager->SetDesiredLayerType(ltOpaque);
    Managers.push_back(info);
}

void DrawDeviceD3D::RemoveLayerManager(iTVPLayerManager* manager)
{
    for (auto it = Managers.begin(); it != Managers.end(); ++it)
    {
        if (it->Manager == manager)
        {
            if (Backend && it->ScratchTexture)
                Backend->DestroyTexture(it->ScratchTexture);
            it->ScratchTexture = nullptr;
            it->Manager->Release();
            Managers.erase(it);
            break;
        }
    }
}

void DrawDeviceD3D::GetSrcSize(tjs_int& w, tjs_int& h)
{
    w = Width;
    h = Height;
}

void DrawDeviceD3D::NotifyLayerResize(iTVPLayerManager* manager)
{
    if (Window)
        Window->NotifySrcResize();
}

void DrawDeviceD3D::NotifyLayerImageChange(iTVPLayerManager* manager)
{
    // 层内容变化 → 请求窗口更新（与 tTVPBasicDrawDevice 行为一致），
    // 否则 UpdateContent 不会触发，画面不会刷新
    if (Window)
        Window->RequestUpdate();
}

void DrawDeviceD3D::OnClick(tjs_int x, tjs_int y)
{
    if (LayerManagerIndex < Managers.size())
        Managers[LayerManagerIndex].Manager->NotifyClick(x, y);
}
void DrawDeviceD3D::OnDoubleClick(tjs_int x, tjs_int y)
{
    if (LayerManagerIndex < Managers.size())
        Managers[LayerManagerIndex].Manager->NotifyDoubleClick(x, y);
}
void DrawDeviceD3D::OnMouseDown(tjs_int x, tjs_int y, tTVPMouseButton mb, tjs_uint32 flags)
{
    if (LayerManagerIndex < Managers.size())
        Managers[LayerManagerIndex].Manager->NotifyMouseDown(x, y, mb, flags);
}
void DrawDeviceD3D::OnMouseUp(tjs_int x, tjs_int y, tTVPMouseButton mb, tjs_uint32 flags)
{
    if (LayerManagerIndex < Managers.size())
        Managers[LayerManagerIndex].Manager->NotifyMouseUp(x, y, mb, flags);
}
void DrawDeviceD3D::OnMouseMove(tjs_int x, tjs_int y, tjs_uint32 flags)
{
    if (LayerManagerIndex < Managers.size())
        Managers[LayerManagerIndex].Manager->NotifyMouseMove(x, y, flags);
}
void DrawDeviceD3D::OnReleaseCapture()
{
    if (LayerManagerIndex < Managers.size())
        Managers[LayerManagerIndex].Manager->ReleaseCapture();
}
void DrawDeviceD3D::OnMouseOutOfWindow()
{
    if (LayerManagerIndex < Managers.size())
        Managers[LayerManagerIndex].Manager->NotifyMouseOutOfWindow();
}
void DrawDeviceD3D::OnKeyDown(tjs_uint key, tjs_uint32 shift)
{
    if (LayerManagerIndex < Managers.size())
        Managers[LayerManagerIndex].Manager->NotifyKeyDown(key, shift);
}
void DrawDeviceD3D::OnKeyUp(tjs_uint key, tjs_uint32 shift)
{
    if (LayerManagerIndex < Managers.size())
        Managers[LayerManagerIndex].Manager->NotifyKeyUp(key, shift);
}
void DrawDeviceD3D::OnKeyPress(tjs_uint16 key)
{
    if (LayerManagerIndex < Managers.size())
        Managers[LayerManagerIndex].Manager->NotifyKeyPress(key);
}
void DrawDeviceD3D::OnMouseWheel(tjs_uint32 shift, tjs_int delta, tjs_int x, tjs_int y)
{
    if (LayerManagerIndex < Managers.size())
        Managers[LayerManagerIndex].Manager->NotifyMouseWheel(shift, delta, x, y);
}
void DrawDeviceD3D::OnTouchDown(tjs_real x, tjs_real y, tjs_real cx, tjs_real cy, tjs_uint32 id)
{
    if (LayerManagerIndex < Managers.size())
        Managers[LayerManagerIndex].Manager->NotifyTouchDown(x, y, cx, cy, id);
}
void DrawDeviceD3D::OnTouchUp(tjs_real x, tjs_real y, tjs_real cx, tjs_real cy, tjs_uint32 id)
{
    if (LayerManagerIndex < Managers.size())
        Managers[LayerManagerIndex].Manager->NotifyTouchUp(x, y, cx, cy, id);
}
void DrawDeviceD3D::OnTouchMove(tjs_real x, tjs_real y, tjs_real cx, tjs_real cy, tjs_uint32 id)
{
    if (LayerManagerIndex < Managers.size())
        Managers[LayerManagerIndex].Manager->NotifyTouchMove(x, y, cx, cy, id);
}
void DrawDeviceD3D::OnTouchScaling(tjs_real startdist, tjs_real curdist, tjs_real cx, tjs_real cy, tjs_int flag)
{
    if (LayerManagerIndex < Managers.size())
        Managers[LayerManagerIndex].Manager->NotifyTouchScaling(startdist, curdist, cx, cy, flag);
}
void DrawDeviceD3D::OnTouchRotate(tjs_real startangle, tjs_real curangle, tjs_real dist, tjs_real cx, tjs_real cy, tjs_int flag)
{
    if (LayerManagerIndex < Managers.size())
        Managers[LayerManagerIndex].Manager->NotifyTouchRotate(startangle, curangle, dist, cx, cy, flag);
}
void DrawDeviceD3D::OnMultiTouch()
{
    if (LayerManagerIndex < Managers.size())
        Managers[LayerManagerIndex].Manager->NotifyMultiTouch();
}
void DrawDeviceD3D::RecheckInputState()
{
    if (LayerManagerIndex < Managers.size())
        Managers[LayerManagerIndex].Manager->RecheckInputState();
}
void DrawDeviceD3D::SetDefaultMouseCursor(iTVPLayerManager* manager)
{
    if (Window)
        Window->SetDefaultMouseCursor();
}
void DrawDeviceD3D::SetMouseCursor(iTVPLayerManager* manager, tjs_int cursor)
{
    if (Window)
        Window->SetMouseCursor(cursor);
}
void DrawDeviceD3D::GetCursorPos(iTVPLayerManager* manager, tjs_int& x, tjs_int& y)
{
    if (Window)
        Window->GetCursorPos(x, y);
}
void DrawDeviceD3D::SetCursorPos(iTVPLayerManager* manager, tjs_int x, tjs_int y)
{
    if (Window)
        Window->SetCursorPos(x, y);
}
void DrawDeviceD3D::SetHintText(iTVPLayerManager* manager, iTJSDispatch2* sender, const ttstr& text)
{
    if (Window)
        Window->SetHintText(sender, text);
}
void DrawDeviceD3D::WindowReleaseCapture(iTVPLayerManager* manager)
{
    if (Window)
        Window->WindowReleaseCapture();
}
void DrawDeviceD3D::SetAttentionPoint(iTVPLayerManager* manager, tTJSNI_BaseLayer* layer, tjs_int l, tjs_int t)
{
    if (Window)
        Window->SetAttentionPoint(layer, l, t);
}
void DrawDeviceD3D::DisableAttentionPoint(iTVPLayerManager* manager)
{
    if (Window)
        Window->DisableAttentionPoint();
}
void DrawDeviceD3D::SetImeMode(iTVPLayerManager* manager, tTVPImeMode mode)
{
    if (Window)
        Window->SetImeMode(mode);
}
void DrawDeviceD3D::ResetImeMode(iTVPLayerManager* manager)
{
    if (Window)
        Window->ResetImeMode();
}
tTJSNI_BaseLayer* DrawDeviceD3D::GetPrimaryLayer()
{
    if (LayerManagerIndex < Managers.size())
        return Managers[LayerManagerIndex].Primary;
    return nullptr;
}
tTJSNI_BaseLayer* DrawDeviceD3D::GetFocusedLayer()
{
    if (LayerManagerIndex < Managers.size())
        return Managers[LayerManagerIndex].Manager->GetFocusedLayer();
    return nullptr;
}
void DrawDeviceD3D::SetFocusedLayer(tTJSNI_BaseLayer* layer)
{
    if (LayerManagerIndex < Managers.size())
        Managers[LayerManagerIndex].Manager->SetFocusedLayer(layer);
}
void DrawDeviceD3D::DumpLayerStructure()
{
    for (auto& mi : Managers)
        if (mi.Manager)
            mi.Manager->DumpLayerStructure();
}

// ===========================================================================
// 合成与呈现
// ===========================================================================
void DrawDeviceD3D::DrawQuadTo(void* target,
                               void* srcTexture,
                               float x,
                               float y,
                               float w,
                               float h,
                               int blendMode,
                               float opacity,
                               const float matrix[16])
{
    if (!Backend || !target || !srcTexture)
        return;
    float l = x, t = y, r = x + w, b = y + h;
    float cx0 = l, cy0 = t, cx1 = r, cy1 = t, cx2 = r, cy2 = b, cx3 = l, cy3 = b;
    if (matrix)
    {
        // 2D 仿射：x' = m0*x + m4*y + m12; y' = m1*x + m5*y + m13
        cx0 = matrix[0] * l + matrix[4] * t + matrix[12];
        cy0 = matrix[1] * l + matrix[5] * t + matrix[13];
        cx1 = matrix[0] * r + matrix[4] * t + matrix[12];
        cy1 = matrix[1] * r + matrix[5] * t + matrix[13];
        cx2 = matrix[0] * r + matrix[4] * b + matrix[12];
        cy2 = matrix[1] * r + matrix[5] * b + matrix[13];
        cx3 = matrix[0] * l + matrix[4] * b + matrix[12];
        cy3 = matrix[1] * l + matrix[5] * b + matrix[13];
    }
    // 混合模式 → Layer 合成方法（软件 RenderManager 语义）：
    //   2（覆盖）→ LBM_COPY；0（alpha）→ LBM_ALPHA；1（乘）→ LBM_MUL；
    //   3（加）→ LBM_ADD
    int lbm = krkrwgpu3::iTVPRenderBackend::LBM_ALPHA;
    switch (blendMode)
    {
        case 2:
            lbm = krkrwgpu3::iTVPRenderBackend::LBM_COPY;
            break;
        case 1:
            lbm = krkrwgpu3::iTVPRenderBackend::LBM_MUL;
            break;
        case 3:
            lbm = krkrwgpu3::iTVPRenderBackend::LBM_ADD;
            break;
        default:
            lbm = krkrwgpu3::iTVPRenderBackend::LBM_ALPHA;
            break;
    }
    Backend->SetTarget(target);
    Backend->ClearTarget(false);
    Backend->LayerSetBlend(lbm, opacity, nullptr);
    if (matrix)
    {
        // 仿射四边形：走网格路径（Layer 合成仅支持矩形）
        float tw = (float)Width, th = (float)Height;
        // wgpu 目标由窗口直接采样（sampleTargetAsWindow），物理行序为自上而下；
        // DrawMesh 的 NDC 约定以 y=-1 为顶，因此 wgpu 上需翻转 Y。
        const float ySign = Backend->Capabilities().sampleTargetAsWindow ? -1.0f : 1.0f;
        float v[16] = {
            cx0 / tw * 2.f, ySign * cy0 / th * 2.f, 0.f, 0.f, //
            cx1 / tw * 2.f, ySign * cy1 / th * 2.f, 1.f, 0.f, //
            cx2 / tw * 2.f, ySign * cy2 / th * 2.f, 1.f, 1.f, //
            cx3 / tw * 2.f, ySign * cy3 / th * 2.f, 0.f, 1.f, //
        };
        uint16_t idx[] = {0, 1, 2, 2, 3, 0};
        Backend->SetBlendMode(LayerToMeshBlendMode(lbm), nullptr);
        Backend->DrawMesh(v, 4, idx, 6, srcTexture, opacity);
    }
    else
    {
        Backend->LayerDrawRect(srcTexture, l, t, r - l, b - t);
    }
}

void DrawDeviceD3D::ComposeLayerManager(int index, void* target)
{
    if (index < 0 || index >= (tjs_int)Managers.size())
        return;
    iTVPLayerManager* mgr = Managers[index].Manager;
    if (!mgr || !Backend)
        return;
    // 合成图层树到 DrawBuffer（FrontBuff）：
    //  1) 先清为全透明 0,0,0,0 —— 空区域不留不透明黑（uibase 等独立 primary 的
    //     DrawBuffer 初始为 0xFF000000，直接整幅 LBM_COPY 上传会得到"黑白表面"）；
    //  2) SetHoldAlpha(false) —— ltAlpha 图层以 bmAlphaOnAlpha（src-over，写入 alpha）
    //     合成，而不是 bmAlpha（保持目标 alpha=255 的不透明叠加）；
    //  3) 强制全矩形失效重绘 —— 否则旧帧内容残留在 DrawBuffer 里与本次绘制重叠。
    // 结果：DrawBuffer 的透明区域在 GPU 侧用 LBM_ALPHA 上传，露出下层
    // （D3D 世界层）内容。
    tTVPLayerManager* lm = dynamic_cast<tTVPLayerManager*>(mgr);
    if (!lm)
        return;
    // 多层 / D3D 世界层路径：透明 DrawBuffer，透明区域露出下层 D3D 图层。
    lm->SetHoldAlpha(false);
    tTVPBaseTexture* buf = lm->GetOrCreateDrawBuffer();
    if (!buf)
        return;
    tjs_int pw = buf->GetWidth(), ph = buf->GetHeight();
    buf->Fill(tTVPRect(0, 0, pw, ph), 0x00000000);
    mgr->RequestInvalidation(tTVPRect(0, 0, pw, ph));
    mgr->UpdateToDrawDevice();

    iTVPTexture2D* tex = buf->GetTexture();
    if (!tex)
        return;
    // DrawBuffer（软渲染位图）作为贴图画到合成目标（带 alpha）：
    // Layer 树在 CPU 上精细合成后，每帧只做一次 CPU→GPU 上传
    void* srcTex = nullptr;
    int bufW = tex->GetWidth(), bufH = tex->GetHeight();
    {
        // 软件贴图：读 CPU 像素 → 上传后端一般贴图
        tjs_uint8* data = nullptr;
        tjs_int pitch = 0;
        tex->GetTextureData(&data, pitch);
        if (data && bufW > 0 && bufH > 0)
        {
            if (!ScratchTexture)
                ScratchTexture = Backend->CreateTexture(bufW, bufH);
            if (ScratchTexture)
            {
                if (Backend->UpdateTexture(ScratchTexture, data, bufW, bufH, pitch))
                    srcTex = ScratchTexture;
            }
        }
    }

    if (srcTex)
        // mode 0 = LBM_ALPHA：透明区域露出下层（D3D 世界层等）
        DrawQuadTo(target, srcTex, 0, 0, (float)Width, (float)Height, 0, 1.0f);
}

//---------------------------------------------------------------------------
// 单主图层快速路径（DrawDeviceD2D 兼容 / 普通单页 KAG，无 D3DLayer）：
// - DrawBuffer 保持不透明（HoldAlpha=true），不每帧清零、不强制全幅失效；
// - 只读取 layer manager 的脏区 / 全量上传标志，把变化区域更新到窗口纹理；
// - 画面尺寸采用游戏主图层实际尺寸（1920x1080），避免 4K 物理屏全幅 CPU 上传；
// - 窗口纹理走 CreateWindowTexture + 脏区 UpdateWindowTexture，再交给 wgpu 呈现。
//---------------------------------------------------------------------------
void DrawDeviceD3D::ComposeSingleOpaqueManager()
{
    if (Managers.empty())
        return;
    iTVPLayerManager* mgr = Managers[0].Manager;
    tTVPLayerManager* lm = dynamic_cast<tTVPLayerManager*>(mgr);
    if (!lm)
        return;
    lm->SetHoldAlpha(true);
    tTVPBaseTexture* buf = lm->GetOrCreateDrawBuffer();
    if (!buf)
        return;
    tjs_int w = buf->GetWidth(), h = buf->GetHeight();
    if (w <= 0 || h <= 0)
        return;

    if (Width != w || Height != h)
    {
        Width = w;
        Height = h;
        if (WindowTexture)
        {
            windowLoan.Reset();
            Backend->DestroyWindowTexture(WindowTexture);
            WindowTexture = nullptr;
        }
    }
    // 首次创建（或尺寸变化重建）时完整失效一次；之后只处理图层自身脏区。
    if (!WindowTexture)
        mgr->RequestInvalidation(tTVPRect(0, 0, w, h));
    mgr->UpdateToDrawDevice();

    bool fullUpload = false;
    tTVPDrawBufferUploadReason reason = dburNone;
    fullUpload = lm->ConsumeFullDrawBufferUpload(reason);
    tTVPRect dirtyRect;
    bool hasDirty = lm->ConsumeDrawBufferUpdateRect(dirtyRect);

    if (!WindowTexture)
    {
        WindowTexture = Backend->CreateWindowTexture(w, h);
        if (!WindowTexture)
            return;
        fullUpload = true;
    }

    iTVPTexture2D* tex = buf->GetTexture();
    if (!tex)
        return;
    tjs_uint8* data = nullptr;
    tjs_int pitch = 0;
    tex->GetTextureData(&data, pitch);
    if (!data || pitch <= 0)
        return;

    bool updated = false;
    if (fullUpload)
    {
        updated = Backend->UpdateWindowTexture(WindowTexture, data, w, h, pitch, 0, 0, w, h);
        if (!updated)
            mgr->RequestInvalidation(tTVPRect(0, 0, w, h));
    }
    else if (hasDirty)
    {
        const int x0 = std::max(0, (int)dirtyRect.left);
        const int y0 = std::max(0, (int)dirtyRect.top);
        const int x1 = std::min((int)w, (int)dirtyRect.right);
        const int y1 = std::min((int)h, (int)dirtyRect.bottom);
        if (x1 > x0 && y1 > y0)
        {
            updated = Backend->UpdateWindowTexture(WindowTexture, data, w, h, pitch, x0, y0,
                                                   x1 - x0, y1 - y0);
            if (!updated)
                mgr->RequestInvalidation(tTVPRect(x0, y0, x1, y1));
        }
    }
    if (updated)
        krkrwgpu3::TVPRequestPresent();
}

// 绘制单个 D3D 层（Back/Front 平面共用）。
// D3D 层是 GPU 直通的"图层"，混合语义走渲染后端的 Layer 合成路径
// （软件 RenderManager bm* 语义，与普通 Layer 的合成基准一致）；
// 带仿射矩阵时退回网格路径（近似混合）。
static void DrawD3DLayerPictures(DrawDeviceD3D* dev, void* target, D3DLayer* layer,
                                 float offsetX, float offsetY)
{
    if (!dev || !layer)
        return;
    krkrwgpu3::iTVPRenderBackend* backend = dev->GetBackend();
    if (!backend)
        return;
    for (auto* pic : layer->Pictures)
    {
        if (!pic || !pic->Image || !pic->Image->Texture)
            continue;
        int mode = MapLayerTypeToBlendMode(pic->blendMode);
        int lbm = krkrwgpu3::iTVPRenderBackend::LBM_ALPHA;
        switch (mode)
        {
            case 2:
                lbm = krkrwgpu3::iTVPRenderBackend::LBM_COPY;
                break;
            case 3:
                lbm = krkrwgpu3::iTVPRenderBackend::LBM_ADD;
                break;
            case 1:
                lbm = krkrwgpu3::iTVPRenderBackend::LBM_MUL;
                break;
            default:
                lbm = krkrwgpu3::iTVPRenderBackend::LBM_ALPHA;
                break;
        }
        float opa = (float)pic->opacity / 255.0f;
        const float* m = layer->Matrix;
        const float sw = (float)pic->Image->Width, sh = (float)pic->Image->Height;
        if (sw <= 0.0f || sh <= 0.0f)
            continue;
        float tw = (float)dev->GetWidth(), th = (float)dev->GetHeight();
        // wgpu 目标的物理行序为自上而下；DrawMesh 的 NDC 约定以 y=-1 为顶，
        // 需要翻转 Y 才能让图片在直接采样呈现的合成目标里正向落位。
        const float ySign = backend->Capabilities().sampleTargetAsWindow ? -1.0f : 1.0f;

        backend->SetTarget(target);
        backend->ClearTarget(false);

        auto drawRange = [&](float srcX, float srcY, float srcW, float srcH,
                             float dstX, float dstY, float dstW, float dstH) {
            if (srcW <= 0.0f || srcH <= 0.0f)
                return;
            float u0 = srcX / sw, v0 = srcY / sh;
            float u1 = (srcX + srcW) / sw, v1 = (srcY + srcH) / sh;

            float l = dstX, t = dstY, r = dstX + dstW, b = dstY + dstH;
            float cx0 = m[0] * l + m[4] * t + m[12];
            float cy0 = m[1] * l + m[5] * t + m[13];
            float cx1 = m[0] * r + m[4] * t + m[12];
            float cy1 = m[1] * r + m[5] * t + m[13];
            float cx2 = m[0] * r + m[4] * b + m[12];
            float cy2 = m[1] * r + m[5] * b + m[13];
            float cx3 = m[0] * l + m[4] * b + m[12];
            float cy3 = m[1] * l + m[5] * b + m[13];
            float v[16] = {
                cx0 / tw * 2.f, ySign * cy0 / th * 2.f, u0, v0, //
                cx1 / tw * 2.f, ySign * cy1 / th * 2.f, u1, v0, //
                cx2 / tw * 2.f, ySign * cy2 / th * 2.f, u1, v1, //
                cx3 / tw * 2.f, ySign * cy3 / th * 2.f, u0, v1, //
            };
            uint16_t idx[] = {0, 1, 2, 2, 3, 0};
            backend->SetBlendMode(LayerToMeshBlendMode(lbm), nullptr);
            backend->DrawMesh(v, 4, idx, 6, pic->Image->Texture, opa);
        };

        if (!pic->ImageRanges.empty())
        {
            // 4 参 assignImageRange(left, top, right, bottom)：图像区域同时按
            // 层内容坐标贴图，叠加 Coord 偏移。
            for (const auto& range : pic->ImageRanges)
            {
                float rw = (float)(range.right - range.left);
                float rh = (float)(range.bottom - range.top);
                drawRange((float)range.left, (float)range.top, rw, rh,
                          (float)range.left + pic->CoordX + offsetX,
                          (float)range.top + pic->CoordY + offsetY, rw, rh);
            }
        }
        else
        {
            float px = (float)pic->DstX + pic->CoordX + offsetX;
            float py = (float)pic->DstY + pic->CoordY + offsetY;
            drawRange((float)pic->SrcX, (float)pic->SrcY,
                      (float)pic->SrcW, (float)pic->SrcH,
                      px, py, (float)pic->SrcW, (float)pic->SrcH);
        }
    }
}

void DrawDeviceD3D::RenderFrame()
{
    EnsureBackend();
    if (!Backend)
        return;

    if (IsBlank())
    {
        if (CompositeTarget)
        {
            Backend->SetTarget(CompositeTarget);
            Backend->ClearTarget(true);
        }
        return;
    }

    // 无 D3D 层的普通单页 KAG（含 DrawDeviceD2D 兼容路径）：走增量脏区快速路径。
    if (Managers.size() == 1 && D3DLayers.empty())
    {
        ComposeSingleOpaqueManager();
        return;
    }

    // 合成目标（虚拟屏幕尺寸）；primary 尺寸变化时重建
    if (!CompositeTarget || CompositeTargetWidth != Width || CompositeTargetHeight != Height)
    {
        if (CompositeTarget)
        {
            Backend->DestroyTarget(CompositeTarget);
            CompositeTarget = nullptr;
        }
        CompositeTarget = Backend->CreateTarget(Width, Height);
        CompositeTargetWidth = Width;
        CompositeTargetHeight = Height;
    }
    if (!CompositeTarget)
    {
        TVPConsoleLog("D3D RenderFrame: no composite target");
        return;
    }

    // 读取各 primary Layer 的 D3D 排序属性（与 D3DLayer 共用）
    struct PrimaryProps
    {
        tjs_int frontIndex = 0;
        tjs_int backIndex = 0;
        tjs_int drawPlane = 0;
        tjs_int type = 0;
        tjs_int opacity = 255;
        tjs_int offsetX = 0;
        tjs_int offsetY = 0;
        bool visible = true;
        bool textureReady = false;
    };
    auto readProp = [](iTJSDispatch2* obj, const tjs_char* name, tTJSVariant& out) -> bool {
        if (!obj)
            return false;
        tTJSVariant v;
        tjs_error er = obj->PropGet(TJS_MEMBERMUSTEXIST, name, nullptr, &v, obj);
        if (TJS_FAILED(er))
            return false;
        out = v;
        return true;
    };
    auto readInt = [&](iTJSDispatch2* obj, const tjs_char* name, tjs_int def) -> tjs_int {
        tTJSVariant v;
        if (!readProp(obj, name, v) || v.Type() == tvtVoid)
            return def;
        return (tjs_int)v;
    };
    auto readBool = [&](iTJSDispatch2* obj, const tjs_char* name, bool def) -> bool {
        tTJSVariant v;
        if (!readProp(obj, name, v) || v.Type() == tvtVoid)
            return def;
        return v.operator bool();
    };
    std::vector<PrimaryProps> primaryProps(Managers.size());
    bool useD3DOrderedComposition = false;
    for (size_t i = 0; i < Managers.size(); ++i)
    {
        PrimaryProps p;
        iTJSDispatch2* owner =
            Managers[i].Primary ? Managers[i].Primary->GetOwnerNoAddRef() : nullptr;
        if (owner)
        {
            p.frontIndex = readInt(owner, TJS_N("frontIndex"), 0);
            p.backIndex = readInt(owner, TJS_N("backIndex"), 0);
            p.drawPlane = readInt(owner, TJS_N("drawPlane"), 0) & 3;
            p.type = readInt(owner, TJS_N("type"), 0);
            p.opacity = readInt(owner, TJS_N("drawOpacity"), 255);
            p.offsetX = readInt(owner, TJS_N("offsetX"), 0);
            p.offsetY = readInt(owner, TJS_N("offsetY"), 0);
            p.visible = readBool(owner, TJS_N("drawvisible"), true);
        }
        else
        {
            p.visible = false;
        }
        if (p.drawPlane != 0)
            useD3DOrderedComposition = true;
        primaryProps[i] = p;
    }

    if (!useD3DOrderedComposition)
    {
        // 旧路径兼容：脚本未给 primary Layer 设置 drawPlane/frontIndex/backIndex 属性时，
        // 继续按 LayerDrawIndex / layerManagerIndex 选择单个 LayerManager 合成。
        Backend->SetTarget(CompositeTarget);
        Backend->ClearTarget(true);

        std::vector<D3DLayer*> backLayers, frontLayers;
        for (auto* l : D3DLayers)
        {
            if (!l)
                continue;
            if (l->getDrawPlane() == D3DLayer::DrawPlaneBack)
                backLayers.push_back(l);
            else
                frontLayers.push_back(l);
        }
        auto sortByIndex = [](std::vector<D3DLayer*>& v) {
            std::stable_sort(v.begin(), v.end(),
                             [](D3DLayer* a, D3DLayer* b) {
                                 return a->getFrontIndex() < b->getFrontIndex();
                             });
        };
        sortByIndex(backLayers);
        sortByIndex(frontLayers);

        tjs_int activeLayerDrawIndex = LayerDrawIndex;
        if (TransitionActive)
            activeLayerDrawIndex = (LayerDrawIndex == 1 ? 2 : 1);

        for (auto* l : frontLayers)
        {
            if (!l || !l->IsVisible())
                continue;
            DrawD3DLayerPictures(this, CompositeTarget, l, (float)OffsetX, (float)OffsetY);
            l->RenderEmoteListeners();
            l->DrawEmoteTarget(CompositeTarget);
        }
        if (activeLayerDrawIndex == 2)
        {
            for (auto* l : backLayers)
            {
                if (!l || !l->IsVisible())
                    continue;
                DrawD3DLayerPictures(this, CompositeTarget, l, (float)OffsetX, (float)OffsetY);
                l->RenderEmoteListeners();
                l->DrawEmoteTarget(CompositeTarget);
            }
        }
        if (activeLayerDrawIndex >= 1 && activeLayerDrawIndex < (tjs_int)Managers.size())
        {
            ComposeLayerManager(activeLayerDrawIndex, CompositeTarget);
        }
        else if (Managers.size() == 1)
        {
            // 只有一个主 layer manager 的 KAG 作品（如普通单页 KAG / DrawDeviceD2D 兼容路径）
            // 没有 1/2 表裏双页；直接合成唯一的主图层树，否则画面停留在清屏黑色。
            ComposeLayerManager(0, CompositeTarget);
        }
        if (LayerManagerIndex == 3 && LayerManagerIndex < Managers.size())
            ComposeLayerManager(LayerManagerIndex, CompositeTarget);

        if (TransitionActive && PrevCompositeTarget && TransitionProgress < 1.0f)
        {
            void* prevTex = Backend->GetTargetTexture(PrevCompositeTarget);
            if (prevTex)
            {
                float opa = 1.0f - TransitionProgress;
                Backend->SetTarget(CompositeTarget);
                Backend->ClearTarget(false);
                Backend->LayerSetBlend(krkrwgpu3::iTVPRenderBackend::LBM_ALPHA, opa, nullptr);
                Backend->LayerDrawRect(prevTex, 0, 0, (float)Width, (float)Height);
            }
        }
        if (TransitionActive && TransitionProgress >= 1.0f)
            stopTransition();
        return;
    }

    // D3D 排序合成：primary LayerManager 与 D3DLayer 都是 D3D 条目，
    // 按 drawPlane 位（1=Front,2=Back,3=Both）与 frontIndex/backIndex 排序。
    struct RenderItem
    {
        bool manager = false;
        int managerIndex = -1;
        D3DLayer* layer = nullptr;
        tjs_int frontIndex = 0;
        tjs_int backIndex = 0;
        tjs_int drawPlane = 0;
        bool visible = false;
    };
    std::vector<RenderItem> items;
    items.reserve(Managers.size() + D3DLayers.size());
    for (size_t i = 0; i < Managers.size(); ++i)
    {
        if (!Managers[i].Primary)
            continue;
        RenderItem it;
        it.manager = true;
        it.managerIndex = (int)i;
        it.frontIndex = primaryProps[i].frontIndex;
        it.backIndex = primaryProps[i].backIndex;
        it.drawPlane = primaryProps[i].drawPlane;
        it.visible = primaryProps[i].visible;
        items.push_back(it);
    }
    for (auto* l : D3DLayers)
    {
        if (!l)
            continue;
        RenderItem it;
        it.layer = l;
        it.frontIndex = l->getFrontIndex();
        it.backIndex = l->getBackIndex();
        it.drawPlane = l->getDrawPlane() & 3;
        it.visible = l->IsVisible();
        items.push_back(it);
    }
    std::vector<RenderItem> frontItems = items;
    std::vector<RenderItem> backItems = items;
    std::stable_sort(frontItems.begin(), frontItems.end(),
                     [](const RenderItem& a, const RenderItem& b) {
                         return a.frontIndex < b.frontIndex;
                     });
    std::stable_sort(backItems.begin(), backItems.end(),
                     [](const RenderItem& a, const RenderItem& b) {
                         return a.backIndex < b.backIndex;
                     });

    auto prepareManager = [&](int mi) {
        auto& info = Managers[(size_t)mi];
        if (!info.Manager)
            return false;
        tTVPLayerManager* lm = dynamic_cast<tTVPLayerManager*>(info.Manager);
        if (!lm)
            return false;
        lm->SetHoldAlpha(false);
        tTVPBaseTexture* buf = lm->GetOrCreateDrawBuffer();
        if (!buf)
            return false;
        tjs_int pw = buf->GetWidth(), ph = buf->GetHeight();
        buf->Fill(tTVPRect(0, 0, pw, ph), 0x00000000);
        info.Manager->RequestInvalidation(tTVPRect(0, 0, pw, ph));
        info.Manager->UpdateToDrawDevice();
        iTVPTexture2D* tex = buf->GetTexture();
        if (!tex)
            return false;
        tjs_uint8* data = nullptr;
        tjs_int pitch = 0;
        tex->GetTextureData(&data, pitch);
        if (!data || pw <= 0 || ph <= 0)
            return false;
        if (!info.ScratchTexture || info.ScratchTextureWidth != pw ||
            info.ScratchTextureHeight != ph)
        {
            if (info.ScratchTexture)
                Backend->DestroyTexture(info.ScratchTexture);
            info.ScratchTexture = Backend->CreateTexture((int)pw, (int)ph);
            info.ScratchTextureWidth = pw;
            info.ScratchTextureHeight = ph;
        }
        return info.ScratchTexture &&
               Backend->UpdateTexture(info.ScratchTexture, data, (int)pw, (int)ph, pitch);
    };
    tjs_int activeMask = TransitionActive ? 3 : 1;
    for (const auto& it : items)
    {
        if (!it.manager || !it.visible)
            continue;
        if ((it.drawPlane & activeMask) == 0)
            continue;
        primaryProps[(size_t)it.managerIndex].textureReady = prepareManager(it.managerIndex);
    }

    auto drawItem = [&](const RenderItem& it, void* target) {
        if (!it.visible)
            return;
        if (it.manager)
        {
            auto& info = Managers[(size_t)it.managerIndex];
            const PrimaryProps& p = primaryProps[(size_t)it.managerIndex];
            if (!p.textureReady)
                return;
            tjs_int opa = p.opacity;
            if (opa < 0)
                opa = 0;
            if (opa > 255)
                opa = 255;
            int blend = MapLayerTypeToBlendMode(p.type);
            DrawQuadTo(target, info.ScratchTexture, (float)p.offsetX, (float)p.offsetY,
                       (float)info.ScratchTextureWidth, (float)info.ScratchTextureHeight,
                       blend, (float)opa / 255.0f);
        }
        else if (it.layer)
        {
            DrawD3DLayerPictures(this, target, it.layer, (float)OffsetX, (float)OffsetY);
            it.layer->RenderEmoteListeners();
            it.layer->DrawEmoteTarget(target);
        }
    };

    if (TransitionActive && PrevCompositeTarget)
    {
        Backend->SetTarget(CompositeTarget);
        Backend->ClearTarget(true);
        Backend->SetTarget(PrevCompositeTarget);
        Backend->ClearTarget(true);

        for (const auto& it : frontItems)
        {
            if ((it.drawPlane & 1) != 0)
                drawItem(it, PrevCompositeTarget);
        }
        for (const auto& it : backItems)
        {
            if ((it.drawPlane & 2) != 0)
                drawItem(it, CompositeTarget);
        }
        void* frontTex = Backend->GetTargetTexture(PrevCompositeTarget);
        if (frontTex)
        {
            float opa = (float)TransState;
            if (opa < 0.0f)
                opa = 0.0f;
            if (opa > 1.0f)
                opa = 1.0f;
            DrawQuadTo(CompositeTarget, frontTex, 0.0f, 0.0f, (float)Width, (float)Height, 0, opa);
        }
    }
    else
    {
        Backend->SetTarget(CompositeTarget);
        Backend->ClearTarget(true);
        for (const auto& it : frontItems)
        {
            if ((it.drawPlane & 1) != 0)
                drawItem(it, CompositeTarget);
        }
    }
    if (TransitionActive && TransitionProgress >= 1.0f)
        stopTransition();
}

void DrawDeviceD3D::PresentToWindow()
{
    if (IsBlank())
    {
        windowLoan.Reset();
        return;
    }
    EnsureBackend();
    if (!Backend)
        return;
    if (Width <= 0 || Height <= 0)
        return;
    TVPSprite* spr = krkrwgpu3::KRKR_Get_Current_Sprite();
    if (!spr)
        return;

    if (Managers.size() == 1 && D3DLayers.empty())
    {
        if (!WindowTexture)
            return;
        windowLoan.Bind(*spr, WindowTexture, Width, Height);
        return;
    }

    if (!CompositeTarget)
        return;
    if (NeedsWindowUpload())
    {
        // 软件后端：回读合成目标 → SDL 纹理上屏（SW 保底路径）
        if (!WindowTexture)
            WindowTexture = Backend->CreateWindowTexture(Width, Height);
        if (!WindowTexture)
            return;
        if (!Backend->Capabilities().cpuTarget)
            return;
        int pitch = 0;
        uint8_t* pixels = Backend->LockTarget(CompositeTarget, pitch);
        if (pixels)
        {
            const bool uploaded = Backend->UpdateWindowTexture(WindowTexture, pixels, Width,
                                                               Height, pitch, 0, 0, Width,
                                                               Height);
            Backend->UnlockTarget(CompositeTarget);
            if (!uploaded)
                return;
        }
        else
            return;
        windowLoan.Bind(*spr, WindowTexture, Width, Height);
    }
    else
    {
        // GPU 后端：合成目标直接作为窗口贴图（零拷贝；TVPRenderOnce 绘制之）
        void* t = Backend->GetTargetTexture(CompositeTarget);
        windowLoan.Bind(*spr, t, Width, Height);
    }
}

void DrawDeviceD3D::Update()
{
    RenderFrame();
}

void DrawDeviceD3D::Show()
{
    PresentToWindow();
}

// ===========================================================================
// 脚本 API
// ===========================================================================
void DrawDeviceD3D::update(tjs_real diffTime)
{
    // 转场进度由脚本通过 transState 驱动
    if (TransitionActive)
    {
        TransitionProgress = 1.0 - TransState;
        if (TransitionProgress < 0)
            TransitionProgress = 0;
        if (TransitionProgress > 1)
            TransitionProgress = 1;
    }
    // 驱动各 D3DLayer 的脚本 onUpdate(diff)：
    // D3DAffineLayer 等脚本子类在此计算仿射矩阵（setMatrix）并同步 picture 属性，
    // 与普通 Layer 的 onPaint 链对应（KAG 每帧调用 drawDevice.update(diffTime)）。
    for (auto* l : D3DLayers)
    {
        if (l)
            l->DriveOnUpdate(diffTime);
    }
    RenderFrame();
    PresentToWindow();
}

void DrawDeviceD3D::capture(iTJSDispatch2* layerObj, tjs_int index)
{
    tTJSNI_BaseLayer* layer = nullptr;
    if (layerObj && layerObj->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID,
                                                    (iTJSNativeInstance**)&layer) < 0)
        return;
    if (!layer)
        return;

    // index 映射到层管理器：0=首个；>=5000000 时为绝对序号（indexBase + 序号）
    size_t mi = 0;
    if (index >= 5000000)
        mi = (size_t)(index - 5000000);
    else
        mi = (size_t)index;
    if (mi >= Managers.size())
        return;
    iTVPLayerManager* mgr = Managers[mi].Manager;
    if (!mgr)
        return;
    mgr->UpdateToDrawDevice();
    iTVPBaseBitmap* buf = mgr->GetDrawBuffer();
    if (!buf)
        return;
    iTVPTexture2D* tex = buf->GetTexture();
    if (!tex)
        return;

    // 拷贝到目标 Layer 的 MainImage（GPU 拷贝；不共享）
    iTVPRenderManager* rm = TVPGetRenderManager();
    iTVPTexture2D* copy = rm->CreateTexture2D(tex->GetWidth(), tex->GetHeight(), tex);
    if (copy)
        layer->AssignTexture(copy);
}

void DrawDeviceD3D::startTransition(iTJSDispatch2* dict)
{
    if (!dict || !Backend || !CompositeTarget)
        return;
    // 保存当前画面快照
    if (PrevCompositeTarget)
    {
        Backend->DestroyTarget(PrevCompositeTarget);
        PrevCompositeTarget = nullptr;
    }
    PrevCompositeTarget = Backend->CreateTarget(Width, Height);
    if (!PrevCompositeTarget)
        return;
    void* curTex = Backend->GetTargetTexture(CompositeTarget);
    if (curTex)
        DrawQuadTo(PrevCompositeTarget, curTex, 0, 0, (float)Width, (float)Height, 2, 1.0f);
    TransitionActive = true;
    TransitionProgress = 0.0f;
    TransState = 1.0f;
}

void DrawDeviceD3D::stopTransition()
{
    TransitionActive = false;
    TransitionProgress = 1.0f;
    TransState = 1.0f;
    if (Backend && PrevCompositeTarget)
    {
        Backend->DestroyTarget(PrevCompositeTarget);
        PrevCompositeTarget = nullptr;
        LayerDrawIndex = (LayerDrawIndex == 1 ? 2 : 1);
    }
}

void DrawDeviceD3D::setScreenRect(tjs_int x, tjs_int y, tjs_int w, tjs_int h)
{
    ScreenX = x;
    ScreenY = y;
    ScreenW = w;
    ScreenH = h;
}

void DrawDeviceD3D::setPrimarySize(tjs_int w, tjs_int h)
{
    Width = w;
    Height = h;
    if (Backend)
    {
        if (CompositeTarget)
        {
            Backend->DestroyTarget(CompositeTarget);
            CompositeTarget = nullptr;
        }
        CompositeTargetWidth = 0;
        CompositeTargetHeight = 0;
        stopTransition();
        CompositeTarget = Backend->CreateTarget(Width, Height);
        CompositeTargetWidth = Width;
        CompositeTargetHeight = Height;
    }
}

void DrawDeviceD3D::setOffset(tjs_real x, tjs_real y)
{
    OffsetX = x;
    OffsetY = y;
}

void DrawDeviceD3D::recreate()
{
    // 设备重建（窗口重建时）：先解除窗口纹理借用并释放旧后端资源，再重取后端
    windowLoan.Reset();
    if (Backend)
    {
        if (WindowTexture)
        {
            Backend->DestroyWindowTexture(WindowTexture);
            WindowTexture = nullptr;
        }
        if (CompositeTarget)
        {
            Backend->DestroyTarget(CompositeTarget);
            CompositeTarget = nullptr;
        }
    }
    Backend = krkrwgpu3::TVPGetRenderBackend();
    CompositeTargetWidth = 0;
    CompositeTargetHeight = 0;
}

void DrawDeviceD3D::add(tTJSVariant child)
{
    if (child.Type() != tvtObject)
        return;
    D3DLayer* layer = ncbInstanceAdaptor<D3DLayer>::GetNativeInstance(
        child.AsObjectNoAddRef());
    if (!layer)
        return;
    if (std::find(D3DLayers.begin(), D3DLayers.end(), layer) == D3DLayers.end())
        D3DLayers.push_back(layer);
}

void DrawDeviceD3D::remove(tTJSVariant child)
{
    if (child.Type() != tvtObject)
        return;
    D3DLayer* layer = ncbInstanceAdaptor<D3DLayer>::GetNativeInstance(
        child.AsObjectNoAddRef());
    if (!layer)
        return;
    D3DLayers.erase(std::remove(D3DLayers.begin(), D3DLayers.end(), layer),
                    D3DLayers.end());
}

void DrawDeviceD3D::getPrimaryLayerBitmap(tjs_int index, tTJSVariant targetLayer)
{
    if (index < 0 || (size_t)index >= Managers.size())
        TVPThrowExceptionMessage(TJS_N("invalid layer manager index."));
    tTJSNI_BaseLayer* source = Managers[(size_t)index].Primary;
    if (!source)
        return;
    tTVPBaseTexture* main = source->GetMainImage();
    if (!main)
        return;
    iTVPTexture2D* tex = main->GetTexture();
    if (!tex)
        return;
    if (targetLayer.Type() != tvtObject || !targetLayer.AsObjectNoAddRef())
        return;
    tTJSNI_BaseLayer* target = nullptr;
    if (targetLayer.AsObjectNoAddRef()->NativeInstanceSupport(
            TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID,
            (iTJSNativeInstance**)&target) < 0)
        return;
    if (target)
        target->AssignTexture(tex);
}

D3DModuleBase_guess* DrawDeviceD3D::FindParentModule_guess(tjs_uint32 classId) const
{
    auto it = Modules.find(classId);
    return it == Modules.end() ? nullptr : it->second;
}

void DrawDeviceD3D::SetParentModule_guess(tjs_uint32 classId,
                                          D3DModuleBase_guess* module)
{
    Modules[classId] = module;
}

void DrawDeviceD3D::finalize()
{
    //delete this;
}

tTJSVariant DrawDeviceD3D::getModule(tTJSString name)
{
    if (name == TJS_N("emote"))
    {
        iTJSDispatch2* dict = TJSCreateDictionaryObject();
        tTJSVariant maskMode(MaskMode);
        static tjs_uint hint = 0;
        dict->PropSet(TJS_MEMBERENSURE, TJS_N("maskMode"), &hint, &maskMode, dict);
        return tTJSVariant(dict, dict);
    }
    return tTJSVariant();
}

tTJSVariant DrawDeviceD3D::getPrimaryLayers()
{
    iTJSDispatch2* arr = TJSCreateArrayObject();
    tjs_int idx = 0;
    for (auto& mi : Managers)
    {
        if (mi.Primary)
        {
            iTJSDispatch2* owner = mi.Primary->GetOwnerNoAddRef();
            if (owner)
            {
                tTJSVariant v(owner, owner);
                arr->PropSetByNum(TJS_MEMBERENSURE, idx++, &v, arr);
            }
        }
    }
    return tTJSVariant(arr, arr);
}

tTJSVariant DrawDeviceD3D::getChildren()
{
    // children 属性：返回设备上全部 D3DLayer 的脚本对象数组。
    // 脚本侧用它（drawDevice.children*）+ 元素的 absolute 属性做命中判定排序，
    // 元素是带 checkTouch 的脚本层。此前无此属性，脚本侧取不到 D3D 层，
    // D3D 层上的触摸判定整体失效
    iTJSDispatch2* arr = TJSCreateArrayObject();
    tjs_int idx = 0;
    for (auto* layer : D3DLayers)
    {
        if (layer && layer->ScriptObject)
        {
            tTJSVariant v(layer->ScriptObject, layer->ScriptObject);
            arr->PropSetByNum(TJS_MEMBERENSURE, idx++, &v, arr);
        }
    }
    return tTJSVariant(arr, arr);
}

// ===========================================================================
// D3DEmote bridge base classes (krkr2-web DrawDeviceD3DIntf.h semantics)
// ===========================================================================
D3DLayerListener::D3DLayerListener(D3DLayer* owner)
    : _d3dLayerOwner(owner)
{
    if (_d3dLayerOwner)
        _d3dLayerOwner->AddListener(this);
}

D3DLayerListener::~D3DLayerListener()
{
    if (_d3dLayerOwner)
        _d3dLayerOwner->RemoveListener(this);
}

D3DLayerObject::~D3DLayerObject()
{
    Listeners.clear();
}

void D3DLayerObject::AddListener(D3DLayerListener* listener)
{
    if (listener)
        Listeners.push_back(listener);
}

void D3DLayerObject::RemoveListener(D3DLayerListener* listener)
{
    if (listener)
        Listeners.remove(listener);
}

D3DModuleBase_guess* D3DLayerObject::FindParentModule_guess(tjs_uint32) const
{
    return nullptr;
}

void D3DLayerObject::SetParentModule_guess(tjs_uint32, D3DModuleBase_guess*)
{
}

// ===========================================================================
// D3DLayer
// ===========================================================================
D3DLayer::D3DLayer(iTJSDispatch2* d3dDeviceObj, iTJSDispatch2* scriptObject)
{
    DrawDeviceD3D* dev = GetDrawDeviceInstance(d3dDeviceObj);
    if (dev)
    {
        Device = dev;
        Device->RegisterD3DLayer(this);
    }
    if (scriptObject)
    {
        ScriptObject = scriptObject;
        ScriptObject->AddRef();
    }
}

void D3DLayer::NotifyMatrixChanged()
{
    for (D3DLayerListener* listener : Listeners)
    {
        if (listener)
            (void)listener->IsVisible();
    }
}

void D3DLayer::DriveOnUpdate(tjs_real diffTime)
{
    // D3DAffineLayer 等脚本子类在 onUpdate(diff) 里计算并 setMatrix / 更新 picture
    // 属性（见 out/data/system/D3D.tjs）。原生 D3DLayer 无此方法时静默跳过。
    if (ScriptObject)
    {
        try
        {
            tTJSVariant vDiff(diffTime);
            tTJSVariant* p = &vDiff;
            ScriptObject->FuncCall(0, TJS_N("onUpdate"), nullptr, nullptr, 1, &p, ScriptObject);
        }
        catch (...)
        {
            // onUpdate 不存在或抛异常：非致命
        }
    }
    // Reference D3DLayerObject::OnUpdate also fans out IsVisible() to every
    // listener after the script callback runs.
    for (D3DLayerListener* listener : Listeners)
    {
        if (listener)
            (void)listener->IsVisible();
    }
}

D3DLayer::~D3DLayer()
{
    if (ScriptObject)
    {
        ScriptObject->Release();
        ScriptObject = nullptr;
    }
    // Detach live listeners before this layer disappears so a later listener
    // destructor never calls RemoveListener through a dangling owner pointer.
    for (D3DLayerListener* listener : Listeners)
    {
        if (listener)
            listener->_d3dLayerOwner = nullptr;
    }
    Listeners.clear();
    if (Device)
        Device->UnregisterD3DLayer(this);
    // 图片对象由脚本（ncb native instance）持有，这里只解除回指并清空列表，
    // 否则 D3DPicture 析构时会访问已销毁的 Layer（悬垂崩溃）。
    for (auto* p : Pictures)
    {
        if (p)
            p->Layer = nullptr;
    }
    Pictures.clear();
    delete EmoteTargetWrapper;
    EmoteTargetWrapper = nullptr;
    if (Device && Device->GetBackend())
    {
        if (EmoteTarget)
            Device->GetBackend()->DestroyTarget(EmoteTarget);
        if (EmoteMaskTarget)
            Device->GetBackend()->DestroyTarget(EmoteMaskTarget);
    }
    EmoteTarget = nullptr;
    EmoteMaskTarget = nullptr;
    EmoteTargetWidth = 0;
    EmoteTargetHeight = 0;
}

void D3DLayer::setMatrix(tjs_real m11, tjs_real m12, tjs_real m13, tjs_real m14, tjs_real m21,
                         tjs_real m22, tjs_real m23, tjs_real m24, tjs_real m31, tjs_real m32,
                         tjs_real m33, tjs_real m34, tjs_real m41, tjs_real m42, tjs_real m43,
                         tjs_real m44)
{
    // 行优先 16 值；2D 仿射用 m0/m1/m4/m5/m12/m13
    Matrix[0] = (float)m11;
    Matrix[1] = (float)m12;
    Matrix[2] = (float)m13;
    Matrix[3] = (float)m14;
    Matrix[4] = (float)m21;
    Matrix[5] = (float)m22;
    Matrix[6] = (float)m23;
    Matrix[7] = (float)m24;
    Matrix[8] = (float)m31;
    Matrix[9] = (float)m32;
    Matrix[10] = (float)m33;
    Matrix[11] = (float)m34;
    Matrix[12] = (float)m41;
    Matrix[13] = (float)m42;
    Matrix[14] = (float)m43;
    Matrix[15] = (float)m44;
    NotifyMatrixChanged();
}

void D3DLayer::setMatrixGL(tjs_real m0, tjs_real m1, tjs_real m2, tjs_real m3,
                           tjs_real m4, tjs_real m5, tjs_real m6, tjs_real m7,
                           tjs_real m8, tjs_real m9, tjs_real m10, tjs_real m11,
                           tjs_real m12, tjs_real m13, tjs_real m14, tjs_real m15)
{
    // Transpose into column-major storage, matching krkr2-web D3DLayer::setMatrixGL.
    Matrix[0] = (float)m0;
    Matrix[1] = (float)m4;
    Matrix[2] = (float)m8;
    Matrix[3] = (float)m12;
    Matrix[4] = (float)m1;
    Matrix[5] = (float)m5;
    Matrix[6] = (float)m9;
    Matrix[7] = (float)m13;
    Matrix[8] = (float)m2;
    Matrix[9] = (float)m6;
    Matrix[10] = (float)m10;
    Matrix[11] = (float)m14;
    Matrix[12] = (float)m3;
    Matrix[13] = (float)m7;
    Matrix[14] = (float)m11;
    Matrix[15] = (float)m15;
    NotifyMatrixChanged();
}

void D3DLayer::setClip(float left, float top, float right, float bottom)
{
    Clip[0] = left;
    Clip[1] = top;
    Clip[2] = right;
    Clip[3] = bottom;
}

bool D3DLayer::TransformPoint(float& x, float& y) const
{
    const float screenW = Device ? static_cast<float>(Device->GetScreenWidth() / 2) : 0.0f;
    const float screenH = Device ? static_cast<float>(Device->GetScreenHeight() / 2) : 0.0f;
    x = Matrix[12] + screenW + x * Matrix[0];
    y = Matrix[13] + screenH + y * Matrix[5];
    return true;
}

D3DModuleBase_guess* D3DLayer::FindParentModule_guess(tjs_uint32 classId) const
{
    return Device ? Device->FindParentModule_guess(classId) : nullptr;
}

void D3DLayer::SetParentModule_guess(tjs_uint32 classId, D3DModuleBase_guess* module)
{
    if (Device)
        Device->SetParentModule_guess(classId, module);
}

void D3DLayer::Draw(const D3DPoint_guess& offset)
{
    (void)offset;
    if (!Visible)
        return;
    RenderEmoteListeners();
}

void D3DLayer::AddPicture(class D3DPicture* pic)
{
    Pictures.push_back(pic);
}

void D3DLayer::RemovePicture(class D3DPicture* pic)
{
    for (auto it = Pictures.begin(); it != Pictures.end(); ++it)
    {
        if (*it == pic)
        {
            Pictures.erase(it);
            break;
        }
    }
}

void D3DLayer::RenderEmoteListeners()
{
    if (!Device || !Device->GetBackend())
        return;
    krkrwgpu3::iTVPRenderBackend* backend = Device->GetBackend();
    if (Listeners.empty())
    {
        // No listener left: clear any existing target so DrawEmoteTarget does
        // not keep compositing a stale frame.
        if (EmoteTarget)
        {
            backend->SetTarget(EmoteTarget);
            backend->ClearTarget(true);
        }
        return;
    }
    const tjs_int w = Device->GetWidth();
    const tjs_int h = Device->GetHeight();
    if (w <= 0 || h <= 0)
        return;
    if (!EmoteTarget || EmoteTargetWidth != w || EmoteTargetHeight != h)
    {
        delete EmoteTargetWrapper;
        EmoteTargetWrapper = nullptr;
        if (EmoteTarget)
            backend->DestroyTarget(EmoteTarget);
        EmoteTarget = backend->CreateTarget(w, h);
        EmoteTargetWidth = w;
        EmoteTargetHeight = h;
        if (EmoteTarget)
        {
            EmoteTargetWrapper = motion::BackendTexture2D::CreateTargetWrapper(
                EmoteTarget, static_cast<tjs_uint>(w), static_cast<tjs_uint>(h));
        }
        if (!EmoteTarget || !EmoteTargetWrapper)
            return;
    }
    // Reference Show/capture target textures start transparent each frame;
    // ClearTarget(true) zeroes RGBA (software memset / wgpu TargetClear(0)).
    backend->SetTarget(EmoteTarget);
    backend->ClearTarget(true);
    for (D3DLayerListener* listener : Listeners)
    {
        if (!listener)
            continue;
        (void)listener->IsVisible();
        if (Visible)
            listener->Draw(EmoteTargetWrapper);
    }
}

void D3DLayer::DrawEmoteTarget(void* target)
{
    if (!EmoteTarget || !Device || !Device->GetBackend())
        return;
    void* tex = Device->GetBackend()->GetTargetTexture(EmoteTarget);
    if (!tex)
        return;
    Device->GetBackend()->SetTarget(target);
    Device->GetBackend()->LayerSetBlend(krkrwgpu3::iTVPRenderBackend::LBM_ALPHA, 1.0f, nullptr);
    // EmoteTarget 已按 meshNDCYUp 以自上而下方向存储，按原 V 方向采样。
    Device->GetBackend()->LayerDrawRect(tex, 0, 0, (float)Device->GetWidth(),
                                        (float)Device->GetHeight());
}

void D3DLayer::finalize()
{
    // 此函数只用于数据清理，不用于实例删除，否则析构函数会二次删除
    //delete this;
}

float TVPGetD3DLayerScaleX(const D3DLayer* object)
{
    return object ? object->GetScaleXForListener() : 0.0f;
}

// ===========================================================================
// D3DImage
// ===========================================================================
D3DImage::D3DImage(iTJSDispatch2* drawDeviceObj)
{
    DrawDeviceD3D* dev = GetDrawDeviceInstance(drawDeviceObj);
    if (dev)
        Device = dev;
}

D3DImage::~D3DImage()
{
    if (Device && Device->GetBackend() && Texture)
        Device->GetBackend()->DestroyTexture(Texture);
    Texture = nullptr;
}

void D3DImage::load(iTJSDispatch2* layerObj)
{
    tTJSNI_BaseLayer* layer = nullptr;
    if (layerObj && layerObj->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID,
                                                    (iTJSNativeInstance**)&layer) < 0)
        return;
    if (!layer || !Device || !Device->GetBackend())
        return;
    tTVPBaseTexture* main = layer->GetMainImage();
    if (!main)
        return;
    tjs_int w = main->GetWidth(), h = main->GetHeight();
    if (w <= 0 || h <= 0)
        return;

    if (Texture)
        Device->GetBackend()->DestroyTexture(Texture);
    Texture = Device->GetBackend()->CreateTexture(w, h);
    if (!Texture)
        return;
    Width = w;
    Height = h;

    // 从 Layer 主图像拷贝像素（CPU 回读后上传；load 不频繁可接受）
    iTVPTexture2D* tex = main->GetTexture();
    if (tex)
    {
        tjs_uint8* data = nullptr;
        tjs_int pitch = 0;
        tex->GetTextureData(&data, pitch); // 返回值=是否需要释放，非失败标志
        if (data && !Device->GetBackend()->UpdateTexture(Texture, data, w, h, pitch))
        {
            Device->GetBackend()->DestroyTexture(Texture);
            Texture = nullptr;
        }
    }
}

void D3DImage::finalize()
{
    // 此函数只用于数据清理，不用于实例删除，否则析构函数会二次删除
    //delete this;
}

// ===========================================================================
// D3DPicture
// ===========================================================================
D3DPicture::D3DPicture(iTJSDispatch2* layerObj, iTJSDispatch2* imageObj)
{
    Layer = ncbInstanceAdaptor<D3DLayer>::GetNativeInstance(layerObj);
    if (Layer)
        Layer->AddPicture(this);
    Image = ncbInstanceAdaptor<D3DImage>::GetNativeInstance(imageObj); // 引用图片（不拥有）
}

D3DPicture::~D3DPicture()
{
    if (Layer)
        Layer->RemovePicture(this);
}

void D3DPicture::assignImageRange(tjs_int sx, tjs_int sy, tjs_int sw, tjs_int sh, tjs_int dx,
                                  tjs_int dy)
{
    SrcX = sx;
    SrcY = sy;
    SrcW = sw;
    SrcH = sh;
    DstX = dx;
    DstY = dy;
}

tjs_error D3DPicture::assignImageRangeRawCallback(tTJSVariant* result, tjs_int numparams,
                                                  tTJSVariant** param,
                                                  D3DPicture* nativeInstance)
{
    (void)result;
    if (!nativeInstance)
        return TJS_E_FAIL;
    if (numparams < 4)
        return TJS_E_BADPARAMCOUNT;
    if (numparams >= 6)
    {
        // Legacy current-project 6-argument form:
        // (srcX, srcY, srcW, srcH, dstX, dstY)
        nativeInstance->assignImageRange(
            static_cast<tjs_int>(*param[0]), static_cast<tjs_int>(*param[1]),
            static_cast<tjs_int>(*param[2]), static_cast<tjs_int>(*param[3]),
            static_cast<tjs_int>(*param[4]), static_cast<tjs_int>(*param[5]));
        return TJS_S_OK;
    }
    // krkr2-web 4-argument form: (left, top, right, bottom) appends a source
    // image range.
    nativeInstance->ImageRanges.emplace_back(
        static_cast<tjs_int>(*param[0]), static_cast<tjs_int>(*param[1]),
        static_cast<tjs_int>(*param[2]), static_cast<tjs_int>(*param[3]));
    return TJS_S_OK;
}

void D3DPicture::finalize()
{
    // 此函数只用于数据清理，不用于实例删除，否则析构函数会二次删除
    //delete this;
}

// ===========================================================================
// DrawDeviceD3D 内部
// ===========================================================================
void DrawDeviceD3D::UnregisterD3DLayer(class D3DLayer* layer)
{
    for (auto it = D3DLayers.begin(); it != D3DLayers.end(); ++it)
    {
        if (*it == layer)
        {
            D3DLayers.erase(it);
            break;
        }
    }
}

} // namespace drawdevice
