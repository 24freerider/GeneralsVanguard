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

#include <vector>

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
#include "W3DDevice/GameClient/GXBridges.h"

#define MAX_ENABLED_DYNAMIC_LIGHTS 20
typedef HeightSample HeightSampleType;	//type of data to store in heightmap
class W3DTreeBuffer;
class W3DBibBuffer;
class W3DRoadBuffer;
struct W3DRoadStreamSegment;
/// GeneralsX @feature ZeroHourEarth: one streamed bridge (BaseHeightMapRenderObjClass::streamSetBridges)
struct W3DStreamBridge
{
	GXBridges::Placement model;
	Real x1, y1, z1, x2, y2, z2;		///< the deck's two ends, world units of the current window
	const char *name;								///< Roads.ini bridge, e.g. EuropeanBridgeAsphalt
	Real width;											///< world units, the real bridge's (0 = as the model is)
};
class W3DBridgeBuffer;
class W3DWaypointBuffer;
class W3DTerrainLogic;
class W3DAssetManager;
class SimpleSceneClass;
class W3DShroud;
class W3DPropDrawModuleData;
class W3DPropBuffer;
class W3DTreeDrawModuleData;
class GeometryInfo;

#define no_TIMING_TESTS	1

#define no_PRE_TRANSFORM_VERTEX // Don't do this, not a performance win.  jba.

typedef struct {
	Int minX, maxX;
	Int minY, maxY;
} TBounds;


class LightMapTerrainTextureClass;
class CloudMapTerrainTextureClass;
class W3DDynamicLight;

#define DO_SCORCH 1

#define DO_ROADS 1

#ifdef DO_SCORCH
typedef struct {
	Vector3 location;
	Real		radius;
	Int			scorchType;
} TScorch;
#endif

#define VERTEX_FORMAT VertexFormatXYZDUV2
#define DX8_VERTEX_FORMAT DX8_FVF_XYZDUV2

/// Custom render object that draws the heightmap and handles intersection tests.
/**
Custom W3D render object that's used to process the terrain.  It handles
virtually everything to do with the terrain, including: drawing, lighting,
scorchmarks and intersection tests.
*/
class BaseHeightMapRenderObjClass : public RenderObjClass, public DX8_CleanupHook, public Snapshot
{

public:

	BaseHeightMapRenderObjClass();
	virtual ~BaseHeightMapRenderObjClass() override;

	// DX8_CleanupHook methods
	virtual void ReleaseResources() override;	///< Release all dx8 resources so the device can be reset.
	virtual void ReAcquireResources() override;  ///< Reacquire all resources after device reset.


	/////////////////////////////////////////////////////////////////////////////
	// Render Object Interface (W3D methods)
	/////////////////////////////////////////////////////////////////////////////
	virtual RenderObjClass *	Clone() const override;
	virtual int						Class_ID() const override;
	virtual void					Render(RenderInfoClass & rinfo) override = 0;
	virtual bool					Cast_Ray(RayCollisionTestClass & raytest) override; // This CANNOT be Bool, as it will not inherit properly if you make Bool == Int
	virtual void					Get_Obj_Space_Bounding_Sphere(SphereClass & sphere) const override;
	virtual void					Get_Obj_Space_Bounding_Box(AABoxClass & aabox) const override;


	virtual void					On_Frame_Update() override;
	virtual void					Notify_Added(SceneClass * scene) override;

  // Other VIRTUAL methods. [3/20/2003]

