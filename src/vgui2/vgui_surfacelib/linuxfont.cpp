//========= Copyright 1996-2005, Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================//


#include "vgui_surfacelib/linuxfont.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#ifdef OSX
#include <malloc/malloc.h>
#else
#include <malloc.h>
#endif
#include <tier0/dbg.h>
#include <tier0/icommandline.h>
#include <vgui/isurface.h>
#ifdef OSX
#include <unistd.h>
#endif
#include <utlbuffer.h>
#include <fontconfig/fontconfig.h>
#include <freetype/ftbitmap.h>
#include "materialsystem/imaterialsystem.h"

#include "vgui_surfacelib/fontmanager.h"
#include "fonteffects.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

#define FT_LOAD_FLAGS	0 //$ (FT_LOAD_TARGET_LIGHT)

namespace {

// Freetype uses a lot of fixed float values that are 26.6 splits of a 32 bit word.
// to make it an int, shift down the 6 bits and round up if the high bit of the 6
// bits was set.
inline int32_t FIXED6_2INT(int32_t x)   { return ( (x>>6) + ( (x&0x20) ? (x<0 ? -1 : 1) : 0) ); }
inline float   FIXED6_2FLOAT(int32_t x) { return (float)x / 64.0f; }
inline int32_t INT_2FIXED6(int32_t x)   { return x << 6; }

}

bool CLinuxFont::ms_bSetFriendlyNameCacheLessFunc = false;
CUtlRBTree< CLinuxFont::font_name_entry > CLinuxFont::m_FriendlyNameCache;

