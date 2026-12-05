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

// AIPathfind.h
// AI pathfinding system
// Author: Michael S. Booth, October 2001

#pragma once

#include "Common/GameType.h"
#include "Common/GameMemory.h"
#include "Common/Snapshot.h"
//#include "GameLogic/Locomotor.h"	// no, do not include this, unless you like long recompiles
#include "GameLogic/LocomotorSet.h"
#include "GameLogic/GameLogic.h"

#include <vector>
#include <unordered_map>

class Bridge;
class Object;
class Weapon;
class PathfindZoneManager;
class PathfindCell;
class PF27Kernel;	// GeneralsX PF27, AI/PF27Kernel.inl

// How close is close enough when moving.

#define PATHFIND_CLOSE_ENOUGH 1.0f
#define PATH_MAX_PRIORITY 0x7FFFFFFF

#define INFANTRY_MOVES_THROUGH_INFANTRY

#if !RETAIL_COMPATIBLE_PATHFINDING
#undef RETAIL_COMPATIBLE_PATHFINDING_ALLOCATION
#endif

  // ZeroHourEarth 27/11/2026: 16 -> 32 bits (the cell keeps 24 of them, PathfindCell::m_zone). World Exploration's
  // window of 6.4 / 8 km needs ~70,000 - 150,000 raw zones; 16 bits held 65,000 and merged the rest into one id.
  // Every map under the old cap gets the same ids as before.
  typedef UnsignedInt zoneStorageType;


//----------------------------------------------------------------------------------------------------------

/**
 * PathNodes are used to create a final Path to return from the
 * pathfinder.  Note that these are not used during the A* search.
 */
class PathNode : public MemoryPoolObject
{
public:
	PathNode();

	Coord3D *getPosition() { return &m_pos; }			///< return position of this node
	const Coord3D *getPosition() const { return &m_pos; }			///< return position of this node
	void setPosition( const Coord3D *pos ) { m_pos = *pos; }	///< set the position of this path node

	const Coord3D *computeDirectionVector();			///< compute direction to next node

	PathNode *getNext() { return m_next; }				///< return next node in the path
	PathNode *getPrevious() { return m_prev; }		///< return previous node in the path
	const PathNode *getNext() const { return m_next; }				///< return next node in the path
	const PathNode *getPrevious() const { return m_prev; }		///< return previous node in the path

	PathfindLayerEnum getLayer() const { return m_layer; }				///< return layer of this node.
	void setLayer( PathfindLayerEnum layer ) { m_layer = layer; }	///< set the layer of this path node

	void setNextOptimized( PathNode *node );

	PathNode *getNextOptimized(Coord2D* dir = nullptr, Real* dist = nullptr)  	///< return next node in optimized path
	{
		if (dir)
			*dir = m_nextOptiDirNorm2D;
		if (dist)
			*dist = m_nextOptiDist2D;
		return m_nextOpti;
	}

	const PathNode *getNextOptimized(Coord2D* dir = nullptr, Real* dist = nullptr) const  	///< return next node in optimized path
	{
		if (dir)
			*dir = m_nextOptiDirNorm2D;
		if (dist)
			*dist = m_nextOptiDist2D;
		return m_nextOpti;
	}

	void setCanOptimize(Bool canOpt) { m_canOptimize = canOpt;}
	Bool getCanOptimize() const { return m_canOptimize;}

	/// given a list, prepend this node, return new list
	PathNode *prependToList( PathNode *list );

	/// given a node, append to this node
	void append( PathNode *list );

public:
	mutable Int					m_id; // Used in Path::xfer() to save & recreate the path list.

private:
	MEMORY_POOL_GLUE_WITH_USERLOOKUP_CREATE( PathNode, "PathNodePool"  );		///< @todo Set real numbers for mem alloc

	PathNode*						m_nextOpti;													///< next node in the optimized path
	PathNode*						m_next;															///< next node in the path
	PathNode*						m_prev;															///< previous node in the path
	Coord3D							m_pos;															///< position of node in space
	PathfindLayerEnum		m_layer;														///< Layer for this section.
	Bool								m_canOptimize;											///< True if this cell can be optimized out.

	Real								m_nextOptiDist2D;										///< if nextOpti is nonnull, the dist to it.
	Coord2D							m_nextOptiDirNorm2D;								///< if nextOpti is nonnull, normalized dir vec towards it.

};

struct ClosestPointOnPathInfo
{
	Real								distAlongPath;
	Coord3D							posOnPath;
	PathfindLayerEnum		layer;
};

#if RTS_ZEROHOUR
// The line-walk memo and the flight-distance repeat are Zero Hour only: the base game has no replay corpus or per-frame CRC here to prove them against, so RTS_GENERALS keeps the retail code exactly.
// Steering line-walk memo. One remembered answer of
// Pathfinder::isLinePassableMemo - the steering walk computePointOnPath makes every tick for every unit on a path. The
// answer is a function of the key below and of cell state inside bx0..by1 (8x8-cell blocks); it is reused only while no
// cell write that can move it has happened there since (see gxLineNoteCell in AIPathfind.cpp). A cache, never state:
// not saved, not CRC'd, invalid on construction, and every answer equals the walk it replaces.
void gxLineNoteGlobal();	///< GeneralsX: a cell write with no coordinates (terrain, layers, pinch) - every memo is stale
struct GXLineMemo
{
	Bool valid;
	Bool result;
	Short layer;
	Int sx, sy, ex, ey;																					///< start / end cells
	ObjectID obj, aiIgnore, pfIgnore;
	LocomotorSurfaceTypeMask surfaces;
	Int radius;
	Bool center, crusher;
	Int bx0, by0, bx1, by1;																			///< blocks the footprint sweep touches
	unsigned long long epoch, global;
};

#endif
/**
 * This class encapsulates a "path" returned by the Pathfinder.
 */
class Path : public MemoryPoolObject, public Snapshot
{
public:
	Path();

	PathNode *getFirstNode() { return m_path; }
	PathNode *getLastNode() { return m_pathTail; }

	void updateLastNode( const Coord3D *pos );

	void prependNode( const Coord3D *pos, PathfindLayerEnum layer );				///< Create a new node at the head of the path
	void appendNode( const Coord3D *pos, PathfindLayerEnum layer );				///< Create a new node at the end of the path
	void setBlockedByAlly(Bool blocked) {m_blockedByAlly = blocked;}
	Bool getBlockedByAlly() {return m_blockedByAlly;}
	void optimize( const Object *obj, LocomotorSurfaceTypeMask acceptableSurfaces, Bool blocked );			///< Optimize the path to discard redundant nodes

	void optimizeGroundPath( Bool crusher, Int diameter );			///< Optimize the ground path to discard redundant nodes

	/// Given a location, return nearest location on path, and along-path dist to end as function result
	void computePointOnPath( const Object *obj, const LocomotorSet& locomotorSet, const Coord3D& pos, ClosestPointOnPathInfo& out);

	/// Given a location, return nearest location on path, and along-path dist to end as function result
	void peekCachedPointOnPath( Coord3D& pos ) const {pos = m_cpopOut.posOnPath;}
	Bool gxPeekReusablePointOnPath( const Coord3D& pos, Coord3D& out ) const;	///< GeneralsX: computePointOnPath's answer for pos only if it would come from the cache (blocked-ring check)

	/// Given a flight path, compute the distance to goal (0 if we are past it) & return the goal pos.
	Real computeFlightDistToGoal( const Coord3D *pos, Coord3D& goalPos );

	/// Given a location, return closest location on path, and along-path dist to end as function result
#if RTS_ZEROHOUR
	void markOptimized() {m_isOptimized = true; ++m_gxPathVersion;}
#else
	void markOptimized() {m_isOptimized = true;}
#endif

protected:
	// snapshot interface
	virtual void crc( Xfer *xfer ) override;
	virtual void xfer( Xfer *xfer ) override;
	virtual void loadPostProcess() override;

protected:
	enum {MAX_CPOP=20};			///< Max times we will return the cached cpop.
	MEMORY_POOL_GLUE_WITH_USERLOOKUP_CREATE( Path, "PathPool" );							///< @todo Set real numbers for mem alloc

	friend class PF27Kernel;	// GeneralsX PF27 trace: hashes the whole Path, private fields included
	PathNode*		m_path;															///< The list of PathNode objects that define the path
	PathNode*		m_pathTail;
	Bool				m_isOptimized;											///< True if the path has been optimized
	Bool				m_blockedByAlly;										///< An ally needs to move off of this path.
	// caching info for computePointOnPath.
	Bool										m_cpopValid;
	Int											m_cpopCountdown;				///< We only return the same cpop MAX_CPOP times.  It is occasionally possible to get stuck.
	Coord3D									m_cpopIn;
	ClosestPointOnPathInfo	m_cpopOut;
	const PathNode*					m_cpopRecentStart;
#if RTS_ZEROHOUR
	GXLineMemo							m_gxLineMemo[3];				///< GeneralsX: computePointOnPath's three line walks
	// GeneralsX: computeFlightDistToGoal's last answer, reused for a repeat call in the same logic frame at the same
	// position (see computeFlightDistToGoal). m_gxPathVersion moves on every Path mutator.
	UnsignedInt							m_gxPathVersion;
	Bool										m_gxFlightValid;
	UnsignedInt							m_gxFlightFrame;
	UnsignedInt							m_gxFlightVersion;
	const PathNode*					m_gxFlightStart;
	Coord3D									m_gxFlightPos;
	Coord3D									m_gxFlightGoal;
	Real										m_gxFlightDist;
#endif
};

