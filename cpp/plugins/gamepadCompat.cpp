// gamepadCompat.cpp
// gamepad.dll 兼容层（Yuzusoft KAG 系作品在 Hxv4 startup / exgamepad.tjs 中
// 会执行 Plugins.link("gamepad.dll") 并按 GamepadPort / Gamepad 的原生接口枚举和
// 读取手柄状态）。Android 端第一版不接入真实手柄驱动，返回“无设备 / 全零状态”
// 的无操作桩，保证启动链、菜单 hook、定时刷新与按键状态查询不抛异常。
//
// 接口面来自随游戏分发的 Windows gamepad.dll 的导出成员：
//   GamepadPort: finalize / initialize / getController / count
//   Gamepad: update / name / type / keyState / 各摇杆、扳机、按钮计数与振动属性

#include "tjsCommHead.h"
#include "ncbind/ncbind.hpp"


namespace gamepad_compat
{
namespace
{
tjs_error noopCallback(tTJSVariant* result, tjs_int,
                                       tTJSVariant**, iTJSDispatch2*)
{
    if (result)
        result->Clear();
    return TJS_S_OK;
}
} // namespace

//---------------------------------------------------------------------------
// Gamepad：单个控制器状态对象。没有接入真实手柄时全部为零值。
//---------------------------------------------------------------------------
class GamepadCompat
{
public:
    GamepadCompat() = default;

    ttstr getName() const { return ttstr(TJS_N("")); }
    tjs_int getType() const { return 0; }
    tjs_int getZeroInt() const { return 0; }
    tjs_real getZeroReal() const { return 0.0; }

    tjs_real getLeftVibration() const { return 0.0; }
    void setLeftVibration(tjs_real) {}
    tjs_real getRightVibration() const { return 0.0; }
    void setRightVibration(tjs_real) {}
};

//---------------------------------------------------------------------------
// GamepadPort：手柄端口集合。没有设备时 count 恒为 0，getController 返回 void。
//---------------------------------------------------------------------------
class GamepadPortCompat
{
public:
    GamepadPortCompat() = default;

    tjs_int getCount() const { return 0; }
};
} // namespace gamepad_compat

using GamepadCompatClass = gamepad_compat::GamepadCompat;
using GamepadPortCompatClass = gamepad_compat::GamepadPortCompat;

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("gamepad.dll")

NCB_REGISTER_CLASS_DIFFER(Gamepad, GamepadCompatClass)
{
    NCB_CONSTRUCTOR(());
    NCB_METHOD_RAW_CALLBACK(update, &gamepad_compat::noopCallback, 0);
    NCB_PROPERTY_RO(name, getName);
    NCB_PROPERTY_RO(type, getType);
    NCB_PROPERTY_RO(keyState, getZeroInt);

    NCB_PROPERTY_RO(leftTrigger, getZeroReal);
    NCB_PROPERTY_RO(rightTrigger, getZeroReal);
    NCB_PROPERTY_RO(leftThumbStickX, getZeroReal);
    NCB_PROPERTY_RO(leftThumbStickY, getZeroReal);
    NCB_PROPERTY_RO(rightThumbStickX, getZeroReal);
    NCB_PROPERTY_RO(rightThumbStickY, getZeroReal);

    NCB_PROPERTY(leftVibration, getLeftVibration, setLeftVibration);
    NCB_PROPERTY(rightVibration, getRightVibration, setRightVibration);

    NCB_PROPERTY_RO(analogLeftUpCount, getZeroInt);
    NCB_PROPERTY_RO(analogLeftDownCount, getZeroInt);
    NCB_PROPERTY_RO(analogLeftLeftCount, getZeroInt);
    NCB_PROPERTY_RO(analogLeftRightCount, getZeroInt);
    NCB_PROPERTY_RO(analogRightUpCount, getZeroInt);
    NCB_PROPERTY_RO(analogRightDownCount, getZeroInt);
    NCB_PROPERTY_RO(analogRightLeftCount, getZeroInt);
    NCB_PROPERTY_RO(analogRightRightCount, getZeroInt);
    // 保留上游 Windows gamepad.dll 的原始属性拼写（degital*Count）
    NCB_PROPERTY_RO(degitalUpCount, getZeroInt);
    NCB_PROPERTY_RO(degitalDownCount, getZeroInt);
    NCB_PROPERTY_RO(degitalLeftCount, getZeroInt);
    NCB_PROPERTY_RO(degitalRightCount, getZeroInt);
    NCB_PROPERTY_RO(buttonStartCount, getZeroInt);
    NCB_PROPERTY_RO(buttonBackCount, getZeroInt);
    NCB_PROPERTY_RO(buttonLeftThumbCount, getZeroInt);
    NCB_PROPERTY_RO(buttonRightThumbCount, getZeroInt);
    NCB_PROPERTY_RO(buttonLeftShoulderCount, getZeroInt);
    NCB_PROPERTY_RO(buttonLeftTriggerCount, getZeroInt);
    NCB_PROPERTY_RO(buttonRightShoulderCount, getZeroInt);
    NCB_PROPERTY_RO(buttonRightTriggerCount, getZeroInt);
    NCB_PROPERTY_RO(buttonACount, getZeroInt);
    NCB_PROPERTY_RO(buttonBCount, getZeroInt);
    NCB_PROPERTY_RO(buttonXCount, getZeroInt);
    NCB_PROPERTY_RO(buttonYCount, getZeroInt);
}

NCB_REGISTER_CLASS_DIFFER(GamepadPort, GamepadPortCompatClass)
{
    NCB_CONSTRUCTOR(());
    NCB_METHOD_RAW_CALLBACK(finalize, &gamepad_compat::noopCallback, 0);
    NCB_METHOD_RAW_CALLBACK(initialize, &gamepad_compat::noopCallback, 0);
    NCB_METHOD_RAW_CALLBACK(getController, &gamepad_compat::noopCallback, 0);
    NCB_PROPERTY_RO(count, getCount);
}
