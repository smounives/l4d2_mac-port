//========== Copyright © 2005, Valve Corporation, All rights reserved. ========
//
// Purpose:
//
//=============================================================================

#include "pch_materialsystem.h"

#define MATSYS_INTERNAL

#include "occlusionquerymgr.h"
#include "imaterialsysteminternal.h"
#include "imatrendercontextinternal.h"

// NOTE: This must be the last file included!!!
#include "tier0/memdbgon.h"


//-----------------------------------------------------------------------------
// Singleton
//-----------------------------------------------------------------------------
static COcclusionQueryMgr s_OcclusionQueryMgr;
COcclusionQueryMgr *g_pOcclusionQueryMgr = &s_OcclusionQueryMgr;


//-----------------------------------------------------------------------------
// Constructor
//-----------------------------------------------------------------------------
COcclusionQueryMgr::COcclusionQueryMgr()
{
	m_nFrameCount = 0;
}


//-----------------------------------------------------------------------------
// Allocate and delete query objects.
//-----------------------------------------------------------------------------
OcclusionQueryObjectHandle_t COcclusionQueryMgr::CreateOcclusionQueryObject( )
{
	m_Mutex.Lock();
	int h = m_OcclusionQueryObjects.AddToTail();
	m_Mutex.Unlock();
	return (OcclusionQueryObjectHandle_t)(intp)h;
}

void COcclusionQueryMgr::OnCreateOcclusionQueryObject( OcclusionQueryObjectHandle_t h )
{
	ShaderAPIOcclusionQuery_t handles[COUNT_OCCLUSION_QUERY_STACK];
	for ( int i = 0; i < COUNT_OCCLUSION_QUERY_STACK; i++)
	{
		handles[i] = g_pShaderAPI->CreateOcclusionQueryObject( );
	}

	m_Mutex.Lock();
	int idx = (int)(intp)h;
	if ( m_OcclusionQueryObjects.IsValidIndex( idx ) )
	{
		for ( int i = 0; i < COUNT_OCCLUSION_QUERY_STACK; i++ )
		{
			m_OcclusionQueryObjects[idx].m_QueryHandle[i] = handles[i];
		}
	}
	m_Mutex.Unlock();
}

// Flushes an outstanding query
void COcclusionQueryMgr::FlushQuery( OcclusionQueryObjectHandle_t hOcclusionQuery, int nIndex )
{
	// Flush out any previous queries
	int h = (int)(intp)hOcclusionQuery;
	ShaderAPIOcclusionQuery_t hQuery = INVALID_SHADERAPI_OCCLUSION_QUERY_HANDLE;
	bool bIssued = false;
	m_Mutex.Lock();
	if ( m_OcclusionQueryObjects.IsValidIndex( h ) )
	{
		bIssued = m_OcclusionQueryObjects[h].m_bHasBeenIssued[nIndex];
		hQuery = m_OcclusionQueryObjects[h].m_QueryHandle[nIndex];
	}
	m_Mutex.Unlock();

	if ( bIssued && hQuery != INVALID_SHADERAPI_OCCLUSION_QUERY_HANDLE )
	{
		while ( OCCLUSION_QUERY_RESULT_PENDING == g_pShaderAPI->OcclusionQuery_GetNumPixelsRendered( hQuery, true ) )
			continue;
	}
}

void COcclusionQueryMgr::DestroyOcclusionQueryObject( OcclusionQueryObjectHandle_t hOcclusionQuery )
{
	int h = (int)(intp)hOcclusionQuery;
	ShaderAPIOcclusionQuery_t handles[COUNT_OCCLUSION_QUERY_STACK];
	for ( int i = 0; i < COUNT_OCCLUSION_QUERY_STACK; i++ )
		handles[i] = INVALID_SHADERAPI_OCCLUSION_QUERY_HANDLE;

	m_Mutex.Lock();
	bool bValid = m_OcclusionQueryObjects.IsValidIndex( h );
	Assert( bValid );
	if ( bValid )
	{
		for ( int i = 0; i < COUNT_OCCLUSION_QUERY_STACK; i++ )
		{
			handles[i] = m_OcclusionQueryObjects[h].m_QueryHandle[i];
		}
		m_OcclusionQueryObjects.Remove( h );
	}
	m_Mutex.Unlock();

	if ( bValid )
	{
		for ( int i = 0; i < COUNT_OCCLUSION_QUERY_STACK; i++ )
		{
			if ( handles[i] != INVALID_SHADERAPI_OCCLUSION_QUERY_HANDLE )
			{
				g_pShaderAPI->DestroyOcclusionQueryObject( handles[i] );
			}
		}
	}
}


//-----------------------------------------------------------------------------
// Advance frame
//-----------------------------------------------------------------------------
void COcclusionQueryMgr::AdvanceFrame()
{
	++m_nFrameCount;
}


