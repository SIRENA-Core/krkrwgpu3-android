#pragma once
#include <SDL3/SDL_render.h>

namespace krkrwgpu3::vk
{
// SDLThread owns this presenter. SDL_GPU owns the device, queue and swapchain.
bool Open(SDL_Window* window, bool sharpen);
void Close();
bool Begin(int width, int height);
bool Present();
SDL_Renderer* Renderer();
void Failed();
}
