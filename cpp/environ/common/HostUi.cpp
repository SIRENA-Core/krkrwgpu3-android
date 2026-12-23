#include "HostUi.h"

#include "tjsCommHead.h"

#include "Platform.h"
#include "MainWindowLayer.h"
#include "TVPDebug.h"
#include "common/EngineSession.h"
#include "common/SessionWait.h"
#include "tjsNativeMenuItem.h"

#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace
{
std::mutex& BackendMutex()
{
    static std::mutex mutex;
    return mutex;
}

krkrwgpu3::hostui::Backend*& BackendSlot()
{
    static krkrwgpu3::hostui::Backend* backend = nullptr;
    return backend;
}

struct UiOutcome
{
    bool ok = false;
    int code = -1;
    std::string text;
};

template <typename Submit>
UiOutcome RunUiRequest(krkrwgpu3::hostui::Kind kind, Submit submit)
{
    UiOutcome outcome;
    if (krkrwgpu3::SessionStopping())
        return outcome;
    const int kindValue = static_cast<int>(kind);
    const uint64_t request = krkrwgpu3::hostui::Requests().Begin(kindValue);
    if (!request)
        return outcome;
    krkrwgpu3::hostui::Backend* backend = krkrwgpu3::hostui::CurrentBackend();
    const bool sent = backend && submit(*backend, request);
    if (!sent)
        krkrwgpu3::hostui::Requests().Complete(kindValue, request, -1, "");
    const auto result = krkrwgpu3::hostui::Requests().Wait(request);
    if (!result || result->code < 0)
        return outcome;
    outcome.ok = true;
    outcome.code = result->code;
    outcome.text = std::move(result->text);
    return outcome;
}

std::string SelectPath(int mode, const std::string& title, const std::string& initial)
{
    const UiOutcome outcome = RunUiRequest(
        krkrwgpu3::hostui::Kind::File,
        [&](krkrwgpu3::hostui::Backend& backend, uint64_t request) {
            return backend.ShowFile(request, mode, title, initial);
        });
    if (!outcome.ok)
        return {};
    return outcome.text;
}
} // namespace

namespace krkrwgpu3
{
namespace hostui
{
void SetBackend(Backend* backend)
{
    std::lock_guard<std::mutex> lock(BackendMutex());
    BackendSlot() = backend;
}

void ClearBackend()
{
    SetBackend(nullptr);
}

Backend* CurrentBackend()
{
    std::lock_guard<std::mutex> lock(BackendMutex());
    return BackendSlot();
}

bool CompleteRequest(int kind, uint64_t request, int code, const std::string& text)
{
    return Requests().Complete(kind, request, code, text);
}

void CancelAllRequests()
{
    Requests().CancelAll();
    Backend* backend = CurrentBackend();
    if (backend)
        backend->CancelAll();
}
} // namespace hostui

void StopMenuWait()
{
    hostui::CancelAllRequests();
}

void StopFileWait()
{
    hostui::CancelAllRequests();
}
} // namespace krkrwgpu3

int TVPShowSimpleMessageBox(const ttstr& text, const ttstr& caption)
{
    std::vector<ttstr> buttons;
    buttons.emplace_back("OK");
    return TVPShowSimpleMessageBox(text, caption, buttons);
}

int TVPShowSimpleMessageBox(const char* pszText,
                            const char* pszTitle,
                            unsigned int nButton,
                            const char** btnText)
{
    std::vector<ttstr> buttons;
    for (unsigned int i = 0; i < nButton; ++i)
        buttons.emplace_back(btnText && btnText[i] ? btnText[i] : "");
    return TVPShowSimpleMessageBox(pszText ? pszText : "", pszTitle ? pszTitle : "", buttons);
}

int TVPShowSimpleMessageBox(const ttstr& text,
                            const ttstr& caption,
                            const std::vector<ttstr>& vecButtons)
{
    TVPAddLog(ttstr(TJS_N("[diag] TVPShowSimpleMessageBox text=")) + text +
              TJS_N(" caption=") + caption);
    if (krkrwgpu3::SessionStopping())
        return -1;
    std::vector<std::string> buttons;
    buttons.reserve(vecButtons.size());
    for (const auto& button : vecButtons)
        buttons.push_back(button.AsStdString());
    if (buttons.empty())
        buttons.emplace_back("确定");
    const UiOutcome outcome = RunUiRequest(
        krkrwgpu3::hostui::Kind::Message,
        [&](krkrwgpu3::hostui::Backend& backend, uint64_t request) {
            return backend.ShowMessage(request, caption.AsStdString(), text.AsStdString(), buttons);
        });
    return outcome.ok ? outcome.code : -1;
}

