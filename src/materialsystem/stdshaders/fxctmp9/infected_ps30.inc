// ALL SKIP STATEMENTS THAT AFFECT THIS SHADER!!!
// ( $FLASHLIGHT == 0 ) && ( $FLASHLIGHTSHADOWS == 1 )
// ( $FLASHLIGHT == 0 ) && ( $UBERLIGHT == 1 )	
// ( $DEPTHONLY == 1 ) && ( $NUM_LIGHTS > 0 )
// ( $DEPTHONLY == 1 ) && ( $FLASHLIGHTSHADOWS == 1 )
// ( $FLASHLIGHT == 1 ) && ( $NUM_LIGHTS > 0 )	
// defined $LIGHTING_PREVIEW && defined $FASTPATHENVMAPTINT && $LIGHTING_PREVIEW && $FASTPATHENVMAPTINT
// defined $LIGHTING_PREVIEW && defined $FASTPATHENVMAPCONTRAST && $LIGHTING_PREVIEW && $FASTPATHENVMAPCONTRAST
// defined $LIGHTING_PREVIEW && defined $FASTPATH && $LIGHTING_PREVIEW && $FASTPATH
// ($FLASHLIGHT || $FLASHLIGHTSHADOWS) && $LIGHTING_PREVIEW
// defined $LIGHTING_PREVIEW && ( $LIGHTING_PREVIEW == 2 )
// ( $DETAIL_BLEND_MODE == 1 ) || ( $DETAIL_BLEND_MODE == 4 ) || ( $DETAIL_BLEND_MODE == 6 )
// defined $LIGHTING_PREVIEW && defined $FASTPATHENVMAPTINT && $LIGHTING_PREVIEW && $FASTPATHENVMAPTINT
// defined $LIGHTING_PREVIEW && defined $FASTPATHENVMAPCONTRAST && $LIGHTING_PREVIEW && $FASTPATHENVMAPCONTRAST
// defined $LIGHTING_PREVIEW && defined $FASTPATH && $LIGHTING_PREVIEW && $FASTPATH
// ($FLASHLIGHT || $FLASHLIGHTSHADOWS) && $LIGHTING_PREVIEW
// defined $LIGHTING_PREVIEW && ( $LIGHTING_PREVIEW == 2 )
// ( $DETAIL_BLEND_MODE == 1 ) || ( $DETAIL_BLEND_MODE == 4 ) || ( $DETAIL_BLEND_MODE == 6 )
// defined $LIGHTING_PREVIEW && defined $FASTPATHENVMAPTINT && $LIGHTING_PREVIEW && $FASTPATHENVMAPTINT
// defined $LIGHTING_PREVIEW && defined $FASTPATHENVMAPCONTRAST && $LIGHTING_PREVIEW && $FASTPATHENVMAPCONTRAST
// defined $LIGHTING_PREVIEW && defined $FASTPATH && $LIGHTING_PREVIEW && $FASTPATH
// ($FLASHLIGHT || $FLASHLIGHTSHADOWS) && $LIGHTING_PREVIEW
// defined $LIGHTING_PREVIEW && ( $LIGHTING_PREVIEW == 2 )
// ( $DETAIL_BLEND_MODE == 1 ) || ( $DETAIL_BLEND_MODE == 4 ) || ( $DETAIL_BLEND_MODE == 6 )
#include "shaderlib/cshader.h"
class infected_ps30_Static_Index
{
private:
	int m_nFLASHLIGHT;
#ifdef _DEBUG
	bool m_bFLASHLIGHT;
#endif
public:
	void SetFLASHLIGHT( int i )
	{
		Assert( i >= 0 && i <= 1 );
		m_nFLASHLIGHT = i;
#ifdef _DEBUG
		m_bFLASHLIGHT = true;
#endif
	}
	void SetFLASHLIGHT( bool i )
	{
		Assert( ( i ? 1 : 0 ) >= 0 && ( i ? 1 : 0 ) <= 1 );
		m_nFLASHLIGHT = i ? 1 : 0;
#ifdef _DEBUG
		m_bFLASHLIGHT = true;
#endif
	}
private:
	int m_nFLASHLIGHTDEPTHFILTERMODE;
#ifdef _DEBUG
	bool m_bFLASHLIGHTDEPTHFILTERMODE;
#endif
public:
	void SetFLASHLIGHTDEPTHFILTERMODE( int i )
	{
		Assert( i >= 0 && i <= 2 );
		m_nFLASHLIGHTDEPTHFILTERMODE = i;
#ifdef _DEBUG
		m_bFLASHLIGHTDEPTHFILTERMODE = true;
#endif
	}
	void SetFLASHLIGHTDEPTHFILTERMODE( bool i )
	{
		Assert( ( i ? 1 : 0 ) >= 0 && ( i ? 1 : 0 ) <= 2 );
		m_nFLASHLIGHTDEPTHFILTERMODE = i ? 1 : 0;
#ifdef _DEBUG
		m_bFLASHLIGHTDEPTHFILTERMODE = true;
#endif
	}
private:
	int m_nDETAILTEXTURE;
#ifdef _DEBUG
	bool m_bDETAILTEXTURE;
#endif
public:
	void SetDETAILTEXTURE( int i )
	{
		Assert( i >= 0 && i <= 1 );
		m_nDETAILTEXTURE = i;
#ifdef _DEBUG
		m_bDETAILTEXTURE = true;
#endif
	}
	void SetDETAILTEXTURE( bool i )
	{
		Assert( ( i ? 1 : 0 ) >= 0 && ( i ? 1 : 0 ) <= 1 );
		m_nDETAILTEXTURE = i ? 1 : 0;
#ifdef _DEBUG
		m_bDETAILTEXTURE = true;
#endif
	}
private:
	int m_nWORLD_NORMAL;
#ifdef _DEBUG
	bool m_bWORLD_NORMAL;
#endif
public:
	void SetWORLD_NORMAL( int i )
	{
		Assert( i >= 0 && i <= 1 );
		m_nWORLD_NORMAL = i;
#ifdef _DEBUG
		m_bWORLD_NORMAL = true;
#endif
	}
	void SetWORLD_NORMAL( bool i )
	{
		Assert( ( i ? 1 : 0 ) >= 0 && ( i ? 1 : 0 ) <= 1 );
		m_nWORLD_NORMAL = i ? 1 : 0;
#ifdef _DEBUG
		m_bWORLD_NORMAL = true;
#endif
	}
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
	int m_nBURNDETAILTEXTURE;
#ifdef _DEBUG
	bool m_bBURNDETAILTEXTURE;
#endif
public:
	void SetBURNDETAILTEXTURE( int i )
	{
		Assert( i >= 0 && i <= 1 );
		m_nBURNDETAILTEXTURE = i;
#ifdef _DEBUG
		m_bBURNDETAILTEXTURE = true;
#endif
	}
	void SetBURNDETAILTEXTURE( bool i )
	{
		Assert( ( i ? 1 : 0 ) >= 0 && ( i ? 1 : 0 ) <= 1 );
		m_nBURNDETAILTEXTURE = i ? 1 : 0;
#ifdef _DEBUG
		m_bBURNDETAILTEXTURE = true;
#endif
	}
private:
	int m_nEYEGLOW;
#ifdef _DEBUG
	bool m_bEYEGLOW;
#endif
public:
	void SetEYEGLOW( int i )
	{
		Assert( i >= 0 && i <= 1 );
		m_nEYEGLOW = i;
#ifdef _DEBUG
		m_bEYEGLOW = true;
#endif
	}
	void SetEYEGLOW( bool i )
	{
		Assert( ( i ? 1 : 0 ) >= 0 && ( i ? 1 : 0 ) <= 1 );
		m_nEYEGLOW = i ? 1 : 0;
#ifdef _DEBUG
		m_bEYEGLOW = true;
#endif
	}
private:
	int m_nTRANSLUCENT;
#ifdef _DEBUG
	bool m_bTRANSLUCENT;
#endif
public:
	void SetTRANSLUCENT( int i )
	{
		Assert( i >= 0 && i <= 1 );
		m_nTRANSLUCENT = i;
#ifdef _DEBUG
		m_bTRANSLUCENT = true;
#endif
	}
	void SetTRANSLUCENT( bool i )
	{
		Assert( ( i ? 1 : 0 ) >= 0 && ( i ? 1 : 0 ) <= 1 );
		m_nTRANSLUCENT = i ? 1 : 0;
#ifdef _DEBUG
		m_bTRANSLUCENT = true;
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
	int m_nDISABLEVARIATION;
#ifdef _DEBUG
	bool m_bDISABLEVARIATION;
#endif
public:
	void SetDISABLEVARIATION( int i )
	{
		Assert( i >= 0 && i <= 1 );
		m_nDISABLEVARIATION = i;
#ifdef _DEBUG
		m_bDISABLEVARIATION = true;
#endif
	}
	void SetDISABLEVARIATION( bool i )
	{
		Assert( ( i ? 1 : 0 ) >= 0 && ( i ? 1 : 0 ) <= 1 );
		m_nDISABLEVARIATION = i ? 1 : 0;
#ifdef _DEBUG
		m_bDISABLEVARIATION = true;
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
	int m_nSHINYBLOOD;
#ifdef _DEBUG
	bool m_bSHINYBLOOD;
#endif
public:
	void SetSHINYBLOOD( int i )
	{
		Assert( i >= 0 && i <= 1 );
		m_nSHINYBLOOD = i;
#ifdef _DEBUG
		m_bSHINYBLOOD = true;
#endif
	}
	void SetSHINYBLOOD( bool i )
	{
		Assert( ( i ? 1 : 0 ) >= 0 && ( i ? 1 : 0 ) <= 1 );
		m_nSHINYBLOOD = i ? 1 : 0;
#ifdef _DEBUG
		m_bSHINYBLOOD = true;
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
		m_bDISABLEVARIATION = false;
#endif // _DEBUG
		m_nDISABLEVARIATION = 0;
#ifdef _DEBUG
		m_bHALFLAMBERT = false;
#endif // _DEBUG
		m_nHALFLAMBERT = 0;
#ifdef _DEBUG
		m_bSHINYBLOOD = false;
#endif // _DEBUG
		m_nSHINYBLOOD = 0;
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
public:
	// CONSTRUCTOR
	infected_ps30_Static_Index( IShaderShadow *pShaderShadow, IMaterialVar **params )
	{
#ifdef _DEBUG
		m_bFLASHLIGHT = false;
#endif // _DEBUG
		m_nFLASHLIGHT = 0;
#ifdef _DEBUG
		m_bFLASHLIGHTDEPTHFILTERMODE = false;
#endif // _DEBUG
		m_nFLASHLIGHTDEPTHFILTERMODE = 0;
#ifdef _DEBUG
		m_bDETAILTEXTURE = false;
#endif // _DEBUG
		m_nDETAILTEXTURE = 0;
#ifdef _DEBUG
		m_bWORLD_NORMAL = false;
#endif // _DEBUG
		m_nWORLD_NORMAL = 0;
#ifdef _DEBUG
		m_bWOUNDED = false;
#endif // _DEBUG
		m_nWOUNDED = 0;
#ifdef _DEBUG
		m_bDEPTHONLY = false;
#endif // _DEBUG
		m_nDEPTHONLY = 0;
#ifdef _DEBUG
		m_bBURNDETAILTEXTURE = false;
#endif // _DEBUG
		m_nBURNDETAILTEXTURE = 0;
#ifdef _DEBUG
		m_bEYEGLOW = false;
#endif // _DEBUG
		m_nEYEGLOW = 0;
#ifdef _DEBUG
		m_bTRANSLUCENT = false;
#endif // _DEBUG
		m_nTRANSLUCENT = 0;
#ifdef _DEBUG
		m_bDOPIXELFOG = true;
#endif // _DEBUG
		m_nDOPIXELFOG = 0 ;
	}
	int GetIndex()
	{
		// Asserts to make sure that we aren't using any skipped combinations.
		// Asserts to make sure that we are setting all of the combination vars.
#ifdef _DEBUG
		bool bAllStaticVarsDefined = m_bFLASHLIGHT && m_bFLASHLIGHTDEPTHFILTERMODE && m_bDETAILTEXTURE && m_bWORLD_NORMAL && m_bWOUNDED && m_bDEPTHONLY && m_bBURNDETAILTEXTURE && m_bEYEGLOW && m_bTRANSLUCENT && m_bBUMP && m_bDISABLEVARIATION && m_bHALFLAMBERT && m_bSHINYBLOOD && m_bDOPIXELFOG;
		Assert( bAllStaticVarsDefined );
#endif // _DEBUG
		return ( 10 * m_nFLASHLIGHT ) + ( 20 * m_nFLASHLIGHTDEPTHFILTERMODE ) + ( 60 * m_nDETAILTEXTURE ) + ( 120 * m_nWORLD_NORMAL ) + ( 240 * m_nWOUNDED ) + ( 480 * m_nDEPTHONLY ) + ( 960 * m_nBURNDETAILTEXTURE ) + ( 1920 * m_nEYEGLOW ) + ( 3840 * m_nTRANSLUCENT ) + ( 7680 * m_nBUMP ) + ( 15360 * m_nDISABLEVARIATION ) + ( 30720 * m_nHALFLAMBERT ) + ( 61440 * m_nSHINYBLOOD ) + ( 122880 * m_nDOPIXELFOG ) + 0;
	}
};
#define shaderStaticTest_infected_ps30 psh_forgot_to_set_static_FLASHLIGHT + psh_forgot_to_set_static_FLASHLIGHTDEPTHFILTERMODE + psh_forgot_to_set_static_DETAILTEXTURE + psh_forgot_to_set_static_WORLD_NORMAL + psh_forgot_to_set_static_WOUNDED + psh_forgot_to_set_static_DEPTHONLY + psh_forgot_to_set_static_BURNDETAILTEXTURE + psh_forgot_to_set_static_EYEGLOW + psh_forgot_to_set_static_TRANSLUCENT + psh_forgot_to_set_static_BUMP + psh_forgot_to_set_static_DISABLEVARIATION + psh_forgot_to_set_static_HALFLAMBERT + psh_forgot_to_set_static_SHINYBLOOD + 0
class infected_ps30_Dynamic_Index
{
private:
	int m_nPIXELFOGTYPE;
#ifdef _DEBUG
	bool m_bPIXELFOGTYPE;
#endif
public:
	void SetPIXELFOGTYPE( int i )
	{
		Assert( i >= 0 && i <= 0 );
		m_nPIXELFOGTYPE = i;
#ifdef _DEBUG
		m_bPIXELFOGTYPE = true;
#endif
	}
	void SetPIXELFOGTYPE( bool i )
	{
		Assert( ( i ? 1 : 0 ) >= 0 && ( i ? 1 : 0 ) <= 0 );
		m_nPIXELFOGTYPE = i ? 1 : 0;
#ifdef _DEBUG
		m_bPIXELFOGTYPE = true;
#endif
	}
private:
	int m_nNUM_LIGHTS;
#ifdef _DEBUG
	bool m_bNUM_LIGHTS;
#endif
public:
	void SetNUM_LIGHTS( int i )
	{
		Assert( i >= 0 && i <= 4 );
		m_nNUM_LIGHTS = i;
#ifdef _DEBUG
		m_bNUM_LIGHTS = true;
#endif
	}
	void SetNUM_LIGHTS( bool i )
	{
		Assert( ( i ? 1 : 0 ) >= 0 && ( i ? 1 : 0 ) <= 4 );
		m_nNUM_LIGHTS = i ? 1 : 0;
#ifdef _DEBUG
		m_bNUM_LIGHTS = true;
#endif
	}
private:
	int m_nFLASHLIGHTSHADOWS;
#ifdef _DEBUG
	bool m_bFLASHLIGHTSHADOWS;
#endif
public:
	void SetFLASHLIGHTSHADOWS( int i )
	{
		Assert( i >= 0 && i <= 1 );
		m_nFLASHLIGHTSHADOWS = i;
#ifdef _DEBUG
		m_bFLASHLIGHTSHADOWS = true;
#endif
	}
	void SetFLASHLIGHTSHADOWS( bool i )
	{
		Assert( ( i ? 1 : 0 ) >= 0 && ( i ? 1 : 0 ) <= 1 );
		m_nFLASHLIGHTSHADOWS = i ? 1 : 0;
#ifdef _DEBUG
		m_bFLASHLIGHTSHADOWS = true;
#endif
	}
public:
	// CONSTRUCTOR
	infected_ps30_Dynamic_Index( IShaderDynamicAPI *pShaderAPI )
	{
#ifdef _DEBUG
		m_bPIXELFOGTYPE = true;
#endif // _DEBUG
		m_nPIXELFOGTYPE = 0; ;
#ifdef _DEBUG
		m_bNUM_LIGHTS = false;
#endif // _DEBUG
		m_nNUM_LIGHTS = 0;
#ifdef _DEBUG
		m_bFLASHLIGHTSHADOWS = false;
#endif // _DEBUG
		m_nFLASHLIGHTSHADOWS = 0;
	}
	int GetIndex()
	{
		// Asserts to make sure that we aren't using any skipped combinations.
		// Asserts to make sure that we are setting all of the combination vars.
#ifdef _DEBUG
		bool bAllDynamicVarsDefined = m_bPIXELFOGTYPE && m_bNUM_LIGHTS && m_bFLASHLIGHTSHADOWS;
		Assert( bAllDynamicVarsDefined );
#endif // _DEBUG
		return ( 1 * m_nPIXELFOGTYPE ) + ( 1 * m_nNUM_LIGHTS ) + ( 5 * m_nFLASHLIGHTSHADOWS ) + 0;
	}
};
#define shaderDynamicTest_infected_ps30 psh_forgot_to_set_dynamic_NUM_LIGHTS + psh_forgot_to_set_dynamic_FLASHLIGHTSHADOWS + 0

static const ShaderComboInformation_t s_DynamicComboArray_infected_ps30[3] = 
{
	{ "PIXELFOGTYPE", 0, 0 },
	{ "NUM_LIGHTS", 0, 4 },
	{ "FLASHLIGHTSHADOWS", 0, 1 },
};

static const ShaderComboInformation_t s_StaticComboArray_infected_ps30[14] = 
{
	{ "FLASHLIGHT", 0, 1 },
	{ "FLASHLIGHTDEPTHFILTERMODE", 0, 2 },
	{ "DETAILTEXTURE", 0, 1 },
	{ "WORLD_NORMAL", 0, 1 },
	{ "WOUNDED", 0, 1 },
	{ "DEPTHONLY", 0, 1 },
	{ "BURNDETAILTEXTURE", 0, 1 },
	{ "EYEGLOW", 0, 1 },
	{ "TRANSLUCENT", 0, 1 },
	{ "BUMP", 0, 1 },
	{ "DISABLEVARIATION", 0, 1 },
	{ "HALFLAMBERT", 0, 1 },
	{ "SHINYBLOOD", 0, 1 },
	{ "DOPIXELFOG", 0, 0 },
};
static const ShaderComboSemantics_t infected_ps30_combos =
{
	"infected_ps30", s_DynamicComboArray_infected_ps30, 3, s_StaticComboArray_infected_ps30, 14 
};

class ConstructMe_infected_ps30
{
public:
	ConstructMe_infected_ps30()
	{
		GetShaderDLL()->AddShaderComboInformation( &infected_ps30_combos );
	}
};

static ConstructMe_infected_ps30 s_ConstructMe_infected_ps30;
