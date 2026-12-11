//========= Copyright � 1996-2005, Valve Corporation, All rights reserved. ============//
//
// Purpose: net_chan.cpp: implementation of the CNetChan_t struct.
//
//=============================================================================//

#include "../utils/bzip2/bzlib.h"
#include "net_chan.h"
#include "tier1/strtools.h"
#include "filesystem_engine.h"
#include "demo.h"
#include "convar.h"
#include "mathlib/mathlib.h"
#include "protocol.h"
#include "inetmsghandler.h"
#include "host.h"
#include "netmessages.h"
#include "tier0/vcrmode.h"
#include "tier0/etwprof.h"
#include "tier0/vprof.h"
#include "tier0/fasttimer.h"
#if defined( _X360 )
#include "xbox/xbox_console.h"
#endif
#ifdef POSIX
#include "net_ws_headers.h"									// need socket
#endif
#include "net_ws_queued_packet_sender.h"
#include "download.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////

ConVar net_showudp( "net_showudp", "0", FCVAR_RELEASE, "Dump UDP packets summary to console" );
ConVar net_showudp_remoteonly( "net_showudp_remoteonly", "0", FCVAR_RELEASE, "Dump non-loopback udp only" );

ConVar net_showtcp( "net_showtcp", "0", 0, "Dump TCP stream summary to console" );
ConVar net_blocksize( "net_maxfragments", NETSTRING( MAX_ROUTABLE_PAYLOAD ), 0, "Max fragment bytes per packet", true, FRAGMENT_SIZE, true, MAX_ROUTABLE_PAYLOAD );

static ConVar net_showmsg( "net_showmsg", "0", FCVAR_DEVELOPMENTONLY, "Show incoming message: <0|1|name>" );
static ConVar net_showfragments( "net_showfragments", "0", 0, "Show netchannel fragments" );
static ConVar net_showpeaks( "net_showpeaks", "0", 0, "Show messages for large packets only: <size>" );
static ConVar net_blockmsg( "net_blockmsg", "none", FCVAR_CHEAT, "Discards incoming message: <0|1|name>" );
static ConVar net_showdrop( "net_showdrop", "0", FCVAR_DEVELOPMENTONLY, "Show dropped packets in console" );
static ConVar net_drawslider( "net_drawslider", "0", 0, "Draw completion slider during signon" );
static ConVar net_chokeloopback( "net_chokeloop", "0", FCVAR_DEVELOPMENTONLY, "Apply bandwidth choke to loopback packets" );
static ConVar net_maxfilesize( "net_maxfilesize", "16", 0, "Maximum allowed file size for uploading in MB", true, 0, true, 64 );
static ConVar net_compresspackets( "net_compresspackets", "1", FCVAR_DEVELOPMENTONLY, "Use lz compression on game packets." );
static ConVar net_compresspackets_minsize( "net_compresspackets_minsize", "1000", FCVAR_DEVELOPMENTONLY, "Don't bother compressing packets below this size." );
static ConVar net_maxcleartime( "net_maxcleartime", "4.0", 0, "Max # of seconds we can wait for next packets to be sent based on rate setting (0 == no limit)." );
static ConVar net_chan_stats_lru( "net_chan_stats_lru", "3", FCVAR_RELEASE, "Netchannel statistics LRU accumulation buffer size" );
static ConVar net_chan_stats_dump( "net_chan_stats_dump", "0", FCVAR_RELEASE, "Netchannel statistics will dump in the logs upon request" );
static ConVar net_chan_stats_dump_top_msgs( "net_chan_stats_dump_top_msgs", "5", FCVAR_RELEASE, "Netchannel statistics will dump so many top messages in each category" );
static ConVar net_chan_limit_msec( "net_chan_limit_msec", "0", FCVAR_RELEASE, "Netchannel processing is limited to so many milliseconds, abort connection if exceeding budget" );
static ConVar net_chan_limit_in_debug_session( "net_chan_limit_in_debug_session", "0", 0, "Netchannel processing can be limited in debug session to test actual disconnects" );
static ConVar net_chan_limit_disabled( "net_chan_limit_disabled", "0", 0, "Disable netchannel processing limits" );

ConVar ZombieNetworkCompression( "z_network_compression", "1", 0, "Enables bz2 compression" );

static bool BShouldSpewNetChanOverflow()
{
	static int s_nBadPacketBatchCount = 0;
	static double s_flTimeLastBackPacketBatchStart = 0.0;
	double flNow = Plat_FloatTime();
	if ( flNow > s_flTimeLastBackPacketBatchStart + 5.0 )
	{
		s_nBadPacketBatchCount = 0;
		s_flTimeLastBackPacketBatchStart = flNow;
	}
	if ( s_nBadPacketBatchCount > 4 )
		return false;
	s_nBadPacketBatchCount++;
	return true;
}

static CNetChan *g_pNetChannelProcessingActivePacket = NULL;

void CNetChan::MapPerMessageProcessingStats_t::AccumulateSingleEntry( uint64 key, const MessageProcessingStats_t &entry )
{
	int idx = Find( key );
	if ( idx == InvalidIndex() )
	{
		Insert( key, entry );
	}
	else
	{
		Element( idx ).m_ullCpuUsec += entry.m_ullCpuUsec;
		Element( idx ).m_nCount += entry.m_nCount;
		Element( idx ).m_nBytes += entry.m_nBytes;
	}
}

void CNetChan::MapPerMessageProcessingStats_t::DumpSocketProcessingStats( double dblWindowSeconds ) const
{
	int nTop = net_chan_stats_dump_top_msgs.GetInt();
	Msg( " %u message types recorded%s\n", Count(), ( nTop < 1 ) ? ", detailed dump disabled" : "" );
	if ( nTop < 1 || Count() == 0 )
		return;

	struct StatsSortMap_t : public CUtlMap<uint64, int, int>
	{
		StatsSortMap_t() : CUtlMap<uint64, int, int>( 0, 0, DefLessFunc( uint64 ) ) {}
	};
	StatsSortMap_t maps[5];

	const MapPerMessageProcessingStats_t &self = *this;
	FOR_EACH_MAP_FAST( self, idx )
	{
		const MessageProcessingStats_t &st = Element( idx );
		uint64 nCount = st.m_nCount;
		uint64 nCpuPerMsg = nCount ? ( st.m_ullCpuUsec / nCount ) : 0;
		uint64 nBytesPerMsg = nCount ? ( ((uint64)st.m_nBytes << 20) / nCount ) : 0;
		maps[0].Insert( nCount, idx );
		maps[1].Insert( st.m_ullCpuUsec, idx );
		maps[2].Insert( nCpuPerMsg, idx );
		maps[3].Insert( st.m_nBytes, idx );
		maps[4].Insert( nBytesPerMsg, idx );
	}

	static const char *s_szCats[5] = { "Messages", "CPU cost", "CPU/msg", "Traffic", "Bytes/msg" };
	const char *pszFmt = ( dblWindowSeconds > 1.0 )
		? "   %u:%u  ---  %u msgs, %llu usec, %llu usec/msg, %u bytes, %.3f bytes/msg  =  %.3f msg/sec, %.3f usec/sec, %.3f bytes/sec\n"
		: "   %u:%u  ---  %u msgs, %llu usec, %llu usec/msg, %u bytes, %.3f bytes/msg\n";

	for ( int c = 0; c < 5; ++c )
	{
		int nShow = MIN( nTop, (int)maps[c].Count() );
		Msg( "  %s top %u:\n", s_szCats[c], nShow );
		int shown = 0;
		for ( int it = maps[c].LastInorder(); it != maps[c].InvalidIndex() && shown < nTop; it = maps[c].PrevInorder( it ), ++shown )
		{
			int origIdx = maps[c].Element( it );
			uint64 key = Key( origIdx );
			const MessageProcessingStats_t &st = Element( origIdx );
			uint32 kHi = (uint32)( key >> 32 );
			uint32 kLo = (uint32)( key & 0xFFFFFFFFu );
			uint64 avgUsec = st.m_nCount ? ( st.m_ullCpuUsec / st.m_nCount ) : 0;
			double avgBytes = st.m_nCount ? ( (double)st.m_nBytes / (double)st.m_nCount ) : 0.0;
			if ( dblWindowSeconds > 1.0 )
			{
				Msg( pszFmt, kLo, kHi, st.m_nCount, st.m_ullCpuUsec, avgUsec, st.m_nBytes, avgBytes,
					(double)st.m_nCount / dblWindowSeconds, (double)st.m_ullCpuUsec / dblWindowSeconds, (double)st.m_nBytes / dblWindowSeconds );
			}
			else
			{
				Msg( pszFmt, kLo, kHi, st.m_nCount, st.m_ullCpuUsec, avgUsec, st.m_nBytes, avgBytes );
			}
		}
	}
}

void CNetChan::BeginSocketProcessingFrame()
{
	int maxLru = MAX( 0, net_chan_stats_lru.GetInt() );
	while ( m_arrRecentFrames.Count() > maxLru )
	{
		SocketProcessingStats_t *pOld = m_arrRecentFrames[ m_arrRecentFrames.Count() - 1 ];
		m_arrRecentFrames.Remove( m_arrRecentFrames.Count() - 1 );
		int pos = 0;
		while ( pos < m_arrPeakFrames.Count() && m_arrPeakFrames[pos]->m_ullCpuUsec >= pOld->m_ullCpuUsec )
			pos++;
		if ( pos < maxLru )
		{
			m_arrPeakFrames.InsertBefore( pos, pOld );
		}
		else
		{
			delete pOld;
		}
	}
	while ( m_arrPeakFrames.Count() > maxLru )
	{
		SocketProcessingStats_t *pDrop = m_arrPeakFrames[ m_arrPeakFrames.Count() - 1 ];
		m_arrPeakFrames.Remove( m_arrPeakFrames.Count() - 1 );
		delete pDrop;
	}
	SocketProcessingStats_t *pFrame = new SocketProcessingStats_t;
	pFrame->m_dblStartTime = net_time;
	m_arrRecentFrames.AddToHead( pFrame );
}

void CNetChan::DumpSocketProcessingStats( const char *pszReason )
{
	if ( !net_chan_stats_dump.GetBool() || m_TotalStats.m_nPackets == 0 )
		return;

	double flLifetime = net_time - m_TotalStats.m_dblStartTime;
	Msg( "Channel %d processing stats for %s (%s)\n", m_Socket, remote_address.ToString(), pszReason ? pszReason : "" );
	Msg( "   Lifetime: %.3f\n", flLifetime );
	Msg( "   Packets:  %u pkts\n", m_TotalStats.m_nPackets );
	Msg( "   Messages: %u msgs\n", m_TotalStats.m_nMessages );
	Msg( "   Traffic:  %u bytes\n", m_TotalStats.m_nBytes );
	Msg( "   CPU cost: %llu usec\n", m_TotalStats.m_ullCpuUsec );
	Msg( "   Avg rate: %.3f bytes/sec\n", (double)m_TotalStats.m_nBytes / ( flLifetime + 1.0 ) );
	m_TotalStats.m_mapPerMessageStats.DumpSocketProcessingStats( flLifetime );

	for ( int i = 0; i < m_arrRecentFrames.Count(); ++i )
	{
		SocketProcessingStats_t *pFrame = m_arrRecentFrames[i];
		Msg( "RecentFrame-%u (-%.3f sec):\n", i, net_time - pFrame->m_dblStartTime );
		Msg( "   Packets:  %u pkts\n", pFrame->m_nPackets );
		Msg( "   Messages: %u msgs\n", pFrame->m_nMessages );
		Msg( "   Traffic:  %u bytes\n", pFrame->m_nBytes );
		Msg( "   CPU cost: %llu usec\n", pFrame->m_ullCpuUsec );
		pFrame->m_mapPerMessageStats.DumpSocketProcessingStats( 0.0 );
	}
	for ( int i = 0; i < m_arrPeakFrames.Count(); ++i )
	{
		SocketProcessingStats_t *pFrame = m_arrPeakFrames[i];
		Msg( "PeakFrame-%u (-%.3f sec):\n", i, net_time - pFrame->m_dblStartTime );
		Msg( "   Packets:  %u pkts\n", pFrame->m_nPackets );
		Msg( "   Messages: %u msgs\n", pFrame->m_nMessages );
		Msg( "   Traffic:  %u bytes\n", pFrame->m_nBytes );
		Msg( "   CPU cost: %llu usec\n", pFrame->m_ullCpuUsec );
		pFrame->m_mapPerMessageStats.DumpSocketProcessingStats( 0.0 );
	}
}

bool CNetChan::IsValidFileForTransfer( const char *pFilename )
{
	if ( !pFilename || !*pFilename )
		return false;
	if ( !COM_IsValidPath( pFilename ) || V_IsAbsolutePath( pFilename ) )
		return false;

	int nLen = V_strlen( pFilename );
	if ( nLen >= MAX_PATH )
		return false;

	char szClean[MAX_PATH];
	V_strncpy( szClean, pFilename, sizeof( szClean ) );
	V_FixSlashes( szClean, '/' );
	V_FixDoubleSlashes( szClean );
	int nCleanLen = V_strlen( szClean );
	if ( nCleanLen <= 0 || szClean[nCleanLen - 1] == '/' )
		return false;

	int nSlashes = 0;
	for ( const char *p = szClean; *p; ++p )
	{
		if ( *p == '/' )
			++nSlashes;
	}
	if ( nSlashes >= 32 )
		return false;

	if ( Q_RemoveAllEvilCharacters( szClean ) )
		return false;

	static const char *s_szForbiddenDirs[10] = {
		"lua", "modes", "missions", "addons", "scripts", "vscripts", "save", "cfg", "ems", "~"
	};
	for ( int i = 0; i < ARRAYSIZE( s_szForbiddenDirs ); ++i )
	{
		char szDirSlash[32];
		Q_snprintf( szDirSlash, sizeof( szDirSlash ), "%s/", s_szForbiddenDirs[i] );
		if ( V_stristr( szClean, szDirSlash ) )
			return false;
		Q_snprintf( szDirSlash, sizeof( szDirSlash ), "%s./", s_szForbiddenDirs[i] );
		if ( V_stristr( szClean, szDirSlash ) )
			return false;
	}

	static const char *s_szForbiddenSubstrs[] = {
		"./././", "   ", "\t",
		".cfg", ".lst", ".exe", ".pif", ".vbs", ".com", ".bat", ".cmd",
		".dll", ".so", ".dylib", ".ini", ".log", ".lua", ".vdf",
		".smx", ".flt", ".mix", ".asi", ".zip", ".nut", ".nuc",
		".bsp", ".res", ".phy", ".vpk", ".lmp", ".sys", ".hta", ".gcf",
		"_level_sounds", "_commentary", "addonlist"
	};
	for ( int i = 0; i < ARRAYSIZE( s_szForbiddenSubstrs ); ++i )
	{
		if ( V_stristr( szClean, s_szForbiddenSubstrs[i] ) )
			return false;
	}

	const char *pLastSlash = strrchr( szClean, '/' );
	const char *pBase = pLastSlash ? ( pLastSlash + 1 ) : szClean;
	const char *pExt = strchr( pBase, '.' );
	if ( !pExt )
		return false;

	int nExtLen = V_strlen( pExt );
	bool bValidExt = ( nExtLen == 3 || nExtLen == 4 ) ||
		!V_stricmp( pExt, ".bsp.bz2" ) ||
		!V_stricmp( pExt, ".xbox.vtx" ) ||
		!V_stricmp( pExt, ".dx80.vtx" ) ||
		!V_stricmp( pExt, ".dx90.vtx" ) ||
		!V_stricmp( pExt, ".sw.vtx" );
	if ( !bValidExt )
		return false;

	if ( strchr( pExt, ' ' ) )
		return false;

	return true;
}
extern ConVar net_maxroutable;

extern int  NET_ConnectSocket( int nSock, const netadr_t &addr );
extern void NET_CloseSocket( int hSocket, int sock = -1 );
extern int  NET_SendStream( int nSock, const char * buf, int len, int flags );
extern int  NET_ReceiveStream( int nSock, char * buf, int len, int flags );

