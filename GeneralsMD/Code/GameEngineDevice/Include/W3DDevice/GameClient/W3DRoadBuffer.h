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

// FILE: W3DRoadBuffer.h //////////////////////////////////////////////////
//-----------------------------------------------------------------------------
//
//                       Westwood Studios Pacific.
//
//                       Confidential Information
//                Copyright (C) 2001 - All Rights Reserved
//
//-----------------------------------------------------------------------------
//
// Project:    RTS3
//
// File name:  W3DRoadBuffer.h
//
// Created:    John Ahlquist, May 2001
//
// Desc:       Draw buffer to handle all the roads in a scene.
//
//-----------------------------------------------------------------------------

#pragma once

//-----------------------------------------------------------------------------
//           Includes
//-----------------------------------------------------------------------------
#include "WWLib/always.h"
#include "WW3D2/rendobj.h"
#include "WW3D2/w3d_file.h"
#include "WW3D2/dx8vertexbuffer.h"
#include "WW3D2/dx8indexbuffer.h"
#include "WW3D2/shader.h"
#include "WW3D2/vertmaterial.h"
//#include "common/GameFileSystem.h"
#include "Common/FileSystem.h" // for LOAD_TEST_ASSETS
#include "Lib/BaseType.h"
#include "Common/GameType.h"
#include "Common/AsciiString.h"
#include <vector>

//-----------------------------------------------------------------------------
//           Forward References
//-----------------------------------------------------------------------------

//-----------------------------------------------------------------------------
//           Type Defines
//-----------------------------------------------------------------------------


enum {bottomLeft=0, bottomRight=1, topLeft=2, topRight=3, NUM_CORNERS=4};
#define MAX_LINKS 6
#define DEFAULT_ROAD_SCALE (8.0f)
#define MIN_ROAD_SEGMENT (0.25f)


struct TRoadPt
{
	Vector2 loc;
	Vector2 top;
	Vector2 bottom;
	Int			count;
	Bool		last;
	Bool		multi;
	Bool		isAngled;
	Bool		isJoin;
};

struct TRoadSegInfo
{
	Vector2 loc;
	Vector2 roadNormal;
	Vector2 roadVector;
	Vector2 corners[NUM_CORNERS];
	Real uOffset;
	Real vOffset;
	Real scale;
};

// The individual data for a road segment.
enum {MAX_SEG_VERTEX=500, MAX_SEG_INDEX=2000};
enum TCorner CPP_11(: Int)
{
	SEGMENT,
	CURVE,
	TEE,
	FOUR_WAY,
	THREE_WAY_Y,
	THREE_WAY_H,
	THREE_WAY_H_FLIP,
	ALPHA_JOIN,
	NUM_JOINS
};

class RoadSegment
{
public:
	TRoadPt		m_pt1;					///< Drawing location pt1 to pt2.
	TRoadPt		m_pt2;					///< Drawing location to.
	Real			m_curveRadius;	///< Radius if it is a curve.
	TCorner		m_type;				///< Segment, or curve, or intersection.
	Real			m_scale;				///< Scale.
	Real			m_widthInTexture; ///< Width of the road in the texture.
	Int				m_uniqueID;			///< Road type.
	Bool			m_visible;
protected:
	Int										m_numVertex;
	VertexFormatXYZDUV1*	m_vb;
	Int										m_numIndex;
	UnsignedShort*				m_ib;
	TRoadSegInfo					m_info;
	SphereClass						m_bounds;
public:
	RoadSegment();
	~RoadSegment();
public:
	void SetVertexBuffer(VertexFormatXYZDUV1 *vb, Int numVertex);
	void SetIndexBuffer(UnsignedShort *ib, Int numIndex);
	void SetRoadSegInfo(TRoadSegInfo *pInfo) {m_info = *pInfo;};
	void GetRoadSegInfo(TRoadSegInfo *pInfo) {*pInfo = m_info;};
	const SphereClass &getBounds() {return m_bounds;};
	Int GetNumVertex() {return m_numVertex;};
	Int GetNumIndex() {return m_numIndex;};
	const VertexFormatXYZDUV1 *GetVertexData() const {return m_vb;}
	const UnsignedShort *GetIndexData() const {return m_ib;}
	Int GetVertices(VertexFormatXYZDUV1 *destination_vb, Int numToCopy);
	Int GetIndices(UnsignedShort *destination_ib, Int numToCopy, Int offset);
	void updateSegLighting();
	/// GeneralsX @feature ZeroHourEarth: forget (without freeing) the vertex / index copies, after a shallow copy took them.
	void detachBuffers() { m_vb = nullptr; m_numVertex = 0; m_ib = nullptr; m_numIndex = 0; }
	/// GeneralsX @feature ZeroHourEarth: move the piece and its draw data (the streamed window slid under it).
	void translate(Real dx, Real dy);
} ;

