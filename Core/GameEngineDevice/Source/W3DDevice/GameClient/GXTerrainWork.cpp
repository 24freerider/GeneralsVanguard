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

// GeneralsX @feature ZeroHourEarth 5/12/2026 THE EARTHWORKS - see GXTerrainWork.h.
//
// A job is a rectangle of the ground's cells with the height each of them is to have (`target`; its edges eased into
// the land round it). Several times a second every digger on its job moves the cells within its reach a little towards
// their target, the changed cells are written (the chunks, the map, the drawn ground), the pathfinder's every second;
// the digger is then sent to where the most is left to do near it. Done when no cell is off by more than half a unit: its
// cells turn to bare dirt. (workJob: how it keeps from shutting itself in on a steep hill.)

#if RTS_ZEROHOUR

#include "W3DDevice/GameClient/GXTerrainWork.h"
#include "W3DDevice/GameClient/BaseHeightMap.h"

#include "Common/BuildAssistant.h"
#include "Common/GameCommon.h"
#include "Common/Money.h"
#include "Common/ThingFactory.h"
#include "Common/NameKeyGenerator.h"
#include "Common/Player.h"
#include "Common/PlayerList.h"
#include "Common/ThingTemplate.h"
#include "Common/MessageStream.h"
#include "GameClient/Display.h"
#include "GameClient/DisplayString.h"
#include "GameClient/DisplayStringManager.h"
#include "GameClient/Drawable.h"
#include "GameClient/Eva.h"
#include "GameClient/GameFont.h"
#include "GameClient/GameWindow.h"
#include "GameClient/GameWindowManager.h"
#include "GameClient/InGameUI.h"
#include "GameClient/KeyDefs.h"
#include "GameClient/View.h"
#include "GameLogic/AI.h"
#include "GameLogic/AIPathfind.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Module/AIUpdate.h"
#include "GameLogic/Module/BehaviorModule.h"
#include "GameLogic/Module/CreateModule.h"
#include "GameLogic/Object.h"
#include "GameLogic/ObjectIter.h"
#include "GameLogic/PartitionManager.h"
#include "GameLogic/TerrainLogic.h"

#include <chrono>
#include <map>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>

extern Bool (*gxWorldTerrainInput)(const GameMessage *msg);	// GameClient.cpp
Bool GXWorldLockButtonAt(Int x, Int y);		// GXWorldStream.cpp
extern Bool gxWorldKeyHeld(Int key);								// GameClient.cpp
extern Bool g_gxBladeHeld;											// GXUnitView.cpp: the left button held in V

namespace
{
GXTerrainWork *s_current = nullptr;

// (6/12/2026, the owner: "make the flattening efficient" - a 26 x 50 cell LEVEL took one dozer four minutes) three
// times the earth a second, over a blade 11 m wide
// (12/12/2026, the owner: "make it build the platform, the ramp faster") five times that, and nearly twice as far round it:
// most of a job's time is the driving
const Real kDozerRate = 900.0f;			///< units of height a second a dozer moves, over the cells it reaches
const Real kWorkerRate = 360.0f;			///< a GLA worker: 40 % of it
const Real kReach = 8.0f;					///< cells round a digger it works on (20 m)
const Real kStepMost = 8.0f;				///< a cell's change at most a tick (the ground moves, it does not jump)
const Real kBench = 9.0f;					///< a step at most between two cells while it works (a cliff to the pathfinder: 9.8)
const Real kFarMost = 40.0f;				///< cells from the job at most it works from when it can get no nearer (100 m)
const Real kBeside = 32.0f;				///< how far from a wall's line its crew stands (its foot, half a dozer)
const Real kDone = 0.5f;					///< a cell this close to its target is done
const Int kFeather = 3;					///< cells over which a job's edge eases into the land round it
const Int kMaxCells = 64;				///< a level job's side at most (160 m)
const Real kRampHalf = 25.0f;			///< a ramp's half width, units (12.5 m wide)
const Real kRampFeather = 30.0f;
const Real kRampMax = 640.0f;			///< its length at most (160 m)
const Real kRampSteep = 0.45f;			///< its slope at most
const UnsignedInt kTickFrames = 8;		///< its work: ~7 times a second (60 logic frames)
const Int kPathTicks = 8;				///< the pathfinder's cells: every 8th tick (~1 s)

// (6/12/2026, the owner: "a trench, a raised area, a barrier - a raised wall") the trench: 5 m wide, a flat bottom, its
// spoil a parapet along its left; a short drag: a round pit. The wall: a steep bank (a cliff to the pathfinder: what
// drives cannot cross it). The wheel during a drag: LEVEL's height from where it began, DIG's depth, WALL's height
const Real kDigHalf = 10.0f, kDigFloor = 6.0f;	///< the trench's half width, its flat bottom's
const Real kPitR = 20.0f, kPitFloor = 12.0f;		///< a pit's
const Real kWallHalf = 16.0f, kWallTop = 5.0f;	///< the wall's half base, its flat top's half
const Real kWheelStep = 2.0f;						///< a notch of the wheel: half a metre
const Real kParamLo[] = { 0.0f, -20.0f, -40.0f, 2.0f, 4.0f, -20.0f };		// (RAMP, ROAD: the blade's slope, per cent: down -, up +)
const Real kParamHi[] = { 0.0f, 20.0f, 40.0f, 20.0f, 20.0f, 20.0f };
enum { BTN_LEVEL, BTN_RAMP, BTN_DIG, BTN_WALL, BTN_ROAD, BTN_CANCEL, BTN_COUNT };
const Int kToolButtons = 5;
const wchar_t *const kToolLabel[] = { L"", L"LEVEL", L"RAMP", L"DIG", L"WALL", L"ROAD" };

// THE BARBED WIRE (12/12/2026): see wireWork
const Real kCoilStep = 28.0f;				///< a coil's length, the next one's beginning in it (the model: 30)
const Real kCoilReach = 75.0f;			///< how far from one of the crew it is laid
const UnsignedInt kCoilCost = 25;		///< $ a coil (7 m)
const Real kWireRaised = 2.0f;			///< a wall at least this high: its wire is in everyone's way

// THE ROADS (12/12/2026, the owner: "a roadcraft mode" - "only my roads", built anew each game): ROAD in the strip, a
// route clicked point by point; the crew shapes its bed (no steeper than kRoadGrade: cut and filled) and lays gravel along
// it a piece at a time, each paid when it is begun. Picked again: ASPHALT - a gravel road of the player's clicked is paved.
// The pieces are drawn by the road buffer with the world's (GXTerrainHost::terrainRoadSet) and the units on them go faster
// (Locomotor). This game's only: never the server's, never saved.
const Real kRoadGrade = 0.12f;				///< the bed's slope at most
const Real kRoadDeep = 24.0f;				///< cut or fill at most (6 m): deeper - the route is refused there
const Real kRoadStep = MAP_XY_FACTOR;		///< the route's samples: a cell apart
const Real kRoadPiece = 120.0f;				///< a piece: ~30 m (the road grows by these)
const Real kRoadSnap = 32.0f;				///< an end this near a road (8 m): on it
const Real kRoadBend = 60.0f;				///< the corners rounded to 15 m
const Real kRoadMax = 6000.0f;				///< a route's length at most (1.5 km)
const Int kRoutePoints = 32;				///< its points at most
const Real kRoadFeather = 30.0f;			///< the bed's sides eased into the land (more where it is cut or filled deeper)
const UnsignedInt kRoadCost[3] = { 0, 15, 30 };		///< $ per 10 m (40 units): gravel, asphalt on it
const Real kRoadRate[3] = { 0.0f, 10.0f, 6.0f };	///< units a second a dozer lays (2.5 m/s, 1.5 m/s; a worker 40 %)

UnsignedInt roadCost(Real units, Int surface) { return (UnsignedInt)ceilf(units / 40.0f * (Real)kRoadCost[surface == 2 ? 2 : 1]); }

/// the squared distance of (px, py) from the segment a-b; `at`: where along it (0..1) its nearest point is
Real segDist2(Real px, Real py, Real ax, Real ay, Real bx, Real by, Real *at)
{
	const Real dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy;
	Real t = len2 > 0.0f ? ((px - ax) * dx + (py - ay) * dy) / len2 : 0.0f;
	t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
	if (at != nullptr) *at = t;
	const Real ex = px - (ax + dx * t), ey = py - (ay + dy * t);
	return ex * ex + ey * ey;
}

// THE STRUCTURES (worldserver/structures.ini): short on the button, whole by the mouse. (12/12/2026: the owner likes these
// two, "the others are rather useless" - and barbed wire: not a building to put down, the WALL tool with no wall)
struct BuildChoice { const char *tmpl; const wchar_t *label; const wchar_t *about; };
const BuildChoice kBuildChoice[] = {
	{ "EARTH_StructGuardTower", L"TOWER", L"GUARD TOWER: 10 INFANTRY FIRE FROM IT, 2000 HP" },
	{ "EARTH_StructBunker", L"BUNKER", L"BUNKER: 10 INFANTRY, YOURS UNTIL IT IS DESTROYED, 2000 HP" },
	{ "EARTH_Wire", L"BARBED WIRE", L"BARBED WIRE: DRAG A LINE - INFANTRY GOES ROUND IT, TANKS FLATTEN IT (WHEEL: ON A RAISED WALL)" },
};
const Int kBuildWire = 2;					///< the row's barbed wire
const Int kBuildCount = (Int)(sizeof(kBuildChoice) / sizeof(kBuildChoice[0]));
enum { BTN_BUILD_ROW = 99, BTN_BUILD = 100 };	///< stripButtonAt: the STRUCTURES row itself, its k-th button
/// the row's title and buttons, wide enough for "WATER TOWER" in the strip's font
void buildMetrics(Bool big, Int *title, Int *btn) { *title = big ? 110 : 96; *btn = big ? 112 : 96; }

// (TXT_BTN: the five tools and X)
enum { TXT_TITLE, TXT_BTN, TXT_HINT = TXT_BTN + 6, TXT_NOTICE, TXT_BLADE, TXT_BLADE2, TXT_PARAM,
	TXT_BTITLE, TXT_BLABEL, TXT_BCOST = TXT_BLABEL + 8, TXT_BHINT = TXT_BCOST + 8, TXT_JOBS };

/// (ASCII only: the messages here; "%hs" is not the same on every system)
std::wstring widen(const char *s)
{
	std::wstring w;
	for (; s != nullptr && *s != 0; ++s) w.push_back((wchar_t)(unsigned char)*s);
	return w;
}

const char *toolName(Int tool) { return tool == 1 ? "LEVEL" : tool == 2 ? "RAMP" : tool == 3 ? "DIG" : tool == 4 ? "WALL" : tool == 5 ? "ROAD" : "-"; }

Real smooth(Real t) { t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t; return t * t * (3.0f - 2.0f * t); }

Real diggerRate(const Object *obj)
{
	return obj->isKindOf(KINDOF_INFANTRY) ? kWorkerRate : kDozerRate;
}

Bool isDigger(const Object *obj)
{
	if (obj == nullptr || obj->isEffectivelyDead() || ThePlayerList == nullptr) return FALSE;
	if (obj->getControllingPlayer() != ThePlayerList->getLocalPlayer()) return FALSE;
	const AIUpdateInterface *ai = obj->getAIUpdateInterface();
	return ai != nullptr && (ai->getDozerAIInterface() != nullptr || obj->isKindOf(KINDOF_DOZER));
}
}

GXTerrainWork::~GXTerrainWork()
{
	end();
}

void GXTerrainWork::start(GXTerrainHost *host, Bool enabled)
{
	end();
	m_host = host;
	m_active = enabled && host != nullptr;
	if (!m_active) return;
	s_current = this;
	gxWorldTerrainInput = &GXTerrainWork::input;
	m_lastTick = TheGameLogic != nullptr ? TheGameLogic->getFrame() : 0;
	// the structures the map's map.ini has (a base map made before structures.ini: none, the row is not shown)
	static_assert(kBuildCount == kBuilds, "kBuildChoice and GXTerrainWork::kBuilds differ");
	Int builds = 0;
	for (Int k = 0; k < kBuilds; ++k) {
		m_build[k] = TheThingFactory != nullptr ? TheThingFactory->findTemplate(AsciiString(kBuildChoice[k].tmpl), FALSE) : nullptr;
		if (m_build[k] != nullptr) ++builds;
	}
	m_wire[0] = TheThingFactory != nullptr ? TheThingFactory->findTemplate(AsciiString("EARTH_Wire"), FALSE) : nullptr;
	m_wire[1] = TheThingFactory != nullptr ? TheThingFactory->findTemplate(AsciiString("EARTH_WireWall"), FALSE) : nullptr;
	if (m_wire[0] == nullptr || m_wire[1] == nullptr) m_wire[0] = m_wire[1] = nullptr;		// (both, or none)
	m_wallWire = m_bladeWire = m_wire[0] != nullptr;
	log("earthworks: on (a dozer or a worker selected: the TERRAIN strip above the command bar), %d structures to build",
		builds);
	m_roadBedHalf = roadBedHalf();
	log("roads: gravel %.0f, asphalt %.0f units wide - a bed %.0f across", host->terrainRoadWidth(1), host->terrainRoadWidth(2),
		2.0f * m_roadBedHalf);
}

void GXTerrainWork::end()
{
	if (s_current == this) {
		s_current = nullptr;
		if (gxWorldTerrainInput == &GXTerrainWork::input) gxWorldTerrainInput = nullptr;
	}
	m_active = FALSE;
	m_bladeUnit = INVALID_ID;
	m_bladeTool = TOOL_NONE;
	m_bladeOrig.clear();
	m_bladeCells.clear();
	m_bladeRoad.clear();
	m_bladeRoadLen = 0.0f;
	m_bladeRoadId = m_bladeRoadSeq = 0;
	m_bladeRoadGraded = FALSE;
	m_bladeRun = m_bladeCut = FALSE;
	m_bladeTrack.clear();
	m_bladeWiring = FALSE;
	m_wire[0] = m_wire[1] = nullptr;
	m_pieces.clear();
	m_nextPiece = m_nextRoad = 1;
	m_route.clear();
	m_plan = RoutePlan();
	m_roadSurface = 1;
	m_jobs.clear();
	m_diggers.clear();
	m_tool = TOOL_NONE;
	m_dragging = FALSE;
	m_stripShown = FALSE;
	m_buildShown = FALSE;
	for (Int k = 0; k < kBuilds; ++k) m_build[k] = nullptr;
	for (size_t i = 0; i < m_text.size(); ++i) {
		if (m_text[i] != nullptr && TheDisplayStringManager != nullptr) TheDisplayStringManager->freeDisplayString(m_text[i]);
	}
	m_text.clear();
	m_textSet.clear();
	m_host = nullptr;
}

void GXTerrainWork::log(const char *format, ...)
{
	char buf[512];
	va_list args;
	va_start(args, format);
	vsnprintf(buf, sizeof(buf), format, args);
	va_end(args);
	fprintf(stderr, "[WorldStream] %s\n", buf);
}

/** What a write cost, logged past 3 ms (the frame's budget is ~7 ms at 144 Hz) and the first few times. */
void GXTerrainWork::costLog(const char *what, const std::chrono::steady_clock::time_point &t0, Int cells)
{
	const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
	if (ms >= 3.0 || m_costLogs < 6) {
		++m_costLogs;
		log("earthworks: %s of %d cells took %.2f ms", what, cells, ms);
	}
}

void GXTerrainWork::notice(const wchar_t *text)
{
	m_notice = text;
	m_noticeUntil = (TheGameLogic != nullptr ? TheGameLogic->getFrame() : 0) + 4 * LOGICFRAMES_PER_SECOND;
}

// ------------------------------------------------------------------------------------------------ the diggers
Bool GXTerrainWork::selectedDiggers(std::vector<Object *> *out) const
{
	if (TheInGameUI == nullptr) return FALSE;
	const DrawableList *list = TheInGameUI->getAllSelectedDrawables();
	if (list == nullptr) return FALSE;
	Bool any = FALSE;
	for (DrawableList::const_iterator it = list->begin(); it != list->end(); ++it) {
		const Drawable *d = *it;
		Object *obj = d != nullptr ? const_cast<Object *>(d->getObject()) : nullptr;
		if (!isDigger(obj)) continue;
		any = TRUE;
		if (out == nullptr) return TRUE;
		out->push_back(obj);
	}
	return any;
}

GXTerrainWork::Job *GXTerrainWork::findJob(Int id)
{
	for (size_t i = 0; i < m_jobs.size(); ++i) {
		if (m_jobs[i].id == id) return &m_jobs[i];
	}
	return nullptr;
}

/** A job no digger has any more goes (what it dug stays). */
void GXTerrainWork::releaseJob(Int id)
{
	for (size_t i = 0; i < m_diggers.size(); ++i) {
		const std::deque<Int> &q = m_diggers[i].jobs;
		for (size_t k = 0; k < q.size(); ++k) {
			if (q[k] == id) return;
		}
	}
	for (size_t i = 0; i < m_jobs.size(); ++i) {
		if (m_jobs[i].id == id) {
			log("earthworks: job %d left at %.0f%%", id, m_jobs[i].total > 0.0f ? 100.0f * (1.0f - m_jobs[i].left / m_jobs[i].total) : 100.0f);
			// (a road's piece left before it was laid: its price back)
			if (m_jobs[i].tool == TOOL_ROAD && m_jobs[i].paid > 0) {
				Player *me = ThePlayerList != nullptr ? ThePlayerList->getLocalPlayer() : nullptr;
				if (me != nullptr && me->getMoney() != nullptr) me->getMoney()->deposit(m_jobs[i].paid, FALSE, FALSE);
			}
			m_jobs.erase(m_jobs.begin() + i);
			return;
		}
	}
}

// ------------------------------------------------------------------------------------------------ a job
void GXTerrainWork::cellToWindow(Int i, Int j, Real *x, Real *y) const
{
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	*x = (Real)(i - oi) * MAP_XY_FACTOR;
	*y = (Real)(j - oj) * MAP_XY_FACTOR;
}

/** The job a drag from a to b (window units, on the ground) makes; FALSE and why when it cannot be. */
Bool GXTerrainWork::makeJob(Tool tool, const Coord3D &a, const Coord3D &b, Job *job, const char **why) const
{
	*why = nullptr;
	if (m_host == nullptr || TheTerrainLogic == nullptr) { *why = "NOT HERE"; return FALSE; }
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	job->tool = tool;
	job->param = m_param[tool];
	job->started = FALSE;
	const Real za = TheTerrainLogic->getGroundHeight(a.x, a.y), zb = TheTerrainLogic->getGroundHeight(b.x, b.y);
	Int ci0, cj0, ci1, cj1;			// the core, absolute cells
	if (tool == TOOL_LEVEL) {
		ci0 = oi + (Int)floorf((a.x < b.x ? a.x : b.x) / MAP_XY_FACTOR + 0.5f);
		ci1 = oi + (Int)floorf((a.x < b.x ? b.x : a.x) / MAP_XY_FACTOR + 0.5f);
		cj0 = oj + (Int)floorf((a.y < b.y ? a.y : b.y) / MAP_XY_FACTOR + 0.5f);
		cj1 = oj + (Int)floorf((a.y < b.y ? b.y : a.y) / MAP_XY_FACTOR + 0.5f);
		if (ci1 - ci0 < 2 || cj1 - cj0 < 2) { *why = "TOO SMALL - DRAG A RECTANGLE"; return FALSE; }
		if (ci1 - ci0 > kMaxCells || cj1 - cj0 > kMaxCells) { *why = "TOO BIG (160 M AT MOST)"; return FALSE; }
		job->i0 = ci0 - kFeather - 1; job->j0 = cj0 - kFeather - 1;
		job->w = ci1 - ci0 + 2 * kFeather + 3; job->h = cj1 - cj0 + 2 * kFeather + 3;
		job->ax = a.x; job->ay = a.y; job->bx = b.x; job->by = b.y;
	} else {
		const Real dx = b.x - a.x, dy = b.y - a.y, len = sqrtf(dx * dx + dy * dy);
		if (tool == TOOL_RAMP && len < 40.0f) { *why = "TOO SHORT - DRAG FROM THE BOTTOM TO THE TOP"; return FALSE; }
		if (tool == TOOL_WALL && len < 30.0f) { *why = "TOO SHORT - DRAG ALONG THE WALL"; return FALSE; }
		if (len > kRampMax) { *why = "TOO LONG (160 M AT MOST)"; return FALSE; }
		if (tool == TOOL_RAMP && fabsf(zb - za) / len > kRampSteep) { *why = "TOO STEEP - MAKE IT LONGER"; return FALSE; }
		const Real pad = (tool == TOOL_RAMP ? kRampHalf + kRampFeather : tool == TOOL_DIG ? kPitR + 16.0f : kWallHalf) + MAP_XY_FACTOR;
		ci0 = oi + (Int)floorf(((a.x < b.x ? a.x : b.x) - pad) / MAP_XY_FACTOR);
		ci1 = oi + (Int)ceilf(((a.x < b.x ? b.x : a.x) + pad) / MAP_XY_FACTOR);
		cj0 = oj + (Int)floorf(((a.y < b.y ? a.y : b.y) - pad) / MAP_XY_FACTOR);
		cj1 = oj + (Int)ceilf(((a.y < b.y ? b.y : a.y) + pad) / MAP_XY_FACTOR);
		job->i0 = ci0; job->j0 = cj0; job->w = ci1 - ci0 + 1; job->h = cj1 - cj0 + 1;
		job->ax = a.x; job->ay = a.y; job->bx = b.x; job->by = b.y;
	}
	job->ax += (Real)oi * MAP_XY_FACTOR; job->bx += (Real)oi * MAP_XY_FACTOR;	// (kept absolute)
	job->ay += (Real)oj * MAP_XY_FACTOR; job->by += (Real)oj * MAP_XY_FACTOR;
	const size_t cells = (size_t)job->w * job->h;
	std::vector<Real> orig(cells);
	if (!m_host->terrainRead(job->i0, job->j0, job->w, job->h, orig.data())) { *why = "THE GROUND THERE IS NOT LOADED"; return FALSE; }
	job->target.assign(cells, 0.0f);
	job->mask.assign(cells, 0);
	job->total = 0.0f;
	const Real rdx = b.x - a.x, rdy = b.y - a.y, rlen = sqrtf(rdx * rdx + rdy * rdy);
	const Real ux = rlen > 0.0f ? rdx / rlen : 1.0f, uy = rlen > 0.0f ? rdy / rlen : 0.0f;
	Bool wet = FALSE;
	for (Int j = 0; j < job->h; ++j) {
		for (Int i = 0; i < job->w; ++i) {
			const size_t k = (size_t)j * job->w + i;
			const Int ci = job->i0 + i, cj = job->j0 + j;
			const Real z0 = orig[k];
			Real z = z0;
			if (tool == TOOL_LEVEL) {
				const Int ox = ci < ci0 ? ci0 - ci : ci > ci1 ? ci - ci1 : 0;
				const Int oy = cj < cj0 ? cj0 - cj : cj > cj1 ? cj - cj1 : 0;
				const Real d = sqrtf((Real)(ox * ox + oy * oy));
				z = (za + job->param) + (z0 - (za + job->param)) * smooth(d / (Real)(kFeather + 1));
			} else if (tool == TOOL_DIG || tool == TOOL_WALL) {
				const Real px = (Real)(ci - oi) * MAP_XY_FACTOR - a.x, py = (Real)(cj - oj) * MAP_XY_FACTOR - a.y;
				if (tool == TOOL_DIG && rlen < 20.0f) {
					// a pit: round, its spoil a low ring round it
					const Real r = sqrtf(px * px + py * py);
					if (r < kPitR) z = z0 - job->param * (r < kPitFloor ? 1.0f : 1.0f - smooth((r - kPitFloor) / (kPitR - kPitFloor)));
					else if (r < kPitR + 14.0f) z = z0 + job->param * 0.3f * sinf((r - kPitR) / 14.0f * 3.14159265f);
				} else {
					const Real tt = (px * ux + py * uy) / rlen;
					const Real past = tt < 0.0f ? -tt * rlen : tt > 1.0f ? (tt - 1.0f) * rlen : 0.0f;
					const Real across = px * uy - py * ux;		// (> 0: left of the drag)
					const Real side = sqrtf(across * across + past * past);
					if (tool == TOOL_DIG) {
						if (side < kDigHalf) z = z0 - job->param * (side < kDigFloor ? 1.0f : 1.0f - smooth((side - kDigFloor) / (kDigHalf - kDigFloor)));
						else if (across > 0.0f && side < kDigHalf + 16.0f)		// the parapet: its spoil on the left
							z = z0 + job->param * 0.45f * sinf((side - kDigHalf) / 16.0f * 3.14159265f);
					} else {
						if (side < kWallHalf) z = z0 + job->param * (side < kWallTop ? 1.0f : 1.0f - smooth((side - kWallTop) / (kWallHalf - kWallTop)));
					}
				}
			} else {
				const Real px = (Real)(ci - oi) * MAP_XY_FACTOR - a.x, py = (Real)(cj - oj) * MAP_XY_FACTOR - a.y;
				const Real t = (px * ux + py * uy) / rlen;
				const Real side = fabsf(px * uy - py * ux);
				const Real tc = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
				const Real past = t < 0.0f ? -t * rlen : t > 1.0f ? (t - 1.0f) * rlen : 0.0f;
				const Real out = side > kRampHalf ? side - kRampHalf : 0.0f;
				const Real d = sqrtf(out * out + past * past);
				const Real zr = za + (zb - za) * tc;
				z = zr + (z0 - zr) * smooth(d / kRampFeather);
			}
			job->target[k] = z;
			if (fabsf(z - z0) > kDone) {
				job->mask[k] = 1;
				job->total += fabsf(z - z0);
				Real x, y;
				cellToWindow(ci, cj, &x, &y);
				if (!wet && TheTerrainLogic->isUnderwater(x, y)) wet = TRUE;
			}
		}
	}
	// (12/12/2026) a wall's barbed wire: along its line
	if (tool == TOOL_WALL && m_wallWire && m_wire[0] != nullptr) {
		planWire(job);
		for (size_t k = 0; k < job->coils.size() && !wet; ++k)
			wet = TheTerrainLogic->isUnderwater(job->coils[k].x - (Real)oi * MAP_XY_FACTOR, job->coils[k].y - (Real)oj * MAP_XY_FACTOR);
	}
	if (wet) { *why = "NOT ON WATER"; return FALSE; }
	if (job->total < 4.0f && job->coils.empty()) { *why = tool == TOOL_LEVEL ? "IT IS FLAT ALREADY" : "NOTHING TO DO"; return FALSE; }
	if (job->total < 4.0f) {		// (the wire alone: between the houses, not through them)
		job->total = 0.0f;
		job->mask.assign(cells, 0);
		if (!lineClear(job->ax, job->ay, job->bx, job->by)) { *why = "A BUILDING STANDS THERE"; return FALSE; }
	}
	// no building in it (its foundation would hang or sink)
	if (ThePartitionManager != nullptr) {
		Real x0, y0, x1, y1;
		cellToWindow(job->i0, job->j0, &x0, &y0);
		cellToWindow(job->i0 + job->w - 1, job->j0 + job->h - 1, &x1, &y1);
		Coord3D mid;
		mid.set((x0 + x1) * 0.5f, (y0 + y1) * 0.5f, 0.0f);
		const Real r = sqrtf((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0)) * 0.5f + 60.0f;
		ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(&mid, r, FROM_CENTER_2D, nullptr);
		MemoryPoolObjectHolder hold(iter);
		for (Object *obj = iter->first(); obj != nullptr; obj = iter->next()) {
			if (!obj->isKindOf(KINDOF_STRUCTURE) || obj->isEffectivelyDead() || isWire(obj)) continue;		// (wire rides the ground)
			const Coord3D *p = obj->getPosition();
			const Real rad = obj->getGeometryInfo().getBoundingCircleRadius();
			const Int i0 = (Int)floorf((p->x - rad) / MAP_XY_FACTOR) + oi - job->i0, i1 = (Int)ceilf((p->x + rad) / MAP_XY_FACTOR) + oi - job->i0;
			const Int j0 = (Int)floorf((p->y - rad) / MAP_XY_FACTOR) + oj - job->j0, j1 = (Int)ceilf((p->y + rad) / MAP_XY_FACTOR) + oj - job->j0;
			for (Int j = j0 < 0 ? 0 : j0; j <= j1 && j < job->h; ++j) {
				for (Int i = i0 < 0 ? 0 : i0; i <= i1 && i < job->w; ++i) {
					if (job->mask[(size_t)j * job->w + i]) {
						*why = "A BUILDING STANDS THERE";
						if (m_dragging == FALSE && obj->getTemplate() != nullptr)
							const_cast<GXTerrainWork *>(this)->log("earthworks: refused, %s stands there", obj->getTemplate()->getName().str());
						return FALSE;
					}
				}
			}
		}
	}
	job->left = job->total;
	return TRUE;
}

