// Included inside namespace krkrwgpu3 after TVPSoftwareRenderBackend.
// CPU targets retain existing plugin mesh/mask/readback semantics. Window textures
// have Vulkan mirrors. Only dirty rectangles cross the CPU/GPU boundary.
class TVPVulkanRenderBackend final : public TVPSoftwareRenderBackend
{
    std::unordered_map<void*, SDL_Texture*> windows;
    SDL_Texture* underlay = nullptr;

    static void Draw(SDL_Texture* texture, float x, float y, float w, float h, SDL_BlendMode mode)
    {
        const SDL_FRect dst{x, y, w, h};
        if (!texture || !SDL_SetTextureBlendMode(texture, mode) ||
            !SDL_RenderTexture(vk::Renderer(), texture, nullptr, &dst))
            vk::Failed();
    }

public:
    const char* GetName() const override { return "vulkan"; }

    ~TVPVulkanRenderBackend() override
    {
        for (auto& entry : windows)
            SDL_DestroyTexture(entry.second);
        if (underlay)
            SDL_DestroyTexture(underlay);
    }

    void* CreateWindowTexture(int w, int h) override
    {
        SDL_Texture* texture = SDL_CreateTexture(vk::Renderer(), SDL_PIXELFORMAT_RGBA32,
                                                 SDL_TEXTUREACCESS_STREAMING, w, h);
        if (!texture)
        {
            vk::Failed();
            return nullptr;
        }
        void* target = CreateTarget(w, h);
        windows.emplace(target, texture);
        return target;
    }

    void DestroyWindowTexture(void* handle) override
    {
        auto it = windows.find(handle);
        if (it == windows.end())
            return;
        SDL_DestroyTexture(it->second);
        windows.erase(it);
        DestroyTarget(handle);
    }

    bool UpdateWindowTexture(void* handle, const uint8_t* src, int w, int h, int pitch,
                             int x, int y, int dw, int dh) override
    {
        auto it = windows.find(handle);
        if (it == windows.end() || !src || w != it->second->w || h != it->second->h ||
            x < 0 || y < 0 || dw <= 0 || dh <= 0 || x > w - dw || y > h - dh ||
            pitch / 4 < dw)
        {
            vk::Failed();
            return false;
        }
        int stride = 0;
        uint8_t* dst = LockTarget(handle, stride);
        if (!dst)
        {
            vk::Failed();
            return false;
        }
        for (int i = 0; i < dh; ++i)
            std::memcpy(dst + size_t(y+i) * stride + x * 4, src + size_t(i) * pitch, dw * 4);
        UnlockTarget(handle);
        SDL_Rect rect{x, y, dw, dh};
#ifdef KR_SCENE_TRACE
        kr_scene::stats.mirrorBytes += int64_t(dw) * dh * 4;
#endif
        if (!KR_SCENE_TIME(mirror, SDL_UpdateTexture(it->second, &rect, src, pitch)))
        {
            vk::Failed();
            return false;
        }
        return true;
    }

    void DrawWindowTexture(void* handle, float x, float y, float w, float h) override
    {
        auto it = windows.find(handle);
        if (it == windows.end())
            vk::Failed();
        else
            Draw(it->second, x, y, w, h, SDL_BLENDMODE_BLEND);
    }

    void DrawWindowTextureScreen(void* handle, float x, float y, float w, float h) override
    {
        auto it = windows.find(handle);
        if (it == windows.end())
        {
            vk::Failed();
            return;
        }
        SDL_Texture* texture = it->second;
        if (!TVPUnderlayPresented)
        {
            Draw(texture, x, y, w, h, SDL_BLENDMODE_NONE);
            return;
        }
        // Derive coverage from RGB for scenes composited over a live model.
        int pitch = 0;
        const uint8_t* src = LockTarget(handle, pitch);
        void* dst = nullptr;
        int stride = 0;
        if (!src || !SDL_LockTexture(texture, nullptr, &dst, &stride))
        {
            vk::Failed();
            return;
        }
        for (int row = 0; row < texture->h; ++row)
        {
            auto* out = static_cast<uint8_t*>(dst) + size_t(row) * stride;
            std::memcpy(out, src + size_t(row) * pitch, texture->w * 4);
            for (int i = 0; i < texture->w * 4; i += 4)
                out[i+3] = std::max({out[i], out[i+1], out[i+2]});
        }
        SDL_UnlockTexture(texture);
        Draw(texture, x, y, w, h, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
        if (!SDL_UpdateTexture(texture, nullptr, src, pitch))
            vk::Failed();
        UnlockTarget(handle);
    }

    void DrawWindowTexturePremultiplied(void* handle, float x, float y, float w, float h) override
    {
        auto* image = FindTexture(handle);
        if (!image)
        {
            vk::Failed();
            return;
        }
        if (underlay && (underlay->w != image->width || underlay->h != image->height))
        {
            SDL_DestroyTexture(underlay);
            underlay = nullptr;
        }
        if (!underlay)
            underlay = SDL_CreateTexture(vk::Renderer(), SDL_PIXELFORMAT_RGBA32,
                                         SDL_TEXTUREACCESS_STREAMING, image->width, image->height);
        if (!underlay || !SDL_UpdateTexture(underlay, nullptr, image->pixels.data(), image->width*4))
            vk::Failed();
        else
            Draw(underlay, x, y, w, h, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
    }
};
