// Included in the compositor namespace after TVPSoftwareRenderBackend.
class TVPWgpuBackend final : public TVPSoftwareRenderBackend
{
    struct WindowTexture
    {
        uint64_t texture = 0;
        uint64_t aliasTarget = 0;
        int width = 0, height = 0;
        TVPSceneProbeStats probeStats{};
        bool hasProbeStats = false;
        uint32_t probeFrame = 0;
        std::vector<uint8_t> probeMirror;
        bool probeMirrorValid = false;
        bool probeNeedsRefresh = false;
        uint32_t probeFallbackCooldown = 0;
    };
    struct OverlayTexture
    {
        uint64_t texture = 0;
        int width = 0, height = 0;
    };
    std::unordered_map<void*, WindowTexture> windows;
    std::unordered_map<void*, OverlayTexture> overlays;
    std::vector<uint8_t> probeReadback;
    int width = 0, height = 0;

    static void SampleSceneProbe(const uint8_t* src,
                                 int pitch,
                                 int dw,
                                 int dh,
                                 TVPSceneProbeStats& stats)
    {
        stats = TVPSceneProbeStats{};
        if (!src || dw <= 0 || dh <= 0 || pitch < dw * 4)
            return;
        size_t clear = 0, opaque = 0, black = 0, colorOnly = 0, total = 0;
        uint64_t alphaSum = 0;
        for (int y = 0; y < dh; y += 16)
        {
            const auto* row = reinterpret_cast<const uint32_t*>(src + (size_t)y * pitch);
            for (int x = 0; x < dw; x += 16)
            {
                const uint32_t p = row[x];
                const int a = (int)(p >> 24);
                const int r = (int)(p & 0xff), g = (int)((p >> 8) & 0xff),
                          b = (int)((p >> 16) & 0xff);
                const int mx = std::max(r, std::max(g, b));
                alphaSum += (uint64_t)a;
                if (a < 8)
                {
                    ++clear;
                    if (mx > 8)
                        ++colorOnly;
                }
                else if (a > 200)
                    ++opaque;
                if (a >= 8 && mx <= 4)
                    ++black;
                ++total;
            }
        }
        if (total == 0)
            return;
        stats.clearRatio = (float)((double)clear / (double)total);
        stats.opaqueRatio = (float)((double)opaque / (double)total);
        stats.opaqueBlackRatio = (float)((double)black / (double)total);
        stats.colorOnlyRatio = (float)((double)colorOnly / (double)total);
        stats.meanAlpha = (float)((double)alphaSum / (double)total);
    }

#if defined(KR_WGPU_GPU_MESH)
    struct GpuTexture
    {
        uint64_t id = 0;
        int width = 0, height = 0;
    };
    struct GpuTarget
    {
        uint64_t id = 0;
        int width = 0, height = 0;
        std::vector<uint8_t> readback;
    };
    std::unordered_map<void*, GpuTexture> gpuTextures;
    std::unordered_map<void*, GpuTarget> gpuTargets;
    void* currentTarget = nullptr;
    bool targetIsGpu = false;
    void* maskTarget = nullptr;
    bool maskInverted = false;
    int blendMode = 0;
    bool enableUniformColor = false;
    float uniformColor[4] = {0, 0, 0, 0};
    bool skipDraw = false;
    // Motion pipeline state forwarded to Rust via KrMeshCmd::flags/blend.
    int motionBlend = -1; // -1 = legacy SetBlendMode path, 0..5 = MotionBlendMode
    int alphaTestThreshold = 0;
    int stencilMode = 0; // 0 off, 1 LEQUAL KEEP, 2 LEQUAL REPLACE, 3 ALWAYS REPLACE
    uint8_t stencilRef = 0;
    uint8_t stencilWriteMask = 0;
    int layerBlendMethod = 1;
    float layerOpacity = 1.0f;
    float layerColor[4] = {0, 0, 0, 0};

    GpuTexture* FindGpuTexture(void* handle)
    {
        auto it = gpuTextures.find(handle);
        return it == gpuTextures.end() ? nullptr : &it->second;
    }
    GpuTarget* FindGpuTarget(void* handle)
    {
        auto it = gpuTargets.find(handle);
        return it == gpuTargets.end() ? nullptr : &it->second;
    }
    uint64_t ResourceId(void* handle)
    {
        if (auto* texture = FindGpuTexture(handle))
            return texture->id;
        if (auto* target = FindGpuTarget(handle))
            return target->id;
        return 0;
    }
#endif

