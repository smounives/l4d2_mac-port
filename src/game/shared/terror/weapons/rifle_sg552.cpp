//========= Copyright © 1996-2009, Valve Corporation, All rights reserved. ============//
//
// Purpose:
//
// $NoKeywords: $
//=====================================================================================//

#include "cbase.h"
#include "rifle_sg552.h"
#include "terrorgamerules.h"

// NOTE: This has to be the last file included!
#include "tier0/memdbgon.h"


//--------------------------------------------------------------------------------------------------------

IMPLEMENT_NETWORKCLASS_ALIASED( Rifle_SG552, DT_Rifle_SG552 )

BEGIN_NETWORK_TABLE( CRifle_SG552, DT_Rifle_SG552 )
END_NETWORK_TABLE()

#ifdef CLIENT_DLL
BEGIN_PREDICTION_DATA( CRifle_SG552 )
END_PREDICTION_DATA()
#else
BEGIN_DATADESC( CRifle_SG552 )
END_DATADESC()
#endif

acttable_t CRifle_SG552::m_acttable[] =
{
	{ ACT_IDLE, ACT_IDLE_RIFLE, false },
	{ ACT_CROUCHIDLE, ACT_CROUCHIDLE_RIFLE, false },
	{ ACT_RUN_CROUCH, ACT_RUN_CROUCH_RIFLE, false },
	{ ACT_WALK, ACT_WALK_RIFLE, false },
	{ ACT_RUN, ACT_RUN_RIFLE, false },
	{ ACT_IDLE_INJURED, ACT_IDLE_INJURED_RIFLE, false },
	{ ACT_WALK_INJURED, ACT_WALK_INJURED_RIFLE, false },
	{ ACT_RUN_INJURED, ACT_RUN_INJURED_RIFLE, false },
	{ ACT_IDLE_CALM, ACT_IDLE_CALM_RIFLE, false },
	{ ACT_WALK_CALM, ACT_WALK_CALM_RIFLE, false },
	{ ACT_RUN_CALM, ACT_RUN_CALM_RIFLE, false },
	{ ACT_JUMP, ACT_JUMP_RIFLE, false },
};

IMPLEMENT_ACTTABLE( CRifle_SG552 );

LINK_ENTITY_TO_CLASS( weapon_rifle_sg552, CRifle_SG552 );
PRECACHE_WEAPON_REGISTER_CONDITIONAL( weapon_rifle_sg552 );

Activity CRifle_SG552::WeaponTranslateMainActivity( Activity actDesired )
{
	if ( IsOwnerZoomed() )
	{
		switch ( actDesired )
		{
		case ACT_IDLE:
			return ACT_IDLE_SNIPER_MILITARYZOOMED;
		case ACT_RUN:
			return ACT_WALK_SNIPER_MILITARY;
		case ACT_CROUCHIDLE:
			return ACT_CROUCHIDLE_SNIPER_MILITARYZOOMED;
		case ACT_IDLE_INJURED:
			return ACT_IDLE_INJURED_SNIPER_MILITARYZOOMED;
		}
	}

	return BaseClass::WeaponTranslateMainActivity( actDesired );
}

//--------------------------------------------------------------------------------------------------------
Activity CRifle_SG552::TranslateViewmodelActivity( Activity vmActivity ) const
{
	switch( vmActivity )
	{
	case ACT_VM_PRIMARYATTACK:
		return ACT_VM_PRIMARYATTACK_LAYER;
	}

	// Skip base sniper rifle
	return CTerrorGun::TranslateViewmodelActivity( vmActivity );
}

bool CRifle_SG552::IsFullyAutomatic( void ) const
{
	return true;
}

float CRifle_SG552::GetRateOfFire( void ) const
{
	if ( IsOwnerZoomed() )
	{
		return 0.135f;
	}

	return BaseClass::GetRateOfFire();
}

// slower fire rate when zoomed