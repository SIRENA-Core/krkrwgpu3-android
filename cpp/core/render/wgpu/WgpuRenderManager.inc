// Included in cpp/core/render/RenderManager.cpp under #if defined(KR_ENABLE_WGPU).
// GPU 2D layer render manager backed by the Rust wgpu presenter (R6C).
//
// Design invariants:
// 1. Textures keep a CPU shadow for scanline / plugin access and unsupported
//    CPU-only filters (BoxBlur, DoGrayScale, AdjustGamma).
// 2. GPU targets stay resident across frames with top-down physical row order
//    matching window.wgsl and layer_op.wgsl, bounded by an intrusive LRU VRAM
//    budget to prevent mobile Vulkan OOM / VMA exhaustion.
// 3. CPU writes track dirty rectangles so partial updates upload only modified
//    rows via krwg_target_upload_rect.
// 4. Present aliases the DrawBuffer GPU target directly via TVPCopyTexture
//    with zero GPU->CPU readback and zero CPU->GPU re-upload.
// 5. Presenter epoch tracking guarantees destructors after wg::Close() never
//    destroy stale handles.

namespace
{
class tTVPWgpuTexture2D;

class tTVPWgpuGpuCache : public tTVPCompactEventCallbackIntf
{
    static constexpr size_t kDefaultVramBudgetBytes = 192u * 1024u * 1024u;
    static constexpr size_t kMaxLiveGpuTargets = 1024u;

    tTVPWgpuTexture2D* Head = nullptr; // MRU
    tTVPWgpuTexture2D* Tail = nullptr; // LRU
    size_t TotalGpuBytes = 0;
    size_t LiveGpuCount = 0;
    bool HookRegistered = false;

public:
    void EnsureHookRegistered()
    {
        if (!HookRegistered)
        {
            TVPAddCompactEventHook(this);
            HookRegistered = true;
        }
    }

    size_t GetTotalGpuBytes() const { return TotalGpuBytes; }

    void LinkFront(tTVPWgpuTexture2D* tex, size_t bytes);
    void Unlink(tTVPWgpuTexture2D* tex);
    void Touch(tTVPWgpuTexture2D* tex);
    bool EvictForAllocation(size_t neededBytes,
                            const tTVPWgpuTexture2D* pin0 = nullptr,
                            const tTVPWgpuTexture2D* pin1 = nullptr,
                            const tTVPWgpuTexture2D* pin2 = nullptr,
                            const tTVPWgpuTexture2D* pin3 = nullptr);
    void TrimToBudget(size_t targetBytes, size_t targetCount, bool evictDirty = true);
    void OnCompact(tjs_int level) override;
};

tTVPWgpuGpuCache& TVPGetWgpuGpuCache()
{
    static tTVPWgpuGpuCache* cache = new tTVPWgpuGpuCache();
    return *cache;
}

class tTVPWgpuTexture2D : public iTVPTexture2D
{
    friend class tTVPWgpuGpuCache;

    TVPTextureFormat::e Format;
    int Pitch = 0;
    std::vector<tjs_uint8> Pixels;
    uint64_t GpuTarget = 0;
    uint64_t GpuEpoch = 0;
    size_t GpuBytes = 0;
    tTVPWgpuTexture2D* LruPrev = nullptr;
    tTVPWgpuTexture2D* LruNext = nullptr;
    bool InLru = false;
    std::atomic<bool> CPUChanged{true};
    std::atomic<bool> GPUChanged{false};
    std::mutex SyncMutex;
    mutable std::mutex DirtyMutex;
    int DirtyX0 = 0;
    int DirtyY0 = 0;
    int DirtyX1 = 0;
    int DirtyY1 = 0;
    uint64_t DirtyVersion = 0;

    int PixelSize() const { return Format == TVPTextureFormat::Gray ? 1 : 4; }

    void MarkFullDirtyLocked()
    {
        DirtyX0 = 0;
        DirtyY0 = 0;
        DirtyX1 = Width;
        DirtyY1 = Height;
        ++DirtyVersion;
    }

    void MarkFullDirty()
    {
        std::lock_guard<std::mutex> lock(DirtyMutex);
        MarkFullDirtyLocked();
    }

    void ClearDirty()
    {
        std::lock_guard<std::mutex> lock(DirtyMutex);
        DirtyX0 = Width;
        DirtyY0 = Height;
        DirtyX1 = 0;
        DirtyY1 = 0;
        ++DirtyVersion;
    }

    void MarkCPUFullDirty()
    {
        std::lock_guard<std::mutex> lock(DirtyMutex);
        CPUChanged.store(true, std::memory_order_relaxed);
        GPUChanged.store(false, std::memory_order_relaxed);
        MarkFullDirtyLocked();
    }

    void MarkCPUDirtyRect(int x0, int y0, int x1, int y1)
    {
        x0 = std::max(0, std::min(x0, (int)Width));
        y0 = std::max(0, std::min(y0, (int)Height));
        x1 = std::max(0, std::min(x1, (int)Width));
        y1 = std::max(0, std::min(y1, (int)Height));
        std::lock_guard<std::mutex> lock(DirtyMutex);
        CPUChanged.store(true, std::memory_order_relaxed);
        GPUChanged.store(false, std::memory_order_relaxed);
        if (x0 >= x1 || y0 >= y1)
            return;
        if (DirtyX0 >= DirtyX1 || DirtyY0 >= DirtyY1)
        {
            DirtyX0 = x0;
            DirtyY0 = y0;
            DirtyX1 = x1;
            DirtyY1 = y1;
        }
        else
        {
            DirtyX0 = std::min(DirtyX0, x0);
            DirtyY0 = std::min(DirtyY0, y0);
            DirtyX1 = std::max(DirtyX1, x1);
            DirtyY1 = std::max(DirtyY1, y1);
        }
        ++DirtyVersion;
    }

    bool GetDirtySnapshot(int& x0, int& y0, int& x1, int& y1, uint64_t& version) const
    {
        std::lock_guard<std::mutex> lock(DirtyMutex);
        x0 = DirtyX0;
        y0 = DirtyY0;
        x1 = DirtyX1;
        y1 = DirtyY1;
        version = DirtyVersion;
        return x0 < x1 && y0 < y1;
    }

    bool GetUploadSnapshot(int& x0, int& y0, int& x1, int& y1, uint64_t& version,
                           bool& cpuPending, bool& gpuDirty) const
    {
        std::lock_guard<std::mutex> lock(DirtyMutex);
        x0 = DirtyX0;
        y0 = DirtyY0;
        x1 = DirtyX1;
        y1 = DirtyY1;
        version = DirtyVersion;
        cpuPending = CPUChanged.load(std::memory_order_relaxed);
        gpuDirty = GPUChanged.load(std::memory_order_relaxed);
        return x0 < x1 && y0 < y1;
    }

    void FinishGpuUpload(uint64_t version)
    {
        std::lock_guard<std::mutex> lock(DirtyMutex);
        if (DirtyVersion == version)
        {
            DirtyX0 = Width;
            DirtyY0 = Height;
            DirtyX1 = 0;
            DirtyY1 = 0;
            ++DirtyVersion;
            CPUChanged.store(false, std::memory_order_relaxed);
        }
        else
        {
            // A concurrent CPU writer updated the rect/version while the upload
            // was in flight; keep the pending upload flag and dirty rect.
            CPUChanged.store(true, std::memory_order_relaxed);
        }
        GPUChanged.store(false, std::memory_order_relaxed);
    }

    void FinishSyncCPU(uint64_t version)
    {
        std::lock_guard<std::mutex> lock(DirtyMutex);
        GPUChanged.store(false, std::memory_order_relaxed);
        if (DirtyVersion == version)
        {
            DirtyX0 = Width;
            DirtyY0 = Height;
            DirtyX1 = 0;
            DirtyY1 = 0;
            ++DirtyVersion;
        }
        else
        {
            // New CPU writes arrived after the dirty snapshot; make sure a
            // subsequent GPU target allocation re-uploads the shadow.
            CPUChanged.store(true, std::memory_order_relaxed);
            MarkFullDirtyLocked();
        }
    }

    bool GetDirtyRect(int& x0, int& y0, int& x1, int& y1) const
    {
        uint64_t version = 0;
        return GetDirtySnapshot(x0, y0, x1, y1, version);
    }

    void ComputePitch()
    {
        const size_t pxSize = (size_t)PixelSize();
        if (Width <= 0 || Height <= 0 || (size_t)Width > (size_t)INT_MAX / pxSize)
        {
            Pitch = 0;
            return;
        }
        const size_t pitchBytes = (size_t)Width * pxSize;
        if ((size_t)Height > SIZE_MAX / pitchBytes)
        {
            Pitch = 0;
            return;
        }
        Pitch = (int)pitchBytes;
    }

    bool AllocateCPU()
    {
        ComputePitch();
        if (Pitch <= 0)
        {
            _totalVMemSize -= Pixels.size();
            std::vector<tjs_uint8>().swap(Pixels);
            ClearDirty();
            return false;
        }
        const size_t totalBytes = (size_t)Pitch * (size_t)Height;
        _totalVMemSize -= Pixels.size();
        if (Pixels.capacity() > totalBytes * 2u && Pixels.capacity() > 64u * 1024u)
            std::vector<tjs_uint8>().swap(Pixels);
        Pixels.assign(totalBytes, 0);
        _totalVMemSize += Pixels.size();
        return true;
    }

    void ReleaseGpuTarget()
    {
        if (InLru)
            TVPGetWgpuGpuCache().Unlink(this);
        if (GpuTarget != 0)
        {
            if (krkrwgpu3::wg::IsReady() && GpuEpoch == krkrwgpu3::wg::PresenterEpoch())
            {
                if (!krkrwgpu3::TVPInvalidateWindowAlias(GpuTarget))
                    krkrwgpu3::TVPClearWindowAlias(GpuTarget);
                krkrwgpu3::wg::TargetDestroy(GpuTarget);
            }
            GpuTarget = 0;
            GpuEpoch = 0;
            GpuBytes = 0;
        }
    }

