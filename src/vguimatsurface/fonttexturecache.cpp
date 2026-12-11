//========= Copyright � 1996-2005, Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================//

#if defined ( WIN32 )
#if !defined( _X360 )
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#elif defined( OSX ) && !defined( USE_SDL )
#include <Carbon/Carbon.h>
#elif defined( LINUX ) || ( defined( OSX ) && defined( USE_SDL ) )
#else
#error
#endif
#include "fonttexturecache.h"
#include "matsystemsurface.h"
#include <vgui_surfacelib/bitmapfont.h>
#include <vgui/ivgui.h>
#include <vgui_controls/controls.h>
#include "bitmap/imageformat.h"
#include "vtf/vtf.h"
#include "materialsystem/imaterialvar.h"
#include "materialsystem/itexture.h"
#include "tier1/keyvalues.h"
#include "tier1/utlbuffer.h"
#include "fmtstr.h"
#include "pixelwriter.h"
#include "tier0/icommandline.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

extern CMatSystemSurface g_MatSystemSurface;
static int g_FontRenderBoundingBoxes = -1;

#define TEXTURE_PAGE_WIDTH	256
#define TEXTURE_PAGE_HEIGHT	256

// row size
int CFontTextureCache::s_pFontPageSize[FONT_PAGE_SIZE_COUNT] = 
{
	16,
	32,
	64,
	128,
	256,
};

ConVar vgui_show_glyph_miss( "vgui_show_glyph_miss", "0", FCVAR_DEVELOPMENTONLY );

//-----------------------------------------------------------------------------
// Purpose: Constructor
//-----------------------------------------------------------------------------
CFontTextureCache::CFontTextureCache() 
	: m_CharCache( 0, 256, CacheEntryLessFunc )
{
	V_memset( m_CommonCharCache, 0, sizeof( m_CommonCharCache ) );
	Clear();
}

//-----------------------------------------------------------------------------
// Purpose: Destructor
//-----------------------------------------------------------------------------
CFontTextureCache::~CFontTextureCache()
{
}

//-----------------------------------------------------------------------------
// Purpose: Resets the cache
//-----------------------------------------------------------------------------
void CFontTextureCache::Clear()
{
	// remove all existing data
	m_CharCache.RemoveAll();
	m_PageList.RemoveAll();

	for ( int i = 0; i < FONT_PAGE_SIZE_COUNT; ++i )
	{
		m_pCurrPage[i] = -1;
	}
	m_FontPages.RemoveAll();
	m_FontPages.SetLessFunc( DefLessFunc( vgui::HFont ) );

	for ( int i = 0; i < ARRAYSIZE( m_CommonCharCache ); i++ )
	{
		delete m_CommonCharCache[i];
		m_CommonCharCache[i] = 0;
	}
}

//-----------------------------------------------------------------------------
// Purpose: comparison function for cache entries
//-----------------------------------------------------------------------------
bool CFontTextureCache::CacheEntryLessFunc(CacheEntry_t const &lhs, CacheEntry_t const &rhs)
{
	uint64 lhsLookupID = ( ((uint64)lhs.font) << 32 ) | ((uint64)lhs.wch);
	uint64 rhsLookupID = ( ((uint64)rhs.font) << 32 ) | ((uint64)rhs.wch);

	return lhsLookupID < rhsLookupID;	
}

//-----------------------------------------------------------------------------
// Purpose: returns the texture info for the given char & font
//-----------------------------------------------------------------------------
bool CFontTextureCache::GetTextureForChar( vgui::HFont font, vgui::FontDrawType_t type, wchar_t wch, int *textureID, float **texCoords )
{
	// Ask for just one character
	return GetTextureForChars( font, type, &wch, textureID, texCoords, 1 );
}

