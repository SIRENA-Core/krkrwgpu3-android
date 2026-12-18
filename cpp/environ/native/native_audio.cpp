#include "tjsCommHead.h"
#include "PlatformAudio.h"
#include "common/PlatformServices.h"

// Silent audio stub for the SDL-free native host (S4). Real audio is deferred
// to S6; callers already handle TVPCreateSoundBuffer() returning nullptr.
void TVPInitDirectSound(int freq)
{
    (void)freq;
}

void TVPUninitDirectSound()
{
}

iTVPSoundBuffer* TVPCreateSoundBuffer(tTVPWaveFormat& fmt, int bufcount)
{
    (void)fmt;
    (void)bufcount;
    static bool warned = false;
    if (!warned)
    {
        warned = true;
        krkrsdl3::native::LogInfo(
            "Audio is stubbed in the native host; sound buffer creation returns null");
    }
    return nullptr;
}
