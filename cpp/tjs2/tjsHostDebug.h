#pragma once

namespace TJS
{
// Called synchronously on the TJS thread executing the script. The strings
// are UTF-8 and remain valid only until the callback returns. The callback
// may block (for example, while a debugger waits for a client command).
// The owner must keep callback code and userData alive until all executing
// TJS callbacks have returned after TJSClearHostDebugLineHook().
using TJSHostDebugLineHook = void (*)(const char* sourceNameUtf8,
                                      int lineOneBased,
                                      const char* contextDescriptionUtf8,
                                      unsigned callDepth,
                                      void* userData);

void TJSSetHostDebugLineHook(TJSHostDebugLineHook hook, void* userData);
void TJSClearHostDebugLineHook();
} // namespace TJS
