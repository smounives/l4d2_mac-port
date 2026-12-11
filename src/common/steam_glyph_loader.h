//========= Copyright © 1996-2026, Valve Corporation, All rights reserved. ============//
//
// Purpose: Native macOS ImageIO/CoreGraphics PNG loader for Steam Input glyphs.
//
//=============================================================================//

#ifndef STEAM_GLYPH_LOADER_H
#define STEAM_GLYPH_LOADER_H
#ifdef _WIN32
#pragma once
#endif

#include "tier1/utlmemory.h"

#ifdef OSX
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#include <string.h>
#endif

// Decodes a PNG file at pszPath into straight (non-premultiplied) RGBA8888.
// If nTargetSize > 0 and smaller than native dimensions, scales to nTargetSize x nTargetSize.
inline bool LoadPNGAsRGBA( const char *pszPath, int nTargetSize, CUtlMemory<unsigned char> &outRGBA, int &outW, int &outH )
{
#ifdef OSX
	if ( !pszPath || !pszPath[0] )
		return false;

	CFURLRef url = CFURLCreateFromFileSystemRepresentation( kCFAllocatorDefault, (const UInt8 *)pszPath, strlen( pszPath ), false );
	if ( !url )
		return false;

	CGImageSourceRef src = CGImageSourceCreateWithURL( url, NULL );
	CFRelease( url );
	if ( !src )
		return false;

	CGImageRef img = CGImageSourceCreateImageAtIndex( src, 0, NULL );
	CFRelease( src );
	if ( !img )
		return false;

	int srcW = (int)CGImageGetWidth( img );
	int srcH = (int)CGImageGetHeight( img );
	if ( srcW <= 0 || srcH <= 0 )
	{
		CGImageRelease( img );
		return false;
	}

	outW = ( nTargetSize > 0 && nTargetSize < srcW ) ? nTargetSize : srcW;
	outH = ( nTargetSize > 0 && nTargetSize < srcH ) ? nTargetSize : srcH;

	outRGBA.EnsureCapacity( outW * outH * 4 );
	unsigned char *pBuf = outRGBA.Base();
	memset( pBuf, 0, (size_t)outW * (size_t)outH * 4 );

	CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
	CGContextRef ctx = CGBitmapContextCreate(
		pBuf,
		(size_t)outW,
		(size_t)outH,
		8,
		(size_t)outW * 4,
		cs,
		kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big );
	CGColorSpaceRelease( cs );

	if ( !ctx )
	{
		CGImageRelease( img );
		return false;
	}

	CGContextSetInterpolationQuality( ctx, kCGInterpolationHigh );
	CGContextDrawImage( ctx, CGRectMake( 0, 0, (CGFloat)outW, (CGFloat)outH ), img );
	CGContextRelease( ctx );
	CGImageRelease( img );

	// Unpremultiply RGB for Source's vertexalpha/translucent blending.
	const int nPixels = outW * outH;
	for ( int i = 0; i < nPixels; ++i )
	{
		unsigned char *px = pBuf + i * 4;
		unsigned char a = px[3];
		if ( a > 0 && a < 255 )
		{
			px[0] = (unsigned char)MIN( 255, ( (int)px[0] * 255 + ( a >> 1 ) ) / a );
			px[1] = (unsigned char)MIN( 255, ( (int)px[1] * 255 + ( a >> 1 ) ) / a );
			px[2] = (unsigned char)MIN( 255, ( (int)px[2] * 255 + ( a >> 1 ) ) / a );
		}
	}

	return true;
#else
	(void)pszPath;
	(void)nTargetSize;
	(void)outRGBA;
	(void)outW;
	(void)outH;
	return false;
#endif
}

#endif // STEAM_GLYPH_LOADER_H
