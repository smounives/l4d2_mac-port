#include "tier0/platform.h"
#if defined( __OBJC__ )
typedef int BOOL;
#endif
#include "tier0/dbg.h"
#include "tier0/threadtools.h"
#include "togl/rendermechanism.h"
#include "dx9_to_msl.h"
#include "metal_backend.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

// -----------------------------------------------------------------------------
// Globals & Helper Exports
// -----------------------------------------------------------------------------

static COpenGLEntryPoints *s_pDummyGL = nullptr;
static bool s_bTraceEnabled = false;
static int s_nPixDepth = 0;

static void ToGLDummyNoOp()
{
}

static const GLubyte *APIENTRY Metal_glGetString( GLenum name )
{
	switch ( name )
	{
	case GL_VENDOR:     return (const GLubyte *)"Apple";
	case GL_RENDERER:   return (const GLubyte *)"Apple Metal GPU (ToGL)";
	case GL_VERSION:    return (const GLubyte *)"4.1 Metal";
	case GL_EXTENSIONS: return (const GLubyte *)"GL_ARB_framebuffer_object GL_EXT_framebuffer_blit GL_ARB_occlusion_query GL_EXT_vertex_array_bgra GL_ARB_uniform_buffer GL_ARB_sync";
	default:            return (const GLubyte *)"";
	}
}

static GLenum APIENTRY Metal_glGetError( void )
{
	return 0; // GL_NO_ERROR
}

static void APIENTRY Metal_glGetIntegerv( GLenum pname, GLint *params )
{
	if ( !params ) return;
	if ( pname == 0x84FF /* GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT */ )
		*params = 16;
	else if ( pname == 0x8D57 /* GL_MAX_SAMPLES */ )
		*params = 4;
	else
		*params = 16;
}

static GLenum APIENTRY Metal_glCheckFramebufferStatus( GLenum target )
{
	(void)target;
	return 0x8CD5; // GL_FRAMEBUFFER_COMPLETE
}

static GLboolean APIENTRY Metal_glReturnTrue()
{
	return 1;
}

static GLboolean APIENTRY Metal_glReturnFalse()
{
	return 0;
}

void *VoidFnPtrLookup_GlMgr( const char *libname, const char *fn, bool &okay, const bool bRequired, void *fallback )
{
	(void)libname;
	(void)fn;
	(void)bRequired;
	void *res = fallback ? fallback : (void *)ToGLDummyNoOp;
	okay = ( res != nullptr );
	return res;
}

COpenGLEntryPoints::COpenGLEntryPoints( const char *libname ) :
#define GL_EXT(x,glmajor,glminor) m_bHave_##x(true),
#define GL_FUNC(ext,req,ret,fn,arg,call) fn(libname, #fn, (ret (APIENTRY *) arg)(void *)ToGLDummyNoOp),
#define GL_FUNC_VOID(ext,req,fn,arg,call) fn(libname, #fn, (void (APIENTRY *) arg)(void *)ToGLDummyNoOp),
#include "togl/glfuncs.inl"
#undef GL_FUNC_VOID
#undef GL_FUNC
#undef GL_EXT
	m_nTotalGLCycles( 0 ),
	m_nTotalGLCalls( 0 ),
	m_strLibName( libname ? libname : "Metal" ),
	m_nOpenGLVersionMajor( 4 ),
	m_nOpenGLVersionMinor( 1 ),
	m_nOpenGLVersionPatch( 0 ),
	m_bHave_OpenGL( true ),
	m_nDriverProvider( cGLDriverProviderApple )
{
	memset( m_pGLDriverStrings, 0, sizeof( m_pGLDriverStrings ) );
	glGetString.Force( Metal_glGetString );
	glGetError.Force( Metal_glGetError );
	glGetIntegerv.Force( Metal_glGetIntegerv );
	glCheckFramebufferStatus.Force( Metal_glCheckFramebufferStatus );
	glCheckFramebufferStatusEXT.Force( Metal_glCheckFramebufferStatus );
	glIsEnabled.Force( (GLboolean (APIENTRY *)(GLenum))Metal_glReturnFalse );
	glIsTexture.Force( (GLboolean (APIENTRY *)(GLuint))Metal_glReturnTrue );
	glTestFenceAPPLE.Force( (GLboolean (APIENTRY *)(GLuint))Metal_glReturnTrue );
	glTestFenceNV.Force( (GLboolean (APIENTRY *)(GLuint))Metal_glReturnTrue );
	glIsTextureHandleResidentNV.Force( (GLboolean (APIENTRY *)(GLuint64))Metal_glReturnTrue );
}

COpenGLEntryPoints::~COpenGLEntryPoints()
{
}

void COpenGLEntryPoints::ClearEntryPoints()
{
}

DLL_EXPORT COpenGLEntryPoints *ToGLConnectLibraries( CreateInterfaceFn factory )
{
	(void)factory;
	if ( !s_pDummyGL )
	{
		s_pDummyGL = new COpenGLEntryPoints( "Metal" );
	}
	return s_pDummyGL;
}

DLL_EXPORT void ToGLDisconnectLibraries()
{
	delete s_pDummyGL;
	s_pDummyGL = nullptr;
}

DLL_EXPORT COpenGLEntryPoints *GetOpenGLEntryPoints( GL_GetProcAddressCallbackFunc_t callback )
{
	(void)callback;
	return ToGLConnectLibraries( nullptr );
}

DLL_EXPORT void ClearOpenGLEntryPoints()
{
	ToGLDisconnectLibraries();
}

DLL_EXPORT void GLMBeginPIXEvent( const char *str )
{
	(void)str;
	++s_nPixDepth;
}

DLL_EXPORT void GLMEndPIXEvent( void )
{
	if ( s_nPixDepth > 0 )
		--s_nPixDepth;
}

DLL_EXPORT void GLMPrintfVA( const char *fmt, va_list vargs )
{
	if ( !s_bTraceEnabled || !fmt )
		return;
	char buf[2048];
	vsnprintf( buf, sizeof( buf ), fmt, vargs );
	Plat_DebugString( buf );
	Plat_DebugString( "\n" );
}

DLL_EXPORT void GLMPrintf( const char *fmt, ... )
{
	if ( !s_bTraceEnabled || !fmt )
		return;
	va_list args;
	va_start( args, fmt );
	GLMPrintfVA( fmt, args );
	va_end( args );
}

DLL_EXPORT float GLMKnob( char *knobname, float *setvalue )
{
	static std::unordered_map<std::string, float> s_knobs;
	if ( !knobname )
		return 0.0f;
	std::string key( knobname );
	if ( setvalue )
	{
		s_knobs[key] = *setvalue;
		return *setvalue;
	}
	auto it = s_knobs.find( key );
	return ( it != s_knobs.end() ) ? it->second : 0.0f;
}

DLL_EXPORT float GLMKnobToggle( char *knobname )
{
	float cur = GLMKnob( knobname, nullptr );
	float next = ( cur == 0.0f ) ? 1.0f : 0.0f;
	return GLMKnob( knobname, &next );
}

DLL_EXPORT const char *GLMDecode( GLMThing_t type, unsigned long value )
{
	(void)type;
	static char s_buf[32];
	snprintf( s_buf, sizeof( s_buf ), "0x%lx", value );
	return s_buf;
}

const char *GLMDecodeMask( GLMThing_t type, unsigned long value )
{
	return GLMDecode( type, value );
}

void GLMEnableTrace( bool on )
{
	s_bTraceEnabled = on;
}

TOGL_INTERFACE void D3DPERF_SetOptions( DWORD dwOptions )
{
	(void)dwOptions;
}

TOGL_INTERFACE void toglGetClientRect( VD3DHWND hWnd, RECT *destRect )
{
	if ( !destRect )
		return;
	int w = 0, h = 0;
	togl_metal::GetWindowDrawableSize( (void *)hWnd, &w, &h );
	if ( w > 0 && h > 0 )
	{
		destRect->left = 0;
		destRect->top = 0;
		destRect->right = w;
		destRect->bottom = h;
		return;
	}
	destRect->left = 0;
	destRect->top = 0;
	destRect->right = 1280;
	destRect->bottom = 720;
}

bool _GUID::operator==( const struct _GUID &other ) const
{
	return Data1 == other.Data1 && Data2 == other.Data2 && Data3 == other.Data3 &&
		memcmp( Data4, other.Data4, 8 ) == 0;
}

// -----------------------------------------------------------------------------
// D3DX Math & Matrix Stack Implementations
// -----------------------------------------------------------------------------

D3DXVECTOR2::operator FLOAT *() { return &x; }
D3DXVECTOR2::operator CONST FLOAT *() const { return &x; }

D3DXVECTOR3::D3DXVECTOR3( float a, float b, float c ) { x = a; y = b; z = c; }
D3DXVECTOR3::operator FLOAT *() { return &x; }
D3DXVECTOR3::operator CONST FLOAT *() const { return &x; }

D3DXVECTOR4::D3DXVECTOR4( float a, float b, float c, float d ) { x = a; y = b; z = c; w = d; }

D3DXMATRIX D3DXMATRIX::operator*( const D3DXMATRIX &o ) const
{
	D3DXMATRIX res;
	D3DXMatrixMultiply( &res, this, &o );
	return res;
}
D3DXMATRIX::operator FLOAT *() { return &m[0][0]; }
float &D3DXMATRIX::operator()( int row, int column ) { return m[row][column]; }
const float &D3DXMATRIX::operator()( int row, int column ) const { return m[row][column]; }

float &D3DXPLANE::operator[]( int i ) { return (&a)[i]; }
bool D3DXPLANE::operator==( const D3DXPLANE &o ) { return a == o.a && b == o.b && c == o.c && d == o.d; }
bool D3DXPLANE::operator!=( const D3DXPLANE &o ) { return !(*this == o); }
D3DXPLANE::operator float *() { return &a; }
D3DXPLANE::operator const float *() const { return &a; }

TOGL_INTERFACE const char *D3DXGetPixelShaderProfile( IDirect3DDevice9 *pDevice )
{
	(void)pDevice;
	return "ps_2_b";
}

TOGL_INTERFACE void D3DXMatrixIdentity( D3DXMATRIX *pOut )
{
	if ( !pOut ) return;
	memset( pOut, 0, sizeof( *pOut ) );
	pOut->_11 = pOut->_22 = pOut->_33 = pOut->_44 = 1.0f;
}

TOGL_INTERFACE D3DXMATRIX *D3DXMatrixMultiply( D3DXMATRIX *pOut, CONST D3DXMATRIX *pM1, CONST D3DXMATRIX *pM2 )
{
	D3DXMATRIX tmp;
	for ( int i = 0; i < 4; ++i )
	{
		for ( int j = 0; j < 4; ++j )
		{
			tmp.m[i][j] = pM1->m[i][0] * pM2->m[0][j]
			            + pM1->m[i][1] * pM2->m[1][j]
			            + pM1->m[i][2] * pM2->m[2][j]
			            + pM1->m[i][3] * pM2->m[3][j];
		}
	}
	*pOut = tmp;
	return pOut;
}

TOGL_INTERFACE D3DXMATRIX *D3DXMatrixTranspose( D3DXMATRIX *pOut, CONST D3DXMATRIX *pM )
{
	D3DXMATRIX tmp;
	for ( int i = 0; i < 4; ++i )
		for ( int j = 0; j < 4; ++j )
			tmp.m[i][j] = pM->m[j][i];
	*pOut = tmp;
	return pOut;
}

TOGL_INTERFACE D3DXMATRIX *D3DXMatrixInverse( D3DXMATRIX *pOut, FLOAT *pDeterminant, CONST D3DXMATRIX *pM )
{
	const float *m = &pM->m[0][0];
	float inv[16];
	inv[0]  =  m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
	inv[4]  = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
	inv[8]  =  m[4]*m[9]*m[15]  - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
	inv[12] = -m[4]*m[9]*m[14]  + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];
	inv[1]  = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
	inv[5]  =  m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
	inv[9]  = -m[0]*m[9]*m[15]  + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
	inv[13] =  m[0]*m[9]*m[14]  - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];
	inv[2]  =  m[1]*m[6]*m[15]  - m[1]*m[7]*m[14]  - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7]  - m[13]*m[3]*m[6];
	inv[6]  = -m[0]*m[6]*m[15]  + m[0]*m[7]*m[14]  + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7]  + m[12]*m[3]*m[6];
	inv[10] =  m[0]*m[5]*m[15]  - m[0]*m[7]*m[13]  - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7]  - m[12]*m[3]*m[5];
	inv[14] = -m[0]*m[5]*m[14]  + m[0]*m[6]*m[13]  + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6]  + m[12]*m[2]*m[5];
	inv[3]  = -m[1]*m[6]*m[11]  + m[1]*m[7]*m[10]  + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7]   + m[9]*m[3]*m[6];
	inv[7]  =  m[0]*m[6]*m[11]  - m[0]*m[7]*m[10]  - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7]   - m[8]*m[3]*m[6];
	inv[11] = -m[0]*m[5]*m[11]  + m[0]*m[7]*m[9]   + m[4]*m[1]*m[11] - m[4]*m[3]*m[9]  - m[8]*m[1]*m[7]   + m[8]*m[3]*m[5];
	inv[15] =  m[0]*m[5]*m[10]  - m[0]*m[6]*m[9]   - m[4]*m[1]*m[10] + m[4]*m[2]*m[9]  + m[8]*m[1]*m[6]   - m[8]*m[2]*m[5];

	float det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
	if ( pDeterminant ) *pDeterminant = det;
	if ( fabsf( det ) < 1e-20f )
		return nullptr;
	float invDet = 1.0f / det;
	float *out = &pOut->m[0][0];
	for ( int i = 0; i < 16; ++i )
		out[i] = inv[i] * invDet;
	return pOut;
}

TOGL_INTERFACE D3DXVECTOR3 *D3DXVec3TransformCoord( D3DXVECTOR3 *pOut, CONST D3DXVECTOR3 *pV, CONST D3DXMATRIX *pM )
{
	float x = pV->x * pM->_11 + pV->y * pM->_21 + pV->z * pM->_31 + pM->_41;
	float y = pV->x * pM->_12 + pV->y * pM->_22 + pV->z * pM->_32 + pM->_42;
	float z = pV->x * pM->_13 + pV->y * pM->_23 + pV->z * pM->_33 + pM->_43;
	float w = pV->x * pM->_14 + pV->y * pM->_24 + pV->z * pM->_34 + pM->_44;
	float invW = ( w != 0.0f ) ? ( 1.0f / w ) : 1.0f;
	pOut->x = x * invW;
	pOut->y = y * invW;
	pOut->z = z * invW;
	return pOut;
}

TOGL_INTERFACE D3DXVECTOR4 *D3DXVec4Transform( D3DXVECTOR4 *pOut, CONST D3DXVECTOR4 *pV, CONST D3DXMATRIX *pM )
{
	D3DXVECTOR4 tmp;
	tmp.x = pV->x * pM->_11 + pV->y * pM->_21 + pV->z * pM->_31 + pV->w * pM->_41;
	tmp.y = pV->x * pM->_12 + pV->y * pM->_22 + pV->z * pM->_32 + pV->w * pM->_42;
	tmp.z = pV->x * pM->_13 + pV->y * pM->_23 + pV->z * pM->_33 + pV->w * pM->_43;
	tmp.w = pV->x * pM->_14 + pV->y * pM->_24 + pV->z * pM->_34 + pV->w * pM->_44;
	*pOut = tmp;
	return pOut;
}

TOGL_INTERFACE D3DXVECTOR4 *D3DXVec4Normalize( D3DXVECTOR4 *pOut, CONST D3DXVECTOR4 *pV )
{
	float len = sqrtf( pV->x * pV->x + pV->y * pV->y + pV->z * pV->z + pV->w * pV->w );
	if ( len > 0.0f )
	{
		float inv = 1.0f / len;
		pOut->x = pV->x * inv;
		pOut->y = pV->y * inv;
		pOut->z = pV->z * inv;
		pOut->w = pV->w * inv;
	}
	else
	{
		pOut->x = pOut->y = pOut->z = pOut->w = 0.0f;
	}
	return pOut;
}

TOGL_INTERFACE D3DXPLANE *D3DXPlaneNormalize( D3DXPLANE *pOut, CONST D3DXPLANE *pP )
{
	float len = sqrtf( pP->a * pP->a + pP->b * pP->b + pP->c * pP->c );
	if ( len > 0.0f )
	{
		float inv = 1.0f / len;
		pOut->a = pP->a * inv;
		pOut->b = pP->b * inv;
		pOut->c = pP->c * inv;
		pOut->d = pP->d * inv;
	}
	else
	{
		*pOut = *pP;
	}
	return pOut;
}

TOGL_INTERFACE D3DXPLANE *D3DXPlaneTransform( D3DXPLANE *pOut, CONST D3DXPLANE *pP, CONST D3DXMATRIX *pM )
{
	D3DXPLANE tmp;
	tmp.a = pP->a * pM->_11 + pP->b * pM->_21 + pP->c * pM->_31 + pP->d * pM->_41;
	tmp.b = pP->a * pM->_12 + pP->b * pM->_22 + pP->c * pM->_32 + pP->d * pM->_42;
	tmp.c = pP->a * pM->_13 + pP->b * pM->_23 + pP->c * pM->_33 + pP->d * pM->_43;
	tmp.d = pP->a * pM->_14 + pP->b * pM->_24 + pP->c * pM->_34 + pP->d * pM->_44;
	*pOut = tmp;
	return pOut;
}

TOGL_INTERFACE D3DXMATRIX *D3DXMatrixTranslation( D3DXMATRIX *pOut, FLOAT x, FLOAT y, FLOAT z )
{
	D3DXMatrixIdentity( pOut );
	pOut->_41 = x;
	pOut->_42 = y;
	pOut->_43 = z;
	return pOut;
}

TOGL_INTERFACE D3DXMATRIX *D3DXMatrixOrthoOffCenterRH( D3DXMATRIX *pOut, FLOAT l, FLOAT r, FLOAT b, FLOAT t, FLOAT zn, FLOAT zf )
{
	memset( pOut, 0, sizeof( *pOut ) );
	pOut->_11 = 2.0f / ( r - l );
	pOut->_22 = 2.0f / ( t - b );
	pOut->_33 = 1.0f / ( zn - zf );
	pOut->_41 = ( l + r ) / ( l - r );
	pOut->_42 = ( t + b ) / ( b - t );
	pOut->_43 = zn / ( zn - zf );
	pOut->_44 = 1.0f;
	return pOut;
}

TOGL_INTERFACE D3DXMATRIX *D3DXMatrixPerspectiveRH( D3DXMATRIX *pOut, FLOAT w, FLOAT h, FLOAT zn, FLOAT zf )
{
	memset( pOut, 0, sizeof( *pOut ) );
	pOut->_11 = 2.0f * zn / w;
	pOut->_22 = 2.0f * zn / h;
	pOut->_33 = zf / ( zn - zf );
	pOut->_34 = -1.0f;
	pOut->_43 = zn * zf / ( zn - zf );
	return pOut;
}

TOGL_INTERFACE D3DXMATRIX *D3DXMatrixPerspectiveOffCenterRH( D3DXMATRIX *pOut, FLOAT l, FLOAT r, FLOAT b, FLOAT t, FLOAT zn, FLOAT zf )
{
	memset( pOut, 0, sizeof( *pOut ) );
	pOut->_11 = 2.0f * zn / ( r - l );
	pOut->_22 = 2.0f * zn / ( t - b );
	pOut->_31 = ( l + r ) / ( r - l );
	pOut->_32 = ( t + b ) / ( t - b );
	pOut->_33 = zf / ( zn - zf );
	pOut->_34 = -1.0f;
	pOut->_43 = zn * zf / ( zn - zf );
	return pOut;
}

// ID3DXMatrixStack
ID3DXMatrixStack::ID3DXMatrixStack()
{
	m_refcount[0] = 1;
	m_refcount[1] = 0;
	m_mark = false;
	m_stackTop = 0;
}