//-----------------------------------------------------------------------------
// Purpose: returns the texture info for the given chars & font
//-----------------------------------------------------------------------------
bool CFontTextureCache::GetTextureForChars( vgui::HFont hFont, vgui::FontDrawType_t type, wchar_t *wch, int *textureID, float **texCoords, int numChars )
{
	Assert( wch && textureID && texCoords );
	Assert( numChars >= 1 );

	if ( type == vgui::FONT_DRAW_DEFAULT )
	{
		type = g_MatSystemSurface.IsFontAdditive( hFont ) ? vgui::FONT_DRAW_ADDITIVE : vgui::FONT_DRAW_NONADDITIVE;
	}

	int typePage = (int)type - 1;
	typePage = clamp( typePage, 0, (int)vgui::FONT_DRAW_TYPE_COUNT - 1 );

	if ( FontManager().IsBitmapFont( hFont ) )
	{
		const int MAX_BITMAP_CHARS = 256;
		if ( numChars > MAX_BITMAP_CHARS )
		{
			// Increase MAX_BITMAP_CHARS
			Assert( 0 );
			return false;
		}
	
		for ( int i = 0; i < numChars; i++ )
		{
			static float	sTexCoords[ 4*MAX_BITMAP_CHARS ];
			CBitmapFont		*pWinFont;
			float			left, top, right, bottom;
			int				index;
			Page_t			*pPage;
			
			pWinFont = reinterpret_cast< CBitmapFont* >( FontManager().GetFontForChar( hFont, wch[i] ) );
			if ( !pWinFont )
			{
				// bad font handle
				return false;
			}

			// get the texture coords
			pWinFont->GetCharCoords( wch[i], &left, &top, &right, &bottom );
			sTexCoords[i*4 + 0] = left;
			sTexCoords[i*4 + 1] = top;
			sTexCoords[i*4 + 2] = right;
			sTexCoords[i*4 + 3] = bottom;

			// find font handle in our list of ready pages
			index = m_FontPages.Find( hFont );
			if ( index == m_FontPages.InvalidIndex() )
			{
				// not found, create the texture id and its materials
				index = m_FontPages.Insert( hFont );
				pPage = &m_FontPages.Element( index );

				for (int type = 0; type < FONT_DRAW_TYPE_COUNT; ++type )
				{
					pPage->textureID[type] = g_MatSystemSurface.CreateNewTextureID( false );
				}
				CreateFontMaterials( *pPage, pWinFont->GetTexturePage(), true );
			}

			texCoords[i] = &(sTexCoords[ i*4 ]);
			textureID[i] = m_FontPages.Element( index ).textureID[typePage];
		}
	}
	else
	{
		font_t *pWinFont = FontManager().GetFontForChar( hFont, wch[0] );
		if ( !pWinFont )
		{
			return false;
		}

		struct newPageEntry_t
		{
			int	page;	// The font page a new character will go in
			int	drawX;	// X location within the font page
			int	drawY;	// Y location within the font page
		};
		
		// Determine how many characters need to have their texture generated
		newChar_t *newChars	= (newChar_t *)stackalloc( numChars*sizeof( newChar_t ) );
		newPageEntry_t *newEntries = (newPageEntry_t *)stackalloc( numChars*sizeof( newPageEntry_t ) );
		int numNewChars = 0;
		int maxNewCharTexels = 0;
		int totalNewCharTexels = 0;
		
		for ( int i = 0; i < numChars; i++ )
		{
			wchar_t wideChar = wch[i];

			int *pCachePage;
			float *pCacheCoords;

			// profiling dicatated that avoiding the naive font/char RB lookup was beneficial
			// instead waste a little memory to get all the western language chars to be direct
			if ( wideChar < MAX_COMMON_CHARS && hFont < ARRAYSIZE( m_CommonCharCache ) )
			{
				// dominant amount of simple chars are instant direct lookup
				CommonChar_t *pCommonChars = m_CommonCharCache[hFont];
				if ( !pCommonChars )
				{
					// missing
					if ( pWinFont != FontManager().GetFontForChar( hFont, wideChar ) )
					{
						// all characters in string must come out of the same font
						return false;
					}
					
					// init and insert
					pCommonChars = new CommonChar_t;
					memset( pCommonChars, 0, sizeof( CommonChar_t ) );
					m_CommonCharCache[hFont] = pCommonChars;
				}
				pCachePage = &pCommonChars->details[wideChar].page;
				pCacheCoords = pCommonChars->details[wideChar].texCoords;
			}
			else
			{
				// xbox only, either more fonts than expected  > 256 fonts!!!) or not a simple integer
				// want to keep this a direct lookup and not a search (which defeats the perf gain)
				AssertMsgOnce( IsPC() || hFont < ARRAYSIZE( m_CommonCharCache ), "CFontTextureCache: Unexpected hFont out-of-range\n" );
	
				// extended chars are a costlier lookup
				// page and char form a unique key to find in cache
				CacheEntry_t cacheItem;
				cacheItem.font = hFont;
				cacheItem.wch = wideChar;
				HCacheEntry cacheHandle = m_CharCache.Find( cacheItem );
				if ( !m_CharCache.IsValidIndex( cacheHandle ) )
				{
					// missing
					if ( pWinFont != FontManager().GetFontForChar( hFont, wideChar ) )
					{
						// all characters in string must come out of the same font
						return false;
					}

					// init and insert
					cacheItem.texCoords[0] = 0;
					cacheItem.texCoords[1] = 0;
					cacheItem.texCoords[2] = 0;
					cacheItem.texCoords[3] = 0;
					cacheHandle = m_CharCache.Insert( cacheItem );
					Assert( m_CharCache.IsValidIndex( cacheHandle ) );
				}
				pCachePage = &m_CharCache[cacheHandle].page;
				pCacheCoords = m_CharCache[cacheHandle].texCoords;
			}

			if ( pCacheCoords[2] == 0 && pCacheCoords[3] == 0 )
			{
				// invalid page, setup for page allocation
				// get the char details
				int a, b, c;
				pWinFont->GetCharABCWidths( wideChar, a, b, c );
				int fontWide = MAX( b, 1 );
				int fontTall = MAX( pWinFont->GetHeight(), 1 );
				if ( pWinFont->GetUnderlined() )
				{
					fontWide += ( a + c );
				}

				// Get a texture to render into
				int page, drawX, drawY, twide, ttall;
				if ( !AllocatePageForChar( fontWide, fontTall, page, drawX, drawY, twide, ttall ) )
				{
					return false;
				}

				// accumulate data to pass to GetCharsRGBA below
				newEntries[numNewChars].page	= page;
				newEntries[numNewChars].drawX	= drawX;
				newEntries[numNewChars].drawY	= drawY;
				newChars[numNewChars].wch		= wideChar;
				newChars[numNewChars].fontWide	= fontWide;
				newChars[numNewChars].fontTall	= fontTall;
				newChars[numNewChars].offset	= 4*totalNewCharTexels;
				totalNewCharTexels += fontWide*fontTall;
				maxNewCharTexels = MAX( maxNewCharTexels, fontWide*fontTall );
				numNewChars++;

				// the 0.5 texel offset is done in CMatSystemTexture::SetMaterial()
				pCacheCoords[0] = (float)( (double)drawX / ((double)twide) );
				pCacheCoords[1] = (float)( (double)drawY / ((double)ttall) );
				pCacheCoords[2] = (float)( (double)(drawX + fontWide) / (double)twide );
				pCacheCoords[3] = (float)( (double)(drawY + fontTall) / (double)ttall );
			
				*pCachePage = page;
			}
			
			// give data to caller
			textureID[i] = m_PageList[*pCachePage].textureID[typePage];
			texCoords[i] = pCacheCoords;
		}

		// Generate texture data for all newly-encountered characters
		if ( numNewChars > 0 )
		{
			if ( vgui_show_glyph_miss.GetBool() )
			{
				char *pMissString = (char *)stackalloc( numNewChars );
				char *pString = pMissString;
				for ( int i = 0; i < numNewChars; i++ )
				{
					// build a string representative enough for debugging puproses
					wchar_t	wch = newChars[i].wch;
					if ( isprint( wch ) )
					{
						*pString++ = (char)wch;
					}
					else
					{
						*pString++ = '?';
					}
				}
				*pString = '\0';
				
				const char *pMsg = CFmtStr( "Glyph Miss: HFont:0x%8.8lx (%s), %s\n", hFont, pWinFont->GetName(), pMissString );
				if ( IsX360() )
				{
					// valid on xbox, and really want this spew treated like console spew
					Msg( pMsg );
				}
				else
				{
					// debugger output only, to prevent any reentrant glyph miss as a result of spewing
					Plat_DebugString( pMsg );
				}
			}

			if ( IsX360() && numNewChars > 1 )
			{
				MEM_ALLOC_CREDIT();

				// Use the 360 fast path that generates multiple characters at once
				int newCharDataSize = totalNewCharTexels*4;
				CUtlBuffer newCharData( 0, newCharDataSize, CUtlBuffer::READ_ONLY );
				unsigned char *pRGBA = (unsigned char *)newCharData.Base();
#if defined( _X360 )
				pWinFont->GetCharsRGBA( newChars, numNewChars, pRGBA );
#endif
				// Copy the data into our font pages
				for ( int i = 0; i < numNewChars; i++ )
				{
					newChar_t		&newChar = newChars[i];
					newPageEntry_t	&newEntry = newEntries[i];

					// upload the new sub texture 
					// NOTE: both textureIDs reference the same ITexture, so we're ok
					g_MatSystemSurface.DrawSetTexture( m_PageList[newEntry.page].textureID[typePage] );
					unsigned char *characterRGBA = pRGBA + newChar.offset;
					g_MatSystemSurface.DrawSetSubTextureRGBA( m_PageList[newEntry.page].textureID[typePage], newEntry.drawX, newEntry.drawY, characterRGBA, newChar.fontWide, newChar.fontTall );
				}
			}
			else
			{
				// create a buffer for new characters to be rendered into
				int nByteCount = maxNewCharTexels * 4;
				unsigned char *pRGBA = (unsigned char *)stackalloc( nByteCount );

				// Generate characters individually
				for ( int i = 0; i < numNewChars; i++ )
				{
					newChar_t		&newChar	= newChars[i];
					newPageEntry_t	&newEntry	= newEntries[i];

					// render the character into the buffer
					Q_memset( pRGBA, 0, nByteCount );

					if( g_FontRenderBoundingBoxes == -1 )
					{
						g_FontRenderBoundingBoxes = ( CommandLine()->FindParm( "-enable_font_bounding_boxes" ) ) ? 1 : 0;
					}
					if ( g_FontRenderBoundingBoxes == 1 )
					{
						int width = newChar.fontWide;
						int height = newChar.fontTall;

						CPixelWriter pixelWriter;
						pixelWriter.SetPixelMemory( IMAGE_FORMAT_RGBA8888, pRGBA, width * sizeof( BGRA8888_t ) );
						for( int x = 0; x < width; x++ )
						{
							pixelWriter.Seek( x, 0 );
							pixelWriter.WritePixel( 255, 0, 0, 255 );
							pixelWriter.Seek( x, height - 1 );
							pixelWriter.WritePixel( 255, 0, 0, 255 );
						}
						for( int y = 0; y < height; y++ )
						{
							pixelWriter.Seek( 0, y );
							pixelWriter.WritePixel( 255, 0, 0, 255 );
							pixelWriter.Seek( width - 1, y );
							pixelWriter.WritePixel( 255, 0, 0, 255 );
						}
					}

					pWinFont->GetCharRGBA( newChar.wch, newChar.fontWide, newChar.fontTall, pRGBA );

					// upload the new sub texture 
					// NOTE: both textureIDs reference the same ITexture, so we're ok)
					g_MatSystemSurface.DrawSetTexture( m_PageList[newEntry.page].textureID[typePage] );
					g_MatSystemSurface.DrawSetSubTextureRGBA( m_PageList[newEntry.page].textureID[typePage], newEntry.drawX, newEntry.drawY, pRGBA, newChar.fontWide, newChar.fontTall );
				}
			}
		}
	}

	return true;
}