//-----------------------------------------------------------------------------
// Alt-tab support
// NOTE: This doesn't queue anything up
//-----------------------------------------------------------------------------
void COcclusionQueryMgr::AllocOcclusionQueryObjects( void )
{
	m_Mutex.Lock();
	FOR_EACH_LL( m_OcclusionQueryObjects, iterator )
	{
		for ( int i = 0; i < COUNT_OCCLUSION_QUERY_STACK; i++)
		{
			m_OcclusionQueryObjects[iterator].m_QueryHandle[i] = g_pShaderAPI->CreateOcclusionQueryObject();
			m_OcclusionQueryObjects[iterator].m_bHasBeenIssued[i] = false;		// any in-flight queries are never returning
		}
	}
	m_Mutex.Unlock();
}

void COcclusionQueryMgr::FreeOcclusionQueryObjects( void )
{
	m_Mutex.Lock();
	FOR_EACH_LL( m_OcclusionQueryObjects, iterator )
	{
		for ( int i = 0; i < COUNT_OCCLUSION_QUERY_STACK; i++)
		{
			if ( m_OcclusionQueryObjects[iterator].m_QueryHandle[i] != INVALID_SHADERAPI_OCCLUSION_QUERY_HANDLE )
			{
				g_pShaderAPI->DestroyOcclusionQueryObject( m_OcclusionQueryObjects[iterator].m_QueryHandle[i] );
				m_OcclusionQueryObjects[iterator].m_QueryHandle[i] = INVALID_SHADERAPI_OCCLUSION_QUERY_HANDLE;
				m_OcclusionQueryObjects[iterator].m_bHasBeenIssued[i] = false;
			}
		}
	}
	m_Mutex.Unlock();
}


//-----------------------------------------------------------------------------
// Used to make the handle think it's never had a successful query before
//-----------------------------------------------------------------------------
void COcclusionQueryMgr::ResetOcclusionQueryObject( OcclusionQueryObjectHandle_t hOcclusionQuery )
{
	int h = (int)(intp)hOcclusionQuery;
	m_Mutex.Lock();
	Assert( m_OcclusionQueryObjects.IsValidIndex( h ) );
	if ( m_OcclusionQueryObjects.IsValidIndex( h ) )
	{
		// Flush out any previous queries
		for ( int i = 0; i < COUNT_OCCLUSION_QUERY_STACK; i++)
		{
			m_OcclusionQueryObjects[h].m_bHasBeenIssued[i] = false;
		}

		m_OcclusionQueryObjects[h].m_LastResult = -1;
		m_OcclusionQueryObjects[h].m_nFrameIssued = -1;
	}
	m_Mutex.Unlock();
}


//-----------------------------------------------------------------------------
// Bracket drawing with begin and end so that we can get counts next frame.
//-----------------------------------------------------------------------------
void COcclusionQueryMgr::BeginOcclusionQueryDrawing( OcclusionQueryObjectHandle_t hOcclusionQuery )
{
	int h = (int)(intp)hOcclusionQuery;
	int nCurrent = 0;
	ShaderAPIOcclusionQuery_t hQuery = INVALID_SHADERAPI_OCCLUSION_QUERY_HANDLE;
	bool bIssued = false;
	int nFrameIssued = -1;

	m_Mutex.Lock();
	bool bValid = m_OcclusionQueryObjects.IsValidIndex( h );
	Assert( bValid );
	if ( bValid )
	{
		nCurrent = m_OcclusionQueryObjects[h].m_nCurrentIssue;
		hQuery = m_OcclusionQueryObjects[h].m_QueryHandle[nCurrent];
		bIssued = m_OcclusionQueryObjects[h].m_bHasBeenIssued[nCurrent];
		nFrameIssued = m_OcclusionQueryObjects[h].m_nFrameIssued;
	}
	m_Mutex.Unlock();

	if ( bValid && hQuery != INVALID_SHADERAPI_OCCLUSION_QUERY_HANDLE )
	{
		// If it's been issued, but we haven't gotten a result when we polled last time,
		// try polling one last time, since we can't poll again after we issue again.
		if ( bIssued )
		{
			int nPixels = g_pShaderAPI->OcclusionQuery_GetNumPixelsRendered( hQuery, false );
			if ( ( nPixels == OCCLUSION_QUERY_RESULT_PENDING ) && ( nFrameIssued == m_nFrameCount ) )
			{
				static int s_nWarnCount = 0;
				if ( s_nWarnCount++ < 5 )
				{
					DevWarning( "blocking issue in occlusion queries! Grab brian!\n" );
				}
			}
			while( !OCCLUSION_QUERY_FINISHED( nPixels ) ) 
			{
				nPixels = g_pShaderAPI->OcclusionQuery_GetNumPixelsRendered( hQuery, true );
			}
			m_Mutex.Lock();
			if ( m_OcclusionQueryObjects.IsValidIndex( h ) )
			{
				if ( nPixels >= 0 )
				{
					m_OcclusionQueryObjects[h].m_LastResult = nPixels;
				}
				m_OcclusionQueryObjects[h].m_bHasBeenIssued[nCurrent] = false;
			}
			m_Mutex.Unlock();
		}
		g_pShaderAPI->BeginOcclusionQueryDrawing( hQuery );
	}
}


