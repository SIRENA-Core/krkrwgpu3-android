#pragma once
#include <cstdint>
#include <vector>

#include "PlatformView.h"

//---------------------------------------------------------------------------
// Windows Compositor
//---------------------------------------------------------------------------
namespace krkrsdl3
{
// 
void fetchGLInfo();
TVPSprite* KRKR_Get_Current_Sprite();
// 贴图管理
void TVPJoinTexture(TVPSprite* sp);
void TVPDepartTexture(TVPSprite* sp);
// 渲染函数
void TVPRenderOnce(int winWidth, int winHeight);
// The SDL software presenter is driven by a high-frequency application loop.
// Keep presentation demand separate from that loop so an unchanged scene does
// not continuously clear, draw and present the same frame.
void TVPRequestPresent();
bool TVPConsumePresentRequest();
void TVPCreateTexture(TVPSprite& sp);
void TVPUpdateTexture(TVPSprite* sp,
                      uint8_t* buff,
                      int width,
                      int height,
                      int pitch,
                      int updateX = 0,
                      int updateY = 0,
                      int updateWidth = -1,
                      int updateHeight = -1);
bool TVPCopyTexture(TVPSprite* sp,
                    uintptr_t sourceTexture,
                    int sourceWidth,
                    int sourceHeight,
                    int updateX,
                    int updateY,
                    int updateWidth,
                    int updateHeight);
void TVPDestroyTexture(TVPSprite* sp);
void TVPClearAllTexture();
} // namespace krkrsdl3
