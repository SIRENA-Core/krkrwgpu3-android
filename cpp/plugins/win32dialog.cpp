
//---------------------------------------------------------------------------
// win32dialog.dll - ncbind 移植版
//
// 官方 Kirikiri2 的 win32dialog ncbind 参考实现被移植到 krkrwgpu3 引擎。
// 目标平台为 Android（不是 Windows），因此所有 Win32 API 调用都被替换为
// 功能桩（stub）或引擎等价物，绝不引入 <windows.h>。
//
// 本插件注册全局原生类 WIN32Dialog 及其子类（Header / Items / Bitmap /
// SolidBrush / DrawItem / Notify / Blob），并提供游戏脚本（如
// "class WIN32DialogEX extends WIN32Dialog"）继承与调用所需的成员：
//   - 成员（属性）：Header, Items, itemMap, allBitmaps, DefaultStyles
//   - 方法：setItemBitmap, removeAllBitmap, sendItemMessage, loadResource,
//            getResult, makeTemplate, show / showModal / close,
//            GetItemHWND 以及一系列 getItem*/setItem* 桩方法
// 另外以全局常量的形式导出脚本会用到的一批 Win32 常量（WS_/DS_/BS_/
// DT_/SS_/ES_/LBS_/CBS_/SBM_/BM_/LB_/CB_/FW_/MB_/WM_/PSN_/ID* 等）。
//---------------------------------------------------------------------------

#include "ncbind/ncbind.hpp"
#include "Platform.h"
#ifdef __ANDROID__
#include <android/log.h>
#endif
#include <algorithm>
#include <vector>

#define NCB_MODULE_NAME TJS_N("win32dialog.dll")
#ifdef __ANDROID__
#define WIN32DIALOG_LOGI(...) \
    __android_log_print(ANDROID_LOG_INFO, "krkrwgpu3-win32dialog", __VA_ARGS__)
#else
#include "Platform.h"
#define WIN32DIALOG_LOGI(...) TVPConsoleLog(__VA_ARGS__)
#endif

//===========================================================================
// 共享对象：allBitmaps / itemMap / DefaultStyles
// 使用插件级共享对象即可满足游戏脚本“不抛异常、不闪退”的最低要求。
//===========================================================================
static iTJSDispatch2* g_allBitmaps = nullptr;     // 数组
static iTJSDispatch2* g_itemMap = nullptr;        // 字典
static iTJSDispatch2* g_defaultStyles = nullptr;  // 字典
static bool           g_modeless = false;         // modeless 标志（桩）

static void EnsureSharedObjects()
{
    if (!g_allBitmaps) g_allBitmaps = TJSCreateArrayObject();
    if (!g_itemMap) g_itemMap = TJSCreateDictionaryObject();
    if (!g_defaultStyles) g_defaultStyles = TJSCreateDictionaryObject();
}

static void ReleaseSharedObjects()
{
    if (g_allBitmaps) { g_allBitmaps->Release(); g_allBitmaps = nullptr; }
    if (g_itemMap) { g_itemMap->Release(); g_itemMap = nullptr; }
    if (g_defaultStyles) { g_defaultStyles->Release(); g_defaultStyles = nullptr; }
}

//---------------------------------------------------------------------------
// 子类：Header / Items / Bitmap / SolidBrush / DrawItem / NotifyAccessor /
//       Blob（全部为功能桩，保证脚本可实例化、可调用而不抛异常）
//---------------------------------------------------------------------------
class Header {
    tjs_int dlgItems_;
public:
    Header() : dlgItems_(0) {}
    void store(tTJSVariant) { /* 桩：模板头部信息暂不解析 */ }
    void set_dlgItems(tjs_int n) { dlgItems_ = n; }
    tjs_int get_dlgItems() const { return dlgItems_; }
};

class Items {
public:
    Items() {}
    void store(tTJSVariant) { /* 桩：模板子项信息暂不解析 */ }
};

class Bitmap {
public:
    Bitmap(iTJSDispatch2*) {} // 桩：图层/位图对象仅记录，不实际引用
};

class SolidBrush {
public:
    SolidBrush(tjs_int) {}
};

class DrawItem {
public:
    DrawItem() {}
    tjs_int GetCtlType() const { return 0; }
    tjs_int GetCtlID() const { return 0; }
    tjs_int GetItemID() const { return 0; }
    tjs_int GetItemAction() const { return 0; }
    tjs_int GetItemState() const { return 0; }
    tjs_int GetItemData() const { return 0; }
    tjs_int GetItemRect() const { return 0; }
    tjs_int GetHWndItem() const { return 0; }
    void draw() {}
};

class NotifyAccessor {
public:
    NotifyAccessor() {}
    tjs_int GetHWndFrom() const { return 0; }
    tjs_int GetIdFrom() const { return 0; }
    tjs_int GetCode() const { return 0; }
    tjs_int GetByte(tjs_int) const { return 0; }
    tjs_int GetWord(tjs_int) const { return 0; }
    tjs_int GetDWord(tjs_int) const { return 0; }
};

class Blob {
public:
    Blob(tjs_int) {}
    tjs_int GetPointer() const { return 0; }
    tjs_int GetByte(tjs_int) const { return 0; }
    tjs_int GetWord(tjs_int) const { return 0; }
    tjs_int GetDWord(tjs_int) const { return 0; }
    tjs_int GetDWordLong(tjs_int) const { return 0; }
    ttstr GetText(tjs_int, tjs_int) const { return TJS_N(""); }
    void SetByte(tjs_int, tjs_int) {}
    void SetWord(tjs_int, tjs_int) {}
    void SetDWord(tjs_int, tjs_int) {}
    void SetDWordLong(tjs_int, tjs_int) {}
    void SetText(tjs_int, tjs_int, ttstr) {}
    void ReferPointer() {}
};

//===========================================================================
// 原生类 WIN32Dialog（stub 实现）
//===========================================================================
class WIN32Dialog {
public:
    WIN32Dialog(iTJSDispatch2* owner = 0) { (void)owner; }
};

//---------------------------------------------------------------------------
// 方法桩（全部为 RawCallback：signature 统一、不抛异常、返回合理默认值）
// 注意：RawCallback 的第 4 参是 WIN32Dialog* 原生实例，与
// ncbind 的 ncbInstanceAdaptor<WIN32Dialog> 一致，避免类型错配。
//---------------------------------------------------------------------------
// 返回整数结果（默认 0）
#define CB_RET_INT(funcname, value)                                        \
    static tjs_error funcname(tTJSVariant* result, tjs_int, tTJSVariant**, \
                              WIN32Dialog*)                             \
    {                                                                      \
        if (result) *result = (tjs_int)(value);                            \
        return TJS_S_OK;                                                   \
    }

// 返回 void（不写 result）
#define CB_RET_VOID(funcname)                                              \
    static tjs_error funcname(tTJSVariant*, tjs_int, tTJSVariant**,        \
                              WIN32Dialog*)                             \
    {                                                                      \
        return TJS_S_OK;                                                   \
    }

// 返回空字符串
#define CB_RET_EMPTYSTR(funcname)                                          \
    static tjs_error funcname(tTJSVariant* result, tjs_int, tTJSVariant**, \
                              WIN32Dialog*)                             \
    {                                                                      \
        if (result) *result = ttstr(TJS_N(""));                            \
        return TJS_S_OK;                                                   \
    }

// 返回空字典
#define CB_RET_EMPTYDICT(funcname)                                         \
    static tjs_error funcname(tTJSVariant* result, tjs_int, tTJSVariant**, \
                              WIN32Dialog*)                             \
    {                                                                      \
        if (result)                                                        \
        {                                                                  \
            iTJSDispatch2* dict = TJSCreateDictionaryObject();             \
            if (dict)                                                      \
            {                                                              \
                tTJSVariant v(dict, dict);                                 \
                dict->Release();                                           \
                *result = v;                                               \
            }                                                              \
        }                                                                  \
        return TJS_S_OK;                                                   \
    }

// -- 资源 / 模板 / 生命周期 --
static tjs_error loadResourceCB(tTJSVariant* result, tjs_int, tTJSVariant**, WIN32Dialog*)
{
    // 桩：不加载任何 DLL 资源，避免任何平台依赖
    if (result) result->Clear();
    return TJS_S_OK;
}

static tjs_error makeTemplateCB(tTJSVariant*, tjs_int, tTJSVariant**, WIN32Dialog*)
{
    // 桩：接受 Header + Items 参数，不真正构建模板
    return TJS_S_OK;
}

