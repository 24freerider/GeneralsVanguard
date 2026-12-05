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

////////////////////////////////////////////////////////////////////////////////
//																																						//
//  (c) 2001-2003 Electronic Arts Inc.																				//
//																																						//
////////////////////////////////////////////////////////////////////////////////

// FILE: W3DRadar.cpp /////////////////////////////////////////////////////////////////////////////
// Author: Colin Day, January 2002
// Desc:   W3D radar implementation, this has the necessary device dependent drawing
//				 necessary for the radar
///////////////////////////////////////////////////////////////////////////////////////////////////

// INCLUDES ///////////////////////////////////////////////////////////////////////////////////////
#include "Common/AudioEventRTS.h"
#include "Common/Debug.h"
#include "Common/GlobalData.h"
#include "GameClient/GXNoShroud.h"
#include "Common/GameUtility.h"
#include "Common/Player.h"
#include "Common/PlayerList.h"

#include "GameLogic/TerrainLogic.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Object.h"

#include "GameClient/Color.h"
#include "GameClient/ControlBar.h"
#include "GameClient/Display.h"
#include "GameClient/GameClient.h"
#include "GameClient/GameWindow.h"
#include "GameClient/Image.h"
#include "GameClient/Line2D.h"
#include "GameClient/TerrainVisual.h"
#include "GameClient/Water.h"
#include "W3DDevice/Common/W3DRadar.h"
#include "W3DDevice/Common/GXViewBoxClip.h"
#include "W3DDevice/GameClient/HeightMap.h"
#include "W3DDevice/GameClient/W3DShroud.h"
#include "WW3D2/texture.h"
#include "WW3D2/dx8caps.h"
#include "WWMath/vector2i.h"

#include <algorithm>
#include <mutex>
#include <vector>
#include "WW3D2/surfaceclass.h"

// GeneralsX @feature ZeroHourEarth 28/11/2026: the handed-over map picture (W3DRadar.h gxRadarSetStreamPicture) - a
// new one waits here until the radar's next draw takes it into its texture
namespace
{
std::mutex s_gxPictureLock;
std::vector<unsigned char> s_gxPicture;
int s_gxPictureSize = 0;
bool s_gxPictureNew = false;
}

void gxRadarSetStreamPicture(const unsigned char *rgb, int size)
{
	std::lock_guard<std::mutex> lock(s_gxPictureLock);
	if (rgb == nullptr || size <= 0) {
		s_gxPicture.clear();
		s_gxPictureSize = 0;
	} else {
		s_gxPicture.assign(rgb, rgb + (size_t)size * size * 3);
		s_gxPictureSize = size;
	}
	s_gxPictureNew = true;
}

Bool W3DRadar::gxTakePicture()
{
	std::vector<unsigned char> rgb;
	int size = 0;
	{
		std::lock_guard<std::mutex> lock(s_gxPictureLock);
		if (s_gxPictureNew) {
			s_gxPictureNew = false;
			rgb.swap(s_gxPicture);
			size = s_gxPictureSize;
			s_gxPictureSize = 0;
			if (size <= 0) {
				m_gxPictureSize = 0;		// (dropped: the game's terrain again)
				return FALSE;
			}
		}
	}
	if (size > 0) {
		if (m_gxPictureTexture == nullptr || m_gxPictureSize != size) {
			if (m_gxPictureTexture != nullptr) m_gxPictureTexture->Release_Ref();
			if (m_gxPictureImage != nullptr) deleteInstance(m_gxPictureImage);
			m_gxPictureTexture = MSGNEW("TextureClass") TextureClass(size, size, WW3D_FORMAT_X8R8G8B8, MIP_LEVELS_1);
			m_gxPictureImage = newInstance(Image);
			Region2D uv;
			uv.lo.x = 0.0f; uv.lo.y = 1.0f;		// (as the terrain image: row 0 the south, drawn at the bottom)
			uv.hi.x = 1.0f; uv.hi.y = 0.0f;
			m_gxPictureImage->setStatus(IMAGE_STATUS_RAW_TEXTURE);
			m_gxPictureImage->setRawTextureData(m_gxPictureTexture);
			m_gxPictureImage->setUV(&uv);
			m_gxPictureImage->setTextureWidth(size);
			m_gxPictureImage->setTextureHeight(size);
			ICoord2D sz;
			sz.x = size; sz.y = size;
			m_gxPictureImage->setImageSize(&sz);
		}
		SurfaceClass *surface = m_gxPictureTexture != nullptr ? m_gxPictureTexture->Get_Surface_Level() : nullptr;
		if (surface != nullptr) {
			SurfaceClass::SurfaceDescription desc;
			surface->Get_Description(desc);
			int pitch = 0;
			void *bits = surface->Lock(&pitch);
			const unsigned int bpp = Get_Bytes_Per_Pixel(desc.Format);
			if (bits != nullptr) {
				for (int y = 0; y < size; ++y) {
					const unsigned char *row = &rgb[(size_t)y * size * 3];
					for (int x = 0; x < size; ++x) {
						const Color c = GameMakeColor(row[3 * x], row[3 * x + 1], row[3 * x + 2], 255);
						surface->Draw_Pixel(x, y, ARGB_Color_To_WW3D_Color(desc.Format, c), bpp, bits, pitch);
					}
				}
				surface->Unlock();
			}
			surface->Release_Ref();
			m_gxPictureSize = size;
		}
	}
	return m_gxPictureSize > 0 && m_gxPictureImage != nullptr;
}



// PRIVATE DATA ///////////////////////////////////////////////////////////////////////////////////
enum { OVERLAY_REFRESH_RATE = 6 };  ///< over updates once this many frames

//-------------------------------------------------------------------------------------------------
/** Is the point legal, that is, inside the resolution of the radar cells */
//-------------------------------------------------------------------------------------------------
inline Bool legalRadarPoint( Int px, Int py )
{

	if( px < 0 || py < 0 || px >= RADAR_CELL_WIDTH || py >= RADAR_CELL_HEIGHT )
		return FALSE;

	return TRUE;

}

//-------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------
static WW3DFormat findFormat(const WW3DFormat formats[], WW3DFormat fallback)
{
	for( Int i = 0; formats[ i ] != WW3D_FORMAT_UNKNOWN; i++ )
	{

		if( DX8Wrapper::Get_Current_Caps()->Support_Texture_Format( formats[ i ] ) )
		{

			return formats[ i ];

		}

	}
	// GeneralsX: W3DRadar: When DXVK/MoltenVK caps query returns no supported
	// format (e.g. CheckDeviceFormat fails on macOS for R8G8B8/R5G6B5), fall back to a guaranteed format.
	// Without this, texture creation silently produces a null D3D texture and crashes in buildTerrainTexture.
	// GeneralsX: the fallback must keep alpha for the overlay and shroud textures, or they render opaque black: each
	// caller passes its own (X8R8G8B8 for the
	// terrain layer, A8R8G8B8 for overlay and shroud).
#if !defined(_WIN32)
	fprintf(stderr, "W3DRadar: findFormat: no supported format found in caps query - falling back to format %d\n", (int)fallback);
	fflush(stderr);
#endif
	DEBUG_CRASH(("WW3DRadar: No appropriate texture format") );
	return fallback;
}

//-------------------------------------------------------------------------------------------------
/** Find the texture format we're going to use for the radar.  The texture format must
	* be supported by the hardware.  The "more preferred" formats appear at the top of
	* the format tables in order from most preferred to least preferred */
//-------------------------------------------------------------------------------------------------
void W3DRadar::initializeTextureFormats()
{
	const WW3DFormat terrainFormats[] =
	{
		WW3D_FORMAT_R8G8B8,
		WW3D_FORMAT_X8R8G8B8,
		WW3D_FORMAT_R5G6B5,
		WW3D_FORMAT_X1R5G5B5,
		WW3D_FORMAT_UNKNOWN				// keep this one last
	};
	const WW3DFormat overlayFormats[] =
	{
		WW3D_FORMAT_A8R8G8B8,
		WW3D_FORMAT_A4R4G4B4,
		WW3D_FORMAT_UNKNOWN				// keep this one last
	};
	const WW3DFormat shroudFormats[] =
	{
		WW3D_FORMAT_A8R8G8B8,
		WW3D_FORMAT_A4R4G4B4,
		WW3D_FORMAT_UNKNOWN				// keep this one last
	};

	// find a format for the terrain texture (opaque base layer; no alpha needed)
	m_terrainTextureFormat = findFormat(terrainFormats, WW3D_FORMAT_X8R8G8B8);

	// find a format for the overlay texture (alpha-blended over terrain; MUST keep alpha)
	m_overlayTextureFormat = findFormat(overlayFormats, WW3D_FORMAT_A8R8G8B8);

	// find a format for the shroud texture (alpha-blended over terrain; MUST keep alpha)
	m_shroudTextureFormat = findFormat(shroudFormats, WW3D_FORMAT_A8R8G8B8);

}

//-------------------------------------------------------------------------------------------------
/** Delete resources used specifically in this W3D radar implementation */
//-------------------------------------------------------------------------------------------------
void W3DRadar::deleteResources()
{

	//
	// delete terrain resources used
	//
	if( m_terrainTexture )
		m_terrainTexture->Release_Ref();
	m_terrainTexture = nullptr;

	deleteInstance(m_terrainImage);
	m_terrainImage = nullptr;
	if( m_gxPictureTexture )
		m_gxPictureTexture->Release_Ref();
	m_gxPictureTexture = nullptr;
	if( m_gxPictureImage )
		deleteInstance(m_gxPictureImage);
	m_gxPictureImage = nullptr;
	m_gxPictureSize = 0;
	if( m_borderTexture )
		m_borderTexture->Release_Ref();
	m_borderTexture = nullptr;
	deleteInstance(m_borderImage);
	m_borderImage = nullptr;
	m_borderW = m_borderH = 0;

	//
	// delete overlay resources used
	//
	if( m_overlayTexture )
		m_overlayTexture->Release_Ref();
	m_overlayTexture = nullptr;

	deleteInstance(m_overlayImage);
	m_overlayImage = nullptr;

	//
	// delete shroud resources used
	//
	if( m_shroudTexture )
		m_shroudTexture->Release_Ref();
	m_shroudTexture = nullptr;

	deleteInstance(m_shroudImage);
	m_shroudImage = nullptr;

	DEBUG_ASSERTCRASH(m_shroudSurface == nullptr, ("W3DRadar::deleteResources: m_shroudSurface is expected null"));
	DEBUG_ASSERTCRASH(m_shroudSurfaceBits == nullptr, ("W3DRadar::deleteResources: m_shroudSurfaceBits is expected null"));

}

