#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#import <QuartzCore/CATransaction.h>
#import <Foundation/Foundation.h>
#import <Cocoa/Cocoa.h>

#include <SDL.h>
#include <SDL_metal.h>

#include "metal_backend.h"
#include "dx9_to_msl.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#if __has_feature(objc_arc)
#define MTL_RETAIN(x) (x)
#define MTL_RELEASE(x) do { (x) = nil; } while (0)
#define MTL_BRIDGE_CAST(T, x) ((__bridge T)(x))
#else
#define MTL_RETAIN(x) [(x) retain]
#define MTL_RELEASE(x) do { [(x) release]; (x) = nil; } while (0)
#define MTL_BRIDGE_CAST(T, x) ((T)(x))
#endif

namespace togl_metal
{

static constexpr uint32_t kMaxFramesInFlight = 3;
static constexpr uint32_t kUploadRingSize = 32u * 1024u * 1024u;
static constexpr uint32_t kMaxVisibilitySlots = 8192;

static MTLPixelFormat ToMTLPixelFormat( PixelFmt fmt )
{
	switch ( fmt )
	{
	case PF_BGRA8:       return MTLPixelFormatBGRA8Unorm;
	case PF_BGRA8_SRGB:  return MTLPixelFormatBGRA8Unorm_sRGB;
	case PF_RGBA8:       return MTLPixelFormatRGBA8Unorm;
	case PF_RGBA8_SRGB:  return MTLPixelFormatRGBA8Unorm_sRGB;
	case PF_A8:          return MTLPixelFormatA8Unorm;
	case PF_RG8_SNORM:   return MTLPixelFormatRG8Snorm;
	case PF_RGBA8_SNORM: return MTLPixelFormatRGBA8Snorm;
	case PF_BC1:         return MTLPixelFormatBC1_RGBA;
	case PF_BC1_SRGB:    return MTLPixelFormatBC1_RGBA_sRGB;
	case PF_BC2:         return MTLPixelFormatBC2_RGBA;
	case PF_BC2_SRGB:    return MTLPixelFormatBC2_RGBA_sRGB;
	case PF_BC3:         return MTLPixelFormatBC3_RGBA;
	case PF_BC3_SRGB:    return MTLPixelFormatBC3_RGBA_sRGB;
	case PF_BC4:         return MTLPixelFormatBC4_RUnorm;
	case PF_BC5:         return MTLPixelFormatBC5_RGUnorm;
	case PF_RGBA16F:     return MTLPixelFormatRGBA16Float;
	case PF_RGBA16:      return MTLPixelFormatRGBA16Unorm;
	case PF_R16F:        return MTLPixelFormatR16Float;
	case PF_RG16F:       return MTLPixelFormatRG16Float;
	case PF_R32F:        return MTLPixelFormatR32Float;
	case PF_RG32F:       return MTLPixelFormatRG32Float;
	case PF_RGBA32F:     return MTLPixelFormatRGBA32Float;
	case PF_D32F:        return MTLPixelFormatDepth32Float;
	case PF_D32F_S8:     return MTLPixelFormatDepth32Float_Stencil8;
	default:             return MTLPixelFormatBGRA8Unorm;
	}
}

static MTLPixelFormat ToLinearMTLPixelFormat( PixelFmt fmt )
{
	switch ( fmt )
	{
	case PF_BGRA8_SRGB: return MTLPixelFormatBGRA8Unorm;
	case PF_RGBA8_SRGB: return MTLPixelFormatRGBA8Unorm;
	case PF_BC1_SRGB:   return MTLPixelFormatBC1_RGBA;
	case PF_BC2_SRGB:   return MTLPixelFormatBC2_RGBA;
	case PF_BC3_SRGB:   return MTLPixelFormatBC3_RGBA;
	default:            return ToMTLPixelFormat( fmt );
	}
}

static MTLPixelFormat ToSRGBMTLPixelFormat( PixelFmt fmt )
{
	switch ( fmt )
	{
	case PF_BGRA8:      return MTLPixelFormatBGRA8Unorm_sRGB;
	case PF_BGRA8_SRGB: return MTLPixelFormatBGRA8Unorm_sRGB;
	case PF_RGBA8:      return MTLPixelFormatRGBA8Unorm_sRGB;
	case PF_RGBA8_SRGB: return MTLPixelFormatRGBA8Unorm_sRGB;
	case PF_BC1:        return MTLPixelFormatBC1_RGBA_sRGB;
	case PF_BC1_SRGB:   return MTLPixelFormatBC1_RGBA_sRGB;
	case PF_BC2:        return MTLPixelFormatBC2_RGBA_sRGB;
	case PF_BC2_SRGB:   return MTLPixelFormatBC2_RGBA_sRGB;
	case PF_BC3:        return MTLPixelFormatBC3_RGBA_sRGB;
	case PF_BC3_SRGB:   return MTLPixelFormatBC3_RGBA_sRGB;
	default:            return MTLPixelFormatInvalid;
	}
}

static bool IsDepthFmt( PixelFmt fmt )
{
	return fmt == PF_D32F || fmt == PF_D32F_S8;
}

static bool IsStencilFmt( PixelFmt fmt )
{
	return fmt == PF_D32F_S8;
}

static bool IsCompressedFmt( PixelFmt fmt )
{
	return fmt >= PF_BC1 && fmt <= PF_BC5;
}

static uint32_t BytesPerPixelOrBlock( PixelFmt fmt )
{
	switch ( fmt )
	{
	case PF_A8:          return 1;
	case PF_RG8_SNORM:   return 2;
	case PF_R16F:        return 2;
	case PF_BGRA8:
	case PF_BGRA8_SRGB:
	case PF_RGBA8:
	case PF_RGBA8_SRGB:
	case PF_RGBA8_SNORM:
	case PF_RG16F:
	case PF_R32F:
	case PF_D32F:        return 4;
	case PF_BC1:
	case PF_BC1_SRGB:
	case PF_BC4:         return 8;
	case PF_BC2:
	case PF_BC2_SRGB:
	case PF_BC3:
	case PF_BC3_SRGB:
	case PF_BC5:         return 16;
	case PF_RGBA16F:
	case PF_RGBA16:
	case PF_RG32F:
	case PF_D32F_S8:     return 8;
	case PF_RGBA32F:     return 16;
	default:             return 4;
	}
}

static uint64_t HashBytes( const void *data, size_t len, uint64_t h = 14695981039346656037ULL )
{
	const uint8_t *p = (const uint8_t *)data;
	for ( size_t i = 0; i < len; ++i )
	{
		h ^= p[i];
		h *= 1099511628211ULL;
	}
	return h;
}

struct BackendTexture
{
	BackendDevice *dev = nullptr;
	id<MTLTexture> mtlTex = nil;
	id<MTLTexture> srgbTex = nil;
	id<MTLTexture> linearTex = nil;
	id<MTLTexture> resolveTex = nil;
	bool resolveTexValid = false;
	uint64_t texId = 0;
	uint64_t writeSeq = 1;
	uint64_t copiedFromTexId = 0;
	uint64_t copiedFromWriteSeq = 0;
	uint32_t copiedSrcFace = 0;
	uint32_t copiedSrcMip = 0;
	uint32_t copiedDstFace = 0;
	uint32_t copiedDstMip = 0;
	int copiedRect[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
	uint64_t lastGpuCmdSeq = 0;
	int kind = 0; // 0=2D, 1=Cube, 2=3D
	uint32_t width = 1;
	uint32_t height = 1;
	uint32_t depth = 1;
	uint32_t levels = 1;
	uint32_t sampleCount = 1;
	PixelFmt fmt = PF_BGRA8;
	MTLPixelFormat mtlFormat = MTLPixelFormatBGRA8Unorm;
	bool isRT = false;
	bool isDS = false;
	bool isSrgbPrimary = false;
	char debugLabel[64] = {};
};

struct BackendBuffer
{
	BackendDevice *dev = nullptr;
	id<MTLBuffer> buffers[kMaxFramesInFlight] = { nil, nil, nil };
	uint32_t size = 0;
	bool dynamic = false;
	uint32_t currentSlot = 0;
	uint64_t lastDiscardFrame = 0;
};

struct BackendShader
{
	DX9ShaderMetadata meta;
	id<MTLLibrary> library = nil;
	id<MTLFunction> function = nil;
	uint64_t shaderId = 0;
};

struct BackendQuery
{
	bool isOcclusion = false;
	uint32_t visSlot = 0;
	uint32_t visBufIndex = 0;
	bool inPendingList = false;
	id<MTLCommandBuffer> completedOnCmdBuf = nil;
	uint64_t cachedResult = 0;
	bool hasResult = false;
};

struct ClearDSPSOKey
{
	uint32_t rtFormats[4] = { 0, 0, 0, 0 };
	uint32_t dsFormat = 0;
	uint8_t hasStencil = 0;
	uint8_t sampleCount = 1;
	uint8_t writeColor = 0;
	uint8_t pad[1] = {};

	bool operator==( const ClearDSPSOKey &o ) const
	{
		return std::memcmp( this, &o, sizeof( ClearDSPSOKey ) ) == 0;
	}
};
static_assert( sizeof( ClearDSPSOKey ) == 24, "ClearDSPSOKey must have no implicit padding" );

struct ClearDSPSOKeyHash
{
	size_t operator()( const ClearDSPSOKey &k ) const
	{
		return (size_t)HashBytes( &k, sizeof( k ) );
	}
};

struct PSOKey
{
	uint64_t vsId = 0;
	uint64_t psId = 0;
	uint64_t declHash = 0;
	uint64_t streamHash = 0;
	uint32_t rtFormats[4] = { 0, 0, 0, 0 };
	uint32_t dsFormat = 0;
	uint8_t colorMask[4] = { 0xF, 0xF, 0xF, 0xF };
	uint8_t blendEnable = 0;
	uint8_t srcBlend = 0;
	uint8_t dstBlend = 0;
	uint8_t blendOp = 0;
	uint8_t sepAlpha = 0;
	uint8_t srcBlendAlpha = 0;
	uint8_t dstBlendAlpha = 0;
	uint8_t blendOpAlpha = 0;
	uint8_t alphaToCoverage = 0;
	uint8_t sampleCount = 1;
	uint8_t pad[6] = {};

	bool operator==( const PSOKey &o ) const
	{
		return std::memcmp( this, &o, sizeof( PSOKey ) ) == 0;
	}
};
static_assert( sizeof( PSOKey ) == 72, "PSOKey must have no implicit padding" );

struct ShaderSourceKey
{
	uint64_t h1 = 0;
	uint64_t h2 = 0;
	uint32_t srcLen = 0;
	uint32_t isPixel = 0;

	bool operator==( const ShaderSourceKey &o ) const
	{
		return std::memcmp( this, &o, sizeof( ShaderSourceKey ) ) == 0;
	}
};
static_assert( sizeof( ShaderSourceKey ) == 24, "ShaderSourceKey must have no implicit padding" );

struct ShaderSourceKeyHash
{
	size_t operator()( const ShaderSourceKey &k ) const
	{
		return (size_t)( k.h1 ^ ( k.h2 * 0x9e3779b97f4a7c15ULL ) );
	}
};

static ShaderSourceKey MakeShaderSourceKey( const char *mslSource, size_t len, bool isPixel )
{
	uint64_t h1 = HashBytes( mslSource, len, 14695981039346656037ULL );
	uint64_t h2 = 0x9e3779b97f4a7c15ULL;
	const uint8_t *p = (const uint8_t *)mslSource;
	for ( size_t i = 0; i < len; ++i )
	{
		h2 ^= p[i];
		h2 *= 0xbf58476d1ce4e5b9ULL;
		h2 ^= ( h2 >> 31 );
	}
	ShaderSourceKey key;
	std::memset( &key, 0, sizeof( key ) );
	key.h1 = h1;
	key.h2 = h2;
	key.srcLen = (uint32_t)len;
	key.isPixel = isPixel ? 1u : 0u;
	return key;
}

struct CachedMetalShader
{
	id<MTLLibrary> library = nil;
	id<MTLFunction> function = nil;
	uint64_t shaderId = 0;
};

struct PSOKeyHash
{
	size_t operator()( const PSOKey &k ) const
	{
		return (size_t)HashBytes( &k, sizeof( k ) );
	}
};

enum PassBreakReason
{
	BRK_QUERY = 0,
	BRK_UPLOAD,
	BRK_CLEAR,
	BRK_SETRT,
	BRK_STRETCH,
	BRK_PRESENT,
	BRK_READBACK,
	BRK_FLUSH,
	BRK_GAMMA,
	BRK_DESTROY,
	BRK_COUNT
};

struct SpaceObserverState
{
	std::atomic<bool> alive{ true };
	std::atomic<bool> wasOffActiveSpace{ false };
	std::atomic<uint32_t> displaySyncKickGen{ 0 };
	std::atomic<bool> isActiveApp{ true };
	std::atomic<bool> isKeyWindow{ true };
	std::atomic<bool> isOnActiveSpace{ true };
	std::atomic<bool> isVisible{ true };
	std::atomic<bool> isFullscreen{ false };
	std::atomic<bool> wantVSync{ false };
	std::atomic<bool> lastSyncedVSync{ false };
	std::atomic<bool> layerStateDirty{ false };
	std::atomic<bool> pendingLayerSync{ false };
	std::atomic<uint32_t> desiredDrawableW{ 0 };
	std::atomic<uint32_t> desiredDrawableH{ 0 };
	std::atomic<uint32_t> driftCounter{ 0 };
	NSView *metalView = nil;
	CAMetalLayer *metalLayer = nil;
};

struct BackendDevice
{
	id<MTLDevice> device = nil;
	id<MTLCommandQueue> queue = nil;
	SDL_MetalView metalView = nullptr;
	CAMetalLayer *metalLayer = nil;

	dispatch_semaphore_t frameSem = nil;
	uint32_t frameIndex = 0;
	uint64_t frameSeq = 1;
	id<MTLBuffer> uploadRing[kMaxFramesInFlight] = { nil, nil, nil };
	uint32_t uploadOffset = 0;
	std::vector<id<MTLBuffer>> transientBufs[kMaxFramesInFlight];

	id<MTLBuffer> dummyZeroVB = nil;
	id<MTLTexture> dummyTex2D = nil;
	id<MTLTexture> dummyTexCube = nil;
	id<MTLTexture> dummyTex3D = nil;

	id<MTLCommandBuffer> cmdBuf = nil;
	id<MTLCommandBuffer> lastSubmittedCmdBuf = nil;
	id<MTLRenderCommandEncoder> renderEnc = nil;

	uint64_t currentCmdSeq = 0;
	std::shared_ptr<std::atomic<uint64_t>> completedCmdSeq;

	BackendTexture *boundRT[4] = { nullptr, nullptr, nullptr, nullptr };
	uint32_t boundRTFace[4] = { 0, 0, 0, 0 };
	uint32_t boundRTMip[4] = { 0, 0, 0, 0 };
	BackendTexture *boundDS = nullptr;

	// Active render encoder attachment metadata for deferred store actions & inline depth/stencil clear
	bool encHasColor[4] = { false, false, false, false };
	bool encHasResolve[4] = { false, false, false, false };
	BackendTexture *encRT[4] = { nullptr, nullptr, nullptr, nullptr };
	uint32_t encRTFace[4] = { 0, 0, 0, 0 };
	uint32_t encRTMip[4] = { 0, 0, 0, 0 };
	MTLPixelFormat encRTFmt[4] = { MTLPixelFormatInvalid, MTLPixelFormatInvalid, MTLPixelFormatInvalid, MTLPixelFormatInvalid };
	bool encHasDepth = false;
	bool encHasStencil = false;
	BackendTexture *encDS = nullptr;
	MTLPixelFormat encDSFmt = MTLPixelFormatInvalid;
	uint32_t encPassSamples = 1;
	uint32_t encRTW = 0;
	uint32_t encRTH = 0;
	bool encSRGBWrite = false;
	bool vpScissorDirty = false;
	uint32_t encDrawCount = 0;
	uint32_t frameDrawCount = 0;

	id<MTLRenderPipelineState> encBoundPSO = nil;
	id<MTLDepthStencilState> encBoundDSS = nil;
	uint32_t encBoundStencilRef = 0xFFFFFFFFu;
	uint32_t encBoundCull = 0;
	uint32_t encBoundFill = 0;
	float encBoundDepthBias = 0.0f;
	float encBoundSlopeBias = 0.0f;
	bool encHasDepthBias = false;
	id<MTLBuffer> encBoundVB[4] = { nil, nil, nil, nil };
	uint32_t encBoundVBOff[4] = { 0, 0, 0, 0 };
	id<MTLTexture> encBoundPSTex[16] = {};
	id<MTLSamplerState> encBoundPSSamp[16] = {};
	id<MTLTexture> encBoundVSTex[4] = {};
	id<MTLSamplerState> encBoundVSSamp[4] = {};
	bool encHasLastVS = false;
	bool encHasLastPS = false;
	BackendVSUniforms encLastVS = {};
	BackendPSUniforms encLastPS = {};

	bool hasLastPSOKey = false;
	PSOKey lastPSOKey = {};
	id<MTLRenderPipelineState> lastPSO = nil;
	bool hasLastDSSKey = false;
	uint64_t lastDSSKey = 0;
	id<MTLDepthStencilState> lastDSS = nil;

	uint32_t vpX = 0, vpY = 0, vpW = 1, vpH = 1;
	float vpMinZ = 0.0f, vpMaxZ = 1.0f;
	bool scissorEnabled = false;
	int scLeft = 0, scTop = 0, scRight = 1, scBottom = 1;

	id<MTLBuffer> visBuf[kMaxFramesInFlight] = { nil, nil, nil };
	uint32_t frameVisSlot = 0;
	std::vector<BackendQuery *> pendingVisQueries[kMaxFramesInFlight];
	int32_t activeOcclusionSlot = -1;

	std::atomic<uint64_t> nextShaderId{ 1 };
	uint64_t nextTexId = 1;
	std::mutex shaderCacheMutex;
	std::unordered_map<ShaderSourceKey, CachedMetalShader, ShaderSourceKeyHash> shaderLibCache;
	std::unordered_map<PSOKey, id<MTLRenderPipelineState>, PSOKeyHash> psoCache;
	std::unordered_map<uint64_t, id<MTLDepthStencilState>> dsCache;
	std::unordered_map<uint64_t, id<MTLSamplerState>> samplerCache;

	id<MTLLibrary> stretchLib = nil;
	id<MTLFunction> stretchVS = nil;
	id<MTLFunction> stretchPS = nil;
	id<MTLFunction> stretchMSPS = nil;
	id<MTLFunction> presentPS = nil;
	id<MTLFunction> presentMSPS = nil;
	id<MTLFunction> presentSrgbPS = nil;
	id<MTLFunction> presentSrgbIdPS = nil;
	id<MTLFunction> presentIdPS = nil;
	id<MTLFunction> clearDSVS = nil;
	id<MTLFunction> clearColorPS = nil;
	std::unordered_map<uint64_t, id<MTLRenderPipelineState>> stretchPSOCache;
	std::unordered_map<ClearDSPSOKey, id<MTLRenderPipelineState>, ClearDSPSOKeyHash> clearDSPSOCache;
	id<MTLDepthStencilState> clearDSS[4] = { nil, nil, nil, nil };
	id<MTLSamplerState> stretchSamplers[2] = { nil, nil };
	id<MTLTexture> gammaTex = nil;
	bool gammaIsIdentity = true;
	bool currentVSync = false;
	bool isFullscreen = false;
	uint32_t desiredDrawableW = 0;
	uint32_t desiredDrawableH = 0;

	std::shared_ptr<SpaceObserverState> spaceState;
	uint32_t lastAppliedKickGen = 0;
	uint32_t statsKicks = 0;
	id spaceObserverToken = nil;
	id appActiveObserverToken = nil;
	id winKeyObserverToken = nil;
	id winOccObserverToken = nil;
	id winScreenObserverToken = nil;

	bool statsEnabled = false;
	bool dumpPassesEnabled = false;
	bool dumpPassesDone = false;
	bool dumpPassesActive = false;
	uint32_t dumpPassIdx = 0;
	std::shared_ptr<std::atomic<uint64_t>> statsGpuNs;
	std::shared_ptr<std::atomic<uint64_t>> statsGpuSamples;
	uint64_t statsWindowStartNs = 0;
	uint32_t statsFrames = 0;
	uint32_t statsRenderPasses = 0;
	uint32_t statsMsaaPasses = 0;
	uint32_t statsDraws = 0;
	uint32_t statsBreaks[BRK_COUNT] = {};
	uint32_t statsInlineDepthClears = 0;
	uint32_t statsHwTileResolves = 0;
	uint32_t statsHwStandaloneResolves = 0;
	uint32_t statsSwMSResolves = 0;