    void Draw(void* handle, float x, float y, float w, float h, uint32_t blend)
    {
        auto it = windows.find(handle);
        if (it == windows.end())
            return wg::Failed();
        const float rect[4] = {x / width, y / height, w / width, h / height};
        const uint64_t resource =
            it->second.aliasTarget ? it->second.aliasTarget : it->second.texture;
        wg::Queue(resource, rect, blend);
    }

    uint64_t UploadOverlay(void* handle, const uint8_t* pixels, int w, int h, int pitch)
    {
        if (!handle || !pixels || w <= 0 || h <= 0 || pitch / 4 < w)
            return 0;
        auto& slot = overlays[handle];
        if (!slot.texture || slot.width != w || slot.height != h)
        {
            if (slot.texture)
                wg::TextureDestroy(slot.texture);
            slot.texture = wg::TextureCreate((uint32_t)w, (uint32_t)h);
            slot.width = w;
            slot.height = h;
        }
        if (!slot.texture)
            return 0;
        const size_t span = size_t(pitch) * (h - 1) + size_t(w) * 4;
        if (!wg::TextureUpload(slot.texture, 0, 0, (uint32_t)w, (uint32_t)h, (uint32_t)pitch,
                               pixels, span))
            return 0;
        return slot.texture;
    }

public:
    ~TVPWgpuBackend() override
    {
        for (auto& kv : windows)
        {
            if (kv.second.texture)
                wg::TextureDestroy(kv.second.texture);
            delete static_cast<WindowTexture*>(kv.first);
        }
        windows.clear();
        for (auto& kv : overlays)
        {
            if (kv.second.texture)
                wg::TextureDestroy(kv.second.texture);
        }
        overlays.clear();
#if defined(KR_WGPU_GPU_MESH)
        for (auto& kv : gpuTextures)
        {
            wg::TextureDestroy(kv.second.id);
            delete static_cast<GpuTexture*>(kv.first);
        }
        gpuTextures.clear();
        for (auto& kv : gpuTargets)
        {
            wg::TargetDestroy(kv.second.id);
            delete static_cast<GpuTarget*>(kv.first);
        }
        gpuTargets.clear();
#endif
    }

    void ReleaseCompactCaches() override
    {
        for (auto& kv : overlays)
        {
            if (kv.second.texture)
                wg::TextureDestroy(kv.second.texture);
        }
        overlays.clear();
        std::vector<uint8_t>().swap(probeReadback);
        for (auto& kv : windows)
        {
            auto& m = kv.second;
            std::vector<uint8_t>().swap(m.probeMirror);
            m.probeMirrorValid = false;
            m.probeFrame = 0;
            m.probeFallbackCooldown = 0;
        }
#if defined(KR_WGPU_GPU_MESH)
        for (auto& kv : gpuTargets)
            std::vector<uint8_t>().swap(kv.second.readback);
#endif
    }

    const char* GetName() const override { return "wgpu"; }
    bool SupportsMotionPipeline() const override { return true; }
    RenderCapabilities Capabilities() const override
    {
#if defined(KR_WGPU_GPU_MESH)
        return {false, false, true, false, true};
#else
        return {false, false, false, true, false};
#endif
    }

    void BeginFrame(int w, int h) override
    {
        width = w;
        height = h;
    }

    void EndFrame() override {}

    void* CreateWindowTexture(int w, int h) override
    {
        if (w <= 0 || h <= 0)
            return nullptr;
        const uint64_t texture = wg::TextureCreate((uint32_t)w, (uint32_t)h);
        if (!texture)
            return nullptr;
        auto* wt = new WindowTexture{texture, 0, w, h, {}, false, 0};
        windows.emplace(wt, *wt);
        return wt;
    }

    void DestroyWindowTexture(void* handle) override
    {
        auto it = windows.find(handle);
        if (it != windows.end())
        {
            if (it->second.texture)
                wg::TextureDestroy(it->second.texture);
            windows.erase(it);
            delete static_cast<WindowTexture*>(handle);
            return;
        }
        TVPSoftwareRenderBackend::DestroyWindowTexture(handle);
    }

    static bool ProbeEnabled()
    {
        return TVPUnderlayPresentHookFn != nullptr || emoteLayerUsed;
    }

    static void ResetProbe(WindowTexture& m)
    {
        m.hasProbeStats = false;
        m.probeFrame = 0;
    }

