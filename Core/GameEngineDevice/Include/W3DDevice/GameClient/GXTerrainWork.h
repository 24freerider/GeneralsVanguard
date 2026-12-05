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
	/// the worked cells (mask != 0) bare dirt; `roads`: the roads laid again (a job's end - not the blade's every pass)
	virtual void terrainFinish(Int i0, Int j0, Int w, Int h, const unsigned char *mask, Bool roads) = 0;
	/// a tree pushed over at window units (x, y): it is not drawn again when its chunk is streamed in again
	virtual void terrainTreeFelled(Real x, Real y) = 0;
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

private:
	enum Tool { TOOL_NONE, TOOL_LEVEL, TOOL_RAMP, TOOL_DIG, TOOL_WALL, TOOL_COUNT };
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
		Bool dirty = FALSE;							///< written since the pathfinder last heard of it
		Bool started;								///< its trees felled
	};
	struct Digger
	{
		ObjectID id;
		std::deque<Int> jobs;						///< its jobs: the front one is worked, the rest queued (Shift)
		Coord3D waypoint;
		Bool hasWaypoint;
		UnsignedInt orderedFrame;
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
	void drawBlade();
	void bladeLine(const Object *dozer, Coord3D *from, Coord3D *to, Real *reach) const;
	void tick(Real dt);
	Bool workJob(Job &job, Real dt, std::vector<Digger *> &crew);
	void releaseJob(Int id);
	Job *findJob(Int id);
	void cellToWindow(Int i, Int j, Real *x, Real *y) const;
	void drawShape(Tool tool, Real ax, Real ay, Real bx, Real by, UnsignedInt color) const;
	void drawText(Int slot, const std::wstring &text, Int x, Int y, UnsignedInt color, Int align);	///< align 0 left, 1 centre, 2 right
	void drawStrip();
	void stripRect(Int *x, Int *y, Int *w, Int *h) const;
	Int stripButtonAt(Int x, Int y) const;
	void notice(const wchar_t *text);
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
	Real m_bladeParam[TOOL_COUNT] = { 0.0f, 0.0f, 20.0f, 8.0f, 12.0f };	///< LEVEL: from the mark; RAMP: grade %; DIG: depth; WALL: height (units)
	Real m_bladeRef = 0.0f;					///< LEVEL's mark: the ground under the tracks when it was picked
	Bool m_keyR = FALSE, m_keyQ = FALSE, m_keyE = FALSE, m_keyZ = FALSE, m_keyX = FALSE;
	/// (6/12/2026, the owner: "a setter of the width") each tool's width, times its own (Z narrower, X wider)
	Real m_bladeWidth[TOOL_COUNT] = { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
	Real bladeWidth() const { return m_bladeWidth[m_bladeTool]; }
	Int m_bladeState = 0;						///< 0 idle, 1 cutting, 2 filling
	Coord3D m_bladeLast;
	UnsignedInt m_bladeFrame = 0, m_bladeFlushAt = 0;
	Bool m_bladeDug = FALSE;					///< worked since its last flush
	Int m_bladeI0 = 0, m_bladeJ0 = 0, m_bladeI1 = -1, m_bladeJ1 = -1;	///< what it worked since then, absolute cells
	std::map<std::pair<Int, Int>, Real> m_bladeOrig;	///< each cell it touched: its height before (its shape from that)
	std::vector<std::pair<Int, Int> > m_bladeCells;		///< (its cells for the dirt)
	UnsignedInt m_lastTick = 0;
	// the strip and the mouse
	Bool m_stripShown = FALSE;
	Tool m_tool = TOOL_NONE;
	Real m_param[TOOL_COUNT] = { 0.0f, 0.0f, 0.0f, 8.0f, 12.0f };	///< the wheel's (DIG 2 m, WALL 3 m)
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
