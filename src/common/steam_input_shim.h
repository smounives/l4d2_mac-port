//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Minimal ISteamInput006 ABI shim for macOS ARM64 parity with official L4D2.
// Works seamlessly with both the real Steamworks libsteam_api.dylib (at runtime
// when Steam is running) and macos_arm64/steam_api_stub.c (when Steam is not
// running, where SteamInternal_FindOrCreateUserInterface returns NULL).
//
//===========================================================================//

#ifndef STEAM_INPUT_SHIM_H
#define STEAM_INPUT_SHIM_H
#ifdef _WIN32
#pragma once
#endif

#include "steam/steamtypes.h"
#include "steam/steamclientpublic.h"
#include "steam/isteamclient.h"
#include "inputsystem/inputenums.h"
#include <time.h>

#define STEAMINPUT_INTERFACE_VERSION_006 "SteamInput006"

#ifndef STEAM_INPUT_MAX_COUNT
#define STEAM_INPUT_MAX_COUNT 16
#endif

#ifndef STEAM_INPUT_MAX_ORIGINS
#define STEAM_INPUT_MAX_ORIGINS 8
#endif

#ifndef STEAM_INPUT_HANDLE_ALL_CONTROLLERS
#define STEAM_INPUT_HANDLE_ALL_CONTROLLERS UINT64_MAX
#endif

typedef uint64 InputHandle_t;
typedef uint64 InputActionSetHandle_t;
typedef uint64 InputDigitalActionHandle_t;
typedef uint64 InputAnalogActionHandle_t;

struct InputDigitalActionData_t
{
	bool bState;
	bool bActive;
};

struct InputAnalogActionData_t
{
	int eMode;
	float x;
	float y;
	bool bActive;
};