//----------------------------------------------------------------------------------------------------------

// See GameType.h for
// enum {LAYER_INVALID = 0, LAYER_GROUND = 1, LAYER_TOP=2 };

// Fits in 4 bits for now
enum {MAX_WALL_PIECES = 128};

class PathfindCellInfo
{
	friend class PathfindCell;
	friend class PF27Kernel;	// GeneralsX PF27 trace: hashes what a search leaves on kept infos
public:
#if RETAIL_COMPATIBLE_PATHFINDING
	static void forceCleanPathFindCellInfos();
#endif
	static void allocateCellInfos();
	static void releaseCellInfos();

	static PathfindCellInfo * getACellInfo(PathfindCell *cell, const ICoord2D &pos);
	static void releaseACellInfo(PathfindCellInfo *theInfo);

protected:
	static PathfindCellInfo *s_infoArray;
	static PathfindCellInfo *s_firstFree;							///<


	PathfindCellInfo *m_nextOpen, *m_prevOpen;						///< for A* "open" list, shared by closed list

	PathfindCellInfo *m_pathParent;												///< "parent" cell from pathfinder
	PathfindCell *m_cell;															///< Cell this info belongs to currently.

	UnsignedShort m_totalCost, m_costSoFar;	///< cost estimates for A* search

	/// have to include cell's coordinates, since cells are often accessed via pointer only
	ICoord2D m_pos;

	ObjectID m_goalUnitID; ///< The objectID of the ground unit whose goal this is.
	ObjectID m_posUnitID;  ///< The objectID of the ground unit that is occupying this cell.
	ObjectID m_goalAircraftID; ///< The objectID of the aircraft whose goal this is.

	ObjectID m_obstacleID;	///< the object ID who overlaps this cell

	UnsignedInt m_isFree:1;
	UnsignedInt m_blockedByAlly:1;///< True if this cell is blocked by an allied unit.
	UnsignedInt m_obstacleIsFence:1;///< True if occupied by a fence.
	UnsignedInt m_obstacleIsTransparent:1;///< True if obstacle is transparent (undefined if obstacleid is invalid)
	/// @todo Do we need both mark values in this cell?  Can't store a single value and compare it?
	UnsignedInt m_open:1;													///< place for marking this cell as on the open list
	UnsignedInt m_closed:1;												///< place for marking this cell as on the closed list
};

// GeneralsX: The open list's cost index. Defined in AIPathfind.cpp
// because nothing outside it has any business touching it.
struct GXOpenListIndex;

// TheSuperHackers @info The PathfindCellList class acts as a new management class for the pathfindcell open and closed lists
class PathfindCellList
{
	friend class PathfindCell;

public:
	PathfindCellList()
	 : m_head(nullptr), m_tail(nullptr), m_count(0), m_countValid(true),
	   m_index(nullptr), m_indexValid(false), m_indexNeedsSeed(false), m_satHead(nullptr) {}
	~PathfindCellList();

	// GeneralsX: Out of line since it now has to clear the cost
	// index as well. It runs a handful of times per search, never per insertion.
#if RETAIL_COMPATIBLE_PATHFINDING
	// The retail seed path installs a head WITHOUT going through an insertion sort, so it is the
	// one place m_tail/m_count have to be set by hand. Setting m_tail here is unobservable in
	// existing behaviour - the only reader of m_tail is canReverseSort(), which the retail arm
	// never reaches.
	void reset(PathfindCell* newHead = nullptr);
#else
	void reset();
#endif

	PathfindCell* getHead() const { return m_head; }

	Bool empty() const { return m_head == nullptr; }

	// GeneralsX: Allocate the cost index up front, from Pathfinder's constructor next to the
	// cell-info pool, never inside a search, where the allocator throws instead of letting the insertion fall back to the
	// walk. A failed allocation leaves the index off and the walks on.
	void allocateIndex();

	Bool canReverseSort(PathfindCell& currentCell) const;

	// GeneralsX: Bookkeeping only. m_count is the number of cells
	// linked into this list; m_countValid goes false on any path that truncates or abandons the
	// list without unlinking cell by cell (the retail crash failovers do exactly that), because
	// after one of those the count is a guess and must not be used to prove anything.
	UnsignedInt getCount() const { return m_count; }
	Bool isCountValid() const { return m_countValid; }
	void invalidateCount() { m_countValid = false; }

private:
	PathfindCell* m_head;
	PathfindCell* m_tail;
	UnsignedInt m_count;
	Bool m_countValid;

	GXOpenListIndex* m_index;	///< cost index; only ever allocated for the open list
	Bool m_indexValid;			///< false whenever the index cannot be trusted to be complete
	Bool m_indexNeedsSeed;		///< a head was installed by reset() without going through an insert

	// GeneralsX: The first cell of a run of 65535-cost (saturated, gxPathCost16) cells
	// that ends at the tail, or null. Every cell from here to the tail costs 65535, so a cheaper cell's reverse walk
	// can start here instead of crossing the whole run. Kept by the fixed insertion sorts,
	// removeFromOpenList and reset(); the open list only.
	PathfindCell* m_satHead;
};

/**
 * This represents one cell in the pathfinding grid.
 * These cells categorize the world into idealized cellular states,
 * and are also used for efficient A* pathfinding.
 * @todo Optimize memory usage of pathfind grid.
 */
// GeneralsX: Measure before widening (audit S10-F10). The A* costs are kept in
// 16 bits (PathfindCellInfo::m_totalCost/m_costSoFar), so a cost above 65535 wraps and sorts as cheap.
// Every store narrows through PathfindCell::setCostSoFar/setTotalCost, which count here how many stores
// were above 65535 (cwrap=; since gxPathCost16 these saturate rather than wrap) and the largest cost asked
// for (cmax=); [GXPATH] reports both, never reset, under GX_PATHTRACE. Observation only: no simulation code
// reads them.
// Compiled in only with -DGX_PATHCOST_COUNT=ON (cmake/config-build.cmake): this is the A* cell-expansion
// path, and a shipping build does not spend its tick on a counter nobody reads.
#if defined(GX_PATHCOST_COUNT)
extern UnsignedInt g_gxPathCostMax, g_gxPathCostWraps;
inline void gxNotePathCost(UnsignedInt cost)
{
	if (cost > g_gxPathCostMax)
		g_gxPathCostMax = cost;
	if (cost > 0xFFFFu)
		++g_gxPathCostWraps;
}
#else
inline void gxNotePathCost(UnsignedInt) {}
#endif

// GeneralsX: Saturate the A* costs at 65535 instead of wrapping (audit S10-F10).
// A wrapped cost sorts a very expensive cell as cheap; a 30-minute 12-AI match wrapped 7 times in one capped
// search (fix-audit-bugs, seed 103). Saturated cells all sort last, in insertion order, and a cell stored at
// 65535 is improved only by a path costing less than that. Only searches that used to wrap change. Every value
// stored stays within 0..65535, so the open-list cost index (GX_COST_BUCKETS) keeps every bucket in range.
// Trade-off: 16-bit saturation; widening to 32 bits needs a new open-list index (roadmap G-G13-01).
inline UnsignedShort gxPathCost16(UnsignedInt cost)
{
#if RETAIL_COMPATIBLE_CRC
	return (UnsignedShort)cost;
#else
	return cost > 0xFFFFu ? (UnsignedShort)0xFFFFu : (UnsignedShort)cost;
#endif
}

enum { PATHFIND_ZONE_FIELD_MAX = (1 << 24) - 1 };	///< ZeroHourEarth: the largest zone a cell holds (m_zone : 24)

class PathfindCell
{
	friend class PF27Kernel;	// GeneralsX PF27 trace: reads m_info
public:

	enum CellType
	{
		CELL_CLEAR		= 0x00,									///< clear, unobstructed ground
		CELL_WATER		= 0x01,									///< water area
		CELL_CLIFF		= 0x02,									///< steep altitude change
		CELL_RUBBLE		= 0x03,									///< Cell is occupied by rubble.
		CELL_OBSTACLE	= 0x04,									///< Occupied by a structure
		CELL_BRIDGE_IMPASSABLE = 0x05,				///< Piece of a bridge that is impassable.
		CELL_IMPASSABLE = 0x06								///< Just plain impassable except for aircraft.
	};

	enum CellFlags
	{
		NO_UNITS		= 0x00,						///< No units in this cell.
		UNIT_GOAL		= 0x01,						///< A unit is heading to this cell.
		UNIT_PRESENT_MOVING	= 0x02,		///< A unit is moving through this cell.
		UNIT_PRESENT_FIXED	= 0x03,		///< A unit is stationary in this cell.
		UNIT_GOAL_OTHER_MOVING	= 0x05		///< A unit is moving through this cell, and another unit has this as it's goal.
	};

