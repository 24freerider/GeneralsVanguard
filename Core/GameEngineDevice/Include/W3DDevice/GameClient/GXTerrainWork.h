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

// GeneralsX @feature ZeroHourEarth 5/12/2026 THE EARTHWORKS (the owner: "digging and levelling the ground with the dozer,
// so that on a hill I can make a flat place for buildings"): with a dozer (USA, China) or a GLA worker selected, a strip
// "TERRAIN" above the command bar (its own: the build buttons stay where they are) offers LEVEL (a rectangle dragged on
// the ground: flat at the height where the drag began, its edges eased into the land round it) and RAMP (dragged from A
// to B: an even slope between their heights). The selected diggers go there and the ground changes where they work - a
// dozer quickly, a worker at 40 % of it (more of them: faster). Shift queues a job after the current one. Not on water,
// not under buildings. The ground's cells are 2.5 m: the edges are that coarse.
//
// 12/12/2026 (the owner: "it freezes when the terrain is steep - make it build the platform, the ramp faster"): a digger
// cuts and fills in benches it can drive on (no step over kBench between two cells, so no cliff of its own making shuts
// it in), goes only where the pathfinder says it can, and works from where it stands when it can get no nearer - a job
// is always finished.
// BARBED WIRE (12/12/2026, the owner): the WALL tool lays it along the wall as it is built - at height 0 on the ground (a
// fence: what crushes fences flattens it), on a raised wall an obstacle to everyone. worldserver/structures.ini.

#pragma once

#include "Lib/BaseType.h"
#include "Common/GameType.h"

#include <chrono>
#include <deque>
#include <map>
#include <string>
#include <utility>
#include <vector>

class DisplayString;
class GameMessage;
class Object;
class ThingTemplate;

/** What the earthworks need from the streaming window (GXWorldStream). Cells are ABSOLUTE: cell (i, j) is at absolute
(i, j) * MAP_XY_FACTOR; in the window it is cell (i - originI, j - originJ), at that times MAP_XY_FACTOR in its units. */
class GXTerrainHost
{
public:
	virtual ~GXTerrainHost() {}
	virtual void terrainOrigin(Int *i, Int *j) const = 0;
	/// the heights of [i0, i0 + w) x [j0, j0 + h); FALSE: not all of it is streamed in now
	virtual Bool terrainRead(Int i0, Int j0, Int w, Int h, Real *out) const = 0;
	/// written into the chunks (they keep it while they stay), the map, the drawn ground; `paths`: the pathfinder's
	/// cells there re-classified now
	virtual Bool terrainWrite(Int i0, Int j0, Int w, Int h, const Real *z, Bool paths) = 0;
	/// the worked cells (mask != 0) bare dirt; `roads`: the roads laid again (a job's end - not the blade's every pass);
	/// `cut`: the roads over them taken up (not under a road's own bed)
	virtual void terrainFinish(Int i0, Int j0, Int w, Int h, const unsigned char *mask, Bool roads, Bool cut) = 0;
	/// (12/12/2026) the cells (mask != 0) bare dirt, its edge straight: a road's strip under it, once it is laid
	virtual void terrainPaint(Int i0, Int j0, Int w, Int h, const unsigned char *mask) = 0;
	/// a tree pushed over at window units (x, y): it is not drawn again when its chunk is streamed in again
	virtual void terrainTreeFelled(Real x, Real y) = 0;
	/// (12/12/2026) THE PLAYER'S ROADS: piece `id` laid or changed - its centre line (absolute units, x y pairs) and its
	/// surface (1 gravel, 2 asphalt); xy empty: taken up. `fresh`: just built - the earthworks' marks under it go (an older
	/// pad does not cut it). This game's only: never the server's, never saved.
	virtual void terrainRoadSet(Int id, const std::vector<Real> &xy, Int surface, Bool fresh) = 0;
	/// a surface's drawn width (units: its Roads.ini road's)
	virtual Real terrainRoadWidth(Int surface) const = 0;
	/// the world's nearest road within `radius` of window (x, y): (x, y) moved onto its centre line
	virtual Bool terrainRoadSnap(Real *x, Real *y, Real radius) const = 0;
};

