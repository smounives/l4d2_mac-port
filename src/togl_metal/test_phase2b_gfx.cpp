#include "tier0/platform.h"
#include "tier1/interface.h"
#include "tier1/utlsymbol.h"
#include "icvar.h"
#include "phyfile.h"
#include "studio.h"
#include "optimize.h"
#include "vphysics_interface.h"
#include "filesystem.h"
#include "datacache/idatacache.h"
#include "datacache/imdlcache.h"
#include "datacache/iresourceaccesscontrol.h"
#include "materialsystem/imaterialsystem.h"
#include "materialsystem/icolorcorrection.h"
#include "materialsystem/imaterialsystemhardwareconfig.h"
#include "materialsystem/materialsystem_config.h"
#include "istudiorender.h"
#include "shaderapi/ishaderapi.h"
#include "shaderapi/ishaderdevice.h"
#include "shaderapi/ishadershadow.h"

#include <dlfcn.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

struct LoadedDylib
{
	std::string name;
	void *handle = nullptr;
	CreateInterfaceFn createFn = nullptr;
};

static std::vector<LoadedDylib> g_Libs;
static int g_DummyCocoaMgrMarker = 0x434F434F;

static void *CompositeFactory( const char *pName, int *pReturnCode )
{
	if ( pName && std::strcmp( pName, "CocoaMgrInterface006" ) == 0 )
	{
		if ( pReturnCode ) *pReturnCode = IFACE_OK;
		return &g_DummyCocoaMgrMarker;
	}
	for ( const auto &lib : g_Libs )
	{
		if ( lib.createFn )
		{
			void *p = lib.createFn( pName, pReturnCode );
			if ( p )
				return p;
		}
	}
	if ( pReturnCode ) *pReturnCode = IFACE_FAILED;
	return nullptr;
}

static bool LoadDylib( const std::string &dir, const char *filename, bool requireCreateInterface, bool rtldGlobal, LoadedDylib *out = nullptr )
{
	std::string path = dir + "/" + filename;
	int mode = RTLD_NOW | ( rtldGlobal ? RTLD_GLOBAL : RTLD_LOCAL );
	void *h = dlopen( path.c_str(), mode );
	if ( !h )
	{
		std::fprintf( stderr, "[FAIL] dlopen(%s) failed: %s\n", path.c_str(), dlerror() );
		return false;
	}
	CreateInterfaceFn fn = nullptr;
	if ( requireCreateInterface )
	{
		fn = (CreateInterfaceFn)dlsym( h, "CreateInterface" );
		if ( !fn )
		{
			std::fprintf( stderr, "[FAIL] dlsym(CreateInterface) missing in %s: %s\n", filename, dlerror() );
			return false;
		}
	}
	LoadedDylib ld;
	ld.name = filename;
	ld.handle = h;
	ld.createFn = fn;
	if ( rtldGlobal )
		g_Libs.push_back( ld );
	if ( out ) *out = ld;
	std::printf( "[PASS] dlopen(RTLD_NOW): %s\n", filename );
	return true;
}

static bool CheckIface( const LoadedDylib &lib, const char *ifaceName, void **outPtr = nullptr )
{
	int rc = IFACE_FAILED;
	void *p = lib.createFn ? lib.createFn( ifaceName, &rc ) : nullptr;
	if ( !p )
	{
		std::fprintf( stderr, "[FAIL] %s::CreateInterface(\"%s\") returned NULL\n", lib.name.c_str(), ifaceName );
		return false;
	}
	if ( outPtr ) *outPtr = p;
	std::printf( "[PASS] %s -> %s (%p)\n", lib.name.c_str(), ifaceName, p );
	return true;
}