	/// reset the cell
	void reset();

	PathfindCell();
	~PathfindCell();

	Bool setTypeAsObstacle( Object *obstacle, Bool isFence, const ICoord2D &pos );				///< flag this cell as an obstacle, from the given one
	Bool removeObstacle( Object *obstacle );				///< unflag this cell as an obstacle, from the given one
	void setType( CellType type );	///< set the cell type
	/// ZeroHourEarth 28/11/2026: reset() then setType(type) and setPinched(pinched), for the world shift's parallel rebuild -
	/// FALSE (nothing done) when the cell holds an info (reset() must give it back to its pool, on the game thread). No line
	/// memo note: the caller notes once for the whole map.
	Bool gxResetToType( CellType type, Bool pinched );
	/// ZeroHourEarth 4/12/2026: what the terrain and the footprints made of the cell (type, pinched, fence, transparent:
	/// bits 0-3, 4, 5, 6) and its obstacle - the world shift carries them over to the cell the ground moved to
	UnsignedByte gxObstacleBits() const { return (UnsignedByte)(m_type | (m_pinched << 4) | (m_obstacleIsFence << 5) | (m_obstacleIsTransparent << 6)); }
	ObjectID gxObstacleRaw() const { return m_obstacleID; }
	void gxRestoreObstacle( UnsignedByte bits, ObjectID id )
	{
		m_type = bits & 15; m_pinched = (bits >> 4) & 1; m_obstacleIsFence = (bits >> 5) & 1; m_obstacleIsTransparent = (bits >> 6) & 1;
		m_obstacleID = id;
	}
	CellType getType() const { return (CellType)m_type; }				///< get the cell type
	CellFlags getFlags() const { return (CellFlags)m_flags; }				///< get the cell type
	Bool isAircraftGoal() const {return m_aircraftGoal != 0;}

	Bool isObstaclePresent( ObjectID objID ) const;					///< return true if the given object ID is registered as an obstacle in this cell
#if RETAIL_COMPATIBLE_PATHFINDING_ALLOCATION
	// TheSuperHackers @info isObstructionInvalid() and clearObstruction() only used during retail compatible pathfinding failover cleanup
	Bool isObstructionInvalid() const { return m_obstacleID != INVALID_ID && m_info == nullptr && (m_type == CELL_OBSTACLE || m_type == CELL_IMPASSABLE); }
#if RTS_ZEROHOUR
	void clearObstruction() { gxLineNoteGlobal(); m_type = CELL_CLEAR; m_obstacleID = INVALID_ID; m_obstacleIsFence = false; m_obstacleIsTransparent = false; }
#else
	void clearObstruction() { m_type = CELL_CLEAR; m_obstacleID = INVALID_ID; m_obstacleIsFence = false; m_obstacleIsTransparent = false; }
#endif
#endif

	inline Bool isObstacleTransparent() const;
	inline Bool isObstacleFence() const;

	/// Return estimated cost from given cell to reach goal cell
	UnsignedInt costToGoal( PathfindCell *goal );

	UnsignedInt costToHierGoal( PathfindCell *goal );

	UnsignedInt costSoFar( PathfindCell *parent );

#if RETAIL_COMPATIBLE_PATHFINDING
	// Forward insertion sort that is 100% retail compatible
	void forwardInsertionSortRetailCompatible(PathfindCellList& list);
#endif
	// GeneralsX: Same landing point as the walk above, found through
	// the open list's cost index instead of by walking. Returns false when the index cannot prove
	// it would agree, in which case the caller must do the walk. See AIPathfind.cpp.
	// GeneralsX: Compiled for the fixed pathfinder too: its two walks
	// (forward/reverseInsertionSort) land on the same cell as the retail walk does.
	Bool indexedInsertRetailEquivalent(PathfindCellList& list);

	// Forward insertion sort, in ascending cost order
	void forwardInsertionSort(PathfindCellList& list);

	// Reverse insertion sort, in ascending cost order
	void reverseInsertionSort(PathfindCellList& list);

	/// put self on "open" list in ascending cost order
	void putOnSortedOpenList( PathfindCellList &list );

	/// remove self from "open" list
	void removeFromOpenList( PathfindCellList &list );

	/// put self on "closed" list, return new list
	void putOnClosedList( PathfindCellList &list );

	/// remove self from "closed" list
	void removeFromClosedList( PathfindCellList &list );

	/// remove all cells from closed list.
	static Int releaseClosedList( PathfindCellList &list );

	/// remove all cells from closed list.
	static Int releaseOpenList( PathfindCellList &list );

	inline PathfindCell *getNextOpen() {return m_info->m_nextOpen?m_info->m_nextOpen->m_cell: nullptr;}
	inline PathfindCell *getPrevOpen() {return m_info->m_prevOpen?m_info->m_prevOpen->m_cell: nullptr;}

	inline UnsignedShort getXIndex() const {return m_info->m_pos.x;}
	inline UnsignedShort getYIndex() const {return m_info->m_pos.y;}

	inline Bool isBlockedByAlly() const;
	inline void setBlockedByAlly(Bool blocked);

	inline Bool getOpen() const {return m_info->m_open;}
	inline Bool getClosed() const {return m_info->m_closed;}
	inline UnsignedInt getCostSoFar() const {return m_info->m_costSoFar;}
	inline UnsignedInt getTotalCost() const {return m_info->m_totalCost;}

	inline UnsignedInt getTotalCostDifference(PathfindCell& other) const;

	inline void setCostSoFar(UnsignedInt cost) { if( m_info ) { gxNotePathCost(cost); m_info->m_costSoFar = gxPathCost16(cost); } }
	inline void setTotalCost(UnsignedInt cost) { if( m_info ) { gxNotePathCost(cost); m_info->m_totalCost = gxPathCost16(cost); } }

	void setParentCell(PathfindCell* parent);
	void clearParentCell();
	void setParentCellHierarchical(PathfindCell* parent);
	inline PathfindCell* getParentCell() const {return m_info ? m_info->m_pathParent ? m_info->m_pathParent->m_cell : nullptr : nullptr;}

	Bool startPathfind( PathfindCell *goalCell );
	Bool getPinched() const {return m_pinched;}
#if RTS_ZEROHOUR
	void setPinched(Bool pinch) { if (m_pinched != (pinch ? 1 : 0)) gxLineNoteGlobal(); m_pinched = pinch;	}
#else
	void setPinched(Bool pinch) {m_pinched = pinch;	}
#endif

	Bool allocateInfo(const ICoord2D &pos);
	void releaseInfo();
	Bool hasInfo() const {return m_info!=nullptr;}
	zoneStorageType getZone() const {return m_zone;}
	void setZone(zoneStorageType zone) {m_zone = zone;}
	void setGoalUnit(ObjectID unit, const ICoord2D &pos );
	void setGoalAircraft(ObjectID unit, const ICoord2D &pos );
	void setPosUnit(ObjectID unit, const ICoord2D &pos );
	inline ObjectID getGoalUnit() const {ObjectID id = m_info?m_info->m_goalUnitID:INVALID_ID; return id;}
	inline ObjectID getGoalAircraft() const {ObjectID id = m_info?m_info->m_goalAircraftID:INVALID_ID; return id;}
	inline ObjectID getPosUnit() const {ObjectID id = m_info?m_info->m_posUnitID:INVALID_ID; return id;}

	inline ObjectID getObstacleID() const;

#if RTS_ZEROHOUR
	void setLayer( PathfindLayerEnum layer ) { gxLineNoteGlobal(); m_layer = layer; }	///< set the cell layer
#else
	void setLayer( PathfindLayerEnum layer ) { m_layer = layer; }	///< set the cell layer
#endif
	PathfindLayerEnum getLayer() const { return (PathfindLayerEnum)m_layer; }				///< get the cell layer

#if RTS_ZEROHOUR
	void setConnectLayer( PathfindLayerEnum layer ) { gxLineNoteGlobal(); m_connectsToLayer = layer; }	///< set the cell layer	connect id
#else
	void setConnectLayer( PathfindLayerEnum layer ) { m_connectsToLayer = layer; }	///< set the cell layer	connect id
#endif
	PathfindLayerEnum getConnectLayer() const { return (PathfindLayerEnum)m_connectsToLayer; }				///< get the cell layer connect id

private:
	PathfindCellInfo *m_info;
	ObjectID m_obstacleID;	                  ///< the object ID who overlaps this cell
	UnsignedInt m_blockedByAlly : 1;          ///< True if this cell is blocked by an allied unit.
	UnsignedInt m_obstacleIsFence : 1;        ///< True if occupied by a fence.
	UnsignedInt m_obstacleIsTransparent : 1;  ///< True if obstacle is transparent (undefined if obstacleid is invalid)