class GXTerrainWork
{
public:
	~GXTerrainWork();
	void start(GXTerrainHost *host, Bool enabled);
	void end();
	void update();									///< every logic frame (its work four times a second)
	void drawHud();									///< the strip, the preview, the jobs' outlines
	static Bool input(const GameMessage *msg);		///< gxWorldTerrainInput (GameClient.cpp)
	/// the barbed wire (EARTH_Wire, EARTH_WireWall): not a building to what counts or refuses buildings
	static Bool isWireName(const char *tmpl);
	static Bool isWire(const Object *obj);
	static void settleWire(Object *obj);			///< onto the ground, along its slope

private:
	enum Tool { TOOL_NONE, TOOL_LEVEL, TOOL_RAMP, TOOL_DIG, TOOL_WALL, TOOL_ROAD, TOOL_COUNT };
	/// a box of a job's cells (its own indices), both ends in it
	struct CellBox
	{
		Int i0 = 0, j0 = 0, i1 = -1, j1 = -1;
		Bool empty() const { return i1 < i0; }
		void add(Int i, Int j)
		{
			if (empty()) { i0 = i1 = i; j0 = j1 = j; return; }
			i0 = i < i0 ? i : i0; i1 = i > i1 ? i : i1;
			j0 = j < j0 ? j : j0; j1 = j > j1 ? j : j1;
		}
		void add(const CellBox &o) { if (!o.empty()) { add(o.i0, o.j0); add(o.i1, o.j1); } }
	};
	struct Coil { Real x, y; Bool laid; UnsignedInt blocked; };	///< a coil of wire to lay: its middle, absolute units
	struct Job
	{
		Int id;
		Tool tool;
		Real param;									///< LEVEL: its height from the start's; DIG: its depth; WALL: its height (units)
		Int i0, j0, w, h;							///< its cells, absolute
		std::vector<Real> target;					///< what each cell becomes (NaN-free; the cells it leaves: their own)
		std::vector<unsigned char> mask;		///< 1: a cell it changes (at the end: bare dirt)
		Real total;									///< how much there was to move at its start
		Real left;									///< how much is left (last tick)
		Real ax, ay, bx, by;						///< the drag's ends, absolute units (its shape: drawShape)
		Int ticks = 0;
		CellBox dirty;									///< written since the pathfinder last heard of it
		Bool started;								///< its trees felled
		// a ROAD's piece (12/12/2026): its bed shaped as the others' cells are, then its surface laid along `line`
		Int piece = 0;								///< the piece it lays (or paves)
		Int road = 0, seq = 0;						///< its road, its place along it
		Int surface = 0;							///< 1 gravel, 2 asphalt
		Bool pave = FALSE;							///< asphalt over a gravel piece: no bed, the surface only
		Bool bedDone = FALSE;
		std::vector<Real> line;					///< its centre line, absolute units (x y pairs)
		Real length = 0.0f;						///< (units)
		Real laid = 0.0f;							///< how much of it is laid
		UnsignedInt cost = 0, paid = 0;			///< its price, paid when it is begun (given back if it is left)
		// a WALL's barbed wire (12/12/2026): its coils end to end along a-b, each paid as it is laid (bedDone: the earth stands)
		std::vector<Coil> coils;
		Real wireAngle = 0.0f;
		Bool waiting = FALSE;						///< for the money of the next one
	};
	/// a laid piece of the player's road (this game's only)
	struct RoadPiece { Int id, road, seq, surface; std::vector<Real> line; Real length; };
	/// a route's samples, a cell apart along it: absolute units, its length so far, the ground's height there, the bed's
	struct RouteSample { Real x, y, s, ground, z; };
	struct RoutePlan
	{
		std::vector<RouteSample> samples;
		Real length = 0.0f;
		UnsignedInt cost = 0;
		const char *why = nullptr;					///< why it cannot be built (none and not ok: the next point is to come)
		Bool ok = FALSE;
	};
	struct Digger
	{
		ObjectID id;
		std::deque<Int> jobs;						///< its jobs: the front one is worked, the rest queued (Shift)
		Coord3D waypoint;
		Bool hasWaypoint;
		UnsignedInt orderedFrame;
		// (12/12/2026) where it has stood since (absolute units) - no work in its reach and no way on: it works from there
		Real stillX = -1.0e9f, stillY = -1.0e9f;
		UnsignedInt stillSince = 0;
		UnsignedInt pickAt = 0;						///< its next look for a place to go to
		UnsignedInt coilAt = 0;						///< its next coil of wire
	};