    static void UpdateProbeMirror(WindowTexture& m,
                                  const uint8_t* src,
                                  int w,
                                  int h,
                                  int pitch,
                                  int x,
                                  int y,
                                  int dw,
                                  int dh)
    {
        // Keep the CPU mirror up to date even before the probe hook is
        // registered, so enabling Live2D/Emote later can still probe the
        // current window content (including the first partial update).
        const size_t dstPitch = size_t(w) * 4;
        if (x == 0 && y == 0 && dw == w && dh == h)
        {
            m.probeMirror.resize(dstPitch * size_t(h));
            for (int row = 0; row < h; ++row)
                std::memcpy(m.probeMirror.data() + size_t(row) * dstPitch,
                            src + size_t(row) * size_t(pitch), dstPitch);
            m.probeMirrorValid = true;
        }
        else if (m.probeMirrorValid && m.probeMirror.size() == dstPitch * size_t(h))
        {
            for (int row = 0; row < dh; ++row)
                std::memcpy(m.probeMirror.data() + size_t(y + row) * dstPitch + size_t(x) * 4,
                            src + size_t(row) * size_t(pitch), size_t(dw) * 4);
        }
        // Any content update invalidates the previous sample. Full uploads
        // sample immediately; partial uploads are sampled on the next probe so
        // a static final frame cannot keep stale stats.
        m.hasProbeStats = false;
        m.probeFrame = 0;
        m.probeNeedsRefresh = false;
        m.probeFallbackCooldown = 0;
        if (ProbeEnabled() && m.probeMirrorValid)
        {
            SampleSceneProbe(m.probeMirror.data(), static_cast<int>(dstPitch), w, h, m.probeStats);
            m.hasProbeStats = true;
        }
    }

    bool ProbeWindowTextureFallback(WindowTexture& m, TVPSceneProbeStats& stats)
    {
        if (!m.texture || m.width <= 0 || m.height <= 0 || !wg::IsReady())
            return false;
        const uint64_t scratch =
            wg::TargetCreate((uint32_t)m.width, (uint32_t)m.height);
        if (!scratch)
            return false;
        KrLayerOpCmd cmd{};
        cmd.dst = scratch;
        cmd.src = m.texture;
        cmd.dst_rect[2] = (uint32_t)m.width;
        cmd.dst_rect[3] = (uint32_t)m.height;
        cmd.src_rect[2] = (uint32_t)m.width;
        cmd.src_rect[3] = (uint32_t)m.height;
        cmd.mode = 0; // Copy
        cmd.opacity = 1.0f;
        bool ok = wg::LayerOp(cmd);
        if (ok)
        {
            const size_t pitch = (size_t)m.width * 4u;
            const size_t bytes = pitch * (size_t)m.height;
            if (probeReadback.size() < bytes)
                probeReadback.resize(bytes);
            ok = wg::TargetReadTopDown(scratch, probeReadback.data(), bytes, (uint32_t)pitch);
            if (ok)
            {
                SampleSceneProbe(probeReadback.data(), (int)pitch, m.width, m.height, stats);
                m.probeMirror.assign(probeReadback.begin(), probeReadback.begin() + bytes);
                m.probeMirrorValid = true;
                m.probeNeedsRefresh = false;
                m.probeFallbackCooldown = 0;
            }
        }
        wg::TargetDestroy(scratch);
        return ok;
    }

    bool UpdateWindowTexture(
        void* handle, const uint8_t* src, int w, int h, int pitch, int x, int y, int dw, int dh)
        override
    {
        auto it = windows.find(handle);
        if (it == windows.end() || !src || it->second.width != w || it->second.height != h ||
            x < 0 || y < 0 || dw <= 0 || dh <= 0 || x > w - dw || y > h - dh || pitch / 4 < dw)
            return false;
        auto& m = it->second;
        const bool fullFrame = (x == 0 && y == 0 && dw == w && dh == h);
        // When detaching an alias with a partial upload, first preserve the
        // currently displayed target content in the window texture.
        if (m.aliasTarget != 0 && !fullFrame)
        {
            if (!m.texture || !wg::TargetCopyToTexture(m.aliasTarget, m.texture))
                return false;
        }
        const size_t span = size_t(pitch) * (size_t)(dh - 1) + size_t(dw) * 4;
        if (!wg::TextureUpload(m.texture, (uint32_t)x, (uint32_t)y, (uint32_t)dw, (uint32_t)dh,
                               (uint32_t)pitch, src, span))
            return false;
        // Only drop the alias after the CPU fallback upload has actually landed.
        if (m.aliasTarget != 0)
        {
            m.aliasTarget = 0;
            ResetProbe(m);
            m.probeMirror.clear();
            m.probeMirror.shrink_to_fit();
            m.probeMirrorValid = false;
            m.probeNeedsRefresh = false;
            m.probeFallbackCooldown = 0;
        }
        UpdateProbeMirror(m, src, w, h, pitch, x, y, dw, dh);
        return true;
    }

