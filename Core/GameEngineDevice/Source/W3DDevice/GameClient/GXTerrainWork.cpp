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
// the land round it). Four times a second every digger on its job moves the cells within its reach a little towards
// their target (a dozer 60 units of height a second over them, a worker 24), the changed cells are written (the
// chunks, the map, the drawn ground), the pathfinder's every two seconds; the digger is then sent to the cell with the
// most left to do near it. Done when no cell is off by more than half a unit: its cells turn to bare dirt.

#if RTS_ZEROHOUR

#include "W3DDevice/GameClient/GXTerrainWork.h"
#include "W3DDevice/GameClient/BaseHeightMap.h"

#include "Common/GameCommon.h"
#include "Common/NameKeyGenerator.h"
#include "Common/Player.h"
#include "Common/PlayerList.h"
#include "Common/ThingTemplate.h"
#include "Common/MessageStream.h"
#include "GameClient/Display.h"
#include "GameClient/DisplayString.h"
#include "GameClient/DisplayStringManager.h"
#include "GameClient/Drawable.h"
#include "GameClient/GameFont.h"
#include "GameClient/GameWindow.h"
#include "GameClient/GameWindowManager.h"
#include "GameClient/InGameUI.h"
#include "GameClient/KeyDefs.h"
#include "GameClient/View.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Module/AIUpdate.h"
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

extern Bool (*gxWorldTerrainInput)(const GameMessage *msg);	// GameClient.cpp
extern Bool gxWorldKeyHeld(Int key);								// GameClient.cpp
extern Bool g_gxBladeHeld;											// GXUnitView.cpp: the left button held in V

namespace
{
GXTerrainWork *s_current = nullptr;

// (6/12/2026, the owner: "make the flattening efficient" - a 26 x 50 cell LEVEL took one dozer four minutes) three
// times the earth a second, over a blade 11 m wide
const Real kDozerRate = 180.0f;			///< units of height a second a dozer moves, over the cells it reaches
const Real kWorkerRate = 72.0f;			///< a GLA worker: 40 % of it
const Real kReach = 4.5f;					///< cells round a digger it works on
const Real kDone = 0.5f;					///< a cell this close to its target is done
const Int kFeather = 3;					///< cells over which a job's edge eases into the land round it
const Int kMaxCells = 64;				///< a level job's side at most (160 m)
const Real kRampHalf = 25.0f;			///< a ramp's half width, units (12.5 m wide)
const Real kRampFeather = 30.0f;
const Real kRampMax = 640.0f;			///< its length at most (160 m)
const Real kRampSteep = 0.45f;			///< its slope at most
const UnsignedInt kTickFrames = 8;		///< its work: ~4 times a second
const Int kPathTicks = 8;				///< the pathfinder's cells: every 8th tick (~2 s)

// (6/12/2026, the owner: "a trench, a raised area, a barrier - a raised wall") the trench: 5 m wide, a flat bottom, its
// spoil a parapet along its left; a short drag: a round pit. The wall: a steep bank (a cliff to the pathfinder: what
// drives cannot cross it). The wheel during a drag: LEVEL's height from where it began, DIG's depth, WALL's height
const Real kDigHalf = 10.0f, kDigFloor = 6.0f;	///< the trench's half width, its flat bottom's
const Real kPitR = 20.0f, kPitFloor = 12.0f;		///< a pit's
const Real kWallHalf = 16.0f, kWallTop = 5.0f;	///< the wall's half base, its flat top's half
const Real kWheelStep = 2.0f;						///< a notch of the wheel: half a metre
const Real kParamLo[] = { 0.0f, -20.0f, 5.0f, 2.0f, 4.0f };		// (RAMP: the blade's grade, per cent)
const Real kParamHi[] = { 0.0f, 20.0f, 40.0f, 20.0f, 20.0f };
enum { BTN_LEVEL, BTN_RAMP, BTN_DIG, BTN_WALL, BTN_CANCEL, BTN_COUNT };
const Int kToolButtons = 4;
const wchar_t *const kToolLabel[] = { L"", L"LEVEL", L"RAMP", L"DIG", L"WALL" };
enum { TXT_TITLE, TXT_BTN, TXT_HINT = TXT_BTN + 5, TXT_NOTICE, TXT_BLADE, TXT_BLADE2, TXT_PARAM, TXT_JOBS };

/// (ASCII only: the messages here; "%hs" is not the same on every system)
std::wstring widen(const char *s)
{
	std::wstring w;
	for (; s != nullptr && *s != 0; ++s) w.push_back((wchar_t)(unsigned char)*s);
	return w;
}

const char *toolName(Int tool) { return tool == 1 ? "LEVEL" : tool == 2 ? "RAMP" : tool == 3 ? "DIG" : tool == 4 ? "WALL" : "-"; }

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
	log("earthworks: on (a dozer or a worker selected: the TERRAIN strip above the command bar)");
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
	m_jobs.clear();
	m_diggers.clear();
	m_tool = TOOL_NONE;
	m_dragging = FALSE;
	m_stripShown = FALSE;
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
	if (wet) { *why = "NOT ON WATER"; return FALSE; }
	if (job->total < 4.0f) { *why = tool == TOOL_LEVEL ? "IT IS FLAT ALREADY" : "NOTHING TO DO"; return FALSE; }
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
			if (!obj->isKindOf(KINDOF_STRUCTURE) || obj->isEffectivelyDead()) continue;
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
		if (!queue) {
			std::deque<Int> old;
			old.swap(d->jobs);
			d->hasWaypoint = FALSE;
			d->jobs.push_back(job.id);
			for (size_t k = 0; k < old.size(); ++k) releaseJob(old[k]);
		} else {
			d->jobs.push_back(job.id);
		}
	}
	log("earthworks: job %d %s, %dx%d cells, %.0f to move, %d digger(s)%s", job.id, toolName(job.tool),
		job.w, job.h, job.total, (Int)crew.size(), queue ? " (queued)" : "");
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

