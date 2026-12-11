//========= Copyright � 1996-2008, Valve Corporation, All rights reserved. ============//
//
// Purpose: "Steam" based pseudo socket support (PC only)
//
// $NoKeywords: $
//
//=============================================================================//
#include "net_ws_headers.h"

#if !defined(_X360) && !defined(NO_STEAM) && !defined(SWDS)
#define USE_STEAM_SOCKETS
#endif

#if defined( USE_STEAM_SOCKETS )

#include "cl_steamauth.h"
#include "tier1/tokenset.h"
#include "utlmap.h"

ConVar net_steamcnx_debug( "net_steamcnx_debug", "1", 0, "Show debug spew for steam based connections, 2 shows all network traffic for steam sockets." );
static ConVar net_steamcnx_enabled( "net_steamcnx_enabled", "1", FCVAR_RELEASE, "Use steam connections on listen server as a fallback, 2 forces use of steam connections instead of raw UDP." );
static ConVar net_steamcnx_allowrelay( "net_steamcnx_allowrelay", "1", FCVAR_RELEASE | FCVAR_ARCHIVE, "Allow steam connections to attempt to use relay servers as fallback (best if specified on command line:  +net_steamcnx_allowrelay 1)" );

#define STEAM_CNX_COLOR Color( 255, 255, 100, 255 )

extern ConVar cl_timeout;

static const tokenset_t< ESocketIndex_t > s_SocketIndexMap[] =
{						 
	{ "NS_CLIENT",		NS_CLIENT		},                          
	{ "NS_SERVER",		NS_SERVER		},                          
#ifdef _X360
	{ "NS_X360_SYSTEMLINK",	NS_X360_SYSTEMLINK	},
	{ "NS_X360_LOBBY",		NS_X360_LOBBY		},
	{ "NS_X360_TEAMLINK",	NS_X360_TEAMLINK	},
#endif
	{ "NS_HLTV",		NS_HLTV			},
	{ NULL,             (ESocketIndex_t)-1 }
};

static const tokenset_t< ESNetSocketState > s_SNetSocketStateMap[] =
{
	{ "Invalid", k_ESNetSocketStateInvalid },
	// communication is valid
	{ "Connected", k_ESNetSocketStateConnected },				
	// states while establishing a connection
	{ "Initiated", k_ESNetSocketStateInitiated },				// the connection state machine has started
	// p2p connections
	{ "Found Local Candidates", k_ESNetSocketStateLocalCandidatesFound },	// we've found our local IP info
	{ "Receive Remote Candidates", k_ESNetSocketStateReceivedRemoteCandidates },// we've received information from the remote machine, via the Steam back-end, about their IP info
	// direct connections
	{ "Challenge Handshake", k_ESNetSocketStateChallengeHandshake },		// we've received a challenge packet from the server
	// failure states
	{ "Disconnecting", k_ESNetSocketStateDisconnecting },			// the API shut it down, and we're in the process of telling the other end	
	{ "Local Disconnected", k_ESNetSocketStateLocalDisconnect },			// the API shut it down, and we've completed shutdown
	{ "Timed Out During Connect", k_ESNetSocketStateTimeoutDuringConnect  },	// we timed out while trying to creating the connection
	{ "Remote Disconnected", k_ESNetSocketStateRemoteEndDisconnected  },	// the remote end has disconnected from us
	{ "Connection Broken", k_ESNetSocketStateConnectionBroken  },		// connection has been broken; either the other end has disappeared or our local network connection has broke
	{ NULL,             (ESNetSocketState)-1 }
};

static const tokenset_t< ESNetSocketConnectionType > s_SNetSocketConnectionTypeMap[] =
{
	{ "Not Connected",		k_ESNetSocketConnectionTypeNotConnected },
	{ "UDP",				k_ESNetSocketConnectionTypeUDP },
	{ "UDP - Relay",		k_ESNetSocketConnectionTypeUDPRelay },
	{ NULL,					(ESNetSocketConnectionType)-1 }
};

class CSteamSocket
{
public:

	explicit CSteamSocket( const netadr_t &adrRemote, ESocketIndex_t eType, const CSteamID &steamIdRemote, const SNetSocket_t &rSteamSocketRemote );
	~CSteamSocket();

