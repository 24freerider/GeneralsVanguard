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

#pragma once

#include "WWLib/always.h"
#include "WW3D2/rendobj.h"
#include "WW3D2/w3d_file.h"
#include "WW3D2/dx8vertexbuffer.h"
#include "WW3D2/dx8indexbuffer.h"
#include "WW3D2/dx8wrapper.h"
#include "WW3D2/shader.h"
#include "WW3D2/vertmaterial.h"
#include "Lib/BaseType.h"
#include "Common/GameType.h"
#include "W3DDevice/GameClient/WorldHeightMap.h"
#include "W3DDevice/GameClient/BaseHeightMap.h"

#include <vector>


// Adjust the triangles to make cliff sides most attractive.  jba.
#define FLIP_TRIANGLES 1


/// Custom render object that draws the heightmap and handles intersection tests.
/**
Custom W3D render object that's used to process the terrain.  It handles
virtually everything to do with the terrain, including: drawing, lighting,
scorchmarks and intersection tests.

TheSuperHackers @performance xezon 13/01/2026
Class now stores the vertex buffer backup as one big array for optimal data locality.
*/
class HeightMapRenderObjClass : public BaseHeightMapRenderObjClass
{

public:

	HeightMapRenderObjClass();
	virtual ~HeightMapRenderObjClass() override;

	// DX8_CleanupHook methods
	virtual void ReleaseResources() override;	///< Release all dx8 resources so the device can be reset.
	virtual void ReAcquireResources() override;  ///< Reacquire all resources after device reset.


	/////////////////////////////////////////////////////////////////////////////
	// Render Object Interface (W3D methods)
	/////////////////////////////////////////////////////////////////////////////
	virtual void					Render(RenderInfoClass & rinfo) override;
	virtual void					On_Frame_Update() override;

	///allocate resources needed to render heightmap
	virtual int initHeightData(Int width, Int height, WorldHeightMap *pMap, RefRenderObjListIterator *pLightsIterator, Bool updateExtraPassTiles=TRUE) override;
	virtual Int freeMapResources() override;	///< free resources used to render heightmap
	virtual void updateCenter(CameraClass *camera, const Vector3 *cameraPivot, RefRenderObjListIterator *pLightsIterator) override;

	virtual void staticLightingChanged() override;
	virtual	void adjustTerrainLOD(Int adj) override;
	virtual void reset() override;
	virtual void doPartialUpdate(const IRegion2D &partialRange, WorldHeightMap *htMap, RefRenderObjListIterator *pLightsIterator) override;

	virtual void oversizeTerrain(Int tilesToOversize) override; ///< Oversize the visible terrain area.
	virtual void setTerrainDrawSize(Int width, Int height) override; ///< Resize the visible terrain area. Always defaults to oversize dimensions when oversize is set.

