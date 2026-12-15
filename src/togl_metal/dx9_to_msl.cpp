#include "dx9_to_msl.h"

#include <stdio.h>
#include <string.h>
#include <math.h>
#include <vector>
#include <string>
#include <sstream>
#include <algorithm>

namespace
{

enum D3DSIO
{
	OP_NOP          = 0,
	OP_MOV          = 1,
	OP_ADD          = 2,
	OP_SUB          = 3,
	OP_MAD          = 4,
	OP_MUL          = 5,
	OP_RCP          = 6,
	OP_RSQ          = 7,
	OP_DP3          = 8,
	OP_DP4          = 9,
	OP_MIN          = 10,
	OP_MAX          = 11,
	OP_SLT          = 12,
	OP_SGE          = 13,
	OP_EXP          = 14,
	OP_LOG          = 15,
	OP_LIT          = 16,
	OP_DST          = 17,
	OP_LRP          = 18,
	OP_FRC          = 19,
	OP_M4x4         = 20,
	OP_M4x3         = 21,
	OP_M3x4         = 22,
	OP_M3x3         = 23,
	OP_M3x2         = 24,
	OP_CALL         = 25,
	OP_CALLNZ       = 26,
	OP_LOOP         = 27,
	OP_RET          = 28,
	OP_ENDLOOP      = 29,
	OP_LABEL        = 30,
	OP_DCL          = 31,
	OP_POW          = 32,
	OP_CRS          = 33,
	OP_SGN          = 34,
	OP_ABS          = 35,
	OP_NRM          = 36,
	OP_SINCOS       = 37,
	OP_REP          = 38,
	OP_ENDREP       = 39,
	OP_IF           = 40,
	OP_IFC          = 41,
	OP_ELSE         = 42,
	OP_ENDIF        = 43,
	OP_BREAK        = 44,
	OP_BREAKC       = 45,
	OP_MOVA         = 46,
	OP_DEFB         = 47,
	OP_DEFI         = 48,

	OP_TEXCOORD     = 64,
	OP_TEXKILL      = 65,
	OP_TEX          = 66,
	OP_EXPP         = 78,
	OP_LOGP         = 79,
	OP_CND          = 80,
	OP_DEF          = 81,
	OP_CMP          = 88,
	OP_DP2ADD       = 90,
	OP_DSX          = 91,
	OP_DSY          = 92,
	OP_TEXLDD       = 93,
	OP_SETP         = 94,
	OP_TEXLDL       = 95,
	OP_BREAKP       = 96,

	OP_PHASE        = 0xFFFD,
	OP_COMMENT      = 0xFFFE,
	OP_END          = 0xFFFF,
};

enum D3DSPR
{
	REG_TEMP        = 0,
	REG_INPUT       = 1,
	REG_CONST       = 2,
	REG_ADDR_TEX    = 3, // ADDR in VS, TEXTURE in PS
	REG_RASTOUT     = 4,
	REG_ATTROUT     = 5,
	REG_TEXCRDOUT   = 6, // TEXCRDOUT in VS2, OUTPUT in VS3
	REG_CONSTINT    = 7,
	REG_COLOROUT    = 8,
	REG_DEPTHOUT    = 9,
	REG_SAMPLER     = 10,
	REG_CONST2      = 11,
	REG_CONST3      = 12,
	REG_CONST4      = 13,
	REG_CONSTBOOL   = 14,
	REG_LOOP        = 15,
	REG_TEMPFLOAT16 = 16,
	REG_MISCTYPE    = 17,
	REG_LABEL       = 18,
	REG_PREDICATE   = 19,
};

enum D3DSRCMOD
{
	SRCMOD_NONE    = 0,
	SRCMOD_NEG     = 1,
	SRCMOD_BIAS    = 2,
	SRCMOD_BIASNEG = 3,
	SRCMOD_SIGN    = 4,
	SRCMOD_SIGNNEG = 5,
	SRCMOD_COMP    = 6,
	SRCMOD_X2      = 7,
	SRCMOD_X2NEG   = 8,
	SRCMOD_DZ      = 9,
	SRCMOD_DW      = 10,
	SRCMOD_ABS     = 11,
	SRCMOD_ABSNEG  = 12,
	SRCMOD_NOT     = 13,
};

struct Operand
{
	uint32_t token = 0;
	uint32_t relToken = 0;
	bool hasRelAddr = false;

	uint32_t regType() const { return ((token >> 28) & 0x7u) | (((token >> 11) & 0x3u) << 3); }
	uint32_t regNum() const
	{
		uint32_t rt = regType();
		uint32_t rn = token & 0x7FFu;
		if ( rt == REG_CONST2 ) rn += 2048;
		else if ( rt == REG_CONST3 ) rn += 4096;
		else if ( rt == REG_CONST4 ) rn += 6144;
		return rn;
	}
	uint32_t writeMask() const { return (token >> 16) & 0xFu; }
	uint32_t dstMod() const { return (token >> 20) & 0xFu; }
	uint32_t swizzle() const { return (token >> 16) & 0xFFu; }
	uint32_t srcMod() const { return (token >> 24) & 0xFu; }
	uint32_t relRegType() const { return ((relToken >> 28) & 0x7u) | (((relToken >> 11) & 0x3u) << 3); }
	uint32_t relComp() const { return (relToken >> 16) & 0x3u; }
};

struct Instruction
{
	uint32_t token = 0;
	uint32_t opcode = 0;
	uint32_t control = 0;
	bool predicated = false;
	bool coissue = false;
	uint32_t dclToken = 0;
	Operand dclTarget;
	std::vector<Operand> operands;
	uint32_t rawData[4] = {0, 0, 0, 0};
};

struct DefConstF
{
	uint32_t index = 0;
	float v[4] = {0, 0, 0, 0};
};

struct DefConstI
{
	uint32_t index = 0;
	int32_t v[4] = {0, 0, 0, 0};
};

struct DefConstB
{
	uint32_t index = 0;
	bool v = false;
};

struct SemanticDecl
{
	bool present = false;
	uint32_t usage = 0;
	uint32_t usageIndex = 0;
	uint32_t writeMask = 0xF;
	bool centroid = false;
};

inline char CompChar( uint32_t c )
{
	static const char kChars[4] = { 'x', 'y', 'z', 'w' };
	return kChars[c & 3u];
}

std::string WriteMaskStr( uint32_t mask )
{
	std::string s;
	if ( mask & 1 ) s += 'x';
	if ( mask & 2 ) s += 'y';
	if ( mask & 4 ) s += 'z';
	if ( mask & 8 ) s += 'w';
	return s;
}

std::string SwizzleStr( uint32_t swz )
{
	std::string s;
	s += CompChar( swz & 3u );
	s += CompChar( (swz >> 2) & 3u );
	s += CompChar( (swz >> 4) & 3u );
	s += CompChar( (swz >> 6) & 3u );
	return s;
}

std::string FloatLiteral( float f )
{
	if ( f == 0.0f )
		return "0.0f";
	if ( isnan( f ) )
		return "as_type<float>(0x7FC00000u)";
	if ( isinf( f ) )
		return f > 0 ? "INFINITY" : "(-INFINITY)";
	char buf[64];
	// Exact round-trip hex or concise decimal
	snprintf( buf, sizeof( buf ), "%.9g", f );
	std::string s( buf );
	if ( s.find( '.' ) == std::string::npos && s.find( 'e' ) == std::string::npos && s.find( 'E' ) == std::string::npos )
		s += ".0";
	s += 'f';
	return s;
}

std::string SemanticName( uint32_t usage, uint32_t idx )
{
	char buf[48];
	switch ( usage )
	{
	case 5: // D3DDECLUSAGE_TEXCOORD
		snprintf( buf, sizeof( buf ), "TEXCOORD%u", idx );
		return buf;
	case 10: // D3DDECLUSAGE_COLOR
		snprintf( buf, sizeof( buf ), "COLOR%u", idx );
		return buf;
	case 11: // D3DDECLUSAGE_FOG
		return "FOG";
	case 3: // NORMAL
		snprintf( buf, sizeof( buf ), "NORMAL%u", idx );
		return buf;
	case 0: // POSITION
		snprintf( buf, sizeof( buf ), "POSITION%u", idx );
		return buf;
	default:
		snprintf( buf, sizeof( buf ), "SEM_%u_%u", usage, idx );
		return buf;
	}
}

const char *CompareOpStr( uint32_t cmp )
{
	switch ( cmp )
	{
	case 1: return ">";
	case 2: return "==";
	case 3: return ">=";
	case 4: return "<";
	case 5: return "!=";
	case 6: return "<=";
	default: return "==";
	}
}

} // namespace

