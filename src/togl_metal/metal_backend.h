#ifndef TOGL_METAL_BACKEND_H
#define TOGL_METAL_BACKEND_H

#pragma once

#include <stdint.h>
#include <stddef.h>
#include <vector>

struct DX9ShaderMetadata;

namespace togl_metal
{

enum PixelFmt
{
	PF_BGRA8 = 0,
	PF_BGRA8_SRGB,
	PF_RGBA8,
	PF_RGBA8_SRGB,
	PF_A8,
	PF_RG8_SNORM,
	PF_RGBA8_SNORM,
	PF_BC1,
	PF_BC1_SRGB,
	PF_BC2,
	PF_BC2_SRGB,
	PF_BC3,
	PF_BC3_SRGB,
	PF_BC4,
	PF_BC5,
	PF_RGBA16F,
	PF_RGBA16,
	PF_R16F,
	PF_RG16F,
	PF_R32F,
	PF_RG32F,
	PF_RGBA32F,
	PF_D32F,
	PF_D32F_S8,
};

struct BackendTexture;
struct BackendBuffer;
struct BackendShader;
struct BackendQuery;
struct BackendDevice;

struct BackendVSUniforms
{
	float c[256][4];
	int32_t i[16][4];
	uint32_t b;
	uint32_t padB[3];
	float clipPlanes[6][4];
	uint32_t clipPlaneMask;
	uint32_t padC[3];
	float screenParams[4];
};

struct BackendPSUniforms
{
	float c[256][4];
	int32_t i[16][4];
	uint32_t b;
	uint32_t alphaTestEnable;
	uint32_t alphaFunc;
	float alphaRef;
	uint32_t srgbWriteEnable;
	uint32_t shadowSamplerMask;
	uint32_t pad0;
	uint32_t pad1;
};

struct VertexAttribBinding
{
	uint8_t attrIndex;
	uint8_t stream;
	uint16_t offset;
	uint8_t declType; // D3DDECLTYPE
};

struct SamplerBindingDesc
{
	uint32_t addressU;
	uint32_t addressV;
	uint32_t addressW;
	uint32_t minFilter;
	uint32_t magFilter;
	uint32_t mipFilter;
	uint32_t borderColor;
	uint32_t maxMipLevel;
	uint32_t maxAniso;
	bool srgb;
};

struct PipelineStateDesc
{
	BackendShader *vs;
	BackendShader *ps;
	uint64_t declHash;
	const VertexAttribBinding *attribs;
	uint32_t attribCount;
	const uint32_t *streamStrides;
	uint32_t streamCount;

	BackendTexture *rt[4];
	uint32_t rtFace[4];
	uint32_t rtMip[4];
	BackendTexture *ds;

	uint32_t colorWriteMask[4];
	bool blendEnable;
	uint32_t srcBlend;
	uint32_t dstBlend;
	uint32_t blendOp;
	bool separateAlphaBlend;
	uint32_t srcBlendAlpha;
	uint32_t dstBlendAlpha;
	uint32_t blendOpAlpha;
	bool alphaToCoverage;
	bool srgbWriteEnable;

	bool zEnable;
	bool zWriteEnable;
	uint32_t zFunc;
	bool stencilEnable;
	uint32_t stencilFunc;
	uint32_t stencilFail;
	uint32_t stencilZFail;
	uint32_t stencilPass;
	uint32_t stencilRef;
	uint32_t stencilReadMask;
	uint32_t stencilWriteMask;
	bool twoSidedStencil;
	uint32_t ccwStencilFunc;
	uint32_t ccwStencilFail;
	uint32_t ccwStencilZFail;
	uint32_t ccwStencilPass;