	///allocate resources needed to render heightmap
	virtual int initHeightData(Int width, Int height, WorldHeightMap *pMap, RefRenderObjListIterator *pLightsIterator, Bool updateExtraPassTiles=TRUE);
	virtual Int freeMapResources();	///< free resources used to render heightmap
	virtual void updateCenter(CameraClass *camera, const Vector3 *cameraPivot, RefRenderObjListIterator *pLightsIterator);
 	virtual void adjustTerrainLOD(Int adj);
	virtual void doPartialUpdate(const IRegion2D &partialRange, WorldHeightMap *htMap, RefRenderObjListIterator *pLightsIterator) = 0;
	virtual void staticLightingChanged();
	void terrainHeightChanged(Int x, Int y);	///< One cell was lowered (sim tick): joins a dirty rectangle.
	/// GeneralsX @feature ZeroHourEarth 13/11/2026 The height map was rewritten under us (the World Exploration
	/// window scrolled, or a streamed chunk arrived): new height range, rebuild the drawn terrain next frame.
	void streamTerrainChanged();
	/// GeneralsX @feature ZeroHourEarth 20/11/2026 Only the cells [x0, x1] x [y0, y1] (map coordinates, clamped to the
	/// map here) were rewritten - streamed chunks written in place: they join the dirty rectangles the next frame rebuilds
	/// (flushTerrainHeightChanges, as a building's flattened foundation does) instead of the whole drawn terrain.
	/// FALSE: every rectangle is taken - the caller rebuilds it all (streamTerrainChanged).
	Bool streamTerrainRegionChanged(Int x0, Int y0, Int x1, Int y1);
	void streamWaterChanged(const Int *boxes, Int count);	///< GeneralsX @feature ZeroHourEarth: the streamed water areas changed: the soft shore again
	void streamWaterAdded(const Int *boxes, Int count);		///< GeneralsX @feature ZeroHourEarth: water areas added since: their shore only
	/// ZeroHourEarth 21/11/2026 The World Exploration window shifted: the height map slid by (dX, dY) cells
	/// (WorldHeightMap::streamScroll). TRUE: the drawn terrain slid with it without being rebuilt - the caller marks only the
	/// cells that came in (streamTerrainRegionChanged). FALSE: it cannot here; the caller rebuilds it all (streamTerrainChanged).
	virtual Bool streamShiftDrawn(Int dX, Int dY) { return FALSE; }
#if RTS_ZEROHOUR
	/// GeneralsX @feature ZeroHourEarth 13/11/2026 The streamed window's roads (W3DRoadBuffer::loadStreamRoads);
	/// count < 0 = World Exploration ended, back to the map's own roads. Returns the road pieces now in the buffer.
	Int streamSetRoads(const W3DRoadStreamSegment *segments, Int count);
	/// 04/12/2026: the road worker's graph (W3DRoadBuffer::makeStreamGraph) taken in, and the road type ids it is made with
	Int streamAdoptRoads(W3DRoadBuffer *graph);
	void streamRoadTypeIds(std::vector<Int> &ids);
	Bool streamPreloadRoads(W3DRoadBuffer *graph, double budgetMs);	///< its draw data a part at a time: TRUE when made
	void streamTranslateRoads(Real dx, Real dy);	///< the window slid: move the drawn roads with it
	/// The streamed window's bridges: every bridge of the map is replaced by these (deck end points, Roads.ini bridge
	/// names). Each is a real game bridge - model, GenericBridge object and pathfinder layer. Returns how many stand.
	Int streamSetBridges(const W3DStreamBridge *bridges, Int count);
	/// 12/12/2026: more bridges as models alone (nothing crosses them), after the set above; the ones before go. Returns how many stand.
	Int streamSetBridgeModels(const W3DStreamBridge *bridges, Int count);
#endif
	Bool hasTerrainHeightChanges() const { return m_numDirtyRegions > 0; }
	Int flushTerrainHeightChanges(RefRenderObjListIterator *pLightsIterator);	///< Client frame: rebuild them; returns the cells rebuilt.
	virtual void oversizeTerrain(Int tilesToOversize) = 0; ///< Oversize the visible terrain area.
	virtual void setTerrainDrawSize(Int width, Int height) = 0; ///< Resize the visible terrain area. Always defaults to oversize dimensions when oversize is set.
	virtual void reset();

  void redirectToHeightmap( WorldHeightMap *pMap )
  {
    REF_PTR_RELEASE( m_map );
	  REF_PTR_SET(m_map, pMap);	//update our heightmap pointer in case it changed since last call.
  }


	HeightSample getClipHeight(Int x, Int y) const
	{
		Int xextent = m_map->getXExtent() - 1;
		Int yextent = m_map->getYExtent() - 1;

		if (x < 0)
			x = 0;
		else if (x > xextent)
			x = xextent;

		if (y < 0)
			y = 0;
		else if (y > yextent)
			y = yextent;

		return m_map->getDataPtr()[x + y*m_map->getXExtent()];
	}
#if RTS_ZEROHOUR
	static UnsignedByte getClipHeight(WorldHeightMap *map, Int x, Int y)	///< the member above, on a map handed in (sampleHeight)
	{
		Int xextent = map->getXExtent() - 1;
		Int yextent = map->getYExtent() - 1;

		if (x < 0)
			x = 0;
		else if (x > xextent)
			x = xextent;

		if (y < 0)
			y = 0;
		else if (y > yextent)
			y = yextent;

		return map->getDataPtr()[x + y*map->getXExtent()];
	}
#endif

