#include "tjsCommHead.h"

#include "Platform.h"
#include "common/EngineSession.h"
#include "common/SessionWait.h"
#include "TVPDebug.h"

#include <SDL3/SDL_log.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL_dialog.h>

int TVPShowSimpleMessageBox(const ttstr& text, const ttstr& caption)
{
    std::vector<ttstr> normal;
    normal.emplace_back("OK");
    return TVPShowSimpleMessageBox(text, caption, normal);
}

int TVPShowSimpleMessageBox(const char* pszText,
                            const char* pszTitle,
                            unsigned int nButton,
                            const char** btnText)
{
    std::vector<ttstr> vecButtons;
    for (unsigned int i = 0; i < nButton; ++i)
    {
        vecButtons.emplace_back(btnText[i]);
    }
    return TVPShowSimpleMessageBox(pszText, pszTitle, vecButtons);
}

int TVPShowSimpleMessageBox(const ttstr& text,
                            const ttstr& caption,
                            const std::vector<ttstr>& vecButtons)
{
    // 诊断：确认消息框是否被调用及是否阻塞（-forcelog 时输出到 krkr.console.log）
    TVPAddLog(ttstr(TJS_N("[diag] TVPShowSimpleMessageBox text=")) + text +
              TJS_N(" caption=") + caption);

    std::vector<std::string> sdlButtonTexts;
    std::vector<SDL_MessageBoxButtonData> sdlButtons;
    sdlButtons.resize(vecButtons.size());
    for (const auto& btn : vecButtons)
    {
        sdlButtonTexts.push_back(btn.AsStdString());
    }
    for (size_t i = 0; i < vecButtons.size(); ++i)
    {
        SDL_MessageBoxButtonData btn = {0};
        btn.buttonID = static_cast<int>(i);

        if (i == 0)
        {
            btn.flags |= SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT;
        }
        if (i == vecButtons.size() - 1)
        {
            btn.flags |= SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT;
        }

        btn.text = sdlButtonTexts.at(i).c_str();
        sdlButtons.at(i) = btn;
    }

    std::string titleStr = caption.AsStdString();
    std::string textStr = text.AsStdString();
    SDL_MessageBoxData msgboxData = {SDL_MESSAGEBOX_INFORMATION,
                                     nullptr,
                                     titleStr.c_str(),
                                     textStr.c_str(),
                                     static_cast<int>(vecButtons.size()),
                                     vecButtons.empty() ? nullptr : sdlButtons.data(),
                                     nullptr};

    if (vecButtons.empty())
    {
        SDL_MessageBoxButtonData defaultButton = {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT |
                                                      SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT,
                                                  0, "确定"};
        msgboxData.buttons = &defaultButton;
        msgboxData.numbuttons = 1;
    }

    int buttonid = -1;
    if (!SDL_ShowMessageBox(&msgboxData, &buttonid))
    {
        SDL_Log("SDL_ShowMessageBox failed: %s", SDL_GetError());
        TVPAddLog(ttstr(TJS_N("[diag] SDL_ShowMessageBox FAILED: ")) + ttstr(SDL_GetError()));
        return -1;
    }
    TVPAddLog(ttstr(TJS_N("[diag] SDL_ShowMessageBox returned button=")) + ttstr(buttonid));
    return buttonid;
}

namespace
{
krkrsdl3::SessionWait<std::string> selection;

void SDLCALL FileSelected(void* userdata, const char* const* files, int)
{
    selection.Complete(reinterpret_cast<uintptr_t>(userdata), files && files[0] ? files[0] : "");
}

std::string SelectPath(bool save, const std::string& initial)
{
    const uintptr_t token = selection.Begin();
    if (!token)
        return {};
    void* context = reinterpret_cast<void*>(token);
    static const SDL_DialogFileFilter filters[] = {{"All files", "*"}};
    if (save)
        SDL_ShowSaveFileDialog(FileSelected, context, nullptr, filters, 1,
                               initial.empty() ? "untitled" : initial.c_str());
    else
        SDL_ShowOpenFolderDialog(FileSelected, context, nullptr, initial.c_str(), false);

    const auto start = SDL_GetTicks();
    return selection.Wait([&] {
        return krkrsdl3::CancelDialogWait() || SDL_GetTicks() - start >= 300000;
    }).value_or("");
}
} // namespace

void krkrsdl3::StopFileWait()
{
    selection.Stop();
}

std::string TVPShowFileSelector(const std::string&, const std::string& filename,
                                std::string initdir, bool issave)
{
    return SelectPath(issave, issave ? filename : initdir);
}

std::string TVPShowDirectorySelector(const std::string&, std::string initdir, std::string rootdir)
{
    auto result = SelectPath(false, initdir);
    if (!rootdir.empty() && result.find(rootdir) != 0)
        result.clear();
    return result;
}