class TerrainRoadType;
/// GeneralsX @feature ZeroHourEarth 13/11/2026 One straight piece of a streamed road (World Exploration), in world
/// units of the current window. Pieces of one road share their end points exactly, so the buffer links them.
struct W3DRoadStreamSegment
{
	Real x1, y1, x2, y2;
	TerrainRoadType *type;	///< Roads.ini entry: texture, width (its getters are not const)
};

class RoadType {
public:
	RoadType();
	~RoadType();
protected:
	TextureClass *m_roadTexture;	///<Roads texture
	DX8VertexBufferClass	*m_vertexRoad;	///<Road vertex buffer.
	DX8IndexBufferClass			*m_indexRoad;	///<indices defining a triangles for the road drawing.
	Int			m_numRoadVertices; ///<Number of vertices used in m_vertexRoad.
	Int			m_numRoadIndices;	///<Number of indices used in b_indexRoad;
	Int			m_vertexCapacity;	///< Usable size of m_vertexRoad, 0 = none.
	Int			m_indexCapacity;	///< Usable size of m_indexRoad, 0 = none.
	Int					  m_uniqueID;     ///< ID of the road type in INI.
	Bool					m_isAutoLoaded;
	Int						m_stackingOrder; ///< Order in the drawing.  0 drawn first, then 1 and so on.
	// GeneralsX @feature ZeroHourEarth 12/12/2026 A dense city's streets pass what one pair of buffers can address (16-bit
	// indices): the rest goes into more pairs, drawn after the first. Streamed roads only; made as they are needed.
	struct Part { DX8VertexBufferClass *vertex; DX8IndexBufferClass *index; Int numVertices, numIndices; };
	std::vector<Part> m_more;
	Int m_moreUsed = 0;

#ifdef LOAD_TEST_ASSETS
	AsciiString		m_texturePath;
#endif
public:
	Int getParts() {return 1 + m_moreUsed;}
	Int getPartVertices(Int part) {return part == 0 ? m_numRoadVertices : m_more[part-1].numVertices;}
	Int getPartIndices(Int part) {return part == 0 ? m_numRoadIndices : m_more[part-1].numIndices;}
	void setPart(Int part, Int numVertices, Int numIndices);	///< so many of it are used; the parts after it are not
	DX8VertexBufferClass *getPartVB(Int part) {return part == 0 ? m_vertexRoad : m_more[part-1].vertex;}
	DX8IndexBufferClass *getPartIB(Int part) {return part == 0 ? m_indexRoad : m_more[part-1].index;}
	void needPart(Int part, Int numVertex, Int numIndex);			///< the part is there, each of them this big
	void dropParts();
	void loadTexture(AsciiString path, Int id);
	// GeneralsX @feature The buffers are sized per map to this type's own roads (0 = none), not to MaxRoadVertex/Index
	// for every type in Roads.ini, so a high limit costs memory only on the maps that use it.
	void sizeBuffers(Int numVertex, Int numIndex);
	Int getVertexCapacity() {return m_vertexCapacity;}
	Int getIndexCapacity() {return m_indexCapacity;}
	void applyTexture(Int part = 0);
	Int getStacking() {return m_stackingOrder;}
	void setStacking(Int order) {m_stackingOrder = order;}
	Int getUniqueID() {return m_uniqueID;};
	void gxSetUniqueID(Int id) {m_uniqueID = id;}	///< GeneralsX: a stream graph's stand-in type (no texture, no buffers)
	DX8VertexBufferClass	*getVB() {return m_vertexRoad;};
	DX8IndexBufferClass		*getIB() {return m_indexRoad;}
	Int getNumVertices() {return m_numRoadVertices;}
	void setNumIndices(Int num) {m_numRoadIndices=num; if (num==0) m_moreUsed=0;}
	void setNumVertices(Int num) {m_numRoadVertices=num;}
	Int getNumIndices() {return m_numRoadIndices;}
#ifdef LOAD_TEST_ASSETS
	void setAutoLoaded() {m_isAutoLoaded = true;};
	Bool isAutoLoaded() {return m_isAutoLoaded;};
	AsciiString getPath() {return(m_texturePath);};
	void loadTestTexture();
#endif
}	;

