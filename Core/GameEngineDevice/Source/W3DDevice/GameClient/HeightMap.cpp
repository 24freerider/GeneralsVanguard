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

// FILE: Heightmap.cpp ////////////////////////////////////////////////
//-----------------------------------------------------------------------------
//
//                       Westwood Studios Pacific.
//
//                       Confidential Information
//                Copyright (C) 2001 - All Rights Reserved
//
//-----------------------------------------------------------------------------
//
// Project:   RTS3
//
// File name: Heightmap.cpp
//
// Created:   Mark W., John Ahlquist, April/May 2001
//
// Desc:      Draw the terrain and scorchmarks in a scene.
//
//-----------------------------------------------------------------------------

//-----------------------------------------------------------------------------
//         Includes
//-----------------------------------------------------------------------------
#include "GameClient/GXGfxProbe.h"	// [GXGFXF]
#include "Common/GXDrawCost.h"	// GeneralsX @feature ZeroHourEarth ZHE_DRAWLOG
#include "W3DDevice/GameClient/GxNativeInstall.h"	// R-1a: GxNative::SessionLive
#include <optional>
#include "W3DDevice/GameClient/HeightMap.h"

#ifndef USE_FLAT_HEIGHT_MAP // Flat height map uses flattened textures. jba. [3/20/2003]

#include <stdlib.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>
#include "W3DDevice/GameClient/GXParallel.h"	// ZeroHourEarth: updateBlock's big block on the engine's pool
#include "GameLogic/PolygonTrigger.h"	// ZeroHourEarth: g_gxStreamWaterLookup (World Exploration's water)
#include <vector>
#include <WW3D2/assetmgr.h>
#include <WW3D2/texture.h>
#include <WWMath/tri.h>
#include <WWMath/colmath.h>
#include <WW3D2/coltest.h>
#include <WW3D2/rinfo.h>
#include <WW3D2/camera.h>
#include <d3dx8core.h>
#include "Common/GlobalData.h"
#include "Common/PerfTimer.h"

#include "GameClient/TerrainVisual.h"
#include "GameClient/View.h"
#include "GameClient/Water.h"

#include "GameLogic/AIPathfind.h"
#include "GameLogic/TerrainLogic.h"
#include "W3DDevice/GameClient/TerrainTex.h"
#include "W3DDevice/GameClient/W3DDynamicLight.h"
#include "W3DDevice/GameClient/W3DScene.h"
#include "W3DDevice/GameClient/W3DTerrainTracks.h"
#include "W3DDevice/GameClient/W3DBibBuffer.h"
#include "W3DDevice/GameClient/W3DTreeBuffer.h"
#include "W3DDevice/GameClient/W3DPropBuffer.h"
#include "W3DDevice/GameClient/W3DRoadBuffer.h"
#include "W3DDevice/GameClient/W3DBridgeBuffer.h"
#include "W3DDevice/GameClient/W3DWaypointBuffer.h"
#include "W3DDevice/GameClient/WorldHeightMap.h"
#include "W3DDevice/GameClient/W3DShaderManager.h"
#include "W3DDevice/GameClient/W3DShadow.h"
#include "W3DDevice/GameClient/W3DWater.h"
#include "W3DDevice/GameClient/W3DShroud.h"
#include "WW3D2/dx8wrapper.h"
#include "WW3D2/light.h"
#include "WW3D2/scene.h"
#include "W3DDevice/GameClient/W3DPoly.h"
#include "W3DDevice/GameClient/W3DCustomScene.h"
#include "W3DDevice/GameClient/GXHorizon.h"	// GeneralsX @feature ZeroHourEarth: renderHorizonEdge

#include "Common/UnitTimings.h" //Contains the DO_UNIT_TIMINGS define jba.
#include "GameClient/GXWaterRA3.h"	// GeneralsX: RA3 water: the shore tiles' tint pass, late in Render


#define no_OPTIMIZED_HEIGHTMAP_LIGHTING	01
// Doesn't work well.  jba.

// GX-SIMID-BEGIN the simulation reads this - resources/gitinfo/simsourcedigest_watcher.cmake
HeightMapRenderObjClass *TheHeightMap = nullptr;
// GX-SIMID-END
//-----------------------------------------------------------------------------
//         Private Data
//-----------------------------------------------------------------------------
#define SC_DETAIL_BLEND ( SHADE_CNST(ShaderClass::PASS_LEQUAL, ShaderClass::DEPTH_WRITE_ENABLE, ShaderClass::COLOR_WRITE_ENABLE, ShaderClass::SRCBLEND_ONE, \
	ShaderClass::DSTBLEND_ZERO, ShaderClass::FOG_DISABLE, ShaderClass::GRADIENT_MODULATE, ShaderClass::SECONDARY_GRADIENT_DISABLE, ShaderClass::TEXTURING_ENABLE, \
	ShaderClass::ALPHATEST_DISABLE, ShaderClass::CULL_MODE_ENABLE, ShaderClass::DETAILCOLOR_SCALE, ShaderClass::DETAILALPHA_DISABLE) )

static ShaderClass detailOpaqueShader(SC_DETAIL_BLEND);

#define DEFAULT_MAX_FRAME_EXTRABLEND_TILES		256	//default number of terrain tiles rendered per call (must fit in one VB)
// GX-SIMID-BEGIN the simulation reads this - resources/gitinfo/simsourcedigest_watcher.cmake
#define DEFAULT_MAX_MAP_EXTRABLEND_TILES		2048	//default size of array allocated to hold all map extra blend tiles.
// GX-SIMID-END
#define DEFAULT_MAX_BATCH_SHORELINE_TILES		512	//maximum number of terrain tiles rendered per call (must fit in one VB)
#define DEFAULT_MAX_MAP_SHORELINE_TILES		4096	//default size of array allocated to hold all map shoreline tiles.

#define ADJUST_FROM_INDEX_TO_REAL(k) ((k-m_map->getBorderSizeInline())*MAP_XY_FACTOR)

//-----------------------------------------------------------------------------
//         Private Functions
//-----------------------------------------------------------------------------

//=============================================================================
// HeightMapRenderObjClass::freeIndexVertexBuffers
//=============================================================================
/** Frees the w3d resources used to draw the terrain. */
//=============================================================================
void HeightMapRenderObjClass::freeIndexVertexBuffers()
{
	releaseBlendCache();
	REF_PTR_RELEASE(m_indexBuffer);

	if (m_vertexBufferTiles) {
		for (int i=0; i<m_numVertexBufferTiles; i++)
			REF_PTR_RELEASE(m_vertexBufferTiles[i]);
		delete[] m_vertexBufferTiles;
		m_vertexBufferTiles = nullptr;
	}

	delete[] m_vertexBufferBackup;
	m_vertexBufferBackup = nullptr;
	delete[] m_vbTileBounds;
	m_vbTileBounds = nullptr;

	m_numVertexBufferTiles = 0;
}

//=============================================================================
// HeightMapRenderObjClass::freeMapResources
//=============================================================================
/** Frees the w3d resources used to draw the terrain. */
//=============================================================================
// GX-SIMID-BEGIN the simulation reads this - resources/gitinfo/simsourcedigest_watcher.cmake
Int HeightMapRenderObjClass::freeMapResources()
{
	BaseHeightMapRenderObjClass::freeMapResources();
	freeIndexVertexBuffers();

	return 0;
}
// GX-SIMID-END

//=============================================================================

DX8VertexBufferClass *HeightMapRenderObjClass::getVertexBufferTile(Int x, Int y)
{
	return m_vertexBufferTiles[y*m_numVBTilesX+x];
}

//=============================================================================
VERTEX_FORMAT *HeightMapRenderObjClass::getVertexBufferBackup(Int x, Int y)
{
	return m_vertexBufferBackup + y*m_numVBTilesX*HEIGHTMAP_VERTEX_NUM + x*HEIGHTMAP_VERTEX_NUM;
}

//=============================================================================
// GeneralsX: True if the VB tile's world bounds are outside the camera. The
// bounds come from the tile's backup vertices (what the VB holds; updateVBForLight only changes colours), so a
// tile that wraps around the sliding origin gets a box as wide as the draw window and is simply kept.
// A mirrored reflection camera is never trusted with a cull.
Bool HeightMapRenderObjClass::isVBTileCulled(Int x, Int y, CameraClass *camera)
{
	if (!camera || !m_vbTileBounds || ShaderClass::Is_Backface_Culling_Inverted())
		return false;
	return camera->Cull_Box(vbTileBox(x, y));
}

/** ZeroHourEarth: the VB tiles' world transform - base, moved back by the vertices' shift (m_gxVBShiftX/Y). */
Matrix3D HeightMapRenderObjClass::gxTileWorld(const Matrix3D &base) const
{
	Matrix3D world(base);
	if (m_gxVBShiftX != 0.0f || m_gxVBShiftY != 0.0f)
		world.Adjust_Translation(Vector3(-m_gxVBShiftX, -m_gxVBShiftY, 0.0f));
	return world;
}

/** ZeroHourEarth 21/11/2026: the World Exploration window shifted by (dX, dY) cells and the height map slid with it.
The drawn ground slides too, the way updateCenter slides the draw window over a big map: the ring origin moves by the
same cells, so every VB cell still shows the ground it holds; that ground is now dX cells further back, which the
vertices' shift takes (they stay as written, the tiles are drawn moved back). The caller marks the cells that came in
and the seam's (streamTerrainRegionChanged); they are written next frame with the new shift. Only when the whole map is
drawn (World Exploration's window): the draw window then never slides on its own. */
Bool HeightMapRenderObjClass::streamShiftDrawn(Int dX, Int dY)
{
	if (m_map == nullptr || m_vertexBufferTiles == nullptr || m_needFullUpdate)
		return FALSE;		// nothing drawn yet, or a whole rebuild is due anyway
	if (m_x < m_map->getXExtent() || m_y < m_map->getYExtent())
		return FALSE;
	const Int wx = m_x - 1, wy = m_y - 1;
	if (wx <= 0 || wy <= 0 || abs(dX) >= wx || abs(dY) >= wy)
		return FALSE;
	// a float vertex 10^6 units out is still exact to 1/16 unit; past that, start again from 0 (a whole rebuild)
	constexpr Real kRebase = 1.0e6f;
	const Real sx = m_gxVBShiftX + dX * MAP_XY_FACTOR, sy = m_gxVBShiftY + dY * MAP_XY_FACTOR;
	if (fabs(sx) > kRebase || fabs(sy) > kRebase) {
		m_gxVBShiftX = m_gxVBShiftY = 0.0f;
		m_originX = m_originY = 0;
		return FALSE;
	}
	m_gxVBShiftX = sx;
	m_gxVBShiftY = sy;
	++TheGxTerrainRenderRev;		// the extra blend tiles slide below: their cached build is of the old window
	m_originX = ((m_originX + dX) % wx + wx) % wx;
	m_originY = ((m_originY + dY) % wy + wy) % wy;
	// the extra blend tiles (map positions) slide with the ground; the strip's own are found when it is written
	Int kept = 0;
	for (Int k = 0; k < m_numExtraBlendTiles; ++k) {
		const Int x = (m_extraBlendTilePositions[k] & 0xffff) - dX, y = (m_extraBlendTilePositions[k] >> 16) - dY;
		if (x < 0 || y < 0 || x >= m_map->getXExtent() || y >= m_map->getYExtent())
			continue;
		m_extraBlendTilePositions[kept++] = x | (y << 16);
	}
	m_numExtraBlendTiles = kept;
	m_extraBlendLight.clear();		// indexed like the positions
	Invalidate_Cached_Bounding_Volumes();
	streamShiftCommon(dX, dY);
	return TRUE;
}

/** GeneralsX: the VB tile's world box (worked out again only after its vertices changed). */
const AABoxClass &HeightMapRenderObjClass::vbTileBox(Int x, Int y)
{
	VBTileBounds &b = m_vbTileBounds[y*m_numVBTilesX+x];
	if (b.dirty)
	{
		// GeneralsX: Only the cells updateBlock writes: the last VB column/row is
		// partly filled when the draw width is not 1 + 32k (135 at scale), and the rest of its backup was
		// never written, so reading it let garbage widen the box.
		constexpr Int vertsPerRow = VERTEX_BUFFER_TILE_LENGTH*4;
		const Int cols = (x == m_numVBTilesX-1 && m_numBlockColumnsInLastVB) ? m_numBlockColumnsInLastVB : VERTEX_BUFFER_TILE_LENGTH;
		const Int rows = (y == m_numVBTilesY-1 && m_numBlockRowsInLastVB) ? m_numBlockRowsInLastVB : VERTEX_BUFFER_TILE_LENGTH;
		const VERTEX_FORMAT *v = getVertexBufferBackup(x, y);
		Vector3 lo(v->x, v->y, v->z), hi(lo);
		for (Int r = 0; r < rows; ++r)
		{
			const VERTEX_FORMAT *row = v + r*vertsPerRow;
			for (Int k = 0; k < cols*4; ++k)
			{
				lo.Update_Min(Vector3(row[k].x, row[k].y, row[k].z));
				hi.Update_Max(Vector3(row[k].x, row[k].y, row[k].z));
			}
		}
		b.box.Init_Min_Max(lo, hi);
		b.dirty = false;
	}
	// ZeroHourEarth: the backup holds the vertices as written; the tile is drawn moved back by the shift
	if (m_gxVBShiftX == 0.0f && m_gxVBShiftY == 0.0f)
		return b.box;
	m_gxShiftedBox = b.box;
	m_gxShiftedBox.Center.X -= m_gxVBShiftX;
	m_gxShiftedBox.Center.Y -= m_gxVBShiftY;
	return m_gxShiftedBox;
}

//=============================================================================
// HeightMapRenderObjClass::doTheDynamicLight
//=============================================================================
/** Calculates the diffuse lighting as affected by dynamic lighting. */
//=============================================================================
UnsignedInt HeightMapRenderObjClass::doTheDynamicLight(VERTEX_FORMAT *vb, VERTEX_FORMAT *vbMirror, Vector3*light, Vector3*normal,  W3DDynamicLight *pLights[], Int numLights)
{
#ifdef USE_NORMALS
	return;
#else
	gxGfxFeat(GXF_RELIT);	// [GXGFXF] relit= (GameClient/GXGfxProbe.h)
	Real shadeR, shadeG, shadeB;
	Int diffuse = vbMirror->diffuse;
#ifdef RTS_DEBUG
	//vbMirror->diffuse += 30;	// Shows which vertexes are geting touched by dynamic light. debug only.
#endif

	// (gth) avoiding the extra divides (compiler unfortunately didn't do this automatically...)
	const float oo255 = (1.0f/255.0f);
	shadeR = ((diffuse>>16)&0x00FF) * oo255;
	shadeG = ((diffuse>>8)&0x00FF) * oo255;
	shadeB = (diffuse&0x00FF) * oo255;

	Int alpha = (diffuse>>24)&0x00FF;
	Int k;
	for (k=0; k<numLights; k++) {
		W3DDynamicLight *pLight = pLights[k];
		if (!pLight->isEnabled()) {
			continue; // he is turned off.
		}
		Vector3 lightDirection(vbMirror->x - m_gxVBShiftX, vbMirror->y - m_gxVBShiftY, vbMirror->z);	// ZeroHourEarth: where it is drawn
		Real factor = 1.0f;
		switch(pLight->Get_Type()) {
		case LightClass::POINT:
		case LightClass::SPOT: {
				Vector3 lightLoc = pLight->Get_Position();
				lightDirection -= lightLoc;
				double range, midRange;
				pLight->Get_Far_Attenuation_Range(midRange, range);
				Real dist = lightDirection.Length();
				if (dist >= range) continue;
				if (midRange < 0.1) continue;
				factor = 1.0f - (dist - midRange) / (range - midRange);
				factor = WWMath::Clamp(factor,0.0f,1.0f);

				// (gth) normalize here since we have the length
				lightDirection /= dist;
			}
			break;
		case LightClass::DIRECTIONAL:
			pLight->Get_Spot_Direction(lightDirection);
			factor = 1.0;
			break;
		};

		// (gth) unneeded due to above normalization
		//lightDirection.Normalize();

		Vector3 lightRay(-lightDirection.X, -lightDirection.Y, -lightDirection.Z);
		Real shade = Vector3::Dot_Product(lightRay, *normal);
		shade *= factor;
		Vector3 diffuse;
		pLight->Get_Diffuse(&diffuse);
		Vector3 ambient;
		pLight->Get_Ambient(&ambient);
		if (shade > 1.0) shade = 1.0;
		if(shade < 0.0f) shade = 0.0f;
		shadeR += shade*diffuse.X;
		shadeG += shade*diffuse.Y;
		shadeB += shade*diffuse.Z;
		shadeR += factor*ambient.X;
		shadeG += factor*ambient.Y;
		shadeB += factor*ambient.Z;

	}
	if (shadeR > 1.0) shadeR = 1.0;
	if(shadeR < 0.0f) shadeR = 0.0f;
	if (shadeG > 1.0) shadeG = 1.0;
	if(shadeG < 0.0f) shadeG = 0.0f;
	if (shadeB > 1.0) shadeB = 1.0;
	if(shadeB < 0.0f) shadeB = 0.0f;
	shadeR*=255.0f;
	shadeG*=255.0f;
	shadeB*=255.0f;

//	(gth) faster float to int conversion, return the result so we can re-use it.
//	vb->diffuse=REAL_TO_INT(shadeB) | (REAL_TO_INT(shadeG) << 8) | (REAL_TO_INT(shadeR) << 16) | ((int)alpha << 24);
	UnsignedInt light_val = WWMath::Float_To_Int_Chop(shadeB) | (WWMath::Float_To_Int_Chop(shadeG) << 8) | (WWMath::Float_To_Int_Chop(shadeR) << 16) | ((int)alpha << 24);
	vb->diffuse = light_val;
	return light_val;

#endif
}

//=============================================================================
// HeightMapRenderObjClass::getXWithOrigin
//=============================================================================
/** Gets the x index that corresponds to the data.  For example, if the columns
are shifted by 3, index 3 is actually the first row of polygons, or 0.  Yes it
is confusing, but it makes sliding the map 10x faster.  */
//=============================================================================
Int HeightMapRenderObjClass::getXWithOrigin(Int x)
{
	const Int xMax = m_x-1;
	x -= m_originX;
	if (x < 0) x += xMax;
	if (x >= xMax) x -= xMax;
	if (x < 0) { DEBUG_CRASH(("X out of range.")); x = 0; }
	if (x >= xMax) { DEBUG_CRASH(("X out of range.")); x = xMax; }
	return x;
}

