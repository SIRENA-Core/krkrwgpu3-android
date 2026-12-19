#pragma once

// Minimal adaptation of krkr2-web cpp/plugins/DrawDeviceD3DIntf.h.
//
// Phase 3 W2 keeps motionplayer's D3DEmotePlayer/D3DEmoteModule definitions
// compiling without pulling in the project's DrawDeviceD3D implementation.
// Phase 4 replaces these shells with the real DrawDeviceD3D listener/object
// bridge.  Only the symbols referenced by EmotePlayer.cpp/D3DEmoteModule.h
// are provided here.

#include <cstdint>
#include <list>
#include <map>

#include "tjs.h"

class iTVPTexture2D;

struct D3DPoint_guess {
    float x;
    float y;
};

class D3DModuleBase_guess {
public:
    virtual ~D3DModuleBase_guess() = default;
};

class D3DLayer;

class D3DLayerListener {
    D3DLayer *_d3dLayerOwner;
    tjs_int _stretchType = 8;
    float _bicubicParam = -0.5f;

protected:
    explicit D3DLayerListener(D3DLayer *owner);
    D3DLayer *GetD3DLayerOwner() const { return _d3dLayerOwner; }
    tjs_int getStretchType() const { return _stretchType; }
    void setStretchType(tjs_int value) { _stretchType = value; }
    double getBicubicParam() const { return _bicubicParam; }
    void setBicubicParam(double value) { _bicubicParam = static_cast<float>(value); }

public:
    virtual ~D3DLayerListener();
    virtual bool IsVisible() = 0;
    virtual void Draw(iTVPTexture2D *target) = 0;
};

class D3DLayerObject {
    iTJSDispatch2 *ScriptOwner = nullptr;
    D3DLayerObject *Parent = nullptr;
    tjs_int FrontIndex = 0;
    tjs_int BackIndex = 0;
    tjs_int DrawPlane = 1;

protected:
    std::list<D3DLayerListener *> Listeners;

    explicit D3DLayerObject(iTJSDispatch2 *owner) : ScriptOwner(owner) {}

public:
    virtual ~D3DLayerObject();

    virtual bool IsVisible() = 0;
    virtual void Draw(const D3DPoint_guess &offset) = 0;

    virtual void OnParentHasParent() {}
    virtual void OnDetached() {}
    virtual void AddListener(D3DLayerListener *listener);
    virtual void RemoveListener(D3DLayerListener *listener);
    virtual bool OnUpdate(tjs_int updateState, const tTJSVariant &state) { (void)updateState; (void)state; return false; }
    virtual bool TransformPoint(float &, float &) const = 0;

    D3DModuleBase_guess *FindParentModule_guess(tjs_uint32 classId) const;
    void SetParentModule_guess(tjs_uint32 classId, D3DModuleBase_guess *module);

    tjs_int getFrontIndex() const { return FrontIndex; }
    void setFrontIndex(tjs_int value) { FrontIndex = value; }
    tjs_int getBackIndex() const { return BackIndex; }
    void setBackIndex(tjs_int value) { BackIndex = value; }
    tjs_int getDrawPlane() const { return DrawPlane; }
    void setDrawPlane(tjs_int value) { DrawPlane = value & 3; }

private:
    std::map<tjs_uint32, D3DModuleBase_guess *> ParentModules;
};

class D3DLayer final : public D3DLayerObject {
    bool Visible = true;
    float Clip[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float MatrixScaleX = 1.0f;

public:
    D3DLayer(iTJSDispatch2 *owner = nullptr) : D3DLayerObject(owner) {}
    ~D3DLayer() override;

    static tjs_error factory(D3DLayer **result, tjs_int numparams,
                             tTJSVariant **params, iTJSDispatch2 *objthis);

    bool IsVisible() override { return Visible; }
    void setVisible(bool value) { Visible = value; }
    float GetScaleXForListener() const { return MatrixScaleX; }

    void Draw(const D3DPoint_guess &offset) override { (void)offset; }
    bool TransformPoint(float &x, float &y) const override {
        (void)x;
        (void)y;
        return false;
    }
};

float TVPGetD3DLayerScaleX(const D3DLayer *object);