	void			AddMessage( const byte *data, size_t len );
	void			SetConnected( bool bState );
	void			CheckFlushQueue();

	bool			m_bConnected;
	netadr_t		m_PseudoAddr;
	ESocketIndex_t  m_Type; // NS_CLIENT or NS_SERVER
	SNetSocket_t	m_SteamSocket;

	CSteamID		m_Remote;

	CUtlVector< CUtlBuffer > m_SendQueue;
};

CSteamSocket::CSteamSocket( const netadr_t &adrRemote, ESocketIndex_t eType, const CSteamID &steamIdRemote, const SNetSocket_t &rSteamSocketRemote ) :
	m_bConnected( false ),
	m_Type( eType ),
	m_Remote( steamIdRemote ),
	m_SteamSocket( rSteamSocketRemote ),
	m_SendQueue()
{
	m_PseudoAddr = adrRemote;
}

CSteamSocket::~CSteamSocket()
{
	m_SendQueue.RemoveAll();
}

void CSteamSocket::AddMessage( const byte *data, size_t len )
{
	if ( len == 0 )
		return;

	int idx = m_SendQueue.AddToTail();
	CUtlBuffer &buf = m_SendQueue[ idx ];
	buf.Put( data, len );

	CheckFlushQueue();
}

void CSteamSocket::CheckFlushQueue()
{
	if ( m_bConnected )
	{
		for ( int i = 0; i < m_SendQueue.Count(); ++i )
		{
			CUtlBuffer &data = m_SendQueue[ i ];
			sockaddr sa;
			m_PseudoAddr.ToSockadr( &sa );
			g_pSteamSocketMgr->sendto( -1, (const char *)data.Base(), data.TellPut(), 0, (const sockaddr *)&sa, sizeof( sa ) );
		}
		m_SendQueue.RemoveAll();
	}
}

void CSteamSocket::SetConnected( bool bState )
{
	if ( bState == m_bConnected )
		return;
	m_bConnected = bState;

	if ( net_steamcnx_debug.GetBool() )
	{
		ConColorMsg( STEAM_CNX_COLOR, " state == %s for %s %llx == handle(%u)\n",
			bState ? "connected" : "disconnected",
			m_PseudoAddr.ToString(),
			m_Remote.ConvertToUint64(),
			m_SteamSocket );
	}

	CheckFlushQueue();
}

class CSteamSocketMgr : public ISteamSocketMgr
{
public:
	CSteamSocketMgr();
	~CSteamSocketMgr();

	virtual void Init();
	virtual void Shutdown();

	virtual ISteamSocketMgr::ESteamCnxType GetCnxType();

	virtual void OpenSocket( int s, int nModule, int nSetPort, int nDefaultPort, const char *pName, int nProtocol, bool bTryAny );
	virtual void CloseSocket( int nModule );

	virtual int sendto( int s, const char * buf, int len, int flags, const struct sockaddr * to, int tolen );
	virtual int recvfrom( int s, char * buf, int len, int flags, struct sockaddr * from, int * fromlen );

	virtual uint64 GetSteamIDForRemote( const netadr_t &remote );

	// client connection state
	STEAM_CALLBACK_MANUAL( CSteamSocketMgr, OnSocketStatusCallback, SocketStatusCallback_t, m_CallbackSocketStatus );

	CSteamSocket *CreateConnection( ESocketIndex_t nsType, const CSteamID &rSteamID, SNetSocket_t *pHandleNetSocket, const byte *data, size_t len );
	void DestroyConnection( ESocketIndex_t nsType, const CSteamID &rSteamID );

	void PrintStatus();

private:

	void DestroyConnectionByHandle( SNetSocket_t handle );

	bool IsSteamSocketType( ESocketIndex_t nsType ) const;
	netadr_t GenerateRemoteAddress();

	static bool NetAdrLess( const netadr_t &lhs, const netadr_t &rhs )
	{
		if ( lhs.GetType() != rhs.GetType() )
			return lhs.GetType() < rhs.GetType();

		if ( lhs.GetIP() != rhs.GetIP() )
			return lhs.GetIP() < rhs.GetIP();

		return lhs.GetPort() < rhs.GetPort();
	}

