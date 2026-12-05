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

// FILE: W3DTerrainLogic.cpp //////////////////////////////////////////////////////////////////////
// W3D implementation details for logical terrain
// Author: Colin Day, April 2001
///////////////////////////////////////////////////////////////////////////////////////////////////

#include "Common/GameMemory.h"
#include "W3DDevice/GameClient/HeightMap.h"
#include "W3DDevice/GameLogic/W3DTerrainLogic.h"
#include "W3DDevice/GameClient/WorldHeightMap.h"
#include "Common/PerfTimer.h"
#include "Common/MapReaderWriterInfo.h"
#include "Common/GlobalData.h"
#include "Common/Xfer.h"
#include "GameClient/GameClient.h"

#include "GameClient/MapUtil.h"
#include "GameLogic/AI.h"
#include "GameLogic/AIPathfind.h"
#include "GameClient/TerrainVisual.h"

// GeneralsX: The simulation's height and line-of-sight queries below sample the LOGIC height map (TheTerrainVisual's, written at
// client init, map load and shutdown) through BaseHeightMapRenderObjClass's static samplers - the members' arithmetic with the maps
// handed in - instead of going through TheTerrainRenderObject. What the render object answered depended on render state: the
// automatic terrain LOD makes the flat render object TheTerrainRenderObject on some machines, later map loads go into the other
// object, so its off-map clip and its maximum height (line of sight's early exit) could be the previous map's - two healthy peers of
// one match could disagree (found by perf32 sprint-3, which made this change for the simulation thread).
static WorldHeightMap *simHeightMap()
{
	return TheTerrainVisual ? TheTerrainVisual->getLogicHeightMap() : nullptr;
}


