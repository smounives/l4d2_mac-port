//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================//

#include "interface.h"
#include "milesbase.h"
#include "vaudio/ivaudio.h"
#include "dbg.h"

#if defined(OSX)
#include <AudioToolbox/AudioToolbox.h>
#include <vector>
#include <deque>
#include <string.h>
#endif

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

#if defined(OSX)

class CCoreAudioMP3 : public IAudioStream
{
public:
	CCoreAudioMP3();
	virtual ~CCoreAudioMP3();

	bool Init( IAudioStreamEvent *pHandler );

	// IAudioStream functions
	virtual int				Decode( void *pBuffer, unsigned int bufferSize );
	virtual int				GetOutputBits();
	virtual int				GetOutputRate();
	virtual int				GetOutputChannels();
	virtual unsigned int	GetPosition();
	virtual void			SetPosition( unsigned int position );

private:
	struct MP3Packet
	{
		std::vector<uint8_t> data;
		UInt32 variableFrames;
	};

	void Shutdown();
	bool OpenStreamAt( unsigned int offset );
	bool PumpStream();
	void ApplyMagicCookie();

	static void OnPropertyListener(
		void *inClientData,
		AudioFileStreamID inAudioFileStream,
		AudioFileStreamPropertyID inPropertyID,
		UInt32 *ioFlags );

	static void OnPackets(
		void *inClientData,
		UInt32 inNumberBytes,
		UInt32 inNumberPackets,
		const void *inInputData,
		AudioStreamPacketDescription *inPacketDescriptions );

	static OSStatus ConverterInputDataProc(
		AudioConverterRef inAudioConverter,
		UInt32 *ioNumberDataPackets,
		AudioBufferList *ioData,
		AudioStreamPacketDescription **outDataPacketDescription,
		void *inUserData );

	IAudioStreamEvent			*m_pEventHandler;
	AudioFileStreamID			m_streamID;
	AudioConverterRef			m_converter;
	AudioStreamBasicDescription	m_srcFormat;
	AudioStreamBasicDescription	m_dstFormat;
	bool						m_bHasSrcFormat;
	bool						m_bReadyToProducePackets;
	bool						m_bEOF;
	bool						m_bDiscontinuity;
	bool						m_bNeedSeek;
	unsigned int				m_nNextReadOffset;
	unsigned int				m_nPosition;
	std::deque<MP3Packet>		m_packetQueue;
	MP3Packet					m_currentPacket;
	AudioStreamPacketDescription m_currentPacketDesc;
};

CCoreAudioMP3::CCoreAudioMP3()
	: m_pEventHandler( NULL )
	, m_streamID( NULL )
	, m_converter( NULL )
	, m_bHasSrcFormat( false )
	, m_bReadyToProducePackets( false )
	, m_bEOF( false )
	, m_bDiscontinuity( false )
	, m_bNeedSeek( false )
	, m_nNextReadOffset( 0 )
	, m_nPosition( 0 )
{
	memset( &m_srcFormat, 0, sizeof(m_srcFormat) );
	memset( &m_dstFormat, 0, sizeof(m_dstFormat) );
	memset( &m_currentPacketDesc, 0, sizeof(m_currentPacketDesc) );
}

CCoreAudioMP3::~CCoreAudioMP3()
{
	Shutdown();
}

void CCoreAudioMP3::Shutdown()
{
	if ( m_converter )
	{
		AudioConverterDispose( m_converter );
		m_converter = NULL;
	}
	if ( m_streamID )
	{
		AudioFileStreamClose( m_streamID );
		m_streamID = NULL;
	}
	m_packetQueue.clear();
	m_currentPacket.data.clear();
	m_bHasSrcFormat = false;
	m_bReadyToProducePackets = false;
}