	CSteamSocket *FindSocketForAddress( const sockaddr &adr );

	bool IsValid() const
	{
		return m_bInitialized && Steam3Client().SteamNetworking();
	}

	// For Remote clients
	CUtlVector< CSteamSocket * > m_RemoteSockets;
	CUtlMap< netadr_t, CSteamSocket * > m_mapAdrToSteamSocket;
	CUtlMap< SNetSocket_t, CSteamSocket * > m_mapSNetSocketToSteamSocket;

	// For listeners
	CUtlMap< ESocketIndex_t, SNetListenSocket_t >	m_mapESocketToListener;
	CUtlMap< ESocketIndex_t, int >					m_mapESocketToPseudoPort;
	CUtlMap< int, ESocketIndex_t >					m_mapSOCKETToESocket;

	int			m_nNextRemoteAddress;
	bool		m_bInitialized;
};

CSteamSocketMgr::CSteamSocketMgr() : 
	m_bInitialized( false ),
	m_nNextRemoteAddress( 1 ),
	m_mapAdrToSteamSocket( 0, 0, &CSteamSocketMgr::NetAdrLess ), 
	m_mapSNetSocketToSteamSocket( 0, 0, DefLessFunc( SNetSocket_t ) ),
	m_mapESocketToListener( 0, 0, DefLessFunc( ESocketIndex_t ) ),
	m_mapESocketToPseudoPort( 0, 0, DefLessFunc( ESocketIndex_t ) ),
	m_mapSOCKETToESocket( 0, 0, DefLessFunc( int ) )
{
}

CSteamSocketMgr::~CSteamSocketMgr()
{
}

void CSteamSocketMgr::Init()
{
	m_bInitialized = true;
	m_CallbackSocketStatus.Register( this, &CSteamSocketMgr::OnSocketStatusCallback );

	// Check max packet size (current impl ignores SNetSocket_t) (not sure why it needs to be a parameter in that case)
	if ( Steam3Client().SteamNetworking() )
	{
		int nMaxSteamRoutable = Steam3Client().SteamNetworking()->GetMaxPacketSize( (SNetSocket_t)0 );
		if ( nMaxSteamRoutable < MAX_ROUTABLE_PAYLOAD )
		{
			Warning( "Steam supporting smaller max routable packet than engine expecting (%d vs %d)\n",
				nMaxSteamRoutable, MAX_ROUTABLE_PAYLOAD );
		}
	}
}

void CSteamSocketMgr::Shutdown()
{
	if ( !IsValid() )
	{
		m_CallbackSocketStatus.Unregister();
		return;
	}

	// Destroy remote sockets
	FOR_EACH_VEC( m_RemoteSockets, i )
	{
		CSteamSocket *pSocket = m_RemoteSockets[ i ];

		if ( net_steamcnx_debug.GetBool() )
		{
			ConColorMsg( STEAM_CNX_COLOR, "Destroy connection to %s/%llx == handle(%u)\n", pSocket->m_PseudoAddr.ToString(), pSocket->m_Remote.ConvertToUint64(), pSocket->m_SteamSocket );
		}

		pSocket->m_bConnected = false;
		m_mapAdrToSteamSocket.Remove( pSocket->m_PseudoAddr );
		m_mapSNetSocketToSteamSocket.Remove( pSocket->m_SteamSocket );

		Steam3Client().SteamNetworking()->DestroySocket( pSocket->m_SteamSocket, false );
		pSocket->m_SteamSocket = (SNetSocket_t)0u;
		delete pSocket;
	}
	m_RemoteSockets.RemoveAll();

	Assert( m_mapAdrToSteamSocket.Count() == 0 );
	m_mapAdrToSteamSocket.RemoveAll();
	Assert( m_mapSNetSocketToSteamSocket.Count() == 0 );
	m_mapSNetSocketToSteamSocket.RemoveAll();

	FOR_EACH_MAP( m_mapESocketToListener, i )
	{
		Steam3Client().SteamNetworking()->DestroyListenSocket( m_mapESocketToListener[ i ], false );
	}

	m_mapESocketToListener.RemoveAll();
	m_mapSOCKETToESocket.RemoveAll();
	m_mapESocketToPseudoPort.RemoveAll();
	m_CallbackSocketStatus.Unregister();
	m_bInitialized = false;
}