    // Detach the window alias without evicting the GPU target or reading it
    // back to CPU. The backend copies the target into the window texture.
    bool DetachWindowAliasFromGpu()
    {
        if (GpuTarget == 0 || !HasLiveGpuTarget() ||
            !krkrwgpu3::TVPIsWindowAliasedTarget(GpuTarget))
            return false;
        return krkrwgpu3::TVPInvalidateWindowAlias(GpuTarget);
    }

    bool EvictFromGpu()
    {
        if (GpuTarget == 0)
            return true;
        if ((GPUChanged || Pixels.empty()) && !SyncCPU())
            return false;
        if (HasLiveGpuTarget() && krkrwgpu3::TVPIsWindowAliasedTarget(GpuTarget))
        {
            if (Pixels.empty() ||
                !krkrwgpu3::TVPInvalidateWindowAlias(GpuTarget, Pixels.data(), (int)Width,
                                                     (int)Height, Pitch))
                return false;
        }
        ReleaseGpuTarget();
        MarkCPUFullDirty();
        return true;
    }

public:
    tTVPWgpuTexture2D(const void* pixel,
                      int pitch,
                      unsigned int w,
                      unsigned int h,
                      TVPTextureFormat::e format)
      : iTVPTexture2D(w, h), Format(format)
    {
        if (Format != TVPTextureFormat::RGBA && Format != TVPTextureFormat::RGB &&
            Format != TVPTextureFormat::Gray)
            TVPThrowExceptionMessage(TJS_N("unsupported GPU texture format %1"),
                                     TJSIntegerToString((int)format));
        if (Format == TVPTextureFormat::RGB)
            Format = TVPTextureFormat::RGBA;
        if (pixel)
        {
            if (AllocateCPU() && w > 0 && h > 0)
            {
                const auto* src = static_cast<const tjs_uint8*>(pixel);
                if (format == TVPTextureFormat::RGB)
                {
                    for (unsigned int y = 0; y < h; ++y)
                        TVPConvert24BitTo32Bit(
                            reinterpret_cast<tjs_uint32*>(Pixels.data() + (size_t)y * Pitch),
                            src + static_cast<std::ptrdiff_t>(y) * pitch, w);
                }
                else
                {
                    const size_t rowBytes = (size_t)w * (size_t)PixelSize();
                    for (unsigned int y = 0; y < h; ++y)
                        std::memcpy(Pixels.data() + (size_t)y * Pitch,
                                    src + static_cast<std::ptrdiff_t>(y) * pitch, rowBytes);
                }
                MarkFullDirty();
                CPUChanged.store(true, std::memory_order_relaxed);
                GPUChanged.store(false, std::memory_order_relaxed);
            }
            else
            {
                ClearDirty();
                CPUChanged.store(false, std::memory_order_relaxed);
            }
        }
        else
        {
            ComputePitch();
            ClearDirty();
            CPUChanged.store(false, std::memory_order_relaxed);
            GPUChanged.store(false, std::memory_order_relaxed);
        }
    }

    ~tTVPWgpuTexture2D() override
    {
        _totalVMemSize -= Pixels.size();
        ReleaseGpuTarget();
    }

    bool HasLiveGpuTarget() const
    {
        return GpuTarget != 0 && krkrwgpu3::wg::IsReady() &&
               GpuEpoch == krkrwgpu3::wg::PresenterEpoch();
    }

    bool IsGpuDirty() const { return GPUChanged || Pixels.empty(); }

    // Allocates GPU target without uploading CPU shadow (for full GPU overwrite).
    uint64_t EnsureGpuTargetForOverwrite(const tTVPWgpuTexture2D* pin0 = nullptr,
                                         const tTVPWgpuTexture2D* pin1 = nullptr,
                                         const tTVPWgpuTexture2D* pin2 = nullptr)
    {
        if (Format != TVPTextureFormat::RGBA || Width <= 0 || Height <= 0 || Width > 8192 ||
            Height > 8192 || !krkrwgpu3::wg::IsReady())
            return 0;
        const uint64_t epoch = krkrwgpu3::wg::PresenterEpoch();
        if (GpuTarget != 0 && GpuEpoch != epoch)
        {
            // The old presenter is gone; its numeric resource IDs may be reused
            // by the new presenter, so never invalidate window aliases by stale ID.
            if (InLru)
                TVPGetWgpuGpuCache().Unlink(this);
            GpuTarget = 0;
            GpuEpoch = 0;
            GpuBytes = 0;
            MarkCPUFullDirty();
        }
        if (GpuTarget == 0)
        {
            const size_t needed = (size_t)Width * (size_t)Height * 4u;
            auto& cache = TVPGetWgpuGpuCache();
            cache.EnsureHookRegistered();
            if (!cache.EvictForAllocation(needed, this, pin0, pin1, pin2))
                return 0;
            GpuTarget = krkrwgpu3::wg::TargetCreate((uint32_t)Width, (uint32_t)Height);
            if (GpuTarget == 0)
                return 0;
            GpuEpoch = epoch;
            cache.LinkFront(this, needed);
            if (Pixels.empty() && !krkrwgpu3::wg::TargetClear(GpuTarget, 0))
            {
                ReleaseGpuTarget();
                return 0;
            }
        }
        else
        {
            TVPGetWgpuGpuCache().Touch(this);
        }
        return GpuTarget;
    }

    uint64_t GetGpuTarget(const tTVPWgpuTexture2D* pin0 = nullptr,
                          const tTVPWgpuTexture2D* pin1 = nullptr,
                          const tTVPWgpuTexture2D* pin2 = nullptr)
    {
        if (Format != TVPTextureFormat::RGBA || Width <= 0 || Height <= 0 || Width > 8192 ||
            Height > 8192 || !krkrwgpu3::wg::IsReady())
            return 0;
        const uint64_t epoch = krkrwgpu3::wg::PresenterEpoch();
        if (GpuTarget != 0 && GpuEpoch != epoch)
        {
            // Do not invalidate aliases on stale IDs after presenter reset.
            if (InLru)
                TVPGetWgpuGpuCache().Unlink(this);
            GpuTarget = 0;
            GpuEpoch = 0;
            GpuBytes = 0;
            MarkCPUFullDirty();
        }
        bool freshlyCreated = false;
        if (GpuTarget == 0)
        {
            const size_t needed = (size_t)Width * (size_t)Height * 4u;
            auto& cache = TVPGetWgpuGpuCache();
            cache.EnsureHookRegistered();
            if (!cache.EvictForAllocation(needed, this, pin0, pin1, pin2))
                return 0;
            GpuTarget = krkrwgpu3::wg::TargetCreate((uint32_t)Width, (uint32_t)Height);
            if (GpuTarget == 0)
                return 0;
            GpuEpoch = epoch;
            freshlyCreated = true;
            cache.LinkFront(this, needed);
            if (!Pixels.empty())
            {
                MarkCPUFullDirty();
            }
            else
            {
                if (!krkrwgpu3::wg::TargetClear(GpuTarget, 0))
                {
                    ReleaseGpuTarget();
                    return 0;
                }
                std::lock_guard<std::mutex> lock(DirtyMutex);
                CPUChanged.store(false, std::memory_order_relaxed);
                GPUChanged.store(false, std::memory_order_relaxed);
                DirtyX0 = Width;
                DirtyY0 = Height;
                DirtyX1 = 0;
                DirtyY1 = 0;
                ++DirtyVersion;
            }
        }
        else
        {
            TVPGetWgpuGpuCache().Touch(this);
        }
        int dx0 = 0, dy0 = 0, dx1 = 0, dy1 = 0;
        uint64_t dirtyVersion = 0;
        bool cpuPending = false;
        bool gpuDirty = false;
        const bool hasDirty =
            GetUploadSnapshot(dx0, dy0, dx1, dy1, dirtyVersion, cpuPending, gpuDirty);
        if (cpuPending && !gpuDirty)
        {
            const int x0 = std::max(0, std::min(dx0, (int)Width));
            const int y0 = std::max(0, std::min(dy0, (int)Height));
            const int x1 = std::max(0, std::min(dx1, (int)Width));
            const int y1 = std::max(0, std::min(dy1, (int)Height));
            if (hasDirty && x1 > x0 && y1 > y0 && !Pixels.empty())
            {
                const uint32_t dw = (uint32_t)(x1 - x0);
                const uint32_t dh = (uint32_t)(y1 - y0);
                const size_t offset = (size_t)y0 * (size_t)Pitch + (size_t)x0 * 4u;
                const size_t span = (size_t)Pitch * (dh - 1u) + (size_t)dw * 4u;
                if (!krkrwgpu3::wg::TargetUploadRect(GpuTarget, (uint32_t)x0, (uint32_t)y0, dw, dh,
                                                     (uint32_t)Pitch, Pixels.data() + offset, span))
                {
                    if (freshlyCreated)
                        ReleaseGpuTarget();
                    return 0;
                }
            }
            // If dirty metadata changed while the snapshot was being uploaded,
            // keep the pending flag/dirty rect so the next target access retries.
            // CPU pixel buffers themselves are serialized by the engine main thread.
            FinishGpuUpload(dirtyVersion);
        }
        return GpuTarget;
    }

    void MarkGPUChanged(int x0 = -1, int y0 = -1, int x1 = -1, int y1 = -1)
    {
        std::lock_guard<std::mutex> lock(DirtyMutex);
        const bool fullDirty =
            x0 < 0 || y0 < 0 || x1 < 0 || y1 < 0 ||
            (CPUChanged.load(std::memory_order_relaxed) &&
             !GPUChanged.load(std::memory_order_relaxed));
        CPUChanged.store(false, std::memory_order_relaxed);
        GPUChanged.store(true, std::memory_order_relaxed);
        if (fullDirty)
        {
            MarkFullDirtyLocked();
            return;
        }
        x0 = std::max(0, std::min(x0, (int)Width));
        y0 = std::max(0, std::min(y0, (int)Height));
        x1 = std::max(0, std::min(x1, (int)Width));
        y1 = std::max(0, std::min(y1, (int)Height));
        if (x0 >= x1 || y0 >= y1)
        {
            ++DirtyVersion;
            return;
        }
        if (DirtyX0 >= DirtyX1 || DirtyY0 >= DirtyY1)
        {
            DirtyX0 = x0;
            DirtyY0 = y0;
            DirtyX1 = x1;
            DirtyY1 = y1;
        }
        else
        {
            DirtyX0 = std::min(DirtyX0, x0);
            DirtyY0 = std::min(DirtyY0, y0);
            DirtyX1 = std::max(DirtyX1, x1);
            DirtyY1 = std::max(DirtyY1, y1);
        }
        ++DirtyVersion;
    }