void COcclusionQueryMgr::EndOcclusionQueryDrawing( OcclusionQueryObjectHandle_t hOcclusionQuery )
{
	int h = (int)(intp)hOcclusionQuery;
	int nCurrent = 0;
	ShaderAPIOcclusionQuery_t hQuery = INVALID_SHADERAPI_OCCLUSION_QUERY_HANDLE;

	m_Mutex.Lock();
	bool bValid = m_OcclusionQueryObjects.IsValidIndex( h );
	Assert( bValid );
	if ( bValid )
	{
		nCurrent = m_OcclusionQueryObjects[h].m_nCurrentIssue;
		hQuery = m_OcclusionQueryObjects[h].m_QueryHandle[nCurrent];
	}
	m_Mutex.Unlock();

	if ( bValid && hQuery != INVALID_SHADERAPI_OCCLUSION_QUERY_HANDLE )
	{
		g_pShaderAPI->EndOcclusionQueryDrawing( hQuery );
		m_Mutex.Lock();
		if ( m_OcclusionQueryObjects.IsValidIndex( h ) )
		{
			m_OcclusionQueryObjects[h].m_bHasBeenIssued[nCurrent] = true;
			m_OcclusionQueryObjects[h].m_nFrameIssued = m_nFrameCount;
			nCurrent = (nCurrent+1) % COUNT_OCCLUSION_QUERY_STACK;
			m_OcclusionQueryObjects[h].m_nCurrentIssue = nCurrent;
		}
		m_Mutex.Unlock();
	}
}


//-----------------------------------------------------------------------------
// Get the number of pixels rendered between begin and end on an earlier frame.
// Calling this in the same frame is a huge perf hit!
//-----------------------------------------------------------------------------
void COcclusionQueryMgr::OcclusionQuery_IssueNumPixelsRenderedQuery( OcclusionQueryObjectHandle_t hOcclusionQuery )
{
	int h = (int)(intp)hOcclusionQuery;
	int indices[COUNT_OCCLUSION_QUERY_STACK];
	ShaderAPIOcclusionQuery_t queries[COUNT_OCCLUSION_QUERY_STACK];
	int numQueries = 0;

	m_Mutex.Lock();
	bool bValid = m_OcclusionQueryObjects.IsValidIndex( h );
	Assert( bValid );
	if ( bValid )
	{
		for( int i = 0; i < COUNT_OCCLUSION_QUERY_STACK; i++ )
		{
			int nIndex = ( m_OcclusionQueryObjects[h].m_nCurrentIssue + i ) % COUNT_OCCLUSION_QUERY_STACK;
			ShaderAPIOcclusionQuery_t hQuery = m_OcclusionQueryObjects[h].m_QueryHandle[nIndex];
			if ( hQuery != INVALID_SHADERAPI_OCCLUSION_QUERY_HANDLE && m_OcclusionQueryObjects[h].m_bHasBeenIssued[nIndex] )
			{
				indices[numQueries] = nIndex;
				queries[numQueries] = hQuery;
				numQueries++;
			}
		}
	}
	m_Mutex.Unlock();

	if ( numQueries > 0 )
	{
		int results[COUNT_OCCLUSION_QUERY_STACK];
		for ( int i = 0; i < numQueries; i++ )
		{
			results[i] = g_pShaderAPI->OcclusionQuery_GetNumPixelsRendered( queries[i] );
		}

		m_Mutex.Lock();
		if ( m_OcclusionQueryObjects.IsValidIndex( h ) )
		{
			for ( int i = 0; i < numQueries; i++ )
			{
				int nIndex = indices[i];
				int nPixels = results[i];
				if ( nPixels == OCCLUSION_QUERY_RESULT_ERROR )
				{
					// In GL mode, it's possible for queries to fail (say when mat_queue_mode is toggled). In this case, just clear m_bHasBeenIssued and forget we ever issued this query.
					m_OcclusionQueryObjects[h].m_bHasBeenIssued[nIndex] = false;
				}
				else if ( nPixels >= 0 )
				{
					m_OcclusionQueryObjects[h].m_LastResult = nPixels;
					m_OcclusionQueryObjects[h].m_bHasBeenIssued[nIndex] = false;
				}
			}
		}
		m_Mutex.Unlock();
	}
}

int COcclusionQueryMgr::OcclusionQuery_GetNumPixelsRendered( OcclusionQueryObjectHandle_t h, bool bDoQuery )
{
	if ( bDoQuery )
	{
		OcclusionQuery_IssueNumPixelsRenderedQuery( h );
	}

	int hIdx = (int)(intp)h;
	int nPixels = -1;
	m_Mutex.Lock();
	if ( m_OcclusionQueryObjects.IsValidIndex( hIdx ) )
	{
		nPixels = m_OcclusionQueryObjects[hIdx].m_LastResult;
	}
	m_Mutex.Unlock();
	return nPixels;
}