void ID3DXMatrixStack::AddRef( int which, char *comment )
{
	(void)comment;
	m_refcount[which]++;
}

ULONG ID3DXMatrixStack::Release( int which, char *comment )
{
	(void)comment;
	m_refcount[which]--;
	if ( !m_refcount[0] && !m_refcount[1] )
	{
		delete this;
		return 0;
	}
	return m_refcount[0];
}

HRESULT ID3DXMatrixStack::Create( void )
{
	m_stack.SetCount( 1 );
	D3DXMatrixIdentity( static_cast<D3DXMATRIX *>( &m_stack[0] ) );
	m_stackTop = 0;
	return S_OK;
}

D3DXMATRIX *ID3DXMatrixStack::GetTop() { return static_cast<D3DXMATRIX *>( &m_stack[m_stackTop] ); }
void ID3DXMatrixStack::Push()
{
	D3DMATRIX top = m_stack[m_stackTop];
	m_stack.AddToTail( top );
	++m_stackTop;
}
void ID3DXMatrixStack::Pop()
{
	if ( m_stackTop > 0 )
	{
		m_stack.Remove( m_stackTop );
		--m_stackTop;
	}
}
void ID3DXMatrixStack::LoadIdentity() { D3DXMatrixIdentity( GetTop() ); }
void ID3DXMatrixStack::LoadMatrix( const D3DXMATRIX *pMat ) { *GetTop() = *pMat; }
void ID3DXMatrixStack::MultMatrix( const D3DXMATRIX *pMat ) { D3DXMatrixMultiply( GetTop(), GetTop(), pMat ); }
void ID3DXMatrixStack::MultMatrixLocal( const D3DXMATRIX *pMat ) { D3DXMatrixMultiply( GetTop(), pMat, GetTop() ); }

HRESULT ID3DXMatrixStack::ScaleLocal( FLOAT x, FLOAT y, FLOAT z )
{
	D3DXMATRIX m;
	D3DXMatrixIdentity( &m );
	m._11 = x; m._22 = y; m._33 = z;
	MultMatrixLocal( &m );
	return S_OK;
}

HRESULT ID3DXMatrixStack::RotateAxisLocal( CONST D3DXVECTOR3 *pV, FLOAT Angle )
{
	float len = sqrtf( pV->x * pV->x + pV->y * pV->y + pV->z * pV->z );
	if ( len <= 0.0f ) return S_OK;
	float x = pV->x / len, y = pV->y / len, z = pV->z / len;
	float c = cosf( Angle ), s = sinf( Angle ), t = 1.0f - c;
	D3DXMATRIX m;
	D3DXMatrixIdentity( &m );
	m._11 = t*x*x + c;   m._12 = t*x*y + s*z; m._13 = t*x*z - s*y;
	m._21 = t*x*y - s*z; m._22 = t*y*y + c;   m._23 = t*y*z + s*x;
	m._31 = t*x*z + s*y; m._32 = t*y*z - s*x; m._33 = t*z*z + c;
	MultMatrixLocal( &m );
	return S_OK;
}

HRESULT ID3DXMatrixStack::TranslateLocal( FLOAT x, FLOAT y, FLOAT z )
{
	D3DXMATRIX m;
	D3DXMatrixTranslation( &m, x, y, z );
	MultMatrixLocal( &m );
	return S_OK;
}

TOGL_INTERFACE HRESULT D3DXCreateMatrixStack( DWORD Flags, LPD3DXMATRIXSTACK *ppStack )
{
	(void)Flags;
	if ( !ppStack ) return E_FAIL;
	ID3DXMatrixStack *s = new ID3DXMatrixStack();
	s->Create();
	*ppStack = s;
	return S_OK;
}

struct ID3DXBufferImpl : public ID3DXBuffer
{
	std::vector<uint8_t> data;
};
void *ID3DXBuffer::GetBufferPointer() { return static_cast<ID3DXBufferImpl *>( this )->data.data(); }
DWORD ID3DXBuffer::GetBufferSize() { return (DWORD)static_cast<ID3DXBufferImpl *>( this )->data.size(); }

TOGL_INTERFACE HRESULT D3DXCompileShader(
	LPCSTR pSrcData, UINT SrcDataLen, CONST D3DXMACRO *pDefines, LPD3DXINCLUDE pInclude,
	LPCSTR pFunctionName, LPCSTR pProfile, DWORD Flags,
	LPD3DXBUFFER *ppShader, LPD3DXBUFFER *ppErrorMsgs, LPD3DXCONSTANTTABLE *ppConstantTable )
{
	(void)pSrcData; (void)SrcDataLen; (void)pDefines; (void)pInclude;
	(void)pFunctionName; (void)pProfile; (void)Flags;
	if ( ppShader ) *ppShader = nullptr;
	if ( ppErrorMsgs ) *ppErrorMsgs = nullptr;
	if ( ppConstantTable ) *ppConstantTable = nullptr;
	return E_FAIL;
}

// -----------------------------------------------------------------------------
// Format Mapping & Staging Expansion Helpers
// -----------------------------------------------------------------------------

namespace
{

struct MetalFormatInfo
{
	togl_metal::PixelFmt backendFmt;
	uint32_t bytesPerUnit;
	uint32_t blockSize;
	bool isDepth;
	bool isStencil;
	bool needsStagingExpand;
};

static MetalFormatInfo GetMetalFormatInfo( D3DFORMAT fmt, bool wantSRGB )
{
	switch ( fmt )
	{
	case D3DFMT_A8R8G8B8:
	case D3DFMT_X8R8G8B8:
		return { wantSRGB ? togl_metal::PF_BGRA8_SRGB : togl_metal::PF_BGRA8, 4, 1, false, false, false };
	case D3DFMT_A8B8G8R8:
	case D3DFMT_X8B8G8R8:
		return { wantSRGB ? togl_metal::PF_RGBA8_SRGB : togl_metal::PF_RGBA8, 4, 1, false, false, false };
	case D3DFMT_R8G8B8:
		return { wantSRGB ? togl_metal::PF_BGRA8_SRGB : togl_metal::PF_BGRA8, 3, 1, false, false, true };
	case D3DFMT_R5G6B5:
	case D3DFMT_X1R5G5B5:
	case D3DFMT_A1R5G5B5:
	case D3DFMT_A4R4G4B4:
	case D3DFMT_A8L8:
		return { wantSRGB ? togl_metal::PF_BGRA8_SRGB : togl_metal::PF_BGRA8, 2, 1, false, false, true };
	case D3DFMT_L8:
		return { wantSRGB ? togl_metal::PF_BGRA8_SRGB : togl_metal::PF_BGRA8, 1, 1, false, false, true };
	case D3DFMT_A8:
		return { togl_metal::PF_A8, 1, 1, false, false, false };
	case D3DFMT_V8U8:
		return { togl_metal::PF_RG8_SNORM, 2, 1, false, false, false };
	case D3DFMT_Q8W8V8U8:
		return { togl_metal::PF_RGBA8_SNORM, 4, 1, false, false, false };
	case D3DFMT_X8L8V8U8:
		return { togl_metal::PF_RGBA8, 4, 1, false, false, false };
	case D3DFMT_DXT1:
		return { wantSRGB ? togl_metal::PF_BC1_SRGB : togl_metal::PF_BC1, 8, 4, false, false, false };
	case D3DFMT_DXT3:
		return { wantSRGB ? togl_metal::PF_BC2_SRGB : togl_metal::PF_BC2, 16, 4, false, false, false };
	case D3DFMT_DXT5:
		return { wantSRGB ? togl_metal::PF_BC3_SRGB : togl_metal::PF_BC3, 16, 4, false, false, false };
	case D3DFMT_A16B16G16R16F:
		return { togl_metal::PF_RGBA16F, 8, 1, false, false, false };
	case D3DFMT_A16B16G16R16:
		return { togl_metal::PF_RGBA16, 8, 1, false, false, false };
	case D3DFMT_R16F:
		return { togl_metal::PF_R16F, 2, 1, false, false, false };
	case D3DFMT_G16R16F:
		return { togl_metal::PF_RG16F, 4, 1, false, false, false };
	case D3DFMT_R32F:
		return { togl_metal::PF_R32F, 4, 1, false, false, false };
	case D3DFMT_G32R32F:
		return { togl_metal::PF_RG32F, 8, 1, false, false, false };
	case D3DFMT_A32B32G32R32F:
		return { togl_metal::PF_RGBA32F, 16, 1, false, false, false };
	case D3DFMT_D24S8:
	case D3DFMT_D24FS8:
		return { togl_metal::PF_D32F_S8, 8, 1, true, true, false };
	case D3DFMT_D24X8:
	case D3DFMT_D16:
	case D3DFMT_D32:
	case D3DFMT_D32F_LOCKABLE:
		return { togl_metal::PF_D32F, 4, 1, true, false, false };
	default:
		if ( fmt == (D3DFORMAT)MAKEFOURCC( 'N', 'U', 'L', 'L' ) )
			return { togl_metal::PF_BGRA8, 4, 1, false, false, false };
		if ( fmt == (D3DFORMAT)MAKEFOURCC( 'I', 'N', 'T', 'Z' ) )
			return { togl_metal::PF_D32F, 4, 1, true, false, false };
		if ( fmt == (D3DFORMAT)MAKEFOURCC( 'A', 'T', 'I', '1' ) )
			return { togl_metal::PF_BC4, 8, 4, false, false, false };
		if ( fmt == (D3DFORMAT)MAKEFOURCC( 'A', 'T', 'I', '2' ) )
			return { togl_metal::PF_BC5, 16, 4, false, false, false };
		return { wantSRGB ? togl_metal::PF_BGRA8_SRGB : togl_metal::PF_BGRA8, 4, 1, false, false, false };
	}
}

static bool IsSupportedD3DFormat( D3DFORMAT fmt, DWORD usage )
{
	(void)usage;
	switch ( fmt )
	{
	case D3DFMT_A8R8G8B8:
	case D3DFMT_X8R8G8B8:
	case D3DFMT_A8B8G8R8:
	case D3DFMT_X8B8G8R8:
	case D3DFMT_R8G8B8:
	case D3DFMT_R5G6B5:
	case D3DFMT_X1R5G5B5:
	case D3DFMT_A1R5G5B5:
	case D3DFMT_A4R4G4B4:
	case D3DFMT_L8:
	case D3DFMT_A8L8:
	case D3DFMT_A8:
	case D3DFMT_V8U8:
	case D3DFMT_Q8W8V8U8:
	case D3DFMT_X8L8V8U8:
	case D3DFMT_DXT1:
	case D3DFMT_DXT3:
	case D3DFMT_DXT5:
	case D3DFMT_A16B16G16R16F:
	case D3DFMT_A16B16G16R16:
	case D3DFMT_R16F:
	case D3DFMT_G16R16F:
	case D3DFMT_R32F:
	case D3DFMT_G32R32F:
	case D3DFMT_A32B32G32R32F:
	case D3DFMT_D24S8:
	case D3DFMT_D24X8:
	case D3DFMT_D16:
	case D3DFMT_D32:
	case D3DFMT_INDEX16:
	case D3DFMT_INDEX32:
		return true;
	default:
		if ( fmt == (D3DFORMAT)MAKEFOURCC( 'N', 'U', 'L', 'L' ) )
			return true;
		if ( fmt == (D3DFORMAT)MAKEFOURCC( 'I', 'N', 'T', 'Z' ) )
			return true;
		if ( fmt == (D3DFORMAT)MAKEFOURCC( 'A', 'T', 'I', '1' ) )
			return true;
		if ( fmt == (D3DFORMAT)MAKEFOURCC( 'A', 'T', 'I', '2' ) )
			return true;
		return false;
	}
}

static void ExpandToBGRA8( D3DFORMAT fmt, const uint8_t *src, uint32_t srcPitch, uint8_t *dst, uint32_t dstPitch, uint32_t w, uint32_t h )
{
	for ( uint32_t y = 0; y < h; ++y )
	{
		const uint8_t *sr = src + y * srcPitch;
		uint8_t *dr = dst + y * dstPitch;
		switch ( fmt )
		{
		case D3DFMT_R8G8B8:
			for ( uint32_t x = 0; x < w; ++x )
			{
				dr[x * 4 + 0] = sr[x * 3 + 0];
				dr[x * 4 + 1] = sr[x * 3 + 1];
				dr[x * 4 + 2] = sr[x * 3 + 2];
				dr[x * 4 + 3] = 0xFF;
			}
			break;
		case D3DFMT_R5G6B5:
			for ( uint32_t x = 0; x < w; ++x )
			{
				uint16_t p = ( (const uint16_t *)sr )[x];
				uint8_t r = ( p >> 11 ) & 0x1F;
				uint8_t g = ( p >> 5 ) & 0x3F;
				uint8_t b = p & 0x1F;
				dr[x * 4 + 0] = ( b << 3 ) | ( b >> 2 );
				dr[x * 4 + 1] = ( g << 2 ) | ( g >> 4 );
				dr[x * 4 + 2] = ( r << 3 ) | ( r >> 2 );
				dr[x * 4 + 3] = 0xFF;
			}
			break;
		case D3DFMT_X1R5G5B5:
		case D3DFMT_A1R5G5B5:
			for ( uint32_t x = 0; x < w; ++x )
			{
				uint16_t p = ( (const uint16_t *)sr )[x];
				uint8_t a = ( fmt == D3DFMT_A1R5G5B5 ) ? ( ( p & 0x8000 ) ? 0xFF : 0x00 ) : 0xFF;
				uint8_t r = ( p >> 10 ) & 0x1F;
				uint8_t g = ( p >> 5 ) & 0x1F;
				uint8_t b = p & 0x1F;
				dr[x * 4 + 0] = ( b << 3 ) | ( b >> 2 );
				dr[x * 4 + 1] = ( g << 3 ) | ( g >> 2 );
				dr[x * 4 + 2] = ( r << 3 ) | ( r >> 2 );
				dr[x * 4 + 3] = a;
			}
			break;
		case D3DFMT_A4R4G4B4:
			for ( uint32_t x = 0; x < w; ++x )
			{
				uint16_t p = ( (const uint16_t *)sr )[x];
				uint8_t a = ( p >> 12 ) & 0xF;
				uint8_t r = ( p >> 8 ) & 0xF;
				uint8_t g = ( p >> 4 ) & 0xF;
				uint8_t b = p & 0xF;
				dr[x * 4 + 0] = b | ( b << 4 );
				dr[x * 4 + 1] = g | ( g << 4 );
				dr[x * 4 + 2] = r | ( r << 4 );
				dr[x * 4 + 3] = a | ( a << 4 );
			}
			break;
		case D3DFMT_L8:
			for ( uint32_t x = 0; x < w; ++x )
			{
				uint8_t l = sr[x];
				dr[x * 4 + 0] = l;
				dr[x * 4 + 1] = l;
				dr[x * 4 + 2] = l;
				dr[x * 4 + 3] = 0xFF;
			}
			break;
		case D3DFMT_A8L8:
			for ( uint32_t x = 0; x < w; ++x )
			{
				uint8_t l = sr[x * 2 + 0];
				uint8_t a = sr[x * 2 + 1];
				dr[x * 4 + 0] = l;
				dr[x * 4 + 1] = l;
				dr[x * 4 + 2] = l;
				dr[x * 4 + 3] = a;
			}
			break;
		default:
			break;
		}
	}
}

// -----------------------------------------------------------------------------
// Backing Pure-C++ Wrapper Objects
// -----------------------------------------------------------------------------

struct MetalTexImpl
{
	togl_metal::BackendTexture *backendTex = nullptr;
	int refCount = 1;
	D3DFORMAT d3dFormat = D3DFMT_UNKNOWN;
	MetalFormatInfo fmtInfo = {};
	uint32_t width = 1;
	uint32_t height = 1;
	uint32_t depth = 1;
	uint32_t levels = 1;
	DWORD usage = 0;
	bool isCube = false;
	bool isVolume = false;
	bool isRT = false;
	bool isDS = false;
	std::string label;

	struct LockedSlice
	{
		bool active = false;
		bool readOnly = false;
		std::vector<uint8_t> staging;
		std::vector<uint8_t> backing;
		uint32_t backingPitch = 0;
		bool backingValid = false;
		bool useBacking = false;
		uint32_t rowPitch = 0;
		uint32_t slicePitch = 0;
		RECT rect = {};
		D3DBOX box = {};
	};
	std::vector<LockedSlice> locks; // [face * levels + mip]

	void Retain() { ++refCount; }
	void Release()
	{
		if ( --refCount <= 0 )
		{
			if ( backendTex )
			{
				togl_metal::DestroyBackendTexture( backendTex );
				backendTex = nullptr;
			}
			delete this;
		}
	}
};

struct MetalBufferImpl
{
	togl_metal::BackendBuffer *backendBuf = nullptr;
	bool isDynamic = false;
	bool isIndex = false;
	uint32_t size = 0;
	uint32_t lockOffset = 0;
	uint32_t lockSize = 0;
	bool isLocked = false;

	~MetalBufferImpl()
	{
		if ( backendBuf )
		{
			togl_metal::DestroyBackendBuffer( backendBuf );
			backendBuf = nullptr;
		}
	}
};

enum ShaderJobState : int
{
	SHADER_JOB_PENDING = 0,
	SHADER_JOB_COMPILING = 1,
	SHADER_JOB_DONE = 2
};

struct MetalShaderJob
{
	togl_metal::BackendDevice *backend = nullptr;
	DX9ShaderMetadata meta;
	std::string mslSource;
	std::string name;
	bool isVertex = false;
	std::atomic<bool> cancelled{ false };
	std::atomic<int> state{ SHADER_JOB_PENDING };
	std::mutex mtx;
	std::condition_variable cv;
	togl_metal::BackendShader *compiledShader = nullptr;
	std::string compileError;

	~MetalShaderJob()
	{
		if ( compiledShader )
		{
			togl_metal::DestroyBackendShader( compiledShader );
			compiledShader = nullptr;
		}
	}
};

static void ExecuteShaderJob( const std::shared_ptr<MetalShaderJob> &job, bool waitIfInFlight )
{
	if ( !job || !job->backend )
		return;

	int expected = SHADER_JOB_PENDING;
	if ( job->state.compare_exchange_strong( expected, SHADER_JOB_COMPILING, std::memory_order_acq_rel ) )
	{
		if ( !waitIfInFlight && job->cancelled.load( std::memory_order_acquire ) )
		{
			std::lock_guard<std::mutex> lk( job->mtx );
			std::string().swap( job->mslSource );
			job->state.store( SHADER_JOB_DONE, std::memory_order_release );
			job->cv.notify_all();
			return;
		}

		char compileErr[512] = {};
		const char *entry = job->isVertex ? "vs_main" : "ps_main";
		togl_metal::BackendShader *bs = togl_metal::CreateBackendShader(
			job->backend, job->meta, job->mslSource.c_str(), entry, compileErr, sizeof( compileErr ) );

		{
			std::lock_guard<std::mutex> lk( job->mtx );
			job->compiledShader = bs;
			if ( !bs && compileErr[0] )
				job->compileError = compileErr;
			std::string().swap( job->mslSource );
			job->state.store( SHADER_JOB_DONE, std::memory_order_release );
		}
		job->cv.notify_all();
		return;
	}

	if ( waitIfInFlight && job->state.load( std::memory_order_acquire ) != SHADER_JOB_DONE )
	{
		std::unique_lock<std::mutex> lk( job->mtx );
		job->cv.wait( lk, [&]() {
			return job->state.load( std::memory_order_acquire ) == SHADER_JOB_DONE;
		} );
	}
}

struct MetalShaderCompilePool
{
	std::mutex mtx;
	std::condition_variable cv;
	std::deque<std::shared_ptr<MetalShaderJob>> queue;
	bool stop = false;
	std::vector<std::thread> workers;