CB_RET_INT(openCB, 1)          // 打开对话框，返回成功标志 true
CB_RET_VOID(closeCB)           // 关闭对话框
CB_RET_VOID(showCB)            // 显示（非模态）
CB_RET_VOID(showModalCB)       // 显示（模态）
CB_RET_VOID(storeCB)           // store（兼容性桩）

// -- item 系列桩 --
CB_RET_INT(getItemCB, 0)
CB_RET_INT(getItemIDCB, 0)
CB_RET_EMPTYSTR(getItemClassNameCB)
CB_RET_VOID(setItemLongCB)
CB_RET_INT(getItemLongCB, 0)
CB_RET_VOID(setItemIntCB)
CB_RET_INT(getItemIntCB, 0)
CB_RET_VOID(setItemTextCB)
CB_RET_EMPTYSTR(getItemTextCB)
CB_RET_VOID(setItemEnabledCB)
CB_RET_INT(getItemEnabledCB, 1)
CB_RET_VOID(setItemFocusCB)
CB_RET_INT(getItemLeftCB, 0)
CB_RET_INT(getItemTopCB, 0)
CB_RET_INT(getItemWidthCB, 0)
CB_RET_INT(getItemHeightCB, 0)
CB_RET_VOID(setItemPosCB)
CB_RET_VOID(setItemSizeCB)
CB_RET_INT(isExistentItemCB, 0)
CB_RET_VOID(lockItemUpdateCB)
CB_RET_VOID(unlockItemUpdateCB)
CB_RET_INT(getResultCB, 0)
CB_RET_INT(GetItemHWNDCB, 0)

// setItemBitmap：把传入的图层/位图追加到 allBitmaps 数组
static tjs_error setItemBitmapCB(tTJSVariant*, tjs_int numparams, tTJSVariant** param, WIN32Dialog*)
{
    EnsureSharedObjects();
    if (numparams >= 2 && g_allBitmaps)
    {
        tTJSVariant v(*param[1]);
        tTJSVariant* args[] = { &v };
        g_allBitmaps->FuncCall(TJS_MEMBERMUSTEXIST, TJS_N("add"), nullptr, nullptr, 1, args, g_allBitmaps);
    }
    return TJS_S_OK;
}

// removeAllBitmap：清空 allBitmaps 数组
static tjs_error removeAllBitmapCB(tTJSVariant*, tjs_int, tTJSVariant**, WIN32Dialog*)
{
    EnsureSharedObjects();
    if (g_allBitmaps)
    {
        // 直接以新数组替换，保证 setItemBitmap 后续仍能工作
        g_allBitmaps->Release();
        g_allBitmaps = TJSCreateArrayObject();
    }
    return TJS_S_OK;
}

// sendItemMessage：桩，返回 0
CB_RET_INT(sendItemMessageCB, 0)

// getBaseUnits：返回对话框基本单位（桩值 8 x 16）
static tjs_error getBaseUnitsCB(tTJSVariant* result, tjs_int, tTJSVariant**, WIN32Dialog*)
{
    if (result)
    {
        iTJSDispatch2* dict = TJSCreateDictionaryObject();
        if (dict)
        {
            tTJSVariant vx((tjs_int)8), vy((tjs_int)16);
            dict->PropSet(TJS_MEMBERENSURE, TJS_N("x"), nullptr, &vx, dict);
            dict->PropSet(TJS_MEMBERENSURE, TJS_N("y"), nullptr, &vy, dict);
            tTJSVariant v(dict, dict);
            dict->Release();
            *result = v;
        }
    }
    return TJS_S_OK;
}

CB_RET_VOID(mapRectCB)
CB_RET_VOID(invalidateRectCB)
CB_RET_VOID(invalidateAllCB)
CB_RET_VOID(setPosCB)
CB_RET_VOID(setSizeCB)
CB_RET_VOID(setActiveCB)

// getWindowRect / getClientRect：返回空矩形
#define CB_RET_EMPTYRECT(funcname)                                         \
    static tjs_error funcname(tTJSVariant* result, tjs_int, tTJSVariant**, \
                              WIN32Dialog*)                             \
    {                                                                      \
        if (result)                                                        \
        {                                                                  \
            iTJSDispatch2* dict = TJSCreateDictionaryObject();             \
            if (dict)                                                      \
            {                                                              \
                tTJSVariant vz((tjs_int)0);                                \
                dict->PropSet(TJS_MEMBERENSURE, TJS_N("x"), nullptr, &vz, dict); \
                dict->PropSet(TJS_MEMBERENSURE, TJS_N("y"), nullptr, &vz, dict); \
                dict->PropSet(TJS_MEMBERENSURE, TJS_N("w"), nullptr, &vz, dict); \
                dict->PropSet(TJS_MEMBERENSURE, TJS_N("h"), nullptr, &vz, dict); \
                tTJSVariant v(dict, dict);                                 \
                dict->Release();                                           \
                *result = v;                                               \
            }                                                              \
        }                                                                  \
        return TJS_S_OK;                                                   \
    }

CB_RET_EMPTYRECT(getWindowRectCB)
CB_RET_EMPTYRECT(getClientRectCB)

// 事件回调桩
CB_RET_INT(onInitCB, 1)
CB_RET_INT(onCommandCB, 0)
CB_RET_INT(onNotifyCB, 0)
CB_RET_INT(onHScrollCB, 0)
CB_RET_INT(onVScrollCB, 0)
CB_RET_INT(onSizeCB, 0)

// messageBox：通过宿主弹窗 TVPShowSimpleMessageBox 显示消息并映射为 Win32
// IDOK/IDCANCEL/IDABORT/IDRETRY/IDIGNORE/IDYES/IDNO 返回码；取消/失败返回 0。
// 注意：游戏脚本以 **类级静态调用** 方式使用（如 voicemode.tjs 的
// WIN32Dialog.messageBox(text, MB_YESNO|MB_ICONINFORMATION) 或 Yuzusoft 的
// WIN32Dialog.messageBox(hwnd, text, caption, flags)），因此必须注册为
// TJS_STATICMEMBER；按实例方法注册会因类对象无原生适配器而抛
// "Invalid object context"（TJS_E_NATIVECLASSCRASH）。
static tjs_error messageBoxCB(tTJSVariant* result, tjs_int numparams, tTJSVariant** param, WIN32Dialog*)
{
    ttstr text;
    ttstr caption;
    tjs_int flags = 0;

    // 两种调用形态：
    //  1. Yuzusoft / Win32 API 风格：messageBox(hwnd, text, caption, flags)
    //     （hwnd 为对象、void 或整数，第一个参数不是文本）
    //  2. 旧兼容形态：messageBox(text, flags, caption)
    const bool hwndStyle = numparams >= 2 && param[0] && param[0]->Type() != tvtString;
    if (hwndStyle)
    {
        if (param[1] && param[1]->Type() != tvtVoid)
            text = ttstr(*param[1]);
        if (numparams >= 3 && param[2] && param[2]->Type() != tvtVoid)
            caption = ttstr(*param[2]);
        if (numparams >= 4 && param[3] && param[3]->Type() != tvtVoid &&
            param[3]->Type() != tvtObject)
            flags = (tjs_int)*param[3];
    }
    else
    {
        if (numparams >= 1 && param[0] && param[0]->Type() != tvtVoid)
            text = ttstr(*param[0]);
        if (numparams >= 2 && param[1] && param[1]->Type() != tvtVoid &&
            param[1]->Type() != tvtObject)
            flags = (tjs_int)*param[1];
        if (numparams >= 3 && param[2] && param[2]->Type() != tvtVoid &&
            param[2]->Type() != tvtObject)
            caption = ttstr(*param[2]);
    }

    const int type = flags & 0x0F; // MB_TYPEMASK
    std::vector<ttstr> buttons;
    std::vector<tjs_int> buttonRetCodes;
    if (type == 4) // MB_YESNO
    {
        buttons.emplace_back(TJS_N("是"));
        buttons.emplace_back(TJS_N("否"));
        buttonRetCodes = {6, 7}; // IDYES, IDNO
    }
    else if (type == 3) // MB_YESNOCANCEL
    {
        buttons.emplace_back(TJS_N("是"));
        buttons.emplace_back(TJS_N("否"));
        buttons.emplace_back(TJS_N("取消"));
        buttonRetCodes = {6, 7, 2}; // IDYES, IDNO, IDCANCEL
    }
    else if (type == 1) // MB_OKCANCEL
    {
        buttons.emplace_back(TJS_N("确定"));
        buttons.emplace_back(TJS_N("取消"));
        buttonRetCodes = {1, 2}; // IDOK, IDCANCEL
    }
    else if (type == 5) // MB_RETRYCANCEL
    {
        buttons.emplace_back(TJS_N("重试"));
        buttons.emplace_back(TJS_N("取消"));
        buttonRetCodes = {4, 2}; // IDRETRY, IDCANCEL
    }
    else if (type == 2) // MB_ABORTRETRYIGNORE
    {
        buttons.emplace_back(TJS_N("中止"));
        buttons.emplace_back(TJS_N("重试"));
        buttons.emplace_back(TJS_N("忽略"));
        buttonRetCodes = {3, 4, 5}; // IDABORT, IDRETRY, IDIGNORE
    }
    else
    {
        buttons.emplace_back(TJS_N("确定"));
        buttonRetCodes = {1}; // IDOK
    }

    const int code = TVPShowSimpleMessageBox(text, caption, buttons);
    tjs_int ret = 0;
    if (code >= 0 && static_cast<size_t>(code) < buttonRetCodes.size())
        ret = buttonRetCodes[static_cast<size_t>(code)];
    if (result)
        *result = (tjs_int)ret;
    return TJS_S_OK;
}