	std::mutex mutex;
};

// -----------------------------------------------------------------------------
// Translation helpers
// -----------------------------------------------------------------------------

static MTLCompareFunction D3DCmpToMTL( uint32_t fn )
{
	switch ( fn )
	{
	case 1: return MTLCompareFunctionNever;
	case 2: return MTLCompareFunctionLess;
	case 3: return MTLCompareFunctionEqual;
	case 4: return MTLCompareFunctionLessEqual;
	case 5: return MTLCompareFunctionGreater;
	case 6: return MTLCompareFunctionNotEqual;
	case 7: return MTLCompareFunctionGreaterEqual;
	case 8: return MTLCompareFunctionAlways;
	default: return MTLCompareFunctionLessEqual;
	}
}

static MTLStencilOperation D3DStencilOpToMTL( uint32_t op )
{
	switch ( op )
	{
	case 1: return MTLStencilOperationKeep;
	case 2: return MTLStencilOperationZero;
	case 3: return MTLStencilOperationReplace;
	case 4: return MTLStencilOperationIncrementClamp;
	case 5: return MTLStencilOperationDecrementClamp;
	case 6: return MTLStencilOperationInvert;
	case 7: return MTLStencilOperationIncrementWrap;
	case 8: return MTLStencilOperationDecrementWrap;
	default: return MTLStencilOperationKeep;
	}
}

static MTLBlendOperation D3DBlendOpToMTL( uint32_t op )
{
	switch ( op )
	{
	case 1: return MTLBlendOperationAdd;
	case 2: return MTLBlendOperationSubtract;
	case 3: return MTLBlendOperationReverseSubtract;
	case 4: return MTLBlendOperationMin;
	case 5: return MTLBlendOperationMax;
	default: return MTLBlendOperationAdd;
	}
}

static MTLBlendFactor D3DBlendFactorToMTL( uint32_t f )
{
	switch ( f )
	{
	case 1:  return MTLBlendFactorZero;
	case 2:  return MTLBlendFactorOne;
	case 3:  return MTLBlendFactorSourceColor;
	case 4:  return MTLBlendFactorOneMinusSourceColor;
	case 5:  return MTLBlendFactorSourceAlpha;
	case 6:  return MTLBlendFactorOneMinusSourceAlpha;
	case 7:  return MTLBlendFactorDestinationAlpha;
	case 8:  return MTLBlendFactorOneMinusDestinationAlpha;
	case 9:  return MTLBlendFactorDestinationColor;
	case 10: return MTLBlendFactorOneMinusDestinationColor;
	case 11: return MTLBlendFactorSourceAlphaSaturated;
	case 12: return MTLBlendFactorSourceAlpha;
	case 13: return MTLBlendFactorOneMinusSourceAlpha;
	case 14: return MTLBlendFactorBlendColor;
	default: return MTLBlendFactorOne;
	}
}

static MTLSamplerAddressMode D3DAddressToMTL( uint32_t mode )
{
	// dxabstract_types.h: WRAP=0, CLAMP=1, BORDER=2
	switch ( mode )
	{
	case 0:  return MTLSamplerAddressModeRepeat;
	case 1:  return MTLSamplerAddressModeClampToEdge;
	case 2:  return MTLSamplerAddressModeClampToBorderColor;
	default: return MTLSamplerAddressModeRepeat;
	}
}

static MTLVertexFormat D3DDeclTypeToMTL( uint8_t dt )
{
	switch ( dt )
	{
	case 0:  return MTLVertexFormatFloat;                // FLOAT1
	case 1:  return MTLVertexFormatFloat2;               // FLOAT2
	case 2:  return MTLVertexFormatFloat3;               // FLOAT3
	case 3:  return MTLVertexFormatFloat4;               // FLOAT4
	case 4:  return MTLVertexFormatUChar4Normalized;      // D3DCOLOR (memory order R,G,B,A thanks to OPENGL_SWAP_COLORS)
	case 5:  return MTLVertexFormatUChar4;               // UBYTE4
	case 6:  return MTLVertexFormatShort2;               // SHORT2
	case 7:  return MTLVertexFormatShort4;               // SHORT4
	case 8:  return MTLVertexFormatUChar4Normalized;     // UBYTE4N
	case 9:  return MTLVertexFormatShort2Normalized;     // SHORT2N
	case 10: return MTLVertexFormatShort4Normalized;     // SHORT4N
	case 11: return MTLVertexFormatUShort2Normalized;    // USHORT2N
	case 12: return MTLVertexFormatUShort4Normalized;    // USHORT4N
	case 13: return MTLVertexFormatUInt1010102Normalized; // UDEC3
	case 14: return MTLVertexFormatInt1010102Normalized;  // DEC3N
	case 15: return MTLVertexFormatHalf2;                // FLOAT16_2
	case 16: return MTLVertexFormatHalf4;                // FLOAT16_4
	default: return MTLVertexFormatFloat4;
	}
}

static bool PrimCountToVerts( uint32_t pt, uint32_t primCount, MTLPrimitiveType &mtlType, NSUInteger &vertCount )
{
	switch ( pt )
	{
	case 1: mtlType = MTLPrimitiveTypePoint;         vertCount = primCount; return true;
	case 2: mtlType = MTLPrimitiveTypeLine;          vertCount = (NSUInteger)primCount * 2; return true;
	case 3: mtlType = MTLPrimitiveTypeLineStrip;     vertCount = (NSUInteger)primCount + 1; return true;
	case 4: mtlType = MTLPrimitiveTypeTriangle;      vertCount = (NSUInteger)primCount * 3; return true;
	case 5: mtlType = MTLPrimitiveTypeTriangleStrip; vertCount = (NSUInteger)primCount + 2; return true;
	default: return false;
	}
}

// -----------------------------------------------------------------------------
// Command Buffer / Encoder Lifecycle
// -----------------------------------------------------------------------------

static uint64_t NowNs()
{
	return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
		std::chrono::steady_clock::now().time_since_epoch() ).count();
}

static void HandleSpaceOrWindowEvent( std::shared_ptr<SpaceObserverState> state, bool fromSpaceChange )
{
	if ( !state || !state->alive.load( std::memory_order_acquire ) )
		return;

	NSView *view = state->metalView;
	NSWindow *win = view ? [view window] : nil;
	if ( win && ![win isOpaque] )
		[win setOpaque:YES];

	bool active = ( [NSApp isActive] != NO );
	bool key = win ? ( [win isKeyWindow] != NO ) : false;
	bool onSpace = win ? ( [win isOnActiveSpace] != NO ) : true;
	bool visible = win ? ( ( [win occlusionState] & NSWindowOcclusionStateVisible ) != 0 ) : true;

	state->isActiveApp.store( active, std::memory_order_relaxed );
	state->isKeyWindow.store( key, std::memory_order_relaxed );
	state->isOnActiveSpace.store( onSpace, std::memory_order_relaxed );
	state->isVisible.store( visible, std::memory_order_relaxed );

	if ( win && !onSpace )
	{
		state->wasOffActiveSpace.store( true, std::memory_order_release );
		return;
	}

	if ( win && onSpace )
	{
		bool returnedFromOtherSpace = state->wasOffActiveSpace.exchange( false, std::memory_order_acq_rel );
		if ( fromSpaceChange && returnedFromOtherSpace && visible )
		{
			if ( ![NSApp isActive] )
			{
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
				[NSApp activateIgnoringOtherApps:YES];
#pragma clang diagnostic pop
			}
			if ( ![win isKeyWindow] )
			{
				[win makeKeyAndOrderFront:nil];
			}
			active = ( [NSApp isActive] != NO );
			key = ( [win isKeyWindow] != NO );
			state->isActiveApp.store( active, std::memory_order_relaxed );
			state->isKeyWindow.store( key, std::memory_order_relaxed );
		}

		if ( visible && ( fromSpaceChange || returnedFromOtherSpace || active || key ) )
		{
			state->displaySyncKickGen.fetch_add( 1, std::memory_order_release );

			if ( fromSpaceChange || returnedFromOtherSpace )
			{
				const double delaysSec[2] = { 0.35, 1.0 };
				for ( double delaySec : delaysSec )
				{
					std::shared_ptr<SpaceObserverState> delayedState = state;
					dispatch_time_t when = dispatch_time( DISPATCH_TIME_NOW, (int64_t)( delaySec * NSEC_PER_SEC ) );
					dispatch_after( when, dispatch_get_main_queue(), ^{
						if ( !delayedState->alive.load( std::memory_order_acquire ) )
							return;
						NSView *v = delayedState->metalView;
						NSWindow *w = v ? [v window] : nil;
						bool wOnSpace = w ? ( [w isOnActiveSpace] != NO ) : true;
						bool wVisible = w ? ( ( [w occlusionState] & NSWindowOcclusionStateVisible ) != 0 ) : true;
						delayedState->isActiveApp.store( [NSApp isActive] != NO, std::memory_order_relaxed );
						delayedState->isKeyWindow.store( w ? ( [w isKeyWindow] != NO ) : false, std::memory_order_relaxed );
						delayedState->isOnActiveSpace.store( wOnSpace, std::memory_order_relaxed );
						delayedState->isVisible.store( wVisible, std::memory_order_relaxed );
						if ( wOnSpace && wVisible )
						{
							delayedState->displaySyncKickGen.fetch_add( 1, std::memory_order_release );
						}
					} );
				}
			}
		}
	}
}

static void InstallSpaceObservers( BackendDevice *dev )
{
	if ( !dev ) return;
	if ( !dev->spaceState )
		dev->spaceState = std::make_shared<SpaceObserverState>();
	dev->spaceState->alive.store( true, std::memory_order_release );
	dev->spaceState->metalView = MTL_BRIDGE_CAST( NSView *, dev->metalView );
	dev->spaceState->metalLayer = dev->metalLayer;

	if ( !dev->spaceObserverToken )
	{
		std::shared_ptr<SpaceObserverState> st = dev->spaceState;
		NSNotificationCenter *wsnc = [[NSWorkspace sharedWorkspace] notificationCenter];
		NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
		NSOperationQueue *mainQ = [NSOperationQueue mainQueue];

		id tSpace = [wsnc addObserverForName:NSWorkspaceActiveSpaceDidChangeNotification
		                              object:nil
		                               queue:mainQ
		                          usingBlock:^( NSNotification * _Nonnull note ) {
			(void)note;
			HandleSpaceOrWindowEvent( st, true );
		}];
		dev->spaceObserverToken = MTL_RETAIN( tSpace );

		id tApp = [nc addObserverForName:NSApplicationDidBecomeActiveNotification
		                          object:nil
		                           queue:mainQ
		                      usingBlock:^( NSNotification * _Nonnull note ) {
			(void)note;
			HandleSpaceOrWindowEvent( st, false );
		}];
		dev->appActiveObserverToken = MTL_RETAIN( tApp );

		id tKey = [nc addObserverForName:NSWindowDidBecomeKeyNotification
		                          object:nil
		                           queue:mainQ
		                      usingBlock:^( NSNotification * _Nonnull note ) {
			(void)note;
			HandleSpaceOrWindowEvent( st, false );
		}];
		dev->winKeyObserverToken = MTL_RETAIN( tKey );

		id tOcc = [nc addObserverForName:NSWindowDidChangeOcclusionStateNotification
		                          object:nil
		                           queue:mainQ
		                      usingBlock:^( NSNotification * _Nonnull note ) {
			(void)note;
			HandleSpaceOrWindowEvent( st, false );
		}];
		dev->winOccObserverToken = MTL_RETAIN( tOcc );

		id tScr = [nc addObserverForName:NSWindowDidChangeScreenNotification
		                          object:nil
		                           queue:mainQ
		                      usingBlock:^( NSNotification * _Nonnull note ) {
			(void)note;
			HandleSpaceOrWindowEvent( st, false );
		}];
		dev->winScreenObserverToken = MTL_RETAIN( tScr );
	}

	if ( [NSThread isMainThread] )
	{
		HandleSpaceOrWindowEvent( dev->spaceState, false );
	}
	else
	{
		std::shared_ptr<SpaceObserverState> st = dev->spaceState;
		dispatch_async( dispatch_get_main_queue(), ^{
			HandleSpaceOrWindowEvent( st, false );
		} );
	}
}

static void RemoveSpaceObservers( BackendDevice *dev )
{
	if ( !dev ) return;
	if ( dev->spaceState )
	{
		dev->spaceState->alive.store( false, std::memory_order_release );
		dev->spaceState->metalView = nil;
		dev->spaceState->metalLayer = nil;
	}
	NSNotificationCenter *wsnc = [[NSWorkspace sharedWorkspace] notificationCenter];
	NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
	if ( dev->spaceObserverToken )
	{
		[wsnc removeObserver:dev->spaceObserverToken];
		MTL_RELEASE( dev->spaceObserverToken );
	}
	if ( dev->appActiveObserverToken )
	{
		[nc removeObserver:dev->appActiveObserverToken];
		MTL_RELEASE( dev->appActiveObserverToken );
	}
	if ( dev->winKeyObserverToken )
	{
		[nc removeObserver:dev->winKeyObserverToken];
		MTL_RELEASE( dev->winKeyObserverToken );
	}
	if ( dev->winOccObserverToken )
	{
		[nc removeObserver:dev->winOccObserverToken];
		MTL_RELEASE( dev->winOccObserverToken );
	}
	if ( dev->winScreenObserverToken )
	{
		[nc removeObserver:dev->winScreenObserverToken];
		MTL_RELEASE( dev->winScreenObserverToken );
	}
}

static void AdvanceCompletedSeq( std::atomic<uint64_t> *target, uint64_t seq )
{
	if ( !target ) return;
	uint64_t prev = target->load( std::memory_order_relaxed );
	while ( prev < seq && !target->compare_exchange_weak( prev, seq, std::memory_order_release, std::memory_order_relaxed ) )
	{
	}
}

static void ResetEncoderStateCache( BackendDevice *dev )
{
	dev->encBoundPSO = nil;
	dev->encBoundDSS = nil;
	dev->encBoundStencilRef = 0xFFFFFFFFu;
	dev->encBoundCull = 0;
	dev->encBoundFill = 0;
	dev->encBoundDepthBias = 0.0f;
	dev->encBoundSlopeBias = 0.0f;
	dev->encHasDepthBias = false;
	for ( int i = 0; i < 4; ++i )
	{
		dev->encBoundVB[i] = nil;
		dev->encBoundVBOff[i] = 0;
		dev->encBoundVSTex[i] = nil;
		dev->encBoundVSSamp[i] = nil;
	}
	for ( int i = 0; i < 16; ++i )
	{
		dev->encBoundPSTex[i] = nil;
		dev->encBoundPSSamp[i] = nil;
	}
	dev->encHasLastVS = false;
	dev->encHasLastPS = false;
}

static void EndRenderEncoder( BackendDevice *dev, bool discardColor = false, bool discardDepth = false, bool discardStencil = false, PassBreakReason reason = BRK_FLUSH )
{
	if ( dev && dev->renderEnc )
	{
		if ( dev->dumpPassesActive )
		{
			const char *rtLbl = ( dev->encRT[0] && dev->encRT[0]->debugLabel[0] ) ? dev->encRT[0]->debugLabel : "(none)";
			const char *dsLbl = ( dev->encDS && dev->encDS->debugLabel[0] ) ? dev->encDS->debugLabel : "(none)";
			std::fprintf( stderr,
				"[TOGL_METAL_PASSES] pass #%u brk=%d rt=%s(%ux%u %ux) ds=%s draws=%u res=%d discC=%d discD=%d\n",
				dev->dumpPassIdx++, (int)reason, rtLbl, dev->encRTW, dev->encRTH, dev->encPassSamples,
				dsLbl, dev->encDrawCount, dev->encHasResolve[0] ? 1 : 0,
				discardColor ? 1 : 0, discardDepth ? 1 : 0 );
		}
		if ( dev->statsEnabled && reason < BRK_COUNT )
			dev->statsBreaks[reason]++;
		if ( dev->activeOcclusionSlot >= 0 )
			[dev->renderEnc setVisibilityResultMode:MTLVisibilityResultModeDisabled offset:0];

		for ( int i = 0; i < 4; ++i )
		{
			if ( !dev->encHasColor[i] )
				continue;
			if ( dev->encHasResolve[i] )
			{
				MTLStoreAction act = discardColor ? MTLStoreActionMultisampleResolve : MTLStoreActionStoreAndMultisampleResolve;
				[dev->renderEnc setColorStoreAction:act atIndex:(NSUInteger)i];
				if ( dev->encRT[i] )
					dev->encRT[i]->resolveTexValid = true;
				if ( dev->statsEnabled )
					dev->statsHwTileResolves++;
			}
			else
			{
				[dev->renderEnc setColorStoreAction:( discardColor ? MTLStoreActionDontCare : MTLStoreActionStore ) atIndex:(NSUInteger)i];
			}
		}
		if ( dev->encHasDepth )
			[dev->renderEnc setDepthStoreAction:( discardDepth ? MTLStoreActionDontCare : MTLStoreActionStore )];
		if ( dev->encHasStencil )
			[dev->renderEnc setStencilStoreAction:( discardStencil ? MTLStoreActionDontCare : MTLStoreActionStore )];

		[dev->renderEnc endEncoding];
		MTL_RELEASE( dev->renderEnc );
	}

	if ( dev )
	{
		for ( int i = 0; i < 4; ++i )
		{
			dev->encHasColor[i] = false;
			dev->encHasResolve[i] = false;
			dev->encRT[i] = nullptr;
			dev->encRTFace[i] = 0;
			dev->encRTMip[i] = 0;
			dev->encRTFmt[i] = MTLPixelFormatInvalid;
		}
		dev->encHasDepth = false;
		dev->encHasStencil = false;
		dev->encDS = nullptr;
		dev->encDSFmt = MTLPixelFormatInvalid;
		dev->encPassSamples = 1;
		dev->encRTW = 0;
		dev->encRTH = 0;
		dev->encSRGBWrite = false;
		dev->encDrawCount = 0;
		ResetEncoderStateCache( dev );
	}
}

static bool RenderEncoderMatchesBoundTargets( BackendDevice *dev )
{
	if ( !dev || !dev->renderEnc )
		return false;

	uint32_t rtW = 0, rtH = 0;
	uint32_t passSamples = 1;
	if ( dev->boundRT[0] && dev->boundRT[0]->mtlTex )
		passSamples = std::max( 1u, dev->boundRT[0]->sampleCount );
	else if ( dev->boundDS && dev->boundDS->mtlTex )
		passSamples = std::max( 1u, dev->boundDS->sampleCount );

	for ( int i = 0; i < 4; ++i )
	{
		BackendTexture *rt = dev->boundRT[i];
		BackendTexture *expRT = nullptr;
		uint32_t expMip = 0;
		uint32_t expFace = 0;
		if ( rt && rt->mtlTex )
		{
			uint32_t mip = std::min( dev->boundRTMip[i], rt->levels - 1 );
			uint32_t mw = std::max( 1u, rt->width >> mip );
			uint32_t mh = std::max( 1u, rt->height >> mip );
			if ( i == 0 )
			{
				rtW = mw;
				rtH = mh;
				expRT = rt;
				expMip = mip;
				expFace = ( rt->kind == 1 ) ? ( dev->boundRTFace[i] % 6 ) : ( rt->kind == 2 ? dev->boundRTFace[i] : 0 );
			}
			else if ( mw == rtW && mh == rtH && rt->sampleCount == passSamples )
			{
				expRT = rt;
				expMip = mip;
				expFace = ( rt->kind == 1 ) ? ( dev->boundRTFace[i] % 6 ) : ( rt->kind == 2 ? dev->boundRTFace[i] : 0 );
			}
		}
		if ( dev->encRT[i] != expRT )
			return false;
		if ( expRT && ( dev->encRTMip[i] != expMip || dev->encRTFace[i] != expFace ) )
			return false;
	}

	BackendTexture *expDS = nullptr;
	if ( dev->boundDS && dev->boundDS->mtlTex )
	{
		BackendTexture *ds = dev->boundDS;
		bool sizeOk = ( ( rtW == 0 && rtH == 0 ) || ( ds->width == rtW && ds->height == rtH ) ) && ( ds->sampleCount == passSamples );
		if ( sizeOk )
			expDS = ds;
	}
	return dev->encDS == expDS;
}

static void EnsureCommandBuffer( BackendDevice *dev )
{
	if ( dev->cmdBuf )
		return;

	dispatch_semaphore_wait( dev->frameSem, DISPATCH_TIME_FOREVER );
	dev->frameIndex = ( dev->frameIndex + 1 ) % kMaxFramesInFlight;
	dev->uploadOffset = 0;
	dev->currentCmdSeq++;

	// Snapshot any remaining occlusion queries using this recycled visBuf before zeroing it
	if ( !dev->pendingVisQueries[dev->frameIndex].empty() )
	{
		const uint64_t *slots = dev->visBuf[dev->frameIndex] ? (const uint64_t *)dev->visBuf[dev->frameIndex].contents : nullptr;
		for ( BackendQuery *pq : dev->pendingVisQueries[dev->frameIndex] )
		{
			if ( pq )
			{
				if ( !pq->hasResult )
				{
					pq->cachedResult = slots ? slots[pq->visSlot] : 0;
					pq->hasResult = true;
				}
				pq->inPendingList = false;
			}
		}
		dev->pendingVisQueries[dev->frameIndex].clear();
	}
	if ( dev->visBuf[dev->frameIndex] )
		std::memset( dev->visBuf[dev->frameIndex].contents, 0, kMaxVisibilitySlots * sizeof( uint64_t ) );
	dev->frameVisSlot = 0;

	for ( id<MTLBuffer> b : dev->transientBufs[dev->frameIndex] )
	{
		(void)b;
		MTL_RELEASE( b );
	}
	dev->transientBufs[dev->frameIndex].clear();

	dev->cmdBuf = MTL_RETAIN( [dev->queue commandBuffer] );
}

static void CommitCommandBuffer( BackendDevice *dev, bool waitUntilDone )
{
	EndRenderEncoder( dev, false, false, false, waitUntilDone ? BRK_FLUSH : BRK_PRESENT );

	if ( dev->cmdBuf )
	{
		id<MTLCommandBuffer> cb = dev->cmdBuf;
		dev->cmdBuf = nil;

		dispatch_semaphore_t sem = dev->frameSem;
		uint64_t cmdSeq = dev->currentCmdSeq;
		std::shared_ptr<std::atomic<uint64_t>> completedSeq = dev->completedCmdSeq;
		bool trackGpu = dev->statsEnabled;
		std::shared_ptr<std::atomic<uint64_t>> gpuNs = dev->statsGpuNs;
		std::shared_ptr<std::atomic<uint64_t>> gpuSamples = dev->statsGpuSamples;
		[cb addCompletedHandler:^( id<MTLCommandBuffer> _Nonnull completed ) {
			AdvanceCompletedSeq( completedSeq.get(), cmdSeq );
			if ( trackGpu && gpuNs && gpuSamples )
			{
				double dt = completed.GPUEndTime - completed.GPUStartTime;
				if ( dt > 0.0 && dt < 10.0 )
				{
					gpuNs->fetch_add( (uint64_t)( dt * 1e9 ), std::memory_order_relaxed );
					gpuSamples->fetch_add( 1, std::memory_order_relaxed );
				}
			}
			dispatch_semaphore_signal( sem );
		}];

		MTL_RELEASE( dev->lastSubmittedCmdBuf );
		dev->lastSubmittedCmdBuf = MTL_RETAIN( cb );

		[cb commit];
		if ( waitUntilDone )
		{
			[cb waitUntilCompleted];
			AdvanceCompletedSeq( dev->completedCmdSeq.get(), cmdSeq );
		}

		MTL_RELEASE( cb );
	}
	else if ( waitUntilDone && dev->lastSubmittedCmdBuf )
	{
		[dev->lastSubmittedCmdBuf waitUntilCompleted];
		AdvanceCompletedSeq( dev->completedCmdSeq.get(), dev->currentCmdSeq );
	}
}

static id<MTLBuffer> AllocUpload( BackendDevice *dev, uint32_t size, uint32_t &outOffset )
{
	EnsureCommandBuffer( dev );
	uint32_t aligned = ( size + 255u ) & ~255u;
	if ( aligned == 0 ) aligned = 256u;

	if ( dev->uploadOffset + aligned <= kUploadRingSize )
	{
		outOffset = dev->uploadOffset;
		dev->uploadOffset += aligned;
		return dev->uploadRing[dev->frameIndex];
	}

	id<MTLBuffer> overflow = [dev->device newBufferWithLength:aligned options:MTLResourceStorageModeShared];
	dev->transientBufs[dev->frameIndex].push_back( overflow ); // owns +1 ref
	outOffset = 0;
	return overflow;
}

static void ApplyViewportAndScissor( BackendDevice *dev )
{
	if ( !dev->renderEnc || !RenderEncoderMatchesBoundTargets( dev ) )
		return;
	dev->vpScissorDirty = false;

	uint32_t rtW = dev->boundRT[0] ? std::max( 1u, dev->boundRT[0]->width >> dev->boundRTMip[0] )
		: ( dev->boundDS ? dev->boundDS->width : std::max( 1u, dev->vpW ) );
	uint32_t rtH = dev->boundRT[0] ? std::max( 1u, dev->boundRT[0]->height >> dev->boundRTMip[0] )
		: ( dev->boundDS ? dev->boundDS->height : std::max( 1u, dev->vpH ) );

	double vx = (double)dev->vpX;
	double vy = (double)dev->vpY;
	double vw = (double)std::max( 1u, dev->vpW );
	double vh = (double)std::max( 1u, dev->vpH );

	if ( vx + vw > rtW ) vw = std::max( 1.0, (double)rtW - vx );
	if ( vy + vh > rtH ) vh = std::max( 1.0, (double)rtH - vy );

	MTLViewport vp;
	vp.originX = std::min( vx, (double)( rtW - 1 ) );
	vp.originY = std::min( vy, (double)( rtH - 1 ) );
	vp.width = vw;
	vp.height = vh;
	vp.znear = std::max( 0.0, std::min( 1.0, (double)dev->vpMinZ ) );
	vp.zfar = std::max( 0.0, std::min( 1.0, (double)dev->vpMaxZ ) );
	[dev->renderEnc setViewport:vp];

	if ( dev->scissorEnabled )
	{
		int x0 = std::max( 0, std::min( dev->scLeft, (int)rtW - 1 ) );
		int y0 = std::max( 0, std::min( dev->scTop, (int)rtH - 1 ) );
		int x1 = std::max( x0 + 1, std::min( dev->scRight, (int)rtW ) );
		int y1 = std::max( y0 + 1, std::min( dev->scBottom, (int)rtH ) );
		MTLScissorRect sr = { (NSUInteger)x0, (NSUInteger)y0, (NSUInteger)( x1 - x0 ), (NSUInteger)( y1 - y0 ) };
		[dev->renderEnc setScissorRect:sr];
	}
	else
	{
		MTLScissorRect sr = { 0, 0, (NSUInteger)rtW, (NSUInteger)rtH };
		[dev->renderEnc setScissorRect:sr];
	}
}

static inline float SrgbToLinearScalar( float c )
{
	return ( c <= 0.04045f ) ? ( c / 12.92f ) : powf( ( c + 0.055f ) / 1.055f, 2.4f );
}

static void BeginRenderEncoder(
	BackendDevice *dev,
	bool clearColor, float r, float g, float b, float a,
	bool clearDepth, float z,
	bool clearStencil, uint32_t s )
{
	EnsureCommandBuffer( dev );

	@autoreleasepool
	{
		MTLRenderPassDescriptor *rpd = [MTLRenderPassDescriptor renderPassDescriptor];
		uint32_t rtW = 0, rtH = 0;
		uint32_t passSamples = 1;
		if ( dev->boundRT[0] && dev->boundRT[0]->mtlTex )
			passSamples = std::max( 1u, dev->boundRT[0]->sampleCount );
		else if ( dev->boundDS && dev->boundDS->mtlTex )
			passSamples = std::max( 1u, dev->boundDS->sampleCount );

		dev->encSRGBWrite = ( dev->boundRT[0] && dev->boundRT[0]->isSrgbPrimary );

		for ( int i = 0; i < 4; ++i )
		{
			dev->encHasColor[i] = false;
			dev->encHasResolve[i] = false;
			dev->encRT[i] = nullptr;
			dev->encRTFmt[i] = MTLPixelFormatInvalid;

			BackendTexture *rt = dev->boundRT[i];
			if ( !rt || !rt->mtlTex )
				continue;

			uint32_t mip = std::min( dev->boundRTMip[i], rt->levels - 1 );
			uint32_t mw = std::max( 1u, rt->width >> mip );
			uint32_t mh = std::max( 1u, rt->height >> mip );
			if ( i == 0 ) { rtW = mw; rtH = mh; }
			else if ( mw != rtW || mh != rtH || rt->sampleCount != passSamples ) continue;

			MTLRenderPassColorAttachmentDescriptor *ca = rpd.colorAttachments[i];
			ca.texture = rt->mtlTex;
			ca.level = mip;
			uint32_t effFace = 0;
			if ( rt->kind == 1 )
			{
				effFace = dev->boundRTFace[i] % 6;
				ca.slice = effFace;
			}
			else if ( rt->kind == 2 )
			{
				effFace = dev->boundRTFace[i];
				ca.depthPlane = effFace;
			}
			else
			{
				ca.slice = 0;
			}

			ca.loadAction = clearColor ? MTLLoadActionClear : MTLLoadActionLoad;
			ca.storeAction = MTLStoreActionUnknown;
			if ( rt->sampleCount > 1 && rt->resolveTex != nil && mip == 0 && rt->kind == 0 )
			{
				ca.resolveTexture = rt->resolveTex;
				ca.resolveLevel = 0;
				ca.resolveSlice = 0;
				dev->encHasResolve[i] = true;
			}
			rt->resolveTexValid = false;
			rt->writeSeq++;
			rt->copiedFromTexId = 0;
			rt->lastGpuCmdSeq = dev->currentCmdSeq;

			dev->encHasColor[i] = true;
			dev->encRT[i] = rt;
			dev->encRTFace[i] = effFace;
			dev->encRTMip[i] = mip;
			dev->encRTFmt[i] = rt->mtlFormat;

			if ( clearColor )
			{
				if ( rt->isSrgbPrimary )
					ca.clearColor = MTLClearColorMake( SrgbToLinearScalar( r ), SrgbToLinearScalar( g ), SrgbToLinearScalar( b ), a );
				else
					ca.clearColor = MTLClearColorMake( r, g, b, a );
			}
		}

		dev->encHasDepth = false;
		dev->encHasStencil = false;
		dev->encDS = nullptr;
		dev->encDSFmt = MTLPixelFormatInvalid;
		dev->encPassSamples = passSamples;
		dev->encRTW = rtW;
		dev->encRTH = rtH;

		if ( dev->boundDS && dev->boundDS->mtlTex )
		{
			BackendTexture *ds = dev->boundDS;
			bool sizeOk = ( ( rtW == 0 && rtH == 0 ) || ( ds->width == rtW && ds->height == rtH ) ) && ( ds->sampleCount == passSamples );
			if ( sizeOk )
			{
				if ( rtW == 0 && rtH == 0 )
				{
					dev->encRTW = ds->width;
					dev->encRTH = ds->height;
				}
				rpd.depthAttachment.texture = ds->mtlTex;
				rpd.depthAttachment.loadAction = clearDepth ? MTLLoadActionClear : MTLLoadActionLoad;
				rpd.depthAttachment.storeAction = MTLStoreActionUnknown;
				if ( clearDepth )
					rpd.depthAttachment.clearDepth = std::max( 0.0, std::min( 1.0, (double)z ) );

				dev->encHasDepth = true;
				dev->encDS = ds;
				dev->encDSFmt = ds->mtlFormat;
				ds->lastGpuCmdSeq = dev->currentCmdSeq;

				if ( IsStencilFmt( ds->fmt ) )
				{
					rpd.stencilAttachment.texture = ds->mtlTex;
					rpd.stencilAttachment.loadAction = clearStencil ? MTLLoadActionClear : MTLLoadActionLoad;
					rpd.stencilAttachment.storeAction = MTLStoreActionUnknown;
					if ( clearStencil )
						rpd.stencilAttachment.clearStencil = s & 0xFFu;
					dev->encHasStencil = true;
				}
			}
		}

		if ( !dev->boundRT[0] && !dev->boundDS )
			return;

		rpd.visibilityResultBuffer = dev->visBuf[dev->frameIndex];

		id<MTLRenderCommandEncoder> enc = [dev->cmdBuf renderCommandEncoderWithDescriptor:rpd];
		if ( !enc )
			return;

		dev->renderEnc = MTL_RETAIN( enc );
		ResetEncoderStateCache( dev );
		[dev->renderEnc setFrontFacingWinding:MTLWindingClockwise];
		[dev->renderEnc setVertexBuffer:dev->dummyZeroVB offset:0 atIndex:4];
		if ( dev->statsEnabled )
		{
			dev->statsRenderPasses++;
			if ( passSamples > 1 )
				dev->statsMsaaPasses++;
		}
		ApplyViewportAndScissor( dev );
		if ( dev->activeOcclusionSlot >= 0 )
		{
			[dev->renderEnc setVisibilityResultMode:MTLVisibilityResultModeCounting
			                                 offset:(NSUInteger)dev->activeOcclusionSlot * sizeof( uint64_t )];
		}
	}
}

static void EnsureRenderEncoder( BackendDevice *dev )
{
	if ( dev->renderEnc && !RenderEncoderMatchesBoundTargets( dev ) )
		EndRenderEncoder( dev, false, false, false, BRK_SETRT );
	if ( !dev->renderEnc )
		BeginRenderEncoder( dev, false, 0, 0, 0, 0, false, 1.0f, false, 0 );
	else if ( dev->vpScissorDirty )
		ApplyViewportAndScissor( dev );
}

// -----------------------------------------------------------------------------
// Stretch / Blit Helper Shader
// -----------------------------------------------------------------------------

static bool EnsureStretchShader( BackendDevice *dev )
{
	if ( dev->stretchVS && dev->stretchPS && dev->stretchMSPS && dev->presentPS && dev->presentMSPS &&
	     dev->presentSrgbPS && dev->presentSrgbIdPS && dev->presentIdPS && dev->clearDSVS && dev->clearColorPS )
		return true;

	@autoreleasepool
	{
		static const char *kStretchMSL =
			"#include <metal_stdlib>\n"
			"using namespace metal;\n"
			"struct StretchUniforms { float4 uvRect; };\n"
			"struct StretchOut { float4 pos [[position]]; float2 uv; };\n"
			"vertex StretchOut stretch_vs(uint vid [[vertex_id]], constant StretchUniforms &u [[buffer(0)]]) {\n"
			"    float2 corners[4] = { float2(-1.0f, 1.0f), float2(1.0f, 1.0f), float2(-1.0f, -1.0f), float2(1.0f, -1.0f) };\n"
			"    float2 tcs[4] = { float2(u.uvRect.x, u.uvRect.y), float2(u.uvRect.z, u.uvRect.y), float2(u.uvRect.x, u.uvRect.w), float2(u.uvRect.z, u.uvRect.w) };\n"
			"    StretchOut out;\n"
			"    out.pos = float4(corners[vid], 0.0f, 1.0f);\n"
			"    out.uv = tcs[vid];\n"
			"    return out;\n"
			"}\n"
			"vertex float4 clear_ds_vs(uint vid [[vertex_id]], constant float &clearZ [[buffer(0)]]) {\n"
			"    float2 pos[3] = { float2(-1.0f, -1.0f), float2(3.0f, -1.0f), float2(-1.0f, 3.0f) };\n"
			"    return float4(pos[vid], clearZ, 1.0f);\n"
			"}\n"
			"struct ClearColorOut { float4 c0 [[color(0)]]; float4 c1 [[color(1)]]; float4 c2 [[color(2)]]; float4 c3 [[color(3)]]; };\n"
			"fragment ClearColorOut clear_color_ps(constant float4 &col [[buffer(0)]]) {\n"
			"    ClearColorOut o;\n"
			"    o.c0 = col; o.c1 = col; o.c2 = col; o.c3 = col;\n"
			"    return o;\n"
			"}\n"
			"static inline float4 sample_ms(texture2d_ms<float> tex, float2 uv) {\n"
			"    uint w = max(1u, tex.get_width());\n"
			"    uint h = max(1u, tex.get_height());\n"
			"    uint2 coord = uint2(clamp(uv * float2(float(w), float(h)), float2(0.0f), float2(float(w - 1), float(h - 1))));\n"
			"    uint n = max(1u, tex.get_num_samples());\n"
			"    float4 acc = float4(0.0f);\n"
			"    for (uint s = 0; s < n; ++s) acc += tex.read(coord, s);\n"
			"    return acc / float(n);\n"
			"}\n"
			"static inline float3 linear_to_srgb3(float3 c) {\n"
			"    float3 x = clamp(c, 0.0f, 1.0f);\n"
			"    float3 lo = x * 12.92f;\n"
			"    float3 hi = 1.055f * pow(x, float3(1.0f / 2.4f)) - 0.055f;\n"
			"    return select(hi, lo, x <= float3(0.0031308f));\n"
			"}\n"
			"static inline float4 apply_gamma(float4 c, texture2d<float> lut, sampler lutSamp) {\n"
			"    float3 sc = (clamp(c.rgb, 0.0f, 1.0f) * 255.0f + 0.5f) * (1.0f / 256.0f);\n"
			"    float r = lut.sample(lutSamp, float2(sc.r, 0.5f)).r;\n"
			"    float g = lut.sample(lutSamp, float2(sc.g, 0.5f)).g;\n"
			"    float b = lut.sample(lutSamp, float2(sc.b, 0.5f)).b;\n"
			"    return float4(r, g, b, c.a);\n"
			"}\n"
			"fragment float4 stretch_ps(StretchOut in [[stage_in]], texture2d<float> tex [[texture(0)]], sampler samp [[sampler(0)]]) {\n"
			"    return tex.sample(samp, in.uv);\n"
			"}\n"
			"fragment float4 stretch_ms_ps(StretchOut in [[stage_in]], texture2d_ms<float> tex [[texture(0)]]) {\n"
			"    return sample_ms(tex, in.uv);\n"
			"}\n"
			"fragment float4 present_ps(StretchOut in [[stage_in]], texture2d<float> tex [[texture(0)]], sampler samp [[sampler(0)]], texture2d<float> lut [[texture(1)]], sampler lutSamp [[sampler(1)]]) {\n"
			"    return apply_gamma(tex.sample(samp, in.uv), lut, lutSamp);\n"
			"}\n"
			"fragment float4 present_ms_ps(StretchOut in [[stage_in]], texture2d_ms<float> tex [[texture(0)]], texture2d<float> lut [[texture(1)]], sampler lutSamp [[sampler(1)]]) {\n"
			"    return apply_gamma(sample_ms(tex, in.uv), lut, lutSamp);\n"
			"}\n"
			"fragment float4 present_srgb_ps(StretchOut in [[stage_in]], texture2d<float> tex [[texture(0)]], sampler samp [[sampler(0)]], texture2d<float> lut [[texture(1)]], sampler lutSamp [[sampler(1)]]) {\n"
			"    float4 c = tex.sample(samp, in.uv);\n"
			"    return apply_gamma(float4(linear_to_srgb3(c.rgb), c.a), lut, lutSamp);\n"
			"}\n"
			"fragment float4 present_srgb_id_ps(StretchOut in [[stage_in]], texture2d<float> tex [[texture(0)]], sampler samp [[sampler(0)]]) {\n"
			"    float4 c = tex.sample(samp, in.uv);\n"
			"    return float4(linear_to_srgb3(c.rgb), c.a);\n"
			"}\n"
			"fragment float4 present_id_ps(StretchOut in [[stage_in]], texture2d<float> tex [[texture(0)]], sampler samp [[sampler(0)]]) {\n"
			"    return tex.sample(samp, in.uv);\n"
			"}\n";

		NSError *err = nil;
		NSString *src = [NSString stringWithUTF8String:kStretchMSL];
		id<MTLLibrary> lib = [dev->device newLibraryWithSource:src options:nil error:&err];
		if ( !lib )
			return false;

		dev->stretchLib = lib;
		dev->stretchVS = [lib newFunctionWithName:@"stretch_vs"];
		dev->stretchPS = [lib newFunctionWithName:@"stretch_ps"];
		dev->stretchMSPS = [lib newFunctionWithName:@"stretch_ms_ps"];
		dev->presentPS = [lib newFunctionWithName:@"present_ps"];
		dev->presentMSPS = [lib newFunctionWithName:@"present_ms_ps"];
		dev->presentSrgbPS = [lib newFunctionWithName:@"present_srgb_ps"];
		dev->presentSrgbIdPS = [lib newFunctionWithName:@"present_srgb_id_ps"];
		dev->presentIdPS = [lib newFunctionWithName:@"present_id_ps"];
		dev->clearDSVS = [lib newFunctionWithName:@"clear_ds_vs"];
		dev->clearColorPS = [lib newFunctionWithName:@"clear_color_ps"];

		for ( int i = 0; i < 2; ++i )
		{
			MTLSamplerDescriptor *sd = [[[MTLSamplerDescriptor alloc] init] autorelease];
			sd.minFilter = i ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
			sd.magFilter = i ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
			sd.mipFilter = MTLSamplerMipFilterNotMipmapped;
			sd.sAddressMode = MTLSamplerAddressModeClampToEdge;
			sd.tAddressMode = MTLSamplerAddressModeClampToEdge;
			dev->stretchSamplers[i] = [dev->device newSamplerStateWithDescriptor:sd];
		}
		return dev->stretchVS && dev->stretchPS && dev->stretchMSPS && dev->presentPS && dev->presentMSPS &&
		       dev->presentSrgbPS && dev->presentSrgbIdPS && dev->presentIdPS && dev->clearDSVS && dev->clearColorPS;
	}
}

static id<MTLRenderPipelineState> GetClearDSPSO( BackendDevice *dev, bool writeColor = false )
{
	if ( !dev )
		return nil;

	ClearDSPSOKey key;
	std::memset( &key, 0, sizeof( key ) );
	for ( int i = 0; i < 4; ++i )
		key.rtFormats[i] = dev->encHasColor[i] ? (uint32_t)dev->encRTFmt[i] : 0u;
	key.dsFormat = dev->encHasDepth ? (uint32_t)dev->encDSFmt : 0u;
	key.hasStencil = ( dev->encHasDepth && dev->encHasStencil ) ? 1u : 0u;
	key.sampleCount = (uint8_t)std::max( 1u, dev->encPassSamples );
	key.writeColor = writeColor ? 1u : 0u;

	auto it = dev->clearDSPSOCache.find( key );
	if ( it != dev->clearDSPSOCache.end() )
		return it->second;

	if ( !EnsureStretchShader( dev ) )
		return nil;

	@autoreleasepool
	{
		MTLRenderPipelineDescriptor *desc = [[[MTLRenderPipelineDescriptor alloc] init] autorelease];
		desc.vertexFunction = dev->clearDSVS;
		desc.fragmentFunction = writeColor ? dev->clearColorPS : nil;
		desc.rasterSampleCount = key.sampleCount;
		for ( int i = 0; i < 4; ++i )
		{
			if ( key.rtFormats[i] != 0 )
			{
				desc.colorAttachments[i].pixelFormat = (MTLPixelFormat)key.rtFormats[i];
				desc.colorAttachments[i].writeMask = writeColor ? MTLColorWriteMaskAll : MTLColorWriteMaskNone;
			}
		}
		desc.depthAttachmentPixelFormat = ( key.dsFormat != 0 ) ? (MTLPixelFormat)key.dsFormat : MTLPixelFormatInvalid;
		desc.stencilAttachmentPixelFormat = ( key.hasStencil && key.dsFormat != 0 ) ? (MTLPixelFormat)key.dsFormat : MTLPixelFormatInvalid;

		NSError *err = nil;
		id<MTLRenderPipelineState> pso = [dev->device newRenderPipelineStateWithDescriptor:desc error:&err];
		if ( pso )
			dev->clearDSPSOCache[key] = pso;
		return pso;
	}
}

static id<MTLDepthStencilState> GetClearDSS( BackendDevice *dev, bool depthWrite, bool stencilWrite )
{
	uint32_t idx = ( depthWrite ? 1u : 0u ) | ( stencilWrite ? 2u : 0u );
	if ( dev->clearDSS[idx] )
		return dev->clearDSS[idx];

	@autoreleasepool
	{
		MTLDepthStencilDescriptor *desc = [[[MTLDepthStencilDescriptor alloc] init] autorelease];
		desc.depthCompareFunction = MTLCompareFunctionAlways;
		desc.depthWriteEnabled = depthWrite ? YES : NO;
		if ( stencilWrite )
		{
			MTLStencilDescriptor *st = [[[MTLStencilDescriptor alloc] init] autorelease];
			st.stencilCompareFunction = MTLCompareFunctionAlways;
			st.stencilFailureOperation = MTLStencilOperationKeep;
			st.depthFailureOperation = MTLStencilOperationKeep;
			st.depthStencilPassOperation = MTLStencilOperationReplace;
			st.readMask = 0xFFu;
			st.writeMask = 0xFFu;
			desc.frontFaceStencil = st;
			desc.backFaceStencil = st;
		}
		dev->clearDSS[idx] = [dev->device newDepthStencilStateWithDescriptor:desc];
		return dev->clearDSS[idx];
	}
}

static id<MTLRenderPipelineState> GetStretchPSO( BackendDevice *dev, MTLPixelFormat fmt, uint32_t dstSamples = 1, uint32_t mode = 0 )
{
	dstSamples = std::max( 1u, dstSamples );
	uint64_t key = (uint64_t)fmt | ( (uint64_t)dstSamples << 32 ) | ( (uint64_t)mode << 40 );
	auto it = dev->stretchPSOCache.find( key );
	if ( it != dev->stretchPSOCache.end() )
		return it->second;

	if ( !EnsureStretchShader( dev ) )
		return nil;

	id<MTLFunction> fs = dev->stretchPS;
	if ( mode == 1 ) fs = dev->stretchMSPS;
	else if ( mode == 2 ) fs = dev->presentPS;
	else if ( mode == 3 ) fs = dev->presentMSPS;
	else if ( mode == 4 ) fs = dev->presentSrgbPS;
	else if ( mode == 5 ) fs = dev->presentSrgbIdPS;
	else if ( mode == 6 ) fs = dev->presentIdPS;

	@autoreleasepool
	{
		MTLRenderPipelineDescriptor *desc = [[[MTLRenderPipelineDescriptor alloc] init] autorelease];
		desc.vertexFunction = dev->stretchVS;
		desc.fragmentFunction = fs;
		desc.rasterSampleCount = dstSamples;
		desc.colorAttachments[0].pixelFormat = fmt;
		NSError *err = nil;
		id<MTLRenderPipelineState> pso = [dev->device newRenderPipelineStateWithDescriptor:desc error:&err];
		if ( pso )
			dev->stretchPSOCache[key] = pso;
		return pso;
	}
}

// -----------------------------------------------------------------------------
// State Caches
// -----------------------------------------------------------------------------

static id<MTLRenderPipelineState> GetOrCreatePSO( BackendDevice *dev, const PipelineStateDesc &d )
{
	if ( !d.vs || !d.ps || !d.vs->function || !d.ps->function )
		return nil;

	PSOKey key;
	std::memset( &key, 0, sizeof( key ) );
	key.vsId = d.vs->shaderId;
	key.psId = d.ps->shaderId;
	key.declHash = d.declHash;
	key.streamHash = ( d.streamStrides && d.streamCount )
		? HashBytes( d.streamStrides, d.streamCount * sizeof( uint32_t ) )
		: 0;

	uint32_t rtW = 0, rtH = 0;
	uint32_t passSamples = 1;
	if ( d.rt[0] && d.rt[0]->mtlTex )
		passSamples = std::max( 1u, d.rt[0]->sampleCount );
	else if ( d.ds && d.ds->mtlTex )
		passSamples = std::max( 1u, d.ds->sampleCount );

	for ( int i = 0; i < 4; ++i )
	{
		if ( d.rt[i] && d.rt[i]->mtlTex )
		{
			uint32_t mip = std::min( d.rtMip[i], d.rt[i]->levels - 1 );
			uint32_t mw = std::max( 1u, d.rt[i]->width >> mip );
			uint32_t mh = std::max( 1u, d.rt[i]->height >> mip );
			if ( i == 0 )
			{
				rtW = mw; rtH = mh;
				key.rtFormats[i] = (uint32_t)d.rt[i]->mtlFormat;
			}
			else if ( mw == rtW && mh == rtH && d.rt[i]->sampleCount == passSamples )
			{
				key.rtFormats[i] = (uint32_t)d.rt[i]->mtlFormat;
			}
		}
		key.colorMask[i] = (uint8_t)( d.colorWriteMask[i] & 0xFu );
	}

	if ( d.ds && d.ds->mtlTex )
	{
		bool sizeOk = ( ( rtW == 0 && rtH == 0 ) || ( d.ds->width == rtW && d.ds->height == rtH ) ) && ( d.ds->sampleCount == passSamples );
		if ( sizeOk )
			key.dsFormat = (uint32_t)d.ds->mtlFormat;
	}

	key.blendEnable = d.blendEnable ? 1 : 0;
	key.srcBlend = (uint8_t)d.srcBlend;
	key.dstBlend = (uint8_t)d.dstBlend;
	key.blendOp = (uint8_t)d.blendOp;
	key.sepAlpha = d.separateAlphaBlend ? 1 : 0;
	key.srcBlendAlpha = (uint8_t)d.srcBlendAlpha;
	key.dstBlendAlpha = (uint8_t)d.dstBlendAlpha;
	key.blendOpAlpha = (uint8_t)d.blendOpAlpha;
	const bool effectiveATOC = d.alphaToCoverage && ( passSamples > 1 ) && ( key.rtFormats[0] != 0 );
	key.alphaToCoverage = effectiveATOC ? 1 : 0;
	key.sampleCount = (uint8_t)passSamples;

	if ( dev->hasLastPSOKey && key == dev->lastPSOKey )
		return dev->lastPSO;

	auto it = dev->psoCache.find( key );
	if ( it != dev->psoCache.end() )
	{
		dev->hasLastPSOKey = true;
		dev->lastPSOKey = key;
		dev->lastPSO = it->second;
		return it->second;
	}

	@autoreleasepool
	{
		MTLRenderPipelineDescriptor *desc = [[[MTLRenderPipelineDescriptor alloc] init] autorelease];
		desc.vertexFunction = d.vs->function;
		desc.fragmentFunction = d.ps->function;
		desc.alphaToCoverageEnabled = effectiveATOC ? YES : NO;
		desc.rasterSampleCount = passSamples;

		MTLVertexDescriptor *vdesc = [MTLVertexDescriptor vertexDescriptor];
		uint32_t usedStreams = 0;
		uint32_t boundAttribs = 0;

		for ( uint32_t i = 0; i < d.attribCount; ++i )
		{
			const VertexAttribBinding &ab = d.attribs[i];
			if ( ab.attrIndex >= 16 || ab.stream >= 4 )
				continue;
			if ( !( d.vs->meta.vtxAttribMask & ( 1u << ab.attrIndex ) ) )
				continue;
			vdesc.attributes[ab.attrIndex].format = D3DDeclTypeToMTL( ab.declType );
			vdesc.attributes[ab.attrIndex].offset = ab.offset;
			vdesc.attributes[ab.attrIndex].bufferIndex = ab.stream;
			usedStreams |= ( 1u << ab.stream );
			boundAttribs |= ( 1u << ab.attrIndex );
		}

		for ( uint32_t s = 0; s < 4; ++s )
		{
			if ( !( usedStreams & ( 1u << s ) ) )
				continue;
			uint32_t stride = ( d.streamStrides && s < d.streamCount ) ? d.streamStrides[s] : 0;
			if ( stride > 0 )
			{
				vdesc.layouts[s].stride = stride;
				vdesc.layouts[s].stepFunction = MTLVertexStepFunctionPerVertex;
				vdesc.layouts[s].stepRate = 1;
			}
			else
			{
				vdesc.layouts[s].stride = 16;
				vdesc.layouts[s].stepFunction = MTLVertexStepFunctionConstant;
				vdesc.layouts[s].stepRate = 0;
			}
		}

		// Provide fallback constant zero attribute for any VS input not present in vertex decl
		uint32_t missingAttribs = d.vs->meta.vtxAttribMask & ~boundAttribs;
		if ( missingAttribs != 0 )
		{
			for ( uint32_t a = 0; a < 16; ++a )
			{
				if ( !( missingAttribs & ( 1u << a ) ) )
					continue;
				vdesc.attributes[a].format = MTLVertexFormatFloat4;
				vdesc.attributes[a].offset = 0;
				vdesc.attributes[a].bufferIndex = 4;
			}
			vdesc.layouts[4].stride = 16;
			vdesc.layouts[4].stepFunction = MTLVertexStepFunctionConstant;
			vdesc.layouts[4].stepRate = 0;
		}

		desc.vertexDescriptor = vdesc;

		for ( int i = 0; i < 4; ++i )
		{
			if ( key.rtFormats[i] == 0 )
				continue;
			MTLRenderPipelineColorAttachmentDescriptor *ca = desc.colorAttachments[i];
			ca.pixelFormat = (MTLPixelFormat)key.rtFormats[i];

			MTLColorWriteMask mask = MTLColorWriteMaskNone;
			if ( d.colorWriteMask[i] & 1u ) mask |= MTLColorWriteMaskRed;
			if ( d.colorWriteMask[i] & 2u ) mask |= MTLColorWriteMaskGreen;
			if ( d.colorWriteMask[i] & 4u ) mask |= MTLColorWriteMaskBlue;
			if ( d.colorWriteMask[i] & 8u ) mask |= MTLColorWriteMaskAlpha;
			ca.writeMask = mask;

			ca.blendingEnabled = d.blendEnable ? YES : NO;
			if ( d.blendEnable )
			{
				ca.rgbBlendOperation = D3DBlendOpToMTL( d.blendOp );
				ca.sourceRGBBlendFactor = D3DBlendFactorToMTL( d.srcBlend );
				ca.destinationRGBBlendFactor = D3DBlendFactorToMTL( d.dstBlend );
				if ( d.separateAlphaBlend )
				{
					ca.alphaBlendOperation = D3DBlendOpToMTL( d.blendOpAlpha );
					ca.sourceAlphaBlendFactor = D3DBlendFactorToMTL( d.srcBlendAlpha );
					ca.destinationAlphaBlendFactor = D3DBlendFactorToMTL( d.dstBlendAlpha );
				}
				else
				{
					ca.alphaBlendOperation = ca.rgbBlendOperation;
					ca.sourceAlphaBlendFactor = ca.sourceRGBBlendFactor;
					ca.destinationAlphaBlendFactor = ca.destinationRGBBlendFactor;
				}
			}
		}

		if ( key.dsFormat != 0 )
		{
			desc.depthAttachmentPixelFormat = (MTLPixelFormat)key.dsFormat;
			if ( d.ds && IsStencilFmt( d.ds->fmt ) )
				desc.stencilAttachmentPixelFormat = (MTLPixelFormat)key.dsFormat;
		}

		NSError *err = nil;
		id<MTLRenderPipelineState> pso = [dev->device newRenderPipelineStateWithDescriptor:desc error:&err];
		if ( !pso )
		{
			std::fprintf( stderr, "[togl_metal] PSO creation failed: %s\n",
				err ? [[err localizedDescription] UTF8String] : "unknown" );
			return nil;
		}
		dev->psoCache[key] = pso; // owns +1 ref
		dev->hasLastPSOKey = true;
		dev->lastPSOKey = key;
		dev->lastPSO = pso;
		return pso;
	}
}

static id<MTLDepthStencilState> GetOrCreateDepthStencil( BackendDevice *dev, const PipelineStateDesc &d )
{
	bool hasDS = ( d.ds != nullptr && d.ds->mtlTex != nullptr );
	bool zEn = hasDS && d.zEnable;
	bool zWr = zEn && d.zWriteEnable;
	bool stEn = hasDS && IsStencilFmt( d.ds->fmt ) && d.stencilEnable;

	uint64_t key = ( zEn ? 1ULL : 0ULL )
		| ( zWr ? 2ULL : 0ULL )
		| ( (uint64_t)( d.zFunc & 0xFu ) << 2 )
		| ( stEn ? ( 1ULL << 6 ) : 0ULL )
		| ( d.twoSidedStencil ? ( 1ULL << 7 ) : 0ULL )
		| ( (uint64_t)( d.stencilFunc & 0xFu ) << 8 )
		| ( (uint64_t)( d.stencilFail & 0xFu ) << 12 )
		| ( (uint64_t)( d.stencilZFail & 0xFu ) << 16 )
		| ( (uint64_t)( d.stencilPass & 0xFu ) << 20 )
		| ( (uint64_t)( d.stencilReadMask & 0xFFu ) << 24 )
		| ( (uint64_t)( d.stencilWriteMask & 0xFFu ) << 32 )
		| ( (uint64_t)( d.ccwStencilFunc & 0xFu ) << 40 )
		| ( (uint64_t)( d.ccwStencilFail & 0xFu ) << 44 )
		| ( (uint64_t)( d.ccwStencilZFail & 0xFu ) << 48 )
		| ( (uint64_t)( d.ccwStencilPass & 0xFu ) << 52 );

	if ( dev->hasLastDSSKey && key == dev->lastDSSKey )
		return dev->lastDSS;

	auto it = dev->dsCache.find( key );
	if ( it != dev->dsCache.end() )
	{
		dev->hasLastDSSKey = true;
		dev->lastDSSKey = key;
		dev->lastDSS = it->second;
		return it->second;
	}

	@autoreleasepool
	{
		MTLDepthStencilDescriptor *desc = [[[MTLDepthStencilDescriptor alloc] init] autorelease];
		desc.depthCompareFunction = zEn ? D3DCmpToMTL( d.zFunc ) : MTLCompareFunctionAlways;
		desc.depthWriteEnabled = zWr ? YES : NO;

		if ( stEn )
		{
			MTLStencilDescriptor *front = [[[MTLStencilDescriptor alloc] init] autorelease];
			front.stencilCompareFunction = D3DCmpToMTL( d.stencilFunc );
			front.stencilFailureOperation = D3DStencilOpToMTL( d.stencilFail );
			front.depthFailureOperation = D3DStencilOpToMTL( d.stencilZFail );
			front.depthStencilPassOperation = D3DStencilOpToMTL( d.stencilPass );
			front.readMask = d.stencilReadMask & 0xFFu;
			front.writeMask = d.stencilWriteMask & 0xFFu;
			desc.frontFaceStencil = front;

			if ( d.twoSidedStencil )
			{
				MTLStencilDescriptor *back = [[[MTLStencilDescriptor alloc] init] autorelease];
				back.stencilCompareFunction = D3DCmpToMTL( d.ccwStencilFunc );
				back.stencilFailureOperation = D3DStencilOpToMTL( d.ccwStencilFail );
				back.depthFailureOperation = D3DStencilOpToMTL( d.ccwStencilZFail );
				back.depthStencilPassOperation = D3DStencilOpToMTL( d.ccwStencilPass );
				back.readMask = front.readMask;
				back.writeMask = front.writeMask;
				desc.backFaceStencil = back;
			}
			else
			{
				desc.backFaceStencil = front;
			}
		}

		id<MTLDepthStencilState> dss = [dev->device newDepthStencilStateWithDescriptor:desc];
		dev->dsCache[key] = dss; // owns +1 ref
		dev->hasLastDSSKey = true;
		dev->lastDSSKey = key;
		dev->lastDSS = dss;
		return dss;
	}
}

static id<MTLSamplerState> GetOrCreateSampler( BackendDevice *dev, const SamplerBindingDesc &s )
{
	uint32_t effAniso = ( s.minFilter == 3 || s.magFilter == 3 )
		? std::min<uint32_t>( 16u, std::max<uint32_t>( 1u, s.maxAniso ) )
		: 1u;
	uint64_t key = ( (uint64_t)( s.addressU & 3u ) )
		| ( (uint64_t)( s.addressV & 3u ) << 2 )
		| ( (uint64_t)( s.addressW & 3u ) << 4 )
		| ( (uint64_t)( s.minFilter & 3u ) << 6 )
		| ( (uint64_t)( s.magFilter & 3u ) << 8 )
		| ( (uint64_t)( s.mipFilter & 3u ) << 10 )
		| ( (uint64_t)( effAniso & 0x1Fu ) << 12 )
		| ( (uint64_t)( s.maxMipLevel & 0xFu ) << 17 )
		| ( (uint64_t)( s.borderColor ? 1u : 0u ) << 21 );

	auto it = dev->samplerCache.find( key );
	if ( it != dev->samplerCache.end() )
		return it->second;

	@autoreleasepool
	{
		MTLSamplerDescriptor *sd = [[[MTLSamplerDescriptor alloc] init] autorelease];
		sd.sAddressMode = D3DAddressToMTL( s.addressU );
		sd.tAddressMode = D3DAddressToMTL( s.addressV );
		sd.rAddressMode = D3DAddressToMTL( s.addressW );
		sd.minFilter = ( s.minFilter >= 2 ) ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
		sd.magFilter = ( s.magFilter >= 2 ) ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
		if ( s.mipFilter == 0 ) sd.mipFilter = MTLSamplerMipFilterNotMipmapped;
		else if ( s.mipFilter == 1 ) sd.mipFilter = MTLSamplerMipFilterNearest;
		else sd.mipFilter = MTLSamplerMipFilterLinear;
		sd.maxAnisotropy = (NSUInteger)effAniso;
		sd.lodMinClamp = (float)s.maxMipLevel;
		sd.borderColor = ( s.borderColor == 0 ) ? MTLSamplerBorderColorTransparentBlack : MTLSamplerBorderColorOpaqueWhite;

		id<MTLSamplerState> ss = [dev->device newSamplerStateWithDescriptor:sd];
		dev->samplerCache[key] = ss; // owns +1 ref
		return ss;
	}
}

static void BindStageTextureAndSampler(
	BackendDevice *dev,
	id<MTLRenderCommandEncoder> enc,
	bool isVertexStage,
	uint32_t slot,
	uint8_t samplerType,
	BackendTexture *t,
	const SamplerBindingDesc &sampDesc )
{
	id<MTLTexture> mtlTex = nil;
	if ( t )
	{
		if ( t->sampleCount > 1 && t->resolveTex )
		{
			mtlTex = t->resolveTex;
		}
		else if ( t->isSrgbPrimary )
		{
			mtlTex = sampDesc.srgb ? t->mtlTex : ( t->linearTex ? t->linearTex : t->mtlTex );
		}
		else
		{
			mtlTex = ( sampDesc.srgb && t->srgbTex ) ? t->srgbTex : t->mtlTex;
		}
		t->lastGpuCmdSeq = dev->currentCmdSeq;
	}
	else
	{
		if ( samplerType == 1 ) mtlTex = dev->dummyTexCube;
		else if ( samplerType == 2 ) mtlTex = dev->dummyTex3D;
		else mtlTex = dev->dummyTex2D;
	}

	if ( mtlTex )
	{
		if ( samplerType == 1 && mtlTex.textureType != MTLTextureTypeCube )
			mtlTex = dev->dummyTexCube;
		else if ( samplerType == 2 && mtlTex.textureType != MTLTextureType3D )
			mtlTex = dev->dummyTex3D;
		else if ( samplerType == 0 && mtlTex.textureType != MTLTextureType2D )
			mtlTex = dev->dummyTex2D;
	}

	SamplerBindingDesc effSamp = sampDesc;
	if ( t && t->isDS )
	{
		effSamp.minFilter = 1;
		effSamp.magFilter = 1;
		effSamp.mipFilter = 0;
	}
	id<MTLSamplerState> mtlSamp = GetOrCreateSampler( dev, effSamp );

	if ( isVertexStage )
	{
		if ( mtlTex != dev->encBoundVSTex[slot] )
		{
			[enc setVertexTexture:mtlTex atIndex:(NSUInteger)slot];
			dev->encBoundVSTex[slot] = mtlTex;
		}
		if ( mtlSamp != dev->encBoundVSSamp[slot] )
		{
			[enc setVertexSamplerState:mtlSamp atIndex:(NSUInteger)slot];
			dev->encBoundVSSamp[slot] = mtlSamp;
		}
	}
	else
	{
		if ( mtlTex != dev->encBoundPSTex[slot] )
		{
			[enc setFragmentTexture:mtlTex atIndex:(NSUInteger)slot];
			dev->encBoundPSTex[slot] = mtlTex;
		}
		if ( mtlSamp != dev->encBoundPSSamp[slot] )
		{
			[enc setFragmentSamplerState:mtlSamp atIndex:(NSUInteger)slot];
			dev->encBoundPSSamp[slot] = mtlSamp;
		}
	}
}

static bool BindCommonDrawState(
	BackendDevice *dev,
	const PipelineStateDesc &psoDesc,
	const BackendVSUniforms &vsU,
	const BackendPSUniforms &psU,
	BackendBuffer *const vbs[4],
	const uint32_t vbOffsets[4],
	BackendTexture *const textures[16],
	const SamplerBindingDesc samplers[16],
	BackendTexture *const vertexTextures[4],
	const SamplerBindingDesc vertexSamplers[4],
	bool bindStreamBuffers )
{
	if ( !psoDesc.vs || !psoDesc.ps )
		return false;

	EnsureRenderEncoder( dev );
	if ( !dev->renderEnc )
		return false;

	id<MTLRenderPipelineState> pso = GetOrCreatePSO( dev, psoDesc );
	if ( !pso )
		return false;

	id<MTLRenderCommandEncoder> enc = dev->renderEnc;
	if ( pso != dev->encBoundPSO )
	{
		[enc setRenderPipelineState:pso];
		dev->encBoundPSO = pso;
	}

	id<MTLDepthStencilState> dss = GetOrCreateDepthStencil( dev, psoDesc );
	if ( dss && dss != dev->encBoundDSS )
	{
		[enc setDepthStencilState:dss];
		dev->encBoundDSS = dss;
	}
	uint32_t sRef = psoDesc.stencilRef & 0xFFu;
	if ( sRef != dev->encBoundStencilRef )
	{
		[enc setStencilReferenceValue:sRef];
		dev->encBoundStencilRef = sRef;
	}

	uint32_t effCull = ( psoDesc.cullMode == 1 || psoDesc.cullMode == 2 ) ? psoDesc.cullMode : 3u;
	if ( effCull != dev->encBoundCull )
	{
		if ( effCull == 1 )      [enc setCullMode:MTLCullModeNone];
		else if ( effCull == 2 ) [enc setCullMode:MTLCullModeFront];
		else                     [enc setCullMode:MTLCullModeBack];
		dev->encBoundCull = effCull;
	}
	uint32_t effFill = ( psoDesc.fillMode == 2 ) ? 2u : 3u;
	if ( effFill != dev->encBoundFill )
	{
		[enc setTriangleFillMode:( effFill == 2 ) ? MTLTriangleFillModeLines : MTLTriangleFillModeFill];
		dev->encBoundFill = effFill;
	}
	if ( !dev->encHasDepthBias || psoDesc.depthBias != dev->encBoundDepthBias || psoDesc.slopeScaledDepthBias != dev->encBoundSlopeBias )
	{
		[enc setDepthBias:psoDesc.depthBias slopeScale:psoDesc.slopeScaledDepthBias clamp:0.0f];
		dev->encHasDepthBias = true;
		dev->encBoundDepthBias = psoDesc.depthBias;
		dev->encBoundSlopeBias = psoDesc.slopeScaledDepthBias;
	}

	if ( !dev->encHasLastVS || std::memcmp( &dev->encLastVS, &vsU, sizeof( BackendVSUniforms ) ) != 0 )
	{
		uint32_t vsOff = 0;
		id<MTLBuffer> vsBuf = AllocUpload( dev, sizeof( BackendVSUniforms ), vsOff );
		std::memcpy( (uint8_t *)vsBuf.contents + vsOff, &vsU, sizeof( BackendVSUniforms ) );
		[enc setVertexBuffer:vsBuf offset:vsOff atIndex:8];
		dev->encLastVS = vsU;
		dev->encHasLastVS = true;
	}

	BackendPSUniforms effPS = psU;
	const bool effectiveATOC = psoDesc.alphaToCoverage
		&& psoDesc.rt[0] && psoDesc.rt[0]->mtlTex
		&& ( psoDesc.rt[0]->sampleCount > 1 );
	if ( effectiveATOC )
	{
		effPS.alphaTestEnable = 0u;
	}
	const bool isMod2xBlend = psoDesc.blendEnable
		&& ( ( psoDesc.srcBlend == 9u && psoDesc.dstBlend == 3u )
		  || ( psoDesc.srcBlend == 3u && psoDesc.dstBlend == 9u ) );
	const bool rtIsSrgb = ( dev->boundRT[0] && dev->boundRT[0]->isSrgbPrimary );
	if ( rtIsSrgb )
	{
		// Hardware sRGB RT handles linear->sRGB and linear blending when enabled.
		// When D3DRS_SRGBWRITEENABLE is disabled, mode 2 (sRGB->linear) cancels hardware
		// sRGB encode for opaque/alpha/1x-modulate draws, except for MOD2X blending
		// (DST_COLOR, SRC_COLOR) where neutral 0.5 must stay 0.5 to avoid dark halos.
		effPS.srgbWriteEnable = ( psoDesc.srgbWriteEnable || isMod2xBlend ) ? 0u : 2u;
	}
	else
	{
		// 1x linear 8-bit RT falls back to shader sRGB encode; float/non-sRGB RTs ignore
		// D3DRS_SRGBWRITEENABLE, and MOD2X blending keeps neutral 0.5 unencoded.
		const bool canSrgb = ( dev->boundRT[0] && dev->boundRT[0]->srgbTex != nil );
		effPS.srgbWriteEnable = ( psoDesc.srgbWriteEnable && canSrgb && !isMod2xBlend ) ? 1u : 0u;
	}
	if ( !dev->encHasLastPS || std::memcmp( &dev->encLastPS, &effPS, sizeof( BackendPSUniforms ) ) != 0 )
	{
		uint32_t psOff = 0;
		id<MTLBuffer> psBuf = AllocUpload( dev, sizeof( BackendPSUniforms ), psOff );
		std::memcpy( (uint8_t *)psBuf.contents + psOff, &effPS, sizeof( BackendPSUniforms ) );
		[enc setFragmentBuffer:psBuf offset:psOff atIndex:8];
		dev->encLastPS = effPS;
		dev->encHasLastPS = true;
	}

	if ( bindStreamBuffers )
	{
		for ( int s = 0; s < 4; ++s )
		{
			BackendBuffer *b = vbs[s];
			id<MTLBuffer> mtlVB = ( b && b->buffers[b->currentSlot] ) ? b->buffers[b->currentSlot] : nil;
			if ( mtlVB && ( mtlVB != dev->encBoundVB[s] || vbOffsets[s] != dev->encBoundVBOff[s] ) )
			{
				[enc setVertexBuffer:mtlVB offset:vbOffsets[s] atIndex:(NSUInteger)s];
				dev->encBoundVB[s] = mtlVB;
				dev->encBoundVBOff[s] = vbOffsets[s];
			}
		}
	}

	uint32_t vsMask = psoDesc.vs->meta.samplerMask;
	for ( int i = 0; i < 4; ++i )
	{
		if ( !( vsMask & ( 1u << i ) ) )
			continue;
		BindStageTextureAndSampler(
			dev, enc, true, (uint32_t)i, psoDesc.vs->meta.samplerTypes[i],
			vertexTextures ? vertexTextures[i] : nullptr,
			vertexSamplers[i] );
	}

	uint32_t sMask = psoDesc.ps->meta.samplerMask;
	for ( int i = 0; i < 16; ++i )
	{
		if ( !( sMask & ( 1u << i ) ) )
			continue;
		BindStageTextureAndSampler(
			dev, enc, false, (uint32_t)i, psoDesc.ps->meta.samplerTypes[i],
			textures[i], samplers[i] );
	}

	return true;
}

// -----------------------------------------------------------------------------
// Public C++ Interface
// -----------------------------------------------------------------------------

bool HasMetalDevice()
{
	@autoreleasepool
	{
		id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
		if ( !dev ) return false;
		MTL_RELEASE( dev );
		return true;
	}
}

bool SupportsMetalSampleCount( uint32_t sampleCount )
{
	if ( sampleCount <= 1 ) return true;
	@autoreleasepool
	{
		id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
		if ( !dev ) return false;
		bool ok = [dev supportsTextureSampleCount:(NSUInteger)sampleCount];
		MTL_RELEASE( dev );
		return ok;
	}
}

void GetAdapterInfo( char *descOut, size_t descCap, uint64_t *vramOut )
{
	@autoreleasepool
	{
		id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
		if ( descOut && descCap )
		{
			const char *name = dev ? [[dev name] UTF8String] : "Apple Metal GPU";
			std::snprintf( descOut, descCap, "%s", name ? name : "Apple Metal GPU" );
		}
		if ( vramOut )
		{
			*vramOut = dev ? (uint64_t)[dev recommendedMaxWorkingSetSize] : ( 512ULL * 1024ULL * 1024ULL );
		}
		if ( dev ) MTL_RELEASE( dev );
	}
}

void GetWindowDrawableSize( void *sdlWindow, int *wOut, int *hOut )
{
	int w = 0, h = 0;
	if ( sdlWindow )
	{
		SDL_Window *win = (SDL_Window *)sdlWindow;
		SDL_Metal_GetDrawableSize( win, &w, &h );
		if ( w <= 0 || h <= 0 )
			SDL_GetWindowSize( win, &w, &h );
	}
	if ( wOut ) *wOut = w;
	if ( hOut ) *hOut = h;
}

void GetDesktopDisplayModeInfo( int displayIndex, DisplayModeInfo *outMode )
{
	if ( !outMode ) return;
	SDL_DisplayMode dm;
	std::memset( &dm, 0, sizeof( dm ) );
	if ( SDL_GetDesktopDisplayMode( displayIndex, &dm ) != 0 )
	{
		if ( SDL_GetDesktopDisplayMode( 0, &dm ) != 0 )
		{
			outMode->width = 1920;
			outMode->height = 1080;
			outMode->refreshRate = 60;
			return;
		}
	}
	outMode->width = (uint32_t)std::max( 640, dm.w );
	outMode->height = (uint32_t)std::max( 480, dm.h );
	outMode->refreshRate = (uint32_t)( dm.refresh_rate > 0 ? dm.refresh_rate : 60 );
}

void EnumerateDisplayModes( int displayIndex, std::vector<DisplayModeInfo> *outModes )
{
	if ( !outModes ) return;
	outModes->clear();

	DisplayModeInfo desk;
	GetDesktopDisplayModeInfo( displayIndex, &desk );

	uint32_t maxW = desk.width;
	uint32_t maxH = desk.height;
	std::vector<DisplayModeInfo> rawModes;
	int numModes = SDL_GetNumDisplayModes( displayIndex );
	for ( int i = 0; i < numModes; ++i )
	{
		SDL_DisplayMode m;
		if ( SDL_GetDisplayMode( displayIndex, i, &m ) == 0 && m.w >= 640 && m.h >= 480 )
		{
			uint32_t mw = (uint32_t)m.w;
			uint32_t mh = (uint32_t)m.h;
			uint32_t hz = (uint32_t)( m.refresh_rate > 0 ? m.refresh_rate : desk.refreshRate );
			maxW = std::max( maxW, mw );
			maxH = std::max( maxH, mh );
			bool updated = false;
			for ( auto &rm : rawModes )
			{
				if ( rm.width == mw && rm.height == mh )
				{
					rm.refreshRate = std::max( rm.refreshRate, hz );
					updated = true;
					break;
				}
			}
			if ( !updated )
				rawModes.push_back( { mw, mh, hz } );
		}
	}

	static const uint32_t kStandardModes[][2] = {
		// 4:3
		{ 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1280, 960 }, { 1280, 1024 }, { 1600, 1200 },
		// 16:9
		{ 1280, 720 }, { 1366, 768 }, { 1600, 900 }, { 1920, 1080 }, { 2560, 1440 }, { 3840, 2160 },
		// 16:10
		{ 1280, 800 }, { 1440, 900 }, { 1680, 1050 }, { 1920, 1200 }, { 2560, 1600 },
	};

	auto findBestHz = [&]( uint32_t w, uint32_t h ) -> uint32_t {
		for ( const auto &rm : rawModes )
		{
			if ( rm.width == w && rm.height == h )
				return rm.refreshRate;
		}
		return desk.refreshRate;
	};

	auto addUniqueMode = [&]( uint32_t w, uint32_t h, uint32_t hz ) {
		for ( auto &em : *outModes )
		{
			if ( em.width == w && em.height == h )
			{
				em.refreshRate = std::max( em.refreshRate, hz );
				return;
			}
		}
		outModes->push_back( { w, h, hz } );
	};

	addUniqueMode( desk.width, desk.height, desk.refreshRate );
	for ( const auto &cm : kStandardModes )
	{
		if ( cm[0] <= maxW && cm[1] <= maxH )
			addUniqueMode( cm[0], cm[1], findBestHz( cm[0], cm[1] ) );
	}

	std::sort( outModes->begin(), outModes->end(), []( const DisplayModeInfo &a, const DisplayModeInfo &b ) {
		if ( a.width != b.width ) return a.width < b.width;
		return a.height < b.height;
	} );
}

static bool ApplyMetalLayerSync( CAMetalLayer *layer, bool isFullscreen, uint32_t targetW, uint32_t targetH, bool wantSync, bool forceKick )
{
	if ( !layer )
		return false;
	if ( isFullscreen && targetW > 0 && targetH > 0 )
	{
		CGSize cur = layer.drawableSize;
		if ( (uint32_t)cur.width != targetW || (uint32_t)cur.height != targetH )
			layer.drawableSize = CGSizeMake( targetW, targetH );
	}
	bool layerSyncDrifted = ( ( layer.displaySyncEnabled != NO ) != wantSync );
	if ( !forceKick && !layerSyncDrifted )
		return false;
	[CATransaction begin];
	[CATransaction setDisableActions:YES];
	layer.opaque = YES;
	layer.framebufferOnly = YES;
	if ( !wantSync )
	{
		layer.displaySyncEnabled = YES;
		layer.displaySyncEnabled = NO;
	}
	else
	{
		layer.displaySyncEnabled = YES;
	}
	[CATransaction commit];
	return true;
}

static void SyncSpaceObserverDesiredState( BackendDevice *dev )
{
	if ( !dev || !dev->spaceState )
		return;
	dev->spaceState->isFullscreen.store( dev->isFullscreen, std::memory_order_release );
	dev->spaceState->wantVSync.store( dev->currentVSync, std::memory_order_release );
	dev->spaceState->lastSyncedVSync.store( dev->currentVSync, std::memory_order_release );
	dev->spaceState->desiredDrawableW.store( dev->desiredDrawableW, std::memory_order_release );
	dev->spaceState->desiredDrawableH.store( dev->desiredDrawableH, std::memory_order_release );
}

static void ScheduleLayerSyncOnMain( const std::shared_ptr<SpaceObserverState> &st, bool forceKick )
{
	if ( !st || !st->alive.load( std::memory_order_acquire ) )
		return;
	if ( forceKick )
		st->layerStateDirty.store( true, std::memory_order_release );
	if ( st->pendingLayerSync.exchange( true, std::memory_order_acq_rel ) )
		return;
	std::shared_ptr<SpaceObserverState> stCopy = st;
	dispatch_async( dispatch_get_main_queue(), ^{
		stCopy->pendingLayerSync.store( false, std::memory_order_release );
		if ( !stCopy->alive.load( std::memory_order_acquire ) || !stCopy->metalLayer )
			return;
		bool wantSync = stCopy->wantVSync.load( std::memory_order_acquire );
		bool dirty = stCopy->layerStateDirty.exchange( false, std::memory_order_acq_rel );
		if ( ApplyMetalLayerSync(
			stCopy->metalLayer,
			stCopy->isFullscreen.load( std::memory_order_acquire ),
			stCopy->desiredDrawableW.load( std::memory_order_acquire ),
			stCopy->desiredDrawableH.load( std::memory_order_acquire ),
			wantSync,
			dirty ) )
		{
			stCopy->lastSyncedVSync.store( wantSync, std::memory_order_release );
		}
	} );
}

BackendDevice *CreateBackendDevice( void *sdlWindow, uint32_t width, uint32_t height, bool vsync )
{
	@autoreleasepool
	{
		id<MTLDevice> mtlDev = MTLCreateSystemDefaultDevice();
		if ( !mtlDev )
			return nullptr;

		id<MTLCommandQueue> mtlQueue = [mtlDev newCommandQueue];
		if ( !mtlQueue )
		{
			MTL_RELEASE( mtlDev );
			return nullptr;
		}

		BackendDevice *dev = new BackendDevice();
		dev->device = mtlDev;   // owns +1
		dev->queue = mtlQueue;  // owns +1
		dev->frameSem = dispatch_semaphore_create( kMaxFramesInFlight );
		dev->completedCmdSeq = std::make_shared<std::atomic<uint64_t>>( 0 );
		const char *statsEnv = std::getenv( "TOGL_METAL_STATS" );
		dev->statsEnabled = ( statsEnv && statsEnv[0] == '1' );
		const char *dumpEnv = std::getenv( "TOGL_METAL_DUMP_PASSES" );
		dev->dumpPassesEnabled = ( dumpEnv && dumpEnv[0] == '1' );
		dev->statsGpuNs = std::make_shared<std::atomic<uint64_t>>( 0 );
		dev->statsGpuSamples = std::make_shared<std::atomic<uint64_t>>( 0 );
		dev->statsWindowStartNs = NowNs();

		for ( uint32_t i = 0; i < kMaxFramesInFlight; ++i )
		{
			dev->uploadRing[i] = [mtlDev newBufferWithLength:kUploadRingSize options:MTLResourceStorageModeShared];
		}

		dev->dummyZeroVB = [mtlDev newBufferWithLength:64 options:MTLResourceStorageModeShared];
		if ( dev->dummyZeroVB )
			std::memset( dev->dummyZeroVB.contents, 0, 64 );

		for ( uint32_t i = 0; i < kMaxFramesInFlight; ++i )
		{
			dev->visBuf[i] = [mtlDev newBufferWithLength:kMaxVisibilitySlots * sizeof( uint64_t ) options:MTLResourceStorageModeShared];
			if ( dev->visBuf[i] )
				std::memset( dev->visBuf[i].contents, 0, kMaxVisibilitySlots * sizeof( uint64_t ) );
		}

		// 256x1 identity gamma LUT (16-bit unorm per channel)
		{
			MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA16Unorm width:256 height:1 mipmapped:NO];
			td.storageMode = MTLStorageModeShared;
			td.usage = MTLTextureUsageShaderRead;
			dev->gammaTex = [mtlDev newTextureWithDescriptor:td];
			if ( dev->gammaTex )
			{
				uint16_t lut[256 * 4];
				for ( uint32_t i = 0; i < 256; ++i )
				{
					uint16_t v = (uint16_t)( ( i * 65535u + 127u ) / 255u );
					lut[i * 4 + 0] = v;
					lut[i * 4 + 1] = v;
					lut[i * 4 + 2] = v;
					lut[i * 4 + 3] = 65535u;
				}
				[dev->gammaTex replaceRegion:MTLRegionMake2D( 0, 0, 256, 1 ) mipmapLevel:0 withBytes:lut bytesPerRow:256 * 8];
			}
		}

		// Create 1x1 black dummy textures for unbound samplers
		uint32_t blackPixel = 0xFF000000u;
		{
			MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:1 height:1 mipmapped:NO];
			td.storageMode = MTLStorageModeShared;
			td.usage = MTLTextureUsageShaderRead;
			dev->dummyTex2D = [mtlDev newTextureWithDescriptor:td];
			[dev->dummyTex2D replaceRegion:MTLRegionMake2D( 0, 0, 1, 1 ) mipmapLevel:0 withBytes:&blackPixel bytesPerRow:4];
		}
		{
			MTLTextureDescriptor *td = [MTLTextureDescriptor textureCubeDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm size:1 mipmapped:NO];
			td.storageMode = MTLStorageModeShared;
			td.usage = MTLTextureUsageShaderRead;
			dev->dummyTexCube = [mtlDev newTextureWithDescriptor:td];
			for ( NSUInteger f = 0; f < 6; ++f )
				[dev->dummyTexCube replaceRegion:MTLRegionMake2D( 0, 0, 1, 1 ) mipmapLevel:0 slice:f withBytes:&blackPixel bytesPerRow:4 bytesPerImage:4];
		}
		{
			MTLTextureDescriptor *td = [[[MTLTextureDescriptor alloc] init] autorelease];
			td.textureType = MTLTextureType3D;
			td.pixelFormat = MTLPixelFormatBGRA8Unorm;
			td.width = 1; td.height = 1; td.depth = 1;
			td.storageMode = MTLStorageModeShared;
			td.usage = MTLTextureUsageShaderRead;
			dev->dummyTex3D = [mtlDev newTextureWithDescriptor:td];
			[dev->dummyTex3D replaceRegion:MTLRegionMake3D( 0, 0, 0, 1, 1, 1 ) mipmapLevel:0 slice:0 withBytes:&blackPixel bytesPerRow:4 bytesPerImage:4];
		}