//=============================================================================
// HeightMapRenderObjClass::getYWithOrigin
//=============================================================================
/** Gets the y index that corresponds to the data.  For example, if the rows
are shifted by 3, index 3 is actually the first row of polygons, or 0.  Yes it
is confusing, but it makes sliding the map 10x faster.  */
//=============================================================================
Int HeightMapRenderObjClass::getYWithOrigin(Int y)
{
	const Int yMax = m_y-1;
	y -= m_originY;
	if (y < 0) y += yMax;
	if (y >= yMax) y -= yMax;
	if (y < 0) { DEBUG_CRASH(("Y out of range.")); y = 0; }
	if (y >= yMax) { DEBUG_CRASH(("Y out of range.")); y = yMax; }
	return y;
}

//=============================================================================
// HeightMapRenderObjClass::updateVB
//=============================================================================
/** Update a rectangular block of the given Vertex Buffer.
data is expected to be an array same dimensions as current heightmap
mapped into this VB.
*/
//=============================================================================
Int HeightMapRenderObjClass::updateVB(DX8VertexBufferClass	*pVB, VERTEX_FORMAT *data, Int x0, Int y0, Int x1, Int y1, Int originX, Int originY, WorldHeightMap *pMap, RefRenderObjListIterator *pLightsIterator)
{
	REF_PTR_SET(m_map, pMap);	//update our heightmap pointer in case it changed since last call.
	if (!(m_vertexBufferTiles && pMap))
		return -1;
	// GeneralsX @feature ZeroHourEarth: the cells are worked out by fillVBCells (also run on threads, see updateBlock),
	// with the scene's lights copied out once
	std::vector<GXTerrainLight> lights;
	gatherTerrainLights(pLightsIterator, lights);
	DX8VertexBufferClass::WriteLockClass lockVtxBuffer(pVB);
	fillVBCells(data, (VERTEX_FORMAT*)lockVtxBuffer.Get_Vertex_Array(), x0, y0, x1, y1, originX, originY, pMap,
		lights.empty() ? nullptr : lights.data(), (Int)lights.size());
	return 0; //success.
}

/** GeneralsX @feature ZeroHourEarth: updateVB's work - the cells [x0, x1) x [y0, y1) of a VB tile into its backup
`data` and, when given, the locked VB `vbHardware`. Reads the map, the global lights and `lights` only, and writes
only those cells of `data` / `vbHardware`: tiles may be done on several threads at once. */
void HeightMapRenderObjClass::fillVBCells(VERTEX_FORMAT *data, VERTEX_FORMAT *vbHardware, Int x0, Int y0, Int x1, Int y1, Int originX, Int originY, WorldHeightMap *pMap, const GXTerrainLight *lights, Int numLights)
{
	const Real heightScale = pMap ? pMap->getHeightScale() : MAP_HEIGHT_SCALE;	// GeneralsX @feature the map's own height scale
	Int i,j;
	Vector3 lightRay[MAX_GLOBAL_LIGHTS];
	Int xCoord, yCoord;
	Int vn0,un0,vp1,up1;
	Vector3 l2r,n2f,normalAtTexel;
	constexpr const Int vertsPerRow=(VERTEX_BUFFER_TILE_LENGTH)*4;	//vertices per row of VB
	constexpr const Int cellOffset = 1;

	{
#ifdef RTS_DEBUG
		assert(x0 >= originX && y0 >= originY && x1>x0 && y1>y0 && x1<=originX+VERTEX_BUFFER_TILE_LENGTH && y1<=originY+VERTEX_BUFFER_TILE_LENGTH);
#endif

		for (Int lightIndex=0; lightIndex < TheGlobalData->m_numGlobalLights; lightIndex++)
		{
			const Coord3D& lightPos = TheGlobalData->m_terrainLightPos[lightIndex];
			lightRay[lightIndex].Set(-lightPos.x, -lightPos.y, -lightPos.z);
		}

		VERTEX_FORMAT *vBase = data;
		// Note that we are building the vertex buffer data in the memory buffer, data.
		// At the bottom, we will copy the final vertex data for one cell into the
		// hardware vertex buffer.

		for (j=y0; j<y1; j++)
		{
			VERTEX_FORMAT *vb = vBase;
			vb += (j-originY)*vertsPerRow;	//skip to correct row in vertex buffer
			vb += (x0-originX)*4;		//skip to correct vertex in row.

			const Int mapY = getYWithOrigin(j);
			vn0 = mapY-cellOffset;
			if (vn0 < -pMap->getDrawOrgY())
				vn0=-pMap->getDrawOrgY();
			vp1 = getYWithOrigin(j+cellOffset)+cellOffset;
			if (vp1 >= pMap->getYExtent()-pMap->getDrawOrgY())
				vp1=pMap->getYExtent()-pMap->getDrawOrgY()-1;

			yCoord = mapY+pMap->getDrawOrgY();
			for (i=x0; i<x1; i++)
			{
				const Int mapX = getXWithOrigin(i);
				un0 = mapX-cellOffset;
				if (un0 < -pMap->getDrawOrgX())
					un0=-pMap->getDrawOrgX();
				up1 = getXWithOrigin(i+cellOffset)+cellOffset;
				if (up1 >= pMap->getXExtent()-pMap->getDrawOrgX())
					up1=pMap->getXExtent()-pMap->getDrawOrgX()-1;
				xCoord = mapX+pMap->getDrawOrgX();

				//update the 4 vertices in this block
				float U[4], V[4];
				UnsignedByte alpha[4];
				float UA[4], VA[4];
				Bool flipForBlend = false;			 // True if the blend needs the triangles flipped.

				pMap->getUVData(mapX, mapY, U, V);
				pMap->getAlphaUVData(mapX, mapY, UA, VA, alpha, &flipForBlend);

				//top-left sample
				l2r.Set(2*MAP_XY_FACTOR,0,heightScale*(pMap->getDisplayHeight(mapX+cellOffset, mapY) - pMap->getDisplayHeight(un0, mapY)));
				n2f.Set(0,2*MAP_XY_FACTOR,heightScale*(pMap->getDisplayHeight(mapX, (mapY+cellOffset)) - pMap->getDisplayHeight(mapX, vn0)));

#ifdef ALLOW_TEMPORARIES
				normalAtTexel= Normalize(Vector3::Cross_Product(l2r,n2f));
#else
				Vector3::Normalized_Cross_Product(l2r, n2f, &normalAtTexel);
#endif

				vb->x=xCoord;
				vb->y=yCoord;
				vb->z=  ((float)pMap->getDisplayHeight(mapX, mapY))*heightScale;
				vb->x = ADJUST_FROM_INDEX_TO_REAL(vb->x);
				vb->y = ADJUST_FROM_INDEX_TO_REAL(vb->y);
				vb->u1=U[0];
				vb->v1=V[0];
				vb->u2=UA[0];
				vb->v2=VA[0];
				doTheLightArray(vb, lightRay, &normalAtTexel, lights, numLights,alpha[0]);
				vb++;

				//top-right sample
				l2r.Set(2*MAP_XY_FACTOR,0,heightScale*(pMap->getDisplayHeight(up1 , mapY ) - pMap->getDisplayHeight(mapX , mapY )));
				n2f.Set(0,2*MAP_XY_FACTOR,heightScale*(pMap->getDisplayHeight(mapX+cellOffset , (mapY+cellOffset) ) - pMap->getDisplayHeight(mapX+cellOffset , vn0 )));

#ifdef ALLOW_TEMPORARIES
				normalAtTexel= Normalize(Vector3::Cross_Product(l2r,n2f));
#else
				Vector3::Normalized_Cross_Product(l2r, n2f, &normalAtTexel);
#endif

				vb->x=xCoord+cellOffset;
				vb->y=yCoord;
				vb->z=  ((float)pMap->getDisplayHeight(mapX+cellOffset, mapY))*heightScale;
				vb->x = ADJUST_FROM_INDEX_TO_REAL(vb->x);
				vb->y = ADJUST_FROM_INDEX_TO_REAL(vb->y);
				vb->u1=U[1];
				vb->v1=V[1];
				vb->u2=UA[1];
				vb->v2=VA[1];
				doTheLightArray(vb, lightRay, &normalAtTexel, lights, numLights,alpha[1]);
				vb++;

				//bottom-right sample
				l2r.Set(2*MAP_XY_FACTOR,0,heightScale*(pMap->getDisplayHeight(up1 , (mapY+cellOffset) ) - pMap->getDisplayHeight(mapX , (mapY+cellOffset) )));
				n2f.Set(0,2*MAP_XY_FACTOR,heightScale*(pMap->getDisplayHeight(mapX+cellOffset , vp1 ) - pMap->getDisplayHeight(mapX+cellOffset , mapY )));

#ifdef ALLOW_TEMPORARIES
				normalAtTexel= Normalize(Vector3::Cross_Product(l2r,n2f));
#else
				Vector3::Normalized_Cross_Product(l2r, n2f, &normalAtTexel);
#endif

				vb->x=xCoord+cellOffset;
				if (yCoord + 1 == pMap->getDrawOrgY() + m_y - 1) {
					vb->y=yCoord+1;
				} else {
					vb->y=yCoord+cellOffset;
				}
				vb->z=  ((float)pMap->getDisplayHeight(mapX+cellOffset, mapY+cellOffset))*heightScale;
				vb->x = ADJUST_FROM_INDEX_TO_REAL(vb->x);
				vb->y = ADJUST_FROM_INDEX_TO_REAL(vb->y);
				vb->u1=U[2];
				vb->v1=V[2];
				vb->u2=UA[2];
				vb->v2=VA[2];
				doTheLightArray(vb, lightRay, &normalAtTexel, lights, numLights,alpha[2]);
				vb++;

				//bottom-left sample
				l2r.Set(2*MAP_XY_FACTOR,0,heightScale*(pMap->getDisplayHeight(mapX+cellOffset , (mapY+cellOffset) ) - pMap->getDisplayHeight(un0 , (mapY+cellOffset) )));
				n2f.Set(0,2*MAP_XY_FACTOR,heightScale*(pMap->getDisplayHeight(mapX , vp1 ) - pMap->getDisplayHeight(mapX , mapY )));

#ifdef ALLOW_TEMPORARIES
				normalAtTexel= Normalize(Vector3::Cross_Product(l2r,n2f));
#else
				Vector3::Normalized_Cross_Product(l2r, n2f, &normalAtTexel);
#endif

				if (xCoord == pMap->getDrawOrgX()) {
					vb->x=xCoord;
					//if (vb->x < 0) vb->x = 0;
				} else {
					vb->x=xCoord;
				}
				if (yCoord + 1 == pMap->getDrawOrgY() + m_y - 1) {
					vb->y=yCoord+1;
				} else {
					vb->y=yCoord+cellOffset;
				}
				vb->z=  ((float)pMap->getDisplayHeight(mapX, mapY+cellOffset))*heightScale;
				vb->x = ADJUST_FROM_INDEX_TO_REAL(vb->x);
				vb->y = ADJUST_FROM_INDEX_TO_REAL(vb->y);
				vb->u1=U[3];
				vb->v1=V[3];
				vb->u2=UA[3];
				vb->v2=VA[3];
				doTheLightArray(vb, lightRay, &normalAtTexel, lights, numLights,alpha[3]);
				vb++;

				VERTEX_FORMAT *pCurVertices = vb-4;
#ifdef FLIP_TRIANGLES // jba - reduces "diamonding" in some cases, not others.  Better cliffs, though.
				VERTEX_FORMAT tmpVertex;
				if (flipForBlend) {
					tmpVertex = pCurVertices[0];
					pCurVertices[0] = pCurVertices[1];
					pCurVertices[1] = pCurVertices[2];
					pCurVertices[2] = pCurVertices[3];
					pCurVertices[3] = tmpVertex;
				}
#endif

				if (m_showImpassableAreas) {
					// Color impassable cells "red"
					DEBUG_ASSERTCRASH(PATHFIND_CELL_SIZE_F == MAP_XY_FACTOR, ("Pathfind must be terrain cell size, or this code needs reworking.  John A."));
					Real borderHiX = (pMap->getXExtent()-2*pMap->getBorderSizeInline())*MAP_XY_FACTOR;
					Real borderHiY = (pMap->getYExtent()-2*pMap->getBorderSizeInline())*MAP_XY_FACTOR;
					Bool border = pCurVertices[0].x == -MAP_XY_FACTOR || pCurVertices[0].y == -MAP_XY_FACTOR;
					Bool cliffMapped = pMap->isCliffMappedTexture(mapX, mapY);
					if (pCurVertices[0].x == borderHiX) {
						border = true;
					}
					if (pCurVertices[0].y == borderHiY) {
						border = true;
					}
					Bool isCliff = pMap->getCliffState(xCoord, yCoord) || showAsVisibleCliff(xCoord, yCoord);

					if ( isCliff || border || cliffMapped) {
						Int cellX, cellY;
						for (cellX=0; cellX<2; cellX++) {
							for (cellY=0; cellY<2; cellY++) {
								Int vertex = cellX+2*cellY;
								if (border) {
									Bool doBorder = false;
									if (pCurVertices[vertex].y >= 0 && pCurVertices[vertex].y <= borderHiY) {
										if (pCurVertices[vertex].x == 0 || pCurVertices[vertex].x == borderHiX) {
											doBorder = true;
										}
									}
									if (pCurVertices[vertex].x >= 0 && pCurVertices[vertex].x <= borderHiX) {
										if (pCurVertices[vertex].y == 0 || pCurVertices[vertex].y == borderHiY) {
											doBorder = true;
										}
									}
									if (doBorder) {
										pCurVertices[vertex].diffuse &= 0xFF0000ff; // blue with alpha.
									}
								} else if (isCliff) {
									pCurVertices[vertex].diffuse &= 0xFFFF0000; // red with alpha.
								}
								if (cliffMapped && vertex==0) {
									pCurVertices[vertex].diffuse &= 0xFF000000; // Black.
									pCurVertices[vertex].diffuse |= 0xff00; // Add green.
								}
							}
						}
					}
				}

				// ZeroHourEarth: written at their place + the shift (the tiles are drawn moved back by it; 0 off World
				// Exploration). After the lights, which work where the vertex is drawn.
				if (m_gxVBShiftX != 0.0f || m_gxVBShiftY != 0.0f) {
					for (Int q = 0; q < 4; ++q) {
						pCurVertices[q].x += m_gxVBShiftX;
						pCurVertices[q].y += m_gxVBShiftY;
					}
				}

				// Note - We have been building the vertex buffer in the memory location.
				// Now copy the set of vertices into the hardware buffer.
				// We don't copy the whole vertex buffer because we often update only
				// a couple of rows and its a lot faster to just copy the ones that change.
				if (vbHardware != nullptr) {
					Int offset = pCurVertices - vBase;
					memcpy(vbHardware+offset, pCurVertices, 4*sizeof(VERTEX_FORMAT));
				}
			}
		}
	}
}

