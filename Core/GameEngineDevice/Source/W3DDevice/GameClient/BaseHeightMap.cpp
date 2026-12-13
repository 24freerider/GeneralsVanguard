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

#include <stdlib.h>
#include <WW3D2/assetmgr.h>
#include <WW3D2/texture.h>
#include <WWMath/tri.h>
#include <WWMath/colmath.h>
#include <WW3D2/coltest.h>
#include <WW3D2/rinfo.h>
#include <WW3D2/camera.h>
#include <d3dx8core.h>

#include <algorithm>
#include <chrono>
#include <cstdio>		// GeneralsX: fprintf, memcmp (the stream's checks), named rather than left to the PCH
#include <cstring>
#include <vector>
#include "Common/GlobalData.h"
#include "GameClient/GXNoShroud.h"
#include "Common/PerfTimer.h"
#include "Common/Xfer.h"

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
#include "W3DDevice/GameClient/W3DPropBuffer.h"
#include "W3DDevice/GameClient/W3DTreeBuffer.h"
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
#include "WW3D2/surfaceclass.h"		// ZeroHourEarth: the blast mark's texture (gxMakeBlastTexture)
#include "WW3D2/texture.h"
#include "W3DDevice/GameClient/W3DPoly.h"
#include "W3DDevice/GameClient/W3DCustomScene.h"

#include "Common/UnitTimings.h" //Contains the DO_UNIT_TIMINGS define jba.
#include "GameClient/GXRenderSplit.h"	// GeneralsX: render-split step 6: scorches from the tick
#include "W3DDevice/GameClient/BaseHeightMap.h"
#include "W3DDevice/GameClient/GXHorizon.h"	// ZeroHourEarth: no game cloud map under its own sky

#include "W3DDevice/GameClient/HeightMap.h"
#include "W3DDevice/GameClient/FlatHeightMap.h"
#include "W3DDevice/GameClient/W3DSmudge.h"
#include "W3DDevice/GameClient/W3DSnow.h"
#include "GameClient/GXLookGovernor.h"
#include "GameClient/GXWaterLive.h"	// GeneralsX @feature live water: the foam rescans changed ground (flushTerrainHeightChanges)
#include "GameClient/GXWaterRA3.h"	// GeneralsX @feature RA3 water: the depth LUT's shape and the shore tiles' tint pass
#if RTS_ZEROHOUR
#include "Common/Dict.h"							// GeneralsX @feature ZeroHourEarth: streamSetBridges
#include "GameLogic/AI.h"
#include "W3DDevice/GameLogic/W3DTerrainLogic.h"
#endif

// GeneralsX: RA3 water: the shape key each depth LUT was last filled for (gxWaterRA3LutKey; 0 = retail),
// per TEXTURE: HeightMap and FlatHeightMap each keep their own m_destAlphaTexture and adjustTerrainLOD swaps between them, so
// one shared key let the idle one keep the other shape. A few slots, constant-initialised (a dynamic
// initialiser here would put the file's static set-up at run time); an unknown texture reads 0, i.e. retail's fill.
struct GxRA3LutKey
{
	const void *tex;
	unsigned key;
};
static GxRA3LutKey s_gxRA3LutKeys[4] = {};
static unsigned gxRA3LutKeyOf(const void *tex)
{
	for (const GxRA3LutKey &k : s_gxRA3LutKeys)
		if (k.tex == tex && tex != nullptr)
			return k.key;
	return 0;
}
static void gxRA3LutKeySet(const void *tex, unsigned key)
{
	GxRA3LutKey *slot = &s_gxRA3LutKeys[0];
	for (GxRA3LutKey &k : s_gxRA3LutKeys)
	{
		if (k.tex == tex)
		{
			slot = &k;
			break;
		}
		if (k.tex == nullptr && slot->tex != nullptr)
			slot = &k;
	}
	slot->tex = tex;
	slot->key = key;
}


extern FlatHeightMapRenderObjClass *TheFlatHeightMap;
extern HeightMapRenderObjClass *TheHeightMap;

//-----------------------------------------------------------------------------
//         Private Data
//-----------------------------------------------------------------------------
#define SC_DETAIL_BLEND ( SHADE_CNST(ShaderClass::PASS_LEQUAL, ShaderClass::DEPTH_WRITE_ENABLE, ShaderClass::COLOR_WRITE_ENABLE, ShaderClass::SRCBLEND_ONE, \
	ShaderClass::DSTBLEND_ZERO, ShaderClass::FOG_DISABLE, ShaderClass::GRADIENT_MODULATE, ShaderClass::SECONDARY_GRADIENT_DISABLE, ShaderClass::TEXTURING_ENABLE, \
	ShaderClass::ALPHATEST_DISABLE, ShaderClass::CULL_MODE_ENABLE, ShaderClass::DETAILCOLOR_SCALE, ShaderClass::DETAILALPHA_DISABLE) )

static ShaderClass detailOpaqueShader(SC_DETAIL_BLEND);

//-----------------------------------------------------------------------------
//         Global Functions & Data
//-----------------------------------------------------------------------------
/// The one-of for the terrain rendering object.
// GX-SIMID-BEGIN the simulation reads this - resources/gitinfo/simsourcedigest_watcher.cmake
BaseHeightMapRenderObjClass *TheTerrainRenderObject=nullptr;
// GX-SIMID-END

/** Entry point so that trees can be drawn at the appropriate point in the rendering pipe for
    transparent objects. */
void DoTrees(RenderInfoClass & rinfo)
{
	if (TheTerrainRenderObject) {
		TheTerrainRenderObject->renderTrees(&rinfo.Camera);
	}
}

void oversizeTheTerrain(Int amount)
{
	if (TheTerrainRenderObject)
	{
		TheTerrainRenderObject->oversizeTerrain(amount);
	}
}

#define DEFAULT_MAX_BATCH_SHORELINE_TILES		512	//maximum number of terrain tiles rendered per call (must fit in one VB)
#define DEFAULT_MAX_MAP_SHORELINE_TILES		4096	//default size of array allocated to hold all map shoreline tiles.

#define ADJUST_FROM_INDEX_TO_REAL(k) ((k-m_map->getBorderSizeInline())*MAP_XY_FACTOR)

//-----------------------------------------------------------------------------
//         Private Functions
//-----------------------------------------------------------------------------

//=============================================================================
// BaseHeightMapRenderObjClass::freeMapResources
//=============================================================================
/** Frees the w3d resources used to draw the terrain. */
//=============================================================================
// GX-SIMID-BEGIN the simulation reads this - resources/gitinfo/simsourcedigest_watcher.cmake
Int BaseHeightMapRenderObjClass::freeMapResources()
{
#ifdef DO_SCORCH
	freeScorchBuffers();
#endif
	REF_PTR_RELEASE(m_vertexMaterialClass);
	REF_PTR_RELEASE(m_stageZeroTexture);
	REF_PTR_RELEASE(m_stageOneTexture);
	REF_PTR_RELEASE(m_stageTwoTexture);
	REF_PTR_RELEASE(m_stageThreeTexture);
	REF_PTR_RELEASE(m_destAlphaTexture);
	REF_PTR_RELEASE(m_map);

	return 0;
}
// GX-SIMID-END

#ifdef DO_SCORCH
//=============================================================================
// BaseHeightMapRenderObjClass::drawScorches
//=============================================================================
/** Draws the scorch marks. */
//=============================================================================
void BaseHeightMapRenderObjClass::drawScorches()
{

	updateScorches();
	if (m_curNumScorchIndices == 0) {
		return;
	}
	DX8Wrapper::Set_Index_Buffer(m_indexScorch,0);
	DX8Wrapper::Set_Vertex_Buffer(m_vertexScorch);
	DX8Wrapper::Set_Shader(ShaderClass::_PresetAlphaShader);

	// ZeroHourEarth: the blast marks first (indices [0, m_gxBlastIndices)), on their own texture; the scorches after
	if (m_gxBlastIndices > 0 && m_gxBlastTexture == nullptr) gxMakeBlastTexture();
	if (m_gxBlastIndices > 0 && m_gxBlastTexture != nullptr && Is_Hidden() == 0) {
		DX8Wrapper::Set_Texture(0,m_gxBlastTexture);
		DX8Wrapper::Draw_Triangles(0, m_gxBlastIndices/3, 0, m_curNumScorchVertices);
	}
	DX8Wrapper::Set_Texture(0,m_scorchTexture);
	if (Is_Hidden() == 0 && m_curNumScorchIndices > m_gxBlastIndices) {
		DX8Wrapper::Draw_Triangles(	m_gxBlastIndices,(m_curNumScorchIndices-m_gxBlastIndices)/3, 0,	m_curNumScorchVertices);
	}
}

//=============================================================================
// GeneralsX @feature ZeroHourEarth 28/11/2026 the nuke's blast mark
//=============================================================================
static Real gxBlastHash(Int x, Int y, Int salt)
{
	UnsignedInt h = (UnsignedInt)x * 374761393u + (UnsignedInt)y * 668265263u + (UnsignedInt)salt * 2246822519u;
	h = (h ^ (h >> 13)) * 1274126177u;
	h ^= h >> 16;
	return (Real)(h & 0xFFFFu) / 65535.0f;
}

/// smooth value noise at (x, y), period-free; octaves summed (0..1)
static Real gxBlastNoise(Real x, Real y, Int octaves, Int salt)
{
	Real sum = 0.0f, amp = 0.5f, norm = 0.0f;
	for (Int o = 0; o < octaves; ++o) {
		const Int ix = (Int)floorf(x), iy = (Int)floorf(y);
		Real fx = x - (Real)ix, fy = y - (Real)iy;
		fx = fx * fx * (3.0f - 2.0f * fx);
		fy = fy * fy * (3.0f - 2.0f * fy);
		const Real a = gxBlastHash(ix, iy, salt + o), b = gxBlastHash(ix + 1, iy, salt + o);
		const Real c = gxBlastHash(ix, iy + 1, salt + o), d = gxBlastHash(ix + 1, iy + 1, salt + o);
		sum += amp * (a + (b - a) * fx + (c - a) * fy + (a - b - c + d) * fx * fy);
		norm += amp;
		amp *= 0.5f;
		x *= 2.03f;
		y *= 2.03f;
	}
	return sum / norm;
}

/** The blast mark's picture: soot black in the middle, mottled, its edge ragged, and rays thrown out past it (the blast
swept the ground outward); transparent at the square's edge. Made once, on the render thread, the first time one is drawn. */
void BaseHeightMapRenderObjClass::gxMakeBlastTexture()
{
	const Int n = kBlastTextureSize;
	TextureClass *tex = MSGNEW("TextureClass") TextureClass(n, n, WW3D_FORMAT_A8R8G8B8, MIP_LEVELS_1);
	SurfaceClass *surface = tex != nullptr ? tex->Get_Surface_Level() : nullptr;
	if (surface == nullptr) {
		if (tex != nullptr) REF_PTR_RELEASE(tex);
		return;
	}
	SurfaceClass::SurfaceDescription desc;
	surface->Get_Description(desc);
	int pitch = 0;
	void *bits = surface->Lock(&pitch);
	const unsigned int bpp = Get_Bytes_Per_Pixel(desc.Format);
	if (bits != nullptr) {
		const Real kTwoPi = 6.2831853f;
		for (Int y = 0; y < n; ++y) {
			for (Int x = 0; x < n; ++x) {
				const Real dx = ((Real)x + 0.5f) / (Real)n * 2.0f - 1.0f, dy = ((Real)y + 0.5f) / (Real)n * 2.0f - 1.0f;
				const Real r = sqrtf(dx * dx + dy * dy);
				const Real a = atan2f(dy, dx) / kTwoPi + 0.5f;		// 0..1 round
				// the edge: ragged by an angular noise (wrapped: the same at 0 and 1)
				const Real edgeN = gxBlastNoise(cosf(a * kTwoPi) * 2.5f + 7.0f, sinf(a * kTwoPi) * 2.5f + 7.0f, 4, 11);
				const Real edge = 0.58f + 0.22f * edgeN;
				// the rays: thin streaks by angle, longer and fainter outward
				const Real rayN = gxBlastNoise(cosf(a * kTwoPi) * 18.0f + 40.0f, sinf(a * kTwoPi) * 18.0f + 40.0f, 3, 23);
				const Real ray = rayN > 0.52f ? (rayN - 0.52f) / 0.48f : 0.0f;
				const Real rayReach = edge + 0.35f * ray;
				// the ground's mottle (patches of soot, burnt soil showing through)
				const Real mottle = gxBlastNoise(dx * 9.0f + 3.0f, dy * 9.0f + 3.0f, 5, 37);
				Real alpha;
				if (r < edge * 0.55f) alpha = 1.0f;
				else if (r < edge) { const Real t = (r - edge * 0.55f) / (edge * 0.45f); alpha = 1.0f - 0.45f * t * t; }
				else if (r < rayReach) { const Real t = (r - edge) / (rayReach - edge); alpha = 0.55f * ray * (1.0f - t); }
				else alpha = 0.0f;
				// a faint outer haze of soot past the edge (fades out to the square's rim)
				const Real haze = r < 1.0f ? 0.22f * (1.0f - r) * (1.0f - r) * (0.6f + 0.8f * mottle) : 0.0f;
				alpha = alpha > haze ? alpha : haze;
				alpha *= 0.78f + 0.22f * mottle;
				if (r > 0.97f) alpha = 0.0f;
				alpha = alpha < 0.0f ? 0.0f : alpha > 1.0f ? 1.0f : alpha;
				// the colour: black in the middle, a dark burnt brown out toward the edge, a few glassy grey flecks
				const Real outer = r / (edge > 0.01f ? edge : 0.01f);
				Real cR = 10.0f + 38.0f * (outer < 1.0f ? outer : 1.0f), cG = 8.0f + 26.0f * (outer < 1.0f ? outer : 1.0f), cB = 6.0f + 16.0f * (outer < 1.0f ? outer : 1.0f);
				const Real fleck = gxBlastNoise(dx * 40.0f + 9.0f, dy * 40.0f + 9.0f, 2, 53);
				if (r < edge * 0.7f && fleck > 0.8f) { cR += 40.0f; cG += 40.0f; cB += 42.0f; }
				cR *= 0.8f + 0.4f * mottle; cG *= 0.8f + 0.4f * mottle; cB *= 0.8f + 0.4f * mottle;
				// ZeroHourEarth 03/12/2026: the fused middle - the sand melted to a dark olive glass (as at Trinity), smooth
				// where the soot around it is mottled, with pale glints where the glass caught and cracked
				const Real glassR = edge * 0.38f;
				if (r < glassR) {
					const Real g = 1.0f - (r / glassR) * (r / glassR);		// 1 in the middle, 0 at the glass's edge
					const Real sheen = gxBlastNoise(dx * 14.0f + 21.0f, dy * 14.0f + 21.0f, 3, 71);
					const Real gR = 14.0f + 16.0f * sheen, gG = 19.0f + 20.0f * sheen, gB = 11.0f + 10.0f * sheen;
					cR += (gR - cR) * g; cG += (gG - cG) * g; cB += (gB - cB) * g;
					const Real glint = gxBlastNoise(dx * 70.0f + 5.0f, dy * 70.0f + 5.0f, 2, 89);
					if (glint > 0.82f) { const Real k = (glint - 0.82f) / 0.18f * g; cR += 55.0f * k; cG += 62.0f * k; cB += 48.0f * k; }
					alpha = alpha + (1.0f - alpha) * g;
				}
				const Color c = GameMakeColor((Int)cR, (Int)cG, (Int)cB, (Int)(alpha * 255.0f));
				surface->Draw_Pixel(x, y, ARGB_Color_To_WW3D_Color(desc.Format, c), bpp, bits, pitch);
			}
		}
		surface->Unlock();
	}
	REF_PTR_RELEASE(surface);
	m_gxBlastTexture = tex;
}
#endif


//-----------------------------------------------------------------------------
//         Public Functions
//-----------------------------------------------------------------------------

//=============================================================================
// BaseHeightMapRenderObjClass::~BaseHeightMapRenderObjClass
//=============================================================================
/** Destructor. Releases w3d assets. */
//=============================================================================
BaseHeightMapRenderObjClass::~BaseHeightMapRenderObjClass()
{
	freeMapResources();

	delete m_treeBuffer;
	m_treeBuffer = nullptr;

	delete m_propBuffer;
	m_propBuffer = nullptr;

	delete m_bibBuffer;
	m_bibBuffer = nullptr;

#ifdef DO_ROADS
	delete m_roadBuffer;
	m_roadBuffer = nullptr;
#endif

	delete m_bridgeBuffer;
	m_bridgeBuffer = nullptr;

	delete m_waypointBuffer;
	m_waypointBuffer = nullptr;

	delete m_shroud;
	m_shroud = nullptr;

	delete [] m_shoreLineTilePositions;
	m_shoreLineTilePositions = nullptr;

	delete [] m_shoreLineSortInfos;
	m_shoreLineSortInfos = nullptr;
}

//=============================================================================
// BaseHeightMapRenderObjClass::BaseHeightMapRenderObjClass
//=============================================================================
/** Constructor. Mostly nulls out the member variables. */
//=============================================================================
// GX-SIMID-BEGIN the simulation reads this - resources/gitinfo/simsourcedigest_watcher.cmake
BaseHeightMapRenderObjClass::BaseHeightMapRenderObjClass()
{
	m_x=0;
	m_y=0;
	m_needFullUpdate = false;
	m_numDirtyRegions = 0;
	m_partialUpdateCells = 0;
	m_showImpassableAreas = false;
	m_updating = false;
	//Set height to the maximum value that can be stored.
	//We should refine this with actual value.
	m_maxHeight=K_MAX_HEIGHT*MAP_HEIGHT_SCALE;	// a byte maps range, until a map is loaded
	m_minHeight=0;
	m_shoreLineTilePositions=nullptr;
	m_numShoreLineTiles=0;
	m_shoreLineSortInfos=nullptr;
	m_shoreLineSortInfosSize=0;
	m_shoreLineSortInfosXMajor=TRUE;
	m_shoreLineTileSortMaxCoordinate=0;
	m_shoreLineTileSortMinCoordinate=0;
	m_numVisibleShoreLineTiles=0;
	m_shoreLineTilePositionsSize=0;
	m_currentMinWaterOpacity = -1.0f;

	m_vertexMaterialClass=nullptr;
	m_stageZeroTexture=nullptr;
	m_stageOneTexture=nullptr;
	m_stageTwoTexture=nullptr;
	m_stageThreeTexture=nullptr;
	m_destAlphaTexture=nullptr;
	m_map=nullptr;
	m_depthFade.X = 0.0f;
	m_depthFade.Y = 0.0f;
	m_depthFade.Z = 0.0f;
	m_useDepthFade = false;
	m_disableTextures = false;
	TheTerrainRenderObject = this;

	m_treeBuffer = nullptr;
	m_propBuffer = nullptr;
	m_bibBuffer = nullptr;
	m_bridgeBuffer = nullptr;
	m_waypointBuffer = nullptr;
#ifdef DO_ROADS
	m_roadBuffer = nullptr;
#endif
#ifdef DO_SCORCH
	m_vertexScorch = nullptr;
	m_indexScorch = nullptr;
	m_scorchTexture = nullptr;
	clearAllScorches();
	m_shroud = nullptr;
#endif
	m_bridgeBuffer = NEW W3DBridgeBuffer;

	if (TheGlobalData->m_headless)
		return;

	m_treeBuffer = NEW W3DTreeBuffer;

	m_propBuffer = NEW W3DPropBuffer;

	m_bibBuffer = NEW W3DBibBuffer;

	m_curImpassableSlope = 45.0f;	// default to 45 degrees.
	m_waypointBuffer = NEW W3DWaypointBuffer;
#ifdef DO_ROADS
	m_roadBuffer = NEW W3DRoadBuffer;
#endif
#if ENABLE_CONFIGURABLE_SHROUD
	if (gxShroudDrawn())
		m_shroud = NEW W3DShroud;
#else
	m_shroud = NEW W3DShroud;
#endif
	DX8Wrapper::SetCleanupHook(this);
}
// GX-SIMID-END

void BaseHeightMapRenderObjClass::scheduleFullUpdate()
{
	m_needFullUpdate = true;
	++TheGxTerrainRenderRev;	// R-1: the render caches rebuild (HeightMap.h)
	if (TheTacticalView) {
		TheTacticalView->onHeightMapChanged();
	}
}

void BaseHeightMapRenderObjClass::setTextureLOD(Int lod)
{
	if (m_treeBuffer)
		m_treeBuffer->setTextureLOD(lod);
	if (m_map)
		m_map->setTextureLOD(lod);
#ifdef DO_SCORCH
	// GeneralsX: upstream TheSuperHackers PR #3119 (a2b5d7210), hand-ported:
	// upstream adds W3DScorch::invalidateTexture(); this fork keeps the scorch texture on this class,
	// so it is one call here. Drop the scorch texture's D3D surface so its next Apply() reloads it
	// at the new texture-reduction level; before this it kept the mip chain it was first loaded with.
	if (m_scorchTexture)
		m_scorchTexture->Invalidate();
#endif
}

//=============================================================================
// BaseHeightMapRenderObjClass::adjustTerrainLOD
//=============================================================================
/** Adjust the terrain Level Of Detail.  If adj > 0 , increases LOD 1 step, if
adj < 0 decreases it one step, if adj==0, then just sets up for the current LOD */
//=============================================================================
// GX-SIMID-BEGIN the simulation reads this - resources/gitinfo/simsourcedigest_watcher.cmake
void BaseHeightMapRenderObjClass::adjustTerrainLOD(Int adj)
{
	if (adj>0 && TheGlobalData->m_terrainLOD<TERRAIN_LOD_MAX) TheWritableGlobalData->m_terrainLOD=(TerrainLOD)(TheGlobalData->m_terrainLOD+1);
	if (adj<0 && TheGlobalData->m_terrainLOD>TERRAIN_LOD_MIN) TheWritableGlobalData->m_terrainLOD=(TerrainLOD)(TheGlobalData->m_terrainLOD-1);

	if (TheGlobalData->m_terrainLOD ==TERRAIN_LOD_AUTOMATIC) {
		TheWritableGlobalData->m_terrainLOD=TERRAIN_LOD_MAX;
	}

	if (m_map==nullptr) return;
	if (m_shroud)
		m_shroud->reset();	//need reset here since initHeightData will load new shroud.

	BaseHeightMapRenderObjClass *newROBJ = nullptr;
	if (TheGlobalData->m_terrainLOD == TERRAIN_LOD_MAX) {
		newROBJ = TheHeightMap;
		if (newROBJ==nullptr) {
			newROBJ = NEW_REF( HeightMapRenderObjClass, () );
		}
	}	else {
		newROBJ = TheFlatHeightMap;
		if (newROBJ==nullptr) {
			newROBJ = NEW_REF( FlatHeightMapRenderObjClass, () );
		}
	}

	RTS3DScene *pMyScene = (RTS3DScene *)Scene;
	if (pMyScene) {
		pMyScene->Remove_Render_Object(this);
		pMyScene->Unregister(this, SceneClass::ON_FRAME_UPDATE);
		// add our terrain render object to the scene
		if (newROBJ) {
			pMyScene->Add_Render_Object( newROBJ );
			pMyScene->Register(newROBJ,SceneClass::ON_FRAME_UPDATE);
		}
	}

	if (newROBJ) {
		// apply the heightmap to the terrain render object
		newROBJ->initHeightData( m_map->getDrawWidth(),
																					 m_map->getDrawHeight(),
																					 m_map,
																					 nullptr);
		TheTerrainRenderObject = newROBJ;
		newROBJ->staticLightingChanged();
		newROBJ->m_roadBuffer->loadRoads();
	}
	if (TheTacticalView) {
		TheTacticalView->forceRedraw();
	}
}
// GX-SIMID-END