	// GeneralsX: 14 -> 16 bits: labelling hands out ids up to maxZones (24,000, AIPathfind.cpp) and
	// a 14-bit field silently cut 16,384..23,999 to other zones; a 32-start map measured 15,876 before any building.
	// Identical for every id below 16,384 (every shipped map: max 10,453 measured). The cell grows by up to 2 bytes.
	// ZeroHourEarth 27/11/2026: 16 -> 24 bits (PATHFIND_ZONE_FIELD_MAX). An UnsignedInt field now, so it shares the
	// 32 bits of the three flags above: the cell does not grow.
	zoneStorageType m_zone : 24;              ///< Zone. Each zone is a set of adjacent terrain type.  If from & to in the same zone, you can successfully pathfind.  If not,
	                                          /// you still may be able to if you can cross multiple terrain types.
	UnsignedShort m_aircraftGoal : 1;         ///< This is an aircraft goal cell.
	UnsignedShort m_pinched : 1;              ///< This cell is surrounded by obstacle cells.
	UnsignedByte m_type : 4;                  ///< what type of cell terrain this is.
	UnsignedByte m_flags : 4;                 ///< what type of units are in or moving through this cell.
	UnsignedByte m_connectsToLayer : 4;       ///< This cell can pathfind onto this layer, if > LAYER_TOP.
	UnsignedByte m_layer : 4;                 ///< Layer of this cell.
};

typedef PathfindCell *PathfindCellP;


// how close a unit has to be in z to interact with the layer.
#define LAYER_Z_CLOSE_ENOUGH_F 10.0f
/**
 * This class represents a bridge in the map. This is effectively
 * a sub-rectangle of the big pathfind map.
 */
class PathfindLayer
{
public:
	PathfindLayer();
	~PathfindLayer();
public:
	void reset();
	Bool init(Bridge *theBridge, PathfindLayerEnum layer);
	void allocateCells(const IRegion2D *extent);
	Int gxCellCount() const { return m_width * m_height; }
	Bool gxHasCells() const { return m_layerCells != nullptr; }	///< GeneralsX: a streamed bridge's layer gets its cells late (gxAllocateLayers)
	void gxCellRegion(IRegion2D &r) const { r.lo.x = m_xOrigin; r.lo.y = m_yOrigin; r.hi.x = m_xOrigin + m_width - 1; r.hi.y = m_yOrigin + m_height - 1; }	///< GeneralsX: the ground cells it covers
	void allocateCellsForWallLayer(const IRegion2D *extent, ObjectID *wallPieces, Int numPieces);
	void classifyCells();
	void classifyWallCells(ObjectID *wallPieces, Int numPieces);
	Bool setDestroyed(Bool destroyed);
	Bool isUnused(); // True if it doesn't contain a bridge.
	Bool isDestroyed() {return m_destroyed;} // True if it has been destroyed.
	PathfindCell *getCell(Int x, Int y);
	Int getZone() {return m_zone;}
	void setZone(Int zone) {m_zone = zone;}
	void applyZone(); // Propagates m_zone to all cells.
	void getStartCellIndex(ICoord2D *start) {*start = m_startCell;}
	void getEndCellIndex(ICoord2D *end) {*end = m_endCell;}

	ObjectID getBridgeID();
	Bool connectsZones(PathfindZoneManager *zm, const LocomotorSet& locomotorSet,Int zone1, Int zone2);
	Bool isPointOnWall(ObjectID *wallPieces, Int numPieces, const Coord3D *pt);

#if defined(RTS_DEBUG)
	void doDebugIcons() ;
#endif
protected:
	void classifyLayerMapCell( Int i, Int j , PathfindCell *cell, Bridge *theBridge);
	void classifyWallMapCell( Int i, Int j, PathfindCell *cell , ObjectID *wallPieces, Int numPieces);

private:
	friend class PF27Kernel;	// GeneralsX: reads the cell block for its dense index
	PathfindCell *m_blockOfMapCells;		///< Pathfinding map - contains iconic representation of the map
	PathfindCell **m_layerCells;		///< Pathfinding map indexes - contains matrix indexing into the map.
	Int m_width;		// Number of cells in x
	Int m_height;		// Number of cells in y
	Int m_xOrigin;	// Index of first cell in x
	Int m_yOrigin;	// Index of first cell in y
	ICoord2D m_startCell; // pathfind cell indexes for center cell on the from side.
	ICoord2D m_endCell; // pathfind cell indexes for center cell on the to side.

	PathfindLayerEnum m_layer;
	Int m_zone;			// Whole bridge is in same zone.
	Bridge *m_bridge; // Corresponding bridge in TerrainLogic.
	Bool m_destroyed;


};


#define PATHFIND_CELL_SIZE		10
#define PATHFIND_CELL_SIZE_F	10.0f

enum { PATHFIND_QUEUE_LEN=512};

struct TCheckMovementInfo;

/**
 * This class is a helper class for zone manager.  It maintains information regarding the
 * LocomotorSurfaceTypeMask equivalencies within a ZONE_BLOCK_SIZE x ZONE_BLOCK_SIZE area of
 * cells.  This is used in hierarchical pathfinding to find the best coarse path at the
 * block level.
 */
class ZoneBlock
{
public:
	ZoneBlock();
	~ZoneBlock();  // not virtual, please don't override without making virtual.  jba.

	void blockCalculateZones(	PathfindCell **map, PathfindLayer layers[], const IRegion2D &bounds);	///< Does zone calculations.
	zoneStorageType getEffectiveZone(LocomotorSurfaceTypeMask acceptableSurfaces, Bool crusher, zoneStorageType zone) const;

	Bool getInteractsWithBridge() const {return m_interactsWithBridge;}
	void setInteractsWithBridge(Bool interacts) {m_interactsWithBridge = interacts;}

protected:
	void allocateZones();
	void freeZones();

protected:
	ICoord2D		m_cellOrigin;

	zoneStorageType m_firstZone; // First zone in this block.
	UnsignedShort m_numZones;	 // Number of zones in this block.  If == 1, there is only one zone, and
														 // no zone equivalency arrays will be allocated.

	UnsignedShort m_zonesAllocated;
	zoneStorageType *m_groundCliffZones;
	zoneStorageType *m_groundWaterZones;
	zoneStorageType *m_groundRubbleZones;
	zoneStorageType *m_crusherZones;
	Bool					m_interactsWithBridge;
};
typedef ZoneBlock *ZoneBlockP;

/**
 * This class manages the zones in the map.  A zone is an area in the map that
 * is one contiguous type of terrain (clear, cliff, water, building).  If
 * a unit is in a zone, and wants to move to another location, the destination
 * zone has to be the same, or it can't get there.
 * There are equivalency tables for meta-zones.  For example, an amphibious craft can
 * travel through water and clear cells.
 */
class PathfindZoneManager
{
	friend class PF27Kernel;	// GeneralsX PF27 trace: hashes the passable block flags
public:
	enum {INITIAL_ZONES = 256};
	enum {ZONE_BLOCK_SIZE = 10};	// Zones are calculated in blocks of 20x20.  This way, the raw zone numbers can be used to
	enum {UNINITIALIZED_ZONE = 0};
																// compute hierarchically between the 20x20 blocks of cells. jba.
	PathfindZoneManager();
	~PathfindZoneManager();

	void reset();

	Bool needToCalculateZones() const {return m_nextFrameToCalculateZones <= TheGameLogic->getFrame() ;} ///< Returns true if the zones need to be recalculated.
	void markZonesDirty() ; ///< Called when the zones need to be recalculated.
	void updateZonesForModify( PathfindCell **map,  PathfindLayer layers[], const IRegion2D &structureBounds, const IRegion2D &globalBounds ) ; ///< Called to recalculate an area when a structure has been removed.
	void calculateZones(	PathfindCell **map, PathfindLayer layers[], const IRegion2D &bounds);	///< Does zone calculations.
	/// ZeroHourEarth: calculateZones' parallel first pass - a block's own flag, from the block's own job only
	void gxSetBlockBridge(Int xBlock, Int yBlock, Bool bridge);
	zoneStorageType getEffectiveZone(LocomotorSurfaceTypeMask acceptableSurfaces, Bool crusher, zoneStorageType zone) const;
	zoneStorageType getEffectiveTerrainZone(zoneStorageType zone) const;

	void getExtent(ICoord2D &extent) const {extent = m_zoneBlockExtent;}

	/// return zone relative the the block zone that this cell resides in.
	zoneStorageType getBlockZone(LocomotorSurfaceTypeMask acceptableSurfaces, Bool crusher, Int cellX, Int cellY, PathfindCell **map) const;
	void allocateBlocks(const IRegion2D &globalBounds);

	void clearPassableFlags();
	Bool isPassable(Int cellX, Int cellY) const;
	Bool clipIsPassable(Int cellX, Int cellY) const;
	void setPassable(Int cellX, Int cellY, Bool passable);

	void setAllPassable();