	/// Update the macro texture (pass 3).
	void setTextureLOD(Int lod);	///<change the maximum mip-level sent to the hardware.
	void updateMacroTexture(AsciiString textureName);
	void doTextures(Bool flag) {m_disableTextures = !flag;};
	/// Update the diffuse value from static light info for one vertex.
	void doTheLight(VERTEX_FORMAT *vb, const Vector3*light, Vector3*normal, RefRenderObjListIterator *pLightsIterator, UnsignedByte alpha);
	/// GeneralsX @feature ZeroHourEarth: a scene light as doTheLight reads it, copied out on the game thread
	struct GXTerrainLight { Int type; Vector3 position; double midRange, range; Vector3 direction, diffuse, ambient; };
	static void gatherTerrainLights(RefRenderObjListIterator *pLightsIterator, std::vector<GXTerrainLight> &out);
	/// doTheLight over lights gathered into an array (safe on several threads at once)
	void doTheLightArray(VERTEX_FORMAT *vb, const Vector3 *light, Vector3 *normal, const GXTerrainLight *lights, Int numLights, UnsignedByte alpha) const;
	void addScorch(Vector3 location, Real radius, Scorches type);
	void addStaticScorch(Vector3 location, Real radius, Scorches type);	///< a permanent scorch placed by the map
	void addTree(DrawableID id, Coord3D location, Real scale, Real angle,
								Real randomScaleAmount,  const W3DTreeDrawModuleData *data);
	void removeAllTrees();
	void streamClearTrees();		///< GeneralsX @feature ZeroHourEarth: every tree out, the tree types kept
	Int streamTreeCount() const;
	Int gxToppleTrees(const Coord3D &c, Real rIn, Real rOut, Bool (*fells)(void *ctx, Real x, Real y), void *ctx);	///< ZeroHourEarth: W3DTreeBuffer::gxToppleRing
	void removeTree(DrawableID id);
	Bool updateTreePosition(DrawableID id, Coord3D location, Real angle);
	void renderTrees(CameraClass * camera); ///< renders the tree buffer.

	void addProp(Int id, Coord3D location, Real angle, Real scale, const AsciiString &modelName);
	void removeProp(Int id);
	void removeAllProps();

	void unitMoved( Object *unit );
	void notifyShroudChanged();
	void removeTreesAndPropsForConstruction(
		const Coord3D* pos,
		const GeometryInfo& geom,
		Real angle
	);

	/// Add a bib at location.
	void addTerrainBib(Vector3 corners[4], ObjectID id, Bool highlight);
	void addTerrainBibDrawable(Vector3 corners[4], DrawableID id, Bool highlight);
	/// Remove a bib.
	void removeTerrainBib(ObjectID id);
	void removeTerrainBibDrawable(DrawableID id);

	/// Removes all bibs.
	void removeAllTerrainBibs();
	/// Remove all highlighting.
	void removeTerrainBibHighlighting();

	W3DShroud *getShroud()	{return m_shroud;}
	void updateShorelineTiles(Int minX, Int minY, Int maxX, Int maxY, WorldHeightMap *pMap);	///<figure out which tiles on this map cross water plane
	void updateShorelineTile(Int X, Int Y, Int Border, WorldHeightMap *pMap);	///<figure out which tiles on this map cross water plane
	/// GeneralsX @perf ZeroHourEarth: updateShorelineTile with its corners' water heights given (z0 its (X, Y) corner, z1
	/// (X+1, Y), z2 (X+1, Y+1), z3 (X, Y+1)) - a caller that has them for a whole area looks each corner up once
	void updateShorelineTileZ(Int X, Int Y, Int Border, WorldHeightMap *pMap, Real z0, Real z1, Real z2, Real z3);
	void recordShoreLineSortInfos();
	void updateViewImpassableAreas(Bool partial = FALSE, Int minX = 0, Int maxX = 0, Int minY = 0, Int maxY = 0);
	void clearAllScorches();
	/// GeneralsX @feature ZeroHourEarth 28/11/2026: a nuke's blast mark - one big burn (a black core, ragged edge, rays out)
	/// on a texture of its own made here (gxMakeBlastTexture), turned by seed so no two look alike; cleared with the scorches
	void gxAddBlastMark(Vector3 location, Real radius, UnsignedInt seed);
	void gxSetBlastMarkRadius(UnsignedInt seed, Real radius);	///< the mark of that seed spreads (or shrinks) to radius
	/// ZeroHourEarth 4/12/2026: the world shifted - the game's scorch marks move with the ground by (dx, dy) units (the ones
	/// far off the map go), the blast marks are cleared (their owner lays them again where the craters are now)
	void gxShiftScorches(Real dx, Real dy);
	Bool gxShiftShoreline(Int dx, Int dy);		///< ZeroHourEarth: the world shifted dx, dy cells - the shore tiles slide with it
	/// ZeroHourEarth (a test aid, ZHE_SHORECHECK): the shore tiles' bytes, to compare a slid list with a whole scan
	void gxShoreBytes(std::vector<unsigned char> &out) const
	{
		const unsigned char *p = (const unsigned char *)m_shoreLineTilePositions;
		out.assign(p, p + (m_shoreLineTilePositions != nullptr ? (size_t)m_numShoreLineTiles * sizeof(shoreLineTileInfo) : 0));
	}
	void setTimeOfDay( TimeOfDay tod );
	void loadRoadsAndBridges(W3DTerrainLogic *pTerrainLogic, Bool saveGame); ///< Load the roads from the map objects.
	void worldBuilderUpdateBridgeTowers( W3DAssetManager *assetManager, SimpleSceneClass *scene );							///< for the editor updating of bridge tower visuals
	Int  getStaticDiffuse(Int x, Int y); ///< Gets the diffuse terrain lighting value for a point on the mesh.

