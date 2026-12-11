//===== Copyright 2005-2009, Valve Corporation, All rights reserved. ======//
//
// Purpose: Helper methods + classes for sound
//
//===========================================================================//

#include "tier2/soundutils.h"
#include "tier2/riff.h"
#include "tier2/tier2.h"
#include "filesystem.h"

#ifdef IS_WINDOWS_PC

#include <windows.h> // waveformatex, waveformat and adpcm waveformat!!!
#include <mmreg.h>

#else

#ifdef _X360
#include "xbox/xbox_win32stubs.h" // waveformatex, waveformat and adpcm waveformat!!!
#endif

#endif

// NOTE: This has to be the last file included!
#include "tier0/memdbgon.h"


//-----------------------------------------------------------------------------
// RIFF reader/writers that use the file system
//-----------------------------------------------------------------------------
// Map 32-bit int handles exposed by IFileReadBinary/IFileWriteBinary cleanly to 64-bit FileHandle_t.
static CThreadMutex s_FSIOHandleMutex;
static CUtlVector<FileHandle_t> s_FSIOHandles;

static int AllocFSIOHandle( FileHandle_t hFile )
{
	if ( hFile == FILESYSTEM_INVALID_HANDLE || !hFile )
		return 0;
	AUTO_LOCK( s_FSIOHandleMutex );
	for ( int i = 0; i < s_FSIOHandles.Count(); ++i )
	{
		if ( s_FSIOHandles[i] == NULL )
		{
			s_FSIOHandles[i] = hFile;
			return i + 1;
		}
	}
	return s_FSIOHandles.AddToTail( hFile ) + 1;
}

static FileHandle_t LookupFSIOHandle( int file )
{
	if ( file <= 0 )
		return NULL;
	AUTO_LOCK( s_FSIOHandleMutex );
	int idx = file - 1;
	if ( !s_FSIOHandles.IsValidIndex( idx ) )
		return NULL;
	return s_FSIOHandles[idx];
}

static FileHandle_t ReleaseFSIOHandle( int file )
{
	if ( file <= 0 )
		return NULL;
	AUTO_LOCK( s_FSIOHandleMutex );
	int idx = file - 1;
	if ( !s_FSIOHandles.IsValidIndex( idx ) )
		return NULL;
	FileHandle_t hFile = s_FSIOHandles[idx];
	s_FSIOHandles[idx] = NULL;
	return hFile;
}

class CFSIOReadBinary : public IFileReadBinary
{
public:
	// inherited from IFileReadBinary
	virtual int open( const char *pFileName );
	virtual int read( void *pOutput, int size, int file );
	virtual void seek( int file, int pos );
	virtual unsigned int tell( int file );
	virtual unsigned int size( int file );
	virtual void close( int file );
};

class CFSIOWriteBinary : public IFileWriteBinary
{
public:
	virtual int create( const char *pFileName );
	virtual int write( void *pData, int size, int file );
	virtual void close( int file );
	virtual void seek( int file, int pos );
	virtual unsigned int tell( int file );
};


//-----------------------------------------------------------------------------
// Singletons
//-----------------------------------------------------------------------------
static CFSIOReadBinary s_FSIoIn;
static CFSIOWriteBinary s_FSIoOut;

IFileReadBinary *g_pFSIOReadBinary = &s_FSIoIn;
IFileWriteBinary *g_pFSIOWriteBinary = &s_FSIoOut;


//-----------------------------------------------------------------------------
// RIFF reader that use the file system
//-----------------------------------------------------------------------------
int CFSIOReadBinary::open( const char *pFileName )
{
	return AllocFSIOHandle( g_pFullFileSystem->Open( pFileName, "rb" ) );
}

int CFSIOReadBinary::read( void *pOutput, int size, int file )
{
	FileHandle_t hFile = LookupFSIOHandle( file );
	if ( !hFile )
		return 0;

	return g_pFullFileSystem->Read( pOutput, size, hFile );
}

void CFSIOReadBinary::seek( int file, int pos )
{
	FileHandle_t hFile = LookupFSIOHandle( file );
	if ( !hFile )
		return;

	g_pFullFileSystem->Seek( hFile, pos, FILESYSTEM_SEEK_HEAD );
}

unsigned int CFSIOReadBinary::tell( int file )
{
	FileHandle_t hFile = LookupFSIOHandle( file );
	if ( !hFile )
		return 0;

	return g_pFullFileSystem->Tell( hFile );
}

unsigned int CFSIOReadBinary::size( int file )
{
	FileHandle_t hFile = LookupFSIOHandle( file );
	if ( !hFile )
		return 0;

	return g_pFullFileSystem->Size( hFile );
}

