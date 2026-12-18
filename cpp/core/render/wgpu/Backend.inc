// Included in the compositor namespace after TVPSoftwareRenderBackend.
class TVPWgpuBackend final : public TVPSoftwareRenderBackend
{
    struct Mirror
    {
        uint64_t texture = 0;
        uint64_t generation = 0;
        int width = 0, height = 0;
        int left = 0, top = 0, right = 0, bottom = 0;
    };
    std::unordered_map<void*, Mirror> windows;
    int width = 0, height = 0;
    uint64_t overlayTexture = 0;
    int overlayWidth = 0, overlayHeight = 0;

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
        auto& m = it->second;
        if (m.generation != wg::Generation())
        {
            m.left = m.top = 0;
            m.right = m.width;
            m.bottom = m.height;
        }
        if (m.right > m.left && m.bottom > m.top)
        {
            int pitch = 0;
            auto* pixels = TVPSoftwareRenderBackend::LockTarget(handle, pitch);
            if (!pixels)
                return wg::Failed();
            const size_t offset = size_t(m.top) * pitch + m.left * 4;
            const uint32_t dw = (uint32_t)(m.right - m.left);
            const uint32_t dh = (uint32_t)(m.bottom - m.top);
            const size_t span = size_t(pitch) * (dh - 1) + size_t(dw) * 4;
            bool ok = wg::TextureUpload(m.texture, (uint32_t)m.left, (uint32_t)m.top, dw, dh,
                                        (uint32_t)pitch, pixels + offset, span);
            TVPSoftwareRenderBackend::UnlockTarget(handle);
            if (!ok)
                return wg::Failed();
            m.generation = wg::Generation();
            m.left = m.width;
            m.top = m.height;
            m.right = m.bottom = 0;
        }
        const float rect[4] = {x / width, y / height, w / width, h / height};
        wg::Queue(m.texture, rect, blend);
    }

    bool UploadOverlay(const uint8_t* pixels, int w, int h, int pitch)
    {
        if (!overlayTexture || overlayWidth != w || overlayHeight != h)
        {
            if (overlayTexture)
                wg::TextureDestroy(overlayTexture);
            overlayTexture = wg::TextureCreate((uint32_t)w, (uint32_t)h);
            overlayWidth = w;
            overlayHeight = h;
        }
        if (!overlayTexture || !pixels || w <= 0 || h <= 0 || pitch / 4 < w)
            return false;
        const size_t span = size_t(pitch) * (h - 1) + size_t(w) * 4;
        return wg::TextureUpload(overlayTexture, 0, 0, (uint32_t)w, (uint32_t)h, (uint32_t)pitch,
                                 pixels, span);
    }