		if ( sdlWindow )
		{
			SDL_Window *win = (SDL_Window *)sdlWindow;
			dev->metalView = SDL_Metal_CreateView( win );
			if ( dev->metalView )
			{
				dev->metalLayer = MTL_BRIDGE_CAST( CAMetalLayer *, SDL_Metal_GetLayer( dev->metalView ) );
				if ( dev->metalLayer )
				{
					dev->metalLayer.device = mtlDev;
					dev->metalLayer.pixelFormat = MTLPixelFormatBGRA8Unorm;
					dev->metalLayer.opaque = YES;
					dev->metalLayer.framebufferOnly = YES;
					dev->metalLayer.maximumDrawableCount = kMaxFramesInFlight;
					dev->metalLayer.displaySyncEnabled = vsync ? YES : NO;
					int dw = 0, dh = 0;
					SDL_Metal_GetDrawableSize( win, &dw, &dh );
					if ( dw <= 0 || dh <= 0 ) { dw = (int)width; dh = (int)height; }
					Uint32 flags = SDL_GetWindowFlags( win );
					dev->isFullscreen = ( ( flags & ( SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP ) ) != 0 );
					if ( dev->isFullscreen )
					{
						dw = std::max( dw, (int)width );
						dh = std::max( dh, (int)height );
					}
					dev->desiredDrawableW = (uint32_t)std::max( 1, dw );
					dev->desiredDrawableH = (uint32_t)std::max( 1, dh );
					dev->metalLayer.drawableSize = CGSizeMake( dev->desiredDrawableW, dev->desiredDrawableH );
				}
			}
		}