//=============================================================================
// BaseHeightMapRenderObjClass::ReleaseResources
//=============================================================================
/** Releases all w3d assets, to prepare for Reset device call. */
//=============================================================================
void BaseHeightMapRenderObjClass::ReleaseResources()
{
	if (m_treeBuffer) {
		m_treeBuffer->freeTreeBuffers();
	}
	if (m_bibBuffer) {
		m_bibBuffer->freeBibBuffers();
	}
	if (m_bridgeBuffer) {
		m_bridgeBuffer->freeBridgeBuffers();
	}

	if( m_waypointBuffer )
	{
		m_waypointBuffer->freeWaypointBuffers();
	}
	// We need to save the map.
	WorldHeightMap *pMap=nullptr;
	REF_PTR_SET(pMap, m_map);
	freeMapResources();
	m_map = pMap; // ref_ptr_set has already incremented the ref count.
	if (TheWaterRenderObj)
		TheWaterRenderObj->ReleaseResources();
	if (TheTerrainTracksRenderObjClassSystem)
		TheTerrainTracksRenderObjClassSystem->ReleaseResources();
	if (TheW3DShadowManager)
		TheW3DShadowManager->ReleaseResources();
	if (m_shroud)
	{	m_shroud->reset();
		m_shroud->ReleaseResources();
	}

	if (TheSmudgeManager)
		TheSmudgeManager->ReleaseResources();

	if (TheSnowManager)
		((W3DSnowManager *)TheSnowManager)->ReleaseResources();

	//Release any resources that may be used by custom pixel/vertex shaders
	W3DShaderManager::shutdown();
#ifdef DO_ROADS
	if (m_roadBuffer) {
		m_roadBuffer->freeRoadBuffers();
	}
#endif
}

//=============================================================================
// BaseHeightMapRenderObjClass::ReAcquireResources
//=============================================================================
/** Reallocates all W3D assets after a reset.. */
//=============================================================================
void BaseHeightMapRenderObjClass::ReAcquireResources()
{
	W3DShaderManager::init();	//reaquire resources which may be needed by custom shaders

	if (TheWaterRenderObj)
		TheWaterRenderObj->ReAcquireResources();

	if (TheTerrainTracksRenderObjClassSystem)
		TheTerrainTracksRenderObjClassSystem->ReAcquireResources();

	if (TheW3DShadowManager)
		TheW3DShadowManager->ReAcquireResources();
	if (m_shroud)
		m_shroud->ReAcquireResources();

	if (m_map)
	{
		this->initHeightData(m_x,m_y,m_map, nullptr);
		// Tell lights to update next time through.
		scheduleFullUpdate();
	}

	if (m_treeBuffer) {
		m_treeBuffer->allocateTreeBuffers();
	}
	if (m_bibBuffer) {
		m_bibBuffer->allocateBibBuffers();
	}
	if (m_bridgeBuffer) {
		m_bridgeBuffer->allocateBridgeBuffers();
	}

	if (TheSmudgeManager)
		TheSmudgeManager->ReAcquireResources();

	if (TheSnowManager)
		((W3DSnowManager *)TheSnowManager)->ReAcquireResources();

	//Waypoint buffers are done dynamically. One line, one node (just rendered multiple times accessing other data).
	//Internally creates it if needed.

#ifdef DO_ROADS
	if (m_roadBuffer) {
		m_roadBuffer->allocateRoadBuffers();
		m_roadBuffer->loadRoads();
	}
#endif

	if (TheTacticalView) {
		TheTacticalView->forceRedraw(); //force map to update itself for the current camera position.
	}
}