	void Start()
	{
		if ( !workers.empty() )
			return;
		stop = false;
		unsigned hw = std::thread::hardware_concurrency();
		unsigned n = std::max( 2u, std::min( 4u, hw > 2 ? ( hw / 2 ) : 2u ) );
		workers.reserve( n );
		for ( unsigned i = 0; i < n; ++i )
		{
			workers.emplace_back( [this]() {
				pthread_set_qos_class_self_np( QOS_CLASS_UTILITY, 0 );
				for ( ;; )
				{
					std::shared_ptr<MetalShaderJob> job;
					{
						std::unique_lock<std::mutex> lk( mtx );
						cv.wait( lk, [this]() { return stop || !queue.empty(); } );
						if ( stop )
							return;
						job = std::move( queue.front() );
						queue.pop_front();
					}
					if ( job && !job->cancelled.load( std::memory_order_acquire ) )
					{
						@autoreleasepool
						{
							ExecuteShaderJob( job, false );
						}
					}
				}
			} );
		}
	}

	void Enqueue( const std::shared_ptr<MetalShaderJob> &job )
	{
		if ( !job )
			return;
		{
			std::lock_guard<std::mutex> lk( mtx );
			if ( stop )
				return;
			queue.push_back( job );
		}
		cv.notify_one();
	}

	void Stop()
	{
		{
			std::lock_guard<std::mutex> lk( mtx );
			stop = true;
			queue.clear();
		}
		cv.notify_all();
		for ( std::thread &t : workers )
		{
			if ( t.joinable() )
				t.join();
		}
		workers.clear();
	}
};

struct MetalShaderImpl
{
	togl_metal::BackendShader *backendShader = nullptr; // non-owning fast cache (owned by job)
	std::shared_ptr<MetalShaderJob> job;
	DX9ShaderMetadata meta;
	std::string name;
	std::string debugLabel;
	bool isVertex = false;
	bool compileAttempted = false;

	~MetalShaderImpl()
	{
		if ( job )
		{
			job->cancelled.store( true, std::memory_order_release );
			job.reset();
		}
		backendShader = nullptr;
	}
};

struct MetalQueryImpl
{
	togl_metal::BackendQuery *backendQuery = nullptr;
	D3DQUERYTYPE type = D3DQUERYTYPE_OCCLUSION;
};

struct MetalDeviceImpl
{
	togl_metal::BackendDevice *backend = nullptr;
	void *sdlWindow = nullptr;

	MetalTexImpl *defaultColorTex = nullptr;
	MetalTexImpl *defaultDepthTex = nullptr;
	IDirect3DSurface9 *defaultColorSurf = nullptr;
	IDirect3DSurface9 *defaultDepthSurf = nullptr;

	IDirect3DSurface9 *renderTargets[4] = { nullptr, nullptr, nullptr, nullptr };
	IDirect3DSurface9 *depthStencil = nullptr;
	D3DVIEWPORT9 viewport = { 0, 0, 1280, 720, 0.0f, 1.0f };
	RECT scissorRect = { 0, 0, 1280, 720 };
	bool scissorEnabled = false;

	IDirect3DVertexDeclaration9 *vertDecl = nullptr;
	D3DStreamDesc streams[D3D_MAX_STREAMS] = {};
	IDirect3DIndexBuffer9 *indexBuf = nullptr;
	IDirect3DVertexShader9 *vs = nullptr;
	IDirect3DPixelShader9 *ps = nullptr;
	static constexpr int kMaxVertexSamplers = 4;
	IDirect3DBaseTexture9 *textures[GLM_SAMPLER_COUNT] = {};
	IDirect3DBaseTexture9 *vertexTextures[kMaxVertexSamplers] = {};

	DWORD rs[256] = {};
	togl_metal::SamplerBindingDesc samplers[GLM_SAMPLER_COUNT] = {};
	togl_metal::SamplerBindingDesc vertexSamplers[kMaxVertexSamplers] = {};

	togl_metal::BackendVSUniforms vsUniforms = {};
	togl_metal::BackendPSUniforms psUniforms = {};

	struct LinkedPairRecord
	{
		std::string vsName;
		std::string psName;
		int vsStatic = 0;
		int vsDynamic = 0;
		int psStatic = 0;
		int psDynamic = 0;
	};
	std::vector<LinkedPairRecord> linkedPairs;

	uint32_t maxUsedVSConstantsHint = 256;
	DWORD ownerThreadId = 0;

	alignas(16) uint8_t glmContextStorage[sizeof(GLMContext)];
	GLMContext *dummyCtx = nullptr;
	MetalShaderCompilePool shaderPool;

	~MetalDeviceImpl()
	{
		shaderPool.Stop();
		if ( backend )
		{
			togl_metal::DestroyBackendDevice( backend );
			backend = nullptr;
		}
	}
};

struct MetalTextureWrapper : public IDirect3DTexture9 { MetalTexImpl *impl = nullptr; };
struct MetalCubeTextureWrapper : public IDirect3DCubeTexture9 { MetalTexImpl *impl = nullptr; };
struct MetalVolumeTextureWrapper : public IDirect3DVolumeTexture9 { MetalTexImpl *impl = nullptr; };
struct MetalSurfaceWrapper : public IDirect3DSurface9 { MetalTexImpl *impl = nullptr; };
struct MetalVertDeclWrapper : public IDirect3DVertexDeclaration9 { uint64_t declHash = 0; };
struct MetalVBWrapper : public IDirect3DVertexBuffer9 { MetalBufferImpl *impl = nullptr; };
struct MetalIBWrapper : public IDirect3DIndexBuffer9 { MetalBufferImpl *impl = nullptr; };
struct MetalVSWrapper : public IDirect3DVertexShader9 { MetalShaderImpl *impl = nullptr; };
struct MetalPSWrapper : public IDirect3DPixelShader9 { MetalShaderImpl *impl = nullptr; };
struct MetalQueryWrapper : public IDirect3DQuery9 { MetalQueryImpl *impl = nullptr; };
struct MetalDeviceWrapper : public IDirect3DDevice9 { MetalDeviceImpl *impl = nullptr; };
struct MetalD3D9Wrapper : public IDirect3D9
{
	bool hasMetal = false;
};

static inline MetalTexImpl *GetTexImpl( IDirect3DBaseTexture9 *t )
{
	if ( !t ) return nullptr;
	switch ( t->m_restype )
	{
	case D3DRTYPE_TEXTURE:       return static_cast<MetalTextureWrapper *>( t )->impl;
	case D3DRTYPE_CUBETEXTURE:   return static_cast<MetalCubeTextureWrapper *>( t )->impl;
	case D3DRTYPE_VOLUMETEXTURE: return static_cast<MetalVolumeTextureWrapper *>( t )->impl;
	default: return nullptr;
	}
}

static inline MetalTexImpl *GetSurfImpl( IDirect3DSurface9 *s )
{
	return s ? static_cast<MetalSurfaceWrapper *>( s )->impl : nullptr;
}

static inline MetalDeviceImpl *GetDevImpl( IDirect3DDevice9 *d )
{
	return d ? static_cast<MetalDeviceWrapper *>( d )->impl : nullptr;
}

static void SyncBackendRenderTargets( MetalDeviceImpl *impl )
{
	if ( !impl || !impl->backend ) return;
	togl_metal::BackendTexture *rts[4] = { nullptr, nullptr, nullptr, nullptr };
	uint32_t faces[4] = { 0, 0, 0, 0 };
	uint32_t mips[4] = { 0, 0, 0, 0 };
	for ( int i = 0; i < 4; ++i )
	{
		if ( impl->renderTargets[i] )
		{
			MetalSurfaceWrapper *sw = static_cast<MetalSurfaceWrapper *>( impl->renderTargets[i] );
			if ( sw->impl )
			{
				rts[i] = sw->impl->backendTex;
				faces[i] = (uint32_t)sw->m_face;
				mips[i] = (uint32_t)sw->m_mip;
			}
		}
	}
	MetalTexImpl *dsImpl = GetSurfImpl( impl->depthStencil );
	togl_metal::SetBackendRenderTargets( impl->backend, rts, faces, mips, dsImpl ? dsImpl->backendTex : nullptr );
}

static void SyncBackendScissor( MetalDeviceImpl *impl )
{
	if ( !impl || !impl->backend ) return;
	togl_metal::SetBackendScissor(
		impl->backend,
		impl->scissorEnabled,
		impl->scissorRect.left,
		impl->scissorRect.top,
		impl->scissorRect.right,
		impl->scissorRect.bottom );
}

static bool EnsureBackendShaderCompiled( MetalDeviceImpl *impl, MetalShaderImpl *sImpl )
{
	if ( !impl || !impl->backend || !sImpl )
		return false;
	if ( sImpl->backendShader )
		return true;
	if ( sImpl->compileAttempted )
		return false;
	sImpl->compileAttempted = true;
	if ( !sImpl->job )
		return false;
	ExecuteShaderJob( sImpl->job, true );
	sImpl->backendShader = sImpl->job->compiledShader;
	if ( !sImpl->backendShader )
	{
		Warning( "Metal %s compile failed (%s): %s\n",
			sImpl->isVertex ? "VS" : "PS",
			sImpl->name.empty() ? "?" : sImpl->name.c_str(),
			sImpl->job->compileError.empty() ? "unknown" : sImpl->job->compileError.c_str() );
		return false;
	}
	return true;
}

static bool BuildDrawState(
	MetalDeviceImpl *impl,
	togl_metal::PipelineStateDesc &psoDesc,
	std::vector<togl_metal::VertexAttribBinding> &attribs,
	uint32_t streamStrides[4] )
{
	if ( !impl || !impl->backend || !impl->vs || !impl->ps )
		return false;

	MetalShaderImpl *vsi = static_cast<MetalVSWrapper *>( impl->vs )->impl;
	MetalShaderImpl *psi = static_cast<MetalPSWrapper *>( impl->ps )->impl;
	if ( !vsi || !psi )
		return false;
	if ( !EnsureBackendShaderCompiled( impl, vsi ) || !EnsureBackendShaderCompiled( impl, psi ) )
		return false;

	memset( &psoDesc, 0, sizeof( psoDesc ) );
	psoDesc.vs = vsi->backendShader;
	psoDesc.ps = psi->backendShader;

	attribs.clear();
	for ( int s = 0; s < 4; ++s )
		streamStrides[s] = impl->streams[s].m_stride;

	if ( impl->vertDecl )
	{
		MetalVertDeclWrapper *dw = static_cast<MetalVertDeclWrapper *>( impl->vertDecl );
		psoDesc.declHash = dw->declHash;

		for ( uint32_t a = 0; a < 16; ++a )
		{
			if ( !( vsi->meta.vtxAttribMask & ( 1u << a ) ) )
				continue;
			uint8_t key = vsi->meta.vtxAttribMap[a];
			uint8_t idx = dw->m_VertexAttribDescToStreamIndex[key];
			if ( idx < dw->m_elemCount )
			{
				const D3DVERTEXELEMENT9 &ve = dw->m_elements[idx].m_dxdecl;
				if ( ve.Stream < 4 )
				{
					togl_metal::VertexAttribBinding ab;
					ab.attrIndex = (uint8_t)a;
					ab.stream = (uint8_t)ve.Stream;
					ab.offset = (uint16_t)ve.Offset;
					ab.declType = (uint8_t)ve.Type;
					attribs.push_back( ab );
				}
			}
		}
	}

	psoDesc.attribs = attribs.empty() ? nullptr : attribs.data();
	psoDesc.attribCount = (uint32_t)attribs.size();
	psoDesc.streamStrides = streamStrides;
	psoDesc.streamCount = 4;

	for ( int i = 0; i < 4; ++i )
	{
		if ( impl->renderTargets[i] )
		{
			MetalSurfaceWrapper *sw = static_cast<MetalSurfaceWrapper *>( impl->renderTargets[i] );
			psoDesc.rt[i] = sw->impl ? sw->impl->backendTex : nullptr;
			psoDesc.rtFace[i] = (uint32_t)sw->m_face;
			psoDesc.rtMip[i] = (uint32_t)sw->m_mip;
		}
	}
	MetalTexImpl *dsImpl = GetSurfImpl( impl->depthStencil );
	psoDesc.ds = dsImpl ? dsImpl->backendTex : nullptr;

	psoDesc.colorWriteMask[0] = impl->rs[D3DRS_COLORWRITEENABLE];
	psoDesc.colorWriteMask[1] = impl->rs[D3DRS_COLORWRITEENABLE1];
	psoDesc.colorWriteMask[2] = impl->rs[D3DRS_COLORWRITEENABLE2];
	psoDesc.colorWriteMask[3] = impl->rs[D3DRS_COLORWRITEENABLE3];

	psoDesc.blendEnable = ( impl->rs[D3DRS_ALPHABLENDENABLE] != 0 );
	psoDesc.srcBlend = impl->rs[D3DRS_SRCBLEND];
	psoDesc.dstBlend = impl->rs[D3DRS_DESTBLEND];
	psoDesc.blendOp = impl->rs[D3DRS_BLENDOP];
	psoDesc.separateAlphaBlend = ( impl->rs[D3DRS_SEPARATEALPHABLENDENABLE] != 0 );
	psoDesc.srcBlendAlpha = impl->rs[D3DRS_SRCBLENDALPHA];
	psoDesc.dstBlendAlpha = impl->rs[D3DRS_DESTBLENDALPHA];
	psoDesc.blendOpAlpha = impl->rs[D3DRS_BLENDOPALPHA];
	psoDesc.alphaToCoverage = ( impl->rs[D3DRS_ADAPTIVETESS_Y] != 0 )
		&& ( impl->rs[D3DRS_ALPHATESTENABLE] != 0 )
		&& ( impl->rs[D3DRS_ALPHABLENDENABLE] == 0 );
	psoDesc.srgbWriteEnable = ( impl->rs[D3DRS_SRGBWRITEENABLE] != 0 );

	psoDesc.zEnable = ( impl->rs[D3DRS_ZENABLE] != D3DZB_FALSE );
	psoDesc.zWriteEnable = ( impl->rs[D3DRS_ZWRITEENABLE] != 0 );
	psoDesc.zFunc = impl->rs[D3DRS_ZFUNC];

	psoDesc.stencilEnable = ( impl->rs[D3DRS_STENCILENABLE] != 0 );
	psoDesc.stencilFunc = impl->rs[D3DRS_STENCILFUNC];
	psoDesc.stencilFail = impl->rs[D3DRS_STENCILFAIL];
	psoDesc.stencilZFail = impl->rs[D3DRS_STENCILZFAIL];
	psoDesc.stencilPass = impl->rs[D3DRS_STENCILPASS];
	psoDesc.stencilRef = impl->rs[D3DRS_STENCILREF];
	psoDesc.stencilReadMask = impl->rs[D3DRS_STENCILMASK];
	psoDesc.stencilWriteMask = impl->rs[D3DRS_STENCILWRITEMASK];
	psoDesc.twoSidedStencil = ( impl->rs[D3DRS_TWOSIDEDSTENCILMODE] != 0 );
	psoDesc.ccwStencilFunc = impl->rs[D3DRS_CCW_STENCILFUNC];
	psoDesc.ccwStencilFail = impl->rs[D3DRS_CCW_STENCILFAIL];
	psoDesc.ccwStencilZFail = impl->rs[D3DRS_CCW_STENCILZFAIL];
	psoDesc.ccwStencilPass = impl->rs[D3DRS_CCW_STENCILPASS];

	psoDesc.cullMode = impl->rs[D3DRS_CULLMODE];
	psoDesc.fillMode = impl->rs[D3DRS_FILLMODE];
	memcpy( &psoDesc.depthBias, &impl->rs[D3DRS_DEPTHBIAS], sizeof( float ) );
	memcpy( &psoDesc.slopeScaledDepthBias, &impl->rs[D3DRS_SLOPESCALEDEPTHBIAS], sizeof( float ) );
	return true;
}

} // anonymous namespace

// -----------------------------------------------------------------------------
// Resource Method Implementations
// -----------------------------------------------------------------------------

DWORD IDirect3DResource9::SetPriority( DWORD PriorityNew )
{
	(void)PriorityNew;
	return 0;
}

IDirect3DBaseTexture9::~IDirect3DBaseTexture9() {}

D3DRESOURCETYPE TOGLMETHODCALLTYPE IDirect3DBaseTexture9::GetType() { return m_restype; }