netadr_t CSteamSocketMgr::GenerateRemoteAddress()
{
	netadr_t ret( m_nNextRemoteAddress++, STEAM_CNX_PORT );
	return ret;
}

bool CSteamSocketMgr::IsSteamSocketType( ESocketIndex_t nsType ) const
{
	switch ( nsType )
	{
	default:
		break;
	case NS_CLIENT:
	case NS_SERVER:
		return true;
	}
	return false;
}

void CSteamSocketMgr::OpenSocket( int s, int nModule, int nSetPort, int nDefaultPort, const char *pName, int nProtocol, bool bTryAny )
{
	if ( !IsValid() )
		return;

	ESocketIndex_t eType = ESocketIndex_t( nModule );

	if ( !IsSteamSocketType( eType ) )
		return;

	int slot = m_mapESocketToListener.Find( eType );
	if ( slot != m_mapESocketToListener.InvalidIndex() )
	{
		Assert( 0 );
		return;
	}

	SNetListenSocket_t newSocket = Steam3Client().SteamNetworking()->CreateListenSocket( nSetPort, 0, 0, net_steamcnx_allowrelay.GetBool() );
	m_mapESocketToListener.Insert( eType, newSocket );
	m_mapESocketToPseudoPort.Insert( eType, nSetPort );
	m_mapSOCKETToESocket.Remove( s );
	m_mapSOCKETToESocket.Insert( s, eType );

	if ( net_steamcnx_debug.GetBool() )
	{
		ConColorMsg( STEAM_CNX_COLOR, "Opened Steam Socket %s ( virtual port %d ) : listen socket handle( %u )\n", s_SocketIndexMap->GetNameByToken( eType ), nSetPort, newSocket );
	}
}

void CSteamSocketMgr::CloseSocket( int nModule )
{
	if ( !IsValid() )
		return;

	ESocketIndex_t eType = ESocketIndex_t( nModule );
	if ( !IsSteamSocketType( eType ) )
		return;

	int slot = m_mapESocketToListener.Find( eType );
	if ( slot == m_mapESocketToListener.InvalidIndex() )
		return;

	if ( net_steamcnx_debug.GetBool() )
	{
		ConColorMsg( STEAM_CNX_COLOR, "Closed Steam module %d : handle(%u)\n", nModule, m_mapESocketToListener[ slot ] );
	}

	Steam3Client().SteamNetworking()->DestroyListenSocket( m_mapESocketToListener[ slot ], true );
	m_mapESocketToListener.Remove( eType );
	m_mapESocketToPseudoPort.Remove( eType );

	FOR_EACH_MAP( m_mapSOCKETToESocket, i )
	{
		if ( m_mapSOCKETToESocket[ i ] == eType )
		{
			m_mapSOCKETToESocket.RemoveAt( i );
			break;
		}
	}
}

CSteamSocket *CSteamSocketMgr::CreateConnection( ESocketIndex_t nsType, const CSteamID &rSteamID, SNetSocket_t *pHandleNetSocket, const byte *data, size_t len )
{
	if ( !IsValid() )
		return NULL;

	netadr_t adrRemote = GenerateRemoteAddress();

	CSteamSocket *pSocket = NULL;

	// Destroy any existing connection
	DestroyConnection( nsType, rSteamID );

	SNetSocket_t snetSocket = (SNetSocket_t)0u;
	if ( pHandleNetSocket )
	{
		snetSocket = *pHandleNetSocket;
	}
	else
	{
		Assert( m_mapESocketToPseudoPort.Find( nsType ) != m_mapESocketToPseudoPort.InvalidIndex() );
		int nPort = m_mapESocketToPseudoPort[ nsType ];

		snetSocket = Steam3Client().SteamNetworking()->CreateP2PConnectionSocket( rSteamID, nPort, cl_timeout.GetFloat(), net_steamcnx_allowrelay.GetBool() );
	}

	pSocket = new CSteamSocket( adrRemote, nsType, rSteamID, snetSocket ); 

	// Set up stuff
	m_RemoteSockets.AddToTail( pSocket );
	m_mapAdrToSteamSocket.Insert( pSocket->m_PseudoAddr, pSocket );
	m_mapSNetSocketToSteamSocket.Insert( snetSocket, pSocket );

	pSocket->AddMessage( data, len );

	if ( net_steamcnx_debug.GetBool() )
	{
		ConColorMsg( STEAM_CNX_COLOR, "%s connection to %s/%llx == handle(%u)\n", pHandleNetSocket ? "Incoming" : "Outgoing", adrRemote.ToString(), rSteamID.ConvertToUint64(), snetSocket );
	}

	return pSocket;
}