	void setBridge(Int cellX, Int cellY, Bool bridge);
	Bool interactsWithBridge(Int cellX, Int cellY) const;

private:
	void allocateZones();
	void freeZones();
	void freeBlocks();

private:
	ZoneBlock			*m_blockOfZoneBlocks;			///< Zone blocks - Info for hierarchical pathfinding at a "blocky" level.
	ZoneBlock			**m_zoneBlocks;						///< Zone blocks as a matrix - contains matrix indexing into the map.
	// GeneralsX: The per-block passable flag used to live in each 56-byte
	// ZoneBlock, so every clearPassableFlags/setAllPassable (once or twice per path search) strode the
	// whole block array. Dense [blockX*m_zoneBlockExtent.y+blockY] bytes make both sweeps a memset.
	Bool					*m_passableBlocks;
	ICoord2D			m_zoneBlockExtent;				///< Zone block extents. Not the same scale as the pathfind extents.

	zoneStorageType m_maxZone;							///< Max zone used. (ZeroHourEarth: 32 bits, with the zones)
	UnsignedInt		m_nextFrameToCalculateZones;		///< When should I recalculate, next?.
	// GeneralsX: UnsignedShort -> UnsignedInt: allocateZones doubles it past m_maxZone,
	// and with the 65,000-zone cap a short wrapped 32,768 * 2 to 0 and the doubling loop never ended.
	UnsignedInt m_zonesAllocated;
	zoneStorageType *m_groundCliffZones;
	zoneStorageType *m_groundWaterZones;
	zoneStorageType *m_groundRubbleZones;
	zoneStorageType *m_terrainZones;
	zoneStorageType *m_crusherZones;
	zoneStorageType *m_hierarchicalZones;
};

/**
 * The pathfinding services interface provides access to the 3 expensive path find calls:
 * findPath, findClosestPath, and findAttackPath.
 * It is only available to units when their ai interface doPathfind method is called.
 * This allows the pathfinder to spread out the pathfinding over a number of frames
 * when a lot of units are trying to pathfind all at the same time.
 */
class PathfindServicesInterface {
public:
	virtual Path *findPath( Object *obj, const LocomotorSet& locomotorSet, const Coord3D *from,
		const Coord3D *to )=0;	///< Find a short, valid path between given locations
	/** Find a short, valid path to a location NEAR the to location.
		This succeeds when the destination is unreachable (like inside a building).
		If the destination is unreachable, it will adjust the to point.  */
	virtual Path *findClosestPath( Object *obj, const LocomotorSet& locomotorSet, const Coord3D *from,
		Coord3D *to, Bool blocked, Real pathCostMultiplier, Bool moveAllies )=0;

	/** Find a short, valid path to a location that obj can attack victim from.  */
	virtual Path *findAttackPath( const Object *obj, const LocomotorSet& locomotorSet, const Coord3D *from,
		const Object *victim, const Coord3D* victimPos, const Weapon *weapon )=0;

	/** Patch to the exiting path from the current position, either because we became blocked,
  or because we had to move off the path to avoid other units. */
	virtual Path *patchPath( const Object *obj, const LocomotorSet& locomotorSet,
		Path *originalPath, Bool blocked ) = 0;

	/** Find a short, valid path to a location that is away from the repulsors.  */
	virtual Path *findSafePath( const Object *obj, const LocomotorSet& locomotorSet,
		const Coord3D *from, const Coord3D* repulsorPos1, const Coord3D* repulsorPos2, Real repulsorRadius ) = 0;

};

/**
 * The Pathfinding engine itself.
 */
// GeneralsX: The pathfind queue's save block, CHUNK_GXPathfindQueue (AIPathfind.cpp; GameState::init).
extern Snapshot *TheGXPathfindQueueState;

class Pathfinder : PathfindServicesInterface, public Snapshot
{
// The following routines are private, but available through the doPathfind callback to aiInterface. jba.
private:
	virtual Path *findPath( Object *obj, const LocomotorSet& locomotorSet, const Coord3D *from, const Coord3D *to) override;	///< Find a short, valid path between given locations
	/** Find a short, valid path to a location NEAR the to location.
		This succeeds when the destination is unreachable (like inside a building).
		If the destination is unreachable, it will adjust the to point.  */
	virtual Path *findClosestPath( Object *obj, const LocomotorSet& locomotorSet, const Coord3D *from,
		Coord3D *to, Bool blocked, Real pathCostMultiplier, Bool moveAllies ) override;

	/** Find a short, valid path to a location that obj can attack victim from.  */
	virtual Path *findAttackPath( const Object *obj, const LocomotorSet& locomotorSet, const Coord3D *from,
		const Object *victim, const Coord3D* victimPos, const Weapon *weapon ) override;

	/** Find a short, valid path to a location that is away from the repulsors.  */
	virtual Path *findSafePath( const Object *obj, const LocomotorSet& locomotorSet,
		const Coord3D *from, const Coord3D* repulsorPos1, const Coord3D* repulsorPos2, Real repulsorRadius ) override;

	/** Patch to the exiting path from the current position, either because we became blocked,
  or because we had to move off the path to avoid other units. */
	virtual Path *patchPath( const Object *obj, const LocomotorSet& locomotorSet,
		Path *originalPath, Bool blocked ) override;

public:
	Pathfinder();
	~Pathfinder() ;

	void reset();														///< Reset system in preparation for new map

	// --------------- inherited from Snapshot interface --------------
	virtual void crc( Xfer *xfer ) override;
	virtual void xfer( Xfer *xfer ) override;
	virtual void loadPostProcess() override;

	Bool clientSafeQuickDoesPathExist( const LocomotorSet& locomotorSet, const Coord3D *from, const Coord3D *to );  ///< Can we build any path at all between the locations	(terrain & buildings check - fast)
	Bool clientSafeQuickDoesPathExistForUI( const LocomotorSet& locomotorSet, const Coord3D *from, const Coord3D *to );  ///< Can we build any path at all between the locations	(terrain only - fast)
	Bool slowDoesPathExist( Object *obj, const Coord3D *from,
		const Coord3D *to, ObjectID ignoreObject=INVALID_ID );  ///< Can we build any path at all between the locations	(terrain, buildings & units check - slower)

#if RTS_ZEROHOUR
// The human-order path lane is Zero Hour only: the base game has no replay corpus or per-frame CRC here to prove it against,
// so RTS_GENERALS keeps the retail path queue exactly.
	Bool queueForPath(ObjectID id, Bool allowPromotion = TRUE);	 ///< The object wants to request a pathfind, so put it on the list to process. allowPromotion FALSE: load repair, never moves a queued request between lanes
#else
	Bool queueForPath(ObjectID id);	 ///< The object wants to request a pathfind, so put it on the list to process.
#endif
	void gxXferQueue( Xfer *xfer );	///< GeneralsX: saves/loads the queue (CHUNK_GXPathfindQueue, AIPathfind.cpp)
#if RTS_ZEROHOUR
	void gxXferHumanQueue( Xfer *xfer );	///< GeneralsX: the human-order lane, version 2 of the same block
	void gxXferAiCursor( Xfer *xfer );	///< GeneralsX: the AI lane's round-robin cursor, version 3 of the same block
#endif
	void processPathfindQueue(); ///< Process some or all of the queued pathfinds.
	void forceMapRecalculation();	///< Force pathfind map recomputation. If region is given, only that area is recomputed
	/// GeneralsX @feature ZeroHourEarth 13/11/2026 World Exploration moved the ground and every object by a chunk:
	/// forget what each cell was (obstacles and unit positions included), classify the terrain again and put every
	/// object's footprint back where the object is now.
	void rebuildAfterWorldShift();
	/// GeneralsX @perf ZeroHourEarth 4/12/2026 Only the set of bridges changed (GXWorldStream::rebuildBridges): the ground's
	/// links to the old layers go, the new layers get their cells and are classified, the zones are worked out again -
	/// no cell reset, no footprint (those are what made the whole rebuild 30-45 ms in a city).
	void gxRebuildBridgeLayers();
	void gxAllocateLayers();	///< bridges added since the map was made (streamSetBridges) get their layer's cells
	/// The terrain classes of the cells (water / cliff / pinched) are cached; a shift moves the cache with the ground
	/// (new cell i = old cell i + dx) and only the cells that came in, plus a margin, are classified again.
	void shiftTerrainCache( Int dxCells, Int dyCells );
	void invalidateTerrainCache( const IRegion2D *cells );	///< nullptr: all of it (a new map, a late chunk anywhere)
	/// GeneralsX @feature ZeroHourEarth 4/12/2026 THE FRONTLINE's battlefield inside the real world drawn round it: every
	/// ground cell outside `area` (world units) is impassable (as the map's own edge: the aircraft only); nullptr: none
	static void gxSetPlayArea( const Region2D *area );
	/// GeneralsX @feature ZeroHourEarth 20/11/2026 One streamed chunk was written into the ground in place (no shift):
	/// its cells (and a margin) are classified again into the terrain cache and patched into the map where they hold
	/// terrain only - a structure's, a bridge's or a wall's cells are theirs and are left alone - and the zones are
	/// mended around them (a full zone pass follows within ZONE_UPDATE_FREQUENCY, as after a building is placed).
	/// FALSE: there is no cache yet (before the first rebuildAfterWorldShift) - the caller rebuilds it all.
	Bool gxUpdateTerrainRegion( const IRegion2D &cells );
	void releaseBridgeLayer( PathfindLayerEnum layer );			///< the bridge on it was deleted: the layer is free again