//-------------------------------------------------------------------------------------------------
/** Reconstruct the view box given the current camera settings */
//-------------------------------------------------------------------------------------------------
void W3DRadar::reconstructViewBox()
{
	m_reconstructViewBox = FALSE;

	// Get the 4 points of the view corners in the 3D world on the ground plane the camera looks at
	//
	//  1-------2
	//   \     /
	//    4---3
	//
	// GeneralsX: on the ground plane under the camera pivot (View::getTerrainHeightAtPivot: the ground averaged around it, the
	// height W3DView::resetPivotToGround gives the pivot at rest), not at the map's average height (getTerrainAverageZ). The
	// screen centre's ray passes through the pivot, so at rest the box's diagonals cross exactly where the screen centre looks;
	// on the average plane a view over ground above it was drawn too far and too large, below it too near and too small. Not
	// the pivot's own z: a camera lock on an aircraft holds the pivot at its altitude (W3DView::update). Kept in world units;
	// drawViewBox converts each corner to pixels.
	Coord3D world[ 4 ];
	m_viewBoxValid = FALSE;
	if( TheTacticalView->getScreenCornerWorldPointsAtZ( &world[0], &world[1], &world[2], &world[3],
			TheTacticalView->getTerrainHeightAtPivot() ) == PlaneClass::NO_INTERSECTION )
		return;
	m_viewBoxValid = TRUE;
	for( Int i = 0; i < 4; i++ )
	{
		m_viewBox[ i ].x = world[ i ].x;
		m_viewBox[ i ].y = world[ i ].y;
	}

}

//-------------------------------------------------------------------------------------------------
/** Convert radar position to actual pixel coord */
//-------------------------------------------------------------------------------------------------
void W3DRadar::radarToPixel( const ICoord2D *radar, ICoord2D *pixel,
														 Int radarUpperLeftX, Int radarUpperLeftY,
														 Int radarWidth, Int radarHeight )
{

	// sanity
	if( radar == nullptr || pixel == nullptr )
		return;

	pixel->x = (radar->x * radarWidth / static_cast<float>(RADAR_CELL_WIDTH)) + radarUpperLeftX;
	// note the "inverted" y here to orient the way our world looks with +x=right and -y=down
	pixel->y = ((static_cast<float>(RADAR_CELL_HEIGHT) - 1 - radar->y) * radarHeight / static_cast<float>(RADAR_CELL_HEIGHT)) + radarUpperLeftY;

}


//-------------------------------------------------------------------------------------------------
/** Draw a hero icon at a position, given radar box upper left location and dimensions.  */
//-------------------------------------------------------------------------------------------------
void W3DRadar::drawHeroIcon( Int pixelX, Int pixelY, Int width, Int height, const Coord3D *pos )
{
	// get the hero icon image
	static const Image *image = (Image *)TheMappedImageCollection->findImageByName("HeroReticle");
	if (image != nullptr)
	{
		// convert world to radar coords
		ICoord2D ulRadar;
		ulRadar.x = pos->x / (m_mapExtent.width() / static_cast<float>(RADAR_CELL_WIDTH));
		ulRadar.y = pos->y / (m_mapExtent.height() / static_cast<float>(RADAR_CELL_HEIGHT));

		// convert radar to screen coords
		ICoord2D offsetScreen;
		radarToPixel( &ulRadar, &offsetScreen, pixelX, pixelY, width, height );

		// shift from an upper left to a center focus for the icon
		int iconWidth = image->getImageWidth();
		int iconHeight = image->getImageHeight();
		offsetScreen.x -= (iconWidth / 2) - 1;
		offsetScreen.y -= iconHeight / 2;

		// draw the icon
		TheDisplay->drawImage( image, offsetScreen.x , offsetScreen.y, offsetScreen.x + iconWidth, offsetScreen.y + iconHeight );
	}
}

//-------------------------------------------------------------------------------------------------
/** Draw a "box" into the texture passed in that represents the viewable area for
	* the tactical display into the game world */
//-------------------------------------------------------------------------------------------------
// GeneralsX: The GeneralsX spectator HUD (InGameUI.cpp, GXSpectatorHud.inl) draws the radar into
// a panel of its own while the retail radar window is hidden, and points this at that panel for the length of its draw()
// call, so the view box is clipped to where the radar actually is. nullptr - always, outside that call - keeps the retail
// clip below exactly as it was. Defined here, not in the HUD: this file links into both games, the HUD only into Zero Hour.
IRegion2D *gxRadarViewBoxClip = nullptr;

// GeneralsX: TRUE = draw the margins of a map that does not fill the radar window black, as retail
// does (the legacy look); FALSE = the dimmed out-of-bounds border image (draw). Written by the Zero Hour HUD every frame of a
// match (GXSpectatorHud.inl underWindows); FALSE until then, and always in the base game, which has no such switch.
Bool gxRadarRetailMargins = FALSE;

// GeneralsX @feature ZeroHourEarth 20/11/2026: World Exploration's own units the radar does not show - parked off the
// window, or on it but outside the part the stream view shows - as dots in the player's colour, the ones outside held on
// the radar's edge. Set by GXWorldStream for a World Exploration game (nullptr otherwise): fills `pos` (world units,
// window coordinates) and `always` (TRUE: parked, drawn wherever it falls; FALSE: drawn only when off the shown part).
Int (*gxRadarStreamDots)(Coord3D *pos, Bool *always, Int max) = nullptr;
// ZeroHourEarth 22/11/2026: the zombie run's areas as frames on the radar (x0 y0 x1 y1 in world units, window
// coordinates, four a rectangle; its colour): the locked one red, the cleared ones green. nullptr outside World Exploration.
Int (*gxRadarStreamAreas)(Real *rects, Color *colors, Int max) = nullptr;

void W3DRadar::drawViewBox( Int pixelX, Int pixelY, Int width, Int height )
{
	ICoord2D clipStart, clipEnd;
	Real lineWidth = 1.0f;
	Color topColor = GameMakeColor( 225, 225, 0, 255 );
	Color bottomColor = GameMakeColor( 158, 158, 0, 255 );

	//
	// setup the clipping region ... note that this clipping region is not over just the
	// radar image area ... it's in the WHOLE window available for the radar
	//
	IRegion2D clipRegion;
	ICoord2D radarWindowSize, radarWindowScreenPos;
	m_radarWindow->winGetSize( &radarWindowSize.x, &radarWindowSize.y );
	m_radarWindow->winGetScreenPosition( &radarWindowScreenPos.x, &radarWindowScreenPos.y );
	clipRegion.lo.x = radarWindowScreenPos.x;
	clipRegion.lo.y = radarWindowScreenPos.y;
	clipRegion.hi.x = radarWindowScreenPos.x + radarWindowSize.x;
	clipRegion.hi.y = radarWindowScreenPos.y + radarWindowSize.y;
	if( gxRadarViewBoxClip )
		clipRegion = *gxRadarViewBoxClip;

	if( !m_viewBoxValid )
		return;

	//
	// GeneralsX: each corner straight from world to pixels, the same mapping the terrain and object textures are drawn with
	// (world x 0..width = the image's left..right, world y 0..height = its bottom..top); retail went through whole radar cells,
	// so on a 128-cell radar the box sat up to a cell off and moved in cell-sized steps
	//
	Real px[ 4 ], py[ 4 ];
	for( Int i = 0; i < 4; i++ )
	{
		px[ i ] = pixelX + m_viewBox[ i ].x * width / m_mapExtent.width();
		py[ i ] = pixelY + (1.0f - m_viewBox[ i ].y / m_mapExtent.height()) * height;
	}

	// GeneralsX: each edge is cut to a guard band around the clip region before it meets ClipLine2D's 32-bit products
	// (GXViewBoxClip.h): at a near-grazing pitch a far corner projects tens of thousands of pixels off the radar. An edge
	// inside the band keeps the exact pixels it had; one that misses the band entirely is not drawn.
	ICoord2D pixel[ 2 ];
	auto edge = [ & ]( Int a, Int b ) -> Bool
	{
		double ax = px[ a ], ay = py[ a ], bx = px[ b ], by = py[ b ];
		if( !gxClipSegment( ax, ay, bx, by, clipRegion.lo.x - GX_VIEWBOX_GUARD, clipRegion.lo.y - GX_VIEWBOX_GUARD,
				clipRegion.hi.x + GX_VIEWBOX_GUARD, clipRegion.hi.y + GX_VIEWBOX_GUARD ) )
			return FALSE;
		pixel[ 0 ].x = REAL_TO_INT_FLOOR( (Real)ax + 0.5f );
		pixel[ 0 ].y = REAL_TO_INT_FLOOR( (Real)ay + 0.5f );
		pixel[ 1 ].x = REAL_TO_INT_FLOOR( (Real)bx + 0.5f );
		pixel[ 1 ].y = REAL_TO_INT_FLOOR( (Real)by + 0.5f );
		return TRUE;
	};

	// top line
	if( edge( 0, 1 ) && ClipLine2D( &pixel[ 0 ], &pixel[ 1 ], &clipStart, &clipEnd, &clipRegion ) )
		TheDisplay->drawLine( clipStart.x, clipStart.y, clipEnd.x, clipEnd.y,
													lineWidth, topColor );

  // right line
	if( edge( 1, 2 ) && ClipLine2D( &pixel[ 0 ], &pixel[ 1 ], &clipStart, &clipEnd, &clipRegion ) )
		TheDisplay->drawLine( clipStart.x, clipStart.y, clipEnd.x, clipEnd.y,
													lineWidth, topColor, bottomColor );

  // bottom line
	if( edge( 2, 3 ) && ClipLine2D( &pixel[ 0 ], &pixel[ 1 ], &clipStart, &clipEnd, &clipRegion ) )
		TheDisplay->drawLine( clipStart.x, clipStart.y, clipEnd.x, clipEnd.y,
													lineWidth, bottomColor );

  // left line
	if( edge( 3, 0 ) && ClipLine2D( &pixel[ 0 ], &pixel[ 1 ], &clipStart, &clipEnd, &clipRegion ) )
		TheDisplay->drawLine( clipStart.x, clipStart.y, clipEnd.x, clipEnd.y,
													lineWidth, bottomColor, topColor );

}