/** ZHE_EARTHTEST=level|ramp (a test aid): 20 s in, the player's first digger selected and given a job by its side, as a
drag would - a hill's side, so there is something to move. */
void GXTerrainWork::testAid(UnsignedInt frame)
{
	static const char *s_test = getenv("ZHE_EARTHTEST");
	if (s_test == nullptr || (strcmp(s_test, "level") != 0 && strcmp(s_test, "ramp") != 0) || m_testDone || frame < 20 * LOGICFRAMES_PER_SECOND || TheGameLogic == nullptr) return;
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
		m_tool = ramp ? TOOL_RAMP : TOOL_LEVEL;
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

/** The diggers on it move its cells towards their targets; TRUE when it is done. */
Bool GXTerrainWork::workJob(Job &job, Real dt, std::vector<Digger *> &crew)
{
	const size_t cells = (size_t)job.w * job.h;
	std::vector<Real> cur(cells);
	if (!m_host->terrainRead(job.i0, job.j0, job.w, job.h, cur.data())) return FALSE;		// (not streamed in now: it waits)
	Int oi = 0, oj = 0;
	m_host->terrainOrigin(&oi, &oj);
	if (!job.started) {
		job.started = TRUE;
		// the trees on it fall (into the ground they are dug from)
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
				if (i < 0 || j < 0 || i >= q->job->w || j >= q->job->h || q->job->mask[(size_t)j * q->job->w + i] == 0) return FALSE;
				q->host->terrainTreeFelled(x, y);		// (it stays down when its chunk comes again)
				return TRUE;
			}, &ctx);
			if (fell > 0) log("earthworks: job %d felled %d trees", job.id, fell);
		}
	}
	Int lo_i = job.w, lo_j = job.h, hi_i = -1, hi_j = -1;
	const UnsignedInt frame = TheGameLogic->getFrame();
	const Int reach = (Int)ceilf(kReach);
	for (size_t c = 0; c < crew.size(); ++c) {
		Digger &d = *crew[c];
		Object *obj = TheGameLogic->findObjectByID(d.id);
		if (obj == nullptr) continue;
		AIUpdateInterface *ai = obj->getAIUpdateInterface();
		const Coord3D *p = obj->getPosition();
		const Int pi = oi + (Int)floorf(p->x / MAP_XY_FACTOR + 0.5f) - job.i0, pj = oj + (Int)floorf(p->y / MAP_XY_FACTOR + 0.5f) - job.j0;
		// the cells within its reach: its budget shared by how near they are
		Real weights = 0.0f;
		for (Int j = pj - reach; j <= pj + reach; ++j) {
			for (Int i = pi - reach; i <= pi + reach; ++i) {
				if (i < 0 || j < 0 || i >= job.w || j >= job.h) continue;
				const size_t k = (size_t)j * job.w + i;
				if (!job.mask[k] || fabsf(job.target[k] - cur[k]) <= kDone * 0.5f) continue;
				const Real r = sqrtf((Real)((i - pi) * (i - pi) + (j - pj) * (j - pj)));
				if (r < kReach) weights += 1.0f - r / kReach;
			}
		}
		Bool worked = FALSE;
		if (weights > 0.0f) {
			const Real budget = diggerRate(obj) * dt;
			for (Int j = pj - reach; j <= pj + reach; ++j) {
				for (Int i = pi - reach; i <= pi + reach; ++i) {
					if (i < 0 || j < 0 || i >= job.w || j >= job.h) continue;
					const size_t k = (size_t)j * job.w + i;
					const Real diff = job.target[k] - cur[k];
					if (!job.mask[k] || fabsf(diff) <= kDone * 0.5f) continue;
					const Real r = sqrtf((Real)((i - pi) * (i - pi) + (j - pj) * (j - pj)));
					if (r >= kReach) continue;
					Real step = budget * (1.0f - r / kReach) / weights * 4.0f;		// (a few cells take it all: steeper)
					step = step > fabsf(diff) ? fabsf(diff) : step;
					cur[k] += diff > 0.0f ? step : -step;
					worked = TRUE;
					lo_i = i < lo_i ? i : lo_i; hi_i = i > hi_i ? i : hi_i;
					lo_j = j < lo_j ? j : lo_j; hi_j = j > hi_j ? j : hi_j;
				}
			}
		}
		// on to the cell with the most left near it, once it has nothing within its reach (or is not moving there)
		if (ai == nullptr) continue;
		const Bool idle = !ai->isMoving();
		if (worked && !idle) continue;
		if (!worked || idle) {
			Real best = -1.0f;
			Int bi = -1, bj = -1;
			for (Int j = 0; j < job.h; ++j) {
				for (Int i = 0; i < job.w; ++i) {
					const size_t k = (size_t)j * job.w + i;
					if (!job.mask[k]) continue;
					const Real left = fabsf(job.target[k] - cur[k]);
					if (left <= kDone) continue;
					// (not where another of the crew is going)
					Bool taken = FALSE;
					for (size_t o = 0; o < crew.size() && !taken; ++o) {
						if (crew[o] == &d || !crew[o]->hasWaypoint) continue;
						const Real wx = crew[o]->waypoint.x / MAP_XY_FACTOR + oi - job.i0 - i, wy = crew[o]->waypoint.y / MAP_XY_FACTOR + oj - job.j0 - j;
						taken = wx * wx + wy * wy < 16.0f;
					}
					if (taken) continue;
					const Real dist = sqrtf((Real)((i - pi) * (i - pi) + (j - pj) * (j - pj)));
					const Real score = left / (1.0f + dist / 6.0f);
					if (score > best) { best = score; bi = i; bj = j; }
				}
			}
			if (bi >= 0 && (bi != pi || bj != pj || !worked)) {
				Coord3D to;
				to.x = (Real)(job.i0 + bi - oi) * MAP_XY_FACTOR;
				to.y = (Real)(job.j0 + bj - oj) * MAP_XY_FACTOR;
				to.z = TheTerrainLogic->getGroundHeight(to.x, to.y);
				const Real mx = to.x - d.waypoint.x, my = to.y - d.waypoint.y;
				if (!d.hasWaypoint || mx * mx + my * my > 15.0f * 15.0f || idle) {
					ai->aiMoveToPosition(&to, CMD_FROM_AI);
					d.waypoint = to;
					d.hasWaypoint = TRUE;
					d.orderedFrame = frame;
				}
			}
		}
	}
	// what is left, and done?
	Real left = 0.0f, worst = 0.0f;
	for (size_t k = 0; k < cells; ++k) {
		if (!job.mask[k]) continue;
		const Real a = fabsf(job.target[k] - cur[k]);
		left += a;
		worst = a > worst ? a : worst;
	}
	job.left = left;
	const Bool done = worst <= kDone;
	++job.ticks;
	if (hi_i >= lo_i) {
		const Int w = hi_i - lo_i + 1, h = hi_j - lo_j + 1;
		std::vector<Real> buf((size_t)w * h);
		for (Int j = 0; j < h; ++j) {
			for (Int i = 0; i < w; ++i) buf[(size_t)j * w + i] = cur[(size_t)(lo_j + j) * job.w + lo_i + i];
		}
		const std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
		m_host->terrainWrite(job.i0 + lo_i, job.j0 + lo_j, w, h, buf.data(), FALSE);
		costLog("write", t0, w * h);
		job.dirty = TRUE;
		// what stands there stays on the ground (not the buildings, nor what flies)
		if (ThePartitionManager != nullptr) {
			Real x0, y0, x1, y1;
			cellToWindow(job.i0 + lo_i, job.j0 + lo_j, &x0, &y0);
			cellToWindow(job.i0 + hi_i, job.j0 + hi_j, &x1, &y1);
			Coord3D mid;
			mid.set((x0 + x1) * 0.5f, (y0 + y1) * 0.5f, 0.0f);
			const Real r = sqrtf((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0)) * 0.5f + MAP_XY_FACTOR;
			ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(&mid, r, FROM_CENTER_2D, nullptr);
			MemoryPoolObjectHolder hold(iter);
			for (Object *obj = iter->first(); obj != nullptr; obj = iter->next()) {
				if (obj->isKindOf(KINDOF_STRUCTURE) || obj->isKindOf(KINDOF_AIRCRAFT) || obj->isKindOf(KINDOF_PROJECTILE) ||
					obj->isAirborneTarget() || obj->isSignificantlyAboveTerrain()) continue;
				Coord3D at = *obj->getPosition();
				at.z = TheTerrainLogic->getGroundHeight(at.x, at.y);
				obj->setPosition(&at);
			}
		}
	}
	// the pathfinder's cells: every few ticks, and at the end (the whole job: rewriting its heights costs little)
	if (job.dirty && (done || job.ticks % kPathTicks == 0)) {
		const std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
		m_host->terrainWrite(job.i0, job.j0, job.w, job.h, cur.data(), TRUE);
		costLog("write+paths", t0, job.w * job.h);
		job.dirty = FALSE;
	}
	if (done) {
		const std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
		m_host->terrainFinish(job.i0, job.j0, job.w, job.h, job.mask.data(), TRUE);
		costLog("finish", t0, job.w * job.h);
		log("earthworks: job %d done (%s, %d ticks)", job.id, toolName(job.tool), job.ticks);
		notice(job.tool == TOOL_LEVEL ? L"THE GROUND IS LEVEL" : job.tool == TOOL_RAMP ? L"THE RAMP IS DONE" :
			job.tool == TOOL_DIG ? L"THE TRENCH IS DUG" : L"THE WALL STANDS");
	}
	return done;
}

