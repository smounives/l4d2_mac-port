//===== Copyright 1996-2005, Valve Corporation, All rights reserved. ======//
//
// Purpose: 
//
// $NoKeywords: $
//===========================================================================//

// fopen is needed to write steam_appid.txt
#undef fopen
#include <stdio.h>

#if defined(OSX) || defined(LINUX) || (defined (WIN32) && defined( DX_TO_GL_ABSTRACTION ))
	#include "appframework/ilaunchermgr.h"
#endif

#if defined( _WIN32 ) && !defined( _X360 )
	#include "winlite.h"
	#include <Psapi.h>
#elif defined(OSX) && !defined(USE_SDL)
	#include <Carbon/Carbon.h>
#endif

#if defined( LINUX ) && !defined( DEDICATED )
#define LINUX_DESKTOP_CLIENT
#endif

#ifdef LINUX_DESKTOP_CLIENT
#include <setjmp.h>
#include <signal.h>
#endif

#include "quakedef.h"
#include "idedicatedexports.h"
#include "engine_launcher_api.h"
#include "ivideomode.h"
#include "common.h"
#include "iregistry.h"
#include "keys.h"
#include "cdll_engine_int.h"
#include "traceinit.h"
#include "iengine.h"
#include "igame.h"
#include "tier0/etwprof.h"
#include "tier0/vcrmode.h"
#include "tier1/fmtstr.h"
#include "engine_hlds_api.h"
#include "filesystem_engine.h"
#include "tier0/icommandline.h"
#include "cl_main.h"
#include "client.h"
#include "tier3/tier3.h"
#include "mapreslistgenerator.h"
#include "toolframework/itoolframework.h"
#include "devshotgenerator.h"
#include "gl_shader.h"
#include "l_studio.h"
#include "ihammer.h"
#include "vphysics2_interface.h"
#ifdef _WIN32
#include "vgui/ilocalize.h"
#endif
#include "sys_dll.h"
#include "materialsystem/materialsystem_config.h"
#include "server.h"
#include "avi/iavi.h"
#include "avi/ibik.h"
#include "datacache/idatacache.h"
#include "vphysics_interface.h"
#include "inputsystem/iinputsystem.h"
#include "appframework/iappsystemgroup.h"
#include "tier0/systeminformation.h"
#include "sv_plugin.h"
#ifdef _WIN32
#include "vguimatsurface/imatsystemsurface.h"
#endif
//#define USE_BREAKPAD_HANDLER
#include "steam/steam_api.h"

// This is here just for legacy support of older .dlls!!!
#include "soundemittersystem/isoundemittersystembase.h"
#include "eiface.h"
#include "matchmaking/imatchframework.h"
#include "profile.h"

#ifndef DEDICATED
#include "sys_mainwind.h"
#include "vgui/isystem.h"
#include "vgui_controls/controls.h"
#include "igameuifuncs.h"
#include "cl_steamauth.h"

#endif // DEDICATED

#if defined(_WIN32)
#include <eh.h>
#endif

#if defined( _X360 )
#include "xbox/xbox_win32stubs.h"
#else
#include "xbox/xboxstubs.h"
#endif

#include "tier0/minidump.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

//-----------------------------------------------------------------------------
// Globals
//-----------------------------------------------------------------------------
IDedicatedExports *dedicated = NULL;
extern CreateInterfaceFn g_AppSystemFactory;
IHammer *g_pHammer = NULL;
IPhysics *g_pPhysics = NULL;
#if defined(OSX) || defined(LINUX) || (defined (WIN32) && defined( DX_TO_GL_ABSTRACTION ))
ILauncherMgr *g_pLauncherMgr = NULL;
#endif
#ifndef DEDICATED
extern CreateInterfaceFn g_ClientFactory;
#endif

CSysModule *g_pMatchmakingDllModule = NULL;
CreateInterfaceFn g_pfnMatchmakingFactory = NULL;
IMatchFramework *g_pIfaceMatchFramework = NULL;

//-----------------------------------------------------------------------------
// Forward declarations
//-----------------------------------------------------------------------------
void Host_GetHostInfo(float *fps, int *nActive, int *nMaxPlayers, char *pszMap, int maxlen );
const char *Key_BindingForKey( ButtonCode_t code );
void COM_ShutdownFileSystem( void );
void COM_InitFilesystem( const char *pFullModPath );
void Host_ReadPreStartupConfiguration();
void EditorToggle_f();

#ifdef _WIN32
HWND *pmainwindow = NULL;
#elif defined(OSX) && !defined(USE_SDL)
WindowRef pmainwindow;
#elif defined(LINUX) || defined(USE_SDL)
void *pmainwindow = NULL;
#else
#error
#endif

//-----------------------------------------------------------------------------
// ConVars and console commands
//-----------------------------------------------------------------------------
#if !defined(DEDICATED)
static ConCommand editor_toggle( "editor_toggle", EditorToggle_f, "Disables the simulation and returns focus to the editor", FCVAR_CHEAT );
#endif



#ifndef DEDICATED
//-----------------------------------------------------------------------------
// Purpose: exports an interface that can be used by the launcher to run the engine
//			this is the exported function when compiled as a blob
//-----------------------------------------------------------------------------
void EXPORT F( IEngineAPI **api )
{
	CreateInterfaceFn factory = Sys_GetFactoryThis();	// This silly construction is necessary to prevent the LTCG compiler from crashing.
	*api = ( IEngineAPI * )(factory(VENGINE_LAUNCHER_API_VERSION, NULL));
}
#endif // DEDICATED

extern bool cs_initialized;
extern int			lowshift;
static char	*empty_string = "";

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
extern void SCR_UpdateScreen(void);
extern bool g_bMajorMapChange; 
extern bool g_bPrintingKeepAliveDots;