//=============================================================================
// HeightMapRenderObjClass::updateVBForLight
//=============================================================================
/** Update the dynamic lighting values only in a rectangular block of the given Vertex Buffer.
The vertex locations and texture coords are unchanged.
*/
Int HeightMapRenderObjClass::updateVBForLight(DX8VertexBufferClass	*pVB, VERTEX_FORMAT *data, Int x0, Int y0, Int x1, Int y1, Int originX, Int originY, W3DDynamicLight *pLights[], Int numLights)
{
	const Real heightScale = m_map ? m_map->getHeightScale() : MAP_HEIGHT_SCALE;	// GeneralsX @feature the map's own height scale

#if (OPTIMIZED_HEIGHTMAP_LIGHTING)	// (gth) if optimizations are enabled, jump over to the "optimized" version of this function.
	return updateVBForLightOptimized( pVB, data, x0, y0, x1, y1, originX, originY, pLights, numLights );
#endif

	Int i,j,k;
	Int vn0,un0,vp1,up1;
	Vector3 l2r,n2f,normalAtTexel;
	constexpr const Int	vertsPerRow=(VERTEX_BUFFER_TILE_LENGTH)*4;	//vertices per row of VB

	if (m_vertexBufferTiles && m_map)
	{
#ifdef RTS_DEBUG
		assert(x0 >= originX && y0 >= originY && x1>x0 && y1>y0 && x1<=originX+VERTEX_BUFFER_TILE_LENGTH && y1<=originY+VERTEX_BUFFER_TILE_LENGTH);
#endif

		// GeneralsX: Lock only the rows a light touches. A size-0 lock marks the
		// whole 4096-vertex (128 KB) MANAGED tile buffer dirty, so DXVK re-uploaded all of it per lit tile per
		// frame. The row test is shared by the range pre-pass and the loop so they cannot disagree.
		auto rowTouchesLight = [&](Int yCoord) -> Bool {
			Bool intersect = false;
			for (Int k=0; k<numLights; k++) {
				if (pLights[k]->m_minY <= yCoord+1 &&
					pLights[k]->m_maxY >= yCoord) {
					intersect = true;
				}
				if (pLights[k]->m_prevMinY <= yCoord+1 &&
					pLights[k]->m_prevMaxY >= yCoord) {
					intersect = true;
				}
			}
			return intersect;
		};
		auto rowYCoord = [&](Int row) -> Int {
			return getYWithOrigin(row)+m_map->getDrawOrgY()-m_map->getBorderSizeInline();
		};
		Int firstRow = y0;
		while (firstRow < y1 && !rowTouchesLight(rowYCoord(firstRow)))
			firstRow++;
		if (firstRow >= y1)
			return 0; // no row is lit: nothing to write
		Int lastRow = y1-1;
		while (!rowTouchesLight(rowYCoord(lastRow)))
			lastRow--;
		const Int lockOffset = (firstRow-originY)*vertsPerRow;
		DX8VertexBufferClass::AppendLockClass lockVtxBuffer(pVB, lockOffset, (lastRow-firstRow+1)*vertsPerRow);
		VERTEX_FORMAT *vLocked = (VERTEX_FORMAT*)lockVtxBuffer.Get_Vertex_Array();
		VERTEX_FORMAT *vb;

		for (j=firstRow; j<=lastRow; j++)
		{
			const Int mapY = getYWithOrigin(j);
			const Int yCoord = mapY+m_map->getDrawOrgY()-m_map->getBorderSizeInline();
			// GeneralsX: The per-cell test would loop over EVERY enabled light for every cell of a lit tile (the hot path of the
			// terrain relight). Its Y halves depend on the row alone, so the lights whose current or previous rect covers this row
			// are collected here once, and a cell tests only their X halves: the same predicate, with 1-3 lights instead of all.
			// An empty row is exactly !rowTouchesLight(yCoord).
			W3DDynamicLight *rowCur[MAX_ENABLED_DYNAMIC_LIGHTS];
			W3DDynamicLight *rowPrev[MAX_ENABLED_DYNAMIC_LIGHTS];
			Int numCur = 0, numPrev = 0;
			for (k=0; k<numLights; k++) {
				if (pLights[k]->m_minY <= yCoord+1 &&
					pLights[k]->m_maxY >= yCoord) {
					rowCur[numCur++] = pLights[k];
				}
				if (pLights[k]->m_prevMinY <= yCoord+1 &&
					pLights[k]->m_prevMaxY >= yCoord) {
					rowPrev[numPrev++] = pLights[k];
				}
			}
			if (numCur == 0 && numPrev == 0) {
				continue;
			}
			vn0 = mapY-1;
			if (vn0 < -m_map->getDrawOrgY())
				vn0=-m_map->getDrawOrgY();
			vp1 = getYWithOrigin(j+1)+1;
			if (vp1 >= m_map->getYExtent()-m_map->getDrawOrgY())
				vp1=m_map->getYExtent()-m_map->getDrawOrgY()-1;

			for (i=x0; i<x1; i++)
			{
				const Int mapX = getXWithOrigin(i);
				const Int xCoord = mapX+m_map->getDrawOrgX()-m_map->getBorderSizeInline();
				Bool intersect = false;
				for (k=0; k<numCur && !intersect; k++) {
					intersect = rowCur[k]->m_minX <= xCoord+1 && rowCur[k]->m_maxX >= xCoord;
				}
				for (k=0; k<numPrev && !intersect; k++) {
					intersect = rowPrev[k]->m_prevMinX <= xCoord+1 && rowPrev[k]->m_prevMaxX >= xCoord;
				}
				if (!intersect) {
					continue;
				}
				// vb is the pointer to the vertex in the hardware dx8 vertex buffer.
				Int offset = (j-originY)*vertsPerRow+4*(i-originX);
				vb = vLocked + (offset - lockOffset);	//skip to correct row in vertex buffer (lock starts at lockOffset)
				// vbMirror is the pointer to the vertex in our memory based copy.
				// The important point is that we can read out of our copy to get the original
				// diffuse color, and xyz location.  It is VERY SLOW to read out of the
				// hardware vertex buffer, possibly worse... jba.
				VERTEX_FORMAT *vbMirror = data + offset;
				un0 = mapX-1;
				if (un0 < -m_map->getDrawOrgX())
					un0=-m_map->getDrawOrgX();
				up1 = getXWithOrigin(i+1)+1;
				if (up1 >= m_map->getXExtent()-m_map->getDrawOrgX())
					up1=m_map->getXExtent()-m_map->getDrawOrgX()-1;

				Vector3 lightRay(0,0,0);

				//top-left sample
				l2r.Set(2*MAP_XY_FACTOR,0,heightScale*(m_map->getDisplayHeight(mapX+1, mapY) - m_map->getDisplayHeight(un0, mapY)));
				n2f.Set(0,2*MAP_XY_FACTOR,heightScale*(m_map->getDisplayHeight(mapX, (mapY+1)) - m_map->getDisplayHeight(mapX, vn0)));

#ifdef ALLOW_TEMPORARIES
				normalAtTexel= Normalize(Vector3::Cross_Product(l2r,n2f));
#else
				Vector3::Normalized_Cross_Product(l2r, n2f, &normalAtTexel);
#endif

				doTheDynamicLight(vb, vbMirror, &lightRay, &normalAtTexel, pLights, numLights);
				vb++;	vbMirror++;

				//top-right sample
				l2r.Set(2*MAP_XY_FACTOR,0,heightScale*(m_map->getDisplayHeight(up1 , mapY ) - m_map->getDisplayHeight(mapX , mapY )));
				n2f.Set(0,2*MAP_XY_FACTOR,heightScale*(m_map->getDisplayHeight(mapX+1 , (mapY+1) ) - m_map->getDisplayHeight(mapX+1 , vn0 )));

#ifdef ALLOW_TEMPORARIES
				normalAtTexel= Normalize(Vector3::Cross_Product(l2r,n2f));
#else
				Vector3::Normalized_Cross_Product(l2r, n2f, &normalAtTexel);
#endif

				doTheDynamicLight(vb, vbMirror, &lightRay, &normalAtTexel, pLights, numLights);
				vb++;	vbMirror++;

				//bottom-right sample
				l2r.Set(2*MAP_XY_FACTOR,0,heightScale*(m_map->getDisplayHeight(up1 , (mapY+1) ) - m_map->getDisplayHeight(mapX , (mapY+1) )));
				n2f.Set(0,2*MAP_XY_FACTOR,heightScale*(m_map->getDisplayHeight(mapX+1 , vp1 ) - m_map->getDisplayHeight(mapX+1 , mapY )));

#ifdef ALLOW_TEMPORARIES
				normalAtTexel= Normalize(Vector3::Cross_Product(l2r,n2f));
#else
				Vector3::Normalized_Cross_Product(l2r, n2f, &normalAtTexel);
#endif

				doTheDynamicLight(vb, vbMirror, &lightRay, &normalAtTexel, pLights, numLights);
				vb++;	vbMirror++;

				//bottom-left sample
				l2r.Set(2*MAP_XY_FACTOR,0,heightScale*(m_map->getDisplayHeight(mapX+1 , (mapY+1) ) - m_map->getDisplayHeight(un0 , (mapY+1) )));
				n2f.Set(0,2*MAP_XY_FACTOR,heightScale*(m_map->getDisplayHeight(mapX , vp1 ) - m_map->getDisplayHeight(mapX , mapY )));

#ifdef ALLOW_TEMPORARIES
				normalAtTexel= Normalize(Vector3::Cross_Product(l2r,n2f));
#else
				Vector3::Normalized_Cross_Product(l2r, n2f, &normalAtTexel);
#endif

				doTheDynamicLight(vb, vbMirror, &lightRay, &normalAtTexel, pLights, numLights);
				vb++;	vbMirror++;
			}
		}
		return 0; //success.
	}
	return -1;
}


Int HeightMapRenderObjClass::updateVBForLightOptimized(DX8VertexBufferClass	*pVB, VERTEX_FORMAT *data, Int x0, Int y0, Int x1, Int y1, Int originX, Int originY, W3DDynamicLight *pLights[], Int numLights)
{
	const Real heightScale = m_map ? m_map->getHeightScale() : MAP_HEIGHT_SCALE;	// GeneralsX @feature the map's own height scale
	Int i,j,k;
	Int vn0,un0,vp1,up1;
	Vector3 l2r,n2f,normalAtTexel;
	constexpr const Int vertsPerRow=(VERTEX_BUFFER_TILE_LENGTH)*4;	//vertices per row of VB

	if (m_vertexBufferTiles && m_map)
	{
#ifdef RTS_DEBUG
		assert(x0 >= originX && y0 >= originY && x1>x0 && y1>y0 && x1<=originX+VERTEX_BUFFER_TILE_LENGTH && y1<=originY+VERTEX_BUFFER_TILE_LENGTH);
#endif

		DX8VertexBufferClass::WriteLockClass lockVtxBuffer(pVB);
		VERTEX_FORMAT *vBase = (VERTEX_FORMAT*)lockVtxBuffer.Get_Vertex_Array();
		VERTEX_FORMAT *vb;

		//
		// (gth) the optimization in this function is to take advantage of verts in the same
		// x,y position who have already computed their lighting.  To do this, we need to set up
		// some offsets in the vertex buffer.  I've computed these offsets to be consistent with
		// the formula's that Generals is using but in the case of the "half-res-mesh" I'm not
		// sure things are correct...
		//
		constexpr const Int quad_right_offset = 4;
		constexpr const Int quad_below_offset = vertsPerRow;
		//constexpr const Int quad_below_right_offset = vertsPerRow + 4;

		//
		// i,j loop over the quads affected by the light.  Each quad has its *own* 4 vertices.  This
		// means that for any vertex position on the map, there are actually 4 copies of the vertex.
		//
		for (j=y0; j<y1; j++)
		{
			const Int mapY = getYWithOrigin(j);
			const Int yCoord = mapY+m_map->getDrawOrgY()-m_map->getBorderSizeInline();
			Bool intersect = false;
			for (k=0; k<numLights; k++) {
				if (pLights[k]->m_minY <= yCoord+1 &&
					pLights[k]->m_maxY >= yCoord) {
					intersect = true;
				}
				if (pLights[k]->m_prevMinY <= yCoord+1 &&
					pLights[k]->m_prevMaxY >= yCoord) {
					intersect = true;
				}
			}
			if (!intersect) {
				continue;
			}
			vn0 = mapY-1;
			if (vn0 < -m_map->getDrawOrgY())
				vn0=-m_map->getDrawOrgY();
			vp1 = getYWithOrigin(j+1)+1;
			if (vp1 >= m_map->getYExtent()-m_map->getDrawOrgY())
				vp1=m_map->getYExtent()-m_map->getDrawOrgY()-1;

			for (i=x0; i<x1; i++)
			{
				const Int mapX = getXWithOrigin(i);
				const Int xCoord = mapX+m_map->getDrawOrgX()-m_map->getBorderSizeInline();
				Bool intersect = false;
				for (k=0; k<numLights; k++) {
					if (pLights[k]->m_minX <= xCoord+1 &&
						pLights[k]->m_maxX >= xCoord &&
						pLights[k]->m_minY <= yCoord+1 &&
						pLights[k]->m_maxY >= yCoord) {
						intersect = true;
					}
					if (pLights[k]->m_prevMinX <= xCoord+1 &&
						pLights[k]->m_prevMaxX >= xCoord &&
						pLights[k]->m_prevMinY <= yCoord+1 &&
						pLights[k]->m_prevMaxY >= yCoord) {
						intersect = true;
					}
				}
				if (!intersect) {
					continue;
				}
				// vb is the pointer to the vertex in the hardware dx8 vertex buffer.
				Int offset = (j-originY)*vertsPerRow+4*(i-originX);
				vb = vBase + offset;	//skip to correct row in vertex buffer
				// vbMirror is the pointer to the vertex in our memory based copy.
				// The important point is that we can read out of our copy to get the original
				// diffuse color, and xyz location.  It is VERY SLOW to read out of the
				// hardware vertex buffer, possibly worse... jba.
				VERTEX_FORMAT *vbMirror = data + offset;
				VERTEX_FORMAT *vbaseMirror = data;
				un0 = mapX-1;
				if (un0 < -m_map->getDrawOrgX())
					un0=-m_map->getDrawOrgX();
				up1 = getXWithOrigin(i+1)+1;
				if (up1 >= m_map->getXExtent()-m_map->getDrawOrgX())
					up1=m_map->getXExtent()-m_map->getDrawOrgX()-1;

				Vector3 lightRay(0,0,0);

				//
				// (gth) Following the set of rules below lets us take advantage of lighting values that have
				// been previously computed.  The idea is to copy them ahead to future quads that will need them
				// and then not compute them when we get to those quads.  This also avoids having to read-back
				// from the vertex buffer but we do jump around in memory... probably bad anyway, maybe we should
				// compute into a temporary buffer and copy all at once...
				//
				unsigned long light_copy;

				// top-left sample -> only compute when i==0 and j==0
				if ((i==x0) && (j==y0)) {
					l2r.Set(2*MAP_XY_FACTOR,0,heightScale*(m_map->getDisplayHeight(mapX+1, mapY) - m_map->getDisplayHeight(un0, mapY)));
					n2f.Set(0,2*MAP_XY_FACTOR,heightScale*(m_map->getDisplayHeight(mapX, (mapY+1)) - m_map->getDisplayHeight(mapX, vn0)));
					Vector3::Normalized_Cross_Product(l2r, n2f, &normalAtTexel);
					doTheDynamicLight(vb, vbMirror, &lightRay, &normalAtTexel, pLights, numLights);
				}
				vb++;	vbMirror++;

				//top-right sample -> compute when j==0, then copy to (right,0)
				if (j==y0) {
					l2r.Set(2*MAP_XY_FACTOR,0,heightScale*(m_map->getDisplayHeight(up1 , mapY ) - m_map->getDisplayHeight(mapX , mapY )));
					n2f.Set(0,2*MAP_XY_FACTOR,heightScale*(m_map->getDisplayHeight(mapX+1 , (mapY+1) ) - m_map->getDisplayHeight(mapX+1 , vn0 )));
					Vector3::Normalized_Cross_Product(l2r, n2f, &normalAtTexel);
					light_copy = doTheDynamicLight(vb, vbMirror, &lightRay, &normalAtTexel, pLights, numLights);

					if (i < x1-1) {
						// copy light to (right,0)
						(vBase + offset + quad_right_offset)->diffuse = (light_copy&0x00FFFFFF) | ((vbaseMirror + offset + quad_right_offset)->diffuse&0xff000000) ;
					}
				}
				vb++;	vbMirror++;

				//bottom-right sample -> always compute, then copy to (right,3), (down,1), (down+right,0)
				l2r.Set(2*MAP_XY_FACTOR,0,heightScale*(m_map->getDisplayHeight(up1 , (mapY+1) ) - m_map->getDisplayHeight(mapX , (mapY+1) )));
				n2f.Set(0,2*MAP_XY_FACTOR,heightScale*(m_map->getDisplayHeight(mapX+1 , vp1 ) - m_map->getDisplayHeight(mapX+1 , mapY )));
				Vector3::Normalized_Cross_Product(l2r, n2f, &normalAtTexel);
				light_copy = doTheDynamicLight(vb, vbMirror, &lightRay, &normalAtTexel, pLights, numLights);

				if (i < x1-1) {
					// copy light to (right,3)
					//(vBase + offset + quad_right_offset + 3)->diffuse = light_copy;
					(vBase + offset + quad_right_offset + 3)->diffuse = (light_copy&0x00FFFFFF) | ((vbaseMirror + offset + quad_right_offset + 3)->diffuse&0xff000000) ;
				}
				if (j < y1-1) {
					// copy light to (down,1)
					//(vBase + offset + quad_below_offset + 1)->diffuse = light_copy;
					(vBase + offset + quad_right_offset + 1)->diffuse = (light_copy&0x00FFFFFF) | ((vbaseMirror + offset + quad_right_offset + 1)->diffuse&0xff000000) ;
				}
				if ((i < x1-1) && (j < y1-1)) {
					// copy light to (right+down,0)
					//(vBase + offset + quad_below_right_offset)->diffuse = light_copy;
					(vBase + offset + quad_right_offset)->diffuse = (light_copy&0x00FFFFFF) | ((vbaseMirror + offset + quad_right_offset)->diffuse&0xff000000) ;
				}
				vb++;	vbMirror++;

				//bottom-left sample -> compute when i==0, otherwise copy from (left,2)
				if (i==x0) {
					l2r.Set(2*MAP_XY_FACTOR,0,heightScale*(m_map->getDisplayHeight(mapX+1 , (mapY+1) ) - m_map->getDisplayHeight(un0 , (mapY+1) )));
					n2f.Set(0,2*MAP_XY_FACTOR,heightScale*(m_map->getDisplayHeight(mapX , vp1 ) - m_map->getDisplayHeight(mapX , mapY )));
					Vector3::Normalized_Cross_Product(l2r, n2f, &normalAtTexel);
					light_copy = doTheDynamicLight(vb, vbMirror, &lightRay, &normalAtTexel, pLights, numLights);

					if (j < y1-1) {
						// copy light to (down,0)
						//(vBase + offset + quad_below_offset)->diffuse = light_copy;
						(vBase + offset + quad_below_offset)->diffuse = (light_copy&0x00FFFFFF) | ((vbaseMirror + offset + quad_below_offset)->diffuse&0xff000000) ;
					}
				}
				vb++;	vbMirror++;
			}
		}
		return 0; //success.
	}
	return -1;
}



// One axis of the vertex buffer's ring: the window range [lo, hi] shifted by origin and wrapped at period, as one span
// or two (the second starting at 0). The arithmetic doPartialUpdate always used for rows, now for columns too.
static Int ringSpans(Int lo, Int hi, Int origin, Int period, Int out[2][2])
{
	lo += origin;
	hi += origin;
	if (lo > period) {
		lo -= period;
		hi -= period;
	}
	if (hi > period) {
		out[0][0] = lo;
		out[0][1] = period;
		out[1][0] = 0;
		out[1][1] = hi - period;
		return 2;
	}
	out[0][0] = lo;
	out[0][1] = hi;
	return 1;
}

// GeneralsX: The extra blend pass relit every visible tile from scratch every frame - getStaticDiffuse on 4 corners: a normal from the
// heights, then every scene and global light. Its inputs (heights, the time-of-day terrain lights, the map's point lights) change only
// where the base pass relights too: a full update (m_needFullUpdate: map load, time of day, load game, terrain LOD) or doPartialUpdate
// (a building's flatten, a crater). So renderExtraBlendTiles keeps each tile's corners (m_extraBlendLight) and those two drop them.
// GX_BLENDLIGHT=0 relights every frame; 2 also relights every kept corner and compares it bit for bit
// ([GXBLENDLIGHT] chk= bad=); 3 is that check's fail arm: nothing is dropped and a tile is matched by index only, so once
// the heights or the tile list change the compare must count mismatches.
static Int blendLightMode()
{
	static const Int s_mode = [] {
		const char *v = getenv("GX_BLENDLIGHT");
		return (v == nullptr || *v == 0) ? 1 : atoi(v);
	}();
	return s_mode;
}

UnsignedInt TheGxTerrainRenderRev = 0;

// GeneralsX: R-1a, the extra blend tile cache (HeightMap.h BlendKey). GX_BLENDCACHE=0 builds every frame into the dynamic buffers
// as before; 1 (the default) builds a key seen on two frames in a row once into the resident buffers and draws it from there while
// it holds; 2 also keeps a copy of each cached build and, every 30th hit, builds fresh into scratch and compares
// ([GXBLEND] checks= mismatches=). Used only with the default corner-lighting memo
// (GX_BLENDLIGHT=1): the memo's own check modes keep today's path. GX_BLENDCACHE_FAULT plants a fault for the fail arms: 1 the
// terrain revision left out of the key, 2 the tile cap left out, 3 the draw window left out. [GXBLEND] prints once a second with GX_GFX.
enum { BLEND_REFRESH = 600 };	// HeightMap.h: a held build is re-uploaded every this many hits