void GXTerrainWork::commit(Bool queue)
{
	std::vector<Object *> crew;
	if (!selectedDiggers(&crew)) return;
	Job job;
	const char *why = nullptr;
	if (!makeJob(m_tool, m_dragA, m_dragB, &job, &why)) {
		notice(widen(why != nullptr ? why : "CANNOT").c_str());
		return;
	}
	job.id = m_nextJob++;
	m_jobs.push_back(job);
	if (m_tool == TOOL_LEVEL) m_param[TOOL_LEVEL] = 0.0f;		// (12/12/2026, the owner: the next one from the height clicked again)
	assignCrew(crew, std::vector<Int>(1, job.id), queue);
	log("earthworks: job %d %s, %dx%d cells, %.0f to move, %d coils of wire, %d digger(s)%s", job.id, toolName(job.tool),
		job.w, job.h, job.total, (Int)job.coils.size(), (Int)crew.size(), queue ? " (queued)" : "");
}

/** The jobs `ids` (made in order) to the crew: theirs now (what they had is left), or after what they have (queue). */
void GXTerrainWork::assignCrew(const std::vector<Object *> &crew, const std::vector<Int> &ids, Bool queue)
{
	const UnsignedInt frame = TheGameLogic->getFrame();
	for (size_t c = 0; c < crew.size(); ++c) {
		Digger *d = nullptr;
		for (size_t i = 0; i < m_diggers.size(); ++i) {
			if (m_diggers[i].id == crew[c]->getID()) d = &m_diggers[i];
		}
		if (d == nullptr) {
			Digger nd;
			nd.id = crew[c]->getID();
			nd.hasWaypoint = FALSE;
			nd.orderedFrame = frame;
			m_diggers.push_back(nd);
			d = &m_diggers.back();
		}
		std::deque<Int> old;
		if (!queue) {
			old.swap(d->jobs);
			d->hasWaypoint = FALSE;
		}
		for (size_t k = 0; k < ids.size(); ++k) d->jobs.push_back(ids[k]);
		for (size_t k = 0; k < old.size(); ++k) releaseJob(old[k]);
	}
}

// ------------------------------------------------------------------------------------------------ the work
void GXTerrainWork::update()
{
	if (!m_active || TheGameLogic == nullptr || m_host == nullptr) return;
	const UnsignedInt frame = TheGameLogic->getFrame();
	if (frame < m_lastTick + kTickFrames) { bladeUpdate(frame); return; }
	const Real dt = (Real)(frame - m_lastTick) / (Real)LOGICFRAMES_PER_SECOND;
	m_lastTick = frame;
	testAid(frame);
	bladeUpdate(frame);
	if (m_jobs.empty() && m_diggers.empty()) return;
	tick(dt > 1.0f ? 1.0f : dt);
	// (a test aid: the camera's place each second while a job runs - does it move as it should)
	static const Bool s_camLog = getenv("ZHE_EARTHTEST") != nullptr;
	if (s_camLog && TheTacticalView != nullptr && (frame / kTickFrames) % 4 == 0 && !m_jobs.empty()) {
		const Coord3D c = TheTacticalView->getPosition();
		log("earthworks test: camera at (%.0f, %.0f), job %d %.0f %% done", c.x, c.y, m_jobs[0].id,
			m_jobs[0].total > 0.0f ? 100.0f * (1.0f - m_jobs[0].left / m_jobs[0].total) : 0.0f);
	}
}

/** ZHE_EARTHTEST=level|ramp|wall|wire (a test aid): 20 s in, the player's first digger selected and given a job by its
side, as a drag would - a hill's side, so there is something to move. (wall: with barbed wire on it; wire: on the ground) */
void GXTerrainWork::testAid(UnsignedInt frame)
{
	static const char *s_test = getenv("ZHE_EARTHTEST");
	const Bool wall = s_test != nullptr && (strcmp(s_test, "wall") == 0 || strcmp(s_test, "wire") == 0);
	if (s_test == nullptr || (strcmp(s_test, "level") != 0 && strcmp(s_test, "ramp") != 0 && !wall) || m_testDone || frame < 20 * LOGICFRAMES_PER_SECOND || TheGameLogic == nullptr) return;
	for (Object *obj = TheGameLogic->getFirstObject(); obj != nullptr; obj = obj->getNextObject()) {
		if (!isDigger(obj)) continue;
		m_testDone = TRUE;
		if (TheInGameUI != nullptr && obj->getDrawable() != nullptr) {
			TheInGameUI->deselectAllDrawables();
			TheInGameUI->selectDrawable(obj->getDrawable());
		}
		const Coord3D p = *obj->getPosition();
		// the steepest way round it within 150 units (across the hill) where a job may go - not on a building, not on water
		const Bool ramp = strcmp(s_test, "ramp") == 0;
		m_tool = ramp ? TOOL_RAMP : wall ? TOOL_WALL : TOOL_LEVEL;
		if (wall) m_param[TOOL_WALL] = strcmp(s_test, "wire") == 0 ? 0.0f : 12.0f;
		Real best = -1.0f;
		for (Int a = 0; a < 16; ++a) {
			const Real ang = (Real)a * 3.14159265f / 8.0f, bx = cosf(ang), by = sinf(ang);
			const Real d = fabsf(TheTerrainLogic->getGroundHeight(p.x + bx * 150.0f, p.y + by * 150.0f) - p.z);
			if (d <= best) continue;
			Coord3D da, db;
			da.set(p.x + bx * 60.0f, p.y + by * 60.0f, 0.0f);
			db.set(p.x + bx * (ramp ? 300.0f : 200.0f) - by * (ramp ? 0.0f : 80.0f), p.y + by * (ramp ? 300.0f : 200.0f) + bx * (ramp ? 0.0f : 80.0f), 0.0f);
			da.z = TheTerrainLogic->getGroundHeight(da.x, da.y);
			db.z = TheTerrainLogic->getGroundHeight(db.x, db.y);
			Job probe;
			const char *why = nullptr;
			if (!makeJob(m_tool, da, db, &probe, &why)) continue;
			best = d;
			m_dragA = da;
			m_dragB = db;
		}
		if (best < 0.0f) { m_testDone = FALSE; continue; }		// (no place round this one: the next digger)
		log("earthworks test: %s by digger %d at (%.0f, %.0f), the ground %.1f -> %.1f", s_test, (Int)obj->getID(), p.x, p.y, m_dragA.z, m_dragB.z);
		commit(FALSE);
		m_tool = TOOL_NONE;
		return;
	}
}

void GXTerrainWork::tick(Real dt)
{
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	// the diggers: gone, or sent elsewhere by the player (an order of theirs since ours)
	for (size_t i = 0; i < m_diggers.size();) {
		Digger &d = m_diggers[i];
		Object *obj = TheGameLogic->findObjectByID(d.id);
		Bool drop = obj == nullptr || obj->isEffectivelyDead() || d.jobs.empty();
		// (the player's own order since ours: it is theirs again - its goal alone misled: the pathfinder moves a goal
		// off a blocked cell, and a job was dropped at 99 %)
		if (!drop && d.hasWaypoint) {
			const AIUpdateInterface *ai = obj->getAIUpdateInterface();
			if (ai == nullptr || ai->getLastCommandSource() == CMD_FROM_PLAYER || obj->getID() == g_gxPlayedUnit) drop = TRUE;
		}
		if (!drop) {		// (where it has stood since: workJob)
			const Real ax = obj->getPosition()->x + (Real)oi * MAP_XY_FACTOR, ay = obj->getPosition()->y + (Real)oj * MAP_XY_FACTOR;
			if ((ax - d.stillX) * (ax - d.stillX) + (ay - d.stillY) * (ay - d.stillY) > 12.0f * 12.0f) {
				d.stillX = ax;
				d.stillY = ay;
				d.stillSince = TheGameLogic->getFrame();
			}
		}
		if (drop) {
			std::deque<Int> old;
			old.swap(d.jobs);
			m_diggers.erase(m_diggers.begin() + i);
			for (size_t k = 0; k < old.size(); ++k) releaseJob(old[k]);
			continue;
		}
		++i;
	}
	for (size_t j = 0; j < m_jobs.size();) {
		std::vector<Digger *> crew;
		for (size_t i = 0; i < m_diggers.size(); ++i) {
			if (!m_diggers[i].jobs.empty() && m_diggers[i].jobs.front() == m_jobs[j].id) crew.push_back(&m_diggers[i]);
		}
		if (crew.empty() || !workJob(m_jobs[j], dt, crew)) { ++j; continue; }
		// done: its diggers on to their next ones
		const Int id = m_jobs[j].id;
		for (size_t i = 0; i < m_diggers.size(); ++i) {
			std::deque<Int> &q = m_diggers[i].jobs;
			for (size_t k = 0; k < q.size(); ++k) {
				if (q[k] == id) { q.erase(q.begin() + k); break; }
			}
			m_diggers[i].hasWaypoint = FALSE;
		}
		m_jobs.erase(m_jobs.begin() + j);
	}
}

// ---- how the ground is worked (12/12/2026, the owner: "it freezes when the terrain is steep - make it build the platform,
// the ramp faster"). A digger took every cell in its reach straight to its target: on a steep hill that left it in a pit
// with walls of metres - cliffs to the pathfinder, the cells next to them too - and it stood there, ordered four times a
// second to a place it could not drive to. Now no step over kBench is made between two neighbouring cells (but the
// job's own), so it always has a way on; it goes to the places the pathfinder lets it get to, the most earth for the time
// first; and when nothing is in its reach and it can get no nearer, it works the nearest cells from where it stands.

namespace
{
/// how far cell (i, j) may go towards its target now: no steeper against a neighbour than kBench - than the job's own
/// shape there, where that is steep. (The cell farthest above its target can always come down, the one farthest below
/// always rise: a job cannot lock itself.)
Real benchRoom(const std::vector<Real> &target, const std::vector<Real> &cur, Int w, Int h, Int i, Int j)
{
	const size_t k = (size_t)j * w + i;
	const Real diff = target[k] - cur[k];
	Real room = fabsf(diff);
	for (Int dj = -1; dj <= 1; ++dj) {
		for (Int di = -1; di <= 1; ++di) {
			const Int ni = i + di, nj = j + dj;
			if ((di == 0 && dj == 0) || ni < 0 || nj < 0 || ni >= w || nj >= h) continue;
			const size_t n = (size_t)nj * w + ni;
			const Real steep = fabsf(target[k] - target[n]);
			const Real most = steep > kBench - 1.0f ? steep + 3.0f : kBench;
			const Real r = most - (diff > 0.0f ? cur[k] - cur[n] : cur[n] - cur[k]);
			room = r < room ? r : room;
		}
	}
	return room > 0.0f ? room : 0.0f;
}
}

/** What a digger working round cell (ci, cj) moves in a tick: `budget` units of height, shared by how near the cells are.
How much it moved; `box`: widened by the cells it changed. */
Real GXTerrainWork::digAt(const Job &job, std::vector<Real> &cur, Int ci, Int cj, Real budget, CellBox *box) const
{
	struct Cell { Int i, j; Real allow; };
	const Int reach = (Int)ceilf(kReach);
	std::vector<Cell> list;
	list.reserve((size_t)(2 * reach + 1) * (2 * reach + 1));
	Real weights = 0.0f;
	for (Int j = cj - reach; j <= cj + reach; ++j) {
		for (Int i = ci - reach; i <= ci + reach; ++i) {
			if (i < 0 || j < 0 || i >= job.w || j >= job.h) continue;
			const size_t k = (size_t)j * job.w + i;
			if (!job.mask[k] || fabsf(job.target[k] - cur[k]) <= kDone * 0.5f) continue;
			const Real r = sqrtf((Real)((i - ci) * (i - ci) + (j - cj) * (j - cj)));
			if (r >= kReach) continue;
			Cell c;
			c.i = i; c.j = j;
			c.allow = 2.0f * (1.0f - r / kReach);			// (whole to half its reach, then less)
			if (c.allow > 1.0f) c.allow = 1.0f;
			weights += c.allow;
			list.push_back(c);
		}
	}
	if (weights <= 0.0f) return 0.0f;
	const Real each = budget * 4.0f / weights;			// (a few cells left take it all)
	for (size_t m = 0; m < list.size(); ++m) {
		list[m].allow *= each;
		if (list[m].allow > kStepMost) list[m].allow = kStepMost;
	}
	// a few passes, there and back: one cell going down lets the next one
	Real moved = 0.0f;
	for (Int pass = 0; pass < 4; ++pass) {
		for (size_t m = 0; m < list.size(); ++m) {
			Cell &c = list[pass & 1 ? list.size() - 1 - m : m];
			if (c.allow < 0.01f) continue;
			Real step = benchRoom(job.target, cur, job.w, job.h, c.i, c.j);
			step = step > c.allow ? c.allow : step;
			if (step < 0.01f) continue;
			const size_t k = (size_t)c.j * job.w + c.i;
			cur[k] += job.target[k] > cur[k] ? step : -step;
			c.allow -= step;
			moved += step;
			box->add(c.i, c.j);
		}
	}
	return moved;
}

/** The nearest cell to (pi, pj) there is something to do at now. */
Bool GXTerrainWork::nearestWork(const Job &job, const std::vector<Real> &cur, Int pi, Int pj, Int *bi, Int *bj) const
{
	Int best = 0x7fffffff;
	for (Int j = 0; j < job.h; ++j) {
		for (Int i = 0; i < job.w; ++i) {
			const Int d = (i - pi) * (i - pi) + (j - pj) * (j - pj);
			const size_t k = (size_t)j * job.w + i;
			if (d >= best || !job.mask[k] || fabsf(job.target[k] - cur[k]) <= kDone) continue;
			if (benchRoom(job.target, cur, job.w, job.h, i, j) < 0.25f) continue;
			best = d;
			*bi = i; *bj = j;
		}
	}
	return best != 0x7fffffff;
}

/** It can drive there: the pathfinder's quick answer (its zones; not the units in the way). */
Bool GXTerrainWork::reachable(const Object *obj, const Coord3D &to)
{
	const AIUpdateInterface *ai = obj->getAIUpdateInterface();
	if (ai == nullptr || TheAI == nullptr || TheAI->pathfinder() == nullptr) return FALSE;
	return TheAI->pathfinder()->clientSafeQuickDoesPathExist(ai->getLocomotorSet(), obj->getPosition(), &to);
}

/** A place beside a wall's line (its crest is no place to stand, and a dozer flattens the wire it drives over) by the point
(ax, ay) of it (absolute units): on the side it is on, else on the other. */
Bool GXTerrainWork::standBeside(const Job &job, const Object *obj, Real ax, Real ay, Coord3D *to) const
{
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	const Real ox = (Real)oi * MAP_XY_FACTOR, oy = (Real)oj * MAP_XY_FACTOR;
	const Real dx = job.bx - job.ax, dy = job.by - job.ay, len = sqrtf(dx * dx + dy * dy);
	if (len < 1.0f) return FALSE;
	const Real ux = dx / len, uy = dy / len;
	Real t = (ax - job.ax) * ux + (ay - job.ay) * uy;
	t = t < 0.0f ? 0.0f : t > len ? len : t;
	const Real px = obj->getPosition()->x + ox - job.ax, py = obj->getPosition()->y + oy - job.ay;
	const Real side = -px * uy + py * ux >= 0.0f ? 1.0f : -1.0f;
	for (Int s = 0; s < 2; ++s) {
		const Real off = (s == 0 ? side : -side) * (job.tool == TOOL_DIG ? kBeside + 8.0f : kBeside);		// (a trench: past its spoil)
		to->x = job.ax + ux * t - uy * off - ox;
		to->y = job.ay + uy * t + ux * off - oy;
		to->z = TheTerrainLogic->getGroundHeight(to->x, to->y);
		if (reachable(obj, *to)) return TRUE;
	}
	return FALSE;
}

/** Where it stands to work round cell (bi, bj): there, or as near as it can drive with that cell still well in its reach. */
Bool GXTerrainWork::standFor(const Job &job, const Object *obj, Int bi, Int bj, Coord3D *to) const
{
	const Real dx = job.bx - job.ax, dy = job.by - job.ay;
	const Bool pit = job.tool == TOOL_DIG && dx * dx + dy * dy < 20.0f * 20.0f;
	if (job.tool == TOOL_WALL || (job.tool == TOOL_DIG && !pit))
		return standBeside(job, obj, (Real)(job.i0 + bi) * MAP_XY_FACTOR, (Real)(job.j0 + bj) * MAP_XY_FACTOR, to);
	Real x, y;
	cellToWindow(job.i0 + bi, job.j0 + bj, &x, &y);
	const Coord3D *p = obj->getPosition();
	if (pit) {
		// (a pit: from outside its spoil's ring, on the cell's side of it)
		Int oi = 0, oj = 0;
		m_host->terrainOrigin(&oi, &oj);
		const Real mx = job.ax - (Real)oi * MAP_XY_FACTOR, my = job.ay - (Real)oj * MAP_XY_FACTOR;
		Real vx = x - mx, vy = y - my, v = sqrtf(vx * vx + vy * vy);
		if (v < 12.0f) { vx = p->x - mx; vy = p->y - my; v = sqrtf(vx * vx + vy * vy); }
		if (v < 1.0f) { vx = 1.0f; vy = 0.0f; v = 1.0f; }
		for (Int a = 0; a < 8; ++a) {		// (that side first, then on round it)
			const Real ang = (Real)((a + 1) / 2) * (a & 1 ? 1.0f : -1.0f) * 3.14159265f / 4.0f, c = cosf(ang), s = sinf(ang);
			to->x = mx + (vx * c - vy * s) / v * 48.0f;
			to->y = my + (vx * s + vy * c) / v * 48.0f;
			to->z = TheTerrainLogic->getGroundHeight(to->x, to->y);
			if (reachable(obj, *to)) return TRUE;
		}
		return FALSE;
	}
	if ((p->x - x) * (p->x - x) + (p->y - y) * (p->y - y) < 25.0f * 25.0f) { *to = *p; return TRUE; }		// (it is there)
	for (Int ring = 0; ring <= 2; ++ring) {
		Real best = 1.0e30f;
		for (Int a = 0; a < (ring == 0 ? 1 : 8); ++a) {
			const Real ang = (Real)a * 3.14159265f / 4.0f, r = (Real)ring * 20.0f;
			Coord3D c;
			c.x = x + cosf(ang) * r;
			c.y = y + sinf(ang) * r;
			c.z = TheTerrainLogic->getGroundHeight(c.x, c.y);
			const Real d = (p->x - c.x) * (p->x - c.x) + (p->y - c.y) * (p->y - c.y);
			if (d >= best || !reachable(obj, c)) continue;
			best = d;
			*to = c;
		}
		if (best < 1.0e29f) return TRUE;
	}
	return FALSE;
}

/** Where a digger goes next: the most earth round a place for the time it takes to get there and move it, not where
another of the crew is going. FALSE: nowhere it can drive to. */
Bool GXTerrainWork::pickSpot(const Job &job, const std::vector<Real> &cur, const std::vector<Digger *> &crew, const Digger &d,
	const Object *obj, Coord3D *to) const
{
	const Int w = job.w, h = job.h, wide = 4;
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	const Real pi = obj->getPosition()->x / MAP_XY_FACTOR + oi - job.i0, pj = obj->getPosition()->y / MAP_XY_FACTOR + oj - job.j0;
	// what is left in any box of cells: the summed-area table
	std::vector<Real> sum((size_t)(w + 1) * (h + 1), 0.0f);
	for (Int j = 0; j < h; ++j) {
		for (Int i = 0; i < w; ++i) {
			const size_t k = (size_t)j * w + i;
			Real left = job.mask[k] ? fabsf(job.target[k] - cur[k]) : 0.0f;
			if (left <= kDone) left = 0.0f;
			sum[(size_t)(j + 1) * (w + 1) + i + 1] = left + sum[(size_t)j * (w + 1) + i + 1] + sum[(size_t)(j + 1) * (w + 1) + i] - sum[(size_t)j * (w + 1) + i];
		}
	}
	const Real drive = 30.0f / MAP_XY_FACTOR, rate = diggerRate(obj) * 4.0f;		// (a dozer's ~30 units a second)
	std::vector<Real> score((size_t)w * h, -1.0f);
	for (Int j = 0; j < h; ++j) {
		for (Int i = 0; i < w; ++i) {
			const size_t k = (size_t)j * w + i;
			if (!job.mask[k] || fabsf(job.target[k] - cur[k]) <= kDone || benchRoom(job.target, cur, w, h, i, j) < 0.25f) continue;
			const Int a0 = i - wide < 0 ? 0 : i - wide, a1 = i + wide + 1 > w ? w : i + wide + 1;
			const Int b0 = j - wide < 0 ? 0 : j - wide, b1 = j + wide + 1 > h ? h : j + wide + 1;
			const Real earth = sum[(size_t)b1 * (w + 1) + a1] - sum[(size_t)b0 * (w + 1) + a1] - sum[(size_t)b1 * (w + 1) + a0] + sum[(size_t)b0 * (w + 1) + a0];
			const Real dist = sqrtf(((Real)i - pi) * ((Real)i - pi) + ((Real)j - pj) * ((Real)j - pj));
			Real s = (earth > 0.1f ? earth : 0.1f) / (0.7f + dist / drive + earth / rate);
			for (size_t o = 0; o < crew.size(); ++o) {
				if (crew[o] == &d || !crew[o]->hasWaypoint) continue;
				const Real wx = crew[o]->waypoint.x / MAP_XY_FACTOR + oi - job.i0 - i, wy = crew[o]->waypoint.y / MAP_XY_FACTOR + oj - job.j0 - j;
				if (wx * wx + wy * wy < kReach * kReach) s *= 0.3f;
			}
			score[k] = s;
		}
	}
	for (Int tries = 0; tries < 12; ++tries) {
		Real best = 0.0f;
		Int bi = -1, bj = -1;
		for (Int j = 0; j < h; ++j) {
			for (Int i = 0; i < w; ++i) {
				if (score[(size_t)j * w + i] > best) { best = score[(size_t)j * w + i]; bi = i; bj = j; }
			}
		}
		if (bi < 0) return FALSE;
		if (standFor(job, obj, bi, bj, to)) return TRUE;
		for (Int j = bj - 3 < 0 ? 0 : bj - 3; j <= bj + 3 && j < h; ++j) {		// (no way there: somewhere else)
			for (Int i = bi - 3 < 0 ? 0 : bi - 3; i <= bi + 3 && i < w; ++i) score[(size_t)j * w + i] = -1.0f;
		}
	}
	return FALSE;
}

Bool GXTerrainWork::writeBox(const Job &job, const std::vector<Real> &cur, const CellBox &box, Bool paths)
{
	if (box.empty()) return FALSE;
	const Int w = box.i1 - box.i0 + 1, h = box.j1 - box.j0 + 1;
	std::vector<Real> buf((size_t)w * h);
	for (Int j = 0; j < h; ++j) {
		for (Int i = 0; i < w; ++i) buf[(size_t)j * w + i] = cur[(size_t)(box.j0 + j) * job.w + box.i0 + i];
	}
	const std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
	const Bool all = m_host->terrainWrite(job.i0 + box.i0, job.j0 + box.j0, w, h, buf.data(), paths);
	costLog(paths ? "write+paths" : "write", t0, w * h);
	return all;
}

/** What stands on the ground there (not the buildings, nor what flies) - asked BEFORE the ground is moved: it sinks faster
than things fall, and a dozer over it counts as in the air, where it neither drives nor is put down. */
void GXTerrainWork::standing(const Job &job, const CellBox &box, std::vector<Object *> *out) const
{
	if (ThePartitionManager == nullptr || box.empty()) return;
	Real x0, y0, x1, y1;
	cellToWindow(job.i0 + box.i0, job.j0 + box.j0, &x0, &y0);
	cellToWindow(job.i0 + box.i1, job.j0 + box.j1, &x1, &y1);
	Coord3D mid;
	mid.set((x0 + x1) * 0.5f, (y0 + y1) * 0.5f, 0.0f);
	const Real r = sqrtf((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0)) * 0.5f + 2.0f * MAP_XY_FACTOR;
	ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(&mid, r, FROM_CENTER_2D, nullptr);
	MemoryPoolObjectHolder hold(iter);
	for (Object *obj = iter->first(); obj != nullptr; obj = iter->next()) {
		if (isWire(obj)) { out->push_back(obj); continue; }
		if (obj->isKindOf(KINDOF_STRUCTURE) || obj->isKindOf(KINDOF_AIRCRAFT) || obj->isKindOf(KINDOF_PROJECTILE) ||
			obj->isAirborneTarget() || obj->isSignificantlyAboveTerrain()) continue;
		out->push_back(obj);
	}
}

void GXTerrainWork::settle(const std::vector<Object *> &objs)
{
	for (size_t k = 0; k < objs.size(); ++k) {
		if (isWire(objs[k])) { settleWire(objs[k]); continue; }
		Coord3D at = *objs[k]->getPosition();
		const Real z = TheTerrainLogic->getGroundHeight(at.x, at.y);
		if (fabsf(z - at.z) < 0.01f) continue;
		at.z = z;
		objs[k]->setPosition(&at);
	}
}