// ------------------------------------------------------------------------------------------------ the blade (V)
// A dozer played as one unit DRAWS with its blade as it drives (6/12/2026, the owner: the free blade that cut and pushed
// a load "only destroys the ground, nothing useful can be shaped"). R picks its tool: UP (nothing), LEVEL, DIG, WALL.
//  - LEVEL: where it drives, a flat strip at the mark (the ground under its tracks when LEVEL was picked, Q / E: half a
//    metre higher or lower a press), its sides eased into the land - driven once: a road, to and fro: a pad.
//  - DIG / WALL: a trench (Q / E: its depth) or a wall (its height; from ~2.5 m a cliff nothing drives over) laid along
//    its LEFT side, so it drives beside what it makes, not into it or onto it.
//  - RAMP (6/12/2026, the owner: "a passage where the hill is steep"): the ground before it cut or filled so it never
//    rises or falls more than its grade (Q / E: 5 % a press, 20 % at first) from where it stands - up a steep hill it
//    cuts its way at that grade.
// Every cell it touches keeps its first height: driven over again, the same shape, never deeper or higher.
namespace
{
const Real kLevelHalf = 16.0f, kLevelFeather = 30.0f;	///< LEVEL's strip: its flat half width, its eased sides
const Real kBladeStep = 2.0f;							///< Q / E: half a metre
const Real kBladeRate = 3.0f;							///< a cell's change at most a pass (every 2 frames: ~1.5 m a second)
const UnsignedInt kBladeFlush = 2 * LOGICFRAMES_PER_SECOND;	///< the pathfinder and the dirt: every 2 s
const wchar_t *const kBladeName[] = { L"UP", L"LEVEL", L"RAMP", L"DIG", L"WALL" };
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
	const Bool under = m_bladeTool == TOOL_LEVEL || m_bladeTool == TOOL_RAMP;
	const Real back = under ? 0.0f : -ahead;
	from->set(p->x + fx * back + lx, p->y + fy * back + ly, p->z);
	to->set(p->x + fx * ahead + lx, p->y + fy * ahead + ly, p->z);
	*reach = under ? lvHalf + kLevelFeather : m_bladeTool == TOOL_DIG ? dgHalf + 16.0f * wf : wlHalf;
}