	virtual int updateBlock(Int x0, Int y0, Int x1, Int y1, WorldHeightMap *pMap, RefRenderObjListIterator *pLightsIterator) override;
	virtual Bool streamShiftDrawn(Int dX, Int dY) override;	///< ZeroHourEarth: see BaseHeightMapRenderObjClass

protected:
	// ZeroHourEarth 21/11/2026: the VB tiles' vertices are written at their position + this shift (world units), and the
	// tiles are drawn moved back by it. A World Exploration shift slides the ring origin and adds to it, so the ground that
	// stays keeps its vertices and only the cells that came in are written. 0 on every other map.
	Real m_gxVBShiftX = 0.0f;
	Real m_gxVBShiftY = 0.0f;
	AABoxClass m_gxShiftedBox;	///< vbTileBox's answer when the shift is not 0
	Matrix3D gxTileWorld(const Matrix3D &base) const;	///< base moved back by the shift: the world transform of the VB tiles
	Int *m_extraBlendTilePositions;	///<array holding x,y tile positions of all extra blend tiles. (used for 3 textures per tile).
	Int m_numExtraBlendTiles;		///<number of blend tiles in m_extraBlendTilePositions.
	Int	m_numVisibleExtraBlendTiles; ///<number rendered last frame.
	Int m_extraBlendTilePositionsSize; //<total size of array including unused memory.
	// GeneralsX: getStaticDiffuse of each extra blend tile's four corners, kept from the first
	// frame renderExtraBlendTiles draws the tile until an input changes. pos is the packed tile position it was lit for,
	// -1 when empty. Indexed like m_extraBlendTilePositions.
	struct ExtraBlendLight { Int pos; UnsignedInt diffuse[4]; };
	std::vector<ExtraBlendLight> m_extraBlendLight;
	DX8VertexBufferClass **m_vertexBufferTiles; ///<collection of smaller vertex buffers that make up 1 heightmap
	VERTEX_FORMAT *m_vertexBufferBackup; ///< In memory copy of the vertex buffer data for quick update of dynamic lighting.
	// GeneralsX: World bounds of each VB tile, read from its backup vertices when
	// updateBlock rewrote it, so a tile outside the camera is not drawn (isVBTileCulled).
	struct VBTileBounds { AABoxClass box; Bool dirty; };
	VBTileBounds *m_vbTileBounds;
	Int m_originX; ///<  Origin point in the grid.  Slides around.
	Int m_originY; ///< Origin point in the grid.  Slides around.
	Int m_desiredDrawWidth; // Regular draw width requested by the view system.
	Int m_desiredDrawHeight; // Regular draw height requested by the view system.
	Int m_oversizeDrawWidth; // Oversize draw width required by mission scripts for cinematic sequences.
	Int m_oversizeDrawHeight; // Oversize draw height required by mission scripts for cinematic sequences.
	DX8IndexBufferClass			*m_indexBuffer;	///<indices defining triangles in a VB tile.
	Int	m_numVBTilesX;	///<dimensions of array containing all the vertex buffers
	Int	m_numVBTilesY;	///<dimensions of array containing all the vertex buffers
	Int m_numVertexBufferTiles;	///<number of vertex buffers needed to store this heightmap
	Int	m_numBlockColumnsInLastVB;///<a VB tile may be partially filled, this indicates how many 2x2 vertex blocks are filled.
	Int	m_numBlockRowsInLastVB;///<a VB tile may be partially filled, this indicates how many 2x2 vertex blocks are filled.
	Bool m_deferRewriteToCenter; ///< initHeightData leaves the vertex rewrite to the next updateCenter (a resize only).