    bool CopyTexture(TVPSprite* sp,
                     uintptr_t sourceTexture,
                     int sourceWidth,
                     int sourceHeight,
                     int updateX,
                     int updateY,
                     int updateWidth,
                     int updateHeight) override
    {
        (void)updateX;
        (void)updateY;
        (void)updateWidth;
        (void)updateHeight;
        if (!sp || !sourceTexture || !sp->texture.swTexture)
            return false;
        auto it = windows.find(sp->texture.swTexture);
        if (it == windows.end())
            return false;
        if (it->second.width != sourceWidth || it->second.height != sourceHeight)
        {
            it->second.aliasTarget = 0;
            ResetProbe(it->second);
            it->second.probeMirror.clear();
            it->second.probeMirrorValid = false;
            it->second.probeNeedsRefresh = false;
            it->second.probeFallbackCooldown = 0;
            return false;
        }
        const uint64_t nextAlias = static_cast<uint64_t>(sourceTexture);
        if (it->second.aliasTarget != nextAlias)
        {
            it->second.aliasTarget = nextAlias;
            ResetProbe(it->second);
            it->second.probeMirror.clear();
            it->second.probeMirror.shrink_to_fit();
            it->second.probeMirrorValid = false;
            it->second.probeNeedsRefresh = false;
            it->second.probeFallbackCooldown = 0;
        }
        TVPRequestPresent();
        return true;
    }

    bool IsWindowAliasedTarget(uint64_t resourceId) const override
    {
        if (resourceId == 0)
            return false;
        for (const auto& kv : windows)
        {
            if (kv.second.aliasTarget == resourceId)
                return true;
        }
        return false;
    }

    bool InvalidateWindowAlias(uint64_t resourceId,
                               const uint8_t* fallbackPixels = nullptr,
                               int fallbackWidth = 0,
                               int fallbackHeight = 0,
                               int fallbackPitch = 0) override
    {
        bool ok = true;
        for (auto& kv : windows)
        {
            auto& m = kv.second;
            if (m.aliasTarget != resourceId)
                continue;
            const bool hasFallback = fallbackPixels && fallbackWidth == m.width &&
                                     fallbackHeight == m.height &&
                                     fallbackPitch >= m.width * 4;
            if (hasFallback)
            {
                const size_t span =
                    size_t(fallbackPitch) * (size_t)(m.height - 1) + (size_t)m.width * 4;
                if (!wg::TextureUpload(m.texture, 0, 0, (uint32_t)m.width, (uint32_t)m.height,
                                       (uint32_t)fallbackPitch, fallbackPixels, span))
                {
                    ok = false;
                    continue;
                }
            }
            else if (m.texture &&
                     !wg::TargetCopyToTexture(resourceId, m.texture))
            {
                // Preserve the displayed pixels without a synchronous CPU
                // readback when compact only needs to detach the window alias.
                ok = false;
                continue;
            }
            m.aliasTarget = 0;
            if (hasFallback)
            {
                ResetProbe(m);
                m.probeMirror.clear();
                m.probeMirrorValid = false;
                UpdateProbeMirror(m, fallbackPixels, m.width, m.height, fallbackPitch, 0, 0,
                                  m.width, m.height);
            }
            else
            {
                // GPU copy preserved the displayed pixels; keep current stats
                // valid but mark them for a fallback-texture refresh so stale
                // alias samples are updated on the next probe.
                m.probeMirror.clear();
                m.probeMirrorValid = false;
                m.probeFrame = 0;
                m.probeNeedsRefresh = true;
                m.probeFallbackCooldown = 0;
            }
        }
        return ok;
    }

    void ClearWindowAlias(uint64_t resourceId) override
    {
        if (resourceId == 0)
            return;
        for (auto& kv : windows)
        {
            auto& m = kv.second;
            if (m.aliasTarget != resourceId)
                continue;
            m.aliasTarget = 0;
            ResetProbe(m);
            m.probeMirror.clear();
            m.probeMirrorValid = false;
            m.probeNeedsRefresh = false;
            m.probeFallbackCooldown = 0;
        }
    }