//-----------------------------------------------------------------------------
// Purpose: Constructor
//-----------------------------------------------------------------------------
CLinuxFont::CLinuxFont() :
	m_ExtendedABCWidthsCache(256, 0, &ExtendedABCWidthsCacheLessFunc),
	m_ExtendedKernedABCWidthsCache( 256, 0, &ExtendedKernedABCWidthsCacheLessFunc )
{
	m_face = NULL;
#ifdef OSX
	m_cjkFallbackFace = NULL;
	m_wingdingsFace = NULL;
#endif
	m_faceValid = false;
	m_iTall = 0;
	m_iHeight = 0;
	m_iHeightRequested = 0;
	m_iWeight = 0;
	m_iFlags = 0;
	m_iMaxCharWidth = 0;
	m_bAntiAliased = false;
	m_bUnderlined = false;
	m_iBlur = 0;
	m_iScanLines = 0;
	m_bRotary = false;
	m_bAdditive = false;
	if ( !ms_bSetFriendlyNameCacheLessFunc )
	{
		ms_bSetFriendlyNameCacheLessFunc = true;
		SetDefLessFunc( m_FriendlyNameCache );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Destructor
//-----------------------------------------------------------------------------
CLinuxFont::~CLinuxFont()
{
#ifdef OSX
	if ( m_wingdingsFace )
	{
		FT_Done_Face( m_wingdingsFace );
		m_wingdingsFace = NULL;
	}
	if ( m_cjkFallbackFace )
	{
		FT_Done_Face( m_cjkFallbackFace );
		m_cjkFallbackFace = NULL;
	}
#endif
	if( m_faceValid )
	{
		FT_Done_Face( m_face );
		m_face = NULL;
		m_faceValid = false;
	}
}

#ifdef OSX
static bool MacFindExistingFontPath( const char *const *candidates, int count, const char **outPath )
{
	for ( int i = 0; i < count; ++i )
	{
		if ( candidates[i] && access( candidates[i], R_OK ) == 0 )
		{
			*outPath = candidates[i];
			return true;
		}
	}
	return false;
}

static bool MacSelectCJKFont( const char *fontNameHint, const char **outPath, int *outFaceIndex )
{
	const char *lang = CommandLine() ? CommandLine()->ParmValue( "-language", "" ) : "";
	if ( !lang || !lang[0] )
		lang = FontManager().GetLanguage();
	enum { CJK_SC, CJK_TC, CJK_JP, CJK_KR } kind = CJK_SC;

	if ( fontNameHint && fontNameHint[0] )
	{
		if ( Q_stristr( fontNameHint, "PMingLiU" ) || Q_stristr( fontNameHint, "MingLiU" ) ||
		     Q_stristr( fontNameHint, "JhengHei" ) || Q_stristr( fontNameHint, "DFKai" ) ||
		     Q_stristr( fontNameHint, "PingFang TC" ) )
			kind = CJK_TC;
		else if ( Q_stristr( fontNameHint, "Gothic" ) || Q_stristr( fontNameHint, "Meiryo" ) ||
		          Q_stristr( fontNameHint, "Mincho" ) || Q_stristr( fontNameHint, "Hiragino" ) )
			kind = CJK_JP;
		else if ( Q_stristr( fontNameHint, "Gulim" ) || Q_stristr( fontNameHint, "Dotum" ) ||
		          Q_stristr( fontNameHint, "Batang" ) || Q_stristr( fontNameHint, "Malgun" ) ||
		          Q_stristr( fontNameHint, "Apple SD" ) )
			kind = CJK_KR;
		else if ( Q_stristr( fontNameHint, "SimSun" ) || Q_stristr( fontNameHint, "SimHei" ) ||
		          Q_stristr( fontNameHint, "YaHei" ) || Q_stristr( fontNameHint, "FangSong" ) ||
		          Q_stristr( fontNameHint, "KaiTi" ) || Q_stristr( fontNameHint, "PingFang" ) ||
		          Q_stristr( fontNameHint, "STHeiti" ) )
			kind = CJK_SC;
		else if ( !Q_stricmp( lang, "tchinese" ) )
			kind = CJK_TC;
		else if ( !Q_stricmp( lang, "japanese" ) )
			kind = CJK_JP;
		else if ( !Q_stricmp( lang, "korean" ) )
			kind = CJK_KR;
	}
	else
	{
		if ( !Q_stricmp( lang, "tchinese" ) ) kind = CJK_TC;
		else if ( !Q_stricmp( lang, "japanese" ) ) kind = CJK_JP;
		else if ( !Q_stricmp( lang, "korean" ) ) kind = CJK_KR;
	}

	static const char *const kPingFangPaths[] = {
		"/System/Library/PrivateFrameworks/FontServices.framework/Versions/A/Resources/Reserved/PingFangUI.ttc",
		"/System/Library/Fonts/PingFang.ttc",
		"/System/Library/Fonts/STHeiti Medium.ttc",
		"/System/Library/Fonts/Hiragino Sans GB.ttc",
	};
	static const char *const kJapanesePaths[] = {
		"/System/Library/Fonts/\xE3\x83\x92\xE3\x83\xA9\xE3\x82\xAE\xE3\x83\x8E\xE8\xA7\x92\xE3\x82\xB4\xE3\x82\xB7\xE3\x83\x83\xE3\x82\xAF W4.ttc",
		"/System/Library/Fonts/\xE3\x83\x92\xE3\x83\xA9\xE3\x82\xAE\xE3\x83\x8E\xE8\xA7\x92\xE3\x82\xB4\xE3\x82\xB7\xE3\x83\x83\xE3\x82\xAF W3.ttc",
		"/System/Library/PrivateFrameworks/FontServices.framework/Versions/A/Resources/Reserved/PingFangUI.ttc",
	};
	static const char *const kKoreanPaths[] = {
		"/System/Library/Fonts/AppleSDGothicNeo.ttc",
		"/System/Library/PrivateFrameworks/FontServices.framework/Versions/A/Resources/Reserved/PingFangUI.ttc",
	};

	*outFaceIndex = 0;
	if ( kind == CJK_JP )
	{
		return MacFindExistingFontPath( kJapanesePaths, (int)( sizeof( kJapanesePaths ) / sizeof( kJapanesePaths[0] ) ), outPath );
	}
	if ( kind == CJK_KR )
	{
		return MacFindExistingFontPath( kKoreanPaths, (int)( sizeof( kKoreanPaths ) / sizeof( kKoreanPaths[0] ) ), outPath );
	}
	if ( MacFindExistingFontPath( kPingFangPaths, (int)( sizeof( kPingFangPaths ) / sizeof( kPingFangPaths[0] ) ), outPath ) )
	{
		// In PingFangUI.ttc: face 0 = PingFang SC, face 1 = PingFang TC
		*outFaceIndex = ( kind == CJK_TC ) ? 1 : 0;
		return true;
	}
	return false;
}

static bool MacIsWindowsCJKFontName( const char *name )
{
	if ( !name || !name[0] ) return false;
	return Q_stristr( name, "SimSun" ) || Q_stristr( name, "SimHei" ) ||
	       Q_stristr( name, "YaHei" ) || Q_stristr( name, "FangSong" ) ||
	       Q_stristr( name, "KaiTi" ) || Q_stristr( name, "MingLiU" ) ||
	       Q_stristr( name, "JhengHei" ) || Q_stristr( name, "DFKai" ) ||
	       Q_stristr( name, "MS Gothic" ) || Q_stristr( name, "MS PGothic" ) ||
	       Q_stristr( name, "MS Mincho" ) || Q_stristr( name, "Meiryo" ) ||
	       Q_stristr( name, "Yu Gothic" ) || Q_stristr( name, "Gulim" ) ||
	       Q_stristr( name, "Dotum" ) || Q_stristr( name, "Batang" ) ||
	       Q_stristr( name, "Malgun" ) || Q_stristr( name, "PingFang" ) ||
	       Q_stristr( name, "STHeiti" );
}

static inline FT_ULong MapCharForFace( FT_Face face, wchar_t ch )
{
	if ( face && face->charmap && face->charmap->encoding == FT_ENCODING_MS_SYMBOL && ch >= 0 && ch <= 0xFF )
		return (FT_ULong)( 0xF000 | (unsigned int)ch );
	return (FT_ULong)ch;
}

static inline bool IsMarlettScrollArrow( const char *fontName, int flags, wchar_t ch )
{
	return ( ( flags & vgui::ISurface::FONTFLAG_SYMBOL ) != 0 )
		&& fontName && !Q_stricmp( fontName, "Marlett" )
		&& ( ch == L't' || ch == L'u' );
}

FT_Face CLinuxFont::ResolveFaceForChar( wchar_t ch )
{
	if ( !m_face )
		return NULL;

	if ( ( m_iFlags & vgui::ISurface::FONTFLAG_SYMBOL ) && !Q_stricmp( m_szName.String(), "Marlett" ) )
	{
		if ( ch == L'b' )
		{
			if ( !m_wingdingsFace )
			{
				const char *wdPath = "/System/Library/Fonts/Supplemental/Wingdings.ttf";
				if ( access( wdPath, R_OK ) == 0 )
				{
					FT_Error err = FT_New_Face( FontManager().GetFontLibraryHandle(), wdPath, 0, &m_wingdingsFace );
					if ( !err && m_wingdingsFace )
					{
						if ( FT_Select_Charmap( m_wingdingsFace, FT_ENCODING_MS_SYMBOL ) != 0 )
							FT_Select_Charmap( m_wingdingsFace, FT_ENCODING_APPLE_ROMAN );
						int basePx = ( m_iHeightRequested > 0 ) ? m_iHeightRequested : ( ( m_iTall > 0 ) ? m_iTall : 14 );
						int px = MAX( 1, ( basePx * 85 ) / 100 );
						FT_Set_Pixel_Sizes( m_wingdingsFace, 0, px );
					}
					else
					{
						m_wingdingsFace = NULL;
					}
				}
			}
			if ( m_wingdingsFace )
				return m_wingdingsFace;
		}
		return m_face;
	}

	if ( ch <= 0x00FF || FT_Get_Char_Index( m_face, ch ) != 0 )
		return m_face;

	if ( !m_cjkFallbackFace )
	{
		const char *cjkPath = NULL;
		int faceIdx = 0;
		if ( MacSelectCJKFont( m_szName.String(), &cjkPath, &faceIdx ) )
		{
			FT_Error err = FT_New_Face( FontManager().GetFontLibraryHandle(), cjkPath, faceIdx, &m_cjkFallbackFace );
			if ( err && faceIdx != 0 )
			{
				err = FT_New_Face( FontManager().GetFontLibraryHandle(), cjkPath, 0, &m_cjkFallbackFace );
			}
			if ( !err && m_cjkFallbackFace )
			{
				int px = ( m_iHeightRequested > 0 ) ? m_iHeightRequested : ( ( m_iTall > 0 ) ? m_iTall : 14 );
				FT_Set_Pixel_Sizes( m_cjkFallbackFace, 0, px );
			}
			else
			{
				m_cjkFallbackFace = NULL;
			}
		}
	}

	if ( m_cjkFallbackFace && FT_Get_Char_Index( m_cjkFallbackFace, ch ) != 0 )
		return m_cjkFallbackFace;

	return m_face;
}
#endif


//-----------------------------------------------------------------------------
// Purpose: build a map of friendly (char *) name to crazy ATSU bytestream, so we can ask for "Tahoma" and actually load it
//-----------------------------------------------------------------------------
void CLinuxFont::CreateFontList()
{
	if ( m_FriendlyNameCache.Count() > 0 ) 
		return;

	if(!FcInit()) 
		return;
    FcConfig *config;
    FcPattern *pat;
    FcObjectSet *os;
    FcFontSet *fontset;
    int i;
    char *file;
	const char *name;

    config = FcConfigGetCurrent();
    pat = FcPatternCreate();
    os = FcObjectSetCreate();
    FcObjectSetAdd(os, FC_FILE);
    FcObjectSetAdd(os, FC_FULLNAME);
    FcObjectSetAdd(os, FC_FAMILY);
    FcObjectSetAdd(os, FC_SCALABLE);
    fontset = FcFontList(config, pat, os);
    if(!fontset) 
		return;
    for(i = 0; i < fontset->nfont; i++) 
	{
        FcBool scalable;

        if ( FcPatternGetBool(fontset->fonts[i], FC_SCALABLE, 0, &scalable) == FcResultMatch && !scalable )
            continue;

        if ( FcPatternGetString(fontset->fonts[i], FC_FAMILY, 0, (FcChar8**)&name) != FcResultMatch )
			continue;
		if ( FcPatternGetString(fontset->fonts[i], FC_FILE, 0, (FcChar8**)&file) != FcResultMatch )
			continue;
		
		font_name_entry entry;
        entry.m_pchFile = (char *)malloc( Q_strlen(file) + 1 );
        entry.m_pchFriendlyName = (char *)malloc( Q_strlen(name) +1);
        Q_memcpy( entry.m_pchFile, file, Q_strlen(file) + 1 );
        Q_memcpy( entry.m_pchFriendlyName, name, Q_strlen(name) +1);
        m_FriendlyNameCache.Insert( entry );

		// substitute Vera Sans for Tahoma on X
		if ( !V_stricmp( name, "Bitstream Vera Sans" ) )
		{
			name = "Tahoma";
			entry.m_pchFile = (char *)malloc( Q_strlen(file) + 1 );
			entry.m_pchFriendlyName = (char *)malloc( Q_strlen(name) +1);
			Q_memcpy( entry.m_pchFile, file, Q_strlen(file) + 1 );
			Q_memcpy( entry.m_pchFriendlyName, name, Q_strlen(name) +1);
			m_FriendlyNameCache.Insert( entry );

			name = "Verdana";
			entry.m_pchFile = (char *)malloc( Q_strlen(file) + 1 );
			entry.m_pchFriendlyName = (char *)malloc( Q_strlen(name) +1);
			Q_memcpy( entry.m_pchFile, file, Q_strlen(file) + 1 );
			Q_memcpy( entry.m_pchFriendlyName, name, Q_strlen(name) +1);
			m_FriendlyNameCache.Insert( entry );

			name = "Lucidia Console";
			entry.m_pchFile = (char *)malloc( Q_strlen(file) + 1 );
			entry.m_pchFriendlyName = (char *)malloc( Q_strlen(name) +1);
			Q_memcpy( entry.m_pchFile, file, Q_strlen(file) + 1 );
			Q_memcpy( entry.m_pchFriendlyName, name, Q_strlen(name) +1);
			m_FriendlyNameCache.Insert( entry );
		}
    }

    FcFontSetDestroy(fontset);
    FcObjectSetDestroy(os);
    FcPatternDestroy(pat);
}

static FcPattern* FontMatch(const char* type, FcType vtype, const void* value,
                            ...)
{
    va_list ap;
    va_start(ap, value);

    FcPattern* pattern = FcPatternCreate();

    for (;;)
	{
        FcValue fcvalue;
        fcvalue.type = vtype;
        switch (vtype) {
            case FcTypeString:
                fcvalue.u.s = (FcChar8*) value;
                break;
            case FcTypeInteger:
                fcvalue.u.i = (int)(intp) value;
                break;
            default:
                Assert(!"FontMatch unhandled type");
        }
        FcPatternAdd(pattern, type, fcvalue, 0);

        type = va_arg(ap, const char *);
        if (!type)
            break;
        // FcType is promoted to int when passed through ...
        vtype = static_cast<FcType>(va_arg(ap, int));
        value = va_arg(ap, const void *);
    };
    va_end(ap);

    FcConfigSubstitute(0, pattern, FcMatchPattern);
    FcDefaultSubstitute(pattern);

    FcResult result;
    FcPattern* match = FcFontMatch(0, pattern, &result);
    FcPatternDestroy(pattern);

    return match;
}

bool CLinuxFont::CreateFromMemory(const char *windowsFontName, void *data, int datasize, int tall, int weight, int blur, int scanlines, int flags)
{
	// setup font properties
	m_szName = windowsFontName;
	m_iTall = tall;
	m_iWeight = weight;
	m_iFlags = flags;
	m_bAntiAliased = flags & vgui::ISurface::FONTFLAG_ANTIALIAS;
	m_bUnderlined = flags & vgui::ISurface::FONTFLAG_UNDERLINE;
	m_iDropShadowOffset = (flags & vgui::ISurface::FONTFLAG_DROPSHADOW) ? 1 : 0;
	m_iOutlineSize = (flags & vgui::ISurface::FONTFLAG_OUTLINE) ? 1 : 0;
	m_iBlur = blur;
	m_iScanLines = scanlines;
	m_bRotary = flags & vgui::ISurface::FONTFLAG_ROTARY;
	m_bAdditive = flags & vgui::ISurface::FONTFLAG_ADDITIVE;

	// These flags are NYI in Linux right now.
	Assert( !m_bAntiAliased );
	Assert( !m_bUnderlined );
	Assert( !m_bAdditive );

	Assert( !m_faceValid );
	int faceIndex = 0;
#ifdef OSX
	if ( MacIsWindowsCJKFontName( windowsFontName ) )
	{
		const char *cjkPath = NULL;
		MacSelectCJKFont( windowsFontName, &cjkPath, &faceIndex );
	}
#endif
	FT_Error error = FT_New_Memory_Face( FontManager().GetFontLibraryHandle(), (FT_Byte *)data, datasize, faceIndex, &m_face );
	if ( error && faceIndex != 0 )
	{
		error = FT_New_Memory_Face( FontManager().GetFontLibraryHandle(), (FT_Byte *)data, datasize, 0, &m_face );
	}
	if ( error ) 
	{
		// FT_Err_Unknown_File_Format?
		Msg( "FT_New_Memory_Face failed. font:%s error:%d\n", windowsFontName, error );
		return false;
	} 

	if ( m_face->charmap == NULL )
	{
		FT_Error charmapErr = ( m_iFlags & vgui::ISurface::FONTFLAG_SYMBOL )
			? FT_Select_Charmap( m_face, FT_ENCODING_MS_SYMBOL )
			: FT_Select_Charmap( m_face, FT_ENCODING_APPLE_ROMAN );
		if ( charmapErr )
		{
			charmapErr = ( m_iFlags & vgui::ISurface::FONTFLAG_SYMBOL )
				? FT_Select_Charmap( m_face, FT_ENCODING_APPLE_ROMAN )
				: FT_Select_Charmap( m_face, FT_ENCODING_MS_SYMBOL );
		}
		if ( charmapErr )
		{
			FT_Done_Face( m_face );
			m_face = NULL;

			Msg( "Font %s has no valid charmap\n", windowsFontName );
			return false;
		}
	}

	m_iHeightRequested = m_iTall;

	// Loop through until we get a height that is less than or equal to the requested height.
	//  We tried using the BBOX ascender / descender, but it was overly large compared to Windows.
	//  We also tried using the size metrics, but the ascender wasn't high enough and accents were cut off.
	//  Descender from size metrics was too low for fonts with no lower case characters.
	// Compromise: Use ascent from O' and descent from bbox. Diffs on textures indicate this is best choice.
	//  Used these command lines vars and convars to help beyond compare linux and windows:
	//    -precachefontintlchars / -enable_font_bounding_boxes / vgui_spew_fonts / mat_texture_save_fonts

	bool bFirstTimeThrough = true;
	int IncAmount = -1;

	for ( ;; )
	{
		bool SetPixelSizesFailed = false;

		FT_Error error = FT_Set_Pixel_Sizes( m_face, 0, m_iHeightRequested );
		if ( error )
		{
			SetPixelSizesFailed = true;

			// If FT_Set_Pixel_Sizes fails, it should be because we've got a fixed-size font.
			Assert( m_face->face_flags & FT_FACE_FLAG_FIXED_SIZES );
			Assert( !( m_face->face_flags & FT_FACE_FLAG_SCALABLE ) );

			if ( m_face->num_fixed_sizes )
			{
				// Pick width/height of first size.
				int width = m_face->available_sizes[ 0 ].width;
				m_iHeightRequested = m_face->available_sizes[ 0 ].height;

				// Loop through all the other available sizes and find the closest match.
				for ( int i = 1; i < m_face->num_fixed_sizes; i++ )
				{
					if ( ( m_face->available_sizes[ i ].height <= m_iTall ) && 
						( m_face->available_sizes[ i ].height > m_iHeightRequested ) )
					{
						width = m_face->available_sizes[ i ].width;
						m_iHeightRequested = m_face->available_sizes[ i ].height;
					}
				}

				FT_Size_RequestRec req;

				Q_memset( &req, 0, sizeof( req ) );
				req.type           = FT_SIZE_REQUEST_TYPE_REAL_DIM;
				req.width          = INT_2FIXED6( width );
				req.height         = INT_2FIXED6( m_iHeightRequested );
				req.horiResolution = 0;
				req.vertResolution = 0;

				error = FT_Request_Size( m_face, &req );
				if ( error )
				{
					Msg( "FT_Request_Size failed on %s / %s\n",
						 m_face->family_name ? m_face->family_name : "??",
						 m_face->style_name ? m_face->style_name : "??" );
				}
			}
		}

		FT_Pos ascender, descender;

		if( SetPixelSizesFailed )
		{
			// If SetPixelSizesFailed failed, then we've hopefully got a fixed size
			//	font, and we can just use the metrics.
			ascender = m_face->size->metrics.ascender;
			descender = m_face->size->metrics.descender;
		}
		else
		{
			// Full bounding box ascent and descent:
			//   ( a * b ) / 0x10000. y_scale is 16.16.
			//$ ascender = FT_MulFix( m_face->bbox.yMax, m_face->size->metrics.y_scale );
			descender = FT_MulFix( m_face->bbox.yMin, m_face->size->metrics.y_scale );

			// Metrics ascent and descent
			ascender = m_face->size->metrics.ascender;
			//$ descender = m_face->size->metrics.descender;

			// While running with Spanish, the m_face->size->metrics.ascender is less
			// than the bitmap_top for the character.  This makes GetCharRGBA() chop off
			// the top of the O and the accent is skipped.  Complete hack here, but we
			// check for the tallest character we know about (O') and bump up the ascender
			// value if it is greater than what we've currently got.
			if ( m_face->charmap && m_face->charmap->encoding == FT_ENCODING_MS_SYMBOL )
			{
				ascender = FT_MulFix( m_face->bbox.yMax, m_face->size->metrics.y_scale );
			}
			else
			{
				wchar_t ch = 0xd3;
				error = FT_Load_Char( m_face, ch, FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL); 
				if ( !error )
				{
					int glyph_index = FT_Get_Char_Index( m_face, ch );
					error = FT_Load_Glyph( m_face, glyph_index, FT_LOAD_RENDER );
					if ( !error )
					{
						FT_GlyphSlot slot = m_face->glyph;
						FT_Pos ascenderTop = INT_2FIXED6( slot->bitmap_top );

						if( ascenderTop > ascender )
						{
							ascender = ascenderTop;
						}
						else if ( !slot->bitmap.rows || !slot->bitmap.width )
						{
							// We didn't find an O' character in this font: use the full BBox.
							ascender = FT_MulFix( m_face->bbox.yMax, m_face->size->metrics.y_scale );
						}
					}
				}
			}
		}

		m_iAscent = FIXED6_2INT( ascender );

		m_iMaxCharWidth = FIXED6_2INT( m_face->size->metrics.max_advance );

		const int fxpHeight = ascender + -descender + INT_2FIXED6( m_iDropShadowOffset + 2 * m_iOutlineSize );
		m_iHeight = FIXED6_2INT( fxpHeight );

		// If we're exact or we got too small, bail.
		if ( SetPixelSizesFailed || ( m_iHeight == m_iTall ) || ( m_iHeight < 7 ) || ( m_iHeightRequested <= 1 ) )
			break;

		if( bFirstTimeThrough )
		{
			bFirstTimeThrough = false;

			// If we're smaller than requested, start searching up.
			if ( m_iHeight < m_iTall )
				IncAmount = +1;
		}
		else if( IncAmount > 0 )
		{
			// If we're searching up and went too far, drop IncAmount and run down.
			if( m_iHeight > m_iTall )
				IncAmount = -1;
		}
		else if ( m_iHeight <= m_iTall )
		{
			// If the height is less than tall, we're done.
			break;
		}

		m_iHeightRequested += IncAmount;
	}

	m_faceValid = true;
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: Given a font name from windows, match it to the filename and return that.
//-----------------------------------------------------------------------------
char *CLinuxFont::GetFontFileName( const char *windowsFontName, int flags )
{
#ifdef OSX
	if ( !Q_stricmp( windowsFontName, "Marlett" ) )
	{
		char szPath[MAX_PATH];
		if ( FontManager().FileSystem() )
		{
			if ( FontManager().FileSystem()->GetLocalPath( "platform/vgui/fonts/marlett.ttf", szPath, sizeof( szPath ) ) )
				return strdup( szPath );
			if ( FontManager().FileSystem()->GetLocalPath( "vgui/fonts/marlett.ttf", szPath, sizeof( szPath ) ) )
				return strdup( szPath );
		}
		if ( access( "platform/vgui/fonts/marlett.ttf", R_OK ) == 0 )
			return strdup( "platform/vgui/fonts/marlett.ttf" );
	}
	if ( MacIsWindowsCJKFontName( windowsFontName ) )
	{
		const char *cjkPath = NULL;
		int faceIdx = 0;
		if ( MacSelectCJKFont( windowsFontName, &cjkPath, &faceIdx ) && cjkPath )
		{
			return strdup( cjkPath );
		}
	}
#endif
	bool bBold = false;
	const char *pchFontName = windowsFontName;

	if ( !Q_stricmp( pchFontName, "Tahoma" ) )
		pchFontName = "Bitstream Vera Sans";
	else if ( !Q_stricmp( pchFontName, "Arial Black" ) || Q_stristr( pchFontName, "bold" ) )
		bBold = true;

    const int italic = ( flags & vgui::ISurface::FONTFLAG_ITALIC ) ? FC_SLANT_ITALIC : FC_SLANT_ROMAN;
	const int nFcWeight = bBold ? FC_WEIGHT_BOLD : FC_WEIGHT_NORMAL;

    FcPattern *match = FontMatch( FC_FAMILY, FcTypeString, pchFontName,
								  FC_WEIGHT, FcTypeInteger, nFcWeight,
								  FC_SLANT, FcTypeInteger, italic,
								  NULL);
 	if ( !match )
    {
		AssertMsg1( false, "Unable to find font named %s\n", windowsFontName );
        return NULL;
    }
	else
	{
		char *filenameret = NULL;
		FcChar8* filename = NULL;

		if ( FcPatternGetString(match, FC_FILE, 0, &filename) != FcResultMatch )
		{
			AssertMsg1( false, "Unable to find font named %s\n", windowsFontName );
		}
		else
		{
			filenameret = strdup( ( char * )filename );
		}

		FcPatternDestroy( match );
		return filenameret;
	}
}

//-----------------------------------------------------------------------------
// Purpose: writes the char into the specified 32bpp texture
//-----------------------------------------------------------------------------
void CLinuxFont::GetCharRGBA( wchar_t ch, int rgbaWide, int rgbaTall, unsigned char *prgba )
{
	bool bShouldAntialias = m_bAntiAliased;

#ifndef OSX
	// filter out 
	if ( ( ch > 0x00FF ) && !( m_iFlags & vgui::ISurface::FONTFLAG_CUSTOM ) )
	{
		bShouldAntialias = false;
	}
#endif

#ifdef OSX
	FT_Face activeFace = ResolveFaceForChar( ch );
	FT_ULong ftCh = MapCharForFace( activeFace, ch );
#else
	FT_Face activeFace = m_face;
	FT_ULong ftCh = (FT_ULong)ch;
#endif
	if ( !activeFace )
		return;

	FT_Error error = FT_Load_Char( activeFace, ftCh, FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL ); 
	if ( error )
	{
		Msg( "Error in FT_Load_Char: ch:%x error:%x\n", ch, error );
		return;
	}

	int glyph_index = FT_Get_Char_Index( activeFace, ftCh );
	error = FT_Load_Glyph( activeFace, glyph_index, FT_LOAD_RENDER | FT_LOAD_FLAGS );
	if ( error )
	{
		Msg( "Error in FL_Load_Glyph: glyph_index:%d error:%x\n", glyph_index, error );
		return;
	}

	int yBitmapStart = 0;
	FT_GlyphSlot slot = activeFace->glyph;
	int nSkipRows = ( m_iAscent - slot->bitmap_top );
#ifdef OSX
	if ( IsMarlettScrollArrow( m_szName.String(), m_iFlags, ch ) )
	{
		// Center the arrow bitmap inside the cell and counter ScrollBarButton's +/-1 Y text inset.
		nSkipRows = ( rgbaTall - (int)slot->bitmap.rows ) / 2 + ( ch == L't' ? -1 : 1 );
	}
	else if ( activeFace == m_wingdingsFace && nSkipRows > 0 && nSkipRows + (int)slot->bitmap.rows > rgbaTall )
	{
		nSkipRows = MAX( 0, rgbaTall - (int)slot->bitmap.rows );
	}
#endif

	if( nSkipRows < 0 )
	{
		yBitmapStart = -nSkipRows;
		nSkipRows = 0;
	}
	if ( nSkipRows >= rgbaTall )
	{
		Msg( "nSkipRows(%d) > rgbaTall(%d) ch:%d\n", nSkipRows, rgbaTall, ch );
		return;
	}

	if ( activeFace->glyph->bitmap.width == 0 )
	{
		if ( ch > 32 && ch != 0x00A0 )
		{
			DevMsg( "m_face->glyph->bitmap.width is 0 for ch:%d %s\n", ch, activeFace->family_name ? activeFace->family_name : "??" );
		}
		return;
	}

	FT_Bitmap bitmap;
	FT_Library ftLibrary = FontManager().GetFontLibraryHandle();

	FT_Bitmap_New( &bitmap );

	error = FT_Bitmap_Convert( ftLibrary, &activeFace->glyph->bitmap, &bitmap, 1 );
	if( error == 0 )
	{
		uint32 alpha_scale = 1;
		int Width = Min( (unsigned int)rgbaWide, bitmap.width );
		unsigned char *rgba = prgba + ( nSkipRows * rgbaWide * 4 );

		switch( activeFace->glyph->bitmap.pixel_mode )
		{
		case FT_PIXEL_MODE_MONO: // 8-bit per pixel bitmap
			alpha_scale *= 256;
			break;
		case FT_PIXEL_MODE_GRAY2: // 2-bit per pixel bitmap
			alpha_scale *= 64;
			break;
		case FT_PIXEL_MODE_GRAY4: // 4-bit per pixel bitmap
			alpha_scale *= 16;
			break;
		}

		/* now draw to our target surface */
		for ( int y = yBitmapStart; y < MIN( bitmap.rows, rgbaTall - nSkipRows ); y++ )
		{
			for ( int x = 0; x < Width; x++ )
			{
				int rgbaOffset = 4 * ( x + m_iBlur ); // +(rgbaTall-y-1)*rgbaWide*4
				uint32 alpha = Min( 255U, alpha_scale * bitmap.buffer[ x + y * bitmap.pitch ] );

				rgba[ rgbaOffset + 0 ] =  255;
				rgba[ rgbaOffset + 1 ] =  255;
				rgba[ rgbaOffset + 2 ] =  255;
				rgba[ rgbaOffset + 3 ] =  alpha;
			}
			rgba += ( rgbaWide * 4 );
		}

		// apply requested effects in specified order
		ApplyDropShadowToTexture( rgbaWide, rgbaTall, prgba, m_iDropShadowOffset );
		ApplyOutlineToTexture( rgbaWide, rgbaTall, prgba, m_iOutlineSize );
		ApplyGaussianBlurToTexture( rgbaWide, rgbaTall, prgba, m_iBlur );
		ApplyScanlineEffectToTexture( rgbaWide, rgbaTall, prgba, m_iScanLines );
		ApplyRotaryEffectToTexture( rgbaWide, rgbaTall, prgba, m_bRotary );
	}
	else
	{
		Msg( "FT_Bitmap_Convert failed: %d on %s\n", error, m_face->family_name ? m_face->family_name : "??" );
	}

	FT_Bitmap_Done( ftLibrary, &bitmap );
}

bool CLinuxFont::HasChar( wchar_t wch )
{
#ifdef OSX
	FT_Face activeFace = ResolveFaceForChar( wch );
	return activeFace && ( FT_Get_Char_Index( activeFace, MapCharForFace( activeFace, wch ) ) != 0 );
#else
	return FT_Get_Char_Index( m_face, wch ) != 0;
#endif
}

void CLinuxFont::GetKernedCharWidth( wchar_t ch, wchar_t chBefore, wchar_t chAfter, float &wide, float &abcA, float &abcC )
{
	abcA = abcC = wide = 0.0f;

	// look for it in the cache
	kerned_abc_cache_t finder = { ch, chBefore, chAfter };
	
	unsigned short iKerned = m_ExtendedKernedABCWidthsCache.Find(finder);
	if (m_ExtendedKernedABCWidthsCache.IsValidIndex(iKerned))
	{
		abcA = 0; //$ NYI. m_ExtendedKernedABCWidthsCache[iKerned].abc.abcA;
		abcC = 0; //$ NYI. m_ExtendedKernedABCWidthsCache[iKerned].abc.abcC;
		wide = m_ExtendedKernedABCWidthsCache[iKerned].abc.wide;
		return;
	}

#ifdef OSX
	FT_Face activeFace = ResolveFaceForChar( ch );
#else
	FT_Face activeFace = m_face;
#endif
	if ( !activeFace )
		return;

    FT_UInt       glyph_index;
	FT_Bool       use_kerning;
	FT_UInt       previous;
	int32_t       iFxpPenX;
	 
	iFxpPenX = 0;
	wide = 0;

	use_kerning = FT_HAS_KERNING( activeFace );
	previous    = chBefore;
	
	/* convert character code to glyph index */
#ifdef OSX
	glyph_index = FT_Get_Char_Index( activeFace, MapCharForFace( activeFace, ch ) );
	FT_UInt prev_glyph = previous ? FT_Get_Char_Index( activeFace, MapCharForFace( activeFace, chBefore ) ) : 0;
#else
	glyph_index = FT_Get_Char_Index( activeFace, ch );
	FT_UInt prev_glyph = previous;
#endif
	
	/* retrieve kerning distance and move pen position */
	if ( use_kerning && prev_glyph && glyph_index )
	{
		FT_Vector  delta;
		 
		FT_Get_Kerning( activeFace, prev_glyph, glyph_index,
						FT_KERNING_DEFAULT, &delta );
		 
		iFxpPenX += delta.x;
	}
	 
	/* load glyph image into the slot (erase previous one) */
	int error = FT_Load_Glyph( activeFace, glyph_index, FT_LOAD_DEFAULT | FT_LOAD_FLAGS );
	if ( error )
	{
		Error( "Error in FL_Load_Glyph: glyph_index:%d ch:%x error:%x\n", glyph_index, ch, error );
	}
	 
	FT_GlyphSlot slot = activeFace->glyph;
	iFxpPenX += slot->advance.x;
	 
	if ( FIXED6_2INT(iFxpPenX) > wide )
		wide = FIXED6_2INT(iFxpPenX);

#ifdef OSX
	if ( IsMarlettScrollArrow( m_szName.String(), m_iFlags, ch ) )
	{
		// Counter TextImage::GetContentSize's +5 OSX padding so single-glyph scroll arrows center horizontally.
		int inkWidth = ( slot->metrics.width / 64 ) + ( ( m_iBlur + m_iOutlineSize ) * 2 ) + m_iDropShadowOffset;
		wide = (float)MAX( 0, inkWidth - 5 );
	}
#endif

	//$ NYI: finder.abc.abcA = abcA;
	//$ NYI: finder.abc.abcC = abcC;
	finder.abc.wide = wide;
	m_ExtendedKernedABCWidthsCache.Insert(finder);
}

//-----------------------------------------------------------------------------
// Purpose: gets the abc widths for a character
//-----------------------------------------------------------------------------
void CLinuxFont::GetCharABCWidths(int ch, int &a, int &b, int &c)
{
	Assert(IsValid());

	// look for it in the cache
	abc_cache_t finder = { (wchar_t)ch };

	unsigned short i = m_ExtendedABCWidthsCache.Find(finder);
	if (m_ExtendedABCWidthsCache.IsValidIndex(i))
	{
		a = m_ExtendedABCWidthsCache[i].abc.a;
		b = m_ExtendedABCWidthsCache[i].abc.b;
		c = m_ExtendedABCWidthsCache[i].abc.c;
		return;
	}

	a = b = c = 0;

#ifdef OSX
	FT_Face activeFace = ResolveFaceForChar( (wchar_t)ch );
	FT_ULong ftCh = MapCharForFace( activeFace, (wchar_t)ch );
#else
	FT_Face activeFace = m_face;
	FT_ULong ftCh = (FT_ULong)ch;
#endif
	if ( !activeFace )
		return;

	FT_Error error = FT_Load_Char( activeFace, ftCh, 0 ); 
	if ( error )
	{
		Msg( "Error in FT_Load_Char: ch:%x error:%x\n", ch, error );
		return;
	}

	FT_Glyph_Metrics metrics = activeFace->glyph->metrics;

	finder.abc.a = metrics.horiBearingX/64 - m_iBlur - m_iOutlineSize;
	finder.abc.b = metrics.width/64 + ((m_iBlur + m_iOutlineSize) * 2) + m_iDropShadowOffset;
	finder.abc.c = (metrics.horiAdvance-metrics.horiBearingX-metrics.width)/64 - m_iBlur - m_iDropShadowOffset - m_iOutlineSize;
#ifdef OSX
	if ( IsMarlettScrollArrow( m_szName.String(), m_iFlags, (wchar_t)ch ) )
	{
		finder.abc.a = 0;
	}
#endif

	m_ExtendedABCWidthsCache.Insert(finder);

	a = finder.abc.a;
	b = finder.abc.b;
	c = finder.abc.c;	
}
							   

//-----------------------------------------------------------------------------
// Purpose: returns true if the font is equivalent to that specified
//-----------------------------------------------------------------------------
bool CLinuxFont::IsEqualTo(const char *windowsFontName, int tall, int weight, int blur, int scanlines, int flags)
{
	if (!Q_stricmp(windowsFontName, m_szName.String() ) 
		&& m_iTall == tall
		&& m_iWeight == weight
		&& m_iBlur == blur
		&& m_iFlags == flags)
		return true;

	return false;
}

//-----------------------------------------------------------------------------
// Purpose: returns true only if this font is valid for use
//-----------------------------------------------------------------------------
bool CLinuxFont::IsValid()
{
	if ( !m_szName.IsEmpty() )
		return true;

	return false;
}


//-----------------------------------------------------------------------------
// Purpose: returns the height of the font, in pixels
//-----------------------------------------------------------------------------
int CLinuxFont::GetHeight()
{
	assert(IsValid());
	return m_iHeight;
}

//-----------------------------------------------------------------------------
// Purpose: returns the requested height of the font
//-----------------------------------------------------------------------------
int CLinuxFont::GetHeightRequested()
{
	assert(IsValid());
	return m_iHeightRequested;
}

//-----------------------------------------------------------------------------
// Purpose: returns the ascent of the font, in pixels (ascent=units above the base line)
//-----------------------------------------------------------------------------
int CLinuxFont::GetAscent()
{
	assert(IsValid());
	return m_iAscent;
}

//-----------------------------------------------------------------------------
// Purpose: returns the maximum width of a character, in pixels
//-----------------------------------------------------------------------------
int CLinuxFont::GetMaxCharWidth()
{
	assert(IsValid());
	return m_iMaxCharWidth;
}

//-----------------------------------------------------------------------------
// Purpose: returns the flags used to make this font, used by the dynamic resizing code
//-----------------------------------------------------------------------------
int CLinuxFont::GetFlags()
{
	return m_iFlags;
}

//-----------------------------------------------------------------------------
// Purpose: Comparison function for abc widths storage
//-----------------------------------------------------------------------------
bool CLinuxFont::ExtendedABCWidthsCacheLessFunc(const abc_cache_t &lhs, const abc_cache_t &rhs)
{
	return lhs.wch < rhs.wch;
}

//-----------------------------------------------------------------------------
// Purpose: Comparison function for abc widths storage
//-----------------------------------------------------------------------------
bool CLinuxFont::ExtendedKernedABCWidthsCacheLessFunc(const kerned_abc_cache_t &lhs, const kerned_abc_cache_t &rhs)
{
	return lhs.wch < rhs.wch || ( lhs.wch == rhs.wch && lhs.wchBefore < rhs.wchBefore ) 
	|| ( lhs.wch == rhs.wch && lhs.wchBefore == rhs.wchBefore && lhs.wchAfter < rhs.wchAfter );
}

void *CLinuxFont::SetAsActiveFont( void *cglContext )
{
	Assert( false );
	return NULL;
}


#ifdef DBGFLAG_VALIDATE
//-----------------------------------------------------------------------------
// Purpose: Ensure that all of our internal structures are consistent, and
//			account for all memory that we've allocated.
// Input:	validator -		Our global validator object
//			pchName -		Our name (typically a member var in our container)
//-----------------------------------------------------------------------------
void CLinuxFont::Validate( CValidator &validator, const char *pchName )
{
	validator.Push( "CLinuxFont", this, pchName );

	m_ExtendedABCWidthsCache.Validate( validator, "m_ExtendedABCWidthsCache" );
	m_ExtendedKernedABCWidthsCache.Validate( validator, "m_ExtendedKernedABCWidthsCache" );

	validator.Pop();
}
#endif // DBGFLAG_VALIDATE