DWORD TOGLMETHODCALLTYPE IDirect3DBaseTexture9::GetLevelCount()
{
	MetalTexImpl *impl = GetTexImpl( this );
	return impl ? impl->levels : 1;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DBaseTexture9::GetLevelDesc( UINT Level, D3DSURFACE_DESC *pDesc )
{
	if ( !pDesc ) return D3DERR_INVALIDCALL;
	MetalTexImpl *impl = GetTexImpl( this );
	if ( !impl || Level >= impl->levels ) return D3DERR_INVALIDCALL;
	*pDesc = m_descZero;
	pDesc->Width = std::max( 1u, impl->width >> Level );
	pDesc->Height = std::max( 1u, impl->height >> Level );
	return S_OK;
}

IDirect3DTexture9::~IDirect3DTexture9()
{
	if ( m_surfZero )
	{
		m_surfZero->Release();
		m_surfZero = nullptr;
	}
	MetalTextureWrapper *w = static_cast<MetalTextureWrapper *>( this );
	if ( w->impl )
	{
		w->impl->Release();
		w->impl = nullptr;
	}
}

static HRESULT LockMetalSurfaceSlice( MetalDeviceImpl *dev, MetalTexImpl *impl, int face, int mip, D3DLOCKED_RECT *pLockedRect, CONST RECT *pRect, DWORD Flags )
{
	if ( !impl || !pLockedRect ) return D3DERR_INVALIDCALL;
	if ( (uint32_t)mip >= impl->levels ) return D3DERR_INVALIDCALL;
	int sliceIdx = face * (int)impl->levels + mip;
	if ( sliceIdx < 0 || sliceIdx >= (int)impl->locks.size() ) return D3DERR_INVALIDCALL;

	uint32_t mw = std::max( 1u, impl->width >> mip );
	uint32_t mh = std::max( 1u, impl->height >> mip );

	RECT rect = { 0, 0, (int)mw, (int)mh };
	if ( pRect )
		rect = *pRect;
	uint32_t rw = (uint32_t)std::max( 1, rect.right - rect.left );
	uint32_t rh = (uint32_t)std::max( 1, rect.bottom - rect.top );

	uint32_t bs = impl->fmtInfo.blockSize;
	uint32_t blocksW = ( rw + bs - 1 ) / bs;
	uint32_t blocksH = ( rh + bs - 1 ) / bs;
	uint32_t pitch = blocksW * impl->fmtInfo.bytesPerUnit;

	auto &ls = impl->locks[sliceIdx];
	ls.active = true;
	ls.readOnly = ( Flags & D3DLOCK_READONLY ) != 0;
	ls.rect = rect;

	if ( !impl->isRT && !impl->isDS && !impl->isVolume )
	{
		uint32_t fullBlocksW = ( mw + bs - 1 ) / bs;
		uint32_t fullBlocksH = ( mh + bs - 1 ) / bs;
		uint32_t fullPitch = fullBlocksW * impl->fmtInfo.bytesPerUnit;
		uint32_t fullSize = fullPitch * fullBlocksH;
		if ( !ls.backingValid || ls.backing.size() != fullSize )
		{
			ls.backing.assign( fullSize, 0 );
			ls.backingPitch = fullPitch;
			ls.backingValid = true;
		}
		ls.useBacking = true;
		ls.rowPitch = fullPitch;
		ls.slicePitch = fullSize;

		uint32_t rx = (uint32_t)std::max( 0, rect.left );
		uint32_t ry = (uint32_t)std::max( 0, rect.top );
		pLockedRect->Pitch = (INT)fullPitch;
		pLockedRect->pBits = ls.backing.data() + ( ry / bs ) * fullPitch + ( rx / bs ) * impl->fmtInfo.bytesPerUnit;
		return S_OK;
	}

	ls.useBacking = false;
	ls.rowPitch = pitch;
	ls.slicePitch = pitch * blocksH;
	ls.staging.resize( ls.slicePitch );

	bool shouldReadback = ls.readOnly || ( impl->isRT && !( Flags & ( D3DLOCK_DISCARD | D3DLOCK_NOOVERWRITE ) ) );
	if ( shouldReadback && dev && dev->backend && impl->backendTex && !impl->fmtInfo.needsStagingExpand )
	{
		togl_metal::ReadbackBackendTexture(
			dev->backend,
			impl->backendTex,
			(uint32_t)face,
			(uint32_t)mip,
			(uint32_t)std::max( 0, rect.left ),
			(uint32_t)std::max( 0, rect.top ),
			rw,
			rh,
			ls.staging.data(),
			pitch );
	}

	pLockedRect->Pitch = (INT)pitch;
	pLockedRect->pBits = ls.staging.data();
	return S_OK;
}

static HRESULT UnlockMetalSurfaceSlice( MetalTexImpl *impl, int face, int mip )
{
	if ( !impl || (uint32_t)mip >= impl->levels ) return D3DERR_INVALIDCALL;
	int sliceIdx = face * (int)impl->levels + mip;
	if ( sliceIdx < 0 || sliceIdx >= (int)impl->locks.size() ) return D3DERR_INVALIDCALL;

	auto &ls = impl->locks[sliceIdx];
	if ( !ls.active ) return S_OK;
	ls.active = false;

	if ( ls.useBacking )
	{
		if ( !ls.readOnly && impl->backendTex && ls.backingValid )
		{
			uint32_t rw = (uint32_t)std::max( 1, ls.rect.right - ls.rect.left );
			uint32_t rh = (uint32_t)std::max( 1, ls.rect.bottom - ls.rect.top );
			uint32_t rx = (uint32_t)std::max( 0, ls.rect.left );
			uint32_t ry = (uint32_t)std::max( 0, ls.rect.top );
			uint32_t bs = impl->fmtInfo.blockSize;
			uint32_t bpu = impl->fmtInfo.bytesPerUnit;
			uint32_t blocksW = ( rw + bs - 1 ) / bs;
			uint32_t blocksH = ( rh + bs - 1 ) / bs;
			uint32_t tightPitch = blocksW * bpu;

			const uint8_t *srcPtr = nullptr;
			uint32_t srcPitch = tightPitch;
			std::vector<uint8_t> sub;
			if ( rx == 0 && ry == 0 && tightPitch == ls.backingPitch && blocksH * ls.backingPitch <= ls.backing.size() )
			{
				srcPtr = ls.backing.data();
				srcPitch = ls.backingPitch;
			}
			else
			{
				sub.resize( tightPitch * blocksH );
				const uint8_t *base = ls.backing.data() + ( ry / bs ) * ls.backingPitch + ( rx / bs ) * bpu;
				for ( uint32_t r = 0; r < blocksH; ++r )
				{
					memcpy( sub.data() + r * tightPitch, base + r * ls.backingPitch, tightPitch );
				}
				srcPtr = sub.data();
				srcPitch = tightPitch;
			}

			if ( impl->fmtInfo.needsStagingExpand )
			{
				std::vector<uint8_t> expanded( rw * rh * 4 );
				ExpandToBGRA8( impl->d3dFormat, srcPtr, srcPitch, expanded.data(), rw * 4, rw, rh );
				togl_metal::UploadBackendTexture( impl->backendTex, (uint32_t)face, (uint32_t)mip, rx, ry, 0, rw, rh, 1, expanded.data(), rw * 4, rw * rh * 4 );
			}
			else
			{
				togl_metal::UploadBackendTexture( impl->backendTex, (uint32_t)face, (uint32_t)mip, rx, ry, 0, rw, rh, 1, srcPtr, srcPitch, srcPitch * blocksH );
			}
		}
		return S_OK;
	}

	if ( !ls.readOnly && impl->backendTex && !ls.staging.empty() )
	{
		uint32_t rw = (uint32_t)std::max( 1, ls.rect.right - ls.rect.left );
		uint32_t rh = (uint32_t)std::max( 1, ls.rect.bottom - ls.rect.top );
		uint32_t rx = (uint32_t)std::max( 0, ls.rect.left );
		uint32_t ry = (uint32_t)std::max( 0, ls.rect.top );

		if ( impl->fmtInfo.needsStagingExpand )
		{
			std::vector<uint8_t> expanded( rw * rh * 4 );
			ExpandToBGRA8( impl->d3dFormat, ls.staging.data(), ls.rowPitch, expanded.data(), rw * 4, rw, rh );
			togl_metal::UploadBackendTexture( impl->backendTex, (uint32_t)face, (uint32_t)mip, rx, ry, 0, rw, rh, 1, expanded.data(), rw * 4, rw * rh * 4 );
		}
		else
		{
			togl_metal::UploadBackendTexture( impl->backendTex, (uint32_t)face, (uint32_t)mip, rx, ry, 0, rw, rh, 1, ls.staging.data(), ls.rowPitch, ls.slicePitch );
		}
	}
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DTexture9::LockRect( UINT Level, D3DLOCKED_RECT *pLockedRect, CONST RECT *pRect, DWORD Flags )
{
	return LockMetalSurfaceSlice( GetDevImpl( m_device ), static_cast<MetalTextureWrapper *>( this )->impl, 0, (int)Level, pLockedRect, pRect, Flags );
}

HRESULT TOGLMETHODCALLTYPE IDirect3DTexture9::UnlockRect( UINT Level )
{
	return UnlockMetalSurfaceSlice( static_cast<MetalTextureWrapper *>( this )->impl, 0, (int)Level );
}

HRESULT TOGLMETHODCALLTYPE IDirect3DTexture9::GetSurfaceLevel( UINT Level, IDirect3DSurface9 **ppSurfaceLevel )
{
	if ( !ppSurfaceLevel ) return D3DERR_INVALIDCALL;
	MetalTexImpl *impl = static_cast<MetalTextureWrapper *>( this )->impl;
	if ( !impl || Level >= impl->levels ) return D3DERR_INVALIDCALL;
	if ( Level == 0 && m_surfZero )
	{
		m_surfZero->AddRef();
		*ppSurfaceLevel = m_surfZero;
		return S_OK;
	}
	impl->Retain();
	MetalSurfaceWrapper *surf = new MetalSurfaceWrapper();
	surf->m_device = m_device;
	surf->m_restype = D3DRTYPE_SURFACE;
	surf->m_tex = nullptr;
	surf->m_face = 0;
	surf->m_mip = (int)Level;
	surf->impl = impl;
	GetLevelDesc( Level, &surf->m_desc );
	*ppSurfaceLevel = surf;
	return S_OK;
}

IDirect3DCubeTexture9::~IDirect3DCubeTexture9()
{
	for ( int i = 0; i < 6; ++i )
	{
		if ( m_surfZero[i] )
		{
			m_surfZero[i]->Release();
			m_surfZero[i] = nullptr;
		}
	}
	MetalCubeTextureWrapper *w = static_cast<MetalCubeTextureWrapper *>( this );
	if ( w->impl )
	{
		w->impl->Release();
		w->impl = nullptr;
	}
}

HRESULT TOGLMETHODCALLTYPE IDirect3DCubeTexture9::GetCubeMapSurface( D3DCUBEMAP_FACES FaceType, UINT Level, IDirect3DSurface9 **ppCubeMapSurface )
{
	if ( !ppCubeMapSurface || (int)FaceType < 0 || (int)FaceType >= 6 ) return D3DERR_INVALIDCALL;
	MetalTexImpl *impl = static_cast<MetalCubeTextureWrapper *>( this )->impl;
	if ( !impl || Level >= impl->levels ) return D3DERR_INVALIDCALL;
	if ( Level == 0 && m_surfZero[FaceType] )
	{
		m_surfZero[FaceType]->AddRef();
		*ppCubeMapSurface = m_surfZero[FaceType];
		return S_OK;
	}
	impl->Retain();
	MetalSurfaceWrapper *surf = new MetalSurfaceWrapper();
	surf->m_device = m_device;
	surf->m_restype = D3DRTYPE_SURFACE;
	surf->m_tex = nullptr;
	surf->m_face = (int)FaceType;
	surf->m_mip = (int)Level;
	surf->impl = impl;
	GetLevelDesc( Level, &surf->m_desc );
	*ppCubeMapSurface = surf;
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DCubeTexture9::GetLevelDesc( UINT Level, D3DSURFACE_DESC *pDesc )
{
	return IDirect3DBaseTexture9::GetLevelDesc( Level, pDesc );
}

IDirect3DVolumeTexture9::~IDirect3DVolumeTexture9()
{
	if ( m_surfZero )
	{
		m_surfZero->Release();
		m_surfZero = nullptr;
	}
	MetalVolumeTextureWrapper *w = static_cast<MetalVolumeTextureWrapper *>( this );
	if ( w->impl )
	{
		w->impl->Release();
		w->impl = nullptr;
	}
}

HRESULT TOGLMETHODCALLTYPE IDirect3DVolumeTexture9::LockBox( UINT Level, D3DLOCKED_BOX *pLockedVolume, CONST D3DBOX *pBox, DWORD Flags )
{
	if ( !pLockedVolume ) return D3DERR_INVALIDCALL;
	MetalTexImpl *impl = static_cast<MetalVolumeTextureWrapper *>( this )->impl;
	if ( !impl || Level >= impl->levels ) return D3DERR_INVALIDCALL;

	uint32_t mw = std::max( 1u, impl->width >> Level );
	uint32_t mh = std::max( 1u, impl->height >> Level );
	uint32_t md = std::max( 1u, impl->depth >> Level );
	D3DBOX box = { 0, 0, mw, mh, 0, md };
	if ( pBox ) box = *pBox;

	uint32_t bw = std::max( 1u, box.Right - box.Left );
	uint32_t bh = std::max( 1u, box.Bottom - box.Top );
	uint32_t bd = std::max( 1u, box.Back - box.Front );

	uint32_t bs = impl->fmtInfo.blockSize;
	uint32_t rowPitch = ( ( bw + bs - 1 ) / bs ) * impl->fmtInfo.bytesPerUnit;
	uint32_t slicePitch = rowPitch * ( ( bh + bs - 1 ) / bs );

	auto &ls = impl->locks[Level];
	ls.active = true;
	ls.readOnly = ( Flags & D3DLOCK_READONLY ) != 0;
	ls.rowPitch = rowPitch;
	ls.slicePitch = slicePitch;
	ls.box = box;
	ls.staging.resize( slicePitch * bd );

	pLockedVolume->RowPitch = (INT)rowPitch;
	pLockedVolume->SlicePitch = (INT)slicePitch;
	pLockedVolume->pBits = ls.staging.data();
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DVolumeTexture9::UnlockBox( UINT Level )
{
	MetalTexImpl *impl = static_cast<MetalVolumeTextureWrapper *>( this )->impl;
	if ( !impl || Level >= impl->levels ) return D3DERR_INVALIDCALL;
	auto &ls = impl->locks[Level];
	if ( !ls.active ) return S_OK;
	ls.active = false;

	if ( !ls.readOnly && impl->backendTex && !ls.staging.empty() )
	{
		uint32_t bw = std::max( 1u, ls.box.Right - ls.box.Left );
		uint32_t bh = std::max( 1u, ls.box.Bottom - ls.box.Top );
		uint32_t bd = std::max( 1u, ls.box.Back - ls.box.Front );
		if ( impl->fmtInfo.needsStagingExpand )
		{
			std::vector<uint8_t> expanded( bw * bh * bd * 4 );
			for ( uint32_t z = 0; z < bd; ++z )
			{
				ExpandToBGRA8( impl->d3dFormat, ls.staging.data() + z * ls.slicePitch, ls.rowPitch,
					expanded.data() + z * ( bw * bh * 4 ), bw * 4, bw, bh );
			}
			togl_metal::UploadBackendTexture( impl->backendTex, 0, Level, ls.box.Left, ls.box.Top, ls.box.Front, bw, bh, bd, expanded.data(), bw * 4, bw * bh * 4 );
		}
		else
		{
			togl_metal::UploadBackendTexture( impl->backendTex, 0, Level, ls.box.Left, ls.box.Top, ls.box.Front, bw, bh, bd, ls.staging.data(), ls.rowPitch, ls.slicePitch );
		}
	}
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DVolumeTexture9::GetLevelDesc( UINT level, D3DVOLUME_DESC *pDesc )
{
	if ( !pDesc ) return D3DERR_INVALIDCALL;
	MetalTexImpl *impl = static_cast<MetalVolumeTextureWrapper *>( this )->impl;
	if ( !impl || level >= impl->levels ) return D3DERR_INVALIDCALL;
	*pDesc = m_volDescZero;
	pDesc->Width = std::max( 1u, impl->width >> level );
	pDesc->Height = std::max( 1u, impl->height >> level );
	pDesc->Depth = std::max( 1u, impl->depth >> level );
	return S_OK;
}

IDirect3DSurface9::~IDirect3DSurface9()
{
	MetalSurfaceWrapper *w = static_cast<MetalSurfaceWrapper *>( this );
	if ( w->impl )
	{
		w->impl->Release();
		w->impl = nullptr;
	}
}

HRESULT TOGLMETHODCALLTYPE IDirect3DSurface9::LockRect( D3DLOCKED_RECT *pLockedRect, CONST RECT *pRect, DWORD Flags )
{
	return LockMetalSurfaceSlice( GetDevImpl( m_device ), GetSurfImpl( this ), m_face, m_mip, pLockedRect, pRect, Flags );
}

HRESULT TOGLMETHODCALLTYPE IDirect3DSurface9::UnlockRect()
{
	return UnlockMetalSurfaceSlice( GetSurfImpl( this ), m_face, m_mip );
}

HRESULT TOGLMETHODCALLTYPE IDirect3DSurface9::GetDesc( D3DSURFACE_DESC *pDesc )
{
	if ( !pDesc ) return D3DERR_INVALIDCALL;
	*pDesc = m_desc;
	return S_OK;
}

IDirect3DVertexDeclaration9::~IDirect3DVertexDeclaration9() {}

IDirect3DVertexBuffer9::~IDirect3DVertexBuffer9()
{
	MetalVBWrapper *w = static_cast<MetalVBWrapper *>( this );
	delete w->impl;
	w->impl = nullptr;
}

HRESULT IDirect3DVertexBuffer9::Lock( UINT OffsetToLock, UINT SizeToLock, void **ppbData, DWORD Flags )
{
	if ( !ppbData ) return D3DERR_INVALIDCALL;
	MetalBufferImpl *impl = static_cast<MetalVBWrapper *>( this )->impl;
	if ( !impl || !impl->backendBuf ) return D3DERR_INVALIDCALL;
	if ( OffsetToLock > impl->size ) return D3DERR_INVALIDCALL;
	if ( SizeToLock == 0 ) SizeToLock = impl->size - OffsetToLock;
	if ( SizeToLock > impl->size - OffsetToLock ) return D3DERR_INVALIDCALL;

	void *ptr = togl_metal::LockBackendBuffer( impl->backendBuf, OffsetToLock, ( Flags & D3DLOCK_DISCARD ) != 0 );
	if ( !ptr ) return E_OUTOFMEMORY;
	impl->lockOffset = OffsetToLock;
	impl->lockSize = SizeToLock;
	impl->isLocked = true;
	*ppbData = ptr;
	return S_OK;
}

HRESULT IDirect3DVertexBuffer9::Unlock()
{
	MetalBufferImpl *impl = static_cast<MetalVBWrapper *>( this )->impl;
	if ( impl ) impl->isLocked = false;
	return S_OK;
}

void IDirect3DVertexBuffer9::UnlockActualSize( uint nActualSize, const void *pActualData )
{
	MetalBufferImpl *impl = static_cast<MetalVBWrapper *>( this )->impl;
	if ( !impl ) return;
	if ( pActualData && nActualSize > 0 && impl->backendBuf )
		togl_metal::CopyToBackendBuffer( impl->backendBuf, impl->lockOffset, pActualData, nActualSize );
	impl->isLocked = false;
}

IDirect3DIndexBuffer9::~IDirect3DIndexBuffer9()
{
	MetalIBWrapper *w = static_cast<MetalIBWrapper *>( this );
	delete w->impl;
	w->impl = nullptr;
}

HRESULT IDirect3DIndexBuffer9::Lock( UINT OffsetToLock, UINT SizeToLock, void **ppbData, DWORD Flags )
{
	if ( !ppbData ) return D3DERR_INVALIDCALL;
	MetalBufferImpl *impl = static_cast<MetalIBWrapper *>( this )->impl;
	if ( !impl || !impl->backendBuf ) return D3DERR_INVALIDCALL;
	if ( OffsetToLock > impl->size ) return D3DERR_INVALIDCALL;
	if ( SizeToLock == 0 ) SizeToLock = impl->size - OffsetToLock;
	if ( SizeToLock > impl->size - OffsetToLock ) return D3DERR_INVALIDCALL;

	void *ptr = togl_metal::LockBackendBuffer( impl->backendBuf, OffsetToLock, ( Flags & D3DLOCK_DISCARD ) != 0 );
	if ( !ptr ) return E_OUTOFMEMORY;
	impl->lockOffset = OffsetToLock;
	impl->lockSize = SizeToLock;
	impl->isLocked = true;
	*ppbData = ptr;
	return S_OK;
}

HRESULT IDirect3DIndexBuffer9::Unlock()
{
	MetalBufferImpl *impl = static_cast<MetalIBWrapper *>( this )->impl;
	if ( impl ) impl->isLocked = false;
	return S_OK;
}

void IDirect3DIndexBuffer9::UnlockActualSize( uint nActualSize, const void *pActualData )
{
	MetalBufferImpl *impl = static_cast<MetalIBWrapper *>( this )->impl;
	if ( !impl ) return;
	if ( pActualData && nActualSize > 0 && impl->backendBuf )
		togl_metal::CopyToBackendBuffer( impl->backendBuf, impl->lockOffset, pActualData, nActualSize );
	impl->isLocked = false;
}

HRESULT IDirect3DIndexBuffer9::GetDesc( D3DINDEXBUFFER_DESC *pDesc )
{
	if ( !pDesc ) return D3DERR_INVALIDCALL;
	*pDesc = m_idxDesc;
	return S_OK;
}

IDirect3DVertexShader9::~IDirect3DVertexShader9()
{
	MetalVSWrapper *w = static_cast<MetalVSWrapper *>( this );
	delete w->impl;
	w->impl = nullptr;
}

IDirect3DPixelShader9::~IDirect3DPixelShader9()
{
	MetalPSWrapper *w = static_cast<MetalPSWrapper *>( this );
	delete w->impl;
	w->impl = nullptr;
}

IDirect3DQuery9::~IDirect3DQuery9()
{
	MetalQueryWrapper *w = static_cast<MetalQueryWrapper *>( this );
	MetalDeviceImpl *dev = GetDevImpl( m_device );
	if ( w->impl )
	{
		if ( w->impl->backendQuery )
			togl_metal::DestroyBackendQuery( dev ? dev->backend : nullptr, w->impl->backendQuery );
		delete w->impl;
		w->impl = nullptr;
	}
}

HRESULT IDirect3DQuery9::Issue( DWORD dwIssueFlags )
{
	MetalDeviceImpl *dev = GetDevImpl( m_device );
	MetalQueryImpl *q = static_cast<MetalQueryWrapper *>( this )->impl;
	if ( !dev || !dev->backend || !q || !q->backendQuery ) return D3DERR_INVALIDCALL;

	togl_metal::IssueBackendQuery(
		dev->backend,
		q->backendQuery,
		( dwIssueFlags & D3DISSUE_BEGIN ) != 0,
		( dwIssueFlags & D3DISSUE_END ) != 0 );
	return S_OK;
}

HRESULT IDirect3DQuery9::GetData( void *pData, DWORD dwSize, DWORD dwGetDataFlags )
{
	MetalDeviceImpl *dev = GetDevImpl( m_device );
	MetalQueryImpl *q = static_cast<MetalQueryWrapper *>( this )->impl;
	if ( !dev || !dev->backend || !q || !q->backendQuery ) return D3DERR_INVALIDCALL;

	uint64_t val = 0;
	bool ready = togl_metal::GetBackendQueryData( dev->backend, q->backendQuery, ( dwGetDataFlags & D3DGETDATA_FLUSH ) != 0, &val );
	if ( !ready )
		return S_FALSE;

	if ( q->type == D3DQUERYTYPE_EVENT )
	{
		if ( pData && dwSize >= sizeof( BOOL ) )
			*(BOOL *)pData = TRUE;
	}
	else
	{
		if ( pData && dwSize >= sizeof( DWORD ) )
			*(DWORD *)pData = (DWORD)std::min<uint64_t>( val, 0xFFFFFFFFULL );
	}
	return S_OK;
}

// -----------------------------------------------------------------------------
// IDirect3D9 Implementation
// -----------------------------------------------------------------------------

IDirect3D9::~IDirect3D9() {}

UINT TOGLMETHODCALLTYPE IDirect3D9::GetAdapterCount() { return 1; }

HRESULT TOGLMETHODCALLTYPE IDirect3D9::GetDeviceCaps( UINT Adapter, D3DDEVTYPE DeviceType, D3DCAPS9 *pCaps )
{
	(void)Adapter; (void)DeviceType;
	if ( !pCaps ) return D3DERR_INVALIDCALL;
	memset( pCaps, 0, sizeof( *pCaps ) );
	pCaps->DeviceType = D3DDEVTYPE_HAL;
	pCaps->Caps = 0;
	pCaps->Caps2 = D3DCAPS2_DYNAMICTEXTURES | D3DCAPS2_CANCALIBRATEGAMMA;
	pCaps->DevCaps = D3DDEVCAPS_HWTRANSFORMANDLIGHT | D3DDEVCAPS_HWRASTERIZATION | D3DDEVCAPS_PUREDEVICE |
		D3DDEVCAPS_TEXTURESYSTEMMEMORY | D3DDEVCAPS_TEXTUREVIDEOMEMORY;
	pCaps->PrimitiveMiscCaps = D3DPMISCCAPS_MASKZ | D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW |
		D3DPMISCCAPS_CULLCCW | D3DPMISCCAPS_COLORWRITEENABLE | D3DPMISCCAPS_BLENDOP |
		D3DPMISCCAPS_MRTINDEPENDENTBITDEPTHS;
	pCaps->RasterCaps = D3DPRASTERCAPS_ZTEST | D3DPRASTERCAPS_SCISSORTEST | D3DPRASTERCAPS_DEPTHBIAS |
		D3DPRASTERCAPS_SLOPESCALEDEPTHBIAS | D3DPRASTERCAPS_FOGRANGE | D3DPRASTERCAPS_FOGTABLE | D3DPRASTERCAPS_FOGVERTEX;
	pCaps->TextureCaps = D3DPTEXTURECAPS_ALPHA | D3DPTEXTURECAPS_CUBEMAP | D3DPTEXTURECAPS_MIPCUBEMAP |
		D3DPTEXTURECAPS_PROJECTED | D3DPTEXTURECAPS_NONPOW2CONDITIONAL;
	pCaps->TextureFilterCaps = D3DPTFILTERCAPS_MINFANISOTROPIC | D3DPTFILTERCAPS_MAGFANISOTROPIC;
	pCaps->MaxTextureWidth = 16384;
	pCaps->MaxTextureHeight = 16384;
	pCaps->MaxVolumeExtent = 2048;
	pCaps->MaxTextureAspectRatio = 16384;
	pCaps->MaxAnisotropy = 16;
	pCaps->TextureOpCaps = D3DTEXOPCAPS_ADD | D3DTEXOPCAPS_MODULATE2X;
	pCaps->MaxTextureBlendStages = 8;
	pCaps->MaxSimultaneousTextures = 16;
	pCaps->MaxUserClipPlanes = 6;
	pCaps->MaxVertexBlendMatrices = 4;
	pCaps->MaxVertexBlendMatrixIndex = 255;
	pCaps->MaxPrimitiveCount = 0x00FFFFFF;
	pCaps->MaxStreams = D3D_MAX_STREAMS;
	pCaps->VertexShaderVersion = 0xFFFE0200u; // vs_2_0
	pCaps->MaxVertexShaderConst = 256;
	pCaps->PixelShaderVersion = 0xFFFF0201u;  // ps_2_b
	pCaps->DevCaps2 = D3DDEVCAPS2_STREAMOFFSET;
	pCaps->PS20Caps.Caps = 0;
	pCaps->PS20Caps.DynamicFlowControlDepth = 24;
	pCaps->PS20Caps.NumTemps = 32;
	pCaps->PS20Caps.StaticFlowControlDepth = 4;
	pCaps->PS20Caps.NumInstructionSlots = 512;
	pCaps->NumSimultaneousRTs = 4;
	pCaps->MaxVertexShader30InstructionSlots = 512;
	pCaps->MaxPixelShader30InstructionSlots = 512;
	pCaps->FakeSRGBWrite = 0;
	pCaps->MixedSizeTargets = 1;
	pCaps->CanDoSRGBReadFromRTs = 1;
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3D9::GetAdapterIdentifier( UINT Adapter, DWORD Flags, D3DADAPTER_IDENTIFIER9 *pIdentifier )
{
	(void)Adapter; (void)Flags;
	if ( !pIdentifier ) return D3DERR_INVALIDCALL;
	memset( pIdentifier, 0, sizeof( *pIdentifier ) );
	uint64_t vram = 0;
	togl_metal::GetAdapterInfo( pIdentifier->Description, sizeof( pIdentifier->Description ), &vram );
	snprintf( pIdentifier->Driver, sizeof( pIdentifier->Driver ), "libtogl.dylib" );
	snprintf( pIdentifier->DeviceName, sizeof( pIdentifier->DeviceName ), "Metal0" );
	pIdentifier->VendorId = 0x106B; // Apple
	pIdentifier->DeviceId = 1;
	pIdentifier->VideoMemory = (DWORD)std::min<uint64_t>( vram, 0x7FFFFFFFULL );
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3D9::CheckDeviceFormat( UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT AdapterFormat, DWORD Usage, D3DRESOURCETYPE RType, D3DFORMAT CheckFormat )
{
	(void)Adapter; (void)DeviceType; (void)AdapterFormat; (void)RType;
	if ( ( Usage & D3DUSAGE_RENDERTARGET ) && CheckFormat == D3DFMT_R5G6B5 )
		return D3DERR_NOTAVAILABLE;
	return IsSupportedD3DFormat( CheckFormat, Usage ) ? S_OK : D3DERR_NOTAVAILABLE;
}

static std::vector<togl_metal::DisplayModeInfo> s_CachedDisplayModes;
static UINT s_CachedDisplayAdapter = UINT32_MAX;

static void EnsureDisplayModes( UINT Adapter )
{
	if ( s_CachedDisplayAdapter != Adapter || s_CachedDisplayModes.empty() )
	{
		togl_metal::EnumerateDisplayModes( (int)Adapter, &s_CachedDisplayModes );
		s_CachedDisplayAdapter = Adapter;
	}
}

UINT TOGLMETHODCALLTYPE IDirect3D9::GetAdapterModeCount( UINT Adapter, D3DFORMAT Format )
{
	(void)Format;
	EnsureDisplayModes( Adapter );
	return (UINT)s_CachedDisplayModes.size();
}

HRESULT TOGLMETHODCALLTYPE IDirect3D9::EnumAdapterModes( UINT Adapter, D3DFORMAT Format, UINT Mode, D3DDISPLAYMODE *pMode )
{
	(void)Format;
	EnsureDisplayModes( Adapter );
	if ( !pMode || Mode >= s_CachedDisplayModes.size() ) return D3DERR_INVALIDCALL;
	const auto &m = s_CachedDisplayModes[Mode];
	pMode->Width = m.width;
	pMode->Height = m.height;
	pMode->RefreshRate = m.refreshRate;
	pMode->Format = D3DFMT_X8R8G8B8;
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3D9::CheckDeviceType( UINT Adapter, D3DDEVTYPE DevType, D3DFORMAT AdapterFormat, D3DFORMAT BackBufferFormat, BOOL bWindowed )
{
	(void)Adapter; (void)DevType; (void)AdapterFormat; (void)BackBufferFormat; (void)bWindowed;
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3D9::GetAdapterDisplayMode( UINT Adapter, D3DDISPLAYMODE *pMode )
{
	if ( !pMode ) return D3DERR_INVALIDCALL;
	togl_metal::DisplayModeInfo dm;
	togl_metal::GetDesktopDisplayModeInfo( (int)Adapter, &dm );
	pMode->Width = dm.width;
	pMode->Height = dm.height;
	pMode->RefreshRate = dm.refreshRate;
	pMode->Format = D3DFMT_X8R8G8B8;
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3D9::CheckDepthStencilMatch( UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT AdapterFormat, D3DFORMAT RenderTargetFormat, D3DFORMAT DepthStencilFormat )
{
	(void)Adapter; (void)DeviceType; (void)AdapterFormat; (void)RenderTargetFormat; (void)DepthStencilFormat;
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3D9::CheckDeviceMultiSampleType( UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT SurfaceFormat, BOOL Windowed, D3DMULTISAMPLE_TYPE MultiSampleType, DWORD *pQualityLevels )
{
	(void)Adapter; (void)DeviceType; (void)SurfaceFormat; (void)Windowed;
	if ( pQualityLevels ) *pQualityLevels = 1;
	if ( MultiSampleType == D3DMULTISAMPLE_NONE )
		return S_OK;
	uint32_t samples = 0;
	if ( MultiSampleType == D3DMULTISAMPLE_2_SAMPLES ) samples = 2;
	else if ( MultiSampleType == D3DMULTISAMPLE_4_SAMPLES ) samples = 4;
	else if ( MultiSampleType == D3DMULTISAMPLE_8_SAMPLES ) samples = 8;
	if ( samples > 1 && togl_metal::SupportsMetalSampleCount( samples ) )
		return S_OK;
	return D3DERR_NOTAVAILABLE;
}

TOGL_INTERFACE IDirect3D9 *Direct3DCreate9( UINT SDKVersion )
{
	(void)SDKVersion;
	if ( !togl_metal::HasMetalDevice() )
		return nullptr;
	MetalD3D9Wrapper *d3d = new MetalD3D9Wrapper();
	d3d->hasMetal = true;
	return d3d;
}

HRESULT TOGLMETHODCALLTYPE IDirect3D9::CreateDevice( UINT Adapter, D3DDEVTYPE DeviceType, VD3DHWND hFocusWindow, DWORD BehaviorFlags, D3DPRESENT_PARAMETERS *pPresentationParameters, IDirect3DDevice9 **ppReturnedDeviceInterface )
{
	if ( !ppReturnedDeviceInterface || !pPresentationParameters ) return D3DERR_INVALIDCALL;
	MetalD3D9Wrapper *d3d = static_cast<MetalD3D9Wrapper *>( this );
	if ( !d3d->hasMetal ) return E_FAIL;

	MetalDeviceWrapper *devWrap = new MetalDeviceWrapper();
	IDirect3DDevice9Params params = {};
	params.m_adapter = Adapter;
	params.m_deviceType = DeviceType;
	params.m_focusWindow = hFocusWindow;
	params.m_behaviorFlags = BehaviorFlags;
	params.m_presentationParameters = *pPresentationParameters;

	HRESULT hr = devWrap->Create( &params );
	if ( FAILED( hr ) )
	{
		devWrap->Release();
		return hr;
	}
	*ppReturnedDeviceInterface = devWrap;
	return S_OK;
}

// -----------------------------------------------------------------------------
// IDirect3DDevice9 Implementation
// -----------------------------------------------------------------------------

IDirect3DDevice9::IDirect3DDevice9()
{
	m_nValidMarker = 0x4D544C39u;
	memset( &m_params, 0, sizeof( m_params ) );
	memset( m_pRenderTargets, 0, sizeof( m_pRenderTargets ) );
	m_pDepthStencil = nullptr;
	m_pDefaultColorSurface = nullptr;
	m_pDefaultDepthStencilSurface = nullptr;
	m_pVertDecl = nullptr;
	memset( m_streams, 0, sizeof( m_streams ) );
	memset( m_vtx_buffers, 0, sizeof( m_vtx_buffers ) );
	m_pDummy_vtx_buffer = nullptr;
	memset( &m_indices, 0, sizeof( m_indices ) );
	m_vertexShader = nullptr;
	m_pixelShader = nullptr;
	memset( m_textures, 0, sizeof( m_textures ) );
	m_ctx = nullptr;
	m_pFBOs = nullptr;
	m_bFBODirty = false;
	m_ObjectStats.clear();
	m_PrevObjectStats.clear();
}

IDirect3DDevice9::~IDirect3DDevice9()
{
	MetalDeviceWrapper *w = static_cast<MetalDeviceWrapper *>( this );
	if ( w->impl )
	{
		if ( w->impl->defaultColorSurf ) { w->impl->defaultColorSurf->Release(); w->impl->defaultColorSurf = nullptr; }
		if ( w->impl->defaultDepthSurf ) { w->impl->defaultDepthSurf->Release(); w->impl->defaultDepthSurf = nullptr; }
		delete w->impl;
		w->impl = nullptr;
	}
}

static uint32_t D3DMultiSampleToCount( D3DMULTISAMPLE_TYPE ms )
{
	if ( ms == D3DMULTISAMPLE_2_SAMPLES ) return 2;
	if ( ms == D3DMULTISAMPLE_4_SAMPLES ) return 4;
	if ( ms == D3DMULTISAMPLE_8_SAMPLES ) return 8;
	return 1;
}

static void CreateOrResizeDefaultTargets( MetalDeviceWrapper *devWrap, uint32_t w, uint32_t h, D3DFORMAT colorFmt, D3DFORMAT depthFmt, D3DMULTISAMPLE_TYPE msType )
{
	MetalDeviceImpl *impl = devWrap->impl;
	if ( w == 0 ) w = 1280;
	if ( h == 0 ) h = 720;
	uint32_t samples = D3DMultiSampleToCount( msType );

	if ( impl->defaultColorSurf ) { impl->defaultColorSurf->Release(); impl->defaultColorSurf = nullptr; }
	if ( impl->defaultDepthSurf ) { impl->defaultDepthSurf->Release(); impl->defaultDepthSurf = nullptr; }
	impl->defaultColorTex = nullptr;
	impl->defaultDepthTex = nullptr;

	// Color backbuffer
	{
		MetalFormatInfo fi = GetMetalFormatInfo( colorFmt, false );
		togl_metal::BackendTexture *bt = togl_metal::CreateBackendTexture( impl->backend, 0, w, h, 1, 1, fi.backendFmt, true, false, "DefaultBackBuffer", samples );

		MetalTexImpl *texImpl = new MetalTexImpl();
		texImpl->backendTex = bt;
		texImpl->d3dFormat = colorFmt;
		texImpl->fmtInfo = fi;
		texImpl->width = w;
		texImpl->height = h;
		texImpl->depth = 1;
		texImpl->levels = 1;
		texImpl->usage = D3DUSAGE_RENDERTARGET;
		texImpl->isRT = true;
		texImpl->locks.resize( 1 );
		impl->defaultColorTex = texImpl;

		MetalSurfaceWrapper *surf = new MetalSurfaceWrapper();
		surf->m_device = devWrap;
		surf->m_restype = D3DRTYPE_SURFACE;
		surf->m_tex = (CGLMTex *)1;
		surf->m_face = 0;
		surf->m_mip = 0;
		surf->impl = texImpl;
		surf->m_desc.Format = colorFmt;
		surf->m_desc.Type = D3DRTYPE_SURFACE;
		surf->m_desc.Usage = D3DUSAGE_RENDERTARGET;
		surf->m_desc.Pool = D3DPOOL_DEFAULT;
		surf->m_desc.Width = w;
		surf->m_desc.Height = h;
		surf->m_desc.MultiSampleType = msType;
		impl->defaultColorSurf = surf;
	}

	// Depth-stencil surface
	{
		if ( depthFmt == D3DFMT_UNKNOWN ) depthFmt = D3DFMT_D24S8;
		MetalFormatInfo fi = GetMetalFormatInfo( depthFmt, false );
		togl_metal::BackendTexture *bt = togl_metal::CreateBackendTexture( impl->backend, 0, w, h, 1, 1, fi.backendFmt, false, true, "DefaultDepthStencil", samples );

		MetalTexImpl *texImpl = new MetalTexImpl();
		texImpl->backendTex = bt;
		texImpl->d3dFormat = depthFmt;
		texImpl->fmtInfo = fi;
		texImpl->width = w;
		texImpl->height = h;
		texImpl->depth = 1;
		texImpl->levels = 1;
		texImpl->usage = D3DUSAGE_DEPTHSTENCIL;
		texImpl->isDS = true;
		texImpl->locks.resize( 1 );
		impl->defaultDepthTex = texImpl;

		MetalSurfaceWrapper *surf = new MetalSurfaceWrapper();
		surf->m_device = devWrap;
		surf->m_restype = D3DRTYPE_SURFACE;
		surf->m_tex = (CGLMTex *)1;
		surf->m_face = 0;
		surf->m_mip = 0;
		surf->impl = texImpl;
		surf->m_desc.Format = depthFmt;
		surf->m_desc.Type = D3DRTYPE_SURFACE;
		surf->m_desc.Usage = D3DUSAGE_DEPTHSTENCIL;
		surf->m_desc.Pool = D3DPOOL_DEFAULT;
		surf->m_desc.Width = w;
		surf->m_desc.Height = h;
		surf->m_desc.MultiSampleType = msType;
		impl->defaultDepthSurf = surf;
	}

	impl->renderTargets[0] = impl->defaultColorSurf;
	impl->renderTargets[1] = nullptr;
	impl->renderTargets[2] = nullptr;
	impl->renderTargets[3] = nullptr;
	impl->depthStencil = impl->defaultDepthSurf;
	SyncBackendRenderTargets( impl );
}

static void InitDefaultRenderStates( MetalDeviceImpl *impl )
{
	memset( impl->rs, 0, sizeof( impl->rs ) );
	impl->rs[D3DRS_ZENABLE] = D3DZB_TRUE;
	impl->rs[D3DRS_FILLMODE] = D3DFILL_SOLID;
	impl->rs[D3DRS_ZWRITEENABLE] = TRUE;
	impl->rs[D3DRS_ALPHATESTENABLE] = FALSE;
	impl->rs[D3DRS_SRCBLEND] = D3DBLEND_ONE;
	impl->rs[D3DRS_DESTBLEND] = D3DBLEND_ZERO;
	impl->rs[D3DRS_CULLMODE] = D3DCULL_CCW;
	impl->rs[D3DRS_ZFUNC] = D3DCMP_LESSEQUAL;
	impl->rs[D3DRS_ALPHAREF] = 0;
	impl->rs[D3DRS_ALPHAFUNC] = D3DCMP_ALWAYS;
	impl->rs[D3DRS_ALPHABLENDENABLE] = FALSE;
	impl->rs[D3DRS_STENCILENABLE] = FALSE;
	impl->rs[D3DRS_STENCILFAIL] = D3DSTENCILOP_KEEP;
	impl->rs[D3DRS_STENCILZFAIL] = D3DSTENCILOP_KEEP;
	impl->rs[D3DRS_STENCILPASS] = D3DSTENCILOP_KEEP;
	impl->rs[D3DRS_STENCILFUNC] = D3DCMP_ALWAYS;
	impl->rs[D3DRS_STENCILREF] = 0;
	impl->rs[D3DRS_STENCILMASK] = 0xFFFFFFFFu;
	impl->rs[D3DRS_STENCILWRITEMASK] = 0xFFFFFFFFu;
	impl->rs[D3DRS_COLORWRITEENABLE] = 0xF;
	impl->rs[D3DRS_COLORWRITEENABLE1] = 0xF;
	impl->rs[D3DRS_COLORWRITEENABLE2] = 0xF;
	impl->rs[D3DRS_COLORWRITEENABLE3] = 0xF;
	impl->rs[D3DRS_BLENDOP] = D3DBLENDOP_ADD;
	impl->rs[D3DRS_SCISSORTESTENABLE] = FALSE;
	impl->rs[D3DRS_SLOPESCALEDEPTHBIAS] = 0;
	impl->rs[D3DRS_DEPTHBIAS] = 0;
	impl->rs[D3DRS_SRGBWRITEENABLE] = FALSE;
	impl->rs[D3DRS_TWOSIDEDSTENCILMODE] = FALSE;
	impl->rs[D3DRS_CCW_STENCILFAIL] = D3DSTENCILOP_KEEP;
	impl->rs[D3DRS_CCW_STENCILZFAIL] = D3DSTENCILOP_KEEP;
	impl->rs[D3DRS_CCW_STENCILPASS] = D3DSTENCILOP_KEEP;
	impl->rs[D3DRS_CCW_STENCILFUNC] = D3DCMP_ALWAYS;
	impl->rs[D3DRS_SEPARATEALPHABLENDENABLE] = FALSE;
	impl->rs[D3DRS_SRCBLENDALPHA] = D3DBLEND_ONE;
	impl->rs[D3DRS_DESTBLENDALPHA] = D3DBLEND_ZERO;
	impl->rs[D3DRS_BLENDOPALPHA] = D3DBLENDOP_ADD;
	impl->rs[D3DRS_CLIPPLANEENABLE] = 0;

	auto initSamplerDefaults = []( togl_metal::SamplerBindingDesc &s ) {
		s.addressU = D3DTADDRESS_WRAP;
		s.addressV = D3DTADDRESS_WRAP;
		s.addressW = D3DTADDRESS_WRAP;
		s.minFilter = D3DTEXF_POINT;
		s.magFilter = D3DTEXF_POINT;
		s.mipFilter = D3DTEXF_NONE;
		s.borderColor = 0;
		s.maxMipLevel = 0;
		s.maxAniso = 1;
		s.srgb = false;
	};
	for ( int i = 0; i < GLM_SAMPLER_COUNT; ++i )
		initSamplerDefaults( impl->samplers[i] );
	for ( int i = 0; i < MetalDeviceImpl::kMaxVertexSamplers; ++i )
		initSamplerDefaults( impl->vertexSamplers[i] );
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::Create( IDirect3DDevice9Params *params )
{
	if ( !params ) return D3DERR_INVALIDCALL;
	m_params = *params;
	MetalDeviceWrapper *devWrap = static_cast<MetalDeviceWrapper *>( this );
	MetalDeviceImpl *impl = new MetalDeviceImpl();
	devWrap->impl = impl;

	uint32_t w = params->m_presentationParameters.BackBufferWidth;
	uint32_t h = params->m_presentationParameters.BackBufferHeight;
	if ( w == 0 || h == 0 )
	{
		int dw = 0, dh = 0;
		togl_metal::GetWindowDrawableSize( (void *)params->m_focusWindow, &dw, &dh );
		if ( w == 0 ) w = ( dw > 0 ) ? (uint32_t)dw : 1280u;
		if ( h == 0 ) h = ( dh > 0 ) ? (uint32_t)dh : 720u;
	}

	bool vsync = ( params->m_presentationParameters.PresentationInterval != D3DPRESENT_INTERVAL_IMMEDIATE );
	impl->sdlWindow = (void *)params->m_focusWindow;
	impl->backend = togl_metal::CreateBackendDevice( impl->sdlWindow, w, h, vsync );
	if ( !impl->backend )
		return E_FAIL;
	impl->shaderPool.Start();

	memset( impl->glmContextStorage, 0, sizeof( impl->glmContextStorage ) );
	impl->dummyCtx = reinterpret_cast<GLMContext *>( impl->glmContextStorage );
	m_ctx = impl->dummyCtx;
	impl->ownerThreadId = ThreadGetCurrentId();
	*(DWORD *)( impl->glmContextStorage + offsetof( GLMContext, m_nCurOwnerThreadId ) ) = impl->ownerThreadId;

	D3DFORMAT bbFmt = params->m_presentationParameters.BackBufferFormat;
	if ( bbFmt == D3DFMT_UNKNOWN ) bbFmt = D3DFMT_A8R8G8B8;
	D3DFORMAT dsFmt = params->m_presentationParameters.AutoDepthStencilFormat;
	if ( dsFmt == D3DFMT_UNKNOWN ) dsFmt = D3DFMT_D24S8;

	CreateOrResizeDefaultTargets( devWrap, w, h, bbFmt, dsFmt, params->m_presentationParameters.MultiSampleType );
	m_pDefaultColorSurface = impl->defaultColorSurf;
	m_pDefaultDepthStencilSurface = impl->defaultDepthSurf;
	m_pRenderTargets[0] = impl->defaultColorSurf;
	m_pDepthStencil = impl->defaultDepthSurf;
	impl->viewport = { 0, 0, w, h, 0.0f, 1.0f };
	impl->scissorRect = { 0, 0, (int)w, (int)h };
	togl_metal::SetBackendViewport( impl->backend, 0, 0, w, h, 0.0f, 1.0f );
	togl_metal::SetBackendScissor( impl->backend, false, 0, 0, (int)w, (int)h );

	impl->vsUniforms.screenParams[0] = 1.0f / (float)w;
	impl->vsUniforms.screenParams[1] = 1.0f / (float)h;
	impl->vsUniforms.screenParams[2] = (float)w;
	impl->vsUniforms.screenParams[3] = (float)h;

	InitDefaultRenderStates( impl );
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::Reset( D3DPRESENT_PARAMETERS *pPresentationParameters )
{
	if ( !pPresentationParameters ) return D3DERR_INVALIDCALL;
	MetalDeviceWrapper *devWrap = static_cast<MetalDeviceWrapper *>( this );
	MetalDeviceImpl *impl = devWrap->impl;
	if ( !impl || !impl->backend ) return D3DERR_INVALIDCALL;

	m_params.m_presentationParameters = *pPresentationParameters;
	uint32_t w = pPresentationParameters->BackBufferWidth;
	uint32_t h = pPresentationParameters->BackBufferHeight;
	if ( w == 0 || h == 0 )
	{
		int dw = 0, dh = 0;
		togl_metal::GetWindowDrawableSize( impl->sdlWindow, &dw, &dh );
		if ( w == 0 ) w = ( dw > 0 ) ? (uint32_t)dw : 1280u;
		if ( h == 0 ) h = ( dh > 0 ) ? (uint32_t)dh : 720u;
	}

	bool vsync = ( pPresentationParameters->PresentationInterval != D3DPRESENT_INTERVAL_IMMEDIATE );
	togl_metal::ResizeBackendDevice( impl->backend, impl->sdlWindow, w, h, vsync );

	D3DFORMAT bbFmt = pPresentationParameters->BackBufferFormat;
	if ( bbFmt == D3DFMT_UNKNOWN ) bbFmt = D3DFMT_A8R8G8B8;
	D3DFORMAT dsFmt = pPresentationParameters->AutoDepthStencilFormat;
	if ( dsFmt == D3DFMT_UNKNOWN ) dsFmt = D3DFMT_D24S8;

	CreateOrResizeDefaultTargets( devWrap, w, h, bbFmt, dsFmt, pPresentationParameters->MultiSampleType );
	m_pDefaultColorSurface = impl->defaultColorSurf;
	m_pDefaultDepthStencilSurface = impl->defaultDepthSurf;
	m_pRenderTargets[0] = impl->defaultColorSurf;
	m_pDepthStencil = impl->defaultDepthSurf;
	impl->viewport = { 0, 0, w, h, 0.0f, 1.0f };
	impl->scissorRect = { 0, 0, (int)w, (int)h };
	togl_metal::SetBackendViewport( impl->backend, 0, 0, w, h, 0.0f, 1.0f );
	SyncBackendScissor( impl );

	impl->vsUniforms.screenParams[0] = 1.0f / (float)w;
	impl->vsUniforms.screenParams[1] = 1.0f / (float)h;
	impl->vsUniforms.screenParams[2] = (float)w;
	impl->vsUniforms.screenParams[3] = (float)h;
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::SetViewport( CONST D3DVIEWPORT9 *pViewport )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !impl->backend || !pViewport ) return D3DERR_INVALIDCALL;
	impl->viewport = *pViewport;
	togl_metal::SetBackendViewport(
		impl->backend,
		pViewport->X,
		pViewport->Y,
		pViewport->Width,
		pViewport->Height,
		pViewport->MinZ,
		pViewport->MaxZ );
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::GetViewport( D3DVIEWPORT9 *pViewport )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !pViewport ) return D3DERR_INVALIDCALL;
	*pViewport = impl->viewport;
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::BeginScene() { return S_OK; }
HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::EndScene() { return S_OK; }

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::Clear( DWORD Count, CONST D3DRECT *pRects, DWORD Flags, D3DCOLOR Color, float Z, DWORD Stencil )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !impl->backend ) return D3DERR_INVALIDCALL;

	float a = ( ( Color >> 24 ) & 0xFF ) / 255.0f;
	float r = ( ( Color >> 16 ) & 0xFF ) / 255.0f;
	float g = ( ( Color >>  8 ) & 0xFF ) / 255.0f;
	float b = ( ( Color       ) & 0xFF ) / 255.0f;

	const bool doColor = ( Flags & D3DCLEAR_TARGET ) != 0;
	const bool doDepth = ( Flags & D3DCLEAR_ZBUFFER ) != 0;
	const bool doStencil = ( Flags & D3DCLEAR_STENCIL ) != 0;

	if ( Count > 0 && pRects != nullptr )
	{
		for ( DWORD i = 0; i < Count; ++i )
		{
			int l = pRects[i].x1;
			int t = pRects[i].y1;
			int rr = pRects[i].x2;
			int bb = pRects[i].y2;
			if ( impl->scissorEnabled )
			{
				l = std::max( l, (int)impl->scissorRect.left );
				t = std::max( t, (int)impl->scissorRect.top );
				rr = std::min( rr, (int)impl->scissorRect.right );
				bb = std::min( bb, (int)impl->scissorRect.bottom );
			}
			if ( rr <= l || bb <= t )
				continue;
			togl_metal::SetBackendScissor( impl->backend, true, l, t, rr, bb );
			togl_metal::ClearBackend( impl->backend, doColor, r, g, b, a, doDepth, Z, doStencil, Stencil );
		}
		SyncBackendScissor( impl );
		return S_OK;
	}

	togl_metal::ClearBackend( impl->backend, doColor, r, g, b, a, doDepth, Z, doStencil, Stencil );
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::Present( CONST RECT *pSourceRect, CONST RECT *pDestRect, VD3DHWND hDestWindowOverride, CONST RGNDATA *pDirtyRegion )
{
	(void)pSourceRect; (void)pDestRect; (void)hDestWindowOverride; (void)pDirtyRegion;
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !impl->backend ) return D3DERR_INVALIDCALL;
	togl_metal::PresentBackend( impl->backend, impl->defaultColorTex ? impl->defaultColorTex->backendTex : nullptr );
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::CreateTexture( UINT Width, UINT Height, UINT Levels, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DTexture9 **ppTexture, VD3DHANDLE *pSharedHandle, char *debugLabel )
{
	(void)pSharedHandle;
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !impl->backend || !ppTexture || Width == 0 || Height == 0 ) return D3DERR_INVALIDCALL;

	uint32_t maxLevels = 1;
	uint32_t tw = Width, th = Height;
	while ( tw > 1 || th > 1 ) { tw = std::max( 1u, tw >> 1 ); th = std::max( 1u, th >> 1 ); ++maxLevels; }
	uint32_t mipCount = ( Levels == 0 ) ? maxLevels : std::min<uint32_t>( Levels, maxLevels );

	bool wantSRGB = ( Usage & D3DUSAGE_TEXTURE_SRGB ) != 0;
	bool isRT = ( Usage & D3DUSAGE_RENDERTARGET ) != 0;
	bool isDS = ( Usage & D3DUSAGE_DEPTHSTENCIL ) != 0;
	MetalFormatInfo fi = GetMetalFormatInfo( Format, wantSRGB );
	if ( fi.isDepth ) isDS = true;

	togl_metal::BackendTexture *bt = togl_metal::CreateBackendTexture(
		impl->backend, 0, Width, Height, 1, mipCount, fi.backendFmt, isRT, isDS, debugLabel );
	if ( !bt ) return E_OUTOFMEMORY;

	MetalTexImpl *tImpl = new MetalTexImpl();
	tImpl->backendTex = bt;
	tImpl->d3dFormat = Format;
	tImpl->fmtInfo = fi;
	tImpl->width = Width;
	tImpl->height = Height;
	tImpl->depth = 1;
	tImpl->levels = mipCount;
	tImpl->usage = Usage;
	tImpl->isRT = isRT;
	tImpl->isDS = isDS;
	tImpl->locks.resize( mipCount );
	if ( debugLabel ) tImpl->label = debugLabel;

	MetalTextureWrapper *wrap = new MetalTextureWrapper();
	wrap->m_device = this;
	wrap->m_restype = D3DRTYPE_TEXTURE;
	wrap->m_tex = nullptr;
	wrap->m_srgbFlipCount = 0;
	wrap->m_descZero.Format = Format;
	wrap->m_descZero.Type = D3DRTYPE_TEXTURE;
	wrap->m_descZero.Usage = Usage;
	wrap->m_descZero.Pool = Pool;
	wrap->m_descZero.MultiSampleType = D3DMULTISAMPLE_NONE;
	wrap->m_descZero.MultiSampleQuality = 0;
	wrap->m_descZero.Width = Width;
	wrap->m_descZero.Height = Height;
	wrap->impl = tImpl;

	tImpl->Retain();
	MetalSurfaceWrapper *surf0 = new MetalSurfaceWrapper();
	surf0->m_device = this;
	surf0->m_restype = D3DRTYPE_SURFACE;
	surf0->m_tex = nullptr;
	surf0->m_face = 0;
	surf0->m_mip = 0;
	surf0->m_desc = wrap->m_descZero;
	surf0->impl = tImpl;
	wrap->m_surfZero = surf0;

	*ppTexture = wrap;
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::CreateCubeTexture( UINT EdgeLength, UINT Levels, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DCubeTexture9 **ppCubeTexture, VD3DHANDLE *pSharedHandle, char *debugLabel )
{
	(void)pSharedHandle;
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !impl->backend || !ppCubeTexture || EdgeLength == 0 ) return D3DERR_INVALIDCALL;

	uint32_t maxLevels = 1;
	uint32_t tw = EdgeLength;
	while ( tw > 1 ) { tw = std::max( 1u, tw >> 1 ); ++maxLevels; }
	uint32_t mipCount = ( Levels == 0 ) ? maxLevels : std::min<uint32_t>( Levels, maxLevels );

	bool wantSRGB = ( Usage & D3DUSAGE_TEXTURE_SRGB ) != 0;
	bool isRT = ( Usage & D3DUSAGE_RENDERTARGET ) != 0;
	MetalFormatInfo fi = GetMetalFormatInfo( Format, wantSRGB );

	togl_metal::BackendTexture *bt = togl_metal::CreateBackendTexture(
		impl->backend, 1, EdgeLength, EdgeLength, 1, mipCount, fi.backendFmt, isRT, false, debugLabel );
	if ( !bt ) return E_OUTOFMEMORY;

	MetalTexImpl *tImpl = new MetalTexImpl();
	tImpl->backendTex = bt;
	tImpl->d3dFormat = Format;
	tImpl->fmtInfo = fi;
	tImpl->width = EdgeLength;
	tImpl->height = EdgeLength;
	tImpl->depth = 1;
	tImpl->levels = mipCount;
	tImpl->usage = Usage;
	tImpl->isCube = true;
	tImpl->isRT = isRT;
	tImpl->locks.resize( 6 * mipCount );
	if ( debugLabel ) tImpl->label = debugLabel;

	MetalCubeTextureWrapper *wrap = new MetalCubeTextureWrapper();
	wrap->m_device = this;
	wrap->m_restype = D3DRTYPE_CUBETEXTURE;
	wrap->m_tex = nullptr;
	wrap->m_descZero.Format = Format;
	wrap->m_descZero.Type = D3DRTYPE_CUBETEXTURE;
	wrap->m_descZero.Usage = Usage;
	wrap->m_descZero.Pool = Pool;
	wrap->m_descZero.Width = EdgeLength;
	wrap->m_descZero.Height = EdgeLength;
	wrap->impl = tImpl;

	for ( int f = 0; f < 6; ++f )
	{
		tImpl->Retain();
		MetalSurfaceWrapper *surf = new MetalSurfaceWrapper();
		surf->m_device = this;
		surf->m_restype = D3DRTYPE_SURFACE;
		surf->m_tex = nullptr;
		surf->m_face = f;
		surf->m_mip = 0;
		surf->m_desc = wrap->m_descZero;
		surf->impl = tImpl;
		wrap->m_surfZero[f] = surf;
	}

	*ppCubeTexture = wrap;
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::CreateVolumeTexture( UINT Width, UINT Height, UINT Depth, UINT Levels, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DVolumeTexture9 **ppVolumeTexture, VD3DHANDLE *pSharedHandle, char *debugLabel )
{
	(void)pSharedHandle;
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !impl->backend || !ppVolumeTexture || Width == 0 || Height == 0 || Depth == 0 ) return D3DERR_INVALIDCALL;

	uint32_t maxLevels = 1;
	uint32_t tw = Width, th = Height, td = Depth;
	while ( tw > 1 || th > 1 || td > 1 ) { tw = std::max( 1u, tw >> 1 ); th = std::max( 1u, th >> 1 ); td = std::max( 1u, td >> 1 ); ++maxLevels; }
	uint32_t mipCount = ( Levels == 0 ) ? maxLevels : std::min<uint32_t>( Levels, maxLevels );

	bool wantSRGB = ( Usage & D3DUSAGE_TEXTURE_SRGB ) != 0;
	MetalFormatInfo fi = GetMetalFormatInfo( Format, wantSRGB );

	togl_metal::BackendTexture *bt = togl_metal::CreateBackendTexture(
		impl->backend, 2, Width, Height, Depth, mipCount, fi.backendFmt, false, false, debugLabel );
	if ( !bt ) return E_OUTOFMEMORY;

	MetalTexImpl *tImpl = new MetalTexImpl();
	tImpl->backendTex = bt;
	tImpl->d3dFormat = Format;
	tImpl->fmtInfo = fi;
	tImpl->width = Width;
	tImpl->height = Height;
	tImpl->depth = Depth;
	tImpl->levels = mipCount;
	tImpl->usage = Usage;
	tImpl->isVolume = true;
	tImpl->locks.resize( mipCount );
	if ( debugLabel ) tImpl->label = debugLabel;

	MetalVolumeTextureWrapper *wrap = new MetalVolumeTextureWrapper();
	wrap->m_device = this;
	wrap->m_restype = D3DRTYPE_VOLUMETEXTURE;
	wrap->m_tex = nullptr;
	wrap->m_surfZero = nullptr;
	wrap->m_descZero.Format = Format;
	wrap->m_descZero.Type = D3DRTYPE_VOLUMETEXTURE;
	wrap->m_descZero.Usage = Usage;
	wrap->m_descZero.Pool = Pool;
	wrap->m_descZero.Width = Width;
	wrap->m_descZero.Height = Height;
	wrap->m_volDescZero.Format = Format;
	wrap->m_volDescZero.Type = D3DRTYPE_VOLUMETEXTURE;
	wrap->m_volDescZero.Usage = Usage;
	wrap->m_volDescZero.Pool = Pool;
	wrap->m_volDescZero.Width = Width;
	wrap->m_volDescZero.Height = Height;
	wrap->m_volDescZero.Depth = Depth;
	wrap->impl = tImpl;

	*ppVolumeTexture = wrap;
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::SetTextureNonInline( DWORD Stage, IDirect3DBaseTexture9 *pTexture )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl ) return D3DERR_INVALIDCALL;
	if ( Stage >= D3DVERTEXTEXTURESAMPLER0 && Stage < D3DVERTEXTEXTURESAMPLER0 + MetalDeviceImpl::kMaxVertexSamplers )
	{
		impl->vertexTextures[Stage - D3DVERTEXTEXTURESAMPLER0] = pTexture;
		return S_OK;
	}
	if ( Stage >= GLM_SAMPLER_COUNT ) return D3DERR_INVALIDCALL;
	impl->textures[Stage] = pTexture;
	m_textures[Stage] = pTexture;
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::GetTexture( DWORD Stage, IDirect3DBaseTexture9 **ppTexture )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !ppTexture ) return D3DERR_INVALIDCALL;
	if ( Stage >= D3DVERTEXTEXTURESAMPLER0 && Stage < D3DVERTEXTEXTURESAMPLER0 + MetalDeviceImpl::kMaxVertexSamplers )
	{
		*ppTexture = impl->vertexTextures[Stage - D3DVERTEXTEXTURESAMPLER0];
		if ( *ppTexture ) (*ppTexture)->AddRef();
		return S_OK;
	}
	if ( Stage >= GLM_SAMPLER_COUNT ) return D3DERR_INVALIDCALL;
	*ppTexture = impl->textures[Stage];
	if ( *ppTexture ) (*ppTexture)->AddRef();
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::CreateRenderTarget( UINT Width, UINT Height, D3DFORMAT Format, D3DMULTISAMPLE_TYPE MultiSample, DWORD MultisampleQuality, BOOL Lockable, IDirect3DSurface9 **ppSurface, VD3DHANDLE *pSharedHandle, char *debugLabel )
{
	(void)Lockable; (void)pSharedHandle;
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !impl->backend || !ppSurface || Width == 0 || Height == 0 ) return D3DERR_INVALIDCALL;

	uint32_t samples = D3DMultiSampleToCount( MultiSample );
	MetalFormatInfo fi = GetMetalFormatInfo( Format, false );
	togl_metal::BackendTexture *bt = togl_metal::CreateBackendTexture(
		impl->backend, 0, Width, Height, 1, 1, fi.backendFmt, true, false, debugLabel, samples );
	if ( !bt ) return E_OUTOFMEMORY;

	MetalTexImpl *tImpl = new MetalTexImpl();
	tImpl->backendTex = bt;
	tImpl->d3dFormat = Format;
	tImpl->fmtInfo = fi;
	tImpl->width = Width;
	tImpl->height = Height;
	tImpl->depth = 1;
	tImpl->levels = 1;
	tImpl->usage = D3DUSAGE_RENDERTARGET;
	tImpl->isRT = true;
	tImpl->locks.resize( 1 );

	MetalSurfaceWrapper *surf = new MetalSurfaceWrapper();
	surf->m_device = this;
	surf->m_restype = D3DRTYPE_SURFACE;
	surf->m_tex = (CGLMTex *)1;
	surf->m_face = 0;
	surf->m_mip = 0;
	surf->impl = tImpl;
	surf->m_desc.Format = Format;
	surf->m_desc.Type = D3DRTYPE_SURFACE;
	surf->m_desc.Usage = D3DUSAGE_RENDERTARGET;
	surf->m_desc.Pool = D3DPOOL_DEFAULT;
	surf->m_desc.MultiSampleType = MultiSample;
	surf->m_desc.MultiSampleQuality = MultisampleQuality;
	surf->m_desc.Width = Width;
	surf->m_desc.Height = Height;
	*ppSurface = surf;
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::SetRenderTarget( DWORD RenderTargetIndex, IDirect3DSurface9 *pRenderTarget )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || RenderTargetIndex >= 4 ) return D3DERR_INVALIDCALL;
	if ( impl->renderTargets[RenderTargetIndex] != pRenderTarget )
	{
		impl->renderTargets[RenderTargetIndex] = pRenderTarget;
		m_pRenderTargets[RenderTargetIndex] = pRenderTarget;
		SyncBackendRenderTargets( impl );
	}
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::GetRenderTarget( DWORD RenderTargetIndex, IDirect3DSurface9 **ppRenderTarget )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !ppRenderTarget || RenderTargetIndex >= 4 ) return D3DERR_INVALIDCALL;
	*ppRenderTarget = impl->renderTargets[RenderTargetIndex];
	if ( *ppRenderTarget ) (*ppRenderTarget)->AddRef();
	return *ppRenderTarget ? S_OK : D3DERR_NOTFOUND;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::CreateOffscreenPlainSurface( UINT Width, UINT Height, D3DFORMAT Format, D3DPOOL Pool, IDirect3DSurface9 **ppSurface, VD3DHANDLE *pSharedHandle )
{
	(void)Pool; (void)pSharedHandle;
	return CreateRenderTarget( Width, Height, Format, D3DMULTISAMPLE_NONE, 0, TRUE, ppSurface, nullptr );
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::CreateDepthStencilSurface( UINT Width, UINT Height, D3DFORMAT Format, D3DMULTISAMPLE_TYPE MultiSample, DWORD MultisampleQuality, BOOL Discard, IDirect3DSurface9 **ppSurface, VD3DHANDLE *pSharedHandle )
{
	(void)Discard; (void)pSharedHandle;
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !impl->backend || !ppSurface || Width == 0 || Height == 0 ) return D3DERR_INVALIDCALL;

	uint32_t samples = D3DMultiSampleToCount( MultiSample );
	MetalFormatInfo fi = GetMetalFormatInfo( Format, false );
	togl_metal::BackendTexture *bt = togl_metal::CreateBackendTexture(
		impl->backend, 0, Width, Height, 1, 1, fi.backendFmt, false, true, "DepthStencil", samples );
	if ( !bt ) return E_OUTOFMEMORY;

	MetalTexImpl *tImpl = new MetalTexImpl();
	tImpl->backendTex = bt;
	tImpl->d3dFormat = Format;
	tImpl->fmtInfo = fi;
	tImpl->width = Width;
	tImpl->height = Height;
	tImpl->depth = 1;
	tImpl->levels = 1;
	tImpl->usage = D3DUSAGE_DEPTHSTENCIL;
	tImpl->isDS = true;
	tImpl->locks.resize( 1 );

	MetalSurfaceWrapper *surf = new MetalSurfaceWrapper();
	surf->m_device = this;
	surf->m_restype = D3DRTYPE_SURFACE;
	surf->m_tex = (CGLMTex *)1;
	surf->m_face = 0;
	surf->m_mip = 0;
	surf->impl = tImpl;
	surf->m_desc.Format = Format;
	surf->m_desc.Type = D3DRTYPE_SURFACE;
	surf->m_desc.Usage = D3DUSAGE_DEPTHSTENCIL;
	surf->m_desc.Pool = D3DPOOL_DEFAULT;
	surf->m_desc.MultiSampleType = MultiSample;
	surf->m_desc.MultiSampleQuality = MultisampleQuality;
	surf->m_desc.Width = Width;
	surf->m_desc.Height = Height;
	*ppSurface = surf;
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::SetDepthStencilSurface( IDirect3DSurface9 *pNewZStencil )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl ) return D3DERR_INVALIDCALL;
	if ( impl->depthStencil != pNewZStencil )
	{
		impl->depthStencil = pNewZStencil;
		m_pDepthStencil = pNewZStencil;
		SyncBackendRenderTargets( impl );
	}
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::GetDepthStencilSurface( IDirect3DSurface9 **ppZStencilSurface )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !ppZStencilSurface ) return D3DERR_INVALIDCALL;
	*ppZStencilSurface = impl->depthStencil;
	if ( *ppZStencilSurface ) (*ppZStencilSurface)->AddRef();
	return *ppZStencilSurface ? S_OK : D3DERR_NOTFOUND;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::GetRenderTargetData( IDirect3DSurface9 *pRenderTarget, IDirect3DSurface9 *pDestSurface )
{
	return StretchRect( pRenderTarget, nullptr, pDestSurface, nullptr, D3DTEXF_POINT );
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::GetFrontBufferData( UINT iSwapChain, IDirect3DSurface9 *pDestSurface )
{
	(void)iSwapChain;
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl ) return D3DERR_INVALIDCALL;
	return StretchRect( impl->defaultColorSurf, nullptr, pDestSurface, nullptr, D3DTEXF_POINT );
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::StretchRect( IDirect3DSurface9 *pSourceSurface, CONST RECT *pSourceRect, IDirect3DSurface9 *pDestSurface, CONST RECT *pDestRect, D3DTEXTUREFILTERTYPE Filter )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	MetalTexImpl *src = GetSurfImpl( pSourceSurface );
	MetalTexImpl *dst = GetSurfImpl( pDestSurface );
	if ( !impl || !impl->backend || !src || !dst || !src->backendTex || !dst->backendTex ) return D3DERR_INVALIDCALL;

	int srcFace = static_cast<MetalSurfaceWrapper *>( pSourceSurface )->m_face;
	int srcMip = static_cast<MetalSurfaceWrapper *>( pSourceSurface )->m_mip;
	int dstFace = static_cast<MetalSurfaceWrapper *>( pDestSurface )->m_face;
	int dstMip = static_cast<MetalSurfaceWrapper *>( pDestSurface )->m_mip;

	uint32_t sw = std::max( 1u, src->width >> srcMip );
	uint32_t sh = std::max( 1u, src->height >> srcMip );
	uint32_t dw = std::max( 1u, dst->width >> dstMip );
	uint32_t dh = std::max( 1u, dst->height >> dstMip );

	RECT sr = pSourceRect ? *pSourceRect : RECT{ 0, 0, (int)sw, (int)sh };
	RECT dr = pDestRect ? *pDestRect : RECT{ 0, 0, (int)dw, (int)dh };

	togl_metal::StretchRectBackend(
		impl->backend,
		src->backendTex, (uint32_t)srcFace, (uint32_t)srcMip, sr.left, sr.top, sr.right, sr.bottom,
		dst->backendTex, (uint32_t)dstFace, (uint32_t)dstMip, dr.left, dr.top, dr.right, dr.bottom,
		Filter != D3DTEXF_POINT );
	int dstSliceIdx = dstFace * (int)dst->levels + dstMip;
	if ( dstSliceIdx >= 0 && dstSliceIdx < (int)dst->locks.size() )
		dst->locks[dstSliceIdx].backingValid = false;
	return S_OK;
}

// -----------------------------------------------------------------------------
// Shaders
// -----------------------------------------------------------------------------

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::CreatePixelShader( CONST DWORD *pFunction, IDirect3DPixelShader9 **ppShader, const char *pShaderName, char *debugLabel, const uint32 *pCentroidMask )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !impl->backend || !pFunction || !ppShader ) return D3DERR_INVALIDCALL;

	DX9ShaderMetadata meta;
	std::string errStr;
	uint32_t cmask = pCentroidMask ? *pCentroidMask : 0u;
	if ( !TranslateDX9ToMSL( pFunction, 0, cmask, debugLabel ? debugLabel : pShaderName, &meta, &errStr ) )
	{
		Warning( "DX9->MSL PS translation failed (%s): %s\n", pShaderName ? pShaderName : "?", errStr.c_str() );
		return E_FAIL;
	}

	// Pre-compile Metal library asynchronously in background worker threads so
	// first-draw combos are ready without stalling the render thread.
	auto job = std::make_shared<MetalShaderJob>();
	job->backend = impl->backend;
	job->mslSource = std::move( meta.mslSource );
	job->meta = meta;
	job->isVertex = false;
	if ( pShaderName ) job->name = pShaderName;

	MetalShaderImpl *sImpl = new MetalShaderImpl();
	sImpl->backendShader = nullptr;
	sImpl->job = job;
	sImpl->isVertex = false;
	sImpl->compileAttempted = false;
	sImpl->meta = std::move( meta );
	if ( pShaderName ) sImpl->name = pShaderName;
	if ( debugLabel ) sImpl->debugLabel = debugLabel;
	impl->shaderPool.Enqueue( job );

	MetalPSWrapper *wrap = new MetalPSWrapper();
	wrap->m_device = this;
	wrap->m_restype = (D3DRESOURCETYPE)0;
	wrap->m_pixProgram = nullptr;
	wrap->m_pixHighWater = sImpl->meta.maxConstF;
	wrap->m_pixSamplerMask = sImpl->meta.samplerMask;
	uint32_t stypes = 0;
	for ( int i = 0; i < 16; ++i )
		stypes |= ( (uint32_t)( sImpl->meta.samplerTypes[i] & 0x3u ) << ( i * 2 ) );
	wrap->m_pixSamplerTypes = stypes;
	wrap->impl = sImpl;

	*ppShader = wrap;
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::SetPixelShaderNonInline( IDirect3DPixelShader9 *pShader )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl ) return D3DERR_INVALIDCALL;
	impl->ps = pShader;
	m_pixelShader = pShader;
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::SetPixelShaderConstantFNonInline( UINT StartRegister, CONST float *pConstantData, UINT Vector4fCount )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !pConstantData || StartRegister + Vector4fCount > 256 ) return D3DERR_INVALIDCALL;
	memcpy( &impl->psUniforms.c[StartRegister][0], pConstantData, Vector4fCount * 16 );
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::SetPixelShaderConstantB( UINT StartRegister, CONST BOOL *pConstantData, UINT BoolCount )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !pConstantData ) return D3DERR_INVALIDCALL;
	for ( UINT i = 0; i < BoolCount && StartRegister + i < 16; ++i )
	{
		uint32_t bit = 1u << ( StartRegister + i );
		if ( pConstantData[i] ) impl->psUniforms.b |= bit;
		else impl->psUniforms.b &= ~bit;
	}
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::SetPixelShaderConstantI( UINT StartRegister, CONST int *pConstantData, UINT Vector4iCount )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !pConstantData || StartRegister + Vector4iCount > 16 ) return D3DERR_INVALIDCALL;
	memcpy( &impl->psUniforms.i[StartRegister][0], pConstantData, Vector4iCount * 16 );
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::CreateVertexShader( CONST DWORD *pFunction, IDirect3DVertexShader9 **ppShader, const char *pShaderName, char *debugLabel )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !impl->backend || !pFunction || !ppShader ) return D3DERR_INVALIDCALL;

	DX9ShaderMetadata meta;
	std::string errStr;
	if ( !TranslateDX9ToMSL( pFunction, 0, 0, debugLabel ? debugLabel : pShaderName, &meta, &errStr ) )
	{
		Warning( "DX9->MSL VS translation failed (%s): %s\n", pShaderName ? pShaderName : "?", errStr.c_str() );
		return E_FAIL;
	}

	// Pre-compile Metal library asynchronously in background worker threads.
	auto job = std::make_shared<MetalShaderJob>();
	job->backend = impl->backend;
	job->mslSource = std::move( meta.mslSource );
	job->meta = meta;
	job->isVertex = true;
	if ( pShaderName ) job->name = pShaderName;

	MetalShaderImpl *sImpl = new MetalShaderImpl();
	sImpl->backendShader = nullptr;
	sImpl->job = job;
	sImpl->isVertex = true;
	sImpl->compileAttempted = false;
	sImpl->meta = std::move( meta );
	if ( pShaderName ) sImpl->name = pShaderName;
	if ( debugLabel ) sImpl->debugLabel = debugLabel;
	impl->shaderPool.Enqueue( job );

	MetalVSWrapper *wrap = new MetalVSWrapper();
	wrap->m_device = this;
	wrap->m_restype = (D3DRESOURCETYPE)0;
	wrap->m_vtxProgram = nullptr;
	wrap->m_vtxHighWater = sImpl->meta.maxConstF;
	wrap->m_vtxHighWaterBone = sImpl->meta.maxConstBone;
	memcpy( wrap->m_vtxAttribMap, sImpl->meta.vtxAttribMap, 16 );
	uint32_t maxAttr = 0;
	for ( int i = 0; i < 16; ++i )
		if ( sImpl->meta.vtxAttribMask & ( 1u << i ) ) maxAttr = (uint32_t)( i + 1 );
	wrap->m_maxVertexAttrs = maxAttr;
	wrap->impl = sImpl;

	*ppShader = wrap;
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::SetVertexShaderNonInline( IDirect3DVertexShader9 *pShader )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl ) return D3DERR_INVALIDCALL;
	impl->vs = pShader;
	m_vertexShader = pShader;
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::SetVertexShaderConstantFNonInline( UINT StartRegister, CONST float *pConstantData, UINT Vector4fCount )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !pConstantData || StartRegister + Vector4fCount > 256 ) return D3DERR_INVALIDCALL;
	memcpy( &impl->vsUniforms.c[StartRegister][0], pConstantData, Vector4fCount * 16 );
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::SetVertexShaderConstantBNonInline( UINT StartRegister, CONST BOOL *pConstantData, UINT BoolCount )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !pConstantData ) return D3DERR_INVALIDCALL;
	for ( UINT i = 0; i < BoolCount && StartRegister + i < 16; ++i )
	{
		uint32_t bit = 1u << ( StartRegister + i );
		if ( pConstantData[i] ) impl->vsUniforms.b |= bit;
		else impl->vsUniforms.b &= ~bit;
	}
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::SetVertexShaderConstantINonInline( UINT StartRegister, CONST int *pConstantData, UINT Vector4iCount )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !pConstantData || StartRegister + Vector4iCount > 16 ) return D3DERR_INVALIDCALL;
	memcpy( &impl->vsUniforms.i[StartRegister][0], pConstantData, Vector4iCount * 16 );
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::LinkShaderPair( IDirect3DVertexShader9 *vs, IDirect3DPixelShader9 *ps )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !vs || !ps ) return D3DERR_INVALIDCALL;
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::QueryShaderPair( int index, GLMShaderPairInfo *infoOut )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !infoOut ) return D3DERR_INVALIDCALL;
	memset( infoOut, 0, sizeof( *infoOut ) );
	if ( index < 0 || index >= (int)impl->linkedPairs.size() )
	{
		infoOut->m_status = -1;
		return S_OK;
	}
	const auto &rec = impl->linkedPairs[index];
	infoOut->m_status = 1;
	snprintf( infoOut->m_vsName, sizeof( infoOut->m_vsName ), "%s", rec.vsName.c_str() );
	snprintf( infoOut->m_psName, sizeof( infoOut->m_psName ), "%s", rec.psName.c_str() );
	infoOut->m_vsStaticIndex = rec.vsStatic;
	infoOut->m_vsDynamicIndex = rec.vsDynamic;
	infoOut->m_psStaticIndex = rec.psStatic;
	infoOut->m_psDynamicIndex = rec.psDynamic;
	return S_OK;
}