	uint32_t cullMode; // 1=NONE, 2=CW, 3=CCW
	uint32_t fillMode; // 2=WIREFRAME, 3=SOLID
	float depthBias;
	float slopeScaledDepthBias;
};

struct DisplayModeInfo
{
	uint32_t width;
	uint32_t height;
	uint32_t refreshRate;
};

bool HasMetalDevice();
bool SupportsMetalSampleCount( uint32_t sampleCount );
void GetAdapterInfo( char *descOut, size_t descCap, uint64_t *vramOut );
void GetWindowDrawableSize( void *sdlWindow, int *wOut, int *hOut );
void GetDesktopDisplayModeInfo( int displayIndex, DisplayModeInfo *outMode );
void EnumerateDisplayModes( int displayIndex, std::vector<DisplayModeInfo> *outModes );

BackendDevice *CreateBackendDevice( void *sdlWindow, uint32_t width, uint32_t height, bool vsync );
void DestroyBackendDevice( BackendDevice *dev );
void ResizeBackendDevice( BackendDevice *dev, void *sdlWindow, uint32_t width, uint32_t height, bool vsync );
void SetBackendVSync( BackendDevice *dev, bool vsync );
void SetBackendGammaRamp( BackendDevice *dev, const uint16_t r[256], const uint16_t g[256], const uint16_t b[256] );

BackendTexture *CreateBackendTexture( BackendDevice *dev, int kind /*0=2D,1=Cube,2=3D*/, uint32_t w, uint32_t h, uint32_t d, uint32_t levels, PixelFmt fmt, bool isRT, bool isDS, const char *label, uint32_t sampleCount = 1 );
void DestroyBackendTexture( BackendTexture *tex );
void UploadBackendTexture( BackendTexture *tex, uint32_t face, uint32_t mip, uint32_t x, uint32_t y, uint32_t z, uint32_t w, uint32_t h, uint32_t d, const void *data, uint32_t rowPitch, uint32_t slicePitch );
void ReadbackBackendTexture( BackendDevice *dev, BackendTexture *tex, uint32_t face, uint32_t mip, uint32_t x, uint32_t y, uint32_t w, uint32_t h, void *dst, uint32_t rowPitch );

BackendBuffer *CreateBackendBuffer( BackendDevice *dev, uint32_t size, bool dynamic );
void DestroyBackendBuffer( BackendBuffer *buf );
void *LockBackendBuffer( BackendBuffer *buf, uint32_t offset, bool discard );
void CopyToBackendBuffer( BackendBuffer *buf, uint32_t offset, const void *data, uint32_t size );

BackendShader *CreateBackendShader( BackendDevice *dev, const DX9ShaderMetadata &meta, const char *mslSource, const char *entryName, char *errOut, size_t errCap );
void DestroyBackendShader( BackendShader *sh );

BackendQuery *CreateBackendQuery( BackendDevice *dev, bool isOcclusion );
void DestroyBackendQuery( BackendDevice *dev, BackendQuery *q );
void IssueBackendQuery( BackendDevice *dev, BackendQuery *q, bool begin, bool end );
bool GetBackendQueryData( BackendDevice *dev, BackendQuery *q, bool flush, uint64_t *resultOut );

void SetBackendRenderTargets( BackendDevice *dev, BackendTexture *const rt[4], const uint32_t face[4], const uint32_t mip[4], BackendTexture *ds );
void SetBackendViewport( BackendDevice *dev, uint32_t x, uint32_t y, uint32_t w, uint32_t h, float minZ, float maxZ );
void SetBackendScissor( BackendDevice *dev, bool enabled, int left, int top, int right, int bottom );

void ClearBackend( BackendDevice *dev, bool color, float r, float g, float b, float a, bool depth, float z, bool stencil, uint32_t s );
void StretchRectBackend( BackendDevice *dev, BackendTexture *src, uint32_t srcFace, uint32_t srcMip, int sx0, int sy0, int sx1, int sy1, BackendTexture *dst, uint32_t dstFace, uint32_t dstMip, int dx0, int dy0, int dx1, int dy1, bool linear );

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
	uint32_t primType, // D3DPRIMITIVETYPE
	uint32_t startVertex,
	uint32_t primCount );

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
	uint32_t primCount );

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
	uint32_t primCount );

void PresentBackend( BackendDevice *dev, BackendTexture *backbuffer );
void FlushBackend( BackendDevice *dev );

} // namespace togl_metal

#endif // TOGL_METAL_BACKEND_H