// ------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------
void W3DRadar::drawSingleBeaconEvent( Int pixelX, Int pixelY, Int width, Int height, Int index )
{
	RadarEvent *event = &(m_event[index]);
	ICoord2D tri[ 3 ];
	ICoord2D start, end;
	Real angle, addAngle;
	Color startColor, endColor;
	Real lineWidth = 1.0f;
	UnsignedInt currentFrame = TheGameLogic->getFrame();
	UnsignedInt frameDiff;							// frames the event has been alive for
	Real maxEventSize = width / 10.0f;   // max size of the event marker
	Int minEventSize = 6;     // min size of the event marker
	Int eventSize;									 // current size of a marker to draw
	const Real TIME_FROM_FULL_SIZE_TO_SMALL_SIZE = static_cast<float>(LOGICFRAMES_PER_SECOND) * 1.5;
	Real totalAnglesToSpin = 2.0f * PI;  ///< spin around this many angles going from big to small
	UnsignedByte r, g, b, a;

	// setup screen clipping region
	IRegion2D clipRegion;
	clipRegion.lo.x = pixelX;
	clipRegion.lo.y = pixelY;
	clipRegion.hi.x = pixelX + width;
	clipRegion.hi.y = pixelY + height;

	// get the difference in frame from the current frame to the frame we were created on
	frameDiff = currentFrame - event->createFrame;

	// compute the size of the event marker, it is largest when it starts and smallest at the end
	eventSize = REAL_TO_INT( maxEventSize * ( 1.0f - frameDiff / TIME_FROM_FULL_SIZE_TO_SMALL_SIZE) );

	// we never let the event size get too small
	if( eventSize < minEventSize )
		eventSize = minEventSize;

	// compute how much "angle" we will add to each point to make it rotate as it's getting small
	addAngle = -totalAnglesToSpin * (frameDiff / TIME_FROM_FULL_SIZE_TO_SMALL_SIZE);

	// create a triangle around the event
	angle = 0.0f - addAngle;
	tri[ 0 ].x = REAL_TO_INT( (DOUBLE_TO_REAL( Cos( angle ) ) * eventSize) + event->radarLoc.x );
	tri[ 0 ].y = REAL_TO_INT( (DOUBLE_TO_REAL( Sin( angle ) ) * eventSize) + event->radarLoc.y );

	angle = 2.0f * PI / 3.0f - addAngle;
	tri[ 1 ].x = REAL_TO_INT( (DOUBLE_TO_REAL( Cos( angle ) ) * eventSize) + event->radarLoc.x );
	tri[ 1 ].y = REAL_TO_INT( (DOUBLE_TO_REAL( Sin( angle ) ) * eventSize) + event->radarLoc.y );

	angle = -2.0f * PI / 3.0f - addAngle;
	tri[ 2 ].x = REAL_TO_INT( (DOUBLE_TO_REAL( Cos( angle ) ) * eventSize) + event->radarLoc.x );
	tri[ 2 ].y = REAL_TO_INT( (DOUBLE_TO_REAL( Sin( angle ) ) * eventSize) + event->radarLoc.y );

	// translate radar coords to screen coords
	radarToPixel( &tri[ 0 ], &tri[ 0 ], pixelX, pixelY, width, height );
	radarToPixel( &tri[ 1 ], &tri[ 1 ], pixelX, pixelY, width, height );
	radarToPixel( &tri[ 2 ], &tri[ 2 ], pixelX, pixelY, width, height );

	//
	// make the colors we're going to use, when we're at our smallest size we will start to
	// fade the alpha away to transparent so that at our lifetime frame we are completely gone
	//

	// color 1 ------------------
	r = event->color1.red;
	g = event->color1.green;
	b = event->color1.blue;
	a = event->color1.alpha;
	if( currentFrame > event->fadeFrame )
	{

		a = REAL_TO_UNSIGNEDBYTE( (Real)a * (1.0f - (Real)(currentFrame - event->fadeFrame) /
																								(Real)(event->dieFrame - event->fadeFrame) ) );

	}
	startColor = GameMakeColor( r, g, b, a );

	// color 2 ------------------
	r = event->color2.red;
	g = event->color2.green;
	b = event->color2.blue;
	a = event->color2.alpha;
	if( currentFrame > event->fadeFrame )
	{

		a = REAL_TO_UNSIGNEDBYTE( (Real)a * (1.0f - (Real)(currentFrame - event->fadeFrame) /
																								(Real)(event->dieFrame - event->fadeFrame) ) );

	}
	endColor = GameMakeColor( r, g, b, a );

	// draw the lines
	if( ClipLine2D( &tri[ 0 ], &tri[ 1 ], &start, &end, &clipRegion ) )
		TheDisplay->drawLine( start.x, start.y, end.x, end.y, lineWidth, startColor, endColor );
	if( ClipLine2D( &tri[ 1 ], &tri[ 2 ], &start, &end, &clipRegion ) )
		TheDisplay->drawLine( start.x, start.y, end.x, end.y, lineWidth, startColor, endColor );
	if( ClipLine2D( &tri[ 2 ], &tri[ 0 ], &start, &end, &clipRegion ) )
		TheDisplay->drawLine( start.x, start.y, end.x, end.y, lineWidth, startColor, endColor );
}

// ------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------
void W3DRadar::drawSingleGenericEvent( Int pixelX, Int pixelY, Int width, Int height, Int index )
{
	RadarEvent *event = &(m_event[index]);
	ICoord2D tri[ 3 ];
	ICoord2D start, end;
	Real angle, addAngle;
	Color startColor, endColor;
	Real lineWidth = 1.0f;
	UnsignedInt currentFrame = TheGameLogic->getFrame();
	UnsignedInt frameDiff;							// frames the event has been alive for
	Real maxEventSize = width / 2.0f;   // max size of the event marker
	Int minEventSize = 6;     // min size of the event marker
	Int eventSize;									 // current size of a marker to draw
	const Real TIME_FROM_FULL_SIZE_TO_SMALL_SIZE = static_cast<float>(LOGICFRAMES_PER_SECOND) * 1.5;
	Real totalAnglesToSpin = 2.0f * PI;  ///< spin around this many angles going from big to small
	UnsignedByte r, g, b, a;

	// setup screen clipping region
	IRegion2D clipRegion;
	clipRegion.lo.x = pixelX;
	clipRegion.lo.y = pixelY;
	clipRegion.hi.x = pixelX + width;
	clipRegion.hi.y = pixelY + height;

	// get the difference in frame from the current frame to the frame we were created on
	frameDiff = currentFrame - event->createFrame;

	// compute the size of the event marker, it is largest when it starts and smallest at the end
	eventSize = REAL_TO_INT( maxEventSize * ( 1.0f - frameDiff / TIME_FROM_FULL_SIZE_TO_SMALL_SIZE) );

	// we never let the event size get too small
	if( eventSize < minEventSize )
		eventSize = minEventSize;

	// compute how much "angle" we will add to each point to make it rotate as it's getting small
	addAngle = totalAnglesToSpin * (frameDiff / TIME_FROM_FULL_SIZE_TO_SMALL_SIZE);

	// create a triangle around the event
	angle = 0.0f - addAngle;
	tri[ 0 ].x = REAL_TO_INT( (DOUBLE_TO_REAL( Cos( angle ) ) * eventSize) + event->radarLoc.x );
	tri[ 0 ].y = REAL_TO_INT( (DOUBLE_TO_REAL( Sin( angle ) ) * eventSize) + event->radarLoc.y );

	angle = 2.0f * PI / 3.0f - addAngle;
	tri[ 1 ].x = REAL_TO_INT( (DOUBLE_TO_REAL( Cos( angle ) ) * eventSize) + event->radarLoc.x );
	tri[ 1 ].y = REAL_TO_INT( (DOUBLE_TO_REAL( Sin( angle ) ) * eventSize) + event->radarLoc.y );

	angle = -2.0f * PI / 3.0f - addAngle;
	tri[ 2 ].x = REAL_TO_INT( (DOUBLE_TO_REAL( Cos( angle ) ) * eventSize) + event->radarLoc.x );
	tri[ 2 ].y = REAL_TO_INT( (DOUBLE_TO_REAL( Sin( angle ) ) * eventSize) + event->radarLoc.y );

	// translate radar coords to screen coords
	radarToPixel( &tri[ 0 ], &tri[ 0 ], pixelX, pixelY, width, height );
	radarToPixel( &tri[ 1 ], &tri[ 1 ], pixelX, pixelY, width, height );
	radarToPixel( &tri[ 2 ], &tri[ 2 ], pixelX, pixelY, width, height );

	//
	// make the colors we're going to use, when we're at our smallest size we will start to
	// fade the alpha away to transparent so that at our lifetime frame we are completely gone
	//

	// color 1 ------------------
	r = event->color1.red;
	g = event->color1.green;
	b = event->color1.blue;
	a = event->color1.alpha;
	if( currentFrame > event->fadeFrame )
	{

		a = REAL_TO_UNSIGNEDBYTE( (Real)a * (1.0f - (Real)(currentFrame - event->fadeFrame) /
																								(Real)(event->dieFrame - event->fadeFrame) ) );

	}
	startColor = GameMakeColor( r, g, b, a );

	// color 2 ------------------
	r = event->color2.red;
	g = event->color2.green;
	b = event->color2.blue;
	a = event->color2.alpha;
	if( currentFrame > event->fadeFrame )
	{

		a = REAL_TO_UNSIGNEDBYTE( (Real)a * (1.0f - (Real)(currentFrame - event->fadeFrame) /
																								(Real)(event->dieFrame - event->fadeFrame) ) );

	}
	endColor = GameMakeColor( r, g, b, a );

	// draw the lines
	if( ClipLine2D( &tri[ 0 ], &tri[ 1 ], &start, &end, &clipRegion ) )
		TheDisplay->drawLine( start.x, start.y, end.x, end.y, lineWidth, startColor, endColor );
	if( ClipLine2D( &tri[ 1 ], &tri[ 2 ], &start, &end, &clipRegion ) )
		TheDisplay->drawLine( start.x, start.y, end.x, end.y, lineWidth, startColor, endColor );
	if( ClipLine2D( &tri[ 2 ], &tri[ 0 ], &start, &end, &clipRegion ) )
		TheDisplay->drawLine( start.x, start.y, end.x, end.y, lineWidth, startColor, endColor );
}

//-------------------------------------------------------------------------------------------------
/** Draw all the radar events */
//-------------------------------------------------------------------------------------------------
void W3DRadar::drawEvents( Int pixelX, Int pixelY, Int width, Int height )
{
	Int i;

	for( i = 0;  i < MAX_RADAR_EVENTS; i++ )
	{

		// only 'active' events actually have something to draw
		if( m_event[ i ].active == TRUE && m_event[ i ].type != RADAR_EVENT_FAKE )
		{

			// if we haven't played the sound for this event, do it now that we can see it
			if( m_event[ i ].soundPlayed == FALSE && m_event[i].type != RADAR_EVENT_BEACON_PULSE )
			{
				static AudioEventRTS eventSound("RadarEvent");
				TheAudio->addAudioEvent( &eventSound );

			}

			m_event[ i ].soundPlayed = TRUE;

			if ( m_event[ i ].type == RADAR_EVENT_BEACON_PULSE )
				drawSingleBeaconEvent( pixelX, pixelY, width, height, i );
			else
				drawSingleGenericEvent( pixelX, pixelY, width, height, i );

		}

	}

}