// -----------------------------------------------------------------------------
// Buffers, Declarations & State
// -----------------------------------------------------------------------------

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::CreateVertexDeclaration( CONST D3DVERTEXELEMENT9 *pVertexElements, IDirect3DVertexDeclaration9 **ppDecl )
{
	if ( !pVertexElements || !ppDecl ) return D3DERR_INVALIDCALL;
	MetalVertDeclWrapper *decl = new MetalVertDeclWrapper();
	decl->m_device = this;
	decl->m_elemCount = 0;
	memset( decl->m_elements, 0, sizeof( decl->m_elements ) );
	memset( decl->m_VertexAttribDescToStreamIndex, 0xFF, sizeof( decl->m_VertexAttribDescToStreamIndex ) );

	uint64_t h = 14695981039346656037ULL;
	for ( uint i = 0; i < MAX_D3DVERTEXELEMENTS; ++i )
	{
		if ( pVertexElements[i].Stream == 0xFF || pVertexElements[i].Type == D3DDECLTYPE_UNUSED )
			break;
		decl->m_elements[i].m_dxdecl = pVertexElements[i];
		uint8_t key = (uint8_t)( ( ( pVertexElements[i].Usage & 0xFu ) << 4 ) | ( pVertexElements[i].UsageIndex & 0xFu ) );
		decl->m_VertexAttribDescToStreamIndex[key] = (uint8_t)i;
		decl->m_elemCount++;

		const uint8_t *raw = (const uint8_t *)&pVertexElements[i];
		for ( size_t b = 0; b < sizeof( D3DVERTEXELEMENT9 ); ++b )
		{
			h ^= raw[b];
			h *= 1099511628211ULL;
		}
	}
	decl->declHash = h;
	*ppDecl = decl;
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::SetVertexDeclarationNonInline( IDirect3DVertexDeclaration9 *pDecl )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl ) return D3DERR_INVALIDCALL;
	impl->vertDecl = pDecl;
	m_pVertDecl = pDecl;
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::SetFVF( DWORD FVF ) { (void)FVF; return S_OK; }
HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::GetFVF( DWORD *pFVF ) { if ( pFVF ) *pFVF = 0; return S_OK; }

