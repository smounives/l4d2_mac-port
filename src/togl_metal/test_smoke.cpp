#include "tier0/platform.h"
#include "togl/rendermechanism.h"

#include <cstdio>
#include <cstring>
#include <cstdint>
#include <vector>

static inline uint32_t PackReg( uint32_t type, uint32_t num )
{
	return 0x80000000u | ( ( type & 0x7u ) << 28 ) | ( ( ( type >> 3 ) & 0x3u ) << 11 ) | ( num & 0x7FFu );
}

static inline uint32_t PackDst( uint32_t type, uint32_t num, uint32_t writeMask = 0xFu )
{
	return PackReg( type, num ) | ( ( writeMask & 0xFu ) << 16 );
}

static inline uint32_t PackSrc( uint32_t type, uint32_t num, uint32_t swz = 0xE4u )
{
	return PackReg( type, num ) | ( ( swz & 0xFFu ) << 16 );
}

static inline uint32_t PackInst( uint32_t op, uint32_t numParams, uint32_t ctrl = 0 )
{
	return ( op & 0xFFFFu ) | ( ( ctrl & 0xFFu ) << 16 ) | ( ( numParams & 0xFu ) << 24 );
}

static inline uint32_t PackDclSemantic( uint32_t usage, uint32_t usageIdx, uint32_t texType = 0 )
{
	return 0x80000000u | ( usage & 0xFu ) | ( ( usageIdx & 0xFu ) << 16 ) | ( ( texType & 0xFu ) << 27 );
}

static inline uint32_t FloatToU32( float f )
{
	uint32_t u = 0;
	std::memcpy( &u, &f, 4 );
	return u;
}