//=============================================================================
// BaseHeightMapRenderObjClass::doTheLight
//=============================================================================
/** Calculates the diffuse lighting for a vertex in the terrain, taking all of the
static lights into account as well.  It is possible to just use the normal in the
vertex and let D3D do the lighting, but it is slower to render, and can only
handle 4 lights at this point. */
//=============================================================================
void BaseHeightMapRenderObjClass::doTheLight(VERTEX_FORMAT *vb, const Vector3*light, Vector3*normal, RefRenderObjListIterator *pLightsIterator, UnsignedByte alpha)
{
#ifdef USE_NORMALS
	vb->nx = normal->X;
	vb->ny = normal->Y;
	vb->nz = normal->Z;
#else
	Real shadeR, shadeG, shadeB;
	Real shade;
	shadeR = TheGlobalData->m_terrainAmbient[0].red;	//only the first terrain light contributes to ambient
	shadeG = TheGlobalData->m_terrainAmbient[0].green;
	shadeB = TheGlobalData->m_terrainAmbient[0].blue;

	if (pLightsIterator) {
		for (pLightsIterator->First(); !pLightsIterator->Is_Done(); pLightsIterator->Next())
		{
			LightClass *pLight = (LightClass*)pLightsIterator->Peek_Obj();
			Vector3 lightDirection(vb->x, vb->y, vb->z);
			Real factor = 1.0f;
			switch(pLight->Get_Type()) {
			case LightClass::POINT:
			case LightClass::SPOT: {
					Vector3 lightLoc = pLight->Get_Position();
					lightDirection -= lightLoc;
					double range, midRange;
					pLight->Get_Far_Attenuation_Range(midRange, range);
					if (vb->x < lightLoc.X-range) continue;
					if (vb->x > lightLoc.X+range) continue;
					if (vb->y < lightLoc.Y-range) continue;
					if (vb->y > lightLoc.Y+range) continue;
					Real dist = lightDirection.Length();
					if (dist >= range) continue;
					if (midRange < 0.1) continue;
#if 1
					factor = 1.0f - (dist - midRange) / (range - midRange);
#else
					// f = 1.0 / (atten0 + d*atten1 + d*d/atten2);
					if (fabs(range-midRange)<1e-5)	{
						// if the attenuation range is too small assume uniform with cutoff
						factor = 1.0;
					}	else  {
						factor = 1.0f/(0.1+dist/midRange + 5.0f*dist*dist/(range*range));
					}
#endif
					factor = WWMath::Clamp(factor,0.0f,1.0f);
				}
				break;
			case LightClass::DIRECTIONAL:
				lightDirection = pLight->Get_Transform().Get_Z_Vector();
				factor = 1.0;
				break;
			};
			lightDirection.Normalize();
			Vector3 lightRay(-lightDirection.X, -lightDirection.Y, -lightDirection.Z);
			shade = Vector3::Dot_Product(lightRay, *normal);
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
	}
	// Add in global diffuse value.
	const RGBColor *terrainDiffuse;
	for (Int lightIndex=0; lightIndex < TheGlobalData->m_numGlobalLights; lightIndex++)
	{
		shade = Vector3::Dot_Product(light[lightIndex], *normal);
		if (shade > 1.0) shade = 1.0;
		if(shade < 0.0f) shade = 0.0f;
		terrainDiffuse=&TheGlobalData->m_terrainDiffuse[lightIndex];
		shadeR += shade*terrainDiffuse->red;
		shadeG += shade*terrainDiffuse->green;
		shadeB += shade*terrainDiffuse->blue;
	}

	if (shadeR > 1.0) shadeR = 1.0;
	if(shadeR < 0.0f) shadeR = 0.0f;
	if (shadeG > 1.0) shadeG = 1.0;
	if(shadeG < 0.0f) shadeG = 0.0f;
	if (shadeB > 1.0) shadeB = 1.0;
	if(shadeB < 0.0f) shadeB = 0.0f;

	if (m_useDepthFade && vb->z <= TheGlobalData->m_waterPositionZ)
	{	//height is below water level
		//reduce lighting values based on light fall off as it travels through water.
		float depthScale = (1.4f - vb->z)/TheGlobalData->m_waterPositionZ;
		shadeR *= 1.0f - depthScale * (1.0f-m_depthFade.X);
		shadeG *= 1.0f - depthScale * (1.0f-m_depthFade.Y);
		shadeB *= 1.0f - depthScale * (1.0f-m_depthFade.Z);
	}

	shadeR*=255.0f;
	shadeG*=255.0f;
	shadeB*=255.0f;
	vb->diffuse = REAL_TO_INT(shadeB) | (REAL_TO_INT(shadeG) << 8) | (REAL_TO_INT(shadeR) << 16) | ((Int)alpha << 24);
#endif
}

//=============================================================================
// GeneralsX @feature ZeroHourEarth 20/11/2026 BaseHeightMapRenderObjClass::doTheLightArray
//=============================================================================
/** doTheLight with the scene's lights handed over as an array (gathered once from the list), so the vertices of
different tiles can be lit on different threads: the list's iterator is one object and walks as it is read. The
same arithmetic in the same order. */
//=============================================================================
void BaseHeightMapRenderObjClass::gatherTerrainLights(RefRenderObjListIterator *pLightsIterator, std::vector<GXTerrainLight> &out)
{
	out.clear();
	if (pLightsIterator == nullptr) return;
	for (pLightsIterator->First(); !pLightsIterator->Is_Done(); pLightsIterator->Next())
	{
		LightClass *pLight = (LightClass*)pLightsIterator->Peek_Obj();
		GXTerrainLight l;
		l.type = (Int)pLight->Get_Type();
		l.position = pLight->Get_Position();
		pLight->Get_Far_Attenuation_Range(l.midRange, l.range);
		l.direction = pLight->Get_Transform().Get_Z_Vector();
		pLight->Get_Diffuse(&l.diffuse);
		pLight->Get_Ambient(&l.ambient);
		out.push_back(l);
	}
}

void BaseHeightMapRenderObjClass::doTheLightArray(VERTEX_FORMAT *vb, const Vector3 *light, Vector3 *normal, const GXTerrainLight *lights, Int numLights, UnsignedByte alpha) const
{
#ifdef USE_NORMALS
	vb->nx = normal->X;
	vb->ny = normal->Y;
	vb->nz = normal->Z;
#else
	Real shadeR, shadeG, shadeB;
	Real shade;
	shadeR = TheGlobalData->m_terrainAmbient[0].red;	//only the first terrain light contributes to ambient
	shadeG = TheGlobalData->m_terrainAmbient[0].green;
	shadeB = TheGlobalData->m_terrainAmbient[0].blue;

	for (Int k = 0; k < numLights; ++k)
	{
		const GXTerrainLight *pLight = &lights[k];
		Vector3 lightDirection(vb->x, vb->y, vb->z);
		Real factor = 1.0f;
		switch(pLight->type) {
		case LightClass::POINT:
		case LightClass::SPOT: {
				const Vector3 &lightLoc = pLight->position;
				lightDirection -= lightLoc;
				const double range = pLight->range, midRange = pLight->midRange;
				if (vb->x < lightLoc.X-range) continue;
				if (vb->x > lightLoc.X+range) continue;
				if (vb->y < lightLoc.Y-range) continue;
				if (vb->y > lightLoc.Y+range) continue;
				Real dist = lightDirection.Length();
				if (dist >= range) continue;
				if (midRange < 0.1) continue;
				factor = 1.0f - (dist - midRange) / (range - midRange);
				factor = WWMath::Clamp(factor,0.0f,1.0f);
			}
			break;
		case LightClass::DIRECTIONAL:
			lightDirection = pLight->direction;
			factor = 1.0;
			break;
		};
		lightDirection.Normalize();
		Vector3 lightRay(-lightDirection.X, -lightDirection.Y, -lightDirection.Z);
		shade = Vector3::Dot_Product(lightRay, *normal);
		shade *= factor;
		const Vector3 &diffuse = pLight->diffuse;
		const Vector3 &ambient = pLight->ambient;
		if (shade > 1.0) shade = 1.0;
		if(shade < 0.0f) shade = 0.0f;
		shadeR += shade*diffuse.X;
		shadeG += shade*diffuse.Y;
		shadeB += shade*diffuse.Z;
		shadeR += factor*ambient.X;
		shadeG += factor*ambient.Y;
		shadeB += factor*ambient.Z;
	}
	// Add in global diffuse value.
	const RGBColor *terrainDiffuse;
	for (Int lightIndex=0; lightIndex < TheGlobalData->m_numGlobalLights; lightIndex++)
	{
		shade = Vector3::Dot_Product(light[lightIndex], *normal);
		if (shade > 1.0) shade = 1.0;
		if(shade < 0.0f) shade = 0.0f;
		terrainDiffuse=&TheGlobalData->m_terrainDiffuse[lightIndex];
		shadeR += shade*terrainDiffuse->red;
		shadeG += shade*terrainDiffuse->green;
		shadeB += shade*terrainDiffuse->blue;
	}

	if (shadeR > 1.0) shadeR = 1.0;
	if(shadeR < 0.0f) shadeR = 0.0f;
	if (shadeG > 1.0) shadeG = 1.0;
	if(shadeG < 0.0f) shadeG = 0.0f;
	if (shadeB > 1.0) shadeB = 1.0;
	if(shadeB < 0.0f) shadeB = 0.0f;

	if (m_useDepthFade && vb->z <= TheGlobalData->m_waterPositionZ)
	{	//height is below water level
		float depthScale = (1.4f - vb->z)/TheGlobalData->m_waterPositionZ;
		shadeR *= 1.0f - depthScale * (1.0f-m_depthFade.X);
		shadeG *= 1.0f - depthScale * (1.0f-m_depthFade.Y);
		shadeB *= 1.0f - depthScale * (1.0f-m_depthFade.Z);
	}

	shadeR*=255.0f;
	shadeG*=255.0f;
	shadeB*=255.0f;
	vb->diffuse = REAL_TO_INT(shadeB) | (REAL_TO_INT(shadeG) << 8) | (REAL_TO_INT(shadeR) << 16) | ((Int)alpha << 24);
#endif
}

//=============================================================================
// BaseHeightMapRenderObjClass::updateMacroTexture
//=============================================================================
/** Updates the macro noise/lightmap texture (pass 3) */
//=============================================================================
void BaseHeightMapRenderObjClass::updateMacroTexture(AsciiString textureName)
{
	m_macroTextureName = textureName;
	// Release texture.
	REF_PTR_RELEASE(m_stageThreeTexture);
	// Reallocate texture.
	m_stageThreeTexture=NEW LightMapTerrainTextureClass(m_macroTextureName);
}

//=============================================================================
// BaseHeightMapRenderObjClass::reset
//=============================================================================
/** Updates the macro noise/lightmap texture (pass 3) */
//=============================================================================
// GX-SIMID-BEGIN the simulation reads this - resources/gitinfo/simsourcedigest_watcher.cmake
void BaseHeightMapRenderObjClass::reset()
{
	if (m_treeBuffer) {
		m_treeBuffer->clearAllTrees();
	}
	if (m_propBuffer) {
		m_propBuffer->clearAllProps();
	}
	clearAllScorches();
#ifdef DO_ROADS
	if (m_roadBuffer) {
		m_roadBuffer->clearAllRoads();
	}
#endif
	if (m_bridgeBuffer) {
		m_bridgeBuffer->clearAllBridges();
	}

	if (m_bibBuffer) {
		m_bibBuffer->clearAllBibs();
	}

	m_showAsVisibleCliff.clear();

	if (m_shroud)
	{	m_shroud->reset();
		m_shroud->setBorderShroudLevel((W3DShroudLevel)TheGlobalData->m_shroudAlpha);	//assume border is always black at start.
	}
}
// GX-SIMID-END

//=============================================================================
// BaseHeightMapRenderObjClass::Cast_Ray
//=============================================================================
/** Return intersection of a ray with the heightmap mesh.
This is a quick version that just checks every polygon inside
a 2D bounding rectangle of the ray projected onto the height map plane.
For most of our view-picking cases the ray is almost perpendicular to the
map plane so this is very quick (small bounding box).  But it can become slow
for arbitrary rays such as those used in AI visibility checks(2 units on
opposite corners of the map would check every polygon in the map).
*/
/** @todo: Ray intersection needs to be optimized with some sort of grid-tracing
(ala line drawing).  We should also try making the search in a front->back order
relative to the ray so we can early exit as soon as we have a hit.
*/
// TheSuperHackers @fix The ray cast can now correctly collide with the initial
// hit boxes even if the ray starts inside of it and no longer falls back to an
// infinitely large search region if the initial boxes cannot be collided with.
//=============================================================================
bool BaseHeightMapRenderObjClass::Cast_Ray(RayCollisionTestClass & raytest)
{
	if (!m_map)
		return false;	//need valid pointer to heightmap samples
	const Real heightScale = m_map->getHeightScale();	// GeneralsX @feature the map's own height scale

	TriClass tri;
	Bool hit = false;
	Int X,Y;
	Vector3 normal,P0,P1,P2,P3;
	P0.Set(FLT_MAX, FLT_MAX, FLT_MAX); // Set initial bogus value
	P1.Set(FLT_MAX, FLT_MAX, FLT_MAX); // Set initial bogus value
	Int P0HitCount = 0;
	Int P1HitCount = 0;

	//Clip ray to extents of height map
	AABoxClass hbox;
	LineSegClass lineseg,lineseg2;
	CastResultStruct	result;
	Int startCellX = 0;
	Int startCellY = 0;
	Int endCellX = 0;
	Int endCellY = 0;
	const Int borderSize = m_map->getBorderSizeInline();
	const Int overhang = 2*VERTEX_BUFFER_TILE_LENGTH + borderSize; // Allow picking past the edge for scrolling & objects.

	// The initial hit boxes are very rough and are only meant to narrow the search before the triangle intersection.
	const Real mapMinHeight = MAP_HEIGHT_SCALE * (m_map->getMinSample() - 1.0f);
	const Real mapMaxHeight = MAP_HEIGHT_SCALE * (m_map->getMaxSample() + 1.0f);
	const Vector3 minPt(MAP_XY_FACTOR*(-overhang), MAP_XY_FACTOR*(-overhang), mapMinHeight);
	const Vector3 maxPt(MAP_XY_FACTOR*(m_map->getXExtent()+overhang), MAP_XY_FACTOR*(m_map->getYExtent()+overhang), mapMaxHeight);
	const MinMaxAABoxClass mmbox(minPt, maxPt);
	hbox.Init(mmbox);

	lineseg=raytest.Ray;

	Int terrainIntersectionIteration = 0;
	for (; ; ++terrainIntersectionIteration) {
		//find intersection point of ray and terrain bounding box
		result.Reset();
		result.ComputeContactPoint=true;
		Bool newP0 = false;
		Bool newP1 = false;

		if (CollisionMath::Collide(lineseg,hbox,&result))
		{
			newP0 = P0 != result.ContactPoint;
			P0 = result.ContactPoint;	//make intersection point the new start of the ray.
			++P0HitCount;

			//reverse direction of original ray and clip again to extent of heightmap
			result.Fraction=1.0f;	//reset the result
			result.StartBad=false;
			lineseg2.Set(lineseg.Get_P1(),lineseg.Get_P0());	//reverse line segment
			if (CollisionMath::Collide(lineseg2,hbox,&result))
			{
				newP1 = P1 != result.ContactPoint;
				P1 = result.ContactPoint;	//make intersection point the new end point of ray
				++P1HitCount;
			}
		}

		// Has not even hit the first hit box?
		if (P0HitCount == 0 || P1HitCount == 0)
			return false;

		// Has no new hit points?
		if (!newP0 && !newP1)
			break;

		// Take the 2D bounding box of ray and check heights
		// inside this box for intersection.
		if (P0.X > P1.X) {	//flip start/end points
			startCellX = REAL_TO_INT_FLOOR(P1.X/MAP_XY_FACTOR);
			endCellX = REAL_TO_INT_CEIL(P0.X/MAP_XY_FACTOR);
		}	else {
			startCellX = REAL_TO_INT_FLOOR(P0.X/MAP_XY_FACTOR);
			endCellX = REAL_TO_INT_CEIL(P1.X/MAP_XY_FACTOR);
		}
		if (P0.Y > P1.Y) {	//flip start/end points
			startCellY = REAL_TO_INT_FLOOR(P1.Y/MAP_XY_FACTOR);
			endCellY = REAL_TO_INT_CEIL(P0.Y/MAP_XY_FACTOR);
		}	else {
			startCellY = REAL_TO_INT_FLOOR(P0.Y/MAP_XY_FACTOR);
			endCellY = REAL_TO_INT_CEIL(P1.Y/MAP_XY_FACTOR);
		}

		// Stop narrowing after the third iteration
		if (terrainIntersectionIteration == 2)
			break;

		Int i, j;
		Real minHt = K_HEIGHT_SAMPLE_CEILING;
		Real maxHt = -K_HEIGHT_SAMPLE_CEILING;

		for (j=startCellY; j<=endCellY; j++) {
			for (i=startCellX; i<=endCellX; i++) {
				Real cur = getClipHeight(i+borderSize,j+borderSize);
				if (cur<minHt) minHt = cur;
				if (maxHt<cur) maxHt = cur;
			}
		}
		Vector3 minPt(MAP_XY_FACTOR*(startCellX-1), MAP_XY_FACTOR*(startCellY-1), heightScale*(minHt-1));
		Vector3 maxPt(MAP_XY_FACTOR*(endCellX+1), MAP_XY_FACTOR*(endCellY+1), heightScale*(maxHt+1));
		MinMaxAABoxClass mmbox(minPt, maxPt);
		hbox.Init(mmbox);
	}

	raytest.Result->ComputeContactPoint=true;	//tell CollisionMath that we need point.

	// Adjust indexes into the bordered height map.

	startCellX += borderSize;
	endCellX += borderSize;
	startCellY += borderSize;
	endCellY += borderSize;

	Int offset;
	for (offset = 1; offset < 5; offset *= 3) {
		for (Y=startCellY-offset; Y<=endCellY+offset; Y++) {
			for (X=startCellX-offset; X<=endCellX+offset; X++) {
				//test the 2 triangles in this cell
				//	3-----2
				//  |    /|
				//  |  /  |
				//	|/    |
				//  0-----1

				//bottom triangle first
				P0.X=ADJUST_FROM_INDEX_TO_REAL(X);
				P0.Y=ADJUST_FROM_INDEX_TO_REAL(Y);
				P0.Z=heightScale*(float)getClipHeight(X, Y);

				P1.X=ADJUST_FROM_INDEX_TO_REAL(X+1);
				P1.Y=ADJUST_FROM_INDEX_TO_REAL(Y);
				P1.Z=heightScale*(float)getClipHeight(X+1, Y);

				P2.X=ADJUST_FROM_INDEX_TO_REAL(X+1);
				P2.Y=ADJUST_FROM_INDEX_TO_REAL(Y+1);
				P2.Z=heightScale*(float)getClipHeight(X+1, Y+1);

				P3.X=ADJUST_FROM_INDEX_TO_REAL(X);
				P3.Y=ADJUST_FROM_INDEX_TO_REAL(Y+1);
				P3.Z=heightScale*(float)getClipHeight(X, Y+1);


				tri.V[0] = &P0;
				tri.V[1] = &P1;
				tri.V[2] = &P2;

				tri.N = &normal;

				tri.Compute_Normal();

				hit = hit || (Bool)CollisionMath::Collide(raytest.Ray, tri, raytest.Result);

				if (raytest.Result->StartBad)
					return true;

				//top triangle
				tri.V[0] = &P2;
				tri.V[1] = &P3;
				tri.V[2] = &P0;

				tri.N = &normal;

				tri.Compute_Normal();

				hit = hit || (Bool)CollisionMath::Collide(raytest.Ray, tri, raytest.Result);

				if (hit)
					raytest.Result->SurfaceType = SURFACE_TYPE_DEFAULT;	///@todo: WW3D uses this to return dirt, grass, etc.  Do we need this?
			}
			// Don't break.  It is possible to intersect 2 triangles, and the second is closer. if (hit) break;
		}
		// Don't break.  It is possible to intersect 2 triangles, and the second is closer. if (hit) break;
	}
	return hit;
}

//=============================================================================
// BaseHeightMapRenderObjClass::getHeightMapHeight
//=============================================================================
/** return the height and normal of the triangle plane containing given location within heightmap. */
//=============================================================================
// GX-SIMID-BEGIN the simulation reads this - resources/gitinfo/simsourcedigest_watcher.cmake
#if RTS_ZEROHOUR
// GeneralsX @performance perf32 sprint-3 09/11/2026 The body is sampleHeight's, unchanged; this member hands it the maps it always
// read. The simulation calls sampleHeight itself with the logic height map (W3DTerrainLogic), never through this object.
Real BaseHeightMapRenderObjClass::getHeightMapHeight(Real x, Real y, Coord3D* normal) const
{
	return sampleHeight(TheTerrainVisual?TheTerrainVisual->getLogicHeightMap():m_map, m_map, x, y, normal);
}

Real BaseHeightMapRenderObjClass::sampleHeight(WorldHeightMap *logicHeightMap, WorldHeightMap *clipMap, Real x, Real y, Coord3D* normal)
#else
Real BaseHeightMapRenderObjClass::getHeightMapHeight(Real x, Real y, Coord3D* normal) const
#endif
{
#if !RTS_ZEROHOUR

  // SORRY, KIDS
  // Had to make this function logic safe, so,
  // even though this is a renderObject, and is thus classified as client-side
  // it is responsible for reporting height map heights (for reasons I can't say)
  // but to do so safely, I a going to pass it the logical heighmap from the W3dTerrainVisual
  // yes another nosequiter. Ugh!

  // M Lorenzen

  // by doing it this way the compiler won't call getLogicHeightMap twice...
  WorldHeightMap *logicHeightMap = TheTerrainVisual?TheTerrainVisual->getLogicHeightMap():m_map;
#endif
#line 941	// GeneralsX perf32: __LINE__ keeps its retail value below this Zero Hour block

  if ( !logicHeightMap )
  {
		if (normal)
		{
			// return a default normal pointing up
			normal->x = 0.0f;
			normal->y = 0.0f;
			normal->z = 1.0f;
		}
		return 0;
  }


	float height;
	const Real heightScale = logicHeightMap->getHeightScale();	// GeneralsX @feature the map's own scale (k = 1: MAP_HEIGHT_SCALE)

	//	3-----2
	//  |    /|
	//  |  /  |
	//	|/    |
	//  0-----1
	//Find surrounding grid points

	const Real MAP_XY_FACTOR_INV = 1.0f / MAP_XY_FACTOR;

	float xdiv = x * MAP_XY_FACTOR_INV;
	float ydiv = y * MAP_XY_FACTOR_INV;

	float ixf = FAST_REAL_FLOOR(xdiv);
	float iyf = FAST_REAL_FLOOR(ydiv);

	float fx = xdiv - ixf; //get fraction
	float fy = ydiv - iyf; //get fraction

	// since ixf & iyf are already floor'ed, we can use the fastest f->i conversion we have...
	Int	ix = fast_float2long_round(ixf) + logicHeightMap->getBorderSizeInline();
	Int	iy = fast_float2long_round(iyf) + logicHeightMap->getBorderSizeInline();
	Int xExtent = logicHeightMap->getXExtent();

	// Check for extent-3, not extent-1: we go into the next row/column of data for smoothed triangle points, so extent-1
	// goes off the end...
	if (ix > (xExtent-3) || iy > (logicHeightMap->getYExtent()-3) || iy < 1 || ix < 1)
	{
		// sample point is not on the heightmap
		if (normal)
		{
			// return a default normal pointing up
			normal->x = 0.0f;
			normal->y = 0.0f;
			normal->z = 1.0f;
		}
#if RTS_ZEROHOUR
		return getClipHeight(clipMap, ix, iy) * heightScale;
#else
#line 993	// GeneralsX perf32: __LINE__ keeps its retail value below this Zero Hour block
		return getClipHeight(ix, iy) * heightScale;
#endif
#line 994	// GeneralsX perf32: __LINE__ keeps its retail value below this Zero Hour block
	}

	const HeightSample* data = logicHeightMap->getDataPtr();
	int idx = ix + iy*xExtent;
	float p0 = data[idx];
	float p2 = data[idx + xExtent + 1];
	if (fy > fx) // test if we are in the upper triangle
	{
		float p3 = data[idx + xExtent];
		height = (p3 + (1.0f-fy)*(p0-p3) + fx*(p2-p3)) * heightScale;
	}
	else
	{
		// we are in the lower triangle
		float p1 = data[idx + 1];
		height = (p1 + fy*(p2-p1) + (1.0f-fx)*(p0-p1)) * heightScale;
	}

//  DEBUG_ASSERTCRASH( height < 30, ("SOMEBODY THINKS THE CLIENT HEIGHTMAP IS GOOD ENOUGH FOR LOGIC SAMPLING."));

	if (normal) {
		//		9		  8
		//
		//10	3-----2		7
		//	  |    /|
		//	  |  /  |
		//		|/    |
		//11	0-----1		6
		//
		//		4			5
		//Find surrounding grid points for smoothed normals.
 		int idx4 = ix + (iy-1)*xExtent;
 		int idx0 = ix + iy*xExtent;
 		int idx3 = ix + iy*xExtent+xExtent;
		int idx9 = ix + (iy+2)*xExtent;
		HeightSample d0, d1, d2, d3, d4, d5, d6, d7, d8, d9, d10, d11;
		d0 = data[idx0];
		d1 = data[idx0+1];
		d2 = data[idx3+1];
		d3 = data[idx3];
		d4 = data[idx4];
		d5 = data[idx4+1];
		d6 = data[idx0+2];
		d7 = data[idx3+2];
		d8 = data[idx9+1];
		d9 = data[idx9];
		d10 = data[idx3-1];
		d11 = data[idx0-1];

		Real deltaZ_X0 = d1-d11;
		Real deltaZ_X1 = d6-d0;
		Real deltaZ_X2 = d7-d3;
		Real deltaZ_X3 = d6-d0;

		Real deltaZ_Y0 = d3-d4;
		Real deltaZ_Y1 = d2-d5;
		Real deltaZ_Y2 = d8-d1;
		Real deltaZ_Y3 = d9-d0;

		// Interpolate to get the smoothed valued.
		Real deltaZ_X_Left = deltaZ_X0*(1.0f-fx) + fx*deltaZ_X3;
		Real deltaZ_X_Right = deltaZ_X1*(1.0f-fx) + fx*deltaZ_X2;
		Real deltaZ_X = deltaZ_X_Left*(1.0-fy) + fy*deltaZ_X_Right;

		Real deltaZ_Y_Left = deltaZ_Y0*(1.0f-fx) + fx*deltaZ_Y3;
		Real deltaZ_Y_Right = deltaZ_Y1*(1.0f-fx) + fx*deltaZ_Y2;
		Real deltaZ_Y = deltaZ_Y_Left*(1.0-fy) + fy*deltaZ_Y_Right;



			Vector3 l2r, n2f, normalAtTexel;
			l2r.Set(2*MAP_XY_FACTOR/heightScale, 0, deltaZ_X);
			n2f.Set(0, 2*MAP_XY_FACTOR/heightScale, deltaZ_Y);
			Vector3::Normalized_Cross_Product(l2r,n2f, &normalAtTexel);
			normal->x = normalAtTexel.X;
			normal->y = normalAtTexel.Y;
			normal->z = normalAtTexel.Z;

	}


	return height;
}
// GX-SIMID-END

//=============================================================================
// GX-SIMID-BEGIN the simulation reads this - resources/gitinfo/simsourcedigest_watcher.cmake
#if RTS_ZEROHOUR
// GeneralsX @performance perf32 sprint-3 09/11/2026 The body is sampleClearLineOfSight's, unchanged but for the maps and the
// maximum height it reads, which this member hands in as it always read them. The simulation passes the logic height map and
// TerrainLogic's own maximum (W3DTerrainLogic): the result is the same for any maximum at or above the highest sample, because the
// early exit it guards only stops a walk that can no longer fail (heights only ever go down after the load).
Bool BaseHeightMapRenderObjClass::isClearLineOfSight(const Coord3D& pos, const Coord3D& posOther) const
{
	if (m_map == nullptr)
		return false;	// doh. should not happen.

	return sampleClearLineOfSight(TheTerrainVisual?TheTerrainVisual->getLogicHeightMap():m_map, m_map, getMaxHeight(), pos, posOther);
}

Bool BaseHeightMapRenderObjClass::sampleClearLineOfSight(WorldHeightMap *logicHeightMap, WorldHeightMap *clipMap, Real maxHeight,
	const Coord3D& pos, const Coord3D& posOther)
#else
Bool BaseHeightMapRenderObjClass::isClearLineOfSight(const Coord3D& pos, const Coord3D& posOther) const
#endif
{
#if !RTS_ZEROHOUR
	if (m_map == nullptr)
		return false;	// doh. should not happen.

  WorldHeightMap *logicHeightMap = TheTerrainVisual?TheTerrainVisual->getLogicHeightMap():m_map;
#endif
#line 1087	// GeneralsX perf32: __LINE__ keeps its retail value below this Zero Hour block

#define DO_BRESENHAM
#ifdef DO_BRESENHAM
#if RTS_ZEROHOUR
	(void)clipMap;	// the walk stops at the map's edge: only the sampled path below clips
#endif
#line 1090	// GeneralsX perf32: __LINE__ keeps its retail value below this Zero Hour block

	/*
		this is WAY faster, though not quite as accurate... however, the inaccuracy
		is pretty minimal, so we really should force other code to live with it. (srj)
	*/
	const Real MAP_XY_FACTOR_INV = 1.0f / MAP_XY_FACTOR;

	Int borderSize = logicHeightMap->getBorderSizeInline();
	const Real heightScale = logicHeightMap->getHeightScale();	// GeneralsX @feature the map's own scale
	Int start_x = REAL_TO_INT_FLOOR(pos.x * MAP_XY_FACTOR_INV) + borderSize;
	Int start_y = REAL_TO_INT_FLOOR(pos.y * MAP_XY_FACTOR_INV) + borderSize;
	Int end_x = REAL_TO_INT_FLOOR(posOther.x * MAP_XY_FACTOR_INV) + borderSize;
	Int end_y = REAL_TO_INT_FLOOR(posOther.y * MAP_XY_FACTOR_INV) + borderSize;
	Int delta_x = abs(end_x - start_x);			// The difference between the x's
	Int delta_y = abs(end_y - start_y);			// The difference between the y's
	Int x = start_x;												// Start x off at the first pixel
	Int y = start_y;												// Start y off at the first pixel

	Int xinc1, xinc2;
	if (end_x >= start_x)								// The x-values are increasing
	{
		xinc1 = 1;
		xinc2 = 1;
	}
	else																// The x-values are decreasing
	{
		xinc1 = -1;
		xinc2 = -1;
	}

	Int yinc1, yinc2;
	if (end_y >= start_y)               // The y-values are increasing
	{
		yinc1 = 1;
		yinc2 = 1;
	}
	else																// The y-values are decreasing
	{
		yinc1 = -1;
		yinc2 = -1;
	}

	Int den, num, numadd, numpixels;

	Bool checkY = true;
	if (delta_x >= delta_y)							// There is at least one x-value for every y-value
	{
		xinc1 = 0;												// Don't change the x when numerator >= denominator
		yinc2 = 0;												// Don't change the y for every iteration
		den = delta_x;
		num = delta_x / 2;
		numadd = delta_y;
		numpixels = delta_x;							// There are more x-values than y-values
	}
	else																// There is at least one y-value for every x-value
	{
		checkY = false;
		xinc2 = 0;												// Don't change the x for every iteration
		yinc1 = 0;												// Don't change the y when numerator >= denominator
		den = delta_y;
		num = delta_y / 2;
		numadd = delta_x;
		numpixels = delta_y;							// There are more y-values than x-values
	}

	Real nsInv = 1.0f / numpixels;
	Real z = pos.z;
	Real dz = posOther.z - z;
	Real zinc = dz * nsInv;

	Bool result = true;
	const HeightSample* data = logicHeightMap->getDataPtr();
	Int xExtent = logicHeightMap->getXExtent();
	Int yExtent = logicHeightMap->getYExtent();
	for (Int curpixel = 0; curpixel < numpixels; curpixel++)
	{
		if (x < 0 ||
				y < 0 ||
				x >= xExtent-1 ||
				y >= yExtent-1)
		{
			// once we go off the map, we're done
			break;
		}

		Int idx = x + y*xExtent;
		float height = data[idx];
		height = MAX(height, (float)data[idx + 1]);
		height = MAX(height, (float)data[idx + xExtent]);
		height = MAX(height, (float)data[idx + xExtent + 1]);
		// @fix Convert raw heightmap byte to world-space Z before comparing with LOS line.
		// Without this, raw values (0-255) are compared against world Z, breaking LOS.
		height *= heightScale;
		// if terrainHeight > z, we can't see, so punt.
		// add a little fudge to account for slop.
		const Real LOS_FUDGE = 0.5f;
		if (height > z + LOS_FUDGE)
		{
			result = false;
			break;
		}

		// we're above the max height of the terrain and still looking up, so we're done.
		// (don't bother for reverse test, since that doesn't generally happen)
#if RTS_ZEROHOUR
		if (z >= maxHeight && zinc > 0.0f)
#else
#line 1194	// GeneralsX perf32: __LINE__ keeps its retail value below this Zero Hour block
		if (z >= getMaxHeight() && zinc > 0.0f)
#endif
#line 1195	// GeneralsX perf32: __LINE__ keeps its retail value below this Zero Hour block
		{
			break;
		}

		z += zinc;

		// continue with the maintenance.
		num += numadd;										// Increase the numerator by the top of the fraction
		if (num >= den)										// Check if numerator >= denominator
		{
			num -= den;											// Calculate the new numerator value
			x += xinc1;											// Change the x as appropriate
			y += yinc1;											// Change the y as appropriate
		}
		x += xinc2;												// Change the x as appropriate
		y += yinc2;												// Change the y as appropriate
	}

	return result;

#else

	// walk a line from obj to objOther and
	// find the highest point in between 'em. while
	// we're doing this, also estimate the point on the
	// line at the same x,y as the high-terrain-point.

	Real fx = pos.x;
	Real fy = pos.y;
	Real fz = pos.z;
	Real fdx = posOther.x - fx;
	Real fdy = posOther.y - fy;
	Real fdz = posOther.z - fz;

	// What's the largest step size that will be accurate enough?
	// Currently we use a step size of about 2 "feet", which
	// seems acceptable accuracy. If performance here is inadequate,
	// we can try increasing the step size, but be sure to retest
	// accuracy.
	Real len = ceilf(sqrtf(fdx*fdx + fdy*fdy));
	const Real STEP_LEN = 2.0f;
	Int numSteps = REAL_TO_INT_CEIL(len / STEP_LEN);
	if (numSteps < 1) numSteps = 1;
	Real fnsInv = 1.0f / numSteps;
	Real fxinc = fdx * fnsInv;
	Real fyinc = fdy * fnsInv;
	Real fzinc = fdz * fnsInv;
	while (numSteps--)
	{
#if RTS_ZEROHOUR
		Real terrainHeight = sampleHeight( logicHeightMap, clipMap, fx, fy, nullptr );
#else
#line 1244	// GeneralsX perf32: __LINE__ keeps its retail value below this Zero Hour block
		Real terrainHeight = getHeightMapHeight( fx, fy, nullptr );
#endif
#line 1245	// GeneralsX perf32: __LINE__ keeps its retail value below this Zero Hour block

		// if terrainHeight > fz, we can't see, so punt.
		// add a little fudge to account for slop.
		const Real LOS_FUDGE = 0.5f;
		if (terrainHeight > fz + LOS_FUDGE)
		{
			return false;
		}

		// we're above the max height of the terrain and still looking up, so we're done.
		// (don't bother for reverse test, since that doesn't generally happen)
#if RTS_ZEROHOUR
		if (fz >= maxHeight && fzinc > 0.0f)
#else
#line 1256	// GeneralsX perf32: __LINE__ keeps its retail value below this Zero Hour block
		if (fz >= getMaxHeight() && fzinc > 0.0f)
#endif
#line 1257	// GeneralsX perf32: __LINE__ keeps its retail value below this Zero Hour block
		{
			return true;
		}

		fx += fxinc;
		fy += fyinc;
		fz += fzinc;

	}

	return true;
#endif
}
// GX-SIMID-END

//=============================================================================
// BaseHeightMapRenderObjClass::getMaxCellHeight
//=============================================================================
/** Returns maximum height of the 4 corners containing the given point */
//=============================================================================
Real BaseHeightMapRenderObjClass::getMaxCellHeight(Real x, Real y) const
{
	float p0,p1,p2,p3;
	float height;

	//	3-----2
	//  |    /|
	//  |  /  |
	//	|/    |
	//  0-----1
	//Find surrounding grid points

	if (m_map == nullptr)
	{	//sample point is not on the heightmap
		return 0.0f;	//return default height
	}

  WorldHeightMap *logicHeightMap = TheTerrainVisual?TheTerrainVisual->getLogicHeightMap():m_map;


	Int offset = 1;
	Int iX = x/MAP_XY_FACTOR;
	Int iY = y/MAP_XY_FACTOR;
	iX += logicHeightMap->getBorderSizeInline();
	iY += logicHeightMap->getBorderSizeInline();
	if (iX<0) iX = 0;
	if (iY<0) iY = 0;
	if (iX >= (logicHeightMap->getXExtent()-1)) {
		iX = logicHeightMap->getXExtent()-2;
	}
	if (iY >= (logicHeightMap->getYExtent()-1)) {
		iY = logicHeightMap->getYExtent()-2;
	}
	const HeightSample *data = logicHeightMap->getDataPtr();
	p0=data[iX+iY*logicHeightMap->getXExtent()]*MAP_HEIGHT_SCALE;
	p1=data[(iX+offset)+iY*logicHeightMap->getXExtent()]*MAP_HEIGHT_SCALE;
	p2=data[(iX+offset)+(iY+offset)*logicHeightMap->getXExtent()]*MAP_HEIGHT_SCALE;
	p3=data[iX+(iY+offset)*logicHeightMap->getXExtent()]*MAP_HEIGHT_SCALE;

	height=p0;
	// GeneralsX: Replace __max with MAX (fighter19 pattern)
	height=MAX(height,p1);
	height=MAX(height,p2);
	height=MAX(height,p3);

	return height;
}

//=============================================================================
// BaseHeightMapRenderObjClass::isCliffCell
//=============================================================================
/** Returns true if the cell containing the point is a cliff cell */
//=============================================================================
// GX-SIMID-BEGIN the simulation reads this - resources/gitinfo/simsourcedigest_watcher.cmake
Bool BaseHeightMapRenderObjClass::isCliffCell(Real x, Real y)
{

	if (m_map == nullptr)
	{	//sample point is not on the heightmap
		return false;
	}

#if RTS_ZEROHOUR
	// GeneralsX @performance perf32 sprint-3 09/11/2026 The rest is sampleCliffCell's, unchanged (W3DTerrainLogic calls it directly).
	return sampleCliffCell(TheTerrainVisual?TheTerrainVisual->getLogicHeightMap():m_map, x, y);
}

Bool BaseHeightMapRenderObjClass::sampleCliffCell(WorldHeightMap *logicHeightMap, Real x, Real y)
{
#else
#line 1339	// GeneralsX perf32: __LINE__ keeps its retail value below this Zero Hour block
  WorldHeightMap *logicHeightMap = TheTerrainVisual?TheTerrainVisual->getLogicHeightMap():m_map;
#endif
#line 1340	// GeneralsX perf32: __LINE__ keeps its retail value below this Zero Hour block

	Int iX = x/MAP_XY_FACTOR;
	Int iY = y/MAP_XY_FACTOR;
	iX += logicHeightMap->getBorderSizeInline();
	iY += logicHeightMap->getBorderSizeInline();
	if (iX<0) iX = 0;
	if (iY<0) iY = 0;
	if (iX >= (logicHeightMap->getXExtent()-1)) {
		iX = logicHeightMap->getXExtent()-2;
	}
	if (iY >= (logicHeightMap->getYExtent()-1)) {
		iY = logicHeightMap->getYExtent()-2;
	}
	return logicHeightMap->getCliffState(iX, iY);
}
// GX-SIMID-END

//=============================================================================
//=============================================================================
Bool BaseHeightMapRenderObjClass::showAsVisibleCliff(Int xIndex, Int yIndex) const
{
	if (m_map == nullptr)
	{
		return false;
	}

	Int xSize = m_map->getXExtent();

	return m_showAsVisibleCliff[xIndex + yIndex * xSize];
}

//=============================================================================
//=============================================================================
Bool BaseHeightMapRenderObjClass::evaluateAsVisibleCliff(Int xIndex, Int yIndex, Real valuesGreaterThanRad)
{
	// This one never changes, so don't bother recomputing it.
	static const Real distance[4] =
	{
		0.0f,
		1.0 * MAP_XY_FACTOR,
		sqrt(2.0f) * MAP_XY_FACTOR,
		1.0 * MAP_XY_FACTOR,
	};

	// Note: getHeight will protect us from going out of bounds by returning 0 if we give it
	// a value outside of its bounds.
	HeightSample bytes[4] =
	{
		m_map->getHeight(xIndex + 0, yIndex + 0),
		m_map->getHeight(xIndex + 1, yIndex + 0),
		m_map->getHeight(xIndex + 1, yIndex + 1),
		m_map->getHeight(xIndex + 0, yIndex + 1),
	};

	Real heights[4] =
	{
		INT_TO_REAL(bytes[0]) * m_map->getHeightScale(),
		INT_TO_REAL(bytes[1]) * m_map->getHeightScale(),
		INT_TO_REAL(bytes[2]) * m_map->getHeightScale(),
		INT_TO_REAL(bytes[3]) * m_map->getHeightScale(),
	};

	Bool anyImpassable = FALSE;

	for (Int i = 1; i < 4 && !anyImpassable; ++i) {
		if (fabs((heights[i] - heights[0]) / distance[i]) > valuesGreaterThanRad) {
			anyImpassable = TRUE;
		}
	}

	return anyImpassable;
}

//=============================================================================
// BaseHeightMapRenderObjClass::Get_Obj_Space_Bounding_Sphere
//=============================================================================
/** WW3D method that returns object bounding sphere used in frustum culling*/
//=============================================================================
void BaseHeightMapRenderObjClass::Get_Obj_Space_Bounding_Sphere(SphereClass & sphere) const
{
	Int x = 0; Int y = 0;
	if (m_map) {
		x = m_map->getXExtent();
		y = m_map->getYExtent();
	}
	Vector3	ObjSpaceCenter((float)x*0.5f*MAP_XY_FACTOR,(float)y*0.5f*MAP_XY_FACTOR,(float)m_minHeight+(m_maxHeight-m_minHeight)*0.5f);
	float length = ObjSpaceCenter.Length();

	if (m_map) {
		ObjSpaceCenter.X += m_map->getDrawOrgX()*MAP_XY_FACTOR;
		ObjSpaceCenter.Y += m_map->getDrawOrgY()*MAP_XY_FACTOR;
	}
	sphere.Init(ObjSpaceCenter, length);
}

//=============================================================================
// BaseHeightMapRenderObjClass::Get_Obj_Space_Bounding_Box
//=============================================================================
/** WW3D method that returns object bounding box used in collision detection*/
//=============================================================================
void BaseHeightMapRenderObjClass::Get_Obj_Space_Bounding_Box(AABoxClass & box) const
{
	Int x = 0; Int y = 0;
	if (m_map) {
		x = m_map->getXExtent();
		y = m_map->getYExtent();
	}
	Vector3	minPt(0,0,m_minHeight);
	Vector3	maxPt((float)x*MAP_XY_FACTOR,(float)y*MAP_XY_FACTOR,(float)m_maxHeight);
	MinMaxAABoxClass minMaxBox(minPt, maxPt);

	box.Init(minMaxBox);
}

//-------------------------------------------------------------------------------------------------
/** Get the 3D extent of the terrain visible through the camera.  Return value
	is false if no part of terrain is visible.  This function returns a worse
	case bounding volume based on lowest/highest points in entire terrain.  It
	does not optimize the volume to heights actually visible.  Unlike some of
	the other methods, this function is guaranteed not to miss any visible
	polygons.  The ignoreMaxHeight flag is used to return a box that uses the
	camera position as the maximum height instead of the terrain - good for getting
	a volume enclosing things that can float above terrain.
 */
//-------------------------------------------------------------------------------------------------
Bool BaseHeightMapRenderObjClass::getMaximumVisibleBox(const FrustumClass &frustum, AABoxClass *box, Bool ignoreMaxHeight)
{
	//create a plane from the lowest point on the terrain
	PlaneClass	groundPlane(Vector3(0,0,1), m_minHeight);

	//clip each side of the view frustum to ground plane
	float clipFraction;
	Vector3 ClippedCorners[8];
	ClippedCorners[0]=frustum.Corners[0];
	for (Int i=0; i<4; i++)
	{	ClippedCorners[i]=frustum.Corners[i];
		if (groundPlane.Compute_Intersection(frustum.Corners[i],frustum.Corners[i+4],&clipFraction) == PlaneClass::INSIDE_SEGMENT)
		{	//edge intersects the terrain
			ClippedCorners[i+4]=frustum.Corners[i]+(frustum.Corners[i+4]-frustum.Corners[i])*clipFraction;
		}
		else
			ClippedCorners[i+4]=frustum.Corners[i+4];
	}

	if (box)
		box->Init(ClippedCorners,8);

	return TRUE;
}

//=============================================================================
// BaseHeightMapRenderObjClass::Class_ID
//=============================================================================
/** returns the class id, so the scene can tell what kind of render object it has. */
//=============================================================================
Int BaseHeightMapRenderObjClass::Class_ID() const
{
	return RenderObjClass::CLASSID_TILEMAP;
}

//=============================================================================
// BaseHeightMapRenderObjClass::Clone
//=============================================================================
/** Not used, but required virtual method. */
//=============================================================================
RenderObjClass *	 BaseHeightMapRenderObjClass::Clone() const
{
	assert(false);
	return nullptr;
}

//=============================================================================
// BaseHeightMapRenderObjClass::loadRoadsAndBridges
//=============================================================================
/** Loads the roads from the map objects. */
//=============================================================================
// GX-SIMID-BEGIN the simulation reads this - resources/gitinfo/simsourcedigest_watcher.cmake
void BaseHeightMapRenderObjClass::loadRoadsAndBridges(W3DTerrainLogic *pTerrainLogic, Bool saveGame)
{
	if (DX8Wrapper::_Get_D3D_Device8() && (DX8Wrapper::_Get_D3D_Device8()->TestCooperativeLevel()) != D3D_OK)
		return;	//device not ready to render anything

#ifdef DO_ROADS
	if (m_roadBuffer) {
		m_roadBuffer->loadRoads();
	}
#endif
	if (m_bridgeBuffer) {
		m_bridgeBuffer->loadBridges(pTerrainLogic, saveGame);
	}
}
// GX-SIMID-END

// ============================================================================
// BaseHeightMapRenderObjClass::worldBuilderUpdateBridgeTowers
// ============================================================================
/** The worldbuilder has it's own method here to update the visual representation
	* of the bridge towers */
// ============================================================================
void BaseHeightMapRenderObjClass::worldBuilderUpdateBridgeTowers( W3DAssetManager *assetManager,
																															SimpleSceneClass *scene )
{

	if( m_bridgeBuffer )
		m_bridgeBuffer->worldBuilderUpdateBridgeTowers( assetManager, scene );

}

void BaseHeightMapRenderObjClass::setShoreLineDetail()
{
	if (!m_map)
		return;

	Int m_mapDX=m_map->getXExtent();
	Int m_mapDY=m_map->getYExtent();

	//Find all shoreline tiles so they can get extra alpha blend
	updateShorelineTiles(0,0,m_mapDX-1,m_mapDY-1,m_map);

	// GeneralsX: And the depth LUT, when the water's opacity cap moved since it was filled: the
	// clearer-water option (W3DDevice/GameClient/Water/GXWaterClearGlue.inl) changes TheWaterTransparency inside a loaded map,
	// both ways, and initHeightData's own refresh runs only at map load. The same test initHeightData uses, so a call that
	// changes nothing (GameLOD's soft-edge toggle) leaves the texture alone.
	// GeneralsX: ... or when RA3 water's ramp went on, off or changed shape at an unchanged cap (GXWaterRA3.h).
	if (TheWaterTransparency->m_minWaterOpacity != m_currentMinWaterOpacity || gxWaterRA3LutKey() != gxRA3LutKeyOf(m_destAlphaTexture))
		initDestAlphaLUT();
}

/** This is an extra pre-process of shoreline data to make it more efficient for runtime culling.  It is not
used by the world builder since it modifies the terrain too frequently.  The function also assumes that updateShoreLineTiles()
was previously called and inserted the tiles in the correctly sorted order.
WARNING!!! Current version assumes we always sort the entire map!  So don't set parameters to partial updates! */
void BaseHeightMapRenderObjClass::recordShoreLineSortInfos()
{
	if (TheGlobalData->m_isWorldBuilder || !m_shoreLineTilePositions || !m_map)
		return;	//we must be in the builder so don't sort.

	//Find how many sortinfos we need.
	Int shoreLineSortInfosSize = m_map->getXExtent()-1;
	Bool shoreLineSortInfosXMajor=TRUE;

	if (shoreLineSortInfosSize <= (m_map->getYExtent()-1))
	{	shoreLineSortInfosSize = m_map->getYExtent()-1;
		shoreLineSortInfosXMajor=FALSE;
	}

	m_shoreLineSortInfosXMajor= shoreLineSortInfosXMajor;

	//Check if we need to allocate memory
	if (!m_shoreLineSortInfos || shoreLineSortInfosSize > m_shoreLineSortInfosSize)
	{
		delete [] m_shoreLineSortInfos;	//old buffer was too small.

		//Find the major map axis (having the most tiles).
		m_shoreLineSortInfosSize = shoreLineSortInfosSize;

		m_shoreLineSortInfos = NEW shoreLineTileSortInfo[m_shoreLineSortInfosSize];
	}

	//Clear the sort infos
	memset(m_shoreLineSortInfos,0,sizeof(shoreLineTileSortInfo)*m_shoreLineSortInfosSize);

	if (m_shoreLineSortInfosXMajor)	//map is wider than taller, so tiles are already sorted by x
	{
		//scan all the tiles and record batches of tiles using same x value.
		m_shoreLineTileSortMaxCoordinate=m_shoreLineTileSortMinCoordinate=(m_shoreLineTilePositions[0].m_xy & 0xffff);
		for (Int i=0; i<m_numShoreLineTiles; i++)
		{
			Int x=(m_shoreLineTilePositions[i].m_xy & 0xffff);

			shoreLineTileSortInfo *sortInfo=&m_shoreLineSortInfos[x];

			if (x > m_shoreLineTileSortMaxCoordinate)
				m_shoreLineTileSortMaxCoordinate=x;

			//find number of tiles in a row using same y coordinate.
			Int j=i+1;
			Int minY,maxY;
			minY=maxY=m_shoreLineTilePositions[i].m_xy >> 16;

			// GeneralsX: the bound test used to come *after* the load, so the run-scan
			// always read m_shoreLineTilePositions[m_numShoreLineTiles] once per call (the last
			// run can only end by reaching the tile count).  m_shoreLineTilePositions is grown in
			// 512-tile steps from 4096 and only when the count has already caught up with the
			// capacity, so whenever the map's tile count lands exactly on 4096/4608/... that read
			// is off the end of the heap block.  Test j first and let && short-circuit.
			while (j < m_numShoreLineTiles && (m_shoreLineTilePositions[j].m_xy & 0xffff) == x)
			{	//keep track of highest y coordinate.
				Int y = m_shoreLineTilePositions[j].m_xy >> 16;
				if (y > maxY)
					maxY=y;
				j++;
			}

			sortInfo->tileStartIndex=i;
			sortInfo->numTiles=j-i;
			sortInfo->minTileCoordinate=minY;
			sortInfo->maxTileCoordinate=maxY;
			i += sortInfo->numTiles-1;	//skip tiles we just scanned.
		}
	}
	else	//map is taller than wider so tiles are already sorted by y
	{
		//scan all the tiles and record batches of tiles using same y value.
		m_shoreLineTileSortMaxCoordinate=m_shoreLineTileSortMinCoordinate=(m_shoreLineTilePositions[0].m_xy >> 16);
		for (Int i=0; i<m_numShoreLineTiles; i++)
		{
			Int y=(m_shoreLineTilePositions[i].m_xy >> 16);

			shoreLineTileSortInfo *sortInfo=&m_shoreLineSortInfos[y];

			if (y > m_shoreLineTileSortMaxCoordinate)
				m_shoreLineTileSortMaxCoordinate=y;

			//find number of tiles in a row using same y coordinate.
			Int j=i+1;
			Int minX,maxX;
			minX=maxX=m_shoreLineTilePositions[i].m_xy & 0xffff;

			// GeneralsX: same read-before-bound-test as in the x-major branch above -
			// the load at index j ran before j was compared against m_numShoreLineTiles, walking
			// one shoreLineTileInfo past the end of the allocation on maps whose tile count is an
			// exact multiple of the 512-tile growth step.  Test j first and let && short-circuit.
			while (j < m_numShoreLineTiles && (m_shoreLineTilePositions[j].m_xy >> 16) == y)
			{	//keep track of highest x coordinate.
				Int x = m_shoreLineTilePositions[j].m_xy & 0xffff;
				if (x > maxX)
					maxX=x;
				j++;
			}

			sortInfo->tileStartIndex=i;
			sortInfo->numTiles=j-i;
			sortInfo->minTileCoordinate=minX;
			sortInfo->maxTileCoordinate=maxX;
			i += sortInfo->numTiles-1;	//skip tiles we just scanned.
		}
	}
}

void BaseHeightMapRenderObjClass::updateShorelineTile(Int i, Int j, Int border, WorldHeightMap *pMap)
{
	const Real X0=(i-border)*MAP_XY_FACTOR;
	const Real Y0=(j-border)*MAP_XY_FACTOR;
	const Real X1=(i-border+1)*MAP_XY_FACTOR;
	const Real Y1=(j-border+1)*MAP_XY_FACTOR;
	const Real z0 = TheWaterRenderObj->getWaterHeight(X0,Y0);
	const Real z1 = TheWaterRenderObj->getWaterHeight(X1,Y0);
	const Real z2 = TheWaterRenderObj->getWaterHeight(X1,Y1);
	const Real z3 = TheWaterRenderObj->getWaterHeight(X0,Y1);
	updateShorelineTileZ(i, j, border, pMap, z0, z1, z2, z3);
}

void BaseHeightMapRenderObjClass::updateShorelineTileZ(Int i, Int j, Int border, WorldHeightMap *pMap, Real z0, Real z1, Real z2, Real z3)
{
	Int waterSide;
	Real waterZ0,waterZ1,waterZ2,waterZ3;
	Real terrainZ0, terrainZ1, terrainZ2, terrainZ3;

	//Figure out maximum depth of water before we reach the m_minWaterOpacity value.  Depths greater than this don't need
	//custom shoreline tiles because they will get their opacity from the default value stored in the frame buffer during
	//a screen clear operation.
	Real transparentDepth=TheWaterTransparency->m_transparentWaterDepth*TheWaterTransparency->m_minWaterOpacity;
	Real depthScaleFactor = 1.0f/transparentDepth;

	Real X0=(i-border)*MAP_XY_FACTOR;
	Real Y0=(j-border)*MAP_XY_FACTOR;
	waterSide=(waterZ0=z0) > ((terrainZ0=pMap->getHeightScale()*pMap->getHeight(i,j)));
	Real X1=(i-border+1)*MAP_XY_FACTOR;
	Real Y1=(j-border+1)*MAP_XY_FACTOR;
	waterSide |=((waterZ1=z1) > ((terrainZ1=pMap->getHeightScale()*pMap->getHeight(i+1,j)))) << 1;
	waterSide |=((waterZ2=z2) > ((terrainZ2=pMap->getHeightScale()*pMap->getHeight(i+1,j+1)))) << 2;
	waterSide |=((waterZ3=z3) > ((terrainZ3=pMap->getHeightScale()*pMap->getHeight(i,j+1)))) << 3;

	if (!waterSide || (waterZ0*waterZ1*waterZ2*waterZ3) <= 0)
		return;	//all verts are on positive (surface) side of water so don't need blending.  Or one of them is outside the water plane bounds (waterHeight <= 0!)

	//Check if mix of under/over water vertices or some vertices within depth fade region.
	if (waterSide < 0xf || (waterZ0 - terrainZ0) < transparentDepth ||
		(waterZ1 - terrainZ1) < transparentDepth || (waterZ2 - terrainZ2) < transparentDepth
		|| (waterZ3 - terrainZ3) < transparentDepth)
	{	//add tile to set that needs shoreline blending.
		if (m_numShoreLineTiles >= m_shoreLineTilePositionsSize)
		{	//no more room to store extra blend tiles so enlarge the buffer.
			shoreLineTileInfo *tempPositions=NEW shoreLineTileInfo[m_shoreLineTilePositionsSize+512];
			memcpy(tempPositions, m_shoreLineTilePositions, m_shoreLineTilePositionsSize*sizeof(shoreLineTileInfo));
			delete [] m_shoreLineTilePositions;
			//enlarge by more tiles to reduce memory trashing
			m_shoreLineTilePositions = tempPositions;
			m_shoreLineTilePositionsSize += 512;
		}
		//Pack x and y position into single integer since maps are limited in size
		shoreLineTileInfo *shoreInfo=&m_shoreLineTilePositions[m_numShoreLineTiles];
		shoreInfo->m_xy=i | (j <<16);
		shoreInfo->verts[0]=X0;	shoreInfo->verts[1]=Y0; shoreInfo->verts[2]=terrainZ0;
		shoreInfo->t0=(waterZ0 - terrainZ0)*depthScaleFactor;
		shoreInfo->verts[3]=X1;	shoreInfo->verts[4]=Y0; shoreInfo->verts[5]=terrainZ1;
		shoreInfo->t1=(waterZ1 - terrainZ1)*depthScaleFactor;
		shoreInfo->verts[6]=X1;	shoreInfo->verts[7]=Y1; shoreInfo->verts[8]=terrainZ2;
		shoreInfo->t2=(waterZ2 - terrainZ2)*depthScaleFactor;
		shoreInfo->verts[9]=X0;	shoreInfo->verts[10]=Y1; shoreInfo->verts[11]=terrainZ3;
		shoreInfo->t3=(waterZ3 - terrainZ3)*depthScaleFactor;

		m_numShoreLineTiles++;
	}
}

/**Scan through our map and record all tiles which cross a water plane and are within visible depth under
water.*/
void BaseHeightMapRenderObjClass::updateShorelineTiles(Int minX, Int minY, Int maxX, Int maxY, WorldHeightMap *pMap)
{
	Int border = pMap->getBorderSizeInline();

	//Clamp region to valid terrain tiles
	if (minX<0)
		minX = 0;
	if (minY<0)
		minY = 0;
	if (maxX > (pMap->getXExtent() - 1))
		maxX = (pMap->getXExtent() - 1);
	if (maxY > (pMap->getYExtent() - 1))
		maxY = (pMap->getYExtent() - 1);

	if (!m_shoreLineTilePositions)
	{	//Need to allocate memory
		m_shoreLineTilePositions = NEW shoreLineTileInfo[DEFAULT_MAX_MAP_SHORELINE_TILES];
		m_shoreLineTilePositionsSize = DEFAULT_MAX_MAP_SHORELINE_TILES;
	}

	//First remove any existing extra blend tiles within this partial region
	// GeneralsX: Stable in-place compaction instead of one overlapping memcpy per removed tile
	// (undefined behaviour, and O(n^2) when the whole map is rebuilt by setShoreLineDetail).
	Int j=0;
	Int numKept=0;
	for (; j<m_numShoreLineTiles; j++)
	{	Int x = m_shoreLineTilePositions[j].m_xy & 0xffff;
		Int y = m_shoreLineTilePositions[j].m_xy >> 16;
		if (x >= minX && x < maxX &&
			y >= minY && y < maxY)
			continue;	//this tile is inside region being updated so drop it
		if (numKept != j)
			m_shoreLineTilePositions[numKept] = m_shoreLineTilePositions[j];
		numKept++;
	}
	m_numShoreLineTiles = numKept;

	if (TheWaterTransparency->m_transparentWaterDepth == 0 || !TheGlobalData->m_showSoftWaterEdge)
		return;

	//we want to add the tiles in a certain order to make culling faster
	//by default they are inserted in x-order
	Bool shoreLineSortInfosXMajor=FALSE;
	if (!TheGlobalData->m_isWorldBuilder)	//we're in the game, not the builder
	{
		if ((m_map->getXExtent()-1) > (m_map->getYExtent()-1))
			shoreLineSortInfosXMajor=TRUE;
	}

	if (shoreLineSortInfosXMajor)
		for (Int i=minX; i<maxX; i++)
			for (j=minY; j<maxY; j++)
			{
				updateShorelineTile(i,j,border,pMap);
			}
	else
		for (j=minY; j<maxY; j++)
			for (Int i=minX; i<maxX; i++)
			{
				updateShorelineTile(i,j,border,pMap);
			}

	// GeneralsX: A partial range (a flattened patch, since terrain relight went partial) drops
	// its tiles and APPENDS the re-scanned ones, but recordShoreLineSortInfos keeps one run per column (row) and a
	// column split into two runs loses the earlier one: those soft-water edges were never drawn.
	// Restore the order a full scan produces - major axis, then minor - before the runs are recorded. Keys are unique
	// (one tile per cell), and a full scan is already in this order.
	if (shoreLineSortInfosXMajor)
		std::sort(m_shoreLineTilePositions, m_shoreLineTilePositions + m_numShoreLineTiles,
			[](const shoreLineTileInfo &a, const shoreLineTileInfo &b) {
				const UnsignedInt ka = ((a.m_xy & 0xffff) << 16) | ((UnsignedInt)a.m_xy >> 16);
				const UnsignedInt kb = ((b.m_xy & 0xffff) << 16) | ((UnsignedInt)b.m_xy >> 16);
				return ka < kb;
			});
	else if (!TheGlobalData->m_isWorldBuilder)
		std::sort(m_shoreLineTilePositions, m_shoreLineTilePositions + m_numShoreLineTiles,
			[](const shoreLineTileInfo &a, const shoreLineTileInfo &b) { return (UnsignedInt)a.m_xy < (UnsignedInt)b.m_xy; });

	recordShoreLineSortInfos();
}

/** Generate a lookup table for arbitrary angled impassable area viewing. */
void BaseHeightMapRenderObjClass::updateViewImpassableAreas(Bool partial, Int minX, Int maxX, Int minY, Int maxY)
{
	Int xSize = m_map->getXExtent();
	Int ySize = m_map->getYExtent();
	if (m_showAsVisibleCliff.size() != xSize * ySize) {
		m_showAsVisibleCliff.resize(xSize * ySize);
	}

	if (!partial) {
		minX = 0;
		minY = 0;
		maxX = xSize;
		maxY = ySize;
	}

	// save calculating the tangent over and over again.
	Real tanImpassableRad = tan(m_curImpassableSlope / 360.f * 2 * PI);
	for (Int j = minY; j < maxY; ++j) {
		for (Int i = minX; i < maxX; ++i) {
			m_showAsVisibleCliff[i + j * xSize] = evaluateAsVisibleCliff(i, j, tanImpassableRad);
		}
	}
}

/** Generate a lookup table which can be used to generate an
alpha value from a given set of uv coordinates.  Currently used
for smoothing water/terrain border*/
void BaseHeightMapRenderObjClass::initDestAlphaLUT()
{
	if (!m_destAlphaTexture)
		return;

	SurfaceClass *surf=m_destAlphaTexture->Get_Surface_Level();

	if (surf)
	{
		Int pitch;
		UnsignedInt *pData=(UnsignedInt*)surf->Lock(&pitch);

		Int maxOpacity=(Int)(TheWaterTransparency->m_minWaterOpacity * 255.0f);
		Int alpha;

		if (pData)
		{
			// GeneralsX: RA3 water fills its Beer-Lambert ramp to the same cap (GXWaterRA3.h); off, retail's.
			if (!gxWaterRA3FillLUT((unsigned *)pData, TheWaterTransparency->m_minWaterOpacity))
			{
			//Fill texture with alpha gradient
			for (Int x=0; x<256; x++)
			{
				alpha = x;
				if (alpha > maxOpacity)
					alpha = maxOpacity;
				*pData=(alpha<<24)|0x00ffffff;
				pData++;
			}
			}
			gxRA3LutKeySet(m_destAlphaTexture, gxWaterRA3LutKey());
			surf->Unlock();
		}

		m_destAlphaTexture->Get_Filter().Set_U_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_CLAMP);
		m_destAlphaTexture->Get_Filter().Set_V_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_CLAMP);
		REF_PTR_RELEASE(surf);
		m_currentMinWaterOpacity = TheWaterTransparency->m_minWaterOpacity;
	}
}

