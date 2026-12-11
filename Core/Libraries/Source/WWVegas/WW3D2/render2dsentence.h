/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2025 Electronic Arts Inc.
**
**	This program is free software: you can redistribute it and/or modify
**	it under the terms of the GNU General Public License as published by
**	the Free Software Foundation, either version 3 of the License, or
**	(at your option) any later version.
**
**	This program is distributed in the hope that it will be useful,
**	but WITHOUT ANY WARRANTY; without even the implied warranty of
**	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
**	GNU General Public License for more details.
**
**	You should have received a copy of the GNU General Public License
**	along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

 /***********************************************************************************************
 ***              C O N F I D E N T I A L  ---  W E S T W O O D  S T U D I O S               ***
 ***********************************************************************************************
 *                                                                                             *
 *                 Project Name : WW3D                                                         *
 *                                                                                             *
 *                     $Archive:: /Commando/Code/ww3d2/render2dsentence.h                     $*
 *                                                                                             *
 *                       Author:: Greg Hjelstrom                                               *
 *                                                                                             *
 *                     $Modtime:: 8/29/01 10:58a                                              $*
 *                                                                                             *
 *                    $Revision:: 6                                                           $*
 *                                                                                             *
 *---------------------------------------------------------------------------------------------*
 * Functions:                                                                                  *
 * - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */

#pragma once

#include "WWLib/always.h"
#include "WW3D2/render2d.h"
#include "WWLib/Vector.h"
#include "WWMath/vector2i.h"
#include "WWLib/wwstring.h"
#include "WWLib/win.h"

// GeneralsX @build fbraz 11/02/2026 - FreeType2 for Linux text rendering (Phase 1.5)
#if defined(SAGE_USE_FREETYPE) && !defined(_WIN32)
    #include <ft2build.h>
    #include FT_FREETYPE_H
    // GeneralsX: ftmodapi.h for FT_Property_Set, ftdriver.h for
    // TT_INTERPRETER_VERSION_35. See the hinting note in Create_Freetype_Font.
    #include <freetype/ftoutln.h>   // FT_Outline_Embolden - synthetic bold, see render2dsentence.cpp
    #include <freetype/ftmodapi.h>
    #include <freetype/ftdriver.h>
    #if defined(__APPLE__)
        #include <TargetConditionals.h>
    #endif
    // iOS has no fontconfig; fonts resolve from a bundled fonts/ directory instead
    #if !defined(__ANDROID__) && !(defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
        #include <fontconfig/fontconfig.h>
    #endif
#endif

/*
** FontCharsClass
*/
class	SurfaceClass;

//
//	Private data structures
//
class FontCharsClassCharDataStruct
{
	W3DMPO_CODE(FontCharsClassCharDataStruct)
public:
	WCHAR				Value;
	short				Width;
	uint32 *		Buffer;	// GeneralsX: 8-bit alpha glyphs, see the .cpp note
};

enum { CHAR_BUFFER_LEN		= 32768 };

// TheSuperHackers @fix arcticdolphin 07/09/2026 Buffer is a heap array whose Length may exceed
// CHAR_BUFFER_LEN, so that a single glyph larger than CHAR_BUFFER_LEN still fits.
// GeneralsX: Ported by hand from upstream PR #3268 (b57adac01). uint32 where
// upstream has uint16 (this fork stores 8-bit alpha glyphs). W3DMPO_CODE goes with the fixed array: the
// class is held BY VALUE in FontCharsClass::BufferList and never pool-allocated. The leftover
// "FontCharsBuffer" pool row went with upstream #3288 (f746af7e6).
class FontCharsBuffer
{
public:
	FontCharsBuffer() : Length( 0 ), Buffer( nullptr ) {}
	FontCharsBuffer( int length, uint32 *buffer ) : Length( length ), Buffer( buffer ) {}

	bool operator== (const FontCharsBuffer &src) const { return Length == src.Length && Buffer == src.Buffer; }
	bool operator!= (const FontCharsBuffer &src) const { return !(*this == src); }

	int				Length;
	uint32 *		Buffer;
};


class FontCharsClass : public RefCountClass
{
	W3DMPO_CODE(FontCharsClass)

public:
	FontCharsClass();
	virtual ~FontCharsClass() override;

	// TR: Hack for unicode font support
	FontCharsClass					*AlternateUnicodeFont;