    bool ProbeSceneTexture(void* handle, TVPSceneProbeStats& stats) override
    {
        auto it = windows.find(handle);
        if (it != windows.end())
        {
            auto& m = it->second;
            if (m.aliasTarget != 0 && (!m.hasProbeStats || (++m.probeFrame % 6 == 0)))
            {
                const size_t pitch = (size_t)m.width * 4;
                const size_t bytes = pitch * (size_t)m.height;
                if (probeReadback.size() < bytes)
                    probeReadback.resize(bytes);
                if (wg::TargetReadTopDown(m.aliasTarget, probeReadback.data(), bytes,
                                          (uint32_t)pitch))
                {
                    SampleSceneProbe(probeReadback.data(), (int)pitch, m.width, m.height,
                                     m.probeStats);
                    m.hasProbeStats = true;
                }
            }
            if (m.aliasTarget == 0 && ProbeEnabled())
            {
                if (m.probeNeedsRefresh && m.probeFallbackCooldown == 0)
                {
                    m.probeNeedsRefresh = false;
                    if (ProbeWindowTextureFallback(m, m.probeStats))
                    {
                        m.hasProbeStats = true;
                        m.probeFallbackCooldown = 0;
                    }
                    else
                    {
                        // Retry the refresh after the cooldown even if old
                        // stats are still marked valid from before detach.
                        m.probeNeedsRefresh = true;
                        m.probeFallbackCooldown = 30;
                    }
                }
                if (!m.hasProbeStats && m.probeMirrorValid &&
                    m.probeMirror.size() == size_t(m.width) * 4 * size_t(m.height))
                {
                    SampleSceneProbe(m.probeMirror.data(), m.width * 4, m.width, m.height,
                                     m.probeStats);
                    m.hasProbeStats = true;
                }
                else if (!m.hasProbeStats && !m.probeMirrorValid && m.probeFallbackCooldown == 0)
                {
                    if (ProbeWindowTextureFallback(m, m.probeStats))
                    {
                        m.hasProbeStats = true;
                        m.probeFallbackCooldown = 0;
                    }
                    else
                    {
                        m.probeFallbackCooldown = 30;
                    }
                }
                if (m.probeFallbackCooldown > 0)
                    --m.probeFallbackCooldown;
            }

            if (!m.hasProbeStats)
            {
                stats = TVPSceneProbeStats{};
                return false;
            }
            stats = m.probeStats;
            return stats.opaqueBlackRatio > 0.25f;
        }
#if defined(KR_WGPU_GPU_MESH)
        if (auto* target = FindGpuTarget(handle))
        {
            const size_t pitch = (size_t)target->width * 4u;
            const size_t bytes = pitch * (size_t)target->height;
            if (bytes > 0)
            {
                if (probeReadback.size() < bytes)
                    probeReadback.resize(bytes);
                if (wg::TargetReadTopDown(target->id, probeReadback.data(), bytes,
                                          (uint32_t)pitch))
                {
                    SampleSceneProbe(probeReadback.data(), (int)pitch, target->width,
                                     target->height, stats);
                    return stats.opaqueBlackRatio > 0.25f;
                }
            }
        }
#endif
        return TVPSoftwareRenderBackend::ProbeSceneTexture(handle, stats);
    }

    bool QueueGpuWindowTexture(void* handle, float x, float y, float w, float h,
                               uint32_t blend)
    {
#if defined(KR_WGPU_GPU_MESH)
        uint64_t resource = 0;
        if (auto* target = FindGpuTarget(handle))
            resource = target->id;
        else if (auto* texture = FindGpuTexture(handle))
            resource = texture->id;
        if (resource)
        {
            const float rect[4] = {x / width, y / height, w / width, h / height};
            wg::Queue(resource, rect, blend);
            return true;
        }
#else
        (void)handle, (void)x, (void)y, (void)w, (void)h, (void)blend;
#endif
        return false;
    }

    void DrawWindowTexture(void* handle, float x, float y, float w, float h) override
    {
        if (QueueGpuWindowTexture(handle, x, y, w, h, 0))
            return;
        Draw(handle, x, y, w, h, 0);
    }

    void DrawWindowTextureScreen(void* handle, float x, float y, float w, float h) override
    {
        const uint32_t blend = TVPUnderlayPresented ? 3 : 2;
        if (QueueGpuWindowTexture(handle, x, y, w, h, blend))
            return;
        Draw(handle, x, y, w, h, blend);
    }

    void DrawWindowTexturePremultiplied(void* handle, float x, float y, float w, float h) override
    {
        if (QueueGpuWindowTexture(handle, x, y, w, h, 1))
            return;
        if (windows.find(handle) != windows.end())
        {
            Draw(handle, x, y, w, h, 1);
            return;
        }
        const float rect[4] = {x / width, y / height, w / width, h / height};
        auto* image = FindTexture(handle);
        const uint64_t overlay =
            image ? UploadOverlay(handle, image->pixels.data(), image->width, image->height,
                                  image->width * 4)
                  : 0;
        if (!overlay)
            return wg::Failed();
        wg::Queue(overlay, rect, 1);
    }

#if defined(KR_WGPU_GPU_MESH)
    void* CreateTexture(int w, int h) override
    {
        if (w <= 0 || h <= 0)
            return nullptr;
        const uint64_t id = wg::TextureCreate((uint32_t)w, (uint32_t)h);
        if (!id)
            return nullptr;
        auto* texture = new GpuTexture{id, w, h};
        gpuTextures.emplace(texture, *texture);
        return texture;
    }