//=============================================================================
// BaseHeightMapRenderObjClass::initHeightData
//=============================================================================
/** Allocate a heightmap of x by y vertices and fill with initial height values.
Also allocates all rendering resources such as vertex buffers, index buffers,
shaders, and materials.*/
//=============================================================================
// GX-SIMID-BEGIN the simulation reads this - resources/gitinfo/simsourcedigest_watcher.cmake
Int BaseHeightMapRenderObjClass::initHeightData(Int x, Int y, WorldHeightMap *pMap, RefRenderObjListIterator *pLightsIteratork, Bool updateExtraPassTiles)
{

	REF_PTR_SET(m_map, pMap);	//update our heightmap pointer in case it changed since last call.
	m_numDirtyRegions = 0;	// cells of the previous map; the full update scheduled below covers the new one

	if (m_shroud)
		m_shroud->init(m_map,TheGlobalData->m_partitionCellSize,TheGlobalData->m_partitionCellSize);
#ifdef DO_ROADS
	if (m_roadBuffer)
		m_roadBuffer->setMap(m_map);
#endif
	HeightSampleType *data = nullptr;
	if (pMap) {
		data = pMap->getDataPtr();
	}

	if (m_treeBuffer) {
		Region2D bounds;
		bounds.lo.x = 0;
		bounds.lo.y = 0;
		bounds.hi.x = (pMap->getXExtent() - 2*pMap->getBorderSize()) *MAP_XY_FACTOR;
		bounds.hi.y = (pMap->getYExtent() - 2*pMap->getBorderSize()) *MAP_XY_FACTOR;
		m_treeBuffer->setBounds(bounds);
	}

	if (updateExtraPassTiles)
	{
		m_numShoreLineTiles = 0;
		//Do some preprocessing on map to extract useful data
		if (pMap)
		{
			//Find min/max values for all terrain heights, useful for rendering optimization
			Int m_mapDX=pMap->getXExtent();
			Int m_mapDY=pMap->getYExtent();
			Int i, j;
			Real minHt = K_HEIGHT_SAMPLE_CEILING;
			Real maxHt = -K_HEIGHT_SAMPLE_CEILING;

			for (j=0; j<m_mapDY; j++) {
				for (i=0; i<m_mapDX; i++) {
					Real cur = pMap->getHeight(i,j);
					if (cur<minHt) minHt = cur;
					if (maxHt<cur) maxHt = cur;
				}
			}
			m_minHeight = minHt * pMap->getHeightScale();
			m_maxHeight = maxHt * pMap->getHeightScale();

			//Find all shoreline tiles so they can get extra alpha blend
			updateShorelineTiles(0,0,m_mapDX-1,m_mapDY-1,pMap);
			if (TheWaterTransparency->m_minWaterOpacity != m_currentMinWaterOpacity)
				initDestAlphaLUT();
		}
	}

	Set_Force_Visible(TRUE);	//terrain is always visible.
	scheduleFullUpdate();

	m_scorchesInBuffer = 0;
	m_curNumScorchVertices=0;
	m_curNumScorchIndices=0;
	// If the textures aren't allocated (usually because of a hardware reset) need to allocate.
	Bool needToAllocate = false;
	if (m_stageTwoTexture == nullptr && m_treeBuffer) {
		needToAllocate = true;
	}
	if (data && needToAllocate)
	{	//requested heightmap different from old one.
		//allocate a new one.
		freeMapResources();	//free old data and ib/vb
		REF_PTR_SET(m_map,pMap);	//update our heightmap pointer in case it changed since last call.
		m_stageTwoTexture=NEW CloudMapTerrainTextureClass;
		m_stageThreeTexture=NEW LightMapTerrainTextureClass(m_macroTextureName);
		m_destAlphaTexture=MSGNEW("TextureClass") TextureClass(256,1,WW3D_FORMAT_A8R8G8B8,MIP_LEVELS_1);
		initDestAlphaLUT();
#ifdef DO_SCORCH
		allocateScorchBuffers();
#endif

		m_vertexMaterialClass=VertexMaterialClass::Get_Preset(VertexMaterialClass::PRELIT_DIFFUSE);

		m_shaderClass = detailOpaqueShader;	//		ShaderClass::_PresetOpaqueShader;
	}

	return 0;
}
// GX-SIMID-END

