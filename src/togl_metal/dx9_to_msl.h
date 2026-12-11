#ifndef TOGL_METAL_DX9_TO_MSL_H
#define TOGL_METAL_DX9_TO_MSL_H

#pragma once

#include <stdint.h>
#include <string>

struct DX9ShaderMetadata
{
	bool isPixelShader = false;
	uint32_t majorVersion = 0;
	uint32_t minorVersion = 0;

	uint32_t maxConstF = 0;       // High-water mark of float4 constants (c0..c255)
	uint32_t maxConstBone = 0;    // High-water mark >= 58 (bone slots)
	uint32_t maxConstI = 0;       // High-water mark of int4 constants (i0..i15)
	uint32_t constBoolMask = 0;   // Bitmask of bool constants (b0..b15)
	bool usesRelativeAddr = false;

	uint32_t samplerMask = 0;     // Bitmask of used samplers s0..s15
	uint8_t samplerTypes[16];     // 0=2D, 1=CUBE, 2=3D, 3=UNUSED

	uint8_t vtxAttribMap[16];     // (usage << 4) | usageIndex, 0xFF = unused
	uint32_t vtxAttribMask = 0;   // Bitmask of declared/used v0..v15 in VS

	uint32_t vsOutTexCoordMask = 0; // Bitmask of TEXCOORD0..15 written by VS
	uint32_t vsOutColorMask = 0;    // Bitmask of COLOR0..3 written by VS
	bool vsOutFog = false;
	bool vsOutPointSize = false;

	uint32_t psInTexCoordMask = 0;  // Bitmask of TEXCOORD0..15 read by PS
	uint32_t psInColorMask = 0;     // Bitmask of COLOR0..3 read by PS
	bool psInVPos = false;
	bool psInVFace = false;

	uint32_t centroidMask = 0;
	uint32_t renderTargetMask = 0;  // Bitmask of oC0..oC3 written by PS
	bool writesDepth = false;

	std::string entryName;
	std::string mslSource;
};

// Translate raw DX9 SM 1.1 / 2.0 / 2.0b / 3.0 bytecode into Metal Shading Language.
// pByteCode: pointer to DX9 shader DWORD stream ending with 0x0000FFFF.
// byteSize: byte size of bytecode (if 0, scans until D3DSIO_END).
// centroidMask: optional centroid mask from VCS header for ps_2_b texcoord inputs.
// debugName: optional shader name embedded in MSL comment for diagnostics.
// outMeta: receives translated MSL source and reflection metadata.
// outError: optional error string if translation fails.
bool TranslateDX9ToMSL(
	const uint32_t *pByteCode,
	size_t byteSize,
	uint32_t centroidMask,
	const char *debugName,
	DX9ShaderMetadata *outMeta,
	std::string *outError = nullptr );

#endif // TOGL_METAL_DX9_TO_MSL_H