	/** Returns an aircraft path to the goal.  */
	Path *getAircraftPath( const Object *obj, const Coord3D *to);
	Path *findGroundPath( const Coord3D *from, const Coord3D *to, Int pathRadius,
		Bool crusher);	///< Find a short, valid path of the desired width on the ground.

	void addObjectToPathfindMap( class Object *obj );				///< Classify the given object's cells in the map
	void removeObjectFromPathfindMap( class Object *obj );	///< De-classify the given object's cells in the map

	void removeUnitFromPathfindMap( Object *obj );	///< De-classify the given mobile unit's cells in the map
	void updateGoal( Object *obj, const Coord3D *newGoalPos, PathfindLayerEnum layer);		///< Update the given mobile unit's cells in the map
	void updateAircraftGoal( Object *obj, const Coord3D *newGoalPos);		///< Update the given aircraft unit's cells in the map
	void removeGoal( Object *obj);		///< Removes the given mobile unit's goal cells in the map
	void updatePos( Object *obj, const Coord3D *newPos);		///< Update the given mobile unit's cells in the map
	void removePos( Object *obj);		///< Removes the unit's position cells from the map

	Bool moveAllies(Object *obj, Path *path);

	// NOTE - The object MUST NOT MOVE between the call to createAWall... and removeWall...
	// or BAD THINGS will happen.  jba.
	void createAWallFromMyFootprint( Object *obj ) {internal_classifyObjectFootprint(obj, true);}  // Temporarily treat this object as an obstacle.
	void removeWallFromMyFootprint( Object *obj ){internal_classifyObjectFootprint(obj, false);}   // Undo createAWallFromMyFootprint.

	Path *getMoveAwayFromPath(Object *obj, Object *otherObj, Path *pathToAvoid, Object *otherObj2, Path *pathToAvoid2);

	void changeBridgeState( PathfindLayerEnum layer, Bool repaired );

	Bool findBrokenBridge(const LocomotorSet &locomotorSet, const Coord3D *from, const Coord3D *to, ObjectID *bridgeID);

	void newMap();

	PathfindCell *getCell( PathfindLayerEnum layer, Int x, Int y );							///< Return the cell at grid coords (x,y)
	PathfindCell *getCell( PathfindLayerEnum layer, const Coord3D *pos );				///< Given a position, return associated grid cell
	PathfindCell *getClippedCell( PathfindLayerEnum layer, const Coord3D *pos );				///< Given a position, return associated grid cell
	void clip(Coord3D *from, Coord3D *to);
	Bool worldToCell( const Coord3D *pos, ICoord2D *cell );	///< Given a world position, return grid cell coordinate

	const ICoord2D *getExtent() const {return &m_extent.hi;}

	void setIgnoreObstacleID( ObjectID objID );					///< if non-zero, the pathfinder will ignore the given obstacle

	Bool validMovementPosition( Bool isCrusher, LocomotorSurfaceTypeMask acceptableSurfaces, PathfindCell *toCell, PathfindCell *fromCell = nullptr );		///< Return true if given position is a valid movement location
	Bool validMovementPosition( Bool isCrusher, PathfindLayerEnum layer, const LocomotorSet& locomotorSet, Int x, Int y );					///< Return true if given position is a valid movement location
	Bool validMovementPosition( Bool isCrusher, PathfindLayerEnum layer, const LocomotorSet& locomotorSet, const Coord3D *pos );		///< Return true if given position is a valid movement location
	Bool validMovementTerrain( PathfindLayerEnum layer, const Locomotor* locomotor, const Coord3D *pos );		///< Return true if given position is a valid movement location

	Locomotor* chooseBestLocomotorForPosition(PathfindLayerEnum layer,  LocomotorSet* locomotorSet, const Coord3D* pos );

	Bool isViewBlockedByObstacle(const Object* obj, const Object* objOther);	///< Return true if the straight line between the given points contains any obstacle, and thus blocks vision

	Bool isAttackViewBlockedByObstacle(const Object* obj, const Coord3D& attackerPos,  const Object* victim, const Coord3D& victimPos);	///< Return true if the straight line between the given points contains any obstacle, and thus blocks vision

	Bool isLinePassable( const Object *obj, LocomotorSurfaceTypeMask acceptableSurfaces,
		PathfindLayerEnum layer, const Coord3D& startWorld, const Coord3D& endWorld,
		Bool blocked, Bool allowPinched );	///< Return true if the straight line between the given points is passable
#if RTS_ZEROHOUR
	/// GeneralsX: isLinePassable(obj, surfaces, layer, start, end, FALSE, TRUE), reusing memo's answer when it is still exact
	Bool isLinePassableMemo( const Object *obj, LocomotorSurfaceTypeMask acceptableSurfaces,
		PathfindLayerEnum layer, const Coord3D& startWorld, const Coord3D& endWorld, GXLineMemo &memo );
#endif

	void moveAlliesAwayFromDestination( Object *obj,const Coord3D& destination);

	Bool isGroundPathPassable( Bool isCrusher, const Coord3D& startWorld, PathfindLayerEnum startLayer,
		const Coord3D& endWorld, Int pathDiameter);	///< Return true if the straight line between the given points is passable

	// for debugging
	const Coord3D *getDebugPathPosition();
	void setDebugPathPosition( const Coord3D *pos );
	Path *getDebugPath();
	void setDebugPath( Path *debugpath );

#if RETAIL_COMPATIBLE_PATHFINDING
	void forceCleanCells();
#endif
	void cleanOpenAndClosedLists();

	// Adjusts the destination to a spot near dest that is not occupied by other units.
	Bool adjustDestination(Object *obj, const LocomotorSet& locomotorSet,
		Coord3D *dest, const Coord3D *groupDest=nullptr);

	// Adjusts the destination to a spot near dest for landing that is not occupied by other units.
	Bool adjustToLandingDestination(Object *obj, Coord3D *dest);

	// Adjusts the destination to a spot that can attack target that is not occupied by other units.
	Bool adjustTargetDestination(const Object *obj, const Object *target, const Coord3D *targetPos,
		const Weapon *weapon, Coord3D *dest);

	// Adjusts destination to a spot near dest that is possible to path to.
	Bool adjustToPossibleDestination(Object *obj, const LocomotorSet& locomotorSet, Coord3D *dest);

	void snapPosition(Object *obj, Coord3D *pos); // Snaps the current position to it's grid location.
	void snapClosestGoalPosition(Object *obj, Coord3D *pos); // Snaps the current position to a good goal position.
	Bool goalPosition(Object *obj, Coord3D *pos); // Returns the goal position on the grid.

	PathfindLayerEnum addBridge(Bridge *theBridge); // Adds a bridge layer, and returns the layer id.

	void addWallPiece(Object *wallPiece); // Adds a wall piece.
	void removeWallPiece(Object *wallPiece);  // Removes a wall piece.
	Real getWallHeight() {return m_wallHeight;}
	Bool isPointOnWall(const Coord3D *pos);

	void updateLayer(Object *obj, PathfindLayerEnum layer); ///< Updates object's layer.

