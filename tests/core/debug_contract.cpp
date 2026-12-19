#include "tjsCommHead.h"
#include "TVPScript.h"
#include "tjsHostDebug.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace
{
struct HookEvent
{
    std::string source;
    int line = 0;
    std::string context;
    unsigned depth = 0;
};

void Fail(const char* expr, const char* file, int line)
{
    std::fprintf(stderr, "DebugContract failed: %s:%d: %s\n", file, line, expr);
    std::exit(1);
}

#define CHECK(expr)                                                                    \
    do                                                                                 \
    {                                                                                  \
        if (!(expr))                                                                   \
            Fail(#expr, __FILE__, __LINE__);                                           \
    } while (0)

void Collect(const char* sourceNameUtf8,
             int lineOneBased,
             const char* contextDescriptionUtf8,
             unsigned callDepth,
             void* userData)
{
    auto* events = static_cast<std::vector<HookEvent>*>(userData);
    events->push_back({sourceNameUtf8 ? sourceNameUtf8 : "",
                       lineOneBased,
                       contextDescriptionUtf8 ? contextDescriptionUtf8 : "",
                       callDepth});
}
} // namespace

int main()
{
    try
    {
        TVPScriptEngine = new tTJS();
        std::vector<HookEvent> events;
        TJS::TJSSetHostDebugLineHook(&Collect, &events);

        const ttstr name(TJS_N("hook_test.tjs"));
        TVPExecuteScript(ttstr(TJS_N("var x = 0;\n"
                                     "x = x + 1;\n"
                                     "function add(a, b) {\n"
                                     "    return a + b;\n"
                                     "}\n"
                                     "x = add(x, 2);\n")),
                         name, 0);
        CHECK(!events.empty());
        CHECK(events.front().source == "hook_test.tjs");
        CHECK(events.front().line == 1);
        CHECK(events.front().depth == 1);
        unsigned maxDepth = 0;
        bool sawFunctionBody = false;
        bool sawContext = false;
        for (const HookEvent& event : events)
        {
            CHECK(event.source == "hook_test.tjs");
            CHECK(event.line >= 1 && event.line <= 6);
            CHECK(event.depth >= 1);
            maxDepth = std::max(maxDepth, event.depth);
            if (event.line == 4 && event.depth >= 2)
                sawFunctionBody = true;
            if (!event.context.empty())
                sawContext = true;
        }
        CHECK(maxDepth >= 2);
        CHECK(sawFunctionBody);
        CHECK(sawContext);

        TJS::TJSClearHostDebugLineHook();
        events.clear();
        TVPExecuteScript(ttstr(TJS_N("var y = 1;\ny = y + 1;\n")), name, 0);
        CHECK(events.empty());

        TVPScriptEngine->Release();
        TVPScriptEngine = nullptr;
    }
    catch (const TJS::eTJSScriptError& e)
    {
        std::fprintf(stderr, "DebugContract TJS script error: %s\n",
                     e.GetMessage().AsStdString().c_str());
        if (TVPScriptEngine)
        {
            TVPScriptEngine->Release();
            TVPScriptEngine = nullptr;
        }
        return 2;
    }
    catch (const TJS::eTJS& e)
    {
        std::fprintf(stderr, "DebugContract TJS error: %s\n",
                     e.GetMessage().AsStdString().c_str());
        if (TVPScriptEngine)
        {
            TVPScriptEngine->Release();
            TVPScriptEngine = nullptr;
        }
        return 2;
    }

    std::printf("DebugContract passed\n");
    return 0;
}