    bool SyncCPU()
    {
        std::lock_guard<std::mutex> syncLock(SyncMutex);
        if (Format != TVPTextureFormat::RGBA)
        {
            if (Pixels.empty() && !AllocateCPU())
                return false;
            std::lock_guard<std::mutex> lock(DirtyMutex);
            CPUChanged.store(false, std::memory_order_relaxed);
            GPUChanged.store(false, std::memory_order_relaxed);
            return true;
        }
        if (Pixels.empty())
        {
            bool live = HasLiveGpuTarget();
            if (!live && GpuTarget != 0)
            {
                if (krkrwgpu3::wg::IsReady() &&
                    GpuEpoch == krkrwgpu3::wg::PresenterEpoch())
                    krkrwgpu3::TVPInvalidateWindowAlias(GpuTarget);
                if (InLru)
                    TVPGetWgpuGpuCache().Unlink(this);
                GpuTarget = 0;
                GpuEpoch = 0;
                GpuBytes = 0;
            }
            if (!AllocateCPU())
                return false;
            if (live)
            {
                const uint64_t readbackBegin = TVPGetRoughTickCount();
                const bool readbackOk = krkrwgpu3::wg::TargetReadTopDown(
                    GpuTarget, Pixels.data(), Pixels.size(), (uint32_t)Pitch);
                const uint64_t readbackEnd = TVPGetRoughTickCount();
                const uint64_t readbackMs = readbackEnd - readbackBegin;
                static uint64_t lastSlowReadbackLog = 0;
                if (!readbackOk ||
                    (readbackMs >= 50 && readbackEnd - lastSlowReadbackLog >= 1000))
                {
                    if (readbackOk)
                        lastSlowReadbackLog = readbackEnd;
                    TVPAddImportantLog(ttstr(TJS_N("wgpu readback ")) +
                                       ttstr((tjs_int)Width) + TJS_N("x") +
                                       ttstr((tjs_int)Height) +
                                       (readbackOk ? TJS_N(" ok ") : TJS_N(" failed ")) +
                                       ttstr((tjs_int)readbackMs) + TJS_N("ms"));
                }
                if (!readbackOk)
                {
                    _totalVMemSize -= Pixels.size();
                    std::vector<tjs_uint8>().swap(Pixels);
                    return false;
                }
            }
            std::lock_guard<std::mutex> lock(DirtyMutex);
            CPUChanged.store(false, std::memory_order_relaxed);
            GPUChanged.store(false, std::memory_order_relaxed);
            DirtyX0 = Width;
            DirtyY0 = Height;
            DirtyX1 = 0;
            DirtyY1 = 0;
            ++DirtyVersion;
            return true;
        }
        if (!GPUChanged)
            return true;
        if (!HasLiveGpuTarget())
        {
            const bool staleEpoch =
                GpuTarget != 0 &&
                (!krkrwgpu3::wg::IsReady() ||
                 GpuEpoch != krkrwgpu3::wg::PresenterEpoch());
            if (GpuTarget != 0)
            {
                // Only a still-live target in the current presenter may touch
                // the window alias; stale numeric IDs may be reused.
                if (krkrwgpu3::wg::IsReady() && GpuEpoch == krkrwgpu3::wg::PresenterEpoch())
                    krkrwgpu3::TVPInvalidateWindowAlias(GpuTarget);
                if (InLru)
                    TVPGetWgpuGpuCache().Unlink(this);
                GpuTarget = 0;
                GpuEpoch = 0;
                GpuBytes = 0;
            }
            if (staleEpoch)
            {
                // The presenter was reset and the GPU shadow is gone; ensure
                // the CPU shadow is re-uploaded if a new target is created.
                MarkCPUFullDirty();
            }
            else
            {
                std::lock_guard<std::mutex> lock(DirtyMutex);
                GPUChanged.store(false, std::memory_order_relaxed);
            }
            return true;
        }
        int dx0 = 0, dy0 = 0, dx1 = 0, dy1 = 0;
        uint64_t dirtyVersion = 0;
        const bool hasDirty = GetDirtySnapshot(dx0, dy0, dx1, dy1, dirtyVersion);
        const int x0 = std::max(0, std::min(dx0, (int)Width));
        const int y0 = std::max(0, std::min(dy0, (int)Height));
        const int x1 = std::max(0, std::min(dx1, (int)Width));
        const int y1 = std::max(0, std::min(dy1, (int)Height));
        const bool fullRect = !hasDirty || x0 >= x1 || y0 >= y1 ||
                              (x0 == 0 && y0 == 0 && x1 == (int)Width &&
                               y1 == (int)Height);
        const uint64_t readbackBegin = TVPGetRoughTickCount();
        bool readbackOk;
        if (fullRect)
        {
            readbackOk = krkrwgpu3::wg::TargetReadTopDown(
                GpuTarget, Pixels.data(), Pixels.size(), (uint32_t)Pitch);
        }
        else
        {
            const uint32_t rw = (uint32_t)(x1 - x0);
            const uint32_t rh = (uint32_t)(y1 - y0);
            const size_t offset = (size_t)y0 * (size_t)Pitch + (size_t)x0 * 4u;
            const size_t span = (size_t)Pitch * (rh - 1u) + (size_t)rw * 4u;
            readbackOk = krkrwgpu3::wg::TargetReadRectTopDown(
                GpuTarget, (uint32_t)x0, (uint32_t)y0, rw, rh, Pixels.data() + offset, span,
                (uint32_t)Pitch);
        }
        const uint64_t readbackEnd = TVPGetRoughTickCount();
        const uint64_t readbackMs = readbackEnd - readbackBegin;
        static uint64_t lastSlowReadbackLog = 0;
        if (!readbackOk ||
            (readbackMs >= 50 && readbackEnd - lastSlowReadbackLog >= 1000))
        {
            if (readbackOk)
                lastSlowReadbackLog = readbackEnd;
            TVPAddImportantLog(ttstr(TJS_N("wgpu readback ")) + ttstr((tjs_int)Width) +
                               TJS_N("x") + ttstr((tjs_int)Height) +
                               (readbackOk ? TJS_N(" ok ") : TJS_N(" failed ")) +
                               ttstr((tjs_int)readbackMs) + TJS_N("ms"));
        }
        if (!readbackOk)
            return false;
        FinishSyncCPU(dirtyVersion);
        return true;
    }

    TVPTextureFormat::e GetFormat() const override { return Format; }
    tjs_int GetPitch() const override { return Pitch; }
    bool IsStatic() override { return false; }
    bool IsOpaque() override { return false; }

    bool IsCPUResident() const override { return !GPUChanged && !Pixels.empty(); }
    void* GetTextureHandle() override
    {
        return reinterpret_cast<void*>(static_cast<uintptr_t>(GetGpuTarget()));
    }
    void MarkCPUModified() override
    {
        if (Pixels.empty())
        {
            // Full-write callers discard the old image before overwriting every
            // pixel; allocate a fresh shadow without reading the GPU back.
            if (!AllocateCPU())
                return;
            std::lock_guard<std::mutex> lock(DirtyMutex);
            MarkFullDirtyLocked();
            CPUChanged.store(true, std::memory_order_relaxed);
            GPUChanged.store(false, std::memory_order_relaxed);
            return;
        }
        MarkCPUFullDirty();
    }
    void InvalidateCPUCache() override
    {
        if (Format == TVPTextureFormat::RGBA)
        {
            MarkGPUChanged();
        }
        else
        {
            MarkCPUFullDirty();
        }
    }

