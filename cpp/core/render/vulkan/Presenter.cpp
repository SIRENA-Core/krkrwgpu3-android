#include "Presenter.h"
#include <SDL3/SDL_log.h>

namespace krkrwgpu3::vk
{
namespace
{
SDL_Renderer* renderer = nullptr;
SDL_GPUShader* shader = nullptr;
SDL_GPURenderState* filter = nullptr;
SDL_Texture* scene = nullptr;
bool failed = false;

bool CreateFilter(SDL_GPUDevice* device)
{
    static const Uint32 code[] =
#include "sharpen.inc"
    ;
    SDL_GPUShaderCreateInfo info{};
    info.code = reinterpret_cast<const Uint8*>(code);
    info.code_size = sizeof(code);
    info.entrypoint = "main";
    info.format = SDL_GPU_SHADERFORMAT_SPIRV;
    info.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
    info.num_samplers = 1;
    shader = SDL_CreateGPUShader(device, &info);
    if (!shader)
        return false;
    SDL_GPURenderStateCreateInfo state{};
    state.fragment_shader = shader;
    filter = SDL_CreateGPURenderState(renderer, &state);
    return filter != nullptr;
}

void DisableFilter()
{
    SDL_LogWarn(SDL_LOG_CATEGORY_RENDER, "Vulkan filter unavailable, using direct output");
    if (filter)
        SDL_DestroyGPURenderState(filter);
    filter = nullptr;
}
}

SDL_Renderer* Renderer() { return renderer; }
void Failed() { failed = true; }

void Close()
{
    if (scene)
        SDL_DestroyTexture(scene);
    if (filter)
        SDL_DestroyGPURenderState(filter);
    if (shader)
        SDL_ReleaseGPUShader(SDL_GetGPURendererDevice(renderer), shader);
    if (renderer)
        SDL_DestroyRenderer(renderer);
    scene = nullptr;
    filter = nullptr;
    shader = nullptr;
    renderer = nullptr;
    failed = false;
}

bool Open(SDL_Window* window, bool sharpen)
{
    if (!window || renderer)
        return false;
    renderer = SDL_CreateRenderer(window, SDL_GPU_RENDERER);
    SDL_GPUDevice* device = renderer ? SDL_GetGPURendererDevice(renderer) : nullptr;
    if (!device || SDL_strcmp(SDL_GetGPUDeviceDriver(device), "vulkan") != 0)
    {
        Close();
        return false;
    }
    // Verify render target + upload + sampling before starting TJS. Never swap a probe.
    SDL_Texture* target = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32,
                                            SDL_TEXTUREACCESS_TARGET, 2, 2);
    SDL_Texture* src = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32,
                                         SDL_TEXTUREACCESS_STATIC, 2, 2);
    const Uint32 colors[] = {0xff0000ff, 0xff00ff00, 0xffff0000, 0xffffffff};
    const bool drawn = target && src && SDL_UpdateTexture(src, nullptr, colors, 8) &&
                       SDL_SetRenderTarget(renderer, target) &&
                       SDL_RenderTexture(renderer, src, nullptr, nullptr);
    SDL_Surface* result = drawn ? SDL_RenderReadPixels(renderer, nullptr) : nullptr;
    Uint8 r = 0, g = 0, b = 0, a = 0;
    const bool ok = result && SDL_ReadSurfacePixel(result, 0, 0, &r, &g, &b, &a) &&
                    r > 240 && g < 16 && b < 16;
    SDL_DestroySurface(result);
    const bool restored = SDL_SetRenderTarget(renderer, nullptr);
    SDL_DestroyTexture(src);
    SDL_DestroyTexture(target);
    if (!ok || !restored)
    {
        Close();
        return false;
    }
    SDL_SetRenderVSync(renderer, 1);
    if (sharpen && !CreateFilter(device))
        DisableFilter();
    SDL_Log("KR Vulkan ready: driver=%s filter=%s", SDL_GetGPUDeviceDriver(device),
            filter ? "cas" : "direct");
    return true;
}

bool Begin(int width, int height)
{
    if (filter && (!scene || scene->w != width || scene->h != height))
    {
        if (scene)
            SDL_DestroyTexture(scene);
        scene = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET,
                                  width, height);
        if (!scene || !SDL_SetTextureBlendMode(scene, SDL_BLENDMODE_NONE))
            DisableFilter();
    }
    if (filter && !SDL_SetRenderTarget(renderer, scene))
    {
        if (!SDL_SetRenderTarget(renderer, nullptr))
            return false;
        DisableFilter();
    }
    return SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255) && SDL_RenderClear(renderer);
}

bool Present()
{
    if (filter)
    {
        if (!SDL_SetRenderTarget(renderer, nullptr))
            return false;
        const bool drawn = SDL_SetGPURenderState(renderer, filter) &&
                           SDL_RenderTexture(renderer, scene, nullptr, nullptr);
        if (!SDL_SetGPURenderState(renderer, nullptr))
            return false;
        if (!drawn)
        {
            DisableFilter();
            if (!SDL_RenderTexture(renderer, scene, nullptr, nullptr))
                return false;
        }
    }
    if (failed)
    {
        failed = false;
        return false;
    }
    return SDL_RenderPresent(renderer);
}
}
