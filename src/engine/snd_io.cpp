//===== Copyright © 1996-2005, Valve Corporation, All rights reserved. ======//
//
// Purpose: 
//
// $NoKeywords: $
//
//===========================================================================//
#include "tier2/riff.h"
#include "snd_io.h"
#include "filesystem.h"
#include "filesystem_engine.h"
#include "tier1/strtools.h"
#include "tier0/threadtools.h"
#include "utlvector.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

static CThreadMutex s_SndIOHandleMutex;
static CUtlVector<FileHandle_t> s_SndIOHandles;

static int AllocSndIOHandle( FileHandle_t hFile )
{
	if ( hFile == FILESYSTEM_INVALID_HANDLE || !hFile )
		return 0;
	AUTO_LOCK( s_SndIOHandleMutex );
	for ( int i = 0; i < s_SndIOHandles.Count(); ++i )
	{
		if ( s_SndIOHandles[i] == NULL )
		{
			s_SndIOHandles[i] = hFile;
			return i + 1;
		}
	}
	return s_SndIOHandles.AddToTail( hFile ) + 1;
}

static FileHandle_t LookupSndIOHandle( int file )
{
	if ( file <= 0 )
		return NULL;
	AUTO_LOCK( s_SndIOHandleMutex );
	int idx = file - 1;
	if ( !s_SndIOHandles.IsValidIndex( idx ) )
		return NULL;
	return s_SndIOHandles[idx];
}

static FileHandle_t ReleaseSndIOHandle( int file )
{
	if ( file <= 0 )
		return NULL;
	AUTO_LOCK( s_SndIOHandleMutex );
	int idx = file - 1;
	if ( !s_SndIOHandles.IsValidIndex( idx ) )
		return NULL;
	FileHandle_t hFile = s_SndIOHandles[idx];
	s_SndIOHandles[idx] = NULL;
	return hFile;
}

//-----------------------------------------------------------------------------
// Purpose: Implements Audio IO on the engine's COMMON filesystem
//-----------------------------------------------------------------------------
class COM_IOReadBinary : public IFileReadBinary
{
public:
	int open( const char *pFileName );
	int read( void *pOutput, int size, int file );
	void seek( int file, int pos );
	unsigned int tell( int file );
	unsigned int size( int file );
	void close( int file );
};

// Global prefix set to load IO, used when building sound caches to set a specific directory
const char *g_pSndIOPathPrefix = NULL;

// prepend sound/ to the filename -- all sounds are loaded from the sound/ directory
int COM_IOReadBinary::open( const char *pFileName )
{
	char namebuffer[MAX_PATH];
	FileHandle_t hFile;

	if ( !V_IsAbsolutePath( pFileName) )
	{
		if ( g_pSndIOPathPrefix )
		{
			Q_snprintf( namebuffer, sizeof( namebuffer ), "%s/sound", g_pSndIOPathPrefix );
		}
		else
		{
			Q_strncpy( namebuffer, "sound", sizeof( namebuffer ) );
		}
	
		// the server is sending back sound names with slashes in front... 
		if ( pFileName[0] != '/' && pFileName[0] != '\\' )
		{
			Q_strncat( namebuffer, "/", sizeof( namebuffer ), COPY_ALL_CHARACTERS );
		}
		Q_strncat( namebuffer, pFileName, sizeof( namebuffer ), COPY_ALL_CHARACTERS );
	}
	else
	{
		Q_strncpy( namebuffer, pFileName, sizeof( namebuffer ) );
	}

	hFile = g_pFileSystem->Open( namebuffer, "rb", AUDIO_PATHID );

	return AllocSndIOHandle( hFile );
}

int COM_IOReadBinary::read( void *pOutput, int size, int file )
{
	FileHandle_t hFile = LookupSndIOHandle( file );
	if ( !hFile )
		return 0;

	return g_pFileSystem->Read( pOutput, size, hFile );
}

void COM_IOReadBinary::seek( int file, int pos )
{
	FileHandle_t hFile = LookupSndIOHandle( file );
	if ( !hFile )
		return;

	g_pFileSystem->Seek( hFile, pos, FILESYSTEM_SEEK_HEAD );
}

unsigned int COM_IOReadBinary::tell( int file )
{
	FileHandle_t hFile = LookupSndIOHandle( file );
	if ( !hFile )
		return 0;

	return g_pFileSystem->Tell( hFile );
}

unsigned int COM_IOReadBinary::size( int file )
{
	FileHandle_t hFile = LookupSndIOHandle( file );
	if ( !hFile )
		return 0;

	return g_pFileSystem->Size( hFile );
}

void COM_IOReadBinary::close( int file )
{
	FileHandle_t hFile = ReleaseSndIOHandle( file );
	if ( !hFile )
		return;

	g_pFileSystem->Close( hFile );
}

static COM_IOReadBinary io;
IFileReadBinary *g_pSndIO = &io;