    bool UpdateTexture(void* handle, const uint8_t* pixels, int w, int h, int pitch) override
    {
        auto* texture = FindGpuTexture(handle);
        if (!texture || !pixels || pitch <= 0)
            return false;
        const int uw = std::min(w, texture->width);
        const int uh = std::min(h, texture->height);
        if (uw <= 0 || uh <= 0 || pitch / 4 < uw)
        {
            wg::Failed();
            return false;
        }
        const size_t span = size_t(pitch) * (uh - 1) + size_t(uw) * 4;
        if (!wg::TextureUpload(texture->id, 0, 0, (uint32_t)uw, (uint32_t)uh, (uint32_t)pitch,
                               pixels, span))
        {
            wg::Failed();
            return false;
        }
        return true;
    }

    void DestroyTexture(void* handle) override
    {
        auto oit = overlays.find(handle);
        if (oit != overlays.end())
        {
            if (oit->second.texture)
                wg::TextureDestroy(oit->second.texture);
            overlays.erase(oit);
        }
        auto it = gpuTextures.find(handle);
        if (it == gpuTextures.end())
        {
            TVPSoftwareRenderBackend::DestroyTexture(handle);
            return;
        }
        wg::TextureDestroy(it->second.id);
        gpuTextures.erase(it);
        delete static_cast<GpuTexture*>(handle);
    }

    void* CreateTarget(int w, int h) override
    {
        if (w <= 0 || h <= 0)
            return nullptr;
        const uint64_t id = wg::TargetCreate((uint32_t)w, (uint32_t)h);
        if (!id)
            return nullptr;
        auto* target = new GpuTarget{id, w, h, {}};
        gpuTargets.emplace(target, *target);
        return target;
    }

    void DestroyTarget(void* handle) override
    {
        auto it = gpuTargets.find(handle);
        if (it == gpuTargets.end())
        {
            TVPSoftwareRenderBackend::DestroyTarget(handle);
            return;
        }
        if (currentTarget == handle)
        {
            currentTarget = nullptr;
            targetIsGpu = false;
        }
        if (maskTarget == handle)
            maskTarget = nullptr;
        auto oit = overlays.find(handle);
        if (oit != overlays.end())
        {
            if (oit->second.texture)
                wg::TextureDestroy(oit->second.texture);
            overlays.erase(oit);
        }
        InvalidateWindowAlias(it->second.id);
        ClearWindowAlias(it->second.id);
        wg::TargetDestroy(it->second.id);
        gpuTargets.erase(it);
        delete static_cast<GpuTarget*>(handle);
    }

    void SetTarget(void* handle) override
    {
        if (handle && gpuTargets.find(handle) != gpuTargets.end())
        {
            currentTarget = handle;
            targetIsGpu = true;
            TVPSoftwareRenderBackend::SetTarget(nullptr);
            return;
        }
        currentTarget = nullptr;
        targetIsGpu = false;
        TVPSoftwareRenderBackend::SetTarget(handle);
    }

    void ClearTarget(bool clearColor) override
    {
        if (!targetIsGpu || !currentTarget)
        {
            TVPSoftwareRenderBackend::ClearTarget(clearColor);
            return;
        }
        if (!clearColor)
            return;
        auto* target = FindGpuTarget(currentTarget);
        if (!target || !wg::TargetClear(target->id, 0))
            wg::Failed();
    }

    uint8_t* LockTarget(void* handle, int& pitch) override
    {
        auto* target = FindGpuTarget(handle);
        if (!target)
            return TVPSoftwareRenderBackend::LockTarget(handle, pitch);
        pitch = target->width * 4;
        const size_t size = size_t(pitch) * target->height;
        if (target->readback.size() != size)
            target->readback.resize(size);
        if (!wg::TargetReadTopDown(target->id, target->readback.data(), size, (uint32_t)pitch))
            return nullptr;
        return target->readback.data();
    }

    void UnlockTarget(void* handle) override
    {
        if (gpuTargets.find(handle) != gpuTargets.end())
            return;
        TVPSoftwareRenderBackend::UnlockTarget(handle);
    }

    void* GetTargetTexture(void* handle) override
    {
        if (gpuTargets.find(handle) != gpuTargets.end())
            return handle;
        return TVPSoftwareRenderBackend::GetTargetTexture(handle);
    }

