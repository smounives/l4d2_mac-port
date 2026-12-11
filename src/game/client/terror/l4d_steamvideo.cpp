//========= Copyright © 1996-2026, Valve Corporation, All rights reserved. ============//
//
// Purpose: Steam Timeline integration for Left 4 Dead 2.
//
//=============================================================================//

#include "cbase.h"
#include "igamesystem.h"
#include "GameEventListener.h"
#include "clientterrorplayer.h"
#include "clientterrorplayerresource.h"
#include "zombiebot/clientinfected.h"
#include "terrorgamerules.h"
#include "vgui/ilocalize.h"
#include "fmtstr.h"
#include "steam/steam_api.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

#define STEAMTIMELINE_INTERFACE_VERSION "STEAMTIMELINE_INTERFACE_V001"

enum ETimelineGameMode
{
	k_ETimelineGameMode_Invalid = 0,
	k_ETimelineGameMode_Playing = 1,
	k_ETimelineGameMode_Staging = 2,
	k_ETimelineGameMode_Menus = 3,
	k_ETimelineGameMode_LoadingScreen = 4,
};

enum ETimelineEventClipPriority
{
	k_ETimelineEventClipPriority_Invalid = 0,
	k_ETimelineEventClipPriority_None = 1,
	k_ETimelineEventClipPriority_Standard = 2,
	k_ETimelineEventClipPriority_Featured = 3,
};

class ISteamTimeline
{
public:
	virtual void SetTimelineTooltip( const char *pchDescription, float flTimeDelta ) = 0;
	virtual void ClearTimelineTooltip( float flTimeDelta ) = 0;
	virtual void AddTimelineEvent( const char *pchIcon, const char *pchTitle, const char *pchDescription, uint32 unPriority, float flStartOffsetSeconds, float flDurationSeconds, int ePossibleClip ) = 0;
	virtual void SetTimelineGameMode( int eMode ) = 0;
};

#if !defined( STEAM_API_EXPORTS )
extern "C" void *SteamInternal_FindOrCreateUserInterface( HSteamUser hSteamUser, const char *pszVersion );
#endif

static ISteamTimeline *GetSteamTimeline()
{
#if !defined( NO_STEAM )
	if ( !SteamAPI_IsSteamRunning() )
		return NULL;

	static ISteamTimeline *s_pTimeline = NULL;
	if ( !s_pTimeline )
	{
		s_pTimeline = (ISteamTimeline *)SteamInternal_FindOrCreateUserInterface( SteamAPI_GetHSteamUser(), STEAMTIMELINE_INTERFACE_VERSION );
	}
	return s_pTimeline;
#else
	return NULL;
#endif
}