	virtual Int	getNumExtraBlendTiles(Bool visible) { return 0;}
	Int getNumShoreLineTiles(Bool visible)	{ return visible?m_numVisibleShoreLineTiles:m_numShoreLineTiles;}
	void setShoreLineDetail();	///<update shoreline tiles in case the feature was toggled by user.
	Bool getMaximumVisibleBox(const FrustumClass &frustum,  AABoxClass *box, Bool ignoreMaxHeight);	///<3d extent of visible terrain.
	Real getHeightMapHeight(Real x, Real y, Coord3D* normal) const;	///<return height and normal at given point
	Bool isCliffCell(Real x, Real y);	///<return height and normal at given point
	Real getMinHeight() const {return m_minHeight;}	///<return minimum height of entire terrain
	Real getMaxHeight() const {return m_maxHeight;}	///<return maximum height of entire terrain
	Real getMaxCellHeight(Real x, Real y) const;	///< returns maximum height of the 4 cell corners.
	WorldHeightMap *getMap() {return m_map;}	///< returns object holding the heightmap samples - need this for fast access.
	Bool isClearLineOfSight(const Coord3D& pos, const Coord3D& posOther) const;
#if RTS_ZEROHOUR
	// GeneralsX @performance perf32 sprint-3 09/11/2026 The same three queries with every map they read handed in: the members above
	// pass their own, the simulation (W3DTerrainLogic) passes the logic height map and its own maximum height. The draw rewrites
	// m_map (a device reset frees and re-sets it, the first draw's automatic terrain LOD builds the other render object and swaps
	// TheTerrainRenderObject) and m_maxHeight, so a tick running beside it must not read this object at all.
	static Real sampleHeight(WorldHeightMap *logicHeightMap, WorldHeightMap *clipMap, Real x, Real y, Coord3D* normal);
	static Bool sampleCliffCell(WorldHeightMap *logicHeightMap, Real x, Real y);
	static Bool sampleClearLineOfSight(WorldHeightMap *logicHeightMap, WorldHeightMap *clipMap, Real maxHeight, const Coord3D& pos, const Coord3D& posOther);
#endif

	Bool getShowImpassableAreas() {return m_showImpassableAreas;}
	void setShowImpassableAreas(Bool show) {m_showImpassableAreas = show;}

	Bool showAsVisibleCliff(Int xIndex, Int yIndex) const;

	Bool evaluateAsVisibleCliff(Int xIndex, Int yIndex, Real valuesGreaterThanRad);

	Real getViewImpassableAreaSlope() const { return m_curImpassableSlope; }
	void setViewImpassableAreaSlope(Real viewSlope) { m_curImpassableSlope = viewSlope; }

	Bool doesNeedFullUpdate() {return m_needFullUpdate;}


	virtual int updateBlock(Int x0, Int y0, Int x1, Int y1, WorldHeightMap *pMap, RefRenderObjListIterator *pLightsIterator) = 0;

protected:
	void scheduleFullUpdate();
	/// ZeroHourEarth: what a slid drawn terrain shares with a full rebuild - the height range, the pending dirty rectangles
	/// slid with the cells, the live water's foam, the scorch and road lighting, the camera's height cache.
	void streamShiftCommon(Int dX, Int dY);