HRESULT IDirect3DDevice9::CreateVertexBuffer( UINT Length, DWORD Usage, DWORD FVF, D3DPOOL Pool, IDirect3DVertexBuffer9 **ppVertexBuffer, VD3DHANDLE *pSharedHandle )
{
	(void)pSharedHandle;
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !impl->backend || !ppVertexBuffer || Length == 0 ) return D3DERR_INVALIDCALL;

	bool dyn = ( Usage & D3DUSAGE_DYNAMIC ) != 0;
	togl_metal::BackendBuffer *bb = togl_metal::CreateBackendBuffer( impl->backend, Length, dyn );
	if ( !bb ) return E_OUTOFMEMORY;

	MetalBufferImpl *bImpl = new MetalBufferImpl();
	bImpl->backendBuf = bb;
	bImpl->isDynamic = dyn;
	bImpl->isIndex = false;
	bImpl->size = Length;

	MetalVBWrapper *vb = new MetalVBWrapper();
	vb->m_device = this;
	vb->m_restype = D3DRTYPE_VERTEXBUFFER;
	vb->m_ctx = m_ctx;
	vb->m_vtxBuffer = nullptr;
	vb->m_vtxDesc.Format = D3DFMT_VERTEXDATA;
	vb->m_vtxDesc.Type = D3DRTYPE_VERTEXBUFFER;
	vb->m_vtxDesc.Usage = Usage;
	vb->m_vtxDesc.Pool = Pool;
	vb->m_vtxDesc.Size = Length;
	vb->m_vtxDesc.FVF = FVF;
	vb->impl = bImpl;
	*ppVertexBuffer = vb;
	return S_OK;
}

