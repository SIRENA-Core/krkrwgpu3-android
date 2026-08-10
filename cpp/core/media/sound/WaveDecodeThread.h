#pragma once

class tTJSNI_WaveSoundBuffer;

void TVPSetWaveDecodeThreadCount(int count);
void TVPAddDecodeSoundBuffer(tTJSNI_WaveSoundBuffer* buffer);
void TVPDeactivateDecodeSoundBuffer(tTJSNI_WaveSoundBuffer* buffer);
void TVPRemoveDecodeSoundBuffer(tTJSNI_WaveSoundBuffer* buffer);
void TVPWakeDecodeSoundBuffer();
