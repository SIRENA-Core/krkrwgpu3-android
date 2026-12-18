#pragma once

#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_video.h>

#include "common/OutputSnapshot.h"

namespace krkrsdl3
{
namespace platform
{
// SDL window and renderer state shared by the entry loop and platform helpers.
class WindowProperties
{
    SDL_PropertiesID id = 0;

public:
    WindowProperties();
    ~WindowProperties();
    WindowProperties(const WindowProperties&) = delete;
    WindowProperties& operator=(const WindowProperties&) = delete;
    SDL_PropertiesID Get() const { return id; }
    explicit operator bool() const { return id != 0; }
};

SDL_Window* Window();
SDL_Renderer* Renderer();
SDL_GLContext GLContext();

bool QuerySize(OutputSize& size);
void CreateWindowWithProperties(SDL_PropertiesID props);
void DestroyWindow();
void HideWindow();
void ShowWindow();
bool InitSoftwareRenderer();
bool InitOpenGL();
bool FallbackToSoftware(SDL_PropertiesID props);
void DestroyGLContext();
void DestroyRenderer();
} // namespace platform
} // namespace krkrsdl3
