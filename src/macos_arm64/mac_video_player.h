#ifndef MAC_VIDEO_PLAYER_H
#define MAC_VIDEO_PLAYER_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void *MacBgVideoHandle;

// Plays a .mov video fullscreen inside the given SDL_Window* using AVFoundation
// (hardware H.264 + audio). Returns true if played/skipped, false if failed to open.
// Can be skipped by pressing Escape, Space, Return, or clicking the mouse.
bool MacVideo_PlayFullscreenAndWait( void *sdlWindow, const char *fullPath );
void MacVideo_PumpPresent( void );

// Looping background video decoder (BGRA32 frames via AVPlayerItemVideoOutput).
MacBgVideoHandle MacBgVideo_Open( const char *fullPath );
bool MacBgVideo_GetSize( MacBgVideoHandle h, int *outWidth, int *outHeight );
bool MacBgVideo_HasNewFrame( MacBgVideoHandle h );
bool MacBgVideo_HasDecodedFrame( MacBgVideoHandle h );
bool MacBgVideo_CopyFrameBGRA( MacBgVideoHandle h, uint8_t *dstBGRA, int dstPitch, int dstW, int dstH );
void MacBgVideo_Close( MacBgVideoHandle h );

#ifdef __cplusplus
}
#endif

#endif // MAC_VIDEO_PLAYER_H