	// snapshot methods
	virtual void crc( Xfer *xfer ) override;
	virtual void xfer( Xfer *xfer ) override;
	virtual void loadPostProcess() override;

protected:
	Int	m_x;	///< dimensions of heightmap
	Int	m_y;	///< dimensions of heightmap

#ifdef DO_SCORCH
	// GeneralsX: Raise the scorch buffers to the 16-bit ceiling, porting
	// TheSuperHackers PR #3186 (upstream 6be60dfd3, which lands in Core/.../W3DScorch.h - a file this
	// fork has not adopted, so the limits live here in BaseHeightMap). 8194 vertices / 49164 indices
	// ran out on scorch-heavy maps and silently dropped marks. MAX_SCORCH_VERTEX stays below 65536 so
	// every vertex remains addressable by the UnsignedShort index buffer.
	enum { kScorchCellsBig = 32 };	///< GeneralsX: a mark wider than this many cells takes every s-th one (updateScorches)
	enum { MAX_SCORCH_VERTEX=32768,
					MAX_SCORCH_INDEX=65535,
					MAX_SCORCH_MARKS=500,
					SCORCH_MARKS_IN_TEXTURE=9,
					SCORCH_PER_ROW = 3};
	DX8VertexBufferClass	*m_vertexScorch;	///<Scorch vertex buffer.
	DX8IndexBufferClass			*m_indexScorch;	///<indices defining a triangles for the scorch drawing.
	TextureClass *m_scorchTexture;	///<Scorch mark texture
	Int			m_curNumScorchVertices;	 ///<number of vertices used in m_vertexScorch.
	Int			m_curNumScorchIndices;	 ///<number of indices used in m_indexScorch.
	// GeneralsX: Upstream PR #3114 (66804e109) keeps map-placed scorches in a list of
	// their own so gameplay scorches cannot evict them. This fork has no W3DScorch class to instantiate twice,
	// so the one array holds both: m_scorches[0, m_numStaticScorches) are the static ones, the rest are
	// gameplay ("volatile") ones, and each part is capped at MAX_SCORCH_MARKS like upstream's two lists.
	TScorch	m_scorches[2*MAX_SCORCH_MARKS];
	Int			m_numScorches;					///< static plus volatile
	Int			m_numStaticScorches;		///< the static prefix of m_scorches

	Int			m_scorchesInBuffer;		///< how many are in the buffers.  If less than numScorches, we need to update

	// GeneralsX @feature ZeroHourEarth 28/11/2026: the blast marks (gxAddBlastMark) - written first into the scorch buffers,
	// indices [0, m_gxBlastIndices), drawn with m_gxBlastTexture; the game's scorches after them
	enum { kMaxBlastMarks = 16, kBlastTextureSize = 512 };
	struct GXBlastMark { Vector3 location; Real radius; UnsignedInt seed; };
	GXBlastMark m_gxBlasts[kMaxBlastMarks];
	Int			m_gxNumBlasts = 0;
	Int			m_gxBlastIndices = 0;
	TextureClass *m_gxBlastTexture = nullptr;
	void gxMakeBlastTexture();

	// NOTE: This argument (contrary to most of the rest of the engine), is in degrees, not radians.
	Real		m_curImpassableSlope;

	void updateScorches();	 ///<Update m_vertexScorch and m_indexScorch so all scorches will be drawn.
	void allocateScorchBuffers();	 ///<allocate static buffers for drawing scorch marks.
	void freeScorchBuffers();		 ///< frees up scorch buffers.
	void drawScorches();		///< Draws the scorch mark polygons in m_vertexScorch.
#endif
	WorldHeightMap *m_map;
	Bool m_useDepthFade;	///<fade terrain lighting under water
	Bool m_updating;
	Vector3 m_depthFade;	///<depth based fall off values for r,g,b
	Bool m_disableTextures;
	Bool m_needFullUpdate; ///< True if lighting changed, and we need to update all instead of what moved.
	// ZeroHourEarth 27/11/2026: 8 -> 32. After a World Exploration jump the window fills with a few chunks a frame all
	// round the middle; past 8 rectangles the whole drawn terrain was rebuilt (2500 tiles, ~85 ms) about once a second
	enum { MAX_DIRTY_REGIONS = 32 };
	IRegion2D m_dirtyRegions[MAX_DIRTY_REGIONS]; ///< Cells lowered since the client last rebuilt them, padded, in the bordered map coordinates of setRawHeight: one rectangle per patch, so two far-apart foundations never become one map-wide rectangle.
	Int m_numDirtyRegions;
	Int m_partialUpdateCells; ///< Cells the last doPartialUpdate handed to updateBlock, clipped to the draw window (0 when off-window).
	Bool m_doXNextTime; ///< True if we updated y scroll, and need to do x scroll next frame.
	Real	m_minHeight;	///<minimum value of height samples in heightmap
	Real	m_maxHeight;	///<maximum value of height samples in heightmap
	Bool m_showImpassableAreas; ///< If true, shade impassable areas.

