#include "ncbind/ncbind.hpp"
#include "emoteplayerclass.h"
#include "tjsArray.h"
#include "TVPStorage.h"
#include "Platform.h"

#include "tjsCommHead.h"
#include "tjsNativeLayer.h"

#ifdef _KRKRSDL3_ANDROID
#include <android/log.h>
#define EMOTE_LOG(fmt, ...) __android_log_print(ANDROID_LOG_INFO, "krkrsdl3-emote", fmt, ##__VA_ARGS__)
#else
#define EMOTE_LOG(fmt, ...) TVPConsoleLog(fmt, ##__VA_ARGS__)
#endif

namespace emoteplayer
{
iTJSDispatch2* ResourceManager::_kagWindow = nullptr;
static SeparateLayerAdaptor* _motionWorkLayer = nullptr;

static const emoterect* findShapeAreaRecursive(const emotemotionref* motion, const char* name)
{
    if (!motion) return nullptr;
    for (const auto& area : motion->shapeNodeAreas)
        if (std::strcmp(area.label.c_str(), name) == 0)
            return &area;
    for (const auto* sub : motion->_subMotionRefs)
        if (const auto* area = findShapeAreaRecursive(sub, name))
            return area;
    return nullptr;
}

static emotemotionref* findMotionRefRecursive(emotemotionref* motion, const char* name)
{
    if (!motion) return nullptr;
    for (auto* sub : motion->_subMotionRefs)
        if (std::strcmp(sub->label.c_str(), name) == 0)
            return sub;
    for (auto* sub : motion->_subMotionRefs)
        if (auto* found = findMotionRefRecursive(sub, name))
            return found;
    return nullptr;
}

ResourceManager::ResourceManager(iTJSDispatch2* kagWindow, tjs_int cacheSize)
{
    // window info
    tjs_int sWidth = 1280, sHeight = 720;
    if (kagWindow != nullptr)
    {
        tTJSVariant val;
        kagWindow->PropGet(0, TJS_N("width"), NULL, &val, kagWindow);
        sWidth = (tjs_int)val;
        kagWindow->PropGet(0, TJS_N("height"), NULL, &val, kagWindow);
        sHeight = (tjs_int)val;
        _kagWindow = kagWindow;
    }
    // 放这里来吧，省得init时啥也没有
    if (_motionWorkLayer == nullptr)
    {
        // kag.poolLayer作为父类
        tTJSVariant baseLayer;
        iTJSDispatch2* kag = kagWindow;
        EMOTE_LOG("ResourceManager ctor: kagWindow=%p poolLayer lookup start", (void*)kag);
        if (kag == nullptr)
        {
            EMOTE_LOG("create motionWorkLayer failed: kagWindow is NULL");
            return;
        }
        if (TJS_FAILED(kag->PropGet(0, TJS_N("poolLayer"), NULL, &baseLayer, kag)) ||
            baseLayer.Type() != tvtObject)
        {
            EMOTE_LOG("create motionWorkLayer failed: poolLayer PropGet failed or type=%d",
                      (int)baseLayer.Type());
            return;
        }
        // 创建motionWorkLayer实例
        _motionWorkLayer = new SeparateLayerAdaptor(baseLayer.AsObjectThisNoAddRef());
        EMOTE_LOG("motionWorkLayer created OK");
        // 置入全局变量
        tTJSVariant val = tTJSVariant(_motionWorkLayer);
        _motionWorkLayer->Release();
        iTJSDispatch2* global = TVPGetScriptDispatch();
        if (global)
        {
            global->PropSet(TJS_MEMBERENSURE, TJS_N("motionWorkLayer"), NULL, &val, global);
            global->Release();
        }
    }
}
ResourceManager::~ResourceManager()
{
    unloadAll();
}
tTJSVariant ResourceManager::load(tTJSString path)
{
    ttstr trimPath;
    if (path.StartsWith(TJS_N("lzfs://./")))
        trimPath = path.SubString(9, path.length() - 9);
    else
        trimPath = path;
    auto rst = cacheData.find(TVPGetPlacedPath(trimPath));
    if (rst != cacheData.end())
    {
        return rst->second->root();
    }
    emotefile* file = new emotefile();
    file->setSeed(_decryptkey);
    file->setFun(_decryptClo);
    file->load(trimPath);

    // motionKey是唯一可区分的表示符，我们用其作为标志
    cacheData.insert(std::pair<ttstr, emotefile*>(TVPGetPlacedPath(trimPath), file));
    return file->root();
}
void ResourceManager::unload(tTJSString path)
{
    ttstr trimPath;
    if (path.StartsWith(TJS_N("lzfs://./")))
        trimPath = path.SubString(9, path.length() - 9);
    else
        trimPath = path;
    auto it = cacheData.find(TVPGetPlacedPath(trimPath));
    if (it != cacheData.end())
    {
        if (it->second != nullptr)
            delete it->second;
        cacheData.erase(it);
    }
}
void ResourceManager::unloadAll()
{
    for (auto item : cacheData)
    {
        if (item.second != nullptr)
            delete item.second;
    }
    cacheData.clear();
}
void ResourceManager::clearCache()
{
    
}
emotefile* ResourceManager::GetPlayerByName(const tTJSString& name)
{
    auto it = cacheData.find(name);
    if (it != cacheData.end())
    {
        return it->second;
    }
    return nullptr;
}
void ResourceManager::setEmotePSBDecryptSeed(tjs_int decryptkey)
{
    _decryptkey = decryptkey;
}
void ResourceManager::setEmotePSBDecryptFunc(tTJSVariant funclosure)
{
    _decryptClo = funclosure.AsObjectClosure();
}

SeparateLayerAdaptor::SeparateLayerAdaptor(iTJSDispatch2* targetLayer)
{
    // 创建实例
    _this = new tTJSNI_Layer();
    tTJSVariant kag(ResourceManager::_kagWindow);
    tTJSVariant layer(targetLayer);
    tTJSVariant* params[] = {&kag, &layer};
    if (TJS_FAILED(_this->Construct(2, params, this)))
        TVPThrowExceptionMessage(TVPSpecifyLayer);
    // 获取父类实例
    tTJSNI_Layer* ths = NULL;
    if (targetLayer->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID,
                                           (iTJSNativeInstance**)&ths) < 0 ||
        ths == NULL)
        TVPThrowExceptionMessage(TVPSpecifyLayer);
    // 设置参数
    _this->SetSize(ths->GetWidth(), ths->GetHeight());
    _this->SetImageSize(ths->GetWidth(), ths->GetHeight());
    _this->SetVisible(true);
    _this->SetType(ltAlpha);
    _this->SetHitType(htProvince);
}
SeparateLayerAdaptor::~SeparateLayerAdaptor()
{
    clear();
}
void SeparateLayerAdaptor::assign(iTJSDispatch2* anotherAdaptor)
{
    // TODO
}
void SeparateLayerAdaptor::clear()
{
    releaseRenderTargets();
    if (_this != nullptr)
    {
        _this->Invalidate();
        delete _this;
        _this = nullptr;
    }
}
void SeparateLayerAdaptor::releaseRenderTargets()
{
    krkrsdl3::iTVPRenderBackend* renderer = krkrsdl3::TVPGetRenderBackend();
    if (renderer)
    {
        if (target)
        {
            renderer->DestroyTarget(target);
            target = nullptr;
        }
        if (maskTarget)
        {
            renderer->DestroyTarget(maskTarget);
            maskTarget = nullptr;
        }
    }
    _width = 0;
    _height = 0;
}
tjs_int SeparateLayerAdaptor::get_absolute()
{
    if (_this != nullptr)
    {
        return _this->GetAbsoluteOrderIndex();
    }
    return 0;
}
void SeparateLayerAdaptor::set_absolute(tjs_int v)
{
    if (_this != nullptr)
    {
        _this->SetAbsoluteOrderIndex(v);
    }
}
bool SeparateLayerAdaptor::get_isPrimary()
{
    if (_this != nullptr)
    {
        return _this->IsPrimary();
    }
    return false;
}
void SeparateLayerAdaptor::set_isPrimary(bool v)
{
    //
}
tTJSVariant SeparateLayerAdaptor::get_parent()
{
    if (_this != nullptr)
    {
        return _this->GetParent();
    }
    return tTJSVariant();
}
void SeparateLayerAdaptor::set_parent(tTJSVariant v)
{
    //
}
void SeparateLayerAdaptor::checkDrawArea(tjs_int width, tjs_int height)
{
    if (target == nullptr || _width != width || _height != height)
    {
        krkrsdl3::iTVPRenderBackend* renderer = krkrsdl3::TVPGetRenderBackend();
        if (!renderer)
            return;
        if (target)
        {
            renderer->DestroyTarget(target);
            target = nullptr;
        }
        if (maskTarget)
        {
            renderer->DestroyTarget(maskTarget);
            maskTarget = nullptr;
        }
        _width = width;
        _height = height;
        target = renderer->CreateTarget(width, height);
        maskTarget = renderer->CreateTarget(width, height);
    }
}

