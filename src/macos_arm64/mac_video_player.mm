#import <AVFoundation/AVFoundation.h>
#import <Cocoa/Cocoa.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <QuartzCore/QuartzCore.h>

#include <SDL.h>
#include <SDL_syswm.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

#include "mac_video_player.h"

extern "C" bool MacVideo_PlayFullscreenAndWait( void *sdlWindowPtr, const char *fullPath )
{
	if ( !sdlWindowPtr || !fullPath || !fullPath[0] )
		return false;

	@autoreleasepool
	{
		NSString *pathStr = [NSString stringWithUTF8String:fullPath];
		if ( !pathStr || ![[NSFileManager defaultManager] fileExistsAtPath:pathStr] )
			return false;

		SDL_Window *sdlWin = (SDL_Window *)sdlWindowPtr;
		SDL_SysWMinfo wmInfo;
		SDL_VERSION( &wmInfo.version );
		if ( !SDL_GetWindowWMInfo( sdlWin, &wmInfo ) || wmInfo.subsystem != SDL_SYSWM_COCOA || !wmInfo.info.cocoa.window )
			return false;

		NSWindow *nsWin = wmInfo.info.cocoa.window;
		NSView *contentView = [nsWin contentView];
		if ( !contentView )
			return false;

		NSURL *url = [NSURL fileURLWithPath:pathStr];
		AVPlayerItem *item = [AVPlayerItem playerItemWithURL:url];
		if ( !item )
			return false;

		AVPlayer *player = [AVPlayer playerWithPlayerItem:item];
		if ( !player )
			return false;

		__block bool finished = false;
		NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
		id endObs = [nc addObserverForName:AVPlayerItemDidPlayToEndTimeNotification
		                            object:item
		                             queue:[NSOperationQueue mainQueue]
		                        usingBlock:^(NSNotification *note) {
			(void)note;
			finished = true;
		}];
		id failObs = [nc addObserverForName:AVPlayerItemFailedToPlayToEndTimeNotification
		                             object:item
		                              queue:[NSOperationQueue mainQueue]
		                         usingBlock:^(NSNotification *note) {
			(void)note;
			finished = true;
		}];

		NSView *overlayView = [[NSView alloc] initWithFrame:[contentView bounds]];
		[overlayView setAutoresizingMask:( NSViewWidthSizable | NSViewHeightSizable )];
		[overlayView setWantsLayer:YES];
		overlayView.layer.backgroundColor = CGColorGetConstantColor( kCGColorBlack );

		AVPlayerLayer *playerLayer = [AVPlayerLayer playerLayerWithPlayer:player];
		playerLayer.frame = overlayView.bounds;
		playerLayer.autoresizingMask = kCALayerWidthSizable | kCALayerHeightSizable;
		playerLayer.videoGravity = AVLayerVideoGravityResizeAspect;
		playerLayer.backgroundColor = CGColorGetConstantColor( kCGColorBlack );
		[overlayView.layer addSublayer:playerLayer];

		[contentView addSubview:overlayView positioned:NSWindowAbove relativeTo:nil];
		[player play];

		// Drain any queued input events before playback starts
		SDL_Event ev;
		while ( SDL_PollEvent( &ev ) ) {}

		bool skipped = false;
		double startWall = CACurrentMediaTime();
		while ( !finished && !skipped )
		{
			[[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode
			                         beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.012]];

			if ( !CGRectEqualToRect( playerLayer.frame, overlayView.bounds ) )
				playerLayer.frame = overlayView.bounds;

			while ( SDL_PollEvent( &ev ) )
			{
				if ( ev.type == SDL_QUIT )
				{
					skipped = true;
					break;
				}
				if ( ev.type == SDL_KEYDOWN )
				{
					SDL_Keycode k = ev.key.keysym.sym;
					if ( k == SDLK_ESCAPE || k == SDLK_SPACE || k == SDLK_RETURN || k == SDLK_KP_ENTER )
					{
						skipped = true;
						break;
					}
				}
				if ( ev.type == SDL_MOUSEBUTTONDOWN )
				{
					skipped = true;
					break;
				}
			}

			if ( item.status == AVPlayerItemStatusFailed )
				break;

			if ( CACurrentMediaTime() - startWall > 300.0 )
				break;
		}

		[player pause];
		[nc removeObserver:endObs];
		[nc removeObserver:failObs];
		[playerLayer removeFromSuperlayer];
		[overlayView removeFromSuperview];
#if !__has_feature(objc_arc)
		[overlayView release];
#endif
		[CATransaction flush];
		[[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode
		                         beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.015]];
		while ( SDL_PollEvent( &ev ) ) {}

		// Re-push FOCUS_GAINED if the window has input focus, since the event
		// loop above may have consumed the initial SDL_WINDOWEVENT_FOCUS_GAINED.
		if ( SDL_GetWindowFlags( sdlWin ) & SDL_WINDOW_INPUT_FOCUS )
		{
			SDL_Event focusEv;
			std::memset( &focusEv, 0, sizeof( focusEv ) );
			focusEv.type = SDL_WINDOWEVENT;
			focusEv.window.windowID = SDL_GetWindowID( sdlWin );
			focusEv.window.event = SDL_WINDOWEVENT_FOCUS_GAINED;
			SDL_PushEvent( &focusEv );
		}
		return true;
	}
}