void CSteamSocketMgr::DestroyConnectionByHandle( SNetSocket_t handle )
{
	if ( !IsValid() )
		return;

	CSteamSocket *pSocket = NULL;

	int c = m_RemoteSockets.Count();
	for ( int i = 0; i < c; ++i )
	{
		pSocket = m_RemoteSockets[ i ];
		if ( pSocket->m_SteamSocket != handle )
			continue;

		m_RemoteSockets.Remove( i );

		if ( net_steamcnx_debug.GetBool() )
		{
			ConColorMsg( STEAM_CNX_COLOR, "Destroy connection to %s/%llx == handle(%u)\n", pSocket->m_PseudoAddr.ToString(), pSocket->m_Remote.ConvertToUint64(), pSocket->m_SteamSocket );
		}

		pSocket->m_bConnected = false;
		m_mapAdrToSteamSocket.Remove( pSocket->m_PseudoAddr );
		m_mapSNetSocketToSteamSocket.Remove( pSocket->m_SteamSocket );

		Steam3Client().SteamNetworking()->DestroySocket( pSocket->m_SteamSocket, false );
		pSocket->m_SteamSocket = (SNetSocket_t)0u;

		delete pSocket;
		break;
	}
}

void CSteamSocketMgr::DestroyConnection( ESocketIndex_t nsType, const CSteamID &rSteamID )
{
	if ( !IsValid() )
		return;

	CSteamSocket *pSocket = NULL;

	int c = m_RemoteSockets.Count();
	for ( int i = 0; i < c; ++i )
	{
		pSocket = m_RemoteSockets[ i ];
		if ( pSocket->m_Remote != rSteamID )
			continue;

		DestroyConnectionByHandle( pSocket->m_SteamSocket );
		break;
	}
}

CSteamSocket *CSteamSocketMgr::FindSocketForAddress( const sockaddr &adr )
{
	netadr_t na;
	na.SetFromSockadr( &adr );

	int idx = m_mapAdrToSteamSocket.Find( na );
	if ( idx == m_mapAdrToSteamSocket.InvalidIndex() )
		return NULL;
	return m_mapAdrToSteamSocket[ idx ];
}