// CLASSIC only: the native device's Unlock returns D3D_OK even when its staging copy is lost (GxBuffer::execUpload), and the copy
// runs later on its command-stream worker, so a held build could not know it never reached the GPU; native is worker-bound, so the
// main-thread saving does not move its frame today (s2.1). Off in WorldBuilder, whose material picker
// repacks the terrain atlas in place without a terrain update.
static Int blendCacheMode()
{
	static const Int s_mode = [] {
		const char *v = getenv("GX_BLENDCACHE");
		return (v == nullptr || *v == 0) ? 1 : atoi(v);
	}();
	if (GxNative::SessionLive() || (TheGlobalData && TheGlobalData->m_isWorldBuilder))
		return 0;
	return blendLightMode() == 1 ? s_mode : 0;
}

static Int blendCacheFault()
{
	static const Int s_fault = [] {
		const char *v = getenv("GX_BLENDCACHE_FAULT");
		return v ? atoi(v) : 0;
	}();
	return s_fault;
}

static UnsignedInt s_blendCalls = 0, s_blendHits = 0, s_blendMisses = 0, s_blendPromotions = 0, s_blendTrunc = 0, s_blendChecks = 0, s_blendBad = 0;
static UnsignedInt s_blendLightCalls = 0, s_blendLightChk = 0, s_blendLightBad = 0, s_blendLightFills = 0;

//=============================================================================
// HeightMapRenderObjClass::doPartialUpdate
//=============================================================================
/** Updates a partial block of vertices from [x0,y0 to x1,y1]
The coordinates in partialRange are map cell coordinates, relative to the entire map.
The vertex coordinates and texture coordinates, as well as static lighting are updated.
*/
void HeightMapRenderObjClass::doPartialUpdate(const IRegion2D &partialRange, WorldHeightMap *htMap, RefRenderObjListIterator *pLightsIterator)
{
	if (blendLightMode() != 3)
		m_extraBlendLight.clear();	// heights moved: relight the extra blend tiles (renderExtraBlendTiles)
	static const Bool s_gxTrace = getenv("ZHE_TRACE") != nullptr;		// ZeroHourEarth: where a big partial update goes
	const std::chrono::steady_clock::time_point gxT0 = std::chrono::steady_clock::now();
	struct GxPartialTrace {
		Bool on; std::chrono::steady_clock::time_point t0, tBlock, tBlend; IRegion2D r;
		~GxPartialTrace() {
			if (!on) return;
			const std::chrono::steady_clock::time_point t3 = std::chrono::steady_clock::now();
			const double all = std::chrono::duration<double, std::milli>(t3 - t0).count();
			if (all < 5.0) return;
			fprintf(stderr, "[WORLD] partial terrain %d..%d x %d..%d: %.1f ms (vertices %.1f, 3-way blends %.1f, shores and the rest %.1f)\n",
				r.lo.x, r.hi.x, r.lo.y, r.hi.y, all, std::chrono::duration<double, std::milli>(tBlock - t0).count(),
				std::chrono::duration<double, std::milli>(tBlend - tBlock).count(), std::chrono::duration<double, std::milli>(t3 - tBlend).count());
		}
	} gxTrace = { s_gxTrace, gxT0, gxT0, gxT0, partialRange };
	++TheGxTerrainRenderRev;	// R-1: and rebuild the render caches (HeightMap.h)

	// Adjust range into the current drawn map range.
	Int minX = partialRange.lo.x - htMap->getDrawOrgX();
	Int maxX = partialRange.hi.x - htMap->getDrawOrgX();
	Int minY = partialRange.lo.y - htMap->getDrawOrgY();
	Int maxY = partialRange.hi.y - htMap->getDrawOrgY();
	if (minX<0) minX = 0;
	if (minY<0) minY = 0;
	if (maxX > m_x-1) maxX = m_x-1;
	if (maxY > m_y-1) maxY = m_y-1;
	if (maxX < minX) return;
	if (maxY < minY) return;
	if (m_originX == 0 && m_originY == 0) {
		// simple case.
		updateBlock(minX, minY, maxX, maxY,
								htMap, pLightsIterator);
		m_partialUpdateCells += (maxX - minX) * (maxY - minY);	// updateBlock's bounds are half-open
	}
	else
	{
		// GeneralsX: Map the range into the vertex buffer's ring on BOTH axes. updateCenter
		// scrolls columns by m_originX and rows by m_originY, each wrapping at m_x-1 / m_y-1 (getXWithOrigin and
		// getYWithOrigin undo it). This mapped Y only and rebuilt every column, so once the camera had scrolled a small
		// flattened patch became a full-width strip.
		Int xs[2][2], ys[2][2];
		const Int nx = ringSpans(minX, maxX, m_originX, m_x-1, xs);
		const Int ny = ringSpans(minY, maxY, m_originY, m_y-1, ys);
		for (Int i = 0; i < nx; i++)
			for (Int j = 0; j < ny; j++)
			{
				updateBlock(xs[i][0], ys[j][0], xs[i][1], ys[j][1], htMap, pLightsIterator);
				m_partialUpdateCells += (xs[i][1] - xs[i][0]) * (ys[j][1] - ys[j][0]);
			}
	}

	gxTrace.tBlock = std::chrono::steady_clock::now();
	if (!m_extraBlendTilePositions)
	{	//Need to allocate memory
		m_extraBlendTilePositions = NEW Int[DEFAULT_MAX_MAP_EXTRABLEND_TILES];
		m_extraBlendTilePositionsSize = DEFAULT_MAX_MAP_EXTRABLEND_TILES;
	}

	//Find list of all extra blend tiles used on map.  These are tiles with 3 materials/textures
	//over the same tile and require an extra render pass.

	Int i, j;
	//First remove any existing extra blend tiles within this partial region
	for (j=0; j<m_numExtraBlendTiles; j++)
	{	Int x = m_extraBlendTilePositions[j] & 0xffff;
		Int y = m_extraBlendTilePositions[j] >> 16;
		if (x >= partialRange.lo.x && x < partialRange.hi.x &&
			y >= partialRange.lo.y && y < partialRange.hi.y)
		{	//this tile is inside region being updated so remove it by shifting tile array
			// GeneralsX: Overlapping ranges need memmove, not memcpy.
			memmove(m_extraBlendTilePositions+j,m_extraBlendTilePositions+j+1,(m_numExtraBlendTiles-1-j)*sizeof(Int));
			m_numExtraBlendTiles--;
			j--;	//need to look at index j again because this tile was removed
		}
	}

	for (j=partialRange.lo.y; j<partialRange.hi.y; j++)
		for (i=partialRange.lo.x; i<partialRange.hi.x; i++)
		{
			if (j<0 || i<0) continue;
			Real U[4],V[4];
			UnsignedByte alpha[4];
			Bool flipState,cliffState;
			if (htMap->getExtraAlphaUVData(i,j,U,V,alpha,&flipState, &cliffState))
			{	if (m_numExtraBlendTiles >= m_extraBlendTilePositionsSize)
				{	//no more room to store extra blend tiles so enlarge the buffer.
					Int *tempPositions=NEW Int[m_extraBlendTilePositionsSize+512];
					memcpy(tempPositions, m_extraBlendTilePositions, m_extraBlendTilePositionsSize*sizeof(Int));
					delete [] m_extraBlendTilePositions;
					//enlarge by more tiles to reduce memory trashing
					m_extraBlendTilePositions = tempPositions;
					m_extraBlendTilePositionsSize += 512;
				}
				//Pack x and y position into single integer since maps are limited in size
				m_extraBlendTilePositions[m_numExtraBlendTiles]=i | (j <<16);
				m_numExtraBlendTiles++;
			}
		}
	gxTrace.tBlend = std::chrono::steady_clock::now();
	// ZeroHourEarth 21/11/2026: World Exploration finds its soft shores itself, under its water areas only
	// (streamWaterChanged / streamWaterAdded); this scan of every cell took ~190 ms for the strip a shift brings in
	if (g_gxStreamWaterLookup == nullptr)
		updateShorelineTiles(partialRange.lo.x,partialRange.lo.y,partialRange.hi.x,partialRange.hi.y,htMap);

	updateViewImpassableAreas(TRUE, minX, maxX, minY, maxY);
}

//=============================================================================
// HeightMapRenderObjClass::updateBlock
//=============================================================================
/** Updates a block of vertices from [x0,y0 to x1,y1]
The vertex coordinates and texture coordinates, as well as static lighting are updated.
*/
Int HeightMapRenderObjClass::updateBlock(Int x0, Int y0, Int x1, Int y1,  WorldHeightMap *pMap, RefRenderObjListIterator *pLightsIterator)
{
#ifdef RTS_DEBUG
	DEBUG_ASSERTCRASH(x0>=0,  ("HeightMapRenderObjClass::UpdateBlock parameters extend beyond left edge."));
	DEBUG_ASSERTCRASH(y0>=0,  ("HeightMapRenderObjClass::UpdateBlock parameters extend beyond bottom edge."));
	DEBUG_ASSERTCRASH(x1<m_x, ("HeightMapRenderObjClass::UpdateBlock parameters extend beyond right edge."));
	DEBUG_ASSERTCRASH(y1<m_y, ("HeightMapRenderObjClass::UpdateBlock parameters extend beyond top edge."));
	DEBUG_ASSERTCRASH(x0<=x1, ("HeightMapRenderObjClass::UpdateBlock parameters have inside-out rectangle (on X)."));
	DEBUG_ASSERTCRASH(y0<=y1, ("HeightMapRenderObjClass::UpdateBlock parameters have inside-out rectangle (on Y)."));
#endif
	Invalidate_Cached_Bounding_Volumes();
	if (pMap && m_treeBuffer != nullptr) {
		REF_PTR_SET(m_stageZeroTexture, pMap->getTerrainTexture());
		REF_PTR_SET(m_stageOneTexture, pMap->getAlphaTerrainTexture());
	}

	Int i,j;
	Int originX,originY;

	// GeneralsX @feature ZeroHourEarth 20/11/2026: a big block (the whole 4 km window after a shift: ~2,500 tiles, ten
	// million vertices, ~0.3 s on one thread) is worked out on threads into the tiles' backups - fillVBCells reads only
	// and each tile writes only its own - and then copied into the vertex buffers here, on the game thread, which alone
	// locks them. A small block goes the old way.
	if (pMap && m_vertexBufferTiles)
	{
		struct TileJob { Int i, j, xMin, yMin, xMax, yMax; };
		std::vector<TileJob> jobs;
		for (j=0; j<m_numVBTilesY; j++)
		{
			originY=j*VERTEX_BUFFER_TILE_LENGTH;
			const Int yMin = std::max(originY, y0), yMax = std::min(originY+VERTEX_BUFFER_TILE_LENGTH, y1);
			if (yMin >= yMax) continue;
			for (i=0; i<m_numVBTilesX; i++)
			{
				originX=i*VERTEX_BUFFER_TILE_LENGTH;
				const Int xMin = std::max(originX, x0), xMax = std::min(originX+VERTEX_BUFFER_TILE_LENGTH, x1);
				if (xMin >= xMax) continue;
				TileJob job = { i, j, xMin, yMin, xMax, yMax };
				jobs.push_back(job);
			}
		}
		const Int threads = (Int)jobs.size() < 64 ? 1 : gxParallelWorkers() + 1;	// the engine's pool and this thread
		if (threads > 1)
		{
			REF_PTR_SET(m_map, pMap);
			std::vector<GXTerrainLight> lights;
			gatherTerrainLights(pLightsIterator, lights);
			const GXTerrainLight *lightData = lights.empty() ? nullptr : lights.data();
			const Int numLights = (Int)lights.size();
			// every tile's vertex buffer locked here, on the game thread (the threads only write into what the locks hand
			// out): the cells go into the backup and the buffer in one pass
			std::vector<DX8VertexBufferClass::WriteLockClass *> locks(jobs.size(), nullptr);
			std::vector<VERTEX_FORMAT *> hardware(jobs.size(), nullptr);
			for (size_t k = 0; k < jobs.size(); ++k)
			{
				locks[k] = new DX8VertexBufferClass::WriteLockClass(getVertexBufferTile(jobs[k].i, jobs[k].j));
				hardware[k] = (VERTEX_FORMAT*)locks[k]->Get_Vertex_Array();
			}
			auto work = [&](int begin, int end) {
				for (Int k = begin; k < end; ++k)
				{
					const TileJob &t = jobs[k];
					fillVBCells(getVertexBufferBackup(t.i, t.j), hardware[k], t.xMin, t.yMin, t.xMax, t.yMax,
						t.i*VERTEX_BUFFER_TILE_LENGTH, t.j*VERTEX_BUFFER_TILE_LENGTH, pMap, lightData, numLights);
				}
			};
			const std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
			gxParallelForEach((int)jobs.size(), 4, work);	// the engine's persistent pool (GXParallel.h)
			const std::chrono::steady_clock::time_point t1 = std::chrono::steady_clock::now();
			for (size_t k = 0; k < jobs.size(); ++k)
			{
				delete locks[k];		// unlocked, on the game thread
				const TileJob &t = jobs[k];
				if (m_vbTileBounds) m_vbTileBounds[t.j*m_numVBTilesX+t.i].dirty = true;
			}
			static const Bool s_trace = getenv("ZHE_TRACE") != nullptr;
			if (s_trace) {
				const std::chrono::steady_clock::time_point t2 = std::chrono::steady_clock::now();
				fprintf(stderr, "[WORLD] terrain rebuilt: %d tile(s) on %d thread(s): worked out %.1f ms, into the buffers %.1f ms\n",
					(Int)jobs.size(), threads, std::chrono::duration<double, std::milli>(t1 - t0).count(),
					std::chrono::duration<double, std::milli>(t2 - t1).count());
			}
			return 0;
		}
	}

	//step through each vertex buffer that needs updating
	for (j=0; j<m_numVBTilesY; j++)
	{
		originY=j*VERTEX_BUFFER_TILE_LENGTH;	//location of this VB on the large full-size heightmap
		Int yMin, yMax;
		yMin = originY;
		if (y0>yMin) yMin = y0;
		yMax = originY+VERTEX_BUFFER_TILE_LENGTH;
		if (y1<yMax) yMax = y1;
		if (yMin >= yMax) {
			continue;
		}
		for (i=0; i<m_numVBTilesX; i++)
		{
			originX=i*VERTEX_BUFFER_TILE_LENGTH;	//location of this VB on the large full-size heightmap
			Int xMin, xMax;
			xMin = originX;
			if (xMin<x0) xMin = x0;
			xMax = originX+VERTEX_BUFFER_TILE_LENGTH;
			if (xMax>x1) xMax = x1;
			if (xMin >= xMax) {
				continue;
			}
			DX8VertexBufferClass *pVB = getVertexBufferTile(i, j);
			VERTEX_FORMAT *pData = getVertexBufferBackup(i, j);
			updateVB(pVB, pData, xMin, yMin, xMax, yMax, originX, originY, pMap, pLightsIterator);
			if (m_vbTileBounds) m_vbTileBounds[j*m_numVBTilesX+i].dirty = true;
		}
	}

	return 0;
}


//-----------------------------------------------------------------------------
//         Public Functions
//-----------------------------------------------------------------------------

//=============================================================================
// HeightMapRenderObjClass::~HeightMapRenderObjClass
//=============================================================================
/** Destructor. Releases w3d assets. */
//=============================================================================
HeightMapRenderObjClass::~HeightMapRenderObjClass()
{
	freeMapResources();

	delete [] m_extraBlendTilePositions;
	m_extraBlendTilePositions = nullptr;
}

//=============================================================================
// HeightMapRenderObjClass::HeightMapRenderObjClass
//=============================================================================
/** Constructor. Mostly nulls out the member variables. */
//=============================================================================
// GX-SIMID-BEGIN the simulation reads this - resources/gitinfo/simsourcedigest_watcher.cmake
HeightMapRenderObjClass::HeightMapRenderObjClass():
m_extraBlendTilePositions(nullptr),
m_numExtraBlendTiles(0),
m_numVisibleExtraBlendTiles(0),
m_extraBlendTilePositionsSize(0),
m_vertexBufferTiles(nullptr),
m_vertexBufferBackup(nullptr),
m_vbTileBounds(nullptr),
m_originX(0),
m_originY(0),
m_desiredDrawWidth(WorldHeightMap::NORMAL_DRAW_WIDTH),
m_desiredDrawHeight(WorldHeightMap::NORMAL_DRAW_HEIGHT),
m_oversizeDrawWidth(0),
m_oversizeDrawHeight(0),
m_indexBuffer(nullptr),
m_numVBTilesX(0),
m_numVBTilesY(0),
m_numVertexBufferTiles(0),
m_numBlockColumnsInLastVB(0),
m_numBlockRowsInLastVB(0),
m_deferRewriteToCenter(FALSE)
{
	TheHeightMap = this;
}
// GX-SIMID-END


//=============================================================================
// HeightMapRenderObjClass::adjustTerrainLOD
//=============================================================================
/** Adjust the terrain Level Of Detail.  If adj > 0 , increases LOD 1 step, if
adj < 0 decreases it one step, if adj==0, then just sets up for the current LOD */
//=============================================================================
// GX-SIMID-BEGIN the simulation reads this - resources/gitinfo/simsourcedigest_watcher.cmake
void HeightMapRenderObjClass::adjustTerrainLOD(Int adj)
{
	BaseHeightMapRenderObjClass::adjustTerrainLOD(adj);

	return;

#if 0
	if (adj>0 && TheGlobalData->m_terrainLOD<TERRAIN_LOD_MAX) TheWritableGlobalData->m_terrainLOD=(TerrainLOD)(TheGlobalData->m_terrainLOD+1);
	if (adj<0 && TheGlobalData->m_terrainLOD>TERRAIN_LOD_MIN) TheWritableGlobalData->m_terrainLOD=(TerrainLOD)(TheGlobalData->m_terrainLOD-1);

	switch (TheGlobalData->m_terrainLOD) {
		case	TERRAIN_LOD_MIN: TheWritableGlobalData->m_useCloudMap = false;
									TheWritableGlobalData->m_useLightMap = false ;
									TheWritableGlobalData->m_useWaterPlane = false;
									break;
		case TERRAIN_LOD_NO_CLOUDS: TheWritableGlobalData->m_useCloudMap = false;
									TheWritableGlobalData->m_useLightMap = false;
									TheWritableGlobalData->m_useWaterPlane = false;
									break;
		default:
		case TERRAIN_LOD_NO_WATER: TheWritableGlobalData->m_useCloudMap = true;
									TheWritableGlobalData->m_useLightMap = true;
									TheWritableGlobalData->m_useWaterPlane = false;
									break;
		case TERRAIN_LOD_MAX: TheWritableGlobalData->m_useCloudMap = true;
									TheWritableGlobalData->m_useLightMap = true;
									TheWritableGlobalData->m_useWaterPlane = true;
									break;
	}
	if (m_map==nullptr) return;
	m_map->setDrawOrg(m_map->getDrawOrgX(), m_map->getDrawOrgX());
	if (m_shroud)
		m_shroud->reset();	//need reset here since initHeightData will load new shroud.
	this->initHeightData(m_map->getDrawWidth(),
											m_map->getDrawHeight(), m_map, nullptr);
	staticLightingChanged();
	if (TheTacticalView) {
		TheTacticalView->forceRedraw();
	}
#endif
}
// GX-SIMID-END