#ifdef DO_SCORCH
//=============================================================================
// BaseHeightMapRenderObjClass::freeScorchBuffers
//=============================================================================
/** Frees the vertex buffers for scorches.*/
//=============================================================================
void BaseHeightMapRenderObjClass::freeScorchBuffers()
{
	REF_PTR_RELEASE(m_vertexScorch);
	REF_PTR_RELEASE(m_indexScorch);
	REF_PTR_RELEASE(m_scorchTexture);
	REF_PTR_RELEASE(m_gxBlastTexture);
}

//=============================================================================
// BaseHeightMapRenderObjClass::allocateScorchBuffers
//=============================================================================
/** Allocates the vertex buffer and texture for scorches.*/
//=============================================================================
void BaseHeightMapRenderObjClass::allocateScorchBuffers()
{
	m_vertexScorch=NEW_REF(DX8VertexBufferClass,(DX8_FVF_XYZDUV1,MAX_SCORCH_VERTEX,DX8VertexBufferClass::USAGE_DEFAULT));
	m_indexScorch=NEW_REF(DX8IndexBufferClass,(MAX_SCORCH_INDEX));
	m_scorchTexture=NEW ScorchTextureClass;
	m_scorchesInBuffer = 0; // If we just allocated the buffers, we got no scorches in the buffer.
	m_curNumScorchVertices=0;
	m_curNumScorchIndices=0;
	// GeneralsX: upstream TheSuperHackers PR #3159 dropped the two hard-coded RTS_DEBUG sample scorches seeded here.
	// Do not re-add them as missing upstream lines.
}

//=============================================================================
// BaseHeightMapRenderObjClass::updateScorches
//=============================================================================
/** Builds the vertex buffer data for drawing the scorches.*/
//=============================================================================
void BaseHeightMapRenderObjClass::updateScorches()
{
	// GeneralsX: Was `> 1`, so with exactly one scorch the buffers were rebuilt (and,
	// via the size-0 locks below, the whole 917 KB re-uploaded) on every rendered frame. A rebuild with
	// m_numScorches >= 1 always leaves m_scorchesInBuffer >= 1, and every invalidation (addScorch,
	// clearAllScorches, allocateScorchBuffers, initHeightData, staticLightingChanged) zeroes it, so
	// non-zero means "buffers current". Same effect as upstream #3159's m_needBufferRecompute.
	// Upstream reference: stephanmeesters, PR #3159 https://github.com/TheSuperHackers/GeneralsGameCode/pull/3159
	if (m_scorchesInBuffer > 0) {
		return;
	}
	if (m_numScorches==0 && m_gxNumBlasts==0) {
		m_curNumScorchIndices = 0;
		m_gxBlastIndices = 0;
		return;
	}
	if (!m_indexScorch || !m_vertexScorch) {
		return;
	}
	m_curNumScorchVertices = 0;
	m_curNumScorchIndices = 0;
	DX8IndexBufferClass::WriteLockClass lockIdxBuffer(m_indexScorch);
	UnsignedShort *ib=lockIdxBuffer.Get_Index_Array();
	UnsignedShort *curIb = ib;

	DX8VertexBufferClass::WriteLockClass lockVtxBuffer(m_vertexScorch);
	VertexFormatXYZDUV1 *vb = (VertexFormatXYZDUV1*)lockVtxBuffer.Get_Vertex_Array();
	VertexFormatXYZDUV1 *curVb = vb;

	Int curScorch;
	// GeneralsX: upstream TheSuperHackers PR #3153 (fba44b797), hand-ported:
	// upstream edits Core/.../W3DScorch.cpp, which this fork has not adopted, so the edit lands here.
	// Was ambient + diffuse/2, scaled by 255 and packed with REAL_TO_INT and no clamp: once a channel
	// passed 1.0 (e.g. ambient 0.6 + diffuse 1.0 = 1.1 -> 280) its high bits carried into the next
	// channel up, so bright map lighting drew scorches in a wrong, darker colour. Now the average of
	// ambient and diffuse, clamped to [0,1] per channel by Convert_Color_Clamp.
	// Proof: scripts/test/scorch-diffuse-test.sh (red on the pre-port tree, green here).
	Real shadeR = (TheGlobalData->m_terrainAmbient[0].red + TheGlobalData->m_terrainDiffuse[0].red) / 2.0f;
	Real shadeG = (TheGlobalData->m_terrainAmbient[0].green + TheGlobalData->m_terrainDiffuse[0].green) / 2.0f;
	Real shadeB = (TheGlobalData->m_terrainAmbient[0].blue + TheGlobalData->m_terrainDiffuse[0].blue) / 2.0f;
	UnsignedInt diffuse = DX8Wrapper::Convert_Color_Clamp(Vector4(shadeR, shadeG, shadeB, 1.0f));
	m_scorchesInBuffer = 0;
	// ZeroHourEarth 28/11/2026: the blast marks first (gxAddBlastMark) - their own grid, at most kBlastCells a side (a
	// finer one than a big scorch's: the bowl and its rim are followed closer), the whole texture turned by the seed
	m_gxBlastIndices = 0;
	{
		// (48 -> 64: the dozer's nuke's mark is ~5,600 units across - a cell ~90 at most. 05/12/2026, the owner: the mark
		// floated like a board over the hills, its edges straight - 96 now (a cell ~60), as long as the buffer holds it:
		// the 16-bit index buffer (Draw_Triangles) takes one such mark; an older one, or one past the room, coarser)
		const Int kBlastCells = 96;
		static const Int kBlastTries[4] = { 96, 64, 48, 32 };
		const Real lift = m_map->getHeightScale() / 10.0f + 1.5f;
		for (Int b = m_gxNumBlasts - 1; b >= 0; b--) {
			const GXBlastMark &mark = m_gxBlasts[b];
			const Real radius = mark.radius;
			const Vector3 loc = mark.location;
			Int minX = REAL_TO_INT_FLOOR((loc.X-radius)/MAP_XY_FACTOR);
			Int minY = REAL_TO_INT_FLOOR((loc.Y-radius)/MAP_XY_FACTOR);
			if (minX<-m_map->getBorderSizeInline()) minX=-m_map->getBorderSizeInline();
			if (minY<-m_map->getBorderSizeInline()) minY=-m_map->getBorderSizeInline();
			Int maxX = REAL_TO_INT_CEIL((loc.X+radius)/MAP_XY_FACTOR) + 1;
			Int maxY = REAL_TO_INT_CEIL((loc.Y+radius)/MAP_XY_FACTOR) + 1;
			if (maxX > m_map->getXExtent()-m_map->getBorderSizeInline()) maxX = m_map->getXExtent()-m_map->getBorderSizeInline();
			if (maxY > m_map->getYExtent()-m_map->getBorderSizeInline()) maxY = m_map->getYExtent()-m_map->getBorderSizeInline();
			if (maxX - minX <= 1 || maxY - minY <= 1) continue;
			Int s = 1;
			Int xs[kBlastCells + 2], ys[kBlastCells + 2];
			Int countX = 0, countY = 0;
			Bool fits = FALSE;
			for (Int t = 0; t < 4 && !fits; t++) {
				const Int cells = kBlastTries[t];
				s = 1;
				while ((maxX - minX - 1) / s + 1 > cells || (maxY - minY - 1) / s + 1 > cells) s++;
				countX = countY = 0;
				for (Int c = minX; ; c += s) { if (c >= maxX - 1) { xs[countX++] = maxX - 1; break; } xs[countX++] = c; }
				for (Int c = minY; ; c += s) { if (c >= maxY - 1) { ys[countY++] = maxY - 1; break; } ys[countY++] = c; }
				// (the newest a fine grid; one more of them: its own share of what is left - the older marks keep room)
				const Int roomI = MAX_SCORCH_INDEX - m_curNumScorchIndices - (b > 0 ? 6 * 33 * 33 : 0);
				fits = m_curNumScorchVertices + countX * countY <= MAX_SCORCH_VERTEX && 6 * (countX - 1) * (countY - 1) <= roomI;
			}
			if (!fits) break;
			const Real turn = (Real)(mark.seed % 3600u) * (6.2831853f / 3600.0f);
			const Real ca = cosf(turn), sa = sinf(turn);
			const Int startVertex = m_curNumScorchVertices;
			for (Int jj = 0; jj < countY; jj++) {
				for (Int ii = 0; ii < countX; ii++) {
					const Int i = xs[ii], j = ys[jj];
					const Real X = i*MAP_XY_FACTOR, Y = j*MAP_XY_FACTOR;
					const Real ox = (X - loc.X) / (2.0f * radius), oy = (Y - loc.Y) / (2.0f * radius);
					Real u = 0.5f + ca * ox - sa * oy, v = 0.5f + sa * ox + ca * oy;
					u = u < 0.0f ? 0.0f : u > 1.0f ? 1.0f : u;		// (past the circle: the picture's clear corners)
					v = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
					curVb->diffuse = diffuse;
					curVb->u1 = u;
					curVb->v1 = v;
					curVb->x = X;
					curVb->y = Y;
					// ZeroHourEarth 03/12/2026: the highest ground within half a cell, not the ground at the point - a
					// coarse grid's edge cut under the bumps between its points, and grass showed through the mark
					// in patches. (Strided past 8 ground cells a side: <= ~100 samples a point, only on a rebuild.)
					Int hMax = getClipHeight(i+m_map->getBorderSizeInline(),j+m_map->getBorderSizeInline());
					if (s > 1) {
						// (05/12/2026: half a cell, not one more - the mark hugs the hills instead of floating over them)
						const Int half = s / 2 > 1 ? s / 2 : 1, st = s > 8 ? s / 4 : 1;
						const Int x0 = i - half < minX ? minX : i - half, x1 = i + half > maxX - 1 ? maxX - 1 : i + half;
						const Int y0 = j - half < minY ? minY : j - half, y1 = j + half > maxY - 1 ? maxY - 1 : j + half;
						for (Int sy = y0; sy <= y1; sy += st) {
							for (Int sx = x0; sx <= x1; sx += st) {
								const Int h = getClipHeight(sx+m_map->getBorderSizeInline(),sy+m_map->getBorderSizeInline());
								if (h > hMax) hMax = h;
							}
						}
					}
					curVb->z = lift + ((float)hMax*m_map->getHeightScale());
					curVb++;
					m_curNumScorchVertices++;
				}
			}
			for (Int j = 0; j < countY - 1; j++) {
				for (Int i = 0; i < countX - 1; i++) {
					const Int v0 = startVertex + j*countX + i;
					*curIb++ = v0; *curIb++ = v0 + 1 + countX; *curIb++ = v0 + countX;
					*curIb++ = v0; *curIb++ = v0 + 1; *curIb++ = v0 + 1 + countX;
					m_curNumScorchIndices += 6;
				}
			}
			m_scorchesInBuffer++;
		}
		m_gxBlastIndices = m_curNumScorchIndices;
	}
	// GeneralsX: Upstream PR #3114 (66804e109) draws the static list, then the volatile
	// one, each newest first. Same order here over the one array. The two parts share one vertex buffer
	// (upstream gives each list its own), so the static part goes first: when the buffer fills, what is left
	// out is the oldest gameplay marks, never a map's own.
	// Trade-off: shared buffer, so gameplay scorches get what the map's leave; a second buffer if that bites.
	for (Int n = 0; n < m_numScorches; n++) {
		curScorch = (n < m_numStaticScorches) ? (m_numStaticScorches - 1 - n) : (m_numScorches - 1 - (n - m_numStaticScorches));
		m_scorchesInBuffer++;
		Real radius = m_scorches[curScorch].radius;
		Vector3 loc = m_scorches[curScorch].location;
		Int type = m_scorches[curScorch].scorchType;
		if (type<0) {
			type = 0;
		}
		if (type >= SCORCH_MARKS_IN_TEXTURE) {
			type = 0;
		}
		Real amtToFloat = 0;
		amtToFloat = m_map->getHeightScale()/10;

		Int minX = REAL_TO_INT_FLOOR((loc.X-radius)/MAP_XY_FACTOR);
		Int minY = REAL_TO_INT_FLOOR((loc.Y-radius)/MAP_XY_FACTOR);
		if (minX<-m_map->getBorderSizeInline()) minX=-m_map->getBorderSizeInline();
		if (minY<-m_map->getBorderSizeInline()) minY=-m_map->getBorderSizeInline();
		Int maxX = REAL_TO_INT_CEIL((loc.X+radius)/MAP_XY_FACTOR);
		Int maxY = REAL_TO_INT_CEIL((loc.Y+radius)/MAP_XY_FACTOR);
		maxX++; maxY++;
		if (maxX > m_map->getXExtent()-m_map->getBorderSizeInline()) {
			maxX = m_map->getXExtent()-m_map->getBorderSizeInline();
		}
		if (maxY > m_map->getYExtent()-m_map->getBorderSizeInline()) {
			maxY = m_map->getYExtent()-m_map->getBorderSizeInline();
		}

		// GeneralsX: Decide whether this scorch fits BEFORE writing any of
		// it, porting TheSuperHackers PR #3186 (upstream e3ed89ea6, which edits Core/.../W3DScorch.cpp -
		// a file this fork has not adopted, so the equivalent edit lands in the inlined loop here).
		// The old per-vertex and per-index bounds tests bailed out in the MIDDLE of a scorch, so the
		// mark that hit the limit was left half-written: either vertices with no triangles, or triangles
		// indexing vertices past m_curNumScorchVertices. A fully off-map clamp is now skipped rather
		// than silently emitting a degenerate quad, and only a genuine buffer-full stops the rest.
		if (maxX - minX <= 0 || maxY - minY <= 0) {
			continue;
		}
		// GeneralsX @bugfix ZeroHourEarth 28/11/2026: a big mark (World Exploration's nuke crater: radius ~770, 155 x 155
		// cells, 140,000 indices) did not fit the shared buffer at all - it and every mark after it were dropped. A big one
		// takes every s-th cell (at most kScorchCellsBig a side; its chords over the bowl float a little - amtToFloat - rather than cut
		// in); the cells' own count, s = 1, for every mark of the game's own sizes.
		Int s = 1;
		while ((maxX - minX - 1) / s + 1 > kScorchCellsBig || (maxY - minY - 1) / s + 1 > kScorchCellsBig) s++;
		Int xs[kScorchCellsBig + 2], ys[kScorchCellsBig + 2];
		Int vertexCountX = 0, vertexCountY = 0;
		for (Int c = minX; ; c += s) {
			if (c >= maxX - 1) { xs[vertexCountX++] = maxX - 1; break; }
			xs[vertexCountX++] = c;
		}
		for (Int c = minY; ; c += s) {
			if (c >= maxY - 1) { ys[vertexCountY++] = maxY - 1; break; }
			ys[vertexCountY++] = c;
		}
		const Int requiredVertices = vertexCountX * vertexCountY;
		const Int requiredIndices = 6 * (vertexCountX-1) * (vertexCountY-1);
		if (m_curNumScorchVertices + requiredVertices > MAX_SCORCH_VERTEX ||
				m_curNumScorchIndices + requiredIndices > MAX_SCORCH_INDEX) {
			return;
		}

		Int startVertex = m_curNumScorchVertices;
		Int i, j;
		for (Int jj=0; jj<vertexCountY; jj++) {
			j = ys[jj];
			for (Int ii=0; ii<vertexCountX; ii++) {
				i = xs[ii];
				curVb->diffuse = diffuse;
				Real theZ;
				theZ = amtToFloat+((float)getClipHeight(i+m_map->getBorderSizeInline(),j+m_map->getBorderSizeInline())*m_map->getHeightScale());
				// The scorchmarks are spaced out by 1.5 in the texture.
				Real uOffset = (type%SCORCH_PER_ROW) * 1.5f;
				Real vOffset = (type/SCORCH_PER_ROW) * 1.5f;
				Real X = i*MAP_XY_FACTOR;
				Real Y = j*MAP_XY_FACTOR;
				curVb->u1 = (uOffset + 0.5f + (X - loc.X)/(2*radius)) / (SCORCH_PER_ROW+1);
				curVb->v1 = (vOffset + 0.5f + (Y - loc.Y)/(2*radius)) / (SCORCH_PER_ROW+1);
				curVb->x = X;
				curVb->y = Y;
				curVb->z = theZ;
				curVb++;
				m_curNumScorchVertices++;
			}
		}
		Int yOffset = vertexCountX;
		for (j=0; j<vertexCountY-1; j++) {
			for (i=0; i<vertexCountX-1; i++) {
				Int xNdx = xs[i]+m_map->getBorderSizeInline();
				Int yNdx = ys[j]+m_map->getBorderSizeInline();
				// GeneralsX @bugfix ZeroHourEarth 12/12/2026: the diagonal the ground itself is drawn with now (fillVBCells asks
				// the same). The flip state is worked out at the map's load only: on ground streamed or painted since it was the
				// other diagonal in a blended cell, and in a crater's bowl the ground came through the mark there - a bright tile.
				Bool flipForBlend = FALSE;
				UnsignedByte alpha[4];
				float UA[4], VA[4];
				m_map->getAlphaUVData(xNdx - m_map->getDrawOrgX(), yNdx - m_map->getDrawOrgY(), UA, VA, alpha, &flipForBlend);
				if (flipForBlend) {
					*curIb++ = startVertex + j*yOffset + i+1;
 					*curIb++ = startVertex + j*yOffset + i+yOffset;
					*curIb++ = startVertex + j*yOffset + i;
 					*curIb++ = startVertex + j*yOffset + i+1;
 					*curIb++ = startVertex + j*yOffset + i+1+yOffset;
					*curIb++ = startVertex + j*yOffset + i+yOffset;
				}
				else
				{
					*curIb++ = startVertex + j*yOffset + i;
					*curIb++ = startVertex + j*yOffset + i+1+yOffset;
					*curIb++ = startVertex + j*yOffset + i+yOffset;
					*curIb++ = startVertex + j*yOffset + i;
					*curIb++ = startVertex + j*yOffset + i+1;
					*curIb++ = startVertex + j*yOffset + i+1+yOffset;
				}
				m_curNumScorchIndices+=6;
			}
		}
	}

}

#endif

//=============================================================================
// BaseHeightMapRenderObjClass::clearAllScorches
//=============================================================================
/** Removes all scorches. */
//=============================================================================
void BaseHeightMapRenderObjClass::clearAllScorches()
{
#ifdef DO_SCORCH
	m_numScorches=0;
	m_numStaticScorches=0;
	m_scorchesInBuffer=0;
	m_gxNumBlasts=0;
	m_gxBlastIndices=0;
	m_curNumScorchIndices=0;		// ZeroHourEarth: nothing left drawn (updateScorches stops at none)
#endif
}

void BaseHeightMapRenderObjClass::gxShiftScorches(Real dx, Real dy)
{
#ifdef DO_SCORCH
	// (a shift is the world stream's own, at the frame's end - never deferred: the marks it moves are the ones written)
	const Real limitX = m_map != nullptr ? m_map->getXExtent() * MAP_XY_FACTOR : 1.0e9f;
	const Real limitY = m_map != nullptr ? m_map->getYExtent() * MAP_XY_FACTOR : 1.0e9f;
	Int kept = 0, keptStatic = 0;
	for (Int i = 0; i < m_numScorches; i++) {
		TScorch s = m_scorches[i];
		s.location.X += dx;
		s.location.Y += dy;
		const Real r = s.radius;
		if (s.location.X < -r || s.location.Y < -r || s.location.X > limitX + r || s.location.Y > limitY + r) continue;
		if (i < m_numStaticScorches) ++keptStatic;
		m_scorches[kept++] = s;
	}
	m_numScorches = kept;
	m_numStaticScorches = keptStatic;
	m_scorchesInBuffer = 0;
	m_gxNumBlasts = 0;
	m_gxBlastIndices = 0;
	m_curNumScorchIndices = 0;
#endif
}

void BaseHeightMapRenderObjClass::gxSetBlastMarkRadius(UnsignedInt seed, Real radius)
{
	GXRenderSplit &split = GXRenderSplit::get();
	if (split.simSide())
	{
		split.defer(GXRenderSplit::Fx, 0, [seed, radius]()
		{
			if (TheTerrainRenderObject)
				TheTerrainRenderObject->gxSetBlastMarkRadius(seed, radius);
		});
		return;
	}
#ifdef DO_SCORCH
	for (Int i = 0; i < m_gxNumBlasts; i++) {
		if (m_gxBlasts[i].seed != seed || fabsf(m_gxBlasts[i].radius - radius) < 0.5f) continue;
		m_gxBlasts[i].radius = radius;
		m_scorchesInBuffer = 0;
	}
#endif
}