void CSteamSocketMgr::OnSocketStatusCallback( SocketStatusCallback_t *pCallback )
{
	CSteamSocket *pSocket = NULL;
	if ( pCallback->m_eSNetSocketState == k_ESNetSocketStateConnected )
	{
		if ( net_steamcnx_debug.GetBool() )
		{
			ConColorMsg( STEAM_CNX_COLOR, "Got connected state for handle %u listen %u\n", pCallback->m_hSocket, pCallback->m_hListenSocket );
		}

		// Look up or create the connection
		int idx = m_mapSNetSocketToSteamSocket.Find( pCallback->m_hSocket );
		if ( idx != m_mapSNetSocketToSteamSocket.InvalidIndex() )
		{
			Assert( !pCallback->m_hListenSocket );
			pSocket = m_mapSNetSocketToSteamSocket[ idx ];
		}
		else
		{
			FOR_EACH_MAP( m_mapESocketToListener, i )
			{
				if ( m_mapESocketToListener[ i ] != pCallback->m_hListenSocket )
					continue;

				if ( net_steamcnx_debug.GetBool() )
				{
					ConColorMsg( STEAM_CNX_COLOR, " creating socket %u for listener\n", pCallback->m_hSocket );
				}

				pSocket = CreateConnection( m_mapESocketToListener.Key( i ), pCallback->m_steamIDRemote, &pCallback->m_hSocket, NULL, 0 );
				break;
			}
		}
		if ( pSocket )
		{
			pSocket->SetConnected( true );
		}
		else
		{
			if ( net_steamcnx_debug.GetBool() )
			{
				ConColorMsg( STEAM_CNX_COLOR, " Unable to map socket handle %u listen %u (matchmaking handle?)\n", pCallback->m_hSocket, pCallback->m_hListenSocket );
			}
		}
	}
	else if ( pCallback->m_eSNetSocketState >= k_ESNetSocketStateDisconnecting )
	{
		if ( net_steamcnx_debug.GetBool() )
		{
			ConColorMsg( STEAM_CNX_COLOR, "Got disconnected state %d %s for handle %u listen %u\n", pCallback->m_eSNetSocketState, s_SNetSocketStateMap->GetNameByToken( (ESNetSocketState)pCallback->m_eSNetSocketState ), pCallback->m_hSocket, pCallback->m_hListenSocket );
		}

		// Find it
		int idx = m_mapSNetSocketToSteamSocket.Find( pCallback->m_hSocket );
		if ( idx != m_mapSNetSocketToSteamSocket.InvalidIndex() )
		{
			pSocket = m_mapSNetSocketToSteamSocket[ idx ];
			pSocket->m_bConnected = false;
			// Kill it off
			DestroyConnectionByHandle( pSocket->m_SteamSocket );
		}
	}
	else
	{
		// Only spew other stuff in special circumstances
		if ( net_steamcnx_debug.GetInt() >= 3 )
		{
			ConColorMsg( STEAM_CNX_COLOR, "Got other state %d %s for handle %u listen %u\n", pCallback->m_eSNetSocketState, s_SNetSocketStateMap->GetNameByToken( (ESNetSocketState)pCallback->m_eSNetSocketState ), pCallback->m_hSocket, pCallback->m_hListenSocket );
		}
	}
}

int CSteamSocketMgr::sendto( int s, const char * buf, int len, int flags, const struct sockaddr * to, int tolen )
{
	if ( IsValid() )
	{
		netadr_t adrCheck;
		adrCheck.SetFromSockadr( to );

		CSteamSocket *pSteamSocket = FindSocketForAddress( *to );
		if ( pSteamSocket )
		{
			if ( pSteamSocket->m_bConnected )
			{
				// Only actually send if we are fully connected
				Steam3Client().SteamNetworking()->SendDataOnSocket( pSteamSocket->m_SteamSocket, (void *)buf, len, false );
				if ( net_steamcnx_debug.GetInt() >= 3 )
				{
					CSteamID steamID;
					int nStatus;
					uint32 ipRemote;
					uint16 portRemote;
					bool bRet = Steam3Client().SteamNetworking()->GetSocketInfo( pSteamSocket->m_SteamSocket, &steamID, &nStatus, &ipRemote, &portRemote );

					ConColorMsg( STEAM_CNX_COLOR, "  Send to %llx %u bytes (status %s %d %s)\n", 
						pSteamSocket->m_Remote.ConvertToUint64(), 
						len, 
						bRet ? "ok" : "bad", 
						nStatus, 
						s_SNetSocketStateMap->GetNameByToken( (ESNetSocketState)nStatus ) );
				}
			}
			return len;
		}
		else if ( adrCheck.GetPort() == STEAM_CNX_PORT )
		{
			if ( net_steamcnx_debug.GetInt() >= 1 )
			{
				ConColorMsg( STEAM_CNX_COLOR, "  Attempted to send %u bytes on unknown steam socket address %s\n", 
					len, 
					adrCheck.ToString() );
			}
			return len;
		}
	}

	return ::sendto( s, buf, len, flags, to, tolen );
}