	static void classifyMapCell( Int x, Int y, PathfindCell *cell);					///< Classify the given map cell
	Int clearCellForDiameter( Bool crusher, Int cellX, Int cellY, PathfindLayerEnum layer, Int pathDiameter );		///< Return true if given position is a valid movement location

protected:
	Int clearCellForDiameterUncached( Bool crusher, Int cellX, Int cellY, PathfindLayerEnum layer, Int pathDiameter );	///< clearCellForDiameter without its memo
	virtual Path *internalFindPath( Object *obj, const LocomotorSet& locomotorSet, const Coord3D *from, const Coord3D *to);	///< Find a short, valid path between given locations
	Path *internalFindPathBody( Object *obj, const LocomotorSet& locomotorSet, const Coord3D *from, const Coord3D *to);	///< GeneralsX PF27: the search; internalFindPath adds the GX_PF27_TRACE hash
	Path *findHierarchicalPath( Bool isHuman, const LocomotorSet& locomotorSet, const Coord3D *from, const Coord3D *to, Bool crusher);
	Path *findClosestHierarchicalPath( Bool isHuman, const LocomotorSet& locomotorSet, const Coord3D *from, const Coord3D *to, Bool crusher);
	Path *internal_findHierarchicalPath( Bool isHuman, const LocomotorSurfaceTypeMask locomotorSurface, const Coord3D *from, const Coord3D *to, Bool crusher, Bool closestOK);
	void processHierarchicalCell( const ICoord2D &scanCell, const ICoord2D &deltaPathfindCell,
																PathfindCell *parentCell,
																PathfindCell *goalCell, zoneStorageType parentZone,
																zoneStorageType *examinedZones, Int &numExZones,
																Bool crusher, Int &cellCount);
	Bool checkForAdjust(Object *, const LocomotorSet& locomotorSet, Bool isHuman, Int cellX, Int cellY,
		PathfindLayerEnum layer, Int iRadius, Bool center,Coord3D *dest, const Coord3D *groupDest,
		Bool *passedDestination = nullptr) ;	///< GeneralsX (H03): set TRUE when the cell passed checkDestination
	Bool checkForLanding(Int cellX, Int cellY,
		PathfindLayerEnum layer, Int iRadius, Bool center,Coord3D *dest) ;
	Bool checkForTarget(const Object *obj, 	Int cellX, Int cellY, const Weapon *weapon,
																const Object *victim, const Coord3D *victimPos,
																Int iRadius, Bool center,Coord3D *dest) ;
	Bool checkForPossible(Bool isCrusher, Int fromZone,  Bool center, const LocomotorSet& locomotorSet,
		Int cellX, Int cellY, PathfindLayerEnum layer, Coord3D *dest, Bool startingInObstacle) ;
	void getRadiusAndCenter(const Object *obj, Int &iRadius, Bool &center);
	void adjustCoordToCell(Int cellX, Int cellY, Bool centerInCell, Coord3D &pos, PathfindLayerEnum layer);
	Bool checkDestination(const Object *obj, Int cellX, Int cellY, PathfindLayerEnum layer, Int iRadius, Bool centerInCell);
	Bool checkForMovement(const Object *obj, TCheckMovementInfo &info);
	// GeneralsX: checkForMovement's body over an explicit cell
	// rectangle [x0,x1) x [y0,y1), same i-outer/j-inner order. checkForMovement passes its own
	// footprint block; linePassableCallback passes only the strip a one-cell step adds.
	// wantAllyMoving=false leaves info.allyMoving false and skips the lookups that only feed it.
	Bool checkForMovementInRect(const Object *obj, TCheckMovementInfo &info, Int x0, Int x1, Int y0, Int y1, Bool wantAllyMoving = true);
	// GeneralsX: checkForMovement, but remembering the answer for
	// the duration of one A* search. Only the two call sites inside the search loops may use it -
	// see the memo block in AIPathfind.cpp for why that restriction is the whole safety argument.
	Bool checkForMovementInSearch(const Object *obj, TCheckMovementInfo &info);
	Bool segmentIntersectsTallBuilding(const PathNode *curNode, PathNode *nextNode,
		ObjectID ignoreBuilding, Coord3D *insertPos1, Coord3D *insertPos2, Coord3D *insertPos3);	///< Return true if the straight line between the given points intersects a tall building.
	Bool circleClipsTallBuilding(const Coord3D *from, const Coord3D *to, Real radius, ObjectID ignoreBuilding, Coord3D *adjustTo);	///< Return true if the circle at the end of the line between the given points intersects a tall building.

	enum {NO_ATTACK=0};
	Int examineNeighboringCells(PathfindCell *parentCell, PathfindCell *goalCell,
										const LocomotorSet& locomotorSet, Bool isHumanPlayer,
										Bool centerInCell, Int radius, const ICoord2D &startCellNdx,
										const Object *obj, Int attackDistance);

	Int checkPathCost(Object *obj, const LocomotorSet& locomotorSet, const Coord3D *from,
		const Coord3D *to);

	void tightenPath(Object *obj, const LocomotorSet& locomotorSet, Coord3D *from,
		const Coord3D *to);

	/**
		return 0 to continue iterating the line, nonzero to terminate the iteration.
		the nonzero result will be returned as the result of iterateCellsAlongLine().
		iterateCellsAlongLine will return zero if it completes.
	*/
	typedef Int (*CellAlongLineProc)(Pathfinder* pathfinder, PathfindCell* from, PathfindCell* to, Int to_x, Int to_y, void* userData);
	Int iterateCellsAlongLine(const Coord3D& startWorld, const Coord3D& endWorld,
		PathfindLayerEnum layer, CellAlongLineProc proc, void* userData);

	Int iterateCellsAlongLine(const ICoord2D &start, const ICoord2D &end,
		PathfindLayerEnum layer, CellAlongLineProc proc, void* userData);

	static Int linePassableCallback(Pathfinder* pathfinder, PathfindCell* from, PathfindCell* to, Int to_x, Int to_y, void* userData);
	static Int groundPathPassableCallback(Pathfinder* pathfinder, PathfindCell* from, PathfindCell* to, Int to_x, Int to_y, void* userData);
	static Int lineBlockedByObstacleCallback(Pathfinder* pathfinder, PathfindCell* from, PathfindCell* to, Int to_x, Int to_y, void* userData);
	static Int tightenPathCallback(Pathfinder* pathfinder, PathfindCell* from, PathfindCell* to, Int to_x, Int to_y, void* userData);
	static Int attackBlockedByObstacleCallback(Pathfinder* pathfinder, PathfindCell* from, PathfindCell* to, Int to_x, Int to_y, void* userData);
 	static Int examineCellsCallback(Pathfinder* pathfinder, PathfindCell* from, PathfindCell* to, Int to_x, Int to_y, void* userData);
 	static Int groundCellsCallback(Pathfinder* pathfinder, PathfindCell* from, PathfindCell* to, Int to_x, Int to_y, void* userData);
 	static Int moveAlliesDestinationCallback(Pathfinder* pathfinder, PathfindCell* from, PathfindCell* to, Int to_x, Int to_y, void* userData);

	static Int segmentIntersectsBuildingCallback(Pathfinder* pathfinder, PathfindCell* from, PathfindCell* to, Int to_x, Int to_y, void* userData);

	void classifyMap();					///< Classify all cells in grid as obstacles, etc
	void classifyObjectFootprint( Object *obj, Bool insert );	/** Classify the cells under the given object
																																If 'insert' is true, object is being added
																																If 'insert' is false, object is being removed */
	void internal_classifyObjectFootprint( Object *obj, Bool insert );	/** Classify the cells under the given object
																																If 'insert' is true, object is being added
																																If 'insert' is false, object is being removed */
	void classifyFence( Object *obj, Bool insert );	/** Classify the cells under the given fence object. */
	void classifyUnitFootprint( Object *obj, Bool insert, Bool remove, Bool update );	/** Classify the cells under the given object If 'insert' is true, object is being added */
	/// Convert world coordinate to array index
	void worldToGrid( const Coord3D *pos, ICoord2D *cellIndex );

	Bool evaluateCell(PathfindCell* newCell, PathfindCell *parentCell,
									const LocomotorSet& locomotorSet,
									 Bool centerInCell, Int radius,
									 const Object *obj, Int attackDistance);

	Path *buildActualPath( const Object *obj, LocomotorSurfaceTypeMask acceptableSurfaces,
		const Coord3D *fromPos, PathfindCell *goalCell, Bool center, Bool blocked );	///< Work backwards from goal cell to construct final path
	Path *buildGroundPath( Bool isCrusher,const Coord3D *fromPos, PathfindCell *goalCell,
		Bool center, Int pathDiameter );	///< Work backwards from goal cell to construct final path
	Path *buildHierarchicalPath( const Coord3D *fromPos, PathfindCell *goalCell);	///< Work backwards from goal cell to construct final path

	void  prependCells( Path *path, const Coord3D *fromPos,
																	PathfindCell *goalCell, Bool center ); ///< Add pathfind cells to a path.

	void debugShowSearch( Bool pathFound );				///< Show all cells touched in the last search
	static LocomotorSurfaceTypeMask validLocomotorSurfacesForCellType(PathfindCell::CellType t);

	void checkChangeLayers(PathfindCell *parentCell);

	bool checkCellOutsideExtents(ICoord2D& cell);

	// GeneralsX: Upstream PR #3332 (moveAllies use-after-free).
	void moveAlliesAroundCell(Object *obj, const ICoord2D &curCell, PathfindLayerEnum layer, Int radius, Int numCellsAbove, ObjectID ignoreId, Bool blockedByAlly);	///< Order the idle allies around one path cell out of the way

#if defined(RTS_DEBUG)
	void doDebugIcons() ;
#endif

private:
	/// This uses WAY too much memory.  Should at least be array of pointers to cells w/ many fewer cells
	PathfindCell *m_blockOfMapCells;		///< Pathfinding map - contains iconic representation of the map
	PathfindCell **m_map;		///< Pathfinding map indexes - contains matrix indexing into the map.
	IRegion2D m_extent;														///< Grid extent limits
	IRegion2D m_logicalExtent;										///< Logical grid extent limits

	PathfindCellList m_openList;									///< Cells ready to be explored
	PathfindCellList m_closedList;								///< Cells already explored