// If the network connection hasn't been active in this many seconds, display some warning text.
#define CONNECTION_PROBLEM_TIME		4.0f	// assume network problem after this time

#define BYTES2FRAGMENTS(i) ((i+FRAGMENT_SIZE-1)/FRAGMENT_SIZE)

#define FLIPBIT(v,b) if (v&b) v &= ~b; else v |= b;

static const char HEX[] = "0123456789abcdef";

void LogMultiline(bool input, char const *label, const char * data, size_t len) {
	const char * direction = (input ? " << " : " >> ");

	const size_t LINE_SIZE = 24;
	char hex_line[LINE_SIZE * 9 / 4 + 2], asc_line[LINE_SIZE + 1];
	while (len > 0) 
	{
		memset(asc_line, ' ', sizeof(asc_line));
		memset(hex_line, ' ', sizeof(hex_line));
		size_t line_len = MIN(len, LINE_SIZE);
		for (size_t i=0; i<line_len; ++i) {
			unsigned char ch = static_cast<unsigned char>(data[i]);
			asc_line[i] = ( isprint(ch) && !iscntrl(ch) ) ? data[i] : '.';
			hex_line[i*2 + i/4] = HEX[ch >> 4];
			hex_line[i*2 + i/4 + 1] = HEX[ch & 0xf];
		}
		asc_line[sizeof(asc_line)-1] = 0;
		hex_line[sizeof(hex_line)-1] = 0;
		Msg( "%s %s %s %s \n", label, direction, asc_line, hex_line );
		data += line_len;
		len -= line_len;
	}
}

// Want this on PC and non-cert builds
#if !defined( _X360 ) || !defined( _CERT )
#define NET_PARANOID_DUMPS
#endif

#if defined( NET_PARANOID_DUMPS )
class CNetchanParanoidMode
{
public:
	CNetchanParanoidMode();
	~CNetchanParanoidMode();

	void Init();

	void StartPacket( bf_read &fullbuf );
	void NoteHeaderSize( bf_read &buf, int flags );
	void AddMessage( INetMessage *msg, int nStartBit );
	// Message has been parsed, update raw data
	void UpdateMessage( INetMessage *msg, int nEndBit );
	void AddControlMessage( int m_nType, int nStartBit, char const *name, char const *desc );

	// Called if processing failes for some reason
	void Dump( CNetChan *channel,  char const *pchReason );

private:

	bool	IsEnabled();

	bool	m_bInitialized;

	int		m_nRawDataSize;
	byte	*m_pRawData;
	int		m_nHeaderBits;
	int		m_nFlags;

	struct MessageItem_t
	{
		MessageItem_t() :
			m_pMsg( NULL ),
			m_nMessageSize( 0 ),
			m_nType( 0 ),
			m_nGroup( 0 ),
			m_nStartBit( 0 ),
			m_nEndBit( -1 )
		{
			m_szName[ 0 ] = 0;
			m_szDesc[ 0 ] = 0;
			Q_memset( m_Message, 0, sizeof( m_Message ) );
		}

		void Init( INetMessage *msg, int nStartBit )
		{
			m_pMsg = msg;
			m_nMessageSize = msg->GetSize();
			m_nType = msg->GetType();
			m_nGroup = msg->GetGroup();
			Q_strncpy( m_szName, msg->GetName(), sizeof( m_szName ) );
			//Q_strncpy( m_szDesc, msg->ToString(), sizeof( m_szDesc ) );
			m_szDesc[ 0 ] = 0; // Don't call ToString until after message parses
			m_nStartBit = nStartBit;
			m_nEndBit = -1;
		}

		void InitControlMessage( int nType, int nStartBit, char const *pchName, char const *pchDesc )
		{
			m_pMsg = NULL;
			m_nMessageSize = 0;
			m_nType = nType;
			m_nGroup = 0;
			Q_strncpy( m_szName, pchName, sizeof( m_szName ) );
			Q_strncpy( m_szDesc, pchDesc, sizeof( m_szDesc ) );
			m_nStartBit = nStartBit;
			m_nEndBit = -1;
		}

		void UpdateRaw( INetMessage *msg, int nEndBit )
		{
			Q_memcpy( m_Message, (const byte *)msg, MIN( msg->GetSize(), sizeof( m_Message ) ) );
			m_nEndBit = nEndBit;
			Q_strncpy( m_szDesc, msg->ToString(), sizeof( m_szDesc ) );
		}

		void Dump()
		{
			if ( m_pMsg && m_nEndBit == -1 )
			{
				Msg( "---> DIDN'T FINISH PARSING %s\n", m_szName );
			}
			Msg( "%s: type( %d ) group ( %d ) size ( %d bytes ), startbit %d end bit %d\n", m_szName, m_nType, m_nGroup, m_nMessageSize, m_nStartBit, m_nEndBit );
			Msg( "   %s\n", m_szDesc );
			// Raw contents
			if ( m_pMsg )
			{
				Msg( "RAW(%s) start\n", m_szName );
				LogMultiline( false, m_szName, (const char *)m_pMsg, m_nMessageSize );
				Msg( "RAW(%s) end\n", m_szName );
			}
			else
			{
				Msg( " %s Control message\n", m_szName );
			}
		}

		INetMessage *m_pMsg;
		size_t		m_nMessageSize;
		int			m_nType;
		int			m_nGroup;
		int			m_nStartBit;
		int			m_nEndBit;
		byte		m_Message[ 128 ];;
		char		m_szName[ 32 ];
		char		m_szDesc[ 128 ];  // m_pMsg->ToString()
	};

	enum
	{
		MAX_MESSAGES_IN_PACKET = 256,
	};

	MessageItem_t	*m_pPacketMessages;
	int				m_nPacketMessageCount;
};

static ConVar net_dumptest( "net_dumptest", "0" );
static ConVar net_paranoid( "net_paranoid", "1" );

static CNetchanParanoidMode g_NetParanoid;

void NET_InitParanoidMode()
{
	g_NetParanoid.Init();
}

CNetchanParanoidMode::CNetchanParanoidMode() :
	m_bInitialized( false ),
	m_nRawDataSize( 0 ),
	m_pRawData( NULL ),
	m_nHeaderBits( 0 ),
	m_nFlags( 0 ),
	m_pPacketMessages( NULL ),
	m_nPacketMessageCount( 0 )
{
}

CNetchanParanoidMode::~CNetchanParanoidMode()
{
	delete[] m_pPacketMessages;
	delete[] m_pRawData;
}

bool CNetchanParanoidMode::IsEnabled()
{
	if ( !m_bInitialized )
		return false;
	return net_paranoid.GetBool();
}

void CNetchanParanoidMode::Init()
{
	m_bInitialized = true;

	m_pRawData = new byte[ NET_MAX_PAYLOAD ];
	m_pPacketMessages = new MessageItem_t[ MAX_MESSAGES_IN_PACKET ];
}

void CNetchanParanoidMode::StartPacket( bf_read &fullbuf )
{
	if ( !IsEnabled() )
		return;

	m_nRawDataSize = MIN( fullbuf.TotalBytesAvailable(), NET_MAX_PAYLOAD );
	Q_memcpy( m_pRawData, fullbuf.GetBasePointer(), m_nRawDataSize );

	// Reset counter
	m_nPacketMessageCount = 0;
	m_nHeaderBits = 0;
	m_nFlags = 0;
}

void CNetchanParanoidMode::NoteHeaderSize( bf_read &msg, int flags )
{
	if ( !IsEnabled() )
		return;

	m_nHeaderBits = msg.GetNumBitsRead();
	m_nFlags = flags;
}

void CNetchanParanoidMode::AddMessage( INetMessage *msg, int nStartBit )
{
	if ( !IsEnabled() )
		return;

	if ( m_nPacketMessageCount >= MAX_MESSAGES_IN_PACKET - 1 )
		return;

	MessageItem_t &item = m_pPacketMessages[ m_nPacketMessageCount++ ];
	item.Init( msg, nStartBit );
}

void CNetchanParanoidMode::UpdateMessage( INetMessage *msg, int nEndBit )
{
	if ( !IsEnabled() )
		return;
	if ( m_nPacketMessageCount <= 0 )
		return;

	MessageItem_t &item = m_pPacketMessages[ m_nPacketMessageCount - 1 ];
	if ( item.m_pMsg != msg )
		return;

	item.UpdateRaw( msg, nEndBit );
}

void CNetchanParanoidMode::AddControlMessage( int m_nType, int nStartBit, char const *name, char const *desc )
{
	if ( !IsEnabled() )
		return;

	if ( m_nPacketMessageCount >= MAX_MESSAGES_IN_PACKET - 1 )
		return;

	MessageItem_t &item = m_pPacketMessages[ m_nPacketMessageCount++ ];
	item.InitControlMessage( m_nType, nStartBit, name, desc );
}

void CNetchanParanoidMode::Dump( CNetChan *channel, char const *pchReason )
{
	if ( !IsEnabled() )
		return;

	Msg( "%s\n ", pchReason );
	Msg( "Dumping messages for channel %s(%s) 0x%p\n",
		channel->GetName(), channel->GetRemoteAddress().ToString(), channel );

	Msg( "Header bits %d, flags == %d\n", m_nHeaderBits, m_nFlags );

	Msg( "%d messages\n", m_nPacketMessageCount );

	for ( int i = 0; i < m_nPacketMessageCount; ++i )
	{
		MessageItem_t &item = m_pPacketMessages[ i ];
		Msg( "%d -----------------------\n", i );
		item.Dump();
	}

	// Dump raw memory, too
	Msg( "Raw\n" );
	LogMultiline( false, "PKT", (const char *)m_pRawData, m_nRawDataSize );
}
#else

void NET_InitParanoidMode()
{
	// NOTHING!!!
}

#endif

// We only need to checksum packets on the PC and only when we're actually sending them over the network.
bool ShouldChecksumPackets()
{
	return NET_IsMultiplayer();
}

// Tells if it's ok for us to send this file to someone.
static bool IsSafeFileToDownload( const char *pFilename )
{
	// No absolute paths or weaseling up the tree with ".." allowed.
	if ( V_strstr( pFilename, ":" )
		|| V_strstr( pFilename, ".." ) )
	{
		return false;
	}		

	// Only files with 3-letter extensions allowed.
	const char *pExt = V_strrchr( pFilename, '.' );
	if ( !pExt || V_strlen( pExt ) != 4 )
		return false;

	// Don't allow any of these extensions.
	if ( V_stricmp( pExt, ".cfg" ) == 0
		|| V_stricmp( pExt, ".lst" ) == 0
		|| V_stricmp( pExt, ".exe" ) == 0
		|| V_stricmp( pExt, ".vbs" ) == 0
		|| V_stricmp( pExt, ".com" ) == 0
		|| V_stricmp( pExt, ".bat" ) == 0
		|| V_stricmp( pExt, ".dll" ) == 0
		|| V_stricmp( pExt, ".ini" ) == 0
		|| V_stricmp( pExt, ".log" ) == 0 )
	{
		return false;
	}

	// Word.
	return true;
}

bool CNetChan::IsLoopback() const
{
	return remote_address.IsLoopback();		
}

bool CNetChan::IsNull() const
{
	return remote_address.GetType() == NA_NULL ? true : false;
}

/*
==============================
CNetChan::Clear

==============================
*/
void CNetChan::Clear()
{
	int i;

	// clear waiting lists

	for ( i=0; i<MAX_STREAMS; i++ )
	{
		while ( m_WaitingList[i].Count() )
			RemoveHeadInWaitingList( i );	

		if ( m_ReceiveList[i].buffer )
		{
			delete[] m_ReceiveList[i].buffer;
			m_ReceiveList[i].buffer = NULL;
		}
	}

	for( i=0; i<MAX_SUBCHANNELS; i++ )
	{
		if ( m_SubChannels[i].state == SUBCHANNEL_TOSEND )
		{
			int bit = 1<<i; // flip bit back since data was send yet
			
			FLIPBIT(m_nOutReliableState, bit);

			m_SubChannels[i].Free(); 
		}
		else if ( m_SubChannels[i].state == SUBCHANNEL_WAITING )
		{
			// data is already out, mark channel as dirty
			m_SubChannels[i].state = SUBCHANNEL_DIRTY;
		}
	}

	m_bStopProcessing = true;

	Reset();
}


void CNetChan::CompressFragments()
{
	// We don't want this to go in the VCR file, because the compressed size can be different. The reason is 
	// that the bf_writes that contributed to this message may have uninitialized bits at the end of the buffer
	// (for example if it uses only the first couple bits of the last byte in the message). If the
	// last few bits are different, it can produce a different compressed size.
	if ( !m_bUseCompression )
		return;

	if ( VCRGetMode() != VCR_Disabled )
		return;

	if ( !ZombieNetworkCompression.GetBool() )
		return;

	// write fragemnts for both streams
	for ( int i=0; i<MAX_STREAMS; i++ )
	{
		if ( m_WaitingList[i].Count() == 0 )
			continue;

		// get the first fragments block which is send next
		dataFragments_t *data = m_WaitingList[i][0];

		// if data is already compressed or too small, skip it
		if ( data->isCompressed || data->bytes < 512 )
			continue;

		// if we already started sending this block, we can't compress it anymore
		if ( data->ackedFragments > 0 || data->pendingFragments > 0 )
			continue;

		//ok, compress it.

		if ( data->buffer )	
		{
			// fragments data is in memory
			unsigned int compressedSize = data->bytes;
			char * compressedData = new char[data->bytes];

			if ( NET_BufferToBufferCompress( compressedData , &compressedSize, data->buffer, data->bytes ) )
			{
				const char *name = GetName();
				const char *address = GetAddress();
				DevMsg("Compressing fragments for %s(%s) (%d -> %d bytes)\n", name, address, data->bytes, compressedSize );

				// copy compressed data but dont reallocate memory
				Q_memcpy( data->buffer, compressedData, compressedSize );

				data->nUncompressedSize = data->bytes;
				data->bytes = compressedSize;
				data->numFragments = BYTES2FRAGMENTS(data->bytes);
				data->isCompressed = true;				
			}

			delete [] compressedData; // free temp buffer
		}
		else // it's a file
		{
			Assert( data->file != FILESYSTEM_INVALID_HANDLE );

			char compressedfilename[ MAX_OSPATH ];
			int compressedFileSize = -1;
			FileHandle_t hZipFile = FILESYSTEM_INVALID_HANDLE;

			// check to see if there is a compressed version of the file
			Q_snprintf( compressedfilename, sizeof(compressedfilename), "%s.ztmp", data->filename);

			// check the timestamps 
			int compressedFileTime = g_pFileSystem->GetFileTime( compressedfilename );
			int fileTime = g_pFileSystem->GetFileTime( data->filename );

			if ( compressedFileTime >= fileTime )
			{
				// compressed file is newer than uncompressed file, use this one
				hZipFile = g_pFileSystem->Open( compressedfilename, "rb", NULL );
			}

			if ( hZipFile != FILESYSTEM_INVALID_HANDLE )
			{
				// use the existing compressed file
				compressedFileSize = g_pFileSystem->Size( hZipFile );
			}
			else
			{
				// create compressed version of source file
				char *uncompressed = new char[data->bytes];
				char *compressed = new char[data->bytes];
				unsigned int compressedSize = data->bytes;
				unsigned int uncompressedSize = data->bytes;
					
				// read in source file
				g_pFileSystem->Read( uncompressed, data->bytes, data->file );

				// compress into buffer
				if ( NET_BufferToBufferCompress( compressed, &compressedSize, uncompressed, uncompressedSize ) )
				{
					// write out to disk compressed version
					hZipFile = g_pFileSystem->Open( compressedfilename, "wb", NULL );

					if ( hZipFile != FILESYSTEM_INVALID_HANDLE )
					{
						DevMsg("Creating compressed version of file %s (%d -> %d)\n", data->filename, data->bytes, compressedSize);
						g_pFileSystem->Write( compressed, compressedSize, hZipFile );
						g_pFileSystem->Close( hZipFile );

						// and open zip file it again for reading
						hZipFile = g_pFileSystem->Open( compressedfilename, "rb", NULL );

						if ( hZipFile != FILESYSTEM_INVALID_HANDLE )
						{
							// ok, now everything if fine
							compressedFileSize = compressedSize;
						}
					}
				}
				
				delete [] uncompressed;
				delete [] compressed;
			}

			if ( compressedFileSize > 0 )
			{
				// use compressed file handle instead of original file
				g_pFileSystem->Close( data->file );
				data->file = hZipFile;
				data->nUncompressedSize = data->bytes;
				data->bytes = compressedFileSize;
				data->numFragments = BYTES2FRAGMENTS(data->bytes);
				data->isCompressed = true;
			}
		}
	}
}