// getOctetAddress / getStringAddress / getStringFromAddress：
// 官方 win32dialog.tjs 包装类（游戏自带）以 **类级静态调用** 方式使用
// （global.WIN32Dialog.getOctetAddress / getStringAddress / getStringFromAddress），
// 用于构造 Win32 结构体时获取内存地址。Android 桩环境返回 0。
CB_RET_INT(getOctetAddressCB, 0)
CB_RET_INT(getStringAddressCB, 0)
CB_RET_INT(getStringFromAddressCB, 0)

//---------------------------------------------------------------------------
// 属性桩
//---------------------------------------------------------------------------
// 只读属性：返回共享对象 / 固定值
#define CB_PROP_GETSHARED(funcname, OBJ)                                   \
    static tjs_error funcname(tTJSVariant* result, tjs_int, tTJSVariant**, \
                              WIN32Dialog*)                             \
    {                                                                      \
        EnsureSharedObjects();                                             \
        if (result && (OBJ))                                               \
        {                                                                  \
            tTJSVariant v((OBJ), (OBJ));                                   \
            *result = v;                                                   \
        }                                                                  \
        return TJS_S_OK;                                                   \
    }

CB_PROP_GETSHARED(getAllBitmapsCB, g_allBitmaps)
CB_PROP_GETSHARED(getItemMapCB, g_itemMap)
CB_PROP_GETSHARED(getDefaultStylesCB, g_defaultStyles)

CB_RET_INT(getHWNDCB, 0)
CB_RET_INT(getIsValidCB, 0)
CB_RET_INT(getLeftCB, 0)
CB_RET_INT(getTopCB, 0)
CB_RET_INT(getWidthCB, 0)
CB_RET_INT(getHeightCB, 0)

static tjs_error getModelessCB(tTJSVariant* result, tjs_int, tTJSVariant**, WIN32Dialog*)
{
    if (result) *result = (tjs_int)(g_modeless ? 1 : 0);
    return TJS_S_OK;
}
static tjs_error setModelessCB(tTJSVariant* result, tjs_int numparams, tTJSVariant** param, WIN32Dialog*)
{
    g_modeless = (numparams > 0 && param[0]->operator bool());
    if (result) result->Clear();
    return TJS_S_OK;
}
static tjs_error getIconCB(tTJSVariant* result, tjs_int, tTJSVariant**, WIN32Dialog*)
{
    if (result) result->Clear();
    return TJS_S_OK;
}
static tjs_error setIconCB(tTJSVariant* result, tjs_int, tTJSVariant**, WIN32Dialog*)
{
    if (result) result->Clear();
    return TJS_S_OK;
}

//===========================================================================
// 注册：子类
//===========================================================================
NCB_REGISTER_SUBCLASS(Header)
{
    Constructor();
    Method(TJS_N("store"), &Class::store);
    Property(TJS_N("dlgItems"), &Class::get_dlgItems, &Class::set_dlgItems);
}

NCB_REGISTER_SUBCLASS(Items)
{
    Constructor();
    Method(TJS_N("store"), &Class::store);
}

NCB_REGISTER_SUBCLASS(Bitmap)
{
    Constructor<iTJSDispatch2*>(0);
}

NCB_REGISTER_SUBCLASS(SolidBrush)
{
    Constructor<tjs_int>(0);
}

NCB_REGISTER_SUBCLASS(DrawItem)
{
    Constructor();
    Property(TJS_N("ctrlType"), &Class::GetCtlType, (int)0);
    Property(TJS_N("ctrlID"), &Class::GetCtlID, (int)0);
    Property(TJS_N("itemID"), &Class::GetItemID, (int)0);
    Property(TJS_N("itemAction"), &Class::GetItemAction, (int)0);
    Property(TJS_N("itemState"), &Class::GetItemState, (int)0);
    Property(TJS_N("itemData"), &Class::GetItemData, (int)0);
    Property(TJS_N("itemRect"), &Class::GetItemRect, (int)0);
    Property(TJS_N("hwndItem"), &Class::GetHWndItem, (int)0);
    Method(TJS_N("draw"), &Class::draw);
}

NCB_REGISTER_SUBCLASS(NotifyAccessor)
{
    Constructor();
    Property(TJS_N("hwndFrom"), &Class::GetHWndFrom, (int)0);
    Property(TJS_N("idFrom"), &Class::GetIdFrom, (int)0);
    Property(TJS_N("code"), &Class::GetCode, (int)0);
    Method(TJS_N("getByte"), &Class::GetByte);
    Method(TJS_N("getWord"), &Class::GetWord);
    Method(TJS_N("getDWord"), &Class::GetDWord);
}

NCB_REGISTER_SUBCLASS(Blob)
{
    Constructor<tjs_int>(0);
    Property(TJS_N("pointer"), &Class::GetPointer, (int)0);
    Method(TJS_N("getByte"), &Class::GetByte);
    Method(TJS_N("getWord"), &Class::GetWord);
    Method(TJS_N("getDWord"), &Class::GetDWord);
    Method(TJS_N("getDWordLong"), &Class::GetDWordLong);
    Method(TJS_N("getText"), &Class::GetText);
    Method(TJS_N("setByte"), &Class::SetByte);
    Method(TJS_N("setWord"), &Class::SetWord);
    Method(TJS_N("setDWord"), &Class::SetDWord);
    Method(TJS_N("setDWordLong"), &Class::SetDWordLong);
    Method(TJS_N("setText"), &Class::SetText);
    Method(TJS_N("ReferPointer"), &Class::ReferPointer);
}