		dev->currentVSync = vsync;
		dev->vpW = std::max( 1u, width );
		dev->vpH = std::max( 1u, height );
		InstallSpaceObservers( dev );
		SyncSpaceObserverDesiredState( dev );
		return dev;
	}
}

void DestroyBackendDevice( BackendDevice *dev )
{
	if ( !dev ) return;
	FlushBackend( dev );

	@autoreleasepool
	{
		dev->hasLastPSOKey = false;
		dev->lastPSO = nil;
		dev->hasLastDSSKey = false;
		dev->lastDSS = nil;
		for ( auto &kv : dev->psoCache ) { id<MTLRenderPipelineState> p = kv.second; MTL_RELEASE( p ); }
		dev->psoCache.clear();
		{
			std::lock_guard<std::mutex> lock( dev->shaderCacheMutex );
			for ( auto &kv : dev->shaderLibCache )
			{
				id<MTLFunction> fn = kv.second.function;
				id<MTLLibrary> lib = kv.second.library;
				if ( fn ) MTL_RELEASE( fn );
				if ( lib ) MTL_RELEASE( lib );
			}
			dev->shaderLibCache.clear();
		}
		for ( auto &kv : dev->dsCache ) { id<MTLDepthStencilState> d = kv.second; MTL_RELEASE( d ); }
		dev->dsCache.clear();
		for ( auto &kv : dev->samplerCache ) { id<MTLSamplerState> s = kv.second; MTL_RELEASE( s ); }
		dev->samplerCache.clear();
		for ( auto &kv : dev->stretchPSOCache ) { id<MTLRenderPipelineState> p = kv.second; MTL_RELEASE( p ); }
		dev->stretchPSOCache.clear();
		for ( auto &kv : dev->clearDSPSOCache ) { id<MTLRenderPipelineState> p = kv.second; MTL_RELEASE( p ); }
		dev->clearDSPSOCache.clear();
		for ( int i = 0; i < 4; ++i ) if ( dev->clearDSS[i] ) MTL_RELEASE( dev->clearDSS[i] );

		for ( int i = 0; i < 2; ++i ) if ( dev->stretchSamplers[i] ) MTL_RELEASE( dev->stretchSamplers[i] );
		if ( dev->gammaTex ) MTL_RELEASE( dev->gammaTex );
		if ( dev->clearColorPS ) MTL_RELEASE( dev->clearColorPS );
		if ( dev->clearDSVS ) MTL_RELEASE( dev->clearDSVS );
		if ( dev->stretchVS ) MTL_RELEASE( dev->stretchVS );
		if ( dev->stretchPS ) MTL_RELEASE( dev->stretchPS );
		if ( dev->stretchMSPS ) MTL_RELEASE( dev->stretchMSPS );
		if ( dev->presentPS ) MTL_RELEASE( dev->presentPS );
		if ( dev->presentMSPS ) MTL_RELEASE( dev->presentMSPS );
		if ( dev->presentSrgbPS ) MTL_RELEASE( dev->presentSrgbPS );
		if ( dev->presentSrgbIdPS ) MTL_RELEASE( dev->presentSrgbIdPS );
		if ( dev->presentIdPS ) MTL_RELEASE( dev->presentIdPS );
		if ( dev->stretchLib ) MTL_RELEASE( dev->stretchLib );

		for ( uint32_t i = 0; i < kMaxFramesInFlight; ++i )
		{
			for ( BackendQuery *pq : dev->pendingVisQueries[i] )
			{
				if ( pq ) pq->inPendingList = false;
			}
			dev->pendingVisQueries[i].clear();
			if ( dev->visBuf[i] ) MTL_RELEASE( dev->visBuf[i] );
			for ( id<MTLBuffer> b : dev->transientBufs[i] ) MTL_RELEASE( b );
			dev->transientBufs[i].clear();
			if ( dev->uploadRing[i] ) MTL_RELEASE( dev->uploadRing[i] );
		}

		if ( dev->dummyZeroVB ) MTL_RELEASE( dev->dummyZeroVB );
		if ( dev->dummyTex2D ) MTL_RELEASE( dev->dummyTex2D );
		if ( dev->dummyTexCube ) MTL_RELEASE( dev->dummyTexCube );
		if ( dev->dummyTex3D ) MTL_RELEASE( dev->dummyTex3D );
		if ( dev->lastSubmittedCmdBuf ) MTL_RELEASE( dev->lastSubmittedCmdBuf );

		RemoveSpaceObservers( dev );

		if ( dev->metalView )
		{
			SDL_Metal_DestroyView( dev->metalView );
			dev->metalView = nullptr;
			dev->metalLayer = nil;
		}

		if ( dev->frameSem )
		{
#if !__has_feature(objc_arc)
			dispatch_release( dev->frameSem );
#endif
			dev->frameSem = nil;
		}
		if ( dev->queue ) MTL_RELEASE( dev->queue );
		if ( dev->device ) MTL_RELEASE( dev->device );
	}
	delete dev;
}

