#define SDL_MAIN_USE_CALLBACKS
#define SDL_MAIN_NOIMPL
#include <SDL3/SDL_main.h>
#undef main
#include "common/EngineEvent.h"
#include "common/EngineResult.h"
#include "common/EngineSession.h"
#include "common/SessionWait.h"
#include "tjsCommHead.h"
#include "TVPApplication.h"
#include "TVPEvent.h"

#include <cassert>
#include <string>
#include <thread>

int main()
{
    krkrwgpu3::SessionWait<std::string> request;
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

    // The outer batch has already been swapped out. Only TVPBreathe may
    // drain the second batch here. The third stays pending until the next run.
    std::string order;
    Application->PostUserMessage([&] {
        order += 'A';
        Application->PostUserMessage([&] {
            order += 'B';
            Application->PostUserMessage([&] { order += 'E'; });
        });
        TVPBreathe();
        order += 'C';
    });
    Application->PostUserMessage([&] { order += 'D'; });
    Application->ProcessMessages();
    assert(order == "ABCD");
    Application->ProcessMessages();
    assert(order == "ABCDE");

    // No video subsystem, script engine or plugin should be touched on this path.
    void* state = nullptr;
    assert(SDL_AppInit(&state, 0, nullptr) == SDL_APP_FAILURE);
    assert(state && krkrwgpu3::SessionStopping());
    void* duplicate = nullptr;
    assert(SDL_AppInit(&duplicate, 0, nullptr) == SDL_APP_FAILURE && !duplicate);
    SDL_AppQuit(duplicate, SDL_APP_FAILURE);
    SDL_AppQuit(state, SDL_APP_FAILURE);
    SDL_AppQuit(state, SDL_APP_FAILURE);
    assert(SDL_AppIterate(state) == SDL_APP_FAILURE);
    return 0;
}