D3DAdaptor::D3DAdaptor(
    iTJSDispatch2* winRef, tjs_int width, tjs_int height, tjs_int orgX, tjs_int orgY)
{
    (void)winRef;
    krkrsdl3::iTVPRenderBackend* renderer = krkrsdl3::TVPGetRenderBackend();
    if (renderer)
    {
        _target = renderer->CreateTarget(width, height);
        _maskTarget = renderer->CreateTarget(width, height);
        _width = width;
        _height = height;
        _orgX = orgX;
        _orgY = orgY;
    }
}
D3DAdaptor::~D3DAdaptor()
{
    krkrsdl3::iTVPRenderBackend* renderer = krkrsdl3::TVPGetRenderBackend();
    if (renderer)
    {
        if (_target)
        {
            renderer->DestroyTarget(_target);
            _target = nullptr;
        }
        if (_maskTarget)
        {
            renderer->DestroyTarget(_maskTarget);
            _maskTarget = nullptr;
        }
    }
}
void D3DAdaptor::setClearColor(tjs_uint32 color)
{
    _clearColor = color;
}
void D3DAdaptor::removeAllTextures()
{
    krkrsdl3::iTVPRenderBackend* renderer = krkrsdl3::TVPGetRenderBackend();
    if (!renderer)
        return;
    if (_target)
        renderer->DestroyTarget(_target);
    if (_maskTarget)
        renderer->DestroyTarget(_maskTarget);
    _target = renderer->CreateTarget(_width, _height);
    _maskTarget = renderer->CreateTarget(_width, _height);
}
void D3DAdaptor::captureCanvas(iTJSDispatch2* targetLayer)
{
    tTJSNI_BaseLayer* ths = nullptr;
    if (!targetLayer ||
        targetLayer->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID,
                                           (iTJSNativeInstance**)&ths) < 0 ||
        !ths)
        return;
    krkrsdl3::iTVPRenderBackend* renderer = krkrsdl3::TVPGetRenderBackend();
    if (!renderer || !_target)
        return;
    int pitch = 0;
    uint8_t* pixels = renderer->LockTarget(_target, pitch);
    tjs_uint8* buffer = (tjs_uint8*)ths->GetMainImagePixelBufferForWrite();
    if (buffer && pixels)
    {
        const tjs_int copyWidth = std::min(_width, (tjs_int)ths->GetWidth());
        const tjs_int copyHeight = std::min(_height, (tjs_int)ths->GetHeight());
        const size_t rowBytes = (size_t)copyWidth * 4;
        const size_t destPitch = (size_t)ths->GetWidth() * 4;
        for (tjs_int y = 0; y < copyHeight; ++y)
            std::memcpy(buffer + (size_t)y * destPitch, pixels + (size_t)y * pitch, rowBytes);
    }
    renderer->UnlockTarget(_target);
    ths->Update();
}
void D3DAdaptor::unloadUnusedTextures()
{
    // 做一下清屏操作
    // D3D自己清理
    krkrsdl3::iTVPRenderBackend* renderer = krkrsdl3::TVPGetRenderBackend();
    if (renderer)
    {
        renderer->SetTarget(_target);
        renderer->ClearTarget(true);
    }
}
bool D3DAdaptor::get_clearEnabled()
{
    return _clearEnabled;
}
void D3DAdaptor::set_clearEnabled(bool enabled)
{
    _clearEnabled = enabled;
}