void ResizeBackendDevice( BackendDevice *dev, void *sdlWindow, uint32_t width, uint32_t height, bool vsync )
{
	if ( !dev ) return;
	FlushBackend( dev );

	@autoreleasepool
	{
		if ( sdlWindow && !dev->metalView )
		{
			dev->metalView = SDL_Metal_CreateView( (SDL_Window *)sdlWindow );
			if ( dev->metalView )
				dev->metalLayer = MTL_BRIDGE_CAST( CAMetalLayer *, SDL_Metal_GetLayer( dev->metalView ) );
		}
		dev->currentVSync = vsync;
		if ( dev->metalLayer )
		{
			dev->metalLayer.device = dev->device;
			dev->metalLayer.pixelFormat = MTLPixelFormatBGRA8Unorm;
			dev->metalLayer.opaque = YES;
			dev->metalLayer.framebufferOnly = YES;
			dev->metalLayer.maximumDrawableCount = kMaxFramesInFlight;
			dev->metalLayer.displaySyncEnabled = vsync ? YES : NO;
			int dw = (int)width, dh = (int)height;
			dev->isFullscreen = false;
			if ( sdlWindow )
			{
				SDL_Window *win = (SDL_Window *)sdlWindow;
				int sdlW = 0, sdlH = 0;
				SDL_Metal_GetDrawableSize( win, &sdlW, &sdlH );
				Uint32 flags = SDL_GetWindowFlags( win );
				dev->isFullscreen = ( ( flags & ( SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP ) ) != 0 );
				if ( dev->isFullscreen )
				{
					dw = std::max( sdlW, (int)width );
					dh = std::max( sdlH, (int)height );
				}
				else if ( sdlW > 0 && sdlH > 0 )
				{
					dw = sdlW;
					dh = sdlH;
				}
			}
			dev->desiredDrawableW = (uint32_t)std::max( 1, dw );
			dev->desiredDrawableH = (uint32_t)std::max( 1, dh );
			dev->metalLayer.drawableSize = CGSizeMake( dev->desiredDrawableW, dev->desiredDrawableH );
		}
		InstallSpaceObservers( dev );
		SyncSpaceObserverDesiredState( dev );
	}
}