	bool	Initialize_GDI_Font( const char *font_name, int point_size, bool is_bold );
	bool	Is_Font( const char *font_name, int point_size, bool is_bold );
	const char * Get_Name()			{ return Name; }

	int	Get_Char_Height()			{ return CharHeight; }
	int	Get_Char_Width( WCHAR ch );
	int	Get_Char_Spacing( WCHAR ch );

	int Get_Extra_Overlap() {return PixelOverlap;}

	// GeneralsX: surface_width/surface_height are the atlas bounds; see
	// Blit_Char in render2dsentence.cpp. They are mandatory - the only fit check used to be a
	// WWASSERT, which compiles to nothing in the shipping build.
	void	Blit_Char( WCHAR ch, uint32 *dest_ptr, int dest_stride, int x, int y, int surface_width, int surface_height );

private:

	//
	//	Private methods
	//
	// GeneralsX @build fbraz 11/02/2026 - Windows GDI text rendering
#ifdef _WIN32
	bool							Create_GDI_Font( const char *font_name );
	void							Free_GDI_Font();
	const FontCharsClassCharDataStruct *	Store_GDI_Char( WCHAR ch );
#endif
	
	// GeneralsX @build fbraz 11/02/2026 - FreeType2 methods for Linux
#if defined(SAGE_USE_FREETYPE) && !defined(_WIN32)
	bool							Create_Freetype_Font( const char *font_name );
	void							Free_Freetype_Font( void );
	const FontCharsClassCharDataStruct *	Store_Freetype_Char( WCHAR ch );
	const char *					Locate_Font_FontConfig( const char *font_name );
#endif
	
	// GeneralsX: returns false for a degenerate cell (no width or no height);
	// the callers must not write the cell in that case.
	bool							Update_Current_Buffer( int char_width );
	const FontCharsClassCharDataStruct	*	Get_Char_Data( WCHAR ch );
	const FontCharsClass *			Get_Char_Font( WCHAR ch ) const;

	void							Grow_Unicode_Array( WCHAR ch );
	void							Free_Character_Arrays();

	//
	//	Private member data
	//
	StringClass							Name;
	DynamicVectorClass<FontCharsBuffer>	BufferList;
	int									CurrPixelOffset;
	int									CharHeight;
	int									CharAscent;
	int									CharOverhang;
	int									PixelOverlap;
	int									PointSize;
	StringClass							GDIFontName;
	
	// GeneralsX @build fbraz 11/02/2026 - Platform-specific font rendering members
#ifdef _WIN32
	HFONT									OldGDIFont;
	HBITMAP								OldGDIBitmap;
	HBITMAP								GDIBitmap;
	HFONT									GDIFont;
	uint8 *								GDIBitmapBits;
	HDC									MemDC;
#endif

#if defined(SAGE_USE_FREETYPE) && !defined(_WIN32)
	FT_Library							FTLibrary;
	FT_Face								FTFace;
	StringClass							FreetypeFontPath;
#endif
	
	FontCharsClassCharDataStruct *					ASCIICharArray[256];
	FontCharsClassCharDataStruct **					UnicodeCharArray;
	uint16								FirstUnicodeChar;
	uint16								LastUnicodeChar;
	bool									IsBold;
	int									Supersample;		///< 1, or GX_TEXT_SMOOTH_SS for the "GXHUD:" fonts (gxtextsmooth.h)
};

/*
** Render2DSentenceClass
*/
class Render2DSentenceClass {
public:
	//Render2DSentenceClass( FontCharsClass * font );
	Render2DSentenceClass();
	~Render2DSentenceClass();

	void				Render ();
	virtual	void	Reset ();
	void				Reset_Polys ();

	FontCharsClass *	Peek_Font()						{ return Font; }
	void	Set_Font( FontCharsClass *font );