bool TranslateDX9ToMSL(
	const uint32_t *pByteCode,
	size_t byteSize,
	uint32_t centroidMask,
	const char *debugName,
	DX9ShaderMetadata *outMeta,
	std::string *outError )
{
	if ( !pByteCode || !outMeta )
	{
		if ( outError ) *outError = "Null bytecode or metadata pointer";
		return false;
	}

	*outMeta = DX9ShaderMetadata();
	memset( outMeta->samplerTypes, 3, sizeof( outMeta->samplerTypes ) );
	memset( outMeta->vtxAttribMap, 0xFF, sizeof( outMeta->vtxAttribMap ) );
	outMeta->centroidMask = centroidMask;

	size_t maxDwords = ( byteSize >= 4 ) ? ( byteSize / 4 ) : ( 1u << 20 );
	uint32_t verToken = pByteCode[0];
	uint32_t verType = ( verToken >> 16 ) & 0xFFFFu;
	uint32_t verMaj = ( verToken >> 8 ) & 0xFFu;
	uint32_t verMin = verToken & 0xFFu;

	bool isPS = false;
	if ( verType == 0xFFFFu )
		isPS = true;
	else if ( verType == 0xFFFEu )
		isPS = false;
	else
	{
		if ( outError ) *outError = "Invalid DX9 shader version token";
		return false;
	}

	outMeta->isPixelShader = isPS;
	outMeta->majorVersion = verMaj;
	outMeta->minorVersion = verMin;
	outMeta->entryName = isPS ? "ps_main" : "vs_main";

	// Decode instruction stream
	std::vector<Instruction> insts;
	std::vector<DefConstF> defFs;
	std::vector<DefConstI> defIs;
	std::vector<DefConstB> defBs;
	bool defFMap[256] = {};
	bool defIMap[16] = {};
	bool defBMap[16] = {};
	uint32_t defFIdx[256] = {};
	uint32_t defIIdx[16] = {};
	uint32_t defBIdx[16] = {};

	size_t idx = 1;
	while ( idx < maxDwords )
	{
		uint32_t tok = pByteCode[idx++];
		uint32_t op = tok & 0xFFFFu;
		if ( op == OP_END )
			break;
		if ( op == OP_COMMENT )
		{
			uint32_t commentLen = ( tok >> 16 ) & 0xFFFFu;
			if ( idx + commentLen > maxDwords )
			{
				if ( outError ) *outError = "Truncated comment token";
				return false;
			}
			idx += commentLen;
			continue;
		}
		if ( op == OP_PHASE )
			continue;

		std::vector<uint32_t> rawParams;
		if ( verMaj < 2 )
		{
			// SM 1.x: DEF/DEFI/DEFB have fixed data dwords, others terminate when bit 31 is 0.
			if ( op == OP_DEF || op == OP_DEFI )
			{
				for ( int k = 0; k < 5 && idx < maxDwords; ++k )
					rawParams.push_back( pByteCode[idx++] );
			}
			else if ( op == OP_DEFB )
			{
				for ( int k = 0; k < 2 && idx < maxDwords; ++k )
					rawParams.push_back( pByteCode[idx++] );
			}
			else
			{
				while ( idx < maxDwords && ( pByteCode[idx] & 0x80000000u ) )
					rawParams.push_back( pByteCode[idx++] );
			}
		}
		else
		{
			uint32_t instLen = ( tok >> 24 ) & 0xFu;
			if ( idx + instLen > maxDwords )
			{
				if ( outError ) *outError = "Truncated instruction parameters";
				return false;
			}
			for ( uint32_t k = 0; k < instLen; ++k )
				rawParams.push_back( pByteCode[idx++] );
		}

		Instruction inst;
		inst.token = tok;
		inst.opcode = op;
		inst.control = ( tok >> 16 ) & 0xFFu;
		inst.predicated = ( tok & 0x10000000u ) != 0;
		inst.coissue = ( tok & 0x40000000u ) != 0;

		if ( op == OP_DCL )
		{
			if ( rawParams.size() < 2 )
			{
				if ( outError ) *outError = "Malformed DCL instruction";
				return false;
			}
			inst.dclToken = rawParams[0];
			inst.dclTarget.token = rawParams[1];
			insts.push_back( inst );
			continue;
		}
		if ( op == OP_DEF )
		{
			if ( rawParams.size() < 5 )
			{
				if ( outError ) *outError = "Malformed DEF instruction";
				return false;
			}
			uint32_t regNum = rawParams[0] & 0x7FFu;
			DefConstF dc;
			dc.index = regNum;
			for ( int c = 0; c < 4; ++c )
				memcpy( &dc.v[c], &rawParams[1 + c], sizeof( float ) );
			if ( regNum < 256 )
			{
				defFMap[regNum] = true;
				defFIdx[regNum] = (uint32_t)defFs.size();
			}
			defFs.push_back( dc );
			continue;
		}
		if ( op == OP_DEFI )
		{
			if ( rawParams.size() < 5 )
			{
				if ( outError ) *outError = "Malformed DEFI instruction";
				return false;
			}
			uint32_t regNum = rawParams[0] & 0x7FFu;
			DefConstI di;
			di.index = regNum;
			for ( int c = 0; c < 4; ++c )
				memcpy( &di.v[c], &rawParams[1 + c], sizeof( int32_t ) );
			if ( regNum < 16 )
			{
				defIMap[regNum] = true;
				defIIdx[regNum] = (uint32_t)defIs.size();
			}
			defIs.push_back( di );
			continue;
		}
		if ( op == OP_DEFB )
		{
			if ( rawParams.size() < 2 )
			{
				if ( outError ) *outError = "Malformed DEFB instruction";
				return false;
			}
			uint32_t regNum = rawParams[0] & 0x7FFu;
			DefConstB db;
			db.index = regNum;
			db.v = ( rawParams[1] != 0 );
			if ( regNum < 16 )
			{
				defBMap[regNum] = true;
				defBIdx[regNum] = (uint32_t)defBs.size();
			}
			defBs.push_back( db );
			continue;
		}

		// Parse operands (combining relative address tokens in SM2+)
		size_t p = 0;
		while ( p < rawParams.size() )
		{
			Operand opr;
			opr.token = rawParams[p++];
			if ( verMaj >= 2 && ( opr.token & 0x00002000u ) && p < rawParams.size() )
			{
				opr.hasRelAddr = true;
				opr.relToken = rawParams[p++];
			}
			else if ( verMaj < 2 && ( opr.token & 0x00002000u ) )
			{
				opr.hasRelAddr = true;
				opr.relToken = 0x80000000u | ( REG_ADDR_TEX << 28 ); // a0.x implicit in vs_1_1
			}
			inst.operands.push_back( opr );
		}
		if ( inst.predicated && !inst.operands.empty() )
		{
			// Predicate token follows destination (or first operand for non-dst instructions)
			// In DX9 bytecode, predicate token is after dst if instruction has dst, else first.
			// Track if ever encountered.
		}

		insts.push_back( inst );
	}

	// Pass 1: Reflection & Register Usage Scan
	int maxTemp = -1;
	bool usesA0 = false;
	bool usesAL = false;
	bool usesPred = false;
	bool vsUsesFog = false;
	bool vsUsesPts = false;
	bool vsInUsed[16] = {};
	SemanticDecl vsInDecl[16];
	bool vsOutAttrUsed[4] = {};     // oD0..oD3
	bool vsOutTexUsed[16] = {};     // oT0..oT15 (VS2)
	SemanticDecl vsOutDecl[16];     // o0..o15 (VS3)

	bool psInColorUsed[4] = {};     // v0..v3 (PS2)
	bool psInTexUsed[16] = {};      // t0..t15 (PS2)
	SemanticDecl psInDecl[16];      // v0..v15 (PS3)
	bool psOutColorUsed[4] = {};    // oC0..oC3
	bool psOutDepthUsed = false;
	bool hasRetInControlFlow = false;
	int cfDepth = 0;

	uint32_t maxConstF = 0;
	uint32_t maxConstI = 0;
	uint32_t constBoolMask = 0;

	auto noteReg = [&]( const Operand &opr, uint32_t matrixRows ) {
		uint32_t rt = opr.regType();
		uint32_t rn = opr.regNum();
		if ( opr.hasRelAddr )
		{
			outMeta->usesRelativeAddr = true;
			uint32_t rrt = opr.relRegType();
			if ( rrt == REG_LOOP ) usesAL = true;
			else usesA0 = true;
		}
		switch ( rt )
		{
		case REG_TEMP:
			if ( (int)rn > maxTemp ) maxTemp = (int)rn;
			break;
		case REG_INPUT:
			if ( !isPS )
			{
				if ( rn < 16 ) vsInUsed[rn] = true;
			}
			else
			{
				if ( verMaj < 3 )
				{
					if ( rn < 4 ) psInColorUsed[rn] = true;
				}
				else
				{
					if ( rn < 16 )
					{
						if ( !psInDecl[rn].present )
						{
							psInDecl[rn].usage = 5;
							psInDecl[rn].usageIndex = rn;
						}
						psInDecl[rn].present = true;
					}
				}
			}
			break;
		case REG_CONST:
		case REG_CONST2:
		case REG_CONST3:
		case REG_CONST4:
			if ( opr.hasRelAddr )
			{
				maxConstF = 256;
			}
			else if ( rn < 256 )
			{
				if ( !defFMap[rn] )
				{
					uint32_t endReg = rn + matrixRows;
					if ( endReg > 256 ) endReg = 256;
					if ( endReg > maxConstF ) maxConstF = endReg;
					if ( endReg > 58 && endReg > outMeta->maxConstBone )
						outMeta->maxConstBone = endReg;
				}
			}
			break;
		case REG_ADDR_TEX:
			if ( !isPS )
			{
				usesA0 = true;
			}
			else
			{
				if ( rn < 16 ) psInTexUsed[rn] = true;
			}
			break;
		case REG_RASTOUT:
			if ( !isPS )
			{
				if ( rn == 1 ) vsUsesFog = true;
				else if ( rn == 2 ) vsUsesPts = true;
			}
			break;
		case REG_ATTROUT:
			if ( !isPS && rn < 4 ) vsOutAttrUsed[rn] = true;
			break;
		case REG_TEXCRDOUT: // also REG_OUTPUT in VS3
			if ( !isPS )
			{
				if ( verMaj < 3 )
				{
					if ( rn < 16 ) vsOutTexUsed[rn] = true;
				}
				else
				{
					if ( rn < 16 ) vsOutDecl[rn].present = true;
				}
			}
			break;
		case REG_CONSTINT:
			if ( rn < 16 && !defIMap[rn] )
			{
				if ( rn + 1 > maxConstI ) maxConstI = rn + 1;
			}
			break;
		case REG_CONSTBOOL:
			if ( rn < 16 && !defBMap[rn] )
				constBoolMask |= ( 1u << rn );
			break;
		case REG_COLOROUT:
			if ( isPS && rn < 4 ) psOutColorUsed[rn] = true;
			break;
		case REG_DEPTHOUT:
			if ( isPS ) psOutDepthUsed = true;
			break;
		case REG_SAMPLER:
			if ( rn < 16 )
			{
				outMeta->samplerMask |= ( 1u << rn );
				if ( outMeta->samplerTypes[rn] == 3 )
					outMeta->samplerTypes[rn] = 0; // default 2D
			}
			break;
		case REG_MISCTYPE:
			if ( isPS )
			{
				if ( rn == 0 ) outMeta->psInVPos = true;
				else if ( rn == 1 ) outMeta->psInVFace = true;
			}
			break;
		case REG_LOOP:
			usesAL = true;
			break;
		case REG_PREDICATE:
			usesPred = true;
			break;
		default:
			break;
		}
	};

	for ( const Instruction &inst : insts )
	{
		if ( inst.opcode == OP_DCL )
		{
			uint32_t rt = inst.dclTarget.regType();
			uint32_t rn = inst.dclTarget.regNum();
			uint32_t wm = inst.dclTarget.writeMask();
			uint32_t usage = inst.dclToken & 0xFu;
			uint32_t usageIdx = ( inst.dclToken >> 16 ) & 0xFu;
			bool isCentroid = ( ( inst.dclTarget.dstMod() & 4u ) != 0 );

			if ( !isPS )
			{
				if ( rt == REG_INPUT && rn < 16 )
				{
					vsInUsed[rn] = true;
					vsInDecl[rn].present = true;
					vsInDecl[rn].usage = usage;
					vsInDecl[rn].usageIndex = usageIdx;
					vsInDecl[rn].writeMask = wm;
					outMeta->vtxAttribMap[rn] = (uint8_t)( ( (usage & 0xFu) << 4 ) | ( usageIdx & 0xFu ) );
					outMeta->vtxAttribMask |= ( 1u << rn );
				}
				else if ( rt == REG_SAMPLER && rn < 16 )
				{
					uint32_t texType = ( inst.dclToken >> 27 ) & 0xFu;
					outMeta->samplerMask |= ( 1u << rn );
					if ( texType == 3 ) outMeta->samplerTypes[rn] = 1; // CUBE
					else if ( texType == 4 ) outMeta->samplerTypes[rn] = 2; // 3D
					else outMeta->samplerTypes[rn] = 0; // 2D
				}
				else if ( rt == REG_TEXCRDOUT && rn < 16 ) // VS3 output
				{
					vsOutDecl[rn].present = true;
					vsOutDecl[rn].usage = usage;
					vsOutDecl[rn].usageIndex = usageIdx;
					vsOutDecl[rn].writeMask = wm;
					if ( usage == 5 && usageIdx < 16 ) outMeta->vsOutTexCoordMask |= ( 1u << usageIdx );
					else if ( usage == 10 && usageIdx < 4 ) outMeta->vsOutColorMask |= ( 1u << usageIdx );
					else if ( usage == 11 ) vsUsesFog = true;
					else if ( usage == 4 ) vsUsesPts = true;
				}
			}
			else
			{
				if ( rt == REG_SAMPLER && rn < 16 )
				{
					uint32_t texType = ( inst.dclToken >> 27 ) & 0xFu;
					outMeta->samplerMask |= ( 1u << rn );
					if ( texType == 3 ) outMeta->samplerTypes[rn] = 1; // CUBE
					else if ( texType == 4 ) outMeta->samplerTypes[rn] = 2; // 3D
					else outMeta->samplerTypes[rn] = 0; // 2D
				}
				else if ( rt == REG_ADDR_TEX && rn < 16 )
				{
					psInTexUsed[rn] = true;
					if ( isCentroid || ( ( centroidMask & ( 1u << rn ) ) != 0 ) )
						outMeta->centroidMask |= ( 1u << rn );
					outMeta->psInTexCoordMask |= ( 1u << rn );
				}
				else if ( rt == REG_INPUT && rn < 16 )
				{
					if ( verMaj < 3 )
					{
						if ( rn < 4 )
						{
							psInColorUsed[rn] = true;
							outMeta->psInColorMask |= ( 1u << rn );
						}
					}
					else
					{
						psInDecl[rn].present = true;
						psInDecl[rn].usage = usage;
						psInDecl[rn].usageIndex = usageIdx;
						psInDecl[rn].writeMask = wm;
						psInDecl[rn].centroid = isCentroid || ( usage == 5 && ( centroidMask & ( 1u << usageIdx ) ) != 0 );
						if ( usage == 5 && usageIdx < 16 ) outMeta->psInTexCoordMask |= ( 1u << usageIdx );
						else if ( usage == 10 && usageIdx < 4 ) outMeta->psInColorMask |= ( 1u << usageIdx );
					}
				}
				else if ( rt == REG_MISCTYPE )
				{
					if ( rn == 0 ) outMeta->psInVPos = true;
					else if ( rn == 1 ) outMeta->psInVFace = true;
				}
			}
			continue;
		}

		if ( inst.opcode == OP_IF || inst.opcode == OP_IFC || inst.opcode == OP_REP || inst.opcode == OP_LOOP )
			++cfDepth;
		else if ( inst.opcode == OP_ENDIF || inst.opcode == OP_ENDREP || inst.opcode == OP_ENDLOOP )
		{
			if ( cfDepth > 0 ) --cfDepth;
		}
		else if ( inst.opcode == OP_RET && cfDepth > 0 )
			hasRetInControlFlow = true;

		uint32_t matrixRows = 1;
		if ( inst.opcode == OP_M4x4 || inst.opcode == OP_M3x4 ) matrixRows = 4;
		else if ( inst.opcode == OP_M4x3 || inst.opcode == OP_M3x3 ) matrixRows = 3;
		else if ( inst.opcode == OP_M3x2 ) matrixRows = 2;

		for ( size_t oi = 0; oi < inst.operands.size(); ++oi )
		{
			uint32_t rows = ( matrixRows > 1 && oi == 2 ) ? matrixRows : 1;
			noteReg( inst.operands[oi], rows );
		}
	}

	if ( !isPS )
	{
		if ( verMaj < 3 )
		{
			for ( int k = 0; k < 4; ++k ) if ( vsOutAttrUsed[k] ) outMeta->vsOutColorMask |= ( 1u << k );
			for ( int k = 0; k < 16; ++k ) if ( vsOutTexUsed[k] ) outMeta->vsOutTexCoordMask |= ( 1u << k );
		}
		outMeta->vsOutFog = vsUsesFog;
		outMeta->vsOutPointSize = vsUsesPts;
	}
	else
	{
		if ( verMaj < 3 )
		{
			for ( int k = 0; k < 4; ++k ) if ( psInColorUsed[k] ) outMeta->psInColorMask |= ( 1u << k );
			for ( int k = 0; k < 16; ++k ) if ( psInTexUsed[k] ) outMeta->psInTexCoordMask |= ( 1u << k );
		}
		psOutColorUsed[0] = true; // always emit oC0
		for ( int k = 0; k < 4; ++k )
			if ( psOutColorUsed[k] ) outMeta->renderTargetMask |= ( 1u << k );
		outMeta->writesDepth = psOutDepthUsed;
	}

	outMeta->maxConstF = maxConstF;
	outMeta->maxConstI = maxConstI;
	outMeta->constBoolMask = constBoolMask;

	// Pass 2: Emit MSL (omit debugName comments so identical DX9 bytecode yields identical MSL for caching)
	(void)debugName;
	std::ostringstream ss;
	ss << "#include <metal_stdlib>\n";
	ss << "using namespace metal;\n\n";
	ss << "// DX9 " << ( isPS ? "ps_" : "vs_" ) << verMaj << "_" << verMin << "\n\n";

	if ( !isPS )
	{
		// VS Uniforms
		ss << "struct VSUniforms {\n";
		ss << "    float4 c[256];\n";
		ss << "    int4 i[16];\n";
		ss << "    uint b;\n";
		ss << "    float4 clipPlanes[6];\n";
		ss << "    uint clipPlaneMask;\n";
		ss << "    float4 screenParams;\n";
		ss << "};\n\n";

		// VSIn
		ss << "struct VSIn {\n";
		for ( int k = 0; k < 16; ++k )
		{
			if ( vsInUsed[k] )
				ss << "    float4 v" << k << " [[attribute(" << k << ")]];\n";
		}
		ss << "};\n\n";

		// VSOut
		ss << "struct VSOut {\n";
		ss << "    float4 oPos [[position]];\n";
		if ( vsUsesFog )
			ss << "    float oFog [[user(FOG)]];\n";
		if ( vsUsesPts )
			ss << "    float oPts [[point_size]];\n";
		if ( verMaj < 3 )
		{
			for ( int k = 0; k < 4; ++k )
			{
				if ( vsOutAttrUsed[k] )
					ss << "    float4 oD" << k << " [[user(COLOR" << k << ")]];\n";
			}
			for ( int k = 0; k < 16; ++k )
			{
				if ( vsOutTexUsed[k] )
					ss << "    float4 oT" << k << " [[user(TEXCOORD" << k << ")]];\n";
			}
		}
		else
		{
			for ( int k = 0; k < 16; ++k )
			{
				if ( !vsOutDecl[k].present ) continue;
				if ( vsOutDecl[k].usage == 0 && vsOutDecl[k].usageIndex == 0 )
					continue; // mapped to oPos [[position]]
				if ( vsOutDecl[k].usage == 4 ) // PSIZE
					continue; // mapped to oPts [[point_size]]
				if ( vsOutDecl[k].usage == 11 ) // FOG
					continue; // mapped to oFog [[user(FOG)]]
				ss << "    float4 o" << k << " [[user(" << SemanticName( vsOutDecl[k].usage, vsOutDecl[k].usageIndex ) << ")]];\n";
			}
		}
		ss << "    float clipDist [[clip_distance]] [6];\n";
		ss << "};\n\n";

		// Function signature
		ss << "vertex VSOut vs_main(VSIn in [[stage_in]], constant VSUniforms &u [[buffer(8)]]";
		for ( int k = 0; k < 16; ++k )
		{
			if ( !( outMeta->samplerMask & ( 1u << k ) ) ) continue;
			const char *texTypeStr = "texture2d<float>";
			if ( outMeta->samplerTypes[k] == 1 ) texTypeStr = "texturecube<float>";
			else if ( outMeta->samplerTypes[k] == 2 ) texTypeStr = "texture3d<float>";
			ss << ", " << texTypeStr << " tex_" << k << " [[texture(" << k << ")]]"
			   << ", sampler samp_" << k << " [[sampler(" << k << ")]]";
		}
		ss << ") {\n";
		ss << "    VSOut out = {};\n";
		for ( int k = 0; k < 6; ++k )
			ss << "    out.clipDist[" << k << "] = 1.0f;\n";
	}
	else
	{
		// PS Uniforms
		ss << "struct PSUniforms {\n";
		ss << "    float4 c[256];\n";
		ss << "    int4 i[16];\n";
		ss << "    uint b;\n";
		ss << "    uint alphaTestEnable;\n";
		ss << "    uint alphaFunc;\n";
		ss << "    float alphaRef;\n";
		ss << "    uint srgbWriteEnable;\n";
		ss << "    uint shadowSamplerMask;\n";
		ss << "    uint pad0;\n";
		ss << "    uint pad1;\n";
		ss << "};\n\n";

		// PSIn
		ss << "struct PSIn {\n";
		if ( outMeta->psInVPos )
			ss << "    float4 pos [[position]];\n";
		if ( verMaj < 3 )
		{
			for ( int k = 0; k < 4; ++k )
			{
				if ( psInColorUsed[k] )
					ss << "    float4 v" << k << " [[user(COLOR" << k << ")]];\n";
			}
			for ( int k = 0; k < 16; ++k )
			{
				if ( psInTexUsed[k] )
				{
					bool cent = ( outMeta->centroidMask & ( 1u << k ) ) != 0;
					ss << "    float4 t" << k << " [[user(TEXCOORD" << k << ")" << ( cent ? ", centroid_perspective" : "" ) << "]];\n";
				}
			}
		}
		else
		{
			for ( int k = 0; k < 16; ++k )
			{
				if ( !psInDecl[k].present ) continue;
				ss << "    float4 v" << k << " [[user(" << SemanticName( psInDecl[k].usage, psInDecl[k].usageIndex ) << ")"
				   << ( psInDecl[k].centroid ? ", centroid_perspective" : "" ) << "]];\n";
			}
		}
		ss << "};\n\n";

		// PSOut
		ss << "struct PSOut {\n";
		for ( int k = 0; k < 4; ++k )
		{
			if ( psOutColorUsed[k] )
				ss << "    float4 oC" << k << " [[color(" << k << ")]];\n";
		}
		if ( psOutDepthUsed )
			ss << "    float oDepth [[depth(any)]];\n";
		ss << "};\n\n";

		// Signature
		ss << "fragment PSOut ps_main(PSIn in [[stage_in]], constant PSUniforms &u [[buffer(8)]]";
		if ( outMeta->psInVFace )
			ss << ", bool _frontFacing [[front_facing]]";
		for ( int k = 0; k < 16; ++k )
		{
			if ( !( outMeta->samplerMask & ( 1u << k ) ) ) continue;
			const char *texTypeStr = "texture2d<float>";
			if ( outMeta->samplerTypes[k] == 1 ) texTypeStr = "texturecube<float>";
			else if ( outMeta->samplerTypes[k] == 2 ) texTypeStr = "texture3d<float>";
			ss << ", " << texTypeStr << " tex_" << k << " [[texture(" << k << ")]]"
			   << ", sampler samp_" << k << " [[sampler(" << k << ")]]";
		}
		ss << ") {\n";
		ss << "    PSOut out = {};\n";
		ss << "    out.oC0 = float4(0.0f, 0.0f, 0.0f, 1.0f);\n";
	}

	// Local register declarations
	for ( int k = 0; k <= maxTemp; ++k )
		ss << "    float4 r" << k << " = float4(0.0f);\n";
	if ( usesA0 )
		ss << "    int4 a0 = int4(0);\n";
	if ( usesAL )
		ss << "    int4 aL = int4(0);\n";
	if ( usesPred )
		ss << "    bool4 p0 = bool4(false);\n";

	for ( size_t k = 0; k < defFs.size(); ++k )
	{
		const DefConstF &dc = defFs[k];
		if ( dc.index < 256 )
		{
			ss << "    const float4 c_def_" << dc.index << " = float4("
			   << FloatLiteral( dc.v[0] ) << ", "
			   << FloatLiteral( dc.v[1] ) << ", "
			   << FloatLiteral( dc.v[2] ) << ", "
			   << FloatLiteral( dc.v[3] ) << ");\n";
		}
	}
	for ( size_t k = 0; k < defIs.size(); ++k )
	{
		const DefConstI &di = defIs[k];
		if ( di.index < 16 )
		{
			ss << "    const int4 i_def_" << di.index << " = int4("
			   << di.v[0] << ", " << di.v[1] << ", " << di.v[2] << ", " << di.v[3] << ");\n";
		}
	}
	for ( size_t k = 0; k < defBs.size(); ++k )
	{
		const DefConstB &db = defBs[k];
		if ( db.index < 16 )
			ss << "    const bool b_def_" << db.index << " = " << ( db.v ? "true" : "false" ) << ";\n";
	}

	// Helper lambdas for emitting operand expressions
	auto emitConstReg = [&]( uint32_t rn, const Operand *relOpr, int rowOffset ) -> std::string {
		char buf[96];
		if ( relOpr && relOpr->hasRelAddr )
		{
			const char *relVar = ( relOpr->relRegType() == REG_LOOP ) ? "aL" : "a0";
			char comp = CompChar( relOpr->relComp() );
			int base = (int)rn + rowOffset;
			snprintf( buf, sizeof( buf ), "u.c[clamp(%d + %s.%c, 0, 255)]", base, relVar, comp );
			return buf;
		}
		uint32_t eff = rn + (uint32_t)rowOffset;
		if ( eff < 256 && defFMap[eff] )
		{
			snprintf( buf, sizeof( buf ), "c_def_%u", eff );
			return buf;
		}
		if ( eff < 256 )
		{
			snprintf( buf, sizeof( buf ), "u.c[%u]", eff );
			return buf;
		}
		return "float4(0.0f)";
	};

	auto emitIntReg = [&]( uint32_t rn ) -> std::string {
		char buf[48];
		if ( rn < 16 && defIMap[rn] )
			snprintf( buf, sizeof( buf ), "i_def_%u", rn );
		else if ( rn < 16 )
			snprintf( buf, sizeof( buf ), "u.i[%u]", rn );
		else
			return "int4(0)";
		return buf;
	};

	auto emitBoolReg = [&]( uint32_t rn ) -> std::string {
		char buf[48];
		if ( rn < 16 && defBMap[rn] )
			snprintf( buf, sizeof( buf ), "b_def_%u", rn );
		else if ( rn < 16 )
			snprintf( buf, sizeof( buf ), "((u.b & %uu) != 0u)", ( 1u << rn ) );
		else
			return "false";
		return buf;
	};

	auto rawRegName = [&]( const Operand &opr, int rowOffset = 0 ) -> std::string {
		uint32_t rt = opr.regType();
		uint32_t rn = opr.regNum();
		char buf[96];
		switch ( rt )
		{
		case REG_TEMP:
			snprintf( buf, sizeof( buf ), "r%u", rn + (uint32_t)rowOffset );
			return buf;
		case REG_INPUT:
			snprintf( buf, sizeof( buf ), "in.v%u", rn );
			return buf;
		case REG_CONST:
		case REG_CONST2:
		case REG_CONST3:
		case REG_CONST4:
			return emitConstReg( rn, &opr, rowOffset );
		case REG_ADDR_TEX:
			if ( !isPS ) return "a0";
			snprintf( buf, sizeof( buf ), "in.t%u", rn );
			return buf;
		case REG_RASTOUT:
			if ( rn == 0 ) return "out.oPos";
			if ( rn == 1 ) return "out.oFog";
			if ( rn == 2 ) return "out.oPts";
			return "out.oPos";
		case REG_ATTROUT:
			snprintf( buf, sizeof( buf ), "out.oD%u", rn );
			return buf;
		case REG_TEXCRDOUT:
			if ( verMaj < 3 )
			{
				snprintf( buf, sizeof( buf ), "out.oT%u", rn );
				return buf;
			}
			else
			{
				if ( rn < 16 && vsOutDecl[rn].present )
				{
					if ( vsOutDecl[rn].usage == 0 && vsOutDecl[rn].usageIndex == 0 )
						return "out.oPos";
					if ( vsOutDecl[rn].usage == 4 )
						return "out.oPts";
					if ( vsOutDecl[rn].usage == 11 )
						return "out.oFog";
				}
				snprintf( buf, sizeof( buf ), "out.o%u", rn );
				return buf;
			}
		case REG_CONSTINT:
			return emitIntReg( rn );
		case REG_COLOROUT:
			snprintf( buf, sizeof( buf ), "out.oC%u", rn );
			return buf;
		case REG_DEPTHOUT:
			return "out.oDepth";
		case REG_CONSTBOOL:
			return emitBoolReg( rn );
		case REG_LOOP:
			return "aL";
		case REG_MISCTYPE:
			if ( rn == 0 ) return "float4(in.pos.xy - 0.5f, in.pos.z, in.pos.w)";
			if ( rn == 1 ) return "float4(_frontFacing ? 1.0f : -1.0f)";
			return "float4(0.0f)";
		case REG_PREDICATE:
			return "p0";
		default:
			return "float4(0.0f)";
		}
	};

	auto evalSrc = [&]( const Operand &opr, int rowOffset = 0 ) -> std::string {
		std::string base = rawRegName( opr, rowOffset );
		uint32_t swz = opr.swizzle();
		std::string swzExpr = base;
		if ( swz != 0xE4u ) // not .xyzw
		{
			// Wrap compound expressions before swizzle if needed
			if ( base.find( '(' ) != std::string::npos && base.back() == ')' )
				swzExpr = "(" + base + ")." + SwizzleStr( swz );
			else
				swzExpr = base + "." + SwizzleStr( swz );
		}
		switch ( opr.srcMod() )
		{
		case SRCMOD_NONE:    return swzExpr;
		case SRCMOD_NEG:     return "(-(" + swzExpr + "))";
		case SRCMOD_BIAS:    return "((" + swzExpr + ") - 0.5f)";
		case SRCMOD_BIASNEG: return "(-((" + swzExpr + ") - 0.5f))";
		case SRCMOD_SIGN:    return "(((" + swzExpr + ") - 0.5f) * 2.0f)";
		case SRCMOD_SIGNNEG: return "(-(((" + swzExpr + ") - 0.5f) * 2.0f))";
		case SRCMOD_COMP:    return "(1.0f - (" + swzExpr + "))";
		case SRCMOD_X2:      return "((" + swzExpr + ") * 2.0f)";
		case SRCMOD_X2NEG:   return "(-((" + swzExpr + ") * 2.0f))";
		case SRCMOD_DZ:      return "((" + swzExpr + ") / (" + swzExpr + ").z)";
		case SRCMOD_DW:      return "((" + swzExpr + ") / (" + swzExpr + ").w)";
		case SRCMOD_ABS:     return "abs(" + swzExpr + ")";
		case SRCMOD_ABSNEG:  return "(-abs(" + swzExpr + "))";
		case SRCMOD_NOT:     return "(!(" + swzExpr + "))";
		default:             return swzExpr;
		}
	};

	auto isScalarDst = [&]( const Operand &dst ) -> bool {
		uint32_t rt = dst.regType();
		uint32_t rn = dst.regNum();
		if ( rt == REG_DEPTHOUT ) return true;
		if ( rt == REG_RASTOUT && ( rn == 1 || rn == 2 ) ) return true;
		if ( !isPS && verMaj >= 3 && rt == REG_TEXCRDOUT && rn < 16 && vsOutDecl[rn].present )
		{
			if ( vsOutDecl[rn].usage == 4 || vsOutDecl[rn].usage == 11 ) return true;
		}
		return false;
	};

	auto emitWriteDst = [&]( std::ostringstream &outSS, const std::string &indent, const Operand &dst, const std::string &rhsFloat4 ) {
		std::string dstName = rawRegName( dst );
		std::string val = rhsFloat4;
		if ( dst.dstMod() & 1u ) // SATURATE
			val = "saturate(" + val + ")";

		if ( dst.regType() == REG_ADDR_TEX && !isPS )
		{
			uint32_t wm = dst.writeMask();
			if ( wm == 0xFu )
				outSS << indent << dstName << " = int4(rint(" << val << "));\n";
			else
			{
				std::string m = WriteMaskStr( wm );
				outSS << indent << dstName << "." << m << " = int4(rint(" << val << "))." << m << ";\n";
			}
			return;
		}

		if ( isScalarDst( dst ) )
		{
			outSS << indent << dstName << " = (" << val << ").x;\n";
			return;
		}

		uint32_t wm = dst.writeMask();
		if ( wm == 0xFu || wm == 0u )
		{
			outSS << indent << dstName << " = " << val << ";\n";
		}
		else
		{
			std::string m = WriteMaskStr( wm );
			outSS << indent << dstName << "." << m << " = (" << val << ")." << m << ";\n";
		}
	};

	auto emitEpilogue = [&]( std::ostringstream &outSS, const std::string &indent ) {
		if ( !isPS )
		{
			outSS << indent << "if (u.clipPlaneMask != 0u) {\n";
			outSS << indent << "    for (uint _ci = 0; _ci < 6u; ++_ci) {\n";
			outSS << indent << "        out.clipDist[_ci] = ((u.clipPlaneMask & (1u << _ci)) != 0u) ? dot(out.oPos, u.clipPlanes[_ci]) : 1.0f;\n";
			outSS << indent << "    }\n";
			outSS << indent << "}\n";
		}
		else
		{
			outSS << indent << "if (u.alphaTestEnable != 0u) {\n";
			outSS << indent << "    bool _pass = true;\n";
			outSS << indent << "    float _a = out.oC0.a;\n";
			outSS << indent << "    float _r = u.alphaRef;\n";
			outSS << indent << "    switch (u.alphaFunc) {\n";
			outSS << indent << "        case 1u: _pass = false; break;\n";
			outSS << indent << "        case 2u: _pass = (_a < _r); break;\n";
			outSS << indent << "        case 3u: _pass = (_a == _r); break;\n";
			outSS << indent << "        case 4u: _pass = (_a <= _r); break;\n";
			outSS << indent << "        case 5u: _pass = (_a > _r); break;\n";
			outSS << indent << "        case 6u: _pass = (_a != _r); break;\n";
			outSS << indent << "        case 7u: _pass = (_a >= _r); break;\n";
			outSS << indent << "        default: _pass = true; break;\n";
			outSS << indent << "    }\n";
			outSS << indent << "    if (!_pass) discard_fragment();\n";
			outSS << indent << "}\n";
			outSS << indent << "if (u.srgbWriteEnable == 1u) {\n";
			outSS << indent << "    float3 _lin = max(out.oC0.rgb, float3(0.0f));\n";
			outSS << indent << "    float3 _lo = _lin * 12.92f;\n";
			outSS << indent << "    float3 _hi = 1.055f * pow(_lin, float3(1.0f / 2.4f)) - 0.055f;\n";
			outSS << indent << "    out.oC0.rgb = select(_hi, _lo, _lin <= 0.0031308f);\n";
			outSS << indent << "} else if (u.srgbWriteEnable == 2u) {\n";
			outSS << indent << "    float3 _s = max(out.oC0.rgb, float3(0.0f));\n";
			outSS << indent << "    float3 _lo = _s * (1.0f / 12.92f);\n";
			outSS << indent << "    float3 _hi = pow((_s + 0.055f) * (1.0f / 1.055f), float3(2.4f));\n";
			outSS << indent << "    out.oC0.rgb = select(_hi, _lo, _s <= 0.04045f);\n";
			outSS << indent << "}\n";
		}
	};

	(void)hasRetInControlFlow;

	int indentLevel = 1;
	int loopCounter = 0;
	auto makeIndent = [&]() -> std::string {
		return std::string( indentLevel * 4, ' ' );
	};

	for ( const Instruction &inst : insts )
	{
		if ( inst.opcode == OP_DCL || inst.opcode == OP_NOP )
			continue;

		if ( inst.opcode == OP_ELSE )
		{
			if ( indentLevel > 1 ) --indentLevel;
			ss << makeIndent() << "} else {\n";
			++indentLevel;
			continue;
		}
		if ( inst.opcode == OP_ENDIF || inst.opcode == OP_ENDREP || inst.opcode == OP_ENDLOOP )
		{
			if ( indentLevel > 1 ) --indentLevel;
			ss << makeIndent() << "}\n";
			continue;
		}

		std::string indent = makeIndent();

		if ( inst.opcode == OP_IF )
		{
			const Operand &b = inst.operands[0];
			std::string cond = emitBoolReg( b.regNum() );
			if ( b.srcMod() == SRCMOD_NOT ) cond = "!(" + cond + ")";
			ss << indent << "if (" << cond << ") {\n";
			++indentLevel;
			continue;
		}
		if ( inst.opcode == OP_IFC )
		{
			std::string a = evalSrc( inst.operands[0] );
			std::string b = evalSrc( inst.operands[1] );
			const char *cmp = CompareOpStr( inst.control & 0x7u );
			ss << indent << "if ((" << a << ").x " << cmp << " (" << b << ").x) {\n";
			++indentLevel;
			continue;
		}
		if ( inst.opcode == OP_REP )
		{
			std::string cnt = emitIntReg( inst.operands[0].regNum() );
			int id = loopCounter++;
			ss << indent << "for (int _rep" << id << " = 0, _repN" << id << " = (" << cnt << ").x; _rep" << id << " < _repN" << id << "; ++_rep" << id << ") {\n";
			++indentLevel;
			continue;
		}
		if ( inst.opcode == OP_LOOP )
		{
			std::string cnt = emitIntReg( inst.operands[1].regNum() );
			int id = loopCounter++;
			ss << indent << "aL.x = (" << cnt << ").y;\n";
			ss << indent << "for (int _lp" << id << " = 0, _lpN" << id << " = (" << cnt << ").x; _lp" << id << " < _lpN" << id << "; ++_lp" << id << ", aL.x += (" << cnt << ").z) {\n";
			++indentLevel;
			continue;
		}
		if ( inst.opcode == OP_BREAK )
		{
			ss << indent << "break;\n";
			continue;
		}
		if ( inst.opcode == OP_BREAKC )
		{
			std::string a = evalSrc( inst.operands[0] );
			std::string b = evalSrc( inst.operands[1] );
			const char *cmp = CompareOpStr( inst.control & 0x7u );
			ss << indent << "if ((" << a << ").x " << cmp << " (" << b << ").x) break;\n";
			continue;
		}
		if ( inst.opcode == OP_RET )
		{
			emitEpilogue( ss, indent );
			ss << indent << "return out;\n";
			continue;
		}
		if ( inst.opcode == OP_TEXKILL )
		{
			std::string s0 = evalSrc( inst.operands[0] );
			ss << indent << "{ float4 _tk = " << s0 << "; if (_tk.x < 0.0f || _tk.y < 0.0f || _tk.z < 0.0f) discard_fragment(); }\n";
			continue;
		}

		if ( inst.operands.empty() )
			continue;

		const Operand &dst = inst.operands[0];

		switch ( inst.opcode )
		{
		case OP_MOV:
		case OP_MOVA:
			emitWriteDst( ss, indent, dst, evalSrc( inst.operands[1] ) );
			break;
		case OP_ADD:
			emitWriteDst( ss, indent, dst, "(" + evalSrc( inst.operands[1] ) + " + " + evalSrc( inst.operands[2] ) + ")" );
			break;
		case OP_SUB:
			emitWriteDst( ss, indent, dst, "(" + evalSrc( inst.operands[1] ) + " - " + evalSrc( inst.operands[2] ) + ")" );
			break;
		case OP_MUL:
			emitWriteDst( ss, indent, dst, "(" + evalSrc( inst.operands[1] ) + " * " + evalSrc( inst.operands[2] ) + ")" );
			break;
		case OP_MAD:
			emitWriteDst( ss, indent, dst, "fma(" + evalSrc( inst.operands[1] ) + ", " + evalSrc( inst.operands[2] ) + ", " + evalSrc( inst.operands[3] ) + ")" );
			break;
		case OP_RCP:
			emitWriteDst( ss, indent, dst, "(1.0f / (" + evalSrc( inst.operands[1] ) + "))" );
			break;
		case OP_RSQ:
			emitWriteDst( ss, indent, dst, "rsqrt(abs(" + evalSrc( inst.operands[1] ) + "))" );
			break;
		case OP_DP3:
			emitWriteDst( ss, indent, dst, "float4(dot((" + evalSrc( inst.operands[1] ) + ").xyz, (" + evalSrc( inst.operands[2] ) + ").xyz))" );
			break;
		case OP_DP4:
			emitWriteDst( ss, indent, dst, "float4(dot(" + evalSrc( inst.operands[1] ) + ", " + evalSrc( inst.operands[2] ) + "))" );
			break;
		case OP_DP2ADD:
			emitWriteDst( ss, indent, dst, "float4(dot((" + evalSrc( inst.operands[1] ) + ").xy, (" + evalSrc( inst.operands[2] ) + ").xy) + (" + evalSrc( inst.operands[3] ) + ").x)" );
			break;
		case OP_MIN:
			emitWriteDst( ss, indent, dst, "min(" + evalSrc( inst.operands[1] ) + ", " + evalSrc( inst.operands[2] ) + ")" );
			break;
		case OP_MAX:
			emitWriteDst( ss, indent, dst, "max(" + evalSrc( inst.operands[1] ) + ", " + evalSrc( inst.operands[2] ) + ")" );
			break;
		case OP_SLT:
			emitWriteDst( ss, indent, dst, "select(float4(0.0f), float4(1.0f), " + evalSrc( inst.operands[1] ) + " < " + evalSrc( inst.operands[2] ) + ")" );
			break;
		case OP_SGE:
			emitWriteDst( ss, indent, dst, "select(float4(0.0f), float4(1.0f), " + evalSrc( inst.operands[1] ) + " >= " + evalSrc( inst.operands[2] ) + ")" );
			break;
		case OP_EXP:
		case OP_EXPP:
			emitWriteDst( ss, indent, dst, "exp2(" + evalSrc( inst.operands[1] ) + ")" );
			break;
		case OP_LOG:
		case OP_LOGP:
			emitWriteDst( ss, indent, dst, "log2(abs(" + evalSrc( inst.operands[1] ) + "))" );
			break;
		case OP_POW:
			emitWriteDst( ss, indent, dst, "pow(abs(" + evalSrc( inst.operands[1] ) + "), " + evalSrc( inst.operands[2] ) + ")" );
			break;
		case OP_FRC:
			emitWriteDst( ss, indent, dst, "fract(" + evalSrc( inst.operands[1] ) + ")" );
			break;
		case OP_ABS:
			emitWriteDst( ss, indent, dst, "abs(" + evalSrc( inst.operands[1] ) + ")" );
			break;
		case OP_SGN:
			emitWriteDst( ss, indent, dst, "sign(" + evalSrc( inst.operands[1] ) + ")" );
			break;
		case OP_LRP:
			// dst = s0 * (s1 - s2) + s2 = mix(s2, s1, s0)
			emitWriteDst( ss, indent, dst, "mix(" + evalSrc( inst.operands[3] ) + ", " + evalSrc( inst.operands[2] ) + ", " + evalSrc( inst.operands[1] ) + ")" );
			break;
		case OP_CMP:
			// dst = (s0 >= 0.0f) ? s1 : s2
			emitWriteDst( ss, indent, dst, "select(" + evalSrc( inst.operands[3] ) + ", " + evalSrc( inst.operands[2] ) + ", " + evalSrc( inst.operands[1] ) + " >= 0.0f)" );
			break;
		case OP_CND:
			emitWriteDst( ss, indent, dst, "select(" + evalSrc( inst.operands[3] ) + ", " + evalSrc( inst.operands[2] ) + ", " + evalSrc( inst.operands[1] ) + " > 0.5f)" );
			break;
		case OP_CRS:
			emitWriteDst( ss, indent, dst, "float4(cross((" + evalSrc( inst.operands[1] ) + ").xyz, (" + evalSrc( inst.operands[2] ) + ").xyz), 0.0f)" );
			break;
		case OP_NRM:
		{
			ss << indent << "{ float3 _nv = (" << evalSrc( inst.operands[1] ) << ").xyz; float _nl2 = dot(_nv, _nv); float4 _nr = float4(_nl2 > 0.0f ? (_nv * rsqrt(_nl2)) : float3(0.0f), 0.0f);\n";
			emitWriteDst( ss, indent + "  ", dst, "_nr" );
			ss << indent << "}\n";
			break;
		}
		case OP_SINCOS:
		{
			ss << indent << "{ float _ang = (" << evalSrc( inst.operands[1] ) << ").x; float4 _sc = float4(cos(_ang), sin(_ang), 0.0f, 1.0f);\n";
			emitWriteDst( ss, indent + "  ", dst, "_sc" );
			ss << indent << "}\n";
			break;
		}
		case OP_LIT:
		{
			ss << indent << "{ float4 _lt = " << evalSrc( inst.operands[1] ) << "; float _spec = (_lt.x > 0.0f && _lt.y > 0.0f) ? pow(_lt.y, clamp(_lt.w, -128.0f, 128.0f)) : ((_lt.x > 0.0f && _lt.w == 0.0f) ? 1.0f : 0.0f); float4 _lr = float4(1.0f, max(0.0f, _lt.x), _spec, 1.0f);\n";
			emitWriteDst( ss, indent + "  ", dst, "_lr" );
			ss << indent << "}\n";
			break;
		}
		case OP_DST:
		{
			ss << indent << "{ float4 _da = " << evalSrc( inst.operands[1] ) << "; float4 _db = " << evalSrc( inst.operands[2] ) << "; float4 _dr = float4(1.0f, _da.y * _db.y, _da.z, _db.w);\n";
			emitWriteDst( ss, indent + "  ", dst, "_dr" );
			ss << indent << "}\n";
			break;
		}
		case OP_M4x4:
		case OP_M4x3:
		case OP_M3x4:
		case OP_M3x3:
		case OP_M3x2:
		{
			int rows = ( inst.opcode == OP_M4x4 || inst.opcode == OP_M3x4 ) ? 4 : ( ( inst.opcode == OP_M3x2 ) ? 2 : 3 );
			bool useVec4 = ( inst.opcode == OP_M4x4 || inst.opcode == OP_M4x3 );
			std::string vecExpr = evalSrc( inst.operands[1] );
			ss << indent << "{ float4 _mv = " << vecExpr << "; float4 _mr = float4(0.0f);\n";
			for ( int r = 0; r < rows; ++r )
			{
				std::string matRow = evalSrc( inst.operands[2], r );
				char comp = CompChar( (uint32_t)r );
				if ( useVec4 )
					ss << indent << "  _mr." << comp << " = dot(_mv, " << matRow << ");\n";
				else
					ss << indent << "  _mr." << comp << " = dot(_mv.xyz, (" << matRow << ").xyz);\n";
			}
			emitWriteDst( ss, indent + "  ", dst, "_mr" );
			ss << indent << "}\n";
			break;
		}
		case OP_DSX:
			emitWriteDst( ss, indent, dst, "dfdx(" + evalSrc( inst.operands[1] ) + ")" );
			break;
		case OP_DSY:
			emitWriteDst( ss, indent, dst, "dfdy(" + evalSrc( inst.operands[1] ) + ")" );
			break;
		case OP_TEX:
		{
			uint32_t sampIdx = inst.operands[2].regNum();
			uint8_t stype = ( sampIdx < 16 ) ? outMeta->samplerTypes[sampIdx] : 0;
			std::string coord = evalSrc( inst.operands[1] );
			char texName[24], sampName[24];
			snprintf( texName, sizeof( texName ), "tex_%u", sampIdx );
			snprintf( sampName, sizeof( sampName ), "samp_%u", sampIdx );
			const char *coordSwz = ( stype == 0 ) ? "xy" : "xyz";
			std::string call;
			if ( inst.control == 1 ) // D3DSI_TEXLD_PROJECT
			{
				if ( stype == 0 )
				{
					ss << indent << "{ float4 _tc = " << coord << "; float2 _uv = _tc.xy / _tc.w; float4 _ts;\n";
					ss << indent << "  if ((u.shadowSamplerMask & (1u << " << sampIdx << "u)) != 0u) {\n";
					ss << indent << "    float _ref = _tc.z / _tc.w;\n";
					ss << indent << "    float4 _g = " << texName << ".gather(" << sampName << ", _uv);\n";
					ss << indent << "    float2 _f = fract(_uv * float2(" << texName << ".get_width(), " << texName << ".get_height()) - 0.5f);\n";
					ss << indent << "    float4 _c = select(float4(0.0f), float4(1.0f), float4(_ref) <= _g);\n";
					ss << indent << "    float _lit = mix(mix(_c.w, _c.z, _f.x), mix(_c.x, _c.y, _f.x), _f.y);\n";
					ss << indent << "    _ts = float4(_lit, _lit, _lit, 1.0f);\n";
					ss << indent << "  } else {\n";
					ss << indent << "    _ts = " << texName << ".sample(" << sampName << ", _uv);\n";
					ss << indent << "  }\n";
					emitWriteDst( ss, indent + "  ", dst, "_ts" );
					ss << indent << "}\n";
				}
				else
				{
					ss << indent << "{ float4 _tc = " << coord << "; float4 _ts = " << texName << ".sample(" << sampName << ", _tc." << coordSwz << " / _tc.w);\n";
					emitWriteDst( ss, indent + "  ", dst, "_ts" );
					ss << indent << "}\n";
				}
			}
			else if ( inst.control == 2 ) // D3DSI_TEXLD_BIAS
			{
				ss << indent << "{ float4 _tc = " << coord << "; float4 _ts = " << texName << ".sample(" << sampName << ", _tc." << coordSwz << ", bias(_tc.w));\n";
				emitWriteDst( ss, indent + "  ", dst, "_ts" );
				ss << indent << "}\n";
			}
			else
			{
				call = std::string( texName ) + ".sample(" + sampName + ", (" + coord + ")." + coordSwz + ")";
				emitWriteDst( ss, indent, dst, call );
			}
			break;
		}
		case OP_TEXLDL:
		{
			uint32_t sampIdx = inst.operands[2].regNum();
			uint8_t stype = ( sampIdx < 16 ) ? outMeta->samplerTypes[sampIdx] : 0;
			std::string coord = evalSrc( inst.operands[1] );
			const char *coordSwz = ( stype == 0 ) ? "xy" : "xyz";
			ss << indent << "{ float4 _tc = " << coord << "; float4 _ts = tex_" << sampIdx << ".sample(samp_" << sampIdx << ", _tc." << coordSwz << ", level(_tc.w));\n";
			emitWriteDst( ss, indent + "  ", dst, "_ts" );
			ss << indent << "}\n";
			break;
		}
		case OP_TEXLDD:
		{
			uint32_t sampIdx = inst.operands[2].regNum();
			uint8_t stype = ( sampIdx < 16 ) ? outMeta->samplerTypes[sampIdx] : 0;
			std::string coord = evalSrc( inst.operands[1] );
			std::string ddx = evalSrc( inst.operands[3] );
			std::string ddy = evalSrc( inst.operands[4] );
			const char *coordSwz = ( stype == 0 ) ? "xy" : "xyz";
			const char *gradFn = ( stype == 1 ) ? "gradientcube" : ( ( stype == 2 ) ? "gradient3d" : "gradient2d" );
			std::string call = "tex_" + std::to_string( sampIdx ) + ".sample(samp_" + std::to_string( sampIdx )
				+ ", (" + coord + ")." + coordSwz + ", " + gradFn + "((" + ddx + ")." + coordSwz + ", (" + ddy + ")." + coordSwz + "))";
			emitWriteDst( ss, indent, dst, call );
			break;
		}
		default:
		{
			char msg[96];
			snprintf( msg, sizeof( msg ), "Unsupported DX9 opcode %u (0x%x)", inst.opcode, inst.opcode );
			if ( outError ) *outError = msg;
			return false;
		}
		}
	}

	// Close any unclosed control-flow blocks defensively (shouldn't happen in valid DXBC)
	while ( indentLevel > 1 )
	{
		--indentLevel;
		ss << makeIndent() << "}\n";
	}

	emitEpilogue( ss, "    " );
	ss << "    return out;\n";
	ss << "}\n";

	outMeta->mslSource = ss.str();
	return true;
}