class WorldHeightMap;
struct RoadBuildScratch;
//
// W3DRoadBuffer: Draw buffer for the roads.
//
//
class W3DRoadBuffer
{
friend class BaseHeightMapRenderObjClass;
public:

	W3DRoadBuffer();
	~W3DRoadBuffer();
	/// Loads the roads from the map objects list.
	void loadRoads();
	/// Empties the road buffer.
	void clearAllRoads();
	/// Draws the roads.  Uses terrain bounds for culling.
	void drawRoads(CameraClass * camera, TextureClass *cloudTexture, TextureClass *noiseTexture, Bool wireframe,
																	Int minX, Int maxX, Int minY, Int maxY, RefRenderObjListIterator *pDynamicLightsIterator);
	/// Sets the map pointer.
	void setMap(WorldHeightMap *pMap);
	/// Updates the diffuse lighting in the buffers.
	void updateLighting();
	/// Notifies that the camera moved.
	void updateCenter();
	/// GeneralsX @feature ZeroHourEarth 13/11/2026 Replace every road with these streamed pieces (World Exploration).
	/// The same pipeline as loadRoads() (links, tees, curves, joins), with no limit on the number of segments.
	/// They are kept: a device reset (loadRoads) builds them again instead of the base map's (empty) road list.
	void loadStreamRoads(const W3DRoadStreamSegment *segments, Int count);
	void clearStreamRoads();		///< back to the map's own roads (World Exploration ended)
	/// The window slid: every streamed road moves by (dx, dy) as it is, without the rebuild (which may follow later).
	void translateStreamRoads(Real dx, Real dy);
	Int getNumRoadSegments() const { return m_numRoads; }
	/// GeneralsX @feature ZeroHourEarth 04/12/2026: the streamed roads' graph - links, tees, curves, joins: in a city up to
	/// 150 ms of the game thread, a hitch at every rebuild - made on a worker thread. makeStreamGraph touches nothing of
	/// the game (the road type ids are copied for it on the game thread: streamTypeIds); adoptStreamGraph, on the game
	/// thread, takes the graph (and deletes it) and makes the draw data as loadStreamRoads does.
	void streamTypeIds(std::vector<Int> &ids) const;
	static W3DRoadBuffer *makeStreamGraph(const W3DRoadStreamSegment *segments, Int count, const std::vector<Int> &typeIds,
		Int iniMaxRoadSegments);
	void adoptStreamGraph(W3DRoadBuffer *graph);
	/// (game thread) a graph's draw data, a part each call, for about budgetMs: TRUE once all is made - the roads drawn
	/// meanwhile are the old ones (a city's: up to 75 ms at once). `like`: the terrain's buffer (its height map)
	Bool preloadStreamGraphSome(const W3DRoadBuffer *like, double budgetMs);

protected:
	RoadType *m_roadTypes;	///<Roads texture
	RoadSegment	*m_roads;			///< The road buffer.  All roads are stored here.
	Int			m_numRoads;						///< Number of roads used in m_roads.
	Bool		m_initialized;		///< True if the subsystem initialized.
	WorldHeightMap *m_map;		///< Pointer to the height map data.
	RefRenderObjListIterator *m_lightsIterator;	///< Lighting iterator.
	Int m_curUniqueID;				///< Road type we are rendering at this pass.
	Int m_curRoadType;
#ifdef LOAD_TEST_ASSETS
	Int m_maxUID;				///< Maximum UID.
	Int m_curOpenRoad;  ///< First road type not used.
#endif