HRESULT IDirect3DDevice9::SetStreamSourceNonInline( UINT StreamNumber, IDirect3DVertexBuffer9 *pStreamData, UINT OffsetInBytes, UINT Stride )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || StreamNumber >= D3D_MAX_STREAMS ) return D3DERR_INVALIDCALL;
	impl->streams[StreamNumber].m_vtxBuffer = pStreamData;
	impl->streams[StreamNumber].m_offset = pStreamData ? OffsetInBytes : 0;
	impl->streams[StreamNumber].m_stride = pStreamData ? Stride : 0;
	m_streams[StreamNumber] = impl->streams[StreamNumber];
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::CreateIndexBuffer( UINT Length, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DIndexBuffer9 **ppIndexBuffer, VD3DHANDLE *pSharedHandle )
{
	(void)pSharedHandle;
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !impl->backend || !ppIndexBuffer || Length == 0 ) return D3DERR_INVALIDCALL;

	bool dyn = ( Usage & D3DUSAGE_DYNAMIC ) != 0;
	togl_metal::BackendBuffer *bb = togl_metal::CreateBackendBuffer( impl->backend, Length, dyn );
	if ( !bb ) return E_OUTOFMEMORY;

	MetalBufferImpl *bImpl = new MetalBufferImpl();
	bImpl->backendBuf = bb;
	bImpl->isDynamic = dyn;
	bImpl->isIndex = true;
	bImpl->size = Length;

	MetalIBWrapper *ib = new MetalIBWrapper();
	ib->m_device = this;
	ib->m_restype = D3DRTYPE_INDEXBUFFER;
	ib->m_ctx = m_ctx;
	ib->m_idxBuffer = nullptr;
	ib->m_idxDesc.Format = Format;
	ib->m_idxDesc.Type = D3DRTYPE_INDEXBUFFER;
	ib->m_idxDesc.Usage = Usage;
	ib->m_idxDesc.Pool = Pool;
	ib->m_idxDesc.Size = Length;
	ib->impl = bImpl;
	*ppIndexBuffer = ib;
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::SetIndicesNonInline( IDirect3DIndexBuffer9 *pIndexData )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl ) return D3DERR_INVALIDCALL;
	impl->indexBuf = pIndexData;
	m_indices.m_idxBuffer = pIndexData;
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::SetRenderState( D3DRENDERSTATETYPE State, DWORD Value )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl ) return D3DERR_INVALIDCALL;
	if ( (uint32_t)State < 256 )
		impl->rs[State] = Value;
	if ( State == D3DRS_SCISSORTESTENABLE )
	{
		impl->scissorEnabled = ( Value != 0 );
		SyncBackendScissor( impl );
	}
	else if ( State == D3DRS_CLIPPLANEENABLE )
	{
		impl->vsUniforms.clipPlaneMask = Value & 0x3Fu;
	}
	else if ( State == D3DRS_ALPHATESTENABLE )
	{
		impl->psUniforms.alphaTestEnable = ( Value != 0 ) ? 1u : 0u;
	}
	else if ( State == D3DRS_ALPHAFUNC )
	{
		impl->psUniforms.alphaFunc = Value;
	}
	else if ( State == D3DRS_ALPHAREF )
	{
		impl->psUniforms.alphaRef = ( Value & 0xFFu ) / 255.0f;
	}
	else if ( State == D3DRS_SRGBWRITEENABLE )
	{
		impl->psUniforms.srgbWriteEnable = ( Value != 0 ) ? 1u : 0u;
	}
	else if ( (uint32_t)State == 210u )
	{
		if ( impl->backend )
			togl_metal::SetBackendVSync( impl->backend, Value != D3DPRESENT_INTERVAL_IMMEDIATE );
	}
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::SetSamplerStateNonInline( DWORD Sampler, D3DSAMPLERSTATETYPE Type, DWORD Value )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	bool isVS = ( Sampler >= D3DVERTEXTEXTURESAMPLER0 && Sampler < D3DVERTEXTEXTURESAMPLER0 + MetalDeviceImpl::kMaxVertexSamplers );
	if ( !impl || ( !isVS && Sampler >= GLM_SAMPLER_COUNT ) ) return D3DERR_INVALIDCALL;
	auto &s = isVS ? impl->vertexSamplers[Sampler - D3DVERTEXTEXTURESAMPLER0] : impl->samplers[Sampler];
	switch ( Type )
	{
	case D3DSAMP_ADDRESSU:      s.addressU = Value; break;
	case D3DSAMP_ADDRESSV:      s.addressV = Value; break;
	case D3DSAMP_ADDRESSW:      s.addressW = Value; break;
	case D3DSAMP_BORDERCOLOR:   s.borderColor = Value; break;
	case D3DSAMP_MAGFILTER:     s.magFilter = Value; break;
	case D3DSAMP_MINFILTER:     s.minFilter = Value; break;
	case D3DSAMP_MIPFILTER:     s.mipFilter = Value; break;
	case D3DSAMP_MAXMIPLEVEL:   s.maxMipLevel = Value; break;
	case D3DSAMP_MAXANISOTROPY: s.maxAniso = Value; break;
	case D3DSAMP_SRGBTEXTURE:   s.srgb = ( Value != 0 ); break;
	case D3DSAMP_SHADOWFILTER:
	{
		if ( !isVS )
		{
			uint32_t bit = 1u << Sampler;
			if ( Value ) impl->psUniforms.shadowSamplerMask |= bit;
			else impl->psUniforms.shadowSamplerMask &= ~bit;
		}
		break;
	}
	default: break;
	}
	return S_OK;
}