void BaseHeightMapRenderObjClass::gxAddBlastMark(Vector3 location, Real radius, UnsignedInt seed)
{
	// (as addScorch: from the tick, it goes in at the tick's end - the draw rebuilds the buffers from the list)
	GXRenderSplit &split = GXRenderSplit::get();
	if (split.simSide())
	{
		split.defer(GXRenderSplit::Fx, 0, [location, radius, seed]()
		{
			if (TheTerrainRenderObject)
				TheTerrainRenderObject->gxAddBlastMark(location, radius, seed);
		});
		return;
	}
#ifdef DO_SCORCH
	if (m_gxNumBlasts >= kMaxBlastMarks) {
		for (Int i = 0; i < m_gxNumBlasts - 1; i++) m_gxBlasts[i] = m_gxBlasts[i + 1];
		m_gxNumBlasts--;
	}
	m_gxBlasts[m_gxNumBlasts].location = location;
	m_gxBlasts[m_gxNumBlasts].radius = radius;
	m_gxBlasts[m_gxNumBlasts].seed = seed;
	m_gxNumBlasts++;
	m_scorchesInBuffer = 0;
#endif
}

//=============================================================================
// BaseHeightMapRenderObjClass::addScorch
//=============================================================================
/** Adds a scorch mark. */
//=============================================================================
void BaseHeightMapRenderObjClass::addScorch(Vector3 location, Real radius, Scorches type)
{
	// GeneralsX: render-split step 6 (GXRenderSplit.h): a scorch the tick adds - an FX list's
	// TerrainScorch, or the Firestorm, neutron missile and particle cannon modules through W3DGameClient::addScorch - goes
	// into the list the terrain draw rebuilds from at the tick's end. Its type was drawn by the caller, at the call.
	GXRenderSplit &split = GXRenderSplit::get();
	if (split.simSide())
	{
		split.defer(GXRenderSplit::Fx, 0, [location, radius, type]()	// no replayed body here reads the logic frame
		{
			if (TheTerrainRenderObject)
				TheTerrainRenderObject->addScorch(location, radius, type);
		});
		return;
	}
#ifdef DO_SCORCH
	Int i;
	Real limit = radius/4;
	// GeneralsX: Upstream PR #3114 (66804e109): only gameplay scorches are
	// deduplicated against, and only they are evicted, so a map's own scorches survive any battle.
	for (i=m_numStaticScorches; i<m_numScorches; i++) {
		if ( abs(location.X-m_scorches[i].location.X) < limit &&
				 abs(location.Y-m_scorches[i].location.Y) < limit &&
				 abs(radius - m_scorches[i].radius) < limit &&
				 m_scorches[i].scorchType == type) {
			return; // basically a duplicate.
		}
	}

	// GeneralsX: upstream TheSuperHackers PR #3159 (893aaa1b6)
	// moved this eviction below the duplicate scan. Running it first meant that adding a
	// duplicate mark to a full table shifted the oldest scorch out and then returned via
	// the loop above, destroying a live scorch without storing anything in its place.
	// Evict only once we know the new mark is actually going to be written.
	if (m_numScorches - m_numStaticScorches >= MAX_SCORCH_MARKS) {
		for (i=m_numStaticScorches; i<m_numScorches-1; i++) {
			m_scorches[i] = m_scorches[i+1];
		}
		m_numScorches--;
	}

	if (split.traced())	// a scorch actually written (render-split step 6 probe), not a rejected duplicate
	{
		const Real args[5] = { location.X, location.Y, location.Z, radius, (Real)type };
		split.notePhase(21, true);	// [GXRSPHASE] sink 21: scorch marks
		split.traceFx(3, args, sizeof(args));
	}
	m_scorches[m_numScorches].location = location;
	m_scorches[m_numScorches].radius = radius;
	m_scorches[m_numScorches].scorchType = type;
	m_numScorches++;
	m_scorchesInBuffer = 0; // force buffer regenerations.
#endif
}

//=============================================================================
// BaseHeightMapRenderObjClass::addStaticScorch
//=============================================================================
/** TheSuperHackers @feature stephanmeesters 13/08/2026 Adds a permanent scorch mark loaded from the map. Static
 * scorch marks are managed separately so adding gameplay scorch marks cannot evict them. */
// GeneralsX: Ported by hand from upstream PR #3114 (66804e109) into the one array
// (see m_numStaticScorches). Like upstream's static list: no duplicate check, and the oldest static
// scorch is evicted when the static part is full.
//=============================================================================
void BaseHeightMapRenderObjClass::addStaticScorch(Vector3 location, Real radius, Scorches type)
{
#ifdef DO_SCORCH
	Int i;
	if (m_numStaticScorches >= MAX_SCORCH_MARKS) {
		for (i=0; i<m_numScorches-1; i++) {
			m_scorches[i] = m_scorches[i+1];
		}
		m_numScorches--;
		m_numStaticScorches--;
	}

	// Open a slot at the end of the static part; gameplay scorches after it move up one.
	for (i=m_numScorches; i>m_numStaticScorches; i--) {
		m_scorches[i] = m_scorches[i-1];
	}
	m_scorches[m_numStaticScorches].location = location;
	m_scorches[m_numStaticScorches].radius = radius;
	m_scorches[m_numStaticScorches].scorchType = type;
	m_numStaticScorches++;
	m_numScorches++;
	m_scorchesInBuffer = 0; // force buffer regenerations.
#endif
}


//=============================================================================
// BaseHeightMapRenderObjClass::getStaticDiffuse
//=============================================================================
/** Gets the static diffuse color value for a terrain vertex.*/
//=============================================================================
Int BaseHeightMapRenderObjClass::getStaticDiffuse(Int x, Int y)
{

	if (x<0) x = 0;
	if (y<0) y = 0;
	if (x >= m_map->getXExtent())
		x=m_map->getXExtent()-1;
	if (y >= m_map->getYExtent())
		y=m_map->getYExtent()-1;

	if (m_map == nullptr) {
		return(0);
	}

	Vector3 l2r,n2f,normalAtTexel;
	Int vn0,un0,vp1,up1;
	constexpr const Int cellOffset = 1;

	vn0 = y-cellOffset;
	vp1 = y+cellOffset;
	if (vp1 >= m_map->getYExtent())
		vp1=m_map->getYExtent()-1;
	if (vn0<0) vn0 = 0;
	un0 = x-cellOffset;
	up1 = x+cellOffset;
	if (un0 < 0)
		un0=0;
	if (up1 >= m_map->getXExtent())
		up1=m_map->getXExtent()-1;

	Vector3 lightRay[MAX_GLOBAL_LIGHTS];
	const Coord3D *lightPos;

	for (Int lightIndex=0; lightIndex < TheGlobalData->m_numGlobalLights; lightIndex++)
	{
		lightPos=&TheGlobalData->m_terrainLightPos[lightIndex];
		lightRay[lightIndex].Set(-lightPos->x,-lightPos->y,	-lightPos->z);
	}

	//top-left sample
	l2r.Set(2*MAP_XY_FACTOR,0,m_map->getHeightScale()*(m_map->getHeight(up1, y) - m_map->getHeight(un0, y)));
	n2f.Set(0,2*MAP_XY_FACTOR,m_map->getHeightScale()*(m_map->getHeight(x, vp1) - m_map->getHeight(x, vn0)));

	Vector3::Normalized_Cross_Product(l2r,n2f, &normalAtTexel);

	VERTEX_FORMAT vertex;
	vertex.x=ADJUST_FROM_INDEX_TO_REAL(x);
	vertex.y=ADJUST_FROM_INDEX_TO_REAL(y);

	vertex.z=  ((float)m_map->getHeight(x,y))*m_map->getHeightScale();
	vertex.u1=0;
	vertex.v1=0;
	vertex.u2=1;
	vertex.v2=1;

	RTS3DScene *pMyScene = (RTS3DScene *)Scene;
	if (pMyScene) {
		// GeneralsX: Iterator on the stack instead of NEW/delete on every call.
		// Upstream reference: Mauller, PR #2646
		// https://github.com/TheSuperHackers/GeneralsGameCode/pull/2646
		RefRenderObjListClass *lightlist = pMyScene->getLightList();
		RefRenderObjListIterator it(lightlist);
		doTheLight(&vertex, lightRay, &normalAtTexel, &it, 1.0f);
	} else {
		doTheLight(&vertex, lightRay, &normalAtTexel, nullptr, 1.0f);
	}
	return vertex.diffuse;
}

//=============================================================================
// BaseHeightMapRenderObjClass::On_Frame_Update
//=============================================================================
/** Updates the diffuse color values in the vertices as affected by the dynamic lights.*/
//=============================================================================
void BaseHeightMapRenderObjClass::On_Frame_Update()
{

}

//=============================================================================
// BaseHeightMapRenderObjClass::unitMoved
//=============================================================================
/** Tell that a unit moved.*/
//=============================================================================
void BaseHeightMapRenderObjClass::unitMoved( Object *unit )
{
	if (m_treeBuffer) {
		m_treeBuffer->unitMoved(unit);
	}
}

//=============================================================================
// BaseHeightMapRenderObjClass::removeTreesAndPropsForConstruction
//=============================================================================
/** Tell that a unit moved.*/
//=============================================================================
void BaseHeightMapRenderObjClass::removeTreesAndPropsForConstruction(const Coord3D* pos, const GeometryInfo& geom, Real angle )
{
	if (m_treeBuffer) {
		m_treeBuffer->removeTreesForConstruction(pos, geom, angle);
	}
	if (m_propBuffer) {
		m_propBuffer->removePropsForConstruction(pos, geom, angle);
	}
}

//=============================================================================
// BaseHeightMapRenderObjClass::addTree
//=============================================================================
/** Adds a tree to the tree buffer.*/
//=============================================================================
void BaseHeightMapRenderObjClass::addTree(DrawableID id, Coord3D location, Real scale, Real angle,
								Real randomScaleAmount,  const W3DTreeDrawModuleData *data)
{
	if (m_treeBuffer) {
		m_treeBuffer->addTree(id, location, scale, angle, randomScaleAmount, data);
	}
};

//=============================================================================
// BaseHeightMapRenderObjClass::removeTree
//=============================================================================
/** Adds a tree to the tree buffer.*/
//=============================================================================
void BaseHeightMapRenderObjClass::removeTree(DrawableID id)
{
	if (m_treeBuffer) {
		m_treeBuffer->removeTree(id);
	}
};

//=============================================================================
// BaseHeightMapRenderObjClass::removeAllTrees
//=============================================================================
/** Adds a tree to the tree buffer.*/
//=============================================================================
void BaseHeightMapRenderObjClass::removeAllTrees()
{
	if (m_treeBuffer) {
		m_treeBuffer->clearAllTrees();
	}
};

void BaseHeightMapRenderObjClass::streamClearTrees()
{
	if (m_treeBuffer) {
		m_treeBuffer->streamClearTrees();
	}
}

Int BaseHeightMapRenderObjClass::streamTreeCount() const
{
	return m_treeBuffer ? m_treeBuffer->getNumTrees() : 0;
}

Int BaseHeightMapRenderObjClass::gxToppleTrees(const Coord3D &c, Real rIn, Real rOut, Bool (*fells)(void *ctx, Real x, Real y), void *ctx)
{
	return m_treeBuffer ? m_treeBuffer->gxToppleRing(c, rIn, rOut, fells, ctx) : 0;
}

//=============================================================================
// BaseHeightMapRenderObjClass::updateTreePosition
//=============================================================================
/** Updates a tree's position and angle in the tree buffer.*/
//=============================================================================
Bool BaseHeightMapRenderObjClass::updateTreePosition(DrawableID id, Coord3D location, Real angle)
{
	if (m_treeBuffer) {
		return m_treeBuffer->updateTreePosition(id, location, angle);
	}
	return false;
};

//=============================================================================
// BaseHeightMapRenderObjClass::addProp
//=============================================================================
/** Adds a prop to the prop buffer.*/
//=============================================================================
void BaseHeightMapRenderObjClass::addProp(Int id, Coord3D location, Real angle, Real scale,
																					const AsciiString &modelName)
{
	if (m_propBuffer) {
		m_propBuffer->addProp(id, location, angle, scale, modelName);
	}
};


//=============================================================================
// BaseHeightMapRenderObjClass::removeProp
//=============================================================================
/** Removes a prop from the prop buffer.*/
//=============================================================================
void BaseHeightMapRenderObjClass::removeProp(Int id)
{
	if (m_propBuffer) {
		m_propBuffer->removeProp(id);
	}
};

//=============================================================================
// BaseHeightMapRenderObjClass::removeAllProps
//=============================================================================
/** Removes all props from the prop buffer.*/
//=============================================================================
void BaseHeightMapRenderObjClass::removeAllProps()
{
	if (m_propBuffer) {
		m_propBuffer->clearAllProps();
	}
};

//=============================================================================
// BaseHeightMapRenderObjClass::notifyShroudChanged
//=============================================================================
/** Notifies that the local shroud changed.*/
//=============================================================================
void BaseHeightMapRenderObjClass::notifyShroudChanged()
{
	if (m_propBuffer) {
		m_propBuffer->notifyShroudChanged();
	}
};

//=============================================================================
// BaseHeightMapRenderObjClass::addTerrainBib
//=============================================================================
/** Adds a terrainBib to the bib buffer.*/
//=============================================================================
void BaseHeightMapRenderObjClass::addTerrainBib(Vector3 corners[4],
																						ObjectID id, Bool highlight)
{
	if (m_bibBuffer)
		m_bibBuffer->addBib(corners, id, highlight);
};

//=============================================================================
// BaseHeightMapRenderObjClass::addTerrainBib
//=============================================================================
/** Adds a terrainBib to the bib buffer.*/
//=============================================================================
void BaseHeightMapRenderObjClass::addTerrainBibDrawable(Vector3 corners[4],
																						DrawableID id, Bool highlight)
{
	if (m_bibBuffer)
		m_bibBuffer->addBibDrawable(corners, id, highlight);
};

//=============================================================================
// BaseHeightMapRenderObjClass::removeAllTerrainBibs
//=============================================================================
/** Removes all terrainBib highlighting from the bib buffer.*/
//=============================================================================
void BaseHeightMapRenderObjClass::removeTerrainBibHighlighting()
{
	if (m_bibBuffer)
		m_bibBuffer->removeHighlighting(  );
};

//=============================================================================
// BaseHeightMapRenderObjClass::removeAllTerrainBibs
//=============================================================================
/** Removes all terrainBibs from the bib buffer.*/
//=============================================================================
void BaseHeightMapRenderObjClass::removeAllTerrainBibs()
{
	if (m_bibBuffer)
		m_bibBuffer->clearAllBibs(  );
};

//=============================================================================
// BaseHeightMapRenderObjClass::removeTerrainBib
//=============================================================================
/** Removes a terrainBib from the bib buffer.*/
//=============================================================================
void BaseHeightMapRenderObjClass::removeTerrainBib(ObjectID id)
{
	if (m_bibBuffer)
		m_bibBuffer->removeBib( id );
};

//=============================================================================
// BaseHeightMapRenderObjClass::removeTerrainBib
//=============================================================================
/** Removes a terrainBib from the bib buffer.*/
//=============================================================================
void BaseHeightMapRenderObjClass::removeTerrainBibDrawable(DrawableID id)
{
	if (m_bibBuffer)
		m_bibBuffer->removeBibDrawable( id );
};

//=============================================================================
// BaseHeightMapRenderObjClass::staticLightingChanged
//=============================================================================
/** Notification that all lighting needs to be recalculated. */
//=============================================================================
void BaseHeightMapRenderObjClass::staticLightingChanged()
{
	// Cause the terrain to get updated with new lighting.
	scheduleFullUpdate();

	// GeneralsX: Live water's foam caches the ground: rescan it all (a loaded save restores heights
	// through here, not through dirty rectangles). GXWaterLiveGlue.inl.
	gxWaterLiveTerrainReloaded();

	// Cause the scorches to get updated with new lighting.
	m_scorchesInBuffer = 0; // If we just allocated the buffers, we got no scorches in the buffer.
	m_curNumScorchVertices=0;
	m_curNumScorchIndices=0;
	if (m_roadBuffer)
		m_roadBuffer->updateLighting();

}

//=============================================================================
// BaseHeightMapRenderObjClass::streamTerrainChanged
//=============================================================================
/** GeneralsX @feature ZeroHourEarth 13/11/2026 World Exploration rewrote the height map (GXWorldStream.cpp): the
window scrolled by a chunk, or a streamed chunk was written into it. The height range every box around "all of the
terrain" is built from follows the map, pending dirty rectangles describe cells that have moved, and the drawn
terrain is rebuilt whole on the next frame (the draw window is a few hundred cells a side: one frame's work). */
//=============================================================================
void BaseHeightMapRenderObjClass::streamTerrainChanged()
{
	if (m_map == nullptr) {
		return;
	}
	m_minHeight = m_map->getMinSample() * MAP_HEIGHT_SCALE;
	m_maxHeight = m_map->getMaxSample() * MAP_HEIGHT_SCALE;
	m_numDirtyRegions = 0;
	staticLightingChanged();
	if (TheTacticalView) {
		TheTacticalView->onHeightMapChanged();
	}
}

void BaseHeightMapRenderObjClass::streamShiftCommon(Int dX, Int dY)
{
	if (m_map == nullptr) {
		return;
	}
	m_minHeight = m_map->getMinSample() * MAP_HEIGHT_SCALE;
	m_maxHeight = m_map->getMaxSample() * MAP_HEIGHT_SCALE;
	// a rectangle still waiting is the same ground at new cells; one that slid off the map goes
	const Int w = m_map->getXExtent(), h = m_map->getYExtent();
	Int kept = 0;
	for (Int i = 0; i < m_numDirtyRegions; i++) {
		IRegion2D r = m_dirtyRegions[i];
		r.lo.x -= dX; r.hi.x -= dX; r.lo.y -= dY; r.hi.y -= dY;
		if (r.lo.x < 0) r.lo.x = 0;
		if (r.lo.y < 0) r.lo.y = 0;
		if (r.hi.x > w - 1) r.hi.x = w - 1;
		if (r.hi.y > h - 1) r.hi.y = h - 1;
		if (r.lo.x > r.hi.x || r.lo.y > r.hi.y) continue;
		m_dirtyRegions[kept++] = r;
	}
	m_numDirtyRegions = kept;
	// as staticLightingChanged does, without its full rebuild
	gxWaterLiveTerrainReloaded();
	m_scorchesInBuffer = 0;
	m_curNumScorchVertices = 0;
	m_curNumScorchIndices = 0;
	if (m_roadBuffer)
		m_roadBuffer->updateLighting();
	if (TheTacticalView) {
		TheTacticalView->onHeightMapChanged();
	}
}

Bool BaseHeightMapRenderObjClass::streamTerrainRegionChanged(Int x0, Int y0, Int x1, Int y1)
{
	if (m_map == nullptr) {
		return TRUE;
	}
	m_minHeight = m_map->getMinSample() * MAP_HEIGHT_SCALE;
	m_maxHeight = m_map->getMaxSample() * MAP_HEIGHT_SCALE;
#ifdef DO_SCORCH
	// ZeroHourEarth 12/12/2026: the scorch marks lying on the cells that changed are laid on the ground again (a second hit
	// on the same spot digs deeper but adds no mark of its own - addScorch takes it for a duplicate)
	if (m_scorchesInBuffer > 0) {
		const Int b = m_map->getBorderSizeInline();
		const Real wx0 = (x0 - b) * MAP_XY_FACTOR, wy0 = (y0 - b) * MAP_XY_FACTOR;
		const Real wx1 = (x1 - b + 1) * MAP_XY_FACTOR, wy1 = (y1 - b + 1) * MAP_XY_FACTOR;
		for (Int i = 0; i < m_numScorches; i++) {
			const TScorch &s = m_scorches[i];
			if (s.location.X + s.radius < wx0 || s.location.X - s.radius > wx1 ||
				s.location.Y + s.radius < wy0 || s.location.Y - s.radius > wy1) continue;
			m_scorchesInBuffer = 0;
			break;
		}
	}
#endif
	if (m_needFullUpdate) {
		return TRUE;		// the whole terrain is rebuilt next frame anyway
	}
	// inside the map: a chunk on the window's edge plus its margin reaches past it, and doPartialUpdate's tile scan
	// (getExtraAlphaUVData by y * width + x) would wrap a column past the edge onto the next row
	const Int w = m_map->getXExtent(), h = m_map->getYExtent();
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > w - 1) x1 = w - 1;
	if (y1 > h - 1) y1 = h - 1;
	if (x0 > x1 || y0 > y1) {
		return TRUE;
	}
	IRegion2D cells;
	cells.lo.x = x0; cells.lo.y = y0;
	cells.hi.x = x1; cells.hi.y = y1;
	// a rectangle it touches takes it (neighbouring chunks of one frame), else a free one
	Int target = -1;
	for (Int i = 0; i < m_numDirtyRegions && target < 0; i++) {
		const IRegion2D &r = m_dirtyRegions[i];
		if (cells.lo.x <= r.hi.x + 1 && r.lo.x <= cells.hi.x + 1 && cells.lo.y <= r.hi.y + 1 && r.lo.y <= cells.hi.y + 1)
			target = i;
	}
	if (target >= 0) {
		IRegion2D &r = m_dirtyRegions[target];
		if (cells.lo.x < r.lo.x) r.lo.x = cells.lo.x;
		if (cells.lo.y < r.lo.y) r.lo.y = cells.lo.y;
		if (cells.hi.x > r.hi.x) r.hi.x = cells.hi.x;
		if (cells.hi.y > r.hi.y) r.hi.y = cells.hi.y;
	} else if (m_numDirtyRegions < MAX_DIRTY_REGIONS) {
		m_dirtyRegions[m_numDirtyRegions++] = cells;
	} else {
		// ZeroHourEarth 27/11/2026: every slot taken - the rectangle it enlarges least takes it (as terrainHeightChanged
		// does), unless that one would grow past a quarter of the map: then the whole rebuild (FALSE), as before
		Int best = -1;
		long long bestGrowth = 0;
		for (Int i = 0; i < m_numDirtyRegions; i++) {
			const IRegion2D &r = m_dirtyRegions[i];
			const long long gw = (r.hi.x > cells.hi.x ? r.hi.x : cells.hi.x) - (r.lo.x < cells.lo.x ? r.lo.x : cells.lo.x) + 1;
			const long long gh = (r.hi.y > cells.hi.y ? r.hi.y : cells.hi.y) - (r.lo.y < cells.lo.y ? r.lo.y : cells.lo.y) + 1;
			const long long growth = gw * gh - (long long)(r.hi.x - r.lo.x + 1) * (r.hi.y - r.lo.y + 1);
			if (best < 0 || growth < bestGrowth) { best = i; bestGrowth = growth; }
		}
		IRegion2D &r = m_dirtyRegions[best];
		IRegion2D u = r;
		if (cells.lo.x < u.lo.x) u.lo.x = cells.lo.x;
		if (cells.lo.y < u.lo.y) u.lo.y = cells.lo.y;
		if (cells.hi.x > u.hi.x) u.hi.x = cells.hi.x;
		if (cells.hi.y > u.hi.y) u.hi.y = cells.hi.y;
		if ((long long)(u.hi.x - u.lo.x + 1) * (u.hi.y - u.lo.y + 1) * 4 > (long long)w * h) {
			return FALSE;
		}
		r = u;
	}
	if (TheTacticalView) {
		TheTacticalView->onHeightMapChanged();
	}
	return TRUE;
}