void CCoreAudioMP3::OnPropertyListener(
	void *inClientData,
	AudioFileStreamID inAudioFileStream,
	AudioFileStreamPropertyID inPropertyID,
	UInt32 *ioFlags )
{
	CCoreAudioMP3 *pSelf = static_cast<CCoreAudioMP3 *>(inClientData);
	if ( !pSelf )
		return;

	if ( inPropertyID == kAudioFileStreamProperty_DataFormat )
	{
		UInt32 size = sizeof(pSelf->m_srcFormat);
		if ( AudioFileStreamGetProperty( inAudioFileStream, kAudioFileStreamProperty_DataFormat, &size, &pSelf->m_srcFormat ) == noErr )
		{
			pSelf->m_bHasSrcFormat = true;
		}
	}
	else if ( inPropertyID == kAudioFileStreamProperty_ReadyToProducePackets )
	{
		pSelf->m_bReadyToProducePackets = true;
	}
}

void CCoreAudioMP3::OnPackets(
	void *inClientData,
	UInt32 inNumberBytes,
	UInt32 inNumberPackets,
	const void *inInputData,
	AudioStreamPacketDescription *inPacketDescriptions )
{
	CCoreAudioMP3 *pSelf = static_cast<CCoreAudioMP3 *>(inClientData);
	if ( !pSelf || !inInputData || !inNumberBytes )
		return;

	const uint8_t *pBytes = static_cast<const uint8_t *>(inInputData);
	if ( inPacketDescriptions )
	{
		for ( UInt32 i = 0; i < inNumberPackets; ++i )
		{
			const AudioStreamPacketDescription &desc = inPacketDescriptions[i];
			if ( desc.mDataByteSize == 0 || (UInt64)desc.mStartOffset + desc.mDataByteSize > inNumberBytes )
				continue;

			MP3Packet pkt;
			pkt.data.assign( pBytes + desc.mStartOffset, pBytes + desc.mStartOffset + desc.mDataByteSize );
			pkt.variableFrames = desc.mVariableFramesInPacket;
			pSelf->m_packetQueue.push_back( std::move(pkt) );
		}
	}
	else if ( inNumberPackets > 0 )
	{
		UInt32 bytesPerPacket = pSelf->m_srcFormat.mBytesPerPacket;
		if ( bytesPerPacket > 0 )
		{
			for ( UInt32 i = 0; i < inNumberPackets; ++i )
			{
				UInt64 start = (UInt64)i * bytesPerPacket;
				if ( start + bytesPerPacket > inNumberBytes )
					break;
				MP3Packet pkt;
				pkt.data.assign( pBytes + start, pBytes + start + bytesPerPacket );
				pkt.variableFrames = 0;
				pSelf->m_packetQueue.push_back( std::move(pkt) );
			}
		}
		else
		{
			MP3Packet pkt;
			pkt.data.assign( pBytes, pBytes + inNumberBytes );
			pkt.variableFrames = 0;
			pSelf->m_packetQueue.push_back( std::move(pkt) );
		}
	}
}

void CCoreAudioMP3::ApplyMagicCookie()
{
	if ( !m_streamID || !m_converter )
		return;

	UInt32 cookieSize = 0;
	Boolean writable = false;
	if ( AudioFileStreamGetPropertyInfo( m_streamID, kAudioFileStreamProperty_MagicCookieData, &cookieSize, &writable ) == noErr && cookieSize > 0 )
	{
		std::vector<uint8_t> cookie( cookieSize );
		if ( AudioFileStreamGetProperty( m_streamID, kAudioFileStreamProperty_MagicCookieData, &cookieSize, cookie.data() ) == noErr )
		{
			AudioConverterSetProperty( m_converter, kAudioConverterDecompressionMagicCookie, cookieSize, cookie.data() );
		}
	}
}

bool CCoreAudioMP3::PumpStream()
{
	if ( !m_pEventHandler || !m_streamID || m_bEOF )
		return false;

	uint8_t buf[4096];
	int reqOffset = m_bNeedSeek ? (int)m_nNextReadOffset : -1;
	int bytesRead = m_pEventHandler->StreamRequestData( buf, sizeof(buf), reqOffset );
	m_bNeedSeek = false;

	if ( bytesRead <= 0 )
	{
		m_bEOF = true;
		return false;
	}

	m_nNextReadOffset += (unsigned int)bytesRead;
	UInt32 parseFlags = m_bDiscontinuity ? kAudioFileStreamParseFlag_Discontinuity : 0;
	m_bDiscontinuity = false;

	OSStatus st = AudioFileStreamParseBytes( m_streamID, (UInt32)bytesRead, buf, parseFlags );
	if ( st != noErr )
	{
		return false;
	}
	return true;
}