void SetBackendVSync( BackendDevice *dev, bool vsync )
{
	if ( !dev || !dev->metalLayer || dev->currentVSync == vsync )
		return;
	dev->currentVSync = vsync;
	if ( dev->spaceState )
		dev->spaceState->wantVSync.store( vsync, std::memory_order_release );
	if ( [NSThread isMainThread] )
	{
		if ( dev->spaceState )
			dev->spaceState->lastSyncedVSync.store( vsync, std::memory_order_release );
		dev->metalLayer.displaySyncEnabled = vsync ? YES : NO;
	}
	else if ( dev->spaceState )
	{
		ScheduleLayerSyncOnMain( dev->spaceState, true );
	}
}

void SetBackendGammaRamp( BackendDevice *dev, const uint16_t r[256], const uint16_t g[256], const uint16_t b[256] )
{
	if ( !dev || !dev->gammaTex || !r || !g || !b )
		return;
	bool isId = true;
	uint16_t lut[256 * 4];
	for ( uint32_t i = 0; i < 256; ++i )
	{
		uint16_t idVal = (uint16_t)( ( i * 65535u + 127u ) / 255u );
		if ( r[i] != idVal || g[i] != idVal || b[i] != idVal )
			isId = false;
		lut[i * 4 + 0] = r[i];
		lut[i * 4 + 1] = g[i];
		lut[i * 4 + 2] = b[i];
		lut[i * 4 + 3] = 65535u;
	}
	dev->gammaIsIdentity = isId;
	bool gpuActive = dev->cmdBuf != nil ||
		( dev->lastSubmittedCmdBuf != nil &&
		  [dev->lastSubmittedCmdBuf status] < MTLCommandBufferStatusCompleted );
	if ( gpuActive )
	{
		EnsureCommandBuffer( dev );
		EndRenderEncoder( dev, false, false, false, BRK_GAMMA );
		uint32_t bufOff = 0;
		id<MTLBuffer> stage = AllocUpload( dev, sizeof( lut ), bufOff );
		std::memcpy( (uint8_t *)stage.contents + bufOff, lut, sizeof( lut ) );
		@autoreleasepool
		{
			id<MTLBlitCommandEncoder> blit = [dev->cmdBuf blitCommandEncoder];
			[blit copyFromBuffer:stage
			        sourceOffset:bufOff
			   sourceBytesPerRow:256 * 8
			 sourceBytesPerImage:256 * 8
			          sourceSize:MTLSizeMake( 256, 1, 1 )
			           toTexture:dev->gammaTex
			    destinationSlice:0
			    destinationLevel:0
			   destinationOrigin:MTLOriginMake( 0, 0, 0 )];
			[blit endEncoding];
		}
		return;
	}
	[dev->gammaTex replaceRegion:MTLRegionMake2D( 0, 0, 256, 1 ) mipmapLevel:0 withBytes:lut bytesPerRow:256 * 8];
}

BackendTexture *CreateBackendTexture( BackendDevice *dev, int kind, uint32_t w, uint32_t h, uint32_t d, uint32_t levels, PixelFmt fmt, bool isRT, bool isDS, const char *label, uint32_t sampleCount )
{
	if ( !dev || !dev->device ) return nullptr;
	w = std::max( 1u, w );
	h = std::max( 1u, h );
	d = std::max( 1u, d );
	levels = std::max( 1u, levels );

	@autoreleasepool
	{
		MTLPixelFormat linFmt = ToLinearMTLPixelFormat( fmt );
		MTLPixelFormat srgbFmt = ToSRGBMTLPixelFormat( fmt );
		bool depthTex = isDS || IsDepthFmt( fmt );

		uint32_t actualSamples = 1;
		if ( sampleCount > 1 && kind == 0 && ( isRT || depthTex ) )
		{
			if ( [dev->device supportsTextureSampleCount:sampleCount] )
				actualSamples = sampleCount;
			else if ( sampleCount > 4 && [dev->device supportsTextureSampleCount:4] )
				actualSamples = 4;
			else if ( sampleCount > 2 && [dev->device supportsTextureSampleCount:2] )
				actualSamples = 2;
		}

		const bool isBackBuf = ( label && std::strcmp( label, "DefaultBackBuffer" ) == 0 );
		const bool useSrgbPrimary = isRT && !depthTex && ( srgbFmt != MTLPixelFormatInvalid ) && ( actualSamples > 1 || isBackBuf );
		const MTLPixelFormat primaryFmt = useSrgbPrimary ? srgbFmt : linFmt;

		MTLTextureDescriptor *td = [[[MTLTextureDescriptor alloc] init] autorelease];
		if ( actualSamples > 1 )
		{
			td.textureType = MTLTextureType2DMultisample;
			td.sampleCount = actualSamples;
			levels = 1;
		}
		else if ( kind == 1 )
			td.textureType = MTLTextureTypeCube;
		else if ( kind == 2 )
			td.textureType = MTLTextureType3D;
		else
			td.textureType = MTLTextureType2D;

		td.pixelFormat = primaryFmt;
		td.width = w;
		td.height = h;
		td.depth = ( kind == 2 && actualSamples == 1 ) ? d : 1;
		td.mipmapLevelCount = levels;

		td.storageMode = ( isRT || depthTex || actualSamples > 1 ) ? MTLStorageModePrivate : MTLStorageModeShared;

		MTLTextureUsage usage = 0;
		if ( actualSamples > 1 )
		{
			// Keep MSAA textures free of MTLTextureUsagePixelFormatView to preserve hardware lossless compression.
			usage = MTLTextureUsageRenderTarget;
		}
		else
		{
			usage = MTLTextureUsageShaderRead;
			if ( isRT || depthTex ) usage |= MTLTextureUsageRenderTarget;
			if ( srgbFmt != MTLPixelFormatInvalid && !depthTex )
				usage |= MTLTextureUsagePixelFormatView;
		}
		td.usage = usage;

		id<MTLTexture> tex = [dev->device newTextureWithDescriptor:td];
		if ( !tex )
			return nullptr;

		if ( label && label[0] )
			tex.label = [NSString stringWithUTF8String:label];

		id<MTLTexture> resolveTex = nil;
		if ( isRT && !depthTex && actualSamples > 1 )
		{
			MTLTextureDescriptor *rd = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:primaryFmt width:w height:h mipmapped:NO];
			rd.storageMode = MTLStorageModePrivate;
			// Keep resolveTex free of MTLTextureUsagePixelFormatView to preserve Apple GPU lossless compression.
			rd.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
			resolveTex = [dev->device newTextureWithDescriptor:rd];
			if ( resolveTex && label && label[0] )
				resolveTex.label = [NSString stringWithFormat:@"%s_Resolve", label];
		}

		BackendTexture *bt = new BackendTexture();
		bt->dev = dev;
		bt->texId = dev->nextTexId++;
		bt->mtlTex = tex; // owns +1
		bt->resolveTex = resolveTex; // owns +1 if non-nil
		bt->resolveTexValid = false;
		if ( label && label[0] )
			std::snprintf( bt->debugLabel, sizeof( bt->debugLabel ), "%s", label );
		bt->lastGpuCmdSeq = 0;
		bt->kind = kind;
		bt->width = w;
		bt->height = h;
		bt->depth = ( kind == 2 ) ? d : 1;
		bt->levels = levels;
		bt->sampleCount = actualSamples;
		bt->fmt = fmt;
		bt->mtlFormat = primaryFmt;
		bt->isRT = isRT;
		bt->isDS = depthTex;
		bt->isSrgbPrimary = useSrgbPrimary;

		if ( useSrgbPrimary )
		{
			if ( actualSamples == 1 )
				bt->linearTex = [tex newTextureViewWithPixelFormat:linFmt];
		}
		else if ( srgbFmt != MTLPixelFormatInvalid && !depthTex && actualSamples == 1 )
		{
			bt->srgbTex = [tex newTextureViewWithPixelFormat:srgbFmt];
		}

		return bt;
	}
}

void DestroyBackendTexture( BackendTexture *tex )
{
	if ( !tex ) return;
	if ( BackendDevice *dev = tex->dev )
	{
		bool inActiveEnc = ( dev->encDS == tex );
		for ( int i = 0; i < 4; ++i )
		{
			if ( dev->encRT[i] == tex ) inActiveEnc = true;
			if ( dev->boundRT[i] == tex ) dev->boundRT[i] = nullptr;
		}
		if ( dev->boundDS == tex ) dev->boundDS = nullptr;
		if ( inActiveEnc )
			EndRenderEncoder( dev, true, true, true, BRK_DESTROY );
	}
	@autoreleasepool
	{
		if ( tex->linearTex ) MTL_RELEASE( tex->linearTex );
		if ( tex->resolveTex ) MTL_RELEASE( tex->resolveTex );
		if ( tex->srgbTex ) MTL_RELEASE( tex->srgbTex );
		if ( tex->mtlTex ) MTL_RELEASE( tex->mtlTex );
	}
	delete tex;
}

void UploadBackendTexture( BackendTexture *tex, uint32_t face, uint32_t mip, uint32_t x, uint32_t y, uint32_t z, uint32_t w, uint32_t h, uint32_t d, const void *data, uint32_t rowPitch, uint32_t slicePitch )
{
	if ( !tex || !tex->mtlTex || !data || w == 0 || h == 0 )
		return;
	if ( mip >= tex->levels )
		return;

	tex->writeSeq++;
	tex->copiedFromTexId = 0;

	d = std::max( 1u, d );
	uint32_t slice = ( tex->kind == 1 ) ? ( face % 6 ) : 0;

	BackendDevice *dev = tex->dev;
	bool texBusyOnGpu = dev && dev->completedCmdSeq &&
		( tex->lastGpuCmdSeq > dev->completedCmdSeq->load( std::memory_order_acquire ) );
	if ( dev && ( tex->mtlTex.storageMode == MTLStorageModePrivate || texBusyOnGpu ) )
	{
		// Upload via blit encoder in command-queue stream order so CPU replaceRegion:
		// can never race ahead of pending GPU blits or reads (e.g. InitLightmapBits
		// zeros in lastSubmittedCmdBuf vs R_RedownloadAllLightmaps).
		EnsureCommandBuffer( dev );
		EndRenderEncoder( dev, false, false, false, BRK_UPLOAD );
		tex->lastGpuCmdSeq = dev->currentCmdSeq;

		uint32_t rows = IsCompressedFmt( tex->fmt ) ? std::max( 1u, ( h + 3u ) / 4u ) : h;
		uint32_t actualSlicePitch = ( slicePitch >= rowPitch * rows ) ? slicePitch : ( rowPitch * rows );
		uint32_t totalBytes = actualSlicePitch * d;

		uint32_t bufOff = 0;
		id<MTLBuffer> stage = AllocUpload( dev, totalBytes, bufOff );
		if ( actualSlicePitch == slicePitch || d == 1 )
		{
			std::memcpy( (uint8_t *)stage.contents + bufOff, data, std::min<uint32_t>( totalBytes, rowPitch * rows * d ) );
		}
		else
		{
			for ( uint32_t sz = 0; sz < d; ++sz )
			{
				std::memcpy( (uint8_t *)stage.contents + bufOff + sz * actualSlicePitch,
					(const uint8_t *)data + sz * slicePitch,
					rowPitch * rows );
			}
		}

		@autoreleasepool
		{
			id<MTLBlitCommandEncoder> blit = [dev->cmdBuf blitCommandEncoder];
			[blit copyFromBuffer:stage
			        sourceOffset:bufOff
			   sourceBytesPerRow:rowPitch
			 sourceBytesPerImage:actualSlicePitch
			          sourceSize:MTLSizeMake( w, h, d )
			           toTexture:tex->mtlTex
			    destinationSlice:slice
			    destinationLevel:mip
			   destinationOrigin:MTLOriginMake( x, y, ( tex->kind == 2 ) ? z : 0 )];
			[blit endEncoding];
		}
		return;
	}

	if ( tex->mtlTex.storageMode == MTLStorageModePrivate )
		return;

	if ( tex->kind == 2 )
	{
		[tex->mtlTex replaceRegion:MTLRegionMake3D( x, y, z, w, h, d )
		               mipmapLevel:mip
		                     slice:0
		                 withBytes:data
		               bytesPerRow:rowPitch
		             bytesPerImage:slicePitch];
	}
	else
	{
		[tex->mtlTex replaceRegion:MTLRegionMake2D( x, y, w, h )
		               mipmapLevel:mip
		                     slice:slice
		                 withBytes:data
		               bytesPerRow:rowPitch
		             bytesPerImage:slicePitch];
	}
}

void ReadbackBackendTexture( BackendDevice *dev, BackendTexture *tex, uint32_t face, uint32_t mip, uint32_t x, uint32_t y, uint32_t w, uint32_t h, void *dst, uint32_t rowPitch )
{
	if ( !dev || !tex || !tex->mtlTex || !dst || w == 0 || h == 0 )
		return;
	if ( mip >= tex->levels )
		return;

	if ( tex->sampleCount > 1 )
	{
		BackendTexture *resolved = CreateBackendTexture( dev, 0, w, h, 1, 1, tex->fmt, true, false, "ReadbackResolve", 1 );
		if ( !resolved ) return;
		StretchRectBackend( dev, tex, face, mip, (int)x, (int)y, (int)( x + w ), (int)( y + h ), resolved, 0, 0, 0, 0, (int)w, (int)h, false );
		ReadbackBackendTexture( dev, resolved, 0, 0, 0, 0, w, h, dst, rowPitch );
		DestroyBackendTexture( resolved );
		return;
	}

	uint32_t bpp = BytesPerPixelOrBlock( tex->fmt );
	uint32_t tightRow = IsCompressedFmt( tex->fmt )
		? ( std::max( 1u, ( w + 3u ) / 4u ) * bpp )
		: ( w * bpp );
	uint32_t rows = IsCompressedFmt( tex->fmt ) ? std::max( 1u, ( h + 3u ) / 4u ) : h;
	uint32_t blitRow = ( tightRow + 255u ) & ~255u;
	uint32_t totalBytes = blitRow * rows;

	@autoreleasepool
	{
		EnsureCommandBuffer( dev );
		EndRenderEncoder( dev, false, false, false, BRK_READBACK );
		tex->lastGpuCmdSeq = dev->currentCmdSeq;

		id<MTLBuffer> readBuf = [dev->device newBufferWithLength:totalBytes options:MTLResourceStorageModeShared];
		if ( !readBuf )
			return;

		id<MTLBlitCommandEncoder> blit = [dev->cmdBuf blitCommandEncoder];
		[blit copyFromTexture:tex->mtlTex
		          sourceSlice:( tex->kind == 1 ? ( face % 6 ) : 0 )
		          sourceLevel:mip
		         sourceOrigin:MTLOriginMake( x, y, 0 )
		           sourceSize:MTLSizeMake( w, h, 1 )
		             toBuffer:readBuf
		    destinationOffset:0
		destinationBytesPerRow:blitRow
		destinationBytesPerImage:totalBytes];
		[blit endEncoding];

		CommitCommandBuffer( dev, true );

		const uint8_t *srcPtr = (const uint8_t *)readBuf.contents;
		uint8_t *dstPtr = (uint8_t *)dst;
		uint32_t copyBytes = std::min( tightRow, rowPitch );
		for ( uint32_t row = 0; row < rows; ++row )
		{
			std::memcpy( dstPtr + row * rowPitch, srcPtr + row * blitRow, copyBytes );
		}

		MTL_RELEASE( readBuf );
	}
}

BackendBuffer *CreateBackendBuffer( BackendDevice *dev, uint32_t size, bool dynamic )
{
	if ( !dev || !dev->device ) return nullptr;
	uint32_t allocSize = std::max( 16u, size );

	BackendBuffer *buf = new BackendBuffer();
	buf->dev = dev;
	buf->size = allocSize;
	buf->dynamic = dynamic;
	buf->currentSlot = 0;

	uint32_t count = dynamic ? kMaxFramesInFlight : 1;
	for ( uint32_t i = 0; i < count; ++i )
	{
		buf->buffers[i] = [dev->device newBufferWithLength:allocSize options:MTLResourceStorageModeShared];
		if ( !buf->buffers[i] )
		{
			DestroyBackendBuffer( buf );
			return nullptr;
		}
	}
	return buf;
}

void DestroyBackendBuffer( BackendBuffer *buf )
{
	if ( !buf ) return;
	@autoreleasepool
	{
		for ( uint32_t i = 0; i < kMaxFramesInFlight; ++i )
		{
			if ( buf->buffers[i] )
				MTL_RELEASE( buf->buffers[i] );
		}
	}
	delete buf;
}

void *LockBackendBuffer( BackendBuffer *buf, uint32_t offset, bool discard )
{
	if ( !buf ) return nullptr;
	if ( discard && buf->dynamic )
	{
		BackendDevice *dev = buf->dev;
		if ( dev && buf->lastDiscardFrame == dev->frameSeq )
		{
			// Already discarded in this frame: orphan the active slot so earlier
			// draw calls in the same command buffer keep their untouched vertices.
			id<MTLBuffer> oldBuf = buf->buffers[buf->currentSlot];
			id<MTLBuffer> fresh = [dev->device newBufferWithLength:buf->size options:MTLResourceStorageModeShared];
			if ( fresh )
			{
				if ( oldBuf )
					dev->transientBufs[dev->frameIndex].push_back( oldBuf );
				buf->buffers[buf->currentSlot] = fresh;
			}
		}
		else
		{
			buf->currentSlot = ( buf->currentSlot + 1 ) % kMaxFramesInFlight;
			if ( dev )
				buf->lastDiscardFrame = dev->frameSeq;
		}
	}
	id<MTLBuffer> cur = buf->buffers[buf->currentSlot];
	if ( !cur ) return nullptr;
	return (uint8_t *)cur.contents + std::min( offset, buf->size );
}

void CopyToBackendBuffer( BackendBuffer *buf, uint32_t offset, const void *data, uint32_t size )
{
	if ( !buf || !data || size == 0 || offset >= buf->size ) return;
	id<MTLBuffer> cur = buf->buffers[buf->currentSlot];
	if ( !cur ) return;
	uint32_t copySize = std::min( size, buf->size - offset );
	std::memcpy( (uint8_t *)cur.contents + offset, data, copySize );
}

