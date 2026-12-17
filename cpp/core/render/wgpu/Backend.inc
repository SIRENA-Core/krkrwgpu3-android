// Included in the compositor namespace after TVPSoftwareRenderBackend.
class TVPWgpuBackend final : public TVPSoftwareRenderBackend
{
    struct Mirror
    {
        uint64_t id, generation;
        int width, height;
        int left, top, right, bottom;
    };
    std::unordered_map<void*, Mirror> windows;
    uint64_t nextId = 1;
    int width = 0, height = 0;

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
            auto* pixels = LockTarget(handle, pitch);
            if (!pixels)
                return wg::Failed();
            const size_t offset = size_t(m.top) * pitch + m.left * 4;
            bool ok = krwg_upload(wg::Output(), m.id, m.width, m.height, m.left, m.top,
                                  m.right - m.left, m.bottom - m.top, pitch, pixels + offset,
                                  size_t(pitch) * m.height - offset);
            UnlockTarget(handle);
            if (!ok)
                return wg::Failed();
            m.generation = wg::Generation();
            m.left = m.width;
            m.top = m.height;
            m.right = m.bottom = 0;
        }
        wg::Queue({m.id, {x / width, y / height, w / width, h / height}, blend});
    }

public:
    const char* GetName() const override { return "wgpu"; }

    void BeginFrame(int w, int h) override
    {
        width = w;
        height = h;
    }

    void* CreateWindowTexture(int w, int h) override
    {
        auto* target = CreateTarget(w, h);
        if (target)
            windows.emplace(target, Mirror{++nextId, 0, w, h, 0, 0, w, h});
        return target;
    }

    void DestroyWindowTexture(void* handle) override
    {
        auto it = windows.find(handle);
        if (it == windows.end())
            return;
        krwg_release(wg::Output(), it->second.id);
        windows.erase(it);
        DestroyTarget(handle);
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
        auto* dst = LockTarget(handle, stride);
        if (!dst)
            return wg::Failed();
        for (int i = 0; i < dh; ++i)
            std::memcpy(dst + size_t(y + i) * stride + x * 4, src + size_t(i) * pitch, dw * 4);
        UnlockTarget(handle);
        auto& m = it->second;
        m.left = std::min(m.left, x);
        m.top = std::min(m.top, y);
        m.right = std::max(m.right, x + dw);
        m.bottom = std::max(m.bottom, y + dh);
    }

    void DrawWindowTexture(void* handle, float x, float y, float w, float h) override
    {
        Draw(handle, x, y, w, h, 0);
    }

    void DrawWindowTextureScreen(void* handle, float x, float y, float w, float h) override
    {
        Draw(handle, x, y, w, h, TVPUnderlayPresented ? 3 : 2);
    }

    void DrawWindowTexturePremultiplied(void* handle, float x, float y, float w, float h) override
    {
        auto* image = FindTexture(handle);
        if (!image || !krwg_upload(wg::Output(), 1, image->width, image->height, 0, 0, image->width,
                                   image->height, image->width * 4, image->pixels.data(),
                                   image->pixels.size()))
            return wg::Failed();
        wg::Queue({1, {x / width, y / height, w / width, h / height}, 1});
    }
};