/** The diggers on it move its cells towards their targets, and lay its wire; TRUE when it is done. */
Bool GXTerrainWork::workJob(Job &job, Real dt, std::vector<Digger *> &crew)
{
	// a road's piece: paid when it is begun (it waits for the money), its bed shaped (below), then its surface laid
	if (job.tool == TOOL_ROAD) {
		if (!roadPay(job)) return FALSE;
		if (job.bedDone) return roadLay(job, dt, crew);
	}
	const size_t cells = (size_t)job.w * job.h;
	std::vector<Real> cur(cells);
	if (!m_host->terrainRead(job.i0, job.j0, job.w, job.h, cur.data())) return FALSE;		// (not streamed in now: it waits)
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	if (!job.started) {
		job.started = TRUE;
		// the trees on it fall (into the ground they are dug from), and by its wire
		if (TheTerrainRenderObject != nullptr) {
			Real x0, y0, x1, y1;
			cellToWindow(job.i0, job.j0, &x0, &y0);
			cellToWindow(job.i0 + job.w - 1, job.j0 + job.h - 1, &x1, &y1);
			Coord3D mid;
			mid.set((x0 + x1) * 0.5f, (y0 + y1) * 0.5f, 0.0f);
			const Real r = sqrtf((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0)) * 0.5f + MAP_XY_FACTOR;
			struct Ctx { const Job *job; Int oi, oj; GXTerrainHost *host; } ctx = { &job, oi, oj, m_host };
			const Int fell = TheTerrainRenderObject->gxToppleTrees(mid, 0.0f, r, [](void *p, Real x, Real y) -> Bool {
				const Ctx *q = (const Ctx *)p;
				const Int i = q->oi + (Int)floorf(x / MAP_XY_FACTOR + 0.5f) - q->job->i0;
				const Int j = q->oj + (Int)floorf(y / MAP_XY_FACTOR + 0.5f) - q->job->j0;
				if (i < 0 || j < 0 || i >= q->job->w || j >= q->job->h) return FALSE;
				if (q->job->mask[(size_t)j * q->job->w + i] == 0) {
					if (q->job->coils.empty() || segDist2(x + (Real)q->oi * MAP_XY_FACTOR, y + (Real)q->oj * MAP_XY_FACTOR,
						q->job->ax, q->job->ay, q->job->bx, q->job->by, nullptr) > 100.0f) return FALSE;
				}
				q->host->terrainTreeFelled(x, y);		// (it stays down when its chunk comes again)
				return TRUE;
			}, &ctx);
			if (fell > 0) log("earthworks: job %d felled %d trees", job.id, fell);
		}
		// a road's bed: what a building clears (fences, shrubs) goes off it
		if (job.tool == TOOL_ROAD && ThePartitionManager != nullptr) {
			Real x0, y0, x1, y1;
			cellToWindow(job.i0, job.j0, &x0, &y0);
			cellToWindow(job.i0 + job.w - 1, job.j0 + job.h - 1, &x1, &y1);
			Coord3D mid;
			mid.set((x0 + x1) * 0.5f, (y0 + y1) * 0.5f, 0.0f);
			const Real r = sqrtf((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0)) * 0.5f;
			ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(&mid, r, FROM_CENTER_2D, nullptr);
			MemoryPoolObjectHolder hold(iter);
			Int cleared = 0;
			for (Object *obj = iter->first(); obj != nullptr; obj = iter->next()) {
				if (!obj->isKindOf(KINDOF_CLEARED_BY_BUILD) || obj->isEffectivelyDead()) continue;
				const Coord3D *op = obj->getPosition();
				const Int i = oi + (Int)floorf(op->x / MAP_XY_FACTOR + 0.5f) - job.i0, j = oj + (Int)floorf(op->y / MAP_XY_FACTOR + 0.5f) - job.j0;
				if (i < 0 || j < 0 || i >= job.w || j >= job.h || job.mask[(size_t)j * job.w + i] == 0) continue;
				TheGameLogic->destroyObject(obj);
				++cleared;
			}
			if (cleared > 0) log("roads: piece %d cleared %d things off its bed", job.piece, cleared);
		}
	}
	const UnsignedInt frame = TheGameLogic->getFrame();
	std::vector<CellBox> boxes;				// what each of them moved now
	for (size_t c = 0; c < crew.size(); ++c) {
		Digger &d = *crew[c];
		Object *obj = TheGameLogic->findObjectByID(d.id);
		if (obj == nullptr) continue;
		AIUpdateInterface *ai = obj->getAIUpdateInterface();
		const Coord3D *p = obj->getPosition();
		const Int pi = oi + (Int)floorf(p->x / MAP_XY_FACTOR + 0.5f) - job.i0, pj = oj + (Int)floorf(p->y / MAP_XY_FACTOR + 0.5f) - job.j0;
		// how far from the job's cells it is
		const Int ex = pi < 0 ? -pi : pi >= job.w ? pi - job.w + 1 : 0, ey = pj < 0 ? -pj : pj >= job.h ? pj - job.h + 1 : 0;
		const Real away = sqrtf((Real)(ex * ex + ey * ey));
		Bool worked = FALSE;
		const Bool still = frame > d.stillSince + 2 * LOGICFRAMES_PER_SECOND;		// (no nearer for two seconds: tick())
		if (!job.bedDone) {
			const Real budget = diggerRate(obj) * dt;
			CellBox box;
			worked = digAt(job, cur, pi, pj, budget, &box) > 0.5f;
			if (worked) d.stillSince = frame;
			else if (still) {
				// nothing in its reach and no way on (a cliff, a crowd): the nearest cells from where it stands - the way opens
				// before it
				Int bi = 0, bj = 0;
				if (away <= kFarMost) {
					if (nearestWork(job, cur, pi, pj, &bi, &bj)) worked = digAt(job, cur, bi, bj, budget, &box) > 0.0f;
				} else if (frame >= m_awaySaid) {
					m_awaySaid = frame + 10 * LOGICFRAMES_PER_SECOND;
					notice(L"IT CANNOT GET THERE - START NEARER TO IT");
				}
			}
			if (!box.empty()) boxes.push_back(box);
		}
		// on to its next place: once it has nothing within its reach, or stands (its last order given time to find its way)
		if (ai == nullptr || frame < d.pickAt || (d.hasWaypoint && frame < d.orderedFrame + LOGICFRAMES_PER_SECOND)) continue;
		if (ai->isMoving() && !(still && !worked)) {
			if (worked || job.bedDone) continue;
			// (on its way: is there still something to do there?)
			const Int wi = oi + (Int)floorf(d.waypoint.x / MAP_XY_FACTOR + 0.5f) - job.i0, wj = oj + (Int)floorf(d.waypoint.y / MAP_XY_FACTOR + 0.5f) - job.j0;
			Bool some = FALSE;
			for (Int j = wj - 5 < 0 ? 0 : wj - 5; j <= wj + 5 && j < job.h && !some; ++j) {
				for (Int i = wi - 5 < 0 ? 0 : wi - 5; i <= wi + 5 && i < job.w && !some; ++i) {
					const size_t k = (size_t)j * job.w + i;
					some = job.mask[k] && fabsf(job.target[k] - cur[k]) > kDone;
				}
			}
			if (some) continue;
		}
		d.pickAt = frame + LOGICFRAMES_PER_SECOND / 3;
		Coord3D to;
		Bool found = FALSE;
		if (!job.bedDone) {
			found = pickSpot(job, cur, crew, d, obj, &to);
			if (!found) {
				// (nowhere it can drive to: towards the nearest all the same, now and then - the pathfinder brings it as near as it goes)
				Int bi = 0, bj = 0;
				if ((d.hasWaypoint && (away <= kReach || frame < d.orderedFrame + 3 * LOGICFRAMES_PER_SECOND)) || !nearestWork(job, cur, pi, pj, &bi, &bj)) continue;
				cellToWindow(job.i0 + bi, job.j0 + bj, &to.x, &to.y);
			}
		} else {
			// the wire's: beside the nearest coil still to lay, not where another of them is going
			const Real ax = p->x + (Real)oi * MAP_XY_FACTOR, ay = p->y + (Real)oj * MAP_XY_FACTOR;
			Real best = 1.0e30f, dist = 0.0f;
			const Coil *next = nullptr;
			for (size_t k = 0; k < job.coils.size(); ++k) {
				const Coil &q = job.coils[k];
				if (q.laid) continue;
				const Real r = sqrtf((q.x - ax) * (q.x - ax) + (q.y - ay) * (q.y - ay));
				Real s = r;
				for (size_t o = 0; o < crew.size(); ++o) {
					if (crew[o] == &d || !crew[o]->hasWaypoint) continue;
					const Real wx = crew[o]->waypoint.x + (Real)oi * MAP_XY_FACTOR - q.x, wy = crew[o]->waypoint.y + (Real)oj * MAP_XY_FACTOR - q.y;
					if (wx * wx + wy * wy < 70.0f * 70.0f) s += 300.0f;
				}
				if (s < best) { best = s; dist = r; next = &q; }
			}
			if (next == nullptr || (d.hasWaypoint && dist < kCoilReach - 10.0f)) continue;
			found = standBeside(job, obj, next->x, next->y, &to);
			if (!found) {
				if (d.hasWaypoint && frame < d.orderedFrame + 3 * LOGICFRAMES_PER_SECOND) continue;
				to.x = next->x - (Real)oi * MAP_XY_FACTOR;
				to.y = next->y - (Real)oj * MAP_XY_FACTOR;
			}
		}
		// (there already: it works on. Its first order is given all the same - one of the player's after it is told by that)
		if (d.hasWaypoint && found && (to.x - p->x) * (to.x - p->x) + (to.y - p->y) * (to.y - p->y) < 15.0f * 15.0f) continue;
		to.z = TheTerrainLogic->getGroundHeight(to.x, to.y);
		ai->aiMoveToPosition(&to, CMD_FROM_AI);
		d.waypoint = to;
		d.hasWaypoint = TRUE;
		d.orderedFrame = frame;
	}
	++job.ticks;
	if (!job.bedDone) {
		// what is left, and done?
		Real left = 0.0f, worst = 0.0f;
		for (size_t k = 0; k < cells; ++k) {
			if (!job.mask[k]) continue;
			const Real a = fabsf(job.target[k] - cur[k]);
			left += a;
			worst = a > worst ? a : worst;
		}
		job.left = left;
		// (the last crumbs, strewn over it, at once: nobody drives round for them)
		const Bool earthDone = worst <= kDone || (!boxes.empty() && worst < 3.0f && left < job.total * 0.015f);
		CellBox now;
		for (size_t b = 0; b < boxes.size(); ++b) now.add(boxes[b]);
		if (earthDone && job.total > 0.0f) {
			// exactly its shape, every cell (a road's bed is its profile, a platform flat)
			for (size_t k = 0; k < cells; ++k) {
				if (job.mask[k]) cur[k] = job.target[k];
			}
			now.add(0, 0);
			now.add(job.w - 1, job.h - 1);
			job.left = 0.0f;
		}
		job.dirty.add(now);
		const Bool paths = earthDone || job.ticks % kPathTicks == 0;
		if (!now.empty() || (paths && !job.dirty.empty())) {
			// what stands there stays on the ground
			std::vector<Object *> objs;
			if (earthDone) standing(job, now, &objs);
			else for (size_t b = 0; b < boxes.size(); ++b) standing(job, boxes[b], &objs);
			// the pathfinder's cells: every few ticks, and at the end
			if (paths) { writeBox(job, cur, job.dirty, TRUE); job.dirty = CellBox(); }
			else for (size_t b = 0; b < boxes.size(); ++b) writeBox(job, cur, boxes[b], FALSE);
			settle(objs);
		}
		if (earthDone) {
			if (job.total > 0.0f) {
				const std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
				// (a road's bed: the roads over it kept - its own is laid on it next)
				m_host->terrainFinish(job.i0, job.j0, job.w, job.h, job.mask.data(), job.tool != TOOL_ROAD, job.tool != TOOL_ROAD);
				costLog("finish", t0, job.w * job.h);
			}
			log("earthworks: job %d done (%s, %d ticks)", job.id, toolName(job.tool), job.ticks);
			job.bedDone = TRUE;
			for (size_t c = 0; c < crew.size(); ++c) crew[c]->hasWaypoint = FALSE;		// (on to laying its surface, its wire)
			if (job.tool == TOOL_ROAD) return FALSE;
		}
	}
	const Bool wired = wireWork(job, cur, crew);
	if (!job.bedDone || !wired) return FALSE;
	notice(job.tool == TOOL_LEVEL ? L"THE GROUND IS LEVEL" : job.tool == TOOL_RAMP ? L"THE RAMP IS DONE" :
		job.tool == TOOL_DIG ? L"THE TRENCH IS DUG" : job.total > 0.0f ? L"THE WALL STANDS" : L"THE WIRE IS LAID");
	return TRUE;
}

// ------------------------------------------------------------------------------------------------ the barbed wire
// (12/12/2026, the owner: "a barbed-wire fence ... built at the same time as the wall; at height 0 it lies on the ground,
// once I raise it it is raised with the ground - then not even tanks get through"). Coils 7.6 m long, two things of
// worldserver/structures.ini: EARTH_Wire - a fence to the pathfinder (what crushes fences goes over it and flattens it);
// EARTH_WireWall - a structure to it, in nobody's way but everyone's. Laid by the WALL tool's crew along its line, each
// paid when it is laid; the ground that rises under one takes it up. The player's own, kept as its units are when the
// window leaves them (GXWorldStream: parked).

Bool GXTerrainWork::isWireName(const char *tmpl)
{
	return tmpl != nullptr && strncmp(tmpl, "EARTH_Wire", 10) == 0;
}

Bool GXTerrainWork::isWire(const Object *obj)
{
	return obj != nullptr && obj->getTemplate() != nullptr && isWireName(obj->getTemplate()->getName().str());
}

/** A coil onto the ground as it is now, along its slope (its heading kept). */
void GXTerrainWork::settleWire(Object *obj)
{
	if (obj == nullptr || TheTerrainLogic == nullptr) return;
	const Coord3D p = *obj->getPosition();
	const Real angle = obj->getOrientation(), c = cosf(angle), s = sinf(angle), half = 14.0f;
	const Real z0 = TheTerrainLogic->getGroundHeight(p.x - c * half, p.y - s * half), z1 = TheTerrainLogic->getGroundHeight(p.x + c * half, p.y + s * half);
	Real slope = (z1 - z0) / (2.0f * half);
	slope = slope > 1.0f ? 1.0f : slope < -1.0f ? -1.0f : slope;
	const Real z = 0.5f * TheTerrainLogic->getGroundHeight(p.x, p.y) + 0.25f * (z0 + z1);		// (between its middle and its ends)
	const Real cp = 1.0f / sqrtf(1.0f + slope * slope), sp = slope * cp;
	const Matrix3D *now = obj->getTransformMatrix();
	if (fabsf(z - p.z) < 0.02f && fabsf(now->Get_X_Vector().Z - sp) < 0.005f) return;
	Matrix3D m;
	m.Set(c * cp, -s, -c * sp, p.x,
		s * cp, c, -s * sp, p.y,
		sp, 0.0f, cp, z);
	obj->setTransformMatrix(&m);
}

Real GXTerrainWork::paramLo(Tool tool, Bool wire) const
{
	return tool == TOOL_WALL && wire ? 0.0f : kParamLo[tool];		// (no height: the wire alone, on the ground)
}

/** The coils of a WALL job along its line, end to end. */
void GXTerrainWork::planWire(Job *job) const
{
	const Real dx = job->bx - job->ax, dy = job->by - job->ay, len = sqrtf(dx * dx + dy * dy);
	if (len < 1.0f) return;
	Int n = (Int)ceilf((len - 3.0f) / kCoilStep);
	n = n < 1 ? 1 : n;
	job->wireAngle = atan2f(dy, dx);
	for (Int k = 0; k < n; ++k) {
		Coil c;
		const Real t = ((Real)k + 0.5f) / (Real)n;
		c.x = job->ax + dx * t;
		c.y = job->ay + dy * t;
		c.laid = FALSE;
		c.blocked = 0;
		job->coils.push_back(c);
	}
}

/** The crew lays the wire of a wall's job: a coil where one of them is, once the wall under it stands half its height - the
rest of its way up it rides. Each paid as it is laid; without the money it waits. */
Bool GXTerrainWork::wireWork(Job &job, const std::vector<Real> &cur, std::vector<Digger *> &crew)
{
	Bool any = FALSE;
	for (size_t k = 0; k < job.coils.size() && !any; ++k) any = !job.coils[k].laid;
	if (!any) return TRUE;
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	const UnsignedInt frame = TheGameLogic->getFrame();
	const Bool raised = job.param >= kWireRaised;
	for (size_t c = 0; c < crew.size(); ++c) {
		Digger &d = *crew[c];
		Object *obj = TheGameLogic->findObjectByID(d.id);
		if (obj == nullptr || frame < d.coilAt) continue;
		const Real ax = obj->getPosition()->x + (Real)oi * MAP_XY_FACTOR, ay = obj->getPosition()->y + (Real)oj * MAP_XY_FACTOR;
		// (it can get no nearer: from where it stands)
		const Real reach = job.bedDone && frame > d.stillSince + 2 * LOGICFRAMES_PER_SECOND ? kFarMost * MAP_XY_FACTOR : kCoilReach;
		Coil *best = nullptr;
		Real bestD = reach * reach;
		for (size_t k = 0; k < job.coils.size(); ++k) {
			Coil &q = job.coils[k];
			const Real r = (q.x - ax) * (q.x - ax) + (q.y - ay) * (q.y - ay);
			if (q.laid || r >= bestD || !coilReady(job, cur, q)) continue;
			// (a unit on its place is given a while to leave it)
			if (coilBlocked(q.x, q.y, job.wireAngle)) {
				if (q.blocked == 0) q.blocked = frame;
				if (frame < q.blocked + 12 * LOGICFRAMES_PER_SECOND) continue;
			}
			best = &q;
			bestD = r;
		}
		if (best == nullptr) continue;
		// the same there already: it is one of these. The other kind (a wall raised where wire lay on the ground): taken up, its
		// price counted
		if (findCoil(best->x, best->y, job.wireAngle, 6.0f, raised) == nullptr) {
			if (!takeCoils(best->x, best->y, job.wireAngle, !raised) && !wirePay()) { job.waiting = TRUE; return FALSE; }
			layCoil(best->x, best->y, job.wireAngle, raised);
			d.coilAt = frame + (obj->isKindOf(KINDOF_INFANTRY) ? 2 * LOGICFRAMES_PER_SECOND : 3 * LOGICFRAMES_PER_SECOND / 4);
		}
		best->laid = TRUE;
		d.stillSince = frame;
		job.waiting = FALSE;
	}
	for (size_t k = 0; k < job.coils.size(); ++k) if (!job.coils[k].laid) return FALSE;
	return TRUE;
}

/** The wall under a coil is half its height (no wall: at once). */
Bool GXTerrainWork::coilReady(const Job &job, const std::vector<Real> &cur, const Coil &coil) const
{
	if (job.bedDone || job.total <= 0.0f) return TRUE;
	const Int ci = (Int)floorf(coil.x / MAP_XY_FACTOR + 0.5f) - job.i0, cj = (Int)floorf(coil.y / MAP_XY_FACTOR + 0.5f) - job.j0;
	const Real ux = cosf(job.wireAngle) * 10.0f, uy = sinf(job.wireAngle) * 10.0f;
	Real left = 0.0f;
	Int n = 0;
	for (Int j = cj - 2 < 0 ? 0 : cj - 2; j <= cj + 2 && j < job.h; ++j) {
		for (Int i = ci - 2 < 0 ? 0 : ci - 2; i <= ci + 2 && i < job.w; ++i) {
			const Real x = (Real)(job.i0 + i) * MAP_XY_FACTOR, y = (Real)(job.j0 + j) * MAP_XY_FACTOR;
			if (segDist2(x, y, coil.x - ux, coil.y - uy, coil.x + ux, coil.y + uy, nullptr) > 64.0f) continue;
			const size_t k = (size_t)j * job.w + i;
			left += fabsf(job.target[k] - cur[k]);
			++n;
		}
	}
	return n == 0 || left / (Real)n <= job.param * 0.5f;
}

/** Something that moves by itself stands where a coil goes (it would be shut in it). */
Bool GXTerrainWork::coilBlocked(Real ax, Real ay, Real angle) const
{
	if (ThePartitionManager == nullptr) return FALSE;
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	Coord3D at;
	at.set(ax - (Real)oi * MAP_XY_FACTOR, ay - (Real)oj * MAP_XY_FACTOR, 0.0f);
	const Real c = cosf(angle), s = sinf(angle);
	ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(&at, 40.0f, FROM_CENTER_2D, nullptr);
	MemoryPoolObjectHolder hold(iter);
	for (Object *obj = iter->first(); obj != nullptr; obj = iter->next()) {
		if (obj->getAIUpdateInterface() == nullptr || obj->isEffectivelyDead() || obj->isContained() || obj->isKindOf(KINDOF_STRUCTURE) ||
			obj->isKindOf(KINDOF_IMMOBILE) || obj->isKindOf(KINDOF_AIRCRAFT) || obj->isAirborneTarget()) continue;
		const GeometryInfo &g = obj->getGeometryInfo();
		const Real dx = obj->getPosition()->x - at.x, dy = obj->getPosition()->y - at.y;
		const Real r = g.getGeomType() == GEOMETRY_BOX ? g.getMinorRadius() : g.getMajorRadius();
		if (fabsf(dx * c + dy * s) < 15.0f + r && fabsf(dy * c - dx * s) < 5.0f + r) return TRUE;
	}
	return FALSE;
}

/** No building on the line a-b, a few units either side of it. */
Bool GXTerrainWork::lineClear(Real ax, Real ay, Real bx, Real by) const
{
	if (ThePartitionManager == nullptr) return TRUE;
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	const Real ox = (Real)oi * MAP_XY_FACTOR, oy = (Real)oj * MAP_XY_FACTOR;
	const Real dx = bx - ax, dy = by - ay, len = sqrtf(dx * dx + dy * dy);
	Coord3D mid;
	mid.set((ax + bx) * 0.5f - ox, (ay + by) * 0.5f - oy, 0.0f);
	ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(&mid, len * 0.5f + 160.0f, FROM_CENTER_2D, nullptr);
	MemoryPoolObjectHolder hold(iter);
	const Int steps = 1 + (Int)(len / 5.0f);
	for (Object *obj = iter->first(); obj != nullptr; obj = iter->next()) {
		if (!obj->isKindOf(KINDOF_STRUCTURE) || obj->isEffectivelyDead() || isWire(obj)) continue;
		const GeometryInfo &g = obj->getGeometryInfo();
		const Real c = cosf(obj->getOrientation()), s = sinf(obj->getOrientation());
		const Real major = g.getMajorRadius() + 4.0f, minor = g.getMinorRadius() + 4.0f;
		const Bool isBox = g.getGeomType() == GEOMETRY_BOX;
		const Coord3D *p = obj->getPosition();
		for (Int k = 0; k <= steps; ++k) {
			const Real t = (Real)k / (Real)steps;
			const Real x = ax + dx * t - ox - p->x, y = ay + dy * t - oy - p->y;
			if (isBox ? fabsf(x * c + y * s) < major && fabsf(y * c - x * s) < minor : x * x + y * y < major * major) return FALSE;
		}
	}
	return TRUE;
}

/** A coil of that kind lying there along the same line (absolute units; `along`: how far off its middle may be). */
Object *GXTerrainWork::findCoil(Real ax, Real ay, Real angle, Real along, Bool raised) const
{
	const ThingTemplate *tmpl = m_wire[raised ? 1 : 0];
	if (tmpl == nullptr || ThePartitionManager == nullptr) return nullptr;
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	Coord3D at;
	at.set(ax - (Real)oi * MAP_XY_FACTOR, ay - (Real)oj * MAP_XY_FACTOR, 0.0f);
	const Real c = cosf(angle), s = sinf(angle);
	ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(&at, along + 12.0f, FROM_CENTER_2D, nullptr);
	MemoryPoolObjectHolder hold(iter);
	for (Object *obj = iter->first(); obj != nullptr; obj = iter->next()) {
		if (!isWire(obj) || obj->isDestroyed() || obj->isEffectivelyDead() || obj->getTemplate()->getName() != tmpl->getName()) continue;
		const Real dx = obj->getPosition()->x - at.x, dy = obj->getPosition()->y - at.y;
		if (fabsf(dx * c + dy * s) > along || fabsf(dy * c - dx * s) > 8.0f) continue;
		// (within 20 degrees of it, either way round)
		const Real oc = cosf(obj->getOrientation()), os = sinf(obj->getOrientation());
		if (fabsf(oc * c + os * s) > 0.94f) return obj;
	}
	return nullptr;
}

Bool GXTerrainWork::takeCoils(Real ax, Real ay, Real angle, Bool raised)
{
	Bool any = FALSE;
	for (Object *obj = findCoil(ax, ay, angle, 16.0f, raised); obj != nullptr; obj = findCoil(ax, ay, angle, 16.0f, raised)) {
		// (its cells free now: the new one's go there before it leaves the list at the frame's end)
		if (TheAI != nullptr && TheAI->pathfinder() != nullptr) TheAI->pathfinder()->removeObjectFromPathfindMap(obj);
		TheGameLogic->destroyObject(obj);
		if (!obj->isDestroyed()) break;
		any = TRUE;
	}
	return any;
}

Bool GXTerrainWork::wirePay()
{
	Player *me = ThePlayerList != nullptr ? ThePlayerList->getLocalPlayer() : nullptr;
	Money *money = me != nullptr ? me->getMoney() : nullptr;
	if (money == nullptr) return FALSE;
	if (money->countMoney() >= kCoilCost) return money->withdraw(kCoilCost, FALSE) >= kCoilCost;
	const UnsignedInt frame = TheGameLogic->getFrame();
	if (frame >= m_roadWaitSaid) {
		m_roadWaitSaid = frame + 10 * LOGICFRAMES_PER_SECOND;
		wchar_t t[96];
		swprintf(t, 96, L"NOT ENOUGH MONEY FOR BARBED WIRE ($%u A COIL)", kCoilCost);
		notice(t);
		if (TheEva != nullptr) TheEva->setShouldPlay(EVA_InsufficientFunds);
	}
	return FALSE;
}