	Int m_maxRoadSegments;  ///< Size of m_roads.
	Int m_maxRoadVertex;		///< Size of m_vertexRoad.
	Int m_maxRoadIndex;			///< Size of m_indexRoad.
	Int m_maxRoadTypes;			///< Size of m_roadTypes.
	Int			m_curNumRoadVertices; ///<Number of vertices used in current road type.
	Int			m_curNumRoadIndices;	///<Number of indices used in current road type;
	Int			m_curVertexCapacity;	///< Usable size of the current road type's vertex buffer.
	Int			m_curIndexCapacity;		///< Usable size of the current road type's index buffer.

	// GeneralsX @feature Counts for the [GXROADS] log line: roads that did not fit.
	Int m_mapRoadPairs;				///< Road point pairs on the map.
	Int m_refusedRoadPairs;		///< Pairs left out because m_roads was full.
	Int m_rebuildDropped;			///< Visible segments left out of the last buffer rebuild (vertex/index limit).
	Int m_maxRebuildDropped;	///< Most visible segments left out of one rebuild since the map loaded.
	Int m_iniMaxRoadSegments;	///< MaxRoadSegments; m_roads is sized per map up to it.
	Bool m_segmentsFull;			///< A segment was refused because m_roads was full.

	Bool m_updateBuffers; ///< If true, update the vertex buffers.
	RoadBuildScratch *m_build;	///< The build's indexes; set only inside buildRoadSegments.
	// GeneralsX @feature ZeroHourEarth World Exploration's roads (GXWorldStream.cpp). While set, addMapObjects reads
	// them instead of the map objects, and the draw buffers may reach the 16-bit index ceiling (roadVertexCap).
	std::vector<W3DRoadStreamSegment> m_streamSegments;
	enum { STREAM_ROAD_VERTEX_CAP = 65535 - 4, STREAM_ROAD_INDEX_CAP = 65535 - 4, STREAM_ROAD_SEGMENTS_MAX = 1 << 20 };
	void buildStreamRoads();
	void buildStreamGraph();		///< the graph of m_streamSegments in m_roads (no draw data)
	void finishStreamRoads(Bool preload = true);		///< the draw data of the graph in m_roads
	Int m_gxPass = 0, m_gxIndex = 0;		///< preloadStreamGraphSome's place
	Bool m_gxPreloaded = false;
	struct GraphOnly {};
	W3DRoadBuffer(const std::vector<Int> &typeIds, Int iniMaxRoadSegments, GraphOnly);	///< makeStreamGraph's: no textures
	void addStreamSegments();
	Int roadVertexCap() const;
	Int roadIndexCap() const;
	void loadStreamRoadsInParts();		///< loadRoadsInVertexAndIndexBuffers for them: as many pairs of buffers as they need
	Bool roadFits(RoadSegment *pRoad) const;	///< the piece still goes into the current pair