extern "C" bool RunOffscreenRenderSmokeTest( const uint32_t *realVS, size_t realVSBytes, const uint32_t *realPS, size_t realPSBytes, uint32_t realPSCentroidMask )
{
	std::printf( "\n=== Offscreen Metal Render Smoke Test (libtogl.dylib) ===\n" );

	IDirect3D9 *d3d = Direct3DCreate9( D3D_SDK_VERSION );
	if ( !d3d )
	{
		std::fprintf( stderr, "[FAIL] Direct3DCreate9 returned nullptr\n" );
		return false;
	}
	if ( d3d->GetAdapterCount() < 1 )
	{
		std::fprintf( stderr, "[FAIL] GetAdapterCount < 1\n" );
		d3d->Release();
		return false;
	}

	D3DADAPTER_IDENTIFIER9 ident = {};
	d3d->GetAdapterIdentifier( 0, 0, &ident );
	D3DCAPS9 caps = {};
	d3d->GetDeviceCaps( 0, D3DDEVTYPE_HAL, &caps );
	std::printf( "[PASS] Adapter: %s (Driver=%s, VS=0x%x, PS=0x%x)\n",
		ident.Description, ident.Driver, (unsigned)caps.VertexShaderVersion, (unsigned)caps.PixelShaderVersion );

	D3DPRESENT_PARAMETERS pp = {};
	pp.BackBufferWidth = 64;
	pp.BackBufferHeight = 64;
	pp.BackBufferFormat = D3DFMT_A8R8G8B8;
	pp.BackBufferCount = 1;
	pp.Windowed = TRUE;
	pp.EnableAutoDepthStencil = TRUE;
	pp.AutoDepthStencilFormat = D3DFMT_D24S8;
	pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;

	IDirect3DDevice9 *dev = nullptr;
	HRESULT hr = d3d->CreateDevice( 0, D3DDEVTYPE_HAL, nullptr, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev );
	if ( FAILED( hr ) || !dev )
	{
		std::fprintf( stderr, "[FAIL] CreateDevice(headless) failed: 0x%x\n", (unsigned)hr );
		d3d->Release();
		return false;
	}

	IDirect3DSurface9 *rt = nullptr;
	IDirect3DSurface9 *ds = nullptr;
	IDirect3DSurface9 *sysSurf = nullptr;
	if ( FAILED( dev->CreateRenderTarget( 64, 64, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &rt, nullptr ) ) ||
	     FAILED( dev->CreateDepthStencilSurface( 64, 64, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, TRUE, &ds, nullptr ) ) ||
	     FAILED( dev->CreateOffscreenPlainSurface( 64, 64, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sysSurf, nullptr ) ) )
	{
		std::fprintf( stderr, "[FAIL] Failed creating RT/DS/sys surfaces\n" );
		dev->Release();
		d3d->Release();
		return false;
	}

	dev->SetRenderTarget( 0, rt );
	dev->SetDepthStencilSurface( ds );
	D3DVIEWPORT9 vp = { 0, 0, 64, 64, 0.0f, 1.0f };
	dev->SetViewport( &vp );

	// 1) Clear + Readback test: ARGB(255, 16, 32, 200) -> BGRA bytes (200, 32, 16, 255)
	dev->Clear( 0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0xFF1020C8u, 1.0f, 0 );
	if ( FAILED( dev->GetRenderTargetData( rt, sysSurf ) ) )
	{
		std::fprintf( stderr, "[FAIL] GetRenderTargetData failed after Clear\n" );
		return false;
	}
	D3DLOCKED_RECT lr = {};
	if ( FAILED( sysSurf->LockRect( &lr, nullptr, D3DLOCK_READONLY ) ) || !lr.pBits )
	{
		std::fprintf( stderr, "[FAIL] LockRect failed on readback surface\n" );
		return false;
	}
	const uint8_t *px = (const uint8_t *)lr.pBits + 32 * lr.Pitch + 32 * 4;
	if ( px[0] != 200 || px[1] != 32 || px[2] != 16 || px[3] != 255 )
	{
		std::fprintf( stderr, "[FAIL] Clear readback mismatch: got BGRA(%u,%u,%u,%u), expected (200,32,16,255)\n",
			px[0], px[1], px[2], px[3] );
		sysSurf->UnlockRect();
		return false;
	}
	sysSurf->UnlockRect();
	std::printf( "[PASS] Clear + GetRenderTargetData + LockRect readback: BGRA=(%u,%u,%u,%u)\n", px[0], px[1], px[2], px[3] );

	// 2) Textured quad draw test (vs_2_0 + ps_2_0 + VB + IB + Texture + Occlusion Query + Readback)
	// vs_2_0: dcl_position v0; dcl_texcoord0 v1; mov oPos, v0; mov oT0.xy, v1; end
	const uint32_t vsBytecode[] = {
		0xFFFE0200u,
		PackInst( 31 /*DCL*/, 2 ), PackDclSemantic( 0 /*POSITION*/, 0 ), PackDst( 1 /*INPUT*/, 0 ),
		PackInst( 31 /*DCL*/, 2 ), PackDclSemantic( 5 /*TEXCOORD*/, 0 ), PackDst( 1 /*INPUT*/, 1 ),
		PackInst( 1  /*MOV*/, 2 ), PackDst( 4 /*RASTOUT*/, 0, 0xF ), PackSrc( 1 /*INPUT*/, 0 ),
		PackInst( 1  /*MOV*/, 2 ), PackDst( 6 /*TEXCRDOUT*/, 0, 0x3 ), PackSrc( 1 /*INPUT*/, 1 ),
		0x0000FFFFu
	};
	// ps_2_0: dcl t0.xy; dcl_2d s0; texld r0, t0, s0; mov oC0, r0; end
	const uint32_t psBytecode[] = {
		0xFFFF0200u,
		PackInst( 31 /*DCL*/, 2 ), PackDclSemantic( 0, 0 ), PackDst( 3 /*TEX*/, 0, 0x3 ),
		PackInst( 31 /*DCL*/, 2 ), PackDclSemantic( 0, 0, 2 /*2D*/ ), PackDst( 10 /*SAMPLER*/, 0, 0xF ),
		PackInst( 66 /*TEX*/, 3 ), PackDst( 0 /*TEMP*/, 0 ), PackSrc( 3 /*TEX*/, 0 ), PackSrc( 10 /*SAMPLER*/, 0 ),
		PackInst( 1  /*MOV*/, 2 ), PackDst( 8 /*COLOROUT*/, 0 ), PackSrc( 0 /*TEMP*/, 0 ),
		0x0000FFFFu
	};

	IDirect3DVertexShader9 *vs = nullptr;
	IDirect3DPixelShader9 *ps = nullptr;
	if ( FAILED( dev->CreateVertexShader( vsBytecode, &vs, "smoke_vs" ) ) ||
	     FAILED( dev->CreatePixelShader( psBytecode, &ps, "smoke_ps" ) ) )
	{
		std::fprintf( stderr, "[FAIL] CreateVertexShader/CreatePixelShader failed on smoke shaders\n" );
		return false;
	}
	dev->LinkShaderPair( vs, ps );
	GLMShaderPairInfo pairInfo = {};
	dev->QueryShaderPair( 0, &pairInfo );
	if ( pairInfo.m_status != 1 )
	{
		std::fprintf( stderr, "[FAIL] QueryShaderPair returned status %d\n", pairInfo.m_status );
		return false;
	}

	IDirect3DTexture9 *tex = nullptr;
	if ( FAILED( dev->CreateTexture( 2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr, "smoke_tex" ) ) )
	{
		std::fprintf( stderr, "[FAIL] CreateTexture failed\n" );
		return false;
	}
	D3DLOCKED_RECT tlr = {};
	tex->LockRect( 0, &tlr, nullptr, 0 );
	for ( int y = 0; y < 2; ++y )
	{
		uint8_t *row = (uint8_t *)tlr.pBits + y * tlr.Pitch;
		for ( int x = 0; x < 2; ++x )
		{
			row[x * 4 + 0] = 40;   // B
			row[x * 4 + 1] = 220;  // G
			row[x * 4 + 2] = 80;   // R
			row[x * 4 + 3] = 255;  // A
		}
	}
	tex->UnlockRect( 0 );

	struct SmokeVert { float x, y, z, w, u, v; };
	const D3DVERTEXELEMENT9 declElems[] = {
		{ 0, 0,  D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
		{ 0, 16, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0 },
		D3DDECL_END()
	};
	IDirect3DVertexDeclaration9 *decl = nullptr;
	dev->CreateVertexDeclaration( declElems, &decl );

	const SmokeVert quad[4] = {
		{ -1.0f,  1.0f, 0.5f, 1.0f, 0.0f, 0.0f },
		{  1.0f,  1.0f, 0.5f, 1.0f, 1.0f, 0.0f },
		{  1.0f, -1.0f, 0.5f, 1.0f, 1.0f, 1.0f },
		{ -1.0f, -1.0f, 0.5f, 1.0f, 0.0f, 1.0f },
	};
	const uint16_t indices[6] = { 0, 1, 2, 0, 2, 3 };

	IDirect3DVertexBuffer9 *vb = nullptr;
	IDirect3DIndexBuffer9 *ib = nullptr;
	dev->CreateVertexBuffer( sizeof( quad ), D3DUSAGE_DYNAMIC, 0, D3DPOOL_DEFAULT, &vb, nullptr );
	dev->CreateIndexBuffer( sizeof( indices ), 0, D3DFMT_INDEX16, D3DPOOL_DEFAULT, &ib, nullptr );

	void *vbPtr = nullptr, *ibPtr = nullptr;
	vb->Lock( 0, sizeof( quad ), &vbPtr, D3DLOCK_DISCARD );
	std::memcpy( vbPtr, quad, sizeof( quad ) );
	vb->Unlock();

	ib->Lock( 0, sizeof( indices ), &ibPtr, 0 );
	std::memcpy( ibPtr, indices, sizeof( indices ) );
	ib->Unlock();

	IDirect3DQuery9 *occQuery = nullptr;
	dev->CreateQuery( D3DQUERYTYPE_OCCLUSION, &occQuery );

	dev->Clear( 0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000u, 1.0f, 0 );
	dev->SetRenderState( D3DRS_CULLMODE, D3DCULL_NONE );
	dev->SetRenderState( D3DRS_ZENABLE, D3DZB_FALSE );
	dev->SetVertexDeclaration( decl );
	dev->SetStreamSource( 0, vb, 0, sizeof( SmokeVert ) );
	dev->SetIndices( ib );
	dev->SetVertexShader( vs );
	dev->SetPixelShader( ps );
	dev->SetTexture( 0, tex );
	dev->SetSamplerStates( 0, D3DTADDRESS_CLAMP, D3DTADDRESS_CLAMP, D3DTADDRESS_CLAMP, D3DTEXF_POINT, D3DTEXF_POINT, D3DTEXF_NONE );
	dev->SetSamplerState( 0, D3DSAMP_SRGBTEXTURE, 0 );

	occQuery->Issue( D3DISSUE_BEGIN );
	dev->DrawIndexedPrimitive( D3DPT_TRIANGLELIST, 0, 0, 4, 0, 2 );
	occQuery->Issue( D3DISSUE_END );

	DWORD pixelsPassed = 0;
	while ( occQuery->GetData( &pixelsPassed, sizeof( pixelsPassed ), D3DGETDATA_FLUSH ) == S_FALSE ) {}
	if ( pixelsPassed == 0 )
	{
		std::fprintf( stderr, "[FAIL] Occlusion query reported 0 pixels passed!\n" );
		return false;
	}

	dev->GetRenderTargetData( rt, sysSurf );
	sysSurf->LockRect( &lr, nullptr, D3DLOCK_READONLY );
	px = (const uint8_t *)lr.pBits + 32 * lr.Pitch + 32 * 4;
	if ( px[0] != 40 || px[1] != 220 || px[2] != 80 || px[3] != 255 )
	{
		std::fprintf( stderr, "[FAIL] Textured quad readback mismatch: got BGRA(%u,%u,%u,%u), expected (40,220,80,255)\n",
			px[0], px[1], px[2], px[3] );
		sysSurf->UnlockRect();
		return false;
	}
	sysSurf->UnlockRect();
	std::printf( "[PASS] Textured Quad Draw + OcclusionQuery (%u px) + Readback: BGRA=(%u,%u,%u,%u)\n",
		(unsigned)pixelsPassed, px[0], px[1], px[2], px[3] );

	// 3) DrawIndexedPrimitiveUP + constant-color ps_2_0 test
	const uint32_t psConstBytecode[] = {
		0xFFFF0200u,
		PackInst( 81 /*DEF*/, 5 ), PackDst( 2 /*CONST*/, 0 ), FloatToU32( 1.0f ), FloatToU32( 0.25f ), FloatToU32( 0.75f ), FloatToU32( 1.0f ),
		PackInst( 1  /*MOV*/, 2 ), PackDst( 8 /*COLOROUT*/, 0 ), PackSrc( 2 /*CONST*/, 0 ),
		0x0000FFFFu
	};
	IDirect3DPixelShader9 *psConst = nullptr;
	if ( FAILED( dev->CreatePixelShader( psConstBytecode, &psConst, "smoke_ps_const" ) ) )
	{
		std::fprintf( stderr, "[FAIL] CreatePixelShader failed on psConstBytecode\n" );
		return false;
	}
	dev->Clear( 0, nullptr, D3DCLEAR_TARGET, 0xFF000000u, 1.0f, 0 );
	dev->SetPixelShader( psConst );
	dev->DrawIndexedPrimitiveUP( D3DPT_TRIANGLELIST, 0, 4, 2, indices, D3DFMT_INDEX16, quad, sizeof( SmokeVert ) );
	dev->GetRenderTargetData( rt, sysSurf );
	sysSurf->LockRect( &lr, nullptr, D3DLOCK_READONLY );
	px = (const uint8_t *)lr.pBits + 32 * lr.Pitch + 32 * 4;
	// R=255, G=~64, B=~191, A=255 -> BGRA=(191, 64, 255, 255)
	if ( px[0] < 188 || px[0] > 194 || px[1] < 61 || px[1] > 67 || px[2] != 255 || px[3] != 255 )
	{
		std::fprintf( stderr, "[FAIL] DrawIndexedPrimitiveUP readback mismatch: got BGRA(%u,%u,%u,%u)\n",
			px[0], px[1], px[2], px[3] );
		sysSurf->UnlockRect();
		return false;
	}
	sysSurf->UnlockRect();
	std::printf( "[PASS] DrawIndexedPrimitiveUP + DEF constant PS readback: BGRA=(%u,%u,%u,%u)\n",
		px[0], px[1], px[2], px[3] );

	// 4) Real VCS shader creation through IDirect3DDevice9
	if ( realVS && realVSBytes >= 8 && realPS && realPSBytes >= 8 )
	{
		IDirect3DVertexShader9 *rVS = nullptr;
		IDirect3DPixelShader9 *rPS = nullptr;
		if ( FAILED( dev->CreateVertexShader( realVS, &rVS, "real_vcs_vs" ) ) )
		{
			std::fprintf( stderr, "[FAIL] CreateVertexShader failed on real Steam VCS blob\n" );
			return false;
		}
		if ( FAILED( dev->CreatePixelShader( realPS, &rPS, "real_vcs_ps", nullptr, &realPSCentroidMask ) ) )
		{
			std::fprintf( stderr, "[FAIL] CreatePixelShader failed on real Steam VCS blob\n" );
			return false;
		}
		dev->LinkShaderPair( rVS, rPS );
		rVS->Release();
		rPS->Release();
		std::printf( "[PASS] Real Steam .vcs VS+PS loaded & compiled via libtogl CreateVertexShader/CreatePixelShader\n" );
	}

	psConst->Release();
	occQuery->Release();
	vb->Release();
	ib->Release();
	decl->Release();
	tex->Release();
	ps->Release();
	vs->Release();
	sysSurf->Release();
	ds->Release();
	rt->Release();
	dev->Release();
	d3d->Release();
	std::printf( "=== Offscreen Metal Render Smoke Test PASSED ===\n" );
	return true;
}