void CFSIOReadBinary::close( int file )
{
	FileHandle_t hFile = ReleaseFSIOHandle( file );
	if ( !hFile )
		return;

	g_pFullFileSystem->Close( hFile );
}


//-----------------------------------------------------------------------------
// RIFF writer that use the file system
//-----------------------------------------------------------------------------
int CFSIOWriteBinary::create( const char *pFileName )
{
	g_pFullFileSystem->SetFileWritable( pFileName, true );
	return AllocFSIOHandle( g_pFullFileSystem->Open( pFileName, "wb" ) );
}

int CFSIOWriteBinary::write( void *pData, int size, int file )
{
	FileHandle_t hFile = LookupFSIOHandle( file );
	if ( !hFile )
		return 0;
	return g_pFullFileSystem->Write( pData, size, hFile );
}

void CFSIOWriteBinary::close( int file )
{
	FileHandle_t hFile = ReleaseFSIOHandle( file );
	if ( !hFile )
		return;
	g_pFullFileSystem->Close( hFile );
}

void CFSIOWriteBinary::seek( int file, int pos )
{
	FileHandle_t hFile = LookupFSIOHandle( file );
	if ( !hFile )
		return;
	g_pFullFileSystem->Seek( hFile, pos, FILESYSTEM_SEEK_HEAD );
}

unsigned int CFSIOWriteBinary::tell( int file )
{
	FileHandle_t hFile = LookupFSIOHandle( file );
	if ( !hFile )
		return 0;
	return g_pFullFileSystem->Tell( hFile );
}


#ifndef POSIX
//-----------------------------------------------------------------------------
// Returns the duration of a wav file
//-----------------------------------------------------------------------------
float GetWavSoundDuration( const char *pWavFile )
{
	InFileRIFF riff( pWavFile, *g_pFSIOReadBinary );

	// UNDONE: Don't use printf to handle errors
	if ( riff.RIFFName() != RIFF_WAVE )
		return 0.0f;

	int nDataSize = 0;

	// set up the iterator for the whole file (root RIFF is a chunk)
	IterateRIFF walk( riff, riff.RIFFSize() );

	// This chunk must be first as it contains the wave's format
	// break out when we've parsed it
	char pFormatBuffer[ 1024 ];
	int nFormatSize;
	bool bFound = false;
	for ( ; walk.ChunkAvailable( ); walk.ChunkNext() )
	{
		switch ( walk.ChunkName() )
		{
		case WAVE_FMT:
			bFound = true;
			if ( walk.ChunkSize() > sizeof(pFormatBuffer) )
			{
				Warning( "oops, format tag too big!!!" );
				return 0.0f;
			}

			nFormatSize = walk.ChunkSize();
			walk.ChunkRead( pFormatBuffer );
			break;

		case WAVE_DATA:
			nDataSize += walk.ChunkSize();
			break;
		}
	}

	if ( !bFound )
		return 0.0f;

	const WAVEFORMATEX *pHeader = (const WAVEFORMATEX *)pFormatBuffer;

	int format = pHeader->wFormatTag;

	int nBits = pHeader->wBitsPerSample;
	int nRate = pHeader->nSamplesPerSec;
	int nChannels = pHeader->nChannels;
	int nSampleSize = ( nBits * nChannels ) / 8;

	// this can never be zero -- other functions divide by this. 
	// This should never happen, but avoid crashing
	if ( nSampleSize <= 0 )
	{
		nSampleSize = 1;
	}

	int nSampleCount = 0;
	float flTrueSampleSize = nSampleSize;

	if ( format == WAVE_FORMAT_ADPCM )
	{
		nSampleSize = 1;

		ADPCMWAVEFORMAT *pFormat = (ADPCMWAVEFORMAT *)pFormatBuffer;
		int blockSize = ((pFormat->wSamplesPerBlock - 2) * pFormat->wfx.nChannels ) / 2;
		blockSize += 7 * pFormat->wfx.nChannels;

		int blockCount = nSampleCount / blockSize;
		int blockRem = nSampleCount % blockSize;

		// total samples in complete blocks
		nSampleCount = blockCount * pFormat->wSamplesPerBlock;

		// add remaining in a short block
		if ( blockRem )
		{
			nSampleCount += pFormat->wSamplesPerBlock - (((blockSize - blockRem) * 2) / nChannels);
		}

		flTrueSampleSize = 0.5f;

	}
	else
	{
		nSampleCount = nDataSize / nSampleSize;
	}

	float flDuration = (float)nSampleCount / (float)nRate;
	return flDuration;
}
#endif