void CNetChan::UncompressFragments( dataFragments_t *data )
{
	if ( !data->isCompressed )
		return;

	VPROF( "UncompressFragments" );

	// allocate buffer for uncompressed data, align to 4 bytes boundary
	char *newbuffer = new char[PAD_NUMBER( data->nUncompressedSize, 4 )];
	unsigned int uncompressedSize = data->nUncompressedSize;

	// uncompress data
	NET_BufferToBufferDecompress( newbuffer, &uncompressedSize, data->buffer, data->bytes );

	Assert( uncompressedSize == data->nUncompressedSize );

	// free old buffer and set new buffer
	delete [] data->buffer;
	data->buffer = newbuffer;
	data->bytes = uncompressedSize;
	data->isCompressed = false;
}

unsigned int CNetChan::RequestFile(const char *filename, bool bIsReplayDemoFile /* = false */)
{
	m_FileRequestCounter++;

	if ( net_showfragments.GetInt() == 2 )
	{
		DevMsg("RequestFile: %s (ID %i)\n", filename, m_FileRequestCounter );
	}

	m_StreamReliable.WriteUBitLong( net_File, NETMSG_TYPE_BITS );
	m_StreamReliable.WriteUBitLong( m_FileRequestCounter, 32 );
	m_StreamReliable.WriteString( filename );
	m_StreamReliable.WriteOneBit( bIsReplayDemoFile );
	m_StreamReliable.WriteOneBit( 1 ); // reqest this file

	return m_FileRequestCounter;
}

void CNetChan::RequestFile_OLD(const char *filename, unsigned int transferID)
{
	Error( "Called RequestFile_OLD" );
}

void CNetChan::DenyFile(const char *filename, unsigned int transferID, bool bIsReplayDemoFile /* = false */ )
{
	if ( net_showfragments.GetInt() == 2 )
	{
		DevMsg("DenyFile: %s (ID %i)\n", filename, transferID );
	}

	m_StreamReliable.WriteUBitLong( net_File, NETMSG_TYPE_BITS );
	m_StreamReliable.WriteUBitLong( transferID, 32 );
	m_StreamReliable.WriteString( filename );
	m_StreamReliable.WriteOneBit( bIsReplayDemoFile );
	m_StreamReliable.WriteOneBit( 0 ); // deny this file
}

bool CNetChan::SendFile(const char *filename, unsigned int transferID, bool bIsReplayDemoFile /* = false */ )
{
	// add file to waiting list
	if ( remote_address.GetType() == NA_NULL )
		return true;

	// Don't transfer exe, vbs, com, bat-type files.
	if ( !IsValidFileTransferExtension( filename ) )
		return false;

	if ( !CreateFragmentsFromFile( filename, FRAG_FILE_STREAM, transferID, bIsReplayDemoFile ) )
	{
		DenyFile( filename, transferID, bIsReplayDemoFile ); // send host a deny message
		return false;
	}

	if ( net_showfragments.GetInt() == 2 )
	{
		DevMsg("SendFile: %s (ID %i)\n", filename, transferID );
	}

	return true;
}

void CNetChan::Shutdown(const char *pReason)
{
	// send discconect

	if ( m_Socket < 0 )
		return;

	Clear(); // free all buffers (reliable & unreliable)

	if ( pReason )
	{
		// send disconnect message
		m_StreamUnreliable.WriteUBitLong( net_Disconnect, NETMSG_TYPE_BITS );
		m_StreamUnreliable.WriteString( pReason );
		Transmit();	// push message out
	}

	if ( m_StreamSocket )
	{
		NET_CloseSocket( m_StreamSocket, m_Socket );
		m_StreamSocket = 0;
		m_StreamActive = false;
	}

	uint64 steamIDRemote = g_pSteamSocketMgr->GetSteamIDForRemote( remote_address );
	if ( steamIDRemote != 0ull )
	{
		NET_TerminateSteamConnection( m_Socket, steamIDRemote );
	}

	// signals that netchannel isn't valid anymore
	m_Socket = -1; 
	remote_address.Clear();

	if ( m_MessageHandler )
	{
		m_MessageHandler->ConnectionClosing( pReason );
		m_MessageHandler = NULL;
	}

	// free new messages

	for (int i=0; i<m_NetMessages.Count(); i++ )
	{
		Assert( m_NetMessages[i] );
		delete m_NetMessages[i];
	}

	m_NetMessages.Purge();

	m_DemoRecorder = NULL;

	if ( m_bProcessingMessages )
	{
		NET_RemoveNetChannel( this, false );	// Delay the deletion or it'll crash in the message-processing loop.
		m_bShouldDelete = true;
	}
	else
	{
		NET_RemoveNetChannel( this, true );
	}
}

CNetChan::CNetChan() : m_SplitPlayers( 0, 0, SplitPlayer_t::Less )
{
	m_pActiveChannel = this;
	m_nSplitPacketSequence = 1;
	m_nMaxRoutablePayloadSize = MAX_ROUTABLE_PAYLOAD;
	m_bProcessingMessages = false;
	m_bShouldDelete = false;
	m_bStopProcessing = false;
	m_Socket = -1; // invalid
	remote_address.Clear();
	last_received = 0;
	connect_time = 0;
	
	Q_strncpy( m_Name, "", sizeof(m_Name) ); 

	m_MessageHandler = NULL;
	m_DemoRecorder = NULL;

	m_StreamUnreliable.SetDebugName( "netchan_t::unreliabledata" );
	m_StreamReliable.SetDebugName( "netchan_t::reliabledata" );

	m_Rate		= DEFAULT_RATE;
	m_Timeout	= SIGNON_TIME_OUT;

	// Prevent the first message from getting dropped after connection is set up.

	m_nOutSequenceNr = 1;	// otherwise it looks like a 	
	m_nInSequenceNr = 0;
	m_nOutSequenceNrAck = 0;
	m_nOutReliableState = 0; // our current reliable state
	m_nInReliableState = 0;	// last remote reliable state
	// m_nLostPackets = 0;

	m_ChallengeNr = 0;

	m_StreamSocket = 0;
	m_StreamActive = false;

	ResetStreaming();

	m_MaxReliablePayloadSize = 	NET_MAX_PAYLOAD;

	m_FileRequestCounter = 0;
	m_bFileBackgroundTranmission = true;
	m_bUseCompression = false;
	m_nQueuedPackets = 0;

	m_flRemoteFrameTime = 0;
	m_flRemoteFrameTimeStdDeviation = 0;
	m_nCurPacketMessages = 0;
	m_TotalStats.m_dblStartTime = net_time;

	FlowReset();
}

CNetChan::~CNetChan()
{
	DumpSocketProcessingStats( "Shutdown" );
	FOR_EACH_VEC( m_arrRecentFrames, i )
	{
		delete m_arrRecentFrames[i];
	}
	m_arrRecentFrames.Purge();
	FOR_EACH_VEC( m_arrPeakFrames, i )
	{
		delete m_arrPeakFrames[i];
	}
	m_arrPeakFrames.Purge();
	Shutdown("NetChannel removed.");
}

/*
==============
CNetChan::Setup

called to open a channel to a remote system
==============
*/
void CNetChan::Setup(int sock, netadr_t *adr, const char * name, INetChannelHandler * handler )
{
	Assert( name ); 
	Assert ( handler );

	m_Socket = sock;

	if ( m_StreamSocket )
	{
		NET_CloseSocket( m_StreamSocket );
		m_StreamSocket = 0;
	}

	// remote_address may be NULL for fake channels (demo playback etc)
	if ( adr )
	{
		remote_address = *adr;
	}
	else
	{
		remote_address.Clear();	// it's a demo fake channel
		remote_address.SetType( NA_NULL );
	}
	
	last_received		= net_time;
	connect_time		= net_time;
	
	Q_strncpy( m_Name, name, sizeof(m_Name) ); 

	m_MessageHandler = handler;

	m_DemoRecorder = NULL;

	MEM_ALLOC_CREDIT();

	SetMaxBufferSize( false, NET_MAX_DATAGRAM_PAYLOAD );

	SetMaxBufferSize( false, NET_MAX_DATAGRAM_PAYLOAD, true ); //Set up voice buffer

	SetMaxBufferSize( true, NET_MAX_PAYLOAD );

	m_Rate		= DEFAULT_RATE;
	m_Timeout	= SIGNON_TIME_OUT;

	// Prevent the first message from getting dropped after connection is set up.

	m_nOutSequenceNr = 1;	// otherwise it looks like a 	
	m_nInSequenceNr = 0;
	m_nOutSequenceNrAck = 0;
	m_nOutReliableState = 0; // our current reliable state
	m_nInReliableState = 0;	// last remote reliable state
	m_nChokedPackets = 0;
	m_fClearTime = 0.0;
	
	m_ChallengeNr = 0;

	m_StreamSocket = 0;
	m_StreamActive = false;

	m_ReceiveList[FRAG_NORMAL_STREAM].buffer = NULL;
	m_ReceiveList[FRAG_FILE_STREAM].buffer = NULL;

	// init 8 subchannels
	for ( int i=0; i<MAX_SUBCHANNELS; i++ )
	{
		m_SubChannels[i].index = i; // set index once
		m_SubChannels[i].Free();
	}
	
	ResetStreaming();

	if ( NET_IsMultiplayer() )
	{
		m_MaxReliablePayloadSize = 	net_blocksize.GetInt();
	}
	else
	{
		m_MaxReliablePayloadSize = 	NET_MAX_PAYLOAD;
	}

	FlowReset();

	// tell message handler to register known netmessages
	m_MessageHandler->ConnectionStart( this );
}

void CNetChan::ResetStreaming( void )
{
	m_SteamType = STREAM_CMD_NONE;
	m_StreamLength = 0;	
	m_StreamReceived = 0;
	m_StreamSeqNr = 0;
	m_SteamFile[0] = 0;	
}

bool CNetChan::StartStreaming( unsigned int challengeNr )
{
	// reset stream state maschine
	ResetStreaming();

	m_ChallengeNr = challengeNr;
	
	if ( !NET_IsMultiplayer() )
	{
		m_StreamSocket = 0;
		return true;	// streaming is done via loopback buffers in SP mode
	}

	MEM_ALLOC_CREDIT();

	if ( !IsLeft4Dead() )
	{
		m_StreamSocket = NET_ConnectSocket( m_Socket, remote_address );
		m_StreamData.EnsureCapacity( NET_MAX_PAYLOAD );
	}
	else
	{
		m_StreamSocket = 0;
	}

	return (m_StreamSocket != 0);
}

void CNetChan::SetChallengeNr(unsigned int chnr)
{
	m_ChallengeNr = chnr;
}

unsigned int CNetChan::GetChallengeNr( void )  const
{
	return m_ChallengeNr;
}

void CNetChan::GetSequenceData( int &nOutSequenceNr, int &nInSequenceNr, int &nOutSequenceNrAck )
{
	nOutSequenceNr = m_nOutSequenceNr;
	nInSequenceNr = m_nInSequenceNr;
	nOutSequenceNrAck = m_nOutSequenceNrAck;
}

void CNetChan::SetSequenceData( int nOutSequenceNr, int nInSequenceNr, int nOutSequenceNrAck )
{
	Assert( IsPlayback() );

	m_nOutSequenceNr = nOutSequenceNr;
	m_nInSequenceNr = nInSequenceNr;
	m_nOutSequenceNrAck = nOutSequenceNrAck;
}

void CNetChan::SetDemoRecorder(IDemoRecorder * recorder)
{
	m_DemoRecorder = recorder;
}

void CNetChan::SetTimeout(float seconds, bool bForceExact /*= false*/)
{
	m_Timeout = seconds;

	// Exact setting doesn't require validation
	if ( bForceExact )
		return;

	if ( m_Timeout > 3600.0f )
	{
		m_Timeout = 3600.0f; // 1 hour maximum
	} 
	else if ( m_Timeout <= 0.0f )
	{
		m_Timeout = -1.0f;	// never time out (demo files)
	}
	else if ( m_Timeout < CONNECTION_PROBLEM_TIME )
	{
		m_Timeout = CONNECTION_PROBLEM_TIME; // allow at least this minimum
	}
}

void CNetChan::SetMaxBufferSize(bool bReliable, int nBytes, bool bVoice )
{
	// force min/max sizes 4-96kB
	nBytes = clamp( nBytes, NET_MAX_DATAGRAM_PAYLOAD, NET_MAX_PAYLOAD );

	bf_write *stream;
	CUtlMemory<byte> *buffer;

	if ( bReliable )
	{
		stream = &m_StreamReliable;
		buffer = &m_ReliableDataBuffer;
	}
	else if ( bVoice == true )
	{
		stream = &m_StreamVoice;
		buffer = &m_VoiceDataBuffer;
	}
	else
	{
		stream = &m_StreamUnreliable;
		buffer = &m_UnreliableDataBuffer;
	}

	if ( buffer->Count() == nBytes )
		return;

	byte	copybuf[NET_MAX_DATAGRAM_PAYLOAD];
	int		copybits = stream->GetNumBitsWritten();
	int		copybytes = Bits2Bytes( copybits );

	if ( copybytes >= nBytes )
	{
		ConMsg("CNetChan::SetMaxBufferSize: cant preserve exiting data %i>%i.\n", copybytes, nBytes );
		return;
	}

	if ( copybits > 0 )
	{
		Q_memcpy( copybuf, buffer->Base(), copybytes );
	}

	buffer->Purge();

	MEM_ALLOC_CREDIT();
	buffer->EnsureCapacity( nBytes );

	if ( copybits > 0 )
	{
		Q_memcpy( buffer->Base(), copybuf, copybytes );
	}

	stream->StartWriting( buffer->Base(), nBytes, copybits );
	
}

void CNetChan::SetFileTransmissionMode( bool bBackgroundMode )
{
	m_bFileBackgroundTranmission = bBackgroundMode;
}

void CNetChan::SetCompressionMode( bool bUseCompression )
{
	m_bUseCompression = bUseCompression;
}

void CNetChan::SetDataRate(float rate)
{
	m_Rate = clamp( rate, MIN_RATE, MAX_RATE );
}

const char * CNetChan::GetName() const
{
	return m_Name;
}

const char * CNetChan::GetAddress() const
{
	return remote_address.ToString();
}


int CNetChan::GetDropNumber() const
{
	return m_PacketDrop;
}

/*
===============
CNetChan::CanPacket

Returns true if the bandwidth choke isn't active
================
*/
bool CNetChan::CanPacket () const
{
	// Never choke loopback packets.
	if ( !net_chokeloopback.GetInt() && remote_address.IsLoopback() )
	{
		return true;
	}

	if ( HasQueuedPackets() )
	{
		return false;
	}

	return m_fClearTime < net_time;
}

bool CNetChan::IsPlayback( void ) const
{
#if !defined(DEDICATED)
	return demoplayer->IsPlayingBack();
#else
	return false;
#endif
}

void CNetChan::FlowReset( void )
{
	Q_memset( m_DataFlow, 0, sizeof( m_DataFlow ) );
	Q_memset( m_MsgStats, 0, sizeof( m_MsgStats ) );
}