    const void* GetScanLineForRead(tjs_uint line) override
    {
        if (!SyncCPU())
            return nullptr;
        if (Pixels.empty() || line >= (tjs_uint)Height)
            return nullptr;
        return Pixels.data() + (size_t)Pitch * line;
    }
    void* GetScanLineForWrite(tjs_uint line) override
    {
        if (!SyncCPU())
            return nullptr;
        if (Pixels.empty() || line >= (tjs_uint)Height)
            return nullptr;
        // Callers routinely obtain GetScanLineForWrite(0) or (top) once and
        // advance across subsequent rows via Pitch; dirty through Height.
        MarkCPUDirtyRect(0, (int)line, (int)Width, (int)Height);
        return Pixels.data() + (size_t)Pitch * line;
    }
    uint32_t GetPoint(int x, int y) override
    {
        if (x < 0 || y < 0 || x >= (int)Width || y >= (int)Height)
            return 0;
        if (Format == TVPTextureFormat::Gray)
        {
            if (!SyncCPU() || Pixels.empty())
                return 0;
            return Pixels[(size_t)y * (size_t)Pitch + (size_t)x];
        }
        if (!Pixels.empty() && !GPUChanged)
            return reinterpret_cast<const uint32_t*>(Pixels.data() + (size_t)y * (size_t)Pitch)[x];
        // Hit tests and pixel getters often read one pixel from a GPU-resident
        // layer; avoid syncing the entire CPU shadow for a single sample.
        if (HasLiveGpuTarget())
        {
            uint32_t color = 0;
            if (krkrwgpu3::wg::TargetReadPixel(GpuTarget, (uint32_t)x, (uint32_t)y, color))
                return color;
        }
        if (!SyncCPU() || Pixels.empty())
            return 0;
        return reinterpret_cast<const uint32_t*>(Pixels.data() + (size_t)y * (size_t)Pitch)[x];
    }
    void SetPoint(int x, int y, uint32_t color) override
    {
        if (!SyncCPU())
            return;
        if (Pixels.empty() || x < 0 || y < 0 || x >= (int)Width || y >= (int)Height)
            return;
        if (Format == TVPTextureFormat::Gray)
            Pixels[(size_t)y * (size_t)Pitch + (size_t)x] = (tjs_uint8)color;
        else
            reinterpret_cast<uint32_t*>(Pixels.data() + (size_t)y * (size_t)Pitch)[x] = color;
        MarkCPUDirtyRect(x, y, x + 1, y + 1);
    }
    void Update(const void* pixel,
                TVPTextureFormat::e format,
                int pitch,
                const tTVPRect& rc) override
    {
        if (!pixel)
            return;
        const bool rgbToRgba = (format == TVPTextureFormat::RGB && Format == TVPTextureFormat::RGBA);
        if (!rgbToRgba && format != Format)
            return;
        const int srcLeft = rc.left < 0 ? -rc.left : 0;
        const int srcTop = rc.top < 0 ? -rc.top : 0;
        const int dstLeft = std::max(0, (int)rc.left);
        const int dstTop = std::max(0, (int)rc.top);
        const int dstRight = std::min((int)Width, (int)rc.right);
        const int dstBottom = std::min((int)Height, (int)rc.bottom);
        const int copyWidth = dstRight - dstLeft;
        const int copyHeight = dstBottom - dstTop;
        if (copyWidth <= 0 || copyHeight <= 0)
            return;
        const bool fullOverwrite =
            (dstLeft == 0 && dstTop == 0 && copyWidth == (int)Width && copyHeight == (int)Height);
        if (!fullOverwrite)
        {
            if (!SyncCPU() || Pixels.empty())
                return;
        }
        else if (Pixels.empty())
        {
            if (!AllocateCPU())
                return;
        }
        const int srcBpp = (format == TVPTextureFormat::RGB)
                               ? 3
                               : (format == TVPTextureFormat::Gray ? 1 : 4);
        const auto* srcBase = static_cast<const tjs_uint8*>(pixel) +
                              static_cast<std::ptrdiff_t>(srcTop) * pitch +
                              static_cast<std::ptrdiff_t>(srcLeft) * srcBpp;
        if (rgbToRgba)
        {
            for (int y = 0; y < copyHeight; ++y)
                TVPConvert24BitTo32Bit(
                    reinterpret_cast<tjs_uint32*>(Pixels.data() +
                                                  (size_t)(dstTop + y) * (size_t)Pitch) +
                        dstLeft,
                    srcBase + static_cast<std::ptrdiff_t>(y) * pitch, copyWidth);
        }
        else
        {
            const size_t rowBytes = (size_t)copyWidth * (size_t)PixelSize();
            for (int y = 0; y < copyHeight; ++y)
                std::memcpy(Pixels.data() + (size_t)(dstTop + y) * (size_t)Pitch +
                                (size_t)dstLeft * (size_t)PixelSize(),
                            srcBase + static_cast<std::ptrdiff_t>(y) * pitch, rowBytes);
        }
        if (fullOverwrite)
            MarkCPUFullDirty();
        else
            MarkCPUDirtyRect(dstLeft, dstTop, dstRight, dstBottom);
    }
    void SetSize(unsigned int w, unsigned int h) override
    {
        _totalVMemSize -= Pixels.size();
        ReleaseGpuTarget();
        Width = w;
        Height = h;
        std::vector<tjs_uint8>().swap(Pixels);
        ComputePitch();
        ClearDirty();
        CPUChanged.store(false, std::memory_order_relaxed);
        GPUChanged.store(false, std::memory_order_relaxed);
    }
    bool GetTextureData(void* picData, tjs_int& pic_pitch) override
    {
        if (!picData)
            return false;
        if (!SyncCPU())
        {
            *static_cast<void**>(picData) = nullptr;
            pic_pitch = 0;
            return false;
        }
        *static_cast<void**>(picData) = Pixels.empty() ? nullptr : Pixels.data();
        pic_pitch = Pitch;
        return false;
    }
    uintptr_t GetNativeHandle() override
    {
        if (Format != TVPTextureFormat::RGBA || !krkrwgpu3::wg::IsReady())
            return 0;
        return static_cast<uintptr_t>(GetGpuTarget());
    }
    size_t GetMemorySize() const { return Pixels.size() + GpuBytes; }
};

void tTVPWgpuGpuCache::LinkFront(tTVPWgpuTexture2D* tex, size_t bytes)
{
    if (!tex || tex->InLru)
        return;
    tex->GpuBytes = bytes;
    tex->LruPrev = nullptr;
    tex->LruNext = Head;
    if (Head)
        Head->LruPrev = tex;
    else
        Tail = tex;
    Head = tex;
    tex->InLru = true;
    TotalGpuBytes += bytes;
    ++LiveGpuCount;
}

void tTVPWgpuGpuCache::Unlink(tTVPWgpuTexture2D* tex)
{
    if (!tex || !tex->InLru)
        return;
    if (tex->LruPrev)
        tex->LruPrev->LruNext = tex->LruNext;
    else
        Head = tex->LruNext;
    if (tex->LruNext)
        tex->LruNext->LruPrev = tex->LruPrev;
    else
        Tail = tex->LruPrev;
    tex->LruPrev = nullptr;
    tex->LruNext = nullptr;
    tex->InLru = false;
    if (TotalGpuBytes >= tex->GpuBytes)
        TotalGpuBytes -= tex->GpuBytes;
    else
        TotalGpuBytes = 0;
    if (LiveGpuCount > 0)
        --LiveGpuCount;
    tex->GpuBytes = 0;
}

void tTVPWgpuGpuCache::Touch(tTVPWgpuTexture2D* tex)
{
    if (!tex || !tex->InLru || Head == tex)
        return;
    if (tex->LruPrev)
        tex->LruPrev->LruNext = tex->LruNext;
    if (tex->LruNext)
        tex->LruNext->LruPrev = tex->LruPrev;
    else
        Tail = tex->LruPrev;
    tex->LruPrev = nullptr;
    tex->LruNext = Head;
    if (Head)
        Head->LruPrev = tex;
    else
        Tail = tex;
    Head = tex;
}

bool tTVPWgpuGpuCache::EvictForAllocation(size_t neededBytes,
                                          const tTVPWgpuTexture2D* pin0,
                                          const tTVPWgpuTexture2D* pin1,
                                          const tTVPWgpuTexture2D* pin2,
                                          const tTVPWgpuTexture2D* pin3)
{
    auto isProtected = [&](const tTVPWgpuTexture2D* t) {
        return t == pin0 || t == pin1 || t == pin2 || t == pin3 ||
               (t->HasLiveGpuTarget() && krkrwgpu3::TVPIsWindowAliasedTarget(t->GpuTarget));
    };
    if (neededBytes > kDefaultVramBudgetBytes)
        return false;
    auto overBudget = [&]() {
        return TotalGpuBytes > kDefaultVramBudgetBytes - neededBytes ||
               LiveGpuCount >= kMaxLiveGpuTargets;
    };
    if (!overBudget())
        return true;

    // Pass 1: evict CPU-clean LRU targets first (zero GPU->CPU readback).
    for (tTVPWgpuTexture2D* cur = Tail; cur && overBudget();)
    {
        tTVPWgpuTexture2D* prev = cur->LruPrev;
        if (!isProtected(cur) && !cur->IsGpuDirty())
            cur->EvictFromGpu();
        cur = prev;
    }
    // Pass 2: if still over budget, sync and evict GPU-dirty LRU targets.
    for (tTVPWgpuTexture2D* cur = Tail; cur && overBudget();)
    {
        tTVPWgpuTexture2D* prev = cur->LruPrev;
        if (!isProtected(cur))
            cur->EvictFromGpu();
        cur = prev;
    }
    // The budget is a hard limit: callers must fall back to the CPU path if
    // protected/pinned targets still prevent the allocation from fitting.
    return !overBudget();
}

void tTVPWgpuGpuCache::TrimToBudget(size_t targetBytes, size_t targetCount, bool evictDirty)
{
    const bool keepWindowAliases = (targetBytes > 0 || targetCount > 0);
    auto isProtected = [&](const tTVPWgpuTexture2D* t) {
        return keepWindowAliases && t->HasLiveGpuTarget() &&
               krkrwgpu3::TVPIsWindowAliasedTarget(t->GpuTarget);
    };
    auto overTarget = [&]() { return TotalGpuBytes > targetBytes || LiveGpuCount > targetCount; };
    for (tTVPWgpuTexture2D* cur = Tail; cur && overTarget();)
    {
        tTVPWgpuTexture2D* prev = cur->LruPrev;
        if (!isProtected(cur) && !cur->IsGpuDirty())
            cur->EvictFromGpu();
        cur = prev;
    }
    for (tTVPWgpuTexture2D* cur = Tail; cur && overTarget();)
    {
        tTVPWgpuTexture2D* prev = cur->LruPrev;
        const bool isWindowAlias = cur->HasLiveGpuTarget() &&
                                   krkrwgpu3::TVPIsWindowAliasedTarget(cur->GpuTarget);
        if (!isProtected(cur) && isWindowAlias && !evictDirty)
        {
            // OnCompact: detach the alias without a synchronous CPU readback.
            cur->DetachWindowAliasFromGpu();
        }
        else if (!isProtected(cur) && evictDirty)
        {
            cur->EvictFromGpu();
        }
        cur = prev;
    }
}

void tTVPWgpuGpuCache::OnCompact(tjs_int level)
{
    // Scratch snapshots live in the Rust presenter and are outside the LRU
    // budget; release them on any compact request so they do not survive
    // background/minimize memory pressure.
    krkrwgpu3::wg::TrimCaches();
    if (auto* backend = krkrwgpu3::TVPGetRenderBackend())
        backend->ReleaseCompactCaches();
    // Explicit compact requests are delivered on the main/UI thread. Evict
    // CPU-clean targets and Rust scratch snapshots without synchronously
    // reading back ordinary GPU-dirty targets here: that stalls transitions
    // and saveload screen changes by tens to hundreds of milliseconds. Only
    // window aliases are still invalidated on MAX (falling back to the window
    // texture), and EvictForAllocation still bounds dirty targets on demand.
    if (level >= TVP_COMPACT_LEVEL_MAX)
        TrimToBudget(0, 0, false);
    else if (level >= TVP_COMPACT_LEVEL_MINIMIZE)
        TrimToBudget(32u * 1024u * 1024u, 128u, false);
    else if (level >= TVP_COMPACT_LEVEL_DEACTIVATE)
        TrimToBudget(96u * 1024u * 1024u, 512u, false);
}

class tTVPWgpuRenderManager : public tTVPSoftwareRenderManager
{
    unsigned int GPUDrawCount = 0;
    unsigned int GPUFallbackCount = 0;
    std::map<std::string, unsigned int> GPUFallbackByMethod;
    bool LoggedActive = false;