bool CCoreAudioMP3::OpenStreamAt( unsigned int offset )
{
	if ( m_streamID )
	{
		AudioFileStreamClose( m_streamID );
		m_streamID = NULL;
	}
	m_packetQueue.clear();
	m_currentPacket.data.clear();
	m_bEOF = false;
	m_bDiscontinuity = ( offset > 0 );
	m_bNeedSeek = true;
	m_nNextReadOffset = offset;
	m_nPosition = offset;
	m_bHasSrcFormat = false;
	m_bReadyToProducePackets = false;

	OSStatus st = AudioFileStreamOpen( this, &CCoreAudioMP3::OnPropertyListener, &CCoreAudioMP3::OnPackets, kAudioFileMP3Type, &m_streamID );
	if ( st != noErr || !m_streamID )
	{
		return false;
	}

	// Parse header and at least one packet chunk (cap probe reads at 128 KB).
	for ( int iter = 0; iter < 32 && !m_bEOF; ++iter )
	{
		if ( !PumpStream() )
			break;
		if ( m_bHasSrcFormat && m_bReadyToProducePackets && !m_packetQueue.empty() )
			break;
	}

	if ( !m_bHasSrcFormat || m_srcFormat.mSampleRate <= 0 || m_srcFormat.mChannelsPerFrame == 0 )
	{
		return false;
	}

	memset( &m_dstFormat, 0, sizeof(m_dstFormat) );
	m_dstFormat.mSampleRate = m_srcFormat.mSampleRate;
	m_dstFormat.mFormatID = kAudioFormatLinearPCM;
	m_dstFormat.mFormatFlags = kLinearPCMFormatFlagIsSignedInteger | kLinearPCMFormatFlagIsPacked;
	m_dstFormat.mBitsPerChannel = 16;
	m_dstFormat.mChannelsPerFrame = m_srcFormat.mChannelsPerFrame;
	m_dstFormat.mFramesPerPacket = 1;
	m_dstFormat.mBytesPerFrame = 2 * m_dstFormat.mChannelsPerFrame;
	m_dstFormat.mBytesPerPacket = m_dstFormat.mBytesPerFrame;

	if ( !m_converter )
	{
		st = AudioConverterNew( &m_srcFormat, &m_dstFormat, &m_converter );
		if ( st != noErr || !m_converter )
		{
			return false;
		}
		ApplyMagicCookie();
	}
	else
	{
		AudioConverterReset( m_converter );
	}

	return true;
}

bool CCoreAudioMP3::Init( IAudioStreamEvent *pHandler )
{
	if ( !pHandler )
		return false;

	Shutdown();
	m_pEventHandler = pHandler;
	if ( !OpenStreamAt( 0 ) )
	{
		Shutdown();
		return false;
	}
	return true;
}