ConVar timeline_show_all_events( "timeline_show_all_events", "0", FCVAR_NONE, "Record Steam Timeline events even when the local or spectated player is not directly involved." );

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
static bool IsLocalPlayerInvolved( C_TerrorPlayer *pPlayer1, C_TerrorPlayer *pPlayer2 )
{
	C_BasePlayer *pLocal = C_BasePlayer::GetLocalPlayer();
	return ( pLocal == pPlayer1 || pLocal == pPlayer2 );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
static uint32 GetEventPriority( C_TerrorPlayer *pPlayer1, C_TerrorPlayer *pPlayer2 )
{
	C_BasePlayer *pLocal = C_BasePlayer::GetLocalPlayer();
	if ( pLocal == pPlayer1 || pLocal == pPlayer2 )
		return 1000;

	return 1;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
static bool ShouldRecordEvent( C_TerrorPlayer *pPlayer1, C_TerrorPlayer *pPlayer2 )
{
	C_BasePlayer *pObserved = C_BasePlayer::GetLocalOrSpectatedPlayer();
	return ( pObserved == pPlayer1 || pObserved == pPlayer2 || timeline_show_all_events.GetBool() );
}

//-----------------------------------------------------------------------------
// Purpose: Returns player name or special infected class name for zombie bots.
//-----------------------------------------------------------------------------
static const char *GetPlayerNameOrBotClassName( C_TerrorPlayer *pPlayer )
{
	if ( !pPlayer )
		return "";

	if ( g_PR && g_PR->IsFakePlayer( pPlayer->entindex() ) && pPlayer->GetTeamNumber() == TEAM_ZOMBIE )
	{
		switch ( pPlayer->GetClass() )
		{
		case ZOMBIE_NORMAL:		return "Common";
		case ZOMBIE_SMOKER:		return "Smoker";
		case ZOMBIE_BOOMER:		return "Boomer";
		case ZOMBIE_HUNTER:		return "Hunter";
		case ZOMBIE_SPITTER:	return "Spitter";
		case ZOMBIE_JOCKEY:		return "Jockey";
		case ZOMBIE_CHARGER:	return "Charger";
		case ZOMBIE_WITCH:		return "Witch";
		case ZOMBIE_TANK:		return "Tank";
		default:				return "";
		}
	}

	return pPlayer->GetPlayerName();
}

//-----------------------------------------------------------------------------
// Purpose: Formats a localized timeline title string into a static ANSI buffer.
//-----------------------------------------------------------------------------
static const char *GetLocalizedTitleString( const char *pszToken, const char *pszArg1, const char *pszArg2 )
{
	static char szTitleString[256];
	szTitleString[0] = '\0';

	if ( !g_pVGuiLocalize || !pszToken )
		return szTitleString;

	wchar_t wArg1[64] = {};
	wchar_t wArg2[64] = {};
	int nArgs = 0;

	if ( pszArg1 )
	{
		g_pVGuiLocalize->ConvertANSIToUnicode( pszArg1, wArg1, sizeof( wArg1 ) );
		++nArgs;
	}
	if ( pszArg2 )
	{
		g_pVGuiLocalize->ConvertANSIToUnicode( pszArg2, wArg2, sizeof( wArg2 ) );
		++nArgs;
	}

	if ( nArgs > 0 )
	{
		wchar_t wOut[512] = {};
		const wchar_t *pFmt = g_pVGuiLocalize->Find( pszToken );
		if ( !pFmt )
		{
			pFmt = g_pVGuiLocalize->FindSafe( pszToken );
		}
		g_pVGuiLocalize->ConstructString( wOut, sizeof( wOut ), pFmt, nArgs, wArg1, wArg2 );
		g_pVGuiLocalize->ConvertUnicodeToANSI( wOut, szTitleString, sizeof( szTitleString ) );
	}
	else
	{
		const wchar_t *pStr = g_pVGuiLocalize->FindSafe( pszToken );
		g_pVGuiLocalize->ConvertUnicodeToANSI( pStr, szTitleString, sizeof( szTitleString ) );
	}

	return szTitleString;
}

//-----------------------------------------------------------------------------
// Purpose: Formats a localized timeline event/description string into a static ANSI buffer.
//-----------------------------------------------------------------------------
static const char *GetLocalizedEventString( const char *pszToken, const char *pszArg1 )
{
	static char szEventString[256];
	szEventString[0] = '\0';

	if ( !g_pVGuiLocalize || !pszToken )
		return szEventString;

	if ( pszArg1 )
	{
		wchar_t wArg1[64] = {};
		wchar_t wOut[512] = {};
		g_pVGuiLocalize->ConvertANSIToUnicode( pszArg1, wArg1, sizeof( wArg1 ) );
		const wchar_t *pFmt = g_pVGuiLocalize->Find( pszToken );
		if ( !pFmt )
		{
			pFmt = g_pVGuiLocalize->FindSafe( pszToken );
		}
		g_pVGuiLocalize->ConstructString( wOut, sizeof( wOut ), pFmt, 1, wArg1 );
		g_pVGuiLocalize->ConvertUnicodeToANSI( wOut, szEventString, sizeof( szEventString ) );
	}
	else
	{
		const wchar_t *pStr = g_pVGuiLocalize->FindSafe( pszToken );
		g_pVGuiLocalize->ConvertUnicodeToANSI( pStr, szEventString, sizeof( szEventString ) );
	}

	return szEventString;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
static const char *GetAttackerDisplayName( C_TerrorPlayer *pAttacker, C_BaseEntity *pAttackerEnt )
{
	static char szAttackerName[32];
	szAttackerName[0] = '\0';

	if ( pAttacker )
	{
		V_strncpy( szAttackerName, GetPlayerNameOrBotClassName( pAttacker ), sizeof( szAttackerName ) );
		return szAttackerName;
	}

	const char *pszToken = "#L4D_Timeline_Recklessness";
	if ( pAttackerEnt )
	{
		C_Infected *pInfected = pAttackerEnt->MyInfectedPointer();
		if ( pInfected )
		{
			ZombieClassType zClass = pInfected->GetClass();
			if ( zClass == ZOMBIE_WITCH )
			{
				pszToken = "#L4D_Timeline_Witch";
			}
			else if ( zClass == ZOMBIE_NORMAL )
			{
				pszToken = "#L4D_Timeline_Common";
			}
		}
	}

	if ( g_pVGuiLocalize )
	{
		g_pVGuiLocalize->ConvertUnicodeToANSI( g_pVGuiLocalize->FindSafe( pszToken ), szAttackerName, sizeof( szAttackerName ) );
	}
	return szAttackerName;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
static const char *GetRoleSpecificEventString( const char *pszFormat, C_TerrorPlayer *pInitiator, C_TerrorPlayer *pReceiver, const char *pszOtherName )
{
	bool bInitiatorBot = ( pInitiator && pInitiator->GetTeamNumber() == TEAM_ZOMBIE && g_PR && g_PR->IsFakePlayer( pInitiator->entindex() ) );
	bool bReceiverBot = ( pReceiver && pReceiver->GetTeamNumber() == TEAM_ZOMBIE && g_PR && g_PR->IsFakePlayer( pReceiver->entindex() ) );

	C_BasePlayer *pLocal = C_BasePlayer::GetLocalPlayer();
	char szToken[256];

	if ( pLocal != pInitiator && pLocal != pReceiver )
	{
		const char *pszSuffix = "PVP";
		if ( bInitiatorBot )
			pszSuffix = "PVP_Bot_Initiator";
		else if ( bReceiverBot )
			pszSuffix = "PVP_Bot_Receiver";

		const char *pszInitName = pszOtherName ? pszOtherName : GetPlayerNameOrBotClassName( pInitiator );
		const char *pszRecvName = GetPlayerNameOrBotClassName( pReceiver );
		V_snprintf( szToken, sizeof( szToken ), pszFormat, pszSuffix );
		return GetLocalizedTitleString( szToken, pszInitName, pszRecvName );
	}

	const char *pszSuffix = ( pLocal == pInitiator ) ? "Initiator" : "Receiver";
	if ( bInitiatorBot )
		pszSuffix = "Bot_Initiator";
	else if ( bReceiverBot )
		pszSuffix = "Bot_Receiver";

	V_snprintf( szToken, sizeof( szToken ), pszFormat, pszSuffix );

	if ( pLocal == pInitiator )
	{
		return GetLocalizedTitleString( szToken, GetPlayerNameOrBotClassName( pReceiver ), NULL );
	}

	const char *pszInitName = pszOtherName ? pszOtherName : GetPlayerNameOrBotClassName( pInitiator );
	return GetLocalizedTitleString( szToken, pszInitName, NULL );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
static void AddTimelineEvent_Internal( IGameEvent *event, const char *pszIcon, const char *pszTitleFormat, const char *pszInitiatorKey, const char *pszReceiverKey )
{
	ISteamTimeline *pTimeline = GetSteamTimeline();
	if ( !pTimeline || !event )
		return;

	C_TerrorPlayer *pInitiator = ToTerrorPlayer( UTIL_PlayerByUserId( event->GetInt( pszInitiatorKey ) ) );
	C_TerrorPlayer *pReceiver = ToTerrorPlayer( UTIL_PlayerByUserId( event->GetInt( pszReceiverKey ) ) );
	if ( !pInitiator || !pReceiver )
		return;

	if ( !ShouldRecordEvent( pInitiator, pReceiver ) )
		return;

	const char *pszTitle = GetRoleSpecificEventString( pszTitleFormat, pInitiator, pReceiver, NULL );
	pTimeline->AddTimelineEvent( pszIcon, pszTitle, "", GetEventPriority( pInitiator, pReceiver ), 0.0f, 0.0f, k_ETimelineEventClipPriority_Standard );
}

//-----------------------------------------------------------------------------
// Purpose: Updates Steam Timeline tooltip with current campaign/chapter name.
//-----------------------------------------------------------------------------
static void UpdateGameState()
{
	ISteamTimeline *pTimeline = GetSteamTimeline();
	if ( !pTimeline )
		return;

	KeyValues *pMissionInfo = NULL;
	KeyValues *pChapterInfo = CTerrorGameRules::GetMissionCurrentMap( &pMissionInfo );

	wchar_t wszMissionTitle[256] = {};
	wchar_t wszChapterName[256] = {};
	const wchar_t *pMissionTitle = NULL;
	const wchar_t *pChapterName = NULL;

	if ( pMissionInfo && g_pVGuiLocalize )
	{
		const char *pszTitle = pMissionInfo->GetString( "DisplayTitle", "" );
		pMissionTitle = g_pVGuiLocalize->Find( pszTitle );
		if ( !pMissionTitle )
		{
			g_pVGuiLocalize->ConvertANSIToUnicode( pszTitle, wszMissionTitle, sizeof( wszMissionTitle ) );
			pMissionTitle = wszMissionTitle;
		}
	}

	if ( pChapterInfo && g_pVGuiLocalize )
	{
		const char *pszName = pChapterInfo->GetString( "DisplayName", "" );
		pChapterName = g_pVGuiLocalize->Find( pszName );
		if ( !pChapterName )
		{
			g_pVGuiLocalize->ConvertANSIToUnicode( pszName, wszChapterName, sizeof( wszChapterName ) );
			pChapterName = wszChapterName;
		}
	}

	const wchar_t *pFinalState = L"";
	wchar_t wszCombined[512] = {};
	if ( pMissionTitle && pChapterName && g_pVGuiLocalize )
	{
		const wchar_t *pFmt = g_pVGuiLocalize->Find( "#L4D_Timeline_State" );
		if ( pFmt )
		{
			g_pVGuiLocalize->ConstructString( wszCombined, sizeof( wszCombined ), pFmt, 2, pMissionTitle, pChapterName );
			pFinalState = wszCombined;
		}
		else
		{
			pFinalState = pMissionTitle;
		}
	}
	else if ( pMissionTitle )
	{
		pFinalState = pMissionTitle;
	}

	char szState[128] = "";
	if ( g_pVGuiLocalize )
	{
		g_pVGuiLocalize->ConvertUnicodeToANSI( pFinalState, szState, sizeof( szState ) );
	}
	pTimeline->SetTimelineTooltip( szState, 0.0f );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
class L4DSteamVideo : public CAutoGameSystem, public CGameEventListener
{
public:
	L4DSteamVideo() : CAutoGameSystem( "L4DSteamVideo" ), m_bInitialized( false )
	{
	}

	virtual bool Init();
	virtual void Shutdown();
	virtual void FireGameEvent( IGameEvent *event );

private:
	bool m_bInitialized;
};

static L4DSteamVideo g_L4DSteamVideo;

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool L4DSteamVideo::Init()
{
	ISteamTimeline *pTimeline = GetSteamTimeline();
	if ( !pTimeline )
		return true;

	pTimeline->SetTimelineGameMode( k_ETimelineGameMode_Staging );

	ListenForGameEvent( "player_connect_full" );
	ListenForGameEvent( "vote_passed" );
	ListenForGameEvent( "player_incapacitated" );
	ListenForGameEvent( "revive_success" );
	ListenForGameEvent( "heal_success" );
	ListenForGameEvent( "player_death" );
	ListenForGameEvent( "defibrillator_used" );
	ListenForGameEvent( "survivor_rescued" );
	ListenForGameEvent( "witch_killed" );
	ListenForGameEvent( "tank_spawn" );
	ListenForGameEvent( "tank_killed" );
	ListenForGameEvent( "choke_start" );
	ListenForGameEvent( "lunge_pounce" );
	ListenForGameEvent( "jockey_ride" );
	ListenForGameEvent( "charger_carry_start" );
	ListenForGameEvent( "player_now_it" );
	ListenForGameEvent( "versus_round_start" );
	ListenForGameEvent( "versus_match_finished" );
	ListenForGameEvent( "player_left_start_area" );
	ListenForGameEvent( "finale_start" );
	ListenForGameEvent( "finale_vehicle_ready" );
	ListenForGameEvent( "finale_vehicle_leaving" );
	ListenForGameEvent( "round_start" );
	ListenForGameEvent( "round_end" );
	ListenForGameEvent( "survival_round_start" );
	ListenForGameEvent( "survival_goal_reached" );
	ListenForGameEvent( "scavenge_round_start" );
	ListenForGameEvent( "scavenge_round_halftime" );
	ListenForGameEvent( "scavenge_match_finished" );
	ListenForGameEvent( "begin_scavenge_overtime" );
	ListenForGameEvent( "gascan_pour_completed" );

	m_bInitialized = true;
	return true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void L4DSteamVideo::Shutdown()
{
	if ( m_bInitialized )
	{
		StopListeningForAllEvents();
		m_bInitialized = false;
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void L4DSteamVideo::FireGameEvent( IGameEvent *event )
{
	if ( !m_bInitialized || !event )
		return;

	ISteamTimeline *pTimeline = GetSteamTimeline();
	if ( !pTimeline )
		return;

	const char *pszEventName = event->GetName();

	if ( V_strcmp( pszEventName, "player_incapacitated" ) == 0 )
	{
		C_TerrorPlayer *pAttacker = ToTerrorPlayer( UTIL_PlayerByUserId( event->GetInt( "attacker" ) ) );
		C_TerrorPlayer *pVictim = ToTerrorPlayer( UTIL_PlayerByUserId( event->GetInt( "userid" ) ) );
		if ( !pVictim || pVictim->GetTeamNumber() != TEAM_SURVIVOR )
			return;

		C_BaseEntity *pAttackerEnt = C_BaseEntity::Instance( event->GetInt( "attackerentid" ) );
		const char *pszAttacker = GetAttackerDisplayName( pAttacker, pAttackerEnt );
		const char *pszTitle = GetRoleSpecificEventString( "#L4D_Timeline_Incap_%s", pAttacker, pVictim, pszAttacker );
		pTimeline->AddTimelineEvent( "steam_invalid", pszTitle, "", GetEventPriority( pAttacker, pVictim ), 0.0f, 0.0f, k_ETimelineEventClipPriority_Standard );
	}
	else if ( V_strcmp( pszEventName, "revive_success" ) == 0 )
	{
		AddTimelineEvent_Internal( event, "steam_wrench", "#L4D_Timeline_Revive_%s", "userid", "subject" );
	}
	else if ( V_strcmp( pszEventName, "heal_success" ) == 0 )
	{
		C_TerrorPlayer *pHealer = ToTerrorPlayer( UTIL_PlayerByUserId( event->GetInt( "userid" ) ) );
		C_TerrorPlayer *pPatient = ToTerrorPlayer( UTIL_PlayerByUserId( event->GetInt( "subject" ) ) );
		if ( !ShouldRecordEvent( pHealer, pPatient ) )
			return;

		const char *pszTitle = NULL;
		if ( IsLocalPlayerInvolved( pHealer, pPatient ) )
		{
			if ( pHealer == pPatient )
			{
				pszTitle = GetLocalizedTitleString( "#L4D_Timeline_Healed_Self", NULL, NULL );
			}
			else
			{
				pszTitle = GetRoleSpecificEventString( "#L4D_Timeline_Healed_%s", pHealer, pPatient, NULL );
			}
		}
		else
		{
			if ( pHealer == pPatient )
			{
				pszTitle = GetLocalizedTitleString( "#L4D_Timeline_Healed_Self_Other", GetPlayerNameOrBotClassName( pHealer ), NULL );
			}
			else
			{
				pszTitle = GetLocalizedTitleString( "#L4D_Timeline_Healed_PVP", GetPlayerNameOrBotClassName( pHealer ), GetPlayerNameOrBotClassName( pPatient ) );
			}
		}

		pTimeline->AddTimelineEvent( "steam_heart", pszTitle, "", GetEventPriority( pHealer, pPatient ), 0.0f, 0.0f, k_ETimelineEventClipPriority_Standard );
	}
	else if ( V_strcmp( pszEventName, "player_death" ) == 0 )
	{
		C_TerrorPlayer *pAttacker = ToTerrorPlayer( UTIL_PlayerByUserId( event->GetInt( "attacker" ) ) );
		C_TerrorPlayer *pVictim = ToTerrorPlayer( UTIL_PlayerByUserId( event->GetInt( "userid" ) ) );
		if ( !pVictim )
			return;

		bool bVictimIsBot = event->GetBool( "victimisbot" );
		int eClip = bVictimIsBot ? k_ETimelineEventClipPriority_Standard : k_ETimelineEventClipPriority_Featured;
		C_BaseEntity *pAttackerEnt = C_BaseEntity::Instance( event->GetInt( "attackerentid" ) );
		const char *pszAttacker = GetAttackerDisplayName( pAttacker, pAttackerEnt );
		const char *pszTitle = GetRoleSpecificEventString( "#L4D_Timeline_Kill_%s", pAttacker, pVictim, pszAttacker );
		const char *pszIcon = "steam_death";

		if ( !IsASurvivorTeam( pVictim->GetTeamNumber() ) )
		{
			pszIcon = "steam_attack";
			ZombieClassType zClass = pVictim->GetClass();
			if ( zClass == ZOMBIE_TANK )
			{
				pszTitle = GetLocalizedTitleString( "#L4D_Timeline_Kill_Tank", pszAttacker, NULL );
			}
			else
			{
				if ( !ShouldRecordEvent( pAttacker, pVictim ) )
					return;

				if ( zClass == ZOMBIE_BOOMER )
				{
					pszIcon = "steam_explosion";
				}
			}
		}

		pTimeline->AddTimelineEvent( pszIcon, pszTitle, "", GetEventPriority( pAttacker, pVictim ), 0.0f, 0.0f, eClip );
	}
	else if ( V_strcmp( pszEventName, "defibrillator_used" ) == 0 )
	{
		AddTimelineEvent_Internal( event, "steam_bolt", "#L4D_Timeline_Defib_%s", "userid", "subject" );
	}
	else if ( V_strcmp( pszEventName, "survivor_rescued" ) == 0 )
	{
		AddTimelineEvent_Internal( event, "steam_effect", "#L4D_Timeline_Rescue_%s", "rescuer", "victim" );
	}
	else if ( V_strcmp( pszEventName, "witch_killed" ) == 0 )
	{
		C_TerrorPlayer *pKiller = ToTerrorPlayer( UTIL_PlayerByUserId( event->GetInt( "userid" ) ) );
		if ( !pKiller )
			return;

		const char *pszTitle = NULL;
		if ( pKiller == C_BasePlayer::GetLocalPlayer() )
		{
			pszTitle = GetLocalizedTitleString( "#L4D_Timeline_Kill_Witch", NULL, NULL );
		}
		else
		{
			pszTitle = GetLocalizedTitleString( "#L4D_Timeline_Kill_Witch_Other", GetPlayerNameOrBotClassName( pKiller ), NULL );
		}

		pTimeline->AddTimelineEvent( "steam_attack", pszTitle, "", GetEventPriority( pKiller, NULL ), 0.0f, 0.0f, k_ETimelineEventClipPriority_Standard );
	}
	else if ( V_strcmp( pszEventName, "choke_start" ) == 0 )
	{
		AddTimelineEvent_Internal( event, "steam_combat", "#L4D_Timeline_Choke_%s", "userid", "victim" );
	}
	else if ( V_strcmp( pszEventName, "lunge_pounce" ) == 0 )
	{
		AddTimelineEvent_Internal( event, "steam_combat", "#L4D_Timeline_Pounce_%s", "userid", "victim" );
	}
	else if ( V_strcmp( pszEventName, "jockey_ride" ) == 0 )
	{
		AddTimelineEvent_Internal( event, "steam_combat", "#L4D_Timeline_Ride_%s", "userid", "victim" );
	}
	else if ( V_strcmp( pszEventName, "charger_carry_start" ) == 0 )
	{
		AddTimelineEvent_Internal( event, "steam_combat", "#L4D_Timeline_Carry_%s", "userid", "victim" );
	}
	else if ( V_strcmp( pszEventName, "player_now_it" ) == 0 )
	{
		AddTimelineEvent_Internal( event, "steam_combat", "#L4D_Timeline_Bile_%s", "attacker", "userid" );
	}
	else if ( V_strcmp( pszEventName, "tank_spawn" ) == 0 )
	{
		pTimeline->AddTimelineEvent( "steam_caution", GetLocalizedEventString( "#L4D_Timeline_Tank_Spawn", NULL ), "", 1000, 0.0f, 0.0f, k_ETimelineEventClipPriority_Standard );
	}
	else if ( V_strcmp( pszEventName, "gascan_pour_completed" ) == 0 )
	{
		if ( !TerrorGameRules() )
			return;

		C_TerrorPlayer *pPlayer = ToTerrorPlayer( UTIL_PlayerByUserId( event->GetInt( "userid" ) ) );
		if ( !pPlayer )
			return;

		int nGoal = TerrorGameRules()->GetScavengeItemsGoal();
		int nScore = TerrorGameRules()->GetScavengeTeamScore( TEAM_SURVIVOR );
		int nRemaining = MAX( 0, nGoal - ( nScore + 1 ) );

		CFmtStrN<256> fmtRemaining( "%d", nRemaining );
		const char *pszDesc = GetLocalizedEventString( "#L4D_Timeline_GasCan_Poured_Desc", fmtRemaining.Access() );

		const char *pszTitle = NULL;
		if ( pPlayer == C_BasePlayer::GetLocalPlayer() )
		{
			pszTitle = GetLocalizedTitleString( "#L4D_Timeline_GasCan_Poured_Title", NULL, NULL );
		}
		else
		{
			pszTitle = GetLocalizedTitleString( "#L4D_Timeline_GasCan_Poured_Title_Other", pPlayer->GetPlayerName(), NULL );
		}

		CFmtStrN<256> fmtIcon( "steam_%d", nRemaining );
		C_BasePlayer *pLocal = C_BasePlayer::GetLocalPlayer();
		uint32 nPriority = ( !pLocal || pLocal == pPlayer ) ? 1000 : 1;
		pTimeline->AddTimelineEvent( fmtIcon.Access(), pszTitle, pszDesc, nPriority, 0.0f, 0.0f, k_ETimelineEventClipPriority_Standard );
	}
	else if ( V_strcmp( pszEventName, "survival_goal_reached" ) == 0 )
	{
		const char *pszGoalName = event->GetString( "goalname", "" );
		const char *pszToken = "#L4D_Timeline_Survival_Record_Reached";
		const char *pszIcon = "steam_trophy";

		if ( V_strcmp( pszGoalName, "medal" ) == 0 )
		{
			pszToken = "#L4D_Timeline_Survival_Medal_Reached";
			pszIcon = "steam_achievement";
		}
		else if ( V_strcmp( pszGoalName, "nomedal" ) == 0 )
		{
			pszToken = "#L4D_Timeline_Survival_Goal_Reached";
			pszIcon = "steam_flag";
		}

		const char *pszTitle = GetLocalizedEventString( pszToken, NULL );
		pTimeline->AddTimelineEvent( pszIcon, pszTitle, "", 1000, 0.0f, 0.0f, k_ETimelineEventClipPriority_Standard );
	}
	else if ( V_strcmp( pszEventName, "vote_passed" ) == 0 )
	{
		char szTitle[128] = "";
		char szDesc[128] = "";

		if ( g_pVGuiLocalize )
		{
			g_pVGuiLocalize->ConvertUnicodeToANSI( g_pVGuiLocalize->FindSafe( "#L4d_vote_vote_passed" ), szTitle, sizeof( szTitle ) );

			const char *pszParam1 = event->GetString( "param1", "" );
			const char *pszDetails = event->GetString( "details", "" );

			if ( V_strlen( pszParam1 ) > 0 )
			{
				const wchar_t *pParam1W = NULL;
				wchar_t wszParam1[256] = {};
				if ( pszParam1[0] == '#' )
				{
					pParam1W = g_pVGuiLocalize->Find( pszParam1 );
					if ( !pParam1W )
					{
						pParam1W = g_pVGuiLocalize->FindSafe( pszParam1 );
					}
				}
				else
				{
					g_pVGuiLocalize->ConvertANSIToUnicode( pszParam1, wszParam1, sizeof( wszParam1 ) );
					pParam1W = wszParam1;
				}

				const wchar_t *pDetailsFmt = g_pVGuiLocalize->Find( pszDetails );
				if ( pDetailsFmt && pParam1W )
				{
					wchar_t wszCombined[512] = {};
					g_pVGuiLocalize->ConstructString( wszCombined, sizeof( wszCombined ), pDetailsFmt, 1, pParam1W );
					g_pVGuiLocalize->ConvertUnicodeToANSI( wszCombined, szDesc, sizeof( szDesc ) );
				}
				else
				{
					g_pVGuiLocalize->ConvertUnicodeToANSI( g_pVGuiLocalize->FindSafe( pszDetails ), szDesc, sizeof( szDesc ) );
				}
			}
			else
			{
				g_pVGuiLocalize->ConvertUnicodeToANSI( g_pVGuiLocalize->FindSafe( pszDetails ), szDesc, sizeof( szDesc ) );
			}
		}

		pTimeline->AddTimelineEvent( "steam_completed", szTitle, szDesc, 0, 0.0f, 0.0f, k_ETimelineEventClipPriority_Standard );
	}
	else if ( V_strcmp( pszEventName, "player_connect_full" ) == 0 || V_strcmp( pszEventName, "player_disconnect" ) == 0 )
	{
		C_BasePlayer *pLocal = C_BasePlayer::GetLocalPlayer();
		if ( pLocal && pLocal->GetUserID() == event->GetInt( "userid" ) )
		{
			UpdateGameState();
		}
	}
	else if ( V_strcmp( pszEventName, "versus_round_start" ) == 0 )
	{
		pTimeline->SetTimelineGameMode( k_ETimelineGameMode_Playing );
		pTimeline->SetTimelineTooltip( GetLocalizedEventString( "#L4D_Timeline_State_Versus_Round_Active", NULL ), 0.0f );
	}
	else if ( V_strcmp( pszEventName, "versus_match_finished" ) == 0 || V_strcmp( pszEventName, "round_end" ) == 0 )
	{
		pTimeline->SetTimelineGameMode( k_ETimelineGameMode_Staging );
		pTimeline->ClearTimelineTooltip( 0.0f );
	}
	else if ( V_strcmp( pszEventName, "player_left_start_area" ) == 0 || V_strcmp( pszEventName, "round_start" ) == 0 )
	{
		pTimeline->SetTimelineGameMode( k_ETimelineGameMode_Playing );
	}
	else if ( V_strcmp( pszEventName, "finale_start" ) == 0 )
	{
		pTimeline->SetTimelineTooltip( GetLocalizedEventString( "#L4D_Timeline_State_Finale", NULL ), 0.0f );
	}
	else if ( V_strcmp( pszEventName, "finale_vehicle_ready" ) == 0 )
	{
		pTimeline->SetTimelineTooltip( GetLocalizedEventString( "#L4D_Timeline_State_Finale_Vehicle_Ready", NULL ), 0.0f );
	}
	else if ( V_strcmp( pszEventName, "finale_vehicle_leaving" ) == 0 )
	{
		pTimeline->SetTimelineTooltip( GetLocalizedEventString( "#L4D_Timeline_State_Finale_Vehicle_Leaving", NULL ), 0.0f );
	}
	else if ( V_strcmp( pszEventName, "survival_round_start" ) == 0 )
	{
		pTimeline->SetTimelineGameMode( k_ETimelineGameMode_Playing );
		pTimeline->SetTimelineTooltip( GetLocalizedEventString( "#L4D_Timeline_State_Survival_Round_Active", NULL ), 0.0f );
		pTimeline->AddTimelineEvent( "steam_timer", GetLocalizedEventString( "#L4D_Timeline_State_Survival_Round_Start", NULL ), "", 1000, 0.0f, 0.0f, k_ETimelineEventClipPriority_Standard );
	}
	else if ( V_strcmp( pszEventName, "scavenge_round_start" ) == 0 )
	{
		pTimeline->SetTimelineGameMode( k_ETimelineGameMode_Playing );
		pTimeline->SetTimelineTooltip( GetLocalizedEventString( "#L4D_Timeline_State_Scavenge_Round_Active", NULL ), 0.0f );
		pTimeline->AddTimelineEvent( "steam_timer", GetLocalizedEventString( "#L4D_Timeline_State_Scavenge_Round_Start", NULL ), "", 1000, 0.0f, 0.0f, k_ETimelineEventClipPriority_Standard );
	}
	else if ( V_strcmp( pszEventName, "scavenge_round_halftime" ) == 0 )
	{
		pTimeline->AddTimelineEvent( "steam_transfer", GetLocalizedEventString( "#L4D_Timeline_Scavenge_Team_Swap", NULL ), "", 1000, 0.0f, 0.0f, k_ETimelineEventClipPriority_Standard );
	}
	else if ( V_strcmp( pszEventName, "scavenge_match_finished" ) == 0 )
	{
		pTimeline->SetTimelineGameMode( k_ETimelineGameMode_Staging );
	}
}