int CSteamSocketMgr::recvfrom( int s, char * buf, int len, int flags, struct sockaddr * from, int * fromlen )
{
	// Check non-steam socket first
	int iret = VCRHook_recvfrom( s, buf, len, flags, from, fromlen );
	if ( iret > 0 )
		return iret;

	if ( !IsValid() )
	{
		return 0;
	}

	uint32 msgSize;

	int nTypeIndex = m_mapSOCKETToESocket.Find( s );
	if ( nTypeIndex != m_mapSOCKETToESocket.InvalidIndex() )
	{
		ESocketIndex_t eType = m_mapSOCKETToESocket[ nTypeIndex ];
		int nSocketIndex = m_mapESocketToListener.Find( eType );
		if ( nSocketIndex != m_mapESocketToListener.InvalidIndex() )
		{
			// Now deal with other sockets (non-listen)
			for ( int i = m_RemoteSockets.Count() - 1; i >= 0; --i )
			{
				CSteamSocket *pSocket = m_RemoteSockets[ i ];
				if ( !pSocket->m_bConnected )
					continue;
				if ( pSocket->m_Type != eType )
					continue;

				CSteamID steamID;
				int nStatus;
				uint32 ipRemote;
				uint16 portRemote;
				bool bRet = Steam3Client().SteamNetworking()->GetSocketInfo( pSocket->m_SteamSocket, &steamID, &nStatus, &ipRemote, &portRemote );
				if ( !bRet ||
					nStatus >= k_ESNetSocketStateDisconnecting )
				{
					if ( net_steamcnx_debug.GetBool() )
					{
						ConColorMsg( STEAM_CNX_COLOR, "Dead socket handle %u in list, status %d %s\n", 
							pSocket->m_SteamSocket, 
							nStatus, 
							s_SNetSocketStateMap->GetNameByToken( (ESNetSocketState)nStatus ) );
					}
					DestroyConnectionByHandle( pSocket->m_SteamSocket );
					continue;
				}

				if ( Steam3Client().SteamNetworking()->RetrieveDataFromSocket( pSocket->m_SteamSocket, (void *)buf, len, &msgSize ) )
				{
					*fromlen = sizeof( sockaddr_in );
					sockaddr sa;
					pSocket->m_PseudoAddr.ToSockadr( &sa );
					Q_memcpy( from, (const void *)&sa, sizeof( sa ) );

					if ( net_steamcnx_debug.GetInt() >= 3 )
					{
						ConColorMsg( STEAM_CNX_COLOR, "  Recv(direct) from %llx %u bytes\n", pSocket->m_Remote.ConvertToUint64(), msgSize );
					}

					return msgSize;
				}
			}
		}
	}

	return 0;
}

ISteamSocketMgr::ESteamCnxType CSteamSocketMgr::GetCnxType()
{
	return (ISteamSocketMgr::ESteamCnxType)clamp( net_steamcnx_enabled.GetInt(), (int)ESCT_NEVER, (int)ESCT_MAXTYPE - 1 );
}

uint64 CSteamSocketMgr::GetSteamIDForRemote( const netadr_t &remote )
{
	sockaddr sa;
	remote.ToSockadr( &sa );
	const CSteamSocket *pSocket = FindSocketForAddress( sa );
	if ( pSocket )
	{
		return pSocket->m_Remote.ConvertToUint64();
	}
	return 0ull;
}

void CSteamSocketMgr::PrintStatus()
{
	ConColorMsg( STEAM_CNX_COLOR, "SteamSocketMgr Status\n" );

	if ( !IsValid() )
	{
		ConColorMsg( STEAM_CNX_COLOR, " Invalid (no Steam3Client API?)\n" );
		return;
	}

	ConColorMsg( STEAM_CNX_COLOR, " %d sockets\n", m_RemoteSockets.Count() );

	// Destroy remote sockets
	FOR_EACH_VEC( m_RemoteSockets, i )
	{
		CSteamSocket *pSocket = m_RemoteSockets[ i ];

		CSteamID steamID;
		int nStatus;
		uint32 ipRemote;
		uint16 portRemote;
		Steam3Client().SteamNetworking()->GetSocketInfo( pSocket->m_SteamSocket, &steamID, &nStatus, &ipRemote, &portRemote );
		ESNetSocketConnectionType eCnxType = Steam3Client().SteamNetworking()->GetSocketConnectionType( pSocket->m_SteamSocket );

		ConColorMsg( STEAM_CNX_COLOR, " %d %s/%llx, handle(%u), status(%d %s), type(%s), connected(%s)\n", 
			i, 
			pSocket->m_PseudoAddr.ToString(), 
			pSocket->m_Remote.ConvertToUint64(), 
			pSocket->m_SteamSocket, 
			nStatus, 
			s_SNetSocketStateMap->GetNameByToken( (ESNetSocketState)nStatus ), 
			s_SNetSocketConnectionTypeMap->GetNameByToken( eCnxType ),
			pSocket->m_bConnected ? "yes" : "no" );
	}

	ConColorMsg( STEAM_CNX_COLOR, " %d listening sockets\n", m_mapESocketToListener.Count() );

	FOR_EACH_MAP( m_mapESocketToListener, i )
	{
		SNetListenSocket_t hListenSocket = m_mapESocketToListener[ i ];
		
		uint32 ip;
		uint16 port;
		Steam3Client().SteamNetworking()->GetListenSocketInfo( hListenSocket, &ip, &port );

		netadr_t adr;
		adr.SetIPAndPort( ip, port );

		ConColorMsg( STEAM_CNX_COLOR, " %d [%s] handle(%u), adr(%s)\n", i, s_SocketIndexMap->GetNameByToken( m_mapESocketToListener.Key( i ) ), hListenSocket, adr.ToString() );
	}
}