int main( int argc, char **argv )
{
	std::string binDir = "build_arm64/bin";
	if ( argc > 1 && argv[1] && argv[1][0] )
		binDir = argv[1];

	// LP64 struct & handle invariants
	if ( sizeof( phyheader_t ) != 16 ||
	     sizeof( studiohdr_t ) != 408 ||
	     sizeof( mstudiotexture_t ) != 64 ||
	     sizeof( mstudiomodel_t ) != 148 ||
	     sizeof( mstudiomesh_t ) != 116 ||
	     sizeof( OptimizedModel::FileHeader_t ) != 36 )
	{
		std::fprintf( stderr, "[FAIL] LP64 disk struct mismatch: phy=%zu studiohdr=%zu tex=%zu model=%zu mesh=%zu vtx=%zu\n",
			sizeof( phyheader_t ), sizeof( studiohdr_t ), sizeof( mstudiotexture_t ),
			sizeof( mstudiomodel_t ), sizeof( mstudiomesh_t ), sizeof( OptimizedModel::FileHeader_t ) );
		return 1;
	}
	if ( sizeof( DataCacheClientID_t ) != sizeof( void * ) || sizeof( ColorCorrectionHandle_t ) != sizeof( FileNameHandle_t ) )
	{
		std::fprintf( stderr, "[FAIL] LP64 handle size mismatch\n" );
		return 1;
	}
	std::printf( "[PASS] LP64 layout checks: sizeof(phyheader_t)=%zu, studiohdr_t=%zu, mstudiotexture_t=%zu, mstudiomodel_t=%zu, mstudiomesh_t=%zu, vtx=%zu, DataCacheClientID_t=%zu, ColorCorrectionHandle_t=%zu\n",
		sizeof( phyheader_t ), sizeof( studiohdr_t ), sizeof( mstudiotexture_t ),
		sizeof( mstudiomodel_t ), sizeof( mstudiomesh_t ), sizeof( OptimizedModel::FileHeader_t ),
		sizeof( DataCacheClientID_t ), sizeof( ColorCorrectionHandle_t ) );

	// Load dependency libs & all Phase 2B graphics dylibs
	LoadedDylib libVStd, libFS, libVPhys, libTogl, libMatSys, libShaderDx9, libStdShader, libStudioRender, libDataCache, libShaderEmpty;
	if ( !LoadDylib( binDir, "libtier0.dylib", false, true ) ||
	     !LoadDylib( binDir, "libvstdlib.dylib", true, true, &libVStd ) ||
	     !LoadDylib( binDir, "filesystem_stdio.dylib", true, true, &libFS ) ||
	     !LoadDylib( binDir, "vphysics.dylib", true, true, &libVPhys ) ||
	     !LoadDylib( binDir, "libtogl.dylib", false, true, &libTogl ) ||
	     !LoadDylib( binDir, "materialsystem.dylib", true, true, &libMatSys ) ||
	     !LoadDylib( binDir, "shaderapidx9.dylib", true, true, &libShaderDx9 ) ||
	     !LoadDylib( binDir, "stdshader_dx9.dylib", true, true, &libStdShader ) ||
	     !LoadDylib( binDir, "studiorender.dylib", true, true, &libStudioRender ) ||
	     !LoadDylib( binDir, "datacache.dylib", true, true, &libDataCache ) ||
	     !LoadDylib( binDir, "shaderapiempty.dylib", true, false, &libShaderEmpty ) )
	{
		return 1;
	}

	// Verify exported ToGL entry points used by shaderapidx9
	const char *toglSyms[] = {
		"ToGLConnectLibraries",
		"ToGLDisconnectLibraries",
		"Direct3DCreate9",
		"toglGetClientRect",
		"GLMBeginPIXEvent",
		"GLMEndPIXEvent",
		"GLMPrintfVA",
		"GLMKnob",
	};
	for ( const char *sym : toglSyms )
	{
		if ( !dlsym( libTogl.handle, sym ) )
		{
			std::fprintf( stderr, "[FAIL] Missing symbol %s in libtogl.dylib\n", sym );
			return 1;
		}
	}
	std::printf( "[PASS] libtogl.dylib exports all 8 ToGL/D3D entry points\n" );

	// Verify CreateInterface contracts across all Phase 2B graphics dylibs
	ICvar *pCVar = nullptr;
	IFileSystem *pFS = nullptr;
	IMaterialSystem *pMatSys = nullptr;
	IShaderDeviceMgr *pDevMgr = nullptr;
	IShaderDevice *pShaderDev = nullptr;
	IShaderAPI *pShaderAPI = nullptr;
	IShaderShadow *pShaderShadow = nullptr;
	IStudioRender *pStudioRender = nullptr;
	IDataCache *pDataCache = nullptr;
	IMDLCache *pMDLCache = nullptr;

	if ( !CheckIface( libVStd, CVAR_INTERFACE_VERSION, (void **)&pCVar ) ||
	     !CheckIface( libFS, FILESYSTEM_INTERFACE_VERSION, (void **)&pFS ) ||
	     !CheckIface( libVPhys, VPHYSICS_COLLISION_INTERFACE_VERSION ) ||
	     !CheckIface( libVPhys, VPHYSICS_SURFACEPROPS_INTERFACE_VERSION ) ||
	     !CheckIface( libMatSys, MATERIAL_SYSTEM_INTERFACE_VERSION, (void **)&pMatSys ) ||
	     !CheckIface( libMatSys, COLORCORRECTION_INTERFACE_VERSION ) ||
	     !CheckIface( libMatSys, MATERIALSYSTEM_CONFIG_VERSION ) ||
	     !CheckIface( libShaderDx9, SHADER_DEVICE_MGR_INTERFACE_VERSION, (void **)&pDevMgr ) ||
	     !CheckIface( libShaderDx9, SHADER_DEVICE_INTERFACE_VERSION, (void **)&pShaderDev ) ||
	     !CheckIface( libShaderDx9, SHADERAPI_INTERFACE_VERSION, (void **)&pShaderAPI ) ||
	     !CheckIface( libShaderDx9, SHADERSHADOW_INTERFACE_VERSION, (void **)&pShaderShadow ) ||
	     !CheckIface( libShaderDx9, MATERIALSYSTEM_HARDWARECONFIG_INTERFACE_VERSION ) ||
	     !CheckIface( libStdShader, "ShaderDLL004" ) ||
	     !CheckIface( libShaderEmpty, SHADER_DEVICE_MGR_INTERFACE_VERSION ) ||
	     !CheckIface( libShaderEmpty, SHADERAPI_INTERFACE_VERSION ) ||
	     !CheckIface( libStudioRender, STUDIO_RENDER_INTERFACE_VERSION, (void **)&pStudioRender ) ||
	     !CheckIface( libDataCache, DATACACHE_INTERFACE_VERSION, (void **)&pDataCache ) ||
	     !CheckIface( libDataCache, MDLCACHE_INTERFACE_VERSION, (void **)&pMDLCache ) ||
	     !CheckIface( libDataCache, STUDIO_DATA_CACHE_INTERFACE_VERSION ) ||
	     !CheckIface( libDataCache, RESOURCE_ACCESS_CONTROL_INTERFACE_VERSION ) )
	{
		return 1;
	}

	// Connect ICvar first so s_pCVarQuery is bound for all subsequent DLL ConVar registrations
	if ( !pCVar->Connect( CompositeFactory ) || pCVar->Init() != INIT_OK )
	{
		std::fprintf( stderr, "[FAIL] ICvar Connect/Init failed\n" );
		return 1;
	}

	// Connect filesystem next (required by materialsystem, shaderapidx9, and datacache)
	if ( !pFS->Connect( CompositeFactory ) || pFS->Init() != INIT_OK )
	{
		std::fprintf( stderr, "[FAIL] IFileSystem Connect/Init failed\n" );
		return 1;
	}

	// Live integration check: materialsystem -> SetShaderAPI(shaderapidx9) -> Connect -> libtogl.dylib -> Metal GPU
	pMatSys->SetShaderAPI( "shaderapidx9" );
	if ( !pMatSys->Connect( CompositeFactory ) )
	{
		std::fprintf( stderr, "[FAIL] IMaterialSystem::Connect failed\n" );
		return 1;
	}

	int adapters = pDevMgr->GetAdapterCount();
	if ( adapters < 1 )
	{
		std::fprintf( stderr, "[FAIL] IShaderDeviceMgr::GetAdapterCount() == %d\n", adapters );
		pMatSys->Disconnect();
		return 1;
	}
	MaterialAdapterInfo_t adapterInfo = {};
	pDevMgr->GetAdapterInfo( 0, adapterInfo );
	int modes = pDevMgr->GetModeCount( 0 );
	ShaderDisplayMode_t mode = {};
	mode.m_nVersion = SHADER_DISPLAY_MODE_VERSION;
	pDevMgr->GetCurrentModeInfo( &mode, 0 );
	std::printf( "[PASS] materialsystem -> shaderapidx9 -> libtogl.dylib Metal adapter[0]: '%s' (vendor=0x%x, dx=%d, modes=%d, cur=%dx%d)\n",
		adapterInfo.m_pDriverName, adapterInfo.m_VendorID, adapterInfo.m_nDXSupportLevel,
		modes, mode.m_nWidth, mode.m_nHeight );

	if ( !pStudioRender->Connect( CompositeFactory ) )
	{
		std::fprintf( stderr, "[FAIL] IStudioRender::Connect failed\n" );
		pMatSys->Disconnect();
		pFS->Shutdown();
		pFS->Disconnect();
		pCVar->Shutdown();
		pCVar->Disconnect();
		return 1;
	}
	std::printf( "[PASS] studiorender.dylib connected to materialsystem & StudioDataCache005\n" );

	// Optional Steam .mdl / .phy read-only MDLCache verification when game dir is provided
	if ( argc > 2 && argv[2] && argv[2][0] )
	{
		std::string gameDir = argv[2];
		pFS->AddSearchPath( ( gameDir + "/left4dead2" ).c_str(), "GAME", PATH_ADD_TO_TAIL );
		pFS->AddSearchPath( ( gameDir + "/update" ).c_str(), "GAME", PATH_ADD_TO_HEAD );
		pFS->AddVPKFile( ( gameDir + "/left4dead2/pak01" ).c_str(), PATH_ADD_TO_TAIL );
		pFS->AddVPKFile( ( gameDir + "/update/pak01" ).c_str(), PATH_ADD_TO_HEAD );

		if ( !pDataCache->Connect( CompositeFactory ) || pDataCache->Init() != INIT_OK ||
		     !pMDLCache->Connect( CompositeFactory ) || pMDLCache->Init() != INIT_OK )
		{
			std::fprintf( stderr, "[FAIL] DataCache/MDLCache Connect/Init failed\n" );
			return 1;
		}

		MDLHandle_t hMdl = pMDLCache->FindMDL( "models/infected/boomer.mdl" );
		studiohdr_t *pHdr = pMDLCache->GetStudioHdr( hMdl );
		vcollide_t *pCollide = pMDLCache->GetVCollide( hMdl );
		vertexFileHeader_t *pVertexHdr = pMDLCache->GetVertexData( hMdl );
		if ( !pHdr || pHdr->numbones <= 0 || !pCollide || pCollide->solidCount <= 0 ||
		     !pVertexHdr || pVertexHdr->checksum != pHdr->checksum || pVertexHdr->numLODVertexes[0] <= 0 )
		{
			std::fprintf( stderr, "[FAIL] MDLCache failed loading models/infected/boomer.mdl (.mdl/.phy/.vvd)\n" );
			return 1;
		}
		std::printf( "[PASS] datacache.dylib (MDLCache004): loaded '%s' (bones=%d, vcollide solids=%d, vvd lod0 verts=%d, checksum=0x%x)\n",
			pHdr->pszName(), pHdr->numbones, pCollide->solidCount, pVertexHdr->numLODVertexes[0], (unsigned int)pHdr->checksum );

		pMDLCache->Release( hMdl );
		pMDLCache->Shutdown();
		pDataCache->Shutdown();
		pMDLCache->Disconnect();
		pDataCache->Disconnect();
	}

	pStudioRender->Disconnect();
	pMatSys->Disconnect();
	pFS->Shutdown();
	pFS->Disconnect();
	pCVar->Shutdown();
	pCVar->Disconnect();

	std::printf( "ALL PHASE 2B GRAPHICS TESTS PASSED!\n" );
	return 0;
}
