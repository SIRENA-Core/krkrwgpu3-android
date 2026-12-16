#pragma once

#include <vector>
#include <string>

/*
* Windows/View Operation
*/
void TVPSetWindowTitle(const char* title);
std::string TVPGetWindowTitle();
void TVPSetWindowFullscreen(bool isFullscreen);
void TVPGetWindowSize(int* w, int* h);
void TVPSetWindowSize(int w, int h);
int TVPDrawSceneOnce(int interval);
int TVPConvertKeyCodeToVKCode(int keyCode);

/*
* Render Operation
*/

class WindowTextureLoan;

struct TVPSprite
{
    TVPSprite() = default;
    TVPSprite(const TVPSprite&) = delete;
    TVPSprite& operator=(const TVPSprite&) = delete;
    union {
        uint64_t gpuTexture = 0;
        void* swTexture;
    } texture;
    int type = 0; // 0:窗口 1:modal 2:overlay
    int xPos = 0, yPos = 0;
    float scale = 1.0;
    int width = 0, height = 0;
    bool isVisible = false;
    // 纹理是否借用于外部（如 GPU 纹理别名）：借用的句柄不由 sprite 销毁
    WindowTextureLoan* loan = nullptr;
    ~TVPSprite();
};

// Single SDLThread binding. Either side may disappear first. The original
// window texture remains owned by the sprite throughout the loan.
class WindowTextureLoan
{
    TVPSprite* sprite = nullptr;
    uint64_t original = 0;
    int width = 0, height = 0;

public:
    WindowTextureLoan() = default;
    WindowTextureLoan(const WindowTextureLoan&) = delete;
    WindowTextureLoan& operator=(const WindowTextureLoan&) = delete;
    ~WindowTextureLoan() { Reset(); }

    void Reset()
    {
        if (!sprite)
            return;
        sprite->texture.gpuTexture = original;
        sprite->width = width;
        sprite->height = height;
        sprite->loan = nullptr;
        sprite = nullptr;
    }

    void Bind(TVPSprite& next, void* view, int w, int h)
    {
        Reset();
        if (next.loan)
            next.loan->Reset();
        if (!view)
            return;
        sprite = &next;
        original = next.texture.gpuTexture;
        width = next.width;
        height = next.height;
        next.loan = this;
        next.texture.swTexture = view;
        next.width = w;
        next.height = h;
        next.isVisible = true;
    }
};

inline TVPSprite::~TVPSprite()
{
    if (loan)
        loan->Reset();
}

// 获取所有渲染可用后端
std::vector<std::string> TVPListAllRenderBackend();
// 对于GPU渲染，需要加载GPU函数(后端自行处理，TVPSettings.renderer告知当前渲染后端)
// 对于软渲染，需要提供相应的处理函数
void TVPCreateTextureBackend(TVPSprite& sp);
void TVPUpdateTextureBackend(TVPSprite* sp,
                             uint8_t* buff,
                             int updateX,
                             int updateY,
                             int updateWidth,
                             int updateHeight,
                             int pitch);
void TVPDestroyTextureBackend(TVPSprite* sp);
void TVPRenderTextureBackend(TVPSprite* sp, int posX, int posY, int width, int height);
