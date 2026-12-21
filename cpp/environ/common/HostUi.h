#pragma once

#include "HostUiRequests.h"

#include <cstdint>
#include <string>
#include <vector>

namespace krkrwgpu3
{
namespace hostui
{
// Platform UI backend. Implementations are owned by the platform module
// (static lifetime), registered with SetBackend and called from the engine
// thread; every Show* returns false when the request could not be sent to the
// host so the common layer can cancel the wait immediately.
class Backend
{
public:
    virtual ~Backend() = default;

    virtual bool ShowInput(uint64_t request,
                           const std::string& title,
                           const std::string& prompt,
                           const std::string& text,
                           const std::vector<std::string>& buttons) = 0;
    virtual bool ShowMessage(uint64_t request,
                             const std::string& title,
                             const std::string& text,
                             const std::vector<std::string>& buttons) = 0;
    virtual bool ShowMenu(uint64_t request,
                          int x,
                          int y,
                          const std::vector<std::string>& captions,
                          const std::vector<int>& types,
                          const std::vector<bool>& checked) = 0;
    virtual bool ShowFile(uint64_t request,
                          int mode,
                          const std::string& title,
                          const std::string& initial) = 0;
    virtual void CancelAll() = 0;
    virtual void Dismiss(uint64_t request) = 0;
};

// Backend registration is thread-safe; the backend object must outlive the
// registration (platform modules use static instances).
void SetBackend(Backend* backend);
void ClearBackend();
Backend* CurrentBackend();

// Completes a pending request from a host callback thread. Duplicate, late,
// unknown or kind-mismatched callbacks are ignored.
bool CompleteRequest(int kind, uint64_t request, int code, const std::string& text);

// Cancels all local waits first (so later host callbacks are ignored) and then
// asks the backend to dismiss its outstanding host dialogs.
void CancelAllRequests();
} // namespace hostui
} // namespace krkrwgpu3