	DX8VertexBufferClass *getVertexBufferTile(Int x, Int y);
	VERTEX_FORMAT *getVertexBufferBackup(Int x, Int y);
	Bool isVBTileCulled(Int x, Int y, CameraClass *camera);
	const AABoxClass &vbTileBox(Int x, Int y);		///< GeneralsX: the tile's world box (m_vbTileBounds must exist)
	void renderHorizonEdge(CameraClass *pCamera);	///< GeneralsX @feature ZeroHourEarth: the ground's edge into the horizon
	UnsignedInt doTheDynamicLight(VERTEX_FORMAT *vb, VERTEX_FORMAT *vbMirror, Vector3*light, Vector3*normal, W3DDynamicLight *pLights[], Int numLights);
	Int getXWithOrigin(Int x);
	Int getYWithOrigin(Int x);
	///update vertex diffuse color for dynamic lights inside given rectangle
	Int updateVBForLight(DX8VertexBufferClass *pVB, VERTEX_FORMAT *data, Int x0, Int y0, Int x1, Int y1, Int originX, Int originY, W3DDynamicLight *pLights[], Int numLights);
	Int updateVBForLightOptimized(DX8VertexBufferClass	*pVB, VERTEX_FORMAT *data, Int x0, Int y0, Int x1, Int y1, Int originX, Int originY, W3DDynamicLight *pLights[], Int numLights);
	///update vertex buffer vertices inside given rectangle
	Int updateVB(DX8VertexBufferClass	*pVB, VERTEX_FORMAT *data, Int x0, Int y0, Int x1, Int y1, Int originX, Int originY, WorldHeightMap *pMap, RefRenderObjListIterator *pLightsIterator);
	///GeneralsX @feature ZeroHourEarth: updateVB's cells, without the lock (the VB copy only when vbHardware is given)
	void fillVBCells(VERTEX_FORMAT *data, VERTEX_FORMAT *vbHardware, Int x0, Int y0, Int x1, Int y1, Int originX, Int originY, WorldHeightMap *pMap, const GXTerrainLight *lights, Int numLights);
	///update vertex buffers associated with the given rectangle
	void initDestAlphaLUT();	///<initialize water depth LUT stored in m_destAlphaTexture
	void renderTerrainPass(CameraClass *pCamera);	///< renders additional terrain pass.
	virtual Int	getNumExtraBlendTiles(Bool visible) override { return visible?m_numVisibleExtraBlendTiles:m_numExtraBlendTiles;}
	void freeIndexVertexBuffers();
	void renderExtraBlendTiles();	///< render 3-way blend tiles that have blend of 3 textures.
	// GeneralsX: R-1a (s2.1). renderExtraBlendTiles keeps its last build - complete, or cut at the per-frame
	// tile cap - in two resident buffers and draws it again while every input that decides it is unchanged. The build visits
	// m_extraBlendTilePositions in order, keeps a tile when it lies in the draw window and has a third blend layer, and stops at
	// cap tiles, so its output is a function of exactly this key: the tile list (map, array, count), the cap, the draw window, the
	// border and height scale, the AdjustCliffTextures setting the cliff UVs read, and the terrain revision (heights, UVs and the
	// corner-lighting memo change only where it is bumped). A key is kept when it repeats on the next frame (m_blendCandKey): while
	// it changes every frame (a scrolling camera) the build goes into the dynamic buffers exactly as before. A held key is built
	// and uploaded again every BLEND_REFRESH hits, so an upload the device lost without saying so (a native Unlock returns D3D_OK
	// even when its staging copy failed) or any input this key missed is drawn wrong for at most that many frames.
	struct BlendKey
	{
		const WorldHeightMap *map;
		const Int *positions;
		Int numTiles, cap, x0, y0, x1, y1, border, cliffAdjust;
		Real heightScale;
		UnsignedInt rev;
	};
	static_assert(sizeof(BlendKey) == 2 * sizeof(void *) + 10 * 4, "BlendKey is compared with memcmp: no implicit padding");
	BlendKey m_blendKey{};
	BlendKey m_blendCandKey{};	///< last frame's key when it was not cached yet
	DX8VertexBufferClass *m_blendVB = nullptr;
	DX8IndexBufferClass *m_blendIB = nullptr;
	Int m_blendHitsSince = 0;	///< hits since the held build was last uploaded
	Bool m_blendBroken = false;	///< the device gave no buffer for the resident pair: cache off for this object
	Int m_blendVerts = 0;
	Int m_blendIndices = 0;
	Bool m_blendValid = false;
	std::vector<VertexFormatXYZNDUV2> m_blendCheckV;	///< GX_BLENDCACHE=2 only: what the cached build wrote
	std::vector<UnsignedShort> m_blendCheckI;
	Int buildExtraBlendTiles(VertexFormatXYZNDUV2 *vb, UnsignedShort *ib, Int maxTiles, Int lightMode, Int &indexCount);
	void releaseBlendCache();
};

// GeneralsX: R-1. Bumped wherever the terrain a render cache reads can change: a full update (scheduleFullUpdate: map load, time of
// day, static lighting, terrain LOD), a height change (terrainHeightChanged, from the simulation's setRawMapHeight) and a partial
// rebuild (doPartialUpdate). Render only: the simulation never reads it.
extern UnsignedInt TheGxTerrainRenderRev;
