#pragma once

// Phase 4 adaptation of krkr2-web cpp/plugins/DrawDeviceD3DIntf.h.
//
// motionplayer code refers to the global names D3DLayer, D3DLayerListener,
// D3DLayerObject, D3DPoint_guess, D3DModuleBase_guess and
// TVPGetD3DLayerScaleX.  The real implementations live on the project's
// drawdevice::D3DLayer (cpp/plugins/DrawDeviceD3D/DrawDeviceD3D.*); this header
// exposes them under the reference global spellings so EmotePlayer/D3DEmoteModule
// bind to the actual script "D3DLayer" native class registered by
// DrawDeviceD3D_reg.cpp.

#include "../DrawDeviceD3D/DrawDeviceD3D.h"

using D3DPoint_guess = drawdevice::D3DPoint_guess;
using D3DModuleBase_guess = drawdevice::D3DModuleBase_guess;
using D3DLayerListener = drawdevice::D3DLayerListener;
using D3DLayerObject = drawdevice::D3DLayerObject;
using D3DLayer = drawdevice::D3DLayer;
using drawdevice::TVPGetD3DLayerScaleX;