void TOGLMETHODCALLTYPE IDirect3DDevice9::SetSamplerStatesNonInline( DWORD Sampler, DWORD AddressU, DWORD AddressV, DWORD AddressW, DWORD MinFilter, DWORD MagFilter, DWORD MipFilter )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	bool isVS = ( Sampler >= D3DVERTEXTEXTURESAMPLER0 && Sampler < D3DVERTEXTEXTURESAMPLER0 + MetalDeviceImpl::kMaxVertexSamplers );
	if ( !impl || ( !isVS && Sampler >= GLM_SAMPLER_COUNT ) ) return;
	auto &s = isVS ? impl->vertexSamplers[Sampler - D3DVERTEXTEXTURESAMPLER0] : impl->samplers[Sampler];
	s.addressU = AddressU;
	s.addressV = AddressV;
	s.addressW = AddressW;
	s.minFilter = MinFilter;
	s.magFilter = MagFilter;
	s.mipFilter = MipFilter;
}

// -----------------------------------------------------------------------------
// Drawing
// -----------------------------------------------------------------------------

static void GatherBoundTextures( MetalDeviceImpl *impl, togl_metal::BackendTexture *texs[16], togl_metal::BackendTexture *vtexs[MetalDeviceImpl::kMaxVertexSamplers] )
{
	for ( int i = 0; i < 16; ++i )
	{
		MetalTexImpl *ti = GetTexImpl( impl->textures[i] );
		texs[i] = ti ? ti->backendTex : nullptr;
	}
	for ( int i = 0; i < MetalDeviceImpl::kMaxVertexSamplers; ++i )
	{
		MetalTexImpl *ti = GetTexImpl( impl->vertexTextures[i] );
		vtexs[i] = ti ? ti->backendTex : nullptr;
	}
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::DrawPrimitive( D3DPRIMITIVETYPE PrimitiveType, UINT StartVertex, UINT PrimitiveCount )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !impl->backend || PrimitiveCount == 0 ) return S_OK;

	togl_metal::PipelineStateDesc psoDesc;
	std::vector<togl_metal::VertexAttribBinding> attribs;
	uint32_t strides[4] = {};
	if ( !BuildDrawState( impl, psoDesc, attribs, strides ) )
		return S_OK;

	togl_metal::BackendBuffer *vbs[4] = {};
	uint32_t vbOffs[4] = {};
	for ( int s = 0; s < 4; ++s )
	{
		if ( impl->streams[s].m_vtxBuffer )
		{
			MetalBufferImpl *bi = static_cast<MetalVBWrapper *>( impl->streams[s].m_vtxBuffer )->impl;
			vbs[s] = bi ? bi->backendBuf : nullptr;
			vbOffs[s] = impl->streams[s].m_offset;
		}
	}

	togl_metal::BackendTexture *texs[16] = {};
	togl_metal::BackendTexture *vtexs[MetalDeviceImpl::kMaxVertexSamplers] = {};
	GatherBoundTextures( impl, texs, vtexs );

	togl_metal::DrawBackendPrimitive(
		impl->backend, psoDesc, impl->vsUniforms, impl->psUniforms,
		vbs, vbOffs, texs, impl->samplers, vtexs, impl->vertexSamplers, (uint32_t)PrimitiveType, StartVertex, PrimitiveCount );
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::DrawIndexedPrimitive( D3DPRIMITIVETYPE PrimitiveType, INT BaseVertexIndex, UINT MinVertexIndex, UINT NumVertices, UINT startIndex, UINT primCount )
{
	(void)MinVertexIndex; (void)NumVertices;
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !impl->backend || primCount == 0 || !impl->indexBuf ) return S_OK;

	MetalBufferImpl *ibImpl = static_cast<MetalIBWrapper *>( impl->indexBuf )->impl;
	if ( !ibImpl || !ibImpl->backendBuf ) return S_OK;

	togl_metal::PipelineStateDesc psoDesc;
	std::vector<togl_metal::VertexAttribBinding> attribs;
	uint32_t strides[4] = {};
	if ( !BuildDrawState( impl, psoDesc, attribs, strides ) )
		return S_OK;

	togl_metal::BackendBuffer *vbs[4] = {};
	uint32_t vbOffs[4] = {};
	for ( int s = 0; s < 4; ++s )
	{
		if ( impl->streams[s].m_vtxBuffer )
		{
			MetalBufferImpl *bi = static_cast<MetalVBWrapper *>( impl->streams[s].m_vtxBuffer )->impl;
			vbs[s] = bi ? bi->backendBuf : nullptr;
			vbOffs[s] = impl->streams[s].m_offset;
		}
	}

	togl_metal::BackendTexture *texs[16] = {};
	togl_metal::BackendTexture *vtexs[MetalDeviceImpl::kMaxVertexSamplers] = {};
	GatherBoundTextures( impl, texs, vtexs );

	bool index32 = ( impl->indexBuf->m_idxDesc.Format == D3DFMT_INDEX32 );
	togl_metal::DrawBackendIndexedPrimitive(
		impl->backend, psoDesc, impl->vsUniforms, impl->psUniforms,
		vbs, vbOffs, ibImpl->backendBuf, index32, texs, impl->samplers, vtexs, impl->vertexSamplers,
		(uint32_t)PrimitiveType, BaseVertexIndex, startIndex, primCount );
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::DrawIndexedPrimitiveUP( D3DPRIMITIVETYPE PrimitiveType, UINT MinVertexIndex, UINT NumVertices, UINT PrimitiveCount, CONST void *pIndexData, D3DFORMAT IndexDataFormat, CONST void *pVertexStreamZeroData, UINT VertexStreamZeroStride )
{
	(void)MinVertexIndex;
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !impl->backend || PrimitiveCount == 0 || !pIndexData || !pVertexStreamZeroData ) return S_OK;

	D3DStreamDesc savedStream0 = impl->streams[0];
	impl->streams[0].m_vtxBuffer = nullptr;
	impl->streams[0].m_offset = 0;
	impl->streams[0].m_stride = VertexStreamZeroStride;

	togl_metal::PipelineStateDesc psoDesc;
	std::vector<togl_metal::VertexAttribBinding> attribs;
	uint32_t strides[4] = {};
	bool ok = BuildDrawState( impl, psoDesc, attribs, strides );
	impl->streams[0] = savedStream0;
	if ( !ok )
		return S_OK;

	togl_metal::BackendTexture *texs[16] = {};
	togl_metal::BackendTexture *vtexs[MetalDeviceImpl::kMaxVertexSamplers] = {};
	GatherBoundTextures( impl, texs, vtexs );

	bool index32 = ( IndexDataFormat == D3DFMT_INDEX32 );
	togl_metal::DrawBackendIndexedPrimitiveUP(
		impl->backend, psoDesc, impl->vsUniforms, impl->psUniforms,
		pVertexStreamZeroData, NumVertices, VertexStreamZeroStride, pIndexData, index32,
		texs, impl->samplers, vtexs, impl->vertexSamplers, (uint32_t)PrimitiveType, PrimitiveCount );
	return S_OK;
}

// -----------------------------------------------------------------------------
// Misc Device Methods
// -----------------------------------------------------------------------------

BOOL TOGLMETHODCALLTYPE IDirect3DDevice9::ShowCursor( BOOL bShow ) { (void)bShow; return TRUE; }
HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::ValidateDevice( DWORD *pNumPasses ) { if ( pNumPasses ) *pNumPasses = 1; return S_OK; }
HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::SetMaterial( CONST D3DMATERIAL9 *pMaterial ) { (void)pMaterial; return S_OK; }
HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::LightEnable( DWORD Index, BOOL Enable ) { (void)Index; (void)Enable; return S_OK; }

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::SetScissorRect( CONST RECT *pRect )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !pRect ) return D3DERR_INVALIDCALL;
	impl->scissorRect = *pRect;
	SyncBackendScissor( impl );
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::CreateQuery( D3DQUERYTYPE Type, IDirect3DQuery9 **ppQuery )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !impl->backend || !ppQuery ) return D3DERR_INVALIDCALL;

	togl_metal::BackendQuery *bq = togl_metal::CreateBackendQuery( impl->backend, Type == D3DQUERYTYPE_OCCLUSION );
	if ( !bq ) return E_OUTOFMEMORY;

	MetalQueryImpl *qImpl = new MetalQueryImpl();
	qImpl->backendQuery = bq;
	qImpl->type = Type;

	MetalQueryWrapper *q = new MetalQueryWrapper();
	q->m_device = this;
	q->m_restype = (D3DRESOURCETYPE)0;
	q->m_type = Type;
	q->m_ctx = m_ctx;
	q->m_query = nullptr;
	q->impl = qImpl;
	*ppQuery = q;
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::GetDeviceCaps( D3DCAPS9 *pCaps )
{
	MetalD3D9Wrapper tmp;
	tmp.hasMetal = togl_metal::HasMetalDevice();
	return tmp.GetDeviceCaps( 0, D3DDEVTYPE_HAL, pCaps );
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::TestCooperativeLevel() { return S_OK; }
HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::EvictManagedResources() { return S_OK; }
HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::SetLight( DWORD Index, CONST D3DLIGHT9 *pLight ) { (void)Index; (void)pLight; return S_OK; }
void TOGLMETHODCALLTYPE IDirect3DDevice9::SetGammaRamp( UINT iSwapChain, DWORD Flags, CONST D3DGAMMARAMP *pRamp )
{
	(void)iSwapChain; (void)Flags;
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !impl->backend || !pRamp ) return;
	togl_metal::SetBackendGammaRamp( impl->backend, pRamp->red, pRamp->green, pRamp->blue );
}
void TOGLMETHODCALLTYPE IDirect3DDevice9::SaveGLState() {}
void TOGLMETHODCALLTYPE IDirect3DDevice9::RestoreGLState() {}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::SetClipPlane( DWORD Index, CONST float *pPlane )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( !impl || !pPlane || Index >= 6 ) return D3DERR_INVALIDCALL;
	memcpy( &impl->vsUniforms.clipPlanes[Index][0], pPlane, 16 );
	return S_OK;
}

HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::SetTransform( D3DTRANSFORMSTATETYPE State, CONST D3DMATRIX *pMatrix ) { (void)State; (void)pMatrix; return S_OK; }
HRESULT TOGLMETHODCALLTYPE IDirect3DDevice9::SetTextureStageState( DWORD Stage, D3DTEXTURESTAGESTATETYPE Type, DWORD Value ) { (void)Stage; (void)Type; (void)Value; return S_OK; }

void TOGLMETHODCALLTYPE IDirect3DDevice9::AcquireThreadOwnership()
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( impl )
	{
		impl->ownerThreadId = ThreadGetCurrentId();
		*(DWORD *)( impl->glmContextStorage + offsetof( GLMContext, m_nCurOwnerThreadId ) ) = impl->ownerThreadId;
	}
}

void TOGLMETHODCALLTYPE IDirect3DDevice9::ReleaseThreadOwnership()
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( impl )
	{
		impl->ownerThreadId = 0;
		*(DWORD *)( impl->glmContextStorage + offsetof( GLMContext, m_nCurOwnerThreadId ) ) = 0;
	}
}

void TOGLMETHODCALLTYPE IDirect3DDevice9::SetMaxUsedVertexShaderConstantsHintNonInline( uint nMaxReg )
{
	MetalDeviceImpl *impl = GetDevImpl( this );
	if ( impl ) impl->maxUsedVSConstantsHint = nMaxReg;
}

void IDirect3DDevice9::DumpStatsToConsole( const CCommand *pArgs ) { (void)pArgs; }
#if GLMDEBUG
void IDirect3DDevice9::DumpTextures( const CCommand *pArgs ) { (void)pArgs; }
#endif