#else

// For LINUX it's basically all stubbed
class CSteamSocketMgr : public ISteamSocketMgr
{
public:
	virtual void Init() {}
	virtual void Shutdown() {}

	ISteamSocketMgr::ESteamCnxType GetCnxType() { return ESCT_NEVER; }

	virtual void OpenSocket( int s, int nModule, int nSetPort, int nDefaultPort, const char *pName, int nProtocol, bool bTryAny ) {}
	virtual void CloseSocket( int nModule ) {}

	virtual int sendto( int s, const char * buf, int len, int flags, const struct sockaddr * to, int tolen )
	{
		return ::sendto( s, buf, len, flags, to, tolen );
	}

	virtual int recvfrom( int s, char * buf, int len, int flags, struct sockaddr * from, int * fromlen )
	{
		COMPILE_TIME_ASSERT( sizeof(socklen_t) == sizeof(int) );
		return VCRHook_recvfrom( s, buf, len, flags, from, (socklen_t*)fromlen );
	}

	virtual uint64 GetSteamIDForRemote( const netadr_t &remote )
	{
		return 0ull;
	}

	void PrintStatus()
	{
	}
};

#endif

CSteamSocketMgr g_SteamSocketMgr;
ISteamSocketMgr *g_pSteamSocketMgr = &g_SteamSocketMgr;

netadr_t NET_InitiateSteamConnection(int sock, uint64 uSteamID, const char *format, ...)
{
	netadr_t adr;
#if defined( USE_STEAM_SOCKETS )
	if ( uSteamID == 0ull )
	{
		Warning( "NET_InitiateSteamConnection called with uSteamID == 0\n" );
		return adr;
	}

	va_list		argptr;
	char		string[ MAX_ROUTABLE_PAYLOAD ];

	va_start( argptr, format );
	Q_vsnprintf( string, sizeof( string ), format, argptr );
	va_end( argptr );

	int length = Q_strlen( string );

	CUtlBuffer sendBuf;
	sendBuf.PutUnsignedInt( (unsigned int)-1 );
	sendBuf.Put( string, length );

	CSteamID steamID;
	steamID.SetFromUint64( uSteamID );

	if ( net_steamcnx_debug.GetBool() )
	{
		ConColorMsg( STEAM_CNX_COLOR, "Initiate %llx\n", uSteamID );
	}

	CSteamSocket *pSocket = g_SteamSocketMgr.CreateConnection( (ESocketIndex_t)sock, steamID, NULL, (const byte *)sendBuf.Base(), sendBuf.TellPut() );
	adr = pSocket->m_PseudoAddr;
#endif
	return adr;
}

void NET_TerminateSteamConnection( int sock, uint64 uSteamID )
{
#if defined( USE_STEAM_SOCKETS )
	if ( uSteamID == 0ull )
		return;

	if ( net_steamcnx_debug.GetBool() )
	{
		ConColorMsg( STEAM_CNX_COLOR, "Terminate %llx\n", uSteamID );
	}

	g_SteamSocketMgr.DestroyConnection( (ESocketIndex_t)sock, uSteamID );
#endif
}

CON_COMMAND( net_steamcnx_status, "Print status of steam connection sockets." )
{
	g_SteamSocketMgr.PrintStatus();
}