/** A coil put down (absolute units), the player's. */
Bool GXTerrainWork::layCoil(Real ax, Real ay, Real angle, Bool raised)
{
	const ThingTemplate *tmpl = m_wire[raised ? 1 : 0];
	Player *me = ThePlayerList != nullptr ? ThePlayerList->getLocalPlayer() : nullptr;
	if (tmpl == nullptr || me == nullptr || TheThingFactory == nullptr || TheTerrainLogic == nullptr) return FALSE;
	Object *obj = TheThingFactory->newObject(tmpl, me->getDefaultTeam());
	if (obj == nullptr) return FALSE;
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	Coord3D at;
	at.x = ax - (Real)oi * MAP_XY_FACTOR;
	at.y = ay - (Real)oj * MAP_XY_FACTOR;
	at.z = TheTerrainLogic->getGroundHeight(at.x, at.y);
	obj->setOrientation(angle);
	obj->setPosition(&at);
	settleWire(obj);
	for (BehaviorModule **mod = obj->getBehaviorModules(); *mod; ++mod) {
		CreateModuleInterface *create = (*mod)->getCreate();
		if (create != nullptr) create->onBuildComplete();
	}
	if (TheAI != nullptr && TheAI->pathfinder() != nullptr) TheAI->pathfinder()->addObjectToPathfindMap(obj);
	return TRUE;
}

/** The blade's WALL with wire: a coil each time the end of the line behind the dozer has come a coil on; let go: the rest. */
void GXTerrainWork::bladeWire(const Object *dozer, Bool cutting)
{
	if (m_host == nullptr) return;
	if (!cutting || dozer == nullptr) {
		if (m_bladeWiring) {
			m_bladeWiring = FALSE;
			const Real dx = m_bladeWireEndX - m_bladeWireX, dy = m_bladeWireEndY - m_bladeWireY;
			if (dx * dx + dy * dy >= 12.0f * 12.0f) bladeCoil(m_bladeWireX, m_bladeWireY, m_bladeWireEndX, m_bladeWireEndY);
		}
		return;
	}
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	Coord3D a, b;
	Real reach;
	bladeLine(dozer, &a, &b, &reach);
	const Real x = a.x + (Real)oi * MAP_XY_FACTOR, y = a.y + (Real)oj * MAP_XY_FACTOR;
	const Real d = sqrtf((x - m_bladeWireX) * (x - m_bladeWireX) + (y - m_bladeWireY) * (y - m_bladeWireY));
	if (!m_bladeWiring || d > 3.0f * kCoilStep) {		// (begun, or the dozer was moved)
		m_bladeWiring = TRUE;
		m_bladeWireX = m_bladeWireEndX = x;
		m_bladeWireY = m_bladeWireEndY = y;
		return;
	}
	m_bladeWireEndX = x;
	m_bladeWireEndY = y;
	if (d < kCoilStep) return;
	bladeCoil(m_bladeWireX, m_bladeWireY, x, y);
}

/** The blade's next coil, from (x0, y0) to (x1, y1) (absolute units); the line goes on from its end. */
void GXTerrainWork::bladeCoil(Real x0, Real y0, Real x1, Real y1)
{
	const Real dx = x1 - x0, dy = y1 - y0, len = sqrtf(dx * dx + dy * dy);
	if (len < 1.0f) return;
	const Real mx = (x0 + x1) * 0.5f, my = (y0 + y1) * 0.5f, angle = atan2f(dy, dx);
	const Bool raised = m_bladeParam[TOOL_WALL] >= kWireRaised;
	m_bladeWireX = x1;
	m_bladeWireY = y1;
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	const Real ox = (Real)oi * MAP_XY_FACTOR, oy = (Real)oj * MAP_XY_FACTOR;
	if (TheTerrainLogic->isUnderwater(mx - ox, my - oy) || !lineClear(x0, y0, x1, y1)) return;
	// (driven here before: that coil stays, the line goes on from its end)
	const Object *there = findCoil(mx, my, angle, 14.5f, raised);
	if (there != nullptr) {
		const Real ex = there->getPosition()->x + ox + dx / len * kCoilStep * 0.5f, ey = there->getPosition()->y + oy + dy / len * kCoilStep * 0.5f;
		if ((ex - x0) * dx + (ey - y0) * dy > 0.0f) { m_bladeWireX = ex; m_bladeWireY = ey; }
		return;
	}
	if (!takeCoils(mx, my, angle, !raised) && !wirePay()) return;
	layCoil(mx, my, angle, raised);
}

// ------------------------------------------------------------------------------------------------ the blade (V)
// A dozer played as one unit DRAWS with its blade as it drives (6/12/2026, the owner: the free blade that cut and pushed
// a load "only destroys the ground, nothing useful can be shaped"). R picks its tool: UP (nothing), LEVEL, DIG, WALL.
//  - LEVEL: where it drives, a flat strip at the mark (the ground under its tracks WHEN THE BUTTON GOES DOWN - 12/12/2026,
//    the owner: "level from the point I click"; Q / E: half a metre higher or lower a press), its sides eased into the
//    land - driven once: a road, to and fro: a pad.
//  - DIG / WALL: a trench (Q / E: its depth) or a wall (its height; from ~2.5 m a cliff nothing drives over) laid along
//    its LEFT side, so it drives beside what it makes, not into it or onto it.
//  - RAMP (6/12/2026, the owner: "a passage where the hill is steep") and ROAD's bed: a height line laid along its track
//    (12/12/2026, the owner: "ascend, descend and flat", "a road made steeper downwards comes out in steps"). It begins at
//    the ground where the button goes down and goes on with the dozer: ALONG THE LAND, no steeper than 20 % (ROAD 12 %), or
//    at the slope set - Q up, E down (RAMP 5 % a press, ROAD 2 %), F flat, F again along the land. The slope turns little by
//    little, so the line has no corners; the ground is cut and filled to the line, not to the height the dozer happens to
//    stand at (that made the steps).
// Every cell it touches keeps its first height: driven over again, the same shape, never deeper or higher.
namespace
{
const Real kLevelHalf = 16.0f, kLevelFeather = 30.0f;	///< LEVEL's strip: its flat half width, its eased sides
const Real kBladeStep = 2.0f;							///< Q / E: half a metre
const Real kBladeRate = 3.0f;							///< a cell's change at most a pass (every 2 frames: ~1.5 m a second)
const UnsignedInt kBladeFlush = 2 * LOGICFRAMES_PER_SECOND;	///< the pathfinder and the dirt: every 2 s
const Real kLandGrade[] = { 0.0f, 0.0f, 0.20f, 0.0f, 0.0f, 0.12f };	///< RAMP, ROAD along the land: no steeper
const Real kGradeTurn[] = { 0.0f, 0.0f, 0.005f, 0.0f, 0.0f, 0.0025f };	///< how fast the slope turns, a unit driven (ROAD: 10 % in 10 m)
const Real kTrackStep = 4.0f;						///< the height line's points: a metre apart
const size_t kTrackMost = 400;					///< ... so many kept (400 m)
const Real kSideMost = 60.0f;						///< a deep cut's sides at most so much wider
const wchar_t *const kBladeName[] = { L"UP", L"LEVEL", L"RAMP", L"DIG", L"WALL", L"ROAD" };
}

/** Where the blade's tool works: the line it lays along (window units), and its reach either side. */
void GXTerrainWork::bladeLine(const Object *dozer, Coord3D *from, Coord3D *to, Real *reach) const
{
	const Coord3D *p = dozer->getPosition();
	const Real a = dozer->getOrientation(), fx = cosf(a), fy = sinf(a);
	const Real ahead = dozer->getGeometryInfo().getMajorRadius() + 4.0f;
	const Real wf = bladeWidth(), dgHalf = kDigHalf * wf, wlHalf = kWallHalf * wf, lvHalf = kLevelHalf * wf;
	Real side = 0.0f;
	if (m_bladeTool == TOOL_DIG || m_bladeTool == TOOL_WALL) {		// (beside it, on its left)
		const Real half = dozer->getGeometryInfo().getMinorRadius();
		side = (half < 10.0f ? 10.0f : half) + (m_bladeTool == TOOL_DIG ? dgHalf + 16.0f * wf : wlHalf) + 4.0f;
	}
	const Real lx = -fy * side, ly = fx * side;
	// (LEVEL, RAMP: from its middle to its blade; beside it: from its back to its front)
	const Bool under = m_bladeTool == TOOL_LEVEL || m_bladeTool == TOOL_RAMP || m_bladeTool == TOOL_ROAD;
	const Real back = under ? 0.0f : -ahead;
	from->set(p->x + fx * back + lx, p->y + fy * back + ly, p->z);
	to->set(p->x + fx * ahead + lx, p->y + fy * ahead + ly, p->z);
	const Real wider = m_bladeDeep * 1.5f < kSideMost ? m_bladeDeep * 1.5f : kSideMost;
	*reach = m_bladeTool == TOOL_ROAD ? m_roadBedHalf * wf + kLevelFeather + wider : m_bladeTool == TOOL_RAMP ? lvHalf + kLevelFeather + wider :
		under ? lvHalf + kLevelFeather : m_bladeTool == TOOL_DIG ? dgHalf + 16.0f * wf : wlHalf;
}

/** The button goes down: LEVEL's mark, the height line's beginning - the ground under the tracks, its slope there. */
void GXTerrainWork::bladeBegin(const Object *dozer)
{
	const Coord3D *p = dozer->getPosition();
	const Real fx = cosf(dozer->getOrientation()), fy = sinf(dozer->getOrientation());
	m_bladeRun = TRUE;
	m_bladeCut = FALSE;
	m_bladeDeep = 0.0f;
	m_bladeRef = m_bladeZ = TheTerrainLogic->getGroundHeight(p->x, p->y);
	m_bladeSlope = (TheTerrainLogic->getGroundHeight(p->x + fx * 15.0f, p->y + fy * 15.0f) -
		TheTerrainLogic->getGroundHeight(p->x - fx * 15.0f, p->y - fy * 15.0f)) / 30.0f;
	const Real most = (kParamHi[m_bladeTool] > 0.0f ? kParamHi[m_bladeTool] : 20.0f) * 0.01f;
	m_bladeSlope = m_bladeSlope > most ? most : m_bladeSlope < -most ? -most : m_bladeSlope;
	if (m_bladeTool != TOOL_DIG && m_bladeTool != TOOL_WALL) m_bladeOrig.clear();		// (its shape from the ground as it is now)
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	m_bladeTrack.clear();
	m_bladeTrack.push_back(p->x + (Real)oi * MAP_XY_FACTOR);
	m_bladeTrack.push_back(p->y + (Real)oj * MAP_XY_FACTOR);
	m_bladeTrack.push_back(m_bladeZ);
}

/** The slope RAMP or ROAD should have now: the one set, or towards the land farther on than its blade reaches. */
Real GXTerrainWork::bladeGrade(const Object *dozer) const
{
	if (!m_bladeLand[m_bladeTool]) return m_bladeParam[m_bladeTool] * 0.01f;
	Coord3D a, b;
	Real reach = 0.0f;
	bladeLine(dozer, &a, &b, &reach);
	const Real fx = cosf(dozer->getOrientation()), fy = sinf(dozer->getOrientation());
	const Real half = (m_bladeTool == TOOL_ROAD ? m_roadBedHalf : kLevelHalf) * bladeWidth();
	const Real ahead = sqrtf((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y)) + reach + 10.0f;
	Real sum = 0.0f;
	for (Int k = 0; k < 3; ++k) {
		const Real l = ahead + (Real)k * 20.0f;
		for (Int s = -1; s <= 1; ++s) sum += TheTerrainLogic->getGroundHeight(a.x + fx * l - fy * half * (Real)s, a.y + fy * l + fx * half * (Real)s);
	}
	const Real want = (sum / 9.0f - m_bladeZ) / (ahead + 20.0f), most = kLandGrade[m_bladeTool];
	return want > most ? most : want < -most ? -most : want;
}

Bool GXTerrainWork::bladeAdvance(const Object *dozer, const Coord3D &p)
{
	if (m_bladeTrack.size() < 3) return FALSE;
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	const Real ax = p.x + (Real)oi * MAP_XY_FACTOR, ay = p.y + (Real)oj * MAP_XY_FACTOR;
	const size_t n = m_bladeTrack.size();
	const Real dx = ax - m_bladeTrack[n - 3], dy = ay - m_bladeTrack[n - 2];
	const Real ds = dx * cosf(dozer->getOrientation()) + dy * sinf(dozer->getOrientation());
	if (dx * dx + dy * dy > 80.0f * 80.0f) { m_bladeRun = FALSE; return FALSE; }		// (backed up and gone another way: begun anew)
	if (ds <= 0.0f) return FALSE;		// (backing up, or not yet past where it was)
	if (ds >= kTrackStep) {
		const Real turn = kGradeTurn[m_bladeTool] * ds, d = bladeGrade(dozer) - m_bladeSlope;
		const Real z = m_bladeTrack[n - 1];
		m_bladeSlope += d > turn ? turn : d < -turn ? -turn : d;
		m_bladeZ = z + m_bladeSlope * ds;
		m_bladeTrack.push_back(ax);
		m_bladeTrack.push_back(ay);
		m_bladeTrack.push_back(m_bladeZ);
		if (m_bladeTrack.size() > 3 * kTrackMost) m_bladeTrack.erase(m_bladeTrack.begin(), m_bladeTrack.begin() + 3 * (kTrackMost / 4));
	} else {
		m_bladeZ = m_bladeTrack[n - 1] + m_bladeSlope * ds;
	}
	return TRUE;
}

/** The height line at the point of it nearest absolute (ax, ay); `behind`: how far before its beginning that is (0: not). */
Real GXTerrainWork::trackZ(Real ax, Real ay, Real *behind) const
{
	const size_t n = m_bladeTrack.size() / 3;
	if (behind != nullptr) *behind = 0.0f;
	if (n == 0) return m_bladeZ;
	const Real *t = m_bladeTrack.data();
	Real best = 1.0e30f, z = t[2], at = 0.0f;
	size_t seg = 0;
	// (the blade asks for every cell behind it, each time it cuts: the line's last 50 m are all it reaches)
	const size_t first = behind != nullptr && n > 50 ? n - 50 : 0;
	for (size_t k = n > 1 ? n - 1 : 0; k-- > first;) {		// (the newest first: the same distance - the later wins)
		Real u = 0.0f;
		const Real d2 = segDist2(ax, ay, t[3 * k], t[3 * k + 1], t[3 * k + 3], t[3 * k + 4], &u);
		if (d2 < best) { best = d2; seg = k; at = u; z = t[3 * k + 2] + (t[3 * k + 5] - t[3 * k + 2]) * u; }
	}
	if (behind != nullptr && (n == 1 || (first == 0 && seg == 0 && at <= 0.0f))) {
		Real fx = 1.0f, fy = 0.0f;
		if (n > 1) {
			fx = t[3] - t[0]; fy = t[4] - t[1];
			const Real l = sqrtf(fx * fx + fy * fy);
			if (l > 0.0f) { fx /= l; fy /= l; }
			const Real back = (t[0] - ax) * fx + (t[1] - ay) * fy;
			if (back > 0.0f) *behind = back;
		} else {
			*behind = sqrtf((t[0] - ax) * (t[0] - ax) + (t[1] - ay) * (t[1] - ay));
		}
	}
	return z;
}

/** ROAD with asphalt in hand, driven along a gravel road of the player's: paved, a piece at a time (the price of asphalt on
gravel). TRUE: it is on a road of theirs - no new one is laid over it. */
Bool GXTerrainWork::bladePave(const Object *dozer, const Coord3D &p)
{
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	const Real ax = p.x + (Real)oi * MAP_XY_FACTOR, ay = p.y + (Real)oj * MAP_XY_FACTOR;
	RoadPiece *on = findPiece(pieceAt(ax, ay, 20.0f));
	if (on == nullptr || (m_bladeRoadId != 0 && on->road == m_bladeRoadId)) return FALSE;
	// (along it; a road driven across it is a new one)
	const std::vector<Real> &l = on->line;
	Real best = 1.0e30f, ux = 1.0f, uy = 0.0f;
	for (size_t k = 0; k + 3 < l.size(); k += 2) {
		const Real d2 = segDist2(ax, ay, l[k], l[k + 1], l[k + 2], l[k + 3], nullptr);
		if (d2 < best) { best = d2; ux = l[k + 2] - l[k]; uy = l[k + 3] - l[k + 1]; }
	}
	const Real len = sqrtf(ux * ux + uy * uy);
	if (len <= 0.0f || fabsf(ux * cosf(dozer->getOrientation()) + uy * sinf(dozer->getOrientation())) / len < 0.8f) return FALSE;
	if (on->surface == 2) return TRUE;
	const UnsignedInt cost = roadCost(on->length, 2);
	Player *me = ThePlayerList != nullptr ? ThePlayerList->getLocalPlayer() : nullptr;
	Money *money = me != nullptr ? me->getMoney() : nullptr;
	if (money == nullptr || money->countMoney() < cost) {
		const UnsignedInt frame = TheGameLogic->getFrame();
		if (frame >= m_roadWaitSaid) {
			m_roadWaitSaid = frame + 10 * LOGICFRAMES_PER_SECOND;
			notice(L"NOT ENOUGH MONEY FOR THE ASPHALT");
			if (TheEva != nullptr) TheEva->setShouldPlay(EVA_InsufficientFunds);
		}
		return TRUE;
	}
	money->withdraw(cost, FALSE);
	on->surface = 2;
	m_host->terrainRoadSet(on->id, on->line, 2, FALSE);
	notice(L"THE ROAD IS PAVED HERE");
	log("roads: the blade paved piece %d of road %d (%.0f m, $%u)", on->id, on->road, on->length / 4.0f, cost);
	return TRUE;
}

void GXTerrainWork::bladeEnd()
{
	if (m_bladeUnit == INVALID_ID) return;
	if (!m_bladeRoad.empty()) bladeRoadPoint(m_bladeLast, TRUE);		// (its road's rest laid)
	bladeWire(nullptr, FALSE);
	bladeFlush(TRUE);
	m_bladeUnit = INVALID_ID;
	m_bladeTool = TOOL_NONE;
	m_bladeRun = m_bladeCut = FALSE;
	m_bladeTrack.clear();
	m_bladeOrig.clear();
}

void GXTerrainWork::bladeSetTool(Tool tool, const Object *dozer)
{
	bladeWire(nullptr, FALSE);		// (its wire's rest laid)
	bladeFlush(TRUE);		// (12/12/2026: what the last tool worked finished as its own - a road's bed cuts no road, the others do)
	m_bladeTool = tool;
	m_bladeOrig.clear();		// (a new tool: its shape from the ground as it is now)
	m_bladeRun = m_bladeCut = FALSE;		// (held on: begun anew, from the ground here - bladeBegin)
	m_bladeParam[TOOL_LEVEL] = 0.0f;
	m_bladeState = 0;
}

