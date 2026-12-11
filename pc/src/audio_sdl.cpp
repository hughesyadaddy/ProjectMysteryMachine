// Audio output: an SDL stream that pulls mixed samples from audio.cpp.
// Windows: WASAPI/DirectSound; Android (Quest 3): AAudio or OpenSL ES, via
// SDL2's Java half (android/app). Same callback and format everywhere.
#include "pc_platform.h"

#include <SDL.h>

static void SDLCALL sdl_callback(void*, Uint8* stream, int len)
{
    pc_audio_mix((short*)stream, len / 4);
}

extern "C" int pc_audio_output_open(int rate)
{
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0)
    {
        return 0;
    }
    SDL_AudioSpec want = {}, have = {};
    want.freq = rate;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
#ifdef __ANDROID__
    // AAudio/OpenSL ES on the Quest: a slightly larger period avoids underruns
    // while the compositor and the XR frame loop compete for the CPU.
    want.samples = 1024;
#else
    want.samples = 512;
#endif
    want.callback = sdl_callback;
    SDL_AudioDeviceID dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (!dev)
    {
        pc_log("[audio] SDL: %s", SDL_GetError());
        return 0;
    }
    pc_log("[audio] %d Hz, %d channels, %d samples (%s)", have.freq, have.channels, have.samples,
           SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "?");
    SDL_PauseAudioDevice(dev, 0);
    return 1;
}
