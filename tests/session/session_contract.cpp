#define SDL_MAIN_USE_CALLBACKS
#define SDL_MAIN_NOIMPL
#include <SDL3/SDL_main.h>
#undef main
#include "sdl3/EngineSession.h"
#include "sdl3/SessionWait.h"

#include <cassert>
#include <string>
#include <thread>

int main()
{
    krkrsdl3::SessionWait<std::string> request;
    const auto first = request.Begin();
    assert(first && !request.Begin());
    assert(!request.Wait([] { return true; }));
    const auto second = request.Begin();
    assert(second && second != first);
    request.Complete(first, "stale");
    request.Complete(second, "ok");
    request.Complete(second, "duplicate");
    assert(request.Wait([] { return false; }) == "ok");
    const auto third = request.Begin();
    assert(third);
    std::thread worker([&] { request.Stop(); });
    assert(!request.Wait([] { return false; }));
    worker.join();
    request.Complete(third, "late");
    assert(!request.Begin());

    // No video subsystem, script engine or plugin should be touched on this path.
    void* state = nullptr;
    assert(SDL_AppInit(&state, 0, nullptr) == SDL_APP_FAILURE);
    assert(state && krkrsdl3::SessionStopping());
    void* duplicate = nullptr;
    assert(SDL_AppInit(&duplicate, 0, nullptr) == SDL_APP_FAILURE && !duplicate);
    SDL_AppQuit(duplicate, SDL_APP_FAILURE);
    SDL_AppQuit(state, SDL_APP_FAILURE);
    SDL_AppQuit(state, SDL_APP_FAILURE);
    assert(SDL_AppIterate(state) == SDL_APP_FAILURE);
    return 0;
}