    struct ModeInfo
    {
        int mode = -1; // -1 = unsupported (CPU fallback)
        int expectedSources = 1;
        bool readsDst = true;
    };

    static ModeInfo ClassifyMethod(const std::string& name)
    {
        if (name == "Copy") return {0, 1, false};
        if (name == "CopyOpaqueImage") return {1, 1, false};
        if (name == "CopyColor") return {2, 1, true};
        if (name == "CopyMask") return {3, 1, true};
        if (name == "FillARGB") return {4, 0, false};
        if (name == "FillColor") return {5, 0, true};
        if (name == "FillMask") return {6, 0, true};
        if (name == "RemoveConstOpacity") return {7, 0, true};
        if (name == "AlphaBlend" || name == "PsAlphaBlend") return {8, 1, true};
        if (name == "AdditiveAlphaBlend") return {9, 1, true};
        if (name == "ConstColorAlphaBlend") return {10, 0, true};
        if (name == "ConstAlphaBlend_HDA") return {11, 1, true};
        if (name == "ConstAlphaBlend_SD") return {12, 2, false};
        if (name == "AddBlend" || name == "AddBlend_HDA") return {13, 1, true};
        if (name == "PsAddBlend") return {14, 1, true};
        if (name == "ConstColorAlphaBlend_a") return {15, 0, true};
        if (name == "ConstAlphaBlend" || name == "AlphaBlend_SD") return {16, 1, true};
        if (name == "AlphaBlend_a" || name == "PerspectiveAlphaBlend_a") return {17, 1, true};
        if (name == "AdditiveAlphaBlend_a") return {18, 1, true};
        if (name == "ConstAlphaBlend_a") return {19, 1, true};
        if (name == "AlphaBlend_d") return {20, 1, true};
        if (name == "ConstAlphaBlend_d") return {21, 1, true};
        if (name == "ConstColorAlphaBlend_d") return {22, 0, true};
        if (name == "SubBlend" || name == "SubBlend_HDA") return {23, 1, true};
        if (name == "PsSubBlend") return {24, 1, true};
        if (name == "ColorDodgeBlend" || name == "ColorDodgeBlend_HDA") return {25, 1, true};
        if (name == "PsColorDodgeBlend") return {26, 1, true};
        if (name == "PsColorDodge5Blend") return {27, 1, true};
        if (name == "ConstAlphaBlend_SD_a") return {28, 2, false};
        if (name == "ConstAlphaBlend_SD_d") return {29, 2, false};
        if (name == "DarkenBlend" || name == "DarkenBlend_HDA") return {30, 1, true};
        if (name == "PsDarkenBlend") return {31, 1, true};
        if (name == "LightenBlend" || name == "LightenBlend_HDA") return {32, 1, true};
        if (name == "PsLightenBlend") return {33, 1, true};
        if (name == "PsOverlayBlend") return {34, 1, true};
        if (name == "PsHardLightBlend") return {35, 1, true};
        if (name == "PsSoftLightBlend") return {36, 1, true};
        if (name == "PsColorBurnBlend") return {37, 1, true};
        if (name == "PsDiffBlend") return {38, 1, true};
        if (name == "PsDiff5Blend") return {39, 1, true};
        if (name == "MulBlend" || name == "MulBlend_HDA") return {40, 1, true};
        if (name == "PsMulBlend") return {41, 1, true};
        if (name == "ScreenBlend" || name == "ScreenBlend_HDA") return {42, 1, true};
        if (name == "PsScreenBlend") return {43, 1, true};
        if (name == "PsExclusionBlend") return {44, 1, true};
        if (name == "UnivTransBlend_d") return {45, 3, false};
        if (name == "UnivTransBlend_a") return {46, 3, false};
        if (name == "UnivTransBlend") return {47, 3, false};
        return {-1, 0, true};
    }

    bool GPUOperateRect(iTVPRenderMethod* method,
                        iTVPTexture2D* tar,
                        iTVPTexture2D* reftar,
                        const tTVPRect& rctar,
                        const tRenderTexRectArray& textures)
    {
        (void)reftar;
        if (!method || !krkrwgpu3::wg::IsReady() || rctar.get_width() <= 0 ||
            rctar.get_height() <= 0 || rctar.left < 0 || rctar.top < 0)
            return false;
        const ModeInfo info = ClassifyMethod(method->GetName());
        if (info.mode < 0 || (int)textures.size() != info.expectedSources)
            return false;

        auto* target = dynamic_cast<tTVPWgpuTexture2D*>(tar);
        if (!target || target->GetFormat() != TVPTextureFormat::RGBA)
            return false;
        if (rctar.right > (tjs_int)target->GetWidth() ||
            rctar.bottom > (tjs_int)target->GetHeight())
            return false;

        tTVPWgpuTexture2D* source = nullptr;
        tTVPWgpuTexture2D* source2 = nullptr;
        std::unique_ptr<tTVPWgpuTexture2D> tempSource;
        std::unique_ptr<tTVPWgpuTexture2D> tempSource2;
        uint64_t srcId = 0;
        uint64_t src2Id = 0;
        tTVPRect srcRect = rctar;
        tTVPRect src2Rect = rctar;
        auto wrapSoftwareSource = [](iTVPTexture2D* raw)
            -> std::unique_ptr<tTVPWgpuTexture2D> {
            if (!raw)
                return nullptr;
            const TVPTextureFormat::e format = raw->GetFormat();
            if (format != TVPTextureFormat::RGBA && format != TVPTextureFormat::RGB)
                return nullptr;
            const int rw = raw->GetWidth(), rh = raw->GetHeight();
            const void* pixels = raw->GetPixelData();
            if (rw <= 0 || rh <= 0 || !pixels)
                return nullptr;
            return std::make_unique<tTVPWgpuTexture2D>(pixels, raw->GetPitch(), rw, rh, format);
        };
        if (info.expectedSources >= 1)
        {
            iTVPTexture2D* rawSource = textures[0].first;
            source = dynamic_cast<tTVPWgpuTexture2D*>(rawSource);
            if (!source)
            {
                tempSource = wrapSoftwareSource(rawSource);
                source = tempSource.get();
            }
            if (!source || source->GetFormat() != TVPTextureFormat::RGBA)
                return false;
            srcRect = textures[0].second;
            if (srcRect.left < 0 || srcRect.top < 0 || srcRect.get_width() <= 0 ||
                srcRect.get_height() <= 0 || srcRect.right > (tjs_int)source->GetWidth() ||
                srcRect.bottom > (tjs_int)source->GetHeight())
                return false;
        }
        if (info.expectedSources >= 2)
        {
            iTVPTexture2D* rawSource2 = textures[1].first;
            source2 = dynamic_cast<tTVPWgpuTexture2D*>(rawSource2);
            if (!source2)
            {
                tempSource2 = wrapSoftwareSource(rawSource2);
                source2 = tempSource2.get();
            }
            if (!source2 || source2->GetFormat() != TVPTextureFormat::RGBA)
                return false;
            src2Rect = textures[1].second;
            if (src2Rect.left < 0 || src2Rect.top < 0 ||
                src2Rect.get_width() != srcRect.get_width() ||
                src2Rect.get_height() != srcRect.get_height() ||
                src2Rect.right > (tjs_int)source2->GetWidth() ||
                src2Rect.bottom > (tjs_int)source2->GetHeight())
                return false;
        }
        uint64_t src3Id = 0;
        tTVPRect ruleRect = rctar;
        std::unique_ptr<tTVPWgpuTexture2D> tempRule;
        tTVPWgpuTexture2D* rulePin = nullptr;
        if (info.expectedSources == 3)
        {
            iTVPTexture2D* rule = textures[2].first;
            if (!rule)
                return false;
            ruleRect = textures[2].second;
            const int rw = rule->GetWidth(), rh = rule->GetHeight();
            if (rw <= 0 || rh <= 0 || ruleRect.left < 0 || ruleRect.top < 0 ||
                ruleRect.get_width() <= 0 || ruleRect.get_height() <= 0 ||
                ruleRect.right > rw || ruleRect.bottom > rh)
                return false;
            auto* wgpuRule = dynamic_cast<tTVPWgpuTexture2D*>(rule);
            if (wgpuRule && wgpuRule->GetFormat() == TVPTextureFormat::RGBA)
            {
                rulePin = wgpuRule;
                src3Id = wgpuRule->GetGpuTarget(target, source, source2);
            }
            else
            {
                const TVPTextureFormat::e rf = rule->GetFormat();
                const void* pixels = rule->GetPixelData();
                if (!pixels || (rf != TVPTextureFormat::RGBA && rf != TVPTextureFormat::RGB &&
                                rf != TVPTextureFormat::Gray))
                    return false;
                if (rf == TVPTextureFormat::Gray)
                {
                    std::vector<uint8_t> rgba((size_t)rw * (size_t)rh * 4u);
                    const uint8_t* src = static_cast<const uint8_t*>(pixels);
                    const int spitch = rule->GetPitch();
                    for (int y = 0; y < rh; ++y)
                    {
                        const uint8_t* srow = src + (size_t)y * spitch;
                        uint8_t* drow = rgba.data() + (size_t)y * rw * 4u;
                        for (int x = 0; x < rw; ++x)
                        {
                            const uint8_t g = srow[x];
                            drow[x * 4 + 0] = g;
                            drow[x * 4 + 1] = g;
                            drow[x * 4 + 2] = g;
                            drow[x * 4 + 3] = 255;
                        }
                    }
                    tempRule = std::make_unique<tTVPWgpuTexture2D>(rgba.data(), rw * 4, rw, rh,
                                                                    TVPTextureFormat::RGBA);
                }
                else
                {
                    tempRule = std::make_unique<tTVPWgpuTexture2D>(pixels, rule->GetPitch(), rw,
                                                                    rh, rf);
                }
                rulePin = tempRule.get();
                src3Id = tempRule->GetGpuTarget(target, source, source2);
            }
            if (!src3Id)
                return false;
        }
        if (source)
        {
            srcId = source->GetGpuTarget(target, source2, rulePin);
            if (!srcId)
                return false;
        }
        if (source2)
        {
            src2Id = source2->GetGpuTarget(target, source, rulePin);
            if (!src2Id)
                return false;
        }

        const bool fullOverwrite = !info.readsDst && rctar.left == 0 && rctar.top == 0 &&
                                   rctar.right == (tjs_int)target->GetWidth() &&
                                   rctar.bottom == (tjs_int)target->GetHeight() &&
                                   target != source && target != source2;
        const uint64_t dstId =
            fullOverwrite ? target->EnsureGpuTargetForOverwrite(source, source2, rulePin)
                          : target->GetGpuTarget(source, source2, rulePin);
        if (!dstId)
            return false;

        const bool stretched = info.expectedSources >= 1 &&
                               (srcRect.get_width() != rctar.get_width() ||
                                srcRect.get_height() != rctar.get_height());
        const uint32_t flags = (stretched && StretchType != stNearest) ? 1u : 0u;
        const unsigned int color = method->GetParameterColor4B();
        int opa = method->GetParameterOpa();
        if (opa < 0)
            opa = 0;
        if (opa > 255)
            opa = 255;

        KrLayerOpCmd cmd{};
        cmd.dst = dstId;
        cmd.src = srcId;
        cmd.src2 = src2Id;
        cmd.src3 = src3Id;
        cmd.src3_rect[0] = (uint32_t)ruleRect.left;
        cmd.src3_rect[1] = (uint32_t)ruleRect.top;
        cmd.src3_rect[2] = (uint32_t)ruleRect.get_width();
        cmd.src3_rect[3] = (uint32_t)ruleRect.get_height();
        cmd.param0 = method->GetParameterInt(0);
        cmd.param1 = method->GetParameterInt(1);
        cmd.dst_rect[0] = (uint32_t)rctar.left;
        cmd.dst_rect[1] = (uint32_t)rctar.top;
        cmd.dst_rect[2] = (uint32_t)rctar.get_width();
        cmd.dst_rect[3] = (uint32_t)rctar.get_height();
        cmd.src_rect[0] = (uint32_t)srcRect.left;
        cmd.src_rect[1] = (uint32_t)srcRect.top;
        cmd.src_rect[2] = (uint32_t)srcRect.get_width();
        cmd.src_rect[3] = (uint32_t)srcRect.get_height();
        cmd.src2_rect[0] = (uint32_t)src2Rect.left;
        cmd.src2_rect[1] = (uint32_t)src2Rect.top;
        cmd.src2_rect[2] = (uint32_t)src2Rect.get_width();
        cmd.src2_rect[3] = (uint32_t)src2Rect.get_height();
        cmd.mode = (uint32_t)info.mode;
        cmd.flags = flags;
        cmd.opacity = opa / 255.0f;
        // FillMask stores alpha in opacity parameter rather than color4B.
        if (info.mode == 6)
        {
            cmd.fill_color[0] = 0.0f;
            cmd.fill_color[1] = 0.0f;
            cmd.fill_color[2] = 0.0f;
            cmd.fill_color[3] = opa / 255.0f;
        }
        else
        {
            cmd.fill_color[0] = (color & 0xffu) / 255.0f;
            cmd.fill_color[1] = ((color >> 8) & 0xffu) / 255.0f;
            cmd.fill_color[2] = ((color >> 16) & 0xffu) / 255.0f;
            cmd.fill_color[3] = ((color >> 24) & 0xffu) / 255.0f;
        }
        if (!krkrwgpu3::wg::LayerOp(cmd))
            return false;

        target->MarkGPUChanged(rctar.left, rctar.top, rctar.right, rctar.bottom);
        ++GPUDrawCount;
        if (!LoggedActive)
        {
            TVPAddImportantLog(
                ttstr(TJS_N("GPU mixing active: wgpu render manager, first method=")) +
                method->GetName().c_str());
            LoggedActive = true;
        }
        return true;
    }

public:
    const char* GetName() override { return "wgpu"; }
    bool IsSoftware() override { return false; }