void CNetChan::FlowNewPacket(int flow, int seqnr, int acknr, int nChoked, int nDropped, int nSize )
{
	netflow_t * pflow = &m_DataFlow[ flow ];
	
	// if frame_number != ( current + 1 ) mark frames between as invalid

	netframe_t *pframe = NULL;

	if ( seqnr > pflow->currentindex )
	{
		for ( int i = pflow->currentindex+1; i <= seqnr; i++ )
		{
			int nBackTrack = seqnr - i;

			pframe = &pflow->frames[ i & NET_FRAMES_MASK ];

			pframe->time = net_time;	// now
			pframe->valid = false;
			pframe->size = 0;
			pframe->latency = -1.0f; // not acknowledged yet
			pframe->avg_latency = GetAvgLatency( FLOW_OUTGOING );
			pframe->choked = 0; // not acknowledged yet
			pframe->dropped = 0;
			pframe->m_flInterpolationAmount = 0.0f;
			Q_memset( &pframe->msggroups, 0, sizeof(pframe->msggroups) );

			if ( nBackTrack < ( nChoked + nDropped ) )
			{
				if ( nBackTrack < nChoked )
				{
					pframe->choked = 1;
				}
				else
				{
					pframe->dropped = 1;
				}
			}
		}

		pframe->dropped = nDropped;
		pframe->choked = nChoked;
		pframe->size = nSize;
		pframe->valid = true;
		pframe->avg_latency = GetAvgLatency( FLOW_OUTGOING );
		pframe->m_flInterpolationAmount = m_flInterpolationAmount;
	}
	else
	{
#ifdef DEDICATED
		Assert( seqnr > pflow->currentindex );
#else
		Assert( demoplayer->IsPlayingBack() || seqnr > pflow->currentindex );
#endif
	}

	pflow->totalpackets++;
	pflow->currentindex = seqnr;
	pflow->currentframe = pframe;

	// updated ping for acknowledged packet

	int aflow = (flow==FLOW_OUTGOING) ? FLOW_INCOMING : FLOW_OUTGOING;

	if ( acknr <= (m_DataFlow[aflow].currentindex - NET_FRAMES_BACKUP) )
		return;	// acknowledged packet isn't in backup buffer anymore
	
	netframe_t * aframe = &m_DataFlow[aflow].frames[ acknr & NET_FRAMES_MASK ];

	if ( aframe->valid && aframe->latency == -1.0f )
	{
		// update ping for acknowledged packet, if not already acknowledged before
		
		aframe->latency = net_time - aframe->time;

		if ( aframe->latency < 0.0f )
			aframe->latency = 0.0f;
	}
	
}

void CNetChan::FlowUpdate(int flow, int addbytes)
{
	netflow_t * pflow = &m_DataFlow[ flow ];
	pflow->totalbytes += addbytes;

	if ( pflow->nextcompute > net_time )
		return;

	pflow->nextcompute = net_time + FLOW_INTERVAL;

	int		totalvalid = 0;
	int		totalinvalid = 0;
	int		totalbytes = 0;
	float	totallatency = 0.0f;
	int		totallatencycount = 0;
	int		totalchoked = 0;

	float   starttime = FLT_MAX;
	float	endtime = 0.0f;

	for ( int i = 0; i < NET_FRAMES_BACKUP; i++ )
	{
		// Most recent message then backward from there
		netframe_t * pcurr = &pflow->frames[ i ];

		if ( pcurr->valid )
		{
			if ( pcurr->time < starttime )
				starttime = pcurr->time;

			if ( pcurr->time > endtime )
				endtime = pcurr->time;
		
			totalvalid++;
			totalchoked += pcurr->choked;
			totalbytes += pcurr->size;

			if ( pcurr->latency > -1.0f  )
			{
				totallatency += pcurr->latency; 
				totallatencycount++;
			}
		}
		else
		{
			totalinvalid++;
		}
	}

	float totaltime = endtime - starttime;

	if ( totaltime > 0.0f )
	{
		pflow->avgbytespersec *= FLOW_AVG;
		pflow->avgbytespersec += ( 1.0f - FLOW_AVG ) * ((float)totalbytes / totaltime);

		pflow->avgpacketspersec *= FLOW_AVG;
		pflow->avgpacketspersec += ( 1.0f - FLOW_AVG ) * ((float)totalvalid / totaltime);
	}

	int totalPackets = totalvalid + totalinvalid;
			
	if ( totalPackets > 0 )
	{
		pflow->avgloss *= FLOW_AVG;
		pflow->avgloss += ( 1.0f - FLOW_AVG ) * ((float)(totalinvalid-totalchoked)/totalPackets);

		if ( pflow->avgloss < 0 )
			pflow->avgloss = 0;
		
		pflow->avgchoke *= FLOW_AVG;
		pflow->avgchoke += ( 1.0f - FLOW_AVG ) * ((float)totalchoked/totalPackets);
	}
	
	if ( totallatencycount>0 )
	{
		float newping = totallatency / totallatencycount ;
		pflow->latency = newping;
		pflow->avglatency*= FLOW_AVG;
		pflow->avglatency += ( 1.0f - FLOW_AVG ) * newping;
	}
}

void CNetChan::SetChoked( void )
{
	m_nOutSequenceNr++;	// sends to be done since move command use sequence number
	m_nChokedPackets++;
}

bool CNetChan::Transmit(bool onlyReliable )
{
	if ( onlyReliable )
		m_StreamUnreliable.Reset();

	return (SendDatagram( NULL ) != 0);
}

bool CNetChan::IsFileInWaitingList( const char *filename )
{
	if ( !filename || !filename[0] )
		return true;

	for ( int stream=0; stream<MAX_STREAMS; stream++)
	{
		for ( int i = 0; i < m_WaitingList[stream].Count(); i++ )
		{
			dataFragments_t * data = m_WaitingList[stream][i]; 

			if ( !Q_strcmp( data->filename, filename ) )
				return true; // alread in list
		}
	}

	return false; // file not found
}

void CNetChan::RemoveHeadInWaitingList( int nList )
{
	Assert( m_WaitingList[nList].Count() );

	dataFragments_t * data = m_WaitingList[nList][0]; // get head

	if ( data->buffer )
		delete [] data->buffer;	// free data buffer

	if ( data->file	!= FILESYSTEM_INVALID_HANDLE )
	{
		g_pFileSystem->Close( data->file );
		data->file = FILESYSTEM_INVALID_HANDLE;
	}

	// data->fragments.Purge();

	m_WaitingList[nList].FindAndRemove( data );	// remove from list

	delete data;	//free structure itself
}


bool CNetChan::CreateFragmentsFromBuffer( bf_write *buffer, int stream )
{
	bf_write bfwrite;
	dataFragments_t *data = NULL;

	// if we have more than one item in the waiting list, try to add the 
	// reliable data to the last item. that doesn't work with the first item
	// since it may have been already send and is waiting for acknowledge

	int count = m_WaitingList[stream].Count();

	if ( count > 1 )
	{
		// get last item in waiting list
		data = m_WaitingList[stream][count-1];

		int totalBytes = Bits2Bytes( data->bits + buffer->GetNumBitsWritten() );

		totalBytes = PAD_NUMBER( totalBytes, 4 ); // align to 4 bytes boundary

		if ( totalBytes < NET_MAX_PAYLOAD && data->buffer )
		{
			// we have enough space for it, create new larger mem buffer
			char *newBuf = new char[totalBytes];

			Q_memcpy( newBuf, data->buffer, data->bytes );

			delete [] data->buffer; // free old buffer

			data->buffer = newBuf; // set new buffer

			bfwrite.StartWriting( newBuf, totalBytes, data->bits );
		}
		else
		{
			data = NULL; // reset to NULL
		}
	}

	// if not added to existing item, create a new reliable data waiting buffer
	if ( !data )
	{
		int totalBytes = Bits2Bytes( buffer->GetNumBitsWritten());

		totalBytes = PAD_NUMBER( totalBytes, 4 ); // align to 4 bytes boundary

		data = new dataFragments_t;
		data->bytes = 0;	// not filled yet
		data->bits = 0;
		data->buffer = new char[ totalBytes ];
		data->isCompressed = false;
		data->nUncompressedSize = 0;
		data->file = FILESYSTEM_INVALID_HANDLE;
		data->filename[0] = 0;
		
		bfwrite.StartWriting( data->buffer, totalBytes );

		m_WaitingList[stream].AddToTail( data );	// that's it for now
	}

	// write new reliable data to buffer
	bfwrite.WriteBits( buffer->GetData(), buffer->GetNumBitsWritten() );

	// fill last bits in last byte with NOP if necessary
	int nRemainingBits = bfwrite.GetNumBitsWritten() % 8;
	if ( nRemainingBits > 0 &&  nRemainingBits <= (8-NETMSG_TYPE_BITS) )
	{
		bfwrite.WriteUBitLong( net_NOP, NETMSG_TYPE_BITS );
	}

	// update bit length
	data->bits += buffer->GetNumBitsWritten();
	data->bytes = Bits2Bytes(data->bits);
	
	// check if send as stream or with snapshot
	if ( IsLeft4Dead() )
	{
		// Make sure l4d never uses TCP!!!
		data->asTCP = false;
	}
	else
	{
		data->asTCP = m_StreamActive && ( data->bytes > m_MaxReliablePayloadSize );
	}

	// calc number of fragments needed
	data->numFragments = BYTES2FRAGMENTS(data->bytes);
	data->ackedFragments = 0;
	data->pendingFragments = 0;

	return true;
}

bool CNetChan::CreateFragmentsFromFile( const char *filename, int stream, unsigned int transferID, bool bIsReplayDemoFile )
{
	if ( !IsValidFileForTransfer( filename ) )
	{
		ConMsg( "CreateFragmentsFromFile: '%s' is not valid for transfer.\n", filename ? filename : "" );
		return false;
	}

	if ( IsFileInWaitingList( filename ) )
		return true; // already scheduled for upload
	
	const char *pPathID = "GAME";

	if ( !g_pFileSystem->FileExists( filename, pPathID ) )
	{
		ConMsg( "CreateFragmentsFromFile: '%s' doesn't exist.\n", filename );
		return false;
	}

	int totalBytes = g_pFileSystem->Size( filename, pPathID );

	if ( totalBytes >= (net_maxfilesize.GetInt()*1024*1024) )
	{
		ConMsg( "CreateFragmentsFromFile: '%s' size exceeds net_maxfilesize limit (%i MB).\n", filename, net_maxfilesize.GetInt() );
		return false;
	}
	
	if ( totalBytes >= MAX_FILE_SIZE )
	{
		ConMsg( "CreateFragmentsFromFile: '%s' too big (max %i bytes).\n", filename, MAX_FILE_SIZE );
		return false;
	}

	dataFragments_t *data = new dataFragments_t;
	data->bytes = totalBytes;
	data->bits = data->bytes * 8;
	data->buffer = NULL;
	data->isCompressed = false;
#ifdef REPLAY_ENABLED
	data->isReplayDemo = bIsReplayDemoFile;
#endif
	data->nUncompressedSize = 0;
	data->file = g_pFileSystem->Open( filename, "rb", pPathID );

	if ( data->file == FILESYSTEM_INVALID_HANDLE )
	{
		ConMsg( "CreateFragmentsFromFile: couldn't open '%s'.\n", filename );
		delete data;
		return false;
	}

	data->transferID = transferID;
	Q_strncpy( data->filename, filename, sizeof(data->filename) );
		
	m_WaitingList[stream].AddToTail( data );	// that's it for now

	// check if send as stream or with snapshot
	data->asTCP = false; // m_StreamActive && ( Bits2Bytes(data->length) > m_MaxReliablePayloadSize );

	// calc number of fragments needed
	data->numFragments = BYTES2FRAGMENTS(data->bytes);
	data->ackedFragments = 0;
	data->pendingFragments = 0;

	return true;
}

void CNetChan::SendTCPData( void )
{
	if ( m_WaitingList[FRAG_NORMAL_STREAM].Count() == 0 )
		return; // nothing in line

	dataFragments_t *data = m_WaitingList[FRAG_NORMAL_STREAM][0];

	if ( !data->asTCP )
		return; // not as TCP

	if ( data->pendingFragments > 0 )
		return; // already send, wait for ACK

	// OK send it now
	SendReliableViaStream( data );
}

bool CNetChan::SendSubChannelData( bf_write &buf )
{
	subChannel_s *subChan = NULL;
	int i;

	CompressFragments();

	SendTCPData();

	UpdateSubChannels();

	// find subchannl with data to send/resend:
	for ( i=0; i<MAX_SUBCHANNELS; i++ )
	{
		subChan = &m_SubChannels[i];

		if ( subChan->state == SUBCHANNEL_TOSEND )
			break;
	}

	if ( i == MAX_SUBCHANNELS )
		return false; // no data to send in any subchannel

	// first write subchannel index
	buf.WriteUBitLong( i, 3 );

	// write fragemnts for both streams
	for ( i=0; i<MAX_STREAMS; i++ )
	{
		if ( subChan->numFragments[i] == 0 )
		{
			buf.WriteOneBit( 0 ); // no data for this stream
			continue;
		}

		dataFragments_t *data = m_WaitingList[i][0];

		buf.WriteOneBit( 1 ); // data follows:

		unsigned int offset = subChan->startFraggment[i]*FRAGMENT_SIZE;
		unsigned int length = subChan->numFragments[i]*FRAGMENT_SIZE;

		if ( (subChan->startFraggment[i]+subChan->numFragments[i]) == data->numFragments )
		{
			// we are sending the last fragment, adjust length
			int rest = FRAGMENT_SIZE - ( data->bytes % FRAGMENT_SIZE );
			if ( rest < FRAGMENT_SIZE )
				length -= rest;
		}

		// if all fragments can be send within a single packet, avoid overhead (if not a file)
		bool bSingleBlock = (subChan->numFragments[i] == data->numFragments) &&
							 ( data->file == FILESYSTEM_INVALID_HANDLE );

		if ( bSingleBlock )
		{	
			Assert( length == data->bytes );
			Assert( length < NET_MAX_PAYLOAD );
			Assert( offset == 0 );

			buf.WriteOneBit( 0 );	// single block bit

			// data compressed ?
			if ( data->isCompressed )
			{
				buf.WriteOneBit( 1 );
				buf.WriteUBitLong( data->nUncompressedSize, MAX_FILE_SIZE_BITS );
			}
			else
			{
				buf.WriteOneBit( 0 ); 
			}

			buf.WriteUBitLong( data->bytes, NET_MAX_PAYLOAD_BITS );
		}
		else
		{
			buf.WriteOneBit( 1 ); // uses fragments with start fragment offset byte
			buf.WriteUBitLong( subChan->startFraggment[i], (MAX_FILE_SIZE_BITS-FRAGMENT_BITS) ); 
			buf.WriteUBitLong( subChan->numFragments[i], 3 ); 
		
			if ( offset == 0 )
			{
				// this is the first fragment, write header info
				
				if ( data->file != FILESYSTEM_INVALID_HANDLE )
				{
					buf.WriteOneBit( 1 ); // file transmission net message stream
					buf.WriteUBitLong( data->transferID, 32 );
					buf.WriteString( data->filename );
				}
				else
				{
					buf.WriteOneBit( 0 ); // normal net message stream
				}

				// data compressed ?
				if ( data->isCompressed )
				{
					buf.WriteOneBit( 1 );
					buf.WriteUBitLong( data->nUncompressedSize, MAX_FILE_SIZE_BITS );
				}
				else
				{
					buf.WriteOneBit( 0 ); 
				}

				buf.WriteUBitLong( data->bytes, MAX_FILE_SIZE_BITS ); // 4MB max for files
			}
		}

		// write fragments to buffer
		if ( data->buffer )
		{
			Assert( data->file == FILESYSTEM_INVALID_HANDLE );
			// send from memory block
			buf.WriteBytes( data->buffer+offset, length );
		}
		else // if ( data->file != FILESYSTEM_INVALID_HANDLE )
		{
			// send from file
			Assert( data->file != FILESYSTEM_INVALID_HANDLE );
			char *tmpbuf = new char[ MAX( length, 1 ) ]; // alloc on stack
			g_pFileSystem->Seek( data->file, offset, FILESYSTEM_SEEK_HEAD );
			g_pFileSystem->Read( tmpbuf, length, data->file );
			buf.WriteBytes( tmpbuf, length );
			delete[] tmpbuf;
		}

		if ( net_showfragments.GetBool() )
		{
			ConMsg("Sending subchan %i: start %i, num %i\n", subChan->index, subChan->startFraggment[i], subChan->numFragments[i] );
		}

		subChan->sendSeqNr = m_nOutSequenceNr;
		subChan->state = SUBCHANNEL_WAITING;
	}

	return true;
}