//===========================================================================
// 注册：WIN32Dialog（全局原生类）
//===========================================================================
NCB_REGISTER_CLASS(WIN32Dialog)
{
    Constructor<iTJSDispatch2*>(0);

    // 子类（供脚本 "global.WIN32Dialog.Header" 等访问）
    NCB_SUBCLASS(Header, Header);
    NCB_SUBCLASS(Items, Items);
    NCB_SUBCLASS(Bitmap, Bitmap);
    NCB_SUBCLASS(SolidBrush, SolidBrush);
    NCB_SUBCLASS(DrawItem, DrawItem);
    NCB_SUBCLASS(Notify, NotifyAccessor);
    NCB_SUBCLASS(Blob, Blob);

    // 必需成员（属性）
    NCB_PROPERTY_RAW_CALLBACK_RO(itemMap, &getItemMapCB, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(allBitmaps, &getAllBitmapsCB, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(DefaultStyles, &getDefaultStylesCB, 0);

    // 资源 / 模板 / 生命周期
    NCB_METHOD_RAW_CALLBACK(loadResource, &loadResourceCB, 0);
    NCB_METHOD_RAW_CALLBACK(makeTemplate, &makeTemplateCB, 0);
    NCB_METHOD_RAW_CALLBACK(open, &openCB, 0);
    NCB_METHOD_RAW_CALLBACK(close, &closeCB, 0);
    NCB_METHOD_RAW_CALLBACK(show, &showCB, 0);
    NCB_METHOD_RAW_CALLBACK(showModal, &showModalCB, 0);
    NCB_METHOD_RAW_CALLBACK(store, &storeCB, 0);

    // item 系列
    NCB_METHOD_RAW_CALLBACK(getItem, &getItemCB, 0);
    NCB_METHOD_RAW_CALLBACK(getItemID, &getItemIDCB, 0);
    NCB_METHOD_RAW_CALLBACK(getItemClassName, &getItemClassNameCB, 0);
    NCB_METHOD_RAW_CALLBACK(setItemLong, &setItemLongCB, 0);
    NCB_METHOD_RAW_CALLBACK(getItemLong, &getItemLongCB, 0);
    NCB_METHOD_RAW_CALLBACK(setItemInt, &setItemIntCB, 0);
    NCB_METHOD_RAW_CALLBACK(getItemInt, &getItemIntCB, 0);
    NCB_METHOD_RAW_CALLBACK(setItemText, &setItemTextCB, 0);
    NCB_METHOD_RAW_CALLBACK(getItemText, &getItemTextCB, 0);
    NCB_METHOD_RAW_CALLBACK(setItemEnabled, &setItemEnabledCB, 0);
    NCB_METHOD_RAW_CALLBACK(getItemEnabled, &getItemEnabledCB, 0);
    NCB_METHOD_RAW_CALLBACK(setItemFocus, &setItemFocusCB, 0);
    NCB_METHOD_RAW_CALLBACK(getItemLeft, &getItemLeftCB, 0);
    NCB_METHOD_RAW_CALLBACK(getItemTop, &getItemTopCB, 0);
    NCB_METHOD_RAW_CALLBACK(getItemWidth, &getItemWidthCB, 0);
    NCB_METHOD_RAW_CALLBACK(getItemHeight, &getItemHeightCB, 0);
    NCB_METHOD_RAW_CALLBACK(setItemPos, &setItemPosCB, 0);
    NCB_METHOD_RAW_CALLBACK(setItemSize, &setItemSizeCB, 0);
    NCB_METHOD_RAW_CALLBACK(setItemBitmap, &setItemBitmapCB, 0);
    NCB_METHOD_RAW_CALLBACK(isExistentItem, &isExistentItemCB, 0);
    NCB_METHOD_RAW_CALLBACK(lockItemUpdate, &lockItemUpdateCB, 0);
    NCB_METHOD_RAW_CALLBACK(unlockItemUpdate, &unlockItemUpdateCB, 0);
    NCB_METHOD_RAW_CALLBACK(sendItemMessage, &sendItemMessageCB, 0);
    NCB_METHOD_RAW_CALLBACK(getResult, &getResultCB, 0);
    NCB_METHOD_RAW_CALLBACK(GetItemHWND, &GetItemHWNDCB, 0);
    NCB_METHOD_RAW_CALLBACK(removeAllBitmap, &removeAllBitmapCB, 0);

    // 布局
    NCB_METHOD_RAW_CALLBACK(getBaseUnits, &getBaseUnitsCB, 0);
    NCB_METHOD_RAW_CALLBACK(mapRect, &mapRectCB, 0);
    NCB_METHOD_RAW_CALLBACK(invalidateRect, &invalidateRectCB, 0);
    NCB_METHOD_RAW_CALLBACK(invalidateAll, &invalidateAllCB, 0);
    NCB_METHOD_RAW_CALLBACK(setPos, &setPosCB, 0);
    NCB_METHOD_RAW_CALLBACK(setSize, &setSizeCB, 0);
    NCB_METHOD_RAW_CALLBACK(setActive, &setActiveCB, 0);
    NCB_METHOD_RAW_CALLBACK(getWindowRect, &getWindowRectCB, 0);
    NCB_METHOD_RAW_CALLBACK(getClientRect, &getClientRectCB, 0);

    // 事件
    NCB_METHOD_RAW_CALLBACK(onInit, &onInitCB, 0);
    NCB_METHOD_RAW_CALLBACK(onCommand, &onCommandCB, 0);
    NCB_METHOD_RAW_CALLBACK(onNotify, &onNotifyCB, 0);
    NCB_METHOD_RAW_CALLBACK(onHScroll, &onHScrollCB, 0);
    NCB_METHOD_RAW_CALLBACK(onVScroll, &onVScrollCB, 0);
    NCB_METHOD_RAW_CALLBACK(onSize, &onSizeCB, 0);

    // 对话框 / 消息框
    // messageBox 必须为静态成员（游戏以 WIN32Dialog.messageBox(...) 类级调用）
    NCB_METHOD_RAW_CALLBACK(messageBox, &messageBoxCB, TJS_STATICMEMBER);

    // 内存地址辅助（官方包装类以 global.WIN32Dialog.xxx 类级静态调用，桩返回 0）
    NCB_METHOD_RAW_CALLBACK(getOctetAddress, &getOctetAddressCB, TJS_STATICMEMBER);
    NCB_METHOD_RAW_CALLBACK(getStringAddress, &getStringAddressCB, TJS_STATICMEMBER);
    NCB_METHOD_RAW_CALLBACK(getStringFromAddress, &getStringFromAddressCB, TJS_STATICMEMBER);

    // 属性
    NCB_PROPERTY_RAW_CALLBACK(modeless, &getModelessCB, &setModelessCB, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(HWND, &getHWNDCB, 0);
    NCB_PROPERTY_RAW_CALLBACK(icon, &getIconCB, &setIconCB, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(isValid, &getIsValidCB, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(left, &getLeftCB, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(top, &getTopCB, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(width, &getWidthCB, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(height, &getHeightCB, 0);
}

//===========================================================================
// Win32 常量（以全局常量导出，供脚本以裸标识符访问，如 ES_LEFT / IDOK 等）
//===========================================================================
static const tjs_char* Win32DialogPreScript = R"(
// ---- stock object ----
global.BLACK_BRUSH = 4, global.HOLLOW_BRUSH = 5, global.NULL_BRUSH = 5,
global.WHITE_BRUSH = 0, global.WHITE_PEN = 6, global.BLACK_PEN = 7,
global.NULL_PEN = 8, global.OEM_FIXED_FONT = 10, global.ANSI_FIXED_FONT = 11,
global.ANSI_VAR_FONT = 12, global.SYSTEM_FONT = 13, global.DEVICE_DEFAULT_FONT = 14,
global.DEFAULT_PALETTE = 15, global.SYSTEM_FIXED_FONT = 16, global.DEFAULT_GUI_FONT = 17,
global.DC_BRUSH = 18, global.DC_PEN = 19,

// ---- Window Long index ----
global.GWL_STYLE = -16, global.GWL_EXSTYLE = -20, global.GWLP_WNDPROC = -4,
global.GWLP_HINSTANCE = -6, global.GWLP_HWNDPARENT = -8, global.GWLP_USERDATA = -21,
global.GWL_ID = -12,

// ---- Window Styles ----
global.WS_OVERLAPPED = 0x00000000, global.WS_POPUP = 0x80000000,
global.WS_CHILD = 0x40000000, global.WS_MINIMIZE = 0x20000000,
global.WS_VISIBLE = 0x10000000, global.WS_DISABLED = 0x08000000,
global.WS_CLIPSIBLINGS = 0x04000000, global.WS_CLIPCHILDREN = 0x02000000,
global.WS_MAXIMIZE = 0x01000000, global.WS_CAPTION = 0x00C00000,
global.WS_BORDER = 0x00800000, global.WS_DLGFRAME = 0x00400000,
global.WS_VSCROLL = 0x00200000, global.WS_HSCROLL = 0x00100000,
global.WS_SYSMENU = 0x00080000, global.WS_THICKFRAME = 0x00040000,
global.WS_GROUP = 0x00020000, global.WS_TABSTOP = 0x00010000,
global.WS_MINIMIZEBOX = 0x00020000, global.WS_MAXIMIZEBOX = 0x00010000,
global.WS_TILED = 0x00000000, global.WS_ICONIC = 0x20000000,
global.WS_SIZEBOX = 0x00040000, global.WS_TILEDWINDOW = 0x00CF0000,
global.WS_OVERLAPPEDWINDOW = 0x00CF0000, global.WS_POPUPWINDOW = 0x80880000,
global.WS_CHILDWINDOW = 0x40000000,

// ---- Window Styles (extended) ----
global.WS_EX_DLGMODALFRAME = 0x00000001, global.WS_EX_NOPARENTNOTIFY = 0x00000004,
global.WS_EX_TOPMOST = 0x00000008, global.WS_EX_ACCEPTFILES = 0x00000010,
global.WS_EX_TRANSPARENT = 0x00000020, global.WS_EX_MDICHILD = 0x00000040,
global.WS_EX_TOOLWINDOW = 0x00000080, global.WS_EX_WINDOWEDGE = 0x00000100,
global.WS_EX_CLIENTEDGE = 0x00000200, global.WS_EX_CONTEXTHELP = 0x00000400,
global.WS_EX_RIGHT = 0x00001000, global.WS_EX_LEFT = 0x00000000,
global.WS_EX_RTLREADING = 0x00002000, global.WS_EX_LTRREADING = 0x00000000,
global.WS_EX_LEFTSCROLLBAR = 0x00004000, global.WS_EX_RIGHTSCROLLBAR = 0x00000000,
global.WS_EX_CONTROLPARENT = 0x00010000, global.WS_EX_STATICEDGE = 0x00020000,
global.WS_EX_APPWINDOW = 0x00040000, global.WS_EX_OVERLAPPEDWINDOW = 0x00000300,
global.WS_EX_PALETTEWINDOW = 0x00000188, global.WS_EX_LAYERED = 0x00080000,
global.WS_EX_NOINHERITLAYOUT = 0x00100000, global.WS_EX_LAYOUTRTL = 0x00400000,
global.WS_EX_COMPOSITED = 0x02000000, global.WS_EX_NOACTIVATE = 0x08000000,

// ---- Dialog Box Command IDs ----
global.IDOK = 1, global.IDCANCEL = 2, global.IDABORT = 3, global.IDRETRY = 4,
global.IDIGNORE = 5, global.IDYES = 6, global.IDNO = 7, global.IDCLOSE = 8,
global.IDHELP = 9, global.IDTRYAGAIN = 10, global.IDCONTINUE = 11,

// ---- Edit Control Styles ----
global.ES_LEFT = 0x0000, global.ES_CENTER = 0x0001, global.ES_RIGHT = 0x0002,
global.ES_MULTILINE = 0x0004, global.ES_UPPERCASE = 0x0008,
global.ES_LOWERCASE = 0x0010, global.ES_PASSWORD = 0x0020,
global.ES_AUTOVSCROLL = 0x0040, global.ES_AUTOHSCROLL = 0x0080,
global.ES_NOHIDESEL = 0x0100, global.ES_OEMCONVERT = 0x0400,
global.ES_READONLY = 0x0800, global.ES_WANTRETURN = 0x1000,
global.ES_NUMBER = 0x2000,

// ---- Edit Control Messages ----
global.EM_GETSEL = 0x00B0, global.EM_SETSEL = 0x00B1, global.EM_GETRECT = 0x00B2,
global.EM_SETRECT = 0x00B3, global.EM_SETRECTNP = 0x00B4, global.EM_SCROLL = 0x00B5,
global.EM_LINESCROLL = 0x00B6, global.EM_SCROLLCARET = 0x00B7,
global.EM_GETMODIFY = 0x00B8, global.EM_SETMODIFY = 0x00B9,
global.EM_GETLINECOUNT = 0x00BA, global.EM_LINEINDEX = 0x00BB,
global.EM_SETHANDLE = 0x00BC, global.EM_GETHANDLE = 0x00BD,
global.EM_GETTHUMB = 0x00BE, global.EM_LINELENGTH = 0x00C1,
global.EM_REPLACESEL = 0x00C2, global.EM_GETLINE = 0x00C4,
global.EM_LIMITTEXT = 0x00C5, global.EM_CANUNDO = 0x00C6,
global.EM_UNDO = 0x00C7, global.EM_FMTLINES = 0x00C8,
global.EM_LINEFROMCHAR = 0x00C9, global.EM_SETTABSTOPS = 0x00CB,
global.EM_SETPASSWORDCHAR = 0x00CC, global.EM_EMPTYUNDOBUFFER = 0x00CD,
global.EM_GETFIRSTVISIBLELINE = 0x00CE, global.EM_SETREADONLY = 0x00CF,
global.EM_GETPASSWORDCHAR = 0x00D2, global.EM_SETMARGINS = 0x00D3,
global.EM_GETMARGINS = 0x00D4, global.EM_SETLIMITTEXT = 0x00D5,
global.EM_GETLIMITTEXT = 0x00D6,

// ---- Button Control Styles ----
global.BS_PUSHBUTTON = 0x00000000, global.BS_DEFPUSHBUTTON = 0x00000001,
global.BS_CHECKBOX = 0x00000002, global.BS_AUTOCHECKBOX = 0x00000003,
global.BS_RADIOBUTTON = 0x00000004, global.BS_3STATE = 0x00000005,
global.BS_AUTO3STATE = 0x00000006, global.BS_GROUPBOX = 0x00000007,
global.BS_USERBUTTON = 0x00000008, global.BS_AUTORADIOBUTTON = 0x00000009,
global.BS_PUSHBOX = 0x0000000A, global.BS_OWNERDRAW = 0x0000000B,
global.BS_TYPEMASK = 0x0000000F, global.BS_LEFTTEXT = 0x00000020,
global.BS_TEXT = 0x00000000, global.BS_ICON = 0x00000040, global.BS_BITMAP = 0x00000080,
global.BS_LEFT = 0x00000100, global.BS_RIGHT = 0x00000200, global.BS_CENTER = 0x00000300,
global.BS_TOP = 0x00000400, global.BS_BOTTOM = 0x00000800, global.BS_VCENTER = 0x00000C00,
global.BS_PUSHLIKE = 0x00001000, global.BS_MULTILINE = 0x00002000,
global.BS_NOTIFY = 0x00004000, global.BS_FLAT = 0x00008000,
global.BS_RIGHTBUTTON = 0x00000020,

// ---- Button Control Messages / States ----
global.BM_GETCHECK = 0x00F0, global.BM_SETCHECK = 0x00F1,
global.BM_GETSTATE = 0x00F2, global.BM_SETSTATE = 0x00F3,
global.BM_SETSTYLE = 0x00F4, global.BM_CLICK = 0x00F5,
global.BM_GETIMAGE = 0x00F6, global.BM_SETIMAGE = 0x00F7,
global.BST_UNCHECKED = 0x0000, global.BST_CHECKED = 0x0001,
global.BST_INDETERMINATE = 0x0002, global.BST_PUSHED = 0x0004,
global.BST_FOCUS = 0x0008,

// ---- Static Control Constants ----
global.SS_LEFT = 0x00000000, global.SS_CENTER = 0x00000001,
global.SS_RIGHT = 0x00000002, global.SS_ICON = 0x00000003,
global.SS_BLACKRECT = 0x00000004, global.SS_GRAYRECT = 0x00000005,
global.SS_WHITERECT = 0x00000006, global.SS_BLACKFRAME = 0x00000007,
global.SS_GRAYFRAME = 0x00000008, global.SS_WHITEFRAME = 0x00000009,
global.SS_USERITEM = 0x0000000A, global.SS_SIMPLE = 0x0000000B,
global.SS_LEFTNOWORDWRAP = 0x0000000C, global.SS_OWNERDRAW = 0x0000000D,
global.SS_BITMAP = 0x0000000E, global.SS_ENHMETAFILE = 0x0000000F,
global.SS_ETCHEDHORZ = 0x00000010, global.SS_ETCHEDVERT = 0x00000011,
global.SS_ETCHEDFRAME = 0x00000012, global.SS_TYPEMASK = 0x0000001F,
global.SS_REALSIZECONTROL = 0x00000040, global.SS_NOPREFIX = 0x00000080,
global.SS_NOTIFY = 0x00000100, global.SS_CENTERIMAGE = 0x00000200,
global.SS_RIGHTJUST = 0x00000400, global.SS_REALSIZEIMAGE = 0x00000800,
global.SS_SUNKEN = 0x00001000, global.SS_EDITCONTROL = 0x00002000,
global.SS_ENDELLIPSIS = 0x00004000, global.SS_PATHELLIPSIS = 0x00008000,
global.SS_WORDELLIPSIS = 0x0000C000, global.SS_ELLIPSISMASK = 0x0000C000,

// ---- Dialog Styles ----
global.DS_ABSALIGN = 0x0001, global.DS_SYSMODAL = 0x0002,
global.DS_3DLOOK = 0x0004, global.DS_FIXEDSYS = 0x0008,
global.DS_NOFAILCREATE = 0x0010, global.DS_LOCALEDIT = 0x0020,
global.DS_SETFONT = 0x0040, global.DS_MODALFRAME = 0x0080,
global.DS_NOIDLEMSG = 0x0100, global.DS_SETFOREGROUND = 0x0200,
global.DS_CONTROL = 0x0400, global.DS_CENTER = 0x0800,
global.DS_CENTERMOUSE = 0x1000, global.DS_CONTEXTHELP = 0x2000,
global.DS_SHELLFONT = 0x0048,

// ---- Dialog Codes ----
global.DLGC_WANTARROWS = 0x0001, global.DLGC_WANTTAB = 0x0002,
global.DLGC_WANTALLKEYS = 0x0004, global.DLGC_WANTMESSAGE = 0x0004,
global.DLGC_HASSETSEL = 0x0008, global.DLGC_DEFPUSHBUTTON = 0x0010,
global.DLGC_UNDEFPUSHBUTTON = 0x0020, global.DLGC_RADIOBUTTON = 0x0040,
global.DLGC_WANTCHARS = 0x0080, global.DLGC_STATIC = 0x0100,
global.DLGC_BUTTON = 0x2000,

// ---- Listbox Styles ----
global.LBS_NOTIFY = 0x0001, global.LBS_SORT = 0x0002,
global.LBS_NOREDRAW = 0x0004, global.LBS_MULTIPLESEL = 0x0008,
global.LBS_OWNERDRAWFIXED = 0x0010, global.LBS_OWNERDRAWVARIABLE = 0x0020,
global.LBS_HASSTRINGS = 0x0040, global.LBS_USETABSTOPS = 0x0080,
global.LBS_NOINTEGRALHEIGHT = 0x0100, global.LBS_MULTICOLUMN = 0x0200,
global.LBS_WANTKEYBOARDINPUT = 0x0400, global.LBS_EXTENDEDSEL = 0x0800,
global.LBS_DISABLENOSCROLL = 0x1000, global.LBS_NODATA = 0x2000,
global.LBS_NOSEL = 0x4000, global.LBS_COMBOBOX = 0x8000,
global.LBS_STANDARD = 0x0003,

// ---- Listbox Messages ----
global.LB_ADDSTRING = 0x0180, global.LB_INSERTSTRING = 0x0181,
global.LB_DELETESTRING = 0x0182, global.LB_SELITEMRANGEEX = 0x0183,
global.LB_RESETCONTENT = 0x0184, global.LB_SETSEL = 0x0185,
global.LB_SETCURSEL = 0x0186, global.LB_GETSEL = 0x0187,
global.LB_GETCURSEL = 0x0188, global.LB_GETTEXT = 0x0189,
global.LB_GETTEXTLEN = 0x018A, global.LB_GETCOUNT = 0x018B,
global.LB_SELECTSTRING = 0x018C, global.LB_DIR = 0x018D,
global.LB_GETTOPINDEX = 0x018E, global.LB_FINDSTRING = 0x018F,
global.LB_GETSELCOUNT = 0x0190, global.LB_GETSELITEMS = 0x0191,
global.LB_SETTABSTOPS = 0x0192, global.LB_GETHORIZONTALEXTENT = 0x0193,
global.LB_SETHORIZONTALEXTENT = 0x0194, global.LB_SETCOLUMNWIDTH = 0x0195,
global.LB_ADDFILE = 0x0196, global.LB_SETTOPINDEX = 0x0197,
global.LB_GETITEMRECT = 0x0198, global.LB_GETITEMDATA = 0x0199,
global.LB_SETITEMDATA = 0x019A, global.LB_SELITEMRANGE = 0x019B,
global.LB_SETANCHORINDEX = 0x019C, global.LB_GETANCHORINDEX = 0x019D,
global.LB_SETCARETINDEX = 0x019E, global.LB_GETCARETINDEX = 0x019F,
global.LB_SETITEMHEIGHT = 0x01A0, global.LB_GETITEMHEIGHT = 0x01A1,
global.LB_FINDSTRINGEXACT = 0x01A2, global.LB_SETLOCALE = 0x01A5,
global.LB_GETLOCALE = 0x01A6, global.LB_SETCOUNT = 0x01A7,
global.LB_INITSTORAGE = 0x01A8, global.LB_ITEMFROMPOINT = 0x01A9,

// ---- Combo Box Styles ----
global.CBS_SIMPLE = 0x0001, global.CBS_DROPDOWN = 0x0002,
global.CBS_DROPDOWNLIST = 0x0003, global.CBS_OWNERDRAWFIXED = 0x0010,
global.CBS_OWNERDRAWVARIABLE = 0x0020, global.CBS_AUTOHSCROLL = 0x0040,
global.CBS_OEMCONVERT = 0x0080, global.CBS_SORT = 0x0100,
global.CBS_HASSTRINGS = 0x0200, global.CBS_NOINTEGRALHEIGHT = 0x0400,
global.CBS_DISABLENOSCROLL = 0x0800, global.CBS_UPPERCASE = 0x2000,
global.CBS_LOWERCASE = 0x4000,

// ---- Combo Box Messages ----
global.CB_GETEDITSEL = 0x0140, global.CB_LIMITTEXT = 0x0141,
global.CB_SETEDITSEL = 0x0142, global.CB_ADDSTRING = 0x0143,
global.CB_DELETESTRING = 0x0144, global.CB_DIR = 0x0145,
global.CB_GETCOUNT = 0x0146, global.CB_GETCURSEL = 0x0147,
global.CB_GETLBTEXT = 0x0148, global.CB_GETLBTEXTLEN = 0x0149,
global.CB_INSERTSTRING = 0x014A, global.CB_RESETCONTENT = 0x014B,
global.CB_FINDSTRING = 0x014C, global.CB_SELECTSTRING = 0x014D,
global.CB_SETCURSEL = 0x014E, global.CB_SHOWDROPDOWN = 0x014F,
global.CB_GETITEMDATA = 0x0150, global.CB_SETITEMDATA = 0x0151,
global.CB_GETDROPPEDCONTROLRECT = 0x0152, global.CB_SETITEMHEIGHT = 0x0153,
global.CB_GETITEMHEIGHT = 0x0154, global.CB_SETEXTENDEDUI = 0x0155,
global.CB_GETEXTENDEDUI = 0x0156, global.CB_GETDROPPEDSTATE = 0x0157,
global.CB_FINDSTRINGEXACT = 0x0158, global.CB_SETLOCALE = 0x0159,
global.CB_GETLOCALE = 0x015A, global.CB_GETTOPINDEX = 0x015B,
global.CB_SETTOPINDEX = 0x015C, global.CB_GETHORIZONTALEXTENT = 0x015D,
global.CB_SETHORIZONTALEXTENT = 0x015E, global.CB_GETDROPPEDWIDTH = 0x015F,
global.CB_SETDROPPEDWIDTH = 0x0160, global.CB_INITSTORAGE = 0x0161,

// ---- Scroll Bar Styles ----
global.SBS_HORZ = 0x0000, global.SBS_VERT = 0x0001,
global.SBS_TOPALIGN = 0x0002, global.SBS_LEFTALIGN = 0x0002,
global.SBS_BOTTOMALIGN = 0x0004, global.SBS_RIGHTALIGN = 0x0004,
global.SBS_SIZEBOXTOPLEFTALIGN = 0x0002, global.SBS_SIZEBOXBOTTOMRIGHTALIGN = 0x0004,
global.SBS_SIZEBOX = 0x0008, global.SBS_SIZEGRIP = 0x0010,

// ---- Scroll Bar Messages ----
global.SBM_SETPOS = 0x00E0, global.SBM_GETPOS = 0x00E1,
global.SBM_SETRANGE = 0x00E2, global.SBM_GETRANGE = 0x00E3,
global.SBM_ENABLE_ARROWS = 0x00E4, global.SBM_SETRANGEREDRAW = 0x00E6,
global.SBM_SETSCROLLINFO = 0x00E9, global.SBM_GETSCROLLINFO = 0x00EA,
global.SIF_RANGE = 0x0001, global.SIF_PAGE = 0x0002, global.SIF_POS = 0x0004,
global.SIF_DISABLENOSCROLL = 0x0008, global.SIF_TRACKPOS = 0x0010,
global.SIF_ALL = 0x001F,

// ---- Scroll Bar Commands ----
global.SB_LINEUP = 0, global.SB_LINELEFT = 0, global.SB_LINEDOWN = 1,
global.SB_LINERIGHT = 1, global.SB_PAGEUP = 2, global.SB_PAGELEFT = 2,
global.SB_PAGEDOWN = 3, global.SB_PAGERIGHT = 3, global.SB_THUMBPOSITION = 4,
global.SB_THUMBTRACK = 5, global.SB_TOP = 6, global.SB_LEFT = 6,
global.SB_BOTTOM = 7, global.SB_RIGHT = 7, global.SB_ENDSCROLL = 8,

// ---- Font Weights ----
global.FW_DONTCARE = 0, global.FW_THIN = 100, global.FW_EXTRALIGHT = 200,
global.FW_LIGHT = 300, global.FW_NORMAL = 400, global.FW_MEDIUM = 500,
global.FW_SEMIBOLD = 600, global.FW_BOLD = 700, global.FW_EXTRABOLD = 800,
global.FW_HEAVY = 900,

// ---- ShowWindow options ----
global.SW_HIDE = 0, global.SW_SHOWNORMAL = 1, global.SW_NORMAL = 1,
global.SW_SHOWMINIMIZED = 2, global.SW_SHOWMAXIMIZED = 3, global.SW_MAXIMIZE = 3,
global.SW_SHOWNOACTIVATE = 4, global.SW_SHOW = 5, global.SW_MINIMIZE = 6,
global.SW_SHOWMINNOACTIVE = 7, global.SW_SHOWNA = 8, global.SW_RESTORE = 9,
global.SW_SHOWDEFAULT = 10, global.SW_FORCEMINIMIZE = 11,

// ---- Control classes ----
global.BUTTON = 0x0080, global.EDIT = 0x0081, global.STATIC = 0x0082,
global.LISTBOX = 0x0083, global.SCROLLBAR = 0x0084, global.COMBOBOX = 0x0085,

// ---- MessageBox ----
global.MB_OK = 0x00000000, global.MB_OKCANCEL = 0x00000001,
global.MB_ABORTRETRYIGNORE = 0x00000002, global.MB_YESNOCANCEL = 0x00000003,
global.MB_YESNO = 0x00000004, global.MB_RETRYCANCEL = 0x00000005,
global.MB_CANCELTRYCONTINUE = 0x00000006,
global.MB_ICONHAND = 0x00000010, global.MB_ICONQUESTION = 0x00000020,
global.MB_ICONEXCLAMATION = 0x00000030, global.MB_ICONASTERISK = 0x00000040,
global.MB_ICONWARNING = 0x00000030, global.MB_ICONERROR = 0x00000010,
global.MB_ICONINFORMATION = 0x00000040, global.MB_ICONSTOP = 0x00000010,
global.MB_DEFBUTTON1 = 0x00000000, global.MB_DEFBUTTON2 = 0x00000100,
global.MB_DEFBUTTON3 = 0x00000200, global.MB_DEFBUTTON4 = 0x00000300,
global.MB_APPLMODAL = 0x00000000, global.MB_SYSTEMMODAL = 0x00001000,
global.MB_TASKMODAL = 0x00002000, global.MB_DEFAULT_DESKTOP_ONLY = 0x00020000,
global.MB_RIGHT = 0x00080000, global.MB_RTLREADING = 0x00100000,
global.MB_SETFOREGROUND = 0x00010000, global.MB_TOPMOST = 0x00040000,

// ---- Windows Messages ----
global.WM_NULL = 0x0000, global.WM_CREATE = 0x0001, global.WM_DESTROY = 0x0002,
global.WM_MOVE = 0x0003, global.WM_SIZE = 0x0005, global.WM_ACTIVATE = 0x0006,
global.WM_SETFOCUS = 0x0007, global.WM_KILLFOCUS = 0x0008,
global.WM_ENABLE = 0x000A, global.WM_SETREDRAW = 0x000B,
global.WM_SETTEXT = 0x000C, global.WM_GETTEXT = 0x000D,
global.WM_GETTEXTLENGTH = 0x000E, global.WM_PAINT = 0x000F,
global.WM_CLOSE = 0x0010, global.WM_QUERYENDSESSION = 0x0011,
global.WM_QUIT = 0x0012, global.WM_QUERYOPEN = 0x0013,
global.WM_ERASEBKGND = 0x0014, global.WM_SYSCOLORCHANGE = 0x0015,
global.WM_ENDSESSION = 0x0016, global.WM_SHOWWINDOW = 0x0018,
global.WM_FONTCHANGE = 0x001D, global.WM_TIMECHANGE = 0x001E,
global.WM_CANCELMODE = 0x001F, global.WM_SETCURSOR = 0x0020,
global.WM_MOUSEACTIVATE = 0x0021, global.WM_CHILDACTIVATE = 0x0022,
global.WM_GETMINMAXINFO = 0x0024, global.WM_DRAWITEM = 0x002B,
global.WM_MEASUREITEM = 0x002C, global.WM_DELETEITEM = 0x002D,
global.WM_VKEYTOITEM = 0x002E, global.WM_CHARTOITEM = 0x002F,
global.WM_SETFONT = 0x0030, global.WM_GETFONT = 0x0031,
global.WM_QUERYDRAGICON = 0x0037, global.WM_COMPAREITEM = 0x0039,
global.WM_GETOBJECT = 0x003D, global.WM_COMPACTING = 0x0041,
global.WM_WINDOWPOSCHANGING = 0x0046, global.WM_WINDOWPOSCHANGED = 0x0047,
global.WM_POWER = 0x0048, global.WM_COPYDATA = 0x004A,
global.WM_CANCELJOURNAL = 0x004B, global.WM_NOTIFY = 0x004E,
global.WM_CONTEXTMENU = 0x007B, global.WM_STYLECHANGING = 0x007C,
global.WM_STYLECHANGED = 0x007D, global.WM_DISPLAYCHANGE = 0x007E,
global.WM_GETICON = 0x007F, global.WM_SETICON = 0x0080,
global.WM_NCCREATE = 0x0081, global.WM_NCDESTROY = 0x0082,
global.WM_NCCALCSIZE = 0x0083, global.WM_NCHITTEST = 0x0084,
global.WM_NCPAINT = 0x0085, global.WM_NCACTIVATE = 0x0086,
global.WM_GETDLGCODE = 0x0087, global.WM_SYNCPAINT = 0x0088,
global.WM_NCMOUSEMOVE = 0x00A0, global.WM_KEYDOWN = 0x0100,
global.WM_KEYUP = 0x0101, global.WM_CHAR = 0x0102, global.WM_DEADCHAR = 0x0103,
global.WM_SYSKEYDOWN = 0x0104, global.WM_SYSKEYUP = 0x0105,
global.WM_SYSCHAR = 0x0106, global.WM_SYSDEADCHAR = 0x0107,
global.WM_INITDIALOG = 0x0110, global.WM_COMMAND = 0x0111,
global.WM_SYSCOMMAND = 0x0112, global.WM_TIMER = 0x0113,
global.WM_HSCROLL = 0x0114, global.WM_VSCROLL = 0x0115,
global.WM_INITMENU = 0x0116, global.WM_MENUSELECT = 0x011F,
global.WM_MENUCHAR = 0x0120, global.WM_ENTERIDLE = 0x0121,
global.WM_LBUTTONDOWN = 0x0201, global.WM_LBUTTONUP = 0x0202,
global.WM_LBUTTONDBLCLK = 0x0203, global.WM_RBUTTONDOWN = 0x0204,
global.WM_RBUTTONUP = 0x0205, global.WM_RBUTTONDBLCLK = 0x0206,
global.WM_MBUTTONDOWN = 0x0207, global.WM_MBUTTONUP = 0x0208,
global.WM_MBUTTONDBLCLK = 0x0209, global.WM_MOUSEWHEEL = 0x020A,
global.WM_MOUSEMOVE = 0x0200, global.WM_ENTERSIZEMOVE = 0x0231,
global.WM_EXITSIZEMOVE = 0x0232, global.WM_DROPFILES = 0x0233,
global.WM_USER = 0x0400,

// ---- DrawText ----
global.DT_TOP = 0x00000000, global.DT_LEFT = 0x00000000,
global.DT_CENTER = 0x00000001, global.DT_RIGHT = 0x00000002,
global.DT_VCENTER = 0x00000004, global.DT_BOTTOM = 0x00000008,
global.DT_WORDBREAK = 0x00000010, global.DT_SINGLELINE = 0x00000020,
global.DT_EXPANDTABS = 0x00000040, global.DT_TABSTOP = 0x00000080,
global.DT_NOCLIP = 0x00000100, global.DT_EXTERNALLEADING = 0x00000200,
global.DT_CALCRECT = 0x00000400, global.DT_NOPREFIX = 0x00000800,
global.DT_INTERNAL = 0x00001000, global.DT_EDITCONTROL = 0x00002000,
global.DT_PATH_ELLIPSIS = 0x00004000, global.DT_END_ELLIPSIS = 0x00008000,
global.DT_MODIFYSTRING = 0x00010000, global.DT_RTLREADING = 0x00020000,
global.DT_WORD_ELLIPSIS = 0x00040000,

// ---- Property Sheet Notification Codes (PSN_) ----
global.PSN_SETACTIVE = -2, global.PSN_KILLACTIVE = -3, global.PSN_APPLY = -4,
global.PSN_RESET = -5, global.PSN_QUERYCANCEL = -6, global.PSN_QUERYINITIALFOCUS = -7,
global.PSN_WIZNEXT = -8, global.PSN_WIZBACK = -9, global.PSN_WIZFINISH = -10,
global.PSN_HELP = -11, global.PSN_GETOBJECT = -14,
global.PSN_TRANSLATEACCELERATOR = -18;
)";

//---------------------------------------------------------------------------
// 把全局作用域的 Win32 常量镜像为 WIN32Dialog 类的静态成员
//
// 插件目前仅以 global.MB_* / WM_* 等全局常量形式导出 Win32 常量，但游戏脚本
// （含游戏自带的 win32dialog.tjs）常以 WIN32Dialog.MB_* 等**类成员**方式引用；
// 缺失时脚本会抛出 'Member "XXX" does not exist'。
//
// 注意：TJS 全局对象（tTJSGlobalStringMap）的 EnumMembers 无法枚举脚本动态添加
// 的成员，因此这里直接解析 Win32DialogPreScript 中的 "global.XXX" 常量名，
// 再从全局对象逐个取值写入 WIN32Dialog 类（PropSet + TJS_MEMBERENSURE）。
//---------------------------------------------------------------------------
static void MirrorWin32ConstantsToClass()
{
    iTJSDispatch2* global = TVPGetScriptDispatch();
    if (!global)
    {
        WIN32DIALOG_LOGI("mirror: no global dispatch");
        return;
    }

    iTJSDispatch2* cls = nullptr;
    tTJSVariant d;
    if (TJS_SUCCEEDED(global->PropGet(0, TJS_N("WIN32Dialog"), 0, &d, global)) &&
        d.Type() == tvtObject)
        cls = d.AsObjectNoAddRef();
    if (!cls)
    {
        WIN32DIALOG_LOGI("mirror: WIN32Dialog class not found");
        global->Release();
        return;
    }

    // 解析 Win32DialogPreScript 中的 global.XXX 常量名
    std::vector<ttstr> names;
    const tjs_char* s = Win32DialogPreScript;
    const tjs_char* p = s;
    while (*p)
    {
        // 查找 "global." 子串
        const tjs_char* g = p;
        while (*g && *g != TJS_N('g'))
            g++;
        if (!*g)
            break;
        if (TJS_strncmp(g, TJS_N("global."), 7) == 0)
        {
            const tjs_char* start = g + 7;
            const tjs_char* q = start;
            while (*q)
            {
                bool ok = (*q >= TJS_N('A') && *q <= TJS_N('Z')) ||
                          (*q >= TJS_N('0') && *q <= TJS_N('9')) ||
                          *q == TJS_N('_');
                if (!ok)
                    break;
                q++;
            }
            if (q > start)
                names.push_back(ttstr(start, (tjs_int)(q - start)));
            p = q;
        }
        else
        {
            p = g + 1;
        }
    }

    // 去重
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());

    tjs_int mirrored = 0;
    for (size_t i = 0; i < names.size(); i++)
    {
        tTJSVariant val;
        if (TJS_SUCCEEDED(global->PropGet(0, names[i].c_str(), NULL, &val, global)))
        {
            if (TJS_SUCCEEDED(cls->PropSet(TJS_MEMBERENSURE, names[i].c_str(), NULL, &val, cls)))
                mirrored++;
        }
    }
    WIN32DIALOG_LOGI("mirror: parsed %d names, mirrored %d constants to WIN32Dialog",
                     (int)names.size(), (int)mirrored);

    // 抽样验证：MB_YESNO 是否已可读
    {
        tTJSVariant chk;
        tjs_error er = cls->PropGet(0, TJS_N("MB_YESNO"), 0, &chk, cls);
        WIN32DIALOG_LOGI("mirror: WIN32Dialog.MB_YESNO PropGet=%d", (int)er);
    }

    global->Release();
}

//===========================================================================
// 注册前后回调
//===========================================================================
static void PreRegistCallback()
{
    // 预留：可在注册前执行必要初始化
}

static void PostRegistCallback()
{
    EnsureSharedObjects();

    // ---- 诊断：确认 WIN32Dialog 及其子类/成员在运行时是否可达（直接输出 logcat）----
    WIN32DIALOG_LOGI("PostRegist diagnostic start");
    iTJSDispatch2* global = TVPGetScriptDispatch();
    if (global)
    {
        tTJSVariant d;
        if (TJS_SUCCEEDED(global->PropGet(0, TJS_N("WIN32Dialog"), 0, &d, global)))
        {
            WIN32DIALOG_LOGI("global.WIN32Dialog exists, type=%d", (int)d.Type());
            if (d.Type() == tvtObject)
            {
                iTJSDispatch2* cls = d.AsObjectNoAddRef();
                static const tjs_char* members[] = {TJS_N("Header"), TJS_N("Items"),
                                                    TJS_N("Bitmap"), TJS_N("SolidBrush"),
                                                    TJS_N("DrawItem"), TJS_N("Notify"),
                                                    TJS_N("Blob"), TJS_N("itemMap"),
                                                    TJS_N("allBitmaps"), TJS_N("DefaultStyles"),
                                                    TJS_N("messageBox")};
                static const char* members_u8[] = {"Header",      "Items",     "Bitmap",
                                                   "SolidBrush",  "DrawItem",  "Notify",
                                                   "Blob",        "itemMap",   "allBitmaps",
                                                   "DefaultStyles", "messageBox"};
                for (int i = 0; i < 11; i++)
                {
                    tTJSVariant v;
                    tjs_error e = cls->PropGet(TJS_MEMBERMUSTEXIST, members[i], 0, &v, cls);
                    WIN32DIALOG_LOGI("WIN32Dialog.%s PropGet=%d type=%d", members_u8[i], (int)e,
                                     (int)v.Type());
                }
            }
        }
        else
        {
            WIN32DIALOG_LOGI("global.WIN32Dialog NOT FOUND");
        }
        global->Release();
    }
    else
    {
        WIN32DIALOG_LOGI("no global dispatch");
    }

    // 用脚本表达式直接验证（可区分插件原生类 vs 被脚本覆盖的类）
    {
        tTJSVariant r;
        TVPExecuteExpression(TJS_N("typeof WIN32Dialog"), &r);
        WIN32DIALOG_LOGI("expr typeof WIN32Dialog = %s",
                         ttstr(r.AsStringNoAddRef()).AsStdString().c_str());
        TVPExecuteExpression(TJS_N("typeof WIN32Dialog.Header"), &r);
        WIN32DIALOG_LOGI("expr typeof WIN32Dialog.Header = %s",
                         ttstr(r.AsStringNoAddRef()).AsStdString().c_str());
        TVPExecuteExpression(TJS_N("typeof WIN32Dialog.Items"), &r);
        WIN32DIALOG_LOGI("expr typeof WIN32Dialog.Items = %s",
                         ttstr(r.AsStringNoAddRef()).AsStdString().c_str());
        TVPExecuteExpression(TJS_N("typeof WIN32Dialog.messageBox"), &r);
        WIN32DIALOG_LOGI("expr typeof WIN32Dialog.messageBox = %s",
                         ttstr(r.AsStringNoAddRef()).AsStdString().c_str());
    }

    WIN32DIALOG_LOGI("PostRegist diagnostic end");

    TVPExecuteExpression(Win32DialogPreScript);

    // 把全局 Win32 常量镜像为 WIN32Dialog 类静态成员，
    // 兼容游戏脚本以 WIN32Dialog.MB_* / WM_* 等方式引用常量。
    MirrorWin32ConstantsToClass();
}

static void PreUnregistCallback()
{
    ReleaseSharedObjects();
}

NCB_PRE_REGIST_CALLBACK(PreRegistCallback);
NCB_POST_REGIST_CALLBACK(PostRegistCallback);
NCB_PRE_UNREGIST_CALLBACK(PreUnregistCallback);