    bool UpdateTargetTexture(void* handle, const uint8_t* pixels, int w, int h, int pitch)
        override
    {
        auto* target = FindGpuTarget(handle);
        if (!target)
        {
            return TVPSoftwareRenderBackend::UpdateTargetTexture(handle, pixels, w, h, pitch);
        }
        if (!pixels || w <= 0 || h <= 0 || w > target->width || h > target->height ||
            pitch <= 0 || pitch / 4 < w)
        {
            wg::Failed();
            return false;
        }
        const size_t span = size_t(pitch) * (h - 1) + size_t(w) * 4;
        if (!wg::TargetUploadRect(target->id, 0, 0, (uint32_t)w, (uint32_t)h, (uint32_t)pitch,
                                  pixels, span))
        {
            wg::Failed();
            return false;
        }
        return true;
    }

    void LayerSetBlend(int method, float opacity, const float* uniformColor = nullptr) override
    {
        layerBlendMethod = method;
        layerOpacity = opacity;
        if (uniformColor)
            std::memcpy(layerColor, uniformColor, sizeof(layerColor));
        TVPSoftwareRenderBackend::LayerSetBlend(method, opacity, uniformColor);
    }

    void LayerDrawRect(void* handle,
                       float x,
                       float y,
                       float w,
                       float h,
                       float u0 = 0.0f,
                       float v0 = 0.0f,
                       float u1 = 1.0f,
                       float v1 = 1.0f) override
    {
#if defined(KR_WGPU_GPU_MESH)
        if (targetIsGpu && currentTarget && w > 0.0f && h > 0.0f)
        {
            auto* target = FindGpuTarget(currentTarget);
            const uint64_t resource = ResourceId(handle);
            if (target && resource)
            {
                const float tw = (float)target->width;
                const float th = (float)target->height;
                const float x0 = x / tw * 2.0f - 1.0f;
                const float x1 = (x + w) / tw * 2.0f - 1.0f;
                const float y0 = 1.0f - y / th * 2.0f;
                const float y1 = 1.0f - (y + h) / th * 2.0f;
                const float vertices[16] = {
                    x0, y0, u0, v0, x1, y0, u1, v0,
                    x0, y1, u0, v1, x1, y1, u1, v1,
                };
                const uint16_t indices[6] = {0, 1, 2, 1, 3, 2};
                KrMeshCmd cmd{};
                cmd.target = target->id;
                cmd.texture = resource;
                cmd.mask = 0;
                cmd.flags = 0;
                // 100..110 are TVP LayerBlendMethod values, independent of Emote mesh modes.
                cmd.blend = 100u + static_cast<uint32_t>(layerBlendMethod);
                cmd.opacity = layerOpacity;
                const float white[4] = {1, 1, 1, 1};
                std::memcpy(cmd.modulation, white, sizeof(cmd.modulation));
                std::memcpy(cmd.uniform_color, layerColor, sizeof(cmd.uniform_color));
                if (!wg::DrawMesh(cmd, vertices, 4, indices, 6))
                    wg::Failed();
                return;
            }
        }
#endif
        TVPSoftwareRenderBackend::LayerDrawRect(handle, x, y, w, h, u0, v0, u1, v1);
    }

    void SetMask(void* handle) override
    {
        if (!handle)
        {
            maskTarget = nullptr;
            TVPSoftwareRenderBackend::SetMask(nullptr);
            return;
        }
        if (gpuTargets.find(handle) != gpuTargets.end())
        {
            maskTarget = handle;
            TVPSoftwareRenderBackend::SetMask(nullptr);
            return;
        }
        maskTarget = nullptr;
        TVPSoftwareRenderBackend::SetMask(handle);
    }

    void SetMaskInverted(bool inverted) override
    {
        maskInverted = inverted;
        TVPSoftwareRenderBackend::SetMaskInverted(inverted);
    }

    void SetBlendMode(int mode, const float* color = nullptr) override
    {
        skipDraw = (mode == 6);
        blendMode = mode;
        motionBlend = -1; // legacy blend code path disables motion blending
        enableUniformColor = (mode == 21 && color != nullptr);
        if (enableUniformColor)
            std::memcpy(uniformColor, color, sizeof(uniformColor));
        // Clear the inherited motion override so fallback draws use the legacy
        // path; inherited legacy blend state is left as it was.
        TVPSoftwareRenderBackend::SetMotionBlend(-1);
    }