//-----------------------------------------------------------------------------
// Creates font materials
//-----------------------------------------------------------------------------
void CFontTextureCache::CreateFontMaterials( Page_t &page, ITexture *pFontTexture, bool bitmapFont )
{
	// The normal material
	KeyValues *pVMTKeyValues = new KeyValues( "UnlitGeneric" );
	pVMTKeyValues->SetInt( "$vertexcolor", 1 );
	pVMTKeyValues->SetInt( "$vertexalpha", 1 );
	pVMTKeyValues->SetInt( "$ignorez", 1 );
	pVMTKeyValues->SetInt( "$no_fullbright", 1 );
	pVMTKeyValues->SetInt( "$translucent", 1 );
	pVMTKeyValues->SetString( "$basetexture", pFontTexture->GetName() );
	IMaterial *pMaterial = g_pMaterialSystem->CreateMaterial( "__fontpage", pVMTKeyValues );
	pMaterial->Refresh();

	int typePageNonAdditive = (int)vgui::FONT_DRAW_NONADDITIVE-1;
	g_MatSystemSurface.DrawSetTextureMaterial( page.textureID[typePageNonAdditive], pMaterial );
	pMaterial->DecrementReferenceCount();

	// The additive material
	pVMTKeyValues = new KeyValues( "UnlitGeneric" );
	pVMTKeyValues->SetInt( "$vertexcolor", 1 );
	pVMTKeyValues->SetInt( "$vertexalpha", 1 );
	pVMTKeyValues->SetInt( "$ignorez", 1 );
	pVMTKeyValues->SetInt( "$no_fullbright", 1 );
	pVMTKeyValues->SetInt( "$translucent", 1 );
	pVMTKeyValues->SetInt( "$additive", 1 );
	pVMTKeyValues->SetString( "$basetexture", pFontTexture->GetName() );
	pMaterial = g_pMaterialSystem->CreateMaterial( "__fontpage_additive", pVMTKeyValues );
 	pMaterial->Refresh();

	int typePageAdditive = (int)vgui::FONT_DRAW_ADDITIVE-1;
	if ( bitmapFont )
	{
		g_MatSystemSurface.DrawSetTextureMaterial( page.textureID[typePageAdditive], pMaterial );
	}
	else
	{
		g_MatSystemSurface.ReferenceProceduralMaterial( page.textureID[typePageAdditive], page.textureID[typePageNonAdditive], pMaterial );
	}
	pMaterial->DecrementReferenceCount();
}