void GXTerrainWork::bladeEnd()
{
	if (m_bladeUnit == INVALID_ID) return;
	bladeFlush(TRUE);
	m_bladeUnit = INVALID_ID;
	m_bladeTool = TOOL_NONE;
	m_bladeOrig.clear();
}

void GXTerrainWork::bladeSetTool(Tool tool, const Object *dozer)
{
	m_bladeTool = tool;
	m_bladeOrig.clear();		// (a new tool: its shape from the ground as it is now)
	if (tool == TOOL_LEVEL && dozer != nullptr) {
		m_bladeRef = dozer->getPosition()->z;
		m_bladeParam[TOOL_LEVEL] = 0.0f;
	}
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
	const Bool kz = gxWorldKeyHeld(KEY_Z), kx = gxWorldKeyHeld(KEY_X);
	if (m_bladeTool != TOOL_NONE && ((kz && !m_keyZ) || (kx && !m_keyX))) {
		// Z narrower, X wider: a quarter of its own width a press, half of it to three times (a new width: from the ground as it was)
		Real &wd = m_bladeWidth[m_bladeTool];
		wd += kx ? 0.25f : -0.25f;
		wd = wd < 0.5f ? 0.5f : wd > 3.0f ? 3.0f : wd;
	}
	m_keyZ = kz; m_keyX = kx;
	if (r && !m_keyR) {
		const Tool next = m_bladeTool == TOOL_NONE ? TOOL_LEVEL : m_bladeTool == TOOL_LEVEL ? TOOL_RAMP : m_bladeTool == TOOL_RAMP ? TOOL_DIG :
			m_bladeTool == TOOL_DIG ? TOOL_WALL : TOOL_NONE;
		bladeSetTool(next, d);
	}
	if (m_bladeTool != TOOL_NONE && ((q && !m_keyQ) || (e && !m_keyE))) {
		Real &v = m_bladeParam[m_bladeTool];
		const Real sign = m_bladeTool == TOOL_DIG ? (e ? 1.0f : -1.0f) : (q ? 1.0f : -1.0f);	// (DIG: E deeper)
		v += sign * (m_bladeTool == TOOL_RAMP ? 5.0f : kBladeStep);
		v = v < kParamLo[m_bladeTool] ? kParamLo[m_bladeTool] : v > kParamHi[m_bladeTool] ? kParamHi[m_bladeTool] : v;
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
	// (6/12/2026) it cuts only while the left button is held: driving round is driving round
	if (m_bladeTool == TOOL_NONE || moved < 0.2f || moved > 60.0f || !(g_gxBladeHeld || s_bladeTest)) return;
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
	Real moveSum = 0.0f;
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
			} else if (m_bladeTool == TOOL_RAMP) {
				// no steeper than its grade from where it stands, ahead of it (under it and behind: its own height)
				Real fwd = (x - p.x) * dfx + (y - p.y) * dfy;
				fwd = fwd < 0.0f ? 0.0f : fwd;
				const Real rise = param * 0.01f * fwd;
				Real core = orig - p.z;
				core = p.z + (core > rise ? rise : core < -rise ? -rise : core);
				const Real f = dist < lvHalf ? 0.0f : smooth((dist - lvHalf) / kLevelFeather);
				target = core + (orig - core) * f;
				if (dist >= lvHalf && fabsf(cz - core) < fabsf(target - core)) target = cz;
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
			const Real step = fabsf(diff) < kBladeRate ? fabsf(diff) : kBladeRate;
			cz += diff > 0.0f ? step : -step;
			moveSum += diff;
			any = TRUE;
			m_bladeCells.push_back(key);
		}
	}
	if (!any) return;
	m_bladeState = moveSum < 0.0f ? 1 : 2;
	m_host->terrainWrite(i0, j0, w, h, z.data(), TRUE);		// (with the pathfinder: a cut through a cliff open at once)
	m_bladeDug = TRUE;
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
			m_host->terrainFinish(m_bladeI0, m_bladeJ0, w, h, mask.data(), roads);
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
	const UnsignedInt color = up ? 0xFFB0B0B0 : m_bladeTool == TOOL_LEVEL ? 0xFF60E0FF : m_bladeTool == TOOL_RAMP ? 0xFF80FF80 : m_bladeTool == TOOL_DIG ? 0xFFFF9040 : 0xFFE0E060;
	if (!up && TheTacticalView != nullptr && TheTerrainLogic != nullptr) {
		// its line's two edges, a few metres on ahead of it: where it will work
		Coord3D a, b;
		Real reach;
		bladeLine(d, &a, &b, &reach);
		const Real core = (m_bladeTool == TOOL_LEVEL || m_bladeTool == TOOL_RAMP ? kLevelHalf : m_bladeTool == TOOL_DIG ? kDigHalf : kWallHalf) * bladeWidth();
		const Real an = d->getOrientation(), fx = cosf(an), fy = sinf(an);
		for (Int s = -1; s <= 1; s += 2) {
			ICoord2D last;
			Bool hasLast = FALSE;
			for (Int k = 0; k <= 6; ++k) {
				Coord3D w;
				w.x = b.x + fx * (Real)k * 8.0f - fy * core * (Real)s;
				w.y = b.y + fy * (Real)k * 8.0f + fx * core * (Real)s;
				w.z = TheTerrainLogic->getGroundHeight(w.x, w.y) + 1.0f;
				ICoord2D sp;
				const Bool in = TheTacticalView->worldToScreenTriReturn(&w, &sp) == View::WTS_INSIDE_FRUSTUM;
				if (in && hasLast) TheDisplay->drawLine(last.x, last.y, sp.x, sp.y, 2.0f, color);
				last = sp;
				hasLast = in;
			}
		}
	}
	const Int sh = (Int)TheDisplay->getHeight();
	const Int x = 48, y = sh - 236, gw = 640;
	TheDisplay->drawFillRect(x - 8, y - 6, gw + 16, 58, 0x90000000);
	wchar_t t[128];
	const Real v = m_bladeParam[m_bladeTool] / 4.0f;
	// its width in metres (4 units a metre): the flat strip, the trench's, the wall's base
	const Real wm = (m_bladeTool == TOOL_LEVEL || m_bladeTool == TOOL_RAMP ? kLevelHalf : m_bladeTool == TOOL_DIG ? kDigHalf : kWallHalf) * bladeWidth() * 0.5f;
	if (up) swprintf(t, 128, L"BLADE  UP");
	else if (m_bladeTool == TOOL_LEVEL) swprintf(t, 128, L"BLADE  LEVEL  %+.1f m FROM THE MARK  %.0f m WIDE", v, wm);
	else if (m_bladeTool == TOOL_RAMP) swprintf(t, 128, L"BLADE  RAMP  %.0f %% AT MOST  %.0f m WIDE", m_bladeParam[TOOL_RAMP], wm);
	else if (m_bladeTool == TOOL_DIG) swprintf(t, 128, L"BLADE  TRENCH  %.1f m DEEP  %.1f m WIDE (LEFT)", v, wm);
	else swprintf(t, 128, L"BLADE  WALL  %.1f m HIGH  %.1f m WIDE (LEFT)", v, wm);
	drawText(TXT_BLADE, t, x, y, color, 0);
	drawText(TXT_BLADE2, up ? L"R: LEVEL / RAMP / TRENCH / WALL" : (g_gxBladeHeld ? L"CUTTING    R: next tool    Q / E: higher / lower    Ctrl + wheel (Z / X): width" : L"HOLD THE LEFT BUTTON TO CUT    R: next tool    Q / E: higher / lower    Ctrl + wheel (Z / X): width"), x, y + 22, 0xFFD0D0D0, 0);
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
Int GXTerrainWork::stripButtonAt(Int x, Int y) const
{
	if (!m_stripShown) return -1;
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
		(msg->getArgument(0)->integer == KEY_R || msg->getArgument(0)->integer == KEY_Z || msg->getArgument(0)->integer == KEY_X))
		return TRUE;
	if (type == GameMessage::MSG_RAW_KEY_DOWN) {
		if (msg->getArgument(0)->integer == KEY_ESC && self->m_tool != TOOL_NONE) {
			self->m_tool = TOOL_NONE;
			self->m_dragging = FALSE;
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
		if (t == TOOL_NONE || t == TOOL_RAMP || msg->getArgumentCount() < 2) return FALSE;
		Real &v = self->m_param[t];
		v += msg->getArgument(1)->real > 0.0f ? kWheelStep : -kWheelStep;
		v = v < kParamLo[t] ? kParamLo[t] : v > kParamHi[t] ? kParamHi[t] : v;
		self->m_previewFrame = 0;
		return TRUE;
	}
	const ICoord2D at = msg->getArgument(0)->pixel;
	self->m_mouseX = at.x;
	self->m_mouseY = at.y;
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
			if (button >= 0 && button < kToolButtons) {
				const Tool t = (Tool)(TOOL_LEVEL + button);
				self->m_tool = self->m_tool == t ? TOOL_NONE : t;
				self->m_dragging = FALSE;
				return TRUE;
			}
			if (button == BTN_CANCEL) {
				if (self->m_tool != TOOL_NONE) {
					self->m_tool = TOOL_NONE;
					self->m_dragging = FALSE;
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
void GXTerrainWork::drawShape(Tool tool, Real ax, Real ay, Real bx, Real by, UnsignedInt color) const
{
	if (TheTacticalView == nullptr || TheTerrainLogic == nullptr || TheDisplay == nullptr) return;
	Real px[17], py[17];
	Int corners = 4;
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
		const Real half = tool == TOOL_DIG ? kDigHalf : tool == TOOL_WALL ? kWallHalf : kRampHalf;
		const Real nx = -dy0 / len0 * half, ny = dx0 / len0 * half;
		px[0] = ax + nx; py[0] = ay + ny; px[1] = bx + nx; py[1] = by + ny;
		px[2] = bx - nx; py[2] = by - ny; px[3] = ax - nx; py[3] = ay - ny;
	}
	px[corners] = px[0]; py[corners] = py[0];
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
	if (!m_stripShown && m_tool != TOOL_NONE) { m_tool = TOOL_NONE; m_dragging = FALSE; }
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
		drawShape(job.tool, job.ax - ox, job.ay - oy, job.bx - ox, job.by - oy, color);
		Coord3D mid;
		mid.x = (job.ax + job.bx) * 0.5f - ox;
		mid.y = (job.ay + job.by) * 0.5f - oy;
		mid.z = TheTerrainLogic->getGroundHeight(mid.x, mid.y) + 4.0f;
		ICoord2D sp;
		if (TheTacticalView != nullptr && TheTacticalView->worldToScreenTriReturn(&mid, &sp) == View::WTS_INSIDE_FRUSTUM) {
			wchar_t t[64];
			const Real pct = job.total > 0.0f ? 100.0f * (1.0f - job.left / job.total) : 0.0f;
			swprintf(t, 64, worked ? L"%ls %.0f%%" : L"%ls (QUEUED)", kToolLabel[job.tool], pct < 0.0f ? 0.0f : pct);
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
		drawShape(m_tool, m_dragA.x, m_dragA.y, m_dragB.x, m_dragB.y, color);
		if (!m_previewOk && m_previewWhy != nullptr) {
			drawText(TXT_HINT, widen(m_previewWhy), m_mouseX + 18, m_mouseY + 14, color, 0);
		}
	} else if (m_tool != TOOL_NONE) {
		drawText(TXT_HINT, m_tool == TOOL_LEVEL ? L"DRAG A RECTANGLE: LEVEL AT THE HEIGHT WHERE YOU START (SHIFT: QUEUE)" :
			m_tool == TOOL_RAMP ? L"DRAG FROM ONE END OF THE RAMP TO THE OTHER (SHIFT: QUEUE)" :
			m_tool == TOOL_DIG ? L"DRAG ALONG THE TRENCH - ITS SPOIL ON THE LEFT; A CLICK: A PIT (SHIFT: QUEUE)" :
			L"DRAG ALONG THE WALL - NOTHING DRIVES OVER IT (SHIFT: QUEUE)", m_mouseX + 18, m_mouseY + 14, 0xFFFFFFFF, 0);
	}
	// its height or depth, the wheel's
	if (m_tool == TOOL_LEVEL || m_tool == TOOL_DIG || m_tool == TOOL_WALL) {
		wchar_t p[80];
		const Real v = m_param[m_tool] / 4.0f;
		if (m_tool == TOOL_LEVEL) swprintf(p, 80, v == 0.0f ? L"AT THE START'S HEIGHT  (WHEEL: HIGHER / LOWER)" : L"%+.1f M FROM THE START'S HEIGHT  (WHEEL)", v);
		else swprintf(p, 80, m_tool == TOOL_DIG ? L"%.1f M DEEP  (WHEEL)" : L"%.1f M HIGH  (WHEEL)", v);
		drawText(TXT_PARAM, p, m_mouseX + 18, m_mouseY + 32, 0xFFFFE080, 0);
	}
	if (m_stripShown) drawStrip();
	drawBlade();
	if (frame < m_noticeUntil && !m_notice.empty()) {
		Int sx, sy, sw, sh;
		stripRect(&sx, &sy, &sw, &sh);
		drawText(TXT_NOTICE, m_notice, sx + sw / 2, sy - (sh + 2), 0xFFFFE080, 1);
	}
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