// Getters retain the player and resolve their path against the last draw. Holding a raw
// sub-motion pointer here is unsafe because the tree is rebuilt for each rendered frame.
static tTJSVariant makeLayerGetter(EmotePlayer* player, emotemotionref* motion, const char* name);
class TmpMotionObj : public tTJSNativeClass
{
public:
    TmpMotionObj(EmotePlayer* player, emotemotionref* motion, const char* shape = nullptr)
        : tTJSNativeClass(TJS_N("MotionObj")), _player(player), _isShape(shape != nullptr),
          _shape(shape ? shape : "")
    {
        _player->AddRef();
        for (auto* ref = motion; ref && ref->parent; ref = ref->parent->refMtn)
            _path.insert(_path.begin(), ref->label.c_str());
    }
    ~TmpMotionObj() { _player->Release(); }

    tjs_error FuncCall(tjs_uint32 flag, const tjs_char* membername, tjs_uint32* hint,
                       tTJSVariant* result, tjs_int numparams, tTJSVariant** param,
                       iTJSDispatch2* objthis) override
    {
        if (!membername) return TJS_E_MEMBERNOTFOUND;
        auto frame = _player->getHitFrame();
        auto* motion = frame.motion.get();
        for (const auto& name : _path)
        {
            emotemotionref* next = nullptr;
            if (motion)
                for (auto* sub : motion->_subMotionRefs)
                    if (std::strcmp(sub->label.c_str(), name.c_str()) == 0)
                    {
                        next = sub;
                        break;
                    }
            motion = next;
        }
        if (std::strcmp(membername, "contains") == 0 || std::strcmp(membername, "hitTest") == 0)
        {
            frame.motion = std::shared_ptr<emotemotionref>(frame.motion, motion);
            return dispatchEmoteHitTest(result, numparams, param,
                [&](const char* label, tjs_real x, tjs_real y)
                {
                    const bool local = label && std::strcmp(membername, "contains") == 0;
                    return frame.contains(_isShape ? _shape.c_str() : label, x, y, local);
                });
        }
        if (std::strcmp(membername, "getLayerGetter") == 0)
        {
            if (numparams < 1) return TJS_E_BADPARAMCOUNT;
            if (result) *result = makeLayerGetter(_player, motion, tTJSString(*param[0]).c_str());
            return TJS_S_OK;
        }
        if (std::strcmp(membername, "getLayerMotion") == 0)
        {
            if (numparams < 1) return TJS_E_BADPARAMCOUNT;
            auto* sub = findMotionRefRecursive(motion, tTJSString(*param[0]).c_str());
            if (result)
            {
                result->Clear();
                if (sub)
                {
                    auto* getter = new TmpMotionObj(_player, sub);
                    *result = tTJSVariant(getter);
                    getter->Release();
                }
            }
            return TJS_S_OK;
        }
        if (std::strcmp(membername, "setVariable") == 0)
        {
            if (numparams < 2) return TJS_E_BADPARAMCOUNT;
            _player->setVariable(tTJSString(*param[0]), (tjs_real)*param[1]);
            return TJS_S_OK;
        }
        return TJS_E_MEMBERNOTFOUND;
    }

protected:
    tTJSNativeInstance* CreateNativeInstance() override { return nullptr; }

private:
    EmotePlayer* _player;
    std::vector<std::string> _path;
    bool _isShape;
    std::string _shape;
};

static tTJSVariant makeLayerGetter(EmotePlayer* player, emotemotionref* motion, const char* name)
{
    auto* dict = TJSCreateDictionaryObject();
    if (auto* sub = findMotionRefRecursive(motion, name))
    {
        auto* getter = new TmpMotionObj(player, sub);
        tTJSVariant value(getter);
        dict->PropSet(TJS_MEMBERENSURE, TJS_N("motion"), nullptr, &value, dict);
        dict->PropSet(TJS_MEMBERENSURE, TJS_N("shape"), nullptr, &value, dict);
        getter->Release();
    }
    else
    {
        if (const auto* area = findShapeAreaRecursive(motion, name))
        {
            auto* getter = new TmpMotionObj(player, motion, name);
            tTJSVariant l(area->left), t(area->top), w(area->width), h(area->height), st(area->shapeType);
            getter->PropSet(TJS_MEMBERENSURE, TJS_N("l"), nullptr, &l, getter);
            getter->PropSet(TJS_MEMBERENSURE, TJS_N("t"), nullptr, &t, getter);
            getter->PropSet(TJS_MEMBERENSURE, TJS_N("w"), nullptr, &w, getter);
            getter->PropSet(TJS_MEMBERENSURE, TJS_N("h"), nullptr, &h, getter);
            getter->PropSet(TJS_MEMBERENSURE, TJS_N("shapeType"), nullptr, &st, getter);
            tTJSVariant value(getter);
            dict->PropSet(TJS_MEMBERENSURE, TJS_N("shape"), nullptr, &value, dict);
            getter->Release();
        }
    }
    tTJSVariant result(dict);
    dict->Release();
    return result;
}

