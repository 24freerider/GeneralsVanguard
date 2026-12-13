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

// TerrainTex.h
// Class to generate texture for terrain.
// Author: John Ahlquist, April 2001

#pragma once

//#define DO_8STAGE_TERRAIN_PASS		//optimized terrain rendering for Nvidia based cards

#include "WW3D2/texture.h"
#include "WWMath/matrix3d.h"
#include "Common/AsciiString.h"

class WorldHeightMap;
#define TILE_OFFSET 8

// GeneralsX: THE REMASTERED GROUND, see TerrainTex.cpp and
// GameClient/GXGroundSteps.h. Everything returns false and changes nothing while it is off (Options.ini GXGround = no - absent is ON,
// GX_GROUND=off, -headless, or GX_GROUND_AT mode 0); governor step 2 draws the stock ground too. Both renderers draw it.
Bool GXGround_Prepare(TextureClass *atlas);	///< map load / relight (HeightMap staticLightingChanged): build and bake now, not at the first frame
Bool GXGround_Base(TextureClass *atlas);	///< right after the retail base-pass set(): replace its pixel shader (TRUE = replaced)
Bool GXGround_MultBegin(TextureClass *cloud, TextureClass *noise);	///< after a replaced base pass: TRUE = draw it again, then MultEnd
void GXGround_MultEnd();
void GXGround_ReleaseDeviceObjects();	///< W3DShaderManager::shutdown: drop every device object (device teardown/reset)
/// W3DShaderManager.cpp: the retail terrain cloud and macro-noise texture matrices for this frame (two 4x4, D3DXMATRIX layout).
void GXGround_TerrainNoiseMatrices(float *cloud16, float *noise16);
/// ZeroHourEarth 11/12/2026, SATELLITE FIELDS: the MULT pass's macro layer replaced by a colour map (A8R8G8B8, size x size) that
/// wraps every spanUnits world units of the global grid. GXWorldStream writes it (macro' per texel) and moves it with the window.
void GXGround_SatSetup(Int size, Real spanUnits);	///< size <= 0: off, freed
UnsignedInt *GXGround_SatPixels();					///< level 0, rows by world y; nullptr while there is none
void GXGround_SatTouched(Int x0, Int y0, Int w, Int h);	///< texels written (inside the map, not wrapping): uploaded at the next frame
void GXGround_SatOrigin(double gameToGlobalX, double gameToGlobalY);	///< a game position + this = its place on the global grid
void GXGround_SatEnable(Bool on);
/// The macro layer's macro' (its strength applied) at a place - what a texel without a field holds. FALSE: the ground is off.
Bool GXGround_MacroAt(double x, double y, Real out[3]);
/** ***********************************************************************
**                             TerrainTextureClass
***************************************************************************/
class TerrainTextureClass : public TextureClass
{
	W3DMPO_CODE(TerrainTextureClass)
protected:
	virtual void Apply(unsigned int stage) override;

public:
		/// Create texture for a height map.
		TerrainTextureClass(int height);

		/// Create texture for a height map.
		TerrainTextureClass(int height, int width);

		// GeneralsX: releases the ground's shade atlas built from this one.
		virtual ~TerrainTextureClass() override;
public:
	int update(WorldHeightMap *htMap); ///< Sets the pixels, and returns the actual height of the texture.
	Bool updateFlat(WorldHeightMap *htMap, Int xCell, Int yCell, Int cellWidth, Int pixelsPerCell); ///< Sets the pixels.
	void setLOD(Int LOD);
};


class AlphaTerrainTextureClass : public TextureClass
{
	W3DMPO_CODE(AlphaTerrainTextureClass)
protected:
		virtual void Apply(unsigned int stage) override;
public:
		// Create texture for a height map.
		AlphaTerrainTextureClass(TextureClass *pBaseTex );

		// just use default destructor. ~TerrainTextureClass();

};

/** ***********************************************************************
**                             AlphaEdgeTextureClass
***************************************************************************/
class AlphaEdgeTextureClass : public TextureClass
{
	W3DMPO_CODE(AlphaEdgeTextureClass)
protected:
	virtual void Apply(unsigned int stage) override;
	int update256(WorldHeightMap *htMap);///< Sets the pixels, and returns the actual height of the texture.

public:
		/// Create texture for a height map.
		AlphaEdgeTextureClass(int height, MipCountType mipLevelCount = MIP_LEVELS_3 );

		// just use default destructor. ~TerrainTextureClass();
public:
	int update(WorldHeightMap *htMap); ///< Sets the pixels, and returns the actual height of the texture.

};

class LightMapTerrainTextureClass : public TextureClass
{
	W3DMPO_CODE(LightMapTerrainTextureClass)
protected:
		virtual void Apply(unsigned int stage) override;

public:
		// Create texture from a height map.
		LightMapTerrainTextureClass( AsciiString name, MipCountType mipLevelCount = MIP_LEVELS_ALL );

		// just use default destructor.
};

class ScorchTextureClass : public TextureClass
{
	W3DMPO_CODE(ScorchTextureClass)
protected:
		virtual void Apply(unsigned int stage) override;

public:
		// Create texture.
		ScorchTextureClass( MipCountType mipLevelCount = MIP_LEVELS_3 );

		// just use default destructor. ~ScorchTextureClass();
};

class CloudMapTerrainTextureClass : public TextureClass
{
	W3DMPO_CODE(CloudMapTerrainTextureClass)
protected:
		virtual void Apply(unsigned int stage) override;

protected:
		float m_xSlidePerSecond ;	 ///< How far the clouds move per second.
		float m_ySlidePerSecond ;	 ///< How far the clouds move per second.
		int	  m_curTick;
		float m_xOffset;
		float m_yOffset;


public:
		// Create texture from a height map.
		CloudMapTerrainTextureClass( MipCountType mipLevelCount = MIP_LEVELS_ALL );

		// just use default destructor. ~TerrainTextureClass();

		void restore();
};