/** GeneralsX @feature ZeroHourEarth 13/11/2026 The streamed water areas were made again (a shift, a chunk that
came): the terrain tiles that blend softly into the water are found again - only under the water areas (`boxes`:
x0 y0 x1 y1 world units each), a whole-map scan is ~330,000 tiles. */
void BaseHeightMapRenderObjClass::streamWaterChanged(const Int *boxes, Int count)
{
	if (m_map == nullptr) {
		return;
	}
	m_numShoreLineTiles = 0;
	if (!m_shoreLineTilePositions) {
		m_shoreLineTilePositions = NEW shoreLineTileInfo[DEFAULT_MAX_MAP_SHORELINE_TILES];
		m_shoreLineTilePositionsSize = DEFAULT_MAX_MAP_SHORELINE_TILES;
	}
	m_gxShoreSeen.clear();
	if (count > 0 && TheWaterTransparency->m_transparentWaterDepth != 0 && TheGlobalData->m_showSoftWaterEdge) {
		// every tile under a box once (boxes of neighbouring brooks overlap), then one sort, as a full scan leaves them
		const Int border = m_map->getBorderSizeInline();
		const Int w = m_map->getXExtent() - 1, h = m_map->getYExtent() - 1;
		m_gxShoreSeen.assign((size_t)(w * h), 0);		// kept: streamWaterAdded adds to it
		std::vector<UnsignedByte> &seen = m_gxShoreSeen;
		// GeneralsX @perf ZeroHourEarth 25/11/2026: a box's corners' water heights looked up once each, when a tile first
		// needs them (a corner is shared by four tiles; the lookup was most of this - 18-38 ms a shift); the tiles as before
		std::vector<Real> corner;
		const Real kUnknown = -1.0e30f;
		for (Int k = 0; k < count; k++) {
			const Int *b = boxes + 4 * k;
			const Int i0 = std::max((Int)(b[0] / MAP_XY_FACTOR) + border - 1, 0), i1 = std::min((Int)(b[2] / MAP_XY_FACTOR) + border + 2, w);
			const Int j0 = std::max((Int)(b[1] / MAP_XY_FACTOR) + border - 1, 0), j1 = std::min((Int)(b[3] / MAP_XY_FACTOR) + border + 2, h);
			if (i0 >= i1 || j0 >= j1) continue;
			const Int cw = i1 - i0 + 1;		// the box's corners: i0..i1, j0..j1
			corner.assign((size_t)cw * (j1 - j0 + 1), kUnknown);
			auto zAt = [&](Int vi, Int vj) -> Real {
				Real &z = corner[(size_t)(vj - j0) * cw + (vi - i0)];
				if (z == kUnknown) z = TheWaterRenderObj->getWaterHeight((vi - border) * MAP_XY_FACTOR, (vj - border) * MAP_XY_FACTOR);
				return z;
			};
			for (Int j = j0; j < j1; j++) {
				for (Int i = i0; i < i1; i++) {
					UnsignedByte &s = seen[(size_t)(j * w + i)];
					if (s) continue;
					s = 1;
					updateShorelineTileZ(i, j, border, m_map, zAt(i, j), zAt(i + 1, j), zAt(i + 1, j + 1), zAt(i, j + 1));
				}
			}
		}
		// ZHE_SHORECHECK=1 (a test aid): the tiles again by updateShorelineTile itself, compared byte for byte
		static const Bool s_check = getenv("ZHE_SHORECHECK") != nullptr && getenv("ZHE_SHORECHECK")[0] == '1';
		if (s_check) {
			std::vector<shoreLineTileInfo> mine(m_shoreLineTilePositions, m_shoreLineTilePositions + m_numShoreLineTiles);
			m_numShoreLineTiles = 0;
			std::vector<UnsignedByte> seen2((size_t)(w * h), 0);
			for (Int k = 0; k < count; k++) {
				const Int *b = boxes + 4 * k;
				const Int i0 = std::max((Int)(b[0] / MAP_XY_FACTOR) + border - 1, 0), i1 = std::min((Int)(b[2] / MAP_XY_FACTOR) + border + 2, w);
				const Int j0 = std::max((Int)(b[1] / MAP_XY_FACTOR) + border - 1, 0), j1 = std::min((Int)(b[3] / MAP_XY_FACTOR) + border + 2, h);
				for (Int j = j0; j < j1; j++)
					for (Int i = i0; i < i1; i++) {
						if (seen2[(size_t)(j * w + i)]) continue;
						seen2[(size_t)(j * w + i)] = 1;
						updateShorelineTile(i, j, border, m_map);
					}
			}
			const Bool same = (size_t)m_numShoreLineTiles == mine.size() &&
				memcmp(mine.data(), m_shoreLineTilePositions, mine.size() * sizeof(shoreLineTileInfo)) == 0;
			fprintf(stderr, "[WORLD] shoreline check: %d tiles, %s\n", (Int)mine.size(), same ? "the same" : "DIFFERENT");
		}
		const Bool xMajor = (m_map->getXExtent() - 1) > (m_map->getYExtent() - 1);
		if (xMajor)
			std::sort(m_shoreLineTilePositions, m_shoreLineTilePositions + m_numShoreLineTiles,
				[](const shoreLineTileInfo &a, const shoreLineTileInfo &b) {
					const UnsignedInt ka = ((a.m_xy & 0xffff) << 16) | ((UnsignedInt)a.m_xy >> 16);
					const UnsignedInt kb = ((b.m_xy & 0xffff) << 16) | ((UnsignedInt)b.m_xy >> 16);
					return ka < kb;
				});
		else
			std::sort(m_shoreLineTilePositions, m_shoreLineTilePositions + m_numShoreLineTiles,
				[](const shoreLineTileInfo &a, const shoreLineTileInfo &b) { return (UnsignedInt)a.m_xy < (UnsignedInt)b.m_xy; });
	}
	recordShoreLineSortInfos();
}

/** GeneralsX @perf ZeroHourEarth 28/11/2026: the world's shift - the ground slid dx, dy cells (toward lower indices), the
water with it: every shore tile the same, dx, dy cells further down (its vertices as far in world units), those slid off
dropped; the seen marks slid alike. The strip that came in is then streamWaterAdded's (its boxes' tiles not seen yet) -
the whole scan again took ~24 ms of every shift. FALSE (nothing done): no list to slide - the caller scans it all. */
Bool BaseHeightMapRenderObjClass::gxShiftShoreline(Int dx, Int dy)
{
	if (m_map == nullptr || m_shoreLineTilePositions == nullptr) {
		return FALSE;
	}
	const Int w = m_map->getXExtent() - 1, h = m_map->getYExtent() - 1;
	if (m_gxShoreSeen.size() != (size_t)(w * h)) {
		return FALSE;
	}
	const Real ox = (Real)dx * MAP_XY_FACTOR, oy = (Real)dy * MAP_XY_FACTOR;
	// the seam with the strip that came: looked at again (its water areas and heights there changed with the strip - a
	// test against the whole scan found a few tiles there off): kSeam cells on this side of it, and the strip itself
	const Int kSeam = 4;
	// (and the far side's edge: its water areas' chunks went out of the window - the whole scan's boxes no longer reach
	// the tiles there; another test found those)
	auto inFresh = [&](Int x, Int y) -> Bool {
		if (dx > 0 && (x >= w - dx - kSeam || x < kSeam)) return TRUE;
		if (dx < 0 && (x < -dx + kSeam || x >= w - kSeam)) return TRUE;
		if (dy > 0 && (y >= h - dy - kSeam || y < kSeam)) return TRUE;
		if (dy < 0 && (y < -dy + kSeam || y >= h - kSeam)) return TRUE;
		return FALSE;
	};
	Int kept = 0;
	for (Int t = 0; t < m_numShoreLineTiles; t++) {
		shoreLineTileInfo s = m_shoreLineTilePositions[t];
		const Int x = (s.m_xy & 0xffff) - dx, y = (Int)((UnsignedInt)s.m_xy >> 16) - dy;
		if (x < 0 || y < 0 || x >= w || y >= h || inFresh(x, y)) continue;
		s.m_xy = x | (y << 16);
		for (Int v = 0; v < 4; v++) {
			s.verts[v * 3] -= ox;
			s.verts[v * 3 + 1] -= oy;
		}
		m_shoreLineTilePositions[kept++] = s;		// (kept <= t: in place, in order)
	}
	m_numShoreLineTiles = kept;
	std::vector<UnsignedByte> seen((size_t)(w * h), 0);
	for (Int j = 0; j < h; j++) {
		const Int sj = j + dy;
		if (sj < 0 || sj >= h) continue;
		for (Int i = 0; i < w; i++) {
			const Int si = i + dx;
			if (si >= 0 && si < w && !inFresh(i, j)) seen[(size_t)(j * w + i)] = m_gxShoreSeen[(size_t)(sj * w + si)];
		}
	}
	m_gxShoreSeen.swap(seen);
	recordShoreLineSortInfos();
	return TRUE;
}

/** GeneralsX @feature ZeroHourEarth 20/11/2026: water areas added since streamWaterChanged (a chunk that came late):
only the tiles under the new boxes not seen yet are looked at, then the list is sorted again. */
void BaseHeightMapRenderObjClass::streamWaterAdded(const Int *boxes, Int count)
{
	if (m_map == nullptr || m_shoreLineTilePositions == nullptr || count <= 0) {
		return;
	}
	if (!(TheWaterTransparency->m_transparentWaterDepth != 0 && TheGlobalData->m_showSoftWaterEdge)) {
		return;
	}
	const Int border = m_map->getBorderSizeInline();
	const Int w = m_map->getXExtent() - 1, h = m_map->getYExtent() - 1;
	if (m_gxShoreSeen.size() != (size_t)(w * h)) {
		// no full scan of this map yet: the tiles already listed are the seen ones
		m_gxShoreSeen.assign((size_t)(w * h), 0);
		for (Int t = 0; t < m_numShoreLineTiles; t++) {
			const Int x = m_shoreLineTilePositions[t].m_xy & 0xffff, y = (UnsignedInt)m_shoreLineTilePositions[t].m_xy >> 16;
			if (x >= 0 && y >= 0 && x < w && y < h) m_gxShoreSeen[(size_t)(y * w + x)] = 1;
		}
	}
	const Int before = m_numShoreLineTiles;
	for (Int k = 0; k < count; k++) {
		const Int *b = boxes + 4 * k;
		const Int i0 = std::max((Int)(b[0] / MAP_XY_FACTOR) + border - 1, 0), i1 = std::min((Int)(b[2] / MAP_XY_FACTOR) + border + 2, w);
		const Int j0 = std::max((Int)(b[1] / MAP_XY_FACTOR) + border - 1, 0), j1 = std::min((Int)(b[3] / MAP_XY_FACTOR) + border + 2, h);
		for (Int j = j0; j < j1; j++) {
			for (Int i = i0; i < i1; i++) {
				UnsignedByte &s = m_gxShoreSeen[(size_t)(j * w + i)];
				if (s) continue;
				s = 1;
				updateShorelineTile(i, j, border, m_map);
			}
		}
	}
	if (m_numShoreLineTiles == before) {
		return;
	}
	const Bool xMajor = (m_map->getXExtent() - 1) > (m_map->getYExtent() - 1);
	if (xMajor)
		std::sort(m_shoreLineTilePositions, m_shoreLineTilePositions + m_numShoreLineTiles,
			[](const shoreLineTileInfo &a, const shoreLineTileInfo &b) {
				const UnsignedInt ka = ((a.m_xy & 0xffff) << 16) | ((UnsignedInt)a.m_xy >> 16);
				const UnsignedInt kb = ((b.m_xy & 0xffff) << 16) | ((UnsignedInt)b.m_xy >> 16);
				return ka < kb;
			});
	else
		std::sort(m_shoreLineTilePositions, m_shoreLineTilePositions + m_numShoreLineTiles,
			[](const shoreLineTileInfo &a, const shoreLineTileInfo &b) { return (UnsignedInt)a.m_xy < (UnsignedInt)b.m_xy; });
	recordShoreLineSortInfos();
}

#if RTS_ZEROHOUR
//=============================================================================
// BaseHeightMapRenderObjClass::streamSetRoads
//=============================================================================
Int BaseHeightMapRenderObjClass::streamSetRoads(const W3DRoadStreamSegment *segments, Int count)
{
	if (m_roadBuffer == nullptr) {
		return 0;
	}
	if (count < 0) {
		m_roadBuffer->clearStreamRoads();
		return 0;
	}
	m_roadBuffer->loadStreamRoads(segments, count);
	return m_roadBuffer->getNumRoadSegments();
}

Int BaseHeightMapRenderObjClass::streamAdoptRoads(W3DRoadBuffer *graph)
{
	if (m_roadBuffer == nullptr) {
		delete graph;
		return 0;
	}
	m_roadBuffer->adoptStreamGraph(graph);
	return m_roadBuffer->getNumRoadSegments();
}

Bool BaseHeightMapRenderObjClass::streamPreloadRoads(W3DRoadBuffer *graph, double budgetMs)
{
	return graph == nullptr || graph->preloadStreamGraphSome(m_roadBuffer, budgetMs);
}

void BaseHeightMapRenderObjClass::streamRoadTypeIds(std::vector<Int> &ids)
{
	ids.clear();
	if (m_roadBuffer != nullptr) m_roadBuffer->streamTypeIds(ids);
}

void BaseHeightMapRenderObjClass::streamTranslateRoads(Real dx, Real dy)
{
	if (m_roadBuffer != nullptr) {
		m_roadBuffer->translateStreamRoads(dx, dy);
	}
}

Int BaseHeightMapRenderObjClass::streamSetBridges(const W3DStreamBridge *bridges, Int count)
{
	if (m_bridgeBuffer == nullptr || TheTerrainLogic == nullptr || TheAI == nullptr || TheAI->pathfinder() == nullptr) {
		return 0;
	}
	// the old ones: logic (and its GenericBridge object), pathfinder layer, model
	for (Bridge *bridge = TheTerrainLogic->getFirstBridge(); bridge != nullptr; bridge = TheTerrainLogic->getFirstBridge()) {
		const PathfindLayerEnum layer = bridge->getLayer();
		TheTerrainLogic->deleteBridge(bridge);
		TheAI->pathfinder()->releaseBridgeLayer(layer);
	}
	m_bridgeBuffer->clearAllBridges();
	Dict props;
	for (Int i = 0; i < count; i++) {
		const W3DStreamBridge &b = bridges[i];
		const Int slot = m_bridgeBuffer->m_numBridges;
		m_bridgeBuffer->addBridge(Vector3(b.x1, b.y1, b.z1), Vector3(b.x2, b.y2, b.z2), AsciiString(b.name),
			(W3DTerrainLogic *)TheTerrainLogic, &props, b.width);
		if (b.model.body && m_bridgeBuffer->m_numBridges > slot)
			m_bridgeBuffer->m_bridges[slot].setStreamModel(b.model);
	}
	Int standing = 0;
	for (Bridge *bridge = TheTerrainLogic->getFirstBridge(); bridge != nullptr; bridge = bridge->getNext()) {
		++standing;
	}
	return standing;
}

Int BaseHeightMapRenderObjClass::streamSetBridgeModels(const W3DStreamBridge *bridges, Int count)
{
	if (m_bridgeBuffer == nullptr) {
		return 0;
	}
	W3DBridgeBuffer &buffer = *m_bridgeBuffer;
	// those that stand already stay (their models need not be made again as chunks come and go); the places of the gone are
	// left empty, for the new
	std::vector<char> stands((size_t)count, 0);
	std::vector<Int> empty;
	Int standing = 0;
	for (Int k = 0; k < buffer.m_numBridges; k++) {
		W3DBridge &old = buffer.m_bridges[k];
		if (!old.isModelOnly()) {
			continue;
		}
		Bool stays = false;
		for (Int i = 0; i < count && !stays && !old.isEmpty(); i++) {
			const W3DStreamBridge &b = bridges[i];
			if (!stands[i] && *old.getStart() == Vector3(b.x1, b.y1, b.z1) && *old.getEnd() == Vector3(b.x2, b.y2, b.z2)
					&& old.getTemplateName().compare(b.name) == 0
					&& old.streamModelId() == (b.model.body ? b.model.body->id : 0)) {
				stands[i] = 1;
				stays = true;
			}
		}
		if (stays) {
			standing++;
		} else {
			old.makeEmpty();
			empty.push_back(k);
		}
	}
	size_t used = 0;
	for (Int i = 0; i < count; i++) {
		if (stands[i]) {
			continue;
		}
		const W3DStreamBridge &b = bridges[i];
		const Int all = buffer.m_numBridges;
		const Bool reuse = used < empty.size();
		const Int slot = reuse ? empty[used] : all;
		buffer.m_numBridges = slot;		// (addBridge puts it there)
		buffer.addBridge(Vector3(b.x1, b.y1, b.z1), Vector3(b.x2, b.y2, b.z2), AsciiString(b.name), nullptr, nullptr, b.width);
		if (buffer.m_numBridges > slot) {
			if (b.model.body) buffer.m_bridges[slot].setStreamModel(b.model);
			standing++;
			if (reuse) {
				used++;
			}
		}
		if (reuse) {
			buffer.m_numBridges = all;
		}
	}
	buffer.m_curNumBridgeIndices = 0;		// the draw buffers are filled again at the next update
	return standing;
}
#endif

//=============================================================================
// BaseHeightMapRenderObjClass::terrainHeightChanged
//=============================================================================
/** GeneralsX: One cell was lowered - a building foundation flattening its footprint
(TerrainLogic::flattenTerrain -> W3DTerrainVisual::setRawMapHeight, inside the LOGIC tick, up to 9 calls per cell).
The cell only joins a dirty rectangle (one per patch), which the client rebuilds once per frame (flushTerrainHeightChanges),
instead of a staticLightingChanged() rebuild and relight of every vertex in the terrain draw window on the
next frame plus an O(roads) road relight per cell right here in the sim tick; the idea is Reforged
db089e4's.
Runs on headless peers too (they have this render object but no road buffer and no vertex buffers), so nothing here
touches render resources. */
//=============================================================================
void BaseHeightMapRenderObjClass::terrainHeightChanged(Int x, Int y)
{
	++TheGxTerrainRenderRev;	// R-1: a height moved; the render caches rebuild (HeightMap.h)
	// Two cells either side: a vertex takes its normal and lighting from its neighbours.
	const Int PAD = 2;
	IRegion2D cell;
	cell.lo.x = x - PAD;
	cell.lo.y = y - PAD;
	cell.hi.x = x + PAD;
	cell.hi.y = y + PAD;
	// The patch this cell touches (one foundation's cells always touch each other); else a new patch; with every slot
	// taken, the patch the cell enlarges least - never one rectangle spanning two distant foundations while a slot is free.
	Int target = -1;
	for (Int i = 0; i < m_numDirtyRegions && target < 0; i++) {
		const IRegion2D &r = m_dirtyRegions[i];
		if (cell.lo.x <= r.hi.x && r.lo.x <= cell.hi.x && cell.lo.y <= r.hi.y && r.lo.y <= cell.hi.y)
			target = i;
	}
	if (target < 0 && m_numDirtyRegions < MAX_DIRTY_REGIONS) {
		m_dirtyRegions[m_numDirtyRegions++] = cell;
	} else {
		if (target < 0) {
			Int bestGrowth = 0;
			for (Int i = 0; i < m_numDirtyRegions; i++) {
				const IRegion2D &r = m_dirtyRegions[i];
				const Int w = (r.hi.x > cell.hi.x ? r.hi.x : cell.hi.x) - (r.lo.x < cell.lo.x ? r.lo.x : cell.lo.x) + 1;
				const Int h = (r.hi.y > cell.hi.y ? r.hi.y : cell.hi.y) - (r.lo.y < cell.lo.y ? r.lo.y : cell.lo.y) + 1;
				const Int growth = w * h - (r.hi.x - r.lo.x + 1) * (r.hi.y - r.lo.y + 1);
				if (target < 0 || growth < bestGrowth) {
					target = i;
					bestGrowth = growth;
				}
			}
		}
		IRegion2D &r = m_dirtyRegions[target];
		if (cell.lo.x < r.lo.x) r.lo.x = cell.lo.x;
		if (cell.lo.y < r.lo.y) r.lo.y = cell.lo.y;
		if (cell.hi.x > r.hi.x) r.hi.x = cell.hi.x;
		if (cell.hi.y > r.hi.y) r.hi.y = cell.hi.y;
	}
	// The screen-to-terrain pick cache reads this ground: clicks must not resolve against the pre-flatten surface.
	if (TheTacticalView) {
		TheTacticalView->onHeightMapChanged();
	}
}

//=============================================================================
// BaseHeightMapRenderObjClass::flushTerrainHeightChanges
//=============================================================================
/** Client frame: rebuild and relight each dirty rectangle through doPartialUpdate (the call WorldBuilder uses for
the same job), then redo the road and scorch lighting once, as staticLightingChanged did once per cell. Returns the
cells the partial updates actually rebuilt (clipped to the draw window): 0 when none ran - headless, a pending full
update that rebuilds everything, or every patch outside the drawn terrain. */
//=============================================================================
Int BaseHeightMapRenderObjClass::flushTerrainHeightChanges(RefRenderObjListIterator *pLightsIterator)
{
	const Int count = m_numDirtyRegions;
	if (count == 0) {
		return 0;
	}
	m_numDirtyRegions = 0;
	if (TheGlobalData->m_headless || m_map == nullptr) {
		return 0; // nothing is drawn
	}
	// GeneralsX: Live water's shoreline foam caches the ground it lies on: the cells in these
	// rectangles are scanned again (GXWaterLiveGlue.inl). A partial update or a pending full one alike.
	const std::chrono::steady_clock::time_point gxT0 = std::chrono::steady_clock::now();
	for (Int i = 0; i < count; i++)
		gxWaterLiveTerrainChanged(m_dirtyRegions[i].lo.x, m_dirtyRegions[i].lo.y, m_dirtyRegions[i].hi.x, m_dirtyRegions[i].hi.y);
	{
		static const Bool s_gxTrace = getenv("ZHE_TRACE") != nullptr;		// ZeroHourEarth: what a big flush costs
		const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - gxT0).count();
		if (s_gxTrace && ms >= 5.0)
			fprintf(stderr, "[WORLD] flush terrain: live water foam %.1f ms for %d rectangle(s)\n", ms, count);
	}
	Int cells = 0;
	if (!m_needFullUpdate) { // a pending full update rebuilds every vertex anyway
		for (Int i = 0; i < count; i++) {
			m_partialUpdateCells = 0;
			doPartialUpdate(m_dirtyRegions[i], m_map, pLightsIterator);
			cells += m_partialUpdateCells;	// what was rebuilt, not what was asked: 0 for a patch outside the draw window
		}
	}
	m_scorchesInBuffer = 0;
	m_curNumScorchVertices=0;
	m_curNumScorchIndices=0;
#ifdef DO_ROADS
	if (m_roadBuffer)
		m_roadBuffer->updateLighting();
#endif
	return cells;
}

//=============================================================================
// BaseHeightMapRenderObjClass::setTimeOfDay
//=============================================================================
/** When the time of day changes, the lighting changes and we need to update. */
//=============================================================================
void BaseHeightMapRenderObjClass::setTimeOfDay( TimeOfDay tod )
{
	staticLightingChanged();
}

//=============================================================================
// BaseHeightMapRenderObjClass::Notify_Added
//=============================================================================
/** W3D render object method, we use it to add ourselves to tthe update
list, so On_Frame_Update gets called. */
//=============================================================================
void BaseHeightMapRenderObjClass::Notify_Added(SceneClass * scene)
{
	RenderObjClass::Notify_Added(scene);
	scene->Register(this,SceneClass::ON_FRAME_UPDATE);
}