void Sys_ShowProgressTicks(char* specialProgressMsg)
{
#ifdef LATER
#define MAX_NUM_TICS 40

	static long numTics = 0;

	// Nothing to do if not using Steam
	if ( !g_pFileSystem->IsSteam() )
		return;

	// Update number of tics to show...
	numTics++;
	if ( isDedicated )
	{
		if ( g_bMajorMapChange )
		{
			g_bPrintingKeepAliveDots = TRUE;
			Msg(".");
		}
	}
	else
	{
		int i;
		int numTicsToPrint = numTics % (MAX_NUM_TICS-1);
		char msg[MAX_NUM_TICS+1];

		Q_strncpy(msg, ".", sizeof(msg));

		// Now add in the growing number of tics...
		for ( i = 1 ; i < numTicsToPrint ; i++ )
		{
			Q_strncat(msg, ".", sizeof(msg), COPY_ALL_CHARACTERS);
		}

		SCR_UpdateScreen();
	}
#endif
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void ClearIOStates( void )
{
#ifndef DEDICATED
	if ( g_ClientDLL ) 
	{
		g_ClientDLL->IN_ClearStates();
	}
#endif
}

void MoveConsoleWindowToFront()
{
#ifdef _WIN32
// TODO: remove me!!!!!

	// Move the window to the front.
	HINSTANCE hInst = LoadLibrary( "kernel32.dll" );
	if ( hInst )
	{
		typedef HWND (*GetConsoleWindowFn)();
		GetConsoleWindowFn fn = (GetConsoleWindowFn)GetProcAddress( hInst, "GetConsoleWindow" );
		if ( fn )
		{
			HWND hwnd = fn();
			ShowWindow( hwnd, SW_SHOW );
			UpdateWindow( hwnd );
			SetWindowPos( hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW );
		}
		FreeLibrary( hInst );
	}
#endif
}

#if defined( _WIN32 ) && !defined( _X360 )
#include <conio.h>
#endif
CUtlVector<char> g_TextModeLine;

char NextGetch()
{
	return -1;
	// NOTE: for some reason, kbhit() KILLS performance on the client.. when using it, the client
	// goes so slow that it's player's motion is all jerky. If we need input, probably the
	// best thing to do is to hook the console window's wndproc and get the keydown messages.
	/*
	// Sort of hacky to overload the gamemsg loop with these messages, but it does the trick.
	if ( VCRGetMode() == VCR_Playback )
	{
		unsigned int uMsg, wParam;
		long lParam;
		if ( VCRHook_PlaybackGameMsg( uMsg, wParam, lParam ) )
		{
			Assert( uMsg == 0xFFFF );
			return (char)wParam;
		}
		else
		{
			return -1;
		}
	}
	else
	{
		if ( kbhit() )
		{
			char ch = getch();
			VCRHook_RecordGameMsg( 0xFFFF, ch, 0 );
			return ch;
		}
		else
		{
			VCRHook_RecordEndGameMsg();
			return -1;
		}
	}
	*/
}

void EatTextModeKeyPresses()
{
	if ( !g_bTextMode )
		return;
	
	static bool bFirstRun = true;
	if ( bFirstRun )
	{
		bFirstRun = false;
		MoveConsoleWindowToFront();
	}

	char ch;
	while ( (ch = NextGetch()) != -1 )
	{
		if ( ch == 8 )
		{
			// Backspace..
			if ( g_TextModeLine.Count() )
			{
				g_TextModeLine.Remove( g_TextModeLine.Count() - 1 );
			}
		}
		else if ( ch == '\r' )
		{
			// Finish the line.
			if ( g_TextModeLine.Count() )
			{
				g_TextModeLine.AddMultipleToTail( 2, "\n" );
				Cbuf_AddText( Cbuf_GetCurrentPlayer(), g_TextModeLine.Base() );
				g_TextModeLine.Purge();
			}
			printf( "\n" );
		}
		else
		{
			g_TextModeLine.AddToTail( ch );
		}

		printf( "%c", ch );
	}	
}


//-----------------------------------------------------------------------------
// The SDK launches the game with the full path to gameinfo.txt, so we need
// to strip off the path.
//-----------------------------------------------------------------------------
const char *GetModDirFromPath( const char *pszPath )
{
	char *pszSlash = Q_strrchr( pszPath, '\\' );
	if ( pszSlash )
	{
		return pszSlash + 1;
	}
	else if ( ( pszSlash  = Q_strrchr( pszPath, '/' ) ) != NULL )
	{
		return pszSlash + 1;
	}

	// Must just be a mod directory already.
	return pszPath;
}


//-----------------------------------------------------------------------------
// Purpose: Main entry
//-----------------------------------------------------------------------------
#ifndef DEDICATED
#include "gl_matsysiface.h"
#endif

//-----------------------------------------------------------------------------
// Inner loop: initialize, shutdown main systems, load steam to 
//-----------------------------------------------------------------------------
class CModAppSystemGroup : public CAppSystemGroup
{
	typedef CAppSystemGroup BaseClass;
public:
	// constructor
	CModAppSystemGroup( bool bServerOnly, CAppSystemGroup *pParentAppSystem = NULL )
		: BaseClass( pParentAppSystem ),
		m_bServerOnly( bServerOnly )
	{
	}

	CreateInterfaceFn GetFactory()
	{
		return CAppSystemGroup::GetFactory();
	}

	// Methods of IApplication
	virtual bool Create();
	virtual bool PreInit();
	virtual int Main();
	virtual void PostShutdown();
	virtual void Destroy();

private:

	bool IsServerOnly() const
	{
		return m_bServerOnly;
	}
	bool ModuleAlreadyInList( CUtlVector< AppSystemInfo_t >& list, const char *moduleName, const char *interfaceName );

	bool AddLegacySystems();
	bool	m_bServerOnly;
};

#ifndef DEDICATED
//-----------------------------------------------------------------------------
//
// Main engine interface exposed to launcher
//
//-----------------------------------------------------------------------------
class CEngineAPI : public CTier3AppSystem< IEngineAPI >
{
	typedef CTier3AppSystem< IEngineAPI > BaseClass;

public:
	virtual bool Connect( CreateInterfaceFn factory );
	virtual void Disconnect();
	virtual void *QueryInterface( const char *pInterfaceName );
	virtual InitReturnVal_t Init();
	virtual void Shutdown();

	// This function must be called before init
	virtual void SetStartupInfo( StartupInfo_t &info );

	virtual int Run( );

	// Sets the engine to run in a particular editor window
	virtual void SetEngineWindow( void *hWnd );

	// Posts a console command
	virtual void PostConsoleCommand( const char *pConsoleCommand );

	// Are we running the simulation?
	virtual bool IsRunningSimulation( ) const;

	// Start/stop running the simulation
	virtual void ActivateSimulation( bool bActive );

	// Reset the map we're on
	virtual void SetMap( const char *pMapName );

	bool MainLoop();

private:
	int RunListenServer();

	// Hooks a particular mod up to the registry
	void SetRegistryMod( const char *pModName );

	// One-time setup, based on the initially selected mod
	// FIXME: This should move into the launcher!
	bool OnStartup( void *pInstance, const char *pStartupModName );
	void OnShutdown();

	// Initialization, shutdown of a mod.
	bool ModInit( const char *pModName, const char *pGameDir );
	void ModShutdown();

	// Initializes, shuts down the registry
	bool InitRegistry( const char *pModName );
	void ShutdownRegistry();

	// Handles there being an error setting up the video mode
	InitReturnVal_t HandleSetModeError();

	// Purpose: Message pump when running stand-alone
	void PumpMessages();

	// Purpose: Message pump when running with the editor
	void PumpMessagesEditMode( bool &bIdle, long &lIdleCount );

	// Activate/deactivates edit mode shaders
	void ActivateEditModeShaders( bool bActive );

private:
	void *m_hEditorHWnd;
	bool m_bRunningSimulation;
	StartupInfo_t m_StartupInfo;
};


//-----------------------------------------------------------------------------
// Singleton interface
//-----------------------------------------------------------------------------
static CEngineAPI s_EngineAPI;
EXPOSE_SINGLE_INTERFACE_GLOBALVAR( CEngineAPI, IEngineAPI, VENGINE_LAUNCHER_API_VERSION, s_EngineAPI );


//-----------------------------------------------------------------------------
// Connect, disconnect
//-----------------------------------------------------------------------------
bool CEngineAPI::Connect( CreateInterfaceFn factory ) 
{ 
	// Store off the app system factory...
	g_AppSystemFactory = factory;

	if ( !BaseClass::Connect( factory ) )
		return false;

	g_pFileSystem = g_pFullFileSystem;
	if ( !g_pFileSystem )
		return false;

	g_pFileSystem->SetWarningFunc( Warning );

	if ( !Shader_Connect( true ) )
		return false;

	g_pPhysics = (IPhysics*)factory( VPHYSICS_INTERFACE_VERSION, NULL );

	if ( IsPC() && !IsPosix() )
	{
		g_pAVI = (IAvi*)factory( AVI_INTERFACE_VERSION, NULL );
		if ( !g_pAVI )
			return false;
	}

#if ( !defined( _X360 ) || defined( BINK_ENABLED_FOR_X360 ) ) && defined( BINK_VIDEO )
	g_pBIK = (IBik*)factory( BIK_INTERFACE_VERSION, NULL );
	Assert( g_pBIK );
	//if ( !g_pBIK )
	//	return false;
#endif

	if ( !g_pStudioRender || !g_pDataCache || !g_pPhysics || !g_pMDLCache || !g_pMatSystemSurface || !g_pInputSystem )
	{
		Warning( "Engine wasn't able to acquire required interfaces!\n" );
		return false;
	}

	if (!g_pStudioRender)
	{
		Sys_Error( "Unable to init studio render system version %s\n", STUDIO_RENDER_INTERFACE_VERSION );
		return false;
	}

	g_pHammer = (IHammer*)factory( INTERFACEVERSION_HAMMER, NULL );

#if defined(OSX)
	g_pLauncherMgr = (ILauncherMgr *)factory( COCOAMGR_INTERFACE_VERSION, NULL );
#endif
#if defined(LINUX)
	g_pLauncherMgr = (ILauncherMgr *)factory( LINUXMGR_INTERFACE_VERSION, NULL );
#endif
#if defined(_WIN32) && defined( USE_SDL )
	g_pLauncherMgr = (ILauncherMgr *)factory( WINMGR_INTERFACE_VERSION, NULL );
#endif
	
	ConnectMDLCacheNotify();

	return true; 
}

void CEngineAPI::Disconnect() 
{
	DisconnectMDLCacheNotify();

	g_pHammer = NULL;
	g_pPhysics = NULL;

	Shader_Disconnect();

	g_pFileSystem = NULL;

	BaseClass::Disconnect();

	g_AppSystemFactory = NULL;
}


//-----------------------------------------------------------------------------
// Query interface
//-----------------------------------------------------------------------------
void *CEngineAPI::QueryInterface( const char *pInterfaceName )
{
	// Loading the engine DLL mounts *all* engine interfaces
	CreateInterfaceFn factory = Sys_GetFactoryThis();	// This silly construction is necessary
	return factory( pInterfaceName, NULL );				// to prevent the LTCG compiler from crashing.
}


static bool WantsFullMemoryDumps()
{
#if defined( _WIN32 )
	return CommandLine()->FindParm( "-full_memory_dumps" ) ? true : false;
#else
	return false;
#endif
}

#if defined( LINUX_DESKTOP_CLIENT ) || defined( OSX )
void BuildMinidumpComment( char const *pchSysErrorText, bool bRealCrash );

void BuildMinidumpCommentOnCrash( void * )
{
	BuildMinidumpComment( NULL, true );
}
#endif

//-----------------------------------------------------------------------------
// Sets startup info
//-----------------------------------------------------------------------------
void CEngineAPI::SetStartupInfo( StartupInfo_t &info ) 
{
#if !defined(NO_STEAM) && defined(USE_BREAKPAD_HANDLER)
	if ( !CommandLine()->FindParm( "-nobreakpad" ) )
	{
		void *pvMiniDumpContext = NULL;
		PFNPreMinidumpCallback pfnPreMinidumpCallback = NULL;

#if defined( LINUX_DESKTOP_CLIENT ) || defined( OSX )
		// On Windows we're relying on the try/except to build the minidump comment. On Linux, we don't have that
		//	so we need to register the minidumpcallback handler here.
		pvMiniDumpContext = this;
		pfnPreMinidumpCallback = BuildMinidumpCommentOnCrash;
#endif

#if defined( LINUX_DESKTOP_CLIENT )
		// We want to filter out the linux dedicated server crashes from the linux client
		//	crashes - so we append _client to the version here, and Dan was kind enough to
		//  add "_client" filtering in soccorro so these show up in separate Version fields.
		static const char VersionType[] = "_client";
#else
		static const char VersionType[] = "";
#endif

		char const *pchVersion = va( "%d%s", build_number(), VersionType );

		SteamAPI_UseBreakpadCrashHandler( pchVersion, __DATE__, __TIME__, WantsFullMemoryDumps(), pvMiniDumpContext, pfnPreMinidumpCallback );
	}
#endif // NO_STEAM && USE_BREAKPAD_HANDLER

	g_bTextMode = info.m_bTextMode;

	// Set up the engineparms_t which contains global information about the mod
	host_parms.basedir = const_cast<char*>( info.m_pBaseDirectory );

	// Copy off all the startup info
	m_StartupInfo = info;

#ifndef DEDICATED
	// turn on the Steam3 API early so we can query app data up front
	TRACEINIT( Steam3Client().Activate(), Steam3Client().Shutdown() );
#endif
	// Needs to be done prior to init material system config
	TRACEINIT( COM_InitFilesystem( m_StartupInfo.m_pInitialMod ), COM_ShutdownFileSystem() );
}


//-----------------------------------------------------------------------------
// Init, shutdown
//-----------------------------------------------------------------------------
InitReturnVal_t CEngineAPI::Init() 
{
	if ( CommandLine()->FindParm( "-sv_benchmark" ) != 0 )
	{
		Plat_SetBenchmarkMode( true );
	}

	InitReturnVal_t nRetVal = BaseClass::Init();
	if ( nRetVal != INIT_OK )
		return nRetVal;

	m_bRunningSimulation = false;

/*
	AppSystemInfo_t appSystems[] = 
	{
		{ "vphysics.dll",           VPHYSICS2_INTERFACE_VERSION},
		{ "", "" }	// Required to terminate the list
	};
	AddSystems(appSystems);
*/


	// Initialize the FPU control word
#if defined(WIN32) && !defined( DEDICATED ) && !defined( _X360 )
#ifdef LINUX
 __asm__ __volatile__( "fninit" );
#else
	_asm
	{
		fninit
	}
#endif
#endif

	SetupFPUControlWord();

	// This creates the videomode singleton object, it doesn't depend on the registry
	VideoMode_Create();

	// Initialize the editor hwnd to render into
	m_hEditorHWnd = NULL;

	// One-time setup
	// FIXME: OnStartup + OnShutdown should be removed + moved into the launcher
	// or the launcher code should be merged into the engine into the code in OnStartup/OnShutdown
	if ( !OnStartup( m_StartupInfo.m_pInstance, m_StartupInfo.m_pInitialMod ) )
	{
		return HandleSetModeError();
	}

	return INIT_OK; 
}

void CEngineAPI::Shutdown() 
{
	VideoMode_Destroy();
	BaseClass::Shutdown();
}


//-----------------------------------------------------------------------------
// Sets the engine to run in a particular editor window
//-----------------------------------------------------------------------------
void CEngineAPI::SetEngineWindow( void *hWnd )
{
	if ( !InEditMode() )
		return;

	// Detach input from the previous editor window
	game->InputDetachFromGameWindow();

	m_hEditorHWnd = hWnd;
	videomode->SetGameWindow( m_hEditorHWnd );
}


//-----------------------------------------------------------------------------
// Posts a console command
//-----------------------------------------------------------------------------
void CEngineAPI::PostConsoleCommand( const char *pCommand )
{
	Assert( 0 ); // This isn't being used, but I'm assuming it would be for a dedicated server type console, so issueing the command into the server's buffer may make sense.
	Cbuf_AddText( CBUF_SERVER, pCommand );
}

	
//-----------------------------------------------------------------------------
// Is the engine currently rinning?
//-----------------------------------------------------------------------------
bool CEngineAPI::IsRunningSimulation() const
{
	return (eng->GetState() == IEngine::DLL_ACTIVE);
}


//-----------------------------------------------------------------------------
// Reset the map we're on
//-----------------------------------------------------------------------------
void CEngineAPI::SetMap( const char *pMapName )
{
//	if ( !Q_stricmp( sv.mapname, pMapName ) )
//		return;

	char buf[MAX_PATH];
	Q_snprintf( buf, MAX_PATH, "map %s", pMapName );
	Cbuf_AddText( Cbuf_GetCurrentPlayer(), buf );
}


//-----------------------------------------------------------------------------
// Start/stop running the simulation
//-----------------------------------------------------------------------------
void CEngineAPI::ActivateSimulation( bool bActive )
{
	// FIXME: Not sure what will happen in this case
	if ( ( eng->GetState() != IEngine::DLL_ACTIVE )	&&
		 ( eng->GetState() != IEngine::DLL_PAUSED ) )
	{
		return;
	}

	bool bCurrentlyActive = (eng->GetState() != IEngine::DLL_PAUSED);
	if ( bActive == bCurrentlyActive )
		return;

	// FIXME: Should attachment/detachment be part of the state machine in IEngine?
	if ( !bActive )
	{
		eng->SetNextState( IEngine::DLL_PAUSED );

		// Detach input from the previous editor window
		game->InputDetachFromGameWindow();
	}
	else
	{
		eng->SetNextState( IEngine::DLL_ACTIVE );

		// Start accepting input from the new window
		// FIXME: What if the attachment fails?
		game->InputAttachToGameWindow();
	}
}

	
//-----------------------------------------------------------------------------
// Purpose: Message pump when running stand-alone
//-----------------------------------------------------------------------------
void CEngineAPI::PumpMessages()
{
#if defined( WIN32 ) && !defined( USE_SDL )
	MSG msg;
	while ( PeekMessage( &msg, NULL, 0, 0, PM_REMOVE ) )
	{
		TranslateMessage( &msg );
		DispatchMessage( &msg );
	}
#elif defined( OSX ) || defined( USE_SDL )
	g_pLauncherMgr->PumpWindowsMessageLoop();
#else
#error
#endif

	// Get input from attached devices
	g_pInputSystem->PollInputState();

	// NOTE: Under some implementations of Win9x, 
	// dispatching messages can cause the FPU control word to change
	if ( IsPC() )
	{
		SetupFPUControlWord();
	}

	game->DispatchAllStoredGameMessages();

	if ( IsPC() )
	{
		EatTextModeKeyPresses();
	}
}

//-----------------------------------------------------------------------------
// Purpose: Message pump when running stand-alone
//-----------------------------------------------------------------------------
void CEngineAPI::PumpMessagesEditMode( bool &bIdle, long &lIdleCount )
{

	if ( bIdle && !g_pHammer->HammerOnIdle( lIdleCount++ ) )
	{
		bIdle = false;
	}

#ifdef WIN32
	MSG msg;
	while ( PeekMessage(&msg, NULL, 0, 0, PM_REMOVE) )
	{
		if ( msg.message == WM_QUIT )
		{
			eng->SetQuitting( IEngine::QUIT_TODESKTOP );
			break;
		}

		if ( msg.hwnd == (HWND)game->GetMainWindow() )
		{
			TranslateMessage(&msg);
			DispatchMessage(&msg);
		}
		else
		{
			if ( !g_pHammer->HammerPreTranslateMessage(&msg) )
			{
				TranslateMessage(&msg);
				DispatchMessage(&msg);
			}
		}

		// Reset idle state after pumping idle message.
		if ( g_pHammer->HammerIsIdleMessage(&msg) )
		{
			bIdle = true;
			lIdleCount = 0;
		}
	}
#elif defined(OSX) && !defined(USE_SDL)
	EventRef theEvent;
	EventTargetRef theTarget;
	EventTime eventTimeout = kEventDurationNoWait;
	
	theTarget = GetEventDispatcherTarget();
    while ( ReceiveNextEvent( 0, NULL, eventTimeout, true, &theEvent ) == noErr)		
	{
		OSErr ret = SendEventToEventTarget (theEvent, theTarget);
		if ( ret != noErr )
		{
			EventRecord clevent;
			ConvertEventRefToEventRecord( theEvent, &clevent);
			if ( clevent.what==kHighLevelEvent ) 
			{
				AEProcessAppleEvent( &clevent );
			}
		}
	 
		ReleaseEvent(theEvent);
	}
#elif defined(LINUX) || defined(USE_SDL)
	Error( "Not supported" );
#else
#error
#endif


	// NOTE: Under some implementations of Win9x, 
	// dispatching messages can cause the FPU control word to change
	SetupFPUControlWord();

	game->DispatchAllStoredGameMessages();
}

//-----------------------------------------------------------------------------
// Activate/deactivates edit mode shaders
//-----------------------------------------------------------------------------
void CEngineAPI::ActivateEditModeShaders( bool bActive )
{
	if ( InEditMode() && ( g_pMaterialSystemConfig->bEditMode != bActive ) )
	{
		MaterialSystem_Config_t config = *g_pMaterialSystemConfig;
		config.bEditMode = bActive;
		OverrideMaterialSystemConfig( config );
	}
}


//-----------------------------------------------------------------------------
// Purpose: Message pump
//-----------------------------------------------------------------------------
bool CEngineAPI::MainLoop()
{
	bool bIdle = true;
	long lIdleCount = 0;

	// Main message pump
	while ( true )
	{
		// Pump messages unless someone wants to quit
		if ( eng->GetQuitting() != IEngine::QUIT_NOTQUITTING )
		{
			if ( eng->GetQuitting() != IEngine::QUIT_TODESKTOP )
				return true;
			return false;
		}

		// Pump the message loop
		if ( !InEditMode() )
		{
			PumpMessages();
		}
		else
		{
			PumpMessagesEditMode( bIdle, lIdleCount );
		}

		
// Run engine frame + hammer frame
		VCRSyncToken( "Frame" );

		// Deactivate edit mode shaders
		ActivateEditModeShaders( false );

		eng->Frame();

		// Reactivate edit mode shaders (in Edit mode only...)
		ActivateEditModeShaders( true );

		if ( InEditMode() )
		{
			g_pHammer->RunFrame();
		}
	}

	return false;
}


//-----------------------------------------------------------------------------
// Initializes, shuts down the registry
//-----------------------------------------------------------------------------
bool CEngineAPI::InitRegistry( const char *pModName )
{
	if ( IsPC() )
	{
		char szRegSubPath[MAX_PATH];
		Q_snprintf( szRegSubPath, sizeof(szRegSubPath), "%s\\%s", "Source", pModName );
		return registry->Init( szRegSubPath );
	}
	return true;
}

void CEngineAPI::ShutdownRegistry( )
{
	if ( IsPC() )
	{
		registry->Shutdown( );
	}
}


//-----------------------------------------------------------------------------
// One-time setup, based on the initially selected mod
// FIXME: This should move into the launcher!
//-----------------------------------------------------------------------------
bool CEngineAPI::OnStartup( void *pInstance, const char *pStartupModName )
{
	// This fixes a bug on certain machines where the input will 
	// stop coming in for about 1 second when someone hits a key.
	// (true means to disable priority boost)
#ifdef WIN32
	if ( IsPC() )
	{
		SetThreadPriorityBoost( GetCurrentThread(), true ); 
	}
#endif

	// FIXME: Turn videomode + game into IAppSystems?

	// Try to create the window
	COM_TimestampedLog( "game->Init" );

	splitscreen->Init();

	// This has to happen before CreateGameWindow to set up the instance
	// for use by the code that creates the window
	if ( !game->Init( pInstance ) )
	{
		goto onStartupError;
	}

	// Try to create the window
	COM_TimestampedLog( "videomode->Init" );

	// This needs to be after Shader_Init and registry->Init
	// This way mods can have different default video settings
	if ( !videomode->Init( ) )
	{
		goto onStartupShutdownGame;
	}

	COM_TimestampedLog( "InitRegistry" );
	
	// We need to access the registry to get various settings (specifically,
	// InitMaterialSystemConfig requires it).
	if ( !InitRegistry( pStartupModName ) )
	{
		goto onStartupShutdownVideoMode;
	}

	COM_TimestampedLog( "materials->ModInit" );

	materials->ModInit();

	COM_TimestampedLog( "InitMaterialSystemConfig" );

	// Setup the material system config record, CreateGameWindow depends on it
	// (when we're running stand-alone)
	InitMaterialSystemConfig( InEditMode() );

#if defined( _X360 )
	XBX_NotifyCreateListener( XNOTIFY_SYSTEM|XNOTIFY_LIVE|XNOTIFY_XMP );
#endif

	COM_TimestampedLog( "ShutdownRegistry" );

	ShutdownRegistry();
	return true;

	// Various error conditions
onStartupShutdownVideoMode:
	videomode->Shutdown();

onStartupShutdownGame:
	game->Shutdown();

onStartupError:
	return false;
}


//-----------------------------------------------------------------------------
// One-time shutdown (shuts down stuff set up in OnStartup)
// FIXME: This should move into the launcher!
//-----------------------------------------------------------------------------
void CEngineAPI::OnShutdown()
{
	if ( videomode )
	{
		videomode->Shutdown();
	}

	// Shut down the game
	game->Shutdown();

	materials->ModShutdown();
	TRACESHUTDOWN( COM_ShutdownFileSystem() );

	splitscreen->Shutdown();
}

static bool IsValveMod( const char *pModName )
{
	// Figure out if we're running a Valve mod or not.
	return ( Q_stricmp( GetCurrentMod(), "left4dead2" ) == 0 ||
		Q_stricmp( GetCurrentMod(), "left4dead2_beta" ) == 0 ||
		Q_stricmp( GetCurrentMod(), "cstrike" ) == 0 ||
		Q_stricmp( GetCurrentMod(), "dod" ) == 0 ||
		Q_stricmp( GetCurrentMod(), "hl1mp" ) == 0 ||
		Q_stricmp( GetCurrentMod(), "tf" ) == 0 ||
		Q_stricmp( GetCurrentMod(), "hl2mp" ) == 0 );
}

//-----------------------------------------------------------------------------
// Initialization, shutdown of a mod.
//-----------------------------------------------------------------------------
bool CEngineAPI::ModInit( const char *pModName, const char *pGameDir )
{
	COM_TimestampedLog( "ModInit" );

	// Set up the engineparms_t which contains global information about the mod
	host_parms.mod = COM_StringCopy( GetModDirFromPath( pModName ) );
	host_parms.game = COM_StringCopy( pGameDir );

	// By default, restrict server commands in Valve games and don't restrict them in mods.
	GetBaseLocalClient().m_bRestrictServerCommands = IsValveMod( host_parms.mod );

	// UNDONE: CAB 12-2-10, up to this point, IsValveMod has been returning false for "left4ded2". This meant that 
	// servers could execute any command on a client including "unbindall". We've fixed this for the server commands
	// but restricting client commands prevents the UI from working, such as joining a server ("connect") or exiting the game ("quit")
	GetBaseLocalClient().m_bRestrictClientCommands = GetBaseLocalClient().m_bRestrictServerCommands;

	// build the registry path we're going to use for this mod
	InitRegistry( pModName );

	// This sets up the game search path, depends on host_parms
	TRACEINIT( MapReslistGenerator_Init(), MapReslistGenerator_Shutdown() );
#if !defined( _X360 )
	TRACEINIT( DevShotGenerator_Init(), DevShotGenerator_Shutdown() );
#endif

	COM_TimestampedLog( "Host_ReadPreStartupConfiguration - Start" );

	// Slam cvars based on mod/config.cfg
	Host_ReadPreStartupConfiguration();

	COM_TimestampedLog( "Host_ReadPreStartupConfiguration - Finish" );

#if defined( _X360 ) && defined( _DEMO )
	// setup the demo timeout system, initially disabled until after the intro video plays
	Host_SetupDemoTimeout();
	Host_EnableDemoTimeout( false );
#endif

	// Create the game window now that we have a search path
	// FIXME: Deal with initial window width + height better
	if ( !videomode || !videomode->CreateGameWindow( g_pMaterialSystemConfig->m_VideoMode.m_Width, g_pMaterialSystemConfig->m_VideoMode.m_Height, g_pMaterialSystemConfig->Windowed(), g_pMaterialSystemConfig->NoWindowBorder() ) )
	{
		return false;
	}

	return true;
}

void CEngineAPI::ModShutdown()
{
	COM_StringFree(host_parms.mod);
	COM_StringFree(host_parms.game);
	
	// Stop accepting input from the window
	game->InputDetachFromGameWindow();

#if !defined( _X360 )
	TRACESHUTDOWN( DevShotGenerator_Shutdown() );
#endif
	TRACESHUTDOWN( MapReslistGenerator_Shutdown() );

	ShutdownRegistry();
}


//-----------------------------------------------------------------------------
// Purpose: Handles there being an error setting up the video mode
// Output : Returns true on if the engine should restart, false if it should quit
//-----------------------------------------------------------------------------
InitReturnVal_t CEngineAPI::HandleSetModeError()
{
	// show an error, see if the user wants to restart
	if ( CommandLine()->FindParm( "-safe" ) )
	{
		Sys_MessageBox( "Failed to set video mode.\n\nThis game has a minimum requirement of DirectX 7.0 compatible hardware.\n", "Video mode error", false );
		return INIT_FAILED;
	}
	
	if ( CommandLine()->FindParm( "-autoconfig" ) )
	{
		if ( Sys_MessageBox( "Failed to set video mode - falling back to safe mode settings.\n\nGame will now restart with the new video settings.", "Video - safe mode fallback", true ))
		{
			CommandLine()->AppendParm( "-safe", NULL );
			return (InitReturnVal_t)INIT_RESTART;
		}
		return INIT_FAILED;
	}

	if ( Sys_MessageBox( "Failed to set video mode - resetting to defaults.\n\nGame will now restart with the new video settings.", "Video mode warning", true ) )
	{
		CommandLine()->AppendParm( "-autoconfig", NULL );
		return (InitReturnVal_t)INIT_RESTART;
	}

	return INIT_FAILED;
}


//-----------------------------------------------------------------------------
// Purpose: Main loop for non-dedicated servers
//-----------------------------------------------------------------------------
int CEngineAPI::RunListenServer()
{
	//
	// NOTE: Systems set up here should depend on the mod 
	// Systems which are mod-independent should be set up in the launcher or Init()
	//

	// Innocent until proven guilty
	int nRunResult = RUN_OK;

	// Happens every time we start up and shut down a mod
	if ( ModInit( m_StartupInfo.m_pInitialMod, m_StartupInfo.m_pInitialGame ) )
	{
		CModAppSystemGroup modAppSystemGroup( false, m_StartupInfo.m_pParentAppSystemGroup );

		// Store off the app system factory...
		g_AppSystemFactory = modAppSystemGroup.GetFactory();

		nRunResult = modAppSystemGroup.Run();

		g_AppSystemFactory = NULL;

		// Shuts down the mod
		ModShutdown();

		// Disconnects from the editor window
		videomode->SetGameWindow( NULL );
	}

	// Closes down things that were set up in OnStartup
	// FIXME: OnStartup + OnShutdown should be removed + moved into the launcher
	// or the launcher code should be merged into the engine into the code in OnStartup/OnShutdown
	OnShutdown();

	return nRunResult;
}

#if 0
CON_COMMAND( bigalloc, "huge alloc crash" )
{
	Msg( "pre-crash %d\n", g_pMemAlloc->MemoryAllocFailed() );
	void *buf = malloc( UINT_MAX );
	Msg( "post-alloc %d\n", g_pMemAlloc->MemoryAllocFailed() );
	*(int *)buf = 0;
}
#endif

extern void S_ClearBuffer();

extern "C" void __cdecl FailSafe( unsigned int uStructuredExceptionCode, struct _EXCEPTION_POINTERS * pExceptionInfo	)
{
	// Nothing, this just catches a crash when creating the comment block
}
#endif // #ifndef DEDICATED

#ifdef DEDICATED
PAGED_POOL_INFO_t g_pagedpoolinfo;
char g_minidumpinfo[ 4096 ] = {0};
#else
extern PAGED_POOL_INFO_t g_pagedpoolinfo;
extern char g_minidumpinfo[ 4096 ];
#endif
extern bool g_bUpdateMinidumpComment;
void GetSpew( char *buf, size_t buflen );
extern int  gHostSpawnCount;
extern int g_nMapLoadCount;

static char g_ppi[ 512 ];
static PAGED_POOL_INFO_t g_final;

// Turn this to 1 to allow for > 3kb of comments in dumps
static ConVar sys_minidumpexpandedspew( "sys_minidumpexpandedspew", "1" );

#if defined( LINUX_DESKTOP_CLIENT )

static sigjmp_buf g_mark;
static void linux_handler( int i )
{
    siglongjmp( g_mark, -1 );
}

#define DO_TRY		if ( sigsetjmp( g_mark, 1 ) == 0 )
#define DO_CATCH	else

#else

#define DO_TRY		try
#define DO_CATCH	catch ( ... )

#endif

class CErrorText
{
public:
	explicit CErrorText( int size ) : 
		m_Size( size ),
		m_errorText( new char[ size ] )
	{
		Q_memset( m_errorText, 0x00, m_Size );
	}

	~CErrorText()
	{
		delete [] m_errorText;
	}

	void SetMiniDumpComment( const char *errorText )
	{
#if !defined( NO_STEAM )
		SteamAPI_SetMiniDumpComment( m_errorText );
#endif
	}

	void BuildComment( char const *pchSysErrorText, bool bRealCrash )
	{
		extern int g_HostServerAbortCount, g_HostErrorCount, g_HostEndDemo;

#ifdef IS_WINDOWS_PC
		_se_translator_function curfilter = _set_se_translator( &FailSafe );
#elif defined( LINUX_DESKTOP_CLIENT )
		__sighandler_t curfilter = signal( SIGSEGV, linux_handler );
#endif

		DO_TRY
		{
			int nSize = m_Size;

			bool bExtendedSpew = sys_minidumpexpandedspew.GetBool();
			if ( !bExtendedSpew )
			{
				nSize = Min( nSize, 3500 );
			}

			Q_memset( m_errorText, 0x00, nSize );

			if ( pchSysErrorText )
			{
				// Strip trailing return character (note this overwrites the return character built into the string)
				char *pchFixup = (char *)pchSysErrorText;
				int lenFixed = Q_strlen( pchFixup );
				if ( pchFixup[ lenFixed - 1 ] == '\n' )
				{
					pchFixup[ lenFixed - 1 ] = 0;
				}
				V_snprintf( m_errorText, nSize, "Sys_Error( %s )\nUptime( %f )\n", pchFixup, Plat_FloatTime() );
			}
			else
			{
				V_snprintf( m_errorText, nSize, "Crash\nUptime( %f )\n", Plat_FloatTime() );
			}

			// Add g_minidumpinfo from CL_SetSteamCrashComment().
			V_strncat( m_errorText, g_minidumpinfo, nSize );

			// Latch in case extended stuff below crashes
			SetMiniDumpComment( m_errorText );

			// Add Memory Status
			BuildCommentMemStatus( nSize );

			// Spew out paged pool stuff, etc.
			Plat_GetPagedPoolInfo( &g_final );
			V_snprintf( g_ppi, sizeof( g_ppi ),
				"\nPaged Pool\nprev PP PAGES: used: %lu, free %lu\nfinal PP PAGES: used: %lu, free %lu\nmemallocfail? = %u\n"
				"Active: %s SpawnCount %d MapLoad Count %d\nError count %d, end demo %d, abort count %d\n",
				g_pagedpoolinfo.numPagesUsed, 
				g_pagedpoolinfo.numPagesFree, 
				g_final.numPagesUsed,
				g_final.numPagesFree, 
				MemAlloc_MemoryAllocFailed(),
				( game && game->IsActiveApp() ) ? "active" : "inactive", 
				gHostSpawnCount, 
				g_nMapLoadCount,
				g_HostErrorCount, g_HostEndDemo, g_HostServerAbortCount );
			V_strncat( m_errorText, g_ppi, nSize );

			// Latch in case extended stuff below crashes
			SetMiniDumpComment( m_errorText );

			if ( bExtendedSpew )
			{
				BuildCommentExtended( nSize );
				SetMiniDumpComment( m_errorText );

#if defined( LINUX_DESKTOP_CLIENT )
				if( bRealCrash )
				{
					// bRealCrash is set when we're actually making a comment for a dump or error.
					AddFileToComment( "/proc/meminfo", nSize );
					AddFileToComment( "/proc/self/status", nSize );
					SetMiniDumpComment( m_errorText );

					// These are really. Useful, but really big, so disable them for now.
					//$ AddFileToComment( "/proc/self/maps", nSize );
					//$ SetMiniDumpComment( m_errorText );
				}
#endif
			}
		}
		DO_CATCH
		{
			// Oh oh
		}
		
#ifdef IS_WINDOWS_PC
		_set_se_translator( curfilter );
#elif defined( LINUX_DESKTOP_CLIENT )
		signal( SIGSEGV, curfilter );
#endif
	}

	void BuildCommentMemStatus( int nSize )
	{
#ifdef _WIN32
		double MbDiv = 1024.0 * 1024.0;

		MEMORYSTATUSEX	memStat;
		ZeroMemory( &memStat, sizeof( MEMORYSTATUSEX ) );
		memStat.dwLength = sizeof( MEMORYSTATUSEX );

		if ( GlobalMemoryStatusEx( &memStat ) )
		{
			char memstatus[ 256 ];
			V_snprintf( memstatus, sizeof( memstatus ), 
				"\nMemory\nmemusage( %d %% )\ntotalPhysical Mb(%.2f)\nfreePhysical Mb(%.2f)\ntotalPaging Mb(%.2f)\nfreePaging Mb(%.2f)\ntotalVirtualMem Mb(%.2f)\nfreeVirtualMem Mb(%.2f)\nextendedVirtualFree Mb(%.2f)\n",
				memStat.dwMemoryLoad,
				(double)memStat.ullTotalPhys / MbDiv,
				(double)memStat.ullAvailPhys / MbDiv,
				(double)memStat.ullTotalPageFile / MbDiv,
				(double)memStat.ullAvailPageFile / MbDiv,
				(double)memStat.ullTotalVirtual / MbDiv,
				(double)memStat.ullAvailVirtual / MbDiv,
				(double)memStat.ullAvailExtendedVirtual / MbDiv);
	
			V_strncat( m_errorText, memstatus, nSize );
		}

		HINSTANCE hInst = LoadLibrary( "Psapi.dll" );
		if ( hInst )
		{
			typedef BOOL (WINAPI *GetProcessMemoryInfoFn)(HANDLE, PPROCESS_MEMORY_COUNTERS, DWORD);
			GetProcessMemoryInfoFn fn = (GetProcessMemoryInfoFn)GetProcAddress( hInst, "GetProcessMemoryInfo" );
			if ( fn )
			{
				PROCESS_MEMORY_COUNTERS counters;

				ZeroMemory( &counters, sizeof( PROCESS_MEMORY_COUNTERS ) );
				counters.cb = sizeof( PROCESS_MEMORY_COUNTERS );

				if ( fn( GetCurrentProcess(), &counters, sizeof( PROCESS_MEMORY_COUNTERS ) ) )
				{
					char memstatus[ 256 ];

					V_snprintf( memstatus, sizeof( memstatus ),
						"\nProcess Memory\nWorkingSetSize Mb(%.2f)\nQuotaPagedPoolUsage Mb(%.2f)\nQuotaNonPagedPoolUsage: Mb(%.2f)\nPagefileUsage: Mb(%.2f)\n",
						(double)counters.WorkingSetSize / MbDiv,
						(double)counters.QuotaPagedPoolUsage / MbDiv,
						(double)counters.QuotaNonPagedPoolUsage / MbDiv,
						(double)counters.PagefileUsage / MbDiv );

					V_strncat( m_errorText, memstatus, nSize );
				}
			}

			FreeLibrary( hInst );
		}
#endif
	}

	void BuildCommentExtended( int nSize )
	{
		try
		{
			V_strncat( m_errorText, "\nPlugins Loaded\n", nSize );
			V_strncat( m_errorText, g_pServerPluginHandler->GetInstalledPluginInfo(), nSize );

			V_strncat( m_errorText, "\nAddons Loaded\n", nSize );
			CUtlVector<CUtlString> loadedVPKs;
			g_pFileSystem->GetVPKFileNames( loadedVPKs );
			FOR_EACH_VEC( loadedVPKs, hh )
			{
				char vpk[128];
				V_FileBase( loadedVPKs[hh].String(), vpk, sizeof( vpk ) );
				V_snprintf( vpk, sizeof( vpk ), "%s\n", loadedVPKs[hh].String() );
				V_strncat( m_errorText, vpk, nSize );
			}

			V_strncat( m_errorText, "\nConVars (non-default)\n\n", nSize );
			char header[ 128 ];
			V_snprintf( header, sizeof( header ), "%s\t%s\t%s\n", "var", "value", "default" );
			V_strncat( m_errorText, header, nSize );

			int len = V_strlen( m_errorText );
			if ( len < nSize )
			{
				int remainder = nSize - len;
				char *pbuf = m_errorText + len;

				ICvar::Iterator iter( g_pCVar );
				for ( iter.SetFirst() ; iter.IsValid() ; iter.Next() )
				{
					ConCommandBase *var = iter.Get();
					if ( var->IsCommand() )
						continue;

					const ConVar *cvar = ( const ConVar * )var;
					if ( cvar->GetFlags() & ( FCVAR_SERVER_CANNOT_QUERY | FCVAR_PROTECTED ) )
						continue;

					if ( !( cvar->GetFlags() & FCVAR_NEVER_AS_STRING ) )
					{
						char var1[ MAX_OSPATH ];
						char var2[ MAX_OSPATH ];

						Q_strncpy( var1, Host_CleanupConVarStringValue( cvar->GetString() ), sizeof( var1 ) );
						Q_strncpy( var2, Host_CleanupConVarStringValue( cvar->GetDefault() ), sizeof( var2 ) );

						if ( !Q_stricmp( var1, var2 ) )
							continue;
					}
					else
					{
						if ( cvar->GetFloat() == Q_atof( cvar->GetDefault() ) )
							continue;
					}

					char cvarcmd[ MAX_OSPATH ];
					
					int add = 0;
					if ( !( cvar->GetFlags() & FCVAR_NEVER_AS_STRING ) )
					{
						add = Q_snprintf( cvarcmd, sizeof(cvarcmd),"%s\n\t'%s' '%s'\n",
							cvar->GetName(), Host_CleanupConVarStringValue( cvar->GetString() ), cvar->GetDefault() );
					}
					else
					{
						add = Q_snprintf( cvarcmd, sizeof(cvarcmd),"%s\n\t'%f' '%f'\n",
						cvar->GetName(), cvar->GetFloat(), Q_atof( cvar->GetDefault() ) );
					}

					int toCopy = MIN( add, remainder );
					if ( toCopy <= 0 )
						break;

					Q_memcpy( pbuf, cvarcmd, toCopy );

					pbuf += toCopy;
					remainder -= toCopy;
					if ( remainder <= 0 )
						break;
				}
				*pbuf = 0;
			}

			V_strncat( m_errorText, "\nConsole History (reversed)\n\n", nSize );

			// Get console
			len = V_strlen( m_errorText );
			
			if ( len < nSize )
			{
				GetSpew( m_errorText + len, nSize - len );
			}
		}
		catch ( ... )
		{
			Q_strncat( m_errorText, "exception thrown building console/convar history!!!\n", nSize );
		}
	}

#if defined( LINUX_DESKTOP_CLIENT )

	void AddFileToComment( const char *filename, int nSize )
	{
		FILE *fh = fopen( filename, "r" );

		if ( fh )
		{
			int nStart = Q_strlen( m_errorText );
			int nMaxLen = nSize - nStart - 1;

			if ( nMaxLen > 0 )
			{
				size_t ret = fread( m_errorText + nStart, 1, nMaxLen, fh );
			}

			// Entire buffer should have been zeroed out, but just super sure...
			m_errorText[ nSize - 1 ] = 0;
			fclose( fh );
		}
	}

#endif // LINUX_DESKTOP_CLIENT

public:
	int		m_Size;
	char	*m_errorText;
};

#if defined( _X360 )
static CErrorText errorText( 3500 );
#else
static CErrorText errorText( 95000 );
#endif

void BuildMinidumpComment( char const *pchSysErrorText, bool bRealCrash )
{
	errorText.BuildComment( pchSysErrorText, bRealCrash );
}

#ifndef DEDICATED

void NoOpExceptionHandler( unsigned int nExceptionCode, _EXCEPTION_POINTERS *pException )
{
	// do nothing!
}

extern "C" void __cdecl WriteMiniDumpUsingExceptionInfoSource( unsigned int uStructuredExceptionCode, struct _EXCEPTION_POINTERS * pExceptionInfo )
{
	static bool s_bWritingMiniDump = false;
	if ( s_bWritingMiniDump )
		return;

	s_bWritingMiniDump = true;

	// TODO: dynamically set the minidump comment from contextual info about the crash (i.e current VPROF node)?
#if !defined( NO_STEAM )

	if ( g_bUpdateMinidumpComment )
	{
		BuildMinidumpComment( NULL, true );
	}

	// Write out the Steam one
	SteamAPI_WriteMiniDump( uStructuredExceptionCode, pExceptionInfo, build_number() );
	
#ifdef IS_WINDOWS_PC
	// Write out the tier0 one
	WriteMiniDumpUsingExceptionInfo( uStructuredExceptionCode, pExceptionInfo, MINIDUMP_WithDataSegs | MINIDUMP_WithIndirectlyReferencedMemory );
#endif

#ifdef IS_WINDOWS_PC
	// don't catch crashes in S_ClearBuffer
	_se_translator_function pfnOldCatchFun = _set_se_translator( NoOpExceptionHandler );
#endif

	// Clear DSound Buffers so the sound doesn't loop while the game shuts down
	try
	{
		S_ClearBuffer();
	}
	catch ( ... )
	{
	}

#ifdef IS_WINDOWS_PC
	// reset the exception handler back
	_set_se_translator( pfnOldCatchFun );
#endif

#endif

	s_bWritingMiniDump = false;
}

void __cdecl HandleValveCrash( unsigned int uStructuredExceptionCode, _EXCEPTION_POINTERS * pExceptionInfo )
{
	if ( IsDebug() )
	{
#ifdef IS_WINDOWS_PC
		// In debug builds use the minidumpmailer that brings up a UI
		WriteMiniDumpUsingExceptionInfo( uStructuredExceptionCode,
					pExceptionInfo,
					MINIDUMP_Normal );
#endif
	}
	else
	{
		// In release builds use the Steam minidump API.
		WriteMiniDumpUsingExceptionInfoSource( uStructuredExceptionCode, pExceptionInfo );
	}

#ifdef IS_WINDOWS_PC
	// We don't want global destructors in our process OR in any DLL to get executed.
	// _exit() avoids calling global destructors in our module, but not in other DLLs.
	TerminateProcess( GetCurrentProcess(), 100 );
#endif
}


//-----------------------------------------------------------------------------
// Purpose: Main 
//-----------------------------------------------------------------------------
int CEngineAPI::Run()
{
	if ( CommandLine()->FindParm("-insecure") )
	{
		extern void Host_DisallowSecureServers();
		Host_DisallowSecureServers();
	}

#ifdef _X360
	return RunListenServer(); // don't handle exceptions on 360 (because if we do then minidumps won't work at all)
#elif defined ( _WIN32 )
	// Ensure that we crash when we do something naughty in a callback
	// such as a window proc. Otherwise on a 64-bit OS the crashes will be
	// silently swallowed.
	EnableCrashingOnCrashes();

	// Catch unhandled crashes. A normal __try/__except block will not work across
	// the kernel callback boundary, but this does. To be clear, __try/__except
	// and try/catch will usually not catch exceptions in a WindowProc or other
	// callback that is called from kernel mode because 64-bit Windows cannot handle
	// throwing exceptions across that boundary. See this article for details:
	// http://blog.paulbetts.org/index.php/2010/07/20/the-case-of-the-disappearing-onload-exception-user-mode-callback-exceptions-in-x64/
	// Note that the unhandled exception function is not called when running
	// under a debugger, but that's fine because in that case we don't care about
	// recording minidumps.
	// The try/catch block still makes sense because it is a more reliable way
	// of catching exceptions that aren't in callbacks.
	MinidumpSetUnhandledExceptionFunction( HandleValveCrash );
	SetMiniDumpFunction( HandleValveCrash );

	if ( !Plat_IsInDebugSession() && !CommandLine()->FindParm( "-nominidumps") )
	{
		_set_se_translator( WriteMiniDumpUsingExceptionInfoSource );

		try  // this try block allows the SE translator to work
		{
			return RunListenServer();
		}
		catch( ... )
		{
#if defined(_WIN32) && !defined( _X360 )
			// We don't want global destructors in our process OR in any DLL to get executed.
			// _exit() avoids calling global destructors in our module, but not in other DLLs.
			TerminateProcess( GetCurrentProcess(), 100 );
#else
			_exit( 100 );
#endif
			return RUN_OK;
		}
	}
	else
	{
		return RunListenServer();
	}
#else
	// Breakpad should handle minidumps for POSIX platforms...
	return RunListenServer();
#endif
}
#endif // DEDICATED

bool g_bUsingLegacyAppSystems = false;

bool CModAppSystemGroup::AddLegacySystems()
{
	g_bUsingLegacyAppSystems = true;

	AppSystemInfo_t appSystems[] = 
	{
		{ "soundemittersystem", SOUNDEMITTERSYSTEM_INTERFACE_VERSION },
		{ "", "" }					// Required to terminate the list
	};

	if ( !AddSystems( appSystems ) ) 
		return false;

#if !defined( DEDICATED )
//	if ( CommandLine()->FindParm( "-tools" ) )
	{
		AppModule_t toolFrameworkModule = LoadModule( "engine" DLL_EXT_STRING );

		if ( !AddSystem( toolFrameworkModule, VTOOLFRAMEWORK_INTERFACE_VERSION ) )
			return false;
	}
#endif

	return true;
}

#define VERSION_KEY "PatchVersion="
#define NETWORK_VERSION_KEY "NetworkVersion="
#define PRODUCT_KEY "ProductName="
#define APPID_KEY "AppID="
#define PRODUCT_STRING "valve"
#define VERSION_STRING "1.0.1.0"

static CUtlString g_sVersionString;
static CUtlString g_sNetworkVersionString;
static CUtlString g_sProductString;

const char *Sys_GetVersionString()
{
	return g_sVersionString.String();
}

const char *Sys_GetNetworkVersionString()
{
	return g_sNetworkVersionString.String();
}

const char *Sys_GetProductString()
{
	return g_sProductString;
}

void ParseSteamInfFile( const char *szFileName, AppId_t &unSteamAppID )
{
	char *buffer;
	int bufsize = 0;
	FileHandle_t fp = NULL;
	const char *pbuf = NULL;
	int gotKeys = 0;

	// Mod's steam.inf is first option, the the steam.inf in the game GCF. 
	fp = g_pFileSystem->Open( szFileName, "r" );
	if ( fp )
	{
		bufsize = g_pFileSystem->Size( fp );
		buffer = ( char * )stackalloc( bufsize + 1 );
		Assert( buffer );

		int iBytesRead = g_pFileSystem->Read( buffer, bufsize, fp );
		g_pFileSystem->Close( fp );

		buffer[iBytesRead] = '\0';

		// Read 
		pbuf = buffer;

		while ( 1 )
		{
			pbuf = COM_Parse( pbuf );
			if ( !pbuf )
				break;

			if ( Q_strlen( com_token )  <= 0 )
				break;

			if ( gotKeys >= 4 )
			{
				break;
			}

			if ( !Q_strnicmp( com_token, VERSION_KEY, Q_strlen( VERSION_KEY ) ) )
			{
				char buf[ 256 ];
				Q_strncpy( buf, com_token+Q_strlen( VERSION_KEY ), sizeof( buf ) - 1 );
				buf[ sizeof( buf ) - 1 ] = '\0';

				g_sVersionString = buf;

				gotKeys++;
				continue;
			}

			if ( !Q_strnicmp( com_token, NETWORK_VERSION_KEY, Q_strlen( NETWORK_VERSION_KEY ) ) )
			{
				char buf[ 256 ];
				Q_strncpy( buf, com_token+Q_strlen( NETWORK_VERSION_KEY ), sizeof( buf ) - 1 );
				buf[ sizeof( buf ) - 1 ] = '\0';

				g_sNetworkVersionString = buf;

				gotKeys++;
				continue;
			}

			if ( !Q_strnicmp( com_token, PRODUCT_KEY, Q_strlen( PRODUCT_KEY ) ) )
			{
				char buf[ 256 ];
				Q_strncpy( buf, com_token+Q_strlen( PRODUCT_KEY ), sizeof( buf ) - 1 );
				buf[ sizeof( buf ) - 1 ] = '\0';

				g_sProductString = buf;

				gotKeys++;
				continue;
			}

			// Steam reads the AppID out of steam_appid.txt
			if ( !Q_strnicmp( com_token, APPID_KEY, Q_strlen( APPID_KEY ) ) )
			{
				char szAppID[32];
				Q_strncpy( szAppID, com_token + Q_strlen( APPID_KEY ), sizeof( szAppID ) - 1 );
				unSteamAppID = atoi(szAppID);
				gotKeys++;
				continue;
			}
		}
	}
}

void Sys_Version( bool bDedicated )
{
#if !defined(_X360)
	g_sVersionString = VERSION_STRING;
	g_sNetworkVersionString = VERSION_STRING;
	g_sProductString = PRODUCT_STRING;

	AppId_t unSteamAppID = k_uAppIdInvalid;

	ParseSteamInfFile( "steam.inf", unSteamAppID );

	if ( !g_pFileSystem->IsSteam() )
	{
		// if we aren't launched by Steam try reading a local perforce inf file
		// this lets us tell the internal staging/main builds to use the right app ids
		// if we arent launched by steam - we havent resolved our universe yet so we dont know
		// what it is - so check perforce.inf always for now
		ParseSteamInfFile( "perforce.inf", unSteamAppID );
	}

	if ( unSteamAppID != k_uAppIdInvalid && (!g_pFileSystem->IsSteam() || bDedicated ) )
	{
		// steamclient.dll doesn't know about steam.inf files in mod folder,
		// it excepts a steam_appid.txt in the root directory if the game is
		// not started through Steam. So we create one there containing the
		// current AppID 
		FILE *f = fopen( "steam_appid.txt", "wb" );
		if ( f )
		{
			char rgchAppID[256];
			Q_snprintf( rgchAppID, sizeof(rgchAppID), "%u\n", unSteamAppID );
			fwrite( rgchAppID, Q_strlen(rgchAppID)+1, 1, f );
			fclose( f );
		}
	}

#ifdef _WIN32
	else
	{		
		AssertMsg( !g_pFileSystem->FileExists( "perforce.inf" ), "<mod dir>\\perforce.inf included in a steam cache, remove it!" );
	}
#endif // _WIN32
#endif 
}

//-----------------------------------------------------------------------------
// Instantiate all main libraries
//-----------------------------------------------------------------------------
bool CModAppSystemGroup::Create()
{
	COM_TimestampedLog( "CModAppSystemGroup::Create() - Start" );

	// Parse AppID from steam.inf file
	Sys_Version( IsServerOnly() );

	//////////////////////////////////////////////////////////////////////////
	//
	// Matchmaking
	//

	Assert ( !g_pMatchmakingDllModule );

	// loads the matchmaking.dll
	g_pMatchmakingDllModule = g_pFileSystem->LoadModule(
		IsServerOnly() ? "matchmaking_ds" DLL_EXT_STRING : "matchmaking" DLL_EXT_STRING,
		"GAMEBIN", false );

	if ( g_pMatchmakingDllModule )
	{
		g_pfnMatchmakingFactory = Sys_GetFactory( g_pMatchmakingDllModule );
		if ( g_pfnMatchmakingFactory )
		{
			g_pIfaceMatchFramework = ( IMatchFramework * ) g_pfnMatchmakingFactory( IMATCHFRAMEWORK_VERSION_STRING, NULL );

			if ( !g_pIfaceMatchFramework )
			{
				Sys_Error( "Could not get matchmaking.dll interface from library matchmaking" );
			}
			
			// matchmaking.dll wasn't loaded by the time tier2 libraries were connecting,
			// set it up in engine now
			g_pMatchFramework = g_pIfaceMatchFramework;
		}
		else
		{
			Sys_Error( "Could not find factory interface in library matchmaking" );
		}
	}
	else
	{	
		// library failed to load
		Sys_Error( "Could not load library matchmaking" );
	}

	AddSystem( g_pIfaceMatchFramework, IMATCHFRAMEWORK_VERSION_STRING );
	
	Host_SubscribeForProfileEvents( true );

	//////////////////////////////////////////////////////////////////////////
	//
	// Client/server
	//

#ifndef DEDICATED
	if ( !IsServerOnly() )
	{
		if ( !ClientDLL_Load() )
			return false;
		ClientDLL_Connect();
	}
#endif

	if ( !ServerDLL_Load() )
		return false;

	IClientDLLSharedAppSystems *clientSharedSystems = 0;

#ifndef DEDICATED
	if ( !IsServerOnly() )
	{
		clientSharedSystems = ( IClientDLLSharedAppSystems * )g_ClientFactory( CLIENT_DLL_SHARED_APPSYSTEMS, NULL );
		if ( !clientSharedSystems )
			return AddLegacySystems();
	}
#endif

	IServerDLLSharedAppSystems *serverSharedSystems = ( IServerDLLSharedAppSystems * )g_ServerFactory( SERVER_DLL_SHARED_APPSYSTEMS, NULL );
	if ( !serverSharedSystems )
	{
		Assert( !"Expected both game and client .dlls to have or not have shared app systems interfaces!!!" );
		return AddLegacySystems();
	}

	// Load game and client .dlls and build list then
	CUtlVector< AppSystemInfo_t >	systems;

	int i;
	int serverCount = serverSharedSystems->Count();
	for ( i = 0 ; i < serverCount; ++i )
	{
		const char *dllName = serverSharedSystems->GetDllName( i );
		const char *interfaceName = serverSharedSystems->GetInterfaceName( i );

		AppSystemInfo_t info;
		info.m_pModuleName = dllName;
		info.m_pInterfaceName = interfaceName;

		systems.AddToTail( info );
	}

	if ( !IsServerOnly() )
	{
		int clientCount = clientSharedSystems->Count();
		for ( i = 0 ; i < clientCount; ++i )
		{
			const char *dllName = clientSharedSystems->GetDllName( i );
			const char *interfaceName = clientSharedSystems->GetInterfaceName( i );

			if ( ModuleAlreadyInList( systems, dllName, interfaceName ) )
				continue;

			AppSystemInfo_t info;
			info.m_pModuleName = dllName;
			info.m_pInterfaceName = interfaceName;

			systems.AddToTail( info );
		}
	}

	AppSystemInfo_t info;
	info.m_pModuleName = "";
	info.m_pInterfaceName = "";
	systems.AddToTail( info );

	if ( !AddSystems( systems.Base() ) ) 
		return false;

#if !defined( _LINUX )
//	if ( CommandLine()->FindParm( "-tools" ) )
	{
		AppModule_t toolFrameworkModule = LoadModule( "engine" DLL_EXT_STRING );

		if ( !AddSystem( toolFrameworkModule, VTOOLFRAMEWORK_INTERFACE_VERSION ) )
			return false;
	}
#endif

	COM_TimestampedLog( "CModAppSystemGroup::Create() - Finish" );

	return true;
}

//-----------------------------------------------------------------------------
// Purpose: Fixme, we might need to verify if the interface names differ for the client versus the server
// Input  : list - 
//			*moduleName - 
// Output : Returns true on success, false on failure.
//-----------------------------------------------------------------------------
bool CModAppSystemGroup::ModuleAlreadyInList( CUtlVector< AppSystemInfo_t >& list, const char *moduleName, const char *interfaceName )
{
	for ( int i = 0; i < list.Count(); ++i )
	{
		if ( !Q_stricmp( list[ i ].m_pModuleName, moduleName ) )
		{
			if ( Q_stricmp( list[ i ].m_pInterfaceName, interfaceName ) )
			{
				Error( "Game and client .dlls requesting different versions '%s' vs. '%s' from '%s'\n",
					list[ i ].m_pInterfaceName, interfaceName, moduleName );
			}
			return true;
		}
	}

	return false;
}

bool CModAppSystemGroup::PreInit()
{
	return true;
}

void SV_ShutdownGameDLL();
int CModAppSystemGroup::Main()
{
	int nRunResult = RUN_OK;

	if ( IsServerOnly() )
	{
		// Start up the game engine
		if ( eng->Load( true, host_parms.basedir ) )
		{
			// If we're using STEAM, pass the map cycle list as resource hints...
#if LATER
			if ( g_pFileSystem->IsSteam() )
			{
				char *hints;
				if ( BuildMapCycleListHints(&hints) )
				{
					g_pFileSystem->HintResourceNeed(hints, true);
				}
				if ( hints )
				{
					free(hints);
				}
			}
#endif
			// Dedicated server drives frame loop manually
			dedicated->RunServer();

			SV_ShutdownGameDLL();
		}
	}
	else
	{
		//TODO: Consider removing this code from all platforms, not just
		//Linux. This code means that if someone tries to close the window
		//during the opening cinematic, it won't quit the program.
#ifndef LINUX
		eng->SetQuitting( IEngine::QUIT_NOTQUITTING );
#endif

		COM_TimestampedLog( "eng->Load" );

		// Start up the game engine
		static const char engineLoadMessage[] = "Calling CEngine::Load";
		int64 nStartTime = ETWBegin( engineLoadMessage );
		if ( eng->Load( false, host_parms.basedir ) )					
		{
#if !defined(DEDICATED)
			ETWEnd( engineLoadMessage, nStartTime );
			toolframework->ServerInit( g_ServerFactory );

			if ( s_EngineAPI.MainLoop() )
			{
				nRunResult = RUN_RESTART;
			}

			// unload systems
			eng->Unload();

			toolframework->ServerShutdown();
#endif
			SV_ShutdownGameDLL();
		}
	}
	
	return nRunResult;
}

void CModAppSystemGroup::PostShutdown()
{
}

void CModAppSystemGroup::Destroy() 
{
	// unload game and client .dlls
	ServerDLL_Unload();
#ifndef DEDICATED
	if ( !IsServerOnly() )
	{
		ClientDLL_Unload();
	}
#endif
	
	/// Matchmaking

	Host_SubscribeForProfileEvents( false );

	FileSystem_UnloadModule( g_pMatchmakingDllModule );

	g_pIfaceMatchFramework = NULL;
	g_pMatchmakingDllModule = NULL;
	g_pfnMatchmakingFactory = NULL;
	g_pMatchFramework = NULL;
}

//-----------------------------------------------------------------------------
// Console command to toggle back and forth between the engine running or not
//-----------------------------------------------------------------------------
#ifndef DEDICATED
void EditorToggle_f()
{
	// Will switch back to the editor
	bool bActive = (eng->GetState() != IEngine::DLL_PAUSED);
	s_EngineAPI.ActivateSimulation( !bActive );
}
#endif // DEDICATED



//-----------------------------------------------------------------------------
//
// Purpose: Expose engine interface to launcher	for dedicated servers
//
//-----------------------------------------------------------------------------
class CDedicatedServerAPI : public CTier3AppSystem< IDedicatedServerAPI >
{
	typedef CTier3AppSystem< IDedicatedServerAPI > BaseClass;

public:
	CDedicatedServerAPI() :
	  m_pDedicatedServer( 0 )
	{
	}
	virtual bool Connect( CreateInterfaceFn factory );
	virtual void Disconnect();
	virtual void *QueryInterface( const char *pInterfaceName );

	virtual bool ModInit( ModInfo_t &info );
	virtual void ModShutdown( void );

	virtual bool RunFrame( void );

	virtual void AddConsoleText( char *text );
	virtual void UpdateStatus(float *fps, int *nActive, int *nMaxPlayers, char *pszMap, int maxlen );
	virtual void UpdateHostname(char *pszHostname, int maxlen);

	virtual void SetSubProcessID( int nID, int nChildSocketHandle );

	static void PreMinidumpCallback( void *pvContext );
	void PreMinidumpCallbackImpl();

private:
	int BuildMapCycleListHints( char **hints );

	CModAppSystemGroup *m_pDedicatedServer;
};

void CDedicatedServerAPI::SetSubProcessID( int nId, int nChildSocketHandle )
{
	g_nForkID = nId;
	g_nSocketToParentProcess = nChildSocketHandle;
}

// Static method
void CDedicatedServerAPI::PreMinidumpCallback( void *pvContext )
{
	if ( !pvContext )
	{
		return;
	}
	
	((CDedicatedServerAPI *)pvContext)->PreMinidumpCallbackImpl();
}

void CDedicatedServerAPI::PreMinidumpCallbackImpl()
{
	// Win32 dedicated servers build a minidump comment in the exception handler itself
#if defined( LINUX )
	fprintf( stderr, "PreMinidumpCallback: updating dump comment\n" );
	BuildMinidumpComment( NULL, true );
#endif
}


//-----------------------------------------------------------------------------
// Singleton
//-----------------------------------------------------------------------------
EXPOSE_SINGLE_INTERFACE( CDedicatedServerAPI, IDedicatedServerAPI, VENGINE_HLDS_API_VERSION );

bool g_bIsVGuiBasedDedicatedServer = false; // Assume use convar
//-----------------------------------------------------------------------------
// Connect, disconnect
//-----------------------------------------------------------------------------
bool CDedicatedServerAPI::Connect( CreateInterfaceFn factory ) 
{ 
#if !defined(NO_STEAM) && defined(USE_BREAKPAD_HANDLER)
	if ( !CommandLine()->FindParm( "-nobreakpad" ) )
	{
		Msg( "Using breakpad minidump system\n" );
		SteamAPI_UseBreakpadCrashHandler( CFmtStr( "%d", build_number() ), __DATE__, __TIME__, false /*full_memory_dumps*/, this, &CDedicatedServerAPI::PreMinidumpCallback );
	}
#endif
	if ( CommandLine()->FindParm( "-sv_benchmark" ) != 0 )
	{
		Plat_SetBenchmarkMode( true );
	}

	// Store off the app system factory...
	g_AppSystemFactory = factory;

	if ( !BaseClass::Connect( factory ) )
		return false;

	dedicated = ( IDedicatedExports * )factory( VENGINE_DEDICATEDEXPORTS_API_VERSION, NULL );
	if ( !dedicated )
		return false;

	g_pFileSystem = g_pFullFileSystem;
	g_pFileSystem->SetWarningFunc( Warning );

	if ( !Shader_Connect( false ) )
		return false;

	if ( !g_pStudioRender )
	{
		Sys_Error( "Unable to init studio render system version %s\n", STUDIO_RENDER_INTERFACE_VERSION );
		return false;
	}

	g_pPhysics = (IPhysics*)factory( VPHYSICS_INTERFACE_VERSION, NULL );

	if ( !g_pDataCache || !g_pPhysics || !g_pMDLCache )
	{
		Warning( "Engine wasn't able to acquire required interfaces!\n" );
		return false;
	}

	ConnectMDLCacheNotify();

#ifndef DEDICATED
	splitscreen->Init();
#endif

	return true; 
}

void CDedicatedServerAPI::Disconnect() 
{
#ifndef DEDICATED
	splitscreen->Shutdown();
#endif

	DisconnectMDLCacheNotify();

	g_pPhysics = NULL;

	Shader_Disconnect();

	g_pFileSystem = NULL;

	ConVar_Unregister();

	dedicated = NULL;

	BaseClass::Disconnect();

	g_AppSystemFactory = NULL;
}

//-----------------------------------------------------------------------------
// Query interface
//-----------------------------------------------------------------------------
void *CDedicatedServerAPI::QueryInterface( const char *pInterfaceName )
{
	// Loading the engine DLL mounts *all* engine interfaces
	CreateInterfaceFn factory = Sys_GetFactoryThis();	// This silly construction is necessary
	return factory( pInterfaceName, NULL );				// to prevent the LTCG compiler from crashing.
}

//-----------------------------------------------------------------------------
// Creates the hint list for a multiplayer map rotation from the map cycle.
// The map cycle message is a text string with CR/CRLF separated lines.
//	-removes comments
//	-removes arguments
//-----------------------------------------------------------------------------
const char *szCommonPreloads  = "MP_Preloads";
const char *szReslistsBaseDir = "reslists2";
const char *szReslistsExt     = ".lst";

int CDedicatedServerAPI::BuildMapCycleListHints(char **hints)
{
	char szMap[ MAX_OSPATH + 2 ]; // room for one path plus <CR><LF>
	unsigned int length;
	char szMod[MAX_OSPATH];

	// Determine the mod directory.
	Q_FileBase(com_gamedir, szMod, sizeof( szMod ) );

	// Open mapcycle.txt
	char cszMapCycleTxtFile[MAX_OSPATH];
	Q_snprintf(cszMapCycleTxtFile, sizeof( cszMapCycleTxtFile ), "%s\\mapcycle.txt", szMod);
	FileHandle_t pFile = g_pFileSystem->Open(cszMapCycleTxtFile, "rb");
	if ( pFile == FILESYSTEM_INVALID_HANDLE )
	{
		ConMsg("Unable to open %s", cszMapCycleTxtFile);
		return 0;
	}

	// Start off with the common preloads.
	Q_snprintf(szMap, sizeof( szMap ), "%s\\%s\\%s%s\r\n", szReslistsBaseDir, szMod, szCommonPreloads, szReslistsExt);
	int hintsSize = strlen(szMap) + 1;
	*hints = (char*)malloc( hintsSize );
	if ( *hints == NULL )
	{
		ConMsg("Unable to allocate memory for map cycle hints list");
		g_pFileSystem->Close( pFile );
		return 0;
	}
	Q_strncpy( *hints, szMap, hintsSize );
		
	// Read in and parse mapcycle.txt
	length = g_pFileSystem->Size(pFile);
	if ( length )
	{
		char *pStart = (char *)malloc(length);
		if ( pStart && ( 1 == g_pFileSystem->Read(pStart, length, pFile) )
		   )
		{
			const char *pFileList = pStart;

			while ( 1 )
			{
				pFileList = COM_Parse( pFileList );
				if ( strlen( com_token ) <= 0 )
					break;

				Q_strncpy(szMap, com_token, sizeof(szMap));

				// Any more tokens on this line?
				if ( COM_TokenWaiting( pFileList ) )
				{
					pFileList = COM_Parse( pFileList );
				}

				char mapLine[sizeof(szMap)];
				Q_snprintf(mapLine, sizeof(mapLine), "%s\\%s\\%s%s\r\n", szReslistsBaseDir, szMod, szMap, szReslistsExt);
				*hints = (char*)realloc(*hints, strlen(*hints) + 1 + strlen(mapLine) + 1); // count NULL string terminators
				if ( *hints == NULL )
				{
					ConMsg("Unable to reallocate memory for map cycle hints list");
					g_pFileSystem->Close( pFile );
					return 0;
				}
				Q_strncat(*hints, mapLine, hintsSize, COPY_ALL_CHARACTERS);
			}
		}
	}

	g_pFileSystem->Close(pFile);

	// Tack on <moddir>\mp_maps.txt to the end to make sure we load reslists for all multiplayer maps we know of
	Q_snprintf(szMap, sizeof( szMap ), "%s\\%s\\mp_maps.txt\r\n", szReslistsBaseDir, szMod);
	*hints = (char*)realloc(*hints, strlen(*hints) + 1 + strlen(szMap) + 1); // count NULL string terminators
	Q_strncat( *hints, szMap, hintsSize, COPY_ALL_CHARACTERS );

	return 1;
}

//-----------------------------------------------------------------------------
// Purpose: 
// Input  : type - 0 == normal, 1 == dedicated server
//			*instance - 
//			*basedir - 
//			*cmdline - 
//			launcherFactory - 
//-----------------------------------------------------------------------------

bool CDedicatedServerAPI::ModInit( ModInfo_t &info )
{
	g_bIsVGuiBasedDedicatedServer = dedicated->IsGuiDedicatedServer();

	eng->SetQuitting( IEngine::QUIT_NOTQUITTING );

	// Set up the engineparms_t which contains global information about the mod
	host_parms.basedir = const_cast<char*>(info.m_pBaseDirectory);
	host_parms.mod = const_cast<char*>(GetModDirFromPath(info.m_pInitialMod));
	host_parms.game = const_cast<char*>(info.m_pInitialGame);

	g_bTextMode = info.m_bTextMode;

	TRACEINIT( COM_InitFilesystem( info.m_pInitialMod ), COM_ShutdownFileSystem() );
	materials->ModInit();

	// Setup the material system config record, CreateGameWindow depends on it
	// (when we're running stand-alone)
#ifndef DEDICATED
	InitMaterialSystemConfig( true );						// !!should this be called standalone or not?
#endif

	// Initialize general game stuff and create the main window
	if ( game->Init( NULL ) )
	{
		m_pDedicatedServer = new CModAppSystemGroup( true, info.m_pParentAppSystemGroup );

		// Store off the app system factory...
		g_AppSystemFactory = m_pDedicatedServer->GetFactory();

		m_pDedicatedServer->Run();
		return true;
	}

	return false;
}

void CDedicatedServerAPI::ModShutdown( void )
{
	if ( m_pDedicatedServer )
	{
		delete m_pDedicatedServer;
		m_pDedicatedServer = NULL;
	}

	g_AppSystemFactory = NULL;

	// Unload GL, Sound, etc.
	eng->Unload();

	// Shut down memory, etc.
	game->Shutdown();

	materials->ModShutdown();
	TRACESHUTDOWN( COM_ShutdownFileSystem() );
}

bool CDedicatedServerAPI::RunFrame( void )
{
	// Bail if someone wants to quit.
	if ( eng->GetQuitting() != IEngine::QUIT_NOTQUITTING )
	{
		return false;
	}

	// Run engine frame
	eng->Frame();
	return true;
}

void CDedicatedServerAPI::AddConsoleText( char *text )
{
	Cbuf_AddText( CBUF_SERVER, text );
}

void CDedicatedServerAPI::UpdateStatus(float *fps, int *nActive, int *nMaxPlayers, char *pszMap, int maxlen )
{
	Host_GetHostInfo( fps, nActive, nMaxPlayers, pszMap, maxlen );
}

void CDedicatedServerAPI::UpdateHostname(char *pszHostname, int maxlen)
{
	if ( pszHostname && ( maxlen > 0 ) )
	{
		Q_strncpy( pszHostname, sv.GetName(), maxlen );
	}
}

#ifndef DEDICATED

class CGameUIFuncs : public IGameUIFuncs
{
public:
	bool IsKeyDown( const char *keyname, bool& isdown )
	{
		isdown = false;
		if ( !g_ClientDLL )
			return false;

		return g_ClientDLL->IN_IsKeyDown( keyname, isdown );
	}

	const char	*GetBindingForButtonCode( ButtonCode_t code )
	{
		return ::Key_BindingForKey( code );
	}

	virtual ButtonCode_t GetButtonCodeForBind( const char *bind, int userId )
	{
		const char *pKeyName = Key_NameForBinding( bind , userId );
		if ( !pKeyName )
			return KEY_NONE;
		return g_pInputSystem->StringToButtonCode( pKeyName ) ;
	}

	void GetVideoModes( struct vmode_s **ppListStart, int *pCount )
	{
		if ( videomode )
		{
			*pCount = videomode->GetModeCount();
			*ppListStart = videomode->GetMode( 0 );
		}
		else
		{
			*pCount = 0;
			*ppListStart = NULL;
		}
	}

	void GetDesktopResolution( int &width, int &height )
	{
		int refreshrate;
		game->GetDesktopInfo( width, height, refreshrate );
	}

	virtual void SetFriendsID( uint friendsID, const char *friendsName )
	{
		GetLocalClient().SetFriendsID( friendsID, friendsName );
	}

	bool IsConnectedToVACSecureServer()
	{
		if ( GetBaseLocalClient().IsConnected() )
			return Steam3Client().BGSSecure();
		return false;
	}
};

EXPOSE_SINGLE_INTERFACE( CGameUIFuncs, IGameUIFuncs, VENGINE_GAMEUIFUNCS_VERSION );

#endif