int TVPShowSimpleInputBox(ttstr& text,
                          const ttstr& caption,
                          const ttstr& prompt,
                          const std::vector<ttstr>& btns)
{
    if (krkrwgpu3::SessionStopping())
        return -1;
    std::vector<std::string> buttons;
    buttons.reserve(btns.size());
    for (const auto& button : btns)
        buttons.push_back(button.AsStdString());
    if (buttons.empty())
    {
        buttons.emplace_back("确定");
        buttons.emplace_back("取消");
    }
    const UiOutcome outcome = RunUiRequest(
        krkrwgpu3::hostui::Kind::Input,
        [&](krkrwgpu3::hostui::Backend& backend, uint64_t request) {
            return backend.ShowInput(request, caption.AsStdString(), prompt.AsStdString(),
                                     text.AsStdString(), buttons);
        });
    if (!outcome.ok)
        return -1;
    text = ttstr(outcome.text.c_str());
    return 0;
}

std::string TVPShowFileSelector(const std::string& title,
                                const std::string& filename,
                                std::string initdir,
                                bool issave)
{
    return SelectPath(issave ? 1 : 0, title, issave ? filename : initdir);
}

std::string TVPShowDirectorySelector(const std::string& title,
                                     std::string initdir,
                                     std::string rootdir)
{
    std::string result = SelectPath(2, title, initdir);
    if (!rootdir.empty() && result.find(rootdir) != 0)
        result.clear();
    return result;
}

void TVPInvokeMenu(int x, int y, void* submenu)
{
    auto* menu = static_cast<tTJSNI_MenuItem*>(submenu);
    if (!menu)
    {
        auto* owner = TVPGetMenuDispatch(TVPGetActiveWindow());
        if (!owner ||
            TJS_FAILED(owner->NativeInstanceSupport(
                TJS_NIS_GETINSTANCE, tTJSNC_MenuItem::ClassID,
                reinterpret_cast<iTJSNativeInstance**>(&menu))))
            return;
    }
    if (!menu || menu->GetChildren().empty() || krkrwgpu3::SessionStopping())
        return;

    std::vector<std::string> captions;
    std::vector<int> types;
    std::vector<bool> checked;
    std::vector<size_t> origins;
    const int count = static_cast<int>(menu->GetChildren().size());
    for (int i = 0; i < count; ++i)
    {
        auto* subitem = static_cast<tTJSNI_MenuItem*>(menu->GetChildren().at(i));
        if (!subitem)
            continue;
        ttstr caption;
        subitem->GetCaption(caption);
        std::string captionStr = caption.AsStdString();
        if (captionStr.empty() || captionStr == "+")
            continue;
        int type = 0;
        if (!subitem->GetChildren().empty())
            type = 2; // SUBMENU
        else if (subitem->GetGroup() > 0 || subitem->GetRadio())
            type = 0; // NORMAL
        else if (subitem->GetChecked())
            type = 1; // CHECKBOX
        else if (captionStr == "-")
            type = 3; // SEPARATOR
        captions.push_back(std::move(captionStr));
        types.push_back(type);
        checked.push_back(subitem->GetChecked());
        origins.push_back(static_cast<size_t>(i));
    }
    if (captions.empty())
        return;

    const UiOutcome outcome = RunUiRequest(
        krkrwgpu3::hostui::Kind::Menu,
        [&](krkrwgpu3::hostui::Backend& backend, uint64_t request) {
            return backend.ShowMenu(request, x, y, captions, types, checked);
        });
    if (!outcome.ok || outcome.code < 0 || static_cast<size_t>(outcome.code) >= origins.size())
        return;
    if (types[static_cast<size_t>(outcome.code)] == 3)
        return;
    const size_t index = origins[static_cast<size_t>(outcome.code)];
    if (index >= menu->GetChildren().size())
        return;
    auto* selected = static_cast<tTJSNI_MenuItem*>(menu->GetChildren().at(index));
    if (!selected)
        return;
    if (!selected->GetChildren().empty())
        TVPInvokeMenu(0, 0, selected);
    else
        selected->OnClick();
}