void GXTerrainWork::bladeUpdate(UnsignedInt frame)
{
	if (m_host == nullptr || TheGameLogic == nullptr || TheTerrainLogic == nullptr) return;
	Object *d = g_gxPlayedUnit != INVALID_ID ? TheGameLogic->findObjectByID(g_gxPlayedUnit) : nullptr;
	if (d == nullptr || !isDigger(d) || d->isKindOf(KINDOF_INFANTRY)) { bladeEnd(); return; }
	if (d->getID() != m_bladeUnit) {
		bladeEnd();
		m_bladeUnit = d->getID();
		m_bladeTool = TOOL_NONE;
		m_bladeLast = *d->getPosition();
		m_bladeFrame = frame;
		m_bladeFlushAt = frame + kBladeFlush;
		log("earthworks: the blade of dozer %d (R: its tool, Q / E: higher / lower)", (Int)d->getID());
	}
	// R, Q, E: a press each (the key messages' own state, every system the same)
	const Bool r = gxWorldKeyHeld(KEY_R), q = gxWorldKeyHeld(KEY_Q), e = gxWorldKeyHeld(KEY_E);
	const Bool kf = gxWorldKeyHeld(KEY_F), kg = gxWorldKeyHeld(KEY_G);
	const Bool kz = gxWorldKeyHeld(KEY_Z), kx = gxWorldKeyHeld(KEY_X);
	if (m_bladeTool != TOOL_NONE && ((kz && !m_keyZ) || (kx && !m_keyX))) {
		// Z narrower, X wider: a quarter of its own width a press, half of it to three times (a new width: from the ground as it was)
		Real &wd = m_bladeWidth[m_bladeTool];
		wd += kx ? 0.25f : -0.25f;
		wd = wd < 0.5f ? 0.5f : wd > 3.0f ? 3.0f : wd;
	}
	m_keyZ = kz; m_keyX = kx;
	if (r && !m_keyR) {
		if (m_bladeTool == TOOL_WALL && m_bladeWire) {
			// (12/12/2026) the WALL with its wire, then the wall alone (the same wall: its cells keep their first height)
			bladeWire(nullptr, FALSE);
			m_bladeWire = FALSE;
			if (m_bladeParam[TOOL_WALL] < paramLo(TOOL_WALL, FALSE)) m_bladeParam[TOOL_WALL] = paramLo(TOOL_WALL, FALSE);
		} else {
			const Tool next = m_bladeTool == TOOL_NONE ? TOOL_LEVEL : m_bladeTool == TOOL_LEVEL ? TOOL_RAMP : m_bladeTool == TOOL_RAMP ? TOOL_DIG :
				m_bladeTool == TOOL_DIG ? TOOL_WALL : m_bladeTool == TOOL_WALL ? TOOL_ROAD : TOOL_NONE;
			bladeSetTool(next, d);
			if (next == TOOL_WALL) m_bladeWire = m_wire[0] != nullptr;
		}
	}
	const Bool graded = m_bladeTool == TOOL_RAMP || m_bladeTool == TOOL_ROAD;
	// F: flat, then along the land; G: what the ROAD is of
	if (graded && kf && !m_keyF) {
		if (m_bladeLand[m_bladeTool] || m_bladeParam[m_bladeTool] != 0.0f) { m_bladeLand[m_bladeTool] = FALSE; m_bladeParam[m_bladeTool] = 0.0f; }
		else m_bladeLand[m_bladeTool] = TRUE;
	}
	if (m_bladeTool == TOOL_ROAD && kg && !m_keyG) {
		if (!m_bladeRoad.empty()) bladeRoadPoint(*d->getPosition(), TRUE);		// (what is driven so far: as it was)
		m_bladeSurface = m_bladeSurface == 1 ? 2 : 1;
	}
	m_keyF = kf; m_keyG = kg;
	// (held: on and on after a moment)
	Bool press = FALSE;
	if (q != e) {
		if ((q && !m_keyQ) || (e && !m_keyE)) { press = TRUE; m_keyNext = frame + LOGICFRAMES_PER_SECOND * 2 / 5; }
		else if (frame >= m_keyNext) { press = TRUE; m_keyNext = frame + LOGICFRAMES_PER_SECOND / 8; }
	}
	if (m_bladeTool != TOOL_NONE && press) {
		Real &v = m_bladeParam[m_bladeTool];
		if (graded && m_bladeLand[m_bladeTool]) { m_bladeLand[m_bladeTool] = FALSE; v = 0.0f; }
		const Real sign = m_bladeTool == TOOL_DIG ? (e ? 1.0f : -1.0f) : (q ? 1.0f : -1.0f);	// (DIG: E deeper)
		v += sign * (m_bladeTool == TOOL_RAMP ? 5.0f : kBladeStep);
		const Real lo = paramLo(m_bladeTool, m_bladeWire);
		v = v < lo ? lo : v > kParamHi[m_bladeTool] ? kParamHi[m_bladeTool] : v;
		// (the cells keep their first height: a new depth or height is from the ground as it was)
	}
	m_keyR = r; m_keyQ = q; m_keyE = e;
	// ZHE_EARTHTEST=blade (a test aid, with ZHE_UNITVIEW=1 driving it): LEVEL 20..26 s, RAMP 26..32, WALL 32..38, DIG 38..44
	static const Bool s_bladeTest = getenv("ZHE_EARTHTEST") != nullptr && strcmp(getenv("ZHE_EARTHTEST"), "blade") == 0;
	{
		if (s_bladeTest) {
			const Real sec = (Real)frame / (Real)LOGICFRAMES_PER_SECOND;
			const Tool want = sec < 20.0f ? TOOL_NONE : sec < 26.0f ? TOOL_LEVEL : sec < 32.0f ? TOOL_RAMP : sec < 38.0f ? TOOL_WALL : sec < 44.0f ? TOOL_DIG : TOOL_NONE;
			if (want != m_bladeTool) {
				bladeSetTool(want, d);
				// (the WALL twice as wide: the width setter's test)
				if (want == TOOL_WALL) m_bladeWidth[TOOL_WALL] = 2.0f;
				Coord3D ta, tb;
				Real treach = 0.0f;
				if (want != TOOL_NONE) bladeLine(d, &ta, &tb, &treach);
				log("earthworks test: the blade %ls, width x%.2f, reach %.0f", kBladeName[want], bladeWidth(), treach);
			}
		}
	}
	if (frame < m_bladeFrame + 2) return;
	m_bladeFrame = frame;
	const Coord3D p = *d->getPosition();
	const Real moved = sqrtf((p.x - m_bladeLast.x) * (p.x - m_bladeLast.x) + (p.y - m_bladeLast.y) * (p.y - m_bladeLast.y));
	m_bladeLast = p;
	m_bladeState = 0;
	if (frame >= m_bladeFlushAt) { bladeFlush(FALSE); m_bladeFlushAt = frame + kBladeFlush; }
	// (12/12/2026) the button goes down: measured from here, LEVEL's height, RAMP's and ROAD's line; let go: LEVEL's next one
	// from the ground itself again
	const Bool held = m_bladeTool != TOOL_NONE && (g_gxBladeHeld || s_bladeTest);
	const Bool roadCutting = held && m_bladeTool == TOOL_ROAD;
	if (!roadCutting && !m_bladeRoad.empty()) bladeRoadPoint(p, TRUE);		// (let go, or another tool - the road's rest laid)
	if (!held && m_bladeRun) {
		if (m_bladeTool == TOOL_LEVEL && m_bladeCut) m_bladeParam[TOOL_LEVEL] = 0.0f;
		m_bladeRun = FALSE;
	}
	if (held && !m_bladeRun) bladeBegin(d);
	const Bool going = moved >= 0.2f && moved <= 60.0f;
	if (held && graded && going) {
		// the height line goes on with it; backing up it cuts nothing
		const Bool onward = bladeAdvance(d, p);
		if (!m_bladeRun && !m_bladeRoad.empty()) bladeRoadPoint(p, TRUE);
		if (!onward) return;
	}
	if (roadCutting && going) {
		// asphalt along a gravel road of the player's: that one is paved, its ground left as it is
		if (m_bladeSurface == 2 && bladePave(d, p)) {
			if (!m_bladeRoad.empty()) bladeRoadPoint(p, TRUE);
			m_bladeRun = FALSE;
			return;
		}
		bladeRoadPoint(p, FALSE);
	}
	// the WALL's wire (12/12/2026): laid behind it as it goes
	if (m_bladeTool == TOOL_WALL && m_bladeWire && (g_gxBladeHeld || s_bladeTest)) {
		if (moved >= 0.2f && moved <= 60.0f) bladeWire(d, TRUE);
	} else if (m_bladeWiring) bladeWire(nullptr, FALSE);
	// (6/12/2026) it cuts only while the left button is held: driving round is driving round
	if (!held || !going) return;
	// the cells within reach of its line
	Coord3D a, b;
	Real reach;
	bladeLine(d, &a, &b, &reach);
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	const Real lx = b.x - a.x, ly = b.y - a.y, len2 = lx * lx + ly * ly;
	const Real ux = len2 > 0.0f ? lx / sqrtf(len2) : 1.0f, uy = len2 > 0.0f ? ly / sqrtf(len2) : 0.0f;
	const Int i0 = oi + (Int)floorf(((a.x < b.x ? a.x : b.x) - reach) / MAP_XY_FACTOR), i1 = oi + (Int)ceilf(((a.x < b.x ? b.x : a.x) + reach) / MAP_XY_FACTOR);
	const Int j0 = oj + (Int)floorf(((a.y < b.y ? a.y : b.y) - reach) / MAP_XY_FACTOR), j1 = oj + (Int)ceilf(((a.y < b.y ? b.y : a.y) + reach) / MAP_XY_FACTOR);
	const Int w = i1 - i0 + 1, h = j1 - j0 + 1;
	if (w <= 0 || h <= 0 || w > 40 || h > 40) return;
	std::vector<Real> z((size_t)w * h);
	if (!m_host->terrainRead(i0, j0, w, h, z.data())) return;
	const Real param = m_bladeParam[m_bladeTool];
	const Real wf = bladeWidth(), lvHalf = kLevelHalf * wf, dgHalf = kDigHalf * wf, dgFloor = kDigFloor * wf, dgSpoil = 16.0f * wf;
	const Real wlHalf = kWallHalf * wf, wlTop = kWallTop * wf;
	const Real dfx = cosf(d->getOrientation()), dfy = sinf(d->getOrientation());
	const Real ox = (Real)oi * MAP_XY_FACTOR, oy = (Real)oj * MAP_XY_FACTOR;
	Real moveSum = 0.0f, deep = 0.0f;
	Bool any = FALSE;
	for (Int j = 0; j < h; ++j) {
		for (Int i = 0; i < w; ++i) {
			const Real x = (Real)(i0 + i - oi) * MAP_XY_FACTOR, y = (Real)(j0 + j - oj) * MAP_XY_FACTOR;
			// its distance from the line (a segment: its ends round), and on which side
			Real t = len2 > 0.0f ? ((x - a.x) * lx + (y - a.y) * ly) / len2 : 0.0f;
			t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
			const Real cx = x - (a.x + lx * t), cy = y - (a.y + ly * t);
			const Real dist = sqrtf(cx * cx + cy * cy);
			if (dist >= reach) continue;
			const Real across = (x - a.x) * uy - (y - a.y) * ux;		// (< 0: the line's left - the dozer's side for DIG)
			const std::pair<Int, Int> key(i0 + i, j0 + j);
			Real &cz = z[(size_t)j * w + i];
			std::map<std::pair<Int, Int>, Real>::iterator it = m_bladeOrig.find(key);
			if (it == m_bladeOrig.end()) {
				Real wx = x, wy = y;
				if (TheTerrainLogic->isUnderwater(wx, wy)) continue;
				it = m_bladeOrig.insert(std::make_pair(key, cz)).first;
			}
			const Real orig = it->second;
			Real target = cz;
			if (m_bladeTool == TOOL_LEVEL) {
				const Real mark = m_bladeRef + param;
				const Real f = dist < lvHalf ? 0.0f : smooth((dist - lvHalf) / kLevelFeather);
				target = mark + (orig - mark) * f;
				// (an eased side never undoes the flat a pass before laid there: the nearer pass wins)
				if (dist >= lvHalf && fabsf(cz - mark) < fabsf(target - mark)) target = cz;
			} else if (m_bladeTool == TOOL_RAMP || m_bladeTool == TOOL_ROAD) {
				// (12/12/2026) the height line: ahead of the dozer on at its slope now, behind it as it was laid - level across
				// it; ROAD the same, as wide as the road's bed. Its sides eased into the land, wider where it is cut deep
				const Real half = m_bladeTool == TOOL_ROAD ? m_roadBedHalf * wf : lvHalf;
				const Real fwd = (x - p.x) * dfx + (y - p.y) * dfy;
				Real core = m_bladeZ + m_bladeSlope * fwd, out = dist - half;
				if (fwd < 0.0f) {
					Real behind = 0.0f;
					const Real laid = trackZ(x + ox, y + oy, &behind);
					if (behind > 0.0f) {		// before its beginning: from the land up to it
						const Real aside = fabsf((x - p.x) * dfy - (y - p.y) * dfx) - half;
						out = aside > 0.0f ? sqrtf(behind * behind + aside * aside) : behind;
					} else core = laid;
				}
				Real fe = kLevelFeather + fabsf(core - orig) * 1.5f;
				fe = fe < reach - half ? fe : reach - half;
				const Real f = out <= 0.0f ? 0.0f : smooth(out / fe);
				target = core + (orig - core) * f;
				if (out <= 0.0f) deep = fabsf(core - orig) > deep ? fabsf(core - orig) : deep;
				else if (fabsf(cz - core) < fabsf(target - core)) target = cz;
			} else if (m_bladeTool == TOOL_DIG) {
				if (dist < dgHalf) target = orig - param * (dist < dgFloor ? 1.0f : 1.0f - smooth((dist - dgFloor) / (dgHalf - dgFloor)));
				else if (across > 0.0f) target = orig + param * 0.45f * sinf((dist - dgHalf) / dgSpoil * 3.14159265f);	// (its spoil: away from the dozer)
				// (deeper or higher than another pass made it: kept)
				if ((dist < dgHalf && cz < target) || (dist >= dgHalf && cz > target)) target = cz;
			} else {
				target = orig + param * (dist < wlTop ? 1.0f : 1.0f - smooth((dist - wlTop) / (wlHalf - wlTop)));
				if (cz > target) target = cz;
			}
			const Real diff = target - cz;
			if (fabsf(diff) < 0.05f) continue;
			// (12/12/2026: a deep cut or a high bank faster - the dozer must not come to it before it is done)
			const Real rate = fabsf(diff) * 0.1f > kBladeRate && m_bladeTool != TOOL_DIG && m_bladeTool != TOOL_WALL ? fabsf(diff) * 0.1f : kBladeRate;
			const Real step = fabsf(diff) < rate ? fabsf(diff) : rate;
			cz += diff > 0.0f ? step : -step;
			moveSum += diff;
			any = TRUE;
			m_bladeCells.push_back(key);
		}
	}
	m_bladeDeep = deep;
	if (!any) return;
	m_bladeCut = TRUE;
	m_bladeState = moveSum < 0.0f ? 1 : 2;
	m_host->terrainWrite(i0, j0, w, h, z.data(), TRUE);		// (with the pathfinder: a cut through a cliff open at once)
	m_bladeDug = TRUE;
	// the wire on it rides it (12/12/2026)
	if (ThePartitionManager != nullptr) {
		Coord3D mid;
		mid.set((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, 0.0f);
		ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(&mid, sqrtf(len2) * 0.5f + reach + 20.0f, FROM_CENTER_2D, nullptr);
		MemoryPoolObjectHolder hold(iter);
		std::vector<Object *> wires;
		for (Object *obj = iter->first(); obj != nullptr; obj = iter->next()) if (isWire(obj)) wires.push_back(obj);
		settle(wires);
	}
	if (m_bladeI1 < m_bladeI0) { m_bladeI0 = i0; m_bladeJ0 = j0; m_bladeI1 = i1; m_bladeJ1 = j1; }
	else {
		m_bladeI0 = i0 < m_bladeI0 ? i0 : m_bladeI0; m_bladeI1 = i1 > m_bladeI1 ? i1 : m_bladeI1;
		m_bladeJ0 = j0 < m_bladeJ0 ? j0 : m_bladeJ0; m_bladeJ1 = j1 > m_bladeJ1 ? j1 : m_bladeJ1;
	}
	// the trees in its way go down (a pass in four: the tree buffer is walked whole) - (6/12/2026, the owner: "and where
	// there are trees it can still build a wall, a ramp and the rest") every tree on what it works: within its whole
	// reach of the line, a trunk's breadth more; each is remembered (it stays down when its chunk comes again)
	if (TheTerrainRenderObject != nullptr && (frame & 7) < 2) {
		Coord3D mid;
		mid.set((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, 0.0f);
		struct Ctx { Real ax, ay, lx, ly, len2, r2; GXTerrainHost *host; } ctx = { a.x, a.y, lx, ly, len2, (reach + 4.0f) * (reach + 4.0f), m_host };
		TheTerrainRenderObject->gxToppleTrees(mid, 0.0f, sqrtf(len2) * 0.5f + reach + 4.0f, [](void *p, Real x, Real y) -> Bool {
			const Ctx *q = (const Ctx *)p;
			Real t = q->len2 > 0.0f ? ((x - q->ax) * q->lx + (y - q->ay) * q->ly) / q->len2 : 0.0f;
			t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
			const Real dx = x - (q->ax + q->lx * t), dy = y - (q->ay + q->ly * t);
			if (dx * dx + dy * dy > q->r2) return FALSE;
			q->host->terrainTreeFelled(x, y);
			return TRUE;
		}, &ctx);
	}
	if (m_bladeOrig.size() > 200000) m_bladeOrig.clear();		// (a very long drive: its memory starts again)
}

/** Its work since the last flush: the pathfinder's cells there, and bare dirt where it went. */
void GXTerrainWork::bladeFlush(Bool roads)
{
	if (!m_bladeDug || m_host == nullptr || m_bladeI1 < m_bladeI0) { m_bladeCells.clear(); return; }
	const Int w = m_bladeI1 - m_bladeI0 + 1, h = m_bladeJ1 - m_bladeJ0 + 1;
	if (w <= 200 && h <= 200) {
		std::vector<Real> z((size_t)w * h);
		const std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
		if (m_host->terrainRead(m_bladeI0, m_bladeJ0, w, h, z.data())) {
			m_host->terrainWrite(m_bladeI0, m_bladeJ0, w, h, z.data(), TRUE);
			std::vector<unsigned char> mask((size_t)w * h, 0);
			for (size_t k = 0; k < m_bladeCells.size(); ++k) {
				const Int i = m_bladeCells[k].first - m_bladeI0, j = m_bladeCells[k].second - m_bladeJ0;
				if (i >= 0 && j >= 0 && i < w && j < h) mask[(size_t)j * w + i] = 1;
			}
			m_host->terrainFinish(m_bladeI0, m_bladeJ0, w, h, mask.data(), roads, m_bladeTool != TOOL_ROAD);
		}
		costLog("blade flush", t0, w * h);
	}
	m_bladeDug = FALSE;
	m_bladeI0 = m_bladeJ0 = 0;
	m_bladeI1 = m_bladeJ1 = -1;
	m_bladeCells.clear();
}

/** Its gauge (the tool, its height) and where it works drawn on the ground. */
void GXTerrainWork::drawBlade()
{
	if (m_bladeUnit == INVALID_ID || TheDisplay == nullptr || TheGameLogic == nullptr) return;
	Object *d = TheGameLogic->findObjectByID(m_bladeUnit);
	if (d == nullptr) return;
	const Bool up = m_bladeTool == TOOL_NONE;
	const UnsignedInt color = up ? 0xFFB0B0B0 : m_bladeTool == TOOL_LEVEL ? 0xFF60E0FF : m_bladeTool == TOOL_RAMP ? 0xFF80FF80 : m_bladeTool == TOOL_DIG ? 0xFFFF9040 :
		m_bladeTool == TOOL_ROAD ? 0xFFE0C090 : 0xFFE0E060;
	if (!up && TheTacticalView != nullptr && TheTerrainLogic != nullptr) {
		// its line's two edges, a few metres on ahead of it: where it will work
		Coord3D a, b;
		Real reach;
		bladeLine(d, &a, &b, &reach);
		const Real core = (m_bladeTool == TOOL_ROAD ? m_roadBedHalf : m_bladeTool == TOOL_LEVEL || m_bladeTool == TOOL_RAMP ? kLevelHalf : m_bladeTool == TOOL_DIG ? kDigHalf : kWallHalf) * bladeWidth();
		const Real an = d->getOrientation(), fx = cosf(an), fy = sinf(an);
		// (12/12/2026) at the height it will have there: LEVEL's, RAMP's and ROAD's where their slope is set
		const Coord3D *dp = d->getPosition();
		const Real here = TheTerrainLogic->getGroundHeight(dp->x, dp->y);
		const Bool set = m_bladeTool == TOOL_LEVEL || ((m_bladeTool == TOOL_RAMP || m_bladeTool == TOOL_ROAD) && !m_bladeLand[m_bladeTool]);
		const Real from = m_bladeTool == TOOL_LEVEL ? (m_bladeRun ? m_bladeRef : here) + m_bladeParam[TOOL_LEVEL] : m_bladeRun ? m_bladeZ : here;
		const Real slope = m_bladeTool == TOOL_LEVEL ? 0.0f : m_bladeParam[m_bladeTool] * 0.01f;
		const Int marks = set && m_bladeTool != TOOL_LEVEL ? 16 : 6;
		for (Int s = -1; s <= 1; s += 2) {
			ICoord2D last;
			Bool hasLast = FALSE;
			for (Int k = 0; k <= marks; ++k) {
				Coord3D w;
				w.x = b.x + fx * (Real)k * 8.0f - fy * core * (Real)s;
				w.y = b.y + fy * (Real)k * 8.0f + fx * core * (Real)s;
				w.z = set ? from + slope * ((w.x - dp->x) * fx + (w.y - dp->y) * fy) + 1.0f : TheTerrainLogic->getGroundHeight(w.x, w.y) + 1.0f;
				ICoord2D sp;
				const Bool in = TheTacticalView->worldToScreenTriReturn(&w, &sp) == View::WTS_INSIDE_FRUSTUM;
				if (in && hasLast) TheDisplay->drawLine(last.x, last.y, sp.x, sp.y, 2.0f, color);
				last = sp;
				hasLast = in;
			}
		}
	}
	const Int sh = (Int)TheDisplay->getHeight();
	const Int x = 48, y = sh - 236, gw = 760;
	TheDisplay->drawFillRect(x - 8, y - 6, gw + 16, 58, 0x90000000);
	wchar_t t[128];
	const Real v = m_bladeParam[m_bladeTool] / 4.0f;
	// its width in metres (4 units a metre): the flat strip, the trench's, the wall's base
	const Real wm = (m_bladeTool == TOOL_ROAD ? m_roadBedHalf : m_bladeTool == TOOL_LEVEL || m_bladeTool == TOOL_RAMP ? kLevelHalf : m_bladeTool == TOOL_DIG ? kDigHalf : kWallHalf) * bladeWidth() * 0.5f;
	// RAMP, ROAD: how they go on
	const Bool graded = m_bladeTool == TOOL_RAMP || m_bladeTool == TOOL_ROAD;
	const Real gr = m_bladeParam[m_bladeTool];
	wchar_t way[48] = L"";
	if (graded && m_bladeLand[m_bladeTool]) swprintf(way, 48, L"ALONG THE LAND (%.0f %% AT MOST)", kLandGrade[m_bladeTool] * 100.0f);
	else if (graded && gr == 0.0f) swprintf(way, 48, L"FLAT");
	else if (graded) swprintf(way, 48, L"%ls %.0f %%", gr > 0.0f ? L"ASCEND" : L"DESCEND", fabsf(gr));
	if (up) swprintf(t, 128, L"BLADE  UP");
	else if (m_bladeTool == TOOL_LEVEL && m_bladeParam[TOOL_LEVEL] == 0.0f)
		swprintf(t, 128, m_bladeRun ? L"BLADE  LEVEL  AT THE HEIGHT YOU CLICKED  %.0f m WIDE" : L"BLADE  LEVEL  AT THE HEIGHT WHERE YOU CLICK  %.0f m WIDE", wm);
	else if (m_bladeTool == TOOL_LEVEL) swprintf(t, 128, L"BLADE  LEVEL  %.1f m %ls THE CLICK  %.0f m WIDE", fabsf(v), v > 0.0f ? L"ABOVE" : L"BELOW", wm);
	else if (m_bladeTool == TOOL_RAMP) swprintf(t, 128, L"BLADE  RAMP  %ls  %.0f m WIDE", way, wm);
	else if (m_bladeTool == TOOL_DIG) swprintf(t, 128, L"BLADE  TRENCH  %.1f m DEEP  %.1f m WIDE (LEFT)", v, wm);
	else if (m_bladeTool == TOOL_ROAD && m_bladeSurface == 2)
		swprintf(t, 128, L"BLADE  ASPHALT ROAD  %ls  $%u / 10 M (ON GRAVEL $%u)", way, kRoadCost[1] + kRoadCost[2], kRoadCost[2]);
	else if (m_bladeTool == TOOL_ROAD) swprintf(t, 128, L"BLADE  GRAVEL ROAD  %ls  $%u / 10 M", way, kRoadCost[1]);
	else if (m_bladeWire && m_bladeParam[TOOL_WALL] < kWireRaised) swprintf(t, 128, L"BLADE  BARBED WIRE ON THE GROUND (LEFT)  $%u / 7 M", kCoilCost);
	else if (m_bladeWire) swprintf(t, 128, L"BLADE  WALL + WIRE  %.1f m HIGH  %.1f m WIDE (LEFT)  $%u / 7 M", v, wm, kCoilCost);
	else swprintf(t, 128, L"BLADE  WALL  %.1f m HIGH  %.1f m WIDE (LEFT)", v, wm);
	drawText(TXT_BLADE, t, x, y, color, 0);
	std::wstring keys = up ? L"R: LEVEL / RAMP / TRENCH / WALL + WIRE / WALL / ROAD" : g_gxBladeHeld ? L"CUTTING    R: next tool    " : L"HOLD THE LEFT BUTTON TO CUT    R: next tool    ";
	if (!up) keys += graded ? L"Q / E: ascend / descend    F: flat / along the land    " : m_bladeTool == TOOL_DIG ? L"E / Q: deeper / shallower    " : L"Q / E: higher / lower    ";
	if (m_bladeTool == TOOL_ROAD) keys += m_bladeSurface == 2 ? L"G: gravel    " : L"G: asphalt    ";
	if (!up) keys += L"Z / X: width";
	drawText(TXT_BLADE2, keys, x, y + 22, 0xFFD0D0D0, 0);
}

// ------------------------------------------------------------------------------------------------ the mouse
Bool GXTerrainWork::mouseGround(Int x, Int y, Coord3D *out) const
{
	if (TheTacticalView == nullptr) return FALSE;
	ICoord2D pix;
	pix.x = x; pix.y = y;
	if (!TheTacticalView->screenToTerrain(&pix, out)) return FALSE;
	if (TheTerrainLogic != nullptr) out->z = TheTerrainLogic->getGroundHeight(out->x, out->y);
	return TRUE;
}

void GXTerrainWork::stripRect(Int *x, Int *y, Int *w, Int *h) const
{
	const Int sw = TheDisplay != nullptr ? (Int)TheDisplay->getWidth() : 1024, sh = TheDisplay != nullptr ? (Int)TheDisplay->getHeight() : 768;
	*h = sh >= 1000 ? 30 : 26;
	*w = (sh >= 1000 ? 96 : 84) + kToolButtons * ((sh >= 1000 ? 96 : 80) + 4) + (sh >= 1000 ? 40 : 34) + 12;
	// just above the command bar's right part (its own: the bar's buttons stay as they are)
	Int top = sh - 8;
	if (TheWindowManager != nullptr && TheNameKeyGenerator != nullptr) {
		GameWindow *bar = TheWindowManager->winGetWindowFromId(nullptr, (Int)TheNameKeyGenerator->nameToKey("ControlBar.wnd:ControlBarParent"));
		Int bx = 0, by = 0;
		if (bar != nullptr && !bar->winIsHidden() && bar->winGetScreenPosition(&bx, &by) == 0 && by > sh / 3) top = by;
	}
	*x = sw - *w - sw / 40 - (sh >= 1000 ? 110 : 90);		// (clear of the idle-worker button over the bar's right end)
	*y = top - *h - 6;
}

/** The strip's button under (x, y), or -1. */
/** The STRUCTURES row: over the strip, their right edges in line. */
void GXTerrainWork::buildRect(Int *x, Int *y, Int *w, Int *h) const
{
	Int sx, sy, sw, sh;
	stripRect(&sx, &sy, &sw, &sh);
	const Bool big = TheDisplay != nullptr && TheDisplay->getHeight() >= 1000;
	Int title, btn;
	buildMetrics(big, &title, &btn);
	*w = title + kBuilds * (btn + 4) + 8;
	*h = big ? 42 : 36;
	*x = sx + sw - *w;
	if (*x < 4) *x = 4;
	*y = sy - *h - 4;
}

Int GXTerrainWork::stripButtonAt(Int x, Int y) const
{
	if (!m_stripShown) return -1;
	if (m_buildShown) {
		Int bx, by, bw, bh;
		buildRect(&bx, &by, &bw, &bh);
		if (y >= by && y < by + bh && x >= bx && x < bx + bw) {
			Int title, btn;
			buildMetrics(TheDisplay != nullptr && TheDisplay->getHeight() >= 1000, &title, &btn);
			Int at = bx + title;
			for (Int k = 0; k < kBuilds; ++k, at += btn + 4) {
				if (m_build[k] != nullptr && x >= at && x < at + btn) return BTN_BUILD + k;
			}
			return BTN_BUILD_ROW;		// (the row itself: taken, nothing done)
		}
	}
	Int sx, sy, sw, sh;
	stripRect(&sx, &sy, &sw, &sh);
	if (y < sy || y >= sy + sh || x < sx || x >= sx + sw) return -1;
	const Int big = TheDisplay != nullptr && TheDisplay->getHeight() >= 1000;
	const Int title = big ? 96 : 84, btn = big ? 96 : 80, cancel = big ? 40 : 34;
	Int at = sx + title;
	for (Int b = 0; b < kToolButtons; ++b, at += btn + 4) {
		if (x >= at && x < at + btn) return b;
	}
	if (x >= at && x < at + cancel) return BTN_CANCEL;
	return BTN_COUNT;		// (the strip itself: taken, nothing done)
}

Bool GXTerrainWork::input(const GameMessage *msg)
{
	GXTerrainWork *self = s_current;
	if (self == nullptr || !self->m_active || msg == nullptr) return FALSE;
	const GameMessage::Type type = msg->getType();
	// the blade's R (its tool): the dozer's, not a hotkey's under it, while it is played (its Q / E: GXUnitView takes them)
	if ((type == GameMessage::MSG_RAW_KEY_DOWN || type == GameMessage::MSG_RAW_KEY_UP) && self->m_bladeUnit != INVALID_ID &&
		(msg->getArgument(0)->integer == KEY_R || msg->getArgument(0)->integer == KEY_Z || msg->getArgument(0)->integer == KEY_X ||
			 msg->getArgument(0)->integer == KEY_F || msg->getArgument(0)->integer == KEY_G))
		return TRUE;
	if (type == GameMessage::MSG_RAW_KEY_DOWN) {
		const Int key = msg->getArgument(0)->integer;
		if (key == KEY_ESC && self->m_tool != TOOL_NONE) {
			self->m_tool = TOOL_NONE;
			self->m_dragging = FALSE;
			self->m_route.clear();
			return TRUE;
		}
		// (12/12/2026) the ROAD's route: Enter builds it
		if ((key == KEY_ENTER || key == KEY_KPENTER) && self->m_tool == TOOL_ROAD && self->m_roadSurface == 1 && !self->m_route.empty()) {
			self->roadFinishRoute(gxWorldKeyHeld(KEY_LSHIFT) || gxWorldKeyHeld(KEY_RSHIFT));
			return TRUE;
		}
		return FALSE;
	}
	if (type <= GameMessage::MSG_RAW_MOUSE_BEGIN || type >= GameMessage::MSG_RAW_MOUSE_END) return FALSE;
	// the blade (V): Ctrl + wheel its width, as Z / X (bladeUpdate)
	if (type == GameMessage::MSG_RAW_MOUSE_WHEEL && self->m_bladeUnit != INVALID_ID && self->m_bladeTool != TOOL_NONE &&
			(gxWorldKeyHeld(KEY_LCTRL) || gxWorldKeyHeld(KEY_RCTRL)) && msg->getArgumentCount() >= 2) {
		Real &wd = self->m_bladeWidth[self->m_bladeTool];
		wd += msg->getArgument(1)->real > 0.0f ? 0.25f : -0.25f;
		wd = wd < 0.5f ? 0.5f : wd > 3.0f ? 3.0f : wd;
		return TRUE;
	}
	if (type == GameMessage::MSG_RAW_MOUSE_WHEEL) {
		// a tool in hand (LEVEL, DIG, WALL): the wheel its height or depth, half a metre a notch (the camera keeps it else)
		const Tool t = self->m_tool;
		if (t == TOOL_NONE || t == TOOL_RAMP || t == TOOL_ROAD || msg->getArgumentCount() < 2) return FALSE;	// (ROAD: the camera's, a long route)
		Real &v = self->m_param[t];
		v += msg->getArgument(1)->real > 0.0f ? kWheelStep : -kWheelStep;
		const Real lo = self->paramLo(t, self->m_wallWire);
		v = v < lo ? lo : v > kParamHi[t] ? kParamHi[t] : v;
		self->m_previewFrame = 0;
		return TRUE;
	}
	const ICoord2D at = msg->getArgument(0)->pixel;
	self->m_mouseX = at.x;
	self->m_mouseY = at.y;
	if (!self->m_dragging && GXWorldLockButtonAt(at.x, at.y)) return FALSE;		// (the LOCK button's, not the ground's under it)
	const Int button = self->stripButtonAt(at.x, at.y);
	switch (type) {
		case GameMessage::MSG_RAW_MOUSE_POSITION:
		case GameMessage::MSG_RAW_MOUSE_LEFT_DRAG:
			self->m_hoverButton = button;
			if (self->m_dragging) {
				Coord3D g;
				if (self->mouseGround(at.x, at.y, &g)) self->m_dragB = g;
				return TRUE;
			}
			return type == GameMessage::MSG_RAW_MOUSE_LEFT_DRAG && self->m_tool != TOOL_NONE;
		case GameMessage::MSG_RAW_MOUSE_LEFT_BUTTON_DOWN:
			if (button >= BTN_BUILD && button < BTN_BUILD + kBuilds) {
				self->placeStructure(button - BTN_BUILD);
				return TRUE;
			}
			if (button == BTN_BUILD_ROW) return TRUE;
			if (button >= 0 && button < kToolButtons) {
				// (a building at the cursor is put away: the tool instead)
				if (TheInGameUI != nullptr && TheInGameUI->getPendingPlaceType() != nullptr) TheInGameUI->placeBuildAvailable(nullptr, nullptr);
				const Tool t = (Tool)(TOOL_LEVEL + button);
				if (t == TOOL_ROAD) {
					// ROAD: a new gravel road; again: ASPHALT (a gravel one paved); again: put away
					if (self->m_tool != TOOL_ROAD) { self->m_tool = TOOL_ROAD; self->m_roadSurface = 1; }
					else if (self->m_roadSurface == 1) self->m_roadSurface = 2;
					else self->m_tool = TOOL_NONE;
				} else if (t == TOOL_WALL) {
					// WALL: with barbed wire on it (12/12/2026); again: the wall alone; again: put away
					Real &v = self->m_param[TOOL_WALL];
					if (self->m_tool != TOOL_WALL) {
						self->m_tool = TOOL_WALL;
						self->m_wallWire = self->m_wire[0] != nullptr;
						if (v < 4.0f) v = 12.0f;			// (the last one was wire on the ground: a wall again)
					} else if (self->m_wallWire) {
						self->m_wallWire = FALSE;
						if (v < self->paramLo(TOOL_WALL, FALSE)) v = self->paramLo(TOOL_WALL, FALSE);
					} else self->m_tool = TOOL_NONE;
				} else {
					self->m_tool = self->m_tool == t ? TOOL_NONE : t;
					if (t == TOOL_LEVEL) self->m_param[TOOL_LEVEL] = 0.0f;
				}
				self->m_route.clear();
				self->m_previewFrame = 0;
				self->m_dragging = FALSE;
				return TRUE;
			}
			if (button == BTN_CANCEL) {
				if (self->m_tool != TOOL_NONE) {
					self->m_tool = TOOL_NONE;
					self->m_dragging = FALSE;
					self->m_route.clear();
				} else {
					// the selected diggers stop their earthworks (what they dug stays)
					std::vector<Object *> sel;
					self->selectedDiggers(&sel);
					for (size_t s = 0; s < sel.size(); ++s) {
						for (size_t i = 0; i < self->m_diggers.size(); ++i) {
							if (self->m_diggers[i].id != sel[s]->getID()) continue;
							std::deque<Int> old;
							old.swap(self->m_diggers[i].jobs);
							for (size_t k = 0; k < old.size(); ++k) self->releaseJob(old[k]);
							if (sel[s]->getAIUpdateInterface() != nullptr) sel[s]->getAIUpdateInterface()->aiIdle(CMD_FROM_AI);
						}
					}
					self->notice(L"EARTHWORKS STOPPED");
				}
				return TRUE;
			}
			if (button == BTN_COUNT) return TRUE;
			if (self->m_tool == TOOL_ROAD) {
				Coord3D g;
				if (self->mouseGround(at.x, at.y, &g)) self->roadClick(g, gxWorldKeyHeld(KEY_LSHIFT) || gxWorldKeyHeld(KEY_RSHIFT));
				return TRUE;
			}
			if (self->m_tool != TOOL_NONE) {
				Coord3D g;
				if (self->mouseGround(at.x, at.y, &g)) {
					self->m_dragA = g;
					self->m_dragB = g;
					self->m_dragging = TRUE;
					self->m_previewFrame = 0;
				}
				return TRUE;
			}
			return FALSE;
		case GameMessage::MSG_RAW_MOUSE_LEFT_BUTTON_UP:
			if (self->m_dragging) {
				self->m_dragging = FALSE;
				const Bool queue = gxWorldKeyHeld(KEY_LSHIFT) || gxWorldKeyHeld(KEY_RSHIFT);
				self->commit(queue);
				if (!queue) self->m_tool = TOOL_NONE;		// (Shift: the tool stays for the next one)
				return TRUE;
			}
			return button >= 0 || self->m_tool != TOOL_NONE;
		case GameMessage::MSG_RAW_MOUSE_LEFT_CLICK:
		case GameMessage::MSG_RAW_MOUSE_LEFT_DOUBLE_CLICK:
			return button >= 0 || self->m_tool != TOOL_NONE;
		case GameMessage::MSG_RAW_MOUSE_RIGHT_BUTTON_DOWN:
			// (12/12/2026) the ROAD's route: its last point back
			if (self->m_tool == TOOL_ROAD && !self->m_route.empty()) {
				self->m_route.pop_back();
				self->m_previewFrame = 0;
				self->m_eatRight = TRUE;
				return TRUE;
			}
			if (self->m_tool != TOOL_NONE) {
				self->m_tool = TOOL_NONE;
				self->m_dragging = FALSE;
				self->m_eatRight = TRUE;
				return TRUE;
			}
			return button >= 0;
		case GameMessage::MSG_RAW_MOUSE_RIGHT_BUTTON_UP:
		case GameMessage::MSG_RAW_MOUSE_RIGHT_DOUBLE_CLICK:
			if (self->m_eatRight) {
				if (type == GameMessage::MSG_RAW_MOUSE_RIGHT_BUTTON_UP) self->m_eatRight = FALSE;
				return TRUE;
			}
			return button >= 0;
		default:
			return button >= 0;
	}
}

// ------------------------------------------------------------------------------------------------ drawing
void GXTerrainWork::drawText(Int slot, const std::wstring &text, Int x, Int y, UnsignedInt color, Int align)
{
	if (TheDisplayStringManager == nullptr || TheFontLibrary == nullptr) return;
	while ((Int)m_text.size() <= slot) {
		DisplayString *s = TheDisplayStringManager->newDisplayString();
		if (s == nullptr) return;
		const Bool big = TheDisplay != nullptr && TheDisplay->getHeight() >= 1000;
		s->setFont(TheFontLibrary->getFont(AsciiString("Arial"), big ? 14 : 12, TRUE));
		m_text.push_back(s);
		m_textSet.push_back(std::wstring(L"\x01"));
	}
	if (m_textSet[slot] != text) {
		m_textSet[slot] = text;
		m_text[slot]->setText(UnicodeString(text.c_str()));
	}
	const Int w = m_text[slot]->getWidth();
	Int left = align == 0 ? x : align == 1 ? x - w / 2 : x - w;
	const Int sw = TheDisplay != nullptr ? (Int)TheDisplay->getWidth() : 1024;
	if (left + w > sw - 4) left = sw - 4 - w;		// (on the screen: a hint by the mouse near its right edge)
	if (left < 4) left = 4;
	m_text[slot]->draw(left, y, color, 0xFF000000);
}

/** A job's shape on the ground (its core: the rectangle, the ramp's strip), drawn as lines over the 3D view. */
void GXTerrainWork::drawShape(Tool tool, Real ax, Real ay, Real bx, Real by, UnsignedInt color, Bool wire, Bool flatWire) const
{
	if (TheTacticalView == nullptr || TheTerrainLogic == nullptr || TheDisplay == nullptr) return;
	Real px[17], py[17];
	Int corners = 4;
	const Bool flat = wire && flatWire;		// (no wall: the wire alone)
	const Real dx0 = bx - ax, dy0 = by - ay, len0 = sqrtf(dx0 * dx0 + dy0 * dy0);
	if (tool == TOOL_LEVEL) {
		px[0] = ax; py[0] = ay; px[1] = bx; py[1] = ay; px[2] = bx; py[2] = by; px[3] = ax; py[3] = by;
	} else if (tool == TOOL_DIG && len0 < 20.0f) {		// (a pit: its ring)
		corners = 16;
		for (Int k = 0; k < 16; ++k) {
			px[k] = ax + cosf((Real)k * 3.14159265f / 8.0f) * kPitR;
			py[k] = ay + sinf((Real)k * 3.14159265f / 8.0f) * kPitR;
		}
	} else {
		if (len0 < 1.0f) return;
		const Real half = tool == TOOL_DIG ? kDigHalf : tool == TOOL_WALL ? (flat ? 4.0f : kWallHalf) : kRampHalf;
		const Real nx = -dy0 / len0 * half, ny = dx0 / len0 * half;
		px[0] = ax + nx; py[0] = ay + ny; px[1] = bx + nx; py[1] = by + ny;
		px[2] = bx - nx; py[2] = by - ny; px[3] = ax - nx; py[3] = ay - ny;
	}
	px[corners] = px[0]; py[corners] = py[0];
	if (wire && tool == TOOL_WALL && len0 >= 1.0f) {		// (12/12/2026) its wire: a zigzag along its middle
		const Int steps = 2 * (1 + (Int)(len0 / kCoilStep));
		ICoord2D last;
		Bool hasLast = FALSE;
		for (Int s = 0; s <= steps; ++s) {
			const Real t = (Real)s / (Real)steps, off = s == 0 || s == steps ? 0.0f : s & 1 ? 5.0f : -5.0f;
			Coord3D w;
			w.x = ax + dx0 * t - dy0 / len0 * off;
			w.y = ay + dy0 * t + dx0 / len0 * off;
			w.z = TheTerrainLogic->getGroundHeight(w.x, w.y) + 2.0f;
			ICoord2D sp;
			const Bool in = TheTacticalView->worldToScreenTriReturn(&w, &sp) == View::WTS_INSIDE_FRUSTUM;
			if (in && hasLast) TheDisplay->drawLine(last.x, last.y, sp.x, sp.y, 2.0f, 0xFFD8DCE0);
			last = sp;
			hasLast = in;
		}
	}
	for (Int e = 0; e < corners; ++e) {
		const Real dx = px[e + 1] - px[e], dy = py[e + 1] - py[e];
		const Int steps = 1 + (Int)(sqrtf(dx * dx + dy * dy) / 20.0f);
		ICoord2D last;
		Bool hasLast = FALSE;
		for (Int s = 0; s <= steps; ++s) {
			Coord3D w;
			w.x = px[e] + dx * (Real)s / (Real)steps;
			w.y = py[e] + dy * (Real)s / (Real)steps;
			w.z = TheTerrainLogic->getGroundHeight(w.x, w.y) + 1.5f;
			ICoord2D sp;
			const Bool in = TheTacticalView->worldToScreenTriReturn(&w, &sp) == View::WTS_INSIDE_FRUSTUM;
			if (in && hasLast) TheDisplay->drawLine(last.x, last.y, sp.x, sp.y, 2.0f, color);
			last = sp;
			hasLast = in;
		}
	}
	if (tool == TOOL_RAMP) {		// (its rise: an arrow from A to B)
		Coord3D a, b;
		a.set(ax, ay, TheTerrainLogic->getGroundHeight(ax, ay) + 1.5f);
		b.set(bx, by, TheTerrainLogic->getGroundHeight(bx, by) + 1.5f);
		ICoord2D sa, sb;
		if (TheTacticalView->worldToScreenTriReturn(&a, &sa) == View::WTS_INSIDE_FRUSTUM &&
			TheTacticalView->worldToScreenTriReturn(&b, &sb) == View::WTS_INSIDE_FRUSTUM) {
			TheDisplay->drawLine(sa.x, sa.y, sb.x, sb.y, 1.0f, color);
		}
	}
}

void GXTerrainWork::drawHud()
{
	if (!m_active || m_host == nullptr || TheDisplay == nullptr || TheGameLogic == nullptr) return;
	const UnsignedInt frame = TheGameLogic->getFrame();
	// the strip: a digger of the player's selected, not playing as one unit (V: its own controls)
	m_stripShown = g_gxPlayedUnit == INVALID_ID && selectedDiggers(nullptr);
	if (!m_stripShown && m_tool != TOOL_NONE) { m_tool = TOOL_NONE; m_dragging = FALSE; m_route.clear(); }
	m_buildShown = FALSE;
	for (Int k = 0; k < kBuilds && m_stripShown; ++k) m_buildShown = m_buildShown || m_build[k] != nullptr;
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	const Real ox = (Real)oi * MAP_XY_FACTOR, oy = (Real)oj * MAP_XY_FACTOR;
	// the jobs: their outlines and how far along they are
	Int slot = TXT_JOBS;
	for (size_t i = 0; i < m_jobs.size(); ++i) {
		const Job &job = m_jobs[i];
		Bool worked = FALSE;
		for (size_t d = 0; d < m_diggers.size() && !worked; ++d) worked = !m_diggers[d].jobs.empty() && m_diggers[d].jobs.front() == job.id;
		const UnsignedInt color = worked ? 0xFFFFC830 : 0xA0FFC830;
		if (job.tool == TOOL_ROAD) {
			// a road's piece: its line (laid ones are the road buffer's); the one worked: what it is doing
			drawRoadLine(job.line, color, worked ? 3.0f : 2.0f);
			if (!worked || job.line.size() < 4) continue;
			const size_t h = (job.line.size() / 4) * 2;		// (a point in its middle)
			Coord3D at;
			at.x = job.line[h] - ox;
			at.y = job.line[h + 1] - oy;
			at.z = TheTerrainLogic->getGroundHeight(at.x, at.y) + 4.0f;
			ICoord2D sp;
			if (TheTacticalView != nullptr && TheTacticalView->worldToScreenTriReturn(&at, &sp) == View::WTS_INSIDE_FRUSTUM) {
				wchar_t t[64];
				if (job.paid < job.cost) swprintf(t, 64, L"ROAD - WAITING FOR $%u", job.cost - job.paid);
				else if (!job.bedDone) swprintf(t, 64, L"ROAD BED %.0f%%", job.total > 0.0f ? 100.0f * (1.0f - job.left / job.total) : 100.0f);
				else swprintf(t, 64, job.pave ? L"ASPHALT %.0f%%" : L"GRAVEL %.0f%%", job.length > 0.0f ? 100.0f * job.laid / job.length : 100.0f);
				drawText(slot++, t, sp.x, sp.y - 8, color, 1);
			}
			continue;
		}
		drawShape(job.tool, job.ax - ox, job.ay - oy, job.bx - ox, job.by - oy, color, !job.coils.empty(), job.param < kWireRaised);
		Coord3D mid;
		mid.x = (job.ax + job.bx) * 0.5f - ox;
		mid.y = (job.ay + job.by) * 0.5f - oy;
		mid.z = TheTerrainLogic->getGroundHeight(mid.x, mid.y) + 4.0f;
		ICoord2D sp;
		if (TheTacticalView != nullptr && TheTacticalView->worldToScreenTriReturn(&mid, &sp) == View::WTS_INSIDE_FRUSTUM) {
			wchar_t t[64];
			const Real pct = job.total > 0.0f ? 100.0f * (1.0f - job.left / job.total) : 0.0f;
			if (worked && !job.coils.empty() && (job.total <= 0.0f || job.bedDone || job.waiting)) {
				// (its earth stands: how much of its wire does)
				size_t laid = 0;
				for (size_t k = 0; k < job.coils.size(); ++k) laid += job.coils[k].laid ? 1 : 0;
				if (job.waiting) swprintf(t, 64, L"WIRE - WAITING FOR $%u", kCoilCost);
				else swprintf(t, 64, L"WIRE %.0f%%", 100.0f * (Real)laid / (Real)job.coils.size());
			} else swprintf(t, 64, worked ? L"%ls %.0f%%" : L"%ls (QUEUED)", job.tool == TOOL_WALL && !job.coils.empty() ? (job.total > 0.0f ? L"WALL + WIRE" : L"WIRE") :
				kToolLabel[job.tool], pct < 0.0f ? 0.0f : pct);
			drawText(slot++, t, sp.x, sp.y - 8, color, 1);
		}
	}
	// the drag: its shape, green when it can be done, red (and why) when not
	if (m_dragging) {
		if (frame >= m_previewFrame + 5 || m_previewFrame == 0) {
			Job probe;
			m_previewOk = makeJob(m_tool, m_dragA, m_dragB, &probe, &m_previewWhy);
			m_previewFrame = frame == 0 ? 1 : frame;
		}
		const UnsignedInt color = m_previewOk ? 0xFF40FF60 : 0xFFFF4040;
		drawShape(m_tool, m_dragA.x, m_dragA.y, m_dragB.x, m_dragB.y, color, m_wallWire, m_param[TOOL_WALL] < kWireRaised);
		if (!m_previewOk && m_previewWhy != nullptr) {
			drawText(TXT_HINT, widen(m_previewWhy), m_mouseX + 18, m_mouseY + 14, color, 0);
		}
	} else if (m_tool == TOOL_ROAD) {
		drawRoute();
	} else if (m_tool != TOOL_NONE) {
		drawText(TXT_HINT, m_tool == TOOL_LEVEL ? L"DRAG A RECTANGLE: LEVEL AT THE HEIGHT WHERE YOU START (SHIFT: QUEUE)" :
			m_tool == TOOL_RAMP ? L"DRAG FROM ONE END OF THE RAMP TO THE OTHER (SHIFT: QUEUE)" :
			m_tool == TOOL_DIG ? L"DRAG ALONG THE TRENCH - ITS SPOIL ON THE LEFT; A CLICK: A PIT (SHIFT: QUEUE)" :
			!m_wallWire ? L"DRAG ALONG THE WALL - NOTHING DRIVES OVER IT (SHIFT: QUEUE)" :
			m_param[TOOL_WALL] < kWireRaised ? L"DRAG A LINE OF BARBED WIRE - INFANTRY GOES ROUND IT, TANKS FLATTEN IT (SHIFT: QUEUE)" :
			L"DRAG ALONG THE WALL - BARBED WIRE ON IT, NOTHING GETS OVER (SHIFT: QUEUE)", m_mouseX + 18, m_mouseY + 14, 0xFFFFFFFF, 0);
	}
	// its height or depth, the wheel's
	if (m_tool == TOOL_LEVEL || m_tool == TOOL_DIG || m_tool == TOOL_WALL) {
		wchar_t p[128];
		const Real v = m_param[m_tool] / 4.0f;
		if (m_tool == TOOL_LEVEL) swprintf(p, 128, v == 0.0f ? L"AT THE START'S HEIGHT  (WHEEL: HIGHER / LOWER)" : L"%+.1f M FROM THE START'S HEIGHT  (WHEEL)", v);
		else if (m_tool == TOOL_WALL && m_wallWire) {
			// (its wire's price: the drag's coils)
			const Real dx = m_dragB.x - m_dragA.x, dy = m_dragB.y - m_dragA.y;
			const Int n = m_dragging ? (Int)ceilf((sqrtf(dx * dx + dy * dy) - 3.0f) / kCoilStep) : 0;
			wchar_t price[48];
			if (n > 0) swprintf(price, 48, L"  -  WIRE $%u", (UnsignedInt)n * kCoilCost);
			else swprintf(price, 48, L"  -  WIRE $%u / 7 M", kCoilCost);
			if (m_param[TOOL_WALL] < kWireRaised) swprintf(p, 128, L"ON THE GROUND  (WHEEL: RAISED ON A WALL)%ls", price);
			else swprintf(p, 128, L"%.1f M HIGH  (WHEEL)%ls", v, price);
		}
		else swprintf(p, 128, m_tool == TOOL_DIG ? L"%.1f M DEEP  (WHEEL)" : L"%.1f M HIGH  (WHEEL)", v);
		drawText(TXT_PARAM, p, m_mouseX + 18, m_mouseY + 32, 0xFFFFE080, 0);
	}
	if (m_stripShown) drawStrip();
	if (m_buildShown) drawBuildRow();
	drawBlade();
	if (frame < m_noticeUntil && !m_notice.empty()) {
		Int sx, sy, sw, sh;
		stripRect(&sx, &sy, &sw, &sh);
		Int ny = sy - (sh + 2);
		if (m_buildShown) {		// (over the STRUCTURES row and its hint)
			Int bx, by, bw, bh;
			buildRect(&bx, &by, &bw, &bh);
			ny = by - 2 * (sh + 2);
		}
		drawText(TXT_NOTICE, m_notice, sx + sw / 2, ny, 0xFFFFE080, 1);
	}
}

/** The STRUCTURES row: each one's name and price (grey and red: not enough money), the one at the cursor lit; the
mouse over one: what it is. */
void GXTerrainWork::drawBuildRow()
{
	Int bx, by, bw, bh;
	buildRect(&bx, &by, &bw, &bh);
	const Bool big = TheDisplay->getHeight() >= 1000;
	Int title, btn;
	buildMetrics(big, &title, &btn);
	const Int line = big ? 17 : 15;
	TheDisplay->drawFillRect(bx, by, bw, bh, 0xC0101810);
	TheDisplay->drawOpenRect(bx, by, bw, bh, 1.0f, 0xFF7A8F5A);
	drawText(TXT_BTITLE, L"STRUCTURES", bx + title / 2, by + (bh - line) / 2, 0xFFD8E0B0, 1);
	Player *me = ThePlayerList != nullptr ? ThePlayerList->getLocalPlayer() : nullptr;
	const UnsignedInt money = me != nullptr && me->getMoney() != nullptr ? me->getMoney()->countMoney() : 0;
	const ThingTemplate *placing = TheInGameUI != nullptr ? TheInGameUI->getPendingPlaceType() : nullptr;
	Int at = bx + title;
	for (Int k = 0; k < kBuilds; ++k, at += btn + 4) {
		if (m_build[k] == nullptr) continue;
		const UnsignedInt cost = k == kBuildWire ? kCoilCost : me != nullptr ? (UnsignedInt)m_build[k]->calcCostToBuild(me) : 0;
		const Bool afford = money >= cost;
		const Bool on = k == kBuildWire ? m_tool == TOOL_WALL && m_wallWire && m_param[TOOL_WALL] < kWireRaised : placing == m_build[k];
		const Bool hover = m_hoverButton == BTN_BUILD + k;
		TheDisplay->drawFillRect(at, by + 3, btn, bh - 6, on ? 0xE0587A28 : hover ? 0xD0344A24 : 0xB0202A1C);
		TheDisplay->drawOpenRect(at, by + 3, btn, bh - 6, 1.0f, on ? 0xFFE0F080 : 0xFF6A7A50);
		drawText(TXT_BLABEL + k, kBuildChoice[k].label, at + btn / 2, by + 4, on ? 0xFFFFFFFF : afford ? 0xFFD0D8C0 : 0xFF8A9080, 1);
		wchar_t c[24];
		swprintf(c, 24, k == kBuildWire ? L"$%u / 7 M" : L"$%u", cost);
		drawText(TXT_BCOST + k, c, at + btn / 2, by + 4 + line, afford ? 0xFFFFD860 : 0xFFE05040, 1);
	}
	const Int k = m_hoverButton - BTN_BUILD;
	if (k >= 0 && k < kBuilds && m_build[k] != nullptr && me != nullptr) {
		wchar_t t[200];
		const UnsignedInt cost = (UnsignedInt)m_build[k]->calcCostToBuild(me);
		if (k == kBuildWire) swprintf(t, 200, L"%ls", kBuildChoice[k].about);
		else swprintf(t, 200, L"%ls  -  $%u, %d S%ls", kBuildChoice[k].about, cost,
			m_build[k]->calcTimeToBuild(me) / LOGICFRAMES_PER_SECOND, money >= cost ? L"" : L"  (NOT ENOUGH MONEY)");
		drawText(TXT_BHINT, t, m_mouseX, by - line - 6, 0xFFFFFFFF, 1);
	}
}

/** One picked: at the cursor, as the command bar's build button puts it (ControlBar::processCommandUI,
GUI_COMMAND_DOZER_CONSTRUCT) - the selected dozer builds it where it is put. Picked again: put away. */
void GXTerrainWork::placeStructure(Int k)
{
	const ThingTemplate *what = k >= 0 && k < kBuilds ? m_build[k] : nullptr;
	if (what == nullptr || TheInGameUI == nullptr || TheBuildAssistant == nullptr) return;
	if (k == kBuildWire) {
		// (12/12/2026) the barbed wire: the WALL tool with no wall under it - the wheel raises it
		const Bool on = m_tool == TOOL_WALL && m_wallWire && m_param[TOOL_WALL] < kWireRaised;
		if (TheInGameUI->getPendingPlaceType() != nullptr) TheInGameUI->placeBuildAvailable(nullptr, nullptr);
		m_tool = on ? TOOL_NONE : TOOL_WALL;
		m_wallWire = TRUE;
		m_param[TOOL_WALL] = on ? 12.0f : 0.0f;
		m_dragging = FALSE;
		m_route.clear();
		m_previewFrame = 0;
		return;
	}
	m_tool = TOOL_NONE;
	m_dragging = FALSE;
	if (TheInGameUI->getPendingPlaceType() == what) {
		TheInGameUI->placeBuildAvailable(nullptr, nullptr);
		return;
	}
	// the builder: the first selected dozer or worker
	std::vector<Object *> sel;
	selectedDiggers(&sel);
	Object *builder = nullptr;
	for (size_t i = 0; i < sel.size() && builder == nullptr; ++i) {
		if (sel[i]->isKindOf(KINDOF_DOZER) && sel[i]->getDrawable() != nullptr) builder = sel[i];
	}
	if (builder == nullptr) {
		notice(L"A DOZER OR A WORKER BUILDS THESE");
		return;
	}
	// alone in the selection: the logic builds with the selection's one object (GameLogic::onDozerConstruct) - as a
	// click on it selects it (SelectionXlat's selectSingleDrawableWithoutSound)
	const DrawableList *list = TheInGameUI->getAllSelectedDrawables();
	if (list == nullptr || list->size() != 1 || list->front() != builder->getDrawable()) {
		TheInGameUI->deselectAllDrawables();
		TheInGameUI->selectDrawable(builder->getDrawable());
		GameMessage *msg = TheMessageStream->appendMessage(GameMessage::MSG_CREATE_SELECTED_GROUP_NO_SOUND);
		msg->appendBooleanArgument(TRUE);
		msg->appendObjectIDArgument(builder->getID());
	}
	const CanMakeType cmt = TheBuildAssistant->canMakeUnit(builder, what);
	if (cmt == CANMAKE_NO_MONEY) {
		if (TheEva != nullptr) TheEva->setShouldPlay(EVA_InsufficientFunds);
		TheInGameUI->message("GUI:NotEnoughMoneyToBuild");
		return;
	}
	if (cmt == CANMAKE_MAXED_OUT_FOR_PLAYER) {
		TheInGameUI->message("GUI:UnitMaxedOut");
		return;
	}
	if (cmt != CANMAKE_OK) {
		notice(L"IT CANNOT BE BUILT NOW");
		log("structures: %s refused (%d)", kBuildChoice[k].tmpl, (Int)cmt);
		return;
	}
	TheInGameUI->placeBuildAvailable(what, builder->getDrawable());
}

// ------------------------------------------------------------------------------------------------ the roads
/** The bed's flat half width: the wider of the two roads (so asphalt laid on gravel fits it) and a cell and a half more -
the road buffer lifts a road to the highest corner of the cells under it (W3DRoadBuffer, getMaxCellHeight): a corner on
the bed's slope beside it lifts the whole road off the ground (12/12/2026, the owner: "they are above the ground"). */
Real GXTerrainWork::roadBedHalf() const
{
	if (m_host == nullptr) return 32.0f;
	const Real g = m_host->terrainRoadWidth(1), a = m_host->terrainRoadWidth(2);
	return 0.5f * (g > a ? g : a) + 1.5f * MAP_XY_FACTOR;
}

GXTerrainWork::RoadPiece *GXTerrainWork::findPiece(Int id)
{
	for (size_t i = 0; i < m_pieces.size() && id != 0; ++i) {
		if (m_pieces[i].id == id) return &m_pieces[i];
	}
	return nullptr;
}

/** The player's piece nearest absolute (ax, ay) within `radius`: its id, or 0. */
Int GXTerrainWork::pieceAt(Real ax, Real ay, Real radius) const
{
	Real best = radius * radius;
	Int id = 0;
	for (size_t i = 0; i < m_pieces.size(); ++i) {
		const std::vector<Real> &l = m_pieces[i].line;
		for (size_t k = 0; k + 3 < l.size(); k += 2) {
			const Real d2 = segDist2(ax, ay, l[k], l[k + 1], l[k + 2], l[k + 3], nullptr);
			if (d2 < best) { best = d2; id = m_pieces[i].id; }
		}
	}
	return id;
}

/** An end of a route near a road (kRoadSnap): onto it - an end of a piece of the player's, laid or to be (the road goes
on from there), else a piece's line, else the world's road (GXTerrainHost::terrainRoadSnap). Absolute units. */
Bool GXTerrainWork::snapRoad(Real *ax, Real *ay) const
{
	Real best = kRoadSnap * kRoadSnap, bx = 0.0f, by = 0.0f;
	Bool found = FALSE;
	auto ends = [&](const std::vector<Real> &l) {
		if (l.size() < 4) return;
		for (Int e = 0; e < 2; ++e) {
			const Real x = e == 0 ? l[0] : l[l.size() - 2], y = e == 0 ? l[1] : l.back();
			const Real d2 = (x - *ax) * (x - *ax) + (y - *ay) * (y - *ay);
			if (d2 < best) { best = d2; bx = x; by = y; found = TRUE; }
		}
	};
	for (size_t i = 0; i < m_pieces.size(); ++i) ends(m_pieces[i].line);
	for (size_t i = 0; i < m_jobs.size(); ++i) {
		if (m_jobs[i].tool == TOOL_ROAD && !m_jobs[i].pave) ends(m_jobs[i].line);
	}
	if (!found) {
		best = kRoadSnap * kRoadSnap * 0.5f;
		for (size_t i = 0; i < m_pieces.size(); ++i) {
			const std::vector<Real> &l = m_pieces[i].line;
			for (size_t k = 0; k + 3 < l.size(); k += 2) {
				Real t = 0.0f;
				const Real d2 = segDist2(*ax, *ay, l[k], l[k + 1], l[k + 2], l[k + 3], &t);
				if (d2 < best) { best = d2; bx = l[k] + (l[k + 2] - l[k]) * t; by = l[k + 1] + (l[k + 3] - l[k + 1]) * t; found = TRUE; }
			}
		}
	}
	if (found) { *ax = bx; *ay = by; return TRUE; }
	if (m_host == nullptr) return FALSE;
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	Real x = *ax - (Real)oi * MAP_XY_FACTOR, y = *ay - (Real)oj * MAP_XY_FACTOR;
	if (!m_host->terrainRoadSnap(&x, &y, kRoadSnap)) return FALSE;
	*ax = x + (Real)oi * MAP_XY_FACTOR;
	*ay = y + (Real)oj * MAP_XY_FACTOR;
	return TRUE;
}

/** The route through `pts` (absolute units): its ends on a road near them, its corners rounded, sampled a cell apart
along it, the bed's height at each (no steeper than kRoadGrade, its ends at the ground's). FALSE: not buildable (why),
or not yet a route (no why). */
Bool GXTerrainWork::planRoute(const std::vector<Coord3D> &pts, RoutePlan *plan) const
{
	plan->samples.clear();
	plan->length = 0.0f;
	plan->cost = 0;
	plan->why = nullptr;
	plan->ok = FALSE;
	if (m_host == nullptr || TheTerrainLogic == nullptr) { plan->why = "NOT HERE"; return FALSE; }
	std::vector<Coord3D> p;
	for (size_t k = 0; k < pts.size(); ++k) {
		if (!p.empty() && fabsf(pts[k].x - p.back().x) + fabsf(pts[k].y - p.back().y) < 4.0f) continue;
		p.push_back(pts[k]);
	}
	if (p.size() < 2) return FALSE;
	snapRoad(&p.front().x, &p.front().y);
	snapRoad(&p.back().x, &p.back().y);
	// the corners rounded: arcs of kRoadBend (less where a leg is short), 9 degrees a step at most - the road buffer draws
	// a turn under ~27 degrees as a smooth join, a sharper one as a tile curve or a hard corner
	std::vector<Real> line;
	line.push_back(p[0].x);
	line.push_back(p[0].y);
	for (size_t k = 1; k + 1 < p.size(); ++k) {
		const Real ax = p[k].x - p[k - 1].x, ay = p[k].y - p[k - 1].y, bx = p[k + 1].x - p[k].x, by = p[k + 1].y - p[k].y;
		const Real la = sqrtf(ax * ax + ay * ay), lb = sqrtf(bx * bx + by * by);
		if (la < 1.0f || lb < 1.0f) continue;
		const Real ux = ax / la, uy = ay / la, vx = bx / lb, vy = by / lb;
		Real cs = ux * vx + uy * vy;
		cs = cs < -1.0f ? -1.0f : cs > 1.0f ? 1.0f : cs;
		const Real turn = acosf(cs);
		if (turn < 0.035f || turn > 3.0f) {		// (straight on; or back the way it came)
			line.push_back(p[k].x);
			line.push_back(p[k].y);
			continue;
		}
		Real t = kRoadBend * tanf(turn * 0.5f);
		const Real tmax = 0.45f * (la < lb ? la : lb);
		if (t > tmax) t = tmax;
		const Real r = t / tanf(turn * 0.5f);
		const Real side = ux * vy - uy * vx > 0.0f ? 1.0f : -1.0f;		// (a left turn: its centre on the left)
		const Real sx = p[k].x - ux * t, sy = p[k].y - uy * t;
		const Real cx = sx - uy * r * side, cy = sy + ux * r * side;
		const Real a0 = atan2f(sy - cy, sx - cx);
		const Int n = 1 + (Int)(turn / 0.157f);
		for (Int s = 0; s <= n; ++s) {
			const Real a = a0 + side * turn * (Real)s / (Real)n;
			line.push_back(cx + cosf(a) * r);
			line.push_back(cy + sinf(a) * r);
		}
	}
	line.push_back(p.back().x);
	line.push_back(p.back().y);
	auto segLen = [&line](size_t k) {
		const Real dx = line[k + 2] - line[k], dy = line[k + 3] - line[k + 1];
		return sqrtf(dx * dx + dy * dy);
	};
	Real total = 0.0f;
	for (size_t k = 0; k + 3 < line.size(); k += 2) total += segLen(k);
	plan->length = total;
	if (total < 40.0f) return FALSE;
	if (total > kRoadMax) { plan->why = "TOO LONG - 1.5 KM AT MOST AT A TIME"; return FALSE; }
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	const Real ox = (Real)oi * MAP_XY_FACTOR, oy = (Real)oj * MAP_XY_FACTOR;
	const Int n = (Int)ceilf(total / kRoadStep);
	const Real step = total / (Real)n;
	plan->samples.reserve((size_t)n + 1);
	size_t seg = 0;		// (line[seg .. seg + 3]: the segment the sample is on)
	Real segStart = 0.0f;
	for (Int i = 0; i <= n; ++i) {
		const Real s = i == n ? total : step * (Real)i;
		while (seg + 5 < line.size() && s > segStart + segLen(seg)) { segStart += segLen(seg); seg += 2; }
		const Real len = segLen(seg);
		Real f = len > 0.0f ? (s - segStart) / len : 0.0f;
		f = f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f;
		RouteSample rs;
		rs.x = line[seg] + (line[seg + 2] - line[seg]) * f;
		rs.y = line[seg + 1] + (line[seg + 3] - line[seg + 1]) * f;
		rs.s = s;
		const Real wx = rs.x - ox, wy = rs.y - oy;
		Real cell = 0.0f;
		if (plan->why == nullptr && !m_host->terrainRead((Int)floorf(rs.x / MAP_XY_FACTOR + 0.5f), (Int)floorf(rs.y / MAP_XY_FACTOR + 0.5f), 1, 1, &cell))
			plan->why = "THE GROUND THERE IS NOT LOADED";
		rs.ground = TheTerrainLogic->getGroundHeight(wx, wy);
		if (plan->why == nullptr && TheTerrainLogic->isUnderwater(wx, wy)) plan->why = "NOT ACROSS WATER - NO BRIDGES YET";
		rs.z = rs.ground;
		plan->samples.push_back(rs);
	}
	// the bed: no steeper than kRoadGrade - halfway between the deepest cut the ground allows at that grade (u: as high as
	// it may be, nowhere over the ground) and the highest fill (l: as low as it may be, nowhere under it); both keep the
	// grade, so their mean does - about as much cut as filled
	const size_t m = plan->samples.size();
	const Real g = kRoadGrade * step;
	std::vector<Real> u(m), l(m);
	for (size_t k = 0; k < m; ++k) u[k] = l[k] = plan->samples[k].ground;
	for (size_t k = 1; k < m; ++k) {
		if (u[k] > u[k - 1] + g) u[k] = u[k - 1] + g;
		if (l[k] < l[k - 1] - g) l[k] = l[k - 1] - g;
	}
	for (size_t k = m - 1; k-- > 0;) {
		if (u[k] > u[k + 1] + g) u[k] = u[k + 1] + g;
		if (l[k] < l[k + 1] - g) l[k] = l[k + 1] - g;
	}
	// (12/12/2026) and no corners in it: three passes of a moving mean 25 m wide. Past its ends the line turned over itself,
	// so a slope stays a slope there and the ends stay where they are; a mean of slopes is no steeper than they are
	for (size_t k = 0; k < m; ++k) u[k] = 0.5f * (u[k] + l[k]);
	const Int r = m > 1 ? (Int)(50.0f / step < (Real)(m - 1) ? 50.0f / step : (Real)(m - 1)) : 0, last = (Int)m - 1;
	for (Int pass = 0; pass < 3 && r > 0; ++pass) {
		for (Int k = 0; k <= last; ++k) {
			Real sum = 0.0f;
			for (Int q = k - r; q <= k + r; ++q) sum += q < 0 ? 2.0f * u[0] - u[-q] : q > last ? 2.0f * u[last] - u[2 * last - q] : u[q];
			l[k] = sum / (Real)(2 * r + 1);
		}
		u.swap(l);
	}
	for (size_t k = 0; k < m; ++k) plan->samples[k].z = u[k];
	// its ends at the ground's height (a junction, the land round it), eased in at half the grade
	for (Int e = 0; e < 2; ++e) {
		const size_t at = e == 0 ? 0 : m - 1;
		const Real d = plan->samples[at].ground - plan->samples[at].z;
		if (fabsf(d) < 0.1f) continue;
		const Real span = fabsf(d) / (kRoadGrade * 0.5f) > 40.0f ? fabsf(d) / (kRoadGrade * 0.5f) : 40.0f;
		for (size_t k = 0; k < m; ++k) {
			const Real dist = e == 0 ? plan->samples[k].s : total - plan->samples[k].s;
			if (dist < span) plan->samples[k].z += d * smooth(1.0f - dist / span);
		}
	}
	for (size_t k = 0; k < m && plan->why == nullptr; ++k) {
		if (fabsf(plan->samples[k].z - plan->samples[k].ground) > kRoadDeep) plan->why = "TOO STEEP WHERE IT IS RED - GO ROUND THE HILL OR ZIGZAG UP IT";
	}
	// no building on its bed (what a building clears - fences, shrubs - goes when it is begun)
	if (plan->why == nullptr && ThePartitionManager != nullptr) {
		const Real bed = m_roadBedHalf;
		for (size_t k0 = 0; k0 < m && plan->why == nullptr; k0 += 12) {
			const size_t k1 = k0 + 12 < m ? k0 + 12 : m;
			const RouteSample &c = plan->samples[(k0 + k1) / 2];
			Coord3D mid;
			mid.set(c.x - ox, c.y - oy, 0.0f);
			ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(&mid, 6.0f * step + bed + 150.0f, FROM_CENTER_2D, nullptr);
			MemoryPoolObjectHolder hold(iter);
			for (Object *obj = iter->first(); obj != nullptr && plan->why == nullptr; obj = iter->next()) {
				if (!obj->isKindOf(KINDOF_STRUCTURE) || obj->isEffectivelyDead() || obj->isKindOf(KINDOF_CLEARED_BY_BUILD) ||
					obj->isKindOf(KINDOF_BRIDGE) || obj->isKindOf(KINDOF_BRIDGE_TOWER)) continue;
				const Coord3D *op = obj->getPosition();
				const Real rad = obj->getGeometryInfo().getBoundingCircleRadius() * 0.8f + bed;
				for (size_t k = k0; k < k1; ++k) {
					const Real dx = plan->samples[k].x - ox - op->x, dy = plan->samples[k].y - oy - op->y;
					if (dx * dx + dy * dy < rad * rad) { plan->why = "A BUILDING STANDS IN THE WAY"; break; }
				}
			}
		}
	}
	plan->cost = roadCost(total, 1);
	plan->ok = plan->why == nullptr;
	return plan->ok;
}

/** A piece of a planned route, its samples s0..s1: its bed's cells (the profile across the bed, its sides eased into the
land - wider where it is cut or filled deeper), and the centre line its surface is laid along. */
Bool GXTerrainWork::makeRoadJob(const RoutePlan &plan, size_t s0, size_t s1, Real bedHalf, Job *job) const
{
	const std::vector<RouteSample> &S = plan.samples;
	const size_t m = S.size();
	if (m_host == nullptr || s1 <= s0 || s1 >= m) return FALSE;
	Real deep = 0.0f;
	Real x0 = S[s0].x, x1 = x0, y0 = S[s0].y, y1 = y0;
	for (size_t k = s0; k <= s1; ++k) {
		const Real d = fabsf(S[k].z - S[k].ground);
		deep = d > deep ? d : deep;
		x0 = S[k].x < x0 ? S[k].x : x0; x1 = S[k].x > x1 ? S[k].x : x1;
		y0 = S[k].y < y0 ? S[k].y : y0; y1 = S[k].y > y1 ? S[k].y : y1;
	}
	const Real reach = bedHalf + kRoadFeather + deep + MAP_XY_FACTOR;
	job->i0 = (Int)floorf((x0 - reach) / MAP_XY_FACTOR);
	job->j0 = (Int)floorf((y0 - reach) / MAP_XY_FACTOR);
	job->w = (Int)ceilf((x1 + reach) / MAP_XY_FACTOR) - job->i0 + 1;
	job->h = (Int)ceilf((y1 + reach) / MAP_XY_FACTOR) - job->j0 + 1;
	const size_t cells = (size_t)job->w * job->h;
	std::vector<Real> orig(cells);
	if (!m_host->terrainRead(job->i0, job->j0, job->w, job->h, orig.data())) return FALSE;
	job->tool = TOOL_ROAD;
	job->param = 0.0f;
	job->started = FALSE;
	job->target.assign(cells, 0.0f);
	job->mask.assign(cells, 0);
	job->total = 0.0f;
	// the samples a cell might be nearest to: this piece's and a reach either side (a cell nearest the next piece's is its)
	size_t k0 = s0, k1 = s1;
	while (k0 > 0 && S[k0 - 1].s >= S[s0].s - reach) --k0;
	while (k1 + 1 < m && S[k1 + 1].s <= S[s1].s + reach) ++k1;
	for (Int j = 0; j < job->h; ++j) {
		for (Int i = 0; i < job->w; ++i) {
			const size_t c = (size_t)j * job->w + i;
			const Real px = (Real)(job->i0 + i) * MAP_XY_FACTOR, py = (Real)(job->j0 + j) * MAP_XY_FACTOR;
			const Real z0 = orig[c];
			job->target[c] = z0;
			Real best = 1.0e30f, zc = 0.0f, gc = 0.0f, sc = 0.0f;
			for (size_t k = k0; k < k1; ++k) {
				Real t = 0.0f;
				const Real d2 = segDist2(px, py, S[k].x, S[k].y, S[k + 1].x, S[k + 1].y, &t);
				if (d2 < best) {
					best = d2;
					zc = S[k].z + (S[k + 1].z - S[k].z) * t;
					gc = S[k].ground + (S[k + 1].ground - S[k].ground) * t;
					sc = S[k].s + (S[k + 1].s - S[k].s) * t;
				}
			}
			if ((s0 > 0 && sc < S[s0].s - 0.01f) || (s1 + 1 < m && sc >= S[s1].s)) continue;		// (a neighbour's)
			const Real d = sqrtf(best);
			if (d >= reach) continue;
			const Real fe = kRoadFeather + fabsf(zc - gc);
			const Real z = d <= bedHalf ? zc : zc + (z0 - zc) * smooth((d - bedHalf) / fe);
			job->target[c] = z;
			if (d <= bedHalf + MAP_XY_FACTOR * 0.5f || fabsf(z - z0) > kDone) {
				job->mask[c] = 1;
				job->total += fabsf(z - z0);
			}
		}
	}
	job->left = job->total;
	// its centre line for the road buffer: its ends, the samples where it bends (over 3 degrees from the last kept), one
	// at least every 40 m
	job->line.clear();
	job->line.push_back(S[s0].x);
	job->line.push_back(S[s0].y);
	size_t last = s0;
	for (size_t k = s0 + 1; k < s1; ++k) {
		const Real ax = S[k].x - S[last].x, ay = S[k].y - S[last].y, bx = S[k + 1].x - S[k].x, by = S[k + 1].y - S[k].y;
		const Real la = sqrtf(ax * ax + ay * ay), lb = sqrtf(bx * bx + by * by);
		const Bool bend = la > 0.0f && lb > 0.0f && (ax * bx + ay * by) / (la * lb) < 0.9986f;
		if (bend || S[k].s - S[last].s >= 160.0f) {
			job->line.push_back(S[k].x);
			job->line.push_back(S[k].y);
			last = k;
		}
	}
	job->line.push_back(S[s1].x);
	job->line.push_back(S[s1].y);
	job->length = S[s1].s - S[s0].s;
	job->laid = 0.0f;
	job->surface = 1;
	job->pave = FALSE;
	job->bedDone = FALSE;
	job->cost = roadCost(job->length, 1);
	job->paid = 0;
	job->ax = S[s0].x; job->ay = S[s0].y; job->bx = S[s1].x; job->by = S[s1].y;
	return TRUE;
}

/** The route clicked: its pieces, ~kRoadPiece each, to the selected diggers in order (Shift: after what they have). */
Bool GXTerrainWork::commitRoad(Bool queue)
{
	std::vector<Object *> crew;
	if (!selectedDiggers(&crew)) return FALSE;
	RoutePlan plan;
	if (!planRoute(m_route, &plan)) {
		notice(widen(plan.why != nullptr ? plan.why : "CLICK AT LEAST TWO POINTS 10 M APART").c_str());
		return FALSE;
	}
	const Int road = m_nextRoad++;
	const size_t m = plan.samples.size();
	std::vector<Int> ids;
	size_t s0 = 0;
	Int seq = 0;
	while (s0 + 1 < m) {
		size_t s1 = s0 + 1;
		while (s1 + 1 < m && plan.samples[s1].s - plan.samples[s0].s < kRoadPiece) ++s1;
		if (s1 + 1 < m && plan.samples[m - 1].s - plan.samples[s1].s < kRoadPiece * 0.5f) s1 = m - 1;	// (a short rest: with this one)
		Job job;
		if (!makeRoadJob(plan, s0, s1, m_roadBedHalf, &job)) {
			notice(L"THE GROUND THERE IS NOT LOADED - THE ROAD STOPS SHORT");
			break;
		}
		job.id = m_nextJob++;
		job.piece = m_nextPiece++;
		job.road = road;
		job.seq = seq++;
		m_jobs.push_back(job);
		ids.push_back(job.id);
		s0 = s1;
	}
	if (ids.empty()) return FALSE;
	assignCrew(crew, ids, queue);
	log("roads: road %d, %.0f m in %d pieces, $%u, %d digger(s)%s", road, plan.length / 4.0f, (Int)ids.size(), plan.cost,
		(Int)crew.size(), queue ? " (queued)" : "");
	return TRUE;
}

/** ASPHALT: the gravel pieces of road `road` paved, one after another from the end nearer the crew. */
void GXTerrainWork::commitPave(Int road, Bool queue)
{
	std::vector<Object *> crew;
	if (!selectedDiggers(&crew) || crew.empty() || m_host == nullptr) return;
	std::vector<const RoadPiece *> todo;
	for (size_t i = 0; i < m_pieces.size(); ++i) {
		const RoadPiece &p = m_pieces[i];
		if (p.road != road || p.surface != 1 || p.line.size() < 4) continue;
		Bool queued = FALSE;
		for (size_t j = 0; j < m_jobs.size() && !queued; ++j) queued = m_jobs[j].tool == TOOL_ROAD && m_jobs[j].pave && m_jobs[j].piece == p.id;
		if (!queued) todo.push_back(&p);
	}
	if (todo.empty()) { notice(L"IT IS PAVED ALREADY"); return; }
	std::sort(todo.begin(), todo.end(), [](const RoadPiece *a, const RoadPiece *b) { return a->seq < b->seq; });
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	const Coord3D *cp = crew[0]->getPosition();
	const Real cx = cp->x + (Real)oi * MAP_XY_FACTOR, cy = cp->y + (Real)oj * MAP_XY_FACTOR;
	const std::vector<Real> &f = todo.front()->line, &b = todo.back()->line;
	const Real df = (f[0] - cx) * (f[0] - cx) + (f[1] - cy) * (f[1] - cy);
	const Real db = (b[b.size() - 2] - cx) * (b[b.size() - 2] - cx) + (b.back() - cy) * (b.back() - cy);
	if (db < df) std::reverse(todo.begin(), todo.end());
	std::vector<Int> ids;
	UnsignedInt cost = 0;
	Real len = 0.0f;
	for (size_t i = 0; i < todo.size(); ++i) {
		const RoadPiece &p = *todo[i];
		Job job;
		job.id = m_nextJob++;
		job.tool = TOOL_ROAD;
		job.param = 0.0f;
		job.i0 = (Int)floorf(p.line[0] / MAP_XY_FACTOR);
		job.j0 = (Int)floorf(p.line[1] / MAP_XY_FACTOR);
		job.w = job.h = 1;
		job.target.assign(1, 0.0f);
		job.mask.assign(1, 0);
		job.total = job.left = 0.0f;
		job.ax = p.line[0]; job.ay = p.line[1]; job.bx = p.line[p.line.size() - 2]; job.by = p.line.back();
		job.started = TRUE;
		job.piece = p.id;
		job.road = p.road;
		job.seq = p.seq;
		job.surface = 2;
		job.pave = TRUE;
		job.bedDone = TRUE;
		job.line = p.line;
		job.length = p.length;
		job.cost = roadCost(p.length, 2);
		cost += job.cost;
		len += p.length;
		m_jobs.push_back(job);
		ids.push_back(job.id);
	}
	assignCrew(crew, ids, queue);
	log("roads: road %d paved, %.0f m in %d pieces, $%u, %d digger(s)%s", road, len / 4.0f, (Int)ids.size(), cost,
		(Int)crew.size(), queue ? " (queued)" : "");
}

/** A click on the ground with ROAD in hand: GRAVEL - a point of the route (the last one again: built); ASPHALT - the
gravel road clicked paved. */
void GXTerrainWork::roadClick(const Coord3D &ground, Bool queue)
{
	if (m_host == nullptr) return;
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	Coord3D a = ground;
	a.x += (Real)oi * MAP_XY_FACTOR;
	a.y += (Real)oj * MAP_XY_FACTOR;
	if (m_roadSurface == 2) {
		const RoadPiece *p = findPiece(pieceAt(a.x, a.y, 30.0f));
		if (p == nullptr) { notice(L"CLICK ON A GRAVEL ROAD YOU BUILT"); return; }
		if (p->surface != 1) { notice(L"IT IS PAVED ALREADY"); return; }
		commitPave(p->road, queue);
		if (!queue) m_tool = TOOL_NONE;
		return;
	}
	if (!m_route.empty()) {
		const Real dx = a.x - m_route.back().x, dy = a.y - m_route.back().y;
		if (dx * dx + dy * dy < 24.0f * 24.0f) { roadFinishRoute(queue); return; }
	}
	if ((Int)m_route.size() >= kRoutePoints) { notice(L"32 POINTS AT MOST - CLICK THE LAST ONE AGAIN TO BUILD"); return; }
	m_route.push_back(a);
	m_previewFrame = 0;
}

void GXTerrainWork::roadFinishRoute(Bool queue)
{
	if (m_route.size() < 2) { notice(L"CLICK WHERE THE ROAD GOES ON, THEN THE LAST POINT AGAIN"); return; }
	if (!commitRoad(queue)) return;		// (refused: the route stays, to be put right - the right button: a point back)
	m_route.clear();
	m_previewFrame = 0;
	if (!queue) m_tool = TOOL_NONE;
}

/** A road's piece is paid when it is begun; without the money it waits (said now and then). */
Bool GXTerrainWork::roadPay(Job &job)
{
	if (job.paid >= job.cost) return TRUE;
	Player *me = ThePlayerList != nullptr ? ThePlayerList->getLocalPlayer() : nullptr;
	Money *money = me != nullptr ? me->getMoney() : nullptr;
	if (money == nullptr) return FALSE;
	const UnsignedInt want = job.cost - job.paid;
	if (money->countMoney() < want) {
		const UnsignedInt frame = TheGameLogic->getFrame();
		if (frame >= m_roadWaitSaid) {
			m_roadWaitSaid = frame + 10 * LOGICFRAMES_PER_SECOND;
			wchar_t t[96];
			swprintf(t, 96, L"NOT ENOUGH MONEY - THE ROAD WAITS FOR $%u", want);
			notice(t);
			if (TheEva != nullptr) TheEva->setShouldPlay(EVA_InsufficientFunds);
		}
		return FALSE;
	}
	job.paid += money->withdraw(want, FALSE);
	return job.paid >= job.cost;
}

/** A road's piece, its bed shaped: the crew drives along it to and fro, the surface laid while one of them is on it (a
dozer kRoadRate a second, a worker 40 % of it); all of it laid - drawn, and faster. TRUE then. */
Bool GXTerrainWork::roadLay(Job &job, Real dt, std::vector<Digger *> &crew)
{
	const size_t pts = job.line.size() / 2;
	if (pts < 2) return TRUE;
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	const Real ox = (Real)oi * MAP_XY_FACTOR, oy = (Real)oj * MAP_XY_FACTOR;
	const Real onLine = m_roadBedHalf + 40.0f;
	const UnsignedInt frame = TheGameLogic->getFrame();
	Real rate = 0.0f;
	for (size_t c = 0; c < crew.size(); ++c) {
		Digger &d = *crew[c];
		Object *obj = TheGameLogic->findObjectByID(d.id);
		if (obj == nullptr) continue;
		const Coord3D *p = obj->getPosition();
		const Real ax = p->x + ox, ay = p->y + oy;
		Real best = 1.0e30f;
		for (size_t k = 0; k + 1 < pts; ++k) {
			const Real d2 = segDist2(ax, ay, job.line[2 * k], job.line[2 * k + 1], job.line[2 * k + 2], job.line[2 * k + 3], nullptr);
			best = d2 < best ? d2 : best;
		}
		// (12/12/2026: one that can get no nearer - a steep bank - lays it from where it stands, within 100 m)
		const Bool stuck = frame > d.stillSince + 3 * LOGICFRAMES_PER_SECOND && best <= kFarMost * kFarMost * MAP_XY_FACTOR * MAP_XY_FACTOR;
		if (best <= onLine * onLine || stuck) rate += kRoadRate[job.surface == 2 ? 2 : 1] * (obj->isKindOf(KINDOF_INFANTRY) ? 0.4f : 1.0f);
		// to and fro: to the end of it farther from it, each time it stands
		AIUpdateInterface *ai = obj->getAIUpdateInterface();
		if (ai == nullptr || (d.hasWaypoint && (ai->isMoving() || frame < d.orderedFrame + LOGICFRAMES_PER_SECOND))) continue;
		const Real sx = job.line[0], sy = job.line[1], ex = job.line[2 * pts - 2], ey = job.line[2 * pts - 1];
		const Bool toEnd = (ax - ex) * (ax - ex) + (ay - ey) * (ay - ey) > (ax - sx) * (ax - sx) + (ay - sy) * (ay - sy);
		Coord3D to;
		to.x = (toEnd ? ex : sx) - ox;
		to.y = (toEnd ? ey : sy) - oy;
		to.z = TheTerrainLogic->getGroundHeight(to.x, to.y);
		ai->aiMoveToPosition(&to, CMD_FROM_AI);
		d.waypoint = to;
		d.hasWaypoint = TRUE;
		d.orderedFrame = frame;
	}
	job.laid += rate * dt;
	if (job.laid < job.length) return FALSE;
	layPiece(job);
	return TRUE;
}

/** A piece laid (or paved): kept, drawn by the road buffer from its next rebuild, faster at once (the host's). */
void GXTerrainWork::layPiece(const Job &job)
{
	if (job.pave) {
		RoadPiece *p = findPiece(job.piece);
		if (p != nullptr) p->surface = 2;
	} else {
		RoadPiece p;
		p.id = job.piece;
		p.road = job.road;
		p.seq = job.seq;
		p.surface = job.surface;
		p.line = job.line;
		p.length = job.length;
		m_pieces.push_back(p);
		paintRoadBand(job.line, job.surface);
	}
	m_host->terrainRoadSet(job.piece, job.line, job.surface, !job.pave);
	log("roads: piece %d of road %d %s (%.0f m, $%u)", job.piece, job.road, job.pave ? "paved" : "laid", job.length / 4.0f, job.paid);
	Bool more = FALSE;
	for (size_t i = 0; i < m_jobs.size() && !more; ++i) more = m_jobs[i].tool == TOOL_ROAD && m_jobs[i].road == job.road && m_jobs[i].id != job.id;
	if (!more) notice(job.pave ? L"THE ROAD IS PAVED" : L"THE ROAD IS BUILT");
}

/** The blade's ROAD: the dozer's track, a point every few metres (on a straight: the last one moved on), a piece laid each
kRoadPiece driven - paid then (no money: the bed is cut, no gravel laid, said); `end` - let go, or another tool: the rest
laid. `p`: window units. */
void GXTerrainWork::bladeRoadPoint(const Coord3D &p, Bool end)
{
	if (m_host == nullptr) return;
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	const Real ax = p.x + (Real)oi * MAP_XY_FACTOR, ay = p.y + (Real)oj * MAP_XY_FACTOR;
	Bool joined = FALSE;
	if (!end) {
		if (m_bladeRoad.empty()) {
			Real sx = ax, sy = ay;
			snapRoad(&sx, &sy);		// (begun by a road: joined to it)
			m_bladeRoad.push_back(sx);
			m_bladeRoad.push_back(sy);
			m_bladeRoadLen = 0.0f;
			if (m_bladeRoadId == 0) { m_bladeRoadId = m_nextRoad++; m_bladeRoadSeq = 0; m_bladeRoadGraded = FALSE; }
			return;
		}
		const size_t n = m_bladeRoad.size();
		const Real lx = m_bladeRoad[n - 2], ly = m_bladeRoad[n - 1];
		const Real d = sqrtf((ax - lx) * (ax - lx) + (ay - ly) * (ay - ly));
		if (d < 24.0f) return;
		Bool moved = FALSE;
		if (n >= 4) {
			const Real px = m_bladeRoad[n - 4], py = m_bladeRoad[n - 3];
			const Real ux = lx - px, uy = ly - py, lu = sqrtf(ux * ux + uy * uy);
			const Real span = sqrtf((ax - px) * (ax - px) + (ay - py) * (ay - py));
			if (lu > 0.0f && ((ax - lx) * ux + (ay - ly) * uy) / (lu * d) > 0.9986f && span < 160.0f) {
				m_bladeRoadLen += span - lu;
				m_bladeRoad[n - 2] = ax;
				m_bladeRoad[n - 1] = ay;
				moved = TRUE;
			}
		}
		if (!moved) {
			m_bladeRoad.push_back(ax);
			m_bladeRoad.push_back(ay);
			m_bladeRoadLen += d;
		}
		if (m_bladeRoadLen < kRoadPiece) return;
	} else {
		if (m_bladeRoad.size() < 4 || m_bladeRoadLen < 40.0f) {
			m_bladeRoad.clear();
			m_bladeRoadLen = 0.0f;
			m_bladeRoadId = 0;
			return;
		}
		joined = snapRoad(&m_bladeRoad[m_bladeRoad.size() - 2], &m_bladeRoad[m_bladeRoad.size() - 1]);	// (ended by a road: joined to it)
	}
	// (12/12/2026) its bed finished first: exactly the blade's height line along, flat across, going on from the last piece's end
	const Real holdZ = m_bladeRoadZ;
	if (gradeRoad(m_bladeRoad, m_bladeRoadGraded ? &holdZ : nullptr, joined, &m_bladeRoadZ))
		m_bladeRoadGraded = TRUE;
	const UnsignedInt cost = roadCost(m_bladeRoadLen, 1) + (m_bladeSurface == 2 ? roadCost(m_bladeRoadLen, 2) : 0);
	Player *me = ThePlayerList != nullptr ? ThePlayerList->getLocalPlayer() : nullptr;
	Money *money = me != nullptr ? me->getMoney() : nullptr;
	if (money == nullptr || money->countMoney() < cost) {
		notice(L"NOT ENOUGH MONEY FOR THE ROAD - THE BED IS CUT, NOTHING LAID ON IT");
		if (TheEva != nullptr) TheEva->setShouldPlay(EVA_InsufficientFunds);
	} else {
		money->withdraw(cost, FALSE);
		RoadPiece piece;
		piece.id = m_nextPiece++;
		piece.road = m_bladeRoadId;
		piece.seq = m_bladeRoadSeq++;
		piece.surface = m_bladeSurface;
		piece.line = m_bladeRoad;
		piece.length = m_bladeRoadLen;
		m_pieces.push_back(piece);
		paintRoadBand(piece.line, piece.surface);
		m_host->terrainRoadSet(piece.id, piece.line, piece.surface, TRUE);
		log("roads: the blade laid piece %d of road %d (%s, %.0f m, $%u)", piece.id, piece.road, piece.surface == 2 ? "asphalt" : "gravel",
			piece.length / 4.0f, cost);
	}
	// the next piece goes on from here
	const Real lx = m_bladeRoad[m_bladeRoad.size() - 2], ly = m_bladeRoad.back();
	m_bladeRoad.clear();
	m_bladeRoadLen = 0.0f;
	if (end) { m_bladeRoadId = 0; m_bladeRoadGraded = FALSE; return; }
	m_bladeRoad.push_back(lx);
	m_bladeRoad.push_back(ly);
}

/** A road's bed finished as a grader would (12/12/2026, the owner: "the ground under them smooth, the road tied to it
exactly"): flat across the bed (the road and a cell's margin each side - the road buffer lifts a road to the highest
corner of the cells under it), along it the blade's height line (bladeAdvance: trackZ) - no corners in it, up or down, and
none where one piece ends and the next begins; its sides eased into the land; written at once (the blade has done the rough
of it). `line`: absolute units; `startZ`: it goes on from a piece (that one's end), nullptr: its start at the ground's;
`endOnGround`: its end held at the ground's (it joins a road there). `endZ`: its end's height. */
Bool GXTerrainWork::gradeRoad(const std::vector<Real> &line, const Real *startZ, Bool endOnGround, Real *endZ)
{
	if (m_host == nullptr || line.size() < 4) return FALSE;
	// stations every half cell along it
	const Real step = MAP_XY_FACTOR * 0.5f;
	std::vector<Real> sx, sy;
	for (size_t k = 0; k + 3 < line.size(); k += 2) {
		const Real dx = line[k + 2] - line[k], dy = line[k + 3] - line[k + 1];
		const Int n = 1 + (Int)(sqrtf(dx * dx + dy * dy) / step);
		for (Int s = 0; s < n; ++s) {
			sx.push_back(line[k] + dx * (Real)s / (Real)n);
			sy.push_back(line[k + 1] + dy * (Real)s / (Real)n);
		}
	}
	sx.push_back(line[line.size() - 2]);
	sy.push_back(line.back());
	const size_t m = sx.size();
	std::vector<Real> ss(m, 0.0f);
	for (size_t k = 1; k < m; ++k) ss[k] = ss[k - 1] + sqrtf((sx[k] - sx[k - 1]) * (sx[k] - sx[k - 1]) + (sy[k] - sy[k - 1]) * (sy[k] - sy[k - 1]));
	if (m < 3 || ss[m - 1] < 8.0f) return FALSE;
	const Real half = m_roadBedHalf;
	const Real reach = half + kRoadFeather + kRoadDeep * 1.5f + MAP_XY_FACTOR;
	Real x0 = sx[0], x1 = x0, y0 = sy[0], y1 = y0;
	for (size_t k = 1; k < m; ++k) {
		x0 = sx[k] < x0 ? sx[k] : x0; x1 = sx[k] > x1 ? sx[k] : x1;
		y0 = sy[k] < y0 ? sy[k] : y0; y1 = sy[k] > y1 ? sy[k] : y1;
	}
	const Int i0 = (Int)floorf((x0 - reach) / MAP_XY_FACTOR), j0 = (Int)floorf((y0 - reach) / MAP_XY_FACTOR);
	const Int w = (Int)ceilf((x1 + reach) / MAP_XY_FACTOR) - i0 + 1, h = (Int)ceilf((y1 + reach) / MAP_XY_FACTOR) - j0 + 1;
	if (w < 2 || h < 2 || w > 256 || h > 256) return FALSE;
	const size_t cells = (size_t)w * h;
	std::vector<Real> orig(cells);
	if (!m_host->terrainRead(i0, j0, w, h, orig.data())) return FALSE;
	auto ground = [&](Real x, Real y) {
		Real fx = x / MAP_XY_FACTOR - (Real)i0, fy = y / MAP_XY_FACTOR - (Real)j0;
		fx = fx < 0.0f ? 0.0f : fx > (Real)(w - 1) - 0.001f ? (Real)(w - 1) - 0.001f : fx;
		fy = fy < 0.0f ? 0.0f : fy > (Real)(h - 1) - 0.001f ? (Real)(h - 1) - 0.001f : fy;
		const Int ix = (Int)fx, iy = (Int)fy;
		const Real u = fx - (Real)ix, v = fy - (Real)iy;
		const Real *r0 = &orig[(size_t)iy * w + ix], *r1 = r0 + w;
		return (r0[0] * (1.0f - u) + r0[1] * u) * (1.0f - v) + (r1[0] * (1.0f - u) + r1[1] * u) * v;
	};
	std::vector<Real> z(m);
	for (size_t k = 0; k < m; ++k) z[k] = trackZ(sx[k], sy[k], nullptr);
	// its ends where it joins another road (or begins): at the ground's, over 15 m and more (a tenth's slope at most)
	auto pin = [&](Bool atStart, Real want) {
		const Real d = want - z[atStart ? 0 : m - 1];
		const Real span = fabsf(d) / 0.05f > 60.0f ? fabsf(d) / 0.05f : 60.0f;
		for (size_t k = 0; k < m; ++k) {
			const Real dist = atStart ? ss[k] : ss[m - 1] - ss[k];
			if (dist < span) z[k] += d * smooth(1.0f - dist / span);
		}
	};
	if (startZ == nullptr) pin(TRUE, ground(sx[0], sy[0]));
	if (endOnGround) pin(FALSE, ground(sx[m - 1], sy[m - 1]));
	// the bed: flat across, its sides eased into the land (wider where it is cut or filled deeper)
	std::vector<Real> target(orig);
	std::vector<unsigned char> mask(cells, 0);
	Int changed = 0;
	for (Int j = 0; j < h; ++j) {
		for (Int i = 0; i < w; ++i) {
			const size_t c = (size_t)j * w + i;
			const Real px = (Real)(i0 + i) * MAP_XY_FACTOR, py = (Real)(j0 + j) * MAP_XY_FACTOR;
			Real best = 1.0e30f, zc = 0.0f, tAt = 0.0f;
			size_t kAt = 0;
			for (size_t k = 0; k + 1 < m; ++k) {
				Real t = 0.0f;
				const Real d2 = segDist2(px, py, sx[k], sy[k], sx[k + 1], sy[k + 1], &t);
				if (d2 < best) { best = d2; zc = z[k] + (z[k + 1] - z[k]) * t; kAt = k; tAt = t; }
			}
			// (behind its start, when it goes on from a piece: that piece's ground, already graded)
			if (startZ != nullptr && kAt == 0 && tAt <= 0.0f && (px - sx[0]) * (sx[1] - sx[0]) + (py - sy[0]) * (sy[1] - sy[0]) < 0.0f)
				continue;
			const Real d = sqrtf(best);
			const Real z0 = orig[c];
			Real fe = kRoadFeather + fabsf(zc - z0) * 1.5f;
			fe = fe < reach - half - MAP_XY_FACTOR ? fe : reach - half - MAP_XY_FACTOR;
			if (d >= half + fe) continue;
			const Real zt = d <= half ? zc : zc + (z0 - zc) * smooth((d - half) / fe);
			if (d > half && fabsf(zt - z0) < 0.05f) continue;
			target[c] = zt;
			mask[c] = 1;
			++changed;
		}
	}
	if (endZ != nullptr) *endZ = z[m - 1];
	if (changed == 0) return TRUE;
	// what stands on the ground there stays on it (gathered before: a cut leaves it above the new ground)
	std::vector<ObjectID> standing;
	Real wx0, wy0, wx1, wy1;
	cellToWindow(i0, j0, &wx0, &wy0);
	cellToWindow(i0 + w - 1, j0 + h - 1, &wx1, &wy1);
	if (ThePartitionManager != nullptr) {
		Coord3D mid;
		mid.set((wx0 + wx1) * 0.5f, (wy0 + wy1) * 0.5f, 0.0f);
		ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(&mid, sqrtf((wx1 - wx0) * (wx1 - wx0) + (wy1 - wy0) * (wy1 - wy0)) * 0.5f,
			FROM_CENTER_2D, nullptr);
		MemoryPoolObjectHolder hold(iter);
		for (Object *obj = iter->first(); obj != nullptr; obj = iter->next()) {
			if (obj->isKindOf(KINDOF_STRUCTURE) || obj->isKindOf(KINDOF_AIRCRAFT) || obj->isKindOf(KINDOF_PROJECTILE) ||
				obj->isAirborneTarget() || obj->isSignificantlyAboveTerrain()) continue;
			standing.push_back(obj->getID());
		}
	}
	m_host->terrainWrite(i0, j0, w, h, target.data(), TRUE);
	m_host->terrainFinish(i0, j0, w, h, mask.data(), TRUE, FALSE);
	for (size_t k = 0; k < standing.size(); ++k) {
		Object *obj = TheGameLogic->findObjectByID(standing[k]);
		if (obj == nullptr) continue;
		Coord3D at = *obj->getPosition();
		at.z = TheTerrainLogic->getGroundHeight(at.x, at.y);
		obj->setPosition(&at);
	}
	static Int s_said = 0;
	if (s_said++ < 40) log("roads: bed graded, %.0f m, %d cells, its end at %.1f m", ss[m - 1] / 4.0f, changed, z[m - 1] / 4.0f);
	return TRUE;
}

/** Under a road just laid: its strip bare (gravel at its edges, not grass), straight-edged; the bed round it keeps the
land's look. */
void GXTerrainWork::paintRoadBand(const std::vector<Real> &line, Int surface)
{
	if (m_host == nullptr || line.size() < 4) return;
	const Real half = 0.5f * m_host->terrainRoadWidth(surface) + MAP_XY_FACTOR * 0.3f;
	Real x0 = line[0], x1 = x0, y0 = line[1], y1 = y0;
	for (size_t k = 2; k + 1 < line.size(); k += 2) {
		x0 = line[k] < x0 ? line[k] : x0; x1 = line[k] > x1 ? line[k] : x1;
		y0 = line[k + 1] < y0 ? line[k + 1] : y0; y1 = line[k + 1] > y1 ? line[k + 1] : y1;
	}
	const Int i0 = (Int)floorf((x0 - half) / MAP_XY_FACTOR) - 1, j0 = (Int)floorf((y0 - half) / MAP_XY_FACTOR) - 1;
	const Int w = (Int)ceilf((x1 + half) / MAP_XY_FACTOR) - i0 + 2, h = (Int)ceilf((y1 + half) / MAP_XY_FACTOR) - j0 + 2;
	if (w < 1 || h < 1 || w > 256 || h > 256) return;
	std::vector<unsigned char> mask((size_t)w * h, 0);
	for (Int j = 0; j < h; ++j) {
		for (Int i = 0; i < w; ++i) {
			const Real px = (Real)(i0 + i) * MAP_XY_FACTOR, py = (Real)(j0 + j) * MAP_XY_FACTOR;
			for (size_t k = 0; k + 3 < line.size(); k += 2) {
				if (segDist2(px, py, line[k], line[k + 1], line[k + 2], line[k + 3], nullptr) <= half * half) { mask[(size_t)j * w + i] = 1; break; }
			}
		}
	}
	m_host->terrainPaint(i0, j0, w, h, mask.data());
}

/** A centre line (absolute units) drawn on the ground over the 3D view. */
void GXTerrainWork::drawRoadLine(const std::vector<Real> &xy, UnsignedInt color, Real width) const
{
	if (TheTacticalView == nullptr || TheTerrainLogic == nullptr || TheDisplay == nullptr || m_host == nullptr || xy.size() < 4) return;
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	const Real ox = (Real)oi * MAP_XY_FACTOR, oy = (Real)oj * MAP_XY_FACTOR;
	ICoord2D last;
	Bool hasLast = FALSE;
	for (size_t k = 0; k + 3 < xy.size(); k += 2) {
		const Real dx = xy[k + 2] - xy[k], dy = xy[k + 3] - xy[k + 1];
		const Int steps = 1 + (Int)(sqrtf(dx * dx + dy * dy) / 20.0f);
		for (Int s = k == 0 ? 0 : 1; s <= steps; ++s) {
			Coord3D w;
			w.x = xy[k] + dx * (Real)s / (Real)steps - ox;
			w.y = xy[k + 1] + dy * (Real)s / (Real)steps - oy;
			w.z = TheTerrainLogic->getGroundHeight(w.x, w.y) + 1.5f;
			ICoord2D sp;
			const Bool in = TheTacticalView->worldToScreenTriReturn(&w, &sp) == View::WTS_INSIDE_FRUSTUM;
			if (in && hasLast) TheDisplay->drawLine(last.x, last.y, sp.x, sp.y, width, color);
			last = sp;
			hasLast = in;
		}
	}
}

/** ROAD in hand: GRAVEL - the route so far and on to the mouse, its bed's colour along it (green: the ground as it is,
yellow: cut or filled, red: too deep - refused), its length and price; ASPHALT - the gravel road under the mouse. */
void GXTerrainWork::drawRoute()
{
	if (TheTacticalView == nullptr || TheTerrainLogic == nullptr || TheDisplay == nullptr || m_host == nullptr) return;
	const UnsignedInt frame = TheGameLogic->getFrame();
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	const Real ox = (Real)oi * MAP_XY_FACTOR, oy = (Real)oj * MAP_XY_FACTOR;
	Coord3D g;
	const Bool onGround = mouseGround(m_mouseX, m_mouseY, &g);
	wchar_t t[192];
	if (m_roadSurface == 2) {
		const RoadPiece *hp = onGround ? findPiece(pieceAt(g.x + ox, g.y + oy, 30.0f)) : nullptr;
		if (hp != nullptr && hp->surface == 1) {
			Real len = 0.0f;
			for (size_t i = 0; i < m_pieces.size(); ++i) {
				if (m_pieces[i].road != hp->road || m_pieces[i].surface != 1) continue;
				drawRoadLine(m_pieces[i].line, 0xFFFFE040, 3.0f);
				len += m_pieces[i].length;
			}
			swprintf(t, 192, L"PAVE %.0f M WITH ASPHALT  $%u  (SHIFT: QUEUE)", len / 4.0f, roadCost(len, 2));
			drawText(TXT_HINT, t, m_mouseX + 18, m_mouseY + 14, 0xFFFFE040, 0);
		} else {
			swprintf(t, 192, L"ASPHALT: CLICK A GRAVEL ROAD YOU BUILT - IT IS PAVED ($%u / 10 M) AND FASTER STILL", kRoadCost[2]);
			drawText(TXT_HINT, t, m_mouseX + 18, m_mouseY + 14, 0xFFFFFFFF, 0);
		}
		return;
	}
	if (frame >= m_previewFrame + 5 || m_previewFrame == 0) {
		std::vector<Coord3D> pts = m_route;
		if (onGround) {
			Coord3D a = g;
			a.x += ox;
			a.y += oy;
			pts.push_back(a);
		}
		planRoute(pts, &m_plan);
		m_previewFrame = frame == 0 ? 1 : frame;
	}
	const std::vector<RouteSample> &S = m_plan.samples;
	ICoord2D last;
	Bool hasLast = FALSE;
	for (size_t k = 0; k < S.size(); ++k) {
		Coord3D w;
		w.x = S[k].x - ox;
		w.y = S[k].y - oy;
		w.z = (S[k].z > S[k].ground ? S[k].z : S[k].ground) + 1.5f;
		ICoord2D sp;
		const Bool in = TheTacticalView->worldToScreenTriReturn(&w, &sp) == View::WTS_INSIDE_FRUSTUM;
		if (in && hasLast) {
			const Real dz = fabsf(S[k].z - S[k].ground);
			TheDisplay->drawLine(last.x, last.y, sp.x, sp.y, 3.0f, dz > kRoadDeep ? 0xFFFF4040 : dz > 4.0f ? 0xFFFFD040 : 0xFF40FF60);
		}
		last = sp;
		hasLast = in;
	}
	for (size_t k = 0; k < m_route.size(); ++k) {
		Coord3D w;
		w.x = m_route[k].x - ox;
		w.y = m_route[k].y - oy;
		w.z = TheTerrainLogic->getGroundHeight(w.x, w.y) + 1.5f;
		ICoord2D sp;
		if (TheTacticalView->worldToScreenTriReturn(&w, &sp) == View::WTS_INSIDE_FRUSTUM)
			TheDisplay->drawOpenRect(sp.x - 4, sp.y - 4, 9, 9, 2.0f, k + 1 == m_route.size() ? 0xFFFFFFFF : 0xFFFFE080);
	}
	UnsignedInt color = 0xFFFFFFFF;
	if (m_route.empty()) swprintf(t, 192, L"GRAVEL ROAD: CLICK WHERE IT BEGINS (BY A ROAD: JOINED TO IT)  -  ROAD AGAIN: ASPHALT");
	else if (!m_plan.ok && m_plan.why != nullptr) { swprintf(t, 192, L"%ls", widen(m_plan.why).c_str()); color = 0xFFFF4040; }
	else if (S.empty()) swprintf(t, 192, L"CLICK THE NEXT POINT");
	else swprintf(t, 192, L"GRAVEL ROAD  %.0f M  $%u  -  THE LAST POINT AGAIN (OR ENTER): BUILD   RIGHT: A POINT BACK", m_plan.length / 4.0f, m_plan.cost);
	drawText(TXT_HINT, t, m_mouseX + 18, m_mouseY + 14, color, 0);
	if (!S.empty()) drawText(TXT_PARAM, L"GREEN: THE GROUND AS IT IS   YELLOW: CUT OR FILLED   RED: TOO STEEP", m_mouseX + 18, m_mouseY + 32, 0xFFFFE080, 0);
}

void GXTerrainWork::drawStrip()
{
	Int sx, sy, sw, sh;
	stripRect(&sx, &sy, &sw, &sh);
	const Bool big = TheDisplay->getHeight() >= 1000;
	const Int title = big ? 96 : 84, btn = big ? 96 : 80, cancel = big ? 40 : 34;
	TheDisplay->drawFillRect(sx, sy, sw, sh, 0xC0101810);
	TheDisplay->drawOpenRect(sx, sy, sw, sh, 1.0f, 0xFF7A8F5A);
	const Int ty = sy + (sh - (big ? 16 : 14)) / 2;
	drawText(TXT_TITLE, L"TERRAIN", sx + title / 2, ty, 0xFFD8E0B0, 1);
	struct B { Int id; Int x, w; const wchar_t *label; Bool on; } bs[kToolButtons + 1];
	for (Int i = 0; i < kToolButtons; ++i) {
		bs[i].id = i; bs[i].x = sx + title + i * (btn + 4); bs[i].w = btn;
		bs[i].label = kToolLabel[TOOL_LEVEL + i]; bs[i].on = m_tool == TOOL_LEVEL + i;
		if (TOOL_LEVEL + i == TOOL_ROAD && m_tool == TOOL_ROAD) bs[i].label = m_roadSurface == 2 ? L"ASPHALT" : L"GRAVEL";
		if (TOOL_LEVEL + i == TOOL_WALL && m_tool == TOOL_WALL && m_wallWire) bs[i].label = m_param[TOOL_WALL] < kWireRaised ? L"WIRE" : L"WALL+WIRE";
	}
	bs[kToolButtons].id = BTN_CANCEL; bs[kToolButtons].x = sx + title + kToolButtons * (btn + 4); bs[kToolButtons].w = cancel;
	bs[kToolButtons].label = L"X"; bs[kToolButtons].on = FALSE;
	for (Int i = 0; i <= kToolButtons; ++i) {
		const B &b = bs[i];
		const Bool hover = m_hoverButton == b.id;
		const UnsignedInt fill = b.on ? 0xE0587A28 : hover ? 0xD0344A24 : 0xB0202A1C;
		TheDisplay->drawFillRect(b.x, sy + 3, b.w, sh - 6, fill);
		TheDisplay->drawOpenRect(b.x, sy + 3, b.w, sh - 6, 1.0f, b.on ? 0xFFE0F080 : 0xFF6A7A50);
		drawText(TXT_BTN + i, b.label, b.x + b.w / 2, ty, b.on ? 0xFFFFFFFF : 0xFFD0D8C0, 1);
	}
}

#endif // RTS_ZEROHOUR