	Bool selectedDiggers(std::vector<Object *> *out) const;
	Bool mouseGround(Int x, Int y, Coord3D *out) const;
	Bool makeJob(Tool tool, const Coord3D &a, const Coord3D &b, Job *job, const char **why) const;
	void commit(Bool queue);
	void testAid(UnsignedInt frame);
	// THE BLADE (5/12/2026, redone 6/12): a dozer played in V draws LEVEL, a trench or a wall as it drives (R, Q / E)
	void bladeUpdate(UnsignedInt frame);
	void bladeFlush(Bool roads);					///< the pathfinder, the dirt of what it worked
	void bladeSetTool(Tool tool, const Object *dozer);
	void bladeEnd();
	void bladeBegin(const Object *dozer);		///< the button goes down: the ground here is what its work is measured from
	Bool bladeAdvance(const Object *dozer, const Coord3D &p);	///< RAMP, ROAD: its height line goes on with it; FALSE: it backs up
	Real bladeGrade(const Object *dozer) const;		///< RAMP, ROAD: the slope wanted now (a share: up +, down -)
	Real trackZ(Real ax, Real ay, Real *behind) const;		///< the height line where it has been (absolute units)
	Bool bladePave(const Object *dozer, const Coord3D &p);	///< ROAD, asphalt: on a road of the player's - its gravel paved
	void drawBlade();
	void bladeLine(const Object *dozer, Coord3D *from, Coord3D *to, Real *reach) const;
	void tick(Real dt);
	Bool workJob(Job &job, Real dt, std::vector<Digger *> &crew);
	Real digAt(const Job &job, std::vector<Real> &cur, Int ci, Int cj, Real budget, CellBox *box) const;
	Bool nearestWork(const Job &job, const std::vector<Real> &cur, Int pi, Int pj, Int *bi, Int *bj) const;
	Bool pickSpot(const Job &job, const std::vector<Real> &cur, const std::vector<Digger *> &crew, const Digger &d, const Object *obj, Coord3D *to) const;
	Bool standFor(const Job &job, const Object *obj, Int bi, Int bj, Coord3D *to) const;
	Bool standBeside(const Job &job, const Object *obj, Real ax, Real ay, Coord3D *to) const;
	static Bool reachable(const Object *obj, const Coord3D &to);
	Bool writeBox(const Job &job, const std::vector<Real> &cur, const CellBox &box, Bool paths);
	void standing(const Job &job, const CellBox &box, std::vector<Object *> *out) const;	///< what stands there, before a write
	static void settle(const std::vector<Object *> &objs);		///< ... and on the ground again after it
	// THE BARBED WIRE (12/12/2026)
	void planWire(Job *job) const;
	Bool wireWork(Job &job, const std::vector<Real> &cur, std::vector<Digger *> &crew);	///< TRUE: every coil laid
	Bool coilReady(const Job &job, const std::vector<Real> &cur, const Coil &coil) const;
	Bool coilBlocked(Real ax, Real ay, Real angle) const;			///< a unit stands where it goes
	Bool lineClear(Real ax, Real ay, Real bx, Real by) const;		///< no building on the line a-b (absolute units)
	Object *findCoil(Real ax, Real ay, Real angle, Real along, Bool raised) const;
	Bool takeCoils(Real ax, Real ay, Real angle, Bool raised);		///< TRUE: some were there
	Bool wirePay();
	Bool layCoil(Real ax, Real ay, Real angle, Bool raised);
	void bladeWire(const Object *dozer, Bool cutting);
	void bladeCoil(Real x0, Real y0, Real x1, Real y1);
	Real paramLo(Tool tool, Bool wire) const;							///< the wheel's, Q / E's lowest
	void releaseJob(Int id);
	Job *findJob(Int id);
	void cellToWindow(Int i, Int j, Real *x, Real *y) const;
	void drawShape(Tool tool, Real ax, Real ay, Real bx, Real by, UnsignedInt color, Bool wire = FALSE, Bool flatWire = FALSE) const;
	void drawText(Int slot, const std::wstring &text, Int x, Int y, UnsignedInt color, Int align);	///< align 0 left, 1 centre, 2 right
	void drawStrip();
	void stripRect(Int *x, Int *y, Int *w, Int *h) const;
	Int stripButtonAt(Int x, Int y) const;
	void notice(const wchar_t *text);
	void assignCrew(const std::vector<Object *> &crew, const std::vector<Int> &ids, Bool queue);
	// THE ROADS (12/12/2026, the owner: "a roadcraft mode", "only my roads", built anew each game): ROAD in the strip - a
	// route clicked point by point, its bed shaped no steeper than 12 % and gravel laid along it a piece at a time; picked
	// again, ASPHALT - a gravel road of the player's clicked is paved. In V the blade's ROAD lays gravel where it drives.
	Real roadBedHalf() const;
	Bool planRoute(const std::vector<Coord3D> &pts, RoutePlan *plan) const;
	Bool makeRoadJob(const RoutePlan &plan, size_t s0, size_t s1, Real bedHalf, Job *job) const;
	Bool commitRoad(Bool queue);
	void commitPave(Int road, Bool queue);
	void roadClick(const Coord3D &ground, Bool queue);
	void roadFinishRoute(Bool queue);
	Bool snapRoad(Real *ax, Real *ay) const;		///< absolute units: onto a road within kRoadSnap
	Int pieceAt(Real ax, Real ay, Real radius) const;
	RoadPiece *findPiece(Int id);
	Bool roadPay(Job &job);
	Bool roadLay(Job &job, Real dt, std::vector<Digger *> &crew);
	void layPiece(const Job &job);
	void bladeRoadPoint(const Coord3D &p, Bool end);
	Bool gradeRoad(const std::vector<Real> &line, const Real *startZ, Bool endOnGround, Real *endZ);
	void paintRoadBand(const std::vector<Real> &line, Int surface);
	void drawRoadLine(const std::vector<Real> &xy, UnsignedInt color, Real width) const;
	void drawRoute();
	// THE STRUCTURES (11/12/2026, the owner: "a structure mode - the dozer makes the little towers, the bunkers, models fit
	// for a base"): a row over the strip, the civilian buildings of worldserver/structures.ini; one picked is put at the
	// cursor as the command bar's build buttons do (InGameUI::placeBuildAvailable), the dozer builds it
	void buildRect(Int *x, Int *y, Int *w, Int *h) const;
	void drawBuildRow();
	void placeStructure(Int k);
	void log(const char *format, ...);
	void costLog(const char *what, const std::chrono::steady_clock::time_point &t0, Int cells);