//=============================================================================
// BaseHeightMapRenderObjClass::updateCenter
//=============================================================================
/** Updates the positioning of the drawn portion of the height map in the
heightmap.  As the view slides around, this determines what is the actually
rendered portion of the terrain.  Only a 96x96 section is rendered at any time,
even though maps can be up to 1024x1024.  This function determines which subset
is rendered. */
//=============================================================================
void BaseHeightMapRenderObjClass::updateCenter(CameraClass *camera, const Vector3 *cameraPivot, RefRenderObjListIterator *pLightsIterator)
{
	if (m_map==nullptr) {
		return;
	}
	if (m_updating) {
		return;
	}

	if (m_treeBuffer) {
		m_treeBuffer->doFullUpdate();	// Tell the trees to update for view change.
	}
	if (m_propBuffer) {
		m_propBuffer->doFullUpdate();	// Tell the trees to update for view change.
	}
	m_updating = true;
#ifdef DO_ROADS
	if (m_roadBuffer) {
		m_roadBuffer->updateCenter();
	}
#endif
	if (m_needFullUpdate) {
		m_bridgeBuffer->doFullUpdate();
		m_bridgeBuffer->updateCenter(camera, pLightsIterator);
		m_updating = false;
		return;
	}
	m_bridgeBuffer->updateCenter(camera, pLightsIterator);
	m_updating = false;
}

//=============================================================================
// BaseHeightMapRenderObjClass::Render
//=============================================================================
/** Renders (draws) the terrain. */
//=============================================================================
//DECLARE_PERF_TIMER(Terrain_Render)

void BaseHeightMapRenderObjClass::Render(RenderInfoClass & rinfo)
{

}

/**Render parts of terrain that are along the coast line and have vertices directly under the
water plane.  Applying a custom render to these polygons allows for a smoother land->water
transition*/
void BaseHeightMapRenderObjClass::renderShoreLines(CameraClass *pCamera)
{
	if (!TheGlobalData->m_isWorldBuilder)	//use faster version optimized for game and not world builder?
	{	renderShoreLinesSorted(pCamera);
		return;
	}

	m_numVisibleShoreLineTiles=0;

	if (!TheGlobalData->m_showSoftWaterEdge || TheWaterTransparency->m_transparentWaterDepth==0 || m_numShoreLineTiles == 0)
		return;

	//Check if video card is capable of using this effect
	if (DX8Wrapper::getBackBufferFormat() != WW3D_FORMAT_A8R8G8B8)
		return;	//can't apply effect on cards without destination alpha

	Int vertexCount = 0;
	Int indexCount = 0;
	Int drawEdgeY=m_map->getDrawOrgY()+m_map->getDrawHeight()-1;
	Int drawEdgeX=m_map->getDrawOrgX()+m_map->getDrawWidth()-1;
	if (drawEdgeX > (m_map->getXExtent()-1))
		drawEdgeX = m_map->getXExtent()-1;
	if (drawEdgeY > (m_map->getYExtent()-1))
		drawEdgeY = m_map->getYExtent()-1;
	Int drawStartX=m_map->getDrawOrgX();
	Int drawStartY=m_map->getDrawOrgY();
	Int j=0;

	ShaderClass unlitShader=ShaderClass::_PresetOpaque2DShader;
	unlitShader.Set_Depth_Compare(ShaderClass::PASS_LEQUAL);
	DX8Wrapper::Set_Shader(unlitShader);
	VertexMaterialClass *vmat=VertexMaterialClass::Get_Preset(VertexMaterialClass::PRELIT_DIFFUSE);
	DX8Wrapper::Set_Material(vmat);
	REF_PTR_RELEASE(vmat);
	DX8Wrapper::Set_Texture(0,m_destAlphaTexture);
	DX8Wrapper::Set_Transform(D3DTS_WORLD,Matrix3D(true));
	//Enabled writes to destination alpha only
	DX8Wrapper::Set_DX8_Render_State(D3DRS_COLORWRITEENABLE,D3DCOLORWRITEENABLE_ALPHA);
	DX8Wrapper::Set_DX8_Texture_Stage_State(0,  D3DTSS_TEXCOORDINDEX, 0);


	while (j != m_numShoreLineTiles)
	{
		DynamicVBAccessClass vb_access(BUFFER_TYPE_DYNAMIC_DX8,dynamic_fvf_type,DEFAULT_MAX_BATCH_SHORELINE_TILES*4);
		DynamicIBAccessClass ib_access(BUFFER_TYPE_DYNAMIC_DX8,DEFAULT_MAX_BATCH_SHORELINE_TILES*6);

		{	//Need to put this in another code block so vb/ib gets automatically locked/unlocked by destructors
			DynamicVBAccessClass::WriteLockClass lock(&vb_access);
			VertexFormatXYZNDUV2 *vb= lock.Get_Formatted_Vertex_Array();
			DynamicIBAccessClass::WriteLockClass lockib(&ib_access);
			UnsignedShort *ib=lockib.Get_Index_Array();
			if (!ib || !vb)
			{	DX8Wrapper::Set_DX8_Render_State(D3DRS_COLORWRITEENABLE,D3DCOLORWRITEENABLE_BLUE|D3DCOLORWRITEENABLE_GREEN|D3DCOLORWRITEENABLE_RED);
				return;
			}

			//Loop over visible terrain and extract all the tiles that need shoreline blend
			for (; j<m_numShoreLineTiles; j++)
			{
				if (vertexCount >= (DEFAULT_MAX_BATCH_SHORELINE_TILES*4))
					break;	//no room in vertex buffer

				shoreLineTileInfo *shoreInfo=&m_shoreLineTilePositions[j];

				Int x = shoreInfo->m_xy & 0xffff;
				Int y = shoreInfo->m_xy >> 16;

				if (x >= drawStartX && x < drawEdgeX &&	y >= drawStartY && y < drawEdgeY)
				{	//this tile is inside visible region

					vb->x = shoreInfo->verts[0];
					vb->y = shoreInfo->verts[1];
					vb->z = shoreInfo->verts[2];
					vb->nx=0;	//filling these to keep AGP write buffer happy.
					vb->ny=0;
					vb->nz=0;
					vb->diffuse=0;
					vb->u1=shoreInfo->t0;
					vb->v1=0;
					vb->u2=0;
					vb->v2=0;
					vb++;

					vb->x = shoreInfo->verts[3];
					vb->y = shoreInfo->verts[4];
					vb->z = shoreInfo->verts[5];
					vb->nx=0;	//filling these to keep AGP write buffer happy.
					vb->ny=0;
					vb->nz=0;
					vb->diffuse=0;
					vb->u1=shoreInfo->t1;
					vb->v1=0;
					vb->u2=0;
					vb->v2=0;
					vb++;

					vb->x = shoreInfo->verts[6];
					vb->y = shoreInfo->verts[7];
					vb->z = shoreInfo->verts[8];
					vb->nx=0;	//filling these to keep AGP write buffer happy.
					vb->ny=0;
					vb->nz=0;
					vb->diffuse=0;
					vb->u1=shoreInfo->t2;
					vb->v1=0;
					vb->u2=0;
					vb->v2=0;
					vb++;

					vb->x = shoreInfo->verts[9];
					vb->y = shoreInfo->verts[10];
					vb->z = shoreInfo->verts[11];
					vb->nx=0;	//filling these to keep AGP write buffer happy.
					vb->ny=0;
					vb->nz=0;
					vb->diffuse=0;
					vb->u1=shoreInfo->t3;
					vb->v1=0;
					vb->u2=0;
					vb->v2=0;
					vb++;

					if (m_map->getQuickFlipState(x,y))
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
		}

		if (indexCount > 0 && vertexCount > 0)
		{
			DX8Wrapper::Set_Index_Buffer(ib_access,0);
			DX8Wrapper::Set_Vertex_Buffer(vb_access);
			DX8Wrapper::Draw_Triangles(	0,indexCount/3, 0,	vertexCount);	//draw a quad, 2 triangles, 4 verts
			m_numVisibleShoreLineTiles += indexCount/6;
		}

		vertexCount=0;
		indexCount=0;
	}

	//Disable writes to destination alpha
	DX8Wrapper::Set_DX8_Render_State(D3DRS_COLORWRITEENABLE,D3DCOLORWRITEENABLE_BLUE|D3DCOLORWRITEENABLE_GREEN|D3DCOLORWRITEENABLE_RED);
	ShaderClass::Invalidate();
}

/**Render parts of terrain that are along the coast line and have vertices directly under the
water plane.  Applying a custom render to these polygons allows for a smoother land->water
transition.  This version is exactly like the one above but optimized for the case where tiles
are assumed to be sorted.  Not used by World Builder. */
void BaseHeightMapRenderObjClass::renderShoreLinesSorted(CameraClass *pCamera)
{
	// GeneralsX: RA3 water's tint pass draws these same tiles once more under its own state
	// (gxWaterRA3TintBegin, from the terrain render): then neither the state below nor the visible-tile count is touched.
	const Bool gxTint = gxWaterRA3TintPassOn() ? TRUE : FALSE;
	if (!gxTint)
	m_numVisibleShoreLineTiles=0;

	if (!TheGlobalData->m_showSoftWaterEdge || TheWaterTransparency->m_transparentWaterDepth==0 || m_numShoreLineTiles == 0)
		return;

	//Check if video card is capable of using this effect
	if (DX8Wrapper::getBackBufferFormat() != WW3D_FORMAT_A8R8G8B8)
		return;	//can't apply effect on cards without destination alpha

	Int vertexCount = 0;
	Int indexCount = 0;
	Int drawEdgeY=m_map->getDrawOrgY()+m_map->getDrawHeight()-1;
	Int drawEdgeX=m_map->getDrawOrgX()+m_map->getDrawWidth()-1;
	if (drawEdgeX > (m_map->getXExtent()-1))
		drawEdgeX = m_map->getXExtent()-1;
	if (drawEdgeY > (m_map->getYExtent()-1))
		drawEdgeY = m_map->getYExtent()-1;
	Int drawStartX=m_map->getDrawOrgX();
	Int drawStartY=m_map->getDrawOrgY();

	if (m_shoreLineSortInfosXMajor)	//map is wider than taller.
	{
		//Clamp the major map axis to available shoreline tiles.
		if (m_shoreLineTileSortMinCoordinate > drawStartX)
			drawStartX=m_shoreLineTileSortMinCoordinate;
		if ((m_shoreLineTileSortMaxCoordinate+1) < drawEdgeX)
			drawEdgeX=(m_shoreLineTileSortMaxCoordinate+1);
		if ((drawEdgeX-drawStartX) <= 0)
			return;	//nothing to draw
	}
	else
	{
		//Clamp the major map axis to available shoreline tiles.
		if (m_shoreLineTileSortMinCoordinate > drawStartY)
			drawStartY=m_shoreLineTileSortMinCoordinate;
		if ((m_shoreLineTileSortMaxCoordinate+1) < drawEdgeY)
			drawEdgeY=(m_shoreLineTileSortMaxCoordinate+1);

		if ((drawEdgeY-drawStartY) <= 0)
			return;	//nothing to draw
	}

	if (!gxTint)
	{
	// GeneralsX: RA3 water: this renderer's LUT in the shape RA3 water wants now (on, off, a new ramp) -
	// checked here, before its one reader, so a map change, a runtime switch and an LOD swap to the other terrain renderer
	// (its own texture) are all caught; one compare a frame when nothing changed.
	if (gxRA3LutKeyOf(m_destAlphaTexture) != gxWaterRA3LutKey())
		initDestAlphaLUT();
	ShaderClass unlitShader=ShaderClass::_PresetOpaque2DShader;
	unlitShader.Set_Depth_Compare(ShaderClass::PASS_LEQUAL);
	DX8Wrapper::Set_Shader(unlitShader);
	VertexMaterialClass *vmat=VertexMaterialClass::Get_Preset(VertexMaterialClass::PRELIT_DIFFUSE);
	DX8Wrapper::Set_Material(vmat);
	REF_PTR_RELEASE(vmat);
	DX8Wrapper::Set_Texture(0,m_destAlphaTexture);
	DX8Wrapper::Set_Transform(D3DTS_WORLD,Matrix3D(true));
	//Enabled writes to destination alpha only
	DX8Wrapper::Set_DX8_Render_State(D3DRS_COLORWRITEENABLE,D3DCOLORWRITEENABLE_ALPHA);
	DX8Wrapper::Set_DX8_Texture_Stage_State(0,  D3DTSS_TEXCOORDINDEX, 0);
	}

	Bool isDone=FALSE;
	Int lastRenderedTile=0;

	while (!isDone)
	{
		DynamicVBAccessClass vb_access(BUFFER_TYPE_DYNAMIC_DX8,dynamic_fvf_type,DEFAULT_MAX_BATCH_SHORELINE_TILES*4);
		DynamicIBAccessClass ib_access(BUFFER_TYPE_DYNAMIC_DX8,DEFAULT_MAX_BATCH_SHORELINE_TILES*6);

		{	//Need to put this in another code block so vb/ib gets automatically locked/unlocked by destructors
			DynamicVBAccessClass::WriteLockClass lock(&vb_access);
			VertexFormatXYZNDUV2 *vb= lock.Get_Formatted_Vertex_Array();
			DynamicIBAccessClass::WriteLockClass lockib(&ib_access);
			UnsignedShort *ib=lockib.Get_Index_Array();
			if (!ib || !vb)
			{	DX8Wrapper::Set_DX8_Render_State(D3DRS_COLORWRITEENABLE,D3DCOLORWRITEENABLE_BLUE|D3DCOLORWRITEENABLE_GREEN|D3DCOLORWRITEENABLE_RED);
				return;
			}

			//Loop over visible terrain and extract all the tiles that need shoreline blend
			if (m_shoreLineSortInfosXMajor)	//map is wider than taller.
			{
				Int x=drawStartX;
				for (; x<drawEdgeX; x++)
				{	//figure out how many tiles are available in this column
					shoreLineTileSortInfo *sortInfo=&m_shoreLineSortInfos[x];

					if (!sortInfo->numTiles)
						continue;	//no tiles in this column.

					//Clamp visible area to actual tiles in this column
					Int startY=drawStartY;
					if (sortInfo->minTileCoordinate > startY)
						startY = sortInfo->minTileCoordinate;
					Int edgeY=drawEdgeY;
					if ((sortInfo->maxTileCoordinate+1) < edgeY)
						edgeY = sortInfo->maxTileCoordinate+1;

					if ((edgeY-startY) <= 0)
						continue;	//no tiles visible in this column.

					//Pointer to first tile in this column
					shoreLineTileInfo *shoreInfo=m_shoreLineTilePositions+sortInfo->tileStartIndex+lastRenderedTile;
					//Loop over tiles in this column and render visible ones
					for (Int k=lastRenderedTile; k<sortInfo->numTiles; k++)
					{
						Int tileY = shoreInfo->m_xy >> 16;
						if (tileY < startY)
						{	shoreInfo++;	//advance to next tile.
							continue;	//this tile is not visible
						}

						if (tileY >= edgeY)
							break;	//since tiles are x-sorted, there will not be any visible ones after this one.

						if (vertexCount >= (DEFAULT_MAX_BATCH_SHORELINE_TILES*4))
						{	lastRenderedTile=k;
							goto flushVertexBuffer0;
						}

						vb->x = shoreInfo->verts[0];
						vb->y = shoreInfo->verts[1];
						vb->z = shoreInfo->verts[2];
						vb->nx=0;	//filling these to keep AGP write buffer happy.
						vb->ny=0;
						vb->nz=0;
						vb->diffuse=0;
						vb->u1=shoreInfo->t0;
						vb->v1=0;
						vb->u2=0;
						vb->v2=0;
						vb++;

						vb->x = shoreInfo->verts[3];
						vb->y = shoreInfo->verts[4];
						vb->z = shoreInfo->verts[5];
						vb->nx=0;	//filling these to keep AGP write buffer happy.
						vb->ny=0;
						vb->nz=0;
						vb->diffuse=0;
						vb->u1=shoreInfo->t1;
						vb->v1=0;
						vb->u2=0;
						vb->v2=0;
						vb++;

						vb->x = shoreInfo->verts[6];
						vb->y = shoreInfo->verts[7];
						vb->z = shoreInfo->verts[8];
						vb->nx=0;	//filling these to keep AGP write buffer happy.
						vb->ny=0;
						vb->nz=0;
						vb->diffuse=0;
						vb->u1=shoreInfo->t2;
						vb->v1=0;
						vb->u2=0;
						vb->v2=0;
						vb++;

						vb->x = shoreInfo->verts[9];
						vb->y = shoreInfo->verts[10];
						vb->z = shoreInfo->verts[11];
						vb->nx=0;	//filling these to keep AGP write buffer happy.
						vb->ny=0;
						vb->nz=0;
						vb->diffuse=0;
						vb->u1=shoreInfo->t3;
						vb->v1=0;
						vb->u2=0;
						vb->v2=0;
						vb++;

						if (m_map->getQuickFlipState(x,tileY))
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
						shoreInfo++;	//advance to next tile.
					}
					lastRenderedTile=0;
				}
flushVertexBuffer0:
				drawStartX = x;	//record how far we've moved so far
				isDone = x >= drawEdgeX;
			}
			else
			{
				Int y=drawStartY;
				for (; y<drawEdgeY; y++)
				{	//figure out how many tiles are available in this row
					shoreLineTileSortInfo *sortInfo=&m_shoreLineSortInfos[y];

					if (!sortInfo->numTiles)
						continue;	//no tiles in this row.

					//Clamp visible area to actual tiles in this row
					Int startX=drawStartX;
					if (sortInfo->minTileCoordinate > startX)
						startX = sortInfo->minTileCoordinate;
					Int edgeX=drawEdgeX;
					if ((sortInfo->maxTileCoordinate+1) < edgeX)
						edgeX = sortInfo->maxTileCoordinate+1;

					if ((edgeX-startX) <= 0)
						continue;	//no tiles visible in this row.

					//Pointer to first tile in this row
					shoreLineTileInfo *shoreInfo=m_shoreLineTilePositions+sortInfo->tileStartIndex+lastRenderedTile;
					//Loop over tiles in this row and render visible ones
					for (Int k=lastRenderedTile; k<sortInfo->numTiles; k++)
					{
						Int tileX = shoreInfo->m_xy & 0xffff;
						if (tileX < startX)
						{	shoreInfo++;	//advance to next tile.
							continue;	//this tile is not visible
						}

						if (tileX >= edgeX)
							break;	//since tiles are x-sorted, there will not be any visible ones after this one.

						if (vertexCount >= (DEFAULT_MAX_BATCH_SHORELINE_TILES*4))
						{	lastRenderedTile=k;
							goto flushVertexBuffer1;
						}

						vb->x = shoreInfo->verts[0];
						vb->y = shoreInfo->verts[1];
						vb->z = shoreInfo->verts[2];
						vb->nx=0;	//filling these to keep AGP write buffer happy.
						vb->ny=0;
						vb->nz=0;
						vb->diffuse=0;
						vb->u1=shoreInfo->t0;
						vb->v1=0;
						vb->u2=0;
						vb->v2=0;
						vb++;

						vb->x = shoreInfo->verts[3];
						vb->y = shoreInfo->verts[4];
						vb->z = shoreInfo->verts[5];
						vb->nx=0;	//filling these to keep AGP write buffer happy.
						vb->ny=0;
						vb->nz=0;
						vb->diffuse=0;
						vb->u1=shoreInfo->t1;
						vb->v1=0;
						vb->u2=0;
						vb->v2=0;
						vb++;

						vb->x = shoreInfo->verts[6];
						vb->y = shoreInfo->verts[7];
						vb->z = shoreInfo->verts[8];
						vb->nx=0;	//filling these to keep AGP write buffer happy.
						vb->ny=0;
						vb->nz=0;
						vb->diffuse=0;
						vb->u1=shoreInfo->t2;
						vb->v1=0;
						vb->u2=0;
						vb->v2=0;
						vb++;

						vb->x = shoreInfo->verts[9];
						vb->y = shoreInfo->verts[10];
						vb->z = shoreInfo->verts[11];
						vb->nx=0;	//filling these to keep AGP write buffer happy.
						vb->ny=0;
						vb->nz=0;
						vb->diffuse=0;
						vb->u1=shoreInfo->t3;
						vb->v1=0;
						vb->u2=0;
						vb->v2=0;
						vb++;

						if (m_map->getQuickFlipState(tileX,y))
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
						shoreInfo++;	//advance to next tile.
					}
					lastRenderedTile=0;
				}
flushVertexBuffer1:
				drawStartY = y;	//record how far we've moved so far
				isDone = y >= drawEdgeY;
			}
		}

		if (indexCount > 0 && vertexCount > 0)
		{
			DX8Wrapper::Set_Index_Buffer(ib_access,0);
			DX8Wrapper::Set_Vertex_Buffer(vb_access);
			DX8Wrapper::Draw_Triangles(	0,indexCount/3, 0,	vertexCount);	//draw a quad, 2 triangles, 4 verts
			if (!gxTint)
			m_numVisibleShoreLineTiles += indexCount/6;
		}

		vertexCount=0;
		indexCount=0;
	}

	//Disable writes to destination alpha
	DX8Wrapper::Set_DX8_Render_State(D3DRS_COLORWRITEENABLE,D3DCOLORWRITEENABLE_BLUE|D3DCOLORWRITEENABLE_GREEN|D3DCOLORWRITEENABLE_RED);
	ShaderClass::Invalidate();
}

//=============================================================================
// BaseHeightMapRenderObjClass::renderTrees
//=============================================================================
/** Renders (draws) the trees. Since the trees are transparent, this has to be
called after flush. */
//=============================================================================
void BaseHeightMapRenderObjClass::renderTrees(CameraClass * camera)
{
#ifdef EXTENDED_STATS
	if (DX8Wrapper::stats.m_disableObjects) {
		return;
	}
#endif
	if (m_map==nullptr) return;
	if (Scene==nullptr) return;
	if (m_treeBuffer) {
		DX8Wrapper::Set_Transform(D3DTS_WORLD,Transform);
		DX8Wrapper::Set_Material(m_vertexMaterialClass);
		RTS3DScene *pMyScene = (RTS3DScene *)Scene;
		RefRenderObjListIterator pDynamicLightsIterator(pMyScene->getDynamicLights());
		m_treeBuffer->drawTrees(camera, &pDynamicLightsIterator);
	}
}

// ------------------------------------------------------------------------------------------------
/** CRC */
// ------------------------------------------------------------------------------------------------
void BaseHeightMapRenderObjClass::crc( Xfer *xfer )
{
	// empty. jba [8/11/2003]
}

// ------------------------------------------------------------------------------------------------
/** Xfer
	* Version Info:
	* 1: Initial version */
// ------------------------------------------------------------------------------------------------
void BaseHeightMapRenderObjClass::xfer( Xfer *xfer )
{

	// version
	XferVersion currentVersion = 1;
	XferVersion version = currentVersion;
	xfer->xferVersion( &version, currentVersion );

	xfer->xferSnapshot( m_treeBuffer );
	xfer->xferSnapshot( m_propBuffer );


}

// ------------------------------------------------------------------------------------------------
/** Load post process */
// ------------------------------------------------------------------------------------------------
void BaseHeightMapRenderObjClass::loadPostProcess()
{
	// empty. jba [8/11/2003]
}

//=============================================================================
Bool BaseHeightMapRenderObjClass::useCloud()
{
	// ZeroHourEarth 7/12/2026 (the owner: "the clouds' shadows on the ground look like one texture stamped over and over"):
	// the game's own cloud map (TSCloudMed.tga, one tile scrolled over the whole map) is off in World Exploration - its
	// sky has its own clouds and their own shadows (GXHorizon cloudShadowFor), drawn from the clouds that are there
	if (GXHorizon::isActive())
		return FALSE;
	return gxGovCloudMap(TheGlobalData->m_useCloudMap) && TheGlobalData->m_timeOfDay != TIME_OF_DAY_NIGHT;	// GeneralsX: S14 look governor (GameClient/GXLookGovernor.h): cloud step
}