//=============================================================================
// HeightMapRenderObjClass::ReleaseResources
//=============================================================================
/** Releases all w3d assets, to prepare for Reset device call. */
//=============================================================================
void HeightMapRenderObjClass::ReleaseResources()
{
	releaseBlendCache();	// R-1a: rebuilt by the first renderExtraBlendTiles after the reset
	BaseHeightMapRenderObjClass::ReleaseResources();
}

// R-1a: the resident extra blend buffers and the build they hold
void HeightMapRenderObjClass::releaseBlendCache()
{
	REF_PTR_RELEASE(m_blendVB);
	REF_PTR_RELEASE(m_blendIB);
	m_blendValid = false;
}

//=============================================================================
// HeightMapRenderObjClass::ReAcquireResources
//=============================================================================
/** Reallocates all W3D assets after a reset.. */
//=============================================================================
void HeightMapRenderObjClass::ReAcquireResources()
{
	BaseHeightMapRenderObjClass::ReAcquireResources();
}

//=============================================================================
// HeightMapRenderObjClass::reset
//=============================================================================
/** Updates the macro noise/lightmap texture (pass 3) */
//=============================================================================
// GX-SIMID-BEGIN the simulation reads this - resources/gitinfo/simsourcedigest_watcher.cmake
void HeightMapRenderObjClass::reset()
{
	BaseHeightMapRenderObjClass::reset();
	m_oversizeDrawWidth = 0;
	m_oversizeDrawHeight = 0;
}
// GX-SIMID-END

//=============================================================================
// HeightMapRenderObjClass::oversizeTerrain
//=============================================================================
/** Sets the terrain oversize amount. */
//=============================================================================
void HeightMapRenderObjClass::oversizeTerrain(Int tilesToOversize)
{
	if (tilesToOversize>0)
	{
		m_oversizeDrawWidth = WorldHeightMap::NORMAL_DRAW_WIDTH + VERTEX_BUFFER_TILE_LENGTH * tilesToOversize;
		m_oversizeDrawHeight = WorldHeightMap::NORMAL_DRAW_HEIGHT + VERTEX_BUFFER_TILE_LENGTH * tilesToOversize;
		setTerrainDrawSize(0, 0);
	}
	else
	{
		m_oversizeDrawWidth = 0;
		m_oversizeDrawHeight = 0;
		setTerrainDrawSize(m_desiredDrawWidth, m_desiredDrawHeight);
	}
}

void HeightMapRenderObjClass::setTerrainDrawSize(Int width, Int height)
{
	if (m_map == nullptr)
		return;

	if (width > 0)
		m_desiredDrawWidth = width;

	if (height > 0)
		m_desiredDrawHeight = height;

	width = std::max(m_oversizeDrawWidth, m_desiredDrawWidth);
	height = std::max(m_oversizeDrawHeight, m_desiredDrawHeight);

	width = std::min(width, m_map->getXExtent());
	height = std::min(height, m_map->getYExtent());

	if (width == m_map->getDrawWidth() && height == m_map->getDrawHeight())
		return;

	Int dx = width-m_map->getDrawWidth();
	Int dy = height-m_map->getDrawHeight();
	m_map->setDrawWidth(width);
	m_map->setDrawHeight(height);
	dx /= 2;
	dy /= 2;
	Int newOrgX = m_map->getDrawOrgX()-dx;
	Int newOrgY = m_map->getDrawOrgY()-dy;
	m_map->setDrawOrg(newOrgX,newOrgY);
	m_originX = 0;
	m_originY = 0;
	m_gxVBShiftX = m_gxVBShiftY = 0.0f;	// ZeroHourEarth: the tiles are written again whole
	if (m_shroud)
		m_shroud->reset();
	//delete m_shroud;
	//m_shroud = nullptr;

	// GeneralsX: One full vertex rewrite per resize, not two.
	// initHeightData skips the vertex rewrite here (it would run at the draw origin before recentring and with
	// no lights); scheduleFullUpdate makes the next updateCenter rewrite every vertex once, at
	// the recentred origin with the scene's lights. Nothing
	// can draw in between: W3DDisplay::draw runs updateViews() right before it renders, and
	// W3DView::update reaches updateTerrain() -> updateCenter() whenever doesNeedFullUpdate() is set
	// (W3DView::updateTerrain calls updateCenter itself, straight after this).
	m_deferRewriteToCenter = TRUE;
	initHeightData(m_map->getDrawWidth(), m_map->getDrawHeight(), m_map, nullptr, FALSE);
	m_deferRewriteToCenter = FALSE;
	scheduleFullUpdate();
}




//=============================================================================
// HeightMapRenderObjClass::initHeightData
//=============================================================================
/** Allocate a heightmap of x by y vertices and fill with initial height values.
Also allocates all rendering resources such as vertex buffers, index buffers,
shaders, and materials.*/
//=============================================================================
// GX-SIMID-BEGIN the simulation reads this - resources/gitinfo/simsourcedigest_watcher.cmake
Int HeightMapRenderObjClass::initHeightData(Int x, Int y, WorldHeightMap *pMap, RefRenderObjListIterator *pLightsIterator, Bool updateExtraPassTiles)
{
	BaseHeightMapRenderObjClass::initHeightData(x, y, pMap, pLightsIterator, updateExtraPassTiles);
	Int i,j;
//	Int	vertsPerRow=x*2-2;
//	Int	vertsPerColumn=y*2-2;

	HeightSampleType *data = nullptr;
	if (pMap) {
		data = pMap->getDataPtr();
	}

	if (updateExtraPassTiles)
	{
		m_numExtraBlendTiles = 0;
		//Do some preprocessing on map to extract useful data
		if (pMap)
		{
			Int m_mapDX=pMap->getXExtent();
			Int m_mapDY=pMap->getYExtent();
			if (!m_extraBlendTilePositions)
			{	//Need to allocate memory
				m_extraBlendTilePositions = NEW Int[DEFAULT_MAX_MAP_EXTRABLEND_TILES];
				m_extraBlendTilePositionsSize = DEFAULT_MAX_MAP_EXTRABLEND_TILES;
			}

			//Find list of all extra blend tiles used on map.  These are tiles with 3 materials/textures
			//over the same tile and require an extra render pass.
			for (j=0; j<(m_mapDY-1); j++)
				for (i=0; i<(m_mapDX-1); i++)
				{
					Real U[4],V[4];
					UnsignedByte alpha[4];
					Bool flipState,cliffState;
					if (pMap->getExtraAlphaUVData(i,j,U,V,alpha,&flipState, &cliffState))
					{	if (m_numExtraBlendTiles >= m_extraBlendTilePositionsSize)
						{	//no more room to store extra blend tiles so enlarge the buffer.
							Int *tempPositions=NEW Int[m_extraBlendTilePositionsSize+512];
							memcpy(tempPositions, m_extraBlendTilePositions, m_extraBlendTilePositionsSize*sizeof(Int));
							delete [] m_extraBlendTilePositions;
							//enlarge by more tiles to reduce memory trashing
							m_extraBlendTilePositions = tempPositions;
							m_extraBlendTilePositionsSize += 512;
						}
						//Pack x and y position into single integer since maps are limited in size
						m_extraBlendTilePositions[m_numExtraBlendTiles]=i | (j <<16);
						m_numExtraBlendTiles++;
					}
				}
		}
	}

	m_originX = 0;
	m_originY = 0;
	scheduleFullUpdate();

	// If the size changed, we need to allocate.
	Bool needToAllocate = (x != m_x || y != m_y);
	// If the textures aren't allocated (usually because of a hardware reset) need to allocate.
	if (m_stageOneTexture == nullptr) {
		needToAllocate = true;
	}
	if (data && needToAllocate && m_treeBuffer != nullptr)
	{	//requested heightmap different from old one.
		freeIndexVertexBuffers();
		//Create static index buffers.  These will index the vertex buffers holding the map.
		m_indexBuffer=NEW_REF(DX8IndexBufferClass,(VERTEX_BUFFER_TILE_LENGTH*VERTEX_BUFFER_TILE_LENGTH*2*3));

		// Fill up the IB
		DX8IndexBufferClass::WriteLockClass lockIdxBuffer(m_indexBuffer);
		UnsignedShort *ib=lockIdxBuffer.Get_Index_Array();

		for (j=0; j<(VERTEX_BUFFER_TILE_LENGTH*VERTEX_BUFFER_TILE_LENGTH*4); j+=VERTEX_BUFFER_TILE_LENGTH*4)
		{
			for (i=j; i<(j+VERTEX_BUFFER_TILE_LENGTH*4); i+=4)	//4 vertices per 2x2 block
			{
				ib[0]=i;
				ib[1]=i+2;
				ib[2]=i+3;

				ib[3]=i;
				ib[4]=i+1;
				ib[5]=i+2;

				ib+=6;	//skip the 6 indices we just filled
			}
		}

		//Get number of vertex buffers needed to hold current map
		//First round dimensions to next multiple of VERTEX_BUFFER_TILE_LENGTH since that's our block size
		m_numVBTilesX=1;
		for (i=VERTEX_BUFFER_TILE_LENGTH+1; i<x;)
		{	i+=VERTEX_BUFFER_TILE_LENGTH;
			m_numVBTilesX++;
		}
		m_numVBTilesY=1;
		for (j=VERTEX_BUFFER_TILE_LENGTH+1; j<y;)
		{	j+=VERTEX_BUFFER_TILE_LENGTH;
			m_numVBTilesY++;
		}

		m_numBlockColumnsInLastVB=(x-1)%VERTEX_BUFFER_TILE_LENGTH;	//right border within last VB
		m_numBlockRowsInLastVB=(y-1)%VERTEX_BUFFER_TILE_LENGTH;	//bottom border within last VB

		m_numVertexBufferTiles=m_numVBTilesX*m_numVBTilesY;
		m_x=x;
		m_y=y;

		m_vertexBufferTiles = NEW DX8VertexBufferClass*[m_numVertexBufferTiles];
		m_vertexBufferBackup = NEW VERTEX_FORMAT [m_numVertexBufferTiles * HEIGHTMAP_VERTEX_NUM];
		m_vbTileBounds = NEW VBTileBounds [m_numVertexBufferTiles];
		for (i=0; i<m_numVertexBufferTiles; i++)
			m_vbTileBounds[i].dirty = true;

		for (i=0; i<m_numVertexBufferTiles; i++) {
#ifdef USE_NORMALS
			m_vertexBufferTiles[i] = NEW_REF(DX8VertexBufferClass,(DX8_FVF_XYZNUV2,HEIGHTMAP_VERTEX_NUM,DX8VertexBufferClass::USAGE_DEFAULT));
#else
			m_vertexBufferTiles[i] = NEW_REF(DX8VertexBufferClass,(DX8_VERTEX_FORMAT,HEIGHTMAP_VERTEX_NUM,DX8VertexBufferClass::USAGE_DEFAULT));
#endif
		}

		//go with a preset material for now.
	}

	if (!m_deferRewriteToCenter)	// a resize: updateCenter rewrites every vertex, see setTerrainDrawSize
		updateBlock(0,0,x-1,y-1,pMap,pLightsIterator);

	return 0;
}
// GX-SIMID-END


//=============================================================================
// HeightMapRenderObjClass::On_Frame_Update
//=============================================================================
// Updates the diffuse color values in the vertices as affected by the dynamic
// lights.
// TheSuperHackers @bugfix xezon 15/12/2025 Now draws the dynamic lights
// properly on the entirety of the drawable map region.
//=============================================================================
void HeightMapRenderObjClass::On_Frame_Update()
{
	GxGfxFeatScope gxHmUpd(GXF_HMUPD);	// [GXGFXF] hmupd= (GameClient/GXGfxProbe.h)
	BaseHeightMapRenderObjClass::On_Frame_Update();
	Int i,j,k;
	Int originX,originY;
	if (Scene==nullptr) return;
	RTS3DScene *pMyScene = (RTS3DScene *)Scene;


	RefRenderObjListIterator pDynamicLightsIterator(pMyScene->getDynamicLights());
	if (m_map == nullptr) {
		return;
	}

#ifdef DO_UNIT_TIMINGS
#pragma MESSAGE("*** WARNING *** DOING DO_UNIT_TIMINGS!!!!")
	return;
#endif

#ifdef EXTENDED_STATS
	if (DX8Wrapper::stats.m_disableTerrain) {
		return;
	}
#endif

	Int numDynaLights=0;
	W3DDynamicLight *enabledLights[MAX_ENABLED_DYNAMIC_LIGHTS];

	const Int xCoordMin = m_map->getDrawOrgX() - m_map->getBorderSizeInline();
	const Int yCoordMin = m_map->getDrawOrgY() - m_map->getBorderSizeInline();
	const Int xCoordMax = xCoordMin + m_map->getDrawWidth();
	const Int yCoordMax = yCoordMin + m_map->getDrawHeight();

	for (pDynamicLightsIterator.First(); !pDynamicLightsIterator.Is_Done(); pDynamicLightsIterator.Next())
	{
		W3DDynamicLight *pLight = (W3DDynamicLight*)pDynamicLightsIterator.Peek_Obj();
		pLight->m_processMe = false;
		if (pLight->m_enabled || pLight->m_priorEnable) {
			Real range = pLight->Get_Attenuation_Range();
			if (pLight->m_priorEnable) {
				pLight->m_prevMinX = pLight->m_minX;
				pLight->m_prevMinY = pLight->m_minY;
				pLight->m_prevMaxX = pLight->m_maxX;
				pLight->m_prevMaxY = pLight->m_maxY;
			}
			Vector3	pos = pLight->Get_Position();
			pLight->m_minX = (pos.X-range)/MAP_XY_FACTOR;
			pLight->m_maxX = (pos.X+range)/MAP_XY_FACTOR+1.0f;
			pLight->m_minY = (pos.Y-range)/MAP_XY_FACTOR;
			pLight->m_maxY = (pos.Y+range)/MAP_XY_FACTOR+1.0f;
			if (!pLight->m_priorEnable) {
				pLight->m_prevMinX = pLight->m_minX;
				pLight->m_prevMinY = pLight->m_minY;
				pLight->m_prevMaxX = pLight->m_maxX;
				pLight->m_prevMaxY = pLight->m_maxY;
			}

			if (pLight->m_minX < xCoordMax &&
					pLight->m_minY < yCoordMax &&
					pLight->m_maxX > xCoordMin &&
					pLight->m_maxY > yCoordMin) {
				pLight->m_processMe = TRUE;
			} else if (pLight->m_prevMinX < xCoordMax &&
					pLight->m_prevMinY < yCoordMax &&
					pLight->m_prevMaxX > xCoordMin &&
					pLight->m_prevMaxY > yCoordMin) {
				pLight->m_processMe = TRUE;
			} else {
				pLight->m_processMe = false;
			}
			if (pLight->m_processMe) {
				enabledLights[numDynaLights] = pLight;
				numDynaLights++;
				if (numDynaLights == MAX_ENABLED_DYNAMIC_LIGHTS) {
					break;
				}
			}
		}
		pLight->m_priorEnable = pLight->m_enabled;
	}
	gxGfxFeat(GXF_LIGHTS, (uint64_t)numDynaLights);
	if (numDynaLights > 0) {
		//step through each vertex buffer that needs updating
		for (j=0; j<m_numVBTilesY; j++)
		{
			originY=j*VERTEX_BUFFER_TILE_LENGTH;	//location of this VB on the large full-size heightmap
			Int yMin, yMax;
			yMin = originY;
			yMax = originY+VERTEX_BUFFER_TILE_LENGTH;
			Bool intersect = false;
			Int yCoordMin = getYWithOrigin(yMin)+m_map->getDrawOrgY()-m_map->getBorderSizeInline();
			Int yCoordMax = getYWithOrigin(yMax-1)+m_map->getDrawOrgY()+1-m_map->getBorderSizeInline();
			if (yCoordMax>yCoordMin) {
				// no wrap occurred.
				for (k=0; k<numDynaLights; k++) {
					if (enabledLights[k]->m_minY < yCoordMax &&
						enabledLights[k]->m_maxY > yCoordMin) {
						intersect = true;
						break;
					}
					if (enabledLights[k]->m_prevMinY < yCoordMax &&
						enabledLights[k]->m_prevMaxY > yCoordMin) {
						intersect = true;
						break;
					}
				}
			} else {
				// wrap occurred, so we are outside of this range.
				int tmp=yCoordMin;
				yCoordMin = yCoordMax;
				yCoordMax = tmp;
				for (k=0; k<numDynaLights; k++) {
					if (enabledLights[k]->m_minY <=  yCoordMin ||
						enabledLights[k]->m_maxY >= yCoordMax) {
						intersect = true;
						break;
					}
					if (enabledLights[k]->m_prevMinY <=  yCoordMin ||
						enabledLights[k]->m_prevMaxY >= yCoordMax) {
						intersect = true;
						break;
					}
				}
			}
			if (!intersect) {
				continue;
			}

			for (i=0; i<m_numVBTilesX; i++)
			{
				originX=i*VERTEX_BUFFER_TILE_LENGTH;	//location of this VB on the large full-size heightmap
				Int xMin, xMax;
				xMin = originX;
				xMax = originX+VERTEX_BUFFER_TILE_LENGTH;

				Bool intersect = false;
				Int xCoordMin = getXWithOrigin(xMin)+m_map->getDrawOrgX()-m_map->getBorderSizeInline();
				Int xCoordMax = getXWithOrigin(xMax-1)+m_map->getDrawOrgX()+1-m_map->getBorderSizeInline();
				if (xCoordMax>xCoordMin) {
					// no wrap occurred.
					for (k=0; k<numDynaLights; k++) {
						if (enabledLights[k]->m_minX < xCoordMax &&
							enabledLights[k]->m_maxX > xCoordMin) {
							intersect = true;
							break;
						}
						if (enabledLights[k]->m_prevMinX < xCoordMax &&
							enabledLights[k]->m_prevMaxX > xCoordMin) {
							intersect = true;
							break;
						}
					}
				} else {
					// wrap occurred, so we are outside of this range.
					int tmp=xCoordMin;
					xCoordMin = xCoordMax;
					xCoordMax = tmp;
					for (k=0; k<numDynaLights; k++) {
						if (enabledLights[k]->m_minX <=  xCoordMin ||
							enabledLights[k]->m_maxX >= xCoordMax) {
							intersect = true;
							break;
						}
						if (enabledLights[k]->m_prevMinX <=  xCoordMin ||
							enabledLights[k]->m_prevMaxX >= xCoordMax) {
							intersect = true;
							break;
						}
					}
				}
				if (!intersect) {
					continue;
				}
				DX8VertexBufferClass *pVB = getVertexBufferTile(i, j);
				VERTEX_FORMAT *pData = getVertexBufferBackup(i, j);
				updateVBForLight(pVB, pData, xMin, yMin, xMax, yMax, originX,originY, enabledLights, numDynaLights);
			}
		}
	}
}

