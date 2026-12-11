//====== Copyright 1996-2004, Valve Corporation, All rights reserved. =======
//
// Purpose: 
//
// Build Notes: In order for the coroutine system to work a few build options
//				need to be set for coroutine.cpp itself.  These are the VPC
//				entries for those options:
//	$Compiler
//	{
//		$EnableC++Exceptions				"No"
//		$BasicRuntimeChecks					"Default"
//		$EnableFloatingPointExceptions		"No"
//	}
//
//			If you have not set these options you will get a strange popup in
//		Visual Studio at the end of Coroutine_Continue().
//
//=============================================================================

//#include "pch_vstdlib.h"

#include "vstdlib/coroutine.h"
#include "tier0/vprof.h"
#include "tier1/utllinkedlist.h"
#include "tier1/utlvector.h"

#include <setjmp.h>

// for debugging
//#define CHECK_STACK_CORRUPTION

#if defined( __aarch64__ ) || defined( __arm64__ )
#define COROUTINE_PTHREAD_IMPL 1
#include <pthread.h>
#endif


#ifndef STEAM
#define PvAlloc(x) malloc(x)
#define FreePv(x) free(x)
#define RelAssert(x) Assert(x)
#endif

#ifdef CHECK_STACK_CORRUPTION
#include "tier1/checksum_md5.h"
#include "../tier1/checksum_md5.cpp"
#endif // CHECK_STACK_CORRUPTION