	Bool m_isMapReady;														///< True if all cells of map have been classified
	// GeneralsX @feature ZeroHourEarth: rebuildAfterWorldShift's terrain cache (see shiftTerrainCache)
	std::vector<UnsignedByte> m_gxTerrain;				///< per cell: CellType (low 3 bits) | 8 = pinched; x-major like m_map
	Int m_gxTerrainW = 0, m_gxTerrainH = 0;
	std::vector<IRegion2D> m_gxTerrainDirty;			///< cells to classify again; a region of lo > hi = everything
	void gxClassifyTerrainRegion( const IRegion2D &cells );
	Bool m_gxDeferZones = false;									///< rebuildAfterWorldShift: footprints skip the per-object zone mend (one full pass follows)
	// GeneralsX @perf ZeroHourEarth 4/12/2026: the shift's rebuild carries each cell's obstacles over to where the ground
	// moved and puts back only the footprints near what changed (the strip that came in, new terrain, a building that
	// went, came or moved) - see rebuildAfterWorldShift. Every footprint is remembered where it was put, in cells and
	// world units counted from where the window was at the start (m_gxShiftX/Y: the cells the window moved since).
	struct GXFoot { double x, y; Real angle; IRegion2D cells; UnsignedByte kind; Bool rubble; UnsignedInt seen; };
	std::unordered_map<ObjectID, GXFoot> m_gxFoot;
	Int m_gxShiftX = 0, m_gxShiftY = 0;						///< cells the window moved since the map started
	Int m_gxPendX = 0, m_gxPendY = 0;							///< cells it moved since the last rebuild (the map's cells have not)
	Bool m_gxPendBroken = false;									///< something the carried-over cells cannot follow: the next rebuild is whole
	std::vector<IRegion2D> m_gxFreshOld;					///< cells written since a shift, before the rebuild: in the old cells' places
	std::vector<IRegion2D> m_gxFreshNew;					///< cells to do again, in the new places
	IRegion2D m_gxLastFoot;												///< the cells the last internal_classifyObjectFootprint / classifyFence touched
	UnsignedInt m_gxFootEpoch = 0;
	std::vector<UnsignedByte> m_gxSnapBits;				///< the rebuild's carried-over cells (gxObstacleBits; 0xFF: none)
	std::vector<ObjectID> m_gxSnapId;
	std::vector<UnsignedByte> m_gxFresh;					///< per cell: 1 = done again, not carried over
	UnsignedByte gxFootprintKind( Object *obj );					///< 0 none, 1 fence, 2 footprint: what classifyObjectFootprint(obj, true) does
	void gxNoteFootprint( Object *obj, Bool insert, Bool fence );
	void gxResetCells( Bool restore );
	Bool gxRebuildIncremental( std::vector<IRegion2D> &fresh, Int &footprints, Int &objects, double *partMs );
	void gxClassifyAllLayers();
	Bool m_isTunneling;														///< True if path started in an obstacle

	Int m_frameToShowObstacles;										///< Time to redraw obstacles.  For debug output.

	Coord3D debugPathPos;													///< Used for visual debugging
	Path *debugPath;															///< Used for visual debugging

	ObjectID m_ignoreObstacleID;									///< Ignore the given obstacle

	PathfindZoneManager m_zoneManager;						///< Handles the pathfind zones.

	PathfindLayer m_layers[LAYER_LAST+1];

	ObjectID			m_wallPieces[MAX_WALL_PIECES];
	Int						m_numWallPieces;
	Real					m_wallHeight;

	Int						m_moveAlliesDepth;
	// GeneralsX: Upstream PR #3332: per-depth scratch copy of the path cells for the fixed walk.
	struct MoveAlliesCell
	{
		ICoord2D cell;
		PathfindLayerEnum layer;
	};
	enum { MOVE_ALLIES_MAX_DEPTH = 3 };
	std::vector<MoveAlliesCell> m_moveAlliesCells[MOVE_ALLIES_MAX_DEPTH];	///< one per recursion depth, moveAllies nests


	// Pathfind queue
	ObjectID			m_queuedPathfindRequests[PATHFIND_QUEUE_LEN];
	Int						m_queuePRHead;
	Int						m_queuePRTail;
#if RTS_ZEROHOUR
	// GeneralsX: HUMAN-ORDER LANE: requests of units whose last command came from a player (see queueForPath).
	ObjectID			m_gxHumanRequests[PATHFIND_QUEUE_LEN];
	Int						m_gxHumanHead;
	Int						m_gxHumanTail;
	Bool					m_gxAiStarved;	///< the AI lane got nothing last pass while it had requests: serve it first this pass
	Int						m_gxAiCursor;	///< AI lane round robin: the first player index the next pass's plan starts at
	Int						m_gxAiPlan[PATHFIND_QUEUE_LEN];	///< this pass's AI-lane serve order as sort keys (one pass only, not saved)
	Int						m_gxAiPlanLen;
	Int						m_gxAiPlanNext;
	Bool gxServeOne( ObjectID *ring, Int &head, Int tail, Int &pathsFound );	///< pops one request off a ring and serves it
	void gxPlanAiLane();	///< orders the AI lane's requests for this pass: players in turn from the cursor
	Bool gxServeRoundRobin( Int &pathsFound );	///< serves the next planned AI-lane request; false when the plan is used up
	void gxCompactAiLane();	///< end of a pass: closes the served slots, drops gone requests, keeps the order
#endif
	Int						m_cumulativeCellsAllocated;

	// GeneralsX: PF27, the new A* kernel (AI/PF27Kernel.inl). Path-identical by
	// design; GX_PF27=legacy|new|check picks it per map. Neither is part of the simulation state.
	friend class PF27Kernel;
	PF27Kernel		*m_pf27;
	Int						m_pf27Mode;

#if RTS_ZEROHOUR && RETAIL_COMPATIBLE_CRC
public:
	Bool					m_classifyFenceZeroInit;
#endif
};


inline void Pathfinder::setIgnoreObstacleID( ObjectID objID )
{
	m_ignoreObstacleID = objID;
}

inline void Pathfinder::worldToGrid( const Coord3D *pos, ICoord2D *cellIndex )
{
	cellIndex->x = REAL_TO_INT(pos->x/PATHFIND_CELL_SIZE);
	cellIndex->y = REAL_TO_INT(pos->y/PATHFIND_CELL_SIZE);
}

inline Bool Pathfinder::validMovementPosition( Bool isCrusher, PathfindLayerEnum layer, const LocomotorSet& locomotorSet, Int x, Int y )
{
	return validMovementPosition( isCrusher, locomotorSet.getValidSurfaces(), getCell( layer, x, y ) );
}

inline Bool Pathfinder::validMovementPosition( Bool isCrusher, PathfindLayerEnum layer, const LocomotorSet& locomotorSet, const Coord3D *pos )
{

	Int x = REAL_TO_INT(pos->x/PATHFIND_CELL_SIZE);
	Int y = REAL_TO_INT(pos->y/PATHFIND_CELL_SIZE);

	return validMovementPosition( isCrusher, layer, locomotorSet, x, y );
}

inline const Coord3D *Pathfinder::getDebugPathPosition()
{
	return &debugPathPos;
}

inline void Pathfinder::setDebugPathPosition( const Coord3D *pos )
{
	debugPathPos = *pos;
}

inline Path *Pathfinder::getDebugPath()
{
	return debugPath;
}

inline void Pathfinder::addObjectToPathfindMap( class Object *obj )
{
	classifyObjectFootprint( obj, true );
}

inline void Pathfinder::removeObjectFromPathfindMap( class Object *obj )
{
	classifyObjectFootprint( obj, false );
}

inline PathfindCell *Pathfinder::getCell( PathfindLayerEnum layer, Int x, Int y )
{
	if (x >= m_extent.lo.x && x <= m_extent.hi.x &&
		y >= m_extent.lo.y && y <= m_extent.hi.y)
	{
		PathfindCell *cell = nullptr;
		if (layer > LAYER_GROUND && layer <= LAYER_LAST)
		{
			cell = m_layers[layer].getCell(x, y);
			if (cell)
				return cell;
		}
		return &m_map[x][y];
	}
	else
	{
		return nullptr;
	}
}

inline PathfindCell *Pathfinder::getCell( PathfindLayerEnum layer, const Coord3D *pos )
{
	ICoord2D cell;
	Bool overflow = worldToCell( pos, &cell );
	if (overflow) return nullptr;
	return getCell( layer, cell.x, cell.y );
}

inline PathfindCell *Pathfinder::getClippedCell( PathfindLayerEnum layer, const Coord3D *pos)
{
	ICoord2D cell;
	worldToCell( pos, &cell );
	return getCell( layer, cell.x, cell.y );
}

inline Bool Pathfinder::worldToCell( const Coord3D *pos, ICoord2D *cell )
{
	cell->x = REAL_TO_INT_FLOOR(pos->x/PATHFIND_CELL_SIZE);
	cell->y = REAL_TO_INT_FLOOR(pos->y/PATHFIND_CELL_SIZE);
	Bool overflow = false;
	if (cell->x < m_extent.lo.x) {overflow = true; cell->x = m_extent.lo.x;}
	if (cell->y < m_extent.lo.y) {overflow = true; cell->y = m_extent.lo.y;}
	if (cell->x > m_extent.hi.x) {overflow = true; cell->x = m_extent.hi.x;}
	if (cell->y > m_extent.hi.y) {overflow = true; cell->y = m_extent.hi.y;}
	return overflow;
}