public:
    ~TVPWgpuBackend() override
    {
        for (auto& kv : windows)
        {
            if (kv.second.texture)
                wg::TextureDestroy(kv.second.texture);
        }
        windows.clear();
        if (overlayTexture)
        {
            wg::TextureDestroy(overlayTexture);
            overlayTexture = 0;
        }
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

    const char* GetName() const override { return "wgpu"; }
    RenderCapabilities Capabilities() const override
    {
#if defined(KR_WGPU_GPU_MESH)
        return {false, true, true, false};
#else
        return {false, false, false, true};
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
        auto* target = TVPSoftwareRenderBackend::CreateTarget(w, h);
        if (!target)
            return nullptr;
        const uint64_t texture = wg::TextureCreate((uint32_t)w, (uint32_t)h);
        if (!texture)
        {
            TVPSoftwareRenderBackend::DestroyTarget(target);
            return nullptr;
        }
        windows.emplace(target, Mirror{texture, 0, w, h, 0, 0, w, h});
        return target;
    }

    void DestroyWindowTexture(void* handle) override
    {
        auto it = windows.find(handle);
        if (it != windows.end())
        {
            wg::TextureDestroy(it->second.texture);
            windows.erase(it);
        }
        TVPSoftwareRenderBackend::DestroyTarget(handle);
    }

    void UpdateWindowTexture(
        void* handle, const uint8_t* src, int w, int h, int pitch, int x, int y, int dw, int dh)
        override
    {
        auto it = windows.find(handle);
        if (it == windows.end() || !src || it->second.width != w || it->second.height != h ||
            x < 0 || y < 0 || dw <= 0 || dh <= 0 || x > w - dw || y > h - dh || pitch / 4 < dw)
            return wg::Failed();
        int stride = 0;
        auto* dst = TVPSoftwareRenderBackend::LockTarget(handle, stride);
        if (!dst)
            return wg::Failed();
        for (int i = 0; i < dh; ++i)
            std::memcpy(dst + size_t(y + i) * stride + x * 4, src + size_t(i) * pitch, dw * 4);
        TVPSoftwareRenderBackend::UnlockTarget(handle);
        auto& m = it->second;
        m.left = std::min(m.left, x);
        m.top = std::min(m.top, y);
        m.right = std::max(m.right, x + dw);
        m.bottom = std::max(m.bottom, y + dh);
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
        const float rect[4] = {x / width, y / height, w / width, h / height};
        auto* image = FindTexture(handle);
        if (!image || !UploadOverlay(image->pixels.data(), image->width, image->height,
                                     image->width * 4))
            return wg::Failed();
        wg::Queue(overlayTexture, rect, 1);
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

    void UpdateTexture(void* handle, const uint8_t* pixels, int w, int h, int pitch) override
    {
        auto* texture = FindGpuTexture(handle);
        if (!texture || !pixels || pitch <= 0)
            return;
        const int uw = std::min(w, texture->width);
        const int uh = std::min(h, texture->height);
        if (uw <= 0 || uh <= 0 || pitch / 4 < uw)
            return wg::Failed();
        const size_t span = size_t(pitch) * (uh - 1) + size_t(uw) * 4;
        if (!wg::TextureUpload(texture->id, 0, 0, (uint32_t)uw, (uint32_t)uh, (uint32_t)pitch,
                               pixels, span))
            wg::Failed();
    }

    void DestroyTexture(void* handle) override
    {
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
        if (!wg::TargetRead(target->id, target->readback.data(), size, (uint32_t)pitch))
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

    void UpdateTargetTexture(void* handle, const uint8_t* pixels, int w, int h, int pitch)
        override
    {
        auto* target = FindGpuTarget(handle);
        if (!target)
        {
            TVPSoftwareRenderBackend::UpdateTargetTexture(handle, pixels, w, h, pitch);
            return;
        }
        if (!pixels || w <= 0 || h <= 0 || w > target->width || h > target->height ||
            pitch / 4 < w)
            return wg::Failed();
        const size_t span = size_t(pitch) * (h - 1) + size_t(w) * 4;
        if (!wg::TargetUpload(target->id, (uint32_t)w, (uint32_t)h, (uint32_t)pitch, pixels,
                              span))
            wg::Failed();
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
                uint32_t code = 0;
                if (layerBlendMethod == 3)
                    code = 3;
                else if (layerBlendMethod == 5 || layerBlendMethod == 6)
                    code = 1;
                KrMeshCmd cmd{};
                cmd.target = target->id;
                cmd.texture = resource;
                cmd.mask = 0;
                cmd.flags = 0;
                cmd.blend = code;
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
        enableUniformColor = (mode == 21 && color != nullptr);
        if (enableUniformColor)
            std::memcpy(uniformColor, color, sizeof(uniformColor));
    }

    void DrawMesh(const float* vertices,
                  int vertexCount,
                  const uint16_t* indices,
                  int indexCount,
                  void* handle,
                  float opacity,
                  const float* colorModulation = nullptr) override
    {
        if (skipDraw)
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
        cmd.flags = (maskInverted ? 1u : 0u) | (enableUniformColor ? 2u : 0u);
        cmd.blend = (uint32_t)blendMode;
        cmd.opacity = opacity;
        const float white[4] = {1, 1, 1, 1};
        const float* modulation = colorModulation ? colorModulation : white;
        std::memcpy(cmd.modulation, modulation, sizeof(cmd.modulation));
        std::memcpy(cmd.uniform_color, uniformColor, sizeof(cmd.uniform_color));
        if (!wg::DrawMesh(cmd, vertices, (uint32_t)vertexCount, indices, (uint32_t)indexCount))
            wg::Failed();
    }
#endif
};