//=============================================================================
// HeightMapRenderObjClass::staticLightingChanged
//=============================================================================
/** Notification that all lighting needs to be recalculated. */
//=============================================================================
void HeightMapRenderObjClass::staticLightingChanged()
{
	BaseHeightMapRenderObjClass::staticLightingChanged();
	// GeneralsX: THE REMASTERED GROUND (TerrainTex.cpp, Options.ini GXGround) bakes its shade atlas
	// here: at map load, where W3DTerrainLogic::loadMap's setTimeOfDay arrives once the map's lights are final (the atlas was
	// built just before, in TerrainVisual::load), and again when a time-of-day change relights the terrain - not in the first
	// drawn frame. It re-bakes only if the lights moved. A no-op while the ground is off. Render-only (simdigest_exclusions.txt).
	GXGround_Prepare(m_stageZeroTexture);
}

#define CENTER_LIMIT 2
#define BIG_JUMP 16
#define WIDE_STEP 32

static Int visMinX, visMinY, visMaxX, visMaxY;
static Bool check(const FrustumClass & frustum, WorldHeightMap *pMap, Int x, Int y)
{
	if (x<0 || y<0) return(false);
	if (x>= pMap->getXExtent() || y>= pMap->getYExtent()) return(false);
	if (x >= visMinX && y >= visMinY && x <=visMaxX && y <= visMaxY) {
		return(true);
	}
	Real height = pMap->getHeight(x, y);
	Vector3 loc((x-pMap->getBorderSizeInline())*MAP_XY_FACTOR, (y-pMap->getBorderSizeInline())*MAP_XY_FACTOR, height*MAP_HEIGHT_SCALE);
	if (CollisionMath::Overlap_Test(frustum,loc) == CollisionMath::INSIDE) {
		if (x<visMinX) visMinX=x;
		if (x>visMaxX) visMaxX=x;
		if (y<visMinY) visMinY=y;
		if (y>visMaxY) visMaxY=y;
		return(true);
	}
	return(false);
}

static void calcVis(const FrustumClass & frustum, WorldHeightMap *pMap, Int minX, Int minY, Int maxX, Int maxY, Int limit)
{
	if (maxX-minX<2) return;
	if (maxY-minY<2) return;
	if (minX >=visMinX && minY >= visMinY && maxX <=visMaxX && maxY <= visMaxY) {
		return;
	}
	Int midX = (minX+maxX)/2;
	Int midY = (minY+maxY)/2;
	Bool recurse1 = maxX-minX>=limit;
	Bool recurse2 = recurse1;
	Bool recurse3 = recurse1;
	Bool recurse4 = recurse1;
	/* boxes are:

			1     2


			3			4 */

	if (check(frustum, pMap, midX, maxY)) {
		recurse1=true;
		recurse2=true;
	}
	if (check(frustum, pMap, midX, minY)) {
		recurse3=true;
		recurse4=true;
	}
	if (check(frustum, pMap, midX, midY)) {
		recurse1=true;
		recurse2=true;
		recurse3=true;
		recurse4=true;
	}
	if (check(frustum, pMap, minX, midY)) {
		recurse1=true;
		recurse3=true;
	}
	if (check(frustum, pMap, maxX, midY)) {
		recurse2=true;
		recurse4=true;
	}
	if (recurse1) {
		calcVis(frustum, pMap, minX, midY, midX, maxY, limit);
	}
	if (recurse2) {
		calcVis(frustum, pMap, midX, midY, maxX, maxY, limit);
	}
	if (recurse3) {
		calcVis(frustum, pMap, minX, minY, midX, midY, limit);
	}
	if (recurse4) {
		calcVis(frustum, pMap, midX, minY, maxX, midY, limit);
	}
}





//=============================================================================
// HeightMapRenderObjClass::updateCenter
//=============================================================================
/** Updates the positioning of the drawn portion of the height map in the
heightmap.  As the view slides around, this determines what is the actually
rendered portion of the terrain. Only a small section is rendered at any time.
*/
//=============================================================================
void HeightMapRenderObjClass::updateCenter(CameraClass *camera, const Vector3 *cameraPivot, RefRenderObjListIterator *pLightsIterator)
{
	if (m_needFullUpdate && blendLightMode() != 3)
		m_extraBlendLight.clear();	// the base pass relights below; the extra blend tiles with it (renderExtraBlendTiles)

	if (m_map==nullptr) {
		return;
	}
	if (m_updating) {
		return;
	}
	if (m_vertexBufferTiles ==nullptr)
		return;		//did not initialize resources yet.

	BaseHeightMapRenderObjClass::updateCenter(camera, cameraPivot, pLightsIterator);

	m_updating = true;

	if (m_x >= m_map->getXExtent() && m_y >= m_map->getYExtent())
	{
		if (m_needFullUpdate)
		{
			m_needFullUpdate = false;
			// ZeroHourEarth: every tile is written again - from the plain ring and no shift (streamShiftDrawn)
			m_originX = m_originY = 0;
			m_gxVBShiftX = m_gxVBShiftY = 0.0f;
			updateBlock(0, 0, m_x-1, m_y-1, m_map, pLightsIterator);
		}

		m_updating = false;
		return; // no need to center.
	}

	const Real cameraPitch = asin(fabs(camera->Get_Forward_Dir().Z));
	Int newOrgX;
	Int newOrgY;

	if (cameraPitch > ViewDefaultLowPitchRadians)
	{
		// TheSuperHackers @info This is the original code to determine the center position for the visible terrain area.
		// It is relatively expensive and breaks when the frustum planes can no longer intersect with the terrain at low camera
		// pitch or when the camera is too far from the terrain, but it is very accurate when the camera is close to the
		// terrain. For now, we prefer to keep this code for the original camera pitch and above.

		// determine the ray corresponding to the camera and distance to projection plane
		const Matrix3D& camera_matrix = camera->Get_Transform();
		Vector3 camera_location  = camera->Get_Position();
		Vector3 rayLocation;
		Vector3 rayDirection;
		Vector3 rayDirectionPt;
		// the projected ray has the same origin as the camera
		rayLocation = camera_location;
		// determine the location of the screen coordinate in camera-model space
		const ViewportClass &viewport = camera->Get_Viewport();
		Int i, j;
		Real minHt = K_HEIGHT_SAMPLE_CEILING;

		Real intersectionZ;
		
		for (j=0; j<m_y; j+=4) {
			for (i=0; i<m_x; i+=4) {
				Real cur = m_map->getDisplayHeight(i,j);
				if (cur<minHt) minHt = cur;
			}
		}
		intersectionZ = (float)minHt;
		// GeneralsX @feature The lowest height byte stands in for world Z here. On a map with a height scale multiplier above 1
		// the bytes reach far higher, so it takes the real world Z of that byte (k = 1 keeps the value as it was).
		if (m_map->getHeightScaleK() > 1)
			intersectionZ = minHt * m_map->getHeightScale();
	//	float aspect = camera->Get_Aspect_Ratio();

		Vector2 min,max;
		camera->Get_View_Plane(min,max);
		float xscale = (max.X - min.X);
		float yscale = (max.Y - min.Y);

		float zmod = -1.0; // Scene->vpd; // Note: view plane distance is now always 1.0 from the camera
		float minX = 200000;
		float maxX = -minX;
		float minY = 200000;
		float maxY = -minY;
		for (i=0; i<2; i++) {
			for (j=0; j<2; j++) {
				float xmod = (-i + 0.5 + viewport.Min.X) * zmod * xscale;// / aspect;
				float ymod = (j - 0.5 - viewport.Min.Y) * zmod * yscale;// * aspect;

				// transform the screen coordinates by the camera's matrix into world coordinates.
				float x = zmod * camera_matrix[0][2] + xmod * camera_matrix[0][0] + ymod * camera_matrix[0][1];
				float y = zmod * camera_matrix[1][2] + xmod * camera_matrix[1][0] + ymod * camera_matrix[1][1];
				float z = zmod * camera_matrix[2][2] + xmod * camera_matrix[2][0] + ymod * camera_matrix[2][1];

				rayDirection.Set(x,y,z);
				rayDirection.Normalize();
				rayDirectionPt = rayLocation+rayDirection;

				x = Vector3::Find_X_At_Z(intersectionZ, rayLocation, rayDirectionPt);
				y = Vector3::Find_Y_At_Z(intersectionZ, rayLocation, rayDirectionPt);
				if (x<minX) minX = x;
				if (x>maxX) maxX = x;
				if (y<minY) minY = y;
				if (y>maxY) maxY = y;
			}
		}

		// convert back to cell indexes.
		minX /= MAP_XY_FACTOR;
		maxX /= MAP_XY_FACTOR;
		minY /= MAP_XY_FACTOR;
		maxY /= MAP_XY_FACTOR;

		minX += m_map->getBorderSizeInline();
		maxX += m_map->getBorderSizeInline();
		minY += m_map->getBorderSizeInline();
		maxY += m_map->getBorderSizeInline();

		visMinX = m_map->getXExtent();
		visMinY = m_map->getYExtent();
		visMaxX = 0;
		visMaxY = 0;

		///< @todo find out why values go out of range
		if (minX<0) minX=0;
		if (minY<0) minY=0;
		if (maxX > visMinX) maxX = visMinX;
		if (maxY > visMinY) maxY = visMinY;

		const FrustumClass & frustum = camera->Get_Frustum();
		Int limit = (maxX-minX)/2;
		if (limit > WIDE_STEP/2) {
			limit=WIDE_STEP/2;
		}
		calcVis(frustum, m_map, minX-WIDE_STEP/2, minY-WIDE_STEP/2, maxX+WIDE_STEP/2, maxY+WIDE_STEP/2, limit);

		newOrgX = (visMaxX+visMinX)/2 - m_x/2;
		newOrgY = (visMaxY+visMinY)/2 - m_y/2;
	}
	else
	{
		// TheSuperHackers @fix Very fast approximation. Works well for all camera pitches, but is less accurate
		// than the original implementation. Using this method for higher camera pitch would require to increase
		// the normal draw width by at least one tile length.
		const Real visibleTerrainEdgeLen = (m_x+m_y)/2 * MAP_XY_FACTOR;
		const Real magicEdgeLenScale = 0.25f * visibleTerrainEdgeLen;
		Vector3 viewDir = camera->Get_Forward_Dir();
		Vector2 shiftPivot;
		shiftPivot.X = viewDir.X * magicEdgeLenScale;
		shiftPivot.Y = viewDir.Y * magicEdgeLenScale;

		newOrgX = WWMath::Round((cameraPivot->X + shiftPivot.X)/MAP_XY_FACTOR) - m_x/2 + m_map->getBorderSizeInline();
		newOrgY = WWMath::Round((cameraPivot->Y + shiftPivot.Y)/MAP_XY_FACTOR) - m_y/2 + m_map->getBorderSizeInline();
	}

	WorldHeightMap::DrawArea newDrawArea = m_map->createDrawArea(newOrgX, newOrgY);

	if (m_needFullUpdate)
	{
		m_needFullUpdate = false;
		m_map->setDrawArea(newDrawArea);
		updateBlock(0, 0, m_x-1, m_y-1, m_map, pLightsIterator);
		m_updating = false;
		return;
	}
	else
	{
		constexpr const Int cellOffset = 1;
		const Int deltaX = newDrawArea.originX - m_map->getDrawOrgX();
		const Int deltaY = newDrawArea.originY - m_map->getDrawOrgY();

		if (IABS(deltaX) > m_x/2 || IABS(deltaY)>m_x/2) {
			if (m_map->setDrawArea(newDrawArea)) {
				m_originY = 0;
				m_originX = 0;
				updateBlock(0, 0, m_x-1, m_y-1, m_map, pLightsIterator);
			}
			m_updating = false;
			return;
		}

		if (abs(deltaY) > CENTER_LIMIT) {
			if (m_map->setDrawOrg(m_map->getDrawOrgX(), newOrgY)) {
				Int minY = 0;
				Int maxY = 0;
				m_originY += deltaY;
				if (m_originY >= m_y-1) m_originY -= m_y-1;
				if (deltaY<0) {
					minY = m_originY;
					maxY = m_originY-deltaY;
				} else {
					minY = m_originY - deltaY;
					maxY = m_originY;
				}
				minY-=cellOffset;
				if (m_originY < 0) m_originY += m_y-1;
				if (minY<0) {
					minY += m_y-1;
					if (minY<0) minY = 0;
					updateBlock(0, minY, m_x-1, m_y-1, m_map, pLightsIterator);
					updateBlock(0, 0, m_x-1, maxY, m_map, pLightsIterator);
				} else {
					updateBlock(0, minY, m_x-1, maxY, m_map, pLightsIterator);
				}
			}
			// It is much more efficient to update a couple of columns one frame, and then
			// a couple of rows.  So if we aren't "jumping" to a new view, and have done X
			// recently, return.
			if (abs(deltaX) < BIG_JUMP && !m_doXNextTime) {
				m_updating = false;
				m_doXNextTime = true;
				return;	// Only do the y this frame.  Do x next frame.  jba.
			}
		}
		if (abs(deltaX) > CENTER_LIMIT) {
			m_doXNextTime = false;
			newOrgX = m_map->getDrawOrgX() + deltaX;
			if (m_map->setDrawOrg(newOrgX, m_map->getDrawOrgY())) {
				Int minX = 0;
				Int maxX = 0;
				m_originX += deltaX;
				if (m_originX >= m_x-1) m_originX -= m_x-1;
				if (deltaX<0) {
					minX = m_originX;
					maxX = m_originX-deltaX;
				} else {
					minX = m_originX - deltaX;
					maxX = m_originX;
				}
				minX-=cellOffset;
				maxX+=cellOffset;
				if (m_originX < 0) m_originX += m_x-1;
				if (minX<0) {
					minX += m_x-1;
					if (minX<0) minX = 0;
					updateBlock(minX,0,m_x-1, m_y-1, m_map, pLightsIterator);
					updateBlock(0,0,maxX, m_y-1, m_map, pLightsIterator);
				} else {
					updateBlock(minX,0,maxX, m_y-1, m_map, pLightsIterator);
				}
			}
		}
	}
	m_updating = false;
}

//=============================================================================
// HeightMapRenderObjClass::Render
//=============================================================================
/** Renders (draws) the terrain. */
//=============================================================================
//DECLARE_PERF_TIMER(Terrain_Render)