    void BeginStencil(void* target) override
    {
        if (auto* gpuTarget = FindGpuTarget(target))
        {
            // Queue a stencil-only clear; the Rust presenter lazily allocates the
            // target's depth24plus-stencil8 attachment and clears stencil to 0.
            KrMeshCmd cmd{};
            cmd.target = gpuTarget->id;
            cmd.flags = 1u << 28; // stencil-clear command
            static const float dummyVertices[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            static const uint16_t dummyIndices[1] = {0};
            if (!wg::DrawMesh(cmd, dummyVertices, 1, dummyIndices, 1))
                wg::Failed();
        }
        stencilMode = 0;
        stencilRef = 0;
        stencilWriteMask = 0;
        TVPSoftwareRenderBackend::BeginStencil(target);
    }

    void SetStencil(unsigned char maskRef, unsigned char writeRef) override
    {
        if (writeRef != 0)
        {
            stencilMode = maskRef != 0 ? 2 : 1;
            stencilRef = writeRef;
            stencilWriteMask = maskRef;
        }
        else if (maskRef != 0)
        {
            stencilMode = 3; // ALWAYS + REPLACE, ref = maskRef
            stencilRef = maskRef;
            stencilWriteMask = maskRef;
        }
        else
        {
            stencilMode = 0;
            stencilRef = 0;
            stencilWriteMask = 0;
        }
        TVPSoftwareRenderBackend::SetStencil(maskRef, writeRef);
    }

    void EndStencil() override
    {
        stencilMode = 0;
        stencilRef = 0;
        stencilWriteMask = 0;
        TVPSoftwareRenderBackend::EndStencil();
    }

    void SetMotionBlend(int mode) override
    {
        if (mode < 0)
            motionBlend = -1;
        else if (mode <= iTVPRenderBackend::MOTION_BLEND_PS_SCREEN)
            motionBlend = mode;
        else
            motionBlend = iTVPRenderBackend::MOTION_BLEND_ALPHA;
        // Motion _color methods modulate via colorModulation; stale legacy
        // uniform-color state from an earlier SetBlendMode(21) must not leak.
        enableUniformColor = false;
        TVPSoftwareRenderBackend::SetMotionBlend(mode);
    }

    void SetAlphaTest(int threshold) override
    {
        alphaTestThreshold = threshold > 0 ? threshold : 0;
        TVPSoftwareRenderBackend::SetAlphaTest(threshold);
    }

    void DrawMesh(const float* vertices,
                  int vertexCount,
                  const uint16_t* indices,
                  int indexCount,
                  void* handle,
                  float opacity,
                  const float* colorModulation = nullptr) override
    {
        if (skipDraw && motionBlend < 0)
            return;
        if (!targetIsGpu || !currentTarget)
        {
            TVPSoftwareRenderBackend::DrawMesh(vertices, vertexCount, indices, indexCount, handle,
                                              opacity, colorModulation);
            return;
        }
        if (!vertices || !indices || vertexCount <= 0 || indexCount <= 0)
            return;
        auto* target = FindGpuTarget(currentTarget);
        const uint64_t texture = ResourceId(handle);
        if (!target || !texture)
            return;
        uint64_t mask = 0;
        if (maskTarget)
        {
            mask = ResourceId(maskTarget);
            if (!mask)
                return;
        }
        KrMeshCmd cmd{};
        cmd.target = target->id;
        cmd.texture = texture;
        cmd.mask = mask;
        uint32_t flags = (maskInverted ? 1u : 0u) | (enableUniformColor ? 2u : 0u);
        const uint32_t alphaTest =
            alphaTestThreshold <= 0
                ? 0u
                : (alphaTestThreshold > 255 ? 255u : (uint32_t)alphaTestThreshold);
        // Motion state shares KrMeshCmd::flags high bits (layout stays v2-compatible;
        // see rust/presenter/krwg.h). All-zero means legacy behavior.
        flags |= (uint32_t(stencilMode) & 3u) << 2;
        flags |= (uint32_t(stencilRef) & 0xFFu) << 4;
        flags |= (uint32_t(stencilWriteMask) & 0xFFu) << 12;
        flags |= (alphaTest & 0xFFu) << 20;
        cmd.flags = flags;
        cmd.blend = motionBlend >= 0 ? (40u + (uint32_t)motionBlend) : (uint32_t)blendMode;
        cmd.opacity = opacity;
        const float white[4] = {1, 1, 1, 1};
        const float* modulation = colorModulation ? colorModulation : white;
        std::memcpy(cmd.modulation, modulation, sizeof(cmd.modulation));
        std::memcpy(cmd.uniform_color, uniformColor, sizeof(cmd.uniform_color));
        if (!wg::DrawMesh(cmd, vertices, (uint32_t)vertexCount, indices, (uint32_t)indexCount))
            wg::Failed();
    }
#endif
#if !defined(KR_WGPU_GPU_MESH)
    void DestroyTexture(void* handle) override
    {
        auto oit = overlays.find(handle);
        if (oit != overlays.end())
        {
            if (oit->second.texture)
                wg::TextureDestroy(oit->second.texture);
            overlays.erase(oit);
        }
        TVPSoftwareRenderBackend::DestroyTexture(handle);
    }
#endif
};