	// STL is "smart." This is a variable sized bitset. Very memory efficient.
	std::vector<bool> m_showAsVisibleCliff;


	ShaderClass m_shaderClass; ///<shader or rendering state for heightmap
	VertexMaterialClass	  	  *m_vertexMaterialClass;	///< vertex shader (lighting) for terrain
	TextureClass *m_stageZeroTexture;	///<primary texture
	TextureClass *m_stageOneTexture;	///<transparent edging texture
	CloudMapTerrainTextureClass *m_stageTwoTexture;	///<Cloud map texture
	TextureClass *m_stageThreeTexture;	///<light/noise map texture
	AsciiString m_macroTextureName; ///< Name for stage 3 texture.
	TextureClass *m_destAlphaTexture;	///< Texture holding destination alpha LUT for water depth.

	W3DTreeBuffer *m_treeBuffer; ///< Class for drawing trees and other alpha objects.
	W3DPropBuffer *m_propBuffer; ///< Class for drawing trees and other alpha objects.
	W3DBibBuffer *m_bibBuffer; ///< Class for drawing trees and other alpha objects.
	W3DWaypointBuffer *m_waypointBuffer; ///< Draws waypoints.
#ifdef DO_ROADS
	W3DRoadBuffer *m_roadBuffer; ///< Class for drawing roads.
#endif
	W3DBridgeBuffer *m_bridgeBuffer;
	W3DShroud *m_shroud;	///< Class for drawing the shroud over terrain.
	struct shoreLineTileInfo
	{	Int m_xy;	//x,y position of tile
		Real verts[4*3];	//position of tile vertices. 4 verts with 3 components.
		Real t0,t1,t2,t3;	//index into water depth alpha LUT.
	};

	//at each x or y coordinate of the map (depending on major axis) we store a list of
	//shoreline blend tiles having the same x or y coordinate.  This makes searching the
	//shoreline tiles much faster.
	struct shoreLineTileSortInfo
	{
		Int	tileStartIndex;	//index within m_shoreLineTilePositions where tiles start
		Int numTiles;		//total tiles at this coordinate.
		UnsignedShort minTileCoordinate;	//lowest coordinate in list
		UnsignedShort maxTileCoordinate;	//highest coordinate in list.
	};

	shoreLineTileInfo *m_shoreLineTilePositions;	///<array holding x,y tile positions of all shoreline terrain.
	Int m_numShoreLineTiles;		///<number of tiles in m_shoreLineTilePositions.
	Int m_numVisibleShoreLineTiles;	///<number of visible tiles.
	Int m_shoreLineTilePositionsSize;	///<total size of array including unused memory.
	std::vector<UnsignedByte> m_gxShoreSeen;	///< GeneralsX @feature ZeroHourEarth: tiles streamWaterChanged / Added looked at
	Real m_currentMinWaterOpacity;		///<current value inside the gradient lookup texture.
	shoreLineTileSortInfo *m_shoreLineSortInfos;
	Int m_shoreLineSortInfosSize;
	Int m_shoreLineSortInfosXMajor;
	Int m_shoreLineTileSortMaxCoordinate;	///<keep track of coordinate range along axis used for m_shoreLineSortInfos
	Int m_shoreLineTileSortMinCoordinate;
	void initDestAlphaLUT();	///<initialize water depth LUT stored in m_destAlphaTexture
	void renderShoreLines(CameraClass *pCamera);	///<re-render parts of terrain that need custom blending into water edge
	void renderShoreLinesSorted(CameraClass *pCamera);	///<optimized version for game usage.

	static Bool useCloud();
};

extern BaseHeightMapRenderObjClass *TheTerrainRenderObject;