//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
W3DTerrainLogic::W3DTerrainLogic():
m_mapMinZ(0),
m_mapMaxZ(1),
m_mapBorderSize(0)
{
	m_mapData = nullptr;
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
W3DTerrainLogic::~W3DTerrainLogic()
{

	// free terrain data

}

//-------------------------------------------------------------------------------------------------
/** Device DEPENDENT implementation init details for logical terrain */
//-------------------------------------------------------------------------------------------------
void W3DTerrainLogic::init()
{

	// enhancing functionality
	TerrainLogic::init();
	m_mapDX = 0;
	m_mapDY = 0;
	m_mapMinZ = 0;
	m_mapMaxZ = 1;
	m_mapBorderSize = 0;

}

//-------------------------------------------------------------------------------------------------
/** Reset */
//-------------------------------------------------------------------------------------------------
void W3DTerrainLogic::reset()
{
	TerrainLogic::reset();
	m_mapDX = 0;
	m_mapDY = 0;
	m_mapMinZ = 0;
	m_mapMaxZ = 1;
	m_mapBorderSize = 0;
	WorldHeightMap::freeListOfMapObjects();
}

//-------------------------------------------------------------------------------------------------
/** newMap */
//-------------------------------------------------------------------------------------------------
void W3DTerrainLogic::newMap( Bool saveGame )
{

	TheTerrainRenderObject->loadRoadsAndBridges( this, saveGame );
	TerrainLogic::newMap( saveGame );
}

//-------------------------------------------------------------------------------------------------
/** Update */
//-------------------------------------------------------------------------------------------------
void W3DTerrainLogic::update()
{
	TerrainLogic::update();
}

//-------------------------------------------------------------------------------------------------
/** Device DEPENDENT implementation for load details of logical terrain.
Note - if query is true, we are  */
//-------------------------------------------------------------------------------------------------
Bool W3DTerrainLogic::loadMap( AsciiString filename , Bool query )
{
	if(!TheMapCache)
		return FALSE;

	WorldHeightMap *terrainHeightMap;				///< holds raw heightmap data samples

	// This open decides whether a map loads at all: it runs before the base TerrainLogic::loadMap and a FALSE return skips
	// everything downstream silently. MapUtil lowercases the discovered path, which names nothing on a case-sensitive
	// volume (iOS user maps live under an uppercase-UUID path); getPathOnDisk returns its argument unchanged elsewhere.
	if (TheMapCache != nullptr)
		filename = TheMapCache->getPathOnDisk(filename);

	CachedFileInputStream fileStrm;
	if ( !fileStrm.open(filename) )
	{
		return FALSE;
	}

	ChunkInputStream *pStrm = &fileStrm;

	// allocate new height map data to read from file
	// this will be a dummy object only containing logical map data
	terrainHeightMap = NEW WorldHeightMap(pStrm, true);

	if (terrainHeightMap)
	{	//copy loaded data
		// Get the whole map, because we don't know which boundary is active yet
		m_mapDX=terrainHeightMap->getXExtent();
		m_mapDY=terrainHeightMap->getYExtent();
		m_mapBorderSize=terrainHeightMap->getBorderSizeInline();

		// now, get all the boundaries, and set the current active boundary to boundary 0.
		m_boundaries = terrainHeightMap->getAllBoundaries();
		m_activeBoundary = 0;

		Int i, j;
		Real minHt = K_HEIGHT_SAMPLE_CEILING;
		Real maxHt = -K_HEIGHT_SAMPLE_CEILING;

		for (j=0; j<m_mapDY; j++) {
			for (i=0; i<m_mapDX; i++) {
				Real cur = terrainHeightMap->getHeight(i,j);
				if (cur<minHt) minHt = cur;
				if (maxHt<cur) maxHt = cur;
			}
		}
		// GeneralsX @feature the map's height scale (a version 5 HeightMapData chunk), for TerrainLogic's own sites
		m_heightScaleK = terrainHeightMap->getHeightScaleK();
		m_heightScale = terrainHeightMap->getHeightScale();
		m_mapMinZ = minHt * m_heightScale;
		m_mapMaxZ = maxHt * m_heightScale;
		//release temporary object used for loading height values
		REF_PTR_RELEASE(terrainHeightMap);
	}
	else
		return FALSE;	//could not create heightmap object.  File not found?

	// Note - It is very important that this get called AFTER the map is read in.  jba.
	// enhancing functionality
	if( TerrainLogic::loadMap( filename, query ) == false )
		return FALSE;

	// Map file now contains lighting & time of day info.
	if( TheWritableGlobalData->setTimeOfDay( TheGlobalData->m_timeOfDay ) )
		TheGameClient->setTimeOfDay( TheGlobalData->m_timeOfDay );

	return TRUE;  // success

}

//-------------------------------------------------------------------------------------------------
/** Get the 3D extent of the terrain in world coordinates */
//-------------------------------------------------------------------------------------------------
void W3DTerrainLogic::getExtent( Region3D *extent ) const
{
	extent->lo.x = 0.0f;

	extent->lo.y = 0.0f;

	// Note - m_boundaries are stored in height map grids wide, so we have to
	// multiply by the grid width.
	if (!m_boundaries.empty()) {
		extent->hi.x = m_boundaries[m_activeBoundary].x*MAP_XY_FACTOR;
		extent->hi.y = m_boundaries[m_activeBoundary].y*MAP_XY_FACTOR;
	} else {
		extent->hi.x = 0.0f;
		extent->hi.y = 0.0f;
	}

	// Note - m_mapMin and Max Z are already in real coord space.
	extent->lo.z = m_mapMinZ;
	extent->hi.z = m_mapMaxZ;
}

//-------------------------------------------------------------------------------------------------
/** Get the 3D largest bounds defined in the map. */
//-------------------------------------------------------------------------------------------------
void W3DTerrainLogic::getMaximumPathfindExtent( Region3D *extent ) const
{
	extent->lo.x = 0.0f;

	extent->lo.y = 0.0f;
	extent->hi.x = 0.0f;
	extent->hi.y = 0.0f;

	// Note - m_boundaries are stored in height map grids wide, so we have to
	// multiply by the grid width.
	size_t i;
	for (i=0; i<m_boundaries.size(); i++) {
		if (extent->hi.x < m_boundaries[i].x*MAP_XY_FACTOR) {
			extent->hi.x = m_boundaries[i].x*MAP_XY_FACTOR;
		}
		if (extent->hi.y < m_boundaries[i].y*MAP_XY_FACTOR) {
			extent->hi.y = m_boundaries[i].y*MAP_XY_FACTOR;
		}
	}

	// Note - m_mapMin and Max Z are already in real coord space.
	extent->lo.z = m_mapMinZ;
	extent->hi.z = m_mapMaxZ;
}


//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
void W3DTerrainLogic::getExtentIncludingBorder( Region3D *extent ) const
{
	extent->lo.x = 0.0f;
	extent->lo.y = 0.0f;

	// GeneralsX: logic's own copy of the border, read from the same map file the render object's map is: the value is
	// the same, but the simulation no longer reads TheTerrainRenderObject here. Its map is the client's to release or
	// swap, and a tick that ran while it was null crashed (Reforged 9899e910, Olcay Seygan; their report 4139).
	Real border = m_mapBorderSize * MAP_XY_FACTOR;
	extent->lo.x -= border;
	extent->lo.y -= border;
	extent->hi.x = (m_mapDX * MAP_XY_FACTOR)-border;
	extent->hi.y = (m_mapDY * MAP_XY_FACTOR)-border;
}

//-------------------------------------------------------------------------------------------------
Bool W3DTerrainLogic::isClearLineOfSight(const Coord3D& pos, const Coord3D& posOther) const
{
	// GeneralsX: was TheTerrainRenderObject->isClearLineOfSight (false with no render object or no map). Any maximum at or above
	// the highest sample gives the same answer - the early exit only stops a rising ray that can no longer be blocked - so the bound
	// is the sampled map's own ceiling (its largest representable sample at its height scale), never a count over other dimensions
	// (m_mapMaxZ comes from a size-only parse, which a legacy v1 height map halves).
	WorldHeightMap *map = simHeightMap();
	if (map == nullptr)
		return false;
	const Real ceiling = (Real)WorldHeightMap::getMaxHeightValue() * map->getHeightScale();
	return BaseHeightMapRenderObjClass::sampleClearLineOfSight(map, map, ceiling, pos, posOther);
}

//-------------------------------------------------------------------------------------------------
/** W3D specific get height function for logical terrain */
//-------------------------------------------------------------------------------------------------
Real W3DTerrainLogic::getGroundHeight( Real x, Real y, Coord3D* normal ) const
{
#define USE_THE_TERRAIN_OBJECT
#ifdef USE_THE_TERRAIN_OBJECT
	// TheSuperHackers @logic-client-separation helmutbuhler 11/04/2025
	// W3DTerrainLogic shouldn't depend on TheTerrainRenderObject!
	// GeneralsX: it no longer does: the logic height map, sampled as getHeightMapHeight did (simHeightMap above).
	// TheTerrainVisual exists exactly when TheTerrainRenderObject does (W3DTerrainVisual::init makes it).
	if (TheTerrainVisual)
	{
		WorldHeightMap *map = simHeightMap();
		return BaseHeightMapRenderObjClass::sampleHeight(map, map, x, y, normal);
	}
	else
	{
		if (normal)
		{
			//return a default normal pointing up
			normal->x=0.0f;
			normal->y=0.0f;
			normal->z=1.0f;
		}
		return 0;
	}
#endif
}

//-------------------------------------------------------------------------------------------------
/** Get the height considering the layer. */
//-------------------------------------------------------------------------------------------------
Real W3DTerrainLogic::getLayerHeight( Real x, Real y, PathfindLayerEnum layer, Coord3D* normal, Bool clip ) const
{
#ifdef USE_THE_TERRAIN_OBJECT

	if (!TheTerrainVisual)	// GeneralsX: the logic height map, as getGroundHeight
	{
		if (normal)
		{
			//return a default normal pointing up
			normal->x=0.0f;
			normal->y=0.0f;
			normal->z=1.0f;
		}
		return 0;
	}

	WorldHeightMap *map = simHeightMap();
	Real height = BaseHeightMapRenderObjClass::sampleHeight(map, map, x, y, normal);

	if (layer != LAYER_GROUND)
	{
		Coord3D loc;
		loc.x = x;
		loc.y = y;
		loc.z = height;
		if (layer == LAYER_WALL)
		{
			if (!clip || TheAI->pathfinder()->isPointOnWall(&loc))
			{
				return TheAI->pathfinder()->getWallHeight();
			}
			else
			{
				return height;
			}
		}
		Bridge* pBridge;
		if ((pBridge = findBridgeLayerAt(&loc, layer, clip)) != nullptr)
		{
			Real bridgeHeight = pBridge->getBridgeHeight(&loc, normal);
			if (bridgeHeight > height)
			{
				return bridgeHeight;	// Don't return bridge height if it's in the ground.
			}
		}
	}

	return height;

#endif
}

//-------------------------------------------------------------------------------------------------
/** W3D isCliffCell for terrain logic */
//-------------------------------------------------------------------------------------------------
Bool W3DTerrainLogic::isCliffCell( Real x, Real y) const
{
	// TheSuperHackers @logic-client-separation helmutbuhler 11/04/2025
	// W3DTerrainLogic shouldn't depend on TheTerrainRenderObject!
	return TheTerrainRenderObject->isCliffCell(x,y);

}

// ------------------------------------------------------------------------------------------------
/** CRC */
// ------------------------------------------------------------------------------------------------
void W3DTerrainLogic::crc( Xfer *xfer )
{

	// extend base class
	TerrainLogic::crc( xfer );

}

// ------------------------------------------------------------------------------------------------
/** Xfer
	* Version Info:
	* 1: Initial version */
// ------------------------------------------------------------------------------------------------
void W3DTerrainLogic::xfer( Xfer *xfer )
{

	// version
	XferVersion currentVersion = 1;
	XferVersion version = currentVersion;
	xfer->xferVersion( &version, currentVersion );

	// extend base class
	TerrainLogic::xfer( xfer );

}

// ------------------------------------------------------------------------------------------------
/** Load post process */
// ------------------------------------------------------------------------------------------------
void W3DTerrainLogic::loadPostProcess()
{

	// extend base class
	TerrainLogic::loadPostProcess();

}