	GXTerrainHost *m_host = nullptr;
	Bool m_active = FALSE;
	std::vector<Job> m_jobs;
	std::vector<Digger> m_diggers;
	Int m_nextJob = 1;
	Bool m_testDone = FALSE;
	Int m_costLogs = 0;
	ObjectID m_bladeUnit = INVALID_ID;
	Tool m_bladeTool = TOOL_NONE;				///< UP (none), LEVEL, DIG, WALL
	Real m_bladeParam[TOOL_COUNT] = { 0.0f, 0.0f, 0.0f, 8.0f, 12.0f, 0.0f };	///< LEVEL: from the mark; RAMP, ROAD: the slope % (up +, down -); DIG: depth; WALL: height (units)
	Real m_bladeRef = 0.0f;					///< LEVEL's mark: the ground under the tracks when the button went down
	Bool m_keyR = FALSE, m_keyQ = FALSE, m_keyE = FALSE, m_keyZ = FALSE, m_keyX = FALSE, m_keyF = FALSE, m_keyG = FALSE;
	UnsignedInt m_keyNext = 0;					///< Q / E held: its next step
	/// (12/12/2026, the owner: "ascend, descend and flat") RAMP, ROAD: along the land, no steeper than kLandGrade - or at the
	/// slope set (Q / E up and down, F flat)
	Bool m_bladeLand[TOOL_COUNT] = { FALSE, FALSE, TRUE, FALSE, FALSE, TRUE };
	Int m_bladeSurface = 1;						///< ROAD (G): 1 gravel, 2 asphalt
	Bool m_bladeRun = FALSE;					///< the button is down: measured from where it went down
	Bool m_bladeCut = FALSE;					///< ... and it has cut since
	/// RAMP, ROAD: the height line it lays - where it has been (absolute x, y, height), its height and slope now. The slope
	/// turns little by little (kGradeTurn): no steps, up or down
	std::vector<Real> m_bladeTrack;
	Real m_bladeZ = 0.0f, m_bladeSlope = 0.0f;
	Real m_bladeDeep = 0.0f;					///< how deep it cuts or fills now (its sides reach farther)
	/// (6/12/2026, the owner: "a setter of the width") each tool's width, times its own (Z narrower, X wider)
	Real m_bladeWidth[TOOL_COUNT] = { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
	Real bladeWidth() const { return m_bladeWidth[m_bladeTool]; }
	Int m_bladeState = 0;						///< 0 idle, 1 cutting, 2 filling
	Coord3D m_bladeLast;
	UnsignedInt m_bladeFrame = 0, m_bladeFlushAt = 0;
	Bool m_bladeDug = FALSE;					///< worked since its last flush
	Int m_bladeI0 = 0, m_bladeJ0 = 0, m_bladeI1 = -1, m_bladeJ1 = -1;	///< what it worked since then, absolute cells
	std::map<std::pair<Int, Int>, Real> m_bladeOrig;	///< each cell it touched: its height before (its shape from that)
	std::vector<std::pair<Int, Int> > m_bladeCells;		///< (its cells for the dirt)
	std::vector<Real> m_bladeRoad;				///< the blade's ROAD: the piece being driven, absolute units (x y pairs)
	Real m_bladeRoadLen = 0.0f;
	Int m_bladeRoadId = 0, m_bladeRoadSeq = 0;
	Bool m_bladeWire = TRUE;							///< the blade's WALL lays wire along it (R: with it, without it)
	Bool m_bladeWiring = FALSE;						///< ... and is: from where the next coil begins, to where its line has come
	Real m_bladeWireX = 0.0f, m_bladeWireY = 0.0f, m_bladeWireEndX = 0.0f, m_bladeWireEndY = 0.0f;	///< (absolute units)
	Real m_bladeRoadZ = 0.0f;						///< the blade's road: the height its last graded piece ends at
	Bool m_bladeRoadGraded = FALSE;					///< ... and one is (the next goes on from it)
	// the player's roads: their pieces, laid (this game's only)
	std::vector<RoadPiece> m_pieces;
	Int m_nextPiece = 1, m_nextRoad = 1;
	std::vector<Coord3D> m_route;				///< the ROAD's clicked points, absolute units
	Int m_roadSurface = 1;						///< the ROAD tool's: 1 gravel (a new road), 2 asphalt (a gravel one paved)
	RoutePlan m_plan;							///< the route to the mouse (the preview)
	UnsignedInt m_roadWaitSaid = 0, m_awaySaid = 0;
	Real m_roadBedHalf = 24.0f;					///< the road's bed's flat half width (the wider road's, set at start)
	UnsignedInt m_lastTick = 0;
	// the strip and the mouse
	Bool m_stripShown = FALSE;
	static const Int kBuilds = 3;
	const ThingTemplate *m_wire[2] = {};			///< the wire on the ground, on a raised wall (none: the map.ini is older)
	Bool m_wallWire = TRUE;							///< the WALL tool lays wire along it (the button: with it, without it, off)
	const ThingTemplate *m_build[kBuilds] = {};	///< each one's template (none: the map's map.ini is older - not offered)
	Bool m_buildShown = FALSE;						///< the STRUCTURES row: a dozer or a worker selected, one of them there
	Tool m_tool = TOOL_NONE;
	Real m_param[TOOL_COUNT] = { 0.0f, 0.0f, 0.0f, 8.0f, 12.0f, 0.0f };	///< the wheel's (DIG 2 m, WALL 3 m)
	Bool m_dragging = FALSE;
	Coord3D m_dragA, m_dragB;
	Int m_mouseX = 0, m_mouseY = 0;
	Int m_hoverButton = -1;
	Bool m_eatRight = FALSE;					///< the right button's release after it put the tool away
	Bool m_previewOk = FALSE;
	const char *m_previewWhy = nullptr;
	UnsignedInt m_previewFrame = 0;
	std::vector<DisplayString *> m_text;	///< the strip's labels, the jobs' percents, the notice
	std::vector<std::wstring> m_textSet;	///< what each holds (set only when it changes)
	std::wstring m_notice;
	UnsignedInt m_noticeUntil = 0;
};