bool CNetChan::ReadSubChannelData( bf_read &buf, int stream  )
{
	dataFragments_t * data = &m_ReceiveList[stream]; // get list
	int startFragment = 0;
	int numFragments = 0;
	unsigned int offset = 0;
	unsigned int length = 0;
	
	bool bSingleBlock = buf.ReadOneBit() == 0; // is single block ?

	if ( !bSingleBlock )
	{
		startFragment = buf.ReadUBitLong( MAX_FILE_SIZE_BITS-FRAGMENT_BITS ); // 16 MB max
		numFragments = buf.ReadUBitLong( 3 );  // 8 fragments per packet max
		offset = startFragment * FRAGMENT_SIZE;
		length = numFragments * FRAGMENT_SIZE;
	}

	if ( offset == 0 ) // first fragment, read header info
	{
		data->filename[0] = 0;
		data->isCompressed = false;
		data->transferID = 0;

		if ( bSingleBlock )
		{
			// data compressed ?
			if ( buf.ReadOneBit() )
			{
				data->isCompressed = true;
				data->nUncompressedSize = buf.ReadUBitLong( MAX_FILE_SIZE_BITS );
			}
			else
			{
				data->isCompressed = false;
			}

			data->bytes = buf.ReadUBitLong( NET_MAX_PAYLOAD_BITS );
		}
		else
		{
		
			if ( buf.ReadOneBit() ) // is it a file ?
			{
				data->transferID = buf.ReadUBitLong( 32 );
				buf.ReadString( data->filename, MAX_OSPATH );
			}

			// data compressed ?
			if ( buf.ReadOneBit() )
			{
				data->isCompressed = true;
				data->nUncompressedSize = buf.ReadUBitLong( MAX_FILE_SIZE_BITS );
			}
			else
			{
				data->isCompressed = false;
			}
				
			data->bytes = buf.ReadUBitLong( MAX_FILE_SIZE_BITS );
		}

		if ( data->buffer )
		{
			// last transmission was aborted, free data
			delete [] data->buffer;
			data->buffer = NULL;
			ConDMsg("Fragment transmission aborted at %i/%i from %s.\n", data->ackedFragments, data->numFragments, remote_address.ToString() );
		}

		if ( data->bytes == 0 )
		{
			ConDMsg( "Received empty fragment transfer from %s\n", remote_address.ToString() );
			return false;
		}

		data->bits = data->bytes * 8; 
		data->asTCP = false;
		data->numFragments = BYTES2FRAGMENTS(data->bytes);
		data->ackedFragments = 0;
		data->file = FILESYSTEM_INVALID_HANDLE;

		if ( data->bytes > 0x3ffffff )
		{
			Warning( "Net message exceeds max size (%u / %u)\n", 0x3ffffffu, data->bytes );
			return false;
		}

		if ( bSingleBlock )
		{
			numFragments = data->numFragments;
		}

		data->buffer = new char[PAD_NUMBER(data->bytes, 4)]; 
	}
	else
	{
		if ( data->buffer == NULL )
		{
			// This can occur if the packet containing the "header" (offset == 0) is dropped.  Since we need the header to arrive we'll just wait
			//  for a retry
			// ConDMsg("Received fragment out of order: %i/%i\n", startFragment, numFragments );
			return false;
		}
	}

	if ( numFragments <= 0 || ( startFragment + numFragments ) > data->numFragments )
	{
		ConDMsg( "Received fragment chunk out of bounds: %i+%i>%i from %s\n", startFragment, numFragments, data->numFragments, remote_address.ToString() );
		return false;
	}

	unsigned int endOffset = MIN( ( startFragment + numFragments ) * (unsigned int)FRAGMENT_SIZE, (unsigned int)data->bytes );
	length = endOffset - offset;
	if ( length == 0 )
	{
		delete [] data->buffer;
		data->buffer = NULL;
		ConMsg( "Malformed fragment ofs %i len %d, buffer size %d from %s\n", offset, 0, PAD_NUMBER( data->bytes, 4 ), remote_address.ToString() );
		return false;
	}

	Assert ( (offset + length) <= data->bytes );

	buf.ReadBytes( data->buffer + offset, length ); // read data

	data->ackedFragments+= numFragments;

	if ( net_showfragments.GetBool() )
		ConMsg("Received fragments: start %i, num %i\n", startFragment, numFragments );

	return true;
}

void CNetChan::UpdateSubChannels()
{
	// first check if there is a free subchannel
	subChannel_s * freeSubChan = GetFreeSubChannel();

	if ( freeSubChan == NULL )
		return; //all subchannels in use right now

	int i, nSendMaxFragments = m_MaxReliablePayloadSize / FRAGMENT_SIZE;

	bool bSendData = false;

	for ( i = 0; i < MAX_STREAMS; i++ )
	{
		if ( m_WaitingList[i].Count() <= 0 )
			continue;

		dataFragments_s *data = m_WaitingList[i][0]; // get head

		if ( data->asTCP )
			continue;

		int nSentFragments = data->ackedFragments + data->pendingFragments;

		Assert( nSentFragments <= data->numFragments );

		if ( nSentFragments == data->numFragments )
			continue; // all fragments already send

		// how many fragments can we send ?

		int numFragments = MIN( nSendMaxFragments, data->numFragments - nSentFragments );

		// if we are in file background transmission mode, just send one fragment per packet
		if ( i == FRAG_FILE_STREAM && m_bFileBackgroundTranmission )
			numFragments = MIN( 1, numFragments );

		// copy fragment data into subchannel

		freeSubChan->startFraggment[i] = nSentFragments;
		freeSubChan->numFragments[i] = numFragments;
		
		data->pendingFragments += numFragments;

		bSendData = true;

		nSendMaxFragments -= numFragments;

		if ( nSendMaxFragments <= 0 )
			break;
	}

	if ( bSendData )
	{
		// flip channel bit 
		int bit = 1<<freeSubChan->index;

		FLIPBIT(m_nOutReliableState, bit);

		freeSubChan->state = SUBCHANNEL_TOSEND;
		freeSubChan->sendSeqNr = 0;
	}
}

#if 1

unsigned short BufferToShortChecksum( const void *pvData, size_t nLength )
{
	CRC32_t crc = CRC32_ProcessSingleBuffer( pvData, nLength );

	unsigned short lowpart = ( crc & 0xffff );
	unsigned short highpart = ( ( crc >> 16 ) & 0xffff );

	return (unsigned short)( lowpart ^ highpart );
}

#else

// If the CRC version ever is deemed to expensive, here's a quick xor version.
//  It's probably not super robust.
inline unsigned short BufferToShortChecksum( const void *pvData, size_t nSize )
{
	const uint32 *pData = (const uint32 *)pvData;

	unsigned short us = 0;
	while ( nSize >= sizeof( uint32 ) )
	{
		us ^= ( *pData & 0xffff );
		us ^= ( ( *pData >> 16 ) & 0xffff );

		nSize -= sizeof( uint32 );
		pData += sizeof( uint32 );
	}

	const byte *pbData = (const byte *)pData;

	while ( nSize > 0 )
	{
		us ^= *pbData;
		++pbData;
		--nSize;
	}

	return us;
}

#endif

#define MIN_ROUTABLE_TESTING

#if defined( _DEBUG ) || defined( MIN_ROUTABLE_TESTING )
static ConVar net_minroutable( "net_minroutable", "16", FCVAR_DEVELOPMENTONLY, "Forces larger payloads." );
#endif

// XBox live requires appending voice data in the clear after game payload
static bool ShouldSendVoiceInTheClear()
{
	if ( IsX360() )
		return true;
	if ( NET_IsDedicatedForXbox() )
		return true;
	return false;
}

/*
===============
CNetChan::TransmitBits

tries to send an unreliable message to a connection, and handles the
transmition / retransmition of the reliable messages.

A 0 length will still generate a packet and deal with the reliable messages.
================
*/
int CNetChan::SendDatagram(bf_write *datagram)
{
	VPROF( "CNetChan::SendDatagram" );
	CNetMessageBuffer send_buf;

#ifndef NO_VCR
	if ( vcr_verbose.GetInt() && datagram && datagram->GetNumBytesWritten() > 0 )
		VCRGenericValueVerify( "datagram", datagram->GetBasePointer(), datagram->GetNumBytesWritten()-1 );
#endif
	
	// Make sure for the client that the max routable payload size is up to date
	if ( m_Socket == NS_CLIENT )
	{
		if ( net_maxroutable.GetInt() != GetMaxRoutablePayloadSize() )
		{
			SetMaxRoutablePayloadSize( net_maxroutable.GetInt() );
		}
	}

	// first increase out sequence number
	
	// check, if fake client, then fake send also
	if ( remote_address.GetType() == NA_NULL )	
	{
		// this is a demo channel, fake sending all data
		m_fClearTime = 0.0;		// no bandwidth delay
		m_nChokedPackets = 0;	// Reset choke state
		m_StreamReliable.Reset();		// clear current reliable buffer
		m_StreamUnreliable.Reset();		// clear current unrelaible buffer
		m_nOutSequenceNr++;
		return m_nOutSequenceNr-1;
	}
	// If we have "split" users hanging off of us, we need to merge their data in now
	SplitUserCombineForSending();

	// process all new and pending reliable data, return true if reliable data should
	// been send with this packet

	if ( m_StreamReliable.IsOverflowed() )
	{
		ConMsg ("%s:send reliable stream overflow\n" ,remote_address.ToString());
		return 0;
	}
	else if ( m_StreamReliable.GetNumBitsWritten() > 0 )
	{
		CreateFragmentsFromBuffer( &m_StreamReliable, FRAG_NORMAL_STREAM );
		m_StreamReliable.Reset();
	}

	bf_write send( "CNetChan_TransmitBits->send", send_buf, send_buf.GetSize() );

	// Prepare the packet header
	// build packet flags
	unsigned char flags = 0;

	// start writing packet

	send.WriteLong ( m_nOutSequenceNr );
	send.WriteLong ( m_nInSequenceNr );

	bf_write flagsPos = send; // remember flags byte position

	send.WriteByte ( 0 ); // write correct flags value later
	if ( ShouldChecksumPackets() )
	{
		send.WriteShort( 0 );  // write correct checksum later
		Assert( !(send.GetNumBitsWritten() % 8 ) );
	}

	// Note, this only matters on the PC
	int nCheckSumStart = send.GetNumBytesWritten();

	send.WriteByte ( m_nInReliableState );

	if ( m_nChokedPackets > 0 )
	{
		flags |= PACKET_FLAG_CHOKED;
		send.WriteByte ( m_nChokedPackets & 0xFF );	// send number of choked packets
	}

	if ( SendSubChannelData( send ) )
	{
		flags |= PACKET_FLAG_RELIABLE;
	}


	// Is there room for given datagram data. the datagram data 
	// is somewhat more important than the normal unreliable data
	// this is done to allow some kind of snapshot behavior
	// weather all data in datagram is transmitted or none.
	if ( datagram )
	{
		if( datagram->GetNumBitsWritten() < send.GetNumBitsLeft() )
		{
			send.WriteBits( datagram->GetData(), datagram->GetNumBitsWritten() );
		}
		else
		{
			ConDMsg("CNetChan::SendDatagram:  data would overfow, ignoring\n");
		}
	}

	// Is there room for the unreliable payload?
	if ( m_StreamUnreliable.GetNumBitsWritten() < send.GetNumBitsLeft() )
	{
		send.WriteBits(m_StreamUnreliable.GetData(), m_StreamUnreliable.GetNumBitsWritten() );
	}
	else
	{
		ConDMsg("CNetChan::SendDatagram:  Unreliable would overfow, ignoring\n");
	}

	m_StreamUnreliable.Reset();	// clear unreliable data buffer

	// On the PC the voice data is in the main packet
	if ( !ShouldSendVoiceInTheClear() && 
		m_StreamVoice.GetNumBitsWritten() > 0 && m_StreamVoice.GetNumBitsWritten() < send.GetNumBitsLeft() )
	{
		send.WriteBits(m_StreamVoice.GetData(), m_StreamVoice.GetNumBitsWritten() );
		m_StreamVoice.Reset();
	}

	int nMinRoutablePayload = MIN_ROUTABLE_PAYLOAD;

#if defined( _DEBUG ) || defined( MIN_ROUTABLE_TESTING )
	if ( m_Socket == NS_SERVER )
	{
		nMinRoutablePayload = net_minroutable.GetInt();
	}
#endif

	// Deal with packets that are too small for some networks
	while ( send.GetNumBytesWritten() < nMinRoutablePayload )		
	{
		// Go ahead and pad some bits as long as needed
		send.WriteUBitLong( net_NOP, NETMSG_TYPE_BITS );
	}

	// Make sure we have enough bits to read a final net_NOP opcode before compressing 
	int nRemainingBits = send.GetNumBitsWritten() % 8;
	if ( nRemainingBits > 0 &&  nRemainingBits <= (8-NETMSG_TYPE_BITS) )
	{
		send.WriteUBitLong( net_NOP, NETMSG_TYPE_BITS );
	}

	// if ( IsX360() )
	{
		// Now round up to byte boundary
		nRemainingBits = send.GetNumBitsWritten() % 8;
		if ( nRemainingBits > 0 )
		{
			int nPadBits = 8 - nRemainingBits;

			flags |= ENCODE_PAD_BITS( nPadBits );
	
			// Pad with ones
			if ( nPadBits > 0 )
			{
				unsigned int unOnes = GetBitForBitnum( nPadBits ) - 1;
				send.WriteUBitLong( unOnes, nPadBits );
			}
		}
	}


	int nBitsPerPayload = net_blocksize.GetInt() * 8;

	// FIXME:  This isn't actually correct since compression might make the main payload usage a bit smaller
	// On 360, only add voice data if the packet isn't going to be split
	bool bSendVoice = ShouldSendVoiceInTheClear() && ( m_StreamVoice.GetNumBitsWritten() > 0 && m_StreamVoice.GetNumBitsWritten() + send.GetNumBitsWritten() < nBitsPerPayload );
	bool bClearVoice = ( bSendVoice || m_StreamVoice.GetNumBitsWritten() >= nBitsPerPayload );
		
	bool bCompress = false;
	if ( net_compresspackets.GetBool() )
	{
		if ( send.GetNumBytesWritten() >= net_compresspackets_minsize.GetInt() )
		{
			bCompress = true;
		}
	}

	// write correct flags value and the checksum
	flagsPos.WriteByte( flags ); 

	// Compute checksum (must be aligned to a byte boundary!!)
	if ( ShouldChecksumPackets() )
	{
		const void *pvData = send.GetData() + nCheckSumStart;
		Assert( !(send.GetNumBitsWritten() % 8 ) );
		int nCheckSumBytes = send.GetNumBytesWritten() - nCheckSumStart;
		unsigned short usCheckSum = BufferToShortChecksum( pvData, nCheckSumBytes );

		flagsPos.WriteUBitLong( usCheckSum, 16 );
	}

	// Send the datagram
	int	bytesSent = NET_SendPacket ( this, m_Socket, remote_address, send.GetData(), send.GetNumBytesWritten(), bSendVoice ? &m_StreamVoice : 0, bCompress );

	if ( bClearVoice || !ShouldSendVoiceInTheClear() )
	{
		m_StreamVoice.Reset();
	}

	if ( net_showudp.GetInt() && net_showudp.GetInt() != 2 &&
		( !net_showudp_remoteonly.GetBool() || !( remote_address.IsLocalhost() || remote_address.IsLoopback() ) ) )
	{
		int mask = 63;
		char comp[ 64 ] = { 0 };
		if ( net_compresspackets.GetBool() && 
			bytesSent && 
			( bytesSent < send.GetNumBytesWritten() ) )
		{
			Q_snprintf( comp, sizeof( comp ), " compression=%5u [%5.2f %%]", bytesSent, 100.0f * float( bytesSent ) / float( send.GetNumBytesWritten() ) );
		}
	
		char desc[ 128 ];
		uint64 steamID = g_pSteamSocketMgr->GetSteamIDForRemote( remote_address );
		Color clr( 0, 200, 255, 255 );
		if ( steamID != 0ull )
		{
			clr = Color( 255, 255, 100, 255 );
			Q_snprintf( desc, sizeof( desc ), "%12.12s %21.21s s(%llx)", GetName(), remote_address.ToString(), steamID );
		}
		else
		{
			Q_snprintf( desc, sizeof( desc ), "%12.12s %21.21s", GetName(), remote_address.ToString() );
		}

		ConColorMsg ( clr, "UDP -> %s: sz=%5i seq=%5i ack=%5i rel=%1i tm=%8.3f%s\n"
			, desc
			, send.GetNumBytesWritten()
			, ( m_nOutSequenceNr ) & mask
			, m_nInSequenceNr & mask
			, (flags & PACKET_FLAG_RELIABLE) ? 1 : 0
			, (float)net_time
			, comp );
	}

	// update stats

	int nTotalSize = bytesSent + UDP_HEADER_SIZE;

	FlowNewPacket( FLOW_OUTGOING, m_nOutSequenceNr, m_nInSequenceNr, m_nChokedPackets, 0, nTotalSize );

	FlowUpdate( FLOW_OUTGOING, nTotalSize );
	
	if ( m_fClearTime < net_time )
	{
		m_fClearTime = net_time;
	}

	// calculate net_time when channel will be ready for next packet (throttling)
	// TODO:  This doesn't exactly match size sent when packet is a "split" packet (actual bytes sent is higher, etc.)
	double fAddTime = (float)nTotalSize / (float)m_Rate;

	m_fClearTime += fAddTime;

	if ( net_maxcleartime.GetFloat() > 0.0f )
	{
		double m_flLatestClearTime = net_time + net_maxcleartime.GetFloat();
		if ( m_fClearTime > m_flLatestClearTime )
		{
			m_fClearTime = m_flLatestClearTime;
		}
	}
	
	m_nChokedPackets = 0;
	m_nOutSequenceNr++;

	return m_nOutSequenceNr-1; // return send seq nr
}