#define setprop_t(d, p, ty) \
    { \
        tTJSVariant v(ty(p)); \
        d->PropSet(TJS_MEMBERENSURE, TJS_N(#p), nullptr, &v, d); \
    }
#define setprop(d, p) setprop_t(d, p, )
#define getprop_t(d, p, ty) \
    { \
        tTJSVariant v; \
        if (TJS_SUCCEEDED(d->PropGet(0, TJS_N(#p), nullptr, &v, d)) && v.Type() != tvtVoid) \
        { \
            p = ty(v); \
        } \
    }
#define getprop(d, p) getprop_t(d, p, )
EmotePlayer::~EmotePlayer()
{
    krkrsdl3::iTVPRenderBackend* renderer = krkrsdl3::TVPGetRenderBackend();
    if (renderer)
    {
        if (_target)
        {
            renderer->DestroyTarget(_target);
            _target = nullptr;
        }
        if (_maskTarget)
        {
            renderer->DestroyTarget(_maskTarget);
            _maskTarget = nullptr;
        }
    }
    if (_drawTarget)
    {
        _drawTarget->Release();
        _drawTarget = nullptr;
    }
}
int32_t EmotePlayer::get_loopTime()
{
    if (emtEngine._mainfile != nullptr && emtEngine._mainfile->_objects.size() > 0 &&
        emtEngine._mainfile->_objects.begin()->second->motion.size() > 0)
    {
        return emtEngine._mainfile->_objects.begin()->second->motion.begin()->second->loopTime;
    }
    return 0;
}
tTJSVariant EmotePlayer::get_variableKeys()
{
    iTJSDispatch2* array = TJSCreateArrayObject();
    if (emtEngine._mainfile != nullptr)
    {
        std::set<std::string> varList;
        for (auto varItm : emtEngine._mainfile->_metadata->_varList)
        {
            tTJSVariant tmp(varItm.first);
            tTJSVariant* args[] = {&tmp};
            static tjs_uint addHint = 0;
            array->FuncCall(0, TJS_N("add"), &addHint, nullptr, 1, args, array);
        }
    }
    tTJSVariant result(array, array);
    array->Release();
    return result;
}
tTJSVariant EmotePlayer::serialize()
{
    auto dict = TJSCreateDictionaryObject();

    setprop(dict, currCoordx);
    setprop(dict, currCoordy);
    setprop(dict, currCoordz);
    setprop(dict, currAngle);
    setprop(dict, currZx);
    setprop(dict, currZy);

    auto res = tTJSVariant(dict, dict);
    dict->Release();
    return res;
}
void EmotePlayer::unserialize(tTJSVariant data)
{
    auto dict = data.AsObjectNoAddRef();
    if (!dict)
    {
        return;
    }

    getprop_t(dict, currCoordx, static_cast<tjs_real>);
    getprop_t(dict, currCoordy, static_cast<tjs_real>);
    getprop_t(dict, currCoordz, static_cast<tjs_real>);
    getprop_t(dict, currAngle, static_cast<tjs_real>);
    getprop_t(dict, currZx, static_cast<tjs_real>);
    getprop_t(dict, currZy, static_cast<tjs_real>);
}
void EmotePlayer::play(tTJSString name, int flag)
{
    // stop() is a playback state, not a permanent lifetime state.  Several games reuse the
    // same Player for consecutive splash/CG motions; leaving this latched makes every later
    // progress() a no-op and produces a timed black screen until the script moves on.
    _isStop = false;
    EMOTE_LOG("play name=%s flag=%d _isStop=false _playing=%d cacheSize=%d",
              name.AsStdString().c_str(), flag, (int)_playing, (int)_resourceManager->cacheData.size());

    if (emtEngine._mainfile != nullptr && !isMotion) // motionKey的启动模式
    {
        // motion
        auto it = emtEngine._mainfile->_objects.find(emtEngine._mainfile->_metadata->chara.c_str());
        if (it != emtEngine._mainfile->_objects.end())
        {
            auto it1 = it->second->motion.find(emtEngine._mainfile->_metadata->motion.c_str());
            if (it1 != it->second->motion.end())
            {
                emtEngine._mainmotion = it1->second;
            }
        }
        // start
        clockPassed = 0.0;
        _motion = name;
        _playing = true;
        _allplaying = true;
        isSelfClear = true;
    }
    else if (_resourceManager->cacheData.size() > 0 && isMotion) // chara+motion启动方案
    {
        _motion = name;
        emtEngine._mainmotion = nullptr;
        // motion
        for (auto tmpFile : _resourceManager->cacheData)
        {
            auto it = tmpFile.second->_objects.find(_chara.AsStdString().c_str());
            if (it != tmpFile.second->_objects.end())
            {
                auto it1 = it->second->motion.find(_motion.AsStdString().c_str());
                if (it1 != it->second->motion.end())
                {
                    emtEngine._mainmotion = it1->second;
                }
            }
            if (emtEngine._mainmotion)
            {
                emtEngine._mainfile = tmpFile.second;
                break;
            }
                
        }
        // start
        clockPassed = 0.0;
        _playing = true;
        _allplaying = true;
        isSelfClear = true;
    }
    else // 群体启动模式，即对manager的所有file进行拼好件(其会存在互相索引的情况，结构可能得改改了)
    {
        emtEngine._mainfile = nullptr;
        emtEngine._mainmotion = nullptr;
        for (auto itm : _resourceManager->cacheData)
        {
            // 查询
            auto it = itm.second->_objects.find(itm.second->_metadata->chara.c_str());
            if (it != itm.second->_objects.end())
            {
                auto it1 = it->second->motion.find(itm.second->_metadata->motion.c_str());
                if (it1 != it->second->motion.end())
                {
                    emtEngine._mainfile = itm.second;
                    emtEngine._mainmotion = it1->second;
                    break;
                }
            }
        }
        // 对剩下文件进行相互并连(通过引擎管理附属文件)
        for (auto itm : _resourceManager->cacheData)
        {
            if (itm.second != emtEngine._mainfile)
                emtEngine.addEmoteFile(itm.second);
        }
        // start
        clockPassed = 0.0;
        _motion = name;
        _playing = true;
        _allplaying = true;
        isSelfClear = false;
    }
}
void EmotePlayer::initPhysics(tTJSVariant metadata)
{
    TVPConsoleLog("EmotePlayer::initPhysics TODO");
}
void EmotePlayer::clear(iTJSDispatch2* layer, tjs_uint32 neutralColor)
{
    auto* self = ncbInstanceAdaptor<SeparateLayerAdaptor>::GetNativeInstance(layer);
    tTJSNI_BaseLayer* ths = NULL;
    if (self != nullptr)
    {
        ths = self->GetLayer();
    }
    else
    {
        if (layer->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID,
                                         (iTJSNativeInstance**)&ths) < 0)
            return;
        withoutAdaptor = true;
    }
    if (ths == NULL)
        return;

    krkrsdl3::iTVPRenderBackend* renderer = krkrsdl3::TVPGetRenderBackend();
    if (renderer)
    {
        void* target = withoutAdaptor ? _target : (self ? self->target : nullptr);
        if (target)
        {
            renderer->SetTarget(target);
            renderer->ClearTarget(true);
            _hitFrame = {};
        }
    }
}
void EmotePlayer::progress(tjs_real mstime)
{
    if (_isStop)
    {
        static bool warned = false;
        if (!warned)
        {
            EMOTE_LOG("progress SKIP(_isStop=true) mstime=%.1f", mstime);
            warned = true;
        }
        return;
    }
    if (emtEngine._mainfile != nullptr && emtEngine._mainmotion != nullptr && clockPassed > -1.0 &&
        _limitArea.width != _limitArea.originX && _limitArea.height != _limitArea.originY)
    {
        if (_playing)
            clockPassed += mstime / speedRatio;
        // condition
        if (emtEngine._mainfile->_metadata->_varList.size() > 0)
        {
            // 更新控制参数(通过引擎调用)
            emtEngine.updateEyeControl(clockPassed, true);
            emtEngine.updateTimelineControl(clockPassed, true);
        }
        // 是否结束 —— 结束判定与 variableList 参数控制无关：
        // 若仅在 varList 为空分支判定，带眨眼/口型/时间线控制的立绘
        // 会 animating 永真，游戏等待动画结束的对话流程将永久挂起（修复猫娘乐园2出现emote立绘时无法进行任何操作）
        if (!isMotion && clockPassed > emtEngine._mainmotion->lastTime)
        {
            _playing = false;
        }
        // 对于motion限制最后时间并结束
        // 参考ref逻辑: syncTime优先, 其次是selfSyncTime, 最后用lastTime作为兜底
        if (isMotion && emtEngine._mainmotion->loopTime < 0)
        {
            tjs_real endTime = emtEngine._mainmotion->syncTime;
            if (endTime <= 0.0) endTime = emtEngine._mainmotion->selfSyncTime;
            if (endTime <= 0.0) endTime = emtEngine._mainmotion->lastTime;
            if (clockPassed > endTime)
            {
                clockPassed = endTime;
                _playing = false;
            }
        }
        // ping-pong触发更新draw，位置暂时选这里，让它频繁点
        if (_pipoVal == 0)
            _pipoVal = 1;
        else
            _pipoVal = 0;
    }
}
void EmotePlayer::prepareFrame()
{
    updateTransMat();
    std::vector<emoteRender> methods{_renderMethod};
    if (emtEngine._mainfile->isMirror)
        methods.front().attachMat = glm::scale(methods.front().attachMat, glm::vec3(-1, 1, 1));
    const float tick = emtEngine._mainfile->_metadata->_varList.empty() ? clockPassed : 0;
    emtEngine.progress(tick, methods, _limitArea);
    _hitFrame.motion = emtEngine._mainMotionRef;
    _hitFrame.inputToClip = _renderMethod.attachMat;
    _hitFrame.width = _limitArea.viewW > 0 ? _limitArea.viewW : _limitArea.width;
    _hitFrame.height = _limitArea.viewH > 0 ? _limitArea.viewH : _limitArea.height;
}

void EmotePlayer::draw(iTJSDispatch2* objthis)
{
    // 记录绘制目标（stop 时用于强制渲染最后一帧，防止快速跳过 logo 后黑屏）
    if (_drawTarget != objthis)
    {
        if (_drawTarget)
            _drawTarget->Release();
        _drawTarget = objthis;
        if (_drawTarget)
            _drawTarget->AddRef();
    }
    withD3DAdaptor = withoutAdaptor = false;
    _targetTrans = glm::mat4(1.0f);
    _limitArea.viewW = _limitArea.viewH = 0;
    auto* self = ncbInstanceAdaptor<SeparateLayerAdaptor>::GetNativeInstance(objthis);
    tTJSNI_BaseLayer* ths = NULL;
    D3DAdaptor* d3dAdaptor = nullptr;
    withD3DAdaptor = false;
    withoutAdaptor = false;
    if (self != nullptr)
    {
        ths = self->GetLayer();
        if (ths == NULL)
        {
            EMOTE_LOG("draw EARLY-RETURN: layer adaptor GetLayer()==NULL target=%p", (void*)objthis);
            return;
        }
    }
    if (ths == NULL)
    {
        d3dAdaptor = ncbInstanceAdaptor<D3DAdaptor>::GetNativeInstance(objthis);
        withD3DAdaptor = d3dAdaptor != nullptr;
    }
    if (!d3dAdaptor && ths == NULL)
    {
        if (objthis->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID,
                                           (iTJSNativeInstance**)&ths) < 0)
        {
            EMOTE_LOG("draw EARLY-RETURN: NativeInstanceSupport fail target=%p", (void*)objthis);
            return;
        }
        withoutAdaptor = true;
    }

    static void* lastMainfile = nullptr;
    static void* lastMainmotion = nullptr;
    static int lastPlaying = -1;
    static int lastIsStop = -1;
    static int lastW = -1, lastH = -1;
    krkrsdl3::iTVPRenderBackend* renderer = krkrsdl3::TVPGetRenderBackend();
    const char* rendererName = renderer ? renderer->GetName() : "none";
    if (lastMainfile != (void*)emtEngine._mainfile || lastMainmotion != (void*)emtEngine._mainmotion ||
        lastPlaying != (int)_playing || lastIsStop != (int)_isStop || lastW != _width || lastH != _height)
    {
        EMOTE_LOG("draw renderer=%s mainfile=%p mainmotion=%p _isStop=%d _playing=%d w=%d h=%d withoutAdaptor=%d withD3DAdaptor=%d",
                  rendererName, (void*)emtEngine._mainfile, (void*)emtEngine._mainmotion,
                  (int)_isStop, (int)_playing, _width, _height, (int)withoutAdaptor,
                  (int)withD3DAdaptor);
        lastMainfile = (void*)emtEngine._mainfile;
        lastMainmotion = (void*)emtEngine._mainmotion;
        lastPlaying = (int)_playing;
        lastIsStop = (int)_isStop;
        lastW = _width;
        lastH = _height;
    }

    if (emtEngine._mainfile != nullptr && emtEngine._mainmotion != nullptr)
    {
        if (withoutAdaptor && renderer)
            krkrsdl3::TVPMarkEmoteLayer();
        // 渲染统一走 core/render 的 2D 渲染抽象（GL/软渲染选择在 core 内部完成）
        krkrsdl3::iTVPRenderBackend* renderer = krkrsdl3::TVPGetRenderBackend();
        if (!renderer)
            return;

        void* target = nullptr;
        void* maskTarget = nullptr;
        if (withD3DAdaptor)
        {
            target = d3dAdaptor->_target;
            maskTarget = d3dAdaptor->_maskTarget;
            _limitArea.width = d3dAdaptor->_width;
            _limitArea.height = d3dAdaptor->_height;
            // TODO 关于位置的锚定，后续再研究研究，如何进行全面的统一
            _limitArea.originX = d3dAdaptor->_orgX - d3dAdaptor->_width / 2;
            _limitArea.originY = d3dAdaptor->_orgY - d3dAdaptor->_height / 2;
            _width = d3dAdaptor->_width;
            _height = d3dAdaptor->_height;
            if (emtEngine._mainfile != nullptr)
            {
                _limitArea.zMax = emtEngine.getZMax() * 2;
            }
            if (_limitArea.zMax < 30.0f)
                _limitArea.zMax = 30.0f;
            updateTransMat();
        }
        else
        {
            ResetDrawArea(ths->GetWidth(), ths->GetHeight());
            if (withoutAdaptor)
            {
                target = _target;
                maskTarget = _maskTarget;
            }
            else
            {
                self->checkDrawArea(ths->GetWidth(), ths->GetHeight());
                target = self->target;
                maskTarget = self->maskTarget;
            }
        }
        if (!target || !maskTarget)
            return;

        if (!emtEngine.hasRenderState())
        {
            std::vector<emoteRender> initialRender(1, _renderMethod);
            emtEngine.progress(std::max<tjs_real>(clockPassed, 0.0), initialRender, _limitArea);
        }
        if (!withD3DAdaptor)
        {
            renderer->SetTarget(target);
            renderer->ClearTarget(isSelfClear);
        }
        if (!target) return;
        prepareFrame();
        emtEngine.draw(renderer, target, _limitArea, maskTarget);

        if (!withD3DAdaptor)
        {
            int pitch = 0;
            uint8_t* pixels = renderer->LockTarget(target, pitch);
            tjs_uint8* buff = (tjs_uint8*)ths->GetMainImagePixelBufferForWrite();
            if (buff && pixels)
                std::memcpy(buff, pixels, (size_t)_width * _height * 4);
            renderer->UnlockTarget(target);
            ths->Update();
        }
    }
}

// GPU 直通绘制：直接绘制到给定后端离屏目标（不回读、不经引擎 Layer）
void EmotePlayer::drawToTarget(krkrsdl3::iTVPRenderBackend* renderer,
                               void* target,
                               void* maskTarget,
                               bool selfClear,
                               tjs_int width,
                               tjs_int height,
                               tjs_int originX,
                               tjs_int originY,
                               tjs_int viewW,
                               tjs_int viewH,
                               const glm::mat4& transform)
{
    if (emtEngine._mainfile == nullptr || emtEngine._mainmotion == nullptr)
        return;
    if (!renderer || !target)
        return;
    if (width <= 0 || height <= 0) return;
    _width = width;
    _height = height;
    _limitArea = {(float)originX, (float)originY, (float)width, (float)height,
                  std::max(30.0f, emtEngine.getZMax() * 2), (float)viewW, (float)viewH};
    _targetTrans = transform;
    prepareFrame();
    renderer->SetTarget(target);
    renderer->ClearTarget(selfClear);
    emtEngine.draw(renderer, target, _limitArea, maskTarget);
}
void EmotePlayer::assign(iTJSDispatch2* anotherAdaptor)
{
    TVPConsoleLog("EmotePlayer::assign TODO");
}
void EmotePlayer::setCoord(tjs_real x, tjs_real y)
{
    currCoordx = x;
    currCoordy = y;
    updateTransMat();
}
void EmotePlayer::setScale(tjs_real scale)
{
    currZx = scale;
    currZy = scale;
    updateTransMat();
}
void EmotePlayer::setRotate(tjs_real rotate)
{
    currAngle = rotate;
    updateTransMat();
}
void EmotePlayer::setColor(tjs_uint32 color)
{
    TVPConsoleLog("EmotePlayer::setColor TODO");
}
void EmotePlayer::setVariable(tTJSString name, tjs_real value)
{
    if (emtEngine._mainfile != nullptr)
    {
        std::string tmpName = name.AsStdString();
        tmpName.append(1, '\0'); // 终有一天，我会把这sb字符串给优化掉
        emtEngine.setVariable(tmpName, value); // 管你有没有，设了再说
    }
}
tjs_real EmotePlayer::getVariable(tTJSString name)
{
    if (emtEngine._mainfile != nullptr)
    {
        std::string tmpName = name.AsStdString();
        tmpName.append(1, '\0'); // 终有一天，我会把这sb字符串给优化掉
        return emtEngine.getVariable(tmpName);
    }
    return 0.0;
}
void EmotePlayer::setOuterForce(tTJSString name, tjs_real ofx, tjs_real ofy)
{
    TVPConsoleLog("EmotePlayer::setOuterForce TODO");
}
void EmotePlayer::setDrawAffineTranslateMatrix(
    tjs_real a, tjs_real b, tjs_real c, tjs_real d, tjs_int tx, tjs_int ty)
{
    if (emtEngine._mainfile != nullptr)
    {
        _affineTrans = glm::mat4(a, -c, 0.0f, 0.0f, -b, d, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, tx,
                                 ty, 0.0f, 1.0f);
        updateTransMat();
    }
}
void EmotePlayer::setCameraOffset(tjs_int w, tjs_int h)
{
    currCamX = w;
    currCamY = h;
}
void EmotePlayer::startWind(
    tjs_real start, tjs_real goal, tjs_real speed, tjs_real powMin, tjs_real powMax)
{
    TVPConsoleLog("EmotePlayer::startWind TODO");
}
void EmotePlayer::stopWind()
{
    TVPConsoleLog("EmotePlayer::stopWind TODO");
}
tjs_error EmotePlayer::cb_contains(
    tTJSVariant* result, tjs_int numparams, tTJSVariant** param, EmotePlayer* objthis)
{
    if (!objthis) return TJS_E_FAIL;
    return dispatchEmoteHitTest(result, numparams, param,
        [&](const char* label, tjs_real x, tjs_real y)
        { return objthis->_hitFrame.contains(label, x, y, label != nullptr); });
}
tjs_error EmotePlayer::cb_hitTest(
    tTJSVariant* result, tjs_int numparams, tTJSVariant** param, EmotePlayer* objthis)
{
    if (!objthis) return TJS_E_FAIL;
    return dispatchEmoteHitTest(result, numparams, param,
        [&](const char* label, tjs_real x, tjs_real y)
        { return objthis->_hitFrame.contains(label, x, y); });
}
void EmotePlayer::skip()
{
    EMOTE_LOG("skip called (TODO stub)");
    TVPConsoleLog("EmotePlayer::skip TODO");
}
void EmotePlayer::skipToSync()
{
    EMOTE_LOG("skipToSync: old clockPassed=%.1f -> %s", clockPassed,
              emtEngine._mainfile != nullptr ? "has mainfile" : "NO mainfile");
    if (emtEngine._mainmotion != nullptr)
    {
        clockPassed = emtEngine._mainfile->getSyncTime();
    }
}
void EmotePlayer::pass()
{
    TVPConsoleLog("EmotePlayer::pass TODO");
}
void EmotePlayer::stop()
{
    EMOTE_LOG("stop: _isStop false->true, _playing=%d, clockPassed=%.1f, mainfile=%p mainmotion=%p",
              (int)_playing, clockPassed, (void*)emtEngine._mainfile, (void*)emtEngine._mainmotion);
    bool wasPlaying = _playing;
    _isStop = true;
    _playing = false;
    _allplaying = false;
    // 快速跳过（如点击跳过 logo/title 动画）时，脚本层在 stop() 前已调用
    // skipToSync() + progress(0) 构建出 sync 帧状态，但 workMotion 的首帧
    // progress/update/onPaint/draw 尚未执行 → 图层从未渲染 → 黑屏。
    // 这里强制用已保存的绘制目标渲染一次 sync 帧，保证画面有内容。
    // 新 Player（如 title.psb）的首帧尚未来得及 draw 时，不可以复用其他 Player
    // 的目标：Logo 所属的 SeparateLayerAdaptor 可能已经析构，且它本来就不是
    // title 的 message layer。KAG 的 current 始终指向正在执行标签所用的消息层，
    // 因此只在本实例没有目标时，将它作为本次同步绘制的安全兜底。
    tTJSVariant currentLayer;
    iTJSDispatch2* target = _drawTarget;
    if (target == nullptr && ResourceManager::_kagWindow != nullptr &&
        TJS_SUCCEEDED(ResourceManager::_kagWindow->PropGet(
            0, TJS_N("current"), nullptr, &currentLayer, ResourceManager::_kagWindow)) &&
        currentLayer.Type() == tvtObject)
    {
        target = currentLayer.AsObjectThisNoAddRef();
        EMOTE_LOG("stop: use KAG current layer as first-frame target %p", (void*)target);
    }
    if (wasPlaying && target != nullptr && emtEngine._mainfile != nullptr &&
        emtEngine._mainmotion != nullptr)
    {
        EMOTE_LOG("stop: force draw sync frame to target %p (own=%p)", (void*)target,
                  (void*)_drawTarget);
        draw(target);
    }
}
void EmotePlayer::playTimeline(tTJSString name, tjs_int flags)
{
    if (emtEngine._mainfile != nullptr)
    {
        emtEngine.startTimeline(-10000.0f, name.AsStdString(),
                                true); // 管你有没有，设了再说
    }
}
void EmotePlayer::stopTimeline(tTJSString name)
{
    if (emtEngine._mainfile != nullptr)
    {
        emtEngine.stopTimeline(name.AsStdString(), true); // 管你有没有，设了再说
    }
}
bool EmotePlayer::getTimelinePlaying(tTJSString name)
{
    if (emtEngine._mainfile != nullptr)
    {
        bool ret = false;
        if (emtEngine.checkTimline(name.AsStdString(), ret, true))
            return ret;
    }
    return false;
}
bool EmotePlayer::getLoopTimeline(tTJSString name)
{
    if (emtEngine._mainfile != nullptr)
    {
        for (auto itm : emtEngine._mainfile->_metadata->_timelineControl)
        {
            if (strcmp(itm->label.c_str(), name.AsStdString().c_str()) == 0)
            {
                return itm->lastTime < 0;
            }
        }
    }
    return false;
}
tjs_real EmotePlayer::getTimelineTotalFrameCount(tTJSString name)
{
    if (emtEngine._mainfile != nullptr)
    {
        for (auto itm : emtEngine._mainfile->_metadata->_timelineControl)
        {
            if (strcmp(itm->label.c_str(), name.AsStdString().c_str()) == 0)
            {
                return itm->loopEnd - itm->loopBegin + 1;
            }
        }
    }
    return 0;
}
tTJSVariant EmotePlayer::getMainTimelineLabelList()
{
    iTJSDispatch2* array = TJSCreateArrayObject();
    if (emtEngine._mainfile != nullptr)
    {
        for (auto itm : emtEngine._mainfile->_metadata->_timelineControl)
        {
            if (itm->diff == 0)
            {
                tTJSVariant tmp(ttstr(itm->label));
                tTJSVariant* args[] = {&tmp};
                static tjs_uint addHint = 0;
                array->FuncCall(0, TJS_N("add"), &addHint, nullptr, 1, args, array);
            }
        }
    }
    tTJSVariant result(array, array);
    array->Release();
    return result;
}
tTJSVariant EmotePlayer::getDiffTimelineLabelList()
{
    iTJSDispatch2* array = TJSCreateArrayObject();
    if (emtEngine._mainfile != nullptr)
    {
        for (auto itm : emtEngine._mainfile->_metadata->_timelineControl)
        {
            if (itm->diff == 1)
            {
                tTJSVariant tmp(ttstr(itm->label));
                tTJSVariant* args[] = {&tmp};
                static tjs_uint addHint = 0;
                array->FuncCall(0, TJS_N("add"), &addHint, nullptr, 1, args, array);
            }
        }
    }
    tTJSVariant result(array, array);
    array->Release();
    return result;
}
void EmotePlayer::setTimelineBlendRatio(tTJSString name,
                                        tjs_real ratio,
                                        tjs_real time,
                                        tjs_real easing)
{
    TVPConsoleLog("EmotePlayer::setTimelineBlendRatio TODO");
}
void EmotePlayer::fadeInTimeline(tTJSString name, tjs_real time, tjs_real easing)
{
    playTimeline(name);
}
void EmotePlayer::fadeOutTimeline(tTJSString name, tjs_real time, tjs_real easing)
{
    stopTimeline(name);
}
tTJSVariant EmotePlayer::getPlayingTimelineInfoList()
{
    iTJSDispatch2* array = TJSCreateArrayObject();
    tTJSVariant result(array, array);
    if (emtEngine._mainfile != nullptr)
    {
        for (auto playingTimeline : emtEngine.currTimeline)
        {
            iTJSDispatch2* obj = TJSCreateDictionaryObject();
            tTJSVariant val = tTJSVariant(playingTimeline->label);
            obj->PropSet(TJS_MEMBERENSURE, TJS_N("label"), NULL, &val, obj);
            tTJSVariant objItm(obj, obj);
            obj->Release();
            tTJSVariant tmp(objItm);
            tTJSVariant* args[] = {&tmp};
            static tjs_uint addHint = 0;
            array->FuncCall(0, TJS_N("add"), &addHint, nullptr, 1, args, array);
        }
    }
    array->Release();
    return result;
}
tTJSVariant EmotePlayer::getVariableFrameList(tTJSString name)
{
    if (emtEngine._mainfile != nullptr)
    {
        iTJSDispatch2* root = emtEngine._mainfile->root().AsObject();
        tTJSVariant itm;
        if (TJS_FAILED(root->PropGet(0, TJS_N("metadata"), NULL, &itm, root)))
        {
            TVPConsoleLog("emotefile donot contain metadata");
            return tTJSVariant();
        }
        root->Release();
        root = itm.AsObject();
        if (TJS_FAILED(root->PropGet(0, TJS_N("variableList"), NULL, &itm, root)))
        {
            TVPConsoleLog("emotefile donot contain variableList");
            return tTJSVariant();
        }
        root->Release();
        root = itm.AsObjectThis();

        tTJSVariant retNeed;
        for (tjs_uint32 i = 0; i < emtEngine._mainfile->_metadata->_varList.size(); i++)
        {
            tTJSVariant varItem;
            if (TJS_FAILED(root->PropGetByNum(TJS_MEMBERMUSTEXIST, i, &varItem, root)))
                break;
            iTJSDispatch2* rev = varItem.AsObjectThisNoAddRef();
            tTJSVariant labelname;
            if (TJS_FAILED(rev->PropGet(0, TJS_N("label"), NULL, &labelname, rev)))
                continue;
            if (labelname.Type() != tvtString || ttstr(labelname) != name)
                continue;
            if (TJS_FAILED(rev->PropGet(0, TJS_N("frameList"), NULL, &retNeed, rev)))
                continue;
            break;
        }

        root->Release();
        return retNeed;
    }
    else
    {
        iTJSDispatch2* array = TJSCreateArrayObject();
        TVPConsoleLog("EmotePlayer::getVariableFrameList TODO");
        tTJSVariant result(array, array);
        array->Release();
        return result;
    }
}
tTJSVariant EmotePlayer::getCommandList()
{
    iTJSDispatch2* dsp = TJSCreateArrayObject();

    // 让它能触发更新就行了
    tTJSVariant tmp(_pipoVal);
    tTJSVariant* args[] = {&tmp};
    static tjs_uint addHint = 0;
    dsp->FuncCall(0, TJS_N("add"), &addHint, nullptr, 1, args, dsp);

    tTJSVariant var(dsp);
    dsp->Release();
    return var;
}
tTJSVariant EmotePlayer::getLayerGetter(tTJSString name)
{
    return makeLayerGetter(this, _hitFrame.motion.get(), name.c_str());
}
tTJSVariant EmotePlayer::getLayerMotion(tTJSString name)
{
    // 调用getLayerGetter后返回motion属性
    tTJSVariant getter = getLayerGetter(name);
    if (getter.Type() == tvtObject)
    {
        iTJSDispatch2* dsp = getter.AsObjectNoAddRef();
        if (dsp)
        {
            tTJSVariant motion;
            if (TJS_SUCCEEDED(dsp->PropGet(0, TJS_N("motion"), NULL, &motion, dsp)))
            {
                return motion;
            }
        }
    }
    return tTJSVariant();
}
void EmotePlayer::setFlip(bool isFlip)
{
    if (isFlip)
        currZy = -currZy;
}
void EmotePlayer::setSlant(tjs_real x, tjs_real y)
{
    // unknow
}
void EmotePlayer::setZoom(tjs_real x, tjs_real y)
{
    currZx = x;
    currZy = y;
    updateTransMat();
}
void EmotePlayer::updateTransMat()
{
    _renderMethod.type = 3;
    _renderMethod.opa = 1.0f;
    if (_limitArea.width <= 0 || _limitArea.height <= 0) return;
    // 构建变换矩阵
    glm::mat4 projection = glm::ortho(-_limitArea.originX, _limitArea.width - _limitArea.originX,
                                      _limitArea.height - _limitArea.originY, -_limitArea.originY,
                                      _limitArea.zMax, -_limitArea.zMax);
    _renderMethod.attachMat = projection * _targetTrans * _affineTrans;
    _renderMethod.currCoordx = currCoordx + currCamX;
    _renderMethod.currCoordy = currCoordy + currCamY;
    _renderMethod.currAngle = currAngle;
    _renderMethod.currZx = currZx;
    _renderMethod.currZy = currZy;
    // 记录根投影参照系（shape 判定区域 clip→像素换算所用，
    // 须与 cb_contains 的判定使用同一 limitArea；未传真实视口时的回退基准）
    _renderMethod.originX = _limitArea.originX;
    _renderMethod.originY = _limitArea.originY;
    _renderMethod.width = _limitArea.width;
    _renderMethod.height = _limitArea.height;
}
void EmotePlayer::ResetDrawArea(tjs_int width, tjs_int height)
{
    if (_width != width || _height != height || !_target || !_maskTarget ||
        _limitArea.originX != 0 || _limitArea.originY != 0)
    {
        // limit
        _limitArea.originX = 0;
        _limitArea.originY = 0;
        _width = width;
        _height = height;
        _limitArea.width = width;
        _limitArea.height = height;
        if (emtEngine._mainfile != nullptr)
        {
            _limitArea.zMax = emtEngine.getZMax() * 2;
        }
        if (_limitArea.zMax < 30.0f)
            _limitArea.zMax = 30.0f;
        // transForm
        updateTransMat();
        krkrsdl3::iTVPRenderBackend* renderer = krkrsdl3::TVPGetRenderBackend();
        if (renderer)
        {
            if (_target)
            {
                renderer->DestroyTarget(_target);
                _target = nullptr;
            }
            if (_maskTarget)
            {
                renderer->DestroyTarget(_maskTarget);
                _maskTarget = nullptr;
            }
            _target = renderer->CreateTarget(_width, _height);
            _maskTarget = renderer->CreateTarget(_width, _height);
        }
    }
}

} // namespace emoteplayer
