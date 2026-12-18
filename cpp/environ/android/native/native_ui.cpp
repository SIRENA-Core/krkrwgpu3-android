#include "tjsCommHead.h"

#include "Platform.h"
#include "MainWindowLayer.h"
#include "TVPDebug.h"
#include "common/EngineSession.h"
#include "common/SessionWait.h"
#include "native_internal.h"
#include "native_jni.h"
#include "tjsNativeMenuItem.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace
{
constexpr int kKindInput = 0;
constexpr int kKindMessage = 1;
constexpr int kKindMenu = 2;
constexpr int kKindFile = 3;

struct PendingRequest
{
    int kind = 0;
    bool done = false;
    int code = -1;
    std::string text;
};

struct RequestResult
{
    int code = -1;
    std::string text;
};

// One outstanding UI request per engine wait. Java calls back with the unique
// request id; only the first completion is accepted and the entry is removed
// immediately so late or duplicate callbacks become no-ops.
class RequestTable
{
    std::mutex mutex_;
    std::condition_variable changed_;
    std::unordered_map<uint64_t, PendingRequest> pending_;
    uint64_t nextId_ = 0;

public:
    uint64_t Begin(int kind)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ++nextId_;
        if (nextId_ == 0)
            ++nextId_;
        pending_.emplace(nextId_, PendingRequest{kind, false, -1, {}});
        return nextId_;
    }

    bool Complete(int kind, uint64_t request, int code, const std::string& text)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = pending_.find(request);
        if (it == pending_.end() || it->second.done || it->second.kind != kind)
            return false;
        it->second.done = true;
        it->second.code = code;
        it->second.text = text;
        changed_.notify_all();
        return true;
    }

    std::optional<RequestResult> Wait(uint64_t request)
    {
        for (;;)
        {
            if (krkrsdl3::CancelDialogWait())
            {
                std::lock_guard<std::mutex> lock(mutex_);
                auto it = pending_.find(request);
                if (it != pending_.end())
                    pending_.erase(it);
                changed_.notify_all();
                return std::nullopt;
            }
            std::unique_lock<std::mutex> lock(mutex_);
            auto it = pending_.find(request);
            if (it == pending_.end())
                return std::nullopt;
            if (it->second.done)
            {
                RequestResult result{it->second.code, it->second.text};
                pending_.erase(it);
                return result;
            }
            changed_.wait_for(lock, std::chrono::milliseconds(20));
        }
    }

    void CancelAll()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (pending_.empty())
            return;
        pending_.clear();
        changed_.notify_all();
    }
};

RequestTable requests;

struct UiOutcome
{
    bool ok = false;
    int code = -1;
    std::string text;
};

template <typename Submit>
UiOutcome RunUiRequest(int kind, Submit submit)
{
    UiOutcome outcome;
    if (krkrsdl3::SessionStopping())
        return outcome;
    const uint64_t request = requests.Begin(kind);
    if (!request)
        return outcome;
    const uint64_t gen = krhost::CurrentGeneration();
    const bool sent = gen != 0 && submit(gen, request);
    if (!sent)
        requests.Complete(kind, request, -1, "");
    const auto result = requests.Wait(request);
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
        kKindFile,
        [&](uint64_t gen, uint64_t request) {
            return krhost::CallJavaShowFileDialog(gen, static_cast<int64_t>(request), mode, title,
                                                  initial);
        });
    if (!outcome.ok)
        return {};
    return outcome.text;
}
} // namespace

void krhost::CancelHostUiRequests()
{
    requests.CancelAll();
    const uint64_t gen = krhost::CurrentGeneration();
    if (gen)
        krhost::CallJavaCancelAll(gen);
}

void krkrsdl3::StopMenuWait()
{
    krhost::CancelHostUiRequests();
}

void krkrsdl3::StopFileWait()
{
    krhost::CancelHostUiRequests();
}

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
    if (krkrsdl3::SessionStopping())
        return -1;
    std::vector<std::string> buttons;
    buttons.reserve(vecButtons.size());
    for (const auto& button : vecButtons)
        buttons.push_back(button.AsStdString());
    if (buttons.empty())
        buttons.emplace_back("确定");
    const UiOutcome outcome = RunUiRequest(
        kKindMessage,
        [&](uint64_t gen, uint64_t request) {
            return krhost::CallJavaShowMessageBox(gen, static_cast<int64_t>(request),
                                                  caption.AsStdString(), text.AsStdString(),
                                                  buttons);
        });
    return outcome.ok ? outcome.code : -1;
}

int TVPShowSimpleInputBox(ttstr& text,
                          const ttstr& caption,
                          const ttstr& prompt,
                          const std::vector<ttstr>& btns)
{
    if (krkrsdl3::SessionStopping())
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
        kKindInput,
        [&](uint64_t gen, uint64_t request) {
            return krhost::CallJavaShowInputBox(gen, static_cast<int64_t>(request),
                                                caption.AsStdString(), prompt.AsStdString(),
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
    if (!menu || menu->GetChildren().empty() || krkrsdl3::SessionStopping())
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
        kKindMenu,
        [&](uint64_t gen, uint64_t request) {
            return krhost::CallJavaShowMenu(gen, static_cast<int64_t>(request), x, y, captions,
                                            types, checked);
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

extern "C" JNIEXPORT void JNICALL
Java_org_tvp_nativehost_NativeEngineActivity_nativeOnUiResult(JNIEnv* env,
                                                              jobject,
                                                              jlong gen,
                                                              jlong request,
                                                              jint kind,
                                                              jint code,
                                                              jstring text)
{
    if (!env || !krhost::IsGenerationActive(static_cast<uint64_t>(gen)))
        return;
    if (kind < kKindInput || kind > kKindFile || request <= 0)
        return;
    std::string value;
    if (text)
        value = krhost::JavaStringToUtf8(env, text);
    requests.Complete(kind, static_cast<uint64_t>(request), code, value);
}