BackendShader *CreateBackendShader( BackendDevice *dev, const DX9ShaderMetadata &meta, const char *mslSource, const char *entryName, char *errOut, size_t errCap )
{
	if ( !dev || !dev->device || !mslSource )
		return nullptr;

	size_t srcLen = std::strlen( mslSource );
	ShaderSourceKey skey = MakeShaderSourceKey( mslSource, srcLen, meta.isPixelShader );

	{
		std::lock_guard<std::mutex> lock( dev->shaderCacheMutex );
		auto it = dev->shaderLibCache.find( skey );
		if ( it != dev->shaderLibCache.end() && it->second.library && it->second.function )
		{
			BackendShader *sh = new BackendShader();
			sh->meta = meta;
			sh->library = MTL_RETAIN( it->second.library );
			sh->function = MTL_RETAIN( it->second.function );
			sh->shaderId = it->second.shaderId;
			return sh;
		}
	}

	@autoreleasepool
	{
		NSError *err = nil;
		NSString *src = [NSString stringWithUTF8String:mslSource];
		if ( !src )
		{
			if ( errOut && errCap ) std::snprintf( errOut, errCap, "Invalid UTF-8 MSL source" );
			return nullptr;
		}

		MTLCompileOptions *opts = [[[MTLCompileOptions alloc] init] autorelease];
		id<MTLLibrary> lib = [dev->device newLibraryWithSource:src options:opts error:&err];
		if ( !lib )
		{
			if ( errOut && errCap )
			{
				const char *msg = err ? [[err localizedDescription] UTF8String] : "MSL compile failed";
				std::snprintf( errOut, errCap, "%s", msg ? msg : "MSL compile failed" );
			}
			return nullptr;
		}

		NSString *fnName = [NSString stringWithUTF8String:( entryName && entryName[0] ) ? entryName : ( meta.isPixelShader ? "ps_main" : "vs_main" )];
		id<MTLFunction> fn = [lib newFunctionWithName:fnName];
		if ( !fn )
		{
			if ( errOut && errCap ) std::snprintf( errOut, errCap, "Entry point '%s' not found", [fnName UTF8String] );
			MTL_RELEASE( lib );
			return nullptr;
		}

		id<MTLLibrary> outLib = lib;
		id<MTLFunction> outFn = fn;
		uint64_t sid = 0;

		{
			std::lock_guard<std::mutex> lock( dev->shaderCacheMutex );
			auto it = dev->shaderLibCache.find( skey );
			if ( it != dev->shaderLibCache.end() && it->second.library && it->second.function )
			{
				outLib = MTL_RETAIN( it->second.library );
				outFn = MTL_RETAIN( it->second.function );
				sid = it->second.shaderId;
				MTL_RELEASE( fn );
				MTL_RELEASE( lib );
			}
			else
			{
				sid = dev->nextShaderId.fetch_add( 1, std::memory_order_relaxed );
				CachedMetalShader entry;
				entry.library = MTL_RETAIN( lib );
				entry.function = MTL_RETAIN( fn );
				entry.shaderId = sid;
				dev->shaderLibCache[skey] = entry;
			}
		}

		BackendShader *sh = new BackendShader();
		sh->meta = meta;
		sh->library = outLib;  // owns +1
		sh->function = outFn;  // owns +1
		sh->shaderId = sid;
		return sh;
	}
}

void DestroyBackendShader( BackendShader *sh )
{
	if ( !sh ) return;
	@autoreleasepool
	{
		if ( sh->function ) MTL_RELEASE( sh->function );
		if ( sh->library ) MTL_RELEASE( sh->library );
	}
	delete sh;
}

BackendQuery *CreateBackendQuery( BackendDevice *dev, bool isOcclusion )
{
	if ( !dev ) return nullptr;
	BackendQuery *q = new BackendQuery();
	q->isOcclusion = isOcclusion;
	return q;
}

static void RemovePendingVisQuery( BackendDevice *dev, BackendQuery *q )
{
	if ( !dev || !q || !q->inPendingList )
		return;
	auto &vec = dev->pendingVisQueries[q->visBufIndex];
	for ( size_t i = 0; i < vec.size(); ++i )
	{
		if ( vec[i] == q )
		{
			vec[i] = vec.back();
			vec.pop_back();
			break;
		}
	}
	q->inPendingList = false;
}

void DestroyBackendQuery( BackendDevice *dev, BackendQuery *q )
{
	if ( !q ) return;
	@autoreleasepool
	{
		if ( q->completedOnCmdBuf )
			MTL_RELEASE( q->completedOnCmdBuf );
	}
	RemovePendingVisQuery( dev, q );
	delete q;
}

void IssueBackendQuery( BackendDevice *dev, BackendQuery *q, bool begin, bool end )
{
	if ( !dev || !q ) return;
	if ( !q->isOcclusion )
	{
		if ( end )
		{
			EnsureCommandBuffer( dev );
			@autoreleasepool
			{
				if ( q->completedOnCmdBuf ) MTL_RELEASE( q->completedOnCmdBuf );
				q->completedOnCmdBuf = MTL_RETAIN( dev->cmdBuf );
			}
			q->hasResult = false;
		}
		return;
	}

	if ( begin )
	{
		q->hasResult = false;
		q->cachedResult = 0;
		RemovePendingVisQuery( dev, q );
		EnsureCommandBuffer( dev );

		if ( dev->frameVisSlot < kMaxVisibilitySlots - 1 )
		{
			q->visSlot = dev->frameVisSlot++;
			q->visBufIndex = dev->frameIndex;
			dev->activeOcclusionSlot = (int32_t)q->visSlot;
			if ( dev->renderEnc && RenderEncoderMatchesBoundTargets( dev ) )
			{
				[dev->renderEnc setVisibilityResultMode:MTLVisibilityResultModeCounting
				                                 offset:(NSUInteger)q->visSlot * sizeof( uint64_t )];
			}
		}
		else
		{
			// Rare overflow (> 8191 occlusion queries in one frame): fall back to blit zero
			q->visSlot = kMaxVisibilitySlots - 1;
			q->visBufIndex = dev->frameIndex;
			EndRenderEncoder( dev, false, false, false, BRK_QUERY );
			@autoreleasepool
			{
				id<MTLBlitCommandEncoder> blit = [dev->cmdBuf blitCommandEncoder];
				[blit fillBuffer:dev->visBuf[dev->frameIndex] range:NSMakeRange( (NSUInteger)q->visSlot * sizeof( uint64_t ), sizeof( uint64_t ) ) value:0];
				[blit endEncoding];
			}
			dev->activeOcclusionSlot = (int32_t)q->visSlot;
		}
	}
	if ( end )
	{
		if ( dev->renderEnc && dev->activeOcclusionSlot == (int32_t)q->visSlot )
			[dev->renderEnc setVisibilityResultMode:MTLVisibilityResultModeDisabled offset:0];
		dev->activeOcclusionSlot = -1;

		EnsureCommandBuffer( dev );
		@autoreleasepool
		{
			if ( q->completedOnCmdBuf ) MTL_RELEASE( q->completedOnCmdBuf );
			q->completedOnCmdBuf = MTL_RETAIN( dev->cmdBuf );
		}
		if ( q->visSlot < kMaxVisibilitySlots - 1 && !q->inPendingList )
		{
			dev->pendingVisQueries[q->visBufIndex].push_back( q );
			q->inPendingList = true;
		}
	}
}

bool GetBackendQueryData( BackendDevice *dev, BackendQuery *q, bool flush, uint64_t *resultOut )
{
	if ( !dev || !q ) return false;

	if ( !q->isOcclusion )
	{
		if ( q->completedOnCmdBuf )
		{
			if ( q->completedOnCmdBuf == dev->cmdBuf && flush )
				CommitCommandBuffer( dev, true );
			else if ( flush )
				[q->completedOnCmdBuf waitUntilCompleted];

			MTLCommandBufferStatus st = q->completedOnCmdBuf.status;
			if ( st != MTLCommandBufferStatusCompleted && st != MTLCommandBufferStatusError )
				return false;
		}
		if ( resultOut ) *resultOut = 1;
		return true;
	}

	if ( q->hasResult )
	{
		if ( resultOut ) *resultOut = q->cachedResult;
		return true;
	}

	if ( q->completedOnCmdBuf )
	{
		if ( q->completedOnCmdBuf == dev->cmdBuf )
		{
			if ( !flush ) return false;
			CommitCommandBuffer( dev, true );
		}
		else
		{
			MTLCommandBufferStatus st = q->completedOnCmdBuf.status;
			if ( st != MTLCommandBufferStatusCompleted && st != MTLCommandBufferStatusError )
			{
				if ( !flush ) return false;
				[q->completedOnCmdBuf waitUntilCompleted];
			}
		}
	}

	id<MTLBuffer> vbuf = dev->visBuf[q->visBufIndex];
	const uint64_t *slots = vbuf ? (const uint64_t *)vbuf.contents : nullptr;
	q->cachedResult = slots ? slots[q->visSlot] : 0;
	q->hasResult = true;
	RemovePendingVisQuery( dev, q );
	if ( resultOut ) *resultOut = q->cachedResult;
	return true;
}

void SetBackendRenderTargets( BackendDevice *dev, BackendTexture *const rt[4], const uint32_t face[4], const uint32_t mip[4], BackendTexture *ds )
{
	if ( !dev ) return;

	for ( int i = 0; i < 4; ++i )
	{
		dev->boundRT[i] = rt[i];
		dev->boundRTFace[i] = face[i];
		dev->boundRTMip[i] = mip[i];
	}
	dev->boundDS = ds;
}

void SetBackendViewport( BackendDevice *dev, uint32_t x, uint32_t y, uint32_t w, uint32_t h, float minZ, float maxZ )
{
	if ( !dev ) return;
	dev->vpX = x;
	dev->vpY = y;
	dev->vpW = std::max( 1u, w );
	dev->vpH = std::max( 1u, h );
	dev->vpMinZ = minZ;
	dev->vpMaxZ = maxZ;
	dev->vpScissorDirty = true;
	ApplyViewportAndScissor( dev );
}

void SetBackendScissor( BackendDevice *dev, bool enabled, int left, int top, int right, int bottom )
{
	if ( !dev ) return;
	dev->scissorEnabled = enabled;
	dev->scLeft = left;
	dev->scTop = top;
	dev->scRight = right;
	dev->scBottom = bottom;
	dev->vpScissorDirty = true;
	ApplyViewportAndScissor( dev );
}

static void EnsureResolved( BackendDevice *dev, BackendTexture *tex, bool discardSource )
{
	if ( !dev || !tex || !tex->mtlTex || tex->sampleCount <= 1 || !tex->resolveTex || tex->resolveTexValid )
		return;
	EnsureCommandBuffer( dev );
	@autoreleasepool
	{
		MTLRenderPassDescriptor *rpd = [MTLRenderPassDescriptor renderPassDescriptor];
		rpd.colorAttachments[0].texture = tex->mtlTex;
		rpd.colorAttachments[0].loadAction = MTLLoadActionLoad;
		rpd.colorAttachments[0].resolveTexture = tex->resolveTex;
		rpd.colorAttachments[0].storeAction = discardSource ? MTLStoreActionMultisampleResolve : MTLStoreActionStoreAndMultisampleResolve;
		id<MTLRenderCommandEncoder> enc = [dev->cmdBuf renderCommandEncoderWithDescriptor:rpd];
		if ( enc )
			[enc endEncoding];
	}
	tex->resolveTexValid = true;
	tex->lastGpuCmdSeq = dev->currentCmdSeq;
	if ( dev->statsEnabled )
		dev->statsHwStandaloneResolves++;
}