bool CNetChan::ProcessControlMessage( int cmd, bf_read &buf)
{
	char string[ 1024 ];

	int nStartBit = buf.GetNumBitsRead();

	switch ( cmd )
	{
	default:
		// Bad cmd, fall through
		break;
	case net_NOP:
#if defined( NET_PARANOID_DUMPS )
		g_NetParanoid.AddControlMessage( cmd, nStartBit, "net_NOP", "" );
#endif
		return true;
	case net_Disconnect:
		{
			buf.ReadString( string, sizeof(string) );
#if defined( NET_PARANOID_DUMPS )
			g_NetParanoid.AddControlMessage( cmd, nStartBit, "net_Disconnect", string );
#endif
			m_MessageHandler->ConnectionClosing( string );
		}
		return false;
	case net_File:
		{
			unsigned int transferID = buf.ReadUBitLong( 32 );
			buf.ReadString( string, sizeof(string) );
			bool bIsReplayDemoFile = buf.ReadOneBit() != 0;
			if ( buf.ReadOneBit() != 0 && IsSafeFileToDownload( string ) )
			{
				m_MessageHandler->FileRequested( string, transferID, bIsReplayDemoFile );
			}
			else
			{
				m_MessageHandler->FileDenied( string, transferID, bIsReplayDemoFile );
			}
#if defined( NET_PARANOID_DUMPS )
			g_NetParanoid.AddControlMessage( cmd, nStartBit, "net_File", string );
#endif
		}
		return true;
	}
	
	ConMsg( "CNetChan: received bad control cmd %i from %s.\n", cmd, remote_address.ToString() );
#if defined( NET_PARANOID_DUMPS )
	g_NetParanoid.Dump( this, "bad control cmd" );
#endif
	return false;
}

bool CNetChan::ProcessMessages( bf_read &buf  )
{
	// For split screen support
	m_pActiveChannel = this;
	return _ProcessMessages( buf );
	// Can't safely put code here because delete this could have occurred!!!
}

bool CNetChan::_ProcessMessages( bf_read &buf  )
{
	VPROF( "CNetChan::ProcessMessages" );
#if defined( NET_PARANOID_DUMPS )
	CNetchanParanoidMode *pParanoid = &g_NetParanoid;
#endif
	m_bStopProcessing = false;

	const char * showmsgname = net_showmsg.GetString();
	const char * blockmsgname = net_blockmsg.GetString();

	if ( showmsgname[ 0 ] == '0' )
	{
		showmsgname = NULL;	// dont do strcmp all the time
	}

	if ( blockmsgname[ 0 ] == '0' )
	{
		blockmsgname = NULL;	// dont do strcmp all the time
	}

	if ( net_showpeaks.GetInt() > 0 && net_showpeaks.GetInt() < buf.GetNumBytesLeft() )
	{
		showmsgname = "1";	// show messages for this packet only
	}

	bf_read democopy = buf; // create a copy of reading buffer state for demo recording
	
	int startbit = buf.GetNumBitsRead();
	
	while ( true )
	{
		if ( buf.IsOverflowed() )
		{
#if defined( NET_PARANOID_DUMPS )
			pParanoid->Dump( this, "Buffer overflow in net message" );
#endif
			m_MessageHandler->ConnectionCrashed( "Buffer overflow in net message" );
			return false;
		}	

		// Are we at the end?
		if ( buf.GetNumBitsLeft() < NETMSG_TYPE_BITS )
		{
			break;
		}

		bool bCheckLimits = ( net_chan_limit_in_debug_session.GetBool() || !Plat_IsInDebugSession() ) && !net_chan_limit_disabled.GetBool();
		if ( bCheckLimits )
		{
			int nLimitMsec = net_chan_limit_msec.GetInt();
			uint64 nFrameUsec = ( m_arrRecentFrames.Count() > 0 ) ? m_arrRecentFrames[0]->m_ullCpuUsec : 0;
			if ( m_nCurPacketMessages > 4096 || ( nLimitMsec > 0 && nFrameUsec > (uint64)nLimitMsec * 1000ULL ) )
			{
				Msg( "Messages from %s after processing time exceeded (%d bytes left), aborting connection after %llu usec tick\n",
					remote_address.ToString(), buf.GetNumBytesLeft(), nFrameUsec );
				m_MessageHandler->ConnectionCrashed( "Processing time exceeded" );
				return false;
			}
		}

		unsigned char cmd = buf.ReadUBitLong( NETMSG_TYPE_BITS );

		if ( cmd <= net_LastControlMessage ) 
		{
			m_bProcessingMessages = true;
			bool bret = ProcessControlMessage( cmd, buf );
			m_bProcessingMessages = false;
			if ( !bret )
			{
				// This means we were deleted during the processing of that message.
				if ( m_bShouldDelete )
				{
					delete this;
				}

				return false; // disconnect or error
			}

			continue;
		}

		// see if we have a registered message object for this type
		INetMessage	* netmsg = ((CNetChan *)m_pActiveChannel)->FindMessage( cmd );
		
		if ( netmsg )
		{
			CFastTimer msgTimer;
			msgTimer.Start();

			// let message parse itself from buffe
			const char *msgname = netmsg->GetName();
			
			int startbit = buf.GetNumBitsRead();
#if defined( NET_PARANOID_DUMPS )
			pParanoid->AddMessage( netmsg, startbit );
#endif
			if ( !netmsg->ReadFromBuffer( buf ) )
			{
				ConMsg( "Netchannel: failed reading message %s from %s.\n", msgname, remote_address.ToString() );
				Assert ( 0 );
#if defined( NET_PARANOID_DUMPS )
				pParanoid->Dump( this, "failed reading message" );
#endif
				return false;
			}
#if defined( NET_PARANOID_DUMPS )
			pParanoid->UpdateMessage( netmsg, buf.GetNumBitsRead() );
#endif
			int nMsgBits = buf.GetNumBitsRead() - startbit;
			int nMsgBytes = Bits2Bytes( nMsgBits );
			UpdateMessageStats( netmsg->GetGroup(), nMsgBits );

			bool bSkipBlock = false;
			if ( blockmsgname )
			{
				if ( (*blockmsgname== '1') || !Q_stricmp(blockmsgname, netmsg->GetName() ) )
				{
					ConMsg("Blocking message %s\n", netmsg->ToString() );
					bSkipBlock = true;
				}
			}

			bool bOk = true;
			if ( !bSkipBlock )
			{
				if ( !netmsg->BIncomingMessageForProcessing( net_time, nMsgBytes, netmsg ) )
				{
					if ( BShouldSpewNetChanOverflow() )
					{
						Warning( "Msg from %s: %s rejected by msg bind (%d bytes)\n", remote_address.ToString(), msgname, nMsgBytes );
					}
					bOk = false;
				}
				else
				{
					if ( showmsgname )
					{
						if ( (*showmsgname == '1') || !Q_stricmp(showmsgname, netmsg->GetName() ) )
						{
							ConMsg("Msg from %s: %s\n", remote_address.ToString(), netmsg->ToString() );
						}
					}

					// netmessage calls the Process function that was registered by it's MessageHandler
					m_bProcessingMessages = true;
					bool bRet = netmsg->Process();
					m_bProcessingMessages = false;

					// This means we were deleted during the processing of that message.
					if ( m_bShouldDelete )
					{
						delete this;
						return false;
					}

					// This means our message buffer was freed or invalidated during the processing of that message.
					if ( m_bStopProcessing )
					{
						return false;
					}

					if ( !bRet )
					{
						ConDMsg( "Netchannel: failed processing message %s.\n", msgname );
						Assert ( 0 );
#if defined( NET_PARANOID_DUMPS )
						pParanoid->Dump( this, "failed processing" );
#endif
						bOk = false;
					}
					else if ( IsOverflowed() )
					{
						bOk = false;
					}
				}
			}

			msgTimer.End();
			uint64 nElapsedUsec = msgTimer.GetDuration().GetMicroseconds();
			MessageProcessingStats_t st;
			st.m_ullCpuUsec = nElapsedUsec;
			st.m_nCount = 1;
			st.m_nBytes = nMsgBytes;
			uint64 statsKey = ((uint64)cmd) | (((uint64)netmsg->GetGroup()) << 32);
			m_nCurPacketMessages++;
			m_TotalStats.m_nMessages++;
			m_TotalStats.m_ullCpuUsec += nElapsedUsec;
			m_TotalStats.m_mapPerMessageStats.AccumulateSingleEntry( statsKey, st );
			if ( m_arrRecentFrames.Count() > 0 )
			{
				m_arrRecentFrames[0]->m_nMessages++;
				m_arrRecentFrames[0]->m_ullCpuUsec += nElapsedUsec;
				m_arrRecentFrames[0]->m_mapPerMessageStats.AccumulateSingleEntry( statsKey, st );
			}

			if ( !bOk )
				return false;
		}
		else
		{
			ConMsg( "Netchannel: unknown net message (%i) from %s.\n", cmd, remote_address.ToString() );
			Assert ( 0 );
#if defined( NET_PARANOID_DUMPS )
			pParanoid->Dump( this, "unknown message" );
#endif
			return false;
		}
	}

#if !defined(DEDICATED)
	// all messages could be parsed, write packet to demo file
	if ( m_DemoRecorder && !demoplayer->IsPlayingBack() )
	{
		// only record if any message was paresd
		m_DemoRecorder->RecordMessages( democopy, buf.GetNumBitsRead() - startbit );
	}
#endif

#if defined( NET_PARANOID_DUMPS )

	int level = net_dumptest.GetInt();
	if ( level > 0 )
	{
		if (level == 2 )
		{
			// Crash
#if defined( _X360 )
			XBX_CrashDump( false );
#else
			byte *p = 0;
			*p = 0x1;
#endif
		}
		else
		{
			net_dumptest.SetValue( 0 );
			pParanoid->Dump( this, "requested from console" );
		}
	}
#endif

	return true; // ok fine
}

bool CNetChan::SetActiveChannel( INetChannel *pNewChannel )
{
	m_pActiveChannel = static_cast< CNetChan * >( pNewChannel );
	Assert( m_pActiveChannel );
	return m_pActiveChannel ? true : false;
}

void CNetChan::ProcessPlayback( void )
{
#if !defined(DEDICATED)
	netpacket_t * packet;

	while ( ( packet = demoplayer->ReadPacket() ) != NULL )
	{
		// Update data flow stats
		FlowNewPacket( FLOW_INCOMING, m_nInSequenceNr, m_nOutSequenceNrAck, 0, 0, packet->wiresize );

		last_received = net_time;

		m_MessageHandler->PacketStart( m_nInSequenceNr, m_nOutSequenceNrAck );
		
		if ( ProcessMessages( packet->message ) )
		{
			m_MessageHandler->PacketEnd();
		}
		else
		{
			break;
		}
	}
#endif
}

CNetChan::subChannel_s *CNetChan::GetFreeSubChannel()
{
	for ( int i=0; i<MAX_SUBCHANNELS; i++ )
	{
		if ( m_SubChannels[i].state == SUBCHANNEL_FREE )
			return &m_SubChannels[i];
	}

	return NULL;
}

void CNetChan::CheckWaitingList(int nList)
{
	// go thru waiting lists and mark fragments send with this seqnr packet
	if ( m_WaitingList[nList].Count() == 0 || m_nOutSequenceNrAck <= 0 )
		return; // no data in list

	dataFragments_t *data = m_WaitingList[nList][0]; // get head

	if ( data->ackedFragments == data->numFragments )
	{
		// all fragmenst were send successfully
		if ( net_showfragments.GetBool() )
			ConMsg("Sending complete: %i fragments, %i bytes.\n", data->numFragments, data->bytes );

		RemoveHeadInWaitingList( nList );

		return;
	}
	else if ( data->ackedFragments > data->numFragments )
	{
		//ConMsg("CheckWaitingList: invalid acknowledge fragments %i/%i.\n", data->ackedFragments, data->numFragments );
	}
	// else: still pending fragments
}

bool CNetChan::CheckReceivingList(int nList)
{
	dataFragments_t * data = &m_ReceiveList[nList]; // get list
	
	if ( data->buffer == NULL )
		return true;

	if ( data->ackedFragments < data->numFragments )
		return true;

	if ( data->ackedFragments > data->numFragments )
	{
		ConMsg("Receiving failed: too many fragments %i/%i\n", data->ackedFragments, data->numFragments );
		return false;
	}

	// got all fragments

	if ( net_showfragments.GetBool() )
		ConMsg("Receiving complete: %i fragments, %i bytes\n", data->numFragments, data->bytes );

	if ( data->isCompressed )
	{
		UncompressFragments( data );
	}

	if ( !data->filename[0] )
	{
		bf_read buffer( data->buffer, data->bytes );

		if ( !ProcessMessages( buffer ) ) // parse net message
		{
			return false; // stop reading any further
		}
	}
	else
	{
		if ( !IsValidFileForTransfer( data->filename ) )
		{
			ConMsg( "Refusing invalid file transfer '%s' from %s\n", data->filename, remote_address.ToString() );
			delete [] data->buffer;
			data->buffer = NULL;
			return false;
		}
		// we received a file, write it to disc and notify host
		if ( !g_pFileSystem->FileExists(data->filename) || CL_ShouldRedownloadFile( data->filename ) )
		{
			// mae sure path exists
			COM_CreatePath( data->filename );

			// open new file for write binary
			data->file = g_pFileSystem->Open( data->filename, "wb" );
			
			if ( FILESYSTEM_INVALID_HANDLE != data->file )
			{
				g_pFileSystem->Write( data->buffer, data->bytes, data->file );
				g_pFileSystem->Close( data->file );

				if ( net_showfragments.GetInt() == 2 )
				{
					DevMsg("FileReceived: %s, %i bytes (ID %i)\n", data->filename, data->bytes, data->transferID );
				}

				m_MessageHandler->FileReceived( data->filename, data->transferID );
			}
			else
			{
				ConMsg("Failed to write received file '%s'!\n", data->filename );
			}
		}
		else
		{
			// don't overwrite existing files
			ConMsg("Download file '%s' already exists!\n", data->filename );
		}
	}

	// clear receiveList
	if ( data->buffer )
	{
		delete [] data->buffer; 
		data->buffer = NULL;
	}

	return true;

}