OSStatus CCoreAudioMP3::ConverterInputDataProc(
	AudioConverterRef inAudioConverter,
	UInt32 *ioNumberDataPackets,
	AudioBufferList *ioData,
	AudioStreamPacketDescription **outDataPacketDescription,
	void *inUserData )
{
	CCoreAudioMP3 *pSelf = static_cast<CCoreAudioMP3 *>(inUserData);
	if ( !pSelf || !ioNumberDataPackets || !ioData )
		return -50; // paramErr

	while ( pSelf->m_packetQueue.empty() && !pSelf->m_bEOF )
	{
		if ( !pSelf->PumpStream() )
			break;
	}

	if ( pSelf->m_packetQueue.empty() )
	{
		*ioNumberDataPackets = 0;
		ioData->mNumberBuffers = 1;
		ioData->mBuffers[0].mData = NULL;
		ioData->mBuffers[0].mDataByteSize = 0;
		if ( outDataPacketDescription )
			*outDataPacketDescription = NULL;
		return noErr;
	}

	pSelf->m_currentPacket = std::move( pSelf->m_packetQueue.front() );
	pSelf->m_packetQueue.pop_front();
	pSelf->m_nPosition += (unsigned int)pSelf->m_currentPacket.data.size();

	ioData->mNumberBuffers = 1;
	ioData->mBuffers[0].mNumberChannels = pSelf->m_srcFormat.mChannelsPerFrame;
	ioData->mBuffers[0].mData = pSelf->m_currentPacket.data.data();
	ioData->mBuffers[0].mDataByteSize = (UInt32)pSelf->m_currentPacket.data.size();
	*ioNumberDataPackets = 1;

	if ( outDataPacketDescription )
	{
		pSelf->m_currentPacketDesc.mStartOffset = 0;
		pSelf->m_currentPacketDesc.mVariableFramesInPacket = pSelf->m_currentPacket.variableFrames;
		pSelf->m_currentPacketDesc.mDataByteSize = (UInt32)pSelf->m_currentPacket.data.size();
		*outDataPacketDescription = &pSelf->m_currentPacketDesc;
	}

	return noErr;
}

int CCoreAudioMP3::Decode( void *pBuffer, unsigned int bufferSize )
{
	if ( !pBuffer || !m_converter || m_dstFormat.mBytesPerFrame == 0 )
		return 0;

	UInt32 outFrames = bufferSize / m_dstFormat.mBytesPerFrame;
	if ( outFrames == 0 )
		return 0;

	AudioBufferList outList;
	outList.mNumberBuffers = 1;
	outList.mBuffers[0].mNumberChannels = m_dstFormat.mChannelsPerFrame;
	outList.mBuffers[0].mDataByteSize = outFrames * m_dstFormat.mBytesPerFrame;
	outList.mBuffers[0].mData = pBuffer;

	OSStatus st = AudioConverterFillComplexBuffer(
		m_converter,
		&CCoreAudioMP3::ConverterInputDataProc,
		this,
		&outFrames,
		&outList,
		NULL );

	if ( st != noErr && outFrames == 0 )
	{
		return 0;
	}

	return (int)( outFrames * m_dstFormat.mBytesPerFrame );
}

int CCoreAudioMP3::GetOutputBits()
{
	return (int)m_dstFormat.mBitsPerChannel;
}

int CCoreAudioMP3::GetOutputRate()
{
	return (int)m_dstFormat.mSampleRate;
}

int CCoreAudioMP3::GetOutputChannels()
{
	return (int)m_dstFormat.mChannelsPerFrame;
}

unsigned int CCoreAudioMP3::GetPosition()
{
	return m_nPosition;
}

void CCoreAudioMP3::SetPosition( unsigned int position )
{
	OpenStreamAt( position );
}

class CVAudio : public IVAudio
{
public:
	CVAudio()
	{
		IncrementRefMiles();
	}

	virtual ~CVAudio()
	{
		DecrementRefMiles();
	}

	IAudioStream *CreateMP3StreamDecoder( IAudioStreamEvent *pEventHandler )
	{
		CCoreAudioMP3 *pMP3 = new CCoreAudioMP3;
		if ( !pMP3->Init( pEventHandler ) )
		{
			delete pMP3;
			return NULL;
		}
		return pMP3;
	}

	void DestroyMP3StreamDecoder( IAudioStream *pDecoder )
	{
		delete pDecoder;
	}

	void *CreateMilesAudioEngine()
	{
		return NULL;
	}

	void DestroyMilesAudioEngine( void *pEngine )
	{
	}
};

void* CreateVoiceCodec_CVAudio()
{
	return new CVAudio;
}

EXPOSE_INTERFACE_FN(CreateVoiceCodec_CVAudio, IVAudio, VAUDIO_INTERFACE_VERSION );

#else