void ClearBackend( BackendDevice *dev, bool color, float r, float g, float b, float a, bool depth, float z, bool stencil, uint32_t s )
{
	if ( !dev ) return;

	if ( dev->renderEnc && !RenderEncoderMatchesBoundTargets( dev ) )
		EndRenderEncoder( dev, false, false, false, BRK_SETRT );

	uint32_t targetW = dev->boundRT[0] ? std::max( 1u, dev->boundRT[0]->width >> std::min( dev->boundRTMip[0], dev->boundRT[0]->levels - 1 ) )
		: ( dev->boundDS ? dev->boundDS->width : 0 );
	uint32_t targetH = dev->boundRT[0] ? std::max( 1u, dev->boundRT[0]->height >> std::min( dev->boundRTMip[0], dev->boundRT[0]->levels - 1 ) )
		: ( dev->boundDS ? dev->boundDS->height : 0 );

	bool isPartialClear = ( targetW > 0 && targetH > 0 ) &&
		( dev->scissorEnabled || dev->vpX != 0 || dev->vpY != 0 ||
		  dev->vpW < targetW || dev->vpH < targetH );

	// Inline quad clear path: handles partial-viewport/scissor clears (e.g. shadow atlas tiles)
	// and inline depth/stencil clears inside an active render pass without spilling MSAA color.
	if ( isPartialClear || ( !color && ( depth || stencil ) && dev->renderEnc != nil && dev->encHasDepth ) )
	{
		EnsureRenderEncoder( dev );
		if ( dev->renderEnc == nil )
			return;

		bool doColor = color && ( dev->encHasColor[0] || dev->encHasColor[1] || dev->encHasColor[2] || dev->encHasColor[3] );
		bool doDepth = depth && dev->encHasDepth;
		bool doStencil = stencil && dev->encHasDepth && dev->encHasStencil;
		if ( !doColor && !doDepth && !doStencil )
			return;

		id<MTLRenderPipelineState> pso = GetClearDSPSO( dev, doColor );
		id<MTLDepthStencilState> dss = dev->encHasDepth ? GetClearDSS( dev, doDepth, doStencil ) : nil;
		if ( pso && ( !dev->encHasDepth || dss ) )
		{
			if ( dev->activeOcclusionSlot >= 0 )
				[dev->renderEnc setVisibilityResultMode:MTLVisibilityResultModeDisabled offset:0];
			[dev->renderEnc setRenderPipelineState:pso];
			if ( dev->encHasDepth )
			{
				[dev->renderEnc setDepthStencilState:dss];
				[dev->renderEnc setStencilReferenceValue:( s & 0xFFu )];
			}
			[dev->renderEnc setCullMode:MTLCullModeNone];
			[dev->renderEnc setTriangleFillMode:MTLTriangleFillModeFill];
			[dev->renderEnc setDepthBias:0.0f slopeScale:0.0f clamp:0.0f];
			float cz = std::max( 0.0f, std::min( 1.0f, z ) );
			[dev->renderEnc setVertexBytes:&cz length:sizeof( cz ) atIndex:0];
			if ( doColor )
			{
				float clearCol[4] = { r, g, b, a };
				if ( dev->encSRGBWrite )
				{
					clearCol[0] = SrgbToLinearScalar( r );
					clearCol[1] = SrgbToLinearScalar( g );
					clearCol[2] = SrgbToLinearScalar( b );
				}
				[dev->renderEnc setFragmentBytes:clearCol length:sizeof( clearCol ) atIndex:0];
			}
			[dev->renderEnc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
			dev->encDrawCount++;
			dev->encBoundPSO = nil;
			dev->encBoundDSS = nil;
			dev->encBoundStencilRef = 0xFFFFFFFFu;
			dev->encBoundCull = 0;
			dev->encBoundFill = 0;
			dev->encHasDepthBias = false;
			dev->encBoundVB[0] = nil;
			if ( doColor )
			{
				for ( int i = 0; i < 4; ++i )
				{
					if ( dev->encHasColor[i] && dev->encRT[i] )
					{
						dev->encRT[i]->writeSeq++;
						dev->encRT[i]->copiedFromTexId = 0;
						dev->encRT[i]->resolveTexValid = false;
					}
				}
			}
			if ( dev->activeOcclusionSlot >= 0 )
			{
				[dev->renderEnc setVisibilityResultMode:MTLVisibilityResultModeCounting
				                                 offset:(NSUInteger)dev->activeOcclusionSlot * sizeof( uint64_t )];
			}
			if ( dev->statsEnabled && !doColor )
				dev->statsInlineDepthClears++;
			return;
		}
	}

	if ( dev->renderEnc != nil )
	{
		EndRenderEncoder( dev, color, depth, stencil, BRK_CLEAR );
	}
	BeginRenderEncoder( dev, color, r, g, b, a, depth, z, stencil, s );
}

static inline void MarkStretchCopied( BackendTexture *src, uint32_t srcFace, uint32_t srcMip, BackendTexture *dst, uint32_t dstFace, uint32_t dstMip, const int rect[8] )
{
	dst->writeSeq++;
	dst->copiedFromTexId = src->texId;
	dst->copiedFromWriteSeq = src->writeSeq;
	dst->copiedSrcFace = srcFace;
	dst->copiedSrcMip = srcMip;
	dst->copiedDstFace = dstFace;
	dst->copiedDstMip = dstMip;
	std::memcpy( dst->copiedRect, rect, sizeof( dst->copiedRect ) );
}

void StretchRectBackend( BackendDevice *dev, BackendTexture *src, uint32_t srcFace, uint32_t srcMip, int sx0, int sy0, int sx1, int sy1, BackendTexture *dst, uint32_t dstFace, uint32_t dstMip, int dx0, int dy0, int dx1, int dy1, bool linear )
{
	if ( !dev || !src || !dst || !src->mtlTex || !dst->mtlTex )
		return;

	srcMip = std::min( srcMip, src->levels - 1 );
	dstMip = std::min( dstMip, dst->levels - 1 );

	int sw = sx1 - sx0;
	int sh = sy1 - sy0;
	int dw = dx1 - dx0;
	int dh = dy1 - dy0;
	if ( sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0 )
		return;

	const int rect[8] = { sx0, sy0, sx1, sy1, dx0, dy0, dx1, dy1 };
	bool srcActiveInEnc = ( dev->renderEnc != nil ) &&
		( dev->encRT[0] == src || dev->encRT[1] == src || dev->encRT[2] == src || dev->encRT[3] == src );
	if ( !srcActiveInEnc &&
		 dst->copiedFromTexId == src->texId &&
		 dst->copiedFromWriteSeq == src->writeSeq &&
		 dst->copiedSrcFace == srcFace &&
		 dst->copiedSrcMip == srcMip &&
		 dst->copiedDstFace == dstFace &&
		 dst->copiedDstMip == dstMip &&
		 std::memcmp( dst->copiedRect, rect, sizeof( rect ) ) == 0 )
	{
		if ( dev->dumpPassesActive )
		{
			std::fprintf( stderr,
				"[TOGL_METAL_PASSES]   stretch SKIP %s(%ux%u %ux) -> %s(%ux%u %ux)\n",
				src->debugLabel[0] ? src->debugLabel : "(tex)", src->width, src->height, src->sampleCount,
				dst->debugLabel[0] ? dst->debugLabel : "(tex)", dst->width, dst->height, dst->sampleCount );
		}
		return;
	}

	EndRenderEncoder( dev, false, false, false, BRK_STRETCH );
	if ( dev->dumpPassesActive )
	{
		std::fprintf( stderr,
			"[TOGL_METAL_PASSES]   stretch %s(%ux%u %ux) -> %s(%ux%u %ux) [%d,%d..%d,%d]->[%d,%d..%d,%d]\n",
			src->debugLabel[0] ? src->debugLabel : "(tex)", src->width, src->height, src->sampleCount,
			dst->debugLabel[0] ? dst->debugLabel : "(tex)", dst->width, dst->height, dst->sampleCount,
			sx0, sy0, sx1, sy1, dx0, dy0, dx1, dy1 );
	}
	EnsureCommandBuffer( dev );
	src->lastGpuCmdSeq = dev->currentCmdSeq;
	dst->lastGpuCmdSeq = dev->currentCmdSeq;
	dst->writeSeq++;
	dst->copiedFromTexId = 0;

	if ( dst->sampleCount > 1 )
		dst->resolveTexValid = false;

	// Fast path 1: Hardware MSAA resolve (MSAA src -> 1x dst)
	if ( src->sampleCount > 1 && dst->sampleCount == 1 && !src->isDS && !dst->isDS )
	{
		if ( src->resolveTex )
		{
			EnsureResolved( dev, src, false );

			id<MTLTexture> srcRes = src->resolveTex;
			id<MTLTexture> dstBlit = dst->mtlTex;
			if ( src->isSrgbPrimary )
			{
				if ( !dst->isSrgbPrimary && dst->srgbTex )
					dstBlit = dst->srgbTex;
			}
			else if ( dst->isSrgbPrimary && dst->linearTex )
			{
				dstBlit = dst->linearTex;
			}
			uint32_t dstW = std::max( 1u, dst->width >> dstMip );
			uint32_t dstH = std::max( 1u, dst->height >> dstMip );
			if ( dstBlit && srcRes.pixelFormat == dstBlit.pixelFormat && sw == dw && sh == dh &&
				sx0 >= 0 && sy0 >= 0 && dx0 >= 0 && dy0 >= 0 &&
				(uint32_t)sx1 <= src->width && (uint32_t)sy1 <= src->height &&
				(uint32_t)dx1 <= dstW && (uint32_t)dy1 <= dstH )
			{
				@autoreleasepool
				{
					id<MTLBlitCommandEncoder> blit = [dev->cmdBuf blitCommandEncoder];
					[blit copyFromTexture:srcRes
					          sourceSlice:0
					          sourceLevel:0
					         sourceOrigin:MTLOriginMake( (NSUInteger)sx0, (NSUInteger)sy0, 0 )
					           sourceSize:MTLSizeMake( (NSUInteger)sw, (NSUInteger)sh, 1 )
					            toTexture:dstBlit
					     destinationSlice:( dst->kind == 1 ? ( dstFace % 6 ) : 0 )
					     destinationLevel:dstMip
					    destinationOrigin:MTLOriginMake( (NSUInteger)dx0, (NSUInteger)dy0, 0 )];
					[blit endEncoding];
				}
				MarkStretchCopied( src, srcFace, srcMip, dst, dstFace, dstMip, rect );
				return;
			}

			// Scaled / format-converted stretch reading from 1x resolveTex instead of MSAA
			@autoreleasepool
			{
				id<MTLTexture> dstTarget = ( src->isSrgbPrimary && !dst->isSrgbPrimary && dst->srgbTex )
					? dst->srgbTex
					: ( ( dst->isSrgbPrimary && dst->linearTex ) ? dst->linearTex : dst->mtlTex );
				id<MTLRenderPipelineState> pso = GetStretchPSO( dev, dstTarget.pixelFormat, dst->sampleCount, 0u );
				if ( !pso ) return;

				MTLRenderPassDescriptor *rpd = [MTLRenderPassDescriptor renderPassDescriptor];
				rpd.colorAttachments[0].texture = dstTarget;
				rpd.colorAttachments[0].level = dstMip;
				rpd.colorAttachments[0].slice = ( dst->kind == 1 ) ? ( dstFace % 6 ) : 0;
				bool fullDst = ( dx0 == 0 && dy0 == 0 && dx1 == (int)dstW && dy1 == (int)dstH );
				rpd.colorAttachments[0].loadAction = fullDst ? MTLLoadActionDontCare : MTLLoadActionLoad;
				rpd.colorAttachments[0].storeAction = MTLStoreActionStore;

				id<MTLRenderCommandEncoder> enc = [dev->cmdBuf renderCommandEncoderWithDescriptor:rpd];
				if ( !enc ) return;

				MTLViewport vp = { (double)dx0, (double)dy0, (double)dw, (double)dh, 0.0, 1.0 };
				[enc setViewport:vp];
				[enc setRenderPipelineState:pso];
				float uvRect[4] = {
					(float)sx0 / (float)src->width,
					(float)sy0 / (float)src->height,
					(float)sx1 / (float)src->width,
					(float)sy1 / (float)src->height
				};
				[enc setVertexBytes:uvRect length:sizeof( uvRect ) atIndex:0];
				[enc setFragmentTexture:srcRes atIndex:0];
				[enc setFragmentSamplerState:dev->stretchSamplers[linear ? 1 : 0] atIndex:0];
				[enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
				[enc endEncoding];
			}
			MarkStretchCopied( src, srcFace, srcMip, dst, dstFace, dstMip, rect );
			return;
		}

		id<MTLTexture> dstResolve = src->isSrgbPrimary ? dst->srgbTex : dst->mtlTex;
		bool fullExact = srcMip == 0 && dstMip == 0 && dst->kind == 0 &&
			dstResolve != nil &&
			sx0 == 0 && sy0 == 0 && sx1 == (int)src->width && sy1 == (int)src->height &&
			dx0 == 0 && dy0 == 0 && dx1 == (int)dst->width && dy1 == (int)dst->height &&
			src->width == dst->width && src->height == dst->height && src->mtlFormat == dstResolve.pixelFormat;
		if ( fullExact )
		{
			@autoreleasepool
			{
				MTLRenderPassDescriptor *rpd = [MTLRenderPassDescriptor renderPassDescriptor];
				rpd.colorAttachments[0].texture = src->mtlTex;
				rpd.colorAttachments[0].loadAction = MTLLoadActionLoad;
				rpd.colorAttachments[0].resolveTexture = dstResolve;
				rpd.colorAttachments[0].storeAction = MTLStoreActionStoreAndMultisampleResolve;
				id<MTLRenderCommandEncoder> enc = [dev->cmdBuf renderCommandEncoderWithDescriptor:rpd];
				if ( enc )
					[enc endEncoding];
			}
			if ( dev->statsEnabled )
				dev->statsHwStandaloneResolves++;
			MarkStretchCopied( src, srcFace, srcMip, dst, dstFace, dstMip, rect );
			return;
		}
	}

	if ( src->sampleCount == dst->sampleCount && !src->isDS && !dst->isDS && sw == dw && sh == dh && sx0 >= 0 && sy0 >= 0 && dx0 >= 0 && dy0 >= 0 )
	{
		id<MTLTexture> srcRaw = ( src->isSrgbPrimary && src->linearTex ) ? src->linearTex : src->mtlTex;
		id<MTLTexture> dstRaw = ( dst->isSrgbPrimary && dst->linearTex ) ? dst->linearTex : dst->mtlTex;
		uint32_t srcW = std::max( 1u, src->width >> srcMip );
		uint32_t srcH = std::max( 1u, src->height >> srcMip );
		uint32_t dstW = std::max( 1u, dst->width >> dstMip );
		uint32_t dstH = std::max( 1u, dst->height >> dstMip );
		if ( srcRaw.pixelFormat == dstRaw.pixelFormat && (uint32_t)sx1 <= srcW && (uint32_t)sy1 <= srcH && (uint32_t)dx1 <= dstW && (uint32_t)dy1 <= dstH )
		{
			@autoreleasepool
			{
				id<MTLBlitCommandEncoder> blit = [dev->cmdBuf blitCommandEncoder];
				[blit copyFromTexture:srcRaw
				          sourceSlice:( src->kind == 1 ? ( srcFace % 6 ) : 0 )
				          sourceLevel:srcMip
				         sourceOrigin:MTLOriginMake( (NSUInteger)sx0, (NSUInteger)sy0, 0 )
				           sourceSize:MTLSizeMake( (NSUInteger)sw, (NSUInteger)sh, 1 )
				            toTexture:dstRaw
				     destinationSlice:( dst->kind == 1 ? ( dstFace % 6 ) : 0 )
				     destinationLevel:dstMip
				    destinationOrigin:MTLOriginMake( (NSUInteger)dx0, (NSUInteger)dy0, 0 )];
				[blit endEncoding];
			}
			MarkStretchCopied( src, srcFace, srcMip, dst, dstFace, dstMip, rect );
			return;
		}
	}

	if ( dst->isDS || src->isDS )
		return;

	@autoreleasepool
	{
		if ( src->sampleCount > 1 && src->resolveTex )
			EnsureResolved( dev, src, false );
		bool use1xResolved = ( src->sampleCount > 1 && src->resolveTex != nil );
		uint32_t mode = ( src->sampleCount > 1 && !use1xResolved ) ? 1u : 0u;
		id<MTLTexture> srcView = use1xResolved
			? src->resolveTex
			: ( ( src->isSrgbPrimary && src->linearTex ) ? src->linearTex : src->mtlTex );
		id<MTLTexture> dstRaw = ( use1xResolved && src->isSrgbPrimary && !dst->isSrgbPrimary && dst->srgbTex )
			? dst->srgbTex
			: ( ( dst->isSrgbPrimary && dst->linearTex ) ? dst->linearTex : dst->mtlTex );
		id<MTLRenderPipelineState> pso = GetStretchPSO( dev, dstRaw.pixelFormat, dst->sampleCount, mode );
		if ( !pso ) return;

		if ( src->sampleCount == 1 && ( src->kind == 1 || srcMip != 0 ) )
		{
			srcView = [srcView newTextureViewWithPixelFormat:srcView.pixelFormat
			                                     textureType:MTLTextureType2D
			                                          levels:NSMakeRange( srcMip, 1 )
			                                          slices:NSMakeRange( src->kind == 1 ? ( srcFace % 6 ) : 0, 1 )];
			[srcView autorelease];
		}

		uint32_t srcMipW = std::max( 1u, src->width >> srcMip );
		uint32_t srcMipH = std::max( 1u, src->height >> srcMip );
		uint32_t dstMipW = std::max( 1u, dst->width >> dstMip );
		uint32_t dstMipH = std::max( 1u, dst->height >> dstMip );

		MTLRenderPassDescriptor *rpd = [MTLRenderPassDescriptor renderPassDescriptor];
		rpd.colorAttachments[0].texture = dstRaw;
		rpd.colorAttachments[0].level = dstMip;
		rpd.colorAttachments[0].slice = ( dst->kind == 1 ) ? ( dstFace % 6 ) : 0;
		bool fullDst = ( dx0 == 0 && dy0 == 0 && dx1 == (int)dstMipW && dy1 == (int)dstMipH );
		rpd.colorAttachments[0].loadAction = fullDst ? MTLLoadActionDontCare : MTLLoadActionLoad;
		rpd.colorAttachments[0].storeAction = MTLStoreActionStore;

		id<MTLRenderCommandEncoder> enc = [dev->cmdBuf renderCommandEncoderWithDescriptor:rpd];
		if ( !enc ) return;

		MTLViewport vp = { (double)dx0, (double)dy0, (double)dw, (double)dh, 0.0, 1.0 };
		[enc setViewport:vp];
		[enc setRenderPipelineState:pso];
		float uvRect[4] = {
			(float)sx0 / (float)srcMipW,
			(float)sy0 / (float)srcMipH,
			(float)sx1 / (float)srcMipW,
			(float)sy1 / (float)srcMipH
		};
		[enc setVertexBytes:uvRect length:sizeof( uvRect ) atIndex:0];
		[enc setFragmentTexture:srcView atIndex:0];
		[enc setFragmentSamplerState:dev->stretchSamplers[linear ? 1 : 0] atIndex:0];
		[enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
		[enc endEncoding];
		MarkStretchCopied( src, srcFace, srcMip, dst, dstFace, dstMip, rect );
		if ( dev->statsEnabled && mode == 1u )
			dev->statsSwMSResolves++;
	}
}

void DrawBackendPrimitive(
	BackendDevice *dev,
	const PipelineStateDesc &psoDesc,
	const BackendVSUniforms &vsU,
	const BackendPSUniforms &psU,
	BackendBuffer *const vbs[4],
	const uint32_t vbOffsets[4],
	BackendTexture *const textures[16],
	const SamplerBindingDesc samplers[16],
	BackendTexture *const vertexTextures[4],
	const SamplerBindingDesc vertexSamplers[4],
	uint32_t primType,
	uint32_t startVertex,
	uint32_t primCount )
{
	if ( !dev || primCount == 0 ) return;
	MTLPrimitiveType mtlType;
	NSUInteger vertCount = 0;
	if ( !PrimCountToVerts( primType, primCount, mtlType, vertCount ) )
		return;

	if ( !BindCommonDrawState( dev, psoDesc, vsU, psU, vbs, vbOffsets, textures, samplers, vertexTextures, vertexSamplers, true ) )
		return;

	[dev->renderEnc drawPrimitives:mtlType vertexStart:startVertex vertexCount:vertCount];
	dev->encDrawCount++;
	dev->frameDrawCount++;
	if ( dev->statsEnabled ) dev->statsDraws++;
}

void DrawBackendIndexedPrimitive(
	BackendDevice *dev,
	const PipelineStateDesc &psoDesc,
	const BackendVSUniforms &vsU,
	const BackendPSUniforms &psU,
	BackendBuffer *const vbs[4],
	const uint32_t vbOffsets[4],
	BackendBuffer *ib,
	bool index32,
	BackendTexture *const textures[16],
	const SamplerBindingDesc samplers[16],
	BackendTexture *const vertexTextures[4],
	const SamplerBindingDesc vertexSamplers[4],
	uint32_t primType,
	int32_t baseVertex,
	uint32_t startIndex,
	uint32_t primCount )
{
	if ( !dev || !ib || primCount == 0 ) return;
	id<MTLBuffer> mtlIB = ib->buffers[ib->currentSlot];
	if ( !mtlIB ) return;

	MTLPrimitiveType mtlType;
	NSUInteger idxCount = 0;
	if ( !PrimCountToVerts( primType, primCount, mtlType, idxCount ) )
		return;

	if ( !BindCommonDrawState( dev, psoDesc, vsU, psU, vbs, vbOffsets, textures, samplers, vertexTextures, vertexSamplers, true ) )
		return;

	MTLIndexType idxType = index32 ? MTLIndexTypeUInt32 : MTLIndexTypeUInt16;
	NSUInteger idxOff = (NSUInteger)startIndex * ( index32 ? 4u : 2u );

	[dev->renderEnc drawIndexedPrimitives:mtlType
	                            indexCount:idxCount
	                             indexType:idxType
	                           indexBuffer:mtlIB
	                     indexBufferOffset:idxOff
	                         instanceCount:1
	                            baseVertex:(NSInteger)baseVertex
	                          baseInstance:0];
	dev->encDrawCount++;
	dev->frameDrawCount++;
	if ( dev->statsEnabled ) dev->statsDraws++;
}

void DrawBackendIndexedPrimitiveUP(
	BackendDevice *dev,
	const PipelineStateDesc &psoDesc,
	const BackendVSUniforms &vsU,
	const BackendPSUniforms &psU,
	const void *verts,
	uint32_t numVerts,
	uint32_t stride,
	const void *indices,
	bool index32,
	BackendTexture *const textures[16],
	const SamplerBindingDesc samplers[16],
	BackendTexture *const vertexTextures[4],
	const SamplerBindingDesc vertexSamplers[4],
	uint32_t primType,
	uint32_t primCount )
{
	if ( !dev || !verts || !indices || numVerts == 0 || stride == 0 || primCount == 0 )
		return;

	MTLPrimitiveType mtlType;
	NSUInteger idxCount = 0;
	if ( !PrimCountToVerts( primType, primCount, mtlType, idxCount ) )
		return;

	BackendBuffer *nullVBs[4] = { nullptr, nullptr, nullptr, nullptr };
	uint32_t zeroOffs[4] = { 0, 0, 0, 0 };
	if ( !BindCommonDrawState( dev, psoDesc, vsU, psU, nullVBs, zeroOffs, textures, samplers, vertexTextures, vertexSamplers, false ) )
		return;

	uint32_t vbSize = numVerts * stride;
	uint32_t vbOff = 0;
	id<MTLBuffer> vbBuf = AllocUpload( dev, vbSize, vbOff );
	std::memcpy( (uint8_t *)vbBuf.contents + vbOff, verts, vbSize );
	[dev->renderEnc setVertexBuffer:vbBuf offset:vbOff atIndex:0];
	dev->encBoundVB[0] = vbBuf;
	dev->encBoundVBOff[0] = vbOff;

	uint32_t ibSize = (uint32_t)idxCount * ( index32 ? 4u : 2u );
	uint32_t ibOff = 0;
	id<MTLBuffer> ibBuf = AllocUpload( dev, ibSize, ibOff );
	std::memcpy( (uint8_t *)ibBuf.contents + ibOff, indices, ibSize );

	[dev->renderEnc drawIndexedPrimitives:mtlType
	                            indexCount:idxCount
	                             indexType:( index32 ? MTLIndexTypeUInt32 : MTLIndexTypeUInt16 )
	                           indexBuffer:ibBuf
	                     indexBufferOffset:ibOff];
	dev->encDrawCount++;
	dev->frameDrawCount++;
	if ( dev->statsEnabled ) dev->statsDraws++;
}

void PresentBackend( BackendDevice *dev, BackendTexture *backbuffer )
{
	if ( !dev ) return;
	if ( dev->renderEnc != nil )
	{
		bool isBackbufferOnly = ( backbuffer && dev->encRT[0] == backbuffer && !dev->encHasColor[1] && !dev->encHasColor[2] && !dev->encHasColor[3] );
		bool discardColor = ( isBackbufferOnly && dev->encHasResolve[0] );
		bool discardDepth = ( backbuffer && dev->encRT[0] == backbuffer );
		EndRenderEncoder( dev, discardColor, discardDepth, discardDepth, BRK_PRESENT );
	}

	@autoreleasepool
	{
		if ( dev->metalLayer && backbuffer && backbuffer->mtlTex )
		{
			std::shared_ptr<SpaceObserverState> st = dev->spaceState;
			uint32_t curKick = st ? st->displaySyncKickGen.load( std::memory_order_acquire ) : 0u;
			bool wantSync = dev->currentVSync;
			bool kickChanged = ( curKick != dev->lastAppliedKickGen );
			if ( kickChanged )
				dev->lastAppliedKickGen = curKick;
			if ( [NSThread isMainThread] )
			{
				bool applied = ApplyMetalLayerSync( dev->metalLayer, dev->isFullscreen,
					dev->desiredDrawableW, dev->desiredDrawableH, wantSync, kickChanged );
				if ( st )
					st->lastSyncedVSync.store( wantSync, std::memory_order_release );
				if ( applied && dev->statsEnabled ) dev->statsKicks++;
			}
			else if ( st )
			{
				st->isFullscreen.store( dev->isFullscreen, std::memory_order_release );
				st->wantVSync.store( wantSync, std::memory_order_release );
				st->desiredDrawableW.store( dev->desiredDrawableW, std::memory_order_release );
				st->desiredDrawableH.store( dev->desiredDrawableH, std::memory_order_release );
				bool syncMismatch = ( st->lastSyncedVSync.load( std::memory_order_acquire ) != wantSync );
				bool periodicCheck = ( dev->isFullscreen && ( ( st->driftCounter.fetch_add( 1, std::memory_order_relaxed ) & 63u ) == 0u ) );
				if ( kickChanged || syncMismatch || periodicCheck )
				{
					if ( kickChanged && dev->statsEnabled ) dev->statsKicks++;
					ScheduleLayerSyncOnMain( st, kickChanged || syncMismatch );
				}
			}
			id<CAMetalDrawable> drawable = [dev->metalLayer nextDrawable];
			if ( drawable )
			{
				EnsureCommandBuffer( dev );
				id<MTLTexture> dstTex = drawable.texture;
				id<MTLTexture> srcTex = ( backbuffer->isSrgbPrimary && backbuffer->linearTex ) ? backbuffer->linearTex : backbuffer->mtlTex;
				uint32_t mode = dev->gammaIsIdentity ? 6u : 2u;
				if ( backbuffer->sampleCount > 1 && backbuffer->resolveTex != nil )
				{
					EnsureResolved( dev, backbuffer, true );
					srcTex = backbuffer->resolveTex;
					mode = backbuffer->isSrgbPrimary
						? ( dev->gammaIsIdentity ? 5u : 4u )
						: ( dev->gammaIsIdentity ? 6u : 2u );
				}
				else if ( backbuffer->sampleCount > 1 )
				{
					mode = 3u;
				}
				backbuffer->lastGpuCmdSeq = dev->currentCmdSeq;

				id<MTLRenderPipelineState> pso = GetStretchPSO( dev, dstTex.pixelFormat, 1, mode );
				if ( pso )
				{
					MTLRenderPassDescriptor *rpd = [MTLRenderPassDescriptor renderPassDescriptor];
					rpd.colorAttachments[0].texture = dstTex;
					rpd.colorAttachments[0].loadAction = MTLLoadActionDontCare;
					rpd.colorAttachments[0].storeAction = MTLStoreActionStore;
					id<MTLRenderCommandEncoder> enc = [dev->cmdBuf renderCommandEncoderWithDescriptor:rpd];
					if ( enc )
					{
						MTLViewport vp = { 0.0, 0.0, (double)dstTex.width, (double)dstTex.height, 0.0, 1.0 };
						[enc setViewport:vp];
						[enc setRenderPipelineState:pso];
						float uvRect[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
						[enc setVertexBytes:uvRect length:sizeof( uvRect ) atIndex:0];
						[enc setFragmentTexture:srcTex atIndex:0];
						if ( mode != 3u )
							[enc setFragmentSamplerState:dev->stretchSamplers[1] atIndex:0];
						if ( mode == 2u || mode == 3u || mode == 4u )
						{
							[enc setFragmentTexture:dev->gammaTex atIndex:1];
							[enc setFragmentSamplerState:dev->stretchSamplers[1] atIndex:1];
						}
						[enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
						[enc endEncoding];
						if ( dev->statsEnabled && mode == 3u )
							dev->statsSwMSResolves++;
					}
				}
				[dev->cmdBuf presentDrawable:drawable];
			}
		}

		CommitCommandBuffer( dev, false );
		dev->frameSeq++;

		if ( dev->dumpPassesActive )
		{
			std::fprintf( stderr, "[TOGL_METAL_PASSES] === End Frame %llu (draws=%u) ===\n",
				(unsigned long long)( dev->frameSeq - 1 ), dev->frameDrawCount );
			std::fflush( stderr );
			dev->dumpPassesActive = false;
			dev->dumpPassesDone = true;
		}
		else if ( dev->dumpPassesEnabled && !dev->dumpPassesDone && dev->frameSeq >= 200 && dev->frameDrawCount >= 150 )
		{
			dev->dumpPassesActive = true;
			dev->dumpPassIdx = 0;
			std::fprintf( stderr, "[TOGL_METAL_PASSES] === Begin Frame %llu ===\n", (unsigned long long)dev->frameSeq );
		}
		dev->frameDrawCount = 0;

		if ( dev->statsEnabled )
		{
			dev->statsFrames++;
			uint64_t now = NowNs();
			uint64_t elapsedNs = now - dev->statsWindowStartNs;
			if ( elapsedNs >= 2000000000ULL && dev->statsFrames > 0 )
			{
				double sec = (double)elapsedNs * 1e-9;
				double fps = (double)dev->statsFrames / sec;
				double frameMs = 1000.0 / fps;
				uint64_t gNs = dev->statsGpuNs->exchange( 0, std::memory_order_relaxed );
				uint64_t gSamples = dev->statsGpuSamples->exchange( 0, std::memory_order_relaxed );
				double gpuMs = gSamples > 0 ? ( (double)gNs * 1e-6 / (double)gSamples ) : 0.0;
				double f = (double)dev->statsFrames;
				uint32_t bbW = backbuffer ? backbuffer->width : 0;
				uint32_t bbH = backbuffer ? backbuffer->height : 0;
				uint32_t bbS = backbuffer ? backbuffer->sampleCount : 1;
				int stSync = dev->metalLayer ? ( dev->metalLayer.displaySyncEnabled ? 1 : 0 ) : -1;
				int stAct = dev->spaceState ? ( dev->spaceState->isActiveApp.load( std::memory_order_relaxed ) ? 1 : 0 ) : -1;
				int stKey = dev->spaceState ? ( dev->spaceState->isKeyWindow.load( std::memory_order_relaxed ) ? 1 : 0 ) : -1;
				int stSpc = dev->spaceState ? ( dev->spaceState->isOnActiveSpace.load( std::memory_order_relaxed ) ? 1 : 0 ) : -1;
				int stVis = dev->spaceState ? ( dev->spaceState->isVisible.load( std::memory_order_relaxed ) ? 1 : 0 ) : -1;
				std::fprintf( stderr,
					"[TOGL_METAL_STATS] %ux%u %uxMSAA | fps=%.1f frameMs=%.2f gpuMs=%.2f | "
					"passes/f=%.1f msaaPasses/f=%.1f draws/f=%.1f | "
					"brk(qry=%.1f upl=%.1f clr=%.1f rt=%.1f str=%.1f prs=%.1f rdb=%.1f) | "
					"inClr=%.1f hwTileRes=%.1f hwStandRes=%.1f swMSRes=%.1f | "
					"sync=%d act=%d key=%d spc=%d vis=%d kicks=%u\n",
					bbW, bbH, bbS, fps, frameMs, gpuMs,
					dev->statsRenderPasses / f, dev->statsMsaaPasses / f, dev->statsDraws / f,
					dev->statsBreaks[BRK_QUERY] / f, dev->statsBreaks[BRK_UPLOAD] / f,
					dev->statsBreaks[BRK_CLEAR] / f, dev->statsBreaks[BRK_SETRT] / f,
					dev->statsBreaks[BRK_STRETCH] / f, dev->statsBreaks[BRK_PRESENT] / f,
					dev->statsBreaks[BRK_READBACK] / f,
					dev->statsInlineDepthClears / f, dev->statsHwTileResolves / f,
					dev->statsHwStandaloneResolves / f, dev->statsSwMSResolves / f,
					stSync, stAct, stKey, stSpc, stVis, dev->statsKicks );
				std::fflush( stderr );

				dev->statsWindowStartNs = now;
				dev->statsFrames = 0;
				dev->statsRenderPasses = 0;
				dev->statsMsaaPasses = 0;
				dev->statsDraws = 0;
				std::memset( dev->statsBreaks, 0, sizeof( dev->statsBreaks ) );
				dev->statsInlineDepthClears = 0;
				dev->statsHwTileResolves = 0;
				dev->statsHwStandaloneResolves = 0;
				dev->statsSwMSResolves = 0;
				dev->statsKicks = 0;
			}
		}
	}
}

void FlushBackend( BackendDevice *dev )
{
	if ( !dev ) return;
	CommitCommandBuffer( dev, true );
}

} // namespace togl_metal