int CNetChan::ProcessPacketHeader( netpacket_t * packet )
{
	// get sequence numbers		
	int sequence	= packet->message.ReadLong();
	int sequence_ack= packet->message.ReadLong();
	int flags		= packet->message.ReadByte();

	if ( ShouldChecksumPackets() )
	{
		unsigned short usCheckSum = (unsigned short)packet->message.ReadUBitLong( 16 );

		// Checksum applies to rest of packet
		Assert( !( packet->message.GetNumBitsRead() % 8 ) );
		int nOffset = packet->message.GetNumBitsRead() >> 3;
		int nCheckSumBytes = packet->message.TotalBytesAvailable() - nOffset;
	
		const void *pvData = packet->message.GetBasePointer() + nOffset;
		unsigned short usDataCheckSum = BufferToShortChecksum( pvData, nCheckSumBytes );
	
		if ( usDataCheckSum != usCheckSum )
		{
			ConMsg ("%s:corrupted packet %i at %i\n"
				, remote_address.ToString ()
				, sequence
				, m_nInSequenceNr);
			return -1;
		}
	}

	int relState	= packet->message.ReadByte();	// reliable state of 8 subchannels
	int nChoked		= 0;	// read later if choked flag is set
	int i,j;

	if ( flags & PACKET_FLAG_CHOKED )
		nChoked = packet->message.ReadByte(); 

	// discard stale or duplicated packets
	if (sequence <= m_nInSequenceNr )
	{
		if ( net_showdrop.GetInt() )
		{
			if ( sequence == m_nInSequenceNr )
			{
				ConMsg ("%s:duplicate packet %i at %i\n"
					, remote_address.ToString ()
					, sequence
					, m_nInSequenceNr);
			}
			else
			{
				ConMsg ("%s:out of order packet %i at %i\n"
					, remote_address.ToString ()
					, sequence
					, m_nInSequenceNr);
			}
		}
		
		return -1;
	}

//
// dropped packets don't keep the message from being used
//
	m_PacketDrop = sequence - (m_nInSequenceNr + nChoked + 1);

	if ( m_PacketDrop > 0 )
	{
		if ( net_showdrop.GetInt() )
		{
			ConMsg ("%s:Dropped %i packets at %i\n"
			,remote_address.ToString(), m_PacketDrop, sequence );
		}
	}

	for ( i = 0; i<MAX_SUBCHANNELS; i++ )
	{
		int bitmask = (1<<i);

		// data of channel i has been acknowledged
		subChannel_s * subchan = &m_SubChannels[i];

		Assert( subchan->index == i);

		if ( (m_nOutReliableState & bitmask) == (relState & bitmask) )
		{
			if ( subchan->state == SUBCHANNEL_DIRTY )
			{
				// subchannel was marked dirty during changelevel, waiting list is already cleared
				subchan->Free();
			}
			else if ( subchan->sendSeqNr > sequence_ack )
			{
				ConMsg ("%s:reliable state invalid (%i).\n"	,remote_address.ToString(), i );
				Assert( 0 );
				return -1;
			}
			else if ( subchan->state == SUBCHANNEL_WAITING )
			{
				for ( j=0; j<MAX_STREAMS; j++ )
				{
					if ( subchan->numFragments[j] == 0 )
						continue;

					Assert( m_WaitingList[j].Count() > 0 );
					
					dataFragments_t * data = m_WaitingList[j][0];

					// tell waiting list, that we received the acknowledge
					data->ackedFragments += subchan->numFragments[j]; 
					data->pendingFragments -= subchan->numFragments[j];
				}

				subchan->Free(); // mark subchannel as free again
			}
		}
		else // subchannel doesn't match
		{
			if ( subchan->sendSeqNr <= sequence_ack )
			{
				Assert( subchan->state != SUBCHANNEL_FREE );

				if ( subchan->state == SUBCHANNEL_WAITING )
				{
					if ( net_showfragments.GetBool() )
					{	
						ConMsg("Resending subchan %i: start %i, num %i\n", subchan->index, subchan->startFraggment[0], subchan->numFragments[0] );
					}

					subchan->state = SUBCHANNEL_TOSEND; // schedule for resend
				}
				else if ( subchan->state == SUBCHANNEL_DIRTY )
				{
					// remote host lost dirty channel data, flip bit back
					int bit = 1<<subchan->index; // flip bit back since data was send yet
			
					FLIPBIT(m_nOutReliableState, bit);

					subchan->Free(); 
				}
			}
		}
	}

	m_nInSequenceNr = sequence;
	m_nOutSequenceNrAck = sequence_ack;
	ETWReadPacket( packet->from.ToString(), packet->wiresize, m_nInSequenceNr, m_nOutSequenceNr );

// Update waiting list status
	
	for( i=0; i<MAX_STREAMS;i++)
		CheckWaitingList( i ); 

// Update data flow stats (use wiresize (compressed))
	FlowNewPacket( FLOW_INCOMING, m_nInSequenceNr, m_nOutSequenceNrAck, nChoked, m_PacketDrop, packet->wiresize + UDP_HEADER_SIZE );

	return flags;
}

/*
=================
CNetChan::ProcessPacket

called when a new packet has arrived for this netchannel
sequence numbers are extracted, fragments/file streams stripped 
and then the netmessages processed
=================
*/
void CNetChan::ProcessPacket( netpacket_t * packet, bool bHasHeader )
{
	VPROF( "CNetChan::ProcessPacket" );

	Assert( packet );

	bf_read &msg = packet->message;	// handy shortcut

	msg.Seek( 0 );

	if ( remote_address.IsValid() && !packet->from.CompareAdr ( remote_address ) )
	{
		return;
	}
#if defined( NET_PARANOID_DUMPS )
	g_NetParanoid.StartPacket( msg );
#endif
	// Update data flow stats
	int nPacketBytes = packet->wiresize + UDP_HEADER_SIZE;
	FlowUpdate( FLOW_INCOMING, nPacketBytes );

	if ( m_arrRecentFrames.Count() == 0 )
	{
		BeginSocketProcessingFrame();
	}
	m_nCurPacketMessages = 0;
	m_arrRecentFrames[0]->m_nPackets++;
	m_arrRecentFrames[0]->m_nBytes += nPacketBytes;
	m_TotalStats.m_nPackets++;
	m_TotalStats.m_nBytes += nPacketBytes;

	bool bCheckLimits = ( net_chan_limit_in_debug_session.GetBool() || !Plat_IsInDebugSession() ) && !net_chan_limit_disabled.GetBool();
	if ( bCheckLimits )
	{
		int nLimitMsec = net_chan_limit_msec.GetInt();
		if ( m_nCurPacketMessages > 4096 || ( nLimitMsec > 0 && m_arrRecentFrames[0]->m_ullCpuUsec > (uint64)nLimitMsec * 1000ULL ) )
		{
			Msg( "Packet from %s after processing time exceeded (%d bytes pkt), aborting connection after %llu usec tick\n",
				remote_address.ToString(), nPacketBytes, m_arrRecentFrames[0]->m_ullCpuUsec );
			m_MessageHandler->ConnectionCrashed( "Processing time exceeded" );
			return;
		}
	}

	int flags = 0;

	if ( bHasHeader	)
	{
		flags = ProcessPacketHeader( packet );
	}

	if ( flags == -1 )
		return; // invalid header/packet
#if defined( NET_PARANOID_DUMPS )
	g_NetParanoid.NoteHeaderSize( msg, flags );
#endif
	if ( net_showudp.GetInt() && net_showudp.GetInt() != 3 &&
		( !net_showudp_remoteonly.GetBool() || !( remote_address.IsLocalhost() || remote_address.IsLoopback() ) ) )
	{
		char desc[ 128 ];
		uint64 steamID = g_pSteamSocketMgr->GetSteamIDForRemote( remote_address );
		Color clr( 0, 200, 255, 255 );
		if ( steamID != 0ull )
		{
			clr = Color( 255, 255, 100, 255 );
			Q_snprintf( desc, sizeof( desc ), "%12.12s %21.21s s(%llx)", GetName(), remote_address.ToString(), steamID );
		}
		else
		{
			Q_snprintf( desc, sizeof( desc ), "%12.12s %21.21s", GetName(), remote_address.ToString() );
		}
		ConColorMsg( clr, "UDP <- %s: sz=%5i seq=%5i ack=%5i rel=%1i tm=%8.3f wire=%i\n"
			, desc
			, packet->size
			, m_nInSequenceNr & 63
			, m_nOutSequenceNrAck & 63 
			, flags & PACKET_FLAG_RELIABLE ? 1 : 0
			, net_time
			, packet->wiresize );
	}
	
	last_received = net_time;

// tell message handler that a new packet has arrived
	m_MessageHandler->PacketStart( m_nInSequenceNr, m_nOutSequenceNrAck );

	if ( flags & PACKET_FLAG_RELIABLE )
	{
		int i, bit = 1<<msg.ReadUBitLong( 3 );

		for ( i=0; i<MAX_STREAMS; i++ )
		{
			if ( msg.ReadOneBit() != 0 )
			{
				if ( !ReadSubChannelData( msg, i ) )
					return; // error while reading fragments, drop whole packet
			}
		}

		// flip subChannel bit to signal successfull receiving
		FLIPBIT(m_nInReliableState, bit);
		
		for ( i=0; i<MAX_STREAMS; i++ )
		{
			if ( !CheckReceivingList( i ) )
				return; // error while processing 
		}
	}

// Is there anything left to process?
	if ( msg.GetNumBitsLeft() > 0 )
	{
		// parse and handle all messeges 
		if ( !ProcessMessages( msg ) )
		{
			return;	// disconnect or error
		}
	}
	
// tell message handler that packet is completely parsed
	m_MessageHandler->PacketEnd();

#if !defined(DEDICATED)
// tell demo system that packet is completely parsed
	if ( m_DemoRecorder && !demoplayer->IsPlayingBack() )
	{
		m_DemoRecorder->RecordPacket();
	}
#endif
}

int CNetChan::GetNumBitsWritten( bool bReliable )
{
	bf_write *pStream = &m_StreamUnreliable;
	if ( bReliable )
	{
		pStream = &m_StreamReliable;
	}
	return pStream->GetNumBitsWritten();
}

bool CNetChan::SendNetMsg( INetMessage &msg, bool bForceReliable, bool bVoice )
{
	if ( remote_address.GetType() == NA_NULL )
		return true;

	bf_write *pStream = &m_StreamUnreliable;
	
	if ( msg.IsReliable() || bForceReliable )
	{
		pStream = &m_StreamReliable;
	}

	if ( bVoice )
	{
		pStream = &m_StreamVoice;
	}

	if ( vcr_verbose.GetInt() )
	{
		bool bRet = false;
#ifndef NO_VCR
		int nOldBytes = pStream->GetNumBytesWritten();
		bRet = msg.WriteToBuffer( *pStream );
		int nNewBytes = pStream->GetNumBytesWritten();

		if ( nNewBytes > nOldBytes )
		{
			VCRGenericValueVerify( "NetMsg", &pStream->GetBasePointer()[nOldBytes], nNewBytes-nOldBytes-1 );
		}
#endif
		return bRet;
	}
	else
	{
		return msg.WriteToBuffer( *pStream );
	}
}

INetMessage *CNetChan::FindMessage(int type)
{
	int numtypes = m_NetMessages.Count();

	for (int i=0; i<numtypes; i++ )
	{
		if ( m_NetMessages[i]->GetType() == type )
			return m_NetMessages[i];
	}

	return NULL;
}

bool CNetChan::RegisterMessage(INetMessage *msg)
{
	Assert( msg );

	if ( FindMessage( msg->GetType() ) )
	{
		return false;
	}

	m_NetMessages.AddToTail( msg );
	msg->SetNetChannel( this );

	return true;
}

bool CNetChan::SendData( bf_write &msg, bool bReliable )
{
	// Always queue any pending reliable data ahead of the fragmentation buffer

	if ( remote_address.GetType() == NA_NULL )
		return true;

	if ( msg.GetNumBitsWritten() <= 0 )
		return true;

	if ( msg.IsOverflowed() && !bReliable )
		return true;

	bf_write * buf = bReliable ? &m_StreamReliable : &m_StreamUnreliable;


	if ( msg.GetNumBitsWritten() > buf->GetNumBitsLeft() )
	{
		if (  bReliable )
		{
			ConMsg( "ERROR! SendData reliabe data too big (%i)", msg.GetNumBytesWritten() );
		}

		return false;
	}

	return buf->WriteBits( msg.GetData(), msg.GetNumBitsWritten() );
}

bool CNetChan::SendReliableViaStream( dataFragments_t *data)
{
	// Always queue any pending reliable data ahead of the fragmentation buffer

	char		ALIGN4 headerBuf[32] ALIGN4_POST;
	bf_write	header( "outDataHeader", headerBuf, sizeof(headerBuf) );

	
	data->transferID = m_nOutSequenceNr; // used for acknowledging
	data->pendingFragments = data->numFragments; // send, but not ACKed yet

	header.WriteByte( STREAM_CMD_DATA );
	header.WriteWord( data->bytes );			// bytes
	header.WriteLong( data->transferID );	

	if ( net_showtcp.GetInt() )
	{
		ConMsg ("TCP -> %s: sz=%i seq=%i\n", remote_address.ToString(), data->bytes, m_nOutSequenceNr );
	}
	
	NET_SendStream( m_StreamSocket, (char*)header.GetData(), header.GetNumBytesWritten(), 0	);

	return NET_SendStream( m_StreamSocket, data->buffer, data->bytes, 0 ) != -1;
}

bool CNetChan::SendReliableAcknowledge(int seqnr)
{
	// Always queue any pending reliable data ahead of the fragmentation buffer

	char		ALIGN4 headerBuf[32] ALIGN4_POST;
	bf_write	header( "outAcknHeader", headerBuf, sizeof(headerBuf) );

	header.WriteByte( STREAM_CMD_ACKN );
	header.WriteLong( seqnr );	// used for acknowledging

	if ( net_showtcp.GetInt() )
	{
		ConMsg ("TCP -> %s: ACKN seq=%i\n", remote_address.ToString(), seqnr );
	}

	return NET_SendStream( m_StreamSocket, (char*)header.GetData(), header.GetNumBytesWritten(), 0 ) > 0;
}

