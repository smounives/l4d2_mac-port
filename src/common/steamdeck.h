//========= Copyright © 1996-2026, Valve Corporation, All rights reserved. ============//
//
// Purpose: Steam Deck / GamepadUI detection helper.
//
//=============================================================================//

#ifndef STEAMDECK_H
#define STEAMDECK_H
#ifdef _WIN32
#pragma once
#endif

#include <stdlib.h>
#include "tier0/icommandline.h"

inline bool IsSteamDeck()
{
	static int s_nSteamDeckCached = -1;
	if ( s_nSteamDeckCached != -1 )
		return s_nSteamDeckCached != 0;

	if ( CommandLine()->FindParm( "-nogamepadui" ) )
	{
		s_nSteamDeckCached = 0;
		return false;
	}

	if ( CommandLine()->FindParm( "-gamepadui" ) )
	{
		s_nSteamDeckCached = 1;
		return true;
	}

	const char *pszEnv = getenv( "SteamDeck" );
	if ( pszEnv && pszEnv[0] != '\0' && atoi( pszEnv ) != 0 )
	{
		s_nSteamDeckCached = 1;
		return true;
	}

	s_nSteamDeckCached = 0;
	return false;
}

#endif // STEAMDECK_H