extern "C" void MacVideo_PumpPresent( void )
{
	@autoreleasepool
	{
		[CATransaction flush];
		[[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode
		                         beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
		SDL_PumpEvents();
	}
}

struct MacBgVideoState
{
	AVPlayer *player = nil;
	AVPlayerItem *item = nil;
	AVPlayerItemVideoOutput *output = nil;
	id endObserver = nil;
	int width = 1280;
	int height = 720;
	bool loggedFirstFrame = false;
	std::vector<uint8_t> lastFrameBGRA;
	int lastFrameW = 0;
	int lastFrameH = 0;
	bool hasDecodedFrame = false;
};

static CMTime MacBgVideo_QueryItemTime( MacBgVideoState *st )
{
	if ( st->player && st->item && st->item.status == AVPlayerItemStatusReadyToPlay && st->player.rate == 0.0f )
	{
		[st->player play];
	}
	CMTime t = [st->output itemTimeForHostTime:CACurrentMediaTime()];
	if ( !CMTIME_IS_VALID( t ) && st->player )
	{
		t = [st->player currentTime];
	}
	return t;
}

extern "C" MacBgVideoHandle MacBgVideo_Open( const char *fullPath )
{
	if ( !fullPath || !fullPath[0] )
		return nullptr;

	@autoreleasepool
	{
		NSString *pathStr = [NSString stringWithUTF8String:fullPath];
		if ( !pathStr || ![[NSFileManager defaultManager] fileExistsAtPath:pathStr] )
			return nullptr;

		NSURL *url = [NSURL fileURLWithPath:pathStr];
		AVURLAsset *asset = [AVURLAsset URLAssetWithURL:url options:nil];
		if ( !asset )
			return nullptr;

		int vidW = 1280, vidH = 720;
		NSArray<AVAssetTrack *> *tracks = [asset tracksWithMediaType:AVMediaTypeVideo];
		if ( tracks.count > 0 )
		{
			CGSize sz = tracks[0].naturalSize;
			if ( sz.width > 0 && sz.height > 0 )
			{
				vidW = (int)sz.width;
				vidH = (int)sz.height;
			}
		}

		NSDictionary *pixAttrs = @{
			(id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA)
		};
		AVPlayerItemVideoOutput *output = [[AVPlayerItemVideoOutput alloc] initWithPixelBufferAttributes:pixAttrs];
		AVPlayerItem *item = [AVPlayerItem playerItemWithAsset:asset];
		[item addOutput:output];

		AVPlayer *player = [AVPlayer playerWithPlayerItem:item];
		player.muted = YES;
		player.actionAtItemEnd = AVPlayerActionAtItemEndNone;

		AVPlayer *unretainedPlayer = player;
		id endObs = [[NSNotificationCenter defaultCenter]
		    addObserverForName:AVPlayerItemDidPlayToEndTimeNotification
		                object:item
		                 queue:[NSOperationQueue mainQueue]
		            usingBlock:^(NSNotification *note) {
			(void)note;
			[unretainedPlayer seekToTime:kCMTimeZero toleranceBefore:kCMTimeZero toleranceAfter:kCMTimeZero];
			[unretainedPlayer play];
		}];

		[player play];

		MacBgVideoState *st = new MacBgVideoState();
#if __has_feature(objc_arc)
		st->player = player;
		st->item = item;
		st->output = output;
		st->endObserver = endObs;
#else
		st->player = [player retain];
		st->item = [item retain];
		st->output = output; // +1 from alloc/init
		st->endObserver = [endObs retain];
#endif
		st->width = vidW;
		st->height = vidH;
		return (MacBgVideoHandle)st;
	}
}

extern "C" bool MacBgVideo_GetSize( MacBgVideoHandle h, int *outWidth, int *outHeight )
{
	if ( !h ) return false;
	MacBgVideoState *st = (MacBgVideoState *)h;
	if ( outWidth ) *outWidth = st->width;
	if ( outHeight ) *outHeight = st->height;
	return true;
}

extern "C" bool MacBgVideo_HasNewFrame( MacBgVideoHandle h )
{
	if ( !h ) return false;
	MacBgVideoState *st = (MacBgVideoState *)h;
	@autoreleasepool
	{
		if ( !st->output ) return false;
		CMTime t = MacBgVideo_QueryItemTime( st );
		if ( !CMTIME_IS_VALID( t ) )
			return false;
		return [st->output hasNewPixelBufferForItemTime:t] ? true : false;
	}
}

extern "C" bool MacBgVideo_HasDecodedFrame( MacBgVideoHandle h )
{
	if ( !h ) return false;
	MacBgVideoState *st = (MacBgVideoState *)h;
	return st->hasDecodedFrame;
}

static void MacBgVideo_FillBlackBGRA( uint8_t *dstBGRA, int dstPitch, int dstW, int dstH )
{
	for ( int y = 0; y < dstH; ++y )
	{
		uint32_t *drow = (uint32_t *)( dstBGRA + (size_t)y * dstPitch );
		for ( int x = 0; x < dstW; ++x )
		{
			drow[x] = 0xFF000000u;
		}
	}
}

extern "C" bool MacBgVideo_CopyFrameBGRA( MacBgVideoHandle h, uint8_t *dstBGRA, int dstPitch, int dstW, int dstH )
{
	if ( !h || !dstBGRA || dstW <= 0 || dstH <= 0 )
		return false;

	MacBgVideoState *st = (MacBgVideoState *)h;
	@autoreleasepool
	{
		if ( !st->output )
		{
			if ( st->hasDecodedFrame && st->lastFrameW == dstW && st->lastFrameH == dstH && st->lastFrameBGRA.size() == (size_t)dstW * dstH * 4 )
			{
				size_t rowBytes = (size_t)dstW * 4;
				for ( int y = 0; y < dstH; ++y )
					std::memcpy( dstBGRA + (size_t)y * dstPitch, st->lastFrameBGRA.data() + (size_t)y * rowBytes, rowBytes );
				return true;
			}
			MacBgVideo_FillBlackBGRA( dstBGRA, dstPitch, dstW, dstH );
			return false;
		}
		CMTime t = MacBgVideo_QueryItemTime( st );
		CVPixelBufferRef pb = CMTIME_IS_VALID( t ) ? [st->output copyPixelBufferForItemTime:t itemTimeForDisplay:NULL] : NULL;
		if ( !pb )
		{
			if ( st->hasDecodedFrame && st->lastFrameW == dstW && st->lastFrameH == dstH && st->lastFrameBGRA.size() == (size_t)dstW * dstH * 4 )
			{
				size_t rowBytes = (size_t)dstW * 4;
				for ( int y = 0; y < dstH; ++y )
					std::memcpy( dstBGRA + (size_t)y * dstPitch, st->lastFrameBGRA.data() + (size_t)y * rowBytes, rowBytes );
				return true;
			}
			MacBgVideo_FillBlackBGRA( dstBGRA, dstPitch, dstW, dstH );
			return false;
		}

		CVPixelBufferLockBaseAddress( pb, kCVPixelBufferLock_ReadOnly );
		const uint8_t *src = (const uint8_t *)CVPixelBufferGetBaseAddress( pb );
		size_t srcPitch = CVPixelBufferGetBytesPerRow( pb );
		int srcW = (int)CVPixelBufferGetWidth( pb );
		int srcH = (int)CVPixelBufferGetHeight( pb );

		if ( src )
		{
			if ( srcW == dstW && srcH == dstH )
			{
				size_t rowBytes = (size_t)dstW * 4;
				for ( int y = 0; y < dstH; ++y )
				{
					std::memcpy( dstBGRA + (size_t)y * dstPitch, src + (size_t)y * srcPitch, rowBytes );
				}
			}
			else
			{
				for ( int y = 0; y < dstH; ++y )
				{
					int sy = ( y * srcH ) / dstH;
					const uint32_t *srow = (const uint32_t *)( src + (size_t)sy * srcPitch );
					uint32_t *drow = (uint32_t *)( dstBGRA + (size_t)y * dstPitch );
					for ( int x = 0; x < dstW; ++x )
					{
						int sx = ( x * srcW ) / dstW;
						drow[x] = srow[sx];
					}
				}
			}
			size_t rowBytes = (size_t)dstW * 4;
			st->lastFrameW = dstW;
			st->lastFrameH = dstH;
			st->lastFrameBGRA.resize( rowBytes * (size_t)dstH );
			for ( int y = 0; y < dstH; ++y )
			{
				std::memcpy( st->lastFrameBGRA.data() + (size_t)y * rowBytes, dstBGRA + (size_t)y * dstPitch, rowBytes );
			}
			st->hasDecodedFrame = true;
			if ( !st->loggedFirstFrame )
			{
				st->loggedFirstFrame = true;
				std::fprintf( stderr, "[MacBgVideo] first frame copied %dx%d -> %dx%d (pitch=%d)\n", srcW, srcH, dstW, dstH, dstPitch );
			}
		}

		CVPixelBufferUnlockBaseAddress( pb, kCVPixelBufferLock_ReadOnly );
		CVBufferRelease( pb );
		if ( !src )
		{
			MacBgVideo_FillBlackBGRA( dstBGRA, dstPitch, dstW, dstH );
			return false;
		}
		return true;
	}
}

extern "C" void MacBgVideo_Close( MacBgVideoHandle h )
{
	if ( !h ) return;
	MacBgVideoState *st = (MacBgVideoState *)h;
	@autoreleasepool
	{
		if ( st->player )
			[st->player pause];
		if ( st->endObserver )
			[[NSNotificationCenter defaultCenter] removeObserver:st->endObserver];
		if ( st->item && st->output )
			[st->item removeOutput:st->output];
#if !__has_feature(objc_arc)
		[st->endObserver release];
		[st->output release];
		[st->item release];
		[st->player release];
#endif
		st->endObserver = nil;
		st->output = nil;
		st->item = nil;
		st->player = nil;
	}
	delete st;
}