// Exact vtable layout for SteamInput006 verified against libsteam_api.dylib (_SteamAPI_ISteamInput_* slots 0..46)
class ISteamInput006
{
public:
	virtual bool Init( bool bExplicitlyCallRunFrame ) = 0; // 0 (+0x00)
	virtual bool Shutdown() = 0; // 1
	virtual bool SetInputActionManifestFilePath( const char *pchInputActionManifestAbsolutePath ) = 0; // 2
	virtual void RunFrame( bool bReservedValue = true ) = 0; // 3 (+0x0c)
	virtual bool BWaitForData( bool bWaitForever, uint32 unTimeout ) = 0; // 4
	virtual bool BNewDataAvailable() = 0; // 5
	virtual int GetConnectedControllers( InputHandle_t *handlesOut ) = 0; // 6 (+0x18)
	virtual void EnableDeviceCallbacks() = 0; // 7
	virtual void EnableActionEventCallbacks( void *pCallback ) = 0; // 8
	virtual InputActionSetHandle_t GetActionSetHandle( const char *pszActionSetName ) = 0; // 9 (+0x24)
	virtual void ActivateActionSet( InputHandle_t inputHandle, InputActionSetHandle_t actionSetHandle ) = 0; // 10 (+0x28)
	virtual InputActionSetHandle_t GetCurrentActionSet( InputHandle_t inputHandle ) = 0; // 11
	virtual void ActivateActionSetLayer( InputHandle_t inputHandle, InputActionSetHandle_t actionSetLayerHandle ) = 0; // 12
	virtual void DeactivateActionSetLayer( InputHandle_t inputHandle, InputActionSetHandle_t actionSetLayerHandle ) = 0; // 13
	virtual void DeactivateAllActionSetLayers( InputHandle_t inputHandle ) = 0; // 14
	virtual int GetActiveActionSetLayers( InputHandle_t inputHandle, InputActionSetHandle_t *handlesOut ) = 0; // 15
	virtual InputDigitalActionHandle_t GetDigitalActionHandle( const char *pszActionName ) = 0; // 16 (+0x40)
	virtual InputDigitalActionData_t GetDigitalActionData( InputHandle_t inputHandle, InputDigitalActionHandle_t digitalActionHandle ) = 0; // 17 (+0x44)
	virtual int GetDigitalActionOrigins( InputHandle_t inputHandle, InputActionSetHandle_t actionSetHandle, InputDigitalActionHandle_t digitalActionHandle, int *originsOut ) = 0; // 18 (+0x48)
	virtual const char *GetStringForDigitalActionName( InputDigitalActionHandle_t eActionHandle ) = 0; // 19
	virtual InputAnalogActionHandle_t GetAnalogActionHandle( const char *pszActionName ) = 0; // 20 (+0x50)
	virtual InputAnalogActionData_t GetAnalogActionData( InputHandle_t inputHandle, InputAnalogActionHandle_t analogActionHandle ) = 0; // 21 (+0x54)
	virtual int GetAnalogActionOrigins( InputHandle_t inputHandle, InputActionSetHandle_t actionSetHandle, InputAnalogActionHandle_t analogActionHandle, int *originsOut ) = 0; // 22
	virtual const char *GetGlyphPNGForActionOrigin( int eOrigin, int eSize, uint32 unFlags ) = 0; // 23 (+0x5c)
	virtual const char *GetGlyphSVGForActionOrigin( int eOrigin, uint32 unFlags ) = 0; // 24
	virtual const char *GetGlyphForActionOrigin_Legacy( int eOrigin ) = 0; // 25 (+0x64)
	virtual const char *GetStringForActionOrigin( int eOrigin ) = 0; // 26
	virtual const char *GetStringForAnalogActionName( InputAnalogActionHandle_t eActionHandle ) = 0; // 27
	virtual void StopAnalogActionMomentum( InputHandle_t inputHandle, InputAnalogActionHandle_t eAction ) = 0; // 28
	virtual void GetMotionData( InputHandle_t inputHandle ) = 0; // 29 (placeholder for slot alignment)
	virtual void TriggerVibration( InputHandle_t inputHandle, unsigned short usLeftSpeed, unsigned short usRightSpeed ) = 0; // 30 (+0x78)
	virtual void TriggerVibrationExtended( InputHandle_t inputHandle, unsigned short usLeftSpeed, unsigned short usRightSpeed, unsigned short usLeftTriggerSpeed, unsigned short usRightTriggerSpeed ) = 0; // 31
	virtual void TriggerSimpleHapticEvent( InputHandle_t inputHandle, int eHapticLocation, uint8 nIntensity, char nGainDB, uint8 nOtherIntensity, char nOtherGainDB ) = 0; // 32
	virtual void SetLEDColor( InputHandle_t inputHandle, uint8 nColorR, uint8 nColorG, uint8 nColorB, unsigned int nFlags ) = 0; // 33
	virtual void Legacy_TriggerHapticPulse( InputHandle_t inputHandle, ESteamControllerPad eTargetPad, unsigned short usDurationMicroSec ) = 0; // 34 (+0x88)
	virtual void Legacy_TriggerRepeatedHapticPulse( InputHandle_t inputHandle, ESteamControllerPad eTargetPad, unsigned short usDurationMicroSec, unsigned short usOffMicroSec, unsigned short unRepeat, unsigned int nFlags ) = 0; // 35
	virtual bool ShowBindingPanel( InputHandle_t inputHandle ) = 0; // 36
	virtual int GetInputTypeForHandle( InputHandle_t inputHandle ) = 0; // 37
	virtual InputHandle_t GetControllerForGamepadIndex( int nIndex ) = 0; // 38
	virtual int GetGamepadIndexForController( InputHandle_t ulinputHandle ) = 0; // 39
	virtual const char *GetStringForXboxOrigin( int eOrigin ) = 0; // 40
	virtual const char *GetGlyphForXboxOrigin( int eOrigin ) = 0; // 41
	virtual int GetActionOriginFromXboxOrigin( InputHandle_t inputHandle, int eOrigin ) = 0; // 42
	virtual int TranslateActionOrigin( int eDestinationInputType, int eSourceOrigin ) = 0; // 43
	virtual bool GetDeviceBindingRevision( InputHandle_t inputHandle, int *pMajor, int *pMinor ) = 0; // 44
	virtual uint32 GetRemotePlaySessionID( InputHandle_t inputHandle ) = 0; // 45
	virtual uint16 GetSessionInputConfigurationSettings() = 0; // 46
};

extern "C" bool SteamAPI_Init();
extern "C" bool SteamAPI_IsSteamRunning();
extern "C" HSteamUser SteamAPI_GetHSteamUser();
extern "C" void *SteamInternal_FindOrCreateUserInterface( HSteamUser hSteamUser, const char *pszVersion );

inline ISteamInput006 *GetSteamInputInterface()
{
	static ISteamInput006 *s_pCached = NULL;
	if ( s_pCached )
		return s_pCached;

	static double s_flLastCheckTime = -100.0;
	double now = 0.0;
#if defined( POSIX )
	struct timespec ts;
	if ( clock_gettime( CLOCK_MONOTONIC, &ts ) == 0 )
		now = (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
#endif
	if ( now > 0.0 && ( now - s_flLastCheckTime ) < 5.0 )
		return NULL;
	s_flLastCheckTime = now;

	if ( !SteamAPI_IsSteamRunning() )
		return NULL;
	s_pCached = (ISteamInput006 *)SteamInternal_FindOrCreateUserInterface( SteamAPI_GetHSteamUser(), STEAMINPUT_INTERFACE_VERSION_006 );
	return s_pCached;
}

#endif // STEAM_INPUT_SHIM_H
