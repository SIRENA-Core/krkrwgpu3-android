#pragma once

class tTJSNI_WaveSoundBuffer;

void TVPSetWaveDecodeThreadCount(int count);
void TVPInitWaveDecodeThread();
void TVPUninitWaveDecodeThread();
void TVPAddDecodeSoundBuffer(tTJSNI_WaveSoundBuffer* buffer);
void TVPDeactivateDecodeSoundBuffer(tTJSNI_WaveSoundBuffer* buffer);
void TVPRemoveDecodeSoundBuffer(tTJSNI_WaveSoundBuffer* buffer);
void TVPWakeDecodeSoundBuffer();