//#define COROUTINE_TRACE
#ifdef COROUTINE_TRACE
#include "tier1/fmtstr.h"
static CFmtStr g_fmtstr;
#ifdef WIN32
extern "C"	__declspec(dllimport) void __stdcall OutputDebugStringA( const char * );
#else
void OutputDebugStringA( const char *pchMsg ) { fprintf( stderr, pchMsg ); fflush( stderr ); } 
#endif
#define CoroutineDbgMsg( fmt, ... ) \
{ \
 g_fmtstr.sprintf( fmt, ##__VA_ARGS__ ); \
 OutputDebugStringA( g_fmtstr ); \
}
#else
#define CoroutineDbgMsg( pchMsg, ... )
#endif // COROUTINE_TRACE

#ifdef COROUTINE_PTHREAD_IMPL

static const char *k_pchDebugMsg_GenericBreak = (const char *)1;

struct Arm64CoroutineCancelled_t {};

class CCoroutineMgr;

struct Arm64CoroutineState_t
{
	pthread_t m_thread;
	pthread_mutex_t m_mutex;
	pthread_cond_t m_cond;
	bool m_bThreadStarted;
	bool m_bTurnForCoroutine;
	bool m_bDone;
	bool m_bCancelRequested;
	int m_nPendingDebugAction;
	const char *m_pchDebugMsg;
	const char *m_pchName;
	CoroutineFunc_t m_pFunc;
	void *m_pvParam;
	byte *m_pStackHigh;
	CCoroutineMgr *m_pOwnerMgr;
#ifdef COROUTINE_TRACE
	HCoroutine m_hCoroutine;
#endif
};

static Arm64CoroutineState_t *AllocArm64CoroutineState()
{
	Arm64CoroutineState_t *pState = new Arm64CoroutineState_t;
	memset( pState, 0, sizeof( *pState ) );
	pthread_mutex_init( &pState->m_mutex, NULL );
	pthread_cond_init( &pState->m_cond, NULL );
	pState->m_pchName = "(none)";
	return pState;
}

static void DestroyArm64CoroutineState( Arm64CoroutineState_t *pState )
{
	if ( !pState )
		return;

	if ( pState->m_bThreadStarted )
	{
		if ( pthread_equal( pthread_self(), pState->m_thread ) )
		{
			pState->m_bCancelRequested = true;
			return;
		}
		if ( !pState->m_bDone )
		{
			pthread_mutex_lock( &pState->m_mutex );
			pState->m_bCancelRequested = true;
			pState->m_bTurnForCoroutine = true;
			pthread_cond_signal( &pState->m_cond );
			pthread_mutex_unlock( &pState->m_mutex );
		}
		pthread_join( pState->m_thread, NULL );
		pState->m_bThreadStarted = false;
	}

	pthread_cond_destroy( &pState->m_cond );
	pthread_mutex_destroy( &pState->m_mutex );
	delete pState;
}

class CCoroutine
{
public:
	CCoroutine() : m_pState( NULL ), m_pchName( "(none)" ) {}
	~CCoroutine()
	{
		DestroyArm64CoroutineState( m_pState );
		m_pState = NULL;
	}

#ifdef DBGFLAG_VALIDATE
	void Validate( CValidator &validator, const char *pchName )
	{
		validator.Push( "CCoroutine", this, pchName );
		validator.ClaimMemory( m_pState );
		validator.Pop();
	}
#endif

	Arm64CoroutineState_t *m_pState;
	const char *m_pchName;
};

class CCoroutineMgr
{
public:
	CCoroutineMgr()
	{
		HCoroutine hMainCoroutine = m_ListCoroutines.AddToTail();
		m_ListCoroutines[hMainCoroutine].m_pchName = "(main)";
		m_VecCoroutineStack.AddToTail( hMainCoroutine );
	}

	HCoroutine CreateCoroutine( CoroutineFunc_t pFunc, void *pvParam )
	{
		HCoroutine hCoroutine = m_ListCoroutines.AddToTail();
		CCoroutine &cr = m_ListCoroutines[hCoroutine];
		cr.m_pState = AllocArm64CoroutineState();
		cr.m_pState->m_pFunc = pFunc;
		cr.m_pState->m_pvParam = pvParam;
		cr.m_pState->m_pchName = "(no name set)";
		cr.m_pchName = "(no name set)";
#ifdef COROUTINE_TRACE
		cr.m_pState->m_hCoroutine = hCoroutine;
#endif
		return hCoroutine;
	}

	HCoroutine GetActiveCoroutineHandle()
	{
		return m_VecCoroutineStack[m_VecCoroutineStack.Count() - 1];
	}

	CCoroutine &GetActiveCoroutine()
	{
		return m_ListCoroutines[GetActiveCoroutineHandle()];
	}

	bool IsValidCoroutine( HCoroutine hCoroutine )
	{
		return m_ListCoroutines.IsValidIndex( hCoroutine ) && hCoroutine > 0;
	}

	void SetActiveCoroutine( HCoroutine hCoroutine )
	{
		m_VecCoroutineStack.AddToTail( hCoroutine );
	}

	void PopCoroutineStack()
	{
		Assert( m_VecCoroutineStack.Count() > 1 );
		m_VecCoroutineStack.Remove( m_VecCoroutineStack.Count() - 1 );
	}

	bool IsAnyCoroutineActive()
	{
		return m_VecCoroutineStack.Count() > 1;
	}

	void DeleteCoroutine( HCoroutine hCoroutine )
	{
		m_ListCoroutines.Remove( hCoroutine );
	}

#ifdef DBGFLAG_VALIDATE
	void Validate( CValidator &validator, const char *pchName )
	{
		validator.Push( "CCoroutineMgr", this, pchName );
		ValidateObj( m_ListCoroutines );
		FOR_EACH_LL( m_ListCoroutines, iRoutine )
		{
			ValidateObj( m_ListCoroutines[iRoutine] );
		}
		ValidateObj( m_VecCoroutineStack );
		validator.Pop();
	}
#endif

private:
	CUtlLinkedList<CCoroutine, HCoroutine> m_ListCoroutines;
	CUtlVector<HCoroutine> m_VecCoroutineStack;
};

CTHREADLOCALPTR( CCoroutineMgr ) g_ThreadLocalCoroutineMgr;
CUtlVector< CCoroutineMgr * > g_VecPCoroutineMgr;
CThreadMutex g_ThreadMutexCoroutineMgr;

CCoroutineMgr &GCoroutineMgr()
{
	if ( !g_ThreadLocalCoroutineMgr )
	{
		AUTO_LOCK( g_ThreadMutexCoroutineMgr );
		g_ThreadLocalCoroutineMgr = new CCoroutineMgr();
		g_VecPCoroutineMgr.AddToTail( g_ThreadLocalCoroutineMgr );
	}
	return *g_ThreadLocalCoroutineMgr;
}

void Coroutine_ReleaseThreadMemory()
{
	AUTO_LOCK( g_ThreadMutexCoroutineMgr );
	if ( g_ThreadLocalCoroutineMgr != NULL )
	{
		int iCoroutineMgr = g_VecPCoroutineMgr.Find( g_ThreadLocalCoroutineMgr );
		if ( iCoroutineMgr != g_VecPCoroutineMgr.InvalidIndex() )
		{
			delete g_VecPCoroutineMgr[iCoroutineMgr];
			g_VecPCoroutineMgr.Remove( iCoroutineMgr );
		}
		g_ThreadLocalCoroutineMgr = NULL;
	}
}

static void HandlePendingDebugAction( Arm64CoroutineState_t *pState )
{
	while ( pState->m_nPendingDebugAction != 0 )
	{
		int nAction = pState->m_nPendingDebugAction;
		const char *pchMsg = pState->m_pchDebugMsg;
		pState->m_nPendingDebugAction = 0;
		pState->m_pchDebugMsg = NULL;

		g_ThreadLocalCoroutineMgr = pState->m_pOwnerMgr;
		if ( nAction == 2 && pchMsg )
		{
			AssertMsg1( !"Coroutine assert requested", "%s", pchMsg );
		}
		else
		{
			DebuggerBreakIfDebugging();
		}
		g_ThreadLocalCoroutineMgr = NULL;

		pthread_mutex_lock( &pState->m_mutex );
		pState->m_bTurnForCoroutine = false;
		pthread_cond_signal( &pState->m_cond );
		while ( !pState->m_bTurnForCoroutine && !pState->m_bCancelRequested )
		{
			pthread_cond_wait( &pState->m_cond, &pState->m_mutex );
		}
		if ( pState->m_bCancelRequested )
		{
			pthread_mutex_unlock( &pState->m_mutex );
			throw Arm64CoroutineCancelled_t();
		}
		pthread_mutex_unlock( &pState->m_mutex );
	}
}

static void *CoroutineThreadTrampoline( void *pv )
{
	Arm64CoroutineState_t *pState = (Arm64CoroutineState_t *)pv;
	byte stackMarker = 0;

	pthread_mutex_lock( &pState->m_mutex );
	while ( !pState->m_bTurnForCoroutine && !pState->m_bCancelRequested )
	{
		pthread_cond_wait( &pState->m_cond, &pState->m_mutex );
	}
	if ( pState->m_bCancelRequested )
	{
		pState->m_bDone = true;
		pState->m_bTurnForCoroutine = false;
		pthread_cond_signal( &pState->m_cond );
		pthread_mutex_unlock( &pState->m_mutex );
		return NULL;
	}
	pState->m_pStackHigh = &stackMarker;
	pthread_mutex_unlock( &pState->m_mutex );

	try
	{
		HandlePendingDebugAction( pState );
		g_ThreadLocalCoroutineMgr = pState->m_pOwnerMgr;
		if ( pState->m_pFunc )
		{
			pState->m_pFunc( pState->m_pvParam );
		}
	}
	catch ( const Arm64CoroutineCancelled_t & )
	{
	}
	g_ThreadLocalCoroutineMgr = NULL;

	pthread_mutex_lock( &pState->m_mutex );
	pState->m_bDone = true;
	pState->m_bTurnForCoroutine = false;
	pthread_cond_signal( &pState->m_cond );
	pthread_mutex_unlock( &pState->m_mutex );
	return NULL;
}

HCoroutine Coroutine_Create( CoroutineFunc_t pFunc, void *pvParam )
{
	return GCoroutineMgr().CreateCoroutine( pFunc, pvParam );
}

static bool Internal_Coroutine_Continue( HCoroutine hCoroutine, const char *pchDebugMsg, const char *pchName )
{
	CCoroutineMgr &mgr = GCoroutineMgr();
	Assert( mgr.IsValidCoroutine( hCoroutine ) );
	if ( !mgr.IsValidCoroutine( hCoroutine ) )
		return false;

	mgr.SetActiveCoroutine( hCoroutine );
	CCoroutine &coroutine = mgr.GetActiveCoroutine();
	Arm64CoroutineState_t *pState = coroutine.m_pState;
	if ( pchName )
	{
		coroutine.m_pchName = pchName;
		pState->m_pchName = pchName;
	}

	pState->m_pOwnerMgr = &mgr;
	if ( pchDebugMsg == NULL )
	{
		pState->m_nPendingDebugAction = 0;
		pState->m_pchDebugMsg = NULL;
	}
	else if ( pchDebugMsg == k_pchDebugMsg_GenericBreak )
	{
		pState->m_nPendingDebugAction = 1;
		pState->m_pchDebugMsg = NULL;
	}
	else
	{
		pState->m_nPendingDebugAction = 2;
		pState->m_pchDebugMsg = pchDebugMsg;
	}

	if ( !pState->m_bThreadStarted )
	{
		pthread_attr_t attr;
		pthread_attr_init( &attr );
		pthread_attr_setstacksize( &attr, 1024u * 1024u );
		int rc = pthread_create( &pState->m_thread, &attr, CoroutineThreadTrampoline, pState );
		pthread_attr_destroy( &attr );
		if ( rc != 0 )
		{
			AssertMsg1( 0, "Coroutine pthread_create failed (%d)", rc );
			mgr.PopCoroutineStack();
			mgr.DeleteCoroutine( hCoroutine );
			return false;
		}
		pState->m_bThreadStarted = true;
	}

	pthread_mutex_lock( &pState->m_mutex );
	pState->m_bTurnForCoroutine = true;
	pthread_cond_signal( &pState->m_cond );
	while ( pState->m_bTurnForCoroutine && !pState->m_bDone )
	{
		pthread_cond_wait( &pState->m_cond, &pState->m_mutex );
	}
	bool bDone = pState->m_bDone;
	pthread_mutex_unlock( &pState->m_mutex );

	bool bStillRunning = true;
	if ( bDone )
	{
		mgr.DeleteCoroutine( hCoroutine );
		bStillRunning = false;
	}

	mgr.PopCoroutineStack();
	return bStillRunning;
}

bool Coroutine_Continue( HCoroutine hCoroutine, const char *pchName )
{
	return Internal_Coroutine_Continue( hCoroutine, NULL, pchName );
}

void Coroutine_Cancel( HCoroutine hCoroutine )
{
	if ( GCoroutineMgr().IsValidCoroutine( hCoroutine ) )
	{
		GCoroutineMgr().DeleteCoroutine( hCoroutine );
	}
}

void Coroutine_DebugBreak( HCoroutine hCoroutine )
{
	Internal_Coroutine_Continue( hCoroutine, k_pchDebugMsg_GenericBreak, NULL );
}

void Coroutine_DebugAssert( HCoroutine hCoroutine, const char *pchMsg )
{
	Internal_Coroutine_Continue( hCoroutine, pchMsg ? pchMsg : "Coroutine assertion", NULL );
}

bool Coroutine_IsActive()
{
	return GCoroutineMgr().IsAnyCoroutineActive();
}

HCoroutine Coroutine_GetCurrentlyActive()
{
	Assert( Coroutine_IsActive() );
	return GCoroutineMgr().GetActiveCoroutineHandle();
}

void Coroutine_YieldToMain()
{
	Assert( Coroutine_IsActive() );
	Arm64CoroutineState_t *pState = GCoroutineMgr().GetActiveCoroutine().m_pState;
	g_ThreadLocalCoroutineMgr = NULL;

	pthread_mutex_lock( &pState->m_mutex );
	pState->m_bTurnForCoroutine = false;
	pthread_cond_signal( &pState->m_cond );
	while ( !pState->m_bTurnForCoroutine && !pState->m_bCancelRequested )
	{
		pthread_cond_wait( &pState->m_cond, &pState->m_mutex );
	}
	if ( pState->m_bCancelRequested )
	{
		pthread_mutex_unlock( &pState->m_mutex );
		throw Arm64CoroutineCancelled_t();
	}
	pthread_mutex_unlock( &pState->m_mutex );

	HandlePendingDebugAction( pState );
	g_ThreadLocalCoroutineMgr = pState->m_pOwnerMgr;
}

size_t Coroutine_GetStackDepth()
{
	Assert( GCoroutineMgr().IsAnyCoroutineActive() );
	if ( !GCoroutineMgr().IsAnyCoroutineActive() )
		return 0;

	byte localMarker = 0;
	Arm64CoroutineState_t *pState = GCoroutineMgr().GetActiveCoroutine().m_pState;
	if ( !pState || !pState->m_pStackHigh )
		return 0;
	return (size_t)( pState->m_pStackHigh - &localMarker );
}

void Coroutine_ValidateGlobals( class CValidator &validator )
{
#ifdef DBGFLAG_VALIDATE
	AUTO_LOCK( g_ThreadMutexCoroutineMgr );
	for ( int i = 0; i < g_VecPCoroutineMgr.Count(); i++ )
	{
		ValidatePtr( g_VecPCoroutineMgr[i] );
	}
	ValidateObj( g_VecPCoroutineMgr );
#endif
}

static void Arm64CoroutineTestFunc( void *pvRelaunch )
{
	static const char *g_pchTestString = "test string";
	char rgchT[256];
	Q_strncpy( rgchT, g_pchTestString, sizeof( rgchT ) );
	Coroutine_YieldToMain();
	RelAssert( 0 == Q_strcmp( rgchT, g_pchTestString ) );
	if ( !pvRelaunch )
	{
		HCoroutine hChild = Coroutine_Create( &Arm64CoroutineTestFunc, (void *)(size_t)0xFFFFFFFF );
		RelAssert( Coroutine_Continue( hChild, NULL ) == true );
		RelAssert( Coroutine_Continue( hChild, NULL ) == false );
	}
}

static void Arm64CoroutineTestL2( void * )
{
	for ( int i = 0; i < 5; i++ )
		Coroutine_YieldToMain();
}

static void Arm64CoroutineTestL1( void *pvec )
{
	CUtlVector<HCoroutine> &vecL2 = *(CUtlVector<HCoroutine> *)pvec;
	for ( int i = 0; i < 20; i++ )
	{
		HCoroutine h = Coroutine_Create( &Arm64CoroutineTestL2, NULL );
		vecL2.AddToTail( h );
		Coroutine_Continue( h, NULL );
		if ( i % 2 == 1 )
			Coroutine_YieldToMain();
	}
}

bool Coroutine_Test()
{
	HCoroutine hCoroutine = Coroutine_Create( &Arm64CoroutineTestFunc, NULL );
	RelAssert( Coroutine_Continue( hCoroutine, NULL ) == true );
	RelAssert( Coroutine_Continue( hCoroutine, NULL ) == false );

	CUtlVector<HCoroutine> vecL2;
	hCoroutine = Coroutine_Create( &Arm64CoroutineTestL1, &vecL2 );
	RelAssert( Coroutine_Continue( hCoroutine, NULL ) == true );
	while ( vecL2.Count() )
	{
		if ( hCoroutine && !Coroutine_Continue( hCoroutine, NULL ) )
			hCoroutine = 0;
		FOR_EACH_VEC_BACK( vecL2, i )
		{
			if ( !Coroutine_Continue( vecL2[i], NULL ) )
				vecL2.Remove( i );
		}
	}

	static const int k_nBatch = 64;
	CUtlVector<HCoroutine> batch;
	for ( int i = 0; i < k_nBatch; i++ )
		batch.AddToTail( Coroutine_Create( &Arm64CoroutineTestFunc, NULL ) );
	for ( int i = 0; i < batch.Count(); i++ )
		RelAssert( Coroutine_Continue( batch[i], NULL ) == true );
	for ( int i = 0; i < batch.Count(); i++ )
		RelAssert( Coroutine_Continue( batch[i], NULL ) == false );

	return true;
}

#else // !COROUTINE_PTHREAD_IMPL

// return values from setjmp()
static const int k_iSetJmpStateSaved = 0x00;
static const int k_iSetJmpContinue	= 0x01;
static const int k_iSetJmpDone		= 0x02;
static const int k_iSetJmpDbgBreak	= 0x03;

// distance up the stack that coroutine functions stacks' start
static const int k_cubCoroutineStackGap = (64 * 1024);	
static const int k_cubCoroutineStackGapSmall = 64;	

// cap the size of allocated stacks
static const int k_cubMaxCoroutineStackSize = (32 * 1024);


#ifdef _WIN64
extern "C" byte *GetStackPtr64();
#define GetStackPtr( pStackPtr)		byte *pStackPtr = GetStackPtr64();
#else
#ifdef WIN32
#define GetStackPtr( pStackPtr )	byte *pStackPtr;	__asm mov pStackPtr, esp	
#elif defined(GNUC)
// Apple's version of gcc/g++ doesn't return the expected value using the intrinsic, so 
// do it the old fashioned way - this will also use asm on linux (since we don't compile
// with llvm/clang there) but that seems fine.
#if defined(__llvm__) || defined(__clang__)
#define GetStackPtr( pStackPtr )	byte *pStackPtr = (byte*)__builtin_frame_address(0)
#else
#define GetStackPtr( pStackPtr )	register byte *pStackPtr __asm__( "esp" )
#endif
#elif defined(__SNC__)
#define GetStackPtr( pStackPtr )	byte *pStackPtr = (byte*)__builtin_frame_address(0)
#else
#error
#endif
#endif

#ifdef _M_X64
#define _REGISTER_ALIGNMENT 16ull

int CalcAlignOffset( const unsigned char *p )
{
	return static_cast<int>( AlignValue( p, _REGISTER_ALIGNMENT ) - p );
}

#endif


//-----------------------------------------------------------------------------
// Purpose: single coroutine descriptor
//-----------------------------------------------------------------------------
class CCoroutine
{
public:

	CCoroutine()
	{
		m_pSavedStack = NULL;
		m_pStackHigh = m_pStackLow = NULL;
		m_cubSavedStack = 0;
		m_pFunc = NULL;
#ifdef STEAM
		m_pVProfNode = NULL;
		m_pvVProfScope = NULL;
#endif
		m_pchName = "(none)";
		m_iJumpCode = 0;
		m_pchDebugMsg = NULL;
#ifdef COROUTINE_TRACE
		m_hCoroutine = -1;
#endif
#ifdef _M_X64
		m_nAlignmentBytes = CalcAlignOffset( m_rgubRegisters );
#endif	
	}

	jmp_buf &GetRegisters()
	{
#ifdef _M_X64
		// Did we get moved in memory in such a way that the registers became unaligned?
		// If so, fix them up now
		size_t align = _REGISTER_ALIGNMENT - 1;
		unsigned char *pRegistersCur = &m_rgubRegisters[m_nAlignmentBytes];
		if ( (size_t)pRegistersCur & align )
		{
			m_nAlignmentBytes = CalcAlignOffset( m_rgubRegisters );
			unsigned char *pRegistersNew = &m_rgubRegisters[m_nAlignmentBytes];
			Q_memmove( pRegistersNew, pRegistersCur, sizeof(jmp_buf) );
			pRegistersCur = pRegistersNew;
		}

		return *reinterpret_cast<jmp_buf *>( pRegistersCur );
#else
		return m_Registers;
#endif
	}

	~CCoroutine()
	{
		if ( m_pSavedStack )
		{
			FreePv( m_pSavedStack );
		}
	}

	FORCEINLINE void RestoreStack()
	{
		if ( m_cubSavedStack )
		{
			Assert( m_pStackHigh );
			Assert( m_pSavedStack );
			
			// Assert we're not about to trash our own immediate stack
			GetStackPtr( pStack );
			if ( pStack >= m_pStackLow && pStack <= m_pStackHigh )
			{
				CoroutineDbgMsg( g_fmtstr.sprintf( "Restoring stack over ESP (%x, %x, %x)\n", pStack, m_pStackLow, m_pStackHigh ) );
				AssertMsg3( false, "Restoring stack over ESP (%x, %x, %x)\n", pStack, m_pStackLow, m_pStackHigh );
			}
			
			memcpy( m_pStackLow, m_pSavedStack, m_cubSavedStack );

#ifdef CHECK_STACK_CORRUPTION
			MD5Init( &m_md52 );
			MD5Update( &m_md52, m_pStackLow, m_cubSavedStack );
			MD5Final( m_digest2, &m_md52 );
			Assert( 0 == Q_memcmp( m_digest, m_digest2,MD5_DIGEST_LENGTH  ) );
#endif

			// free the saved stack info
			m_cubSavedStack = 0;
			FreePv( m_pSavedStack );
			m_pSavedStack = NULL;

			// If we were the "main thread", reset our stack pos to zero
			if ( NULL == m_pFunc )
			{
				m_pStackLow = m_pStackHigh = 0;
			}

			// resume accounting against the vprof node we were in when we yielded
#ifdef STEAM
			if ( m_pvVProfScope && m_pVProfNode && m_pVProfNode->GetProfile()->IsEnabled() )
			{
				m_pVProfNode->GetProfile()->EnterScope( m_pVProfNode->GetName(), 0, VPROF_BUDGETGROUP_JOBS_COROUTINES, false, m_pvVProfScope );
			}
#endif

		}
	}

	FORCEINLINE void SaveStack()
	{
		if ( m_pSavedStack )
		{
			FreePv( m_pSavedStack );
		}


		GetStackPtr( pLocal );

		m_pStackLow = pLocal;
		m_cubSavedStack = (m_pStackHigh - m_pStackLow);
		m_pSavedStack = (byte *)PvAlloc( m_cubSavedStack );

		// if you hit this assert, it's because you're allocating way too much stuff on the stack in your job
		// check you haven't got any overly large string buffers allocated on the stack
		Assert( m_cubSavedStack < k_cubMaxCoroutineStackSize );

#ifdef STEAM
		CVProfile *pProfile = GetVProfProfileForCurrentThread();
		void *pvVProfScope = pProfile->GetCurrentScope(); 
		CVProfNode *pVProfNode = pProfile->GetCurrentNode();

		// pvVProfScope may be NULL, but NULL is < pLocal, so that's fine
		// see if the current vprof scope object (the one created by the VPROF macro) is in
		// the stack we're about to save.  if it is, exit scope (stop accounting across the yield)
		if ( pvVProfScope > (void*)pLocal && pvVProfScope < (void*)( pLocal + m_cubSavedStack ) )
		{
			m_pvVProfScope = pvVProfScope;
			m_pVProfNode = pVProfNode;
			pProfile->ExitScope();
		} 
		else
		{
			m_pvVProfScope = NULL;
			m_pVProfNode = NULL;
		}
#endif

		// save the stack in the newly allocated slot
		memcpy( m_pSavedStack, m_pStackLow, m_cubSavedStack );

#ifdef CHECK_STACK_CORRUPTION
		MD5Init( &m_md5 );
		MD5Update( &m_md5, m_pSavedStack, m_cubSavedStack );
		MD5Final( m_digest, &m_md5 );
#endif
	}

#ifdef DBGFLAG_VALIDATE
	void Validate( CValidator &validator, const char *pchName )
	{
		validator.Push( "CCoroutine", this, pchName );
		validator.ClaimMemory( m_pSavedStack );
		validator.Pop();
	}
#endif

#ifdef _M_X64
	unsigned char m_rgubRegisters[sizeof(jmp_buf) + _REGISTER_ALIGNMENT];
	int m_nAlignmentBytes;
#else
	jmp_buf m_Registers;
#endif

	byte *m_pStackHigh;		// position of initial entry to the coroutine (stack ptr before continue is ran)
	byte *m_pStackLow;		// low point on the stack we plan on saving (stack ptr when we yield)
	byte *m_pSavedStack;	// pointer to the saved stack (allocated on heap)
	int m_cubSavedStack;	// amount of data on stack
	const char *m_pchName;
	int m_iJumpCode;
	const char *m_pchDebugMsg;

#ifdef COROUTINE_TRACE
	HCoroutine m_hCoroutine;	// for debugging
#endif

	CoroutineFunc_t m_pFunc;
	void *m_pvParam;
#ifdef STEAM
	CVProfNode *m_pVProfNode;
	void *m_pvVProfScope;
#endif

#ifdef CHECK_STACK_CORRUPTION
	MD5Context_t m_md5;
	unsigned char m_digest[MD5_DIGEST_LENGTH];
	MD5Context_t m_md52;
	unsigned char m_digest2[MD5_DIGEST_LENGTH];
#endif
};

//-----------------------------------------------------------------------------
// Purpose: manages list of all coroutines
//-----------------------------------------------------------------------------
class CCoroutineMgr
{
public:
	CCoroutineMgr()
	{
		m_topofexceptionchain = 0;

		// reserve the 0 index as the main coroutine
		HCoroutine hMainCoroutine = m_ListCoroutines.AddToTail();

		m_ListCoroutines[hMainCoroutine].m_pchName = "(main)";

		// mark it as currently running
		m_VecCoroutineStack.AddToTail( hMainCoroutine );
	}

	HCoroutine CreateCoroutine( CoroutineFunc_t pFunc, void *pvParam )
	{
		HCoroutine hCoroutine = m_ListCoroutines.AddToTail();

		CoroutineDbgMsg( g_fmtstr.sprintf( "Coroutine_Create() hCoroutine = %x pFunc = 0x%x pvParam = 0x%x\n", hCoroutine, pFunc, pvParam ) );

		m_ListCoroutines[hCoroutine].m_pFunc = pFunc;
		m_ListCoroutines[hCoroutine].m_pvParam = pvParam;
		m_ListCoroutines[hCoroutine].m_pSavedStack = NULL;
		m_ListCoroutines[hCoroutine].m_cubSavedStack = 0;
		m_ListCoroutines[hCoroutine].m_pStackHigh = m_ListCoroutines[hCoroutine].m_pStackLow = NULL;
		m_ListCoroutines[hCoroutine].m_pchName = "(no name set)";
#ifdef COROUTINE_TRACE
		m_ListCoroutines[hCoroutine].m_hCoroutine = hCoroutine;
#endif
		return hCoroutine;
	}

	HCoroutine GetActiveCoroutineHandle()
	{
		// look up the coroutine of the last item on the stack
		return m_VecCoroutineStack[m_VecCoroutineStack.Count() - 1];
	}

	CCoroutine &GetActiveCoroutine()
	{
		// look up the coroutine of the last item on the stack
		return m_ListCoroutines[GetActiveCoroutineHandle()];
	}

	CCoroutine &GetPreviouslyActiveCoroutine()
	{
		// look up the coroutine that ran the current coroutine
		return m_ListCoroutines[m_VecCoroutineStack[m_VecCoroutineStack.Count() - 2]];
	}

	bool IsValidCoroutine( HCoroutine hCoroutine )
	{
		return m_ListCoroutines.IsValidIndex( hCoroutine ) && hCoroutine > 0;
	}

	void SetActiveCoroutine( HCoroutine hCoroutine )
	{
		m_VecCoroutineStack.AddToTail( hCoroutine );
	}

	void PopCoroutineStack()
	{
		Assert( m_VecCoroutineStack.Count() > 1 );
		m_VecCoroutineStack.Remove( m_VecCoroutineStack.Count() - 1 );
	}

	bool IsAnyCoroutineActive()
	{
		return m_VecCoroutineStack.Count() > 1;
	}

	void DeleteCoroutine( HCoroutine hCoroutine )
	{
		m_ListCoroutines.Remove( hCoroutine );
	}

#ifdef DBGFLAG_VALIDATE
	void Validate( CValidator &validator, const char *pchName )
	{
		validator.Push( "CCoroutineMgr", this, pchName );

		ValidateObj( m_ListCoroutines );
		FOR_EACH_LL( m_ListCoroutines, iRoutine )
		{
			ValidateObj( m_ListCoroutines[iRoutine] );
		}
		ValidateObj( m_VecCoroutineStack );

		validator.Pop();
	}
#endif // DBGFLAG_VALIDATE

	uint32 m_topofexceptionchain;

private:
	CUtlLinkedList<CCoroutine, HCoroutine> m_ListCoroutines;
	CUtlVector<HCoroutine> m_VecCoroutineStack;
};

CTHREADLOCALPTR( CCoroutineMgr ) g_ThreadLocalCoroutineMgr;
//GenericThreadLocals::CThreadLocalPtr< CCoroutineMgr > 
CUtlVector< CCoroutineMgr * > g_VecPCoroutineMgr;
CThreadMutex g_ThreadMutexCoroutineMgr;

CCoroutineMgr &GCoroutineMgr()
{
	if ( !g_ThreadLocalCoroutineMgr )
	{
		AUTO_LOCK( g_ThreadMutexCoroutineMgr );
		g_ThreadLocalCoroutineMgr = new CCoroutineMgr();
		g_VecPCoroutineMgr.AddToTail( g_ThreadLocalCoroutineMgr );
	}
	
	return *g_ThreadLocalCoroutineMgr;
}


//-----------------------------------------------------------------------------
// Purpose: call when a thread is quiting to release any per-thread memory
//-----------------------------------------------------------------------------
void Coroutine_ReleaseThreadMemory()
{
	AUTO_LOCK( g_ThreadMutexCoroutineMgr );

	if ( g_ThreadLocalCoroutineMgr != NULL )
	{
		int iCoroutineMgr = g_VecPCoroutineMgr.Find( g_ThreadLocalCoroutineMgr );
		delete g_VecPCoroutineMgr[iCoroutineMgr];
		g_VecPCoroutineMgr.Remove( iCoroutineMgr );
	}
}


// predecs
void Coroutine_Launch( CCoroutine &coroutine );
void Coroutine_Finish();


//-----------------------------------------------------------------------------
// Purpose: Creates a soroutine, specified by the function, returns a handle
//-----------------------------------------------------------------------------
HCoroutine Coroutine_Create( CoroutineFunc_t pFunc, void *pvParam )
{
	return GCoroutineMgr().CreateCoroutine( pFunc, pvParam );
}

//-----------------------------------------------------------------------------
// Purpose: Continues a current coroutine
// input:	hCoroutine -		the coroutine to continue
//			pchDebugMsg -		if non-NULL, it will generate an assertion in
//								that coroutine, then that coroutine will 
//								immediately yield back to this thread
//-----------------------------------------------------------------------------
static const char *k_pchDebugMsg_GenericBreak = (const char *)1;

bool Internal_Coroutine_Continue( HCoroutine hCoroutine, const char *pchDebugMsg, const char *pchName )
{
	Assert(  GCoroutineMgr().IsValidCoroutine(hCoroutine) );

	bool bInCoroutineAlready =  GCoroutineMgr().IsAnyCoroutineActive();

#ifdef _WIN32
#ifndef _WIN64
	// make sure nobody has a try/catch block and then yielded
	// because we hate that and we will crash
	uint32 topofexceptionchain;
	__asm mov eax, dword ptr fs:[0]
	__asm mov topofexceptionchain, eax
	if ( GCoroutineMgr().m_topofexceptionchain == 0 )
		GCoroutineMgr().m_topofexceptionchain = topofexceptionchain;
	else
	{
		Assert( topofexceptionchain == GCoroutineMgr().m_topofexceptionchain );
	}
#endif
#endif

	// start the new coroutine
	GCoroutineMgr().SetActiveCoroutine( hCoroutine );

	CCoroutine &coroutinePrev = GCoroutineMgr().GetPreviouslyActiveCoroutine();
	CCoroutine &coroutine = GCoroutineMgr().GetActiveCoroutine();
	if ( pchName )
		coroutine.m_pchName = pchName;

	CoroutineDbgMsg( g_fmtstr.sprintf( "Coroutine_Continue() %s#%x -> %s#%x\n", coroutinePrev.m_pchName, coroutinePrev.m_hCoroutine, coroutine.m_pchName, coroutine.m_hCoroutine ) );

	bool bStillRunning = true;

	// set the point for the coroutine to jump back to
	int iResult = setjmp( coroutinePrev.GetRegisters() );
	if ( iResult == k_iSetJmpStateSaved )
	{
		// copy the new stack in place
		if ( coroutine.m_pSavedStack )
		{
			// save any of the main stack that overlaps where the coroutine stack is going to go
			GetStackPtr( pStackSavePoint );
			if ( pStackSavePoint <= coroutine.m_pStackHigh )
			{
				// save the main stack from where the coroutine stack wishes to start
				// if the previous coroutine already had a stack save point, just save
				// the whole thing.
				if ( NULL == coroutinePrev.m_pStackHigh )
				{
					coroutinePrev.m_pStackHigh = coroutine.m_pStackHigh;
				}
				else
				{
					Assert( coroutine.m_pStackHigh <= coroutinePrev.m_pStackHigh );
				}
				coroutinePrev.SaveStack();
				CoroutineDbgMsg( g_fmtstr.sprintf( "SaveStack() %s#%x [%x - %x]\n", coroutinePrev.m_pchName, coroutinePrev.m_hCoroutine, coroutinePrev.m_pStackLow, coroutinePrev.m_pStackHigh ) );
			}

			// If the coroutine's stack is close enough to where we are on the stack, we need to push ourselves
			// down past it, so that the memcpy() doesn't screw up the RestoreStack->memcpy call chain.
			if ( coroutine.m_pStackHigh > ( pStackSavePoint - 2048 ) )
			{
				// If the entire CR stack is above us, we don't need to pad ourselves.
				if ( coroutine.m_pStackLow < pStackSavePoint )
				{
					// push ourselves down
					int cubPush = pStackSavePoint - coroutine.m_pStackLow + 512;
					volatile byte *pvStackGap = (byte*)stackalloc( cubPush );
					pvStackGap[ cubPush-1 ] = 0xF;
					CoroutineDbgMsg( g_fmtstr.sprintf( "Adjusting stack point by %d (%x <- %x)\n", cubPush, pvStackGap, &pvStackGap[cubPush] ) );
				}
			}

			// This needs to go right here - after we've maybe padded the stack (so that iJumpCode does not
			// get stepped on) and before the RestoreStack() call (because that might step on pchDebugMsg!).
			if ( pchDebugMsg == NULL )
			{					
				coroutine.m_iJumpCode = k_iSetJmpContinue;
				coroutine.m_pchDebugMsg = NULL;
			}
			else if ( pchDebugMsg == k_pchDebugMsg_GenericBreak )
			{
				coroutine.m_iJumpCode = k_iSetJmpDbgBreak;
				coroutine.m_pchDebugMsg = NULL;
			}
			else
			{
				coroutine.m_iJumpCode = k_iSetJmpDbgBreak;
				coroutine.m_pchDebugMsg = pchDebugMsg;
			}

			// restore the coroutine stack
			CoroutineDbgMsg( g_fmtstr.sprintf( "RestoreStack() %s#%x [%x - %x] (current %x)\n", coroutine.m_pchName, coroutine.m_hCoroutine, coroutine.m_pStackLow, coroutine.m_pStackHigh, pStackSavePoint ) );
			coroutine.RestoreStack();
			
			// the new stack is in place, so no code here can reference local stack vars
			// move the program counter
			longjmp( GCoroutineMgr().GetActiveCoroutine().GetRegisters(), GCoroutineMgr().GetActiveCoroutine().m_iJumpCode );
		}
		else
		{

			// set the stack pos for the new coroutine
			// jump a long way forward on the stack
			// this needs to be a stackalloc() instead of a static buffer, so it won't get optimized out in release build
			int cubGap = bInCoroutineAlready ? k_cubCoroutineStackGapSmall : k_cubCoroutineStackGap;
			volatile byte *pvStackGap = (byte*)stackalloc( cubGap );
			pvStackGap[ cubGap-1 ] = 0xF;

			// hasn't started yet, so launch
			Coroutine_Launch( coroutine );
		}

		// when the job yields, the above setjmp() will be called again with non-zero value
		// code here will never run
	}
	else if ( iResult == k_iSetJmpContinue )
	{
		// just pass through
	}
	else if ( iResult == k_iSetJmpDone )
	{
		// we're done, remove the coroutine
		GCoroutineMgr().DeleteCoroutine( Coroutine_GetCurrentlyActive() );
		bStillRunning = false;
	}

	// job has suspended itself, we'll get back to it later
	GCoroutineMgr().PopCoroutineStack();
	return bStillRunning;
}


//-----------------------------------------------------------------------------
// Purpose: Continues a current coroutine
//-----------------------------------------------------------------------------
bool Coroutine_Continue( HCoroutine hCoroutine, const char *pchName )
{
	return Internal_Coroutine_Continue( hCoroutine, NULL, pchName );
}


//-----------------------------------------------------------------------------
// Purpose: launches a coroutine way ahead on the stack
//-----------------------------------------------------------------------------
void NOINLINE Coroutine_Launch( CCoroutine &coroutine )
{
	// set our marker
	GetStackPtr( pEsp );
	coroutine.m_pStackHigh = pEsp;

	// run the function
	coroutine.m_pFunc( coroutine.m_pvParam );

	// longjmp back to the main 'thread'
	Coroutine_Finish();
}


//-----------------------------------------------------------------------------
// Purpose: cancels a currently running coroutine
//-----------------------------------------------------------------------------
void Coroutine_Cancel( HCoroutine hCoroutine )
{
	GCoroutineMgr().DeleteCoroutine( hCoroutine );
}

//-----------------------------------------------------------------------------
// Purpose: cause a debug break in the specified coroutine
//-----------------------------------------------------------------------------
void Coroutine_DebugBreak( HCoroutine hCoroutine )
{
	Internal_Coroutine_Continue( hCoroutine,  k_pchDebugMsg_GenericBreak, NULL );
}

//-----------------------------------------------------------------------------
// Purpose: returns true if the code is currently running inside of a coroutine
//-----------------------------------------------------------------------------
bool Coroutine_IsActive()
{
	return GCoroutineMgr().IsAnyCoroutineActive();
}


//-----------------------------------------------------------------------------
// Purpose: returns a handle the currently active coroutine
//-----------------------------------------------------------------------------
HCoroutine Coroutine_GetCurrentlyActive()
{
	Assert( Coroutine_IsActive() );
	return GCoroutineMgr().GetActiveCoroutineHandle();
}


//-----------------------------------------------------------------------------
// Purpose: lets the main thread continue
//-----------------------------------------------------------------------------
void Coroutine_YieldToMain()
{
	// if you've hit this assert, it's because you're calling yield when not in a coroutine
	Assert( Coroutine_IsActive() );
	CCoroutine &coroutinePrev = GCoroutineMgr().GetPreviouslyActiveCoroutine();
	CCoroutine &coroutine = GCoroutineMgr().GetActiveCoroutine();
	CoroutineDbgMsg( g_fmtstr.sprintf( "Coroutine_YieldToMain() %s#%x -> %s#%x\n", coroutine.m_pchName, coroutine.m_hCoroutine, coroutinePrev.m_pchName, coroutinePrev.m_hCoroutine ) );

#ifdef _WIN32
#ifndef _WIN64
	// make sure nobody has a try/catch block and then yielded
	// because we hate that and we will crash
	uint32 topofexceptionchain;
	__asm mov eax, dword ptr fs:[0]
	__asm mov topofexceptionchain, eax
		if (  GCoroutineMgr().m_topofexceptionchain == 0 )
			 GCoroutineMgr().m_topofexceptionchain = topofexceptionchain;
		else
		{
			Assert( topofexceptionchain ==  GCoroutineMgr().m_topofexceptionchain );
		}
#endif
#endif

	int iResult = setjmp( coroutine.GetRegisters() );
	if ( ( iResult == k_iSetJmpStateSaved ) || ( iResult == k_iSetJmpDbgBreak ) )
	{
		// break / assert requested?
		if ( iResult == k_iSetJmpDbgBreak )
		{
			// Assert (minidump) requested?
			if ( coroutine.m_pchDebugMsg )
			{
				// Generate a failed assertion
				AssertMsg1( !"Coroutine assert requested", "%s", coroutine.m_pchDebugMsg );
			}
			else
			{
				// If we were loaded only to debug, call a break
				DebuggerBreakIfDebugging();
			}

			// Now IMMEDIATELY yield back to the main thread
		}

		// Clear message, regardless
		coroutine.m_pchDebugMsg = NULL;

		// save our stack - all the way to the top, err bottom err, the end of it ( where esp is )
		coroutine.SaveStack();
		CoroutineDbgMsg( g_fmtstr.sprintf( "SaveStack() %s#%x [%x - %x]\n", coroutine.m_pchName, coroutine.m_hCoroutine, coroutine.m_pStackLow, coroutine.m_pStackHigh ) );

		// restore the main thread stack
		// allocate a bunch of stack padding so we don't kill ourselves while in stack restoration
		// If the coroutine's stack is close enough to where we are on the stack, we need to push ourselves
		// down past it, so that the memcpy() doesn't screw up the RestoreStack->memcpy call chain.
		GetStackPtr( pStackPtr );
		if ( pStackPtr >= (coroutinePrev.m_pStackHigh - coroutinePrev.m_cubSavedStack) && ( pStackPtr - 2048 ) <= coroutinePrev.m_pStackHigh )
		{
			int cubPush = coroutinePrev.m_cubSavedStack + 512;
			volatile byte *pvStackGap = (byte*)stackalloc( cubPush );
			pvStackGap[ cubPush - 1 ] = 0xF;
			CoroutineDbgMsg( g_fmtstr.sprintf( "Adjusting stack point by %d (%x <- %x)\n", cubPush, pvStackGap, &pvStackGap[cubPush] ) );
		}

		CoroutineDbgMsg( g_fmtstr.sprintf( "RestoreStack() %s#%x [%x - %x]\n", coroutinePrev.m_pchName, coroutinePrev.m_hCoroutine, coroutinePrev.m_pStackLow, coroutinePrev.m_pStackHigh ) );
		coroutinePrev.RestoreStack();

		// jump back to the main thread
		// Our stack may have been mucked with, can't use local vars anymore!
		longjmp( GCoroutineMgr().GetPreviouslyActiveCoroutine().GetRegisters(), k_iSetJmpContinue );
	}
	else
	{
		// we've been restored, now continue on our merry way
	}
}

//-----------------------------------------------------------------------------
// Purpose: done with the Coroutine, terminate safely
//-----------------------------------------------------------------------------
void Coroutine_Finish()
{
	Assert( Coroutine_IsActive() );

	CoroutineDbgMsg( g_fmtstr.sprintf( "Coroutine_Finish() %s#%x -> %s#%x\n", GCoroutineMgr().GetActiveCoroutine().m_pchName, GCoroutineMgr().GetActiveCoroutineHandle(), GCoroutineMgr().GetPreviouslyActiveCoroutine().m_pchName, &GCoroutineMgr().GetPreviouslyActiveCoroutine() ) );

	// allocate a bunch of stack padding so we don't kill ourselves while in stack restoration
	volatile byte *pvStackGap = (byte*)stackalloc( GCoroutineMgr().GetPreviouslyActiveCoroutine().m_cubSavedStack + 512 );
	pvStackGap[ GCoroutineMgr().GetPreviouslyActiveCoroutine().m_cubSavedStack + 511 ] = 0xf;
	
	GCoroutineMgr().GetPreviouslyActiveCoroutine().RestoreStack();

	// go back to the main thread, signaling that we're done
	longjmp( GCoroutineMgr().GetPreviouslyActiveCoroutine().GetRegisters(), k_iSetJmpDone );
}

#ifdef STEAM
//-----------------------------------------------------------------------------
// Purpose: Coroutine that spawns another coroutine
//-----------------------------------------------------------------------------
void CoroutineTestFunc( void *pvRelaunch )
{
	static const char *g_pchTestString = "test string";

	char rgchT[256];
	Q_strncpy( rgchT, g_pchTestString, sizeof(rgchT) );

	// yield
	Coroutine_YieldToMain();

	// ensure the string is still valid
	RelAssert( 0 == Q_strcmp( rgchT, g_pchTestString ) );

	if ( !pvRelaunch )
	{
		// test launching coroutines inside of coroutines
		HCoroutine hCoroutine = Coroutine_Create( &CoroutineTestFunc, (void *)(size_t)0xFFFFFFFF );
		// first pass the coroutines should all still be running
		RelAssert( Coroutine_Continue( hCoroutine, NULL ) == true );
		// second pass the coroutines should all be finished
		RelAssert( Coroutine_Continue( hCoroutine, NULL ) == false );
	}
}


// test that just spins a few times
void CoroutineTestL2( void * )
{
	// spin a few times
	for ( int i = 0; i < 5; i++ )
	{
		Coroutine_YieldToMain();
	}
}


// level 1 of a test
void CoroutineTestL1( void *pvecCoroutineL2 )
{
	CUtlVector<HCoroutine> &vecCoroutineL2 = *(CUtlVector<HCoroutine> *)pvecCoroutineL2;

	int i = 20;

	// launch a set of coroutines
	for ( i = 0; i < 20; i++ )
	{
		HCoroutine hCoroutine = Coroutine_Create( &CoroutineTestL2, NULL );
		vecCoroutineL2.AddToTail( hCoroutine );
		Coroutine_Continue( hCoroutine, NULL );

		// now yield back to main occasionally
		if ( i % 2 == 1 )
			Coroutine_YieldToMain();
	}

	Assert( i == 20 );
}


//-----------------------------------------------------------------------------
// Purpose: runs a self-test of the coroutine system
//			it's working if it doesn't crash
//-----------------------------------------------------------------------------
bool Coroutine_Test()
{
	// basic calling of a  coroutine
	HCoroutine hCoroutine = Coroutine_Create( &CoroutineTestFunc, NULL );
	Coroutine_Continue( hCoroutine, NULL );
	Coroutine_Continue( hCoroutine, NULL );

	// now test 
	CUtlVector<HCoroutine> vecCoroutineL2;
	hCoroutine = Coroutine_Create( &CoroutineTestL1, &vecCoroutineL2 );
	Coroutine_Continue( hCoroutine, NULL );

	// run the sub-coroutines until they're all done
	while ( vecCoroutineL2.Count() )
	{
		if ( hCoroutine && !Coroutine_Continue( hCoroutine, NULL ) )
			hCoroutine = NULL;

		FOR_EACH_VEC_BACK( vecCoroutineL2, i )
		{
			if ( !Coroutine_Continue( vecCoroutineL2[i], NULL ) )
				vecCoroutineL2.Remove( i );
		}
	}


	// new one
	hCoroutine = Coroutine_Create( &CoroutineTestFunc, NULL );
	// it has yielded, now continue it's call
	{
		// pop our stack up so it collides with the coroutine stack position
		Coroutine_Continue( hCoroutine, NULL );
		volatile byte *pvAlloca = (byte*)stackalloc( k_cubCoroutineStackGapSmall );
		pvAlloca[ k_cubCoroutineStackGapSmall-1 ] = 0xF;
		
		Coroutine_Continue( hCoroutine, NULL );
	}

	// now do a whole bunch of them
	static const int k_nSimultaneousCoroutines = 10 * 1000;
	CUtlVector<HCoroutine> coroutines;
	Assert( coroutines.Base() == NULL );
	for (int i = 0; i < k_nSimultaneousCoroutines; i++)
	{
		coroutines.AddToTail( Coroutine_Create( &CoroutineTestFunc, NULL ) );
	}

	for (int i = 0; i < coroutines.Count(); i++)
	{
		// first pass the coroutines should all still be running
		RelAssert( Coroutine_Continue( coroutines[i], NULL ) == true );
	}

	for (int i = 0; i < coroutines.Count(); i++)
	{
		// second pass the coroutines should all be finished
		RelAssert( Coroutine_Continue( coroutines[i], NULL ) == false );
	}

	return true;
}
#endif

//-----------------------------------------------------------------------------
// Purpose: returns approximate stack depth of current coroutine.  
//-----------------------------------------------------------------------------
size_t Coroutine_GetStackDepth()
{
	// should only get called from a coroutine
	Assert( GCoroutineMgr().IsAnyCoroutineActive() );
	if ( !GCoroutineMgr().IsAnyCoroutineActive() )
		return 0;

	GetStackPtr( pLocal );
	CCoroutine &coroutine = GCoroutineMgr().GetActiveCoroutine();
	return ( coroutine.m_pStackHigh - pLocal );
}


//-----------------------------------------------------------------------------
// Purpose: validates memory
//-----------------------------------------------------------------------------
void Coroutine_ValidateGlobals( class CValidator &validator )
{
#ifdef DBGFLAG_VALIDATE
	AUTO_LOCK( g_ThreadMutexCoroutineMgr );

	for ( int i = 0; i < g_VecPCoroutineMgr.Count(); i++ )
	{
		ValidatePtr( g_VecPCoroutineMgr[i] );
	}
	ValidateObj( g_VecPCoroutineMgr );

#endif
}

#endif // COROUTINE_PTHREAD_IMPL