	void	Set_Italic( bool italic )							{ Italic = italic; }	///< GeneralsX: synthetic slant of every glyph
	void	Set_Location( const Vector2 & loc );
	void	Set_Base_Location( const Vector2 & loc );
	bool	Set_Wrapping_Width (float width)					{ if(WrapWidth == width)
																											return false;
																										WrapWidth = width;
																										return true;	}
	bool	Set_Word_Wrap_Centered( bool isCentered ) { if(Centered == isCentered)
																											return false;
																										Centered = isCentered;
																										return true;}
	void Set_Hot_Key_Parse( bool parseHotKey ){ ParseHotKey = parseHotKey; }
	void Set_Use_Hard_Word_Wrap( bool useHardWrap){ useHardWordWrap = useHardWrap;	}
	//
	// Clipping support
	//
	void	Set_Clipping_Rect( const RectClass &rect )	{ ClipRect = rect; IsClippedEnabled = true; }
	bool	Is_Clipping_Enabled() const				{ return IsClippedEnabled; }
	void	Enable_Clipping( bool onoff )						{ IsClippedEnabled = onoff; }

	//
	//	Shader modification support
	//
	void			Make_Additive ();
	ShaderClass	Get_Shader () const						{ return Shader; }
	void			Set_Shader (ShaderClass shader);

//	void	Draw_Block( const RectClass & screen, unsigned long color = 0xFFFFFFFF );

	const RectClass & Get_Draw_Extents()			{ return DrawExtents; }
//	const RectClass & Get_Total_Extents()			{ return TotalExtents; }
//	const Vector2 & Get_Cursor()						{ return Cursor; }

	Vector2	Get_Text_Extents( const WCHAR * text );
	Vector2	Get_Formatted_Text_Extents( const WCHAR * text );

	//
	//	Sentence control
	//
	void	Build_Sentence (const WCHAR *text, int *hkX, int *hkY);
	void	Draw_Sentence (uint32 color = 0xFFFFFFFF);

	//
	//	Texture hint
	//
	void	Set_Texture_Size_Hint( int hint )				{ TextureSizeHint = hint; }
	int	Get_Texture_Size_Hint() const				{ return TextureSizeHint; }

	void	Set_Mono_Spaced( bool onoff )						{ MonoSpaced = onoff; }

	// GeneralsX: Italic is a slant of each glyph quad, the same on every platform's font path.
	bool					Italic = false;

private:

	//
	//	Private structures
	//
	struct SentenceDataStruct {
		SurfaceClass *		Surface;
		RectClass			ScreenRect;
		RectClass			UVRect;

		bool operator== (const SentenceDataStruct &src)	{ return false; }
		bool operator!= (const SentenceDataStruct &src)	{ return true; }
	};

	struct PendingSurfaceStruct {
		SurfaceClass *								Surface;
		DynamicVectorClass<Render2DClass *>	Renderers;

		bool operator== (const PendingSurfaceStruct &src)	{ return false; }
		bool operator!= (const PendingSurfaceStruct &src)	{ return true; }
	};

	struct RendererDataStruct {
		Render2DClass *	Renderer;
		SurfaceClass *		Surface;

		bool operator== (const RendererDataStruct &src)	{ return false; }
		bool operator!= (const RendererDataStruct &src)	{ return true; }
	};

	//
	//	Private methods
	//
	void	Reset_Sentence_Data ();
	void	Build_Textures ();
	void	Record_Sentence_Chunk ();
	void	Allocate_New_Surface (const WCHAR *text, bool justCalcExtents = false);
	void	Release_Pending_Surfaces ();
	void	Build_Sentence_Centered (const WCHAR *text, int *hkX, int *hkY);
	Vector2	Build_Sentence_Not_Centered (const WCHAR *text, int *hkX, int *hkY,bool justCalcExtents = false );
	//
	//	Private member data
	//
	DynamicVectorClass<SentenceDataStruct>		SentenceData;
	DynamicVectorClass<PendingSurfaceStruct>	PendingSurfaces;
	DynamicVectorClass<RendererDataStruct>		Renderers;
	FontCharsClass	*						Font;
	Vector2											BaseLocation;
	Vector2											Location;
	Vector2											Cursor;
	Vector2i										TextureOffset;
	int													TextureStartX;
	int													CurrTextureSize;
	int													TextureSizeHint;
	SurfaceClass *							CurSurface;
	bool												MonoSpaced;
	float												WrapWidth;
	bool												Centered;			// Determines whether or not to center each line
	RectClass										ClipRect;
	RectClass										DrawExtents;
	bool												IsClippedEnabled;
	bool												ParseHotKey;
	bool												useHardWordWrap;

	uint32 *										LockedPtr;
	int													LockedStride;
	TextureClass *							CurTexture;
	ShaderClass									Shader;
};
