//---------------------------------------------------------------------------
// windowEx.dll - 移植版（Android/SDL3）
//
// 原版 windowEx.dll 会向原生 Window 类注入一批扩展成员（registerHotKey、
// 窗口控制、消息钩子等）。KAGEX 系统的 snapcapture.tjs 在 after-init 中
// 检查 `typeof kag.registerHotKey == "Object"`（onHotKeyPressed 由游戏
// 脚本在 createMyMenus 时自行赋值），缺失即抛出 "HOTKEYの登録ができません"。
// 本移植按需补充这些成员：
//   - Window.registerHotKey / unregisterHotKey : 全局热键注册桩。
//     Android 无全局热键概念，登记后返回成功（调用方不检查返回值，
//     只做 typeof 存在性检查；实际按键事件在移动端不会触发）。
//---------------------------------------------------------------------------
#include "ncbind/ncbind.hpp"

#define NCB_MODULE_NAME TJS_N("windowEx.dll")

static void InitPlugin_WINDOWEx()
{
    TVPExecuteScript(
        TJS_N("Window.registerExEvent = function(){this.exSystemMenu = void;};")
            TJS_N("Window.getNotificationNum = function() {return 0;};")
                TJS_N("Window.setMessageHook = function() { return 0; }; ")
                    TJS_N("Window.getClientRect = function() { return %['x' => this.left,'y' => "
                          "this.top,'w' => this.width,'h' => this.height]; };")
                        TJS_N("System.getDisplayMonitors = function() { return "
                              "[%['x'=>0,'y'=>'0','w'=>1280,'h'=>720]]; };")
                            TJS_N("System.getMonitorInfo = function() {") TJS_N(
                                "  var r = %['x' => 0, 'y' => 0, 'w' => 1280, 'h' => 720];")
                                TJS_N("  return %[ 'work' => r,'monitor' => r];") TJS_N("};") TJS_N(
                                    "with (Window) {") TJS_N("  .disableResize = function(){};")
                                    TJS_N("  .maximize = function(b){this.maximized = b;};")
                                        TJS_N("  .resetWindowIcon = function(){};") TJS_N("};")
        // ---- HOTKEY 支持（snapcapture.tjs 依赖，见文件头注释）----
        // 注意：不能注入 Window.onHotKeyPressed 默认桩！snapcapture 在
        // createMyMenus 时检查 `typeof kag.onHotKeyPressed == "undefined"`，
        // 已定义会被视为重复注册而抛 "HOTKEY処理が重複しています"；
        // handler 由游戏脚本在菜单创建时自行赋值。
        TJS_N("Window.registerHotKey = function(id, vk, mod) { return true; };")
            TJS_N("Window.unregisterHotKey = function(id) { return true; };"));
}

NCB_PRE_REGIST_CALLBACK(InitPlugin_WINDOWEx);