    iTVPTexture2D* CreateTexture2D(const void* pixel,
                                   int pitch,
                                   unsigned int w,
                                   unsigned int h,
                                   TVPTextureFormat::e format,
                                   int flags = RENDER_CREATE_TEXTURE_FLAG_ANY) override
    {
        (void)flags;
        return new tTVPWgpuTexture2D(pixel, pitch, w, h, format);
    }
    iTVPTexture2D* CreateTexture2D(tTVPBitmap* bmp) override
    {
        if (!bmp)
            return nullptr;
        return new tTVPWgpuTexture2D(bmp->GetBits(), bmp->GetPitch(), bmp->GetWidth(),
                                     bmp->GetHeight(),
                                     bmp->GetBPP() == 8 ? TVPTextureFormat::Gray
                                                        : TVPTextureFormat::RGBA);
    }
    iTVPTexture2D* CreateTexture2D(unsigned int neww,
                                   unsigned int newh,
                                   iTVPTexture2D* texture) override
    {
        if (!texture)
            return nullptr;
        auto* result = new tTVPWgpuTexture2D(nullptr, 0, neww, newh, texture->GetFormat());
        const unsigned int h = std::min(newh, texture->GetHeight());
        const unsigned int w = std::min(neww, texture->GetWidth());
        if (w == 0 || h == 0)
            return result;
        if (auto* srcGpu = dynamic_cast<tTVPWgpuTexture2D*>(texture);
            srcGpu && srcGpu->IsGpuDirty() && texture->GetFormat() == TVPTextureFormat::RGBA &&
            krkrwgpu3::wg::IsReady())
        {
            const uint64_t srcId = srcGpu->GetGpuTarget(result);
            const uint64_t dstId = result->EnsureGpuTargetForOverwrite(srcGpu);
            if (srcId && dstId)
            {
                bool cleared = (w == neww && h == newh) || krkrwgpu3::wg::TargetClear(dstId, 0);
                KrLayerOpCmd cmd{};
                cmd.dst = dstId;
                cmd.src = srcId;
                cmd.dst_rect[2] = w;
                cmd.dst_rect[3] = h;
                cmd.src_rect[2] = w;
                cmd.src_rect[3] = h;
                cmd.mode = 0; // Copy
                cmd.opacity = 1.0f;
                if (cleared && krkrwgpu3::wg::LayerOp(cmd))
                {
                    result->MarkGPUChanged();
                    return result;
                }
            }
        }
        if (auto* srcGpu = dynamic_cast<tTVPWgpuTexture2D*>(texture); srcGpu && !srcGpu->SyncCPU())
        {
            // Preserve the caller's original texture: never hand back an
            // uninitialized/blank texture when the source readback failed.
            delete result;
            return nullptr;
        }
        const TVPTextureFormat::e srcFmt = texture->GetFormat();
        const int pixelSize = srcFmt == TVPTextureFormat::Gray ? 1 : 4;
        for (unsigned int y = 0; y < h; ++y)
        {
            const void* srcRow = texture->GetScanLineForRead(y);
            void* dstRow = result->GetScanLineForWrite(y);
            if (!srcRow || !dstRow)
                continue;
            if (srcFmt == TVPTextureFormat::RGB)
                TVPConvert24BitTo32Bit(static_cast<tjs_uint32*>(dstRow),
                                       static_cast<const tjs_uint8*>(srcRow), w);
            else
                std::memcpy(dstRow, srcRow, (size_t)w * (size_t)pixelSize);
        }
        return result;
    }
    iTVPTexture2D* CreateTexture2D(tTJSBinaryStream* stream) override
    {
        (void)stream;
        return nullptr;
    }

    static bool SyncTextureForCPU(iTVPTexture2D* tex)
    {
        if (auto* gpuTex = dynamic_cast<tTVPWgpuTexture2D*>(tex))
            return gpuTex->SyncCPU();
        return true;
    }

    bool SyncFallbackInputs(iTVPTexture2D* tar,
                            iTVPTexture2D* reftar,
                            const tRenderTexQuadArray& textures)
    {
        if (!tar || !textures.size())
            return false;
        bool synced = SyncTextureForCPU(tar) && SyncTextureForCPU(reftar);
        for (size_t i = 0; synced && i < textures.size(); ++i)
        {
            iTVPTexture2D* tex = textures[i].first;
            if (!tex)
                synced = false;
            else
                synced = SyncTextureForCPU(tex);
        }
        if (!synced)
            TVPAddImportantLog(
                TJS_N("wgpu geometry fallback aborted: GPU readback failed"));
        return synced;
    }

    static bool isNearInt(double v)
    {
        return std::abs(v - std::round(v)) < 1e-4;
    }

