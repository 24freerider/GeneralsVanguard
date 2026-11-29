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

// FILE: W3DRadar.h ///////////////////////////////////////////////////////////////////////////////
// Author: Colin Day, January 2002
// Desc:   W3D radar implementation, this has the necessary device dependent drawing
//				 necessary for the radar

///////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

// INCLUDES ///////////////////////////////////////////////////////////////////////////////////////
#include "Common/Radar.h"
#include "WW3D2/ww3dformat.h"

// FORWARD REFERENCES /////////////////////////////////////////////////////////////////////////////
class TextureClass;
class SurfaceClass;
class TerrainLogic;

/// GeneralsX @feature ZeroHourEarth 28/11/2026: World Exploration's own map picture under the radar (GXWorldStream's
/// minimap: the satellite, water, roads, buildings) - size x size RGB, rows south to north, spanning the map's extent as
/// the terrain texture does; drawn in its place while set. Any thread: the radar takes it in on its next draw. nullptr /
/// 0: the game's own terrain picture again.
void gxRadarSetStreamPicture(const unsigned char *rgb, int size);

// PROTOTYPES /////////////////////////////////////////////////////////////////////////////////////
//-------------------------------------------------------------------------------------------------
/** W3D radar class.  This has the device specific implementation of the radar such as
	* the drawing routines */
//-------------------------------------------------------------------------------------------------
class W3DRadar : public Radar
{

public:

	W3DRadar();
	virtual ~W3DRadar() override;

	virtual void xfer( Xfer *xfer ) override;

	virtual void init() override;																		///< subsystem init
	virtual void update() override;																	///< subsystem update
	virtual void reset() override;																		///< subsystem reset

	virtual void newMap( TerrainLogic *terrain ) override;				///< reset radar for new map

	virtual void draw( Int pixelX, Int pixelY, Int width, Int height ) override;		///< draw the radar

	virtual void clearShroud() override;
	virtual void setShroudLevel(Int x, Int y, CellShroudStatus setting) override; ///< set the shroud level at shroud cell x,y
	virtual void beginSetShroudLevel() override; ///< call this once before multiple calls to setShroudLevel for better performance
	virtual void endSetShroudLevel() override; ///< call this once after beginSetShroudLevel and setShroudLevel

	virtual void refreshTerrain( TerrainLogic *terrain ) override;
	virtual void refreshObjects() override;

	virtual void notifyViewChanged() override; ///< signals that the camera view has changed

protected:

	void drawSingleBeaconEvent( Int pixelX, Int pixelY, Int width, Int height, Int index );
	void drawSingleGenericEvent( Int pixelX, Int pixelY, Int width, Int height, Int index );

	void initializeTextureFormats();				///< find format to use for the radar texture
	void deleteResources();									///< delete resources used
	void drawEvents( Int pixelX, Int pixelY, Int width, Int height);		///< draw all of the radar events
	void drawHeroIcon( Int pixelX, Int pixelY, Int width, Int height, const Coord3D *pos );	//< draw a hero icon
	void drawViewBox( Int pixelX, Int pixelY, Int width, Int height );  ///< draw view box
	void buildTerrainTexture( TerrainLogic *terrain );	 ///< create the terrain texture of the radar
	void buildBorderTexture( Int width, Int height );		///< GeneralsX: the margins of a map that does not fill the window
	void drawIcons( Int pixelX, Int pixelY, Int width, Int height );	///< draw all of the radar icons
	void updateObjectTexture(TextureClass *texture);
	static Bool canRenderObject( const RadarObject *rObj, const Player *localPlayer );
	void renderObjectList( const RadarObject *listHead, TextureClass *texture );
	void interpolateColorForHeight( RGBColor *color,
																	Real height,
																	Real hiZ,
																	Real midZ,
																	Real loZ );		///< "shade" color according to height value
	void reconstructViewBox();							///< remake the view box
	void radarToPixel( const ICoord2D *radar, ICoord2D *pixel,
										 Int radarUpperLeftX, Int radarUpperLeftY,
										 Int radarWidth, Int radarHeight );  ///< convert radar coord to pixel location

	WW3DFormat m_terrainTextureFormat;						///< format to use for terrain texture
	Image *m_terrainImage;												///< terrain image abstraction for drawing
	TextureClass *m_terrainTexture;								///< terrain background texture
	Image *m_gxPictureImage = nullptr;						///< ZeroHourEarth: gxRadarSetStreamPicture's, drawn for the terrain's
	TextureClass *m_gxPictureTexture = nullptr;
	Int m_gxPictureSize = 0;
	Bool gxTakePicture();													///< the handed-over picture into the texture; TRUE: one to draw
	Image *m_borderImage;													///< GeneralsX: the whole window's terrain, out of bounds dimmed (the margins)
	TextureClass *m_borderTexture;
	Int m_borderW, m_borderH;											///< the window size m_borderTexture was built for; 0 = build again

	WW3DFormat m_overlayTextureFormat;						///< format to use for overlay texture
	Image *m_overlayImage;												///< overlay image abstraction for drawing
	TextureClass *m_overlayTexture;								///< overlay texture

	WW3DFormat m_shroudTextureFormat;							///< format to use for shroud texture
	Image *m_shroudImage;													///< shroud image abstraction for drawing
	TextureClass *m_shroudTexture;								///< shroud texture
	SurfaceClass *m_shroudSurface;								///< surface to shroud texture
	void *m_shroudSurfaceBits;										///< shroud surface bits
	int m_shroudSurfacePitch;											///< shroud surface pitch
	WW3DFormat m_shroudSurfaceFormat;							///< shroud surface format
	UnsignedInt m_shroudSurfacePixelSize;					///< shroud surface pixel size

	Int m_textureWidth;														///< width for all radar textures
	Int m_textureHeight;													///< height for all radar textures

	// GeneralsX: The view box is kept as the 4 screen corners' world (x,y) on the ground plane under the camera pivot,
	// rebuilt whenever the view changes (notifyViewChanged), and drawn straight to pixels. Retail kept it as offsets in whole
	// radar cells, re-anchored on the screen's top-left corner every draw at the map's AVERAGE height: on a big map a cell is
	// a large part of the view, and a view over ground higher or lower than that average was drawn too far or too near.
	Bool m_reconstructViewBox;										///< true when we need to reconstruct the box
	Bool m_viewBoxValid;												///< FALSE when a corner's ray never meets the plane: nothing drawn
	Coord2D m_viewBox[ 4 ];												///< world (x,y) of the 4 view corners: upper left, upper right, lower right, lower left
};