void HeightMapRenderObjClass::Render(RenderInfoClass & rinfo)
{
	GXDrawCost::Scope gxDrawCost(GXDrawCost::TERRAIN);	// GeneralsX @feature ZeroHourEarth ZHE_DRAWLOG
	//USE_PERF_TIMER(Terrain_Render)

	Int i,j,devicePasses;
	W3DShaderManager::ShaderTypes st;
	const Bool doCloud = useCloud();

	if (doCloud)
	{
		// TheSuperHackers @tweak Updates the cloud movement before applying it to the world.
		// Is now decoupled from logic step.
		W3DShaderManager::updateCloud();
	}

#if 0 // There is some weirdness sometimes with the dx8 static buffers.
			// This usually fixes terrain flashing.  jba.
	static Int delay = 1;
	delay --;
	if (delay<1) {
		delay = 1;
		static Int ndx = -1;
		ndx++;
		if (ndx>=m_numVertexBufferTiles) {
			ndx = 0;
		}
		DX8VertexBufferClass::WriteLockClass lockVtxBuffer(m_vertexBufferTiles + ndx);
		VERTEX_FORMAT *vb = (VERTEX_FORMAT*)lockVtxBuffer.Get_Vertex_Array();
		vb = 0;
	}
#endif
	// If there are trees, tell them to draw at the transparent time to draw.
	if (m_treeBuffer) {
		m_treeBuffer->setIsTerrain();
	}


#ifdef DO_UNIT_TIMINGS
#pragma MESSAGE("*** WARNING *** DOING DO_UNIT_TIMINGS!!!!")
	return;
#endif

#ifdef EXTENDED_STATS
	if (DX8Wrapper::stats.m_disableTerrain) {
		return;
	}
#endif

	DX8Wrapper::Set_Light_Environment(rinfo.light_environment);

	// Force shaders to update.
	m_stageTwoTexture->restore();
	DX8Wrapper::Set_Texture(0,nullptr);
	DX8Wrapper::Set_Texture(1,nullptr);
	ShaderClass::Invalidate();

	DX8Wrapper::Set_Transform(D3DTS_WORLD,gxTileWorld(Transform));	// ZeroHourEarth: the VB tiles' shift (0 off World Exploration)

	//Apply the shader and material

	DX8Wrapper::Set_Index_Buffer(m_indexBuffer,0);

	Bool doMultiPassWireFrame=FALSE;

	if (((RTS3DScene *)rinfo.Camera.Get_User_Data())->getCustomPassMode() == SCENE_PASS_ALPHA_MASK ||
		((SceneClass *)rinfo.Camera.Get_User_Data())->Get_Extra_Pass_Polygon_Mode() == SceneClass::EXTRA_PASS_CLEAR_LINE)
	{
			if (WW3D::Is_Texturing_Enabled())
			{	//first pass where we just fill the z-buffer

				devicePasses=1;	//one pass solid, next in wireframe.
				doMultiPassWireFrame=TRUE;

				if (rinfo.Additional_Pass_Count())
				{
					rinfo.Peek_Additional_Pass(0)->Install_Materials();
					renderTerrainPass(&rinfo.Camera);
					rinfo.Peek_Additional_Pass(0)->UnInstall_Materials();
					return;
				}
			}
			else
			{	//wireframe pass
				//Set to vertex diffuse lighting
				DX8Wrapper::Set_Material(m_vertexMaterialClass);
				//Set shader to non-textured solid color from vertex
				DX8Wrapper::Set_Shader(ShaderClass::_PresetOpaqueSolidShader);
				devicePasses=1;	//one pass solid, next in wireframe.
				DX8Wrapper::Apply_Render_State_Changes();
				DX8Wrapper::Set_DX8_Texture_Stage_State( 0, D3DTSS_COLORARG2, D3DTA_TFACTOR );
				DX8Wrapper::Set_DX8_Render_State(D3DRS_TEXTUREFACTOR,0xff808080);
				doMultiPassWireFrame=TRUE;
				renderTerrainPass(&rinfo.Camera);
				DX8Wrapper::Set_DX8_Render_State(D3DRS_TEXTUREFACTOR,0xff008000);
				return;
			}
	}
	else
	{
		DX8Wrapper::Set_Material(m_vertexMaterialClass);
		DX8Wrapper::Set_Shader(m_shaderClass);

 		st=W3DShaderManager::ST_TERRAIN_BASE; //set default shader

 		//set correct shader based on current settings
 		if (!ShaderClass::Is_Backface_Culling_Inverted())
 		{	//not reflection pass
 			if (TheGlobalData->m_useLightMap && doCloud)
 			{	st=W3DShaderManager::ST_TERRAIN_BASE_NOISE12;
 			}
 			else
 			if (TheGlobalData->m_useLightMap)
 			{	//lightmap only
 				st=W3DShaderManager::ST_TERRAIN_BASE_NOISE2;
 			}
 			else
 			if (doCloud)
 			{	//cloudmap only
 				st=W3DShaderManager::ST_TERRAIN_BASE_NOISE1;
 			}
 		}
 		else
 		{	//reflection pass, just do base texture
 			st=W3DShaderManager::ST_TERRAIN_BASE;
 		}

 		//Find number of passes required to render current shader
 		devicePasses=W3DShaderManager::getShaderPasses(st);

 		if (m_disableTextures)
 			devicePasses=1;	//force to 1 lighting-only pass

 		//Specify all textures that this shader may need.
 		W3DShaderManager::setTexture(0,m_stageZeroTexture);
 		W3DShaderManager::setTexture(1,m_stageZeroTexture);
 		W3DShaderManager::setTexture(2,m_stageTwoTexture);	//cloud
 		W3DShaderManager::setTexture(3,m_stageThreeTexture);//noise
		//Disable writes to destination alpha channel (if there is one)
		if (DX8Wrapper::getBackBufferFormat() == WW3D_FORMAT_A8R8G8B8)
			DX8Wrapper::Set_DX8_Render_State(D3DRS_COLORWRITEENABLE,D3DCOLORWRITEENABLE_BLUE|D3DCOLORWRITEENABLE_GREEN|D3DCOLORWRITEENABLE_RED);
	}

	// GeneralsX @feature ZeroHourEarth: the scene's fog (World Exploration's haze) on the ground's own passes too -
	// base, shores, blends, roads, scorch marks - up to the shroud, which darkens what is already fogged
	if (!doMultiPassWireFrame && DX8Wrapper::Get_Fog_Enable())
		ShaderClass::Set_Force_Fog(true);

	Int pass;
 	for (pass=0; pass<devicePasses; pass++) {
#ifdef TIMING_TESTS
#endif
		if (!doMultiPassWireFrame)	//multi-pass wireframe doesn't use regular shaders.
		{
 			if (m_disableTextures ) {
 				DX8Wrapper::Set_Shader(ShaderClass::_PresetOpaque2DShader);
 				DX8Wrapper::Set_Texture(0,nullptr);
   			} else {
 				W3DShaderManager::setShader(st, pass);
				// GeneralsX: the REMASTERED ground replaces a
				// one-pass pixel-shader base pass (TerrainTex.cpp); never a reflection pass, never the multi-pass fallback. Off = no-op.
				if (devicePasses == 1 && !ShaderClass::Is_Backface_Culling_Inverted())
					GXGround_Base(m_stageZeroTexture);
			}
		}

		for (j=0; j<m_numVBTilesY; j++)
			for (i=0; i<m_numVBTilesX; i++)
			{
				DX8Wrapper::Set_Vertex_Buffer(getVertexBufferTile(i, j));
#ifdef PRE_TRANSFORM_VERTEX
				if (m_xformedVertexBuffer && pass==0) {
					// Note - m_xformedVertexBuffer should only be used for non T&L hardware.  jba.
					DX8Wrapper::Apply_Render_State_Changes();
					int code = DX8Wrapper::_Get_D3D_Device8()->ProcessVertices(0, 0, numVertex, m_xformedVertexBuffer[j*m_numVBTilesX+i], 0);
					::OutputDebugString("did process vertex\n");
				}
				if (m_xformedVertexBuffer) {
					// Note - m_xformedVertexBuffer should only be used for non T&L hardware.  jba.
					DX8Wrapper::Apply_Render_State_Changes();
					DX8Wrapper::_Get_D3D_Device8()->SetStreamSource(
						0,
						m_xformedVertexBuffer[j*m_numVBTilesX+i],
						D3DXGetFVFVertexSize(D3DFVF_XYZRHW |D3DFVF_DIFFUSE|D3DFVF_TEX2));
					DX8Wrapper::_Get_D3D_Device8()->SetVertexShader(D3DFVF_XYZRHW |D3DFVF_DIFFUSE|D3DFVF_TEX2);
				}
#endif
				static const Bool s_noGround = getenv("ZHE_FARDBG") != nullptr && atoi(getenv("ZHE_FARDBG")) == 6;	// a test aid
				if (Is_Hidden() == 0 && !s_noGround && !isVBTileCulled(i, j, &rinfo.Camera)) {
					DX8Wrapper::Draw_Triangles(0, HEIGHTMAP_POLYGON_NUM, 0, HEIGHTMAP_VERTEX_NUM);
				}

			}
	}
	DX8Wrapper::Set_Transform(D3DTS_WORLD,Transform);	// ZeroHourEarth: the passes below draw their own buffers, unshifted
	static const Int s_gxFarDbgT = getenv("ZHE_FARDBG") != nullptr ? atoi(getenv("ZHE_FARDBG")) : 0;	// a test aid: 12 / 13
	if (s_gxFarDbgT == 12 && !doMultiPassWireFrame && !ShaderClass::Is_Backface_Culling_Inverted())
	{
		GXHorizon::drawArmedFarLand(&rinfo.Camera);
		ShaderClass::Invalidate();
		DX8Wrapper::Set_Transform(D3DTS_WORLD,Transform);
	}

	if (!doMultiPassWireFrame)
	{
		if (pass)	//shader was applied at least once?
 			W3DShaderManager::resetShader(st);

		// GeneralsX: the REMASTERED ground's second pass -
		// the cloud, the macro noise, the detail grain and the macro variation over the same VB tiles (TerrainTex.cpp; governor
		// step 1 drops the last two). Only after a base pass GXGround_Base replaced (it left cloud and noise out), so never while
		// the ground is off and never on a reflection pass.
		if (pass && GXGround_MultBegin(doCloud ? m_stageTwoTexture : nullptr, TheGlobalData->m_useLightMap ? m_stageThreeTexture : nullptr)) {
			renderTerrainPass(&rinfo.Camera);
			GXGround_MultEnd();
		}

		//Draw feathered shorelines
		renderShoreLines(&rinfo.Camera);

		//Do additional pass over any tiles that have 3 textures blended together.
		if (TheGlobalData->m_use3WayTerrainBlends)
			renderExtraBlendTiles();

		Int yCoordMin = m_map->getDrawOrgY();
		Int yCoordMax = m_y+m_map->getDrawOrgY()-1;
		Int xCoordMin = m_map->getDrawOrgX();
		Int xCoordMax = m_x+m_map->getDrawOrgX()-1;
#ifdef DO_ROADS
		DX8Wrapper::Set_Texture(0,nullptr);
		DX8Wrapper::Set_Texture(1,nullptr);
		m_stageTwoTexture->restore();

		ShaderClass::Invalidate();
		if (!ShaderClass::Is_Backface_Culling_Inverted()) {
			DX8Wrapper::Set_Material(m_vertexMaterialClass);
			if (Scene) {
				RTS3DScene *pMyScene = (RTS3DScene *)Scene;
				RefRenderObjListIterator pDynamicLightsIterator(pMyScene->getDynamicLights());
				m_roadBuffer->drawRoads(&rinfo.Camera, doCloud?m_stageTwoTexture:nullptr, TheGlobalData->m_useLightMap?m_stageThreeTexture:nullptr,
					m_disableTextures,xCoordMin-m_map->getBorderSizeInline(), xCoordMax-m_map->getBorderSizeInline(), yCoordMin-m_map->getBorderSizeInline(), yCoordMax-m_map->getBorderSizeInline(), &pDynamicLightsIterator);
			}
		}
	#endif
	if (m_propBuffer) {
		m_propBuffer->drawProps(rinfo);
	}
	#ifdef DO_SCORCH
		DX8Wrapper::Set_Texture(0,nullptr);
		DX8Wrapper::Set_Texture(1,nullptr);
		m_stageTwoTexture->restore();

		ShaderClass::Invalidate();
		if (!ShaderClass::Is_Backface_Culling_Inverted()) {
			drawScorches();
		}
	#endif
		DX8Wrapper::Set_Texture(0,nullptr);
		DX8Wrapper::Set_Texture(1,nullptr);
		m_stageTwoTexture->restore();
		ShaderClass::Invalidate();
		DX8Wrapper::Apply_Render_State_Changes();

		m_bridgeBuffer->drawBridges(&rinfo.Camera, m_disableTextures, doCloud?m_stageTwoTexture:nullptr);

		if (TheTerrainTracksRenderObjClassSystem)
			TheTerrainTracksRenderObjClassSystem->flush();

		// GeneralsX: RA3 water's tint: the shore tiles once more, now that 3-way blends, roads, scorch
		// marks, props, bridges and tracks are down and before the shroud pass multiplies everything (GXWaterRA3Glue.inl).
		if (gxWaterRA3TintBegin())
		{
			renderShoreLines(&rinfo.Camera);
			gxWaterRA3TintEnd();
		}

		// GeneralsX @feature ZeroHourEarth: the drawn ground's last stretch melts into the horizon's colours (GXHorizon)
		if (!ShaderClass::Is_Backface_Culling_Inverted())
			renderHorizonEdge(&rinfo.Camera);
		ShaderClass::Set_Force_Fog(false);
		if (s_gxFarDbgT == 13 && !ShaderClass::Is_Backface_Culling_Inverted())
		{
			GXHorizon::drawArmedFarLand(&rinfo.Camera);
			ShaderClass::Invalidate();
		}

		if (m_shroud && rinfo.Additional_Pass_Count())
		{
			rinfo.Peek_Additional_Pass(0)->Install_Materials();
			renderTerrainPass(&rinfo.Camera);
			rinfo.Peek_Additional_Pass(0)->UnInstall_Materials();
		}

		ShaderClass::Invalidate();
		DX8Wrapper::Apply_Render_State_Changes();
	}
	else
			m_bridgeBuffer->drawBridges(&rinfo.Camera, m_disableTextures, m_stageTwoTexture);

  if ( m_waypointBuffer )
	  m_waypointBuffer->drawWaypoints(rinfo);

	m_bibBuffer->renderBibs();

	// We do some custom blending, so tell the shader class to reset everything.
	ShaderClass::Set_Force_Fog(false);
	DX8Wrapper::Set_Texture(0,nullptr);
	DX8Wrapper::Set_Texture(1,nullptr);
	m_stageTwoTexture->restore();
	ShaderClass::Invalidate();
	DX8Wrapper::Set_Material(nullptr);

}

//=============================================================================
// GeneralsX @feature ZeroHourEarth 20/11/2026 HeightMapRenderObjClass::renderHorizonEdge
//=============================================================================
/** World Exploration: the drawn ground's outer band once more, in the horizon's colour for each place there, more of
it the nearer the edge (GXHorizon::edgeFadeBegin sets the stages), so the ground runs into the far land without a
seam. Only the tiles that reach into the band are drawn. */
void HeightMapRenderObjClass::renderHorizonEdge(CameraClass *pCamera)
{
	static const Bool s_trace = getenv("ZHE_TRACE") != nullptr;
	static UnsignedInt s_calls = 0;
	const Bool trace = s_trace && (s_calls++ % 600) == 0;
	if (trace)
		fprintf(stderr, "[WORLD] horizon edge: wanted %d, tiles %dx%d, bounds %p, fog %d\n", (Int)GXHorizon::edgeFadeWanted(),
			m_numVBTilesX, m_numVBTilesY, (void *)m_vbTileBounds, (Int)DX8Wrapper::Get_Fog_Enable());
	if (!GXHorizon::edgeFadeWanted() || m_vbTileBounds == nullptr || Is_Hidden() != 0)
		return;
	// the drawn ground's rectangle: every tile's box (a tile wrapping round the sliding origin is as wide as the window
	// and changes nothing)
	Real x0 = 1.0e30f, y0 = 1.0e30f, x1 = -1.0e30f, y1 = -1.0e30f;
	for (Int j = 0; j < m_numVBTilesY; j++)
		for (Int i = 0; i < m_numVBTilesX; i++)
		{
			const AABoxClass &box = vbTileBox(i, j);
			x0 = std::min(x0, box.Center.X - box.Extent.X); x1 = std::max(x1, box.Center.X + box.Extent.X);
			y0 = std::min(y0, box.Center.Y - box.Extent.Y); y1 = std::max(y1, box.Center.Y + box.Extent.Y);
		}
	if (x1 <= x0 || y1 <= y0)
		return;
	Real band = 0.0f;
	if (!GXHorizon::edgeFadeBegin(*pCamera, x0, y0, x1, y1, band))
		return;
	DX8Wrapper::Set_Index_Buffer(m_indexBuffer,0);
	DX8Wrapper::Set_Transform(D3DTS_WORLD,gxTileWorld(Matrix3D(true)));	// ZeroHourEarth: the VB tiles' shift
	Int drawn = 0;
	for (Int j = 0; j < m_numVBTilesY; j++)
		for (Int i = 0; i < m_numVBTilesX; i++)
		{
			const AABoxClass &box = vbTileBox(i, j);
			// wholly inside the band's inner edge: nothing of the fade there
			if (box.Center.X - box.Extent.X > x0 + band && box.Center.X + box.Extent.X < x1 - band &&
					box.Center.Y - box.Extent.Y > y0 + band && box.Center.Y + box.Extent.Y < y1 - band)
				continue;
			if (isVBTileCulled(i, j, pCamera))
				continue;
			DX8Wrapper::Set_Vertex_Buffer(getVertexBufferTile(i, j));
			DX8Wrapper::Draw_Triangles(0, HEIGHTMAP_POLYGON_NUM, 0, HEIGHTMAP_VERTEX_NUM);
			++drawn;
		}
	GXHorizon::edgeFadeEnd();
	DX8Wrapper::Set_Transform(D3DTS_WORLD,Matrix3D(true));
	if (trace)
		fprintf(stderr, "[WORLD] horizon edge: ground %.0f,%.0f .. %.0f,%.0f, band %.0f, %d tile(s) drawn\n", x0, y0, x1, y1, band, drawn);
}



///Performs additional terrain rendering pass, blending in the black shroud texture.
void HeightMapRenderObjClass::renderTerrainPass(CameraClass *pCamera)
{
	DX8Wrapper::Set_Transform(D3DTS_WORLD,gxTileWorld(Matrix3D(true)));	// ZeroHourEarth: the VB tiles' shift

	//Apply the shader and material

	DX8Wrapper::Set_Index_Buffer(m_indexBuffer,0);

	for (Int j=0; j<m_numVBTilesY; j++)
		for (Int i=0; i<m_numVBTilesX; i++)
		{
			DX8Wrapper::Set_Vertex_Buffer(getVertexBufferTile(i, j));
#ifdef PRE_TRANSFORM_VERTEX
			if (m_xformedVertexBuffer && pass==0) {
				// Note - m_xformedVertexBuffer should only be used for non T&L hardware.  jba.
				DX8Wrapper::Apply_Render_State_Changes();
				int code = DX8Wrapper::_Get_D3D_Device8()->ProcessVertices(0, 0, numVertex, m_xformedVertexBuffer[j*m_numVBTilesX+i], 0);
				::OutputDebugString("did process vertex\n");
			}
			if (m_xformedVertexBuffer) {
				// Note - m_xformedVertexBuffer should only be used for non T&L hardware.  jba.
				DX8Wrapper::Apply_Render_State_Changes();
				DX8Wrapper::_Get_D3D_Device8()->SetStreamSource(
					0,
					m_xformedVertexBuffer[j*m_numVBTilesX+i],
					D3DXGetFVFVertexSize(D3DFVF_XYZRHW |D3DFVF_DIFFUSE|D3DFVF_TEX2));
				DX8Wrapper::_Get_D3D_Device8()->SetVertexShader(D3DFVF_XYZRHW |D3DFVF_DIFFUSE|D3DFVF_TEX2);
			}
#endif
			if (Is_Hidden() == 0 && !isVBTileCulled(i, j, pCamera)) {
				DX8Wrapper::Draw_Triangles(0, HEIGHTMAP_POLYGON_NUM, 0, HEIGHTMAP_VERTEX_NUM);
			}
		}
	DX8Wrapper::Set_Transform(D3DTS_WORLD,Matrix3D(true));	// ZeroHourEarth: as this pass always left it
}