    bool TryOperateRectQuad(iTVPRenderMethod* method,
                            iTVPTexture2D* target,
                            iTVPTexture2D* reftar,
                            const tTVPRect& rcclip,
                            const tTVPPointD* dstpt,
                            const tTVPPointD* srcpt,
                            const tRenderTexQuadArray& textures,
                            bool perspective,
                            bool affineBlt = false)
    {
        if (!method || !target || !dstpt || !srcpt || textures.size() != 1 ||
            !textures[0].first || !textures[0].second)
            return false;
        bool isRect;
        tTVPRect dstrect;
        tTVPRect refrect;
        if (perspective)
        {
            isRect = isDoubleEqual(srcpt[0].y, srcpt[1].y) &&
                     isDoubleEqual(srcpt[1].x, srcpt[3].x) &&
                     isDoubleEqual(srcpt[0].x, srcpt[2].x) &&
                     isDoubleEqual(srcpt[2].y, srcpt[3].y) &&
                     isDoubleEqual(dstpt[0].y, dstpt[1].y) &&
                     isDoubleEqual(dstpt[1].x, dstpt[3].x) &&
                     isDoubleEqual(dstpt[0].x, dstpt[2].x) &&
                     isDoubleEqual(dstpt[2].y, dstpt[3].y);
            dstrect = tTVPRect(dstpt[0].x, dstpt[0].y, dstpt[3].x, dstpt[3].y);
            refrect = tTVPRect(srcpt[0].x, srcpt[0].y, srcpt[3].x, srcpt[3].y);
        }
        else
        {
            isRect = isDoubleEqual(srcpt[0].y, srcpt[1].y) &&
                     isDoubleEqual(srcpt[1].x, srcpt[5].x) &&
                     isDoubleEqual(srcpt[0].x, srcpt[2].x) &&
                     isDoubleEqual(srcpt[2].y, srcpt[5].y) &&
                     isDoubleEqual(dstpt[0].y, dstpt[1].y) &&
                     isDoubleEqual(dstpt[1].x, dstpt[5].x) &&
                     isDoubleEqual(dstpt[0].x, dstpt[2].x) &&
                     isDoubleEqual(dstpt[2].y, dstpt[5].y);
            if (!isRect)
                return false;
            const double shift = affineBlt ? 0.5 : 0.0;
            const double d0x = dstpt[0].x + shift;
            const double d0y = dstpt[0].y + shift;
            const double d5x = dstpt[5].x + shift;
            const double d5y = dstpt[5].y + shift;
            if (!isNearInt(d0x) || !isNearInt(d0y) || !isNearInt(d5x) || !isNearInt(d5y) ||
                !isNearInt(srcpt[0].x) || !isNearInt(srcpt[0].y) ||
                !isNearInt(srcpt[5].x) || !isNearInt(srcpt[5].y))
                return false;
            dstrect = tTVPRect((tjs_int)std::lround(d0x), (tjs_int)std::lround(d0y),
                               (tjs_int)std::lround(d5x), (tjs_int)std::lround(d5y));
            refrect = tTVPRect((tjs_int)std::lround(srcpt[0].x), (tjs_int)std::lround(srcpt[0].y),
                               (tjs_int)std::lround(srcpt[5].x), (tjs_int)std::lround(srcpt[5].y));
        }
        if (!isRect)
            return false;
        if (dstrect.left > dstrect.right || dstrect.top > dstrect.bottom ||
            refrect.left > refrect.right || refrect.top > refrect.bottom)
            return false;
        if (refrect.right < refrect.left && dstrect.right < dstrect.left)
        {
            std::swap(refrect.left, refrect.right);
            std::swap(dstrect.left, dstrect.right);
        }
        if (refrect.bottom < refrect.top && dstrect.bottom < dstrect.top)
        {
            std::swap(refrect.bottom, refrect.top);
            std::swap(dstrect.bottom, dstrect.top);
        }
        const tTVPRect targetRect(0, 0, target->GetWidth(), target->GetHeight());
        tTVPRect clipBounds;
        if (!TVPIntersectRect(&clipBounds, rcclip, targetRect))
            return true;
        tTVPRect rcdest;
        if (!TVPIntersectRect(&rcdest, clipBounds, dstrect))
            return true;
        const tjs_int dw = dstrect.get_width();
        const tjs_int dh = dstrect.get_height();
        const tjs_int rw = refrect.get_width();
        const tjs_int rh = refrect.get_height();
        if (dw <= 0 || dh <= 0)
            return false;
        if (rcdest.left > dstrect.left)
            refrect.left += (float)rw / dw * (rcdest.left - dstrect.left);
        if (rcdest.right < dstrect.right)
            refrect.right -= (float)rw / dw * (dstrect.right - rcdest.right);
        if (rcdest.top > dstrect.top)
            refrect.top += (float)rh / dh * (rcdest.top - dstrect.top);
        if (rcdest.bottom < dstrect.bottom)
            refrect.bottom -= (float)rh / dh * (dstrect.bottom - rcdest.bottom);
        // Route axis-aligned geometry through the same GPU/CPU OperateRect
        // path instead of forcing a full GPU->CPU readback in the inherited
        // software implementation.
        tRenderTexRectArray::Element elems[1] = {{textures[0].first, refrect}};
        OperateRect(method, target, reftar, rcdest, tRenderTexRectArray(elems, 1));
        return true;
    }

    static bool IsAffineQuad(const tTVPPointD& lt,
                             const tTVPPointD& rt,
                             const tTVPPointD& lb,
                             const tTVPPointD& rb)
    {
        // A parallelogram has an affine mapping between its corners, so
        // triangle UV interpolation matches the software affine path.
        return isDoubleEqual(lt.x + rb.x, rt.x + lb.x) &&
               isDoubleEqual(lt.y + rb.y, rt.y + lb.y);
    }

    static bool ClassifyMeshMethod(iTVPRenderMethod* method, int& blend, float& opacity)
    {
        if (!method)
            return false;
        const std::string name = method->GetName();
        int opa = method->GetParameterOpa();
        if (opa < 0)
            opa = 0;
        if (opa > 255)
            opa = 255;
        opacity = opa / 255.0f;
        if (name == "Copy")
        {
            blend = 50; // Replace (all channels)
            opacity = 1.0f;
            return true;
        }
        if (name == "CopyOpaqueImage")
        {
            blend = 57; // ReplaceOpaque (RGB copied, alpha forced 1)
            opacity = 1.0f;
            return true;
        }
        if (name == "CopyColor")
        {
            blend = 51; // ReplaceColor (RGB only, alpha preserved)
            opacity = 1.0f;
            return true;
        }
        if (name == "AlphaBlend" || name == "PsAlphaBlend")
        {
            blend = 41; // SrcAlpha/1-SrcAlpha RGB, alpha preserved (HDA)
            return true;
        }
        if (name == "ConstAlphaBlend_HDA")
        {
            blend = 52; // Constant opacity RGB, alpha preserved
            return true;
        }
        if (name == "ConstAlphaBlend")
        {
            blend = 53; // Constant opacity RGB, alpha zeroed
            return true;
        }
        if (name == "AlphaBlend_d")
        {
            blend = 61; // Straight-alpha over with destination snapshot
            return true;
        }
        if (name == "ConstAlphaBlend_d")
        {
            blend = 62; // Constant-opacity over with destination snapshot
            return true;
        }
        if (name == "ConstAlphaBlend_a")
        {
            blend = 58; // Constant-opacity additive-alpha over
            return true;
        }
        if (name == "AddBlend" || name == "AddBlend_HDA")
        {
            blend = 54; // Saturated additive RGB with constant opacity, alpha preserved
            return true;
        }
        if (name == "AdditiveAlphaBlend")
        {
            blend = 56; // Additive alpha RGB, alpha preserved (HDA)
            return true;
        }
        if (name == "AdditiveAlphaBlend_a")
        {
            blend = 59; // Additive alpha with over alpha
            return true;
        }
        if (name == "AlphaBlend_a" || name == "PerspectiveAlphaBlend_a")
        {
            blend = 30; // PmaNormal (straight alpha -> premultiplied over)
            return true;
        }
        return false;
    }