	void addMapObjects();
	void addMapObject(RoadSegment *pRoad, Int slot, Bool updateTheCounts);
	Int firstRoadEndFrom(const Vector2 &loc, Int fromPos);
	void roadsAtPointAfter(const Vector2 &loc, Int index1, std::vector<Int> &out);
	void adjustStacking(Int topUniqueID, Int bottomUniqueID);
	Int findCrossTypeJoinVector(Vector2 loc, Vector2 *joinVector, Int uniqueID);
	void flipTheRoad(RoadSegment *pRoad) {TRoadPt tmp=pRoad->m_pt1; pRoad->m_pt1 = pRoad->m_pt2; pRoad->m_pt2 = tmp;}; ///< Flips the loc1 and loc2 info.
	void insertCurveSegmentAt(Int ndx1, Int ndx2);
	void insertCrossTypeJoins();
	void insertJoinAt(Int ndx);
	void miter(Int ndx1, Int ndx2);
	void checkLinkAfter(Int ndx);
	void checkLinkBefore(Int ndx);
	void updateCounts(RoadSegment *pRoad);
	void updateCountsAndFlags();
	void insertCurveSegments();
	void insertTeeIntersections();
	void insertTee(Vector2 loc, Int index1, Real scale);
	Bool insertY(Vector2 loc, Int index1, Real scale);
	void insert4Way(Vector2 loc, Int index1, Real scale);
	void offset4Way(TRoadPt *pc1, TRoadPt *pc2, TRoadPt *pc3, TRoadPt *pr3, TRoadPt *pc4, Vector2 loc, Vector2 alignVector, Real widthInTexture);
	void offset3Way(TRoadPt *pc1, TRoadPt *pc2, TRoadPt *pc3, Vector2 loc, Vector2 upVector, Vector2 teeVector, Real widthInTexture);
	void offsetY(TRoadPt *pc1, TRoadPt *pc2, TRoadPt *pc3, Vector2 loc, Vector2 upVector, Real widthInTexture);
	void offsetH(TRoadPt *pc1, TRoadPt *pc2, TRoadPt *pc3, Vector2 loc, Vector2 upVector, Vector2 teeVector, Bool flip, Bool mirror, Real widthInTexture);
	void preloadRoadsInVertexAndIndexBuffers(); ///< Fills the index and vertex buffers for drawing.
	void sizeRoadTypeBuffers(); ///< Sizes each road type's buffers to its roads on this map.
	void buildRoadSegments();		///< Builds m_roads from the map objects.
	Int countMapRoadPairs();			///< Road point pairs on the map.
	void sizeSegmentArray(Int count);	///< Makes m_roads hold count segments.
	void preloadRoadSegment(RoadSegment *pRoad); ///< Fills the index and vertex buffers for drawing 1 segment.
	void loadCurve(RoadSegment *pRoad, Vector2 loc1, Vector2 loc2, Real scale); ///< Fills the index and vertex buffers for drawing 1 fade.
	void loadTee(RoadSegment *pRoad, Vector2 loc1, Vector2 loc2, Bool is4way, Real scale); ///< Fills the index and vertex buffers for drawing 1 tee intersection.
	void loadY(RoadSegment *pRoad, Vector2 loc1, Vector2 loc2, Real scale); ///< Fills the index and vertex buffers for drawing 1 Y intersection.
	void loadAlphaJoin(RoadSegment *pRoad, Vector2 loc1, Vector2 loc2, Real scale); ///< Fills the index and vertex buffers for drawing 1 alpha blend cap.
	void loadH(RoadSegment *pRoad, Vector2 loc1, Vector2 loc2, Bool flip, Real scale); ///< Fills the index and vertex buffers for drawing 1 h tee intersection.
	void loadFloatSection(RoadSegment *pRoad, Vector2 loc,
														Vector2 roadVector, Real height, Real left, Real right, Real uOffset, Real vOffset, Real scale);
	void loadFloat4PtSection(RoadSegment *pRoad, Vector2 loc,
														Vector2 roadNormal, Vector2 roadVector,
														Vector2 *cornersP,
														Real uOffset, Real vOffset, Real uScale, Real vScale);
	void loadLit4PtSection(RoadSegment *pRoad, UnsignedShort *ib, VertexFormatXYZDUV1 *vb, RefRenderObjListIterator *pDynamicLightsIterator);
	void loadRoadsInVertexAndIndexBuffers(); ///< Fills the index and vertex buffers for drawing.
	void loadLitRoadsInVertexAndIndexBuffers(RefRenderObjListIterator *pDynamicLightsIterator); ///< Fills the index and vertex buffers for drawing.
	void loadRoadSegment(UnsignedShort *ib, VertexFormatXYZDUV1 *vb, RoadSegment *pRoad); ///< Fills the index and vertex buffers for drawing 1 segment.
	void allocateRoadBuffers();							 ///< Allocates the buffers.
	void freeRoadBuffers();									 ///< Frees the index and vertex buffers.
	Bool visibilityChanged(const IRegion2D &bounds);								///< Returns true if some roads are now visible that weren't, or vice versa.
	void rotateAbout(Vector2 *ptP, Vector2 center, Real angle);
};