//-------------------------------------------------------------------------------------------------
/** Draw all the radar icons */
//-------------------------------------------------------------------------------------------------
void W3DRadar::drawIcons( Int pixelX, Int pixelY, Int width, Int height )
{
	Player *player = rts::getObservedOrLocalPlayer();
	for (RadarObject *heroObj = m_localObjectList; heroObj; heroObj = heroObj->friend_getNext())
	{
		const Object *obj = heroObj->friend_getObject();

		if (!obj->isHero())
			continue;

		if (!canRenderObject(heroObj, player))
			continue;

		drawHeroIcon(pixelX, pixelY, width, height, obj->getPosition());
	}
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
void W3DRadar::updateObjectTexture(TextureClass *texture)
{
	// reset the overlay texture
	SurfaceClass *surface = texture->Get_Surface_Level();
	surface->Clear();
	REF_PTR_RELEASE(surface);

	// rebuild the object overlay
	renderObjectList( m_objectList, texture );
	renderObjectList( m_localObjectList, texture );
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
Bool W3DRadar::canRenderObject( const RadarObject *rObj, const Player *localPlayer )
{
	if (rObj->isTemporarilyHidden())
	{
		return false;
	}

	const Int playerIndex = localPlayer->getPlayerIndex();
	const Object *obj = rObj->friend_getObject();

	//
	// check for shrouded status
	// if object is fogged or shrouded, don't render it
	//
	if (obj->getShroudedStatus(playerIndex) > OBJECTSHROUD_PARTIAL_CLEAR)
	{
		return false;
	}

	//
	// objects with a local only unit priority will only appear on the radar if they
	// are controlled by the local player, or if the local player is an observer (cause
	// they are godlike and can see everything)
	//
	if (obj->getRadarPriority() == RADAR_PRIORITY_LOCAL_UNIT_ONLY &&
		obj->getControllingPlayer() != localPlayer &&
		localPlayer->isPlayerActive() )
	{
		return false;
	}

	//
	// ML-- What the heck is this? local-only and neutral-observer-viewed units are stealthy?? Since when?
	// Now it twinkles for any stealthed object, whether locally controlled or neutral-observer-viewed
	//
	// GeneralsX: Status bits first: they are false for nearly every radar object, and the
	// relationship lookup (viewed player + two map finds) was paid for every one. All four terms are pure reads.
	if (obj->testStatus( OBJECT_STATUS_STEALTHED ) &&
		!obj->testStatus( OBJECT_STATUS_DETECTED ) &&
		!obj->testStatus( OBJECT_STATUS_DISGUISED ) &&
		TheControlBar->getCurrentlyViewedPlayerRelationship(obj->getTeam()) == ENEMIES )
	{
		return false;
	}

	return true;
}

//-------------------------------------------------------------------------------------------------
/** Render an object list into the texture passed in */
//-------------------------------------------------------------------------------------------------
void W3DRadar::renderObjectList( const RadarObject *listHead, TextureClass *texture )
{

	// sanity
	if( listHead == nullptr || texture == nullptr )
		return;

	// get surface for texture to render into
	SurfaceClass *surface = texture->Get_Surface_Level();

	// loop through all objects and draw
	ICoord2D radarPoint;

	Player *player = rts::getObservedOrLocalPlayer();

	SurfaceClass::SurfaceDescription surfaceDesc;
	surface->Get_Description(surfaceDesc);
	int pitch;
	void *pBits = surface->Lock(&pitch);
	const unsigned int bytesPerPixel = Get_Bytes_Per_Pixel(surfaceDesc.Format);

	for( const RadarObject *rObj = listHead; rObj; rObj = rObj->friend_getNext() )
	{
		if (!canRenderObject(rObj, player))
			continue;

		// get object position
		const Object *obj = rObj->friend_getObject();
		const Coord3D *pos = obj->getPosition();

		// ZeroHourEarth 28/11/2026: over World Exploration's own picture (gxRadarSetStreamPicture) a radar cell is some
		// 125 m and the 2x2 blip a 250 m blot: the town's buildings, drawn there already at their own size, stay out (a
		// structure neither the player's nor an enemy's - the civilians'), and the rest is one cell
		const Bool gxSmall = m_gxPictureSize > 0;
		if (gxSmall && obj->isKindOf(KINDOF_STRUCTURE) && obj->getControllingPlayer() != player &&
			player->getRelationship(obj->getTeam()) != ENEMIES)
			continue;

		// compute object position as a radar blip
		radarPoint.x = pos->x / (m_mapExtent.width() / static_cast<float>(RADAR_CELL_WIDTH));
		radarPoint.y = pos->y / (m_mapExtent.height() / static_cast<float>(RADAR_CELL_HEIGHT));

		// get the color we're going to draw in
		Color argbColor = rObj->getColor();

		// adjust the alpha for stealth units so they "fade/blink" on the radar for the controller
		// if( obj->getRadarPriority() == RADAR_PRIORITY_LOCAL_UNIT_ONLY )
		// ML-- What the heck is this? local-only and neutral-observer-viewed units are stealthy?? Since when?
		// Now it twinkles for any stealthed object, whether locally controlled or neutral-observer-viewed
		if( obj->testStatus( OBJECT_STATUS_STEALTHED ) )
		{
			UnsignedByte r, g, b, a;
			GameGetColorComponents( argbColor, &r, &g, &b, &a );

			const UnsignedInt framesForTransition = LOGICFRAMES_PER_SECOND;
			const UnsignedByte minAlpha = 32;

			Real alphaScale = INT_TO_REAL(TheGameLogic->getFrame() % framesForTransition) / (framesForTransition / 2.0f);
			if( alphaScale > 0.0f )
				a = REAL_TO_UNSIGNEDBYTE( ((alphaScale - 1.0f) * (255.0f - minAlpha)) + minAlpha );
			else
				a = REAL_TO_UNSIGNEDBYTE( (alphaScale * (255.0f - minAlpha)) + minAlpha );
			argbColor = GameMakeColor( r, g, b, a );

		}

		const unsigned int pixelColor = ARGB_Color_To_WW3D_Color(surfaceDesc.Format, argbColor);

		// draw the blip, but make sure the points are legal
		if( legalRadarPoint( radarPoint.x, radarPoint.y ) )
			surface->Draw_Pixel( radarPoint.x, radarPoint.y, pixelColor, bytesPerPixel, pBits, pitch );
		if (gxSmall)
			continue;

		radarPoint.y++;
		if( legalRadarPoint( radarPoint.x, radarPoint.y ) )
			surface->Draw_Pixel( radarPoint.x, radarPoint.y, pixelColor, bytesPerPixel, pBits, pitch );

		radarPoint.x++;
		if( legalRadarPoint( radarPoint.x, radarPoint.y ) )
			surface->Draw_Pixel( radarPoint.x, radarPoint.y, pixelColor, bytesPerPixel, pBits, pitch );

		radarPoint.y--;
		if( legalRadarPoint( radarPoint.x, radarPoint.y ) )
			surface->Draw_Pixel( radarPoint.x, radarPoint.y, pixelColor, bytesPerPixel, pBits, pitch );

	}

	surface->Unlock();
	REF_PTR_RELEASE(surface);

}

//-------------------------------------------------------------------------------------------------
/** Shade the color passed in using the height parameter to lighten and darken it.  Colors
	* will be interpolated using the value "height" across the range from loZ to hiZ.  The
	* midZ is the "middle" point, height values above it will be lightened, while
	* lower ones are darkened. */
//-------------------------------------------------------------------------------------------------
void W3DRadar::interpolateColorForHeight( RGBColor *color,
																					Real height,
																					Real hiZ,
																					Real midZ,
																					Real loZ )
{
	const Real howBright = 0.95f;  // bigger is brighter (0.0 to 1.0)
	const Real howDark   = 0.60f;  // bigger is darker (0.0 to 1.0)

	// sanity on map height (flat maps bomb)
	if (hiZ == midZ)
		hiZ = midZ+0.1f;
	if (midZ == loZ)
		loZ = midZ-0.1f;
	if (hiZ == loZ)
		hiZ = loZ+0.2f;

	Real t;
	RGBColor colorTarget;

	// if "over" the middle height, interpolate lighter
	if( height >= midZ )
	{

		// how far are we from the middleZ towards the hi Z
		t = (height - midZ) / (hiZ - midZ);

		// compute what our "lightest" color possible we want to use is
		colorTarget.red = color->red + (1.0f - color->red) * howBright;
		colorTarget.green = color->green + (1.0f - color->green) * howBright;
		colorTarget.blue = color->blue + (1.0f - color->blue) * howBright;

	}
	else  // interpolate darker
	{

		// how far are we from the middleZ towards the low Z
		t = (midZ - height) / (midZ - loZ);

		// compute what the "darkest" color possible we want to use is
		colorTarget.red = color->red + (0.0f - color->red) * howDark;
		colorTarget.green = color->green + (0.0f - color->green) * howDark;
		colorTarget.blue = color->blue + (0.0f - color->blue) * howDark;

	}

	// interpolate toward the target color
	color->red = color->red + (colorTarget.red - color->red) * t;
	color->green = color->green + (colorTarget.green - color->green) * t;
	color->blue = color->blue + (colorTarget.blue - color->blue) * t;

	// keep the color real
	if( color->red < 0.0f )
		color->red = 0.0f;
	if( color->red > 1.0f )
		color->red = 1.0f;
	if( color->green < 0.0f )
		color->green = 0.0f;
	if( color->green > 1.0f )
		color->green = 1.0f;
	if( color->blue < 0.0f )
		color->blue = 0.0f;
	if( color->blue > 1.0f )
		color->blue = 1.0f;

}

///////////////////////////////////////////////////////////////////////////////////////////////////
// PUBLIC METHODS /////////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////////////////////////

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
W3DRadar::W3DRadar()
{

	m_terrainTextureFormat = WW3D_FORMAT_UNKNOWN;
	m_terrainImage = nullptr;
	m_terrainTexture = nullptr;
	m_borderImage = nullptr;
	m_borderTexture = nullptr;
	m_borderW = m_borderH = 0;

	m_overlayTextureFormat = WW3D_FORMAT_UNKNOWN;
	m_overlayImage = nullptr;
	m_overlayTexture = nullptr;

	m_shroudTextureFormat = WW3D_FORMAT_UNKNOWN;
	m_shroudImage = nullptr;
	m_shroudTexture = nullptr;
	m_shroudSurface = nullptr;
	m_shroudSurfaceBits = nullptr;
	m_shroudSurfacePitch = 0;
	m_shroudSurfaceFormat = WW3D_FORMAT_UNKNOWN;
	m_shroudSurfacePixelSize = 0;

	m_textureWidth = RADAR_CELL_WIDTH;
	m_textureHeight = RADAR_CELL_HEIGHT;

	m_reconstructViewBox = TRUE;
	m_viewBoxValid = FALSE;

	for( Int i = 0; i < 4; i++ )
	{
		m_viewBox[ i ].x = 0.0f;
		m_viewBox[ i ].y = 0.0f;
	}

}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
W3DRadar::~W3DRadar()
{

	// delete resources used for the W3D radar
	deleteResources();

}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
void W3DRadar::xfer( Xfer *xfer )
{
	Radar::xfer(xfer);
}

//-------------------------------------------------------------------------------------------------
/** Radar initialization */
//-------------------------------------------------------------------------------------------------
void W3DRadar::init()
{
	ICoord2D size;
	Region2D uv;

	// extending functionality
	Radar::init();

	// gather specific texture format information
	initializeTextureFormats();

	// allocate our terrain texture
	// poolify
	m_terrainTexture = MSGNEW("TextureClass") TextureClass( m_textureWidth, m_textureHeight,
																			 m_terrainTextureFormat, MIP_LEVELS_1 );
	DEBUG_ASSERTCRASH( m_terrainTexture, ("W3DRadar: Unable to allocate terrain texture") );

	// allocate our overlay texture
	m_overlayTexture = MSGNEW("TextureClass") TextureClass( m_textureWidth, m_textureHeight,
																			 m_overlayTextureFormat, MIP_LEVELS_1 );
	DEBUG_ASSERTCRASH( m_overlayTexture, ("W3DRadar: Unable to allocate overlay texture") );

	// set filter type for the overlay texture, try it and see if you like it, I don't ;)
//	m_overlayTexture->Set_Min_Filter( TextureFilterClass::FILTER_TYPE_NONE );
//	m_overlayTexture->Set_Mag_Filter( TextureFilterClass::FILTER_TYPE_NONE );

	// allocate our shroud texture
	m_shroudTexture = MSGNEW("TextureClass") TextureClass( m_textureWidth, m_textureHeight,
																			 m_shroudTextureFormat, MIP_LEVELS_1 );
	DEBUG_ASSERTCRASH( m_shroudTexture, ("W3DRadar: Unable to allocate shroud texture") );
	m_shroudTexture->Get_Filter().Set_Min_Filter( TextureFilterClass::FILTER_TYPE_DEFAULT );
	m_shroudTexture->Get_Filter().Set_Mag_Filter( TextureFilterClass::FILTER_TYPE_DEFAULT );

	//
	// create images used for rendering and set them up with the textures
	//

	//
	// the terrain image, note the UV coords change it from (0,0) in the upper left
	// to (0,0) in the lower left cause that's how we are initially oriented in the
	// world (positive X to the right and positive Y up)
	//
	m_terrainImage = newInstance(Image);
	uv.lo.x = 0.0f;
	uv.lo.y = 1.0f;
	uv.hi.x = 1.0f;
	uv.hi.y = 0.0f;
	m_terrainImage->setStatus( IMAGE_STATUS_RAW_TEXTURE );
	m_terrainImage->setRawTextureData( m_terrainTexture );
	m_terrainImage->setUV( &uv );
	m_terrainImage->setTextureWidth( m_textureWidth );
	m_terrainImage->setTextureHeight( m_textureHeight );
	size.x = m_textureWidth;
	size.y = m_textureHeight;
	m_terrainImage->setImageSize( &size );

	// GeneralsX: The border image: the radar window's margins around a map whose shape differs
	// from the window's, in the map's own out-of-bounds terrain (draw, buildBorderTexture). Same format and orientation.
	m_borderTexture = MSGNEW("TextureClass") TextureClass( m_textureWidth, m_textureHeight, m_terrainTextureFormat, MIP_LEVELS_1 );
	m_borderImage = newInstance(Image);
	m_borderImage->setStatus( IMAGE_STATUS_RAW_TEXTURE );
	m_borderImage->setRawTextureData( m_borderTexture );
	m_borderImage->setUV( &uv );
	m_borderImage->setTextureWidth( m_textureWidth );
	m_borderImage->setTextureHeight( m_textureHeight );
	m_borderImage->setImageSize( &size );
	m_borderW = m_borderH = 0;

	// the overlay image
	m_overlayImage = newInstance(Image);
	uv.lo.x = 0.0f;
	uv.lo.y = 1.0f;
	uv.hi.x = 1.0f;
	uv.hi.y = 0.0f;
	m_overlayImage->setStatus( IMAGE_STATUS_RAW_TEXTURE );
	m_overlayImage->setRawTextureData( m_overlayTexture );
	m_overlayImage->setUV( &uv );
	m_overlayImage->setTextureWidth( m_textureWidth );
	m_overlayImage->setTextureHeight( m_textureHeight );
	size.x = m_textureWidth;
	size.y = m_textureHeight;
	m_overlayImage->setImageSize( &size );

	// the shroud image
	m_shroudImage = newInstance(Image);
	uv.lo.x = 0.0f;
	uv.lo.y = 1.0f;
	uv.hi.x = 1.0f;
	uv.hi.y = 0.0f;
	m_shroudImage->setStatus( IMAGE_STATUS_RAW_TEXTURE );
	m_shroudImage->setRawTextureData( m_shroudTexture );
	m_shroudImage->setUV( &uv );
	m_shroudImage->setTextureWidth( m_textureWidth );
	m_shroudImage->setTextureHeight( m_textureHeight );
	size.x = m_textureWidth;
	size.y = m_textureHeight;
	m_shroudImage->setImageSize( &size );

}

//-------------------------------------------------------------------------------------------------
/** Reset the radar to the initial empty state ready for new data */
//-------------------------------------------------------------------------------------------------
void W3DRadar::reset()
{

	// extending functionality, call base class
	Radar::reset();

	// clear our texture data, but do not delete the resources
	SurfaceClass *surface;

	surface = m_terrainTexture->Get_Surface_Level();
	if( surface )
	{
		surface->Clear();
		REF_PTR_RELEASE(surface);
	}

	surface = m_overlayTexture->Get_Surface_Level();
	if( surface )
	{
		surface->Clear();
		REF_PTR_RELEASE(surface);
	}

	// don't call Clear(); that wips to transparent. do this instead.
	//gs Dude, it's called CLEARshroud.  It needs to clear the shroud.
	clearShroud();

}

//-------------------------------------------------------------------------------------------------
/** Update */
//-------------------------------------------------------------------------------------------------
void W3DRadar::update()
{

	// extend base class
	Radar::update();

}

//-------------------------------------------------------------------------------------------------
/** Reset the radar for the new map data being given to it */
//-------------------------------------------------------------------------------------------------
void W3DRadar::newMap( TerrainLogic *terrain )
{

	//
	// extending functionality, call the base class ... this will cause a reset of the
	// system which will clear out our textures but not free them
	//
	Radar::newMap( terrain );

	// sanity
	if( terrain == nullptr )
		return;

	// build terrain texture
	buildTerrainTexture( terrain );

}

// ------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------
void W3DRadar::buildTerrainTexture( TerrainLogic *terrain )
{
	SurfaceClass *surface;
	RGBColor waterColor;

	// we will want to reconstruct our new view box now
	m_reconstructViewBox = TRUE;
	m_borderW = m_borderH = 0;		// GeneralsX: a new map, a new border (draw builds it for the window it meets)

	// setup our water color
	waterColor.red = TheWaterTransparency->m_radarColor.red;
	waterColor.green = TheWaterTransparency->m_radarColor.green;
	waterColor.blue = TheWaterTransparency->m_radarColor.blue;

	// get the terrain surface to draw in
	surface = m_terrainTexture->Get_Surface_Level();
	DEBUG_ASSERTCRASH( surface, ("W3DRadar: Can't get surface for terrain texture") );
	// GeneralsX: W3DRadar: Guard against null surface level — can occur
	// when terrain texture creation silently fails (e.g. DXVK format fallback still not supported).
	// Without this guard the code dereferences a null pointer and crashes at surfaceDesc offset 0x18.
	if( !surface )
	{
#if !defined(_WIN32)
		fprintf(stderr, "W3DRadar: buildTerrainTexture: null surface level — terrain texture unavailable, skipping terrain build\n");
		fflush(stderr);
#endif
		return;
	}

	// build the terrain
	RGBColor sampleColor;
	RGBColor color;
	Int i, j, samples;
	Int x, y;
	ICoord2D radarPoint;
	Coord3D worldPoint;
	Bridge *bridge;

	SurfaceClass::SurfaceDescription surfaceDesc;
	surface->Get_Description(surfaceDesc);
	int pitch;
	void *pBits = surface->Lock(&pitch);
	const unsigned int bytesPerPixel = Get_Bytes_Per_Pixel(surfaceDesc.Format);

	// GeneralsX @perf ZeroHourEarth 25/11/2026: a pixel's own terrain colour (its ground's colour for its height) is the
	// same whichever neighbour averages it in: worked out once, the first time, and summed in the same order as before -
	// the same texture, with a ninth of the lookups (World Exploration rebuilds the radar at every shift: 8 ms)
	std::vector<RGBColor> gxTerrainColor((size_t)m_textureWidth * m_textureHeight);
	std::vector<UnsignedByte> gxHaveColor((size_t)m_textureWidth * m_textureHeight, 0);

	for( y = 0; y < m_textureHeight; y++ )
	{

		for( x = 0; x < m_textureWidth; x++ )
		{

			// what point are we inspecting
			radarPoint.x = x;
			radarPoint.y = y;
			radarToWorld2D( &radarPoint, &worldPoint );

			// check to see if this point is part of a working bridge
			Bool workingBridge = FALSE;
			bridge = TheTerrainLogic->findBridgeAt( &worldPoint );
			if( bridge != nullptr )
			{
				Object *obj = TheGameLogic->findObjectByID( bridge->peekBridgeInfo()->bridgeObjectID );

				if( obj )
				{
					BodyModuleInterface *body = obj->getBodyModule();

					if( body->getDamageState() != BODY_RUBBLE )
						workingBridge = TRUE;

				}

			}

			// create a color based on the Z height of the map
			Real waterZ;
			if( workingBridge == FALSE && terrain->isUnderwater( worldPoint.x, worldPoint.y, &waterZ ) )
			{
				const Int waterSamplesAway = 1;		// how many "tiles" from the center tile we will sample away
																					// to average a color for the tile color

				sampleColor.red = sampleColor.green = sampleColor.blue = 0.0f;
				samples = 0;

				for( j = y - waterSamplesAway; j <= y + waterSamplesAway; j++ )
				{

					if( j >= 0 && j < m_textureHeight )
					{

						for( i = x - waterSamplesAway; i <= x + waterSamplesAway; i++ )
						{

							if( i >= 0 && i < m_textureWidth )
							{

								// the the world point we are concerned with
								radarPoint.x = i;
								radarPoint.y = j;
								radarToWorld2D( &radarPoint, &worldPoint );

								// get color for this Z and add to our sample color
								Real underwaterZ;
								if( terrain->isUnderwater( worldPoint.x, worldPoint.y, nullptr, &underwaterZ ) )
								{
									// this is our "color" for water
									color = waterColor;

									// interpolate the water color for height in the water table
									interpolateColorForHeight( &color, underwaterZ, waterZ,
																						 waterZ,
																						 m_mapExtent.lo.z );

									// add color to our samples
									sampleColor.red += color.red;
									sampleColor.green += color.green;
									sampleColor.blue += color.blue;
									samples++;

								}

							}

						}

					}

				}

				// prevent divide by zeros
				if( samples == 0 )
					samples = 1;

				// set the color to an average of the colors read
				color.red = sampleColor.red / (Real)samples;
				color.green = sampleColor.green / (Real)samples;
				color.blue = sampleColor.blue / (Real)samples;

			}
			else  // regular terrain ...
			{
				const Int samplesAway = 1;  // how many "tiles" from the center tile we will sample away
																		// to average a color for the tile color

				sampleColor.red = sampleColor.green = sampleColor.blue = 0.0f;
				samples = 0;

				for( j = y - samplesAway; j <= y + samplesAway; j++ )
				{

					if( j >= 0 && j < m_textureHeight )
					{

						for( i = x - samplesAway; i <= x + samplesAway; i++ )
						{

							if( i >= 0 && i < m_textureWidth )
							{

								// the the world point we are concerned with (a pixel whose colour is known needs it no more:
								// a bridge's colour does not use it)
								radarPoint.x = i;
								radarPoint.y = j;
								if( workingBridge || !gxHaveColor[ (size_t)j * m_textureWidth + i ] )
									radarToWorld( &radarPoint, &worldPoint );

								// get the color we're going to use here
								if( workingBridge )
								{
									AsciiString bridgeTName = bridge->getBridgeTemplateName();
									TerrainRoadType *bridgeTemplate = TheTerrainRoads->findBridge( bridgeTName );

									// sanity
									DEBUG_ASSERTCRASH( bridgeTemplate, ("W3DRadar::buildTerrainTexture - Can't find bridge template for '%s'", bridgeTName.str()) );

									// use bridge color
									if ( bridgeTemplate )
										color = bridgeTemplate->getRadarColor();
									else
										color.setFromInt(0xffffffff);
									//
									// we won't use the height of the terrain at this sample point, we will
									// instead use the height for the entire bridge
									//
									Real bridgeHeight = (bridge->peekBridgeInfo()->fromLeft.z +
																			 bridge->peekBridgeInfo()->fromRight.z +
																			 bridge->peekBridgeInfo()->toLeft.z +
																			 bridge->peekBridgeInfo()->toRight.z) / 4.0f;

									// interpolate the color, but use the bridge height, not the terrain height
									interpolateColorForHeight( &color, bridgeHeight,
																						 getTerrainAverageZ(),
																						 m_mapExtent.hi.z, m_mapExtent.lo.z );

								}
								else
								{
									const size_t at = (size_t)j * m_textureWidth + i;
									if( gxHaveColor[ at ] )
									{
										color = gxTerrainColor[ at ];
									}
									else
									{

										// get the color at this point
										TheTerrainVisual->getTerrainColorAt( worldPoint.x, worldPoint.y, &color );

										// interpolate the color for height
										interpolateColorForHeight( &color, worldPoint.z, getTerrainAverageZ(),
																							 m_mapExtent.hi.z, m_mapExtent.lo.z );

										gxTerrainColor[ at ] = color;
										gxHaveColor[ at ] = 1;

									}

								}

								// add color to our samples
								sampleColor.red += color.red;
								sampleColor.green += color.green;
								sampleColor.blue += color.blue;
								samples++;

							}

						}

					}

				}

				// prevent divide by zeros
				if( samples == 0 )
					samples = 1;

				// set the color to an average of the colors read
				color.red = sampleColor.red / (Real)samples;
				color.green = sampleColor.green / (Real)samples;
				color.blue = sampleColor.blue / (Real)samples;

			}

			// draw the pixel for the terrain at this point, note that because of the orientation
			// of our world we draw it with positive y in the "up" direction
			const Color argbColor = GameMakeColor( color.red * 255, color.green * 255, color.blue * 255, 255 );
			const unsigned int pixelColor = ARGB_Color_To_WW3D_Color(surfaceDesc.Format, argbColor);
			surface->Draw_Pixel( x, y, pixelColor, bytesPerPixel, pBits, pitch );

		}

	}

	// all done with the surface
	surface->Unlock();
	REF_PTR_RELEASE(surface);

}

//-------------------------------------------------------------------------------------------------
/** GeneralsX: The border texture for a radar window of width x height pixels: the world
	* rectangle that window shows at the map image's own scale (findDrawPositions: the map fitted whole, centred), in the
	* out-of-bounds terrain tiles' own colours, dimmed, fading to a plain colour past the height map's border - and nothing
	* derived from the playable map (see the loop). Reads the terrain only; changes no radar mapping. */
//-------------------------------------------------------------------------------------------------
void W3DRadar::buildBorderTexture( Int width, Int height )
{
	m_borderW = width;
	m_borderH = height;
	const Real mapW = m_mapExtent.width(), mapH = m_mapExtent.height();
	if( m_borderTexture == nullptr || TheTerrainLogic == nullptr || TheTerrainVisual == nullptr || width <= 0 || height <= 0 || mapW <= 0.0f || mapH <= 0.0f )
		return;
	SurfaceClass *surface = m_borderTexture->Get_Surface_Level();
	if( surface == nullptr )
		return;
	const Real scale = min( (Real)width / mapW, (Real)height / mapH );
	const Real viewW = (Real)width / scale, viewH = (Real)height / scale;
	const Real x0 = m_mapExtent.lo.x - (viewW - mapW) * 0.5f, y0 = m_mapExtent.lo.y - (viewH - mapH) * 0.5f;
	// The height map we really have: the playable area plus its border (none on some maps). The colour lookup clamps past
	// it ONTO THE NEAREST CELL, which is a playable one when the border is thin or absent - so every sample is
	// clamped here first, and one that still lands on the playable map gets a plain margin colour.
	Region3D bordered;
	TheTerrainLogic->getExtentIncludingBorder( &bordered );
	const Real half = MAP_XY_FACTOR * 0.5f;
	const Real FADE_CELLS = 4.0f;
	const Real GUARD = MAP_XY_FACTOR * 1.5f;		///< more than one cell: the tile looked up is never a playable one
	RGBColor plain;
	plain.red = 0.05f;
	plain.green = 0.06f;
	plain.blue = 0.07f;
	SurfaceClass::SurfaceDescription surfaceDesc;
	surface->Get_Description( surfaceDesc );
	int pitch;
	void *pBits = surface->Lock( &pitch );
	const unsigned int bytesPerPixel = Get_Bytes_Per_Pixel( surfaceDesc.Format );
	for( Int y = 0; y < m_textureHeight; y++ )
	{
		const Real wy = y0 + ((Real)y + 0.5f) * viewH / (Real)m_textureHeight;
		for( Int x = 0; x < m_textureWidth; x++ )
		{
			Real wx = x0 + ((Real)x + 0.5f) * viewW / (Real)m_textureWidth, sy = wy;
			// Past the height map's own data the lookups would repeat its last cell across the margin as streaks: fade from
			// the real out-of-bounds terrain to the plain margin colour over FADE_CELLS instead.
			const Real outside = max( max( bordered.lo.x - wx, wx - bordered.hi.x ), max( bordered.lo.y - sy, sy - bordered.hi.y ) );
			const Real fade = clamp( 0.0f, outside / (FADE_CELLS * MAP_XY_FACTOR), 1.0f );
			wx = clamp( bordered.lo.x + half, wx, bordered.hi.x - half );
			sy = clamp( bordered.lo.y + half, sy, bordered.hi.y - half );
			RGBColor color;
			// Nothing of the playable map, shrouded or not, may reach the margin: not its texels (filtering at the map image's
			// edge blends them in), not a playable cell the lookup clamps onto, nor anything
			// next to it. So the plain colour wherever the sample - after the clamp - lies within GUARD of the
			// playable extent.
			if( fade >= 1.0f || (wx > m_mapExtent.lo.x - GUARD && wx < m_mapExtent.hi.x + GUARD && sy > m_mapExtent.lo.y - GUARD
					&& sy < m_mapExtent.hi.y + GUARD) )
				color = plain;
			else
			{
				// The out-of-bounds TILE colour only: no height shading (it is normalised by the whole map's heights, playable
				// peaks included) and no water lookup (a water polygon crossing the boundary takes its level
				// from the playable side). A tile is one cell and GUARD keeps it outside the playable map.
				TheTerrainVisual->getTerrainColorAt( wx, sy, &color );
				// out of bounds: darker and a little greyer, so the playable map stays the brightest thing in the frame
				const Real l = 0.30f * color.red + 0.59f * color.green + 0.11f * color.blue;
				color.red = (color.red * 0.6f + l * 0.4f) * 0.45f;
				color.green = (color.green * 0.6f + l * 0.4f) * 0.45f;
				color.blue = (color.blue * 0.6f + l * 0.4f) * 0.45f;
				color.red += (plain.red - color.red) * fade;
				color.green += (plain.green - color.green) * fade;
				color.blue += (plain.blue - color.blue) * fade;
			}
			const Color argbColor = GameMakeColor( color.red * 255, color.green * 255, color.blue * 255, 255 );
			surface->Draw_Pixel( x, y, ARGB_Color_To_WW3D_Color( surfaceDesc.Format, argbColor ), bytesPerPixel, pBits, pitch );
		}
	}
	surface->Unlock();
	REF_PTR_RELEASE( surface );
}

// ------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
void W3DRadar::clearShroud()
{
#if ENABLE_CONFIGURABLE_SHROUD
	if (!gxShroudDrawn())
		return;
#endif

	// GeneralsX @bugfix felipebraz 10/06/2025 Defensive null check: on macOS/DXVK the underlying
	// D3D texture creation may fail silently (DX8_ErrorCode is a no-op in non-debug builds), leaving
	// Get_Surface_Level() returning nullptr. reset() already does this for the other textures.
	if (!m_shroudTexture)
		return;

	SurfaceClass *surface = m_shroudTexture->Get_Surface_Level();
	if (!surface)
		return;

	// fill to clear, shroud will make black.  Don't want to make something black that logic can't clear

	int pitch;
	void *pBits = surface->Lock(&pitch);
	const unsigned int bytesPerPixel = surface->Get_Bytes_Per_Pixel();
	const Color color = GameMakeColor( 0, 0, 0, 0 );

	for( Int y = 0; y < m_textureHeight; y++ )
	{
		surface->Draw_H_Line(y, 0, m_textureWidth-1, color, bytesPerPixel, pBits, pitch);
	}

	surface->Unlock();
	REF_PTR_RELEASE(surface);
}

// ------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
void W3DRadar::setShroudLevel(Int shroudX, Int shroudY, CellShroudStatus setting)
{
#if ENABLE_CONFIGURABLE_SHROUD
	if (!gxShroudDrawn())
		return;
#endif

	W3DShroud* shroud = TheTerrainRenderObject ? TheTerrainRenderObject->getShroud() : nullptr;
	if (!shroud)
		return;

	Int mapMinX = shroudX * shroud->getCellWidth();
	Int mapMinY = shroudY * shroud->getCellHeight();
	Int mapMaxX = (shroudX+1) * shroud->getCellWidth();
	Int mapMaxY = (shroudY+1) * shroud->getCellHeight();

	ICoord2D radarPoint;
	Coord3D worldPoint;

	worldPoint.x = mapMinX;
	worldPoint.y = mapMinY;
	worldToRadar( &worldPoint, &radarPoint );
	const Int radarMinX = radarPoint.x;
	const Int radarMinY = radarPoint.y;

	worldPoint.x = mapMaxX;
	worldPoint.y = mapMaxY;
	worldToRadar( &worldPoint, &radarPoint );
	const Int radarMaxX = radarPoint.x;
	const Int radarMaxY = radarPoint.y;

	// Int radarMinX = REAL_TO_INT_FLOOR(mapMinX / getXSample());
	// Int radarMinY = REAL_TO_INT_FLOOR(mapMinY / getYSample());
	// Int radarMaxX = REAL_TO_INT_CEIL(mapMaxX / getXSample());
	// Int radarMaxY = REAL_TO_INT_CEIL(mapMaxY / getYSample());

	/// @todo srj -- this really needs to smooth the display!

	//Logic is saying shroud.  We can add alpha levels here in client if needed.
	// W3DShroud is a 0-255 alpha byte.  Logic shroud is a double reference count.
	Int alpha;
	if( setting == CELLSHROUD_SHROUDED )
		alpha = 255;
	else if( setting == CELLSHROUD_FOGGED )
		alpha = 127;///< @todo placeholder to get feedback on logic work while graphic side being decided
	else
		alpha = 0;

	if (m_shroudSurface == nullptr)
	{
		// This is expensive.
		SurfaceClass* surface = m_shroudTexture->Get_Surface_Level();
		DEBUG_ASSERTCRASH( surface, ("W3DRadar: Can't get surface for Shroud texture") );
		SurfaceClass::SurfaceDescription surfaceDesc;
		surface->Get_Description(surfaceDesc);
		int pitch;
		void *pBits = surface->Lock(&pitch);
		const unsigned int bytesPerPixel = Get_Bytes_Per_Pixel(surfaceDesc.Format);
		const Color argbColor = GameMakeColor( 0, 0, 0, alpha );
		const unsigned int pixelColor = ARGB_Color_To_WW3D_Color(surfaceDesc.Format, argbColor);

		for( Int y = radarMinY; y <= radarMaxY; ++y )
		{
			for( Int x = radarMinX; x <= radarMaxX; ++x )
			{
				surface->Draw_Pixel( x, y, pixelColor, bytesPerPixel, pBits, pitch );
			}
		}

		surface->Unlock();
		REF_PTR_RELEASE(surface);
	}
	else
	{
		// This is cheap.
		DEBUG_ASSERTCRASH(m_shroudSurfaceBits != nullptr, ("W3DRadar::setShroudLevel: m_shroudSurfaceBits is not expected null"));
		DEBUG_ASSERTCRASH(m_shroudSurfaceFormat != WW3D_FORMAT_UNKNOWN, ("W3DRadar::setShroudLevel: m_shroudSurfaceFormat is not expected UNKNOWN"));
		DEBUG_ASSERTCRASH(m_shroudSurfacePixelSize != 0, ("W3DRadar::setShroudLevel: m_shroudSurfacePixelSize is not expected 0"));
		const Color argbColor = GameMakeColor( 0, 0, 0, alpha );
		const unsigned int pixelColor = ARGB_Color_To_WW3D_Color(m_shroudSurfaceFormat, argbColor);

		for( Int y = radarMinY; y <= radarMaxY; ++y )
		{
			for( Int x = radarMinX; x <= radarMaxX; ++x )
			{
				m_shroudSurface->Draw_Pixel( x, y, pixelColor, m_shroudSurfacePixelSize, m_shroudSurfaceBits, m_shroudSurfacePitch );
			}
		}
	}
}

void W3DRadar::beginSetShroudLevel()
{
	DEBUG_ASSERTCRASH( m_shroudSurface == nullptr, ("W3DRadar::beginSetShroudLevel: m_shroudSurface is expected null") );
	m_shroudSurface = m_shroudTexture->Get_Surface_Level();
	DEBUG_ASSERTCRASH( m_shroudSurface != nullptr, ("W3DRadar::beginSetShroudLevel: Can't get surface for Shroud texture") );

	SurfaceClass::SurfaceDescription surfaceDesc;
	m_shroudSurface->Get_Description(surfaceDesc);
	m_shroudSurfaceBits = m_shroudSurface->Lock(&m_shroudSurfacePitch);
	m_shroudSurfaceFormat = surfaceDesc.Format;
	m_shroudSurfacePixelSize = Get_Bytes_Per_Pixel(surfaceDesc.Format);
}

void W3DRadar::endSetShroudLevel()
{
	DEBUG_ASSERTCRASH( m_shroudSurface != nullptr, ("W3DRadar::endSetShroudLevel: m_shroudSurface is not expected null") );
	if (m_shroudSurfaceBits != nullptr)
	{
		m_shroudSurface->Unlock();
		m_shroudSurfaceBits = nullptr;
		m_shroudSurfacePitch = 0;
		m_shroudSurfaceFormat = WW3D_FORMAT_UNKNOWN;
		m_shroudSurfacePixelSize = 0;
	}
	REF_PTR_RELEASE(m_shroudSurface);
}

//-------------------------------------------------------------------------------------------------
/** Actually draw the radar at the screen coordinates provided
	* NOTE about how drawing works: The radar images are computed at samples across the
	* map and are built into a "square" texture area.  At the time of drawing and computing
	* radar<->world coords we consider the "ratio" of width to height of the map dimensions
	* so that when we draw we preserve the aspect ratio of the map and don't squish it in
	* any direction that would cause the map to be distorted.  Extra blank space is drawn
	* around the radar images to keep the whole radar area covered when the map displayed
	* is "long" or "tall" */
//-------------------------------------------------------------------------------------------------
void W3DRadar::draw( Int pixelX, Int pixelY, Int width, Int height )
{
	// if the local player does not have a radar then we can't draw anything
	if( !rts::localPlayerHasRadar() )
		return;

	//
	// given a upper left corner at pixelX|Y and a width and height to draw into, figure out
	// where we should start and end the image so that the final drawn image has the
	// same ratio as the map and isn't stretched or distorted
	//
	ICoord2D ul, lr;
	findDrawPositions( pixelX, pixelY, width, height, &ul, &lr );

	Int scaledWidth = lr.x - ul.x;
	Int scaledHeight = lr.y - ul.y;

	// GeneralsX @feature ZeroHourEarth: the stream view - an enlarged map image slid under the window, so everything
	// below is clipped to the window, and there are no margins to fill
	const Bool streamView = isStreamView();
	const Bool wasClipping = TheDisplay->isClippingEnabled();
	if( streamView )
	{
		IRegion2D clip;
		clip.lo.x = pixelX; clip.lo.y = pixelY;
		clip.hi.x = pixelX + width; clip.hi.y = pixelY + height;
		TheDisplay->setClipRegion( &clip );
	}

	// draw black border areas where we need map
	// GeneralsX: ...unless the border image can fill them: the map's own out-of-bounds terrain,
	// dimmed, at the map image's scale.
	// The thin line still marks where the playable map ends.
	// GeneralsX: Not in the legacy look: there the radar is retail's again, black margins included
	//
	const Bool border = !streamView && !gxRadarRetailMargins && m_borderImage != nullptr && (scaledWidth < width - 1 || scaledHeight < height - 1);
	if( border )
	{
		if( m_borderW != width || m_borderH != height )
			buildBorderTexture( width, height );
		TheDisplay->drawImage( m_borderImage, pixelX, pixelY, pixelX + width, pixelY + height );
	}
	Color fillColor = GameMakeColor( 0, 0, 0, 255 );
	Color lineColor = GameMakeColor( 50, 50, 50, 255 );
	if( streamView )
	{
		// no margins: the map image covers the window
	}
	else if( m_mapExtent.width()/width >= m_mapExtent.height()/height )
	{

		// draw horizontal bars at top and bottom
		if( !border )
		{
			TheDisplay->drawFillRect( pixelX, pixelY, width, ul.y - pixelY - 1, fillColor );
			TheDisplay->drawFillRect( pixelX, lr.y + 1, width, pixelY + height - lr.y - 1, fillColor);
		}
		TheDisplay->drawLine(pixelX, ul.y, pixelX + width, ul.y, 1, lineColor);
		TheDisplay->drawLine(pixelX, lr.y + 1, pixelX + width, lr.y + 1, 1, lineColor);

	}
	else
	{

		// draw vertical bars to the left and right
		if( !border )
		{
			TheDisplay->drawFillRect( pixelX, pixelY, ul.x - pixelX - 1, height, fillColor );
			TheDisplay->drawFillRect( lr.x + 1, pixelY, width - (lr.x - pixelX) - 1, height, fillColor );
		}
		TheDisplay->drawLine(ul.x, pixelY, ul.x, pixelY + height, 1, lineColor);
		TheDisplay->drawLine(lr.x + 1, pixelY, lr.x + 1, pixelY + height, 1, lineColor);

	}

	// draw the terrain texture (ZeroHourEarth: or World Exploration's own map picture, when it handed one over)
	if( gxTakePicture() )
		TheDisplay->drawImage( m_gxPictureImage, ul.x, ul.y, lr.x, lr.y );
	else
		TheDisplay->drawImage( m_terrainImage, ul.x, ul.y, lr.x, lr.y );

	// refresh the overlay texture once every so many frames
	if( TheGameClient->getFrame() % OVERLAY_REFRESH_RATE == 0 )
	{
		updateObjectTexture(m_overlayTexture);
	}

	// draw the overlay image
 	TheDisplay->drawImage( m_overlayImage, ul.x, ul.y, lr.x, lr.y );

	// draw the shroud image
#if ENABLE_CONFIGURABLE_SHROUD
	if( gxShroudDrawn() )
#else
	if (true)
#endif
	{
		TheDisplay->drawImage( m_shroudImage, ul.x, ul.y, lr.x, lr.y );
	}

	// draw any icons
	drawIcons( ul.x, ul.y, scaledWidth, scaledHeight );

	// ZeroHourEarth: the zombie run's areas as frames (gxRadarStreamAreas); the clipping keeps them on the radar
	if( streamView && gxRadarStreamAreas != nullptr )
	{
		static Real rects[64 * 4];
		static Color colors[64];
		const Int n = gxRadarStreamAreas( rects, colors, 64 );
		const Real cellW = m_mapExtent.width() / static_cast<float>(RADAR_CELL_WIDTH);
		const Real cellH = m_mapExtent.height() / static_cast<float>(RADAR_CELL_HEIGHT);
		for( Int i = 0; i < n; ++i )
		{
			ICoord2D c0, c1, p0, p1;
			c0.x = REAL_TO_INT_FLOOR( rects[i * 4 + 0] / cellW );
			c0.y = REAL_TO_INT_FLOOR( rects[i * 4 + 1] / cellH );
			c1.x = REAL_TO_INT_FLOOR( rects[i * 4 + 2] / cellW );
			c1.y = REAL_TO_INT_FLOOR( rects[i * 4 + 3] / cellH );
			radarToPixel( &c0, &p0, ul.x, ul.y, scaledWidth, scaledHeight );
			radarToPixel( &c1, &p1, ul.x, ul.y, scaledWidth, scaledHeight );
			// ZeroHourEarth 23/11/2026: the lines are not clipped by the display - a frame off the radar (a conquest town
			// kilometres away) was drawn over the battlefield. Cut it to the radar's square; an edge outside it is left out.
			const Int rx0 = pixelX, ry0 = pixelY, rx1 = pixelX + width - 1, ry1 = pixelY + height - 1;
			const Int lx = p0.x < p1.x ? p0.x : p1.x, hx = p0.x < p1.x ? p1.x : p0.x;
			const Int ly = p0.y < p1.y ? p0.y : p1.y, hy = p0.y < p1.y ? p1.y : p0.y;
			if( hx < rx0 || lx > rx1 || hy < ry0 || ly > ry1 )
				continue;
			const Int cx0 = lx < rx0 ? rx0 : lx, cx1 = hx > rx1 ? rx1 : hx;
			const Int cy0 = ly < ry0 ? ry0 : ly, cy1 = hy > ry1 ? ry1 : hy;
			const Real w = 2.0f;
			if( ly >= ry0 ) TheDisplay->drawLine( cx0, ly, cx1, ly, w, colors[i] );
			if( hy <= ry1 ) TheDisplay->drawLine( cx0, hy, cx1, hy, w, colors[i] );
			if( lx >= rx0 ) TheDisplay->drawLine( lx, cy0, lx, cy1, w, colors[i] );
			if( hx <= rx1 ) TheDisplay->drawLine( hx, cy0, hx, cy1, w, colors[i] );
		}
	}

	// GeneralsX @feature ZeroHourEarth: the player's units off the shown part, held on its edge (gxRadarStreamDots)
	if( streamView && gxRadarStreamDots != nullptr && ThePlayerList != nullptr && ThePlayerList->getLocalPlayer() != nullptr )
	{
		static Coord3D pos[256];
		static Bool always[256];
		const Int n = gxRadarStreamDots( pos, always, 256 );
		const Color own = ThePlayerList->getLocalPlayer()->getPlayerColor();
		const Color dark = GameMakeColor( 0, 0, 0, 255 );
		const Int x0 = pixelX + 4, y0 = pixelY + 4, x1 = pixelX + width - 5, y1 = pixelY + height - 5;
		std::vector<Int> drawn;		// one dot a radar pixel cell: a group reads as one
		for( Int i = 0; i < n; ++i )
		{
			ICoord2D cell, at;
			cell.x = REAL_TO_INT_FLOOR( pos[i].x / (m_mapExtent.width() / static_cast<float>(RADAR_CELL_WIDTH)) );
			cell.y = REAL_TO_INT_FLOOR( pos[i].y / (m_mapExtent.height() / static_cast<float>(RADAR_CELL_HEIGHT)) );
			radarToPixel( &cell, &at, ul.x, ul.y, scaledWidth, scaledHeight );
			const Bool outside = at.x < x0 || at.y < y0 || at.x > x1 || at.y > y1;
			if( !outside && !always[i] )
				continue;
			at.x = at.x < x0 ? x0 : at.x > x1 ? x1 : at.x;
			at.y = at.y < y0 ? y0 : at.y > y1 ? y1 : at.y;
			const Int key = (at.x / 5) * 4096 + (at.y / 5);
			if( std::find( drawn.begin(), drawn.end(), key ) != drawn.end() )
				continue;
			drawn.push_back( key );
			TheDisplay->drawFillRect( at.x - 3, at.y - 3, 7, 7, dark );
			TheDisplay->drawFillRect( at.x - 2, at.y - 2, 5, 5, own );
		}
	}

	// draw any radar events
	drawEvents( ul.x, ul.y, scaledWidth, scaledHeight );

	if( m_reconstructViewBox )
	{
		reconstructViewBox();
	}

	// draw the view region on top of the radar reconstructing if necessary
	drawViewBox( ul.x, ul.y, scaledWidth, scaledHeight );

	if( streamView )
		TheDisplay->enableClipping( wasClipping );

}

// ------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------
void W3DRadar::refreshTerrain( TerrainLogic *terrain )
{

	// extend base class
	Radar::refreshTerrain( terrain );

	// rebuild the entire terrain texture
	buildTerrainTexture( terrain );

}

// ------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------
void W3DRadar::refreshObjects()
{
	if constexpr (OVERLAY_REFRESH_RATE > 1)
	{
		if (m_overlayTexture != nullptr)
		{
			updateObjectTexture(m_overlayTexture);
		}
	}
}

// ------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------
void W3DRadar::notifyViewChanged()
{
	m_reconstructViewBox = TRUE;
}


///The following is an "archive" of an attempt to foil the mapshroud hack... saved for later, since it is too close to release to try it


/*
 *
	void W3DRadar::renderObjectList( const RadarObject *listHead, TextureClass *texture )
{

	// sanity
	if( listHead == nullptr || texture == nullptr )
		return;

	// get surface for texture to render into
	SurfaceClass *surface = texture->Get_Surface_Level();

	// loop through all objects and draw
	ICoord2D radarPoint;

	Player *player = rts::getObservedOrLocalPlayer();
	const Int playerIndex = player->getPlayerIndex();

	UnsignedByte minAlpha = 8;

	int pitch;
	void *pBits = surface->Lock(&pitch);
	const unsigned int bytesPerPixel = surface->Get_Bytes_Per_Pixel();

	for( const RadarObject *rObj = listHead; rObj; rObj = rObj->friend_getNext() )
	{
    UnsignedByte h = (UnsignedByte)(rObj->isTemporarilyHidden());
    if ( h )
			continue;

    UnsignedByte a = 0;

		// get object
		const Object *obj = rObj->friend_getObject();
		UnsignedByte r = 1;   // all decoys

		// get the color we're going to draw in
		UnsignedInt c = 0xfe000000;// this is a decoy
    c |= (UnsignedInt)( obj->testStatus( OBJECT_STATUS_STEALTHED ) );//so is this

		// check for shrouded status
		UnsignedByte k =  (UnsignedByte)(obj->getShroudedStatus(playerIndex) > OBJECTSHROUD_PARTIAL_CLEAR);
    if ( k || a)
			continue;	//object is fogged or shrouded, don't render it.

 		//
 		// objects with a local only unit priority will only appear on the radar if they
 		// are controlled by the local player, or if the local player is an observer (cause
		// they are godlike and can see everything)
 		//
 		if( obj->getRadarPriority() == RADAR_PRIORITY_LOCAL_UNIT_ONLY &&
				obj->getControllingPlayer() != player &&
				player->isPlayerActive() )
 			continue;

    UnsignedByte g = c|a;
    UnsignedByte b = h|a;
		// get object position
		const Coord3D *pos = obj->getPosition();

		// compute object position as a radar blip
		radarPoint.x = pos->x / (m_mapExtent.width() / RADAR_CELL_WIDTH);
		radarPoint.y = pos->y / (m_mapExtent.height() / RADAR_CELL_HEIGHT);


		const UnsignedInt framesForTransition = LOGICFRAMES_PER_SECOND;



		// adjust the alpha for stealth units so they "fade/blink" on the radar for the controller
		// if( obj->getRadarPriority() == RADAR_PRIORITY_LOCAL_UNIT_ONLY )
		// ML-- What the heck is this? local-only and neutral-observier-viewed units are stealthy?? Since when?
		// Now it twinkles for any stealthed object, whether locally controlled or neutral-observier-viewed
    c = rObj->getColor();

		if( g & r )
		{
		  Real alphaScale = INT_TO_REAL(TheGameLogic->getFrame() % framesForTransition) / (framesForTransition * 0.5f);
      minAlpha <<= 2; // decoy

 			if ( ( obj->isLocallyControlled() == (Bool)a ) // another decoy, comparing the return of this non-inline with a local
        && !obj->testStatus( OBJECT_STATUS_DISGUISED )
        && !obj->testStatus( OBJECT_STATUS_DETECTED )
        && ++a != 0 // The trick is that this increment does not occur unless all three above conditions are true
        && minAlpha == 32  // tricksy hobbit decoy
        && c != 0 )        // ditto
      {
        g = (UnsignedByte)(rObj->getColor());
        continue;
      }

      a |= k | b;
			GameGetColorComponentsWithCheatSpy( c, &r, &g, &b, &a );//this function does not touch the low order bit in 'a'


			if( alphaScale > 0.0f )
				a = REAL_TO_UNSIGNEDBYTE( ((alphaScale - 1.0f) * (255.0f - minAlpha)) + minAlpha );
			else
				a = REAL_TO_UNSIGNEDBYTE( (alphaScale * (255.0f - minAlpha)) + minAlpha );
			c = GameMakeColor( r, g, b, a );

		}




		// draw the blip, but make sure the points are legal
		if( legalRadarPoint( radarPoint.x, radarPoint.y ) )
			surface->Draw_Pixel( radarPoint.x, radarPoint.y, c, bytesPerPixel, pBits, pitch );

		radarPoint.x++;
		if( legalRadarPoint( radarPoint.x, radarPoint.y ) )
			surface->Draw_Pixel( radarPoint.x, radarPoint.y, c, bytesPerPixel, pBits, pitch );

		radarPoint.y++;
		if( legalRadarPoint( radarPoint.x, radarPoint.y ) )
			surface->Draw_Pixel( radarPoint.x, radarPoint.y, c, bytesPerPixel, pBits, pitch );

		radarPoint.x--;
		if( legalRadarPoint( radarPoint.x, radarPoint.y ) )
			surface->Draw_Pixel( radarPoint.x, radarPoint.y, c, bytesPerPixel, pBits, pitch );




	}

	surface->Unlock();
	REF_PTR_RELEASE(surface);

}


 *
 */