    bool TryOperateMesh(iTVPRenderMethod* method,
                        iTVPTexture2D* target,
                        const tTVPRect& rcclip,
                        const tTVPPointD* dstpt,
                        const tTVPPointD* srcpt,
                        int vertexCount,
                        int primitiveCount,
                        bool quads,
                        bool affineBlt,
                        const tRenderTexQuadArray& textures)
    {
        if (!method || !target || !dstpt || !srcpt || textures.size() != 1 ||
            !textures[0].first || primitiveCount <= 0 || vertexCount <= 0)
            return false;
        const bool isAffinePair = affineBlt && !quads && primitiveCount == 2;
        int blendCode = 0;
        float opacity = 1.0f;
        if (!ClassifyMeshMethod(method, blendCode, opacity))
            return false;
        auto* dstTex = dynamic_cast<tTVPWgpuTexture2D*>(target);
        if (!dstTex || dstTex->GetFormat() != TVPTextureFormat::RGBA ||
            !krkrwgpu3::wg::IsReady())
            return false;
        iTVPTexture2D* srcTex = textures[0].first;
        if (srcTex == target)
            return false;
        const tTVPRect targetRect(0, 0, dstTex->GetWidth(), dstTex->GetHeight());
        tTVPRect clip;
        if (!TVPIntersectRect(&clip, rcclip, targetRect))
            return true;
        if (clip.get_width() <= 0 || clip.get_height() <= 0)
            return true;
        if (vertexCount > 65535)
            return false;
        const int maxVertices = quads ? primitiveCount * 4 : primitiveCount * 3;
        if (vertexCount != maxVertices)
            return false;

        uint64_t srcId = 0;
        int srcW = 0, srcH = 0;
        std::unique_ptr<tTVPWgpuTexture2D> tempSource;
        tTVPWgpuTexture2D* srcPin = nullptr;
        if (auto* wgpuSrc = dynamic_cast<tTVPWgpuTexture2D*>(srcTex))
        {
            if (wgpuSrc->GetFormat() != TVPTextureFormat::RGBA)
                return false;
            srcW = wgpuSrc->GetWidth();
            srcH = wgpuSrc->GetHeight();
            srcPin = wgpuSrc;
            srcId = wgpuSrc->GetGpuTarget(dstTex);
        }
        else
        {
            const TVPTextureFormat::e format = srcTex->GetFormat();
            if (format != TVPTextureFormat::RGBA && format != TVPTextureFormat::RGB)
                return false;
            const void* pixels = srcTex->GetPixelData();
            if (!pixels)
                return false;
            srcW = srcTex->GetWidth();
            srcH = srcTex->GetHeight();
            if (srcW <= 0 || srcH <= 0)
                return false;
            tempSource = std::make_unique<tTVPWgpuTexture2D>(pixels, srcTex->GetPitch(), srcW,
                                                              srcH, format);
            srcPin = tempSource.get();
            srcId = tempSource->GetGpuTarget(dstTex);
        }
        if (!srcId || srcW <= 0 || srcH <= 0)
            return false;
        const uint64_t dstId = dstTex->GetGpuTarget(srcPin);
        if (!dstId)
            return false;

        const float tw = (float)dstTex->GetWidth();
        const float th = (float)dstTex->GetHeight();
        std::vector<float> verts;
        std::vector<uint16_t> indices;
        verts.reserve((size_t)vertexCount * 4u);
        indices.reserve((size_t)primitiveCount * 6u);
        const float dstShift = isAffinePair ? 0.5f : 0.0f;
        const auto addVertex = [&](const tTVPPointD& dst, const tTVPPointD& src) {
            const float nx = ((float)dst.x + dstShift) / tw * 2.0f - 1.0f;
            const float ny = 1.0f - ((float)dst.y + dstShift) / th * 2.0f;
            const float u = (float)src.x / (float)srcW;
            const float v = (float)src.y / (float)srcH;
            verts.push_back(nx);
            verts.push_back(ny);
            verts.push_back(u);
            verts.push_back(v);
        };
        if (quads)
        {
            for (int q = 0; q < primitiveCount; ++q)
            {
                const int b = q * 4;
                addVertex(dstpt[b + 0], srcpt[b + 0]); // LT
                addVertex(dstpt[b + 1], srcpt[b + 1]); // RT
                addVertex(dstpt[b + 2], srcpt[b + 2]); // LB
                addVertex(dstpt[b + 3], srcpt[b + 3]); // RB
                indices.push_back((uint16_t)(b + 0));
                indices.push_back((uint16_t)(b + 2));
                indices.push_back((uint16_t)(b + 1));
                indices.push_back((uint16_t)(b + 1));
                indices.push_back((uint16_t)(b + 2));
                indices.push_back((uint16_t)(b + 3));
            }
        }
        else
        {
            for (int i = 0; i < vertexCount; ++i)
            {
                addVertex(dstpt[i], srcpt[i]);
                indices.push_back((uint16_t)i);
            }
        }
        KrMeshCmd cmd{};
        cmd.target = dstId;
        cmd.texture = srcId;
        // Independent quads may reference different tiles. Triangle grids share
        // one source rectangle so internal edges must remain continuous.
        cmd.flags = (quads ? (1u << 30) : (1u << 29)) |
                    (StretchType == stNearest ? (1u << 31) : 0u);
        cmd.blend = (uint32_t)blendCode;
        cmd.opacity = opacity;
        cmd.modulation[0] = cmd.modulation[1] = cmd.modulation[2] = cmd.modulation[3] = 1.0f;
        cmd.uniform_color[0] = cmd.uniform_color[1] = cmd.uniform_color[2] =
            cmd.uniform_color[3] = 1.0f;
        cmd.pad[0] = (uint32_t)(clip.left & 0xffff) | ((uint32_t)(clip.top & 0xffff) << 16);
        cmd.pad[1] = (uint32_t)(clip.get_width() & 0xffff) |
                     ((uint32_t)(clip.get_height() & 0xffff) << 16);
        if (!krkrwgpu3::wg::DrawMesh(cmd, verts.data(), (uint32_t)(verts.size() / 4),
                                     indices.data(), (uint32_t)indices.size()))
            return false;
        dstTex->MarkGPUChanged(clip.left, clip.top, clip.right, clip.bottom);
        return true;
    }

    void OperateTriangles(iTVPRenderMethod* method,
                          int nTriangles,
                          iTVPTexture2D* target,
                          iTVPTexture2D* reftar,
                          const tTVPRect& rcclip,
                          const tTVPPointD* pttar,
                          const tRenderTexQuadArray& textures,
                          bool affineBlt) override
    {
        if (textures.size() == 1 && textures[0].second && pttar)
        {
            bool affineQuad = true;
            if (nTriangles == 2)
            {
                const tTVPPointD* srcpt = textures[0].second;
                affineQuad =
                    IsAffineQuad(srcpt[0], srcpt[1], srcpt[2], srcpt[5]) &&
                    IsAffineQuad(pttar[0], pttar[1], pttar[2], pttar[5]);
            }
            if (affineQuad)
            {
                if (nTriangles == 2 &&
                    TryOperateRectQuad(method, target, reftar, rcclip, pttar, textures[0].second,
                                       textures, false, affineBlt))
                    return;
                if (TryOperateMesh(method, target, rcclip, pttar, textures[0].second,
                                   nTriangles * 3, nTriangles, false, affineBlt, textures))
                    return;
            }
        }
        ++GPUFallbackCount;
        const std::string methodName = method ? method->GetName() : "(null)";
        const unsigned int methodCount = ++GPUFallbackByMethod[methodName];
        if (methodCount == 1 || (GPUFallbackCount % 240) == 1)
            TVPAddImportantLog(ttstr(TJS_N("wgpu geometry CPU fallback count=")) +
                               TJSIntegerToString(GPUFallbackCount) + TJS_N(" method=") +
                               methodName.c_str());
        if (!pttar || !SyncFallbackInputs(target, reftar, textures))
            return;
        tTVPSoftwareRenderManager::OperateTriangles(method, nTriangles, target, reftar, rcclip,
                                                   pttar, textures, affineBlt);
    }

    void OperatePerspective(iTVPRenderMethod* method,
                            int nQuads,
                            iTVPTexture2D* target,
                            iTVPTexture2D* reftar,
                            const tTVPRect& rcclip,
                            const tTVPPointD* pttar,
                            const tRenderTexQuadArray& textures) override
    {
        if (textures.size() == 1 && textures[0].second && pttar)
        {
            bool affineQuads = true;
            for (int q = 0; q < nQuads && affineQuads; ++q)
            {
                const tTVPPointD* srcpt = textures[0].second + q * 4;
                const tTVPPointD* dstpt = pttar + q * 4;
                affineQuads =
                    IsAffineQuad(srcpt[0], srcpt[1], srcpt[2], srcpt[3]) &&
                    IsAffineQuad(dstpt[0], dstpt[1], dstpt[2], dstpt[3]);
            }
            if (affineQuads)
            {
                if (nQuads == 1 &&
                    TryOperateRectQuad(method, target, reftar, rcclip, pttar, textures[0].second,
                                       textures, true))
                    return;
                if (TryOperateMesh(method, target, rcclip, pttar, textures[0].second,
                                   nQuads * 4, nQuads, true, false, textures))
                    return;
            }
        }
        ++GPUFallbackCount;
        const std::string methodName = method ? method->GetName() : "(null)";
        const unsigned int methodCount = ++GPUFallbackByMethod[methodName];
        if (methodCount == 1 || (GPUFallbackCount % 240) == 1)
            TVPAddImportantLog(ttstr(TJS_N("wgpu perspective CPU fallback count=")) +
                               TJSIntegerToString(GPUFallbackCount) + TJS_N(" method=") +
                               methodName.c_str());
        if (!pttar || !SyncFallbackInputs(target, reftar, textures))
            return;
        tTVPSoftwareRenderManager::OperatePerspective(method, nQuads, target, reftar, rcclip,
                                                     pttar, textures);
    }

    void OperateRect(iTVPRenderMethod* method,
                     iTVPTexture2D* tar,
                     iTVPTexture2D* reftar,
                     const tTVPRect& rctar,
                     const tRenderTexRectArray& textures) override
    {
        if (!GPUOperateRect(method, tar, reftar, rctar, textures))
        {
            ++GPUFallbackCount;
            const std::string methodName = method ? method->GetName() : "(null)";
            const unsigned int methodCount = ++GPUFallbackByMethod[methodName];
            if (methodCount == 1 || (GPUFallbackCount % 240) == 1)
                TVPAddImportantLog(ttstr(TJS_N("wgpu mixing CPU fallback count=")) +
                                   TJSIntegerToString(GPUFallbackCount) + TJS_N(" method=") +
                                   methodName.c_str() + TJS_N(" sources=") +
                                   TJSIntegerToString((tjs_int)textures.size()));
            auto syncTex = [](iTVPTexture2D* tex) -> bool {
                if (auto* gpuTex = dynamic_cast<tTVPWgpuTexture2D*>(tex))
                    return gpuTex->SyncCPU();
                return true;
            };
            bool synced = syncTex(tar) && syncTex(reftar);
            for (size_t i = 0; synced && i < textures.size(); ++i)
                synced = syncTex(textures[i].first);
            if (!synced)
            {
                TVPAddImportantLog(TJS_N("wgpu mixing CPU fallback aborted: GPU readback failed"));
                return;
            }
            tTVPSoftwareRenderManager::OperateRect(method, tar, reftar, rctar, textures);
        }
    }

    bool GetRenderStat(unsigned int& drawCount, uint64_t& vmemsize) override
    {
        unsigned int softwareCount = 0;
        tTVPSoftwareRenderManager::GetRenderStat(softwareCount, vmemsize);
        vmemsize += TVPGetWgpuGpuCache().GetTotalGpuBytes();
        drawCount = softwareCount + GPUDrawCount;
        GPUDrawCount = 0;
        return true;
    }
    bool GetTextureStat(iTVPTexture2D* texture, uint64_t& vmemsize) override
    {
        auto* gpuTex = dynamic_cast<tTVPWgpuTexture2D*>(texture);
        if (!gpuTex)
            return tTVPSoftwareRenderManager::GetTextureStat(texture, vmemsize);
        vmemsize = gpuTex->GetMemorySize();
        return true;
    }
};

iTVPRenderManager* TVPGetWgpuRenderManager()
{
    static tTVPWgpuRenderManager* mgr = new tTVPWgpuRenderManager();
    return mgr;
}

class __tTVPWgpuRenderManagerAutoRegister
{
public:
    __tTVPWgpuRenderManagerAutoRegister()
    {
        TVPRegisterRenderManager("wgpu", TVPGetWgpuRenderManager);
    }
} __tTVPWgpuRenderManagerAutoRegister_instance;
} // namespace
