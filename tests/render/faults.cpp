// Test-only linker wrappers. Do not ship binaries built with faults.cmake.
#include <SDL3/SDL.h>

extern "C"
{
    SDL_Renderer* __real_SDL_CreateRenderer(SDL_Window*, const char*);
    SDL_Renderer* __wrap_SDL_CreateRenderer(SDL_Window* window, const char* driver)
    {
        if ((RENDER_FAULT == 7 || RENDER_FAULT == 8) && driver &&
            SDL_strcmp(driver, SDL_GPU_RENDERER) == 0)
        {
            SDL_SetError("Simulated unavailable Vulkan device");
            return nullptr;
        }
        return __real_SDL_CreateRenderer(window, driver);
    }

    bool __real_SDL_GL_MakeCurrent(SDL_Window*, SDL_GLContext);
    bool __real_SDL_GL_SwapWindow(SDL_Window*);
    bool __real_SDL_RenderPresent(SDL_Renderer*);
    SDL_GLContext __real_SDL_GL_GetCurrentContext();
    bool __real_SDL_GetWindowSizeInPixels(SDL_Window*, int*, int*);

    bool __wrap_SDL_GL_MakeCurrent(SDL_Window* window, SDL_GLContext context)
    {
        return RENDER_FAULT != 1 && RENDER_FAULT != 8 &&
               __real_SDL_GL_MakeCurrent(window, context);
    }

    bool __wrap_SDL_GL_SwapWindow(SDL_Window* window)
    {
        static Uint64 calls = 0;
        ++calls;
        if ((RENDER_FAULT == 2 && calls <= 3) || (RENDER_FAULT == 3 && calls > 32))
            return false;
        return __real_SDL_GL_SwapWindow(window);
    }

    bool __wrap_SDL_RenderPresent(SDL_Renderer* renderer)
    {
        static unsigned int calls = 0;
        if (RENDER_FAULT == 4 && ++calls <= 2)
            return false;
        return __real_SDL_RenderPresent(renderer);
    }

    SDL_GLContext __wrap_SDL_GL_GetCurrentContext()
    {
        static const Uint64 start = SDL_GetTicks();
        if (RENDER_FAULT == 5 && SDL_GetTicks() - start > 2000)
            return nullptr;
        return __real_SDL_GL_GetCurrentContext();
    }

    bool __wrap_SDL_GetWindowSizeInPixels(SDL_Window* window, int* width, int* height)
    {
        static const Uint64 start = SDL_GetTicks();
        if (RENDER_FAULT == 6 && SDL_GetTicks() - start < 700)
        {
            *width = *height = 0;
            return true;
        }
        return __real_SDL_GetWindowSizeInPixels(window, width, height);
    }
}