//=============================================================================
// HeightMapRenderObjClass::renderExtraBlendTiles
//=============================================================================
/** Renders an additional terrain pass including only those tiles which have more than 2 textures
blended together.  Used primarily for corner cases where 3 different textures meet.*/
Int HeightMapRenderObjClass::buildExtraBlendTiles(VertexFormatXYZNDUV2 *vb, UnsignedShort *ib, Int maxTiles, Int lightMode, Int &indexCount)
{
	const Real heightScale = m_map->getHeightScale();	// GeneralsX @feature the map's own height scale
	Int vertexCount = 0;
	indexCount = 0;
	Int xExtent = m_map->getXExtent();
	Int border = m_map->getBorderSizeInline();
	const HeightSample* data = m_map->getDataPtr();

	//Loop over visible terrain and extract all the tiles that need extra blend
	Int drawEdgeY=m_map->getDrawOrgY()+m_map->getDrawHeight()-1;
	Int drawEdgeX=m_map->getDrawOrgX()+m_map->getDrawWidth()-1;
	if (drawEdgeX > (m_map->getXExtent()-1))
		drawEdgeX = m_map->getXExtent()-1;
	if (drawEdgeY > (m_map->getYExtent()-1))
		drawEdgeY = m_map->getYExtent()-1;
	Int drawStartX=m_map->getDrawOrgX();
	Int drawStartY=m_map->getDrawOrgY();

	for (Int j=0; j<m_numExtraBlendTiles; j++)
	{
		if (vertexCount >= (maxTiles*4))
			break;	//no room in vertex buffer

		Real U[4],V[4];
		UnsignedByte alpha[4];
		Bool flipState,cliffState;
		Int x = m_extraBlendTilePositions[j] & 0xffff;
		Int y = m_extraBlendTilePositions[j] >> 16;

		if (x >= drawStartX && x < drawEdgeX &&
			y >= drawStartY && y < drawEdgeY &&
			m_map->getExtraAlphaUVData(x,y,U,V,alpha,&flipState, &cliffState))
		{	//this tile is inside visible region and has 3rd blend layer.

			Int idx = x+y*xExtent;

			Real p0=data[idx]*heightScale;
			Real p1=data[idx+1]*heightScale;
			Real p2=data[idx + 1 + xExtent]*heightScale;
			Real p3=data[idx + xExtent]*heightScale;
			if (cliffState && abs(p0-p2) > abs(p1-p3))	//cliffs sometimes force a flip
				flipState = TRUE;

			UnsignedInt lit[4];
			auto relight = [&](UnsignedInt corner[4])
			{
				corner[0] = getStaticDiffuse(x,y) & 0x00ffffff;
				corner[1] = getStaticDiffuse(x+1,y) & 0x00ffffff;
				corner[2] = getStaticDiffuse(x+1,y+1) & 0x00ffffff;
				corner[3] = getStaticDiffuse(x,y+1) & 0x00ffffff;
			};
			if (lightMode == 0)
				relight(lit);
			else
			{
				ExtraBlendLight &kept = m_extraBlendLight[j];
				if (lightMode == 3 ? kept.pos == -1 : kept.pos != m_extraBlendTilePositions[j])
				{
					kept.pos = m_extraBlendTilePositions[j];
					relight(kept.diffuse);
					++s_blendLightFills;
				}
				else if (lightMode >= 2)
				{
					relight(lit);
					for (Int c = 0; c < 4; c++)
						s_blendLightBad += (lit[c] != kept.diffuse[c]);
					s_blendLightChk += 4;
				}
				for (Int c = 0; c < 4; c++)
					lit[c] = kept.diffuse[c];
			}

			vb->x=(x-border)*MAP_XY_FACTOR;
			vb->y=(y-border)*MAP_XY_FACTOR;
			vb->z=p0;
			vb->nx=0;
			vb->ny=0;
			vb->nz=0;
			vb->diffuse=(alpha[0]<<24)|lit[0];
			vb->u1=U[0];
			vb->v1=V[0];
			vb->u2=0;
			vb->v2=0;
			vb++;

			vb->x=(x+1-border)*MAP_XY_FACTOR;
			vb->y=(y-border)*MAP_XY_FACTOR;
			vb->z=p1;
			vb->nx=0;
			vb->ny=0;
			vb->nz=0;
			vb->diffuse=(alpha[1]<<24)|lit[1];
			vb->u1=U[1];
			vb->v1=V[1];
			vb->u2=0;
			vb->v2=0;
			vb++;

			vb->x=(x+1-border)*MAP_XY_FACTOR;
			vb->y=(y+1-border)*MAP_XY_FACTOR;
			vb->z=p2;
			vb->nx=0;
			vb->ny=0;
			vb->nz=0;
			vb->diffuse=(alpha[2]<<24)|lit[2];
			vb->u1=U[2];
			vb->v1=V[2];
			vb->u2=0;
			vb->v2=0;
			vb++;

			vb->x=(x-border)*MAP_XY_FACTOR;
			vb->y=(y+1-border)*MAP_XY_FACTOR;
			vb->z=p3;
			vb->nx=0;
			vb->ny=0;
			vb->nz=0;
			vb->diffuse=(alpha[3]<<24)|lit[3];
			vb->u1=U[3];
			vb->v1=V[3];
			vb->u2=0;
			vb->v2=0;
			vb++;

			if (flipState)
			{
				ib[0]=1+vertexCount;
				ib[1]=3+vertexCount;
				ib[2]=0+vertexCount;
				ib[3]=1+vertexCount;
				ib[4]=2+vertexCount;
				ib[5]=3+vertexCount;
			}
			else
			{
				ib[0]=0+vertexCount;
				ib[1]=2+vertexCount;
				ib[2]=3+vertexCount;
				ib[3]=0+vertexCount;
				ib[4]=1+vertexCount;
				ib[5]=2+vertexCount;
			}
			ib += 6;
			vertexCount +=4;
			indexCount +=6;
		}
	}
	return vertexCount;
}

void HeightMapRenderObjClass::renderExtraBlendTiles()
{
	Int vertexCount = 0;
	Int indexCount = 0;
	static Int maxBlendTiles = DEFAULT_MAX_FRAME_EXTRABLEND_TILES;

	m_numVisibleExtraBlendTiles = 0;

	if (!m_numExtraBlendTiles)
		return;	//nothing to draw

	if (maxBlendTiles > 10000)	//we can only fit about 10000 tiles into a single VB.
		maxBlendTiles = 10000;

	// GeneralsX: Each tile's corner lighting is kept until an input changes (blendLightMode).
	const Int lightMode = blendLightMode();
	if (lightMode != 0)
	{
		if (m_needFullUpdate && lightMode != 3)
			m_extraBlendLight.clear();	// relit in the frame its input changed, as before
		m_extraBlendLight.resize(m_numExtraBlendTiles, ExtraBlendLight{-1, {0, 0, 0, 0}});
	}

	++s_blendCalls;
	const Int cacheMode = m_blendBroken ? 0 : blendCacheMode();
	std::optional<DynamicVBAccessClass> dynVB;	// today's path (GX_BLENDCACHE=0): this frame's dynamic buffers, alive until the draws
	std::optional<DynamicIBAccessClass> dynIB;
	Bool drawResident = FALSE;
	if (cacheMode)
	{	// R-1a: the key of the build (HeightMap.h BlendKey), with the draw window clipped as buildExtraBlendTiles clips it
		const Int fault = blendCacheFault();
		const Int edgeX = MIN(m_map->getDrawOrgX()+m_map->getDrawWidth()-1, m_map->getXExtent()-1);
		const Int edgeY = MIN(m_map->getDrawOrgY()+m_map->getDrawHeight()-1, m_map->getYExtent()-1);
		BlendKey key{};
		key.map = m_map;
		key.positions = m_extraBlendTilePositions;
		key.numTiles = m_numExtraBlendTiles;
		key.cap = fault == 2 ? 0 : maxBlendTiles;
		key.x0 = fault == 3 ? 0 : m_map->getDrawOrgX();
		key.y0 = fault == 3 ? 0 : m_map->getDrawOrgY();
		key.x1 = fault == 3 ? 0 : edgeX;
		key.y1 = fault == 3 ? 0 : edgeY;
		key.border = m_map->getBorderSizeInline();
		key.cliffAdjust = TheGlobalData->m_adjustCliffTextures ? 1 : 0;
		key.heightScale = m_map->getHeightScale();
		key.rev = fault == 1 ? 0 : TheGxTerrainRenderRev;
		const Bool held = m_blendValid && memcmp(&key, &m_blendKey, sizeof(key)) == 0;
		if (held && m_blendHitsSince < BLEND_REFRESH)
		{
			++s_blendHits;
			++m_blendHitsSince;
			memset(&m_blendCandKey, 0, sizeof(m_blendCandKey));	// a key promotes only on two ADJACENT frames
			drawResident = TRUE;
			vertexCount = m_blendVerts;
			indexCount = m_blendIndices;
			if (cacheMode == 2 && s_blendHits % 30 == 0)
			{	// check: what a fresh build gives now against what the cache holds
				static std::vector<VertexFormatXYZNDUV2> s_v;
				static std::vector<UnsignedShort> s_i;
				s_v.resize(maxBlendTiles*4);
				s_i.resize(maxBlendTiles*6);
				Int freshIndices = 0;
				const Int freshVerts = buildExtraBlendTiles(s_v.data(), s_i.data(), maxBlendTiles, lightMode, freshIndices);
				++s_blendChecks;
				if (freshVerts != m_blendVerts || freshIndices != m_blendIndices
					|| memcmp(s_v.data(), m_blendCheckV.data(), freshVerts*sizeof(VertexFormatXYZNDUV2)) != 0
					|| memcmp(s_i.data(), m_blendCheckI.data(), freshIndices*sizeof(UnsignedShort)) != 0)
					++s_blendBad;
			}
		}
		else if (held || memcmp(&key, &m_blendCandKey, sizeof(key)) == 0)
		{	// the same key two frames in a row (or a held key due its refresh): build it once into the resident buffers
			++s_blendPromotions;
			m_blendValid = false;
			m_blendHitsSince = 0;
			if (!m_blendVB)
			{	// the largest build the clamp above allows: 10,000 tiles
				m_blendVB = NEW_REF(DX8VertexBufferClass,(DX8_FVF_XYZNDUV2, 10000*4, DX8VertexBufferClass::USAGE_DEFAULT));
				m_blendIB = NEW_REF(DX8IndexBufferClass,(10000*6));
				const Bool vbOk = m_blendVB->Get_DX8_Vertex_Buffer() != nullptr, ibOk = vbOk && m_blendIB->Get_DX8_Index_Buffer() != nullptr;	// IB read only when the VB was made: a failed IB create can leave its pointer unset
				if (!vbOk || !ibOk)
				{	// the device made no buffer. A wrapper whose buffer is missing is left alive (its destructor Releases the buffer
					// unconditionally: one small object, once per terrain object); a sibling that was made is released as usual.
					// The cache stays off for this object: today's path from here on.
					if (vbOk)
					{
						REF_PTR_RELEASE(m_blendVB);
					}
					m_blendVB = nullptr;
					if (ibOk)
					{
						REF_PTR_RELEASE(m_blendIB);
					}
					m_blendIB = nullptr;
					m_blendBroken = true;
				}
			}
			// Locked here rather than through the buffers' WriteLockClass, which cannot report a failed Lock (it leaves the
			// pointer unset). The range is this frame's cap, the most the build can write; DX8Ring::Fallback as WriteLockClass.
			IDirect3DVertexBuffer8 *dvb = m_blendVB ? m_blendVB->Get_DX8_Vertex_Buffer() : nullptr;
			IDirect3DIndexBuffer8 *dib = m_blendIB ? m_blendIB->Get_DX8_Index_Buffer() : nullptr;
			unsigned char *pv = nullptr, *pi = nullptr;
			DX8Ring::Fallback();
			const Bool lockedV = dvb && dvb->Lock(0, maxBlendTiles*4*sizeof(VertexFormatXYZNDUV2), &pv, 0) == D3D_OK;
			const Bool lockedI = lockedV && dib && dib->Lock(0, maxBlendTiles*6*sizeof(UnsignedShort), &pi, 0) == D3D_OK;
			if (lockedV)
				DX8Wrapper::Census_Lock(0);	// [GXCENSUS], as WriteLockClass counts its locks
			if (lockedI)
				DX8Wrapper::Census_Lock(0);
			if (lockedV && lockedI && pv && pi)
			{
				VertexFormatXYZNDUV2 *vb = (VertexFormatXYZNDUV2 *)pv;
				UnsignedShort *ib = (UnsignedShort *)pi;
				if (cacheMode == 2)
				{	// keep what the cache holds for the check (the buffers are write-only)
					m_blendCheckV.resize(maxBlendTiles*4);
					m_blendCheckI.resize(maxBlendTiles*6);
					vertexCount = buildExtraBlendTiles(m_blendCheckV.data(), m_blendCheckI.data(), maxBlendTiles, lightMode, indexCount);
					memcpy(vb, m_blendCheckV.data(), vertexCount*sizeof(VertexFormatXYZNDUV2));
					memcpy(ib, m_blendCheckI.data(), indexCount*sizeof(UnsignedShort));
				}
				else
					vertexCount = buildExtraBlendTiles(vb, ib, maxBlendTiles, lightMode, indexCount);
				m_blendKey = key;
				m_blendVerts = vertexCount;
				m_blendIndices = indexCount;
				m_blendValid = true;
				drawResident = TRUE;
				if (vertexCount == maxBlendTiles*4)
					++s_blendTrunc;
			}
			if (lockedI)
				dib->Unlock();
			if (lockedV)
				dvb->Unlock();
			memset(&m_blendCandKey, 0, sizeof(m_blendCandKey));
		}
		else
		{	// a new key: built as before, and remembered
			++s_blendMisses;
			m_blendCandKey = key;
		}
	}
	if (!drawResident)
	{
		dynVB.emplace(BUFFER_TYPE_DYNAMIC_DX8,DX8_FVF_XYZNDUV2,maxBlendTiles*4);
		dynIB.emplace(BUFFER_TYPE_DYNAMIC_DX8,maxBlendTiles*6);
		DynamicVBAccessClass::WriteLockClass lock(&*dynVB);
		VertexFormatXYZNDUV2* vb= lock.Get_Formatted_Vertex_Array();
		DynamicIBAccessClass::WriteLockClass lockib(&*dynIB);
		UnsignedShort *ib=lockib.Get_Index_Array();
		if (vb && ib)
			vertexCount = buildExtraBlendTiles(vb, ib, maxBlendTiles, lightMode, indexCount);
	}

	if (lightMode >= 2 && ++s_blendLightCalls % 300 == 0)
		fprintf(stderr, "[GXBLENDLIGHT] n=%u mode=%d tiles=%d chk=%u bad=%u fills=%u\n", s_blendLightCalls, lightMode, vertexCount/4, s_blendLightChk, s_blendLightBad, s_blendLightFills);
	if (gxGfxLineOn())
	{	// [GXBLEND], the R-1a activation counter: cumulative since launch
		static int64_t s_last = 0;
		const int64_t now = gxGfxWallNs();
		if (now - s_last >= 1000000000)
		{
			s_last = now;
			fprintf(stderr, "[GXBLEND] n=%u mode=%d fault=%d hits=%u misses=%u promotions=%u truncated=%u checks=%u mismatches=%u cap=%d tiles=%d rev=%u\n",
				s_blendCalls, cacheMode, blendCacheFault(), s_blendHits, s_blendMisses, s_blendPromotions, s_blendTrunc, s_blendChecks, s_blendBad, maxBlendTiles, vertexCount/4, TheGxTerrainRenderRev);
		}
	}

	if (vertexCount)
	{
		//Check if we couldn't fit all blend tiles into vertex buffer so we can enlarge it for next frame.
		if (vertexCount == (maxBlendTiles*4))
			maxBlendTiles += 16;	//enlarge by 16 to reduce trashing.

		ShaderClass::Invalidate();	//invalidate to force shader to reset since we directly changed states
		if (drawResident)
		{
			DX8Wrapper::Set_Index_Buffer(m_blendIB,0);
			DX8Wrapper::Set_Vertex_Buffer(m_blendVB);
		}
		else
		{
			DX8Wrapper::Set_Index_Buffer(*dynIB,0);
			DX8Wrapper::Set_Vertex_Buffer(*dynVB);
		}
		VertexMaterialClass *vmat=VertexMaterialClass::Get_Preset(VertexMaterialClass::PRELIT_DIFFUSE);
		DX8Wrapper::Set_Material(vmat);
		REF_PTR_RELEASE(vmat);
		ShaderClass shader=ShaderClass::_PresetOpaqueShader;
		shader.Set_Depth_Mask(ShaderClass::DEPTH_WRITE_DISABLE);	//disable writes to z
		DX8Wrapper::Set_Shader(shader);

		if (TheGlobalData->m_use3WayTerrainBlends == 2)
		{
			shader.Set_Primary_Gradient(ShaderClass::GRADIENT_DISABLE);	//disable lighting.
			shader.Set_Texturing(ShaderClass::TEXTURING_DISABLE);		//disable texturing.
			DX8Wrapper::Set_Shader(shader);
			DX8Wrapper::Set_Texture(0,nullptr);	//debug mode which draws terrain tiles in white.
			if (Is_Hidden() == 0) {
				DX8Wrapper::Draw_Triangles(	0,indexCount/3, 0,	vertexCount);	//draw a quad, 2 triangles, 4 verts
				m_numVisibleExtraBlendTiles += indexCount/6;
			}
		}
		else
		{
			W3DShaderManager::setTexture(0,m_stageOneTexture);
			W3DShaderManager::setTexture(1,m_stageTwoTexture);	//cloud
			W3DShaderManager::setTexture(2,m_stageThreeTexture);	//noise/lightmap

			W3DShaderManager::ShaderTypes st = W3DShaderManager::ST_ROAD_BASE;

			const Bool doCloud = useCloud();

			if (TheGlobalData->m_useLightMap && doCloud)
 			{
				st = W3DShaderManager::ST_ROAD_BASE_NOISE12;
 			}
 			else if (TheGlobalData->m_useLightMap)
 			{	//lightmap only
 				st = W3DShaderManager::ST_ROAD_BASE_NOISE2;
 			}
 			else if (doCloud)
 			{	//cloudmap only
 				st = W3DShaderManager::ST_ROAD_BASE_NOISE1;
 			}

			Int devicePasses=W3DShaderManager::getShaderPasses(st);

			for (Int pass=0; pass < devicePasses; pass++)
			{
				W3DShaderManager::setShader(st, pass);
				if (Is_Hidden() == 0) {
					DX8Wrapper::Draw_Triangles(	0,indexCount/3, 0,	vertexCount);	//draw a quad, 2 triangles, 4 verts
					m_numVisibleExtraBlendTiles += indexCount/6;
				}
			}
			W3DShaderManager::resetShader(st);
		}
	}
}
#endif