bool CNetChan::ProcessStream( void )
{
	char		cmd;
	ALIGN4 char	headerBuf[512] ALIGN4_POST;
	
	if ( !m_StreamSocket )
		return true;

	if ( m_SteamType == STREAM_CMD_NONE )
	{
		// read command byte
		int ret = NET_ReceiveStream( m_StreamSocket, &cmd, 1, 0 );

		if ( ret == 0)
		{
			// nothing received, but ok
			return true;
		}
		else if ( ret == -1 )
		{
			// something failed with the TCP connection
			return false;
		}
		
		ResetStreaming();	// clear all state values

		m_SteamType = cmd;

	}

	bf_read		header( "inDataHeader", headerBuf, sizeof(headerBuf) );

	// now check command type

	if ( m_SteamType==STREAM_CMD_AUTH )
	{
		// server accpeted connection, send challenge nr
		m_StreamActive = true;
		
		ResetStreaming();

		return SendReliableAcknowledge( m_ChallengeNr );
	}

	if ( (m_SteamType==STREAM_CMD_DATA) && (m_StreamLength==0) )
	{
		int ret = NET_ReceiveStream( m_StreamSocket, (char*)&headerBuf, 6, 0 ) ;
		
		if ( ret == 0)
		{
			// nothing received, but ok
			return true;
		}
		else if ( ret == -1 )
		{
			// something failed with the TCP connection
			return false;
		}

		m_StreamLength = header.ReadWord();
		m_StreamSeqNr = header.ReadLong();

		if ( m_StreamLength	> NET_MAX_PAYLOAD )
		{
			ConMsg( "ERROR! Stream indata too big (%i)", m_StreamLength );
			return false;
		}
	}

	if ( (m_SteamType==STREAM_CMD_FILE) && (m_SteamFile[0]==0) )
	{
		Assert ( 0 );
		return false;
	}

	if ( (m_SteamType==STREAM_CMD_ACKN) && (m_StreamSeqNr==0) )
	{
		int ret = NET_ReceiveStream( m_StreamSocket, (char*)&headerBuf, 4, 0 );
		
		if ( ret == 0)
		{
			// nothing received, but ok
			return true;
		}
		else if ( ret == -1 )
		{
			// something failed with the TCP connection
			return false;
		}

		m_StreamSeqNr = header.ReadLong();

		dataFragments_t * data = m_WaitingList[FRAG_NORMAL_STREAM][0]; 

		if ( data->transferID == (unsigned)m_StreamSeqNr )
		{
			if ( net_showtcp.GetInt() )
			{
				ConMsg ("TCP <- %s: ACKN seq=%i\n", remote_address.ToString(), m_StreamSeqNr );
			}

			Assert( data->pendingFragments == data->numFragments );

			RemoveHeadInWaitingList( FRAG_NORMAL_STREAM );
		}
		else
		{
			ConMsg ("TCP <- %s: invalid ACKN streamlen %d seqnr %i\n", remote_address.ToString(), m_StreamLength, m_StreamSeqNr );
		}

		ResetStreaming();
		return true;
	}
	

	if ( m_StreamReceived < m_StreamLength )
	{
		// read in 4kB chuncks
		int bytesLeft = ( m_StreamLength - m_StreamReceived );	

		int bytesRecv = NET_ReceiveStream( m_StreamSocket, (char*)m_StreamData.Base() + m_StreamReceived, bytesLeft, 0 );
		
		if ( bytesRecv == 0 )
		{
			return true;
		}
		else if ( bytesRecv == -1 )
		{
			return false;
		}

		m_StreamReceived+= bytesRecv;

		if ( m_StreamReceived > m_StreamLength )
		{
			ConMsg( "ERROR! Stream indata oversize." );
			return false;
		}

		if ( m_StreamReceived == m_StreamLength	)
		{
			int ackseqnr =m_StreamSeqNr;

			bf_read buffer( m_StreamData.Base(), m_StreamLength );

			ProcessMessages( buffer );

			// reset stream state
			ResetStreaming();

			return SendReliableAcknowledge( ackseqnr );	// tell sender that we have it
		}
	}

	return true;
}

int CNetChan::GetDataRate() const
{
	return m_Rate;
}

bool CNetChan::HasPendingReliableData( void )
{
	return (m_StreamReliable.GetNumBitsWritten() > 0) || 
		   (m_WaitingList[FRAG_NORMAL_STREAM].Count() > 0) ||
		   (m_WaitingList[FRAG_FILE_STREAM].Count() > 0);
}

float CNetChan::GetTimeConnected() const
{
	float t = net_time - connect_time;
	return (t>0.0f) ? t : 0.0f ;
}

const netadr_t & CNetChan::GetRemoteAddress() const
{
	return remote_address;
}

INetChannelHandler * CNetChan::GetMsgHandler( void ) const
{
	return  m_MessageHandler;
}

bool CNetChan::IsTimedOut() const
{
	if ( m_Timeout == -1.0f )
		return false;
	else
		return (last_received + m_Timeout) < net_time;
}

bool CNetChan::IsTimingOut() const
{
	if ( m_Timeout == -1.0f )
		return false;
	else
		return (last_received + CONNECTION_PROBLEM_TIME) < net_time;
}

float CNetChan::GetTimeoutSeconds() const
{
	return m_Timeout;
}

float CNetChan::GetTimeSinceLastReceived() const
{
	float t = net_time - last_received;
	return (t>0.0f) ? t : 0.0f ;
}

bool CNetChan::IsOverflowed() const
{
	return m_StreamReliable.IsOverflowed();
}

void CNetChan::Reset()
{
	// FlowReset();
	m_StreamUnreliable.Reset();  // clear any pending unreliable data messages
	m_StreamReliable.Reset();	 // clear any pending reliable data messages
	m_fClearTime = 0.0;			 // ready to send
	m_nChokedPackets = 0;

	m_nSplitPacketSequence = 1;
}

int CNetChan::GetSocket() const
{
	return m_Socket;
}

float CNetChan::GetAvgData( int flow ) const
{
	return m_DataFlow[flow].avgbytespersec;
}

float CNetChan::GetAvgPackets( int flow ) const
{
	return m_DataFlow[flow].avgpacketspersec;
}

//-----------------------------------------------------------------------------
// Purpose: 
// Input  : *chan - 
//-----------------------------------------------------------------------------
int CNetChan::GetTotalData(int flow ) const
{
	return m_DataFlow[flow].totalbytes;
}

int	CNetChan::GetTotalPackets( int flow ) const
{
	return m_DataFlow[flow].totalpackets;
}

int	CNetChan::GetSequenceNr( int flow ) const
{
	if ( flow == FLOW_OUTGOING )
	{
		return m_nOutSequenceNr;
	}
	else if ( flow == FLOW_INCOMING )
	{
		return m_nInSequenceNr;
	}
	
	return 0;
}

int	CNetChan::GetBufferSize( void ) const
{
	return NET_FRAMES_BACKUP;
}

bool CNetChan::IsValidPacket( int flow, int frame_number ) const 
{
	return m_DataFlow[flow].frames[ frame_number & NET_FRAMES_MASK ].valid;
}

float CNetChan::GetPacketTime( int flow, int frame_number ) const
{
	return m_DataFlow[flow].frames[ frame_number & NET_FRAMES_MASK ].time;
}

void CNetChan::GetPacketResponseLatency( int flow, int frame_number, int *pnLatencyMsecs, int *pnChoke ) const
{
	const netframe_t &nf = m_DataFlow[flow].frames[ frame_number & NET_FRAMES_MASK ];
	if ( pnLatencyMsecs )
	{
		if ( nf.dropped )
		{
			*pnLatencyMsecs = 9999;
		}
		else 
		{
			*pnLatencyMsecs = (int)( 1000.0f * nf.avg_latency );
		}
	}
	if ( pnChoke )
	{
		*pnChoke = nf.choked;
	}
}

void CNetChan::GetRemoteFramerate( float *pflFrameTime, float *pflRemoteFrameTimeStdDeviation ) const
{
	if ( pflFrameTime )
	{
		*pflFrameTime = m_flRemoteFrameTime;
	}
	if ( pflRemoteFrameTimeStdDeviation )
	{
		*pflRemoteFrameTimeStdDeviation = m_flRemoteFrameTimeStdDeviation;
	}
}


float CNetChan::GetLatency( int flow ) const
{
	return m_DataFlow[flow].latency;
}

float CNetChan::GetAvgChoke( int flow ) const
{
	return m_DataFlow[flow].avgchoke;
}

float CNetChan::GetAvgLatency( int flow ) const
{
	return m_DataFlow[flow].avglatency;	
}

float CNetChan::GetAvgLoss( int flow ) const
{
	return m_DataFlow[flow].avgloss;
}

float CNetChan::GetTime( void ) const
{
	return net_time;
}

bool CNetChan::GetStreamProgress( int flow, int *received, int *total ) const
{
	(*total) = 0;
	(*received) = 0;
	
	if ( flow == FLOW_INCOMING )
	{
		for ( int i = 0; i<MAX_STREAMS; i++ )
		{
			if ( m_ReceiveList[i].buffer != NULL )
			{
				(*total) += m_ReceiveList[i].numFragments * FRAGMENT_SIZE;
				(*received) += m_ReceiveList[i].ackedFragments * FRAGMENT_SIZE;
			}
		}

		return ((*total)>0);
	}

	if ( flow == FLOW_OUTGOING )
	{
		for ( int i = 0; i<MAX_STREAMS; i++ )
		{
			if ( m_WaitingList[i].Count() > 0 )
			{
				(*total) += m_WaitingList[i][0]->numFragments * FRAGMENT_SIZE;
				(*received) += m_WaitingList[i][0]->ackedFragments * FRAGMENT_SIZE;
			}
		}

		return ((*total)>0);
	}
	
	return false; // TODO TCP progress
}

float CNetChan::GetCommandInterpolationAmount( int flow, int frame_number ) const
{
	return m_DataFlow[ flow ].frames[ frame_number & NET_FRAMES_MASK ].m_flInterpolationAmount;
}

int	CNetChan::GetPacketBytes( int flow, int frame_number, int group ) const
{
	if ( group >= INetChannelInfo::TOTAL )
	{
		return m_DataFlow[flow].frames[ frame_number & NET_FRAMES_MASK ].size;
	}
	else
	{
		return Bits2Bytes( m_DataFlow[flow].frames[ frame_number & NET_FRAMES_MASK ].msggroups[group] );
	}
}

void CNetChan::UpdateMessageStats( int msggroup, int bits)
{
	netflow_t * pflow = &m_DataFlow[ FLOW_INCOMING ];
	netframe_t *pframe = pflow->currentframe;

	Assert( (msggroup >= INetChannelInfo::GENERIC) && (msggroup < INetChannelInfo::TOTAL) );

	m_MsgStats[msggroup] += bits;

	if ( pframe )
		pframe->msggroups[msggroup] +=bits;
		
}

void CNetChan::IncrementQueuedPackets()
{
	++m_nQueuedPackets;
}

void CNetChan::DecrementQueuedPackets()
{
	--m_nQueuedPackets;
	Assert( m_nQueuedPackets >= 0 );
	if ( m_nQueuedPackets < 0 )
		m_nQueuedPackets = 0;
}

bool CNetChan::HasQueuedPackets() const
{
	if ( g_pQueuedPackedSender->HasQueuedPackets( this ) )
	{
		return true;
	}

	return m_nQueuedPackets > 0;
}

void CNetChan::SetInterpolationAmount( float flInterpolationAmount )
{
	m_flInterpolationAmount = flInterpolationAmount;
}

void CNetChan::SetRemoteFramerate( float flFrameTime, float flFrameTimeStdDeviation )
{
	m_flRemoteFrameTime = flFrameTime;
	m_flRemoteFrameTimeStdDeviation = flFrameTimeStdDeviation;
}

// Max # of payload bytes before we must split/fragment the packet
void CNetChan::SetMaxRoutablePayloadSize( int nSplitSize )
{
	if ( m_nMaxRoutablePayloadSize != nSplitSize )
	{
		DevMsg( "Setting max routable payload size from %d to %d for %s\n",
			m_nMaxRoutablePayloadSize, nSplitSize, GetName() );
	}
	m_nMaxRoutablePayloadSize = nSplitSize;
}

int CNetChan::GetMaxRoutablePayloadSize()
{
	return m_nMaxRoutablePayloadSize;
}

int CNetChan::IncrementSplitPacketSequence()
{
	return ++m_nSplitPacketSequence;
}

bool CNetChan::IsValidFileTransferExtension( const char *pFilename )
{
	const char *extension = strrchr( pFilename, '.' );
	if ( !extension )
		return false;
	
	int baseLen = strlen( extension );
	if ( baseLen > 4 || baseLen < 3 )
		return false;

	if ( !Q_strcasecmp( extension, ".cfg" ) )
		return false;

	if ( !Q_strcasecmp( extension, ".lst" ) )
		return false;

	if ( !Q_strcasecmp( extension, ".exe" ) )
		return false;

	if ( !Q_strcasecmp( extension, ".vbs" ) )
		return false;

	if ( !Q_strcasecmp( extension, ".com" ) )
		return false;

	if ( !Q_strcasecmp( extension, ".bat" ) )
		return false;

	if ( !Q_strcasecmp( extension, ".dll" ) )
		return false;

	if ( !Q_strcasecmp( extension, ".ini" ) )
		return false;

	if ( !Q_strcasecmp( extension, ".log" ) )
		return false;

	if ( !Q_strcasecmp( extension, ".lua" ) )
		return false;

	if ( !Q_strcasecmp( extension, ".vdf" ) )
		return false;

	return true;
}



void CNetChan::AttachSplitPlayer( int nSplitPlayerSlot, INetChannel *pChannel )
{
	SplitPlayer_t search;
	search.m_nSlot = nSplitPlayerSlot;
	search.m_pChannel = pChannel;
	int idx = m_SplitPlayers.Find( search );
	if ( idx == m_SplitPlayers.InvalidIndex() )
	{
		m_SplitPlayers.Insert( search );
	}
}

void CNetChan::DetachSplitPlayer( int nSplitPlayerSlot )
{
	SplitPlayer_t search;
	search.m_nSlot = nSplitPlayerSlot;
	int idx = m_SplitPlayers.Find( search );
	if ( idx != m_SplitPlayers.InvalidIndex() )
	{
		m_SplitPlayers.RemoveAt( idx );
	}
}

void CNetChan::ChangeSplitUser( bf_write &out, int slot )
{
	// Msg( "Changing to slot %d on %s\n", slot, GetName() );

	NET_SplitScreenUser msg( slot );
	msg.WriteToBuffer( out );
}

void CNetChan::MaybeAppendBuffer( EBufType eBufType, bf_write &out, SplitPlayer_t &sp, bf_write &src, int *pnCurrentSlot )
{
	if ( src.GetNumBitsWritten() <= 0 )
		return;

	if ( sp.m_nSlot != *pnCurrentSlot )
	{
		*pnCurrentSlot = sp.m_nSlot;
		ChangeSplitUser( out, sp.m_nSlot );
	}

	out.WriteBits( src.GetData(), src.GetNumBitsWritten() );

	//Msg( "Wrote %d [%.3f] bits to buffer %s\n",
	//	src.GetNumBitsWritten(), (float)src.GetNumBitsWritten() / 8.0f, GetBufferDebugName( eBufType ) );

	src.Reset();
}

bf_write &CNetChan::GetBuffer( EBufType eBufType )
{
	switch ( eBufType )
	{
	default:
		break;
	case BUF_RELIABLE:
		return m_StreamReliable;
	case BUF_UNRELIABLE:
		return m_StreamUnreliable;
	case BUF_VOICE:
		return m_StreamVoice;
	}

	Assert( 0 );
	return m_StreamReliable;
}

char const *CNetChan::GetBufferDebugName( EBufType eBufType )
{
	switch ( eBufType )
	{
	default:
		break;
	case BUF_RELIABLE:
		return "m_StreamReliable";
	case BUF_UNRELIABLE:
		return "m_StreamUnreliable";
	case BUF_VOICE:
		return "m_StreamVoice";
	}

	Assert( 0 );
	return "???";
}

void CNetChan::MergeSplitUserBuffers( EBufType eBufType, bf_write &outbuf )
{
	int nCurrentSlot = 0;

	for ( int user = m_SplitPlayers.FirstInorder(); user != m_SplitPlayers.InvalidIndex(); user = m_SplitPlayers.NextInorder( user ) )
	{
		SplitPlayer_t &sp = m_SplitPlayers[ user ];
		CNetChan *chan = static_cast< CNetChan * >( sp.m_pChannel );
		if ( !chan )
			continue;

		bf_write &src = chan->GetBuffer( eBufType );
		// This might change the user
		MaybeAppendBuffer( eBufType, outbuf, sp, src, &nCurrentSlot );
	}

	if ( nCurrentSlot != 0 )
	{
		ChangeSplitUser( outbuf, 0 );
	}
}

void CNetChan::SplitUserCombineForSending()
{
	// Nothing to do?
	if ( m_SplitPlayers.Count() == 0 )
		return;

	MergeSplitUserBuffers( BUF_RELIABLE, m_StreamReliable );
	// FIXME:  datagram payload?
	MergeSplitUserBuffers( BUF_UNRELIABLE, m_StreamUnreliable );
	MergeSplitUserBuffers( BUF_VOICE, m_StreamVoice );
}

bool CNetChan::IsRemoteDisconnected() const
{
	// See if we think remote side is using Steam sockets
	if ( remote_address.IsValid() &&  // was connected
		 remote_address.GetPort() == (unsigned short)ISteamSocketMgr::STEAM_CNX_PORT && // was using the "steam" pseudo port #
		 g_pSteamSocketMgr->GetSteamIDForRemote( remote_address ) == 0ull ) // no longer have an association for the remote side by steamid (socket died)
	{
		return true;
	}

	// Regular case never signals this way.
	return false;
}