//-----------------------------------------------------------------------------
// Computes the page size given a character height
//-----------------------------------------------------------------------------
int CFontTextureCache::ComputePageType( int charTall ) const
{
	for (int i = 0; i < FONT_PAGE_SIZE_COUNT; ++i)
	{
		if ( charTall < s_pFontPageSize[i] )
			return i;
	}

	return -1;
}

//-----------------------------------------------------------------------------
// Purpose: allocates a new page for a given character
//-----------------------------------------------------------------------------
bool CFontTextureCache::AllocatePageForChar(int charWide, int charTall, int &pageIndex, int &drawX, int &drawY, int &twide, int &ttall)
{
	// see if there is room in the last page for this character
	int nPageType = ComputePageType( charTall );
	if ( nPageType < 0 )
	{
		Assert( !"Font is too tall for texture cache of glyphs\n" );
		return false; 
	}
	
	pageIndex = m_pCurrPage[nPageType];

	int nNextX = 0;
	bool bNeedsNewPage = true;
	if ( pageIndex > -1 )
	{
		Page_t &page = m_PageList[ pageIndex ];

		nNextX = page.nextX + charWide;

		// make sure we have room on the current line of the texture page
		if ( nNextX > page.wide )
		{
			// move down a line
			page.nextX = 0;
			nNextX = charWide;
			page.nextY += page.tallestCharOnLine;
			page.tallestCharOnLine = charTall;
		}
		page.tallestCharOnLine = MAX( page.tallestCharOnLine, charTall );

		bNeedsNewPage = ((page.nextY + page.tallestCharOnLine) > page.tall);
	}
	
	if ( bNeedsNewPage )
	{
		// allocate a new page
		pageIndex = m_PageList.AddToTail();
		Page_t &newPage = m_PageList[pageIndex];
		m_pCurrPage[nPageType] = pageIndex;

		for (int i = 0; i < FONT_DRAW_TYPE_COUNT; ++i )
		{
			newPage.textureID[i] = g_MatSystemSurface.CreateNewTextureID( true );
		}

		newPage.maxFontHeight = s_pFontPageSize[nPageType];
		newPage.wide = TEXTURE_PAGE_WIDTH;
		newPage.tall = TEXTURE_PAGE_HEIGHT;
		newPage.nextX = 0;
		newPage.nextY = 0;
		newPage.tallestCharOnLine = charTall;

		nNextX = charWide;

		static int nFontPageId = 0;
		char pTextureName[64];
		Q_snprintf( pTextureName, 64, "__font_page_%d", nFontPageId );
		++nFontPageId;

		MEM_ALLOC_CREDIT();
		ITexture *pTexture = g_pMaterialSystem->CreateProceduralTexture( 
			pTextureName, 
			TEXTURE_GROUP_VGUI, 
			newPage.wide, 
			newPage.tall, 
			IMAGE_FORMAT_RGBA8888, 
			TEXTUREFLAGS_POINTSAMPLE | TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT | TEXTUREFLAGS_SRGB |
			TEXTUREFLAGS_NOMIP | TEXTUREFLAGS_NOLOD | TEXTUREFLAGS_PROCEDURAL | TEXTUREFLAGS_SINGLECOPY );

		CreateFontMaterials( newPage, pTexture );

		pTexture->DecrementReferenceCount();

		if ( IsPC() || !IsDebug() )
		{
			// clear the texture from the inital checkerboard to black
			// allocate for 32bpp format
			int nByteCount = TEXTURE_PAGE_WIDTH * TEXTURE_PAGE_HEIGHT * 4;
			unsigned char *pRGBA = (unsigned char *)stackalloc( nByteCount );
			Q_memset( pRGBA, 0, nByteCount );

			int typePageNonAdditive = (int)(vgui::FONT_DRAW_NONADDITIVE)-1;
			g_MatSystemSurface.DrawSetTextureRGBA( newPage.textureID[typePageNonAdditive], pRGBA, newPage.wide, newPage.tall );
		}
	}

	// output the position
	Page_t &page = m_PageList[ pageIndex ];
	drawX = page.nextX;
	drawY = page.nextY;
	twide = page.wide;
	ttall = page.tall;

	// Update the next position to draw in
	page.nextX = nNextX + ( IsX360() ? 0 : 1 ); // 360 doesn't need the blank column of pixels between chars
	return true;
}