static S32 AILCALLBACK AudioStreamEventCB( UINTa user, void *dest, S32 bytes_requested, S32 offset )
{
	IAudioStreamEvent *pThis = static_cast<IAudioStreamEvent*>( (void *)user);
	
#ifdef OSX
	// save of the args to local stack vars before we screw with ESP
	volatile void *newDest = dest;
	volatile S32 newBytes = bytes_requested;
	volatile S32 newOffset = offset;
	volatile void *oldESP;
	
	// now move ESP to be aligned to 16-bytes
	asm volatile(
	 "movl    %%esp,%0\n"
	"subl    $16,%%esp\n"
	"andl    $-0x10,%%esp\n"
	:  "=m" (oldESP) : : "%esp");
	int val = pThis->StreamRequestData( (void *)newDest, newBytes, newOffset );

	// undo the alignment
	asm( "movl    %0,%%esp\n" ::"m" (oldESP) );

	return val;
#else
	return pThis->StreamRequestData( dest, bytes_requested, offset );
#endif	
}

class CMilesMP3 : public IAudioStream
{
public:
	CMilesMP3();
	bool Init( IAudioStreamEvent *pHandler );
	virtual ~CMilesMP3();
	
	// IAudioStream functions
	virtual int	Decode( void *pBuffer, unsigned int bufferSize );
	virtual int GetOutputBits();
	virtual int GetOutputRate();
	virtual int GetOutputChannels();
	virtual unsigned int GetPosition();
	virtual void SetPosition( unsigned int position );
private:
	ASISTRUCT		m_decoder;
};

CMilesMP3::CMilesMP3()
{
}

bool CMilesMP3::Init( IAudioStreamEvent *pHandler )
{
	return m_decoder.Init( pHandler, ".MP3", ".RAW", &AudioStreamEventCB );
}


CMilesMP3::~CMilesMP3()
{
	m_decoder.Shutdown();
}
	

// IAudioStream functions
int	CMilesMP3::Decode( void *pBuffer, unsigned int bufferSize )
{
	return m_decoder.Process( pBuffer, bufferSize );
}


int CMilesMP3::GetOutputBits()
{
	return m_decoder.GetProperty( m_decoder.OUTPUT_BITS );
}


int CMilesMP3::GetOutputRate()
{
	return m_decoder.GetProperty( m_decoder.OUTPUT_RATE );
}


int CMilesMP3::GetOutputChannels()
{
	return m_decoder.GetProperty( m_decoder.OUTPUT_CHANNELS );
}


unsigned int CMilesMP3::GetPosition()
{
	return m_decoder.GetProperty( m_decoder.POSITION );
}

// NOTE: Only supports seeking forward right now
void CMilesMP3::SetPosition( unsigned int position )
{
	m_decoder.Seek( position );
}


class CVAudio : public IVAudio
{
public:
	CVAudio()
	{
		// Assume the user will be creating multiple miles objects, so
		// keep miles running while this exists
		IncrementRefMiles();
	}

	virtual ~CVAudio()
	{
		DecrementRefMiles();
	}

	IAudioStream *CreateMP3StreamDecoder( IAudioStreamEvent *pEventHandler )
	{
		CMilesMP3 *pMP3 = new CMilesMP3;
		if ( !pMP3->Init( pEventHandler ) )
		{
			delete pMP3;
			return NULL;
		}
		return pMP3;
	}

	void DestroyMP3StreamDecoder( IAudioStream *pDecoder )
	{
		delete pDecoder;
	}

	void *CreateMilesAudioEngine()
	{
		IncrementRefMiles();
		HDIGDRIVER hDriver = AIL_open_digital_driver( 44100, 16, MSS_MC_51_DISCRETE, 0 );
		return (void *)hDriver;
	}

	void DestroyMilesAudioEngine( void *pEngine )
	{
		HDIGDRIVER hDriver = HDIGDRIVER(pEngine);
		AIL_close_digital_driver( hDriver );
		DecrementRefMiles();
	}
};

void* CreateVoiceCodec_CVAudio()
{
	return new CVAudio;
}

EXPOSE_INTERFACE_FN(CreateVoiceCodec_CVAudio, IVAudio, VAUDIO_INTERFACE_VERSION );

#endif // !OSX

