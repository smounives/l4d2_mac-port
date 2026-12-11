// ALL SKIP STATEMENTS THAT AFFECT THIS SHADER!!!
// ( $DOWATERFOG == 0 ) && ( $DOPIXELFOG && $HARDWAREFOGBLEND )
// defined $LIGHTING_PREVIEW && defined $FASTPATH && $LIGHTING_PREVIEW && $FASTPATH
#include "shaderlib/cshader.h"
class infected_vs30_Static_Index
{
private:
	int m_nWOUNDED;
#ifdef _DEBUG
	bool m_bWOUNDED;
#endif
public:
	void SetWOUNDED( int i )
	{
		Assert( i >= 0 && i <= 1 );
		m_nWOUNDED = i;
#ifdef _DEBUG
		m_bWOUNDED = true;
#endif
	}
	void SetWOUNDED( bool i )
	{
		Assert( ( i ? 1 : 0 ) >= 0 && ( i ? 1 : 0 ) <= 1 );
		m_nWOUNDED = i ? 1 : 0;
#ifdef _DEBUG
		m_bWOUNDED = true;
#endif
	}
private:
	int m_nDEPTHONLY;
#ifdef _DEBUG
	bool m_bDEPTHONLY;
#endif
public:
	void SetDEPTHONLY( int i )
	{
		Assert( i >= 0 && i <= 1 );
		m_nDEPTHONLY = i;
#ifdef _DEBUG
		m_bDEPTHONLY = true;
#endif
	}
	void SetDEPTHONLY( bool i )
	{
		Assert( ( i ? 1 : 0 ) >= 0 && ( i ? 1 : 0 ) <= 1 );
		m_nDEPTHONLY = i ? 1 : 0;
#ifdef _DEBUG
		m_bDEPTHONLY = true;
#endif
	}
private:
	int m_nHALFLAMBERT;
#ifdef _DEBUG
	bool m_bHALFLAMBERT;
#endif
public:
	void SetHALFLAMBERT( int i )
	{
		Assert( i >= 0 && i <= 1 );
		m_nHALFLAMBERT = i;
#ifdef _DEBUG
		m_bHALFLAMBERT = true;
#endif
	}
	void SetHALFLAMBERT( bool i )
	{
		Assert( ( i ? 1 : 0 ) >= 0 && ( i ? 1 : 0 ) <= 1 );
		m_nHALFLAMBERT = i ? 1 : 0;
#ifdef _DEBUG
		m_bHALFLAMBERT = true;
#endif
	}
private:
	int m_nBUMP;
#ifdef _DEBUG
	bool m_bBUMP;
#endif
public:
	void SetBUMP( int i )
	{
		Assert( i >= 0 && i <= 1 );
		m_nBUMP = i;
#ifdef _DEBUG
		m_bBUMP = true;
#endif
	}
	void SetBUMP( bool i )
	{
		Assert( ( i ? 1 : 0 ) >= 0 && ( i ? 1 : 0 ) <= 1 );
		m_nBUMP = i ? 1 : 0;
#ifdef _DEBUG
		m_bBUMP = true;
#endif
	}
private:
	int m_nDOPIXELFOG;
#ifdef _DEBUG
	bool m_bDOPIXELFOG;
#endif
public:
	void SetDOPIXELFOG( int i )
	{
		Assert( i >= 0 && i <= 0 );
		m_nDOPIXELFOG = i;
#ifdef _DEBUG
		m_bBUMP = false;
#endif // _DEBUG
		m_nBUMP = 0;
#ifdef _DEBUG
		m_bDOPIXELFOG = true;
#endif
	}
	void SetDOPIXELFOG( bool i )
	{
		Assert( ( i ? 1 : 0 ) >= 0 && ( i ? 1 : 0 ) <= 0 );
		m_nDOPIXELFOG = i ? 1 : 0;
#ifdef _DEBUG
		m_bDOPIXELFOG = true;
#endif
	}
private:
	int m_nHARDWAREFOGBLEND;
#ifdef _DEBUG
	bool m_bHARDWAREFOGBLEND;
#endif
public:
	void SetHARDWAREFOGBLEND( int i )
	{
		Assert( i >= 0 && i <= 0 );
		m_nHARDWAREFOGBLEND = i;
#ifdef _DEBUG
		m_bHARDWAREFOGBLEND = true;
#endif
	}
	void SetHARDWAREFOGBLEND( bool i )
	{
		Assert( ( i ? 1 : 0 ) >= 0 && ( i ? 1 : 0 ) <= 0 );
		m_nHARDWAREFOGBLEND = i ? 1 : 0;
#ifdef _DEBUG
		m_bHARDWAREFOGBLEND = true;
#endif
	}
public:
	// CONSTRUCTOR
	infected_vs30_Static_Index( IShaderShadow *pShaderShadow, IMaterialVar **params )
	{
#ifdef _DEBUG
		m_bWOUNDED = false;
#endif // _DEBUG
		m_nWOUNDED = 0;
#ifdef _DEBUG
		m_bDEPTHONLY = false;
#endif // _DEBUG
		m_nDEPTHONLY = 0;
#ifdef _DEBUG
		m_bHALFLAMBERT = false;
#endif // _DEBUG
		m_nHALFLAMBERT = 0;
#ifdef _DEBUG
		m_bDOPIXELFOG = true;
#endif // _DEBUG
		m_nDOPIXELFOG = 0; ;
#ifdef _DEBUG
		m_bHARDWAREFOGBLEND = true;
#endif // _DEBUG
		m_nHARDWAREFOGBLEND = 0 ;
	}
	int GetIndex()
	{
		// Asserts to make sure that we aren't using any skipped combinations.
		// Asserts to make sure that we are setting all of the combination vars.
#ifdef _DEBUG
		bool bAllStaticVarsDefined = m_bWOUNDED && m_bDEPTHONLY && m_bHALFLAMBERT && m_bBUMP && m_bDOPIXELFOG && m_bHARDWAREFOGBLEND;
		Assert( bAllStaticVarsDefined );
#endif // _DEBUG
		return ( 4 * m_nWOUNDED ) + ( 8 * m_nDEPTHONLY ) + ( 16 * m_nHALFLAMBERT ) + ( 32 * m_nBUMP ) + ( 64 * m_nDOPIXELFOG ) + ( 64 * m_nHARDWAREFOGBLEND ) + 0;
	}
};
#define shaderStaticTest_infected_vs30 vsh_forgot_to_set_static_WOUNDED + vsh_forgot_to_set_static_DEPTHONLY + vsh_forgot_to_set_static_HALFLAMBERT + vsh_forgot_to_set_static_BUMP + 0
class infected_vs30_Dynamic_Index
{
private:
	int m_nCOMPRESSED_VERTS;
#ifdef _DEBUG
	bool m_bCOMPRESSED_VERTS;
#endif
public:
	void SetCOMPRESSED_VERTS( int i )
	{
		Assert( i >= 0 && i <= 0 );
		m_nCOMPRESSED_VERTS = i;
#ifdef _DEBUG
		m_bCOMPRESSED_VERTS = true;
#endif
	}
	void SetCOMPRESSED_VERTS( bool i )
	{
		Assert( ( i ? 1 : 0 ) >= 0 && ( i ? 1 : 0 ) <= 0 );
		m_nCOMPRESSED_VERTS = i ? 1 : 0;
#ifdef _DEBUG
		m_bCOMPRESSED_VERTS = true;
#endif
	}
private:
	int m_nDOWATERFOG;
#ifdef _DEBUG
	bool m_bDOWATERFOG;
#endif
public:
	void SetDOWATERFOG( int i )
	{
		Assert( i >= 0 && i <= 0 );
		m_nDOWATERFOG = i;
#ifdef _DEBUG
		m_bDOWATERFOG = true;
#endif
	}
	void SetDOWATERFOG( bool i )
	{
		Assert( ( i ? 1 : 0 ) >= 0 && ( i ? 1 : 0 ) <= 0 );
		m_nDOWATERFOG = i ? 1 : 0;
#ifdef _DEBUG
		m_bDOWATERFOG = true;
#endif
	}
private:
	int m_nSKINNING;
#ifdef _DEBUG
	bool m_bSKINNING;
#endif
public:
	void SetSKINNING( int i )
	{
		Assert( i >= 0 && i <= 1 );
		m_nSKINNING = i;
#ifdef _DEBUG
		m_bSKINNING = true;
#endif
	}
	void SetSKINNING( bool i )
	{
		Assert( ( i ? 1 : 0 ) >= 0 && ( i ? 1 : 0 ) <= 1 );
		m_nSKINNING = i ? 1 : 0;
#ifdef _DEBUG
		m_bSKINNING = true;
#endif
	}
private:
	int m_nSTATICLIGHT;
#ifdef _DEBUG
	bool m_bSTATICLIGHT;
#endif
public:
	void SetSTATICLIGHT( int i )
	{
		Assert( i >= 0 && i <= 1 );
		m_nSTATICLIGHT = i;
#ifdef _DEBUG
		m_bSTATICLIGHT = true;
#endif
	}
	void SetSTATICLIGHT( bool i )
	{
		Assert( ( i ? 1 : 0 ) >= 0 && ( i ? 1 : 0 ) <= 1 );
		m_nSTATICLIGHT = i ? 1 : 0;
#ifdef _DEBUG
		m_bSTATICLIGHT = true;
#endif
	}
public:
	// CONSTRUCTOR
	infected_vs30_Dynamic_Index( IShaderDynamicAPI *pShaderAPI )
	{
#ifdef _DEBUG
		m_bCOMPRESSED_VERTS = false;
#endif // _DEBUG
		m_nCOMPRESSED_VERTS = 0;
#ifdef _DEBUG
		m_bDOWATERFOG = true;
#endif // _DEBUG
		m_nDOWATERFOG = 0; ;
#ifdef _DEBUG
		m_bSKINNING = false;
#endif // _DEBUG
		m_nSKINNING = 0;
#ifdef _DEBUG
		m_bSTATICLIGHT = false;
#endif // _DEBUG
		m_nSTATICLIGHT = 0;
	}
	int GetIndex()
	{
		// Asserts to make sure that we aren't using any skipped combinations.
		// Asserts to make sure that we are setting all of the combination vars.
#ifdef _DEBUG
		bool bAllDynamicVarsDefined = m_bCOMPRESSED_VERTS && m_bDOWATERFOG && m_bSKINNING && m_bSTATICLIGHT;
		Assert( bAllDynamicVarsDefined );
#endif // _DEBUG
		return ( 1 * m_nCOMPRESSED_VERTS ) + ( 1 * m_nDOWATERFOG ) + ( 1 * m_nSKINNING ) + ( 2 * m_nSTATICLIGHT ) + 0;
	}
};
#define shaderDynamicTest_infected_vs30 vsh_forgot_to_set_dynamic_COMPRESSED_VERTS + vsh_forgot_to_set_dynamic_SKINNING + vsh_forgot_to_set_dynamic_STATICLIGHT + 0

static const ShaderComboInformation_t s_DynamicComboArray_infected_vs30[4] = 
{
	{ "COMPRESSED_VERTS", 0, 0 },
	{ "DOWATERFOG", 0, 0 },
	{ "SKINNING", 0, 1 },
	{ "STATICLIGHT", 0, 1 },
};

static const ShaderComboInformation_t s_StaticComboArray_infected_vs30[6] = 
{
	{ "WOUNDED", 0, 1 },
	{ "DEPTHONLY", 0, 1 },
	{ "HALFLAMBERT", 0, 1 },
	{ "BUMP", 0, 1 },
	{ "DOPIXELFOG", 0, 0 },
	{ "HARDWAREFOGBLEND", 0, 0 },
};
static const ShaderComboSemantics_t infected_vs30_combos =
{
	"infected_vs30", s_DynamicComboArray_infected_vs30, 4, s_StaticComboArray_infected_vs30, 6 
};

class ConstructMe_infected_vs30
{
public:
	ConstructMe_infected_vs30()
	{
		GetShaderDLL()->AddShaderComboInformation( &infected_vs30_combos );
	}
};

static ConstructMe_infected_vs30 s_ConstructMe_infected_vs30;